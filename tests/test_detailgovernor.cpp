#include "microtest.hpp"
#include "render/DetailGovernor.hpp"

using uaro::DetailGovernor;

namespace {
void run(DetailGovernor& g, float load, float seconds) {
    for (float t = 0.0f; t < seconds; t += 1.0f / 60.0f) g.step(load, 1.0f / 60.0f);
}
}  // namespace

TEST_CASE(detail_neighbours_give_way_first) {
    DetailGovernor g;
    run(g, 0.85f, 10.0f);
    CHECK(g.beyond == DetailGovernor::kFarMin);
    CHECK(g.nearby == 1.0f);
    run(g, 0.95f, 10.0f);
    CHECK(g.nearby == 0.0f);
}

TEST_CASE(detail_comes_back_at_the_card_s_own_resting_load) {
    DetailGovernor g;
    run(g, 1.1f, 20.0f);
    run(g, 0.67f, 4.0f);
    CHECK(g.nearby == 0.0f);  // not at once
    run(g, 0.67f, 30.0f);
    CHECK(g.nearby == 1.0f);
    CHECK(g.beyond == 1.0f);
}

TEST_CASE(detail_does_not_breathe) {
    // a scene that takes 0.95 of the frame with all of the near detail and 0.65 with none
    DetailGovernor g;
    int turns = 0;
    float last = g.nearby, way = 0.0f;
    for (float t = 0.0f; t < 600.0f; t += 1.0f / 60.0f) {
        g.step(0.65f + 0.30f * g.nearby, 1.0f / 60.0f);
        const float d = g.nearby - last;
        if (d * way < 0.0f) ++turns;
        if (d != 0.0f) way = d;
        last = g.nearby;
    }
    CHECK(turns <= 2);
    CHECK(g.nearby > 0.2f);  // settles where the load is between the two borders
}

TEST_CASE(detail_keeps_through_a_map_s_loading_and_single_peaks) {
    DetailGovernor g;
    for (int warp = 0; warp < 5; ++warp) {
        g.mapChanged();
        run(g, 1.0f, 5.0f);  // the textures go up
        run(g, 0.67f, 10.0f);
        run(g, 1.6f, 0.5f);  // a peak
        run(g, 0.67f, 10.0f);
    }
    CHECK(g.nearby == 1.0f);
    CHECK(g.beyond == 1.0f);
}
