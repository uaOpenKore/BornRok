#include "world/ClothSway.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <tuple>

namespace uaro {

bool isFlagModel(const std::string& file) {
    std::string n = file;
    for (char& c : n)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    static const char* const kWords[] = {
        "flag", "banner",
        "\xb1\xea\xb9\xdf", "\xea\xb9\x83\xeb\xb0\x9c",                          // 깃발, a flag
        "\xc8\xd6\xc0\xe5", "\xed\x9c\x98\xec\x9e\xa5",                          // 휘장, a hanging
        "\xb8\xb8\xb1\xb9\xb1\xe2", "\xeb\xa7\x8c\xea\xb5\xad\xea\xb8\xb0",      // 만국기, bunting
        "\xc7\xf6\xbc\xf6\xb8\xb7", "\xed\x98\x84\xec\x88\x98\xeb\xa7\x89",      // 현수막, a banner
    };
    for (const char* w : kWords)
        if (n.find(w) != std::string::npos) return true;
    return false;
}

void stillCloth(std::vector<ClothVertex>& verts) {
    for (ClothVertex& v : verts) v.abgr = 0x00808080u;
}

std::vector<ClothSheet> findCloth(const std::vector<ClothVertex>& verts, const std::vector<u32>& idx, f32 down) {
    std::vector<ClothSheet> out;
    const usize nt = idx.size() / 3;
    if (nt == 0) return out;
    // the pieces: triangles that share a corner
    std::vector<usize> parent(nt);
    std::iota(parent.begin(), parent.end(), usize{0});
    const auto find = [&](usize i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    std::map<std::tuple<i64, i64, i64>, usize> at;
    for (usize t = 0; t < nt; ++t)
        for (usize k = 0; k < 3; ++k) {
            const ClothVertex& v = verts[idx[t * 3 + k]];
            const auto key = std::make_tuple(std::llround(static_cast<f64>(v.x) * 50.0),
                                             std::llround(static_cast<f64>(v.y) * 50.0),
                                             std::llround(static_cast<f64>(v.z) * 50.0));
            const auto [it, fresh] = at.emplace(key, t);
            if (!fresh) parent[find(t)] = find(it->second);
        }
    std::map<usize, std::vector<usize>> pieces;
    for (usize t = 0; t < nt; ++t) pieces[find(t)].push_back(t);

    f32 largest = 0.0f;
    for (auto& [root, tris] : pieces) {
        if (tris.size() > 200) continue;
        // the way it faces: its largest triangle's; the sum of all says which side is out (a sheet drawn from both
        // sides has none)
        f32 best = 0.0f, n[3] = {0, 0, 0}, sum[3] = {0, 0, 0}, longest = 0.0f, total = 0.0f;
        for (const usize t : tris) {
            const ClothVertex &a = verts[idx[t * 3]], &b = verts[idx[t * 3 + 1]], &c = verts[idx[t * 3 + 2]];
            const f32 e1[3] = {b.x - a.x, b.y - a.y, b.z - a.z}, e2[3] = {c.x - a.x, c.y - a.y, c.z - a.z};
            const f32 cr[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2],
                               e1[0] * e2[1] - e1[1] * e2[0]};
            const f32 area = std::sqrt(cr[0] * cr[0] + cr[1] * cr[1] + cr[2] * cr[2]);
            longest = std::max({longest, std::hypot(e1[0], e1[1], e1[2]), std::hypot(e2[0], e2[1], e2[2]),
                                std::hypot(c.x - b.x, c.y - b.y, c.z - b.z)});
            sum[0] += a.nx * area, sum[1] += a.ny * area, sum[2] += a.nz * area;
            total += area;
            if (area > best) best = area, n[0] = cr[0] / area, n[1] = cr[1] / area, n[2] = cr[2] / area;
        }
        const f32 whole = std::hypot(sum[0], sum[1], sum[2]);
        if (whole > 0.7f * total)  // seen from one side: a cloth modelled with folds faces the mean way
            for (int i = 0; i < 3; ++i) n[i] = sum[i] / whole;
        const f32 level = std::hypot(n[0], n[2]);
        if (best <= 0.0f || level < 0.85f) continue;  // lies or leans: not hanging
        ClothSheet s;
        s.dirX = n[0] / level, s.dirZ = n[2] / level;
        if (s.dirX * sum[0] + s.dirZ * sum[2] < 0.0f) s.dirX = -s.dirX, s.dirZ = -s.dirZ;
        f32 lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};  // across, down, through
        for (const usize t : tris)
            for (usize k = 0; k < 3; ++k) {
                const ClothVertex& v = verts[idx[t * 3 + k]];
                const f32 q[3] = {v.x * -s.dirZ + v.z * s.dirX, v.y * down, v.x * n[0] + v.y * n[1] + v.z * n[2]};
                for (int i = 0; i < 3; ++i) lo[i] = std::min(lo[i], q[i]), hi[i] = std::max(hi[i], q[i]);
            }
        s.width = hi[0] - lo[0], s.height = hi[1] - lo[1];
        if (s.height <= 0.0f || hi[2] - lo[2] > 0.2f * std::min(s.width, s.height)) continue;  // a pole, a box
        if (std::min(s.width, s.height) < 0.12f * std::max(s.width, s.height)) continue;       // a rod, a rope
        s.top = lo[1] * down;
        s.longest = longest;
        s.tris = std::move(tris);
        largest = std::max(largest, s.width * s.height);
        out.push_back(std::move(s));
    }
    std::erase_if(out, [largest](const ClothSheet& s) { return s.width * s.height < 0.25f * largest; });  // fittings
    return out;
}

void swayCloth(std::vector<ClothVertex>& verts, std::vector<u32>& idx, const ClothSheet& sheet, f32 down) {
    if (sheet.height <= 0.0f) return;
    int cuts = 0;  // each halves the edges
    for (f32 e = sheet.longest; cuts < 4 && e > sheet.height / 7.0f; e *= 0.5f) ++cuts;
    while (cuts > 0 && (sheet.tris.size() << (2 * cuts)) > 2048) --cuts;
    const usize n = usize{1} << cuts;
    const auto pack = [](f32 v) { return static_cast<u32>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    const u32 way = pack(sheet.dirX * 0.5f + 0.5f) | (0x80u << 8) | (pack(sheet.dirZ * 0.5f + 0.5f) << 16);
    const f32 reach = std::min(0.2f * sheet.height, kSwayReach) / kSwayReach;
    std::vector<u32> grid;
    for (const usize t : sheet.tris) {
        const ClothVertex c[3] = {verts[idx[t * 3]], verts[idx[t * 3 + 1]], verts[idx[t * 3 + 2]]};
        grid.clear();
        for (usize i = 0; i <= n; ++i)  // rows from corner 0 to the edge 1-2
            for (usize j = 0; j <= i; ++j) {
                const f32 w1 = static_cast<f32>(i - j) / static_cast<f32>(n), w2 = static_cast<f32>(j) / static_cast<f32>(n);
                const f32 w0 = static_cast<f32>(n - i) / static_cast<f32>(n);
                ClothVertex v = c[0];
                const auto mix = [&](f32 ClothVertex::*m) { v.*m = c[0].*m * w0 + c[1].*m * w1 + c[2].*m * w2; };
                for (f32 ClothVertex::*m : {&ClothVertex::x, &ClothVertex::y, &ClothVertex::z, &ClothVertex::u,
                                            &ClothVertex::v, &ClothVertex::nx, &ClothVertex::ny, &ClothVertex::nz,
                                            &ClothVertex::tx, &ClothVertex::ty, &ClothVertex::tz})
                    mix(m);
                const f32 deep = std::clamp((v.y - sheet.top) * down / sheet.height, 0.0f, 1.0f);
                v.abgr = way | (pack(reach * deep * std::sqrt(deep)) << 24);
                grid.push_back(static_cast<u32>(verts.size()));
                verts.push_back(v);
            }
        bool first = true;
        const auto tri = [&](u32 a, u32 b, u32 d) {
            if (first) idx[t * 3] = a, idx[t * 3 + 1] = b, idx[t * 3 + 2] = d, first = false;
            else idx.insert(idx.end(), {a, b, d});
        };
        const auto g = [&](usize i, usize j) { return grid[i * (i + 1) / 2 + j]; };
        for (usize i = 0; i < n; ++i)
            for (usize j = 0; j <= i; ++j) {
                tri(g(i, j), g(i + 1, j), g(i + 1, j + 1));
                if (j < i) tri(g(i, j), g(i + 1, j + 1), g(i, j + 1));
            }
    }
}

int swayModel(std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<std::pair<u32, u32>>& batches, f32 down) {
    const std::vector<ClothSheet> sheets = findCloth(verts, idx, down);
    if (sheets.empty()) return 0;
    std::vector<u32> out;
    for (auto& [start, count] : batches) {
        std::vector<u32> part(idx.begin() + start, idx.begin() + start + count);
        for (const ClothSheet& s : sheets) {
            ClothSheet here = s;
            here.tris.clear();
            for (const usize t : s.tris)
                if (t * 3 >= start && t * 3 < static_cast<usize>(start) + count) here.tris.push_back(t - start / 3);
            if (!here.tris.empty()) swayCloth(verts, part, here, down);
        }
        start = static_cast<u32>(out.size());
        count = static_cast<u32>(part.size());
        out.insert(out.end(), part.begin(), part.end());
    }
    idx = std::move(out);
    return static_cast<int>(sheets.size());
}

f32 swayTime(double seconds) {
    constexpr double kLoop = 20.0 * 3.14159265358979323846;
    const double t = std::fmod(std::max(seconds, 0.0), kLoop);
    return static_cast<f32>(std::max(t, 0.001));
}

}  // namespace uaro
