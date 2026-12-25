#include "world/GroundMesh.hpp"

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "formats/Gnd.hpp"
#include "microtest.hpp"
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
