#include "microtest.hpp"

#include <algorithm>
#include <cmath>

#include "world/ClothSway.hpp"
#include "world/FountainWater.hpp"

using namespace uaro;

namespace {
void quad(std::vector<ClothVertex>& v, std::vector<u32>& i, f32 x0, f32 y0, f32 x1, f32 y1, f32 z) {
    const u32 b = static_cast<u32>(v.size());
    for (int k = 0; k < 4; ++k) {
        ClothVertex q{};
        q.x = k & 1 ? x1 : x0, q.y = k & 2 ? y1 : y0, q.z = z, q.nz = 1.0f, q.tx = 1.0f;
        v.push_back(q);
    }
    i.insert(i.end(), {b, b + 1, b + 3, b, b + 3, b + 2});
}
f32 area(const std::vector<ClothVertex>& v, const std::vector<u32>& i, u32 start, u32 count) {
    f32 a = 0.0f;
    for (u32 t = start; t < start + count; t += 3) {
        const ClothVertex &p = v[i[t]], &q = v[i[t + 1]], &r = v[i[t + 2]];
        a += 0.5f * ((q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x));
    }
    return a;
}
}  // namespace

static constexpr u32 kMove = 0xff00ffffu;  // a plant's colour without its shade

TEST_CASE(cloth_flag_is_cut_and_hangs_from_its_top) {
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    quad(v, i, 20, 0, 21, 30, 0);  // the pole, a rod: still
    quad(v, i, 0, 0, 10, 24, 5);   // the flag; y grows downwards
    stillCloth(v);
    std::vector<std::pair<u32, u32>> runs{{0, 6}, {6, 6}};
    CHECK(swayModel(v, i, runs, 1.0f) == 1);
    CHECK(runs[0] == std::make_pair(0u, 6u));
    CHECK(runs[1].first == 6u);
    CHECK(runs[1].second > 6u);
    CHECK(runs[1].first + runs[1].second == i.size());
    CHECK(std::fabs(area(v, i, 6, runs[1].second) - 240.0f) < 0.1f);  // the same sheet, facing the same way
    for (u32 k = 0; k < 6; ++k) CHECK((v[i[k]].abgr >> 24) == 0u);
    u32 low = 0;
    for (u32 k = 6; k < i.size(); ++k) {
        const ClothVertex& q = v[i[k]];
        if (q.y < 0.01f) CHECK((q.abgr >> 24) == 0u);
        if (q.y > 23.99f) low = q.abgr >> 24;
        CHECK(((q.abgr >> 16) & 0xff) > 250u);  // off its face
    }
    CHECK(low > 60u);
}

TEST_CASE(cloth_nothing_to_sway) {
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    std::vector<std::pair<u32, u32>> runs;
    CHECK(swayModel(v, i, runs, 1.0f) == 0);
    CHECK(isFlagModel("prt\\Flag_e_01.rsm2"));
    CHECK(isFlagModel("\xc8\xd6\xc0\xe5.rsm"));
    CHECK(!isFlagModel("prt\\house.rsm"));
    CHECK(isFlagModel("x\\\xbb\xa1\xb7\xa7\xc1\xd9" "2.rsm"));  // 빨랫줄2, washing on a line
    CHECK(isFlagModel("x\\\xc3\xb5" "1.rsm"));  // 천1, a cloth
    CHECK(!isFlagModel("x\\\xc3\xb5\xc1\xa4\xc6\xb2.rsm"));  // 천정틀, a ceiling
    CHECK(swayTime(0.0) > 0.0f);
}

TEST_CASE(cloth_names_of_plants_and_lanterns) {
    CHECK(isPlantModel("\xb3\xaa\xb9\xab\xc0\xe2\xc3\xca\xb2\xc9\\\xb3\xaa\xb9\xab" "05.rsm"));  // 나무잡초꽃\나무05, a tree
    CHECK(isPlantModel("a/\xeb\x82\x98\xeb\xac\xb4" "07.rsm"));                                    // the same in UTF-8
    CHECK(isPlantModel("hyper/tree_e_01.rsm2"));
    CHECK(isRailTexture("a\\Pron-flo-bloc.bmp") && !isRailTexture("a\\pron-flo-f.bmp"));
    CHECK(!isPlantModel("\xb3\xaa\xb9\xab\xc0\xe2\xc3\xca\xb2\xc9\\\xb9\xd9\xc0\xa7" "01.rsm"));   // 바위01, a rock there
    CHECK(!isPlantModel("a\\\xb3\xaa\xb9\xab\xbb\xf3\xc0\xda" "01.rsm"));                          // 나무상자, a wooden box
    CHECK(!isPlantModel("prt/streetlight_e_01.rsm2"));
    CHECK(isHangingModel("x\\\xc7\xd8\xba\xaf\xb0\xa1_\xb5\xee" "1.rsm"));                         // 해변가_등1
    CHECK(!isHangingModel("x\\\xc7\xd8\xba\xaf\xb0\xa1_\xb5\xee\xb1\xe2\xb5\xd5" "1.rsm"));       // its pole
}

TEST_CASE(cloth_plant_wood_stands_and_every_tier_of_leaves_moves) {
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    quad(v, i, -3, -100, 3, 0, 0);     // the stem, y down
    quad(v, i, 3, -100, 40, -80, 0);   // the upper leaf
    quad(v, i, 3, -30, 40, -10, 0);    // the lower one
    for (usize k = 0; k < v.size(); ++k) v[k].u = (k & 1 ? 0.45f : 0.05f) + (k < 4 ? 0.5f : 0.0f), v[k].v = k & 2 ? 0.9f : 0.1f;
    std::vector<u8> clear(kLeafMask * kLeafMask, 0);  // bark and leaf on one texture: see-through in its left half
    for (int y = 0; y < kLeafMask; ++y)
        for (int x = 0; x < kLeafMask / 2; ++x) clear[static_cast<usize>(y * kLeafMask + x)] = x & 1;
    std::vector<PlantRun> runs{{0, static_cast<u32>(i.size()), &clear}};
    splitLeaves(v, i, runs);
    CHECK(runs.size() == 2u);
    CHECK(!runs[0].leaf);
    CHECK(runs[0].count == 6u);
    CHECK(runs[1].leaf);
    CHECK(runs[1].start == 6u);
    CHECK(runs[1].count == 12u);
    CHECK(i.size() == 18u);
    swayPlant(v, i, runs, 1.0f);
    for (usize k = 0; k < v.size(); ++k) {
        CHECK(((v[k].abgr >> 8) & 0xff) == 0u);
        if (k < 4 || v[k].x < 4.0f) CHECK((v[k].abgr & kMove) == 0u);  // the wood, and where the leaves sit on it
        else CHECK((v[k].abgr & kMove) == (v[v.size() - 1].abgr & kMove) && (v[k].abgr >> 24) > 20u && (v[k].abgr & 0xff) > 10u);
        CHECK(std::fabs(std::hypot(v[k].nx, v[k].ny, v[k].nz) - 1.0f) < 0.01f);
    }
}

TEST_CASE(cloth_grass_bends_and_a_bare_tree_does_not) {
    for (const f32 tall : {10.0f, 60.0f}) {
        std::vector<ClothVertex> v;
        std::vector<u32> i;
        quad(v, i, -3, -tall, 3, 0, 0);
        std::vector<PlantRun> runs{{0, 6}};
        splitLeaves(v, i, runs);
        swayPlant(v, i, runs, 1.0f);
        for (const ClothVertex& q : v) CHECK(((q.abgr & kMove) != 0u) == (tall < 20.0f && q.y < -1.0f));
    }
}

TEST_CASE(cloth_lantern_hangs_from_its_top) {
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    quad(v, i, -2, -6, 2, 0, 0);
    swayHanging(v, 1.0f);
    for (const ClothVertex& q : v) CHECK((q.abgr >> 24) == (q.y < -5.0f ? 0u : 48u));
}

TEST_CASE(cloth_lamps_of_a_palm_swing_on_their_ropes) {
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    quad(v, i, -2, -60, 2, 0, 0);        // the trunk
    quad(v, i, 9.8f, -48, 10.2f, -40, 0);  // a rope off the middle of nothing but the first lamp
    quad(v, i, 6, -40, 14, -30, 0);      // the lamps
    quad(v, i, -20, -45, -12, -35, 0);
    std::vector<PlantRun> runs{{0, 12, nullptr, false, 0}, {12, 12, nullptr, false, 1}};
    CHECK_EQ(swayLamps(v, i, runs, {"a/bark.bmp", "a/TREE4_3.bmp"}, 1.0f), 2);
    CHECK_EQ(i.size(), usize{24});
    CHECK_EQ(runs.size(), usize{3});  // trunk, rope, lamps
    CHECK(!runs[0].leaf && runs[0].count == 6 && runs[1].leaf && runs[1].count == 6 && runs[2].leaf);
    for (const PlantRun& r : runs)
        for (u32 k = r.start; k < r.start + r.count; ++k) {
            const ClothVertex& q = v[i[k]];
            const f32 hook = q.x > 5.0f ? 48.0f : 45.0f, deep = r.leaf ? (hook + q.y) / 32.0f * 255.0f : 0.0f;
            CHECK(std::fabs(static_cast<f32>(q.abgr >> 24) - deep) < 1.0f);
            CHECK_EQ(q.abgr >> 8 & 0xffu, r.leaf ? 0xffu : 0u);
        }
    std::vector<PlantRun> none{{0, 6}};
    CHECK_EQ(swayLamps(v, i, none, {"a/bark.bmp"}, 1.0f), 0);
    CHECK(isPlantModel("\xed\x95\xb4\xeb\xb3\x80\xea\xb0\x80_\xed\x8c\x8c\xeb\x9d\xbc\xec\x86\x94" "1.rsm"));
    CHECK(!isPlantModel("\xed\x8c\x8c\xeb\x9d\xbc\xec\x86\x94" "1.rsm"));  // Al De Baran's is cloth
}

TEST_CASE(cloth_vine_is_held_above_and_stays_in_its_sheet) {
    for (const f32 down : {1.0f, -1.0f}) {
        std::vector<ClothVertex> v;
        std::vector<u32> i;
        quad(v, i, -20, down > 0.0f ? -80.0f : 0.0f, 20, down > 0.0f ? 0.0f : 80.0f, 0);
        std::vector<std::pair<u32, u32>> runs{{0, 6}};
        CHECK_EQ(swayVines(v, i, runs, down), 1);
        CHECK(runs[0].second == i.size() && i.size() == 6 * 64);
        const f32 top = -80.0f * std::max(down, 0.0f) + 80.0f * std::max(-down, 0.0f);
        for (const u32 k : i) {
            const f32 low = std::fabs(v[k].y - top) / 80.0f, a = static_cast<f32>(v[k].abgr >> 24) / 255.0f * 32.0f;
            CHECK(std::fabs(a - 4.0f * std::pow(low, 1.25f)) < 0.07f);
            CHECK_EQ(v[k].abgr >> 8 & 0xffu, 0xa0u);
            CHECK(std::abs(static_cast<int>(v[k].abgr >> 16 & 0xffu) - 128) < 2);  // the sheet faces z: it goes along x
        }
    }
    std::vector<ClothVertex> v;  // a creeper on the ground
    std::vector<u32> i;
    quad(v, i, -20, -1, 20, 0, 0);
    for (ClothVertex& q : v) std::swap(q.y, q.z);
    std::vector<std::pair<u32, u32>> runs{{0, 6}};
    CHECK_EQ(swayVines(v, i, runs, 1.0f), 0);
    CHECK(isVineModel("a/\xeb\x84\x9d\xec\xbf\xa8" "01.rsm") && !isVineModel("a/\xec\x9d\xb4\xeb\x8f\x99\xeb\x8d\xa9\xea\xb5\xb4" "01.rsm"));
}

TEST_CASE(cloth_leaves_of_what_is_no_plant) {
    CHECK(isPlantModel("\xec\x9c\xa0\xeb\x85\xb8_\xeb\x8d\xa4\xeb\xb8\x94" "1.rsm") && leafRule("\xec\x9c\xa0\xeb\x85\xb8_\xeb\x8d\xa4\xeb\xb8\x94" "1.rsm").soft == 0.0f);  // a bush, misspelt
    CHECK(isPlantModel("\xb9\xfa\xc5\xeb.rsm") && leafRule("\xb9\xfa\xc5\xeb.rsm").soft > 0.0f);  // a beehive with leaves
    CHECK(isSwingingModel("x\\\xb9\xfa\xc5\xeb.rsm", {}) && isSwingingModel("x\\\xb9\xa6\xb8\xa3\xb4\xd2\xb4\xd9\xb8\xae" "02.rsm", {}));  // it and a rope bridge swing
    CHECK(!isSwingingModel("x\\\xb3\xaa\xb9\xab" "01.rsm", {}) && !isSwingingModel("x\\flag.rsm", {}));  // a tree and a flag are the wind's
    const std::string sign = "x\\\xb0\xa3\xc6\xc7_\xb5\xb5\xb1\xb8\xc1\xa1.rsm";  // Comodo's, a wind's too; another town's is not
    CHECK(!isSwingingModel(sign, {"be_tosign.bmp"}) && isSwingingModel(sign, {"other.bmp"}));
    const LeafRule pot = leafRule("\xec\x9c\xa0\xeb\x85\xb8_\xed\x99\x94\xeb\xb6\x84.rsm"), face = leafRule("\xec\x9b\x80\xeb\xb0\x9c\xeb\x9d\xbc-\xeb\x8d\x98\xec\xa0\x84\xec\x9e\x85\xea\xb5\xac.rsm");
    CHECK(pot.soft > 0.0f && isPlantModel("\xec\x9c\xa0\xeb\x85\xb8_\xed\x99\x94\xeb\xb6\x84.rsm") && face.hang > 0.0f);
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    quad(v, i, -2, -10, 2, 0, 0);     // the pot
    quad(v, i, -6, -20, 6, -10, 0);   // its leaves
    quad(v, i, 2, -1, 4, 0, 0);       // its foot
    const std::vector<PlantRun> runs{{0, 6}, {6, 12, nullptr, true}};
    swayPlant(v, i, runs, 1.0f, pot);
    for (usize k = 0; k < v.size(); ++k) CHECK((v[k].abgr >> 24 != 0u) == (k >= 4 && k < 8 && (v[k].y < -15.0f || std::fabs(v[k].x) > 3.0f)));
}

TEST_CASE(cloth_sail_bellies_between_its_rims) {
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    quad(v, i, -40, -60, 40, 0, 0);    // the canvas
    quad(v, i, -40, -70, 40, -60, 0);  // the yard above it, on the same texture
    for (usize k = 0; k < 4; ++k) v[k].u = k & 1 ? 0.9f : 0.1f, v[k].v = k & 2 ? 0.95f : 0.5f;
    for (usize k = 4; k < 8; ++k) v[k].u = k & 1 ? 0.9f : 0.1f, v[k].v = k & 2 ? 0.4f : 0.3f;
    stillCloth(v);
    std::vector<std::pair<u32, u32>> runs{{0, 12}};
    CHECK(isSailTexture("x\\al-ship5.bmp"));
    CHECK(swaySails(v, i, runs, {"x\\al-ship5.bmp"}) == 1);
    CHECK(runs[0].second == static_cast<u32>(i.size()));
    CHECK(std::fabs(std::fabs(area(v, i, 0, static_cast<u32>(i.size()))) - 80.0f * 70.0f) < 1.0f);
    u32 most = 0;
    for (const u32 k : i) {
        const ClothVertex& q = v[k];
        const bool rim = q.y > -0.01f || q.y < -59.99f || std::fabs(q.x) > 39.99f;
        if (rim) CHECK((q.abgr >> 24) == 0u);
        most = std::max(most, q.abgr >> 24);
    }
    CHECK(most > 40u);
    CHECK(swaySails(v, i, runs, {"mast.bmp"}) == 0);
}

// S. 26.12: tents and awnings billow between what holds them; the frame stands.
TEST_CASE(clothsway_awning_moves_off_its_frame) {
    CHECK(isCanvasTexture("\xc7\xc1\xb7\xd0\xc5\xd7\xb6\xf3\\PRON-frm2.bmp"));
    CHECK(!isCanvasTexture("pron-frm1.bmp"));
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    const auto quad4 = [&](f32 x0, f32 y0, f32 z0, f32 x1, f32 y1, f32 z1, f32 v0) {  // slopes along z
        const u32 b = static_cast<u32>(v.size());
        for (int k = 0; k < 4; ++k) {
            ClothVertex q{};
            q.x = (k & 1) ? x1 : x0, q.y = (k & 2) ? y1 : y0, q.z = (k & 2) ? z1 : z0;
            q.u = (k & 1) ? 0.9f : 0.1f, q.v = (k & 2) ? v0 + 0.3f : v0;
            q.ny = -1.0f;
            v.push_back(q);
        }
        for (const u32 k : {0u, 1u, 2u, 2u, 1u, 3u}) i.push_back(b + k);
    };
    quad4(-20, -40, 0, 20, -30, 20, 0.65f);  // the awning: from the ridge down to its free edge (y grows downwards)
    quad4(-20, 0, 0, 20, 0, 20, 0.1f);       // the goods below, on the same texture
    std::vector<PlantRun> runs{{0, 12}};
    CHECK_EQ(swayCanvas(v, i, runs, {"pron-frm2.bmp"}, 1.0f), 2);
    CHECK_EQ(runs.size(), usize{2});
    for (const PlantRun& r : runs) {
        u32 most = 0;
        for (u32 k = r.start; k < r.start + r.count; ++k) {
            const ClothVertex& q = v[i[k]];
            most = std::max(most, q.abgr >> 24);
            if (r.leaf && q.y < -39.9f) CHECK_EQ(q.abgr >> 24, 0u);  // the ridge is held
            if (r.leaf) CHECK_EQ((q.abgr >> 8) & 255u, 0xb4u);
        }
        CHECK(r.leaf ? most > 20u : most == 0u);
    }
}

TEST_CASE(clothsway_no_canvas_changes_nothing) {
    std::vector<ClothVertex> v(3);
    std::vector<u32> i{0, 1, 2};
    std::vector<PlantRun> runs{{0, 3}};
    CHECK_EQ(swayCanvas(v, i, runs, {"wall.bmp"}, 1.0f), 0);
    CHECK_EQ(runs.size(), usize{1});
    CHECK_EQ(v.size(), usize{3});
}

// S. 26.12: an awning on a house, a sign's strings, and what looks like cloth but is not.
TEST_CASE(clothsway_house_awning_hanging_things_and_solid_parts) {
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    const auto quad = [&](f32 y0, f32 z0, f32 y1, f32 z1, f32 u0, f32 u1, f32 v0, f32 v1) {
        const u32 b = static_cast<u32>(v.size());
        for (int k = 0; k < 4; ++k) {
            ClothVertex q{};
            q.x = (k & 1) ? 20.0f : -20.0f, q.y = (k & 2) ? y1 : y0, q.z = (k & 2) ? z1 : z0;
            q.u = (k & 1) ? u1 : u0, q.v = (k & 2) ? v1 : v0;
            v.push_back(q);
        }
        for (const u32 k : {0u, 1u, 2u, 2u, 1u, 3u}) i.push_back(b + k);
    };
    const auto most = [&](const PlantRun& r) {
        u32 m = 0;
        for (u32 k = r.start; k < r.start + r.count; ++k) m = std::max(m, v[i[k]].abgr >> 24);
        return m;
    };
    quad(-200, 0, 0, 0, 0.0f, 0.6f, 0.45f, 1.0f);    // the wall, 200 high
    quad(-50, 0, -42, 14, 0.0f, 0.75f, 0.0f, 0.2f);  // its awning, 8 high
    std::vector<PlantRun> runs{{0, 12}};
    CHECK_EQ(swayCanvas(v, i, runs, {"AL-hou-w4.bmp"}, 1.0f), 2);
    CHECK_EQ(runs.size(), usize{2});
    for (const PlantRun& r : runs) CHECK(r.leaf ? most(r) > 20u : most(r) == 0u);

    v.clear(), i.clear();
    quad(-60, 0, -30, 0, 0.40f, 0.75f, 0.14f, 0.54f);  // things on strings: held at the top
    runs = {{0, 6}};
    CHECK_EQ(swayCanvas(v, i, runs, {"pay_gan copy.bmp"}, 1.0f), 2);
    CHECK(most(runs[0]) > 20u);
    for (u32 k = 0; k < runs[0].count; ++k)
        if (v[i[k]].y < -59.9f) CHECK((v[i[k]].abgr >> 24) <= 1u);

    v.clear(), i.clear();
    quad(-60, 0, -30, 0, 0.14f, 0.25f, 0.05f, 0.16f);  // the end of a pole drawn inside the cloth's part
    runs = {{0, 6}};
    CHECK_EQ(swayCanvas(v, i, runs, {"desert_tent03.bmp"}, 1.0f), 0);
}

TEST_CASE(clothsway_crown_is_thickened_and_dark_inside) {
    // a trunk and one leaf sheet across it, y down
    std::vector<ClothVertex> v;
    const auto add = [&](f32 x, f32 y, f32 z) { v.push_back({x, y, z, 0, 0, 0, 0, 0, 1, 1, 0, 0}); };
    add(-1, 0, 0), add(1, 0, 0), add(0, -40, 0);
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i) add(-20.0f + 20.0f * i, -20.0f - 20.0f * j, 0);
    std::vector<u32> ix{0, 1, 2};
    for (u32 j = 0; j < 2; ++j)
        for (u32 i = 0; i < 2; ++i) {
            const u32 a = 3 + j * 3 + i;
            for (u32 k : {a, a + 1, a + 4, a, a + 4, a + 3}) ix.push_back(k);
        }
    std::vector<PlantRun> runs{{0, 3, nullptr, false, 0}, {3, 24, nullptr, true, 1}};
    const std::vector<u32> before = ix;
    thickenCrown(v, ix, runs);
    CHECK(runs[0].count == 3 && runs[1].start == 3 && runs[1].count == 48);
    CHECK(ix.size() == 51 && v.size() == 21);
    CHECK(runs[0].inner == 0 && runs[1].inner == 24);  // left out far off
    CHECK(std::equal(before.begin(), before.end(), ix.begin()));  // the outer sheets as they were, and first
    bool inside = true;
    for (usize i = 12; i < v.size(); ++i) inside = inside && std::hypot(v[i].x, v[i].z) < 20.0f && std::fabs(v[i].y + 40.0f) < 20.0f;
    CHECK(inside);
    swayPlant(v, ix, runs, 1.0f);
    const auto dark = [&](u32 i) { return (v[i].abgr >> 16) & 0xffu; };
    CHECK(dark(7) > dark(9) + 60);   // the middle against the top corner
    CHECK(dark(3) > dark(9));        // below against above
    CHECK((v[0].abgr & 0x00ff0000u) == 0);
    // a small bush is left as it is
    std::vector<ClothVertex> low(v.begin(), v.begin() + 3);
    for (ClothVertex& q : low) q.y *= 0.2f;
    std::vector<u32> lx{0, 1, 2};
    std::vector<PlantRun> lr{{0, 3, nullptr, true, 0}};
    thickenCrown(low, lx, lr);
    CHECK(lx.size() == 3 && low.size() == 3 && lr[0].inner == 0);
}

TEST_CASE(fountain_ring_without_its_stone_edges) {
    struct P { f32 x, y, z; };
    std::vector<P> ring{{15.0f, 1.0f, 3.0f}, {5.0f, 1.0f, -7.0f}, {9.0f, 1.0f, 3.0f}};  // about (5, 3): 10, 10 and 4 away
    fountainRim(ring, 5.0f, 3.0f, {0.5f, 0.25f});
    CHECK(std::fabs(ring[0].x - 12.0f) < 1e-3f && std::fabs(ring[1].z + 4.0f) < 1e-3f);  // 3 nearer
    CHECK(std::fabs(ring[2].x - 10.5f) < 1e-3f);                                         // 1.5 farther out
    const FountainRule* r = fountainRule("\xbf\xdc\xba\xce\xbc\xd2\xc7\xb0/\xb5\xbf\xbb\xf3""01.rsm");  // prt_gld
    CHECK(r && r->up[0].tex && fountainTexture(*r, r->tex[0], 1) && r->rim[0].out > 0.1f && r->rim[1].out > 0.1f);
}

TEST_CASE(cloth_sign_swings_stiff_on_its_hook) {
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    quad(v, i, -6, -30, 6, -24, 0);  // the bracket
    quad(v, i, -3, -27, 3, 0, 1);    // the board on its chains
    std::vector<std::pair<u32, u32>> runs{{0, 12}};
    const std::string sign = "\xec\x9c\xa0\xeb\x85\xb8_\xeb\xac\xb4\xea\xb8\xb0\xec\xa0\x90\xea\xb0\x84\xed\x8c\x90" ".rsm";
    CHECK_EQ(swaySign(v, i, runs, {"a/other.bmp"}, sign, 1.0f), 0);  // a namesake
    CHECK_EQ(swaySign(v, i, runs, {"a/w_signboard.bmp"}, "door.rsm", 1.0f), 0);
    CHECK_EQ(swaySign(v, i, runs, {"a/w_signboard.bmp"}, sign, 1.0f), 2);
    CHECK(runs[0].first == 0 && runs[0].second == 12 && i.size() == 12);
    for (const u32 k : i) {
        const u32 c = v[k].abgr;
        if (v[k].z < 0.5f) {
            CHECK_EQ(c >> 24, 0u);
            continue;
        }
        CHECK_EQ(c >> 8 & 0xffu, 0xd0u);
        CHECK(std::abs(static_cast<int>(c & 0xffu) - 128) < 2 && (c >> 16 & 0xffu) > 250u);  // off its face, along z
        const f32 deep = static_cast<f32>(c >> 24) / 255.0f * 32.0f;
        CHECK(std::fabs(deep - (v[k].y < -1.0f ? 0.0f : 27.0f)) < 0.2f);
    }
    std::vector<ClothVertex> w;  // a great one: the coarse measure
    std::vector<u32> j;
    quad(w, j, -20, -200, 20, -190, 0);
    quad(w, j, -10, -180, 10, 0, 1);
    runs = {{0, 12}};
    CHECK_EQ(swaySign(w, j, runs, {"a/w_signboard.bmp"}, sign, 1.0f), 2);
    CHECK_EQ(w[j.back()].abgr >> 8 & 0xffu, 0xe0u);
}

TEST_CASE(cloth_crown_laid_on_a_tree_goes_whole) {
    const std::string crown = "\xec\x97\xac\xea\xb4\x80\xeb\x82\x98\xeb\xad\x87\xec\x9e\x8e" "01.rsm";
    const LeafRule rule = leafRule(crown);
    CHECK(isPlantModel(crown) && rule.hang > 0.0f);
    CHECK(isPlantModel("\xeb\x8d\xa9\xec\xbf\xa8" "02.rsm") && isVineModel("\xeb\x8d\xa9\xec\xbf\xa8" "02.rsm"));  // Rachel's creepers
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    quad(v, i, -10, -8, 10, 0, 0);
    std::vector<PlantRun> one(1);
    one[0].count = 6, one[0].leaf = true;
    swayPlant(v, i, one, 1.0f, rule);
    for (const ClothVertex& q : v) CHECK((q.abgr >> 24) >= 17u && (q.abgr >> 16 & 0xffu) == 0u);
}

TEST_CASE(cloth_low_flowers_bend_whole) {
    const LeafRule rule = leafRule("\xed\x92\x80" "04.rsm");
    CHECK(rule.whole && rule.soft == 0.0f && !leafRule("\xeb\x91\xa5\xea\xb7\xbc\xea\xbd\x83\xeb\xb0\xad.rsm").whole);  // not a bed with its fence
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    quad(v, i, -4, -8, 4, 0, 0);   // a blade
    quad(v, i, -1, -6, 1, -4, 1);  // its flowers
    std::vector<PlantRun> runs(2);
    runs[0].count = 6, runs[1].start = 6, runs[1].count = 6, runs[1].leaf = true;
    swayPlant(v, i, runs, 1.0f);
    CHECK_EQ(v[0].abgr >> 24, 0u);
    swayPlant(v, i, runs, 1.0f, rule);
    CHECK(v[0].abgr >> 24 > 5u && v[4].abgr >> 24 > 0u);
}

// Einbroch's firs: a cone of branches is held in the middle, its rim moves 0.65 of a unit (S. 01.01: half of what it was).
TEST_CASE(cloth_fir_skirt_moves_at_its_rim) {
    const LeafRule rule = leafRule("\xed\x95\x84\xeb\x93\x9c\xeb\x82\x98\xeb\xac\xb4" "01.rsm");
    CHECK(rule.skirt);
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    quad(v, i, 0, -8, 10, 0, 0);
    std::vector<PlantRun> runs(1);
    runs[0].count = 6, runs[0].leaf = true;
    swayPlant(v, i, runs, 1.0f, rule);
    u32 least = 255, most = 0;
    for (const ClothVertex& p : v) least = std::min(least, p.abgr >> 24), most = std::max(most, p.abgr >> 24);
    CHECK(least <= 1u && most >= 20u && most <= 22u);
}

TEST_CASE(cloth_crystals_spin) {
    CHECK(isSpinningModel("a\\" "\xec\x88\x98\xec\xa0\x95\xec\xb2\xb4\xeb\xb8\x94\xeb\xa3\xa8" "03.rsm") && !isSpinningModel("\xec\x88\x98\xec\xa0\x95\xec\xb2\xb4\xeb\xb8\x94\xeb\xa3\xa8" "01.rsm"));
    std::vector<ClothVertex> v(1);
    spinModel(v);
    CHECK((v[0].abgr >> 8 & 0xffu) == 0xf0u && v[0].abgr >> 24 == 0xffu);
}

TEST_CASE(cloth_balloons_go_whole_on_their_strings) {
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    quad(v, i, -2, -6, 2, 0, 0);   // the pot
    quad(v, i, -1, -20, 0, -4, 0);  // a string
    for (int k = 0; k < 16; ++k) quad(v, i, -3, -26, 3, -20, 0.1f);  // its balloon
    const std::string bunch = "\xed\x9c\x98\xea\xb2\x94_" "\xed\x92\x8d\xec\x84\xa0" "01.rsm";
    CHECK_EQ(swayBalloons(v, i, "pot.rsm", 1.0f), 0);
    CHECK_EQ(swayBalloons(v, i, bunch, 1.0f), 1);
    CHECK_EQ(v[0].abgr, 0u);
    for (usize k = 8; k < v.size(); ++k) CHECK_EQ(v[k].abgr, v[4].abgr);  // as the top of the string
    CHECK_EQ(v[4].abgr >> 24, static_cast<u32>(16.0f / 32.0f * 255.0f + 0.5f));
    CHECK_EQ(v[6].abgr >> 24, 0u);  // where it is held
}

TEST_CASE(cloth_goods_hang_stiff_under_an_awning) {
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    quad(v, i, -3, -20, 3, -8, 0);
    for (usize k = 0; k < 4; ++k) v[k].u = k & 1 ? 0.3f : 0.0f, v[k].v = k & 2 ? 0.45f : 0.0f;
    std::vector<PlantRun> runs(1);
    runs[0].count = 6;
    CHECK_EQ(swayCanvas(v, i, runs, {"a/hu_fru03.bmp"}, 1.0f), 2);
    CHECK_EQ(i.size(), usize{6});
    for (const u32 k : i) {
        CHECK_EQ(v[k].abgr >> 8 & 0xffu, 0xd0u);
        CHECK_EQ(v[k].abgr >> 24, v[k].y < -9.0f ? 0u : static_cast<u32>(12.0f / 32.0f * 255.0f + 0.5f));
    }
}

namespace {
// As quad(), its picture from (u0, v0) to (u1, v1).
void sheet(std::vector<ClothVertex>& v, std::vector<u32>& i, f32 x0, f32 y0, f32 x1, f32 y1, f32 z, f32 u0, f32 v0, f32 u1, f32 v1) {
    quad(v, i, x0, y0, x1, y1, z);
    for (int k = 0; k < 4; ++k) {
        ClothVertex& q = v[v.size() - 4 + static_cast<usize>(k)];
        q.u = k & 1 ? u1 : u0, q.v = k & 2 ? v1 : v0;
    }
}
}  // namespace

TEST_CASE(cloth_lantern_and_its_chain_hang_on_one_hook) {
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    sheet(v, i, 0, 0, 10, 2, 0, 0.0f, 0.5f, 1.0f, 0.9f);        // the wall
    sheet(v, i, 4, 2, 5, 8, 0, 0.35f, 0.02f, 0.6f, 0.12f);      // the chain, y grows downwards
    sheet(v, i, 3, 8, 6, 12, 0.2f, 0.83f, 0.02f, 0.93f, 0.28f);  // the lantern under it
    sheet(v, i, 20, 0, 23, 4, 0, 0.83f, 0.02f, 0.93f, 0.28f);   // one more, but part of a larger piece: it stands
    sheet(v, i, 23, 0, 26, 4, 0, 0.93f, 0.02f, 1.0f, 0.28f);
    stillCloth(v);
    std::vector<PlantRun> runs{{0, static_cast<u32>(i.size())}};
    CHECK(swayCanvas(v, i, runs, {"a\\prihouse01.bmp"}, 1.0f) == 4);
    bool hung = false;
    for (const PlantRun& r : runs)
        for (u32 t = r.start; t < r.start + r.count; ++t) {
            const ClothVertex& q = v[i[t]];
            const u32 a = q.abgr >> 24;
            if (!r.leaf) {
                CHECK(a == 0);
                continue;
            }
            hung = true;
            CHECK(((q.abgr >> 8) & 0xff) == 0xff);
            CHECK(std::fabs(static_cast<f32>(a) / 255.0f * 32.0f - (q.y - 2.0f)) < 0.1f);  // as deep as it is under the chain's top
        }
    CHECK(hung);
}

TEST_CASE(cloth_beads_hang_each_to_its_own_time) {
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    sheet(v, i, 0, 9, 12, 0, 0, 0.5f, 0.65f, 0.5f, 0.98f);
    for (ClothVertex& q : v) q.u = q.y > 1.0f ? 0.5f : 0.87f, q.v = q.x > 1.0f ? 0.98f : 0.65f;  // the strings lie along u
    stillCloth(v);
    std::vector<PlantRun> runs{{0, 6}};
    CHECK(swayCanvas(v, i, runs, {"rc_st007.bmp"}, 1.0f) == 2);
    u32 lo = 255, hi = 0;
    for (const u32 k : i) {
        const ClothVertex& q = v[k];
        CHECK(std::fabs(static_cast<f32>(q.abgr >> 24) / 255.0f * 32.0f - q.y) < 0.1f);
        if (q.y < 0.01f) lo = std::min(lo, q.abgr & 0xff), hi = std::max(hi, q.abgr & 0xff);
    }
    CHECK(hi > lo + 10);
}

TEST_CASE(cloth_awning_and_wall_flag_rattle) {
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    sheet(v, i, 0, 0, 11, 8, 0, 0.0f, 0.0f, 0.0f, 0.0f);
    for (ClothVertex& q : v) q.u = q.y > 1.0f ? 0.30f : 0.01f, q.v = q.x > 1.0f ? 0.88f : 0.53f;
    stillCloth(v);
    std::vector<PlantRun> runs{{0, 6}};
    CHECK(swayCanvas(v, i, runs, {"lt_o002.bmp"}, 1.0f) == 2);
    for (const u32 k : i) {
        CHECK(((v[k].abgr >> 8) & 0xff) == 0xbb);
        if (v[k].x < 0.01f) CHECK((v[k].abgr >> 24) <= 2);   // at the pole
        if (v[k].x > 10.9f) CHECK((v[k].abgr >> 24) > 40);
    }
}

TEST_CASE(cloth_bridges_by_name) {
    CHECK(isBridgeModel("a\\" "\xb4\xd9\xb8\xae" "02.rsm") && isBridgeModel("\xeb\x8b\xa4\xeb\xa6\xac" "01.rsm"));
    CHECK(!isBridgeModel("\xbb\xe7\xb4\xd9\xb8\xae.rsm") && !isBridgeModel("\xec\x82\xac\xeb\x8b\xa4\xeb\xa6\xac.rsm"));  // a ladder
}
