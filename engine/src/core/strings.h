#pragma once

#include <string>

namespace ts {

inline char fold_path_char(char c)
{
    if (c == '\\')
        return '/';
    return (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c;
}

// Game data refers to files with any mix of case and slash direction.
inline bool iequals_path(const std::string &a, const std::string &b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); i++)
        if (fold_path_char(a[i]) != fold_path_char(b[i]))
            return false;
    return true;
}

inline std::string fold_path(std::string s)
{
    for (char &c : s)
        c = fold_path_char(c);
    return s;
}

} // namespace ts
