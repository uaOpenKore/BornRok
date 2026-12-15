// Seamless warps, neighbour maps (after uaRO Graphics core/near_ring + outskirts): the makers' filler at a map's edge
// (BLACK.BMP / BACKSIDE.BMP tops, sunk under the ground) healed to the nearest real ground, and a neighbour lifted
// to our ground's level (the dry land's median; one sea's level between two sea maps).
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "formats/Gnd.hpp"
#include "microtest.hpp"
#include "world/NeighborGround.hpp"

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
// w x h GND: textures `tex`, one surface per texture (surface i = texture i), cell k: tileUp top[k], all 4 corners hs[k]
Gnd makeGnd(u32 w, u32 h, const std::vector<std::string>& tex, const std::vector<int>& top, const std::vector<float>& hs) {
    std::vector<u8> b{'G', 'R', 'G', 'N'};
    pu8(b, 1); pu8(b, 7);
    pu32(b, w); pu32(b, h);
    pf32(b, 10.0f);
    pu32(b, static_cast<u32>(tex.size())); pu32(b, 40);
    for (const auto& t : tex) pname(b, t, 40);
    pi32(b, 1); pi32(b, 8); pi32(b, 8); pi32(b, 1);
    for (int i = 0; i < 8 * 8 * 4; ++i) pu8(b, 255);
    pu32(b, static_cast<u32>(tex.size()));
    for (usize i = 0; i < tex.size(); ++i) {
        pf32(b, 0); pf32(b, 1); pf32(b, 0); pf32(b, 1);
        pf32(b, 0); pf32(b, 0); pf32(b, 1); pf32(b, 1);
        pi16(b, static_cast<i16>(i)); pi16(b, 0);
        pu8(b, 255); pu8(b, 255); pu8(b, 255); pu8(b, 255);
    }
    for (usize k = 0; k < static_cast<usize>(w) * h; ++k) {
        for (int c = 0; c < 4; ++c) pf32(b, hs[k]);
        pi32(b, top[k]); pi32(b, -1); pi32(b, -1);
    }
    auto g = Gnd::parse(b);
    return g ? *g : Gnd{};
}
}  // namespace

TEST_CASE(neighborground_filler_textures) {
    CHECK(gnd_filler_texture("BLACK.BMP"));
    CHECK(gnd_filler_texture("x\\y\\backside.bmp"));
    CHECK(!gnd_filler_texture("grass.bmp"));
    CHECK(!gnd_filler_texture("blackrock.bmp"));
}

TEST_CASE(neighborground_heals_filler_to_the_nearest_real_cell) {
    // a 4 x 1 strip: two filler cells sunk 100 under (west), then real ground at -10 and -20 (up is -h)
    Gnd g = makeGnd(4, 1, {"grass.bmp", "black.bmp"}, {1, 1, 0, 0}, {100.0f, 100.0f, -10.0f, -20.0f});
    CHECK_EQ(g.width(), 4u);
    CHECK_EQ(heal_gnd_filler(g), static_cast<usize>(2));
    for (int k = 0; k < 2; ++k) {
        CHECK_EQ(g.cubes()[k].tileUp, 0);  // the real cell's top
        CHECK(std::fabs(g.cubes()[k].height[0] + 10.0f) < 1e-4f);
    }
    CHECK(std::fabs(g.cubes()[3].height[0] + 20.0f) < 1e-4f);  // real ground untouched
    Gnd allFiller = makeGnd(2, 1, {"black.bmp"}, {0, 0}, {100.0f, 100.0f});
    CHECK_EQ(heal_gnd_filler(allFiller), static_cast<usize>(0));  // nothing real to take from
}

TEST_CASE(neighborground_lift_to_our_dry_ground) {
    Gnd ours = makeGnd(2, 1, {"grass.bmp"}, {0, 0}, {-50.0f, -50.0f});
    Gnd theirs = makeGnd(3, 1, {"grass.bmp", "black.bmp"}, {0, 0, 1}, {-30.0f, -30.0f, 200.0f});  // filler left out
    // world y = -h * 0.1: theirs at 3, ours at 5 -> up by 2
    CHECK(std::fabs(neighbor_lift_world(ours, false, 0.0f, theirs, false, 0.0f) - 2.0f) < 1e-4f);
}

TEST_CASE(neighborground_lift_a_sea_to_our_water) {
    // both with water; theirs mostly under its water (h > level: under) -> the levels matched, not the ground
    Gnd ours = makeGnd(2, 1, {"grass.bmp"}, {0, 0}, {-50.0f, -50.0f});
    Gnd sea = makeGnd(3, 1, {"sand.bmp"}, {0, 0, 0}, {40.0f, 40.0f, -60.0f});
    CHECK(std::fabs(neighbor_lift_world(ours, true, 5.0f, sea, true, 15.0f) - 1.0f) < 1e-4f);  // (15 - 5) * 0.1
}
