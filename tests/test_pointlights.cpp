#include "world/PointLights.hpp"

#include "microtest.hpp"

using namespace uaro;

TEST_CASE(pointlights_side_reach_and_bound) {
    std::vector<PointLight> lights{{{3.0f, 1.0f, 0.0f}, {0.9f, 0.5f, 0.2f}, 7.0f}};
    const LightProbe near = probeLights(lights, {0.0f, 1.0f, 0.0f});
    CHECK(near.lit);
    CHECK(near.ch[0].x > 0.1f);  // from the right
    CHECK_NEAR(near.ch[0].z, 0.0, 1e-6);
    CHECK(near.ch[0].w > near.ch[1].w && near.ch[1].w > near.ch[2].w);  // orange stays orange
    CHECK_NEAR(near.ch[1].w / near.ch[0].w, 0.5 / 0.9, 1e-4);
    CHECK(near.ch[0].w > probeLights(lights, {-2.0f, 1.0f, 0.0f}).ch[0].w);  // weaker further off
    const LightProbe far = probeLights(lights, {-4.0f, 1.0f, 0.0f});         // nothing at its range
    CHECK(!far.lit);
    CHECK_NEAR(far.ch[0].w, 0.0, 1e-9);
    // between two alike there is no side; inside the flame nothing blows up
    lights.push_back({{-3.0f, 1.0f, 0.0f}, {0.9f, 0.5f, 0.2f}, 7.0f});
    CHECK_NEAR(probeLights(lights, {0.0f, 1.0f, 0.0f}).ch[0].x, 0.0, 1e-6);
    const LightProbe in = probeLights(lights, {3.0f, 1.0f, 0.0f});
    CHECK(in.ch[0].w > 0.0f && in.ch[0].w < 0.8f);
    // a hundred of them: bounded
    const std::vector<PointLight> hall(100, lights[0]);
    CHECK(probeLights(hall, {2.0f, 1.0f, 0.0f}).ch[0].w < 0.8f);
    CHECK(!probeLights({}, {0.0f, 0.0f, 0.0f}).lit);
}
