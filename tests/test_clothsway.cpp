#include "microtest.hpp"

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
    CHECK(swayTime(0.0) > 0.0f);
}
