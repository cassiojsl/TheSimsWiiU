#include "core/log_keep.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <system_error>

namespace fs = std::filesystem;

namespace ts {

std::vector<std::string> keep_last_log(const std::string &log, const std::string &dir, int cap, bool old_rule)
{
    std::vector<std::string> said;
    std::error_code ec;
    fs::create_directories(fs::u8path(dir), ec);
    if (!fs::exists(fs::u8path(log), ec) || fs::file_size(fs::u8path(log), ec) == 0)
        return said;   // (nothing from the last session to keep)
    auto name_of = [](int n) {
        char name[32];
        std::snprintf(name, sizeof name, "log_%03d.txt", n);
        return std::string(name);
    };
    // The logs there, by number. A log is a file whose name is exactly what this writes for its number, and
    // nothing else is: a file is only ever removed under a name made here, so what is counted has to be what
    // can be removed. (Counted by "log_", a number and ".txt", a "log_001_copy.txt" someone left there was
    // number 1, could not be removed as log_001.txt, and the dropping stopped at it at every start: found by
    // the measuring session, by reading while designing a test for this, before either had run on a console,
    // 2026-12-02.) Any other file in the folder is left alone; one that begins "log_" all the same is named in
    // the new log, below.
    std::vector<int> numbers;
    std::vector<std::string> odd;
    int old_highest = 0;   // (the old rule's count: any name beginning "log_")
    for (const auto &entry : fs::directory_iterator(fs::u8path(dir), ec)) {
        const std::string name = entry.path().filename().string();
        if (name.rfind("log_", 0) != 0)
            continue;
        const int n = name.size() > 17 ? -1 : std::atoi(name.c_str() + 4);   // (at most nine digits: a number that fits)
        old_highest = std::max(old_highest, n);
        if (n >= 0 && name == name_of(n))
            numbers.push_back(n);
        else
            odd.push_back(name);
    }
    std::sort(numbers.begin(), numbers.end());
    if (old_rule) {
        if (old_highest + 1 <= cap)
            fs::rename(fs::u8path(log), fs::u8path(dir + "/" + name_of(old_highest + 1)), ec);
        return said;
    }
    // What is there under a log's kind of name and is not one of these: said at every start it is seen, the last
    // line of what this says, so that whoever reads the folder knows why it is not counted and never goes.
    auto done = [&]() {
        if (!odd.empty()) {
            std::sort(odd.begin(), odd.end());
            std::string names;
            for (size_t i = 0; i < odd.size() && i < 3; i++)
                names += (i ? ", " : "") + odd[i];
            if (odd.size() > 3)
                names += " and " + std::to_string(odd.size() - 3) + " more";
            said.push_back("log: in logs/, named like a log and not one (not log_NNN.txt): " + names +
                           ": not counted, never removed");
        }
        return said;
    };
    const int next = numbers.empty() ? 1 : numbers.back() + 1;
    fs::rename(fs::u8path(log), fs::u8path(dir + "/" + name_of(next)), ec);
    if (ec) {
        said.push_back("log: the last session's log could not be kept as logs/" + name_of(next) + " (" + ec.message() +
                       "): it is written over by this one");
        return done();
    }
    numbers.push_back(next);
    std::string line = "log: the last session's log is kept as logs/" + name_of(next);
    if (int(numbers.size()) <= cap) {
        said.push_back(line);
        return done();
    }
    // Being copied off the card, by the copier's own word: none dropped. Past twice the cap the word is taken as
    // left behind by a copy that never finished (a card is not to fill with logs for it), and said.
    bool left_behind = false;
    if (fs::exists(fs::u8path(dir + "/pulling"), ec)) {
        if (int(numbers.size()) <= cap * 2) {
            said.push_back(line + "; " + std::to_string(numbers.size()) + " logs there, over the " + std::to_string(cap) +
                           " kept, and none dropped: logs/pulling says they are being copied");
            return done();
        }
        left_behind = true;
    }
    std::string dropped, stuck;
    size_t gone = 0;
    // From the oldest, and never the one just kept. One that cannot be removed (in use, most likely) is left,
    // said, and tried again at the next start; the next oldest goes in its place, so that no single file can
    // stop the dropping and let the folder grow.
    const size_t over = numbers.size() - size_t(cap);
    for (size_t i = 0; i + 1 < numbers.size() && gone < over; i++) {
        const std::string name = name_of(numbers[i]);
        std::error_code remove_ec;
        if (!fs::remove(fs::u8path(dir + "/" + name), remove_ec) || remove_ec) {
            stuck += (stuck.empty() ? "" : ", ") + name + (remove_ec ? " (" + remove_ec.message() + ")" : std::string(" (not there)"));
            continue;
        }
        dropped += (dropped.empty() ? "" : ", ") + name;
        gone++;
    }
    if (!dropped.empty())
        line += "; dropped to keep the newest " + std::to_string(cap) + ": " + dropped;
    said.push_back(line);
    if (left_behind)
        said.push_back("log: logs/pulling is there, but with over " + std::to_string(cap * 2) +
                       " logs it is taken as left behind: remove it when no copy is running");
    if (!stuck.empty())
        said.push_back("log: logs/" + stuck + " could not be dropped: left for the next start");
    return done();
}

} // namespace ts
