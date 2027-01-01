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

// The sun's shadows on "auto" (S. 30.12: by themselves under 40 % of the GPU)
namespace {
void run(uaro::ShadowGovernor& g, float load, float seconds) {
    for (float t = 0.0f; t < seconds; t += 1.0f / 60.0f) g.step(load, 1.0f / 60.0f);
}
}  // namespace

TEST_CASE(sun_shadows_come_on_under_forty_percent) {
    uaro::ShadowGovernor g;
    run(g, 0.45f, 60.0f);
    CHECK(!g.on);
    run(g, 0.35f, 3.0f);
    CHECK(!g.on);  // not at once
    run(g, 0.35f, 3.0f);
    CHECK(g.on);
    run(g, 0.60f, 60.0f);
    CHECK(g.on);  // what they cost themselves does not put them out
}

TEST_CASE(sun_shadows_go_on_a_busy_card_and_wait) {
    uaro::ShadowGovernor g;
    run(g, 0.2f, 6.0f);
    run(g, 0.9f, 3.0f);
    CHECK(!g.on);
    run(g, 0.2f, 50.0f);
    CHECK(!g.on);
    run(g, 0.2f, 15.0f);
    CHECK(g.on);
    run(g, 0.9f, 3.0f);
    run(g, 0.2f, 100.0f);
    CHECK(!g.on);  // twice as long the second time
}

TEST_CASE(sun_shadows_start_on_and_stay_until_the_card_is_busy) {
    uaro::ShadowGovernor g{true};
    run(g, 0.7f, 60.0f);
    CHECK(g.on);
    run(g, 0.9f, 3.0f);
    CHECK(!g.on);
}

TEST_CASE(sun_shadows_do_not_judge_a_map_that_loads) {
    uaro::ShadowGovernor g;
    run(g, 0.2f, 6.0f);
    g.mapChanged();
    run(g, 1.5f, 7.0f);
    CHECK(g.on);
}

namespace {
// load follows the size, as on a card whose whole time goes to the picture
void draw(uaro::ScaleGovernor& g, float loadAtOne, float seconds, bool gone = true, bool full = false) {
    for (float t = 0.0f; t < seconds; t += 1.0f / 60.0f) g.step(loadAtOne * g.scale * g.scale, 1.0f / 60.0f, gone, full);
}
}  // namespace

TEST_CASE(scale_goes_down_only_when_nothing_else_is_left) {
    uaro::ScaleGovernor g;
    g.start(1.0f);
    draw(g, 1.5f, 30.0f, false);
    CHECK(g.scale == 1.0f);
    draw(g, 1.5f, 5.0f);
    CHECK(g.scale == 0.75f);
    draw(g, 1.5f, 60.0f);
    CHECK(g.scale == 0.75f);  // 84 %: it holds
}

TEST_CASE(scale_steps_from_a_supersampled_picture_and_stops_at_half) {
    uaro::ScaleGovernor g;
    g.start(2.0f);
    draw(g, 0.5f, 4.0f);
    CHECK(g.scale == 1.5f);
    draw(g, 0.5f, 4.0f);
    CHECK(g.scale == 1.0f);
    draw(g, 9.0f, 60.0f);
    CHECK(g.scale == 0.5f);
}

TEST_CASE(scale_comes_back_to_the_players_own_and_no_further) {
    uaro::ScaleGovernor g;
    g.start(1.5f);
    draw(g, 1.0f, 6.0f);
    CHECK(g.scale == 1.0f);
    draw(g, 0.2f, 40.0f, false, true);
    CHECK(g.scale == 1.0f);  // not right away
    draw(g, 0.2f, 60.0f, false, true);
    CHECK(g.scale == 1.5f);
    draw(g, 0.1f, 200.0f, false, true);
    CHECK(g.scale == 1.5f);
}

TEST_CASE(scale_does_not_breathe) {
    uaro::ScaleGovernor g;
    g.start(1.0f);
    int changes = 0;
    float was = g.scale;
    for (int i = 0; i < 1800 * 60; ++i) {  // half an hour, the card at 67 % when it is small and too slow when it is not
        const bool small = g.scale < 1.0f;
        g.step(small ? 0.67f : 1.2f, 1.0f / 60.0f, !small, small);
        if (g.scale != was) ++changes, was = g.scale;
    }
    CHECK(changes <= 10);
}

TEST_CASE(scale_does_not_judge_a_map_that_loads) {
    uaro::ScaleGovernor g;
    g.start(1.0f);
    g.mapChanged();
    draw(g, 2.0f, 7.0f);
    CHECK(g.scale == 1.0f);
}

TEST_CASE(scale_over_the_screens_goes_before_any_detail) {
    uaro::ScaleGovernor g;
    g.start(2.0f);
    draw(g, 0.27f, 3.2f, false, true);  // 108 % at 2, all the detail there
    CHECK(g.scale == 1.5f);
    draw(g, 0.27f, 30.0f, false, true);  // 61 %: it holds
    CHECK(g.scale == 1.5f);
    draw(g, 1.5f, 30.0f, false, true);
    CHECK(g.scale == 1.0f);  // under the screen's own only when the detail is gone
}
