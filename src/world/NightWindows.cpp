// The lit windows of the towns' houses. Ported from uaRO Graphics (ragnarok-graphics core/town_windows.cpp, MIT,
// (c) 2026 kwebmn), which marked them.
#include "world/NightWindows.hpp"

#include <algorithm>
#include <cstring>
#include <unordered_map>

#include "core/Log.hpp"
#include "resource/Cp949.hpp"
#include "resource/Grf.hpp"

namespace uaro::nightwin {
namespace {

struct Pane {
    int left = 0, top = 0, right = 0, bottom = 0;
    u8 tone = 0, brightest = 0;
    usize bits = 0;  // from here in Table::raw
};
struct Entry {
    int width = 0, height = 0;
    std::vector<Pane> panes;
};
struct Table {
    std::vector<u8> raw;
    std::unordered_map<std::string, Entry> entries;
};

Table read() {
    Table t;
    auto raw = zlibInflate(kPacked, static_cast<usize>(kPackedSize), static_cast<usize>(kRawSize));
    if (!raw || raw->size() != static_cast<usize>(kRawSize)) {
        log::warn("night windows: the table does not unpack");
        return t;
    }
    t.raw = std::move(*raw);
    usize at = 0;
    bool good = true;
    const auto byte = [&]() -> int {
        if (at >= t.raw.size()) {
            good = false;
            return 0;
        }
        return t.raw[at++];
    };
    const auto word = [&]() -> int {
        const int lo = byte();
        return lo | byte() << 8;
    };
    const int n = word();
    for (int i = 0; i < n && good; ++i) {
        std::string name(static_cast<usize>(byte()), '\0');
        for (char& c : name) c = static_cast<char>(byte());
        Entry e;
        e.width = word();
        e.height = word();
        const int panes = byte();
        for (int k = 0; k < panes && good; ++k) {
            Pane p;
            p.left = word(), p.top = word(), p.right = word(), p.bottom = word();
            p.tone = static_cast<u8>(byte());
            p.brightest = static_cast<u8>(byte());
            p.bits = at;
            if (p.right <= p.left || p.bottom <= p.top || p.right > e.width || p.bottom > e.height) {
                good = false;
                break;
            }
            at += (static_cast<usize>(p.right - p.left) * static_cast<usize>(p.bottom - p.top) + 7) / 8;
            if (at > t.raw.size()) good = false;
            e.panes.push_back(p);
        }
        if (good) t.entries.emplace(std::move(name), std::move(e));
    }
    if (!good || at != t.raw.size()) {
        log::warn("night windows: the table is damaged");
        return {};
    }
    return t;
}

const Table& table() {
    static const Table t = read();
    return t;
}

const Entry* find(std::string name) {
    for (char& c : name) c = c == '/' ? '\\' : c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    auto it = table().entries.find(name);
    if (it == table().entries.end() && std::any_of(name.begin(), name.end(), [](char c) { return (c & 0x80) != 0; }))
        it = table().entries.find(utf8ToCp949Portable(name));  // a pack with UTF-8 names
    return it == table().entries.end() ? nullptr : &it->second;
}

// one way of a box blur, r texels each side, outside the picture nothing
void blur(std::vector<f32>& a, int count, int step, int lines, int lineStep, int r) {
    std::vector<f32> in(static_cast<usize>(count));
    for (int l = 0; l < lines; ++l) {
        f32* row = a.data() + static_cast<usize>(l) * static_cast<usize>(lineStep);
        for (int i = 0; i < count; ++i) in[static_cast<usize>(i)] = row[static_cast<usize>(i) * static_cast<usize>(step)];
        f32 sum = 0.0f;
        for (int i = 0; i < std::min(r, count); ++i) sum += in[static_cast<usize>(i)];
        for (int i = 0; i < count; ++i) {
            if (i + r < count) sum += in[static_cast<usize>(i + r)];
            if (i - r - 1 >= 0) sum -= in[static_cast<usize>(i - r - 1)];
            row[static_cast<usize>(i) * static_cast<usize>(step)] = sum / static_cast<f32>(2 * r + 1);
        }
    }
}

}  // namespace

int count() { return static_cast<int>(table().entries.size()); }

bool has(const std::string& texture) { return !texture.empty() && find(texture) != nullptr; }

bool picture(const std::string& texture, Picture& out) {
    const Entry* const e = find(texture);
    if (!e) return false;
    const std::vector<u8>& bits = table().raw;
    const int w = e->width, h = e->height;
    const auto index = [](int x, int y, int width) { return static_cast<usize>(y) * static_cast<usize>(width) + static_cast<usize>(x); };
    std::vector<u8> px(index(0, h, w) * 4);
    for (usize i = 0; i < px.size(); i += 4) px[i + 3] = 128;
    // its light on the wall: worked out at a quarter of the size
    const int qw = (w + 3) / 4, qh = (h + 3) / 4;
    std::vector<f32> close(index(0, qh, qw), 0.0f);
    for (const Pane& p : e->panes) {
        for (int y = std::max(p.top - 3, 0); y < std::min(p.bottom + 3, h); ++y)  // past its edge too: filtered
            for (int x = std::max(p.left - 3, 0); x < std::min(p.right + 3, w); ++x) {
                u8* const c = &px[index(x, y, w) * 4];
                c[2] = p.tone ? 255 : 0;
                c[3] = p.brightest;
            }
        for (int y = p.top; y < p.bottom; ++y)
            for (int x = p.left; x < p.right; ++x) {
                const usize bit = index(x - p.left, y - p.top, p.right - p.left);
                if (!(bits[p.bits + bit / 8] >> (7 - bit % 8) & 1)) continue;
                px[index(x, y, w) * 4] = 255;
                close[index(x / 4, y / 4, qw)] += 1.0f / 16.0f;
            }
    }
    std::vector<f32> wide = close;
    for (int k = 0; k < 2; ++k) {
        blur(close, qw, 1, qh, qw, 1);
        blur(close, qh, qw, qw, 1, 1);
        blur(wide, qw, 1, qh, qw, 3);
        blur(wide, qh, qw, qw, 1, 3);
    }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const f32 fx = std::clamp((static_cast<f32>(x) - 1.5f) / 4.0f, 0.0f, static_cast<f32>(qw - 1));
            const f32 fy = std::clamp((static_cast<f32>(y) - 1.5f) / 4.0f, 0.0f, static_cast<f32>(qh - 1));
            const int x0 = static_cast<int>(fx), y0 = static_cast<int>(fy);
            const int x1 = std::min(x0 + 1, qw - 1), y1 = std::min(y0 + 1, qh - 1);
            const f32 ax = fx - static_cast<f32>(x0), ay = fy - static_cast<f32>(y0);
            const auto light = [&](int cx, int cy) { return close[index(cx, cy, qw)] * 0.45f + wide[index(cx, cy, qw)] * 0.55f; };
            const f32 v = (light(x0, y0) * (1.0f - ax) + light(x1, y0) * ax) * (1.0f - ay) +
                          (light(x0, y1) * (1.0f - ax) + light(x1, y1) * ax) * ay;
            px[index(x, y, w) * 4 + 1] = static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
        }
    out.width = w;
    out.height = h;
    out.levels = 1;
    out.rgba = std::move(px);
    usize from = 0;
    for (int lw = w, lh = h; lw > 1 || lh > 1; ++out.levels) {
        const int nw = std::max(lw / 2, 1), nh = std::max(lh / 2, 1);
        const usize to = out.rgba.size();
        out.rgba.resize(to + index(0, nh, nw) * 4);
        for (int y = 0; y < nh; ++y)
            for (int x = 0; x < nw; ++x) {
                const int x1 = std::min(x * 2 + 1, lw - 1), y1 = std::min(y * 2 + 1, lh - 1);
                for (usize c = 0; c < 4; ++c) {
                    const int sum = out.rgba[from + index(x * 2, y * 2, lw) * 4 + c] + out.rgba[from + index(x1, y * 2, lw) * 4 + c] +
                                    out.rgba[from + index(x * 2, y1, lw) * 4 + c] + out.rgba[from + index(x1, y1, lw) * 4 + c];
                    out.rgba[to + index(x, y, nw) * 4 + c] = static_cast<u8>((sum + 2) / 4);
                }
            }
        from = to;
        lw = nw;
        lh = nh;
    }
    return true;
}

}  // namespace uaro::nightwin
