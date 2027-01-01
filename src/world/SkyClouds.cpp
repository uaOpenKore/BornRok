#include "world/SkyClouds.hpp"

#include <algorithm>
#include <cmath>

namespace uaro {
namespace {

constexpr f32 kPerWorld = 10.0f;      // client units in a world unit
constexpr f32 kCeiling = -152.0f;     // the high clouds show only to who stands above it
constexpr f32 kFogOverGround = 20.0f;
constexpr f64 kTick = 1.0 / 60.0;

struct Kind {
    int sets;            // of four puffs with one picture
    int brighten, until;  // alpha a tick, for so many ticks
    f32 drift;
    u8 r, g, b;
};

Kind kindOf(int kind) {
    switch (kind) {
        case 0: return {40, 2, 80, 0.05f, 255, 255, 255};
        case 2: return {40, 2, 80, 0.05f, 255, 255, 255};
        case 3: return {80, 1, 170, 0.015f, 252, 171, 143};
        case 4: return {80, 3, 80, 0.05f, 255, 255, 255};
        case 5: return {80, 2, 80, 0.035f, 94, 0, 0};
        case 7: return {80, 3, 80, 0.05f, 0, 0, 0};
        case 8: return {80, 3, 80, 0.05f, 255, 180, 180};
        case 9: return {65, 3, 80, 0.05f, 255, 255, 255};
        default: return {60, 3, 80, 0.05f, 255, 255, 255};
    }
}

f32 sine(int degrees) { return std::sin(static_cast<f32>(degrees) * 0.017453293f); }

Vec3 toClient(const Vec3& w) { return {-w.x * kPerWorld, -w.y * kPerWorld, w.z * kPerWorld}; }

}  // namespace

int skyCloudKind(std::string_view base) {
    struct Row {
        std::string_view map;
        int kind;
    };
    // the maps of our server; where the client has stars and clouds both, the stars are what it plays
    static constexpr Row kRows[] = {
        {"yuno", 1},       {"valkyrie", 2},   {"rwc01", 2},      {"himinn", 2},      {"airplane", 4},   {"airplane_01", 4},
        {"sch_gld", 1},    {"gonryun", 1},    {"gon_dun02", 1},  {"ra_temsky", 1},   {"que_temsky", 1}, {"thana_boss", 5},
        {"5@tower", 8},    {"6@tower", 7},    {"gef_fild07", 0}, {"mjolnir_01", 0},  {"einbroch", 3},   {"moc_fild22", 5},
        {"moc_fild22b", 5}, {"ecl_fild01", 9}, {"bif_fild01", 9}, {"bif_fild02", 9},
    };
    for (const Row& r : kRows)
        if (r.map == base) return r.kind;
    return kNoClouds;
}

int skyCloudKindOfEffect(int effectId) {
    switch (effectId) {
        case 229: return 0;
        case 230: return 1;
        case 233: return 2;
        case 515: return 3;
        case 516: return 4;
        case 592: return 5;
        case 697: return 7;
        case 698: return 8;
        case 945: return 9;
        default: return kNoClouds;
    }
}

const std::array<const char*, 6>& SkyClouds::textures() const {
    static const std::array<const char*, 6> kClouds = {"cloud4.tga", "cloud1.tga", "cloud2.tga", nullptr, nullptr, nullptr};
    static const std::array<const char*, 6> kFogs = {"fog1.tga", "fog2.tga", "fog3.tga", nullptr, nullptr, nullptr};
    static const std::array<const char*, 6> kStars = {"star01.bmp", "star02.bmp", "star03.bmp",
                                                      "star04.bmp", "star05.bmp", "star06.bmp"};
    return kind_ == 9 ? kStars : kind_ == 3 ? kFogs : kClouds;
}

std::array<u8, 3> SkyClouds::colour() const {
    const Kind k = kindOf(kind_);
    return {k.r, k.g, k.b};
}

bool SkyClouds::added() const { return kind_ == 9; }

int SkyClouds::random(int range) {
    seed_ = seed_ * 214013u + 2531011u;  // the client's rand()
    return range <= 0 ? 0 : static_cast<int>((seed_ >> 16) & 0x7fff) % range;
}

// Somewhere else round the player: up to 150 to either side, or 25 to 225 where they lie under a town.
void SkyClouds::place(State& s, const Vec3& at, HeightFn ground, const void* ctx) {
    f32 dx, dz;
    if (kind_ == 0 || kind_ == 2 || kind_ == 3 || kind_ == 5) {
        dx = static_cast<f32>(random(300) - 150), dz = static_cast<f32>(random(300) - 150);
    } else {
        const int far2 = kind_ == 9 && wide_ ? 400 : 200;
        dx = static_cast<f32>(random(far2) + 25), dz = static_cast<f32>(random(far2) + 25);
        if (random(2) == 0) dx = -dx;
        if (random(2) == 0) dz = -dz;
    }
    s.x = at.x + dx, s.z = at.z + dz;
    if (kind_ == 3) {
        const f32 h = ground ? ground(ctx, -s.x / kPerWorld, s.z / kPerWorld) : -at.y / kPerWorld;
        s.y = -h * kPerWorld - kFogOverGround - static_cast<f32>(random(5));
    }
}

void SkyClouds::start(int kind, const Vec3& player, u32 seed, bool wide, HeightFn ground, const void* ctx) {
    clear();
    if (kind == kNoClouds) return;
    kind_ = kind, wide_ = wide, seed_ = seed, left_ = 0.0;
    const Vec3 at = toClient(player);
    const Kind k = kindOf(kind);
    puffs_.reserve(static_cast<usize>(k.sets) * 4);
    for (int set = 0; set < k.sets; ++set) {
        const int picture = kind == 9 ? 0 : random(3);
        for (int i = 0; i < 4; ++i) {
            State s;
            s.picture = picture;
            s.age = kind == 0 && at.y > kCeiling ? 300 : 0;
            s.life = random(200) + 300;
            const int up = random(10);
            s.y = static_cast<f32>(kind == 0 ? up - 125 : kind == 2 ? up : kind == 5 ? up + 20 : kind == 9 ? up + 80 : up + 40);
            place(s, at, ground, ctx);
            for (int& w : s.wander) w = random(360);
            s.size = static_cast<f32>(kind == 3 ? random(10) + 35 : random(20) + 30);
            s.breath = random(360);
            puffs_.push_back(s);
        }
    }
}

void SkyClouds::tick(const Vec3& at, HeightFn ground, const void* ctx) {
    const Kind k = kindOf(kind_);
    for (State& s : puffs_) {
        ++s.age;
        if (kind_ == 9 && s.age % 14 == 0) s.picture = (s.picture + 1) % 6;  // they twinkle
        if (s.age < k.until && (kind_ != 0 || at.y < kCeiling)) s.alpha += k.brighten;
        if (s.age > s.life && --s.alpha <= 0) {
            s.alpha = 0;
            s.age = kind_ == 0 && at.y > kCeiling ? 300 : 0;
            place(s, at, ground, ctx);
        }
        if (wide_) s.alpha = std::min(s.alpha, 100);
        // two angles walk a degree a tick towards goals that move on when reached
        for (int a = 0; a < 4; a += 2) {
            int &now = s.wander[a], &goal = s.wander[a + 1];
            if (goal > now) {
                now = std::min(359, now + 1);
                if (now > goal) goal = random(now);
            } else {
                now = std::max(0, now - 1);
                if (now <= goal) goal = 359 - random(now);
            }
        }
        if (kind_ == 4) {  // the airship's go by one way
            s.x += std::abs(sine(s.wander[0])) * 0.2f, s.z += sine(s.wander[2]) * 0.05f;
        } else {
            s.x += sine(s.wander[0]) * k.drift, s.z += sine(s.wander[2]) * k.drift;
        }
        s.breath = (s.breath + 1) % 360;
    }
}

void SkyClouds::advance(f64 dt, const Vec3& player, HeightFn ground, const void* ctx) {
    if (!active()) return;
    left_ = std::min(left_ + std::max(dt, 0.0), 0.25);  // after a long stop they do not race
    const Vec3 at = toClient(player);
    for (; left_ >= kTick; left_ -= kTick) tick(at, ground, ctx);
}

void SkyClouds::visible(std::vector<Puff>& out) const {
    out.clear();
    for (int picture = 0; picture < 6; ++picture)
        for (const State& s : puffs_) {
            if (s.picture != picture || s.alpha <= 0) continue;
            const f32 corner = s.size * (1.0f + 0.05f * sine(s.breath));  // from the middle; it breathes
            out.push_back({{-s.x / kPerWorld, -s.y / kPerWorld, s.z / kPerWorld},
                           corner * 0.70710678f / kPerWorld,
                           static_cast<u8>(std::min(s.alpha, 255) / (kind_ == 3 ? 3 : 1)),  // the fog hid the town (S. 2027-01-01)
                           static_cast<u8>(picture)});
        }
}

}  // namespace uaro
