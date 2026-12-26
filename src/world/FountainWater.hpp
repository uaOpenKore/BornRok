#pragma once
// The water of the towns' fountains: a painted texture on a model, not the map's water. Which triangles of which models
// are that water (S. 25.12: the fountains get a mirror like the moat).
#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "core/Types.hpp"

namespace uaro {

struct FountainRule {
    const char* model;   // data/model/ name, cp949, lower case
    const char* tex[2];  // the textures of its water
    f32 band;            // surfaces this far (model units, 1/10 cell) from the main one count too
    // The bowls higher up, each level a mirror of its own: the texture, how much of the surface is water (the rest is
    // its painted rim), and the band. tex null = no such level.
    struct Upper { const char* tex = nullptr; f32 inner = 1.0f, band = 0.3f; };
    Upper up[2] = {};
    // A level that is a ring of water painted together with its stone edges: how much of the ring's width is stone at the
    // outer and at the inner side.
    struct Rim { f32 out = 0.0f, in = 0.0f; };
    Rim rim[3] = {};
};
inline constexpr int kFountainLevels = 3;  // the water and two levels of upper bowls

inline const FountainRule* fountainRule(const std::string& modelFile) {
    static const FountainRule kRules[] = {
        {"\xb0\xd4\xc6\xe4\xb4\xcf\xbe\xc6\\\xba\xd0\xbc\xf6.rsm",
         {"\xbf\xdc\xba\xce\xbc\xd2\xc7\xb0\\dwd-6.bmp", ""}, 1.0f},  // Geffen
        {"\xb6\xf3\xc7\xef\\\xba\xd0\xbc\xf6.rsm",
         {"\xb1\xe2\xc5\xb8\xb8\xb6\xc0\xbb\\tru_wu3 copy.bmp", "\xb1\xe2\xc5\xb8\xb8\xb6\xc0\xbb\\tru_wu5 copy.bmp"}, 3.5f,
         {{"\xb1\xe2\xc5\xb8\xb8\xb6\xc0\xbb\\tru_wu3 copy.bmp", 1.0f, 1.4f},
          {"\xb1\xe2\xc5\xb8\xb8\xb6\xc0\xbb\\tru_wu1 copy.bmp"}}},  // Rachel: the pools, the four bowls, the one round the pillar
        {"\xb8\xae\xc8\xf7\xc5\xb8\xb8\xa3\xc1\xa8\\\xba\xd0\xbc\xf6\xb4\xeb.rsm",
         {"\xb1\xe2\xc5\xb8\xb8\xb6\xc0\xbb\\com_bun3 copy.bmp", ""}, 0.3f},  // Lighthalzen
        {"\xc7\xc1\xb7\xd0\xc5\xd7\xb6\xf3\\\xba\xd0\xbc\xf6\xb4\xeb.rsm",
         {"\xc7\xc1\xb7\xd0\xc5\xd7\xb6\xf3\\dong-d-3.bmp", ""}, 0.3f,
         {{"\xc7\xc1\xb7\xd0\xc5\xd7\xb6\xf3\\dong-land.bmp", 0.86f}}},  // Prontera (prt_gld, gon_fild01, ein_fild09...)
        {"\xc8\xd6\xb0\xd6\\\xc8\xd6\xb0\xd6_\xba\xd0\xbc\xf6""01.rsm",
         {"\xb1\xe2\xc5\xb8\xb8\xb6\xc0\xbb\\hu_bun02.bmp", ""}, 0.3f},  // Hugel, Dewata
        {"\xc0\xce\xb4\xf8""02\\\xc0\xce\xb4\xf8""02\xba\xd0\xbc\xf6\xb4\xeb.rsm",
         {"\xb3\xbb\xba\xce\xbc\xd2\xc7\xb0\\dg2_bosspond01_01.bmp", ""}, 0.3f,
         {{"\xb3\xbb\xba\xce\xbc\xd2\xc7\xb0\\dg2_bosspond01_01.bmp"}, {"\xb3\xbb\xba\xce\xbc\xd2\xc7\xb0\\dg2_bosspond01_01.bmp"}}},  // the second memorial dungeon
        {"oldcastle\\fountain.rsm",
         {"oldcastle\\oc_107.tga", ""}, 0.3f,
         {{"oldcastle\\oc_107.tga"}}},  // the old castle
        {"\xbf\xdc\xba\xce\xbc\xd2\xc7\xb0\\\xb5\xbf\xbb\xf3""01.rsm",
         {"\xb1\xe2\xc5\xb8\xb8\xb6\xc0\xbb\\dong-under copy.bmp", ""}, 0.3f,
         {{"\xb1\xe2\xc5\xb8\xb8\xb6\xc0\xbb\\dong-under copy.bmp"}},
         {{0.16f, 0.17f}, {0.18f, 0.12f}}},  // the statue under the iron arbour (prt_gld), S. 26.12
    };
    std::string f = modelFile;
    for (char& c : f) c = c == '/' ? '\\' : c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    for (const FountainRule& r : kRules)
        if (f == r.model) return &r;
    return nullptr;
}

inline bool fountainTexture(const FountainRule& r, const std::string& texName, int level = 0) {
    std::string t = texName;
    for (char& c : t) c = c == '/' ? '\\' : c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    if (t.empty()) return false;
    if (level > 0) return r.up[level - 1].tex && t == r.up[level - 1].tex;
    return t == r.tex[0] || t == r.tex[1];
}

// The stone edges of a ring taken off: its outer points moved in, its inner ones out, about the middle (cx, cz).
template <class V>
void fountainRim(std::vector<V>& ring, f32 cx, f32 cz, const FountainRule::Rim& rim) {
    if (ring.empty() || (rim.out <= 0.0f && rim.in <= 0.0f)) return;
    f32 lo = 1e30f, hi = 0.0f;
    for (const V& v : ring) {
        const f32 d = std::hypot(v.x - cx, v.z - cz);
        lo = std::min(lo, d), hi = std::max(hi, d);
    }
    for (V& v : ring) {
        const f32 d = std::hypot(v.x - cx, v.z - cz);
        if (d < 1e-4f) continue;
        const f32 k = (d > (lo + hi) * 0.5f ? d - rim.out * (hi - lo) : d + rim.in * (hi - lo)) / d;
        v.x = cx + (v.x - cx) * k, v.z = cz + (v.z - cz) * k;
    }
}

// The level triangles among `cand` (vertex indices, three each) at the height that has the most area, and those within
// `band` of it. V: a vertex with x, y, z. `y` gets the surface's height; empty = none. `below`: only those with a
// smaller y (a model's y points down: higher up). `above`: a band for the higher side alone.
template <class V>
std::vector<u32> fountainSurface(const std::vector<V>& verts, const std::vector<u32>& cand, f32 band, f32& y,
                                 f32 below = 1e30f, f32 above = 1e30f) {
    struct Tri { f32 y, area; u32 at; };
    std::vector<Tri> level;
    for (usize i = 0; i + 2 < cand.size(); i += 3) {
        const V &a = verts[cand[i]], &b = verts[cand[i + 1]], &c = verts[cand[i + 2]];
        const f32 ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z, wx = c.x - a.x, wy = c.y - a.y, wz = c.z - a.z;
        const f32 nx = uy * wz - uz * wy, ny = uz * wx - ux * wz, nz = ux * wy - uy * wx;
        const f32 len = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (len < 1e-4f || std::fabs(ny) < 0.97f * len || (a.y + b.y + c.y) / 3.0f >= below) continue;
        level.push_back({(a.y + b.y + c.y) / 3.0f, len * 0.5f, static_cast<u32>(i)});
    }
    f32 best = 0.0f;
    for (const Tri& t : level) {
        f32 sum = 0.0f;
        for (const Tri& o : level)
            if (std::fabs(o.y - t.y) < 0.2f) sum += o.area;
        if (sum > best) best = sum, y = t.y;
    }
    std::vector<u32> out;
    for (const Tri& t : level)
        if (t.y - y <= band && y - t.y <= std::min(band, above)) out.insert(out.end(), {cand[t.at], cand[t.at + 1], cand[t.at + 2]});
    return out;
}

}  // namespace uaro
