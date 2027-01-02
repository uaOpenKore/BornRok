#include "world/GroundMesh.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "formats/Gnd.hpp"
#include "microtest.hpp"
#include "world/ModelFoot.hpp"
#include "world/WaterShore.hpp"

using namespace uaro;

namespace {
void pu8(std::vector<u8>& v, u8 x) { v.push_back(x); }
void pu32(std::vector<u8>& v, u32 x) {
    for (int i = 0; i < 4; ++i) v.push_back(static_cast<u8>((x >> (i * 8)) & 0xff));
}
void pi32(std::vector<u8>& v, i32 x) { pu32(v, static_cast<u32>(x)); }
void pi16(std::vector<u8>& v, i16 x) {
    auto u = static_cast<u16>(x);
    v.push_back(static_cast<u8>(u & 0xff));
    v.push_back(static_cast<u8>((u >> 8) & 0xff));
}
void pf32(std::vector<u8>& v, float f) {
    u32 u;
    std::memcpy(&u, &f, 4);
    pu32(v, u);
}
void pname(std::vector<u8>& v, const std::string& s, int len) {
    for (char c : s) v.push_back(static_cast<u8>(c));
    for (int i = static_cast<int>(s.size()); i < len; ++i) v.push_back(0);
}

// 1x1 GND v1.7 with one texture, one full-quad surface, one cube with a top tile.
// `rising`: a second cell beside it that climbs one unit (`step`: stands one unit higher, level).
std::vector<u8> makeGnd(bool rising = false, bool step = false) {
    std::vector<u8> b{'G', 'R', 'G', 'N'};
    pu8(b, 1); pu8(b, 7);          // version 1.7
    pu32(b, rising ? 2 : 1); pu32(b, 1);  // width, height
    pf32(b, 10.0f);                // zoom
    pu32(b, 1); pu32(b, 8);        // texture count, name length
    pname(b, "t.bmp", 8);
    pi32(b, 1); pi32(b, 8); pi32(b, 8); pi32(b, 1);  // lightmap header
    for (int i = 0; i < 8 * 8; ++i) pu8(b, 255);     // brightness: fully lit (no shadow)
    for (int i = 0; i < 8 * 8 * 3; ++i) pu8(b, 0);   // colour: no added light
    // -> litColor leaves the white surface colour unchanged (verified at line 81)
    pu32(b, 1);                    // surface count
    pf32(b, 0); pf32(b, 1); pf32(b, 0); pf32(b, 1);  // u[4]
    pf32(b, 0); pf32(b, 0); pf32(b, 1); pf32(b, 1);  // v[4]
    pi16(b, 0);                    // texture id
    pi16(b, 0);                    // lightmap id
    pu8(b, 255); pu8(b, 255); pu8(b, 255); pu8(b, 255);  // color
    // one cube: flat, top tile = surface 0, no walls
    pf32(b, 0); pf32(b, 0); pf32(b, 0); pf32(b, 0);
    pi32(b, 0); pi32(b, -1); pi32(b, -1);
    if (rising) {
        pf32(b, step ? -10.0f : 0.0f); pf32(b, -10); pf32(b, step ? -10.0f : 0.0f); pf32(b, -10);  // heights grow downward
        pi32(b, 0); pi32(b, -1); pi32(b, -1);
    }
    return b;
}
} // namespace

TEST_CASE(groundmesh_builds_top_quad) {
    auto bytes = makeGnd();
    auto gnd = Gnd::parse(bytes);
    CHECK(gnd.has_value());
    if (!gnd) return;

    GroundMesh mesh = GroundMesh::build(*gnd);
    // the top quad, then the walls down from the map's four edges (S. 16.12)
    CHECK(mesh.vertices.size() >= 4 + 4 * 4);
    CHECK_EQ(mesh.vertices.size() % 4, static_cast<usize>(0));
    CHECK_EQ(mesh.indices.size(), mesh.vertices.size() / 4 * 6);
    CHECK_EQ(mesh.batches.size(), static_cast<usize>(1));
    if (!mesh.batches.empty()) {
        CHECK_EQ(mesh.batches[0].textureId, 0);
        CHECK_EQ(mesh.batches[0].indexCount, static_cast<u32>(mesh.indices.size()));
    }
    // corners of the cell (kTile = 1), X mirrored (x -> W - x, W = 1): v0/v2 sit at
    // x = 1, v1/v3 at x = 0; Z is unchanged.
    CHECK_NEAR(mesh.vertices[0].x, 1.0, 1e-5);
    CHECK_NEAR(mesh.vertices[0].z, 0.0, 1e-5);
    CHECK_NEAR(mesh.vertices[1].x, 0.0, 1e-5);
    CHECK_NEAR(mesh.vertices[2].z, 1.0, 1e-5);
    CHECK_NEAR(mesh.vertices[3].x, 0.0, 1e-5);
    CHECK_NEAR(mesh.vertices[3].z, 1.0, 1e-5);
    // uvs follow the surface
    CHECK_NEAR(mesh.vertices[1].u, 1.0, 1e-5);
    CHECK_NEAR(mesh.vertices[2].v, 1.0, 1e-5);
    CHECK_EQ(mesh.vertices[0].color, 0xffffffffu);
    // indices form two triangles 0,1,2 / 2,1,3
    CHECK_EQ(mesh.indices[0], 0u);
    CHECK_EQ(mesh.indices[3], 2u);
    CHECK_EQ(mesh.indices[5], 3u);
}

TEST_CASE(groundmesh_empty_when_no_tiles) {
    auto bytes = makeGnd();
    for (usize k = 0; k < 4; ++k) bytes[bytes.size() - 12 + k] = 0xff;  // the cube's tileUp = -1
    auto gnd = Gnd::parse(bytes);
    CHECK(gnd.has_value());
    if (!gnd) return;
    GroundMesh mesh = GroundMesh::build(*gnd);
    CHECK(mesh.vertices.empty());
    CHECK(mesh.indices.empty());
}

TEST_CASE(groundmesh_normals_smoothed_over_cells) {
    auto gnd = Gnd::parse(makeGnd(true));
    CHECK(gnd.has_value());
    if (!gnd) return;
    const GroundMesh mesh = GroundMesh::build(*gnd);
    // the level cell's normal is up, the climbing one's leans 45 degrees: in the corners they share, both have the mean
    int shared = 0, own = 0, upright = 0;
    for (const GroundVertex& v : mesh.vertices) {
        CHECK_NEAR(std::sqrt(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz), 1.0, 1e-4);
        if (std::fabs(v.ny) < 0.05f) { ++upright; continue; }  // the closed edge stays flat
        if (std::fabs(v.x - 1.0f) < 1e-4f) {
            ++shared;
            CHECK_NEAR(v.ny, 0.92388, 1e-4);
            CHECK_NEAR(std::fabs(v.nx), 0.38268, 1e-4);
        } else {
            ++own;
            CHECK_NEAR(v.ny, v.x > 1.5f ? 1.0 : 0.70711, 1e-4);
        }
    }
    CHECK_EQ(shared, 4);
    CHECK_EQ(own, 4);
    CHECK(upright > 0);
}

namespace {
// 7 x 7 cells: a plain at height 0 (rows 0-1), a 45 degree cliff up (rows 2-4), a plateau (rows 5-6)
Gnd makeCliff() {
    std::vector<u8> b = makeGnd();
    const usize cube = b.size() - 4 * 4 - 3 * 4;
    b.resize(cube);
    b[6] = 7, b[10] = 7;
    for (int y = 0; y < 7; ++y)
        for (int x = 0; x < 7; ++x) {
            const auto h = [](int row) { return -10.0f * static_cast<float>(std::min(std::max(row - 2, 0), 3)); };
            pf32(b, h(y)), pf32(b, h(y)), pf32(b, h(y + 1)), pf32(b, h(y + 1));
            pi32(b, 0), pi32(b, -1), pi32(b, -1);
        }
    return *Gnd::parse(b);
}
}  // namespace

TEST_CASE(groundmesh_rocky_cliffs_closed_and_only_where_free) {
    const Gnd gnd = makeCliff();
    CHECK_EQ(gnd.width(), 7u);
    const GroundMesh flat = GroundMesh::build(gnd);
    // nowhere free: the same mesh
    const std::vector<u8> none(64, 0), all(64, 1);
    const GroundMesh same = GroundMesh::build(gnd, nullptr, &none);
    CHECK_EQ(same.vertices.size(), flat.vertices.size());
    const GroundMesh rock = GroundMesh::build(gnd, nullptr, &all);
    CHECK(rock.vertices.size() > flat.vertices.size());
    // closed: every edge inside is shared by two triangles at the very same points, only the outline has one
    using P = std::array<f32, 3>;
    std::map<std::pair<P, P>, int> edges;
    f32 moved = 0.0f;
    for (usize i = 0; i + 2 < rock.indices.size(); i += 3) {
        const auto rimWall = [&](int axis) {  // the skirt closing the map's outline
            f32 lo = 1e9f, hi = -1e9f;
            for (usize k = 0; k < 3; ++k) {
                const GroundVertex& v = rock.vertices[rock.indices[i + k]];
                lo = std::min(lo, axis == 0 ? v.x : v.z), hi = std::max(hi, axis == 0 ? v.x : v.z);
            }
            return hi - lo < 1e-4f;
        };
        if (rimWall(0) || rimWall(2)) continue;
        for (usize k = 0; k < 3; ++k) {
            const GroundVertex &p = rock.vertices[rock.indices[i + k]], &q = rock.vertices[rock.indices[i + (k + 1) % 3]];
            P a{p.x, p.y, p.z}, c{q.x, q.y, q.z};
            if (c < a) std::swap(a, c);
            ++edges[{a, c}];
            const f32 row = p.z;  // the plains stay where they are
            if (row < 1.0f) CHECK_NEAR(p.y, 0.0, 1e-5);
            if (row > 6.0f) CHECK_NEAR(p.y, 3.0, 1e-5);
            moved = std::max(moved, std::fabs(p.y - std::clamp(row - 2.0f, 0.0f, 3.0f)));
        }
    }
    int open = 0;
    for (const auto& [e, n] : edges) {
        const auto onRim = [&](int axis) {
            const f32 a = e.first[static_cast<usize>(axis)], c = e.second[static_cast<usize>(axis)];
            return std::fabs(a - c) < 1e-3f && (a < 1e-3f || a > 6.999f);
        };
        if (n != 2 && !(n == 1 && (onRim(0) || onRim(2)))) ++open;
    }
    CHECK_EQ(open, 0);
    CHECK(moved > 0.1f);
}

TEST_CASE(groundmesh_rocky_corners_spare_paths_water_models_and_edge) {
    const Gnd gnd = makeCliff();
    std::vector<u8> g{'G', 'R', 'A', 'T', 1, 2};
    pu32(g, 14), pu32(g, 14);
    for (int y = 0; y < 14; ++y)
        for (int x = 0; x < 14; ++x) {
            for (int k = 0; k < 4; ++k) pf32(g, 0.0f);
            pu32(g, y >= 10 ? 0 : 1);  // the plateau can be walked on
        }
    const auto gat = Gat::parse(g);
    CHECK(gat.has_value());
    if (!gat) return;
    CHECK(GroundMesh::rockyCorners(gnd, nullptr, 100.0f, {}).empty());
    RswModel tree;  // in the cell (3, 3): the map's middle
    const auto at = [](const std::vector<u8>& v, usize x, usize y) { return static_cast<int>(v[y * 8 + x]); };
    const auto free = GroundMesh::rockyCorners(gnd, &*gat, 100.0f, {});
    CHECK_EQ(at(free, 3, 3), 1);
    CHECK_EQ(at(free, 3, 0), 0);  // the edge
    CHECK_EQ(at(free, 0, 3), 0);
    CHECK_EQ(at(free, 3, 5), 0);  // the plateau's rim
    CHECK_EQ(at(GroundMesh::rockyCorners(gnd, &*gat, 100.0f, {tree}), 3, 3), 0);
    CHECK_EQ(at(GroundMesh::rockyCorners(gnd, &*gat, 100.0f, {tree}), 2, 3), 1);
    CHECK_EQ(at(GroundMesh::rockyCorners(gnd, &*gat, 0.0f, {}), 3, 2), 0);  // by the water
    CHECK_EQ(at(GroundMesh::rockyCorners(gnd, &*gat, 0.0f, {}), 3, 3), 1);
}

TEST_CASE(modelfoot_keeps_the_whole_foot_not_the_crown) {
    const Gnd gnd = makeCliff();
    // a plate 30 units (three cells) wide lying level, one node, two triangles
    std::vector<u8> b{'G', 'R', 'S', 'M', 1, 4};
    const auto zeros = [&b](usize n) { b.insert(b.end(), n, 0); };
    pu32(b, 0), pu32(b, 0), b.push_back(255), zeros(16), pu32(b, 1), zeros(40);
    zeros(40), pu32(b, 1);                         // the main node's name, one node
    b.push_back('a'), zeros(39), zeros(40), pu32(b, 1), pu32(b, 0);
    for (int i = 0; i < 9; ++i) pf32(b, i % 4 == 0 ? 1.0f : 0.0f);
    for (int i = 0; i < 10; ++i) pf32(b, 0.0f);    // offset, position, angle, axis
    for (int i = 0; i < 3; ++i) pf32(b, 1.0f);
    pu32(b, 4);
    for (const auto& [x, z] : {std::pair{-14.0f, -14.0f}, {14.0f, -14.0f}, {14.0f, 14.0f}, {-14.0f, 14.0f}})
        pf32(b, x), pf32(b, 0.0f), pf32(b, z);
    pu32(b, 1), pu32(b, 0xffffffffu), pf32(b, 0.0f), pf32(b, 0.0f);
    pu32(b, 2);
    for (const auto& f : {std::array<u8, 3>{0, 1, 2}, std::array<u8, 3>{0, 2, 3}}) {
        for (u8 k : f) b.push_back(k), b.push_back(0);
        zeros(6 + 4 + 8);
    }
    pu32(b, 0), pu32(b, 0);
    auto rsm = Rsm::parse(b);
    CHECK(rsm.has_value());
    if (!rsm) return;
    const std::vector<Rsm> models{std::move(*rsm)};
    const auto kept = [&](f32 up, int index) {
        RswModel o;
        o.pos[1] = -up * 10.0f;
        std::vector<u8> free(64, 1);
        keepUnderModels(free, gnd, {{o, index}}, models);
        return free;
    };
    const auto low = kept(1.5f, 0);  // on the slope, over the cells 2..4; the ring makes it 1..5
    CHECK_EQ(static_cast<int>(low[3 * 8 + 3]), 0);
    CHECK_EQ(static_cast<int>(low[1 * 8 + 1]), 0);
    CHECK_EQ(static_cast<int>(low[6 * 8 + 6]), 0);
    CHECK_EQ(static_cast<int>(low[0]), 1);
    CHECK_EQ(static_cast<int>(low[7 * 8 + 7]), 1);
    const std::vector<u8> all(64, 1);
    CHECK(kept(12.0f, 0) == all);  // a crown high above
    CHECK(kept(1.5f, -1) == all);  // no such file
    std::vector<u8> other(5, 1);   // not this map's
    keepUnderModels(other, gnd, {}, models);
    CHECK_EQ(other.size(), 5u);
}

TEST_CASE(watershore_depth_slope_and_walls) {
    // two cells: the first level at height 0, the second climbing 10 units (1 cell) from its left to its right side
    auto gnd = Gnd::parse(makeGnd(true));
    CHECK(gnd.has_value());
    if (!gnd) return;
    // the water stands half a cell up the slope (up is -h)
    const auto s = waterShore(*gnd, -5.0f);
    CHECK_EQ(s.size(), 2u);
    CHECK_NEAR(s[0].depth[0], 0.5, 1e-5);
    CHECK_NEAR(s[1].depth[0], 0.5, 1e-5);
    CHECK_NEAR(s[1].depth[1], -0.5, 1e-5);
    CHECK_NEAR(s[0].slope[0], 0.0, 1e-5);  // away from the slope: a level floor, no shore near
    CHECK_NEAR(s[0].slope[1], 1.0, 1e-5);  // the corner both share has the slope's
    CHECK_NEAR(s[1].slope[0], 1.0, 1e-5);
    CHECK(!s[0].wallRight && !s[0].wallLeft && !s[1].wallRight);  // it rises gently: no wall

    // a step of one cell between two level cells is a canal's wall, seen from the water's side only
    auto stepped = Gnd::parse(makeGnd(true, true));
    CHECK(stepped.has_value());
    if (!stepped) return;
    const auto t = waterShore(*stepped, -5.0f);
    CHECK(t[0].wallRight);
    CHECK(!t[0].wallLeft && !t[0].wallNear && !t[0].wallFar);
    CHECK(!t[1].wallLeft);
    CHECK_NEAR(t[0].slope[1], 0.0, 1e-5);
}

TEST_CASE(groundmesh_lightmap_as_by_the_book) {
    // three cells of light made up, against the same steps done texel by texel
    std::vector<u8> b = {'G', 'R', 'G', 'N', 1, 7};
    pu32(b, 3), pu32(b, 1), pf32(b, 10.0f), pu32(b, 1), pu32(b, 40), pname(b, "t.bmp", 40);
    pi32(b, 2), pi32(b, 8), pi32(b, 8), pi32(b, 1);
    std::vector<u8> light;
    u32 seed = 7;
    for (int i = 0; i < 2 * 8 * 8 * 4; ++i) {
        seed = seed * 1103515245u + 12345u;
        const u8 v = static_cast<u8>(seed >> 16);
        const bool shadow = i % 256 < 64;
        light.push_back(shadow ? (v < 60 ? 0 : v) : static_cast<u8>(v / 2));  // bright enough to be dimmed
    }
    b.insert(b.end(), light.begin(), light.end());
    pu32(b, 2);
    for (int s = 0; s < 2; ++s) {
        for (int k = 0; k < 8; ++k) pf32(b, static_cast<f32>(k & 1));
        pi16(b, 0), pi16(b, static_cast<i16>(s)), pu32(b, 0xffffffffu);
    }
    for (const i32 top : {0, 1, -1}) {
        for (int k = 0; k < 4; ++k) pf32(b, 0.0f);
        pi32(b, top), pi32(b, -1), pi32(b, -1);
    }
    const auto gnd = Gnd::parse(b);
    CHECK(gnd.has_value());
    if (!gnd) return;
    int w = 0, h = 0;
    const std::vector<u8> got = GroundMesh::buildLightmap(*gnd, w, h);
    CHECK(w == 24);
    CHECK(h == 8);
    u64 sum = 0;
    for (int t = 0; t < 2; ++t)
        for (int i = 64; i < 256; ++i) sum += light[static_cast<usize>(t * 256 + i)];
    const float avg = static_cast<float>(sum) / (2.0f * 64.0f * 3.0f), dim = avg > 40.0f ? 20.0f / avg : 1.0f;
    CHECK(dim < 1.0f);
    std::vector<int> sharp(24 * 8 * 4, 0);
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 24; ++x) {
            int* q = &sharp[static_cast<usize>((y * 24 + x) * 4)];
            q[3] = 255;
            if (x >= 16) continue;
            const u8* tile = &light[static_cast<usize>(x / 8) * 256];
            int lit = 0, n = 0;
            for (int k = 0; k < 64; ++k) lit += tile[k], n += tile[k] != 0;
            const int k = y * 8 + x % 8;
            q[3] = tile[k] ? tile[k] : lit / n;
            for (int c = 0; c < 3; ++c) q[c] = static_cast<int>(static_cast<float>(tile[64 + k * 3 + c]) * dim);
        }
    const auto blur = [](const std::vector<int>& in, int dx, int dy) {
        std::vector<int> out(in.size());
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 24; ++x)
                for (int c = 0; c < 4; ++c) {
                    int s = 0;
                    for (int k = -2; k <= 2; ++k)
                        s += in[static_cast<usize>((std::clamp(y + k * dy, 0, 7) * 24 + std::clamp(x + k * dx, 0, 23)) * 4 + c)];
                    out[static_cast<usize>((y * 24 + x) * 4 + c)] = s / 5;
                }
        return out;
    };
    const std::vector<int> soft = blur(blur(sharp, 1, 0), 0, 1);
    int wrong = 0;
    for (usize i = 0; i < got.size(); ++i) {
        const bool shade = i % 4 == 3;
        const float mix = shade ? 0.3f : 0.9f;
        int v = static_cast<int>(std::lround(static_cast<float>(sharp[i]) * (1.0f - mix) + static_cast<float>(soft[i]) * mix));
        if (shade) v = std::max(31, static_cast<int>(std::pow(static_cast<float>(v) / 255.0f, 1.9f) * 255.0f + 0.5f));
        wrong += v != got[i];
    }
    CHECK(wrong == 0);
}
