#include "game/ElementDye.hpp"

#include "microtest.hpp"

#include <algorithm>

using namespace uaro;

TEST_CASE(element_colours_carry_their_strength) {
    for (int e = 1; e <= 9; ++e) {  // the shader reads the strength out of the largest part
        const Vec3 c = elementColour(static_cast<u8>(e));
        CHECK(std::max({c.x, c.y, c.z}) == 1.0f);
        for (double t = 0.2; t < 3.0; t += 0.05) {
            const Vec3 d = elementDye(static_cast<u8>(e), t);
            const float k = std::max({d.x, d.y, d.z});
            CHECK(k > 0.69f);
            CHECK(k < 0.91f);
        }
    }
}

TEST_CASE(element_dye_off) {
    for (const int e : {0, 10, 255}) {
        const Vec3 d = elementDye(static_cast<u8>(e), 1.0);
        CHECK(d.x == 0.0f && d.y == 0.0f && d.z == 0.0f);
    }
    const Vec3 start = elementDye(3, 0.0);
    CHECK(start.x == 0.0f);
}
