#include "world/EffectLights.hpp"

#include "microtest.hpp"

using namespace uaro;

TEST_CASE(effectlights_come_up_join_and_fade) {
    EffectLights fx;
    double t = 1.0;
    fx.settle(t);
    CHECK(fx.lamps().empty());
    for (int i = 0; i < 30; ++i) {  // two flickering squares of one flame and a blue one far off
        fx.add({10.0f, 1.0f, 10.0f}, {0.5f, 0.2f, 0.1f}, i % 2 ? 4.0f : 3.0f);
        fx.add({10.5f, 1.5f, 10.0f}, {0.5f, 0.2f, 0.1f}, 2.0f);
        fx.add({20.0f, 1.0f, 10.0f}, {0.1f, 0.2f, 0.6f}, 3.0f);
        fx.settle(t += 1.0 / 60.0);
    }
    CHECK(fx.lamps().size() == 2u);
    const PointLight a = fx.lamps()[0], b = fx.lamps()[1];
    CHECK(a.color.x > 0.5f);
    CHECK(a.color.x > 2.0f * a.color.y);
    CHECK(a.color.x <= 1.0f);
    CHECK(b.color.z > 2.0f * b.color.x);
    CHECK(a.pos.x > 9.9f);
    CHECK(a.pos.x < 10.6f);
    fx.settle(t += 1.0 / 60.0);
    CHECK(fx.lamps().size() == 2u);  // fading, not gone at once
    CHECK(fx.lamps()[0].color.x < a.color.x);
    for (int i = 0; i < 60; ++i) fx.settle(t += 1.0 / 60.0);
    CHECK(fx.lamps().empty());
}

TEST_CASE(effectlights_dark_and_bounded) {
    EffectLights fx;
    fx.add({0, 0, 0}, {0, 0, 0}, 100.0f);
    fx.addTriangle({0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {1, 1, 1});
    fx.settle(1.0);
    CHECK(fx.lamps().empty());
    for (int i = 0; i < 500; ++i) fx.add({static_cast<float>(i) * 5.0f, 0, 0}, {1, 1, 1}, 1000.0f);
    fx.settle(1.1);
    CHECK(fx.lamps().size() <= 48u);
    for (const PointLight& l : fx.lamps()) CHECK(l.color.x <= 0.91f);
}
