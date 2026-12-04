#include "core/text/Bidi.hpp"

#include <algorithm>

namespace uaro::bidi {

namespace {

enum class T : u8 { L, R, AL, EN, AN, ES, ET, CS, NSM, WS, ON };

// Decode one UTF-8 codepoint at s[i], advancing i; a malformed byte is taken as itself (one byte).
int next(const std::string& s, usize& i) {
    const auto c = static_cast<unsigned char>(s[i]);
    usize need = 0;
    int cp = c;
    if (c >= 0xF0 && c <= 0xF4) { need = 3; cp = c & 0x07; }
    else if (c >= 0xE0 && c <= 0xEF) { need = 2; cp = c & 0x0F; }
    else if (c >= 0xC2 && c <= 0xDF) { need = 1; cp = c & 0x1F; }
    if (need == 0 || i + need >= s.size()) { ++i; return c; }
    for (usize k = 1; k <= need; ++k) {
        const auto cc = static_cast<unsigned char>(s[i + k]);
        if ((cc & 0xC0) != 0x80) { ++i; return c; }
        cp = (cp << 6) | (cc & 0x3F);
    }
    i += need + 1;
    return cp;
}

void put(std::string& out, int cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

T type(int cp) {
    if (cp >= '0' && cp <= '9') return T::EN;
    if ((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z')) return T::L;
    if (cp == ' ' || cp == '\t') return T::WS;
    if (cp == '+' || cp == '-') return T::ES;
    if (cp == '#' || cp == '$' || cp == '%' || cp == 0xB0 || cp == 0xA2 || cp == 0xA3 || cp == 0xA5 || cp == 0x20AC)
        return T::ET;
    if (cp == ',' || cp == '.' || cp == ':' || cp == '/' || cp == 0xA0) return T::CS;
    if (cp < 0x80) return T::ON;  // other ASCII punctuation / symbols / controls
    // Hebrew: points and accents are marks, the rest letters.
    if ((cp >= 0x0591 && cp <= 0x05BD) || cp == 0x05BF || cp == 0x05C1 || cp == 0x05C2 || cp == 0x05C4 ||
        cp == 0x05C5 || cp == 0x05C7)
        return T::NSM;
    if (cp >= 0x0590 && cp <= 0x05FF) return T::R;
    // Arabic: digits, marks, letters.
    if ((cp >= 0x0660 && cp <= 0x0669) || cp == 0x066B || cp == 0x066C) return T::AN;
    if (cp >= 0x06F0 && cp <= 0x06F9) return T::EN;
    if ((cp >= 0x0610 && cp <= 0x061A) || (cp >= 0x064B && cp <= 0x065F) || cp == 0x0670 ||
        (cp >= 0x06D6 && cp <= 0x06DC) || (cp >= 0x06DF && cp <= 0x06E4) || cp == 0x06E7 || cp == 0x06E8 ||
        (cp >= 0x06EA && cp <= 0x06ED))
        return T::NSM;
    if (cp == 0x060C) return T::CS;  // Arabic comma
    if ((cp >= 0x0600 && cp <= 0x07BF) || (cp >= 0x0860 && cp <= 0x08FF) || (cp >= 0xFB50 && cp <= 0xFDFF) ||
        (cp >= 0xFE70 && cp <= 0xFEFF))
        return T::AL;
    if ((cp >= 0x07C0 && cp <= 0x085F) || (cp >= 0xFB1D && cp <= 0xFB4F) || (cp >= 0x10800 && cp <= 0x10FFF))
        return T::R;
    if (cp >= 0x0300 && cp <= 0x036F) return T::NSM;  // combining diacritics
    if ((cp >= 0x00A1 && cp <= 0x00BF) || cp == 0xD7 || cp == 0xF7 || (cp >= 0x2000 && cp <= 0x206F) ||
        (cp >= 0x2190 && cp <= 0x2BFF) || (cp >= 0x3000 && cp <= 0x303F) || (cp >= 0xFF01 && cp <= 0xFF0F))
        return T::ON;
    return T::L;  // Latin, Cyrillic, Greek, CJK, Thai, Devanagari, ... letters
}

bool strongRtl(T t) { return t == T::R || t == T::AL; }

int mirror(int cp) {
    switch (cp) {
        case '(': return ')';
        case ')': return '(';
        case '[': return ']';
        case ']': return '[';
        case '{': return '}';
        case '}': return '{';
        case '<': return '>';
        case '>': return '<';
        case 0xAB: return 0xBB;
        case 0xBB: return 0xAB;
        default: return cp;
    }
}

}  // namespace

bool hasRtl(const std::string& s) {
    for (usize i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) { ++i; continue; }
        if (strongRtl(type(next(s, i)))) return true;
    }
    return false;
}

bool paragraphRtl(const std::string& s) {
    for (usize i = 0; i < s.size();) {
        const T t = type(next(s, i));
        if (t == T::L) return false;
        if (strongRtl(t)) return true;
    }
    return false;
}

std::vector<Run> visualRuns(const std::string& line, int paraDir) {
    std::vector<Run> out;
    if (line.empty()) return out;
    std::vector<int> cps;
    std::vector<usize> at;  // byte offset of each codepoint (+ the end)
    for (usize i = 0; i < line.size();) {
        at.push_back(i);
        cps.push_back(next(line, i));
    }
    at.push_back(line.size());
    const usize n = cps.size();
    const int para = paraDir >= 0 ? (paraDir ? 1 : 0) : (paragraphRtl(line) ? 1 : 0);
    if (para == 0 && !hasRtl(line)) {
        out.push_back({0, line.size(), false});
        return out;
    }
    const T sos = para ? T::R : T::L;
    std::vector<T> t(n);
    for (usize k = 0; k < n; ++k) t[k] = type(cps[k]);
    // W1: a mark takes the type of the character before it.
    for (usize k = 0; k < n; ++k)
        if (t[k] == T::NSM) t[k] = k ? t[k - 1] : sos;
    // W2: a European number after Arabic letters is an Arabic number. W3: Arabic letters are R.
    T lastStrong = sos;
    for (usize k = 0; k < n; ++k) {
        if (t[k] == T::L || t[k] == T::R || t[k] == T::AL) lastStrong = t[k];
        else if (t[k] == T::EN && lastStrong == T::AL) t[k] = T::AN;
    }
    for (auto& x : t)
        if (x == T::AL) x = T::R;
    // W4: one separator between two numbers of a kind joins them.
    for (usize k = 1; k + 1 < n; ++k) {
        if (t[k] == T::ES && t[k - 1] == T::EN && t[k + 1] == T::EN) t[k] = T::EN;
        else if (t[k] == T::CS && t[k - 1] == T::EN && t[k + 1] == T::EN) t[k] = T::EN;
        else if (t[k] == T::CS && t[k - 1] == T::AN && t[k + 1] == T::AN) t[k] = T::AN;
    }
    // W5: terminators (%, $, ...) next to a European number are part of it.
    for (usize k = 0; k < n; ++k) {
        if (t[k] != T::ET) continue;
        usize e = k;
        while (e < n && t[e] == T::ET) ++e;
        if ((k > 0 && t[k - 1] == T::EN) || (e < n && t[e] == T::EN))
            for (usize j = k; j < e; ++j) t[j] = T::EN;
        k = e - 1;
    }
    // W6: the remaining separators / terminators are neutral.
    for (auto& x : t)
        if (x == T::ES || x == T::ET || x == T::CS) x = T::ON;
    // W7: a European number in left-to-right context is L.
    lastStrong = sos;
    for (usize k = 0; k < n; ++k) {
        if (t[k] == T::L || t[k] == T::R) lastStrong = t[k];
        else if (t[k] == T::EN && lastStrong == T::L) t[k] = T::L;
    }
    // N1 / N2: a run of neutrals between two of one direction takes it (numbers count as R), else the paragraph's.
    auto dirOf = [](T x) { return x == T::L ? 0 : 1; };
    for (usize k = 0; k < n; ++k) {
        if (t[k] != T::WS && t[k] != T::ON) continue;
        usize e = k;
        while (e < n && (t[e] == T::WS || t[e] == T::ON)) ++e;
        const int before = k ? dirOf(t[k - 1]) : para;
        const int after = e < n ? dirOf(t[e]) : para;
        const T res = (before == after) ? (before ? T::R : T::L) : (para ? T::R : T::L);
        for (usize j = k; j < e; ++j) t[j] = res;
        k = e - 1;
    }
    // I1 / I2: levels.
    std::vector<int> lv(n);
    for (usize k = 0; k < n; ++k) {
        if (para == 0) lv[k] = (t[k] == T::R) ? 1 : (t[k] == T::AN || t[k] == T::EN) ? 2 : 0;
        else lv[k] = (t[k] == T::L || t[k] == T::EN || t[k] == T::AN) ? 2 : 1;
    }
    // L1: whitespace at the end of the line goes back to the paragraph level.
    for (usize k = n; k-- > 0;) {
        if (cps[k] != ' ' && cps[k] != '\t') break;
        lv[k] = para;
    }
    // L2: from the highest level down to the lowest odd one, reverse every run at that level or above.
    std::vector<usize> v(n);
    for (usize k = 0; k < n; ++k) v[k] = k;
    const int hi = *std::max_element(lv.begin(), lv.end());
    int lo = *std::min_element(lv.begin(), lv.end());
    if (lo % 2 == 0) ++lo;
    for (int l = hi; l >= lo; --l)
        for (usize k = 0; k < n; ++k) {
            if (lv[v[k]] < l) continue;
            usize e = k;
            while (e < n && lv[v[e]] >= l) ++e;
            std::reverse(v.begin() + static_cast<isize>(k), v.begin() + static_cast<isize>(e));
            k = e - 1;
        }
    // Group the visual order into runs of one level whose characters are logically contiguous.
    for (usize k = 0; k < n;) {
        const int level = lv[v[k]];
        const bool rtl = level % 2 == 1;
        usize e = k + 1;
        while (e < n && lv[v[e]] == level && v[e] == (rtl ? v[e - 1] - 1 : v[e - 1] + 1)) ++e;
        const usize first = rtl ? v[e - 1] : v[k], last = rtl ? v[k] : v[e - 1];
        out.push_back({at[first], at[last + 1], rtl});
        k = e;
    }
    return out;
}

std::string reverseRtl(const std::string& run) {
    std::vector<int> cps;
    for (usize i = 0; i < run.size();) cps.push_back(next(run, i));
    std::string out;
    out.reserve(run.size());
    for (usize k = cps.size(); k-- > 0;) put(out, mirror(cps[k]));
    return out;
}

float caretX(const std::string& line, usize offset, const std::function<float(const std::string&)>& width) {
    const std::vector<Run> runs = visualRuns(line);
    if (runs.empty()) return 0.0f;
    offset = std::min(offset, line.size());
    // The character the caret follows (its byte offset), or the first one when the caret is at the start.
    usize ch = 0;
    if (offset > 0) {
        ch = offset - 1;
        while (ch > 0 && (static_cast<unsigned char>(line[ch]) & 0xC0) == 0x80) --ch;
    }
    float x = 0.0f;
    for (const Run& r : runs) {
        const float w = width(line.substr(r.begin, r.end - r.begin));
        if (ch >= r.begin && ch < r.end) {
            if (offset == 0) return r.rtl ? x + w : x;
            const float into = width(line.substr(r.begin, offset - r.begin));
            return r.rtl ? x + w - into : x + into;
        }
        x += w;
    }
    return x;
}

}  // namespace uaro::bidi
