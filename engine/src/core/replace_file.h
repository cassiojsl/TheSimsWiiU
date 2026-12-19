#pragma once

#include <filesystem>
#include <system_error>

namespace ts {

// Renames `from` over `to`, as std::filesystem::rename does on the PC and the Vita. The Wii U's
// file system won't rename over a file that is there (FSRename fails, though Cemu's host disc
// lets it), so there `to` goes first.
inline void replace_file(const std::filesystem::path &from, const std::filesystem::path &to, std::error_code &ec)
{
#if defined(__WIIU__)
    std::error_code gone;
    std::filesystem::remove(to, gone);
#endif
    std::filesystem::rename(from, to, ec);
}

} // namespace ts
