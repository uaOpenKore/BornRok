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
template <class F>
struct Heights final : HeightReader {  // f(batch, u, v), < 0 = no relief
    explicit Heights(F f) : at(f) {}
    bool has(usize batch) const override { return at(batch, 0.5f, 0.5f) >= 0.0f; }
    void read(usize batch, const f32* u, const f32* v, f32* out, usize n) const override {
        for (usize i = 0; i < n; ++i) out[i] = at(batch, u[i], v[i]);
    }
    F at;
};
f32 channel(u32 abgr, int shift) { return (static_cast<f32>((abgr >> shift) & 0xff) / 255.0f * 2.0f - 1.0f) * kCutReach; }
}  // namespace

TEST_CASE(reliefcut_goes_in_and_stays_closed) {
    // two walls meeting at an edge, y down
    std::vector<ClothVertex> v;
    std::vector<u32> ix;
    quad(v, ix, {{0, 0, 0}, {20, 0, 0}, {0, -20, 0}, {20, -20, 0}}, 0, 0, 1);
    quad(v, ix, {{20, 0, 0}, {20, 0, -20}, {20, -20, 0}, {20, -20, -20}}, 1, 0, 0);
    std::vector<std::pair<u32, u32>> runs{{0, 6}, {6, 6}};
    const Heights height([](usize, f32 u, f32 w) { return 0.5f + 0.5f * std::sin(u * 9.0f) * std::cos(w * 7.0f); });
    ReliefCut cut;
    CHECK(cutRelief(v, ix, runs, cut, height));
    CHECK(ix.size() > 600u);
    // the faces go in; at the edge the two share, 30 % of the relief stands out (S. 26.12)
    const f32 most = cut.depth * 0.55f * cut.corner * cut.standOut + 0.03f;
    f32 out = 0.0f;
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
            const bool edge = p.x > 19.9f && p.z > -0.1f;
            in = in && dx < (edge ? most : 0.02f) && dz < (edge ? most : 0.02f);
            if (edge) out = std::max(out, std::max(dx, dz));
            deepest = std::min(deepest, std::min(dx, dz));
        }
        const ClothVertex& q = v[ix[i - i % 3 + (i + 1) % 3]];
        shorter = shorter && std::hypot(p.x - q.x, p.y - q.y, p.z - q.z) <= cut.edge * 1.01f;
    }
    CHECK(same);
    CHECK(in);
    CHECK(out > 0.05f);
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
    CHECK(!cutRelief(v, ix, runs, {}, Heights([](usize, f32, f32) { return -1.0f; })));  // a cut-out
    CHECK(ix == before);
    ReliefCut few;
    few.maxTriangles = 10;  // too big a model for its share
    CHECK(!cutRelief(v, ix, runs, few, Heights([](usize, f32, f32) { return 0.5f; })));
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
    CHECK(cutRelief(v, ix, runs, {}, Heights([](usize, f32, f32) { return 0.2f; })));
    bool still = true, others = false;
    for (const u32 i : ix) {
        if (std::fabs(v[i].y + 20.0f) < 0.01f) still = still && (v[i].abgr >> 24) == 0;
        else others = others || (v[i].abgr >> 24) != 0;
    }
    CHECK(still);
    CHECK(others);
}

TEST_CASE(reliefcut_roof_edge_stands_out) {
    // a flat roof, y down: its free edges only go outwards
    std::vector<ClothVertex> v;
    std::vector<u32> ix;
    quad(v, ix, {{0, -20, 0}, {20, -20, 0}, {0, -20, 20}, {20, -20, 20}}, 0, -1, 0);
    std::vector<std::pair<u32, u32>> runs{{0, 6}};
    CHECK(cutRelief(v, ix, runs, {}, Heights([](usize, f32 u, f32 w) { return 0.5f + 0.5f * std::sin(u * 9.0f) * std::cos(w * 7.0f); })));
    f32 least = 1.0f, most = 0.0f;
    bool inside = true;
    for (const u32 i : ix) {
        const f32 dx = channel(v[i].abgr, 0);
        if (v[i].x > 19.9f) least = std::min(least, dx), most = std::max(most, dx);
        else if (v[i].x > 0.1f) inside = inside && std::fabs(dx) < 0.02f;
    }
    CHECK(least > -0.02f);
    CHECK(most > 0.2f);
    CHECK(inside);
}

TEST_CASE(reliefcut_a_triangle_without_area_is_no_back_wall) {
    // a wall by itself, and the same with a sliver of no area beside it: cut alike
    const auto cutDepth = [](bool sliver) {
        std::vector<ClothVertex> v;
        std::vector<u32> ix;
        quad(v, ix, {{0, 0, 0}, {20, 0, 0}, {0, 0, 20}, {20, 0, 20}}, 0, -1, 0);
        std::vector<std::pair<u32, u32>> runs{{0, 6}};
        if (sliver) {  // its plane passes half a unit under the wall, if it had one
            const u32 b = static_cast<u32>(v.size());
            for (int k = 0; k < 3; ++k) v.push_back({40.0f, 0.5f, 5.0f, 0, 0, 0, 0, -1, 0, 1, 0, 0});
            ix.insert(ix.end(), {b, b + 1, b + 2});
            runs[0].second += 3;
        }
        CHECK(cutRelief(v, ix, runs, {}, Heights([](usize, f32, f32) { return 0.0f; })));
        f32 deepest = 0.0f;
        for (const ClothVertex& p : v)
            if (p.abgr >> 24) deepest = std::max(deepest, channel(p.abgr, 8));
        return deepest;
    };
    CHECK(cutDepth(false) > 1.0f);
    CHECK(std::fabs(cutDepth(true) - cutDepth(false)) < 0.01f);
}
