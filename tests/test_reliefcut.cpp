#include <cmath>
#include <map>
#include <tuple>

#include "microtest.hpp"
#include "world/ReliefCut.hpp"

using namespace uaro;

namespace {
void quad(std::vector<ClothVertex>& v, std::vector<u32>& ix, const f32 (&p)[4][3], f32 nx, f32 ny, f32 nz) {
    const u32 b = static_cast<u32>(v.size());
    for (int k = 0; k < 4; ++k)
        v.push_back({p[k][0], p[k][1], p[k][2], static_cast<f32>(k & 1), static_cast<f32>(k >> 1), 0, nx, ny, nz, 1, 0, 0});
    for (const u32 i : {0u, 1u, 2u, 2u, 1u, 3u}) ix.push_back(b + i);
}
f32 channel(u32 abgr, int shift) { return (static_cast<f32>((abgr >> shift) & 0xff) / 255.0f * 2.0f - 1.0f) * kCutReach; }
}  // namespace

TEST_CASE(reliefcut_goes_in_and_stays_closed) {
    // two walls meeting at an edge, y down
    std::vector<ClothVertex> v;
    std::vector<u32> ix;
    quad(v, ix, {{0, 0, 0}, {20, 0, 0}, {0, -20, 0}, {20, -20, 0}}, 0, 0, 1);
    quad(v, ix, {{20, 0, 0}, {20, 0, -20}, {20, -20, 0}, {20, -20, -20}}, 1, 0, 0);
    std::vector<std::pair<u32, u32>> runs{{0, 6}, {6, 6}};
    const auto height = [](usize, f32 u, f32 w) { return 0.5f + 0.5f * std::sin(u * 9.0f) * std::cos(w * 7.0f); };
    ReliefCut cut;
    CHECK(cutRelief(v, ix, runs, cut, height));
    CHECK(ix.size() > 600u);
    CHECK(runs[0].first == 0u);
    CHECK(runs[1].first == runs[0].second);
    CHECK(runs[1].first + runs[1].second == static_cast<u32>(ix.size()));
    std::map<std::tuple<int, int, int>, u32> at;
    bool same = true, in = true, shorter = true;
    f32 deepest = 0.0f;
    for (usize i = 0; i < ix.size(); ++i) {
        const ClothVertex& p = v[ix[i]];
        const auto key = std::make_tuple(static_cast<int>(std::lround(p.x * 64)), static_cast<int>(std::lround(p.y * 64)),
                                         static_cast<int>(std::lround(p.z * 64)));
        const auto [it, fresh] = at.emplace(key, p.abgr);
        same = same && (fresh || it->second == p.abgr);  // one place moves as one: no holes
        if (p.abgr >> 24) {
            const f32 dx = channel(p.abgr, 0), dz = channel(p.abgr, 16);
            in = in && dx < 0.02f && dz < 0.02f;
            deepest = std::min(deepest, std::min(dx, dz));
        }
        const ClothVertex& q = v[ix[i - i % 3 + (i + 1) % 3]];
        shorter = shorter && std::hypot(p.x - q.x, p.y - q.y, p.z - q.z) <= cut.edge * 1.01f;
    }
    CHECK(same);
    CHECK(in);
    CHECK(shorter);
    CHECK(deepest < -0.3f);
    CHECK(deepest >= -cut.depth - 0.02f);
}

TEST_CASE(reliefcut_leaves_alone) {
    std::vector<ClothVertex> v;
    std::vector<u32> ix;
    quad(v, ix, {{0, 0, 0}, {20, 0, 0}, {0, -20, 0}, {20, -20, 0}}, 0, 0, 1);
    const std::vector<u32> before = ix;
    std::vector<std::pair<u32, u32>> runs{{0, 6}};
    CHECK(!cutRelief(v, ix, runs, {}, [](usize, f32, f32) { return -1.0f; }));  // a cut-out
    CHECK(ix == before);
    ReliefCut few;
    few.maxTriangles = 10;  // too big a model for its share
    CHECK(!cutRelief(v, ix, runs, few, [](usize, f32, f32) { return 0.5f; }));
    CHECK(ix == before);
    CHECK(v.size() == 4u);
}

TEST_CASE(reliefcut_loose_joint_stays) {
    // one long edge against two short ones: cut differently, so the joint does not move
    std::vector<ClothVertex> v;
    std::vector<u32> ix;
    quad(v, ix, {{0, 0, 0}, {30, 0, 0}, {0, -20, 0}, {30, -20, 0}}, 0, 0, 1);
    quad(v, ix, {{0, -20, 0}, {13, -20, 0}, {0, -40, 0}, {13, -40, 0}}, 0, 0, 1);
    quad(v, ix, {{13, -20, 0}, {30, -20, 0}, {13, -40, 0}, {30, -40, 0}}, 0, 0, 1);
    std::vector<std::pair<u32, u32>> runs{{0, 18}};
    CHECK(cutRelief(v, ix, runs, {}, [](usize, f32, f32) { return 0.2f; }));
    bool still = true, others = false;
    for (const u32 i : ix) {
        if (std::fabs(v[i].y + 20.0f) < 0.01f) still = still && (v[i].abgr >> 24) == 0;
        else others = others || (v[i].abgr >> 24) != 0;
    }
    CHECK(still);
    CHECK(others);
}
