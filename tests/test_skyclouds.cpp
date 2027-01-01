#include "microtest.hpp"
#include "world/SkyClouds.hpp"

#include <cmath>

using namespace uaro;

TEST_CASE(skyclouds_which_map_has_them) {
    CHECK_EQ(skyCloudKind("yuno"), 1);
    CHECK_EQ(skyCloudKind("airplane"), 4);
    CHECK_EQ(skyCloudKind("einbroch"), 3);
    CHECK_EQ(skyCloudKind("prontera"), kNoClouds);
    CHECK_EQ(skyCloudKindOfEffect(233), 2);
    CHECK_EQ(skyCloudKindOfEffect(162), kNoClouds);
}

TEST_CASE(skyclouds_fade_in_and_stay_round_the_player) {
    SkyClouds c;
    const Vec3 at{100.0f, 12.0f, 80.0f};
    std::vector<SkyClouds::Puff> seen;
    c.start(1, at, 7, false, nullptr, nullptr);
    c.visible(seen);
    CHECK(seen.empty());
    for (int i = 0; i < 60; ++i) c.advance(1.0 / 60.0 + 1e-6, at, nullptr, nullptr);
    c.visible(seen);
    CHECK_EQ(seen.size(), usize{240});
    for (usize i = 0; i < seen.size(); ++i) {
        const SkyClouds::Puff& p = seen[i];
        CHECK(p.alpha >= 177 && p.alpha <= 180);
        CHECK(p.at.y > -5.01f && p.at.y < -3.99f);  // under the town, whatever the player's height
        const f32 dx = std::abs(p.at.x - at.x), dz = std::abs(p.at.z - at.z);
        CHECK(dx > 2.0f && dx < 23.0f && dz > 2.0f && dz < 23.0f);
        CHECK(p.half > 2.0f && p.half < 3.7f);
        CHECK(p.picture < 3 && (i == 0 || p.picture >= seen[i - 1].picture));
    }
    // they come and go for ever, and follow whoever walks away
    const Vec3 far2{300.0f, 12.0f, 80.0f};
    for (int i = 0; i < 1200; ++i) c.advance(1.0 / 60.0 + 1e-6, far2, nullptr, nullptr);
    c.visible(seen);
    CHECK(seen.size() > 150);
    for (const SkyClouds::Puff& p : seen) CHECK(std::abs(p.at.x - far2.x) < 26.0f);
}

TEST_CASE(skyclouds_airship_fog_and_high_ones) {
    std::vector<SkyClouds::Puff> seen, later;
    SkyClouds c;
    const Vec3 at{0.0f, 0.0f, 0.0f};
    c.start(4, at, 3, false, nullptr, nullptr);
    for (int i = 0; i < 80; ++i) c.advance(1.0 / 60.0 + 1e-6, at, nullptr, nullptr);
    c.visible(seen);
    for (int i = 0; i < 60; ++i) c.advance(1.0 / 60.0 + 1e-6, at, nullptr, nullptr);
    c.visible(later);
    CHECK_EQ(seen.size(), usize{320});
    CHECK_EQ(later.size(), seen.size());
    for (usize i = 0; i < seen.size(); ++i) CHECK(later[i].at.x <= seen[i].at.x + 0.001f);  // one way

    c.start(3, at, 3, false, [](const void*, f32, f32) { return 5.0f; }, nullptr);
    c.advance(0.1, at, nullptr, nullptr);
    c.visible(seen);
    CHECK_EQ(seen.size(), usize{320});
    for (const SkyClouds::Puff& p : seen) CHECK(p.at.y > 6.99f && p.at.y < 7.41f);  // over its own ground
    for (int i = 0; i < 200; ++i) c.advance(1.0 / 60.0 + 1e-6, at, nullptr, nullptr);
    c.visible(seen);
    for (const SkyClouds::Puff& p : seen) CHECK(p.alpha <= 57);  // thin enough to see the town

    c.start(0, at, 3, false, nullptr, nullptr);  // from below there is nothing to see
    for (int i = 0; i < 900; ++i) c.advance(1.0 / 60.0 + 1e-6, at, nullptr, nullptr);
    c.visible(seen);
    CHECK(seen.empty());
    const Vec3 high{0.0f, 20.0f, 0.0f};
    for (int i = 0; i < 400; ++i) c.advance(1.0 / 60.0 + 1e-6, high, nullptr, nullptr);
    c.visible(seen);
    CHECK(!seen.empty());
}
