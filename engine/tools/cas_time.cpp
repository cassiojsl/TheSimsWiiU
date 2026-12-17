// Times listing Create-A-Sim's parts, all twelve kinds: each sorting the install's names itself
// (as before) and sharing one sorted list.
#include <algorithm>
#include <chrono>
#include <cstdio>

#include "files/content.h"
#include "world/create_sim.h"

int main(int argc, char **argv)
{
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <game dir> <cache file>\n", argv[0]);
        return 2;
    }
    ts::Content content;
    std::string err;
    if (!content.open(argv[1], argv[2], err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    using Clock = std::chrono::steady_clock;
    size_t a = 0, b = 0;
    auto t0 = Clock::now();
    for (int c = 0; c < 2; c++)
        for (int f = 0; f < 2; f++)
            for (int k = 0; k < 3; k++)
                a += ts::cas_parts(content, c, f, k).bodies.size();
    auto t1 = Clock::now();
    std::vector<std::string> names = content.file_names();
    std::sort(names.begin(), names.end());
    for (int c = 0; c < 2; c++)
        for (int f = 0; f < 2; f++)
            for (int k = 0; k < 3; k++)
                b += ts::cas_parts(names, c, f, k).bodies.size();
    auto t2 = Clock::now();
    std::printf("%zu names; each sorting: %.1f ms (%zu bodies); one sorted list: %.1f ms (%zu bodies)\n", names.size(),
                std::chrono::duration<double, std::milli>(t1 - t0).count(), a,
                std::chrono::duration<double, std::milli>(t2 - t1).count(), b);
    return 0;
}
