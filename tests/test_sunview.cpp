#include "microtest.hpp"
#include "world/SunView.hpp"

using namespace uaro;

namespace {
float at(const Vec4& r, const Vec3& p) { return r.x * p.x + r.y * p.y + r.z * p.z + r.w; }
}  // namespace

TEST_CASE(sunview_places_along_the_sun_ray_share_a_texel) {
    const Vec3 sun = shadowSun(radians(45.0f), radians(45.0f));
    CHECK(std::fabs(dot(sun, sun) - 1.0f) < 1e-4f);
    const SunView v = sunView(sun, {10, 2, -30}, 20.0f, 2048.0f);
    const Vec3 ground{12, 2, -28}, over = ground + sun * 3.0f;
    CHECK(std::fabs(at(v.x, ground) - at(v.x, over)) < 1e-4f);
    CHECK(std::fabs(at(v.y, ground) - at(v.y, over)) < 1e-4f);
    CHECK(at(v.z, over) < at(v.z, ground));  // the nearer to the sun, the smaller the depth
    CHECK(at(v.z, over) > 0.0f);
    CHECK(at(v.z, ground) < 1.0f);
}

TEST_CASE(sunview_moves_in_whole_texels) {
    const Vec3 sun = shadowSun(radians(45.0f), radians(45.0f));
    const SunView a = sunView(sun, {0, 0, 0}, 20.0f, 2048.0f), b = sunView(sun, {0.37f, 0, 1.93f}, 20.0f, 2048.0f);
    const Vec3 p{1, 0, 1};
    const float dx = (at(a.x, p) - at(b.x, p)) * 1024.0f, dy = (at(a.y, p) - at(b.y, p)) * 1024.0f;
    CHECK(std::fabs(dx - std::round(dx)) < 0.01f);
    CHECK(std::fabs(dy - std::round(dy)) < 0.01f);
    CHECK(std::fabs(dx) + std::fabs(dy) > 1.0f);
}

TEST_CASE(sunview_sun_is_never_flat_nor_overhead) {
    for (float lon = 0.0f; lon < 360.0f; lon += 15.0f) {
        const Vec3 s = shadowSun(radians(lon), radians(45.0f));
        CHECK(s.y > 0.59f);
        CHECK(s.y < 0.86f);
    }
}

TEST_CASE(sunview_nearest_lamps_fade_before_they_go) {
    std::vector<PointLight> all;
    for (int i = 0; i < 5; ++i) {
        PointLight l;
        l.pos = {static_cast<float>(i) * 4.0f, 0, 0};
        l.color = {1, 1, 1};
        all.push_back(l);
    }
    const auto n = nearestLamps(all, {0, 0, 0}, 3, 1.0f);
    CHECK(n.size() == 3);
    CHECK(n[0].color.x == 1.0f);
    CHECK(n[2].color.x < 0.7f);  // the fourth is only 4 cells further
    CHECK(nearestLamps(all, {0, 0, 0}, 16, 1.0f).size() == 5);
}
