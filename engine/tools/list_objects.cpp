// Lists every object in an install: GUID, price, catalogue name and file.
//
// usage: list_objects <game dir> [name filter]
#include <cstdio>
#include <string>

#include "core/strings.h"
#include "files/install.h"
#include "files/objects.h"

int main(int argc, char **argv)
{
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <game dir> [name filter]\n", argv[0]);
        return 2;
    }
    std::string filter = argc > 2 ? ts::fold_path(argv[2]) : "";
    ts::ObjectIndex index;
    ts::InstallVisitor v;
    v.iff = [&](const ts::IffSource &s) { ts::index_objects(s, index); };
    v.error = [](const std::string &, const std::string &) {};
    ts::walk_install(argv[1], v);

    int named = 0, shown = 0;
    for (const auto &kv : index.by_guid) {
        const ts::ObjectInfo &o = kv.second;
        if (!o.name.empty())
            named++;
        std::string hay = ts::fold_path(o.name + " " + o.label + " " + o.where);
        if (!filter.empty() && hay.find(filter) == std::string::npos)
            continue;
        if (filter.empty() && shown >= 25)
            continue;
        shown++;
        std::printf("%08X  $%-5u  %-40s  %s (%s)\n", o.guid, o.objd.get(ts::Objd::Price),
                    (o.name.empty() ? "[" + o.label + "]" : o.name).c_str(), o.where.c_str(),
                    o.semi_global.c_str());
        if (std::getenv("TS_RATINGS"))   // debug: the OBJD's catalogue ratings
            std::printf("          hunger %d comfort %d hygiene %d bladder %d energy %d fun %d room %d skills 0x%x\n",
                        int16_t(o.objd.get(ts::Objd::RatingHunger)), int16_t(o.objd.get(ts::Objd::RatingComfort)),
                        int16_t(o.objd.get(ts::Objd::RatingHygiene)), int16_t(o.objd.get(ts::Objd::RatingBladder)),
                        int16_t(o.objd.get(ts::Objd::RatingEnergy)), int16_t(o.objd.get(ts::Objd::RatingFun)),
                        int16_t(o.objd.get(ts::Objd::RatingRoom)), unsigned(o.objd.get(ts::Objd::RatingSkillFlags)));
        if (const char *fld = std::getenv("TS_OBJD_FIELD"))   // debug: one OBJD field by its index (49: MotiveEffectsID)
            std::printf("          field %d = %d\n", std::atoi(fld), int(o.objd.get(ts::Objd::Field(std::atoi(fld)))));
        if (std::getenv("TS_SORTS"))   // debug: the catalogue sorts (home, downtown, vacation, community, studio, magic)
            std::printf("          function 0x%x subsort 0x%x dt 0x%x vacation 0x%x community 0x%x st 0x%x mt 0x%x\n",
                        unsigned(o.objd.get(ts::Objd::FunctionFlags)), unsigned(o.objd.get(ts::Objd::FunctionSubsort)),
                        unsigned(o.objd.get(ts::Objd::DTSubsort)), unsigned(o.objd.get(ts::Objd::VacationSubsort)),
                        unsigned(o.objd.get(ts::Objd::CommunitySubsort)), unsigned(o.objd.get(ts::Objd::STSubsort)),
                        unsigned(o.objd.get(ts::Objd::MTSubsort)));
        if (std::getenv("TS_SORTS"))
            std::printf("          room flags 0x%x lot categories 0x%x misc flags 0x%x keep buying %u\n",
                        unsigned(o.objd.get(ts::Objd::RoomFlags)), unsigned(o.objd.get(ts::Objd::LotCategories)),
                        unsigned(o.objd.get(ts::Objd::MiscFlags)), unsigned(o.objd.get(ts::Objd::KeepBuying)));
    }
    std::printf("%zu objects (%d with a catalogue name), %zu duplicate definitions\n",
                index.by_guid.size(), named, index.duplicates.size());
    return 0;
}
