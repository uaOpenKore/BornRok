#pragma once
//
// The drifting clouds, fogs and stars round the player on the maps that have them, as the original client draws them
// (roBrowserLegacy Renderer/Effects/Rag/SkyCloud.js, checked there frame by frame against the client; which map has which:
// DB/Effects/WeatherEffect.js, the client's MapSkyData). S. 27.12: "облака подтянуть с рбл" instead of the soft discs.
//
#include <array>
#include <string_view>
#include <vector>

#include "core/math/Math.hpp"
#include "core/Types.hpp"

namespace uaro {

inline constexpr int kNoClouds = -1;
// What the map `base` (no extension) starts with, one of the client's weather kinds: 0 high clouds, 1 clouds under the
// town, 2 clouds on the ground, 3 Einbroch's fog, 4 the airship's, 5 dark red, 8 rose, 9 stars. kNoClouds: a plain sky.
int skyCloudKind(std::string_view base);
// The same for an effect id the server sends (EF_CLOUD, EF_CLOUD2 ...); kNoClouds: some other effect.
int skyCloudKindOfEffect(int effectId);

class SkyClouds {
public:
    struct Puff {
        Vec3 at;           // world
        f32 half = 0.0f;   // of the square's side, world
        u8 alpha = 0;
        u8 picture = 0;    // of textures()
    };
    using HeightFn = f32 (*)(const void* ctx, f32 x, f32 z);

    void clear() { kind_ = kNoClouds, puffs_.clear(); }
    int kind() const { return kind_; }
    bool active() const { return kind_ != kNoClouds; }
    // Starts the clouds round `player` (world). `wide`: Eclage's field, whose stars lie farther and dimmer.
    void start(int kind, const Vec3& player, u32 seed, bool wide, HeightFn ground, const void* ctx);
    // On by `dt` seconds, at the client's 60 ticks a second.
    void advance(f64 dt, const Vec3& player, HeightFn ground, const void* ctx);
    // What is to be seen now, picture by picture (one draw each).
    void visible(std::vector<Puff>& out) const;

    // Files in data/texture/effect.
    const std::array<const char*, 6>& textures() const;
    std::array<u8, 3> colour() const;
    bool added() const;  // to the picture behind, else blended over it

private:
    struct State {
        f32 x = 0, y = 0, z = 0;  // the client's: 10 a world unit, y down, x the other way
        int wander[4] = {0, 0, 0, 0};
        f32 size = 0;
        int breath = 0, age = 0, life = 0, alpha = 0, picture = 0;
    };
    int random(int range);
    void place(State& s, const Vec3& at, HeightFn ground, const void* ctx);
    void tick(const Vec3& at, HeightFn ground, const void* ctx);

    int kind_ = kNoClouds;
    bool wide_ = false;
    u32 seed_ = 1;
    f64 left_ = 0.0;
    std::vector<State> puffs_;
};

}  // namespace uaro
