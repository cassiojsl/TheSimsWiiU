#include "world/interactions.h"
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace ts {

namespace {

constexpr uint32_t kDebugOnly = 1 << 7;     // TTAB flag (FreeSims TTABFlags.Debug)
constexpr uint16_t kLeadSubIndex = 0xffff;  // the definition a multi-tile object's parts share

bool has_table(const ObjectInfo &o)
{
    const uint16_t t = o.objd.get(Objd::TreeTableID);
    return t != 0 && t != 0xffff;   // parts say "none" with either
}

// The definition whose tree table serves this object: itself, or the lead of
// its multi-tile group in the same file.
const ObjectInfo *table_owner(Content &content, const ObjectInfo &info)
{
    if (has_table(info))
        return &info;
    const uint16_t master = info.objd.get(Objd::MasterID);
    if (master == 0)
        return &info;
    const ObjectInfo *best = nullptr;
    for (const auto &entry : content.objects().by_guid) {
        const ObjectInfo &o = entry.second;
        if (o.ref.path != info.ref.path || o.ref.offset != info.ref.offset || o.objd.get(Objd::MasterID) != master ||
            !has_table(o))
            continue;
        if (!best || o.objd.get(Objd::SubIndex) == kLeadSubIndex)
            best = &o;
    }
    return best ? best : &info;
}

} // namespace

ObjectMenu object_menu(Content &content, uint32_t guid)
{
    ObjectMenu menu;
    const ObjectInfo *info = content.object(guid);
    if (!info)
        return menu;
    const ObjectInfo *owner = table_owner(content, *info);
    // The name: the catalogue's for what can be bought (a price), else the object's own label
    // without the designers' part names. The catalogue strings of things never sold are often
    // copies (the roaches' say "SSRI Virtual Reality Set"), and parts have none ("MailBox - Part A"
    // for the mailbox): the user's hover names, 2026-11-07. TS_HOVER_NAME_OLD=1: as before.
    static const bool name_old = std::getenv("TS_HOVER_NAME_OLD") != nullptr;
    const ObjectInfo *lead = owner;   // a multi-tile object's master (sub index 0xffff), for its label and price
    if (const uint16_t master = info->objd.get(Objd::MasterID); master != 0)
        for (const auto &entry : content.objects().by_guid) {
            const ObjectInfo &o = entry.second;
            if (o.ref.path == info->ref.path && o.ref.offset == info->ref.offset && o.objd.get(Objd::MasterID) == master &&
                o.objd.get(Objd::SubIndex) == 0xffff) {
                lead = &o;
                break;
            }
        }
    const bool person = info->objd.get(Objd::ObjectType) == 2;
    const bool sold = owner->objd.get(Objd::Price) > 0 || info->objd.get(Objd::Price) > 0 || lead->objd.get(Objd::Price) > 0;
    if (name_old || person || sold) {
        menu.object_name = !owner->name.empty() ? owner->name : !info->name.empty() ? info->name : !lead->name.empty() ? lead->name : info->label;
    } else {
        std::string label = !lead->label.empty() ? lead->label : info->label;
        // "MailBox - Part A", "Chemistry Set - Left", "Roaches - Controller": the part's own words go.
        static const char *const kParts[] = { "part", "left", "right", "middle", "center", "centre", "top", "bottom",
                                              "lead", "controller", "main", "front", "back", "end", "piece" };
        for (size_t dash; (dash = label.rfind(" - ")) != std::string::npos;) {
            std::string tail = label.substr(dash + 3);
            for (char &ch : tail)
                ch = char(std::tolower(static_cast<unsigned char>(ch)));
            bool part = false;
            for (const char *p : kParts)
                part = part || tail.compare(0, std::strlen(p), p) == 0;
            if (!part)
                break;
            label.erase(dash);
        }
        menu.object_name = label;
    }
    // Character files are labelled "user00010 - Bella": the Sim's name is after the dash.
    if (const size_t dash = menu.object_name.find(" - "); owner->name.empty() && dash != std::string::npos &&
                                                          menu.object_name.compare(0, 4, "user") == 0)
        menu.object_name = menu.object_name.substr(dash + 3);
    const uint16_t table = owner->objd.get(Objd::TreeTableID);
    // The table is in the object's own file, or else in its semi-global file.
    const LoadedIff *f = content.load(owner->ref);
    const IffChunk *tc = f ? f->iff.find("TTAB", table) : nullptr;
    if (!tc && !owner->semi_global.empty())
        if (const FileRef *semi = content.file(owner->semi_global + ".iff"))
            if ((f = content.load(*semi)))
                tc = f->iff.find("TTAB", table);
    if (!tc)
        return menu;
    Ttab ttab;
    StringTable names;
    std::string err;
    if (!parse_ttab(f->body(*tc), tc->size, ttab, err))
        return menu;
    if (const IffChunk *sc = f->iff.find("TTAs", table))
        parse_str(f->body(*sc), sc->size, names, err);
    for (const TtabInteraction &t : ttab.interactions) {
        if (t.flags & kDebugOnly)
            continue;
        const std::string *name = names.get(t.tta_index);
        if (!name || name->empty() || (*name)[0] == '*')   // "*Break" and the like are debug tools
            continue;
        menu.items.push_back({ *name, t.action, t.test, t.flags });
    }
    return menu;
}

} // namespace ts
