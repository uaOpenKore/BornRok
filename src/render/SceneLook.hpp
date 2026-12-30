#pragma once
#include <bgfx/bgfx.h>

#include <algorithm>
#include <vector>

#include "core/math/Math.hpp"
#include "world/SunView.hpp"

namespace uaro {

// The live light of the scene (S. 30.12): the sun's shadows of the figures and the trees, and the lamps on the houses. The
// frame's values and the uniforms the ground, the models and the grass share (assets/shaders/look.sh). RenderDevice makes
// and frees the handles, GameScene fills the frame in, every draw with those shaders calls bindSun (the sampler must be
// bound even with the shadows off).
struct SceneLook {
    bgfx::UniformHandle sShadow = BGFX_INVALID_HANDLE, uSun = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uLampCount = BGFX_INVALID_HANDLE, uLamps = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle none = BGFX_INVALID_HANDLE;  // stands in for the shadow map

    // This frame's shadow map; `on` = it is drawn this frame.
    bool on = false;
    bgfx::ViewId view = 0;
    bgfx::TextureHandle map = BGFX_INVALID_HANDLE;
    Vec3 centre{}, across{1, 0, 0};  // of the lit square; the way a figure's card stands, square to the sun
    float half = 0.0f;               // half the square's side, cells
    float sun[16] = {};              // u_sunShadow

    // This frame's lamps, the place and 1 / range squared, then the colour; kept whole for the CPU's choice too.
    static constexpr usize kLamps = 16;
    std::vector<PointLight> lamps;

    void bindSun(u8 stage, bool receives) const {
        if (!bgfx::isValid(sShadow)) return;
        static constexpr float kNone[16] = {};
        const bool sunny = on && receives;
        bgfx::setTexture(stage, sShadow, sunny ? map : none, kPoint);
        bgfx::setUniform(uSun, sunny ? sun : kNone, 4);
    }
    // The lamps that reach a ball round `at` (world).
    void bindLamps(const Vec3& at, float radius) const {
        if (!bgfx::isValid(uLampCount)) return;
        float v[kLamps * 8];
        usize n = 0;
        for (const PointLight& l : lamps) {
            const Vec3 d = l.pos - at;
            const float reach = l.range + radius;
            if (n >= kLamps || d.x * d.x + d.y * d.y + d.z * d.z >= reach * reach) continue;
            const float one[8] = {l.pos.x, l.pos.y, l.pos.z, 1.0f / (l.range * l.range), l.color.x, l.color.y, l.color.z, 0.0f};
            std::copy(one, one + 8, v + 8 * n++);
        }
        const float count[4] = {static_cast<float>(n), 0.0f, 0.0f, 0.0f};
        bgfx::setUniform(uLampCount, count);
        if (n) bgfx::setUniform(uLamps, v, static_cast<u16>(n * 2));
    }
    void noLamps() const {
        const float count[4] = {};
        if (bgfx::isValid(uLampCount)) bgfx::setUniform(uLampCount, count);
    }
    static constexpr u32 kPoint = BGFX_SAMPLER_POINT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
};
inline SceneLook g_look;

}  // namespace uaro
