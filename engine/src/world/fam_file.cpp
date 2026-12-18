/*
 * The original's family files, field for field (see fam_file.h).
 */
#include "world/fam_file.h"
#include "core/endian.h"

#include <cstring>

namespace ts {

namespace {

struct In {
    const uint8_t *p;
    size_t n, at = 0;
    bool ok = true;
    int32_t i32()
    {
        if (at + 4 > n) {
            ok = false;
            return 0;
        }
        const int32_t v = int32_t(ts::load_le32(p + at));
        at += 4;
        return v;
    }
    int16_t i16()
    {
        if (at + 2 > n) {
            ok = false;
            return 0;
        }
        const int16_t v = int16_t(ts::load_le16(p + at));
        at += 2;
        return v;
    }
    uint8_t u8()
    {
        if (at >= n) {
            ok = false;
            return 0;
        }
        return p[at++];
    }
};

struct Out {
    std::vector<uint8_t> b;
    void i32(int32_t v)
    {
        uint8_t t[4];
        ts::store_le32(t, uint32_t(v));
        b.insert(b.end(), t, t + 4);
    }
    void i16(int16_t v)
    {
        uint8_t t[2];
        ts::store_le16(t, uint16_t(v));
        b.insert(b.end(), t, t + 2);
    }
    void tag(const char *four) { b.insert(b.end(), four, four + 4); }
};

} // namespace

bool read_nbrs(const uint8_t *data, size_t size, NbrsTable &out)
{
    out = NbrsTable();
    In r{ data, size };
    out.zero = r.i32();
    out.version = r.i32();
    r.i32();   // "SRBN"
    const int32_t count = r.i32();
    for (int32_t i = 0; i < count && r.ok && i < 4096; i++) {
        NbrsRecord rec;
        rec.present = r.i32() != 0;
        if (rec.present) {
            rec.version = r.i32();
            if (rec.version == 0xA)
                rec.extra = r.i32();
            while (r.ok) {
                const uint8_t c = r.u8();
                if (c == 0)
                    break;
                rec.name += char(c);
            }
            if (rec.name.size() % 2 == 0)
                rec.name_pad = r.u8();
            rec.unknown1 = r.i32();
            rec.person_mode = r.i32();
            if (rec.person_mode > 0) {
                const size_t values = rec.version == 0x4 ? 0x50 : 0x100;
                for (size_t k = 0; k < values; k++)
                    rec.person_data.push_back(r.i16());
            }
            rec.id = r.i16();
            rec.guid = uint32_t(r.i32());
            rec.unknown2 = r.i32();
            const int32_t entries = r.i32();
            for (int32_t e = 0; e < entries && r.ok && e < 4096; e++) {
                NbrsRecord::Relationship rel;
                rel.unknown = r.i32();
                rel.key = r.i32();
                const int32_t values = r.i32();
                for (int32_t v = 0; v < values && r.ok && v < 256; v++)
                    rel.values.push_back(r.i32());
                rec.relationships.push_back(std::move(rel));
            }
        }
        out.slots.push_back(std::move(rec));
    }
    return r.ok;
}

std::vector<uint8_t> write_nbrs(const NbrsTable &table)
{
    Out o;
    o.i32(table.zero);
    o.i32(table.version);
    o.tag("SRBN");
    o.i32(int32_t(table.slots.size()));
    for (const NbrsRecord &rec : table.slots) {
        o.i32(rec.present ? 1 : 0);
        if (!rec.present)
            continue;
        o.i32(rec.version);
        if (rec.version == 0xA)
            o.i32(rec.extra);
        o.b.insert(o.b.end(), rec.name.begin(), rec.name.end());
        o.b.push_back(0);
        if (rec.name.size() % 2 == 0)
            o.b.push_back(rec.name_pad);
        o.i32(rec.unknown1);
        o.i32(rec.person_mode);
        if (rec.person_mode > 0) {
            const size_t values = rec.version == 0x4 ? 0x50 : 0x100;
            for (size_t k = 0; k < values; k++)
                o.i16(k < rec.person_data.size() ? rec.person_data[k] : int16_t(0));
        }
        o.i16(rec.id);
        o.i32(int32_t(rec.guid));
        o.i32(rec.unknown2);
        o.i32(int32_t(rec.relationships.size()));
        for (const NbrsRecord::Relationship &rel : rec.relationships) {
            o.i32(rel.unknown);
            o.i32(rel.key);
            o.i32(int32_t(rel.values.size()));
            for (int32_t v : rel.values)
                o.i32(v);
        }
    }
    return o.b;
}

bool read_fami(const uint8_t *data, size_t size, FamiRecord &out)
{
    out = FamiRecord();
    In r{ data, size };
    out.zero = r.i32();
    out.version = r.i32();
    r.i32();   // "IMAF"
    out.house = r.i32();
    out.number = r.i32();
    out.budget = r.i32();
    out.net_worth = r.i32();
    out.friends = r.i32();
    out.unknown = r.i32();
    const int32_t members = r.i32();
    for (int32_t i = 0; i < members && r.ok && i < 64; i++)
        out.members.push_back(uint32_t(r.i32()));
    out.tail.clear();
    while (r.ok && r.at + 4 <= size)
        out.tail.push_back(r.i32());
    return r.ok;
}

std::vector<uint8_t> write_fami(const FamiRecord &f)
{
    Out o;
    o.i32(f.zero);
    o.i32(f.version);
    o.tag("IMAF");
    o.i32(f.house);
    o.i32(f.number);
    o.i32(f.budget);
    o.i32(f.net_worth);
    o.i32(f.friends);
    o.i32(f.unknown);
    o.i32(int32_t(f.members.size()));
    for (uint32_t g : f.members)
        o.i32(int32_t(g));
    for (int32_t t : f.tail)
        o.i32(t);
    return o.b;
}

bool read_finv(const uint8_t *data, size_t size, FinvTable &out)
{
    out = FinvTable();
    In r{ data, size };
    out.zero = r.i32();
    out.version = r.i32();
    r.i32();   // "VNIF"
    const int32_t count = r.i32();
    for (int32_t i = 0; i < count && r.ok && i < 256; i++) {
        FinvTable::Sim s;
        s.present = r.i32();
        if (s.present) {
            s.id = r.i16();
            const int32_t n = r.i32();
            for (int32_t k = 0; k < n && r.ok && k < 4096; k++) {
                FinvTable::Sim::Entry e;
                e.kind = r.i32();
                e.guid = uint32_t(r.i32());
                e.count = r.i16();
                s.entries.push_back(e);
            }
        }
        out.sims.push_back(std::move(s));
    }
    return r.ok;
}

std::vector<uint8_t> write_finv(const FinvTable &t)
{
    Out o;
    o.i32(t.zero);
    o.i32(t.version);
    o.tag("VNIF");
    o.i32(int32_t(t.sims.size()));
    for (const FinvTable::Sim &s : t.sims) {
        o.i32(s.present);
        if (!s.present)
            continue;
        o.i16(s.id);
        o.i32(int32_t(s.entries.size()));
        for (const FinvTable::Sim::Entry &e : s.entries) {
            o.i32(e.kind);
            o.i32(int32_t(e.guid));
            o.i16(e.count);
        }
    }
    return o.b;
}

bool read_expi(const uint8_t *data, size_t size, ExpiRecord &out)
{
    out = ExpiRecord();
    In r{ data, size };
    out.zero = r.i32();
    out.version = r.i32();
    r.i32();   // "iPXE"
    out.family = r.i16();
    for (int16_t &s : out.sims)
        s = r.i16();
    if (out.version > 0x3e)
        out.language = r.u8();
    return r.ok;
}

std::vector<uint8_t> write_expi(const ExpiRecord &e)
{
    Out o;
    o.i32(e.zero);
    o.i32(e.version);
    o.tag("iPXE");
    o.i16(e.family);
    for (int16_t s : e.sims)
        o.i16(s);
    if (e.version > 0x3e)
        o.b.push_back(e.language);
    return o.b;
}

} // namespace ts
