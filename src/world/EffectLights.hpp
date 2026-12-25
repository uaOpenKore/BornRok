#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

#include "world/PointLights.hpp"

namespace uaro {

// The light of the skills' effects (S. 25.12 «неплохо бы добавить свет от спецэффектов скиллов»). No table of skills:
// whatever is drawn glowing (added to the picture) reports its place, colour and size while it is drawn, what lies close
// together becomes one lamp, and the lamps light the figures and the ground of the next frame. They come up and fade in a
// few frames, so an effect of many flickering squares does not flicker as a lamp.
class EffectLights {
public:
    // `rgb` = its mean colour as it is added (texture x tint x alpha, 0..1), `area` in cells squared.
    void add(const Vec3& at, const Vec3& rgb, float area) {
        area = std::min(area, 40.0f);  // a screen-wide sheet is no sun
        const float e = std::max({rgb.x, rgb.y, rgb.z}) * area;
        if (!(e > 0.02f)) return;
        Lamp* to = nullptr;
        float best = kJoin * kJoin;
        for (Lamp& l : now_) {
            const Vec3 d = l.pos - at;
            const float d2 = d.x * d.x + d.y * d.y + d.z * d.z;
            if (d2 < best) best = d2, to = &l;
        }
        if (!to) {
            if (now_.size() >= kMost) return;
            now_.push_back({at, {0, 0, 0}, 0.0f});
            to = &now_.back();
        }
        to->sum = to->sum + rgb * area;
        to->weight += e;
        to->pos = to->pos + (at - to->pos) * (e / to->weight);
    }
    // The three corners of a drawn triangle.
    void addTriangle(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& rgb) {
        const Vec3 n = cross(b - a, c - a);
        add((a + b + c) * (1.0f / 3.0f), rgb, 0.5f * std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z));
    }

    // Once a frame, before the effects are drawn: what was drawn in the last one -> the lamps of this one.
    void settle(double time) {
        const float dt = static_cast<float>(std::clamp(time - last_, 0.0, 0.1));
        last_ = time;
        const float up = 1.0f - std::exp(-dt * 22.0f), down = std::exp(-dt * 9.0f);
        for (PointLight& l : lamps_) l.flame = false;  // here: seen in this frame
        for (const Lamp& n : now_) {
            const float most = std::max({n.sum.x, n.sum.y, n.sum.z});
            const Vec3 color = n.sum * (0.9f * (1.0f - std::exp(-0.45f * most)) / most);
            const float range = std::clamp(3.5f + 1.2f * std::sqrt(most), 4.0f, 9.0f);
            PointLight* same = nullptr;
            float best = kJoin * kJoin;
            for (PointLight& l : lamps_) {
                const Vec3 d = l.pos - n.pos;
                const float d2 = d.x * d.x + d.y * d.y + d.z * d.z;
                if (!l.flame && d2 < best) best = d2, same = &l;
            }
            if (!same) {
                lamps_.push_back({n.pos, {0, 0, 0}, range, false, 0.0f});
                same = &lamps_.back();
            }
            same->flame = true;
            same->pos = same->pos + (n.pos - same->pos) * 0.5f;
            same->color = same->color + (color - same->color) * up;
            same->range += (range - same->range) * up;
        }
        for (PointLight& l : lamps_) {
            if (!l.flame) l.color = l.color * down;
            l.flame = false;  // they carry their own flicker
        }
        std::erase_if(lamps_, [](const PointLight& l) { return std::max({l.color.x, l.color.y, l.color.z}) < 0.02f; });
        now_.clear();
    }
    const std::vector<PointLight>& lamps() const { return lamps_; }
    void clear() { now_.clear(), lamps_.clear(); }

private:
    static constexpr float kJoin = 2.0f;  // cells
    static constexpr usize kMost = 48;
    struct Lamp {
        Vec3 pos, sum;
        float weight = 0.0f;
    };
    std::vector<Lamp> now_;
    std::vector<PointLight> lamps_;
    double last_ = 0.0;
};

// A vertex colour (0xAABBGGRR) times a texture's mean glow.
inline Vec3 glowOf(u32 abgr, const Vec3& texture) {
    const float a = static_cast<float>(abgr >> 24) / 255.0f / 255.0f;
    return {static_cast<float>(abgr & 0xff) * a * texture.x, static_cast<float>((abgr >> 8) & 0xff) * a * texture.y,
            static_cast<float>((abgr >> 16) & 0xff) * a * texture.z};
}

}  // namespace uaro
