#pragma once
// Case folding of UTF-8 text for searches (S. 20.12: the settings search case-insensitive in every language):
// capitals of Latin (with Latin-1 / Extended-A accents), Greek, Cyrillic and Armenian to lower case. Scripts without
// case (CJK, Arabic, Thai...) and broken bytes pass unchanged.
#include <string>

#include "core/Types.hpp"

namespace uaro {

inline u32 foldCodepoint(u32 c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c < 0xC0) return c;
    if (c <= 0xDE) return c == 0xD7 ? c : c + 32;                   // À..Þ (not ×)
    if (c == 0x130) return 'i';                                       // İ
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177))   // Ā ā .. pairs, capital even
        return (c & 1) ? c : c + 1;
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E))   // Ĺ ĺ .. pairs, capital odd
        return (c & 1) ? c + 1 : c;
    if (c == 0x178) return 0xFF;                                      // Ÿ
    if (c >= 0x391 && c <= 0x3AB && c != 0x3A2) return c + 32;        // Greek
    if (c >= 0x388 && c <= 0x38A) return c + 37;                      // Έ Ή Ί
    if (c == 0x386) return 0x3AC;
    if (c == 0x38C) return 0x3CC;
    if (c == 0x38E || c == 0x38F) return c + 63;
    if (c >= 0x400 && c <= 0x40F) return c + 80;                      // Ѐ..Џ (Ё Ї І Є Ў ...)
    if (c >= 0x410 && c <= 0x42F) return c + 32;                      // А..Я
    if ((c >= 0x460 && c <= 0x481) || (c >= 0x48A && c <= 0x4BF) || (c >= 0x4D0 && c <= 0x52F))
        return (c & 1) ? c : c + 1;                                   // Ґ ґ, Қ қ ... pairs, capital even
    if (c >= 0x531 && c <= 0x556) return c + 48;                      // Armenian
    return c;
}

inline std::string foldCase(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (usize i = 0; i < s.size();) {
        const u8 b = static_cast<u8>(s[i]);
        u32 c = 0;
        usize n = 0;
        if (b < 0x80) c = b, n = 1;
        else if ((b & 0xE0) == 0xC0) c = b & 0x1F, n = 2;
        else if ((b & 0xF0) == 0xE0) c = b & 0x0F, n = 3;
        else if ((b & 0xF8) == 0xF0) c = b & 0x07, n = 4;
        bool ok = n > 0 && i + n <= s.size();
        for (usize k = 1; ok && k < n; ++k) {
            const u8 t = static_cast<u8>(s[i + k]);
            if ((t & 0xC0) != 0x80) ok = false;
            else c = (c << 6) | (t & 0x3F);
        }
        if (!ok) {  // not UTF-8: the byte as it is
            out.push_back(static_cast<char>(b));
            ++i;
            continue;
        }
        if (n <= 2) c = foldCodepoint(c);  // every cased letter handled here is under U+0800
        if (c < 0x80) out.push_back(static_cast<char>(c));
        else if (c < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (c >> 6)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else {
            out.append(s, i, n);  // 3/4-byte sequences untouched
        }
        i += n;
    }
    return out;
}

}  // namespace uaro
