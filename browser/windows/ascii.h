#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace fjbrowser {

// Converts a wide string to single-byte ASCII text.
// Accepts only code units in [32, 126] and at most `limit` characters.
// Returns an empty string when the input is oversized or contains any other code unit.
inline std::string ascii_text(std::wstring_view text, std::size_t limit) {
    if (text.size() > limit) return {};
    std::string out;
    out.reserve(text.size());
    for (wchar_t c : text) {
        if (c < 32 || c > 126) return {};
        out.push_back(static_cast<char>(c));
    }
    return out;
}

} // namespace fjbrowser
