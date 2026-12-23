#pragma once
// Where a line without spaces may be cut. Thai vowel signs and tone marks (and Devanagari / Arabic / Latin combining
// marks) belong to the letter before them, a Thai leading vowel to the letter after it: cutting between codepoints
// would start a line with a lone mark.
#include <string>

#include "core/Types.hpp"

namespace uaro {

// Codepoint at byte k of UTF-8 text; n = its length in bytes (broken bytes count as one).
inline u32 codepointAt(const std::string& s, usize k, usize& n) {
    const auto b = static_cast<unsigned char>(s[k]);
    n = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1;
    if (k + n > s.size()) n = s.size() - k;
    if (n == 1) return b;
    u32 c = b & (0xFFu >> (n + 1));
    for (usize i = 1; i < n; ++i) c = (c << 6) | (static_cast<unsigned char>(s[k + i]) & 0x3Fu);
    return c;
}

inline bool isCombiningMark(u32 c) {
    return (c >= 0x300 && c <= 0x36F) || (c >= 0x64B && c <= 0x65F) || c == 0x670 ||        // Latin, Arabic
           (c >= 0x900 && c <= 0x903) || (c >= 0x93A && c <= 0x94F && c != 0x93D) ||        // Devanagari
           (c >= 0x951 && c <= 0x957) || c == 0x962 || c == 0x963 ||
           c == 0xE31 || (c >= 0xE33 && c <= 0xE3A) || (c >= 0xE45 && c <= 0xE4E) ||        // Thai
           c == 0x200D || (c >= 0xFE00 && c <= 0xFE0F);
}

// Bytes of the shortest piece starting at k that must stay on one line.
inline usize clusterLen(const std::string& s, usize k) {
    usize n = 0;
    const u32 first = codepointAt(s, k, n);
    usize len = n;
    if (first >= 0xE40 && first <= 0xE44 && k + len < s.size()) {  // Thai leading vowel + its consonant
        const u32 c = codepointAt(s, k + len, n);
        if (c >= 0xE01 && c <= 0xE2E) len += n;
    }
    while (k + len < s.size() && isCombiningMark(codepointAt(s, k + len, n))) len += n;
    return len;
}

}  // namespace uaro
