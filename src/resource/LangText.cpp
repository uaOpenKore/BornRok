#include "resource/LangText.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "resource/LegacyCodepages.hpp"

namespace uaro {

namespace {

struct LangInfo { const char* code; const char* folder; int page; };
const LangInfo kLangs[] = {
    {"en", "", 1252},         {"uk", "ukrainian", 1251},  {"ru", "russian", 1251},   {"ar", "arabic", 1256},
    {"cs", "czech", 1250},    {"da", "danish", 1252},     {"de", "german", 1252},    {"el", "greek", 1253},
    {"es", "spanish", 1252},  {"fa", "persian", 1256},    {"fi", "finnish", 1252},   {"fr", "french", 1252},
    {"fil", "filipino", 1252},
    {"he", "hebrew", 1255},   {"hi", "hindi", 1252},      {"hr", "croatian", 1250},  {"hu", "hungarian", 1250},
    {"id", "indonesian", 1252}, {"it", "italian", 1252},  {"ja", "japanese", 932},   {"ko", "korean", 949},
    {"ms", "malay", 1252},    {"nb", "norwegian", 1252},  {"nl", "dutch", 1252},     {"pl", "polish", 1250},
    {"pt", "portuguese", 1252}, {"ro", "romanian", 1250}, {"sk", "slovak", 1250},    {"sr", "serbian", 1251},
    {"sv", "swedish", 1252},  {"th", "thai", 874},        {"tr", "turkish", 1254},   {"vi", "vietnamese", 1258},
    {"zh", "chinese", 936},   {"zh_TW", "chinese_tw", 950},
};

const LangInfo* langInfo(const std::string& code) {
    for (const LangInfo& l : kLangs)
        if (code == l.code) return &l;
    return nullptr;
}

const std::uint16_t* singleTable(int page) {
    switch (page) {
        case 874: return cp::kCp874;
        case 932: return cp::kCp932Single;
        case 1250: return cp::kCp1250;
        case 1251: return cp::kCp1251;
        case 1253: return cp::kCp1253;
        case 1254: return cp::kCp1254;
        case 1255: return cp::kCp1255;
        case 1256: return cp::kCp1256;
        case 1258: return cp::kCp1258;
        case 1252: return cp::kCp1252;
        default: return nullptr;
    }
}

const std::uint16_t* doubleTable(int page) {
    switch (page) {
        case 932: return cp::kCp932;
        case 936: return cp::kGbk;
        case 949: return cp::kCp949;
        case 950: return cp::kCp950;
        default: return nullptr;
    }
}

void putUtf8(std::vector<u8>& out, std::uint32_t c) {
    if (c < 0x80) {
        out.push_back(static_cast<u8>(c));
    } else if (c < 0x800) {
        out.push_back(static_cast<u8>(0xC0 | (c >> 6)));
        out.push_back(static_cast<u8>(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
        out.push_back(static_cast<u8>(0xE0 | (c >> 12)));
        out.push_back(static_cast<u8>(0x80 | ((c >> 6) & 0x3F)));
        out.push_back(static_cast<u8>(0x80 | (c & 0x3F)));
    } else {
        out.push_back(static_cast<u8>(0xF0 | (c >> 18)));
        out.push_back(static_cast<u8>(0x80 | ((c >> 12) & 0x3F)));
        out.push_back(static_cast<u8>(0x80 | ((c >> 6) & 0x3F)));
        out.push_back(static_cast<u8>(0x80 | (c & 0x3F)));
    }
}

bool validUtf8(const u8* s, usize n) {
    for (usize i = 0; i < n;) {
        const u8 c = s[i];
        const usize len = c < 0x80 ? 1 : (c >= 0xC2 && c < 0xE0) ? 2 : (c >> 4) == 14 ? 3 : (c >= 0xF0 && c < 0xF5) ? 4 : 0;
        if (len == 0 || i + len > n) return false;
        for (usize k = 1; k < len; ++k)
            if ((s[i + k] & 0xC0) != 0x80) return false;
        i += len;
    }
    return true;
}

std::vector<u8> utf16ToUtf8(const std::vector<u8>& b, bool big) {
    std::vector<u8> out;
    out.reserve(b.size());
    auto unit = [&](usize i) {
        const std::uint32_t a = b[i], c = b[i + 1];
        return big ? (a << 8) | c : (c << 8) | a;
    };
    for (usize i = 2; i + 1 < b.size(); i += 2) {
        std::uint32_t c = unit(i);
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < b.size()) {
            const std::uint32_t lo = unit(i + 2);
            if (lo >= 0xDC00 && lo < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
                i += 2;
            }
        }
        putUtf8(out, (c >= 0xD800 && c < 0xE000) ? 0xFFFD : c);
    }
    return out;
}

void legacyLine(std::vector<u8>& out, const u8* s, usize n, int page) {
    const std::uint16_t* one = singleTable(page);
    const std::uint16_t* two = doubleTable(page);
    for (usize i = 0; i < n; ++i) {
        const u8 c = s[i];
        if (c < 0x80) {
            out.push_back(c);
            continue;
        }
        if (two && c >= 0x81 && c <= 0xFE && i + 1 < n && s[i + 1] >= 0x40 && s[i + 1] <= 0xFE) {
            const std::uint16_t u = two[static_cast<usize>(c - 0x81) * 191 + static_cast<usize>(s[i + 1] - 0x40)];
            if (u) {
                putUtf8(out, u);
                ++i;
                continue;
            }
        }
        const std::uint16_t u = one ? one[c - 0x80] : std::uint16_t{0};
        putUtf8(out, u ? u : 0xFFFD);
    }
}

}  // namespace

std::string langFolderName(const std::string& code) {
    const LangInfo* l = langInfo(code);
    return l ? l->folder : "";
}

std::vector<u8> langTextToUtf8(const std::vector<u8>& bytes, const std::string& code) {
    const usize n = bytes.size();
    if (n >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
        return std::vector<u8>(bytes.begin() + 3, bytes.end());
    if (n >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE) return utf16ToUtf8(bytes, false);
    if (n >= 2 && bytes[0] == 0xFE && bytes[1] == 0xFF) return utf16ToUtf8(bytes, true);
    if (validUtf8(bytes.data(), n)) return bytes;
    const LangInfo* l = langInfo(code);
    const int page = l ? l->page : 1252;
    std::vector<u8> out;
    out.reserve(n + n / 4);
    for (usize i = 0; i < n;) {
        const void* nl = std::memchr(bytes.data() + i, '\n', n - i);
        const usize end = nl ? static_cast<usize>(static_cast<const u8*>(nl) - bytes.data()) + 1 : n;
        if (validUtf8(bytes.data() + i, end - i))
            out.insert(out.end(), bytes.begin() + static_cast<std::ptrdiff_t>(i),
                       bytes.begin() + static_cast<std::ptrdiff_t>(end));
        else
            legacyLine(out, bytes.data() + i, end - i, page);
        i = end;
    }
    return out;
}

}  // namespace uaro
