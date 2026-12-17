#include "files/objects.h"

#include "files/iff.h"

namespace ts {

void index_objects(const IffSource &src, ObjectIndex &index)
{
    const uint8_t *data = src.data;
    const size_t size = src.size;
    const std::string &where = src.where;
    IffFile iff;
    std::string err;
    if (!parse_iff(data, size, iff, err))
        return;

    std::string glob;
    for (const IffChunk &c : iff.chunks)
        if (std::string(c.type) == "GLOB")
            parse_glob(data + c.offset, c.size, glob, err);

    for (const IffChunk &c : iff.chunks) {
        if (std::string(c.type) != "OBJD")
            continue;
        ObjectInfo info;
        if (!parse_objd(data + c.offset, c.size, info.objd, err))
            continue;
        info.guid = info.objd.guid();
        info.where = where;
        info.ref = src.ref;
        info.objd_id = c.id;
        info.label = c.label;
        info.semi_global = glob;
        if (const IffChunk *cs = iff.find("CTSS", info.objd.get(Objd::CatalogStringsID))) {
            StringTable t;
            if (parse_str(data + cs->offset, cs->size, t, err))
                if (const std::string *s = t.get(0))
                    info.name = *s;
        }
        if (index.by_guid.count(info.guid))
            index.duplicates.emplace_back(info.guid, where);
        else
            index.by_guid.emplace(info.guid, std::move(info));
    }
}

} // namespace ts
