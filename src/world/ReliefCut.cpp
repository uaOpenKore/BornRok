#include "world/ReliefCut.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <unordered_map>

#include "core/math/Math.hpp"

namespace uaro {
namespace {

Vec3 posOf(const ClothVertex& v) { return {v.x, v.y, v.z}; }
f32 dot3(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

struct Tri {
    u32 a, b, c;
    u32 batch;
    Vec3 n;      // of the plane, to the side the model's normals look
    f32 depth;   // how deep it may go
};

// How far from the middle of `t`, going in, the model's other side is (or `far`).
f32 thickness(const std::vector<ClothVertex>& verts, const std::vector<Tri>& tris, usize t, f32 far) {
    const Tri& me = tris[t];
    const Vec3 o = (posOf(verts[me.a]) + posOf(verts[me.b]) + posOf(verts[me.c])) * (1.0f / 3.0f);
    const Vec3 d = me.n * -1.0f;
    f32 best = far;
    for (usize i = 0; i < tris.size(); ++i) {
        const Tri& q = tris[i];
        const f32 nd = dot3(q.n, d);
        if (i == t || std::fabs(nd) < 0.5f) continue;
        const Vec3 a = posOf(verts[q.a]), b = posOf(verts[q.b]), c = posOf(verts[q.c]);
        const f32 s = dot3(a - o, q.n) / nd;
        if (s < -1e-3f || s >= best) continue;
        if (s < 1e-3f && nd < 0.0f) continue;  // the same plane, the same way: a neighbour
        const Vec3 p = o + d * s;
        const f32 u = dot3(cross(b - a, p - a), q.n), v = dot3(cross(c - b, p - b), q.n), w = dot3(cross(a - c, p - c), q.n);
        if ((u >= 0.0f && v >= 0.0f && w >= 0.0f) || (u <= 0.0f && v <= 0.0f && w <= 0.0f)) best = std::max(0.0f, s);
    }
    return best;
}

bool onSegment(const Vec3& p, const Vec3& a, const Vec3& b, f32 off) {
    const Vec3 d = b - a, q = p - a;
    const f32 l = dot3(d, d), s = l > 0.0f ? std::clamp(dot3(q, d) / l, 0.0f, 1.0f) : 0.0f;
    const Vec3 r = q - d * s;
    return dot3(r, r) <= off * off;
}

struct Key {
    i32 x, y, z;
    bool operator==(const Key&) const = default;
};
struct KeyHash {
    usize operator()(const Key& k) const {
        return static_cast<usize>((static_cast<u64>(static_cast<u32>(k.x)) * 73856093u) ^
                                  (static_cast<u64>(static_cast<u32>(k.y)) * 19349663u) ^
                                  (static_cast<u64>(static_cast<u32>(k.z)) * 83492791u));
    }
};
Key keyOf(const Vec3& p) {
    const auto q = [](f32 v) { return static_cast<i32>(std::lround(v * 64.0f)); };
    return {q(p.x), q(p.y), q(p.z)};
}

struct EdgeKey {
    Key a, b;
    EdgeKey(const Key& p, const Key& q) : a(p), b(q) {
        if (std::tie(b.x, b.y, b.z) < std::tie(a.x, a.y, a.z)) std::swap(a, b);
    }
    bool operator==(const EdgeKey&) const = default;
};
struct EdgeHash {
    usize operator()(const EdgeKey& k) const { return KeyHash{}(k.a) * 31u + KeyHash{}(k.b); }
};

// What moves the points at one place: each plane meeting there and how deep its texture is.
struct Place {
    struct Side {
        Vec3 n;
        f32 sum = 0.0f, limit = 0.0f;
        u32 count = 0;
        bool rim = false;  // not a plane: the way out past a roof's free edge
    };
    std::vector<Side> sides;
    bool still = false;
};

// Edges that touch another triangle's edge without being the same edge (the long side of one along the short sides of
// others): they are not cut alike, so they stay where they are.
std::vector<std::pair<Vec3, Vec3>> looseJoints(const std::vector<ClothVertex>& verts, const std::vector<Tri>& tris) {
    struct Edge {
        Vec3 a, b;
        u32 count = 0;
    };
    std::vector<Edge> edges;
    std::unordered_map<Key, std::vector<u32>, KeyHash> at;  // by the edge's middle
    for (const Tri& t : tris) {
        const u32 c[3] = {t.a, t.b, t.c};
        for (int k = 0; k < 3; ++k) {
            const Vec3 a = posOf(verts[c[k]]), b = posOf(verts[c[(k + 1) % 3]]);
            std::vector<u32>& same = at[keyOf((a + b) * 0.5f)];
            bool found = false;
            for (const u32 e : same) {
                const Key x = keyOf(edges[e].a), y = keyOf(edges[e].b), p = keyOf(a), q = keyOf(b);
                if ((x == p && y == q) || (x == q && y == p)) ++edges[e].count, found = true;
            }
            if (found) continue;
            same.push_back(static_cast<u32>(edges.size()));
            edges.push_back({a, b, 1});
        }
    }
    std::vector<Edge> open;
    for (const Edge& e : edges)
        if (e.count == 1) open.push_back(e);
    std::vector<std::pair<Vec3, Vec3>> out;
    for (usize i = 0; i < open.size(); ++i)
        for (usize j = 0; j < open.size(); ++j) {
            if (i == j) continue;
            const Edge &p = open[i], &q = open[j];
            const Vec3 d = p.b - p.a, e = q.b - q.a;
            const f32 along = dot3(d, e);
            if (along * along < 0.99f * dot3(d, d) * dot3(e, e)) continue;
            const Vec3 m = (p.a + p.b) * 0.5f, n = (q.a + q.b) * 0.5f;
            if (onSegment(m, q.a, q.b, 0.05f) || onSegment(n, p.a, p.b, 0.05f)) {
                out.emplace_back(p.a, p.b);
                break;
            }
        }
    return out;
}

}  // namespace

bool cutRelief(std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<std::pair<u32, u32>>& batches,
               const ReliefCut& cut, const std::function<f32(usize, f32, f32)>& height) {
    std::vector<char> cuts(batches.size(), 0);
    std::vector<Tri> tris;
    f32 area = 0.0f;
    for (usize b = 0; b < batches.size(); ++b) {
        cuts[b] = height(b, 0.5f, 0.5f) >= 0.0f;
        for (u32 i = batches[b].first; i + 2 < batches[b].first + batches[b].second; i += 3) {
            Tri t{idx[i], idx[i + 1], idx[i + 2], static_cast<u32>(b), {}, cuts[b] ? cut.depth : 0.0f};
            const Vec3 n = cross(posOf(verts[t.b]) - posOf(verts[t.a]), posOf(verts[t.c]) - posOf(verts[t.a]));
            const f32 len = std::sqrt(dot3(n, n));
            if (len < 1e-6f) t.depth = 0.0f, t.n = {0, 1, 0};
            else t.n = n * (1.0f / len);
            const ClothVertex& v = verts[t.a];
            if (dot3(t.n, {v.nx, v.ny, v.nz}) < 0.0f) t.n = t.n * -1.0f;
            if (t.n.y * cut.down > 0.7f) t.depth = 0.0f;  // an underside (RSM: y down): unseen, and the walls stay on the ground
            else if (t.n.y * cut.down > -0.3f) t.depth *= 0.55f;  // a wall: planks and windows, not tiles
            if (cuts[b]) area += 0.5f * len;
            tris.push_back(t);
        }
    }
    if (area <= 0.0f || tris.size() > 6000) return false;
    // thin things (a sign, a shutter) keep most of their body
    {
        std::vector<f32> d(tris.size());
        for (usize t = 0; t < tris.size(); ++t)
            d[t] = tris[t].depth > 0.0f ? std::min(tris[t].depth, 0.3f * thickness(verts, tris, t, cut.depth * 4.0f)) : 0.0f;
        for (usize t = 0; t < tris.size(); ++t) tris[t].depth = d[t];
    }
    const std::vector<std::pair<Vec3, Vec3>> joints = looseJoints(verts, tris);
    // the triangles come out at about 0.3 edge^2 each
    const f32 edge = std::max(cut.edge, std::sqrt(area / (0.3f * static_cast<f32>(cut.maxTriangles))));

    if (edge > cut.edge * 2.0f) return false;  // too coarse to show a tile

    // Every edge longer than `edge` is halved, on both its sides, until none is left.
    std::unordered_map<u64, u32> middles;
    const auto middle = [&](u32 a, u32 b) {
        const u64 key = (static_cast<u64>(std::min(a, b)) << 32) | std::max(a, b);
        if (const auto it = middles.find(key); it != middles.end()) return it->second;
        const ClothVertex p = verts[a], q = verts[b];
        ClothVertex m = p;
        const auto mid = [](f32 x, f32 y) { return 0.5f * (x + y); };
        m.x = mid(p.x, q.x), m.y = mid(p.y, q.y), m.z = mid(p.z, q.z);
        m.u = mid(p.u, q.u), m.v = mid(p.v, q.v);
        m.nx = mid(p.nx, q.nx), m.ny = mid(p.ny, q.ny), m.nz = mid(p.nz, q.nz);
        m.tx = mid(p.tx, q.tx), m.ty = mid(p.ty, q.ty), m.tz = mid(p.tz, q.tz);
        verts.push_back(m);
        const u32 at = static_cast<u32>(verts.size() - 1);
        middles.emplace(key, at);
        return at;
    };
    const auto longer = [&](u32 a, u32 b) {
        const Vec3 d = posOf(verts[a]) - posOf(verts[b]);
        return dot3(d, d) > edge * edge * 1.0001f;
    };
    std::vector<Tri> done, work;
    for (const Tri& first : tris) {
        work.assign(1, first);
        while (!work.empty()) {
            const Tri t = work.back();
            work.pop_back();
            const auto part = [&](u32 a, u32 b, u32 c) { work.push_back({a, b, c, t.batch, t.n, t.depth}); };
            u32 a = t.a, b = t.b, c = t.c;
            bool ab = longer(a, b), bc = longer(b, c), ca = longer(c, a);
            const int n = ab + bc + ca;
            if (n == 0) {
                done.push_back(t);
            } else if (n == 3) {
                const u32 x = middle(a, b), y = middle(b, c), z = middle(c, a);
                part(a, x, z), part(x, b, y), part(z, y, c), part(x, y, z);
            } else {
                while (!ab || ca) {  // turned until ab is cut and ca is not
                    const u32 k = a;
                    a = b, b = c, c = k;
                    const bool o = ab;
                    ab = bc, bc = ca, ca = o;
                }
                const u32 x = middle(a, b);
                if (n == 1) {
                    part(a, x, c), part(x, b, c);
                } else {
                    const u32 y = middle(b, c);
                    part(x, b, y), part(a, x, y), part(a, y, c);
                }
            }
        }
    }

    std::unordered_map<Key, Place, KeyHash> places;
    places.reserve(done.size());
    // A roof's free edge (the eaves, the gable): no other triangle goes on there (S. 26.12 «я про крыши тоже имел ввиду»)
    struct Edge {
        u32 tri;
        u8 side;
        u32 count;
    };
    std::unordered_map<EdgeKey, Edge, EdgeHash> edges;
    if (cut.rim > 0.0f) {
        edges.reserve(done.size() * 2);
        for (usize i = 0; i < done.size(); ++i) {
            const u32 c[3] = {done[i].a, done[i].b, done[i].c};
            for (u8 k = 0; k < 3; ++k) {
                const auto [it, fresh] = edges.try_emplace(EdgeKey(keyOf(posOf(verts[c[k]])), keyOf(posOf(verts[c[(k + 1) % 3]]))),
                                                           Edge{static_cast<u32>(i), k, 0});
                ++it->second.count;
            }
        }
    }
    for (const Tri& t : done) {
        // What a point gets is the mean round it, weighed by the distance: what is finer than the mesh (a window's bars)
        // would come out as teeth.
        const u32 corner[3] = {t.a, t.b, t.c};
        f32 deep[3] = {0, 0, 0};
        if (t.depth > 0.0f) {
            constexpr int kSteps = 4;
            f32 weight = 0.0f;
            for (int j = 0; j <= kSteps; ++j)
                for (int k = 0; j + k <= kSteps; ++k) {
                    const f32 w[3] = {static_cast<f32>(j) / kSteps, static_cast<f32>(k) / kSteps,
                                      static_cast<f32>(kSteps - j - k) / kSteps};
                    f32 u = 0.0f, v = 0.0f;
                    for (int c = 0; c < 3; ++c) u += w[c] * verts[corner[c]].u, v += w[c] * verts[corner[c]].v;
                    const f32 d = 1.0f - std::clamp(height(t.batch, u, v), 0.0f, 1.0f);
                    for (int c = 0; c < 3; ++c) deep[c] += w[c] * d;
                    weight += w[0];
                }
            for (f32& d : deep) d /= weight;
        }
        for (int c = 0; c < 3; ++c) {
            const ClothVertex& v = verts[corner[c]];
            Place& p = places[keyOf(posOf(v))];
            Place::Side* side = nullptr;
            for (Place::Side& s : p.sides) {
                if (s.rim) continue;
                const f32 same = dot3(s.n, t.n);
                if (same > 0.85f) side = &s;
                if (same < -0.7f) p.still = true;  // both sides of a sheet
            }
            if (!side) {
                p.sides.push_back({t.n, 0.0f, t.depth, 0});
                side = &p.sides.back();
            }
            side->sum += deep[c];
            side->limit = std::min(side->limit, t.depth);
            ++side->count;
        }
    }
    for (const auto& [key, e] : edges) {
        const Tri& t = done[e.tri];
        if (e.count != 1 || t.depth <= 0.0f || t.n.y * cut.down > -0.3f) continue;
        const u32 c[3] = {t.a, t.b, t.c};
        const Vec3 a = posOf(verts[c[e.side]]), b = posOf(verts[c[(e.side + 1) % 3]]), in = posOf(verts[c[(e.side + 2) % 3]]);
        Vec3 n = cross(b - a, t.n);
        const f32 len = std::sqrt(dot3(n, n));
        if (len < 1e-6f) continue;
        n = n * ((dot3(in - a, n) > 0.0f ? -1.0f : 1.0f) / len);
        for (const Key& at : {key.a, key.b}) {
            Place& p = places[at];
            Place::Side* side = nullptr;
            f32 deep = 0.0f, limit = t.depth;  // as deep as the roof is there
            for (Place::Side& s : p.sides) {
                if (s.rim && dot3(s.n, n) > 0.85f) side = &s;
                if (!s.rim && dot3(s.n, t.n) > 0.85f) deep = s.sum / static_cast<f32>(s.count), limit = std::min(limit, s.limit);
            }
            if (!side) p.sides.push_back({n, deep, limit, 1, true});
        }
    }
    if (!joints.empty())
        for (const Tri& t : done)
            for (const u32 i : {t.a, t.b, t.c}) {
                const Vec3 v = posOf(verts[i]);
                Place& p = places[keyOf(v)];
                for (usize j = 0; j < joints.size() && !p.still; ++j) p.still = onSegment(v, joints[j].first, joints[j].second, 0.05f);
            }
    std::vector<char> moved(verts.size(), 0);
    for (const Tri& t : done)
        for (const u32 i : {t.a, t.b, t.c}) {
            if (moved[i]) continue;
            moved[i] = 1;
            verts[i].abgr = 0x00808080u;
            const Place& p = places[keyOf(posOf(verts[i]))];
            if (p.still) continue;
            // An edge (a house's corner, a ridge): 70 % of its relief goes in, 30 % stands out (S. 26.12), so its outline is
            // rough and no thinner than the house was.
            const bool corner = p.sides.size() > 1;
            const f32 part = corner ? cut.corner : 1.0f, out = corner ? cut.standOut : 0.0f;
            Vec3 d{0, 0, 0};
            for (int round = 0; round < 6; ++round)  // the point that lies as deep as each of the planes wants
                for (const Place::Side& s : p.sides) {
                    if (s.rim) {  // only outwards: a wall may stand right below the edge
                        d = d + s.n * ((1.0f - s.sum) * s.limit * cut.rim - dot3(d, s.n));
                        continue;
                    }
                    d = d - s.n * ((s.sum / static_cast<f32>(s.count) - out) * s.limit * part + dot3(d, s.n));
                }
            const f32 len = std::sqrt(dot3(d, d));
            const f32 most = std::min(2.0f * cut.depth, kCutReach);
            if (len > most) d = d * (most / len);
            if (len < 0.01f) continue;
            const auto pack = [](f32 v) { return static_cast<u32>(std::lround((v / kCutReach * 0.5f + 0.5f) * 255.0f)); };
            verts[i].abgr = 0xff000000u | (pack(d.z) << 16) | (pack(d.y) << 8) | pack(d.x);
        }

    std::vector<u32> out;
    out.reserve(done.size() * 3);
    usize k = 0;
    for (usize b = 0; b < batches.size(); ++b) {  // `done` keeps the batches' order
        const u32 start = static_cast<u32>(out.size());
        for (; k < done.size() && done[k].batch == b; ++k) out.insert(out.end(), {done[k].a, done[k].b, done[k].c});
        batches[b] = {start, static_cast<u32>(out.size()) - start};
    }
    idx = std::move(out);
    return true;
}

}  // namespace uaro
