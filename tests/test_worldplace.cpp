// Neighbour maps placed round ours by the warps between them (ported from uaRO Graphics core/world_place, beta.63,
// MIT): edges touching, along the edge the warp's cell beside its landing; else touching on the world sheet.
#include <cmath>
#include <string>
#include <vector>

#include "microtest.hpp"
#include "world/WorldPlace.hpp"

using namespace uaro;

namespace {
worldplace::Map mapOf(const std::string& name, int w, int h, float l, float t, float sw, float sh, float dx, float dz) {
    worldplace::Map m;
    m.map = name;
    m.w = w, m.h = h;
    m.l = l, m.t = t, m.sw = sw, m.sh = sh;
    m.dx = dx, m.dz = dz;
    return m;
}
}  // namespace

TEST_CASE(worldplace_by_a_warp) {
    // Payon 300 x 360; pay_fild01 400 x 400 south of it; the warp at Payon's south edge (122, 27) lands at (333, 356)
    worldplace::Map ours = mapOf("payon", 300, 360, 967, 746, 46, 57, 0, 0);
    std::vector<worldplace::Map> theirs = {mapOf("pay_fild01", 400, 400, 936, 804, 58, 57, -172.4f, -400.0f)};
    worldplace::place(ours, theirs, {{"payon", 122, 27, "pay_fild01", 333, 356}});
    CHECK(std::fabs(theirs[0].dx + 161.0f) < 1e-3f);  // (122 - 150) - (333 - 200): the bridges meet
    CHECK(std::fabs(theirs[0].dz + 380.0f) < 1e-3f);  // 180 + 200: the edges touch
    CHECK_EQ(theirs[0].via, 2);
    std::vector<worldplace::Map> back = {mapOf("pay_fild01", 400, 400, 936, 804, 58, 57, -172.4f, -400.0f)};
    worldplace::place(ours, back, {{"pay_fild01", 333, 360, "payon", 122, 31}});  // the warp back alike
    CHECK(std::fabs(back[0].dx + 161.0f) < 1e-3f && std::fabs(back[0].dz + 380.0f) < 1e-3f);
}

TEST_CASE(worldplace_touching_without_a_warp) {
    worldplace::Map ours = mapOf("a", 400, 400, 100, 100, 58, 57, 0, 0);
    std::vector<worldplace::Map> theirs = {mapOf("b", 360, 400, 159, 104, 53, 57, 410.0f, -27.0f)};
    worldplace::place(ours, theirs, {});
    CHECK(std::fabs(theirs[0].dx - 380.0f) < 1e-3f);
    CHECK(std::fabs(theirs[0].dz + 27.0f) < 1e-3f);
    CHECK_EQ(theirs[0].via, 1);
}

TEST_CASE(worldplace_a_corner_by_the_ones_placed) {
    worldplace::Map ours = mapOf("o", 400, 400, 100, 100, 58, 58, 0, 0);
    std::vector<worldplace::Map> theirs = {mapOf("n", 400, 400, 100, 42, 58, 58, 0.0f, 400.0f),
                                           mapOf("e", 400, 360, 158, 100, 58, 52, 400.0f, -20.0f),
                                           mapOf("ne", 400, 400, 158, 42, 58, 58, 400.0f, 400.0f)};
    worldplace::place(ours, theirs, {{"o", 230, 395, "n", 200, 6}});
    CHECK(std::fabs(theirs[0].dx - 30.0f) < 1e-3f && std::fabs(theirs[0].dz - 400.0f) < 1e-3f);
    CHECK_EQ(theirs[0].via, 2);
    CHECK(std::fabs(theirs[1].dx - 400.0f) < 1e-3f);
    CHECK(std::fabs(theirs[2].dx - 430.0f) < 1e-3f);
    CHECK(std::fabs(theirs[2].dz - 360.0f) < 1e-3f);
}

TEST_CASE(worldplace_leaves_odd_warps) {
    worldplace::Map ours = mapOf("o", 400, 400, 100, 100, 58, 58, 0, 0);
    std::vector<worldplace::Map> theirs = {mapOf("s", 400, 400, 100, 158, 58, 58, 0.0f, -400.0f)};
    worldplace::place(ours, theirs, {{"o", 200, 200, "s", 200, 390}});  // a door in the middle of the map
    CHECK_EQ(theirs[0].via, 1);
    CHECK(std::fabs(theirs[0].dx) < 1e-3f && std::fabs(theirs[0].dz + 400.0f) < 1e-3f);
    std::vector<worldplace::Map> far = {mapOf("s", 400, 400, 100, 158, 58, 58, 0.0f, -400.0f)};
    worldplace::place(ours, far, {{"o", 395, 4, "s", 5, 396}});  // 390 cells aside of the sheet's place
    CHECK_EQ(far[0].via, 1);
    CHECK(std::fabs(far[0].dx) < 1e-3f);
}

TEST_CASE(worldplace_drops_a_map_over_ours) {
    worldplace::Map ours = mapOf("o", 312, 392, 812, 587, 58, 56, 0, 0);
    std::vector<worldplace::Map> theirs = {mapOf("n", 400, 400, 812, 529, 58, 58, 0.0f, 400.0f),
                                           mapOf("g", 320, 320, 830, 560, 32, 32, 7.0f, 221.0f)};
    worldplace::place(ours, theirs, {{"o", 156, 388, "n", 200, 10}, {"n", 200, 8, "g", 160, 300}});
    CHECK(theirs[0].keep && theirs[0].via == 2);
    CHECK(!theirs[1].keep);
}
