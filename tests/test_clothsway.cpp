#include "microtest.hpp"

#include <algorithm>
#include <cmath>

#include "world/ClothSway.hpp"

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
        if (k < 4 || v[k].x < 4.0f) CHECK(v[k].abgr == 0u);  // the wood, and where the leaves sit on it
        else CHECK(v[k].abgr == v[v.size() - 1].abgr && (v[k].abgr >> 24) > 20u && (v[k].abgr & 0xff) > 10u);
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
        for (const ClothVertex& q : v) CHECK((q.abgr != 0u) == (tall < 20.0f && q.y < -1.0f));
    }
}

TEST_CASE(cloth_lantern_hangs_from_its_top) {
    std::vector<ClothVertex> v;
    std::vector<u32> i;
    quad(v, i, -2, -6, 2, 0, 0);
    swayHanging(v, 1.0f);
    for (const ClothVertex& q : v) CHECK((q.abgr >> 24) == (q.y < -5.0f ? 0u : 48u));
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
