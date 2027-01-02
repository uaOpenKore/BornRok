#include "world/GroundMesh.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include "core/math/Math.hpp"

namespace uaro {

namespace {
constexpr f32 kTile = 1.0f;  // cell world size in x/z (tunable; renderer may scale)

// GND stores vertex colour as B,G,R,A; bgfx Color0 wants 0xAABBGGRR.
u32 packColor(const u8 c[4]) {
    return static_cast<u32>(c[2]) | (static_cast<u32>(c[1]) << 8) |
           (static_cast<u32>(c[0]) << 16) | (static_cast<u32>(c[3]) << 24);
}

struct Quad {
    i16 tex;
    GroundVertex v[4];
};

void setNormal(Quad& q) {
    Vec3 a{q.v[1].x - q.v[0].x, q.v[1].y - q.v[0].y, q.v[1].z - q.v[0].z};
    Vec3 b{q.v[2].x - q.v[0].x, q.v[2].y - q.v[0].y, q.v[2].z - q.v[0].z};
    Vec3 n = normalize(cross(a, b));
    for (auto& gv : q.v) {
        gv.nx = n.x;
        gv.ny = n.y;
        gv.nz = n.z;
    }
}

GroundVertex makeVert(f32 x, f32 y, f32 z, f32 u, f32 v, u32 color) {
    GroundVertex gv{};
    gv.x = x * kTile;
    // GND heights are RSW-scale and Y-down (like RSW object positions); convert to
    // world Y the same way models do (x -0.1) so terrain and models share one Y
    // space. Without this the raw (x1, un-flipped) heights tower over the models
    // and bury low decorations (e.g. the prontera fountain basin) under the ground.
    gv.y = -y * 0.1f;
    gv.z = z * kTile;
    gv.u = u;
    gv.v = v;
    gv.color = color;
    return gv;
}

// One normal for all the slopes that meet in a point (their mean), as the original client and GRF Editor light the
// ground. With a flat one a cell, a cell that leans a little stood out as a darker square on a road or a meadow, and a
// cliff was a row of facets. Upright quads (walls, the closed edge) stay flat and bend nothing beside them.
void smoothNormals(std::vector<Quad>& quads, u32 W, u32 H) {
    struct Corner {
        f32 y;
        Vec3 sum;
        i32 next;  // another height in the same corner of the grid, -1 = none
    };
    std::vector<i32> head(static_cast<usize>(W + 1) * (H + 1), -1);
    std::vector<Corner> corners;
    corners.reserve(head.size());
    const auto upright = [](const Quad& q) { return std::fabs(q.v[0].ny) < 0.05f; };
    const auto cornerOf = [&](const GroundVertex& gv) -> Corner& {
        const i32 ix = std::clamp(static_cast<i32>(std::lround(gv.x)), 0, static_cast<i32>(W));
        const i32 iz = std::clamp(static_cast<i32>(std::lround(gv.z)), 0, static_cast<i32>(H));
        i32& first = head[static_cast<usize>(iz) * (W + 1) + static_cast<usize>(ix)];
        for (i32 i = first; i >= 0; i = corners[static_cast<usize>(i)].next)
            if (std::fabs(corners[static_cast<usize>(i)].y - gv.y) < 0.02f) return corners[static_cast<usize>(i)];
        corners.push_back(Corner{gv.y, Vec3{0.0f, 0.0f, 0.0f}, first});
        first = static_cast<i32>(corners.size()) - 1;
        return corners.back();
    };
    for (const Quad& q : quads) {
        if (upright(q)) continue;
        for (const GroundVertex& gv : q.v) {
            Corner& c = cornerOf(gv);
            c.sum = Vec3{c.sum.x + gv.nx, c.sum.y + gv.ny, c.sum.z + gv.nz};
        }
    }
    for (Quad& q : quads) {
        if (upright(q)) continue;
        for (GroundVertex& gv : q.v) {
            const Vec3 s = cornerOf(gv).sum;
            const f32 len = std::sqrt(s.x * s.x + s.y * s.y + s.z * s.z);
            if (len < 0.01f) continue;
            gv.nx = s.x / len;
            gv.ny = s.y / len;
            gv.nz = s.z / len;
        }
    }
}

f32 rockRnd(i32 x, i32 y, i32 z) {
    u32 h = static_cast<u32>(x) * 374761393u + static_cast<u32>(y) * 668265263u + static_cast<u32>(z) * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return static_cast<f32>((h ^ (h >> 16)) & 0xffffu) / 65535.0f;
}

// Smooth noise, 0..1. It remembers the cube of its grid it was asked in last: the points of a cliff's cell and the slopes
// taken round each lie in the same one nearly always.
class RockNoise {
public:
    f32 operator()(f32 x, f32 y, f32 z) {
        const i32 ix = below(x), iy = below(y), iz = below(z);
        if (!known_ || ix != x_ || iy != y_ || iz != z_) {
            known_ = true, x_ = ix, y_ = iy, z_ = iz;
            for (i32 k = 0; k < 8; ++k) at_[k] = rockRnd(ix + (k & 1), iy + ((k >> 1) & 1), iz + (k >> 2));
        }
        const auto ease = [](f32 t) { return t * t * (3.0f - 2.0f * t); };
        const f32 a = ease(x - static_cast<f32>(ix)), b = ease(y - static_cast<f32>(iy)), c = ease(z - static_cast<f32>(iz));
        const auto row = [&](i32 k) { return at_[k] * (1.0f - a) + at_[k + 1] * a; };
        const f32 lo = row(0) * (1.0f - b) + row(2) * b;
        const f32 hi = row(4) * (1.0f - b) + row(6) * b;
        return lo * (1.0f - c) + hi * c;
    }

private:
    static i32 below(f32 v) {
        const i32 whole = static_cast<i32>(v);
        return static_cast<f32>(whole) > v ? whole - 1 : whole;
    }
    bool known_ = false;
    i32 x_ = 0, y_ = 0, z_ = 0;
    f32 at_[8] = {};
};

// How far the rock stands out at a point of the map, in cells: crags with sharp ridges, smaller ones on them, over broad
// bulges. Mostly inward: a cliff that grew over the path would hide who stands at its foot.
struct Rock {
    RockNoise crags, small, bulges;
    f32 push(f32 x, f32 y, f32 z);
};
f32 Rock::push(f32 x, f32 y, f32 z) {
    x *= 0.5f, y *= 0.5f, z *= 0.5f;
    const auto ridge = [](f32 v) { return 1.0f - std::fabs(v * 2.0f - 1.0f) * 2.0f; };
    const f32 crag = ridge(crags(x, y * 1.3f, z));
    const f32 fine = ridge(small(x * 2.3f + 9.0f, y * 2.7f, z * 2.3f));
    const f32 bulge = bulges(x * 0.45f, y * 0.45f + 3.0f, z * 0.45f) * 2.0f - 1.0f;
    return std::clamp(1.4f * (crag * 0.55f + fine * 0.28f + bulge * 0.45f) - 0.35f, -1.6f, 0.3f);
}

constexpr u32 kRockCut = 3;  // a cliff's quad becomes 3 x 3
constexpr u32 kRockSide = kRockCut + 1, kRockVerts = kRockSide * kRockSide;

// What a quad is drawn with instead of its own two triangles.
struct Patch {
    u32 vertex = 0, vertices = 0;
    u32 index = 0, indices = 0;  // none = the quad stays as it is; counted from the patch's first vertex
};
struct Patches {
    std::vector<Patch> of;  // per quad
    std::vector<GroundVertex> vertices;
    std::vector<u32> indices;
};

GroundVertex mixCorners(const Quad& q, const f32 (&k)[4]) {
    GroundVertex o{};
    f32 col[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    for (usize c = 0; c < 4; ++c) {
        const GroundVertex& s = q.v[c];
        o.x += s.x * k[c], o.y += s.y * k[c], o.z += s.z * k[c];
        o.nx += s.nx * k[c], o.ny += s.ny * k[c], o.nz += s.nz * k[c];
        o.u += s.u * k[c], o.v += s.v * k[c];
        for (u32 m = 0; m < 4; ++m) col[m] += static_cast<f32>((s.color >> (8 * m)) & 255u) * k[c];
    }
    for (u32 m = 0; m < 4; ++m) o.color |= static_cast<u32>(col[m] + 0.5f) << (8 * m);
    return o;
}

// The cliffs' quads cut finer. The push depends on the place, the shared corner normals and the shared corner weights
// alone, so neighbours stay closed; where a quad beside is not cut, both corners have no weight and the edge does not
// move -- that quad gets the edge's new points too, or the background shows through in single pixels.
Patches roughenCliffs(const std::vector<Quad>& quads, u32 W, u32 H, const std::vector<u8>& free,
                      const std::vector<u8>& keepTex) {
    struct Corner {
        f32 sum = 0.0f;
        u8 count = 0;
        bool fixed = false;
    };
    std::vector<Corner> corners(static_cast<usize>(W + 1) * (H + 1));
    const auto indexOf = [&](const GroundVertex& gv) {
        const i32 ix = std::clamp(static_cast<i32>(std::lround(gv.x)), 0, static_cast<i32>(W));
        const i32 iz = std::clamp(static_cast<i32>(std::lround(gv.z)), 0, static_cast<i32>(H));
        return static_cast<usize>(iz) * (W + 1) + static_cast<usize>(ix);
    };
    // the flat normal of a quad (the vertices carry the smoothed ones by now)
    const auto upOf = [](const Quad& q) {
        Quad flat = q;
        setNormal(flat);
        return std::fabs(flat.v[0].ny);
    };
    std::vector<u8> top(quads.size(), 0);
    for (usize i = 0; i < quads.size(); ++i) {
        const Quad& q = quads[i];
        const f32 up = upOf(q);
        const bool wall = up < 0.05f;
        const bool keep = wall || (q.tex >= 0 && static_cast<usize>(q.tex) < keepTex.size() && keepTex[static_cast<usize>(q.tex)]);
        top[i] = keep ? 0 : 1;
        for (const GroundVertex& gv : q.v) {
            Corner& c = corners[indexOf(gv)];
            c.sum += std::clamp((0.88f - up) / 0.18f, 0.0f, 1.0f);
            if (c.count < 255) ++c.count;
            c.fixed = c.fixed || keep || up > 0.94f;
        }
    }
    const auto weightOf = [&](const GroundVertex& gv) {
        const usize i = indexOf(gv);
        // X is mirrored in the mesh, the corners are the GND's
        const usize row = i / (W + 1), col = W - i % (W + 1);
        const Corner& c = corners[i];
        return c.fixed || c.count < 4 || !free[row * (W + 1) + col] ? 0.0f : c.sum / static_cast<f32>(c.count);
    };

    Patches out;
    out.of.resize(quads.size());
    // the grid's edges cut in kRockCut, by their lower corner: bit 1 along X, bit 2 along Z
    std::vector<u8> cutEdge(corners.size(), 0);
    const auto edgeOf = [&](const GroundVertex& p, const GroundVertex& r) -> std::pair<usize, u8> {
        const usize a = std::min(indexOf(p), indexOf(r)), b = std::max(indexOf(p), indexOf(r));
        return {a, b == a + 1 ? u8{1} : b == a + W + 1 ? u8{2} : u8{0}};
    };
    Rock rock;
    constexpr usize kEdges[4][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}};  // around the quad, wound as its triangles
    for (usize qi = 0; qi < quads.size(); ++qi) {
        const Quad& q = quads[qi];
        if (!top[qi]) continue;
        const f32 w[4] = {weightOf(q.v[0]), weightOf(q.v[1]), weightOf(q.v[2]), weightOf(q.v[3])};
        if (w[0] + w[1] + w[2] + w[3] <= 0.0f) continue;
        Patch& patch = out.of[qi];
        patch = {static_cast<u32>(out.vertices.size()), kRockVerts, static_cast<u32>(out.indices.size()),
                 kRockCut * kRockCut * 6};
        for (const auto& e : kEdges) {
            const auto [at, bit] = edgeOf(q.v[e[0]], q.v[e[1]]);
            cutEdge[at] |= bit;
        }
        for (u32 j = 0; j < kRockCut; ++j)
            for (u32 i = 0; i < kRockCut; ++i) {
                const u32 o = j * kRockSide + i;
                for (u32 k : {o, o + 1, o + kRockSide, o + kRockSide, o + 1, o + kRockSide + 1}) out.indices.push_back(k);
            }
        for (u32 j = 0; j <= kRockCut; ++j)
            for (u32 i = 0; i <= kRockCut; ++i) {
                const f32 a = static_cast<f32>(i) / static_cast<f32>(kRockCut), b = static_cast<f32>(j) / static_cast<f32>(kRockCut);
                const f32 k[4] = {(1.0f - a) * (1.0f - b), a * (1.0f - b), (1.0f - a) * b, a * b};
                GroundVertex o = mixCorners(q, k);
                const f32 weight = w[0] * k[0] + w[1] * k[1] + w[2] * k[2] + w[3] * k[3];
                const auto unit = [](GroundVertex& v) {
                    const f32 len = std::max(1e-6f, std::sqrt(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz));
                    v.nx /= len, v.ny /= len, v.nz /= len;
                };
                unit(o);
                if (weight > 0.0f) {
                    constexpr f32 e = 0.12f;
                    const f32 h = rock.push(o.x, o.y, o.z);
                    const f32 gx = (rock.push(o.x + e, o.y, o.z) - h) / e, gy = (rock.push(o.x, o.y + e, o.z) - h) / e,
                              gz = (rock.push(o.x, o.y, o.z + e) - h) / e;
                    const f32 along = gx * o.nx + gy * o.ny + gz * o.nz;
                    const Vec3 n{o.nx, o.ny, o.nz};
                    o.x += n.x * h * weight, o.y += n.y * h * weight, o.z += n.z * h * weight;
                    const f32 bend = 0.8f * weight;  // a little softer than the shape: the ridges' light sides glared
                    o.nx = n.x - (gx - along * n.x) * bend;
                    o.ny = n.y - (gy - along * n.y) * bend;
                    o.nz = n.z - (gz - along * n.z) * bend;
                    unit(o);
                }
                out.vertices.push_back(o);
            }
    }
    // the quads left whole beside a cut one: a fan from the middle of their diagonal, so the surface stays the same
    for (usize qi = 0; qi < quads.size(); ++qi) {
        const Quad& q = quads[qi];
        Patch& patch = out.of[qi];
        if (patch.indices) continue;
        bool beside = false;
        for (const auto& e : kEdges) {
            const auto [at, bit] = edgeOf(q.v[e[0]], q.v[e[1]]);
            beside = beside || (cutEdge[at] & bit) != 0;
        }
        if (!beside) continue;
        patch.vertex = static_cast<u32>(out.vertices.size());
        patch.index = static_cast<u32>(out.indices.size());
        out.vertices.push_back(mixCorners(q, {0.0f, 0.5f, 0.5f, 0.0f}));
        for (const auto& e : kEdges) {
            out.vertices.push_back(q.v[e[0]]);
            const auto [at, bit] = edgeOf(q.v[e[0]], q.v[e[1]]);
            if ((cutEdge[at] & bit) == 0) continue;
            // from the same end as the cut quads take it (X falling, Z rising): the very same points
            const GroundVertex &p = q.v[e[0]], &r = q.v[e[1]];
            const bool same = bit == 1 ? p.x > r.x : p.z < r.z;
            for (u32 i = 1; i < kRockCut; ++i) {
                const f32 a = static_cast<f32>(same ? i : kRockCut - i) / static_cast<f32>(kRockCut);
                f32 k[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                k[e[same ? 0 : 1]] = 1.0f - a, k[e[same ? 1 : 0]] = a;
                out.vertices.push_back(mixCorners(q, k));
            }
        }
        patch.vertices = static_cast<u32>(out.vertices.size()) - patch.vertex;
        const u32 ring = patch.vertices - 1;
        for (u32 i = 0; i < ring; ++i)
            for (u32 k : {1 + i, 1 + (i + 1) % ring, 0u}) out.indices.push_back(k);
        patch.indices = ring * 3;
    }
    return out;
}
} // namespace

std::vector<u8> GroundMesh::rockyCorners(const Gnd& gnd, const Gat* gat, f32 waterLevel,
                                         const std::vector<RswModel>& models) {
    const usize w = gnd.width(), h = gnd.height();
    if (!gat || w == 0 || h == 0 || gat->width() != w * 2 || gat->height() != h * 2 || gnd.cubes().size() < w * h) return {};
    std::vector<u8> out((w + 1) * (h + 1), 1);
    for (usize y = 0; y <= h; ++y)
        for (usize x = 0; x <= w; ++x)
            if (x == 0 || y == 0 || x == w || y == h) out[y * (w + 1) + x] = 0;
    for (usize y = 0; y < h; ++y)
        for (usize x = 0; x < w; ++x) {
            bool keep = false;
            for (u32 k = 0; k < 4 && !keep; ++k)
                keep = gat->at(static_cast<u32>(x) * 2 + (k & 1), static_cast<u32>(y) * 2 + (k >> 1)).walkable();
            const GndCube& c = gnd.cubes()[y * w + x];
            for (usize k = 0; k < 4; ++k)  // up is -h: by the water line or under it
                if (keep || c.height[k] > waterLevel - 10.0f) out[(y + (k >> 1)) * (w + 1) + x + (k & 1)] = 0;
        }
    for (const RswModel& m : models) {  // positions are in units, 10 a cell, from the middle of the map
        const f32 fx = m.pos[0] * 0.1f + static_cast<f32>(w) * 0.5f, fy = m.pos[2] * 0.1f + static_cast<f32>(h) * 0.5f;
        if (!(fx >= 0.0f && fy >= 0.0f && fx < static_cast<f32>(w) && fy < static_cast<f32>(h))) continue;
        const usize x = static_cast<usize>(fx), y = static_cast<usize>(fy);
        for (usize k = 0; k < 4; ++k) out[(y + (k >> 1)) * (w + 1) + x + (k & 1)] = 0;
    }
    return out;
}

GroundMesh GroundMesh::build(const Gnd& gnd, const std::vector<GndCube>* loaded, const std::vector<u8>* rocky,
                             bool floating) {
    const u32 W = gnd.width(), H = gnd.height();
    const auto& cubes = gnd.cubes();
    const auto& surfs = gnd.surfaces();

    auto cubeAt = [&](u32 x, u32 y) -> const GndCube& {
        return cubes[static_cast<usize>(y) * W + x];
    };
    auto surfaceOk = [&](i32 idx) { return idx >= 0 && static_cast<usize>(idx) < surfs.size(); };

    // Smooth the floor (top-tile) colours across shared grid corners, the way roBrowser
    // bilinearly smooths its per-tile colour map (Ground.js: draws the WxH tile colours
    // onto a 2x canvas "to smooth"). Each grid corner takes the average colour of the
    // up-tiles meeting there (up to 4), so neighbouring tiles share corner colours and
    // the flat per-tile squares blur into a continuous gradient instead of hard blocks.
    // Walls keep their own flat tint (they are vertical, the banding is not visible there).
    auto cornerColor = [&](i32 gx, i32 gy) -> u32 {
        // Gather the up-tile colours of the (up to 4) cells meeting at this corner.
        const u8* cols[4];
        int ncol = 0;
        for (i32 dy = -1; dy <= 0; ++dy)
            for (i32 dx = -1; dx <= 0; ++dx) {
                const i32 cx = gx + dx, cy = gy + dy;
                if (cx < 0 || cy < 0 || cx >= static_cast<i32>(W) || cy >= static_cast<i32>(H))
                    continue;
                const GndCube& cc = cubeAt(static_cast<u32>(cx), static_cast<u32>(cy));
                if (!surfaceOk(cc.tileUp)) continue;
                cols[ncol++] = surfs[cc.tileUp].color;
            }
        if (ncol == 0) return 0xffffffffu;
        // Average, but DROP near-black outlier tiles (RO bakes occluded floor cells to
        // ~black; scattered among bright floor they would bleed dark dots into their
        // neighbours' corners). Keep them only if every tile here is dark, so genuinely
        // shadowed regions stay dark. constexpr threshold ~ luminance 48.
        u32 sum[4] = {0, 0, 0, 0};
        int nn = 0;
        for (int k = 0; k < ncol; ++k) {
            const int lum = (cols[k][0] + cols[k][1] + cols[k][2]) / 3;  // BGRA -> rough luma
            if (lum >= 48) {
                for (int i = 0; i < 4; ++i) sum[i] += cols[k][i];
                ++nn;
            }
        }
        if (nn == 0) {  // all dark: keep them rather than forcing white
            for (int k = 0; k < ncol; ++k)
                for (int i = 0; i < 4; ++i) sum[i] += cols[k][i];
            nn = ncol;
        }
        const u8 c[4] = {static_cast<u8>(sum[0] / nn), static_cast<u8>(sum[1] / nn),
                         static_cast<u8>(sum[2] / nn), static_cast<u8>(sum[3] / nn)};
        return packColor(c);
    };

    std::vector<Quad> quads;
    quads.reserve(static_cast<usize>(W) * H);

    for (u32 y = 0; y < H; ++y) {
        for (u32 x = 0; x < W; ++x) {
            const GndCube& c = cubeAt(x, y);
            // Mirror the X axis (swap left<->right) so the map matches the original
            // client's handedness. Baked into the vertices so heightAt() and the
            // per-quad normals (computed below) stay in the same mirrored space.
            const f32 xm = static_cast<f32>(W - x);
            const f32 xm1 = static_cast<f32>(W - (x + 1));

            if (surfaceOk(c.tileUp)) {  // top tile
                const GndSurface& s = surfs[c.tileUp];
                const i32 ix = static_cast<i32>(x), iy = static_cast<i32>(y);
                // Corner-averaged (smoothed) colours instead of one flat tile colour.
                const u32 c00 = cornerColor(ix, iy),         c10 = cornerColor(ix + 1, iy);
                const u32 c01 = cornerColor(ix, iy + 1),     c11 = cornerColor(ix + 1, iy + 1);
                Quad q;
                q.tex = s.textureId;
                q.v[0] = makeVert(xm,  c.height[0], y,     s.u[0], s.v[0], c00);
                q.v[1] = makeVert(xm1, c.height[1], y,     s.u[1], s.v[1], c10);
                q.v[2] = makeVert(xm,  c.height[2], y + 1, s.u[2], s.v[2], c01);
                q.v[3] = makeVert(xm1, c.height[3], y + 1, s.u[3], s.v[3], c11);
                setNormal(q);
                quads.push_back(q);
            }
            if (surfaceOk(c.tileFront) && y + 1 < H) {  // front wall (+y)
                const GndCube& n = cubeAt(x, y + 1);
                const GndSurface& s = surfs[c.tileFront];
                const u32 col = packColor(s.color);
                Quad q;
                q.tex = s.textureId;
                q.v[0] = makeVert(xm,  c.height[2], y + 1, s.u[0], s.v[0], col);
                q.v[1] = makeVert(xm1, c.height[3], y + 1, s.u[1], s.v[1], col);
                q.v[2] = makeVert(xm,  n.height[0], y + 1, s.u[2], s.v[2], col);
                q.v[3] = makeVert(xm1, n.height[1], y + 1, s.u[3], s.v[3], col);
                setNormal(q);
                quads.push_back(q);
            }
            if (surfaceOk(c.tileRight) && x + 1 < W) {  // right wall (+x)
                const GndCube& n = cubeAt(x + 1, y);
                const GndSurface& s = surfs[c.tileRight];
                const u32 col = packColor(s.color);
                Quad q;
                q.tex = s.textureId;
                q.v[0] = makeVert(xm1, c.height[1], y,     s.u[0], s.v[0], col);
                q.v[1] = makeVert(xm1, c.height[3], y + 1, s.u[1], s.v[1], col);
                q.v[2] = makeVert(xm1, n.height[0], y,     s.u[2], s.v[2], col);
                q.v[3] = makeVert(xm1, n.height[2], y + 1, s.u[3], s.v[3], col);
                setNormal(q);
                quads.push_back(q);
            }
        }
    }

    // Steps with no wall tile closed (S. 16.12: «у нас есть плитки текстур на разной высоте - изза этого получаются дыры
    // в перспективе... нужно делать вертикальную стенку из края текстуры, что бы объединить текстуры которые сходятся по
    // Х и У, но разные по высоте»): two ground cells side by side whose shared edge is at different heights, where the
    // GND has no front/right wall tile, get a wall between the two edges in the higher cell's top texture.
    {
        constexpr f32 kStep = 0.5f;  // GND height units (one cube = 10): less is the same edge
        // sch_gld's islands stand 30-110 over a ring of cells left at 0 round them: a wall down to it is a mountain in the
        // sky (S. 28.12)
        const auto leftover = [&](const GndCube& c) {
            return floating && std::min({c.height[0], c.height[1], c.height[2], c.height[3]}) > -kStep;
        };
        const auto stepWall = [&](const GndCube& hi, f32 ax, f32 ha, f32 az, f32 bx, f32 hb, f32 bz, f32 la, f32 lb) {
            const GndSurface& s = surfs[hi.tileUp];
            const u32 col = packColor(s.color);
            Quad q;
            q.tex = s.textureId;
            q.v[0] = makeVert(ax, ha, az, s.u[0], s.v[0], col);
            q.v[1] = makeVert(bx, hb, bz, s.u[1], s.v[1], col);
            q.v[2] = makeVert(ax, la, az, s.u[2], s.v[2], col);
            q.v[3] = makeVert(bx, lb, bz, s.u[3], s.v[3], col);
            setNormal(q);
            quads.push_back(q);
        };
        for (u32 y = 0; y < H; ++y)
            for (u32 x = 0; x < W; ++x) {
                const GndCube& c = cubeAt(x, y);
                if (!surfaceOk(c.tileUp) || leftover(c)) continue;
                const f32 xm = static_cast<f32>(W - x), xm1 = static_cast<f32>(W - (x + 1));
                const f32 fy = static_cast<f32>(y);
                if (y + 1 < H && !surfaceOk(c.tileFront)) {  // the edge at y+1: ours [2],[3], theirs [0],[1]
                    const GndCube& n = cubeAt(x, y + 1);
                    if (surfaceOk(n.tileUp) && !leftover(n) &&
                        (std::fabs(c.height[2] - n.height[0]) > kStep || std::fabs(c.height[3] - n.height[1]) > kStep)) {
                        const bool oursUp = c.height[2] + c.height[3] < n.height[0] + n.height[1];  // up = smaller
                        stepWall(oursUp ? c : n, xm, c.height[2], fy + 1, xm1, c.height[3], fy + 1, n.height[0], n.height[1]);
                    }
                }
                if (x + 1 < W && !surfaceOk(c.tileRight)) {  // the edge at x+1: ours [1],[3], theirs [0],[2]
                    const GndCube& n = cubeAt(x + 1, y);
                    if (surfaceOk(n.tileUp) && !leftover(n) &&
                        (std::fabs(c.height[1] - n.height[0]) > kStep || std::fabs(c.height[3] - n.height[2]) > kStep)) {
                        const bool oursUp = c.height[1] + c.height[3] < n.height[0] + n.height[2];
                        stepWall(oursUp ? c : n, xm1, c.height[1], fy, xm1, c.height[3], fy + 1, n.height[0], n.height[2]);
                    }
                }
            }
    }

    // The cut's edge closed (seamless warps): where the seams dropped a neighbour cell, the cell left gets a wall of its
    // top tile's texture from its edge down to the map's lowest ground, the tile repeated every cube of height, so a
    // mountain cut through shows a face, not its hollow inside.
    // Also the map's own edges and the cells with no ground (S. 16.12: «на локациях край земли должен опускаться до
    // низу, а то горы пустотой светят»): every ground cell beside the map's end or a cell without ground.
    if (!floating) {
        const std::vector<GndCube>& all = (loaded && loaded->size() == cubes.size()) ? *loaded : cubes;
        f32 low = -1e30f;  // RO heights grow downward: the lowest ground is the largest
        for (const GndCube& lc : all)
            if (lc.tileUp >= 0)
                for (f32 h : lc.height) low = std::max(low, h);
        const f32 bottom = low + 10.0f;
        auto dropped = [&](i32 nx, i32 ny) {
            if (nx < 0 || ny < 0 || nx >= static_cast<i32>(W) || ny >= static_cast<i32>(H)) return true;
            return !surfaceOk(cubes[static_cast<usize>(ny) * W + static_cast<usize>(nx)].tileUp);
        };
        for (u32 y = 0; y < H; ++y)
            for (u32 x = 0; x < W; ++x) {
                const GndCube& c = cubeAt(x, y);
                if (!surfaceOk(c.tileUp)) continue;
                const GndSurface& s = surfs[c.tileUp];
                const u32 col = packColor(s.color);
                const f32 xm = static_cast<f32>(W - x), xm1 = static_cast<f32>(W - (x + 1));
                const f32 fy = static_cast<f32>(y);
                const auto wall = [&](f32 ax, f32 ha, f32 az, f32 bx, f32 hb, f32 bz) {
                    const f32 d = bottom - std::min(ha, hb);
                    if (d <= 0.5f) return;
                    const int n = std::max(1, static_cast<int>(std::ceil(d / 10.0f)));
                    const f32 sa = std::max(0.0f, bottom - ha) / n, sb = std::max(0.0f, bottom - hb) / n;
                    for (int k = 0; k < n; ++k) {
                        Quad q;
                        q.tex = s.textureId;
                        q.v[0] = makeVert(ax, ha + sa * k, az, s.u[0], s.v[0], col);
                        q.v[1] = makeVert(bx, hb + sb * k, bz, s.u[1], s.v[1], col);
                        q.v[2] = makeVert(ax, ha + sa * (k + 1), az, s.u[2], s.v[2], col);
                        q.v[3] = makeVert(bx, hb + sb * (k + 1), bz, s.u[3], s.v[3], col);
                        setNormal(q);
                        quads.push_back(q);
                    }
                };
                const i32 ix = static_cast<i32>(x), iy = static_cast<i32>(y);
                if (dropped(ix, iy - 1)) wall(xm, c.height[0], fy, xm1, c.height[1], fy);
                if (dropped(ix, iy + 1)) wall(xm, c.height[2], fy + 1, xm1, c.height[3], fy + 1);
                if (dropped(ix - 1, iy)) wall(xm, c.height[0], fy, xm, c.height[2], fy + 1);
                if (dropped(ix + 1, iy)) wall(xm1, c.height[1], fy, xm1, c.height[3], fy + 1);
            }
    }

    smoothNormals(quads, W, H);
    Patches patches;
    if (rocky && rocky->size() == static_cast<usize>(W + 1) * (H + 1)) {
        std::vector<u8> keepTex;  // a cave's black mouth keeps its shape
        for (std::string name : gnd.textures()) {
            for (char& ch : name) ch = ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + 32) : ch;
            keepTex.push_back(name.find("backside") != std::string::npos || name.find("black") != std::string::npos ? 1 : 0);
        }
        patches = roughenCliffs(quads, W, H, *rocky, keepTex);
    }

    // Group quads by block of cells, then by texture: each (block, texture) is one contiguous index batch with its
    // own bounding sphere, so the renderer can skip the blocks outside the camera.
    constexpr f32 kChunk = 32.0f;
    const u32 chunksX = (W + 31) / 32 + 1;
    auto chunkOf = [&](const Quad& q) {
        const f32 mx = (q.v[0].x + q.v[1].x + q.v[2].x + q.v[3].x) * 0.25f;
        const f32 mz = (q.v[0].z + q.v[1].z + q.v[2].z + q.v[3].z) * 0.25f;
        const u32 ix = static_cast<u32>(std::max(0.0f, mx) / kChunk), iz = static_cast<u32>(std::max(0.0f, mz) / kChunk);
        return iz * chunksX + ix;
    };
    std::vector<std::pair<u32, u32>> order(quads.size());  // (chunk, quad index)
    for (usize i = 0; i < quads.size(); ++i) order[i] = {chunkOf(quads[i]), static_cast<u32>(i)};
    std::stable_sort(order.begin(), order.end(), [&](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first < b.first;
        return quads[a.second].tex < quads[b.second].tex;
    });

    GroundMesh mesh;
    mesh.vertices.reserve(quads.size() * 4 + patches.vertices.size());
    mesh.indices.reserve(quads.size() * 6 + patches.indices.size());

    if (!quads.empty()) {
        const Quad& first = quads[order.front().second];
        GroundBatch batch{first.tex, 0, 0};
        u32 curChunk = order.front().first;
        f32 lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        auto close = [&]() {
            batch.cx = (lo[0] + hi[0]) * 0.5f;
            batch.cy = (lo[1] + hi[1]) * 0.5f;
            batch.cz = (lo[2] + hi[2]) * 0.5f;
            const f32 ex = (hi[0] - lo[0]) * 0.5f, ey = (hi[1] - lo[1]) * 0.5f, ez = (hi[2] - lo[2]) * 0.5f;
            batch.radius = std::sqrt(ex * ex + ey * ey + ez * ez);
            mesh.batches.push_back(batch);
            for (int k = 0; k < 3; ++k) { lo[k] = 1e30f; hi[k] = -1e30f; }
        };
        for (const auto& [chunk, qi] : order) {
            const Quad& q = quads[qi];
            if (q.tex != batch.textureId || chunk != curChunk) {
                close();
                batch = GroundBatch{q.tex, static_cast<u32>(mesh.indices.size()), 0};
                curChunk = chunk;
            }
            const u32 base = static_cast<u32>(mesh.vertices.size());
            const auto add = [&](const GroundVertex& gv) {
                mesh.vertices.push_back(gv);
                lo[0] = std::min(lo[0], gv.x); hi[0] = std::max(hi[0], gv.x);
                lo[1] = std::min(lo[1], gv.y); hi[1] = std::max(hi[1], gv.y);
                lo[2] = std::min(lo[2], gv.z); hi[2] = std::max(hi[2], gv.z);
            };
            if (!patches.of.empty() && patches.of[qi].indices) {
                const Patch& p = patches.of[qi];
                for (u32 i = 0; i < p.vertices; ++i) add(patches.vertices[p.vertex + i]);
                for (u32 i = 0; i < p.indices; ++i) mesh.indices.push_back(base + patches.indices[p.index + i]);
                batch.indexCount += p.indices;
                continue;
            }
            for (const auto& gv : q.v) add(gv);
            const u32 idx[6] = {base, base + 1, base + 2, base + 2, base + 1, base + 3};
            for (u32 i : idx) mesh.indices.push_back(i);
            batch.indexCount += 6;
        }
        close();
    }

    return mesh;
}

std::vector<u8> GroundMesh::buildLightmap(const Gnd& gnd, int& outW, int& outH) {
    const int W = static_cast<int>(gnd.width()), H = static_cast<int>(gnd.height());
    const int lmW = gnd.lightmapW(), lmH = gnd.lightmapH();
    const std::vector<u8>& lm = gnd.lightmap();
    if (W <= 0 || H <= 0 || lmW <= 0 || lmH <= 0 || lm.empty()) {
        outW = outH = 0;
        return {};
    }
    outW = W * lmW;
    outH = H * lmH;
    std::vector<u8> img(static_cast<usize>(outW) * outH * 4, 0);
    const usize tileStride = static_cast<usize>(lmW) * lmH * 4;
    const auto& cubes = gnd.cubes();
    const auto& surfs = gnd.surfaces();

    // Normalize runaway coloured-light bakes. The additive RGB layer is torch/lamp pools on
    // most maps (dungeons average 14-32 map-wide), but a few maps are flooded with it:
    // airport averages 65.8 — the whole map baked in yellow lamp light — and renders blinding
    // (S.: "airport пересвет, убрать яркость на 70%"). Maps above the gap (>40) get their
    // colour layer scaled down to a dungeon-strength average; everything else is untouched.
    float colorScale = 1.0f;
    {
        const int tiles = gnd.lightmapCount();
        const usize per = static_cast<usize>(lmW) * lmH;
        u64 sum = 0;
        for (int t2 = 0; t2 < tiles; ++t2) {
            const u8* rgb = lm.data() + static_cast<usize>(t2) * tileStride + per;
            for (usize i = 0; i < per * 3; ++i) sum += rgb[i];
        }
        const float avg = tiles ? static_cast<float>(sum) / (static_cast<float>(tiles) * per * 3)
                                : 0.0f;
        if (avg > 40.0f) colorScale = 20.0f / avg;
    }

    std::array<u8, 256> dimmed{};  // a colour channel under colorScale
    for (usize i = 0; i < dimmed.size(); ++i) dimmed[i] = static_cast<u8>(static_cast<float>(i) * colorScale);
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const GndCube& c = cubes[static_cast<usize>(y) * W + x];
            i16 lid = -1;
            if (c.tileUp >= 0 && static_cast<usize>(c.tileUp) < surfs.size())
                lid = surfs[c.tileUp].lightmapId;
            const bool ok =
                lid >= 0 && static_cast<usize>(lid) * tileStride + tileStride <= lm.size();
            const u8* const bright = ok ? lm.data() + static_cast<usize>(lid) * tileStride : nullptr;
            const u8* rgb = ok ? bright + static_cast<usize>(lmW) * lmH : nullptr;  // the RGB block
            // RO bakes scattered "unlit" texels to brightness 0 (the lightmap A is binary:
            // 0 or >=80, nothing between), and they render as hard black dots at tile
            // corners. Fill each 0 with the cell's average LIT brightness so it blends in;
            // an all-0 cell stays full-bright like a no-surface cell.
            u8 fillA = 255;
            if (ok) {
                u32 sum = 0, cnt = 0;
                for (int k = 0; k < lmW * lmH; ++k) {
                    sum += bright[k];
                    cnt += bright[k] != 0;
                }
                if (cnt) fillA = static_cast<u8>(sum / cnt);
            }
            const u8* a = bright;
            for (int sy = 0; sy < lmH; ++sy) {
                u8* q = img.data() + (static_cast<usize>(y * lmH + sy) * outW + static_cast<usize>(x) * lmW) * 4;
                for (int sx = 0; sx < lmW; ++sx, q += 4) {
                    if (!ok) {  // neutral: no coloured light, full brightness (no shadow)
                        q[3] = 255;
                        continue;
                    }
                    q[0] = dimmed[rgb[0]];
                    q[1] = dimmed[rgb[1]];
                    q[2] = dimmed[rgb[2]];
                    q[3] = *a ? *a : fillA;  // fill the 0 "unlit" dots with the cell avg
                    rgb += 3;
                    ++a;
                }
            }
        }
    }
    // Smooth the baked shadow: RO dithers soft shadows/AO into the 8x8-per-cell lightmap, which
    // magnifies into a blotchy checkerboard at close zoom (S.: "пятна местами есть... зрительный
    // ужас", a shadow should be even). A small separable box blur averages the dither — and
    // neighbouring cells, adjacent in this position-keyed atlas — into the smooth shading the
    // original client shows. (roBrowser leans on a per-tile UV inset + bilinear, which keeps the
    // dither; an explicit blur is what actually makes it even.)
    // Light smoothing: the raw 8x8-per-cell lightmap gives crisp but JAGGED shadow edges (stair-steps,
    // esp. flag shadows — S.: "тени ломанные, выровнять, сглаживание небольшое"). Blend a small amount
    // of a 3x3 blur back into the sharp lightmap: evens the stair-steps without the old full-blur wash.
    // kBlurMix 0 = crisp/jagged, 1 = fully soft. GRF Editor's shadows are smooth, so ~0.5.
    constexpr int kBlurR = 2;         // wider kernel = the actual edge smoothing (upsampling was a no-op)
    constexpr float kBlurMix = 0.3f;  // S.: "сильно размывает, уменьши в 2 раза" — halved 0.6 -> 0.3
    // Blend the blur back per channel: keep the SHADOW (alpha) crisp (light kBlurMix), but blur the
    // COLOURED LIGHT (rgb, torches/lamps) heavily — RO bakes it as a sparse dither, and the gaps
    // between the dithered orange texels are what show as "чёрные точки в канализации" (S.); a soft
    // glow has no gaps. Colour is meant to be a smooth glow anyway, so heavy blur only helps.
    constexpr float kBlurMixColor = 0.9f;
    // Deepen the baked shadows so they read DARK and crisp like GRF Editor's map preview instead of
    // the pale wash (S.: "тени сильнее, чётче, как в GRF Editor"). This is the real lever — the shader
    // faithfully renders whatever the lightmap holds, and the blur+fill above smooth RO's dither but
    // also LIGHTEN shadows; a gamma>1 curve on the shadow alpha restores the darkness (fully-lit a=255
    // stays 255, mid/low alphas drop hard) without reintroducing the dither blotches. Tunable via
    // kShadowGamma. Alpha only — the coloured light (RGB, torches) is untouched.
    constexpr float kShadowGamma = 1.9f;
    // Floor the gamma'd shadow so RO's heavily-dithered dungeon lightmaps don't crush to PURE BLACK
    // dots (S.: "чёрные точки в канализации"). 0.12 is well below any real town shadow (those gamma to
    // ~0.26+), so towns keep their accepted darkness; it only lifts the near-0 dither/baked-a=0 texels
    // off black so they read as dark grey, not speckle.
    constexpr float kMinShadow = 0.12f;
    // What a texel becomes from its sharp value (the row) and the blurred one (the column): the same few sums for the
    // 2.5 million texels of a map, looked up instead.
    struct Mix {
        std::vector<u8> color = std::vector<u8>(256 * 256), shadow = std::vector<u8>(256 * 256);
        Mix() {
            const auto minA = static_cast<u8>(kMinShadow * 255.0f + 0.5f);
            for (usize s = 0; s < 256; ++s)
                for (usize b = 0; b < 256; ++b) {
                    const auto mixed = [&](float mix) {
                        return static_cast<u8>(std::lround(static_cast<float>(s) * (1.0f - mix) + static_cast<float>(b) * mix));
                    };
                    color[s * 256 + b] = mixed(kBlurMixColor);
                    const float a = static_cast<float>(mixed(kBlurMix)) / 255.0f;
                    shadow[s * 256 + b] = std::max(minA, static_cast<u8>(std::pow(a, kShadowGamma) * 255.0f + 0.5f));
                }
        }
    };
    static const Mix mix;
    {
        constexpr int N = 2 * kBlurR + 1;
        const usize row = static_cast<usize>(outW) * 4;
        std::vector<u8> tmp(img.size());
        for (int y = 0; y < outH; ++y) {  // along the rows: img -> tmp (sliding window)
            const u8* const in = img.data() + static_cast<usize>(y) * row;
            u8* const out = tmp.data() + static_cast<usize>(y) * row;
            const auto at = [&](int x) { return in + static_cast<usize>(std::clamp(x, 0, outW - 1)) * 4; };
            int sum[4] = {0, 0, 0, 0};
            for (int k = -kBlurR; k <= kBlurR; ++k)
                for (int c = 0; c < 4; ++c) sum[c] += at(k)[c];
            for (int x = 0; x < outW; ++x) {
                const u8 *const more = at(x + kBlurR + 1), *const less = at(x - kBlurR);
                for (int c = 0; c < 4; ++c) {
                    out[static_cast<usize>(x) * 4 + static_cast<usize>(c)] = static_cast<u8>(sum[c] / N);
                    sum[c] += more[c] - less[c];
                }
            }
        }
        // down the columns, a whole row at a time (a column of 1600 rows of 6 KB missed the cache at every step)
        const auto at = [&](int y) { return tmp.data() + static_cast<usize>(std::clamp(y, 0, outH - 1)) * row; };
        std::vector<i32> sums(row, 0);
        for (int k = -kBlurR; k <= kBlurR; ++k) {
            const u8* const in = at(k);
            for (usize i = 0; i < row; ++i) sums[i] += in[i];
        }
        for (int y = 0; y < outH; ++y) {
            u8* const out = img.data() + static_cast<usize>(y) * row;
            const u8 *const more = at(y + kBlurR + 1), *const less = at(y - kBlurR);
            for (usize i = 0; i < row; i += 4) {
                for (usize c = 0; c < 3; ++c) out[i + c] = mix.color[static_cast<usize>(out[i + c]) * 256 + static_cast<usize>(sums[i + c] / N)];
                out[i + 3] = mix.shadow[static_cast<usize>(out[i + 3]) * 256 + static_cast<usize>(sums[i + 3] / N)];
            }
            for (usize i = 0; i < row; ++i) sums[i] += more[i] - less[i];
        }
    }

    return img;
}

} // namespace uaro
