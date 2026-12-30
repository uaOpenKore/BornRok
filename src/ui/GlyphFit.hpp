#pragma once
// One-pixel strokes for the UI font (S. 2026-12-30: "буквы постройнее, толщина линий в 1 px").
// stb_truetype has no hinting: a 1.3 px stem at a fractional position smears over two or three pixel columns. Two
// steps, both on the outline, before it is rasterized:
//   1. weight: the outline is interpolated between the Thin and the Regular instance of the same variable font
//      (their points correspond one to one), so that a stem is `strokePx` wide at this size; diagonals and curves
//      get the same weight;
//   2. grid fit: on each axis the stems and the flat extrema (baseline, x-height, cap height) move to whole pixels
//      and everything between them follows linearly.
// The advances are not touched, so every width and layout stays as it was. No renderer code here.
#include <algorithm>
#include <cmath>
#include <vector>

#ifndef __STB_INCLUDE_STB_TRUETYPE_H__  // its implementation part has no guard: never include it twice
#include "third_party/stb_truetype.h"
#endif

namespace uaro::glyphfit {

struct Edge {
    float pos;  // pixels
    float len;  // how much outline runs along it
    int dir;    // +1 / -1: the way the outline runs, i.e. which side the ink is on
};
struct Knot { float from, to; };

// Stem width of the face in font units: the upper stem of 'l' (a plain bar in Noto Sans).
inline float stemUnits(const stbtt_fontinfo* f) {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    if (!stbtt_GetCodepointBox(f, 'l', &x0, &y0, &x1, &y1)) return 0.0f;
    return static_cast<float>(x1 - x0);
}

// The stroke for a size, in whole pixels: 1 for ordinary text, 2 from a font height of 35 px (headings, 4K).
inline float strokeFor(float regularStemPx) { return std::max(1.0f, std::round(regularStemPx * 0.68f)); }

// The same for text with an outline: coloured letters inside a black ring need more body, 2 pixels from about 27 px.
inline float strokeForOutlined(float regularStemPx) { return std::max(1.0f, std::round(regularStemPx * 0.9f)); }

struct Pt { float x, y, cx, cy; int type; };

inline void addEdge(std::vector<Edge>& edges, float pos, float len, int dir) {
    for (Edge& e : edges)
        if (e.dir == dir && std::fabs(e.pos - pos) < 0.12f) {
            e.pos = (e.pos * e.len + pos * len) / (e.len + len);
            e.len += len;
            return;
        }
    edges.push_back({pos, len, dir});
}

// Collect the edges across one axis: straight runs along the other axis, and curve ends whose tangent runs along it.
inline std::vector<Edge> findEdges(const std::vector<Pt>& p, bool xAxis) {
    std::vector<Edge> edges;
    float px = 0, py = 0;
    const auto seg = [&](float ax, float ay, float bx, float by, float minLen) {
        const float along = xAxis ? by - ay : bx - ax, across = xAxis ? bx - ax : by - ay;
        if (std::fabs(along) < minLen || std::fabs(across) > std::fabs(along) * 0.06f) return;
        addEdge(edges, xAxis ? (ax + bx) * 0.5f : (ay + by) * 0.5f, std::fabs(along), along > 0 ? 1 : -1);
    };
    for (const Pt& v : p) {
        if (v.type == STBTT_vline) {
            seg(px, py, v.x, v.y, 0.8f);
        } else if (v.type == STBTT_vcurve) {
            seg(px, py, v.cx, v.cy, 0.35f);
            seg(v.cx, v.cy, v.x, v.y, 0.35f);
        }
        px = v.x;
        py = v.y;
    }
    std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) { return a.pos < b.pos; });
    return edges;
}

// Stems (an opening and a closing edge about one stroke apart) snapped to whole pixels, as a monotone map.
// `openDir`: the direction of the edge that has the ink on its greater side.
inline std::vector<Knot> fitAxis(const std::vector<Edge>& edges, int openDir, float strokePx) {
    struct Stem { float a, b, len; };
    std::vector<Stem> stems;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        if (edges[i].dir != openDir) continue;
        for (std::size_t j = i + 1; j < edges.size(); ++j) {
            if (edges[j].dir == openDir) continue;
            const float w = edges[j].pos - edges[i].pos;
            if (w > strokePx * 1.6f) break;
            if (w < strokePx * 0.45f) continue;
            stems.push_back({edges[i].pos, edges[j].pos, std::min(edges[i].len, edges[j].len)});
            break;
        }
    }
    // Overlapping candidates: the longer one stays.
    std::vector<Stem> keep;
    for (const Stem& s : stems) {
        if (!keep.empty() && s.a < keep.back().b + 0.05f) {
            if (s.len > keep.back().len) keep.back() = s;
            continue;
        }
        keep.push_back(s);
    }
    std::vector<Knot> knots;
    float lastEnd = -1e9f;
    for (const Stem& s : keep) {
        float at = std::round((s.a + s.b - strokePx) * 0.5f);
        if (at < lastEnd + 1.0f) at = lastEnd + 1.0f;  // a clear pixel between two strokes
        knots.push_back({s.a, at});
        knots.push_back({s.b, at + strokePx});
        lastEnd = at + strokePx;
    }
    return knots;
}

inline float mapThrough(const std::vector<Knot>& k, float v) {
    if (k.empty()) return v;
    if (v <= k.front().from) return v + (k.front().to - k.front().from);
    if (v >= k.back().from) return v + (k.back().to - k.back().from);
    for (std::size_t i = 1; i < k.size(); ++i)
        if (v <= k[i].from) {
            const float d = k[i].from - k[i - 1].from;
            return d > 1e-4f ? k[i - 1].to + (v - k[i - 1].from) * (k[i].to - k[i - 1].to) / d : k[i].to;
        }
    return v;
}

struct Bitmap { int w = 0, h = 0, xoff = 0, yoff = 0; std::vector<unsigned char> a; };

// Rasterize `glyph` of the Regular face at `scale` with strokes of whole pixels. False if the two faces do not
// match for it (or it has no outline): the caller draws it the ordinary way.
inline bool raster(const stbtt_fontinfo* regular, const stbtt_fontinfo* thin, int glyph, float scale, Bitmap& out,
                   bool outlined = false) {
    const float wr = stemUnits(regular), wt = stemUnits(thin);
    if (wr <= wt || wt <= 0.0f || regular->numGlyphs != thin->numGlyphs) return false;
    const float stroke = outlined ? strokeForOutlined(wr * scale) : strokeFor(wr * scale);
    const float t = std::clamp((stroke / scale - wt) / (wr - wt), 0.0f, 1.0f);
    stbtt_vertex* vr = nullptr;
    stbtt_vertex* vt = nullptr;
    const int nr = stbtt_GetGlyphShape(regular, glyph, &vr);
    const int nt = stbtt_GetGlyphShape(thin, glyph, &vt);
    bool ok = nr > 0 && nr == nt;
    for (int i = 0; ok && i < nr; ++i) ok = vr[i].type == vt[i].type && vr[i].type != STBTT_vcubic;
    std::vector<Pt> p;
    if (ok) {
        // The pen keeps the Regular advance: the lighter glyph, a little narrower or wider, is centred in it.
        int ar = 0, at = 0, lsb = 0;
        stbtt_GetGlyphHMetrics(regular, glyph, &ar, &lsb);
        stbtt_GetGlyphHMetrics(thin, glyph, &at, &lsb);
        const float dx = static_cast<float>(ar - at) * (1.0f - t) * 0.5f * scale;
        const auto mix = [&](short a, short b) { return (b + (a - b) * t) * scale; };
        p.reserve(static_cast<std::size_t>(nr));
        for (int i = 0; i < nr; ++i)
            p.push_back({mix(vr[i].x, vt[i].x) + dx, mix(vr[i].y, vt[i].y), mix(vr[i].cx, vt[i].cx) + dx,
                         mix(vr[i].cy, vt[i].cy), vr[i].type});
    }
    if (vr) stbtt_FreeShape(regular, vr);
    if (vt) stbtt_FreeShape(thin, vt);
    if (!ok) return false;

    // TrueType outer contours run clockwise (y up): up along the left side of the ink, leftwards along its bottom.
    const std::vector<Knot> kx = fitAxis(findEdges(p, true), 1, stroke);
    const std::vector<Knot> ky = fitAxis(findEdges(p, false), -1, stroke);
    // stb's vertices are 16-bit integers: 64 steps a pixel keep the fitted positions exact.
    constexpr float kSub = 64.0f;
    const auto fix = [&](float v) { return static_cast<short>(std::lround(std::clamp(v * kSub, -32000.0f, 32000.0f))); };
    std::vector<stbtt_vertex> v(p.size());
    float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const float x = mapThrough(kx, p[i].x), y = mapThrough(ky, p[i].y);
        const bool curve = p[i].type == STBTT_vcurve;
        const float cx = curve ? mapThrough(kx, p[i].cx) : x, cy = curve ? mapThrough(ky, p[i].cy) : y;
        minX = std::min({minX, x, cx}); maxX = std::max({maxX, x, cx});
        minY = std::min({minY, y, cy}); maxY = std::max({maxY, y, cy});
        v[i] = stbtt_vertex{};
        v[i].x = fix(x); v[i].y = fix(y); v[i].cx = fix(cx); v[i].cy = fix(cy);
        v[i].type = static_cast<unsigned char>(p[i].type);
    }
    const int ix0 = static_cast<int>(std::floor(minX + 0.01f)), ix1 = static_cast<int>(std::ceil(maxX - 0.01f));
    const int iy0 = static_cast<int>(std::floor(-maxY + 0.01f)), iy1 = static_cast<int>(std::ceil(-minY - 0.01f));
    out.w = ix1 - ix0;
    out.h = iy1 - iy0;
    if (out.w <= 0 || out.h <= 0 || out.w > 512 || out.h > 512) return false;
    out.xoff = ix0;
    out.yoff = iy0;
    out.a.assign(static_cast<std::size_t>(out.w) * static_cast<std::size_t>(out.h), 0);
    stbtt__bitmap bm;
    bm.w = out.w;
    bm.h = out.h;
    bm.stride = out.w;
    bm.pixels = out.a.data();
    stbtt_Rasterize(&bm, 0.35f, v.data(), static_cast<int>(v.size()), 1.0f / kSub, 1.0f / kSub, 0.0f, 0.0f, ix0, iy0,
                    1, nullptr);
    // Strokes that cannot sit on the grid (curves, diagonals) are spread over two pixels: lift them a little, so
    // they look as dark as the straight ones. Inside a black ring what is missing turns black: lift them more.
    const float lift = outlined ? 1.9f : 1.25f;
    for (unsigned char& c : out.a) c = static_cast<unsigned char>(std::min(255.0f, static_cast<float>(c) * lift + 0.5f));
    return true;
}

// The glyph with everything around it one pixel wide (corners too), hard-edged: drawn under the glyph it is a clean
// one-pixel outline. A pixel that is barely inked grows none, or the ring would be two pixels wide on curves.
inline Bitmap ring(const unsigned char* a, int w, int h, int xoff, int yoff) {
    Bitmap r;
    r.w = w + 2;
    r.h = h + 2;
    r.xoff = xoff - 1;
    r.yoff = yoff - 1;
    r.a.assign(static_cast<std::size_t>(r.w) * static_cast<std::size_t>(r.h), 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float c = static_cast<float>(a[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)]) / 255.0f;
            const auto v = static_cast<unsigned char>(std::clamp((c - 0.4f) / 0.2f, 0.0f, 1.0f) * 255.0f + 0.5f);
            if (v == 0) continue;
            for (int dy = 0; dy <= 2; ++dy)
                for (int dx = 0; dx <= 2; ++dx) {
                    unsigned char& o = r.a[static_cast<std::size_t>(y + dy) * static_cast<std::size_t>(r.w) + static_cast<std::size_t>(x + dx)];
                    o = std::max(o, v);
                }
        }
    return r;
}

}  // namespace uaro::glyphfit
