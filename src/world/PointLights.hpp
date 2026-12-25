#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

#include "core/math/Math.hpp"

namespace uaro {

// The map's lamps, torches and crystals as they light the sprites (S. 25.12 «добавь свет на нпц/чаров/мобов от
// источников света»). The ground has theirs baked into its light map.
struct PointLight {
    Vec3 pos;            // world, cells
    Vec3 color;          // 0..1
    float range = 8.0f;  // cells; nothing beyond
    bool flame = false;  // trembles
    float seed = 0.0f;
};

// All the lights at one place summed up: per colour channel xyz = where it comes from times its strength, w = its even
// part. A side turned to `n` (unit) gets max(0, dot(xyz, n) + w). A sum, not "the nearest two": nothing jumps as a
// figure walks from lamp to lamp.
struct LightProbe {
    Vec4 ch[3] = {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}};
    bool lit = false;
};

inline LightProbe probeLights(const std::vector<PointLight>& lights, const Vec3& at) {
    constexpr float kEven = 0.5f, kSided = 0.6f, kMost = 0.8f;
    LightProbe p;
    for (const PointLight& l : lights) {
        const Vec3 d = l.pos - at;
        const float d2 = d.x * d.x + d.y * d.y + d.z * d.z, r2 = l.range * l.range;
        if (!(d2 < r2)) continue;
        const float fall = (1.0f - d2 / r2) * (1.0f - d2 / r2);
        const float side = kSided * fall / std::sqrt(d2 + 0.25f);  // no direction right inside the flame
        const float c[3] = {l.color.x, l.color.y, l.color.z};
        for (int k = 0; k < 3; ++k) {
            p.ch[k].x += d.x * side * c[k], p.ch[k].y += d.y * side * c[k], p.ch[k].z += d.z * side * c[k];
            p.ch[k].w += kEven * fall * c[k];
        }
        p.lit = true;
    }
    // a hall of a hundred lamps does not burn the figure out: the strongest channel bounded, the colour kept
    const float most = std::max({p.ch[0].w, p.ch[1].w, p.ch[2].w});
    if (most > 0.0f) {
        const float k = kMost / (kMost + most);
        for (Vec4& v : p.ch) v.x *= k, v.y *= k, v.z *= k, v.w *= k;
    }
    return p;
}

} // namespace uaro
