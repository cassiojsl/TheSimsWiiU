/*
 * Writing the original's files (see iff_write.h).
 */
#include "files/iff_write.h"

#include <cstring>

#include "files/chunks.h"

namespace ts {

namespace {

void be32(std::vector<uint8_t> &out, uint32_t v)
{
    for (int i = 3; i >= 0; i--)
        out.push_back(uint8_t(v >> (8 * i)));
}

void be16(std::vector<uint8_t> &out, uint16_t v)
{
    out.push_back(uint8_t(v >> 8));
    out.push_back(uint8_t(v));
}

void le32(std::vector<uint8_t> &out, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        out.push_back(uint8_t(v >> (8 * i)));
}

void le16(std::vector<uint8_t> &out, uint16_t v)
{
    out.push_back(uint8_t(v));
    out.push_back(uint8_t(v >> 8));
}

void fourcc(std::vector<uint8_t> &out, const std::string &type, bool reversed)
{
    char t[4] = { ' ', ' ', ' ', ' ' };
    for (size_t i = 0; i < 4 && i < type.size(); i++)
        t[i] = type[i];
    for (int i = 0; i < 4; i++)
        out.push_back(uint8_t(t[reversed ? 3 - i : i]));
}

} // namespace

std::vector<uint8_t> write_iff(const std::vector<IffOutChunk> &chunks)
{
    static const char kHead[] = "IFF FILE 2.5:TYPE FOLLOWED BY SIZE\0 JAMIE DOORNBOS & MAXIS 1";
    std::vector<uint8_t> out(kHead, kHead + sizeof kHead);   // (with the last NUL: 60 bytes)
    out.resize(60, 0);
    be32(out, 0);   // the map's offset, filled in below
    struct Placed {
        const IffOutChunk *c;
        uint32_t at;
    };
    std::vector<Placed> placed;
    auto put = [&](const IffOutChunk &c) {
        const uint32_t at = uint32_t(out.size());
        fourcc(out, c.type, false);
        be32(out, uint32_t(76 + c.body.size()));
        be16(out, c.id);
        be16(out, c.flags);
        std::vector<uint8_t> label(64, 0);
        std::memcpy(label.data(), c.label.data(), c.label.size() < 64 ? c.label.size() : 64);
        out.insert(out.end(), label.begin(), label.end());
        out.insert(out.end(), c.body.begin(), c.body.end());
        return at;
    };
    for (const IffOutChunk &c : chunks)
        if (c.type != "rsmp")
            placed.push_back({ &c, put(c) });
    // The resource map: by type in the order the types first appear.
    std::vector<std::string> types;
    for (const Placed &p : placed) {
        bool seen = false;
        for (const std::string &t : types)
            seen = seen || t == p.c->type;
        if (!seen)
            types.push_back(p.c->type);
    }
    IffOutChunk map;
    map.type = "rsmp";
    map.id = 0;
    map.flags = 0x10;
    std::vector<uint8_t> &b = map.body;
    le32(b, 0);
    le32(b, 0);
    fourcc(b, "rsmp", true);
    le32(b, 0);
    le32(b, uint32_t(types.size()));
    for (const std::string &t : types) {
        fourcc(b, t, true);
        uint32_t n = 0;
        for (const Placed &p : placed)
            n += p.c->type == t ? 1 : 0;
        le32(b, n);
        for (const Placed &p : placed) {
            if (p.c->type != t)
                continue;
            le32(b, p.at);
            le16(b, p.c->id);
            le16(b, p.c->flags);
            const std::string name = p.c->label.substr(0, p.c->label.find('\0'));
            b.insert(b.end(), name.begin(), name.end());
            b.push_back(0);
            if ((name.size() + 1) % 2)
                b.push_back(0);
        }
    }
    const uint32_t map_at = put(map);
    for (int i = 0; i < 4; i++)
        out[60 + size_t(i)] = uint8_t(map_at >> (8 * (3 - i)));
    return out;
}

std::vector<uint8_t> encode_arry(int width, int height, int stride, int unknown, const std::vector<uint8_t> &data)
{
    std::vector<uint8_t> out;
    le32(out, 0);
    le32(out, uint32_t(width));
    le32(out, uint32_t(height));
    le32(out, uint32_t(stride));
    le32(out, uint32_t(unknown));
    constexpr size_t kRun = 8;   // the shortest run written as a skip
    const size_t total = data.size();
    size_t i = 0;
    auto run_at = [&](size_t k) {
        size_t m = k;
        while (m < total && data[m] == data[k])
            m++;
        return m - k;
    };
    while (i < total) {
        size_t run = run_at(i);
        if (run >= kRun) {
            const size_t end = i + run;
            while (run > 0x7fff) {
                le16(out, 0xffff);
                out.push_back(data[i]);
                out.push_back(0);
                run -= 0x7fff;
                i += 0x7fff;
            }
            if (run >= kRun) {
                le16(out, uint16_t(0x8000 | run));
                out.push_back(data[i]);
                out.push_back(0);
                i = end;
                continue;
            }
            // (what is left of a long run, shorter than a skip: literal, as any short run)
        }
        size_t k = i;
        while (k < total) {
            const size_t r = run_at(k);
            if (r >= kRun)
                break;
            k += r;
        }
        if (k - i > 0x7fff)   // (a count has 15 bits)
            k = i + 0x7fff;
        le16(out, uint16_t(k - i));
        out.insert(out.end(), data.begin() + long(i), data.begin() + long(k));
        if ((k - i) & 1)
            out.push_back(0);
        i = k;
    }
    return out;
}

std::vector<uint8_t> write_str(const StringTable &table)
{
    std::vector<uint8_t> out;
    le16(out, 0xfffd);
    le16(out, uint16_t(table.items.size()));
    for (const StringItem &it : table.items) {
        out.push_back(it.language);
        out.insert(out.end(), it.value.begin(), it.value.end());
        out.push_back(0);
        out.insert(out.end(), it.comment.begin(), it.comment.end());
        out.push_back(0);
    }
    return out;
}

} // namespace ts
