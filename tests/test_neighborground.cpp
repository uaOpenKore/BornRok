// Seamless warps, neighbour maps (after uaRO Graphics core/near_ring + outskirts): the makers' filler at a map's edge
// (BLACK.BMP / BACKSIDE.BMP tops, sunk under the ground) healed to the nearest real ground, and a neighbour lifted
// to our ground's level (the dry land's median; one sea's level between two sea maps).
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "formats/Gat.hpp"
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

TEST_CASE(neighborground_lift_from_stats_matches_the_ground) {
    // the per-map stats (made once on the prepare's worker) give the same lift as the two grounds themselves
    Gnd ours = makeGnd(2, 1, {"grass.bmp"}, {0, 0}, {-50.0f, -50.0f});
    Gnd theirs = makeGnd(3, 1, {"grass.bmp", "black.bmp"}, {0, 0, 1}, {-30.0f, -30.0f, 200.0f});
    Gnd sea = makeGnd(3, 1, {"sand.bmp"}, {0, 0, 0}, {40.0f, 40.0f, -60.0f});
    const LiftStats so = neighbor_lift_stats(ours, 5.0f), st = neighbor_lift_stats(theirs, 0.0f),
                    ss = neighbor_lift_stats(sea, 15.0f);
    CHECK(so.valid && st.valid && ss.valid);
    CHECK(std::fabs(neighbor_lift_world(so, false, 0.0f, st, false, 0.0f) - 2.0f) < 1e-4f);
    CHECK(std::fabs(neighbor_lift_world(so, true, 5.0f, ss, true, 15.0f) - 1.0f) < 1e-4f);
    CHECK(std::fabs(neighbor_lift_world(so, true, 5.0f, ss, true, 15.0f) -
                    neighbor_lift_world(ours, true, 5.0f, sea, true, 15.0f)) < 1e-4f);
}

// Seam copies (uaRO Graphics 3.0.24-beta.71/.72/.85, «двойная стена»): a field keeps by its edge a painted copy of the
// town's wall; with the town drawn beside it there stood two. A neighbour's model of a file of ours near our edge is
// left out -- only between a town and a field, never trees/props; one that goes on from ours end to end (a bridge's
// next span) stays. Coordinates: our world (cells), our map [0,W] x [0,H].
TEST_CASE(neighborground_seam_copy_rule) {
    const std::string wall = "\xc7\xc1\xb7\xd0\xc5\xd7\xb6\xf3\\wall.rsm";  // 프론테라\wall.rsm
    CHECK(seam_copy("prt_fild06", "prontera", wall));
    CHECK(seam_copy("prontera", "prt_fild06", wall));
    CHECK(!seam_copy("prt_fild06", "prt_fild07", wall));  // two fields: no backdrops between them
    CHECK(!seam_copy("prt_fild06", "prontera", "\xB3\xAA\xB9\xAB\xC0\xE2\xC3\xCA\xB2\xC9\\tree.rsm"));  // 나무잡초꽃
}

TEST_CASE(neighborground_drops_the_towns_wall_beside_our_painted_copy) {
    // our field 100 x 100; our painted wall square (short) at x 5; the town's wall at x -10 (beside, not end to end)
    std::vector<SeamModel> ours{{"town\\wall.rsm", 5.0f, 50.0f, 0.0f, 1.0f, 4.0f, 4.0f}};
    std::vector<SeamModel> theirs{{"town\\wall.rsm", -10.0f, 50.0f, 0.0f, 1.0f, 4.0f, 4.0f},
                                  {"town\\house.rsm", -10.0f, 60.0f, 0.0f, 1.0f, 4.0f, 4.0f},   // not ours: kept
                                  {"town\\wall.rsm", -80.0f, 50.0f, 0.0f, 1.0f, 4.0f, 4.0f}};  // far off the seam
    const std::vector<u8> out = neighbor_seam_copies("prt_fild06", "prontera", ours, 100.0f, 100.0f, theirs);
    CHECK_EQ(out.size(), static_cast<usize>(3));
    CHECK_EQ(out[0], 1);
    CHECK_EQ(out[1], 0);
    CHECK_EQ(out[2], 0);
    CHECK_EQ(neighbor_seam_copies("prt_fild06", "prt_fild07", ours, 100.0f, 100.0f, theirs)[0], 0);  // field-field
}

TEST_CASE(neighborground_keeps_a_bridge_span_going_on_from_ours) {
    // our bridge span along z (long 20, narrow 4) at z 95; theirs 20 further along z: its next span
    std::vector<SeamModel> ours{{"town\\bridge.rsm", 50.0f, 95.0f, 0.0f, 1.0f, 20.0f, 4.0f}};
    std::vector<SeamModel> theirs{{"town\\bridge.rsm", 50.0f, 115.0f, 0.0f, 1.0f, 20.0f, 4.0f},
                                  {"town\\bridge.rsm", 50.0f, 135.0f, 0.0f, 1.0f, 20.0f, 4.0f},   // the span after
                                  {"town\\bridge.rsm", 62.0f, 95.0f, 0.0f, 1.0f, 20.0f, 4.0f}};  // beside: a copy
    const std::vector<u8> out = neighbor_seam_copies("pay_fild01", "payon", ours, 100.0f, 100.0f, theirs);
    CHECK_EQ(out[0], 0);
    CHECK_EQ(out[1], 0);
    CHECK_EQ(out[2], 1);
}

// The makers' open margin (cells with no top at all, uaRO Graphics' fillGaps «два ряда пустоты за краем prt_fild08»):
// within kOpenEdge of the map's edge healed like the filler, so two neighbours' grounds meet; a hole deeper in stays.
TEST_CASE(neighborground_heals_the_open_margin_at_the_edge_only) {
    // 12 x 1: two open cells at the west edge, real ground, an open hole 10 cells in, real ground
    std::vector<int> top{-1, -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    std::vector<float> hs(12, -10.0f);
    Gnd g = makeGnd(12, 1, {"grass.bmp"}, top, hs);
    CHECK_EQ(heal_gnd_filler(g, 0), static_cast<usize>(0));  // margin left alone when not asked
    CHECK_EQ(heal_gnd_filler(g, 8), static_cast<usize>(2));
    CHECK_EQ(g.cubes()[0].tileUp, 0);
    CHECK_EQ(g.cubes()[1].tileUp, 0);
    std::vector<int> holeTop(20 * 20, 0);
    holeTop[10 * 20 + 10] = -1;  // 10 cells from every edge: a hole of the map's own
    Gnd h = makeGnd(20, 20, {"grass.bmp"}, holeTop, std::vector<float>(20 * 20, -10.0f));
    CHECK_EQ(heal_gnd_filler(h, 8), static_cast<usize>(0));
    CHECK_EQ(h.cubes()[10 * 20 + 10].tileUp, -1);
}

namespace {
// w x h GAT, every corner of cell k at hs[k], all walkable
Gat makeGat(u32 w, u32 h, const std::vector<float>& hs) {
    std::vector<u8> b{'G', 'R', 'A', 'T'};
    pu8(b, 1); pu8(b, 2);
    pu32(b, w); pu32(b, h);
    for (usize k = 0; k < static_cast<usize>(w) * h; ++k) {
        for (int c = 0; c < 4; ++c) pf32(b, hs[k]);
        pu32(b, 0);
    }
    auto g = Gat::parse(b);
    return g ? *g : Gat{};
}
}  // namespace

// S. 15.12: «высоты свести по одному общему уровню точек телепортации» -- the neighbour raised so its landing cell
// stands level with our portal cell (the .gat heights: the ground one walks on; up is -h, the world's y = -h * 0.1).
TEST_CASE(neighborground_lift_by_the_portal_and_its_landing) {
    const Gat ours = makeGat(3, 1, {-10.0f, -20.0f, -30.0f});
    const Gat theirs = makeGat(2, 1, {-50.0f, 0.0f});
    float lift = 0.0f;
    CHECK(portal_lift_world(ours, 2, 0, theirs, 1, 0, lift));  // ours at 3, theirs at 0 -> up 3
    CHECK(std::fabs(lift - 3.0f) < 1e-4f);
    CHECK(portal_lift_world(ours, 0, 0, theirs, 0, 0, lift));  // ours at 1, theirs at 5 -> down 4
    CHECK(std::fabs(lift + 4.0f) < 1e-4f);
    CHECK(!portal_lift_world(ours, 5, 0, theirs, 0, 0, lift));  // off the map: not known
}

// S. 15.12 («обрезать до проходимых краёв ... если соседа нету, то не обрезать край вообще»): each map's rim -- along
// each row and column from each edge in to the first walkable cell, the side it came from as a bit
TEST_CASE(neighborground_rim_is_the_unwalkable_border_reached_from_the_edge) {
    // 30 x 30 ground, its .gat (60 x 60) walkable only in ground cells [10, 20) both ways
    std::vector<int> top(30 * 30, 0);
    Gnd g = makeGnd(30, 30, {"grass.bmp"}, top, std::vector<float>(30 * 30, -10.0f));
    std::vector<float> gh(60 * 60, -10.0f);
    std::vector<u8> b{'G', 'R', 'A', 'T'};
    pu8(b, 1); pu8(b, 2); pu32(b, 60); pu32(b, 60);
    for (int y = 0; y < 60; ++y)
        for (int x = 0; x < 60; ++x) {
            for (int c = 0; c < 4; ++c) pf32(b, -10.0f);
            const bool walk = x / 2 >= 10 && x / 2 < 20 && y / 2 >= 10 && y / 2 < 20;
            pu32(b, walk ? 0u : 1u);
        }
    const Gat gat = *Gat::parse(b);
    const std::vector<u8> rim = gnd_rim(g, &gat);
    CHECK_EQ(rim.size(), static_cast<usize>(30 * 30));
    CHECK(rim[15 * 30 + 0] & kRimCellXLow);   // the west edge of a walkable row
    CHECK(rim[15 * 30 + 9] & kRimCellXLow);   // right up to the walkable
    CHECK_EQ(rim[15 * 30 + 10], 0);           // the first walkable cell: kept
    CHECK_EQ(rim[15 * 30 + 15], 0);           // the walkable middle
    CHECK(rim[15 * 30 + 29] & kRimCellXHigh); // the east side
    CHECK(rim[0] & kRimYLow);                 // a corner, from both sides
    CHECK(rim[0] & kRimCellXLow);
    // only the sides with a neighbour: here the east one
    const std::vector<u8> east = rim_on_sides(rim, kRimCellXHigh);
    CHECK_EQ(east[15 * 30 + 0], 0);
    CHECK_EQ(east[15 * 30 + 29], 1);
    CHECK_EQ(east[15 * 30 + 20], 1);
    CHECK_EQ(east[15 * 30 + 19], 0);
    const std::vector<u8> none = gnd_rim(g, nullptr);  // no .gat: only filler / open
    CHECK_EQ(none[15 * 30 + 0], 0);
}

TEST_CASE(neighborground_seam_blends_both_rims_into_one_slope) {
    // ours 6 x 1: cells 0-3 real at world y 0, 4-5 rim; theirs 6 x 1 east of ours (cells from x 6): 0-1 rim,
    // 2-5 real at world y 2 (h -20)
    Gnd ours = makeGnd(6, 1, {"grass.bmp", "sand.bmp"}, {0, 0, 0, 0, 1, 1}, std::vector<float>(6, 0.0f));
    Gnd theirs = makeGnd(6, 1, {"grass.bmp", "sand.bmp"}, {1, 1, 0, 0, 0, 0}, std::vector<float>(6, -20.0f));
    const std::vector<u8> ourRim{0, 0, 0, 0, 1, 1}, theirRim{1, 1, 0, 0, 0, 0};
    CHECK_EQ(blend_seam(ours, ourRim, theirs, theirRim, 6, 0, 0.0f), static_cast<usize>(4));
    const auto wy = [](float h, float lift) { return -h * 0.1f + lift; };
    // our last real cell untouched; our rim's first corner meets it exactly
    CHECK(std::fabs(ours.cubes()[3].height[1] - 0.0f) < 1e-4f);
    CHECK(std::fabs(ours.cubes()[4].height[0] - 0.0f) < 1e-4f);
    // the seam: our cell 5's east corner and their cell 0's west corner at one height, between 0 and 2
    const float a = wy(ours.cubes()[5].height[1], 0.0f), b = wy(theirs.cubes()[0].height[0], 0.0f);
    CHECK(std::fabs(a - b) < 1e-4f);
    CHECK(a > 0.2f && a < 1.8f);
    // rising all the way (world y), their rim's last corner meets their real ground
    CHECK(wy(ours.cubes()[4].height[1], 0.0f) <= a + 1e-4f);
    CHECK(std::fabs(theirs.cubes()[1].height[1] + 20.0f) < 1e-4f);
    // each rim cell takes its own map's nearest real top's picture, without its baked light (an unlit copy)
    const auto& os = ours.surfaces()[static_cast<usize>(ours.cubes()[5].tileUp)];
    const auto& ts = theirs.surfaces()[static_cast<usize>(theirs.cubes()[0].tileUp)];
    CHECK_EQ(os.textureId, ours.surfaces()[0].textureId);
    CHECK_EQ(ts.textureId, theirs.surfaces()[0].textureId);
    CHECK_EQ(os.lightmapId, -1);
    CHECK_EQ(ts.lightmapId, -1);
}

// A placing that overlaps (the sheet's sizes are not the maps'): their cells under ours are left out, with their
// walls towards them -- ours is drawn there (S. 15.12: prt_fild06 drawn over Prontera's east edge)
TEST_CASE(neighborground_seam_leaves_out_their_cells_under_ours) {
    Gnd ours = makeGnd(6, 1, {"grass.bmp"}, {0, 0, 0, 0, 0, 0}, std::vector<float>(6, 0.0f));
    Gnd theirs = makeGnd(6, 1, {"grass.bmp"}, {0, 0, 0, 0, 0, 0}, std::vector<float>(6, -20.0f));
    const std::vector<u8> none(6, 0);
    // theirs from our x 4: their cells 0-1 lie under our 4-5
    CHECK_EQ(blend_seam(ours, none, theirs, none, 4, 0, 0.0f), static_cast<usize>(2));
    CHECK_EQ(theirs.cubes()[0].tileUp, -1);
    CHECK_EQ(theirs.cubes()[1].tileUp, -1);
    CHECK_EQ(theirs.cubes()[2].tileUp, 0);
    CHECK_EQ(ours.cubes()[5].tileUp, 0);
}

// Docked by the walkable edges (S. 15.12): our rim under their real ground goes, their real ground stays; the corners
// where the two maps meet at one height
TEST_CASE(neighborground_docked_rim_under_real_ground_goes) {
    // ours 6 x 1: 0-3 real at h 0, 4-5 rim; theirs 6 x 1 from our x 4: 0-1 real at h -20 (under our rim), 2-5 real
    Gnd ours = makeGnd(6, 1, {"grass.bmp"}, {0, 0, 0, 0, 0, 0}, std::vector<float>(6, 0.0f));
    Gnd theirs = makeGnd(6, 1, {"grass.bmp"}, {0, 0, 0, 0, 0, 0}, std::vector<float>(6, -20.0f));
    const std::vector<u8> ourRim{0, 0, 0, 0, 1, 1}, theirRim(6, 0);
    blend_seam(ours, ourRim, theirs, theirRim, 4, 0, 0.0f);
    CHECK_EQ(ours.cubes()[4].tileUp, -1);   // our rim under their real ground: dropped
    CHECK_EQ(ours.cubes()[5].tileUp, -1);
    CHECK(theirs.cubes()[0].tileUp >= 0);   // theirs stays
    // our last real cell's east corner and their first cell's west corner: one height
    CHECK(std::fabs(ours.cubes()[3].height[1] - theirs.cubes()[0].height[0]) < 1e-3f);
}

// S. 01.01: trees of ein_fild07 hung in the air over ein_fild10, their ground cut at the seam
TEST_CASE(neighborground_models_go_with_the_ground_cut_from_under_them) {
    Gnd ours = makeGnd(4, 1, {"grass.bmp"}, {0, 0, 0, 0}, {0.0f, 0.0f, -95.0f, 0.0f});  // world y 0, 0, 9.5, 0
    const Gnd loaded = makeGnd(6, 1, {"grass.bmp"}, {0, 0, 0, 0, 0, 0}, std::vector<float>(6, -100.0f));  // world y 10
    Gnd now = loaded;
    for (usize i : {0, 1, 2, 5}) now.cubesMutable()[i].tileUp = -1;
    const std::vector<u8> cut = cut_from_under(loaded, now, {{&ours, 0, 0, 0.0f}});
    CHECK_EQ(cut[0], 1);  // the other ground is 10 lower
    CHECK_EQ(cut[2], 0);  // it goes on at about the height
    CHECK_EQ(cut[3], 0);  // its own ground is there
    CHECK_EQ(cut[5], 1);  // nothing at all there
    CHECK_EQ(cut_from_under(loaded, now, {{&ours, 1, 0, 0.0f}})[1], 0);   // our cell 2
    CHECK_EQ(cut_from_under(loaded, now, {{&ours, 0, 0, 10.0f}})[0], 0);  // ours raised
}
