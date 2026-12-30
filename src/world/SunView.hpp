#pragma once
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "core/math/Math.hpp"
#include "world/PointLights.hpp"

namespace uaro {

// The arithmetic of the scene's live light (render/SceneLook.hpp), without the graphics library.

// The nearest `most` lamps to `at`; the furthest of them fade out, so none goes out at once as the player walks on.
inline std::vector<PointLight> nearestLamps(const std::vector<PointLight>& all, const Vec3& at, usize most, float strength) {
    std::vector<std::pair<float, const PointLight*>> by;
    for (const PointLight& l : all)
        if (l.range > 0.01f) by.emplace_back(std::hypot(l.pos.x - at.x, l.pos.z - at.z), &l);
    std::sort(by.begin(), by.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    const float edge = by.size() > most ? by[most].first : 1.0e9f;  // the first one left out
    std::vector<PointLight> out;
    for (usize i = 0; i < std::min(most, by.size()); ++i) {
        const float k = strength * std::clamp((edge - by[i].first) / 6.0f, 0.0f, 1.0f);
        if (k <= 0.0f) break;
        out.push_back(*by[i].second);
        out.back().color = out.back().color * k;
    }
    return out;
}

// The sun's view of a square of the ground, as three rows: a place in the world -> x, y (-1..1) and depth (0..1). `toSun` =
// unit; the square moves in whole texels of the map, or the shadows' edges would crawl as the player walks.
struct SunView {
    Vec4 x, y, z;
    static constexpr float kDepth = 64.0f;  // cells to either side
};
inline SunView sunView(const Vec3& toSun, const Vec3& centre, float half, float size) {
    const Vec3 right = normalize(cross(Vec3{0, 1, 0}, toSun)), up = cross(toSun, right);
    const float texel = 2.0f * half / size;
    const float cx = std::floor(dot(right, centre) / texel) * texel, cy = std::floor(dot(up, centre) / texel) * texel;
    SunView v;
    v.x = {right.x / half, right.y / half, right.z / half, -cx / half};
    v.y = {up.x / half, up.y / half, up.z / half, -cy / half};
    const float d = 0.5f / SunView::kDepth;
    v.z = {-toSun.x * d, -toSun.y * d, -toSun.z * d, dot(toSun, centre) * d + 0.5f};
    return v;
}

// Where the live shadows fall from: the map's sun, neither so high that they vanish nor so low that they run off. `lon`,
// `lat` = RSW, radians; z the other way round than the light on the walls has it: so the maps' own shadows lie (Prontera).
inline Vec3 shadowSun(float lon, float lat) {
    Vec3 s{std::cos(lat) * std::sin(lon), 0.0f, -std::sin(lat) * std::sin(lon)};
    const float level = std::hypot(s.x, s.z);
    if (level < 1.0e-3f) s = {0.7071f, 0.0f, 0.7071f};
    else s = s * (1.0f / level);
    const float high = std::clamp(std::fabs(std::cos(lon)), 0.6f, 0.85f), low = std::sqrt(1.0f - high * high);
    return {s.x * low, high, s.z * low};
}

}  // namespace uaro
