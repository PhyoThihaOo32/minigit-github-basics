#pragma once

#include <string>

namespace minigit::detail
{

// Scalar metadata accepts one LF or CRLF, or no final line ending.
inline std::string withoutFinalLineEnding(std::string text)
{
    if (!text.empty() && text.back() == '\n')
    {
        text.pop_back();
        if (!text.empty() && text.back() == '\r')
        {
            text.pop_back();
        }
    }
    return text;
}

inline bool isPositiveDecimalId(const std::string& text)
{
    return !text.empty() && text.front() != '0'
        && text.find_first_not_of("0123456789") == std::string::npos;
}

} // namespace minigit::detail
