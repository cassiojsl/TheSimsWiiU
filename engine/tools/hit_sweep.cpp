/*
 * Every sound event in the install through the HIT engine, with a mixer that plays nothing:
 * which instructions run, which events play no sample, which never end, which stop on an
 * instruction the engine doesn't handle.
 *   hit_sweep <game dir> [cache file] [--ticks n] [--each file] [--only event]
 */
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "audio/hit.h"
#include "files/content.h"

namespace {

struct Quiet : ts::hit::Output {
    std::map<uint32_t, int> left;
    uint32_t next = 1;
    int notes = 0, loops = 0;
    uint32_t note(const std::string &file, uint16_t, bool loop, float, int) override
    {
        if (std::getenv("HIT_TRACE"))
            std::printf("  note: %s%s\n", file.c_str(), loop ? " (looped)" : "");
        notes++;
        loops += loop ? 1 : 0;
        left[next] = loop ? 1 << 30 : 45;
        return next++;
    }
    uint32_t stream(const std::string &, uint16_t, float, int) override
    {
        left[next] = 600;
        return next++;
    }
    bool playing(uint32_t h) const override
    {
        auto it = left.find(h);
        return it != left.end() && it->second > 0;
    }
    void stop(uint32_t h) override { left.erase(h); }
    void set_volume(uint32_t, float) override {}
    void tick()
    {
        for (auto &[h, n] : left)
            n--;
    }
};

} // namespace

int main(int argc, char **argv)
{
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <game dir> [cache file] [--ticks n] [--each file] [--only event]\n", argv[0]);
        return 2;
    }
    int ticks = 1200;
    std::string cache;
    FILE *each = nullptr;
    std::string only;
    for (int i = 2; i < argc; i++) {
        if (!std::strcmp(argv[i], "--ticks") && i + 1 < argc)
            ticks = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--only") && i + 1 < argc)
            only = argv[++i];
        else if (!std::strcmp(argv[i], "--each") && i + 1 < argc)
            each = std::fopen(argv[++i], "w");
        else
            cache = argv[i];
    }
    ts::Content content;
    std::string err;
    if (!(cache.empty() ? content.open(argv[1], err) : content.open(argv[1], cache, err))) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    Quiet out;
    ts::hit::Engine hit(content, out);
    std::array<uint64_t, 256> ops{};
    std::array<std::string, 256> first;
    hit.op_counts = &ops;
    const auto names = hit.event_names();
    std::vector<std::string> silent, endless, loops;
    int played = 0, refused = 0;
    for (const std::string &name : names) {
        if (!only.empty() && name != only)
            continue;
        int type = 0;
        hit.knows(name, &type);
        if (type != ts::hit::kSoundobPlay && type != ts::hit::kPlayPiano)
            continue;
        const auto before = ops;
        const int notes = out.notes;
        bool never_ends = false, sample_loops = false, ok = false;
        // A man, a woman and a child, as Play Sound passes them (0 sex or child, 14 age, 15 on personality).
        int per[3] = {};
        for (int who = 0; who < 3; who++) {
            int vars[29] = {};
            vars[0] = who, vars[14] = who == 2 ? 9 : 27;
            vars[2] = vars[5] = vars[7] = vars[11] = 50;
            for (int i = 0; i < 5; i++)
                vars[15 + i] = 50;
            const int at = out.notes, looped = out.loops;
            if (!hit.play(name, 100, vars, false))
                continue;
            ok = true;
            bool over = false;
            for (int t = 0; t < ticks && !over; t++) {
                hit.tick();
                out.tick();
                over = hit.live().empty();
            }
            per[who] = out.notes - at;
            if (!over)
                (out.loops != looped ? sample_loops : never_ends) = true;
            hit.stop(100);
            hit.tick();
        }
        if (!ok) {
            refused++;
            continue;
        }
        played++;
        if (each)
            std::fprintf(each, "%s %d %d %d %d\n", name.c_str(), per[0], per[1], per[2], never_ends ? 1 : sample_loops ? 2 : 0);
        if (out.notes == notes)
            silent.push_back(name);
        if (never_ends)
            endless.push_back(name);
        else if (sample_loops)
            loops.push_back(name);
        for (size_t k = 0; k < ops.size(); k++)
            if (ops[k] != before[k] && first[k].empty())
                first[k] = name;
    }
    std::printf("%zu events, %d played, %d refused\n", names.size(), played, refused);
    std::printf("instructions run (decimal: times, first event):\n");
    for (size_t k = 0; k < ops.size(); k++)
        if (ops[k])
            std::printf("  %3zu 0x%02zx: %llu  %s\n", k, k, (unsigned long long)ops[k], first[k].c_str());
    auto list = [](const char *title, const std::vector<std::string> &v) {
        std::printf("%s: %zu\n", title, v.size());
        for (size_t i = 0; i < v.size() && i < 40; i++)
            std::printf("  %s\n", v[i].c_str());
    };
    list("no sample played", silent);
    list("still going, no looped sample", endless);
    list("still going, looped sample", loops);
    if (each)
        std::fclose(each);
    return 0;
}
