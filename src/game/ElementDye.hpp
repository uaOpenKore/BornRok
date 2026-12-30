#pragma once

#include "core/Types.hpp"
#include "core/math/Math.hpp"

#include <cmath>

namespace uaro {

// The colour a marked monster is drawn in (S. 2026-12-30): the element it is weakest to, as uAthena's 0x7b03 names it
// (1 water, 2 earth, 3 fire, 4 wind, 5 poison, 6 holy, 7 dark, 8 ghost, 9 undead). 0 or unknown: none (black).
// The largest part is always 1: the shader reads the strength out of it (sprite_dye.sh).
inline Vec3 elementColour(u8 element) {
    switch (element) {
        case 1: return {0.25f, 0.60f, 1.00f};
        case 2: return {1.00f, 0.52f, 0.12f};
        case 3: return {1.00f, 0.20f, 0.10f};
        case 4: return {0.60f, 1.00f, 0.10f};
        case 5: return {0.90f, 0.35f, 1.00f};
        case 6: return {1.00f, 0.88f, 0.40f};
        case 7: return {0.62f, 0.25f, 1.00f};
        case 8: return {0.45f, 1.00f, 0.95f};
        case 9: return {0.75f, 1.00f, 0.75f};
        default: return {0.0f, 0.0f, 0.0f};
    }
}

// ... times its strength `age` seconds after it was set: up in 0.15 s, then a slow swell between 0.70 and 0.90, which
// tells it from poison, curse and ice (they stand still).
inline Vec3 elementDye(u8 element, double age) {
    const double up = age <= 0.0 ? 0.0 : age < 0.15 ? age / 0.15 : 1.0;
    const float k = static_cast<float>(up * (0.80 + 0.10 * std::sin(age * 2.0 * 3.14159265358979 / 1.2)));
    const Vec3 c = elementColour(element);
    return {c.x * k, c.y * k, c.z * k};
}

} // namespace uaro
