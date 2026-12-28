#pragma once
// The official client's CEffect particle runtime, for effects ported from roBrowserLegacy (GPL-3, as BornRok), whose
// Renderer/Effects/Client/*.js and RagEffect/*.js re-write the client's CEffect classes (EffectLists, Ragexe) and
// check them frame by frame against captures of the client (S. 16.12: «хочу забрать у них все эффекты на скиллы»).
//
// What a port needs, kept as the client keeps it so a class moves over line for line:
// - client units (5 to a GAT cell, y down); BornRok's world is the client's x0.1 with y up and x mirrored
//   (GroundMesh: world y = -height*0.1, world x = -x), so toWorld() is (-x, -y, z) * 0.1;
// - a fixed clock of a tick every 16 ms (RAG_TICK_MS), OnProcess once a tick;
// - CParticle: a quad of 4 corners (InitParticleQuad: x, y in +-1, z = 1), a 3x4 row-vector transform (AffineMatrix:
//   Compose(first, second) = first, then second), colour + alpha 0..255, a texture and a source/destination blend;
//   Render() places the corners by the transform then at the particle's position (the client also turns them by the
//   camera's yaw; the ported auras are round, so the yaw is left out here -- noted where a port needs it);
// - the client's rand() (MSVC: seed * 214013 + 2531011, bits 16..30) for its random numbers, in its order.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <functional>
#include <vector>

#include "core/math/Math.hpp"
#include "render/Texture.hpp"

namespace uaro {

class Vfs;
struct WorldSpritePass;

namespace cfx {

constexpr double kTickSec = 0.016;     // RAG_TICK_MS
constexpr float kWorldPerUnit = 0.1f;  // client units -> BornRok world units
constexpr float kPi = 3.141592025756836f;  // pi as the client's float holds it

inline float radians(float degrees) { return degrees / 180.0f * kPi; }
inline float sinDeg(float degrees) { return std::sin(radians(degrees)); }
inline float cosDeg(float degrees) { return std::cos(radians(degrees)); }

// AffineMatrix: 3x4, row vectors. p' = (x*m0 + y*m3 + z*m6 + m9, x*m1 + y*m4 + z*m7 + m10, x*m2 + y*m5 + z*m8 + m11)
struct Mat34 {
    float m[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    static Mat34 identity() { return {}; }
    static Mat34 xRotation(float rad);
    static Mat34 yRotation(float rad);
    static Mat34 zRotation(float rad);
    static Mat34 translate(float x, float y, float z);
    static Mat34 scale(float x, float y, float z);
    // matrix::Compose(first, second): first applied, then second
    static Mat34 compose(const Mat34& first, const Mat34& second);
    Mat34& appendX(float rad) { return *this = compose(*this, xRotation(rad)); }
    Mat34& appendY(float rad) { return *this = compose(*this, yRotation(rad)); }
    Vec3 apply(const Vec3& p) const {
        return {p.x * m[0] + p.y * m[3] + p.z * m[6] + m[9], p.x * m[1] + p.y * m[4] + p.z * m[7] + m[10],
                p.x * m[2] + p.y * m[5] + p.z * m[8] + m[11]};
    }
};

// a client point (relative to the effect) -> a BornRok world offset
inline Vec3 toWorld(const Vec3& c) { return {-c.x * kWorldPerUnit, -c.y * kWorldPerUnit, c.z * kWorldPerUnit}; }

// the client's rand()
struct ClientRand {
    std::uint32_t seed = 1;
    int next() {
        seed = seed * 214013u + 2531011u;
        return static_cast<int>((seed >> 16) & 0x7fff);
    }
    int range(int r) { return r <= 0 ? 0 : next() % r; }  // Random(range)
};

// D3DBLEND numbers the client keeps per particle (5 SRCALPHA, 2 ONE, 6 INVSRCALPHA ...)
enum Blend : std::uint8_t { kZero = 1, kOne = 2, kSrcColor = 3, kInvSrcColor = 4, kSrcAlpha = 5, kInvSrcAlpha = 6 };

// One quad in the world, as CParticle::Render submits it: corners in the order v0 (left, top), v1 (right, top),
// v2 (left, bottom), v3 (right, bottom).
struct Quad {
    Vec3 p[4];
    float u[4], v[4];
    std::uint32_t abgr = 0xffffffffu;
    const Texture* tex = nullptr;
    std::uint8_t src = kSrcAlpha, dst = kOne;
    bool clamp = false;  // clamp the texture's edges (a texture turned inside its square)
};

// The frame's quads, drawn together (depth tested, no depth write, both faces) -- the client's topmost custom-blend
// queue the ported auras draw in.
class QuadBatch {
public:
    void clear() { quads_.clear(); }
    void add(const Quad& q) { quads_.push_back(q); }
    void flush(const WorldSpritePass& pass);
    // The program to draw with: the texture's own alpha times the vertex colour (vs_sprite3d + fs_sprite), as the
    // client's blending wants; the sprites' fs_sprite3d drops the texture's alpha (cut-out only), which drew
    // alpha-channel TGAs (whitelight, ring_blue) as solid squares and discs. Falls back to pass.program.
    bgfx::ProgramHandle program = BGFX_INVALID_HANDLE;

private:
    std::vector<Quad> quads_;
};

inline std::uint32_t packColor(int r, int g, int b, int a) {
    const auto c = [](int v) { return static_cast<std::uint32_t>(v < 0 ? 0 : v > 255 ? 255 : v); };
    return (c(a) << 24) | (c(b) << 16) | (c(g) << 8) | c(r);
}

// The level 99 aura (EF_LEVEL99 200 + EF_LEVEL99_ORB1 976 / EF_LEVEL99_ORB2 977 for the baby jobs), as the client's
// Level99Effect.cpp / Level99Orb1Effect.cpp / Level99Orb2Effect.cpp draw it (roBrowserLegacy MaxLevelAura.js):
// two pulsing pikapika2 sparkles flat on the ground, three tilted rings of 21 ring_blue strips turning, and 16 orbs
// rising from under the character (whitelight, or freezing_circle upside down for a baby), each drawn twice.
class Level99Aura {
public:
    struct Textures {
        const Texture* sparkle = nullptr;  // pikapika2.bmp
        const Texture* ring = nullptr;     // ring_blue.tga
        const Texture* orb = nullptr;      // whitelight.tga / freezing_circle.bmp
    };
    Level99Aura(bool baby, double born, std::uint32_t seed);
    bool baby() const { return baby_; }
    void advance(double now);
    // `base` the character's feet (world); `camRight` / `camUp` the camera's axes for the orbs facing it
    // ground = the sparkles + rings (under the sprites), else the orbs (over them) (S. 20.12)
    void draw(QuadBatch& out, const Textures& t, const Vec3& base, const Vec3& camRight, const Vec3& camUp,
              bool ground) const;

private:
    void tick();
    struct Sparkle {
        float angle = 0, phase = 0, scale = 9;
        Mat34 transform;
    };
    struct Ring {
        int row = 0;
        int angle = 0;
        Vec3 inner[22], outer[22];  // each segment's points (segment 0 only starts the ring)
    };
    struct Orb {
        Vec3 offset;
        int alpha = 0;
        int heading[4] = {0, 0, 0, 0};
    };
    void wander(Orb& o);

    bool baby_ = false;
    double born_ = 0.0;
    long ticks_ = 0;
    ClientRand rand_;
    Sparkle sparkles_[2];
    Ring rings_[3];
    Orb orbs_[16];
};

// The Bard / Dancer songs' ground marks (EF_BOTTOM_DISSONANCE 277 .. EF_BOTTOM_SERVICEFORYOU 294), one on each cell
// of a song's skill units (UNT_LULLABY 0x9e .. UNT_SERVICEFORYOU 0xaf), as the client's CRagEffect draws them
// (roBrowserLegacy Songs.js + SongEffectSim.js): Bottom_Music (PP_BOTTOM, a note turning and bobbing), Bottom_Out
// (PP_BOTTOMOUT, notes rising and fading), TexturedMagicRing (PP_BOTTOM2 / RenderColorPlane, standing planes) and
// TexturedGlow (PP_GI_5, a ring of rising strips). Their clock is 60 Hz.
// A low square wall round a ground unit's cell that rises and breathes (roBrowserLegacy Rag/PulseWall.js, the
// client's TexturedPulseKind / PP_RECT_UP): EF_BOTTOM_SANC (Sanctuary: alpha_down.tga, 5 wide, top 16, pale green
// 235,255,235 at 120, blended) and EF_BOTTOM_MAG (Magnus Exorcismus: ring_red.tga, 10 wide, top 50, white at 30,
// added). Four walls rise over 90 ticks to a height that breathes between 30% and 100% of the top, a degree a tick
// from a random phase; after so many ticks (Magnus 864, Sanctuary 1880) they fade 2 a tick. EF_BOTTOM_FOGWALL (Blinding
// Mist: ring_white.tga, 5 wide, top 32, dark grey 80,80,80 at 30, blended, with two more walls across at twice the
// alpha; never fading while it stands).
class PulseWall {
public:
    enum class Kind { Sanctuary, Magnus, Fog };
    static const char* texture(Kind k) {
        return k == Kind::Magnus ? "ring_red.tga" : k == Kind::Fog ? "ring_white.tga" : "alpha_down.tga";
    }
    PulseWall(Kind kind, double born, std::uint32_t seed);
    Kind kind() const { return kind_; }
    void advance(double now);
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    Kind kind_;
    double born_ = 0.0;
    long ticks_ = 0;
    int process_ = 0, phase_ = 0, alpha_ = 0;
    float height_ = 0.0f;
};

// Venom Dust's sparks (EF_VENOMDUST2, roBrowserLegacy Rag/DriftParticle.js) on each of its cells, for as long as it
// stands: every 5 ticks a spark (sprite particle3, 0.8 big) rolling 3 degrees a tick, shooting up at 0.25 to 0.49 a
// tick and slowing by half over its 10 ticks, from 70 bright brightening 25.4 a tick, fading over its last 2.
class VenomSparks {
public:
    VenomSparks(double born, std::uint32_t seed) : born_(born), rnd_{seed} {}
    void advance(double now);
    // each spark: its world place, size, alpha (0..1), roll (degrees) and the scene time it began
    template <class Fn>
    void each(const Vec3& base, Fn&& fn) const {
        for (const Spark& s : sparks_) {
            if (s.cnt < 1 || s.alpha <= 0.0f) continue;
            const Vec3 w = toWorld(Vec3{0.0f, s.y, 0.0f});
            fn(Vec3{base.x + w.x, base.y + w.y, base.z + w.z}, 0.8f, s.alpha / 255.0f, s.roll, s.born);
        }
    }

private:
    struct Spark {
        int cnt = 0;
        float y = 0, speed = 0, accel = 0, roll = 0, alpha = 70, alphaSpeed = 25.4f;
        double born = 0.0;
    };
    double born_ = 0.0;
    ClientRand rnd_;
    long ticks_ = 0;
    std::vector<Spark> sparks_;
};

class SongMark {
public:
    enum Mode : std::uint8_t { kBottom, kBottomOut, kColorPlane, kGlow };
    struct Spec {
        Mode mode = kBottom;
        float distance = 3.0f;
        int kind = 0;   // kColorPlane's layout
        int count = 2;  // kBottomOut's notes
        bool spin = false;
        std::string texture;  // under data/texture/effect/
        int r = 255, g = 255, b = 255;
        bool additive = true;
    };
    // the mark of a song unit, or false for a unit that is no song (`rnd` picks the random textures)
    static bool specFor(std::uint8_t unitId, ClientRand& rnd, Spec& out);

    SongMark(const Spec& spec, double born, std::uint32_t seed);
    const Spec& spec() const { return spec_; }
    void advance(double now);
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Slot {
        int angle = 0, phase = 0, process = 0, alpha = 0;
        float distance = 0, up = 0, x0 = 0, y0 = 0, x1 = 0, y1 = 0, maxHeight = 20;
    };
    void tick();
    void fieldQuad(QuadBatch& out, const Texture* tex, const Vec3& base, float distance, int phase, int angle,
                   float up, int alpha) const;

    Spec spec_;
    double born_ = 0.0;
    long ticks_ = 0;
    ClientRand rand_;
    // kBottom / kGlow
    int rotStart_ = 0, phase_ = 0, angle_ = 45, alpha_ = 200, process_ = 0, alphaT_ = 0, angleSpeed_ = 2;
    float distance_ = 3.0f, maxHeight_ = 25.0f;
    std::vector<Slot> slots_;
};

// Cold Bolt (effect 26) and Fire Bolt (31) as the client plays them on the target when the damage arrives
// (roBrowserLegacy BoltRainSim.js): n bolts (the packet's hit count), the first on tick 12 then one every 10, each
// from 25-34 / 15-24 units aside and 60 up toward a point by the feet at 2.75 units a tick; two crossed quads along
// its line; where it lands a ring (primitive 12) opens. Alpha blended. 16 ms ticks.
class BoltRain {
public:
    BoltRain(bool fire, int count, double born, std::uint32_t seed);
    bool fire() const { return fire_; }
    bool finished(double now) const { return (now - born_) / kTickSec > 160.0; }
    int count() const { return static_cast<int>(bolts_.size()); }
    double landTime(int i) const;  // when bolt i lands (its ring opens, its damage shows)
    // `frames` the bolt's textures (icearrow.tga, or the six 불화살 frames), `ring` ring_blue / ring_yellow
    void draw(QuadBatch& out, const Texture* const* frames, int frameCount, const Texture* ring, const Vec3& base,
              double now) const;
    // Fire Bolt's sparks (BoltRainSim.js planSparks: primitive 5, the 이펙트\particle4 sprite): one every 4 ticks
    // from the newest bolt's point (flying or stuck), back up its line 20 degrees either side and 10 up or down,
    // slowing to a third, shrinking and fading to nothing. fn(world point, scale, alpha 0..1).
    template <class Fn>
    void eachSpark(const Vec3& base, double now, Fn&& fn) const {
        const double t = (now - born_) / kTickSec;
        for (const Spark& s : sparks_) {
            const double a = t - s.tick;
            if (a < 0.0 || a >= s.life) continue;
            const float n = static_cast<float>(a);
            const float d = s.speed * n - s.slow * n * (n + 1.0f) / 2.0f;
            const float f = s.distance > 0.0f ? std::clamp(d / s.distance, 0.0f, 1.0f) : 0.0f;
            const float left = 1.0f - n / static_cast<float>(s.life);
            const Vec3 p{s.start.x + (s.end.x - s.start.x) * f, s.start.y + (s.end.y - s.start.y) * f,
                         s.start.z + (s.end.z - s.start.z) * f};
            const Vec3 w = toWorld({p.x, -p.z, p.y});
            fn(Vec3{base.x + w.x, base.y + w.y, base.z + w.z}, s.scale * left, left);
        }
    }

private:
    struct Bolt {
        int spawn = 0, flight = 0;
        Vec3 start, step;  // client (x, y on the ground, up)
        Vec3 axes[3];      // the line, the level side axis, the upright one
    };
    struct Spark {
        int tick = 0, life = 0;
        Vec3 start, end;  // client (x, y on the ground, up)
        float speed = 0, slow = 0, distance = 0, scale = 0;
    };
    bool fire_ = false;
    double born_ = 0.0;
    std::vector<Bolt> bolts_;
    std::vector<Spark> sparks_;
};

// Soul Strike (EF_SOULSTRIKE 15) as the client flies it (roBrowserLegacy SoulStrikeSim.js / Rag/SoulStrike.js,
// PP_3DPARTICLESPLINE): launched on the caster as the damage arrives, one soul per hit (1 to 7, none otherwise), soul k
// on tick 11k - 5, a 이펙트\particle1 sprite 2.75 big set off 10 up, covering the way to the target in 40 ticks while
// it backs off then speeds up and bows out sideways and back (the souls fanned round the line), trailing its last 12
// places, each dimmer and smaller. 16 ms ticks.
struct SoulStrike {
    static constexpr int kLife = 40, kTrail = 12;
    static constexpr float kSize = 2.75f;
    // soul k's (1-based) roll in degrees for `hits` souls, or false when that count shows none
    static bool roll(int hits, int k, float& out);
    static int spawnTick(int k) { return 11 * k - 5; }
    // soul's place after `n` updates (0 = where it starts), client units from the caster's feet: (x, y on the
    // ground, up); `dir` the unit direction to the target on the ground, `distance` to it
    static Vec3 at(float rollDeg, float dirX, float dirY, float distance, int n);
};

// The cast aura the client puts on a caster for the cast time (CSession::GetSkillActionInfo, roBrowserLegacy
// DB/Skills/CastAuraTable.js): the effect id for skill `skillId` cast with element `element` (the 0x13e
// property), or -1 for none.
int castAuraEffect(unsigned skillId, unsigned element);

// The casting circles (roBrowserLegacy Rag/CastRing.js, CRagEffect TexturedQuadRingSized / QuadRingStackSized drawn by
// Render3DCasting): rings of four bands, each a strip of 20 panels round the caster leaning out from upright, the
// texture laid once round it. A gathering circle (EF_BEGINSPELL 12, EF_BEGINSPELL6 58, the blue / couple / dark /
// homunculus casts) is two rings 4.1 out whose bands creep outward, lean over and fade, starting again further in
// until 30 ticks before the end, their heights rippling; a stacked one (EF_BEGINSPELL2..5, 7: 54..57, 59) three bands
// of 315 degrees turning and a tall faint inner one, rising over 90 ticks and fading over the last 40 (Magic_Green /
// Magic_Violet's inner band breathing once up). 16 ms ticks; lasts the cast (at least 56 / 70 ticks).
class CastRings {
public:
    static bool handles(int effectId);
    CastRings(int effectId, double born, int castTicks, std::uint32_t seed = 0);
    bool finished(double now) const;
    void advance(double now);
    // `tex` loads a texture under data/texture/effect/ by name
    template <class Tex>
    void draw(QuadBatch& out, Tex&& tex, const Vec3& base) const {
        for (const Ring& r : rings_) {
            if (r.frames == 0) {
                drawRing(out, tex(r.texture), r, base);
                continue;
            }
            // the bubble rings and swirls: W_bubble01..27.tga, a frame a tick
            for (const Band& b : r.bands) {
                char name[24];
                std::snprintf(name, sizeof name, "W_bubble%02d.tga", ((b.process % r.frames) + r.frames) % r.frames + 1);
                drawFramedBand(out, tex(name), r, b, base);
            }
        }
        if (twin_) drawTwin(out, tex("cir0002.bmp"), base);
    }

private:
    static constexpr int kSamples = 21;
    struct Band {
        int process = 0, fullDisplayAngle = 360, rotStart = 0, alphaB = 0, alphaT = 0, riseAngle = 0;
        float maxHeight = 0, distance = 0;
        float height[kSamples] = {};
    };
    enum Motion : std::uint8_t { kGather, kRise, kWall, kClose, kArc, kSwirl };
    struct Ring {
        Motion motion = kGather;
        int tint = 0;
        int frames = 0;                // > 0: the W_bubble frames (bubbles, swirl)
        int glow = 0, glowTimes = 1;   // a swirl's glow tint, and how much brighter than its band
        std::string texture;
        Band bands[4];
    };
    void gather(int baseAlpha, const char* texture, int kind);
    void stack(const char* texture, int kind);
    // the level 99 aura's ring (CastRing.js triple, TripleRingStack): three fainter, lower bands, tint 4 (7 large)
    void triple(const char* texture, bool large);
    // Gravitation Field's explosion (CastRing.js closing, TexturedCrossFade): four rings of 315 degrees at random
    // turns, pale blue (tint 4), 20 out to 18.5, closing in 0.2 a tick as they turn 4 a tick
    void closing(const char* texture, std::uint32_t seed);
    // a bubble ring (CastRing.js bubbles: BubbleSpiral's, arc): a casting circle's bands of the 27 W_bubble frames;
    // the arc's 3.5 out, starting again whenever they fade, rippling half as much and standing 5 lower
    void bubbles(int baseAlpha, int kind, bool arc);
    // a swirling cast (CastRing.js swirl, BeginSpellSwirl): four bands of bubbles leaning 75 to 40, each drawn again
    // in the kind's glow tint and brighter; turning 3 a tick, swaying in and out, fading in over 30 ticks and out over
    // the last 46
    void swirl(int kind);
    void drawFramedBand(QuadBatch& out, const Texture* tex, const Ring& r, const Band& b, const Vec3& base) const;
    // EF_BEGINSPELL_N2's twin squares (DoubleRing.js Sparkles.lay, PP_TWIN_SPIN): two flat squares of cir0002.bmp 1
    // up, the second turned 23 degrees, blue (35,35,255), added, breathing between 19.2 and 24 out (3 degrees a tick,
    // half a turn apart), fading 8 a tick over the last 25 ticks
    void drawTwin(QuadBatch& out, const Texture* tex, const Vec3& base) const;
    bool twin_ = false;
    int twinPhase_[2] = {0, 180}, twinAlpha_[2] = {200, 200};
    void tick();
    void drawRing(QuadBatch& out, const Texture* tex, const Ring& r, const Vec3& base) const;

    double born_ = 0.0;
    int duration_ = 0;
    long ticks_ = 0;
    std::vector<Ring> rings_;
};

// The ground skills' target square (the client's CGroundScope, roBrowserLegacy MagicTarget.js / MagicTargetSim.js):
// magic_target.tga (Poison Smoke, Comet, Competentia: their own rune) laid on N x N GAT cells about the target cell,
// N = the skill's area + 2 (none for area -2), an even N centred on the cell's lower-left corner. The texture turns
// inside the fixed square by 0.5 / N radians a 16 ms tick; alpha 128 + int(40 sin(angle)). For the cast time.
struct GroundScope {
    static int size(unsigned skillId);
    // the texture under data/texture/effect/ and its alpha's scale
    static const char* texture(unsigned skillId, float& alphaScale);
    // `corner(gx, gy, k)` gives the world position of corner k (0 (x,y), 1 (x+1,y), 2 (x,y+1), 3 (x+1,y+1)) of GAT
    // cell (gx, gy), at that cell's own height there
    template <class Corner>
    static void draw(QuadBatch& out, const Texture* tex, unsigned skillId, int cx, int cy, double age,
                     Corner&& corner) {
        const int n = size(skillId);
        if (!tex || n <= 0) return;
        float scale = 1.0f;
        texture(skillId, scale);
        const int t = std::max(0, static_cast<int>(age / kTickSec));
        const float angle = 0.5f / static_cast<float>(n) * static_cast<float>(t);
        const int alpha = static_cast<int>((128 + static_cast<int>(40.0f * std::sin(angle))) * scale);
        const float cs = std::cos(angle), sn = std::sin(angle);
        const int middle = n / 2;
        // the texture coordinate of a corner (so many cells across the square), turned about its middle
        const auto uv = [&](int x, int y, float& u, float& v) {
            const float a = static_cast<float>(x + middle) / n - 0.5f, b = static_cast<float>(y + middle) / n - 0.5f;
            u = cs * a - sn * b + 0.5f;
            v = sn * a + cs * b + 0.5f;
        };
        for (int x = -middle; x < n - middle; ++x)
            for (int y = -middle; y < n - middle; ++y) {
                Quad q;
                q.tex = tex, q.clamp = true;
                q.abgr = packColor(255, 255, 255, alpha);
                q.src = kSrcAlpha, q.dst = kOne;
                // v0 (x,y) v1 (x+1,y) v2 (x,y+1) v3 (x+1,y+1)
                const int dx[4] = {0, 1, 0, 1}, dy[4] = {0, 0, 1, 1};
                for (int k = 0; k < 4; ++k) {
                    q.p[k] = corner(cx + x, cy + y, k);
                    uv(x + dx[k], y + dy[k], q.u[k], q.v[k]);
                }
                out.add(q);
            }
    }
};

// The lock-on ring under a cast's target (EF_LOCKON, roBrowserLegacy Rag/TextureSheet.js lockOn): two sheets of
// LockOn128.tga lying flat an eighth turn apart, 30 across (half) and shrinking 1 a tick for 20 ticks, turning 4.5
// degrees a tick, 2 above the ground; red 250, green and blue running down from 150 by 15 a tick, wrapping to 254
// and holding there 20 ticks. Added. For the cast time.
class LockOn {
public:
    explicit LockOn(double born) : born_(born) {}
    void advance(double now);
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    void tick();
    double born_ = 0.0;
    long ticks_ = 0;
    float width_ = 30.0f, speed_ = -1.0f, longitude_ = 0.0f;
    int rgb_[3] = {250, 150, 150};
    int cycleCount_ = 0;
};

// Spikes of ice (roBrowserLegacy Rag/Spike.js, CRagEffect FrostDiver / FrostDiver2, PP_3DQUADHORN drawn by
// RenderPyramid): four-sided pyramids of ice.tga, tilted at random, shooting out along their axis from 30 below the
// ground, slowing (speed 3, -0.15 a tick), stopping at their 20th tick, fading over their last 10 of 40.
// Frost Diver's trail (EF_FROSTDIVER 27) lays one a tick, 2 apart, from 5 toward the target on until within 2.5 of
// it; the frozen one's burst (EF_FROSTDIVER2 28) raises eight at once about it. Alpha blended. Client units from the
// effect's place; `ground(x, z)` gives the world ground height under a world point.
class IceSpikes {
public:
    // the trail from the caster toward a target so far off (client units: x, z)
    static IceSpikes trail(double born, std::uint32_t seed, float targetX, float targetZ);
    static IceSpikes burst(double born, std::uint32_t seed);
    // Grimtooth (stone.bmp; EF_GRIMTOOTH 123): a small stone spike every third tick from the caster stepping 2 a tick
    // toward the target, 20 down, lasting 40 ticks, stopping at their 6th, fading from their 30th; the client stops
    // laying them only once the caster itself is within 2.5 of the target, so the trail runs the effect's 250 ticks
    // (the late ones fading out with it). Its hit (EF_GRIMTOOTHATK 132): three stone claws 25 long rising from 40
    // down round the hit one, 12 out, leaning in, 3.5 a tick for 10 ticks, standing for the effect's 1000 ticks.
    static IceSpikes grimTrail(double born, std::uint32_t seed, float targetX, float targetZ);
    static IceSpikes grimClaws(double born);
    // Hyousensou's (EF_HYOUSENSOU 619, CRagEffect StoneSpike in ice): one big ice spike 3 to 3.49 wide and 18 long
    // rising from 10 down, leaning 80 to 99 degrees from flat, 1 a tick gaining 0.01, back at 1.2 a tick from its 12th
    // and still from its 15th, standing its 240 ticks; and six leaning out round it (each a sixth of a turn on, give or
    // take), 3.5 off, 4 to 4.99 wide and 20 long, from 20 down, 1.5 a tick until their 2nd, fading from their 230th.
    // The effect lasts 250 ticks. The caller plays EF_IceArrow1-3.wav.
    // `stone`: Earth Spike's (EF_EARTHSPIKE 79, the same of stone.bmp; the caller plays wizard_earthspike.wav)
    static IceSpikes iceSpike(double born, std::uint32_t seed, bool stone = false);
    bool stone() const { return stone_; }
    void advance(double now);
    bool finished(double now) const;
    template <class Ground>
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, Ground&& ground) const {
        if (!tex) return;
        for (const Spike& s : spikes_)
            if (s.tick > 0) drawSpike(out, tex, s, base, ground(base.x - s.lift[0] * kWorldPerUnit,
                                                                 base.z + s.lift[2] * kWorldPerUnit));
    }

private:
    struct Spike {
        float lift[3] = {}, moved[3] = {}, row[3][3] = {};
        float size = 0, height = 0, speed = 3, accel = 0, alpha = 254, alphaSpeed = 0, changeSpeed = 0, changeAccel = 0;
        int tick = 0, duration = 40, stopAt = 20, fadeAt = 30, changeAt = -1;
        bool vanishing = false, sinks = false;  // sinks: no fading (its sink speed is none: it stands to its end)
    };
    static void tilt(Spike& s, int lat, int lon);
    IceSpikes(double born, std::uint32_t seed) : born_(born), rnd_{seed} {}
    void launch(float liftX, float liftZ, float off, int angle, float size, float height, int lat, int lon,
                float alpha);
    void tick();
    void drawSpike(QuadBatch& out, const Texture* tex, const Spike& s, const Vec3& base, float groundY) const;

    double born_ = 0.0;
    ClientRand rnd_;
    long ticks_ = 0;
    bool trail_ = false, done_ = false, stone_ = false, grim_ = false;
    long masterDur_ = 0;  // the effect's ticks, which its spikes fade out with (0: none)
    float dirX_ = 0, dirZ_ = 0, targetX_ = 0, targetZ_ = 0, atX_ = 0, atZ_ = 0;
    std::vector<Spike> spikes_;
};

// Heal on its target (roBrowserLegacy Rag/Heal.js, CRagEffect HealBurst: EF_HEAL 312 and, stronger, EF_HEAL3 320):
// two columns of alpha_down.tga standing round the character (green, 40 tall; the stronger white, 40 to 59 and a
// little wider), their heights pulsing round them as they rise over 90 ticks, brightening over 15 ticks and fading
// from their 60th (30th); and every 6 ticks for 50 (25) four bubbles (pok1.tga, flashing pok3.tga for the stronger)
// rising off the ground about the feet. 100 ticks. Follows the character.
class HealBurst {
public:
    // `ringBubbles`: only the bubbles of the ring heal EF_HEAL2 (rising 0.4, flashing, every 6 ticks for 50); its
    // rings are AbsorbRings(…, 12, 60, 9).
    HealBurst(bool strong, double born, std::uint32_t seed, bool ringBubbles = false);
    void advance(double now);
    bool finished(double now) const;
    void draw(QuadBatch& out, const Texture* column, const Texture* bubble, const Texture* flash, const Vec3& base,
              const Vec3& camRight, const Vec3& camUp) const;

private:
    static constexpr int kSamples = 21, kLife = 100;
    struct Column {
        int rotStart = 0, process = 0, alphaB = 0, fadeAt = 60;
        float maxHeight = 0, distance = 0;
        float height[kSamples] = {};
    };
    struct Bubble {
        bool there = true, flash = false;
        int process = 0, alpha = 0, turn = 0;
        float size = 0, x = 0, y = 0, z = 0, rise = 0;
    };
    struct Wave {
        Bubble b[4];
    };
    void tick();
    bool strong_ = false, ringBubbles_ = false;
    double born_ = 0.0;
    ClientRand rnd_;
    int ticks_ = 0, tint_ = 9;
    Column cols_[2];
    std::vector<Wave> waves_;
};

// Increase Agility's streaks (roBrowserLegacy Rag/IncAgility.js + StatusChange.js StatusStreak, EF_INCAGILITY 37):
// every other tick of its 100 a white streak of ac_center2.tga (two thin planes crossed) rises steadily from 2 to 8
// out round the character, for 50 ticks, fading in over 20 and out over the last 20 (to alpha 200). Alpha blended.
// `agiUp` (EF_AGIUP, roBrowserLegacy Rag/AgilityUp.js: Increasing Accuracy's): 2 to 11.9 long, each plane 0.1 to 0.4
// thick (at random), fading in only to 60.
class AgiStreaks {
public:
    AgiStreaks(double born, std::uint32_t seed, bool agiUp = false) : born_(born), rnd_{seed}, agiUp_(agiUp) {}
    // EF_DANCE1 (1, pink) / EF_DANCE2 (2, violet) (roBrowserLegacy Rag/Dance.js + StatusChange.js Sparkle): every
    // other tick of its 100 a sparkle 3 to 9 out and 5 up, rising ever faster (0.015 more a tick), 3 to 8.9 long,
    // tinted (pink: red with a random green and blue alike; violet: a random red and green alike with blue)
    // EF_AGIUP2 / EF_AGIUP3 (AgilityUp.js quick): agiUp's, 0.4 to 0.89 fast, 4 to 13.9 long, 0.1 to 0.35 thick
    static AgiStreaks quick(double born, std::uint32_t seed) {
        AgiStreaks a(born, seed, true);
        a.quick_ = true;
        return a;
    }
    static AgiStreaks dance(double born, std::uint32_t seed, int kind) {
        AgiStreaks a(born, seed, false);
        a.dance_ = kind;
        return a;
    }
    void advance(double now);
    bool finished(double now) const { return (now - born_) / kTickSec > kLife + kStreak + 2; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    static constexpr int kLife = 100, kStreak = 50;
    struct Streak {
        float startX = 0, startZ = 0, width = 0, speed = 0, risen = 0, alpha = 0, alphaSpeed = 20.0f, thick = 0.18f,
              maxAlpha = 200.0f, accel = 0;
        int r = 255, g = 255, b = 255;
        int tick = 0;
    };
    double born_ = 0.0;
    ClientRand rnd_;
    bool agiUp_ = false, quick_ = false;
    int dance_ = 0;
    int ticks_ = 0;
    std::vector<Streak> streaks_;
};

// The melee hit (EF_HIT1, roBrowserLegacy Rag/MeleeHit.js + Cylinder.js Band, CRagEffect Hit1): where the hit is, the
// way the hit one faces: a band of ring_blue.tga, 10 across where it starts and 5 where it ends, 3.5 long, thrown
// that way from 10 up at 0.7 a tick slowing to half over its 10 ticks, fading over its last 5 (alpha blended); and
// four white sparks of the sprite particle1, two flying up to 40 degrees either side of that way and up to 50 up or
// down, from 4 to 7 out, at 0.6 to 1.49 a tick slowing to half, and two thrown up from behind, falling back ever
// faster and bouncing off the ground; for 6 to 29 ticks each, fading all their time, each drawn three times (where it
// is and the two ticks before, fainter and smaller). Client units from the hit one's feet; `facing` in degrees
// (the client's heading: forward is (sin, cos) in its x, z).
// Kind::Hit4 (EF_HIT4, Spear Boomerang's hit): instead a cone of lens2.tga, 4 across where it starts and 0.5 where
// it ends, growing 0.25 longer a tick and that 0.15 more each tick, thrown that way for 15 ticks fading over its last
// 5; and five sparks flying that way, shrinking to nothing.
// Kind::SonicBlow (EF_SONICBLOWHIT, roBrowserLegacy Rag/Cylinder.js): a band of magic_red.tga alone, 7 across where
// it starts and 4 where it ends, 3.5 long, from somewhere about the hit one's middle (0 to 2 aside, 1 to 11 up), 2
// on that way, thrown at 0.4 a tick slowing to half over its 12 ticks, fading over its last 6.
class MeleeHit {
public:
    // Dark (EF_HITDARK / EF_DARKATTACK, MeleeHit.js DARK_HIT): Hit1's with its sparks dark (20, 20, 20)
    // Hit3 (EF_HIT3, MeleeHit.js): two lens2 cones (1.5 / 1.5 wide growing 0.5, and 4 / 1.5 growing 0.25, both
    // 0.2 faster a tick) and eight sparks at 0.8 to 1.99 a tick, shrinking
    enum class Kind { Hit1, Hit4, SonicBlow, Dark, Hit3 };
    MeleeHit(double born, std::uint32_t seed, int facing, Kind kind = Kind::Hit1);
    Kind kind() const { return kind_; }
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ > 31; }
    double born() const { return born_; }
    void drawBand(QuadBatch& out, const Texture* ring, const Vec3& base) const;
    void drawCone(QuadBatch& out, const Texture* ring, const Vec3& base, float inner, float outer, float height) const;
    // each spark drawn: its world place, size and alpha (0..1), the oldest first
    template <class Fn>
    void eachSpark(const Vec3& base, Fn&& fn) const {
        for (int k = 0; k < sparkCount_; ++k) {
            const Spark& s = sparks_[k];
            if (s.tick < 1 || s.tick > s.duration + 1) continue;
            for (int i = 2; i >= 0; --i) {
                if (s.tick - i < 1) continue;
                const Vec3 w = toWorld(s.trail[i]);
                fn(Vec3{base.x + w.x, base.y + w.y, base.z + w.z}, s.size - i * (s.size / 3.0f) / 2.0f,
                   std::max(0.0f, s.alpha - i * (s.alpha / 3.0f)) / 255.0f);
            }
        }
    }

private:
    struct Spark {
        bool falls = false;
        float row[3] = {};  // the way it flies (its turn's z row)
        Vec3 offset{}, flown{};
        float speed = 0, slowing = 0, lift = 0, pull = 0, size = 0, shrinking = 0, alpha = 254, fading = 0;
        int duration = 0, tick = 0;
        Vec3 trail[3] = {};
    };
    void tick();
    Kind kind_ = Kind::Hit1;
    double born_ = 0.0;
    ClientRand rnd_;
    int ticks_ = 0, facing_ = 0;
    // the band (a cone for Hit4)
    float rise_ = 0.7f, riseAccel_ = 0.0f, bandAlpha_ = 254, bandFade_ = 0;
    int bandDur_ = 10;
    float inner_ = 5.0f, outer_ = 10.0f, height_ = 3.5f, growth_ = 0.0f, faster_ = 0.0f;
    Vec3 bandAt_{};
    float turn_[3][3] = {};
    Spark sparks_[8];
    int sparkCount_ = 4;
    // Hit3's second cone (the first is the band above)
    bool second_ = false;
    float inner2_ = 0, outer2_ = 0, height2_ = 0, growth2_ = 0, faster2_ = 0;
};

// The critical hit's burst (EF_HIT2, roBrowserLegacy Rag/ScreenHit.js Hit2 + Endure.js ScreenPicture), drawn flat on
// the screen 20 px above the character's place: eight sparks (lens1.tga and lens2.tga in turn) every 45 degrees, each
// up to 15 off and 0 to 4 out, standing on its place turned along its heading, flying out at 0.5 to 4.9 px a tick and
// slowing to a stop, narrowing from 5-19 px to nothing and growing ever faster from 20-39 px long, for 10 to 29 ticks,
// fading in over 8. Alpha blended. Screen pixels are the client's (an 800 x 600 screen); `worldPerPx` turns them
// into world units at the character.
// The crossed hit flashes (EF_HIT5 / EF_HIT6, roBrowserLegacy Rag/ScreenHit.js flash), flat on the screen 20 px above
// the character's place: two pictures of lens2.tga crossed at a random angle (a quarter turn apart), spinning back
// at 5 degrees a tick slowing, narrowing from 20-24 (EF_HIT6: 10-14) px to nothing and growing ever faster from 30-39
// (15-19) px tall, for 17 ticks, fading out over the last 9. Alpha blended.
class ScreenFlash {
public:
    ScreenFlash(double born, std::uint32_t seed, bool small);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ > 17; }
    void draw(QuadBatch& out, const Texture* lens, const Vec3& base, const Vec3& camRight, const Vec3& camUp,
              float worldPerPx) const;

private:
    struct Pic {
        float roll = 0, rollSpeed = -5, rollAccel = 0, width = 0, widthSpeed = 0, height = 0, heightSpeed = 0;
        float alpha = 254, alphaSpeed = 0;
        int tick = 0;
    };
    double born_ = 0.0;
    int ticks_ = 0;
    Pic pics_[2];
};

class ScreenBurst {
public:
    ScreenBurst(double born, std::uint32_t seed);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ > 31; }
    double born() const { return born_; }
    void draw(QuadBatch& out, const Texture* const lens[2], const Vec3& base, const Vec3& camRight, const Vec3& camUp,
              float worldPerPx) const;

private:
    struct Spark {
        float heading = 0, speed = 0, accel = 0, width = 0, widthSpeed = 0, height = 0, heightSpeed = 1.5f;
        float startX = 0, startY = 0, movedX = 0, movedY = 0, alpha = 0;
        int duration = 0, tick = 0;
    };
    double born_ = 0.0;
    ClientRand rnd_;
    int ticks_ = 0;
    Spark sparks_[8];
};

// Magnum Break's blast (EF_MAGNUMBREAK, roBrowserLegacy Rag/Blast.js + Ripple.js, CRagEffect MagnumBreak), and
// Water Ball's burst (EF_WATERBALL3) of the same make, where the effect was put: two flat rings (ring_yellow.tga /
// ring_blue.tga) on the ground, 12 wide, spreading at 1.75 a tick slowing by half over their life; and a sphere
// (대폭발.tga / ice.tga, ten slices round by five up, the texture wrapped once round it) with its middle on the
// ground, growing at 1.15 a tick slowing so, turning 3 degrees a tick. All fade in by 254/15 a tick and out from
// their fade-out tick; alpha blended. Magnum Break: 30 ticks, fading from 15 (the second ring the same); the Water
// Ball burst: 30 ticks fading from 10, its second ring 20. Cart Revolution's (cartBlast, twice, at ticks 7 and 20
// of its EF_CARTREVOLUTION): one ring 5 wide fading in by 12 a tick, the sphere growing at 1.35 a tick fading in
// by 240/7, both 20 ticks fading from 5.
// Spiral Pierce's fire rings (EF_MAGNUM2, roBrowserLegacy Rag/MagnumBreak.js, CRagEffect Magnum2): every 3 ticks from
// tick 27 to 54 a ring of ring_yellow.tga round the unit, each wider (5, and 0.2 more a tick of the effect) and lower;
// a ring is two bands of 20 panels leaning out from 3 up, white and added. The first band brightens 10 a tick to 80,
// the second 5 to 40, for 8 ticks, then they fade 30 a tick. 100 ticks; follows the unit.
// Shield Chain's shields (EF_SHIELDBOOMERANG3, roBrowserLegacy Rag/ShieldBoomerang.js Flung, CRagEffect
// ShieldBoomerang3): at ticks 0, 3, 6, 9 and 12 a shield (shield_boomerang.bmp, a square 5 across facing the camera,
// turning 15 degrees a tick, blended) flung from 37.5 behind the unit (each its own way at random), 8 up, straight past
// it at 2.5 a tick; it fades in by 45 a tick over 5 and out by 10 a tick from its 15th, and every third tick leaves
// its place behind for a trail of three, dimmer and dimmer. Where the effect began; it does not follow.
class FlungShields {
public:
    FlungShields(double born, std::uint32_t seed) : born_(born), rnd_{seed} {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 60; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp) const;

private:
    struct Place { Vec3 at{}; int turn = 0, alpha = 0; };
    struct Shield { int way = 0, process = 0; Place places[4]; };
    double born_ = 0.0;
    ClientRand rnd_;
    long ticks_ = 0;
    std::vector<Shield> shields_;
};

// Fireworks over the player (EF_POKJUK, roBrowserLegacy Rag/Fireworks.js, CRagEffect PokBurst, PP_POKJUK drawn by
// RenderTrailSquares): four sparks from 15 left of the player, each set off after 300-349 ticks, rising 0.25 a tick
// unseen for 155 ticks, then bursting along a heading and slope of its own at 0.4-0.8 a tick (x0.98 a tick, sinking
// 0.02), from 250 bright fading 1-2 a tick. A spark: a camera-facing square 2 across turning 5 a tick, added, in its
// colour (blue, red, green, yellow, pink), and a 1.5 one half as bright where it was (kept every 3 ticks); for 21
// ticks from 160/180/200/220 it twinkles (pok3 / pok2, white at a quarter). After 2000 ticks a spark starts over from
// the player. Lasts for good (99999999 ticks): until the map changes.
class Fireworks {
public:
    Fireworks(double born, std::uint32_t seed, const Vec3& player);
    void advance(double now, const Vec3& player);
    void draw(QuadBatch& out, const Texture* const tex[3], const Vec3& camRight, const Vec3& camUp) const;

private:
    struct Spark {
        int process = 0, spin = 0, kind = 0, twinkle = 0, slope = 0, heading = 0, flash = 0, alpha = 0;
        float speed = 0.4f;
        bool burst = false;
        Vec3 at, trail;  // client units, from origin_
    };
    Vec3 origin_;  // world
    double born_ = 0.0;
    ClientRand rnd_;
    long ticks_ = 0;
    Spark sparks_[4];
};

// Bubbles rising off a unit as something comes back to it (roBrowserLegacy Rag/RisingOrbs.js, CRagEffect
// TexturedRisingOrbs, PP_PARTICLE_UP drawn by RenderFieldPanel): every 4 ticks for the first 20, four bubbles (the
// repair kit's two) start about the feet (7 across; repair 19) 6 up, each a camera-facing square turning 5 a tick
// as it rises at 0.2-0.39 a tick, brightening 15 a tick for 10 ticks, then fading 3 a tick, flashing for two ticks
// (pok3) on its way up (the first at 35-36, each next 7 sooner); added. Kinds: 0 EF_HPTIME (green 220,250,220,
// pok1, 1.5-2.4 across), 1 EF_SPTIME / EF_CLEARTIME (blue 150,150,250), 2 EF_HALLUTIME (white, half as bright),
// 3 EF_REPAIRTIME (스패너.bmp, 2-3 across). In ecl_fild01 they are no brighter than 100.
class RisingOrbs {
public:
    RisingOrbs(int kind, double born, std::uint32_t seed, bool dim) : kind_(kind), dim_(dim), born_(born), rnd_{seed} {}
    // at: where the unit is now (a new set starts there)
    void advance(double now, const Vec3& at);
    bool finished(double now) const { return now >= born_ && ticks_ >= (kind_ == 2 ? 100 : 300); }
    // tex: the bubble and its flash
    void draw(QuadBatch& out, const Texture* const tex[2], const Vec3& camRight, const Vec3& camUp) const;

private:
    struct Bubble { bool there = true; int process = 0, alpha = 0, turn = 0, flash = 0, index = 0; float size = 1, rise = 0.2f; Vec3 at; };
    int kind_;
    bool dim_;
    double born_ = 0.0;
    ClientRand rnd_;
    long ticks_ = 0;
    std::vector<std::pair<Vec3, std::vector<Bubble>>> sets_;  // (where it started, world) -> bubbles (client units)
};

// A pair of wings on the back (EF_SAINTWING, roBrowserLegacy Rag/SaintWing.js, CRagEffect TexturedPair, PP_SAINTWING
// drawn by RenderSaintWing): two wings of wing003.bmp, 2 out, turned 135 and 45 degrees from the way the character
// faces, each a fan of ten feathers 10 long: five lit ones (added, pale blue 105,105,255, fainter toward the root)
// opening and closing with a beat (20-40 degrees, a full beat every 360 ticks), five bright ones over them (blended,
// 205,205,255) growing 0-1 longer with the beat. HEIGHT: the client computes it as -9 - (h - 115) * 0.17 from a value
// h it leaves at 0, which puts them 10.55 under the feet; per S. 16.12 ("пусть будут на спине") h = 115: 9 up, the
// back. Lasts for good (until the map changes).
class SaintWings {
public:
    explicit SaintWings(double born) : born_(born) {}
    void advance(double now);
    // facing: the heading the wings are turned from (the client's: the player's render angle; here 90 less the
    // heading straight behind the unit, so they sit on its back)
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, int facing) const;

private:
    double born_ = 0.0;
    long ticks_ = 0;
    int beat_ = 0, open_ = 20;
};

// Specks of light rising and puffs of smoke bursting (roBrowserLegacy Rag/StormLight.js + Peong.js, CRagEffect
// WhiteLightTrail / TexturedScatterArc, PP_PEONGUP / PP_PEONG): where it was made, at its tick (EF_PEONG 35, else 0),
// 30 sets of specks -- camera-facing whitelight.tga squares, added, each 3.5 (white: 2.5) out and up to 7 up, waiting
// up to 25 ticks, brightening 5 a tick (from their 30th fading 2), rising 0.08-0.13 (white 0.1-0.25) a tick and
// wandering while above the ground; pale blue (105,105,225) four a set 2-2.5 across, or white one a set 3-4 across --
// and (EF_PEONG, EF_MOVE_COORDINATE) for each quarter turn four sets of four puffs (peong1, 2, 3, 2), camera-facing,
// 2.5-4.5 across, blended, from 4 out and 4 up heading out within their quarter, waiting up to 10 ticks, then for 90
// ticks drifting out 0.03 a tick rising and falling once (1.5 at the top), brightening 2 a tick for 25 and from their
// 71st fading 1. Kinds: 0 EF_PEONG (white specks, puffs, 300 ticks), 1 EF_MOVE_COORDINATE (pale, puffs, 300),
// 2 EF_STORMKICK4 (pale, 200), 3 EF_STORMKICK5 (pale, 300).
class SpeckPuffs {
public:
    SpeckPuffs(int kind, double born, std::uint32_t seed);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= life_; }
    // tex: whitelight, peong1, peong2, peong3
    void draw(QuadBatch& out, const Texture* const tex[4], const Vec3& base, const Vec3& camRight, const Vec3& camUp) const;

private:
    struct Speck { float sink = 0, size = 2; int process = 0, alpha = 0; float angles[4] = {}; Vec3 at; };
    struct Puff { float size = 2.5f; int heading = 0, process = 0, alpha = 0, tex = 1; Vec3 at; };
    void start();
    int kind_, life_;
    double born_ = 0.0;
    ClientRand rnd_;
    long ticks_ = 0;
    std::vector<Speck> specks_;
    std::vector<Puff> puffs_;
};

// A rainbow (EF_RAINBOW, roBrowserLegacy Rag/Rainbow.js, CRagEffect Rainbow, PP_RAINBOW drawn by RenderRainbow):
// where the unit was, a half circle 50 across and twice as high standing across the way the camera looked then, in
// seven bands (red, orange, yellow, green, blue, indigo, violet, each 5 in 100 inward) of 21 pieces each, added, each
// piece a 21st of alpha_center.tga down. It turns a degree a tick about its middle, brightening one a tick for 180
// ticks, then fading one a tick for 180 more (300 ticks in all). `across` is the world direction it stands across.
class Rainbow {
public:
    explicit Rainbow(double born) : born_(born) {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 300; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& across) const;

private:
    double born_ = 0.0;
    long ticks_ = 0;
    int alpha_ = 0, roll_ = 0;
};

// The wedding's confetti (EF_COLORPAPER / EF_COLORPAPER2, roBrowserLegacy Rag/Confetti.js, CRagEffect WeddingBurst,
// PP_COLORPAPER drawn by RenderColorPaper): fifty handfuls of four little squares of white02.bmp (0.3-0.6), each its
// own colour, added, falling at 0.25-0.5 a tick from 110-160 above a spot up to 50 each way from where it was thrown,
// tumbling 2 degrees a tick; brightening 5 a tick to 250 over the first 60 ticks of each fall, within 10 of the
// ground dimming 10 a tick, then falling again from the top, three falls in all. Stays where it was thrown.
class Confetti {
public:
    Confetti(double born, std::uint32_t seed);
    void advance(double now);
    bool finished(double now) const;
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Paper {
        float size = 0.3f, speed = 0.25f;
        int turn = 0, tumble = 0, alpha = 0, age = 0, falls = 0;
        int r = 255, g = 255, b = 255;
        Vec3 at;
    };
    double born_ = 0.0;
    ClientRand rnd_;
    long ticks_ = 0;
    std::vector<Paper> papers_;
};

// Arcing hit streaks (roBrowserLegacy Rag/HitLine.js Streaks, CRagEffect WhiteSparkStreak / White02Burst /
// WhiteSparkRing, PP_HITLINE3 drawn by RenderHitLine): four a tick over the kind's ticks, each a thin three-sided tube
// of white02.bmp (added) along its last few places, flying one arc (6 a tick of a half turn) out across the ground and
// back down, following the unit; from its 36th tick it fades 5 a tick. 200 ticks.
// Kinds: 4 (EF_HITLINE4, Turn Kick: ticks 6-9, wait up to 30, 4 places, 0.05 thick), 5 (EF_HITLINE5, Counter Kick:
// ticks 0-2, away from `away` give or take 60, 6-12 out, wait 25-45, 3 places), 6 (EF_HITLINE6, Down Kick: ticks 0-4,
// wait 30-70, 4 places), all white with a blue glow round each; 7 (EF_HITLINE7: ticks 0-1, blue, part flown, 3 places).
class HitStreaks {
public:
    // (awayX, awayZ): for kind 5, from where it was aimed to the unit, client units
    HitStreaks(int kind, double born, std::uint32_t seed, float awayX = 0.0f, float awayZ = 0.0f);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 200; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Line {
        int process = 0, alpha = 0, angle = 0, length = 4;
        float radius = 0.1f, reach = 6, thickness = 1;
        float arcs[21] = {};
    };
    Vec3 place(const Line& l, int back) const;
    int kind_, away_;
    double born_ = 0.0;
    ClientRand rnd_;
    long ticks_ = 0;
    std::vector<Line> lines_;
};

class MagnumRings {
public:
    explicit MagnumRings(double born) : born_(born) {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 100; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Band { bool alive = true, second = false; int process = 0, turn = 0, alpha = 0, lean = 0; float height = 0, radius = 0; };
    double born_ = 0.0;
    long ticks_ = 0;
    std::vector<Band> bands_;
};

class Blast {
public:
    // Barrier (EF_BARRIER, Blast.js): no rings; a still sphere of 대폭발.tga, radius 13.5, its middle 10 up, alpha 100,
    // turned 2 degrees, 250 ticks
    enum class Kind { Magnum, WaterBall, Cart, Barrier };
    Blast(Kind kind, double born);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= life_; }
    double born() const { return born_; }
    // `ring` and `sphere` the kind's textures; `base` the place on the ground
    void draw(QuadBatch& out, const Texture* ring, const Texture* sphere, const Vec3& base) const;

private:
    struct Part {
        int duration = 30, fadeOut = 15, tick = 0;
        float radius = 0, speed = 0, accel = 0, alpha = 0, alphaSpeed = 254.0f / 15.0f, turn = 0;
        bool live() const { return tick >= 1 && tick <= duration; }
        void step(float turnSpeed);
    };
    double born_ = 0.0;
    int ticks_ = 0;
    Part rings_[2], sphere_;
    float ringWidth_ = 12.0f, lift_ = 0.0f;
    int life_ = 31;
};

// Endure (EF_ENDURE, roBrowserLegacy Rag/Endure.js, CRagEffect Endure), drawn flat on the screen 20 px over the
// character (following it), alpha blended, 80 ticks: the picture endure.tga, 150 px each way out from its middle,
// shrinking by 5 a tick ever slower until tick 45, fading in over 20 and out over the last third; and for its first
// 50 ticks a streak of alpha_down.tga every tick, 100 to 139 px out in a random direction and turned along it,
// 0.6 to 1.59 wide and 30 to 49 long each way, racing in at 4 px a tick slowing to a stop over its 40 ticks, fading in
// over 20 and out over its last 13 (those that would outlive the effect, from tick 41, stay dark).
class EndureSign {
public:
    EndureSign(double born, std::uint32_t seed);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 80; }
    void draw(QuadBatch& out, const Texture* sign, const Texture* streak, const Vec3& base, const Vec3& camRight,
              const Vec3& camUp, float worldPerPx) const;

private:
    struct Pic {
        float x = 0, y = -20, movedX = 0, movedY = 0, heading = 0, speed = 0, accel = 0;
        float width = 0, height = 0, widthSpeed = 0, widthAccel = 0, heightSpeed = 0, heightAccel = 0;
        float alpha = 0, alphaSpeed = 254.0f / 20.0f;
        int duration = 0, fadeOut = 0, tick = 0, settles = -1;
        bool step();
    };
    double born_ = 0.0;
    ClientRand rnd_;
    int ticks_ = 0;
    Pic sign_;
    std::vector<Pic> streaks_;
};

// The poison puffs (roBrowserLegacy Rag/PoisonSmoke.js, CRagEffect PoisonAttack / Detoxication): EF_PATTACK
// (Envenom's hit, Enchant Poison) and EF_DETOXICATION (Detoxify), 100 ticks, where the unit was (it does not
// follow): every 5 ticks a puff, the sprite particle3 (Detoxify's: particle2) playing its action (a frame every 4
// ticks), set 2 to 7 out in a random direction, rising at 0.3 to 0.59 a tick slowing to half over its 40 ticks,
// spinning 3 degrees a tick, 0.4 to 0.89 big, fading in over 10 ticks and out over its last 8; those that would
// outlive the effect (from tick 61) never show.
// `edp`: Enchant Deadly Poison's (EF_EDP, 120 ticks): a puff every 3 ticks, rising at 0.3 to 0.79 a tick, 0.2 to 0.39 big.
class PoisonPuffs {
public:
    PoisonPuffs(double born, std::uint32_t seed, bool edp = false)
        : born_(born), rnd_{seed}, life_(edp ? 120 : 100), every_(edp ? 3 : 5), edp_(edp) {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= life_ && puffs_.empty(); }
    double born() const { return born_; }
    // each puff shown: its world place, size, alpha (0..1), roll (degrees) and when its action started
    template <class Fn>
    void eachPuff(const Vec3& base, Fn&& fn) const {
        for (const Puff& p : puffs_) {
            if (p.tick < 1 || p.alpha <= 0) continue;
            const Vec3 w = toWorld(Vec3{p.offset.x, p.offset.y - p.rise, p.offset.z});
            fn(Vec3{base.x + w.x, base.y + w.y, base.z + w.z}, p.size, p.alpha / 255.0f, p.roll,
               born_ + p.launched * kTickSec);
        }
    }

private:
    struct Puff {
        Vec3 offset{};
        float speed = 0, slowing = 0, rise = 0, size = 0, roll = 0, alpha = 0, fading = 254.0f / 10.0f;
        int tick = 0, launched = 0;
    };
    double born_ = 0.0;
    ClientRand rnd_;
    int life_ = 100, every_ = 5;
    bool edp_ = false;
    int ticks_ = 0;
    std::vector<Puff> puffs_;
};

// Things thrown up to fall and bounce (roBrowserLegacy Rag/Scatter.js, MeleeHit.js Spark; CRagEffect Steal, Coin),
// from 10 above where the effect was made: Steal (EF_STEAL, 50 ticks): ten particle7 sparkles set off every way,
// up to 50 degrees up or down, 4 to 7 out, flying level at 0.5 to 0.99 a tick slowing to half, thrown up at 0.6 to
// 1.49, falling back ever faster and bouncing off the ground (a third as fast again), 1 to 1.99 big shrinking to
// nothing, fading over the last third. Mammonite's coins (EF_COIN, with its Maemor.str): at tick 20 five 동전
// sprites (a frame a tick) at a twelfth of the turn, 2 or 3 out, flying level at 0.5 to 0.99 (losing a 3.5th),
// thrown up at 2 to 5.96, 2 big, for 40 to 69 ticks fading over their last third, drawn where they are and were.
class Scatter {
public:
    enum class Kind { Steal, Coins };
    Scatter(Kind kind, double born, std::uint32_t seed);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 20 && sparks_.empty() && launched_; }
    Kind kind() const { return kind_; }
    // each drawn: world place, size, alpha (0..1), when its sprite's action started
    template <class Fn>
    void eachSpark(const Vec3& base, Fn&& fn) const {
        for (const Spark& s : sparks_) {
            if (s.tick < 1) continue;
            for (int i = s.segments - 1; i >= 0; --i) {
                if (s.tick - i < 1) continue;
                const Vec3 w = toWorld(s.trail[i]);
                const float a = s.alpha - i * (s.alpha / s.segments), z = s.size - i * (s.size / s.segments) / 2.0f;
                if (a <= 0 || z <= 0) continue;
                fn(Vec3{base.x + w.x, base.y + w.y, base.z + w.z}, z, a / 255.0f, s.started);
            }
        }
    }

private:
    struct Spark {
        float row[3] = {};
        Vec3 offset{}, flown{};
        float speed = 0, slowing = 0, lift = 0, pull = 0, size = 0, shrinking = 0, alpha = 254, fading = 0;
        int duration = 0, fadeOut = 0, tick = 0, segments = 1;
        double started = 0;
        Vec3 trail[2] = {};
    };
    void launch(int heading, int pitch, int out, Spark s);
    Kind kind_;
    double born_ = 0.0;
    ClientRand rnd_;
    int ticks_ = 0;
    bool launched_ = false;
    std::vector<Spark> sparks_;
};

// A ring on the screen over a unit (roBrowserLegacy Rag/ScreenFlash.js ScreenRing, the client's PP_2DCIRCLE drawn by
// Render2DCircle; StoneCurseRing): Sonic Blow's on the caster (EF_SONICBLOW, 40 ticks) and Over Thrust's (EF_OVERTHRUST,
// 40 ticks): alpha_center.tga, 20 px above the unit's feet on the screen, a piece every 10 degrees, growing from
// nothing by 7 px a tick, slowing to stop 40 ticks after its end, 10 px wide (a disc while smaller), fading out over
// all its ticks. Drawn in screen px: `k` world units a pixel.
class ScreenRing {
public:
    ScreenRing(double born, int duration);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ > duration_; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp,
              float k) const;

private:
    double born_ = 0.0;
    int duration_ = 40, ticks_ = 0;
    float radius_ = 0, speed_ = 7, accel_ = 0, size_ = 0, alpha_ = 254, alphaSpeed_ = 0;
};

// Adrenaline Rush (EF_HASTEUP, roBrowserLegacy Rag/ScreenFlash.js + OrbitParticle.js Orbiter, CRagEffect HasteUp),
// following the unit: 20 sparks on the screen 40 px above its feet, thin wedges of alpha_center.tga out from there,
// growing from nothing by 3.8 to 5.3 px a tick and turning 1 to 6.9 degrees a tick, slowing, until at their 40th tick
// they stop growing and turn 1.5 to 2.4 degrees a tick, for 80 ticks; and four sparkles (particle1, 1.2 big) a
// quarter turn apart, 7 out, circling ever faster and rising ever faster, fading over the last 10 of their 100 ticks.
// Bash's flash and its kin (roBrowserLegacy Rag/ScreenFlash.js, CRagEffect Bash / Flasher / AlphaCenterRise /
// TurnUndead), following the unit, drawn on the screen 40 px above its feet:
// - Bash (EF_BASH): a disc of alpha_down.tga, radius 100, fading in over 6 ticks to 170 and out over its last 10 of
//   40; and 20 sparks of alpha_center.tga, each turning 1 to 6.9 degrees a tick (slowing), 0.5 to 2.9 degrees wide
//   either side, 20 to 59 long and growing by 2 to 4.9 a tick, fading in by 20 a tick to 200 and out over the last
//   14 of their 40 ticks;
// - Summon Slave (EF_SUMMONSLAVE): Bash's sparks alone;
// - Flasher (EF_FLASHER): the sparks growing by 5 to 7.9 a tick for 70 ticks, and a flash (thunder_center.bmp,
//   20 across) facing the camera 10 above the feet, fading in over 6 ticks to 200, down to 120 at tick 40 and out
//   over the last 10 of its 70;
// - Turn Undead (EF_TURNUNDEAD): the disc closing in from 370 to nothing over 20 ticks (to 130), and five sparks
//   350 to 379 long, shrinking by 15 to 17.9 a tick and growing back once through nothing (to 150, 20 ticks).
// The dark closing round a blinded unit (EF_BLIND) and the Devil card's darkness (EF_DEVIL1..10) (roBrowserLegacy
// Rag/Blind.js, CRagEffect BLIND / RenderBlind): facing the camera at the unit, a square hole of fullb.tga (dark round
// its edges; each quarter the whole texture, clear in the middle) 65 across each way (Devil N: 140 - 10 N), and round
// it a frame of white02.bmp 100 wide, in near black (10; 30 for the Devil card), alpha blended; it fades in one step a
// tick to 255, and lasts as long as the scene.
class Darkness {
public:
    Darkness(double born, int devil) : born_(born), size_(devil == 0 ? 65.0f : 140.0f - devil * 10.0f),
                                       shade_(devil == 0 ? 10 : 30) {}
    void draw(QuadBatch& out, const Texture* hole, const Texture* frame, const Vec3& base, const Vec3& camRight,
              const Vec3& camUp, double now) const;

private:
    double born_ = 0.0;
    float size_ = 65.0f;
    int shade_ = 10;
};

class BashFlash {
public:
    enum class Kind { Bash, SummonSlave, Flasher, TurnUndead };
    BashFlash(Kind kind, double born, std::uint32_t seed);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ > life_; }
    int ticks() const { return ticks_; }
    Kind kind() const { return kind_; }
    // the disc and the sparks (alphaDown / alphaCenter textures), then Flasher's flash (additive)
    void draw(QuadBatch& out, const Texture* alphaDown, const Texture* alphaCenter, const Texture* flash,
              const Vec3& base, const Vec3& camRight, const Vec3& camUp, float k) const;
    // Turn Undead's ring (ScreenFlash.js, tick 50): ring_liner.tga lying 7 up, growing ever faster for 15 ticks then
    // ever slower, fading over the last 10 of its 30 ticks
    void drawRing(QuadBatch& out, const Texture* ringLiner, const Vec3& base) const;

private:
    struct Fade {
        float alpha = 0, maxAlpha = 254, speed = 0;
        int duration = 0, fadeAt = -1;
        void step(int tick) {
            if (tick == fadeAt) speed = -alpha / static_cast<float>(duration - tick);
            alpha = std::min(maxAlpha, std::max(0.0f, alpha + speed));
        }
    };
    struct Spark {
        float heading = 0, turn = 0, slowing = 0, spread = 0, length = 0, growth = 0;
        Fade fade;
    };
    Kind kind_;
    double born_ = 0.0;
    ClientRand rnd_;
    int ticks_ = 0, life_ = 40;
    bool disc_ = false;
    float discRadius_ = 0, discSpeed_ = 0;
    Fade discFade_, flashFade_;
    std::vector<Spark> sparks_;
    bool ring_ = false;
    float ringSize_ = 0, ringSpeed_ = 1.5f, ringAccel_ = 0.15f;
    Fade ringFade_;
};

class HasteUp {
public:
    HasteUp(double born, std::uint32_t seed);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ > 100; }
    double born() const { return born_; }
    void drawSparks(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp,
                    float k) const;
    // each sparkle: its world place, size and alpha (0..1)
    template <class Fn>
    void eachSparkle(const Vec3& base, Fn&& fn) const {
        if (ticks_ < 1 || ticks_ > 100) return;
        for (const Orbit& o : orbits_) {
            const Vec3 c{sinDeg(o.heading) * 7.0f, o.y, cosDeg(o.heading) * 7.0f};
            const Vec3 w = toWorld(c);
            fn(Vec3{base.x + w.x, base.y + w.y, base.z + w.z}, 1.2f, o.alpha / 255.0f);
        }
    }

private:
    struct Spark {
        float heading = 0, turn = 0, slowing = 0, spread = 0, length = 0, growth = 0, after = 0;
    };
    struct Orbit {
        float heading = 0, speed = 0.3f, y = 0, rise = -0.1f, alpha = 254, alphaSpeed = 0;
    };
    double born_ = 0.0;
    ClientRand rnd_;
    int ticks_ = 0;
    Spark sparks_[20];
    Orbit orbits_[4];
};

// Triple Attack's clouds (EF_TRIPLEATTACK, roBrowserLegacy Rag/CloudTrail.js, CRagEffect CloudDrift), 100 ticks: at
// its first two ticks four trails each from a spot near the attacker (3 to either side, up to 15 behind, 8 to 12 up),
// running 20 to 40 the way to the target: a thin pentagon of cloud11.tga (0.25 round, blended, yellow 255,255,55)
// and one 0.25 wider (added, 255,255,200) swept along it. Each waits up to 19 ticks, brightens 8 a tick for 5 ticks
// and fades 4 a tick. Where the attacker stood (they do not follow); `to` the target from there, client units.
class CloudTrail {
public:
    CloudTrail(double born, std::uint32_t seed, const Vec3& to);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ > 100; }
    int ticks() const { return ticks_; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Trail {
        int process = 0, alpha = 0, way = 0;
        float fromX = 0, fromZ = 0, up = 0, length = 0, toX = 0, toZ = 0;
    };
    void launch();
    double born_ = 0.0;
    ClientRand rnd_;
    int ticks_ = 0;
    Vec3 to_{};
    std::vector<Trail> trails_;
};

// Steel Body's bubbles (EF_STEELBODY, roBrowserLegacy Rag/GumgangBubbles.js, CRagEffect SuperSlashFan): on the unit
// for as long as the status lasts, four rings of four bubbles, each one of super1..5.bmp facing the camera, 7
// across, blue (100,100,255), added, 4 out from the middle at a random heading and up to 9 up; each fades in by 25 a
// tick for 9 ticks and out by 12 a tick after, and when nearly gone starts again at a new heading, picture and
// height (3 to 10 up); the four of a ring start at 70, 130, 190 and 250, already fading. A bubble's picture lies one
// way or the other round as it is in front of the unit or behind, and by its picture.
// `npc`: Power Up's (EF_GUMGANGNPC, NPC_POWERUP): two rings, red (255,20,20). `rings` (1..4, 0 = by kind): EF_GUMGANG's
// one ring, blue.
class SteelBubbles {
public:
    // doubleRed: EF_DOUBLEGUMGANG (Warmth): 2 rings, 2 across, first alphas 40/80/120/160, each bubble drawn three
    // times (255,100,100 x1, 120,0,0 x1.2 and x2), none brighter than the ticks it has been going
    SteelBubbles(double born, double until, std::uint32_t seed, bool npc = false, int rings = 0, bool doubleRed = false);
    void advance(double now);
    bool finished(double now) const { return now >= until_; }
    // camYaw: the camera's turn about up in the client's degrees (cameraTurn's yaw)
    void draw(QuadBatch& out, const Texture* const pictures[5], const Vec3& base, const Vec3& camRight,
              const Vec3& camUp, int camYaw) const;

private:
    struct Bubble { float age = 10, alpha = 0; int picture = 0, angle = 0; float y = 0; };
    double born_ = 0.0, until_ = 0.0;
    ClientRand rnd_;
    long ticks_ = 0;
    Bubble bubbles_[16];
    int count_ = 16;
    bool npc_ = false;
    bool double_ = false;
};

// Chain Combo's plates (EF_TEIHIT1, roBrowserLegacy Rag/HitPlates.js, CRagEffect TexturedScatter): where the unit
// was struck, 80 long thin plates of alpha_center.tga (yellow 225,225,80, added), each turned to a random heading
// and tilted a random way about it, 1.4 wide and 33.6 long; each waits 10 to 34 ticks, then flies out from 10
// behind the middle at 3 a tick, brightening by 15 a tick from its 11th tick to its 20th and fading by 5 after.
class HitPlates {
public:
    // `raid`: Sightless Mind's (EF_TEIHIT3): shorter, wider plates (lens2.tga, light blue 65,184,240, 2 wide and 32
    // long) that wait 20 to 29 ticks and fly out at 2 a tick
    HitPlates(double born, std::uint32_t seed, bool raid = false, bool white = false);
    // EF_TEIHIT1X: 24 sets, white, of lens1.tga
    static HitPlates x(double born, std::uint32_t seed) { return HitPlates(born, seed, false, true); }
    bool raid() const { return raid_; }
    bool white() const { return white_; }
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ > 90; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Plate { int process = 0, heading = 0, tilt = 0, alpha = 0; float distance = -10; };
    bool raid_ = false, white_ = false;
    double born_ = 0.0;
    ClientRand rnd_;
    int ticks_ = 0;
    std::vector<Plate> plates_;
};

// Combo Finish's sparks (EF_HITLINE, roBrowserLegacy Rag/HitLine.js, CRagEffect WhiteSparks): where the unit was
// struck, four sparks a tick for its first four ticks, each a thin three-sided tube of white02.bmp (added, warm
// white) along the path it has flown: it waits up to 25 ticks, then flies 6 to 13 out across the ground in arcs (8
// degrees of a half turn a tick, 1.5 times as high as out), each bounce 70% the size of the last, trailing its last
// 20 places fading toward the tail; from its 36th tick it fades by 5 a tick.
class HitLineSparks {
public:
    // `kind` 2: EF_HITLINE2's red sparks (Raging Palm Strike); 0: warm white
    HitLineSparks(double born, std::uint32_t seed, int kind = 0);
    void advance(double now);
    bool finished(double now) const;
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Line {
        int process = 0, alpha = 0, angle = 0;
        float reach = 0;
        float arcs[21] = {};
        int bounces[21] = {};
    };
    Vec3 place(const Line& l, int back) const;
    double born_ = 0.0;
    int kind_ = 0;
    ClientRand rnd_;
    int ticks_ = 0;
    std::vector<Line> lines_;
};

// A band of light about a point (roBrowserLegacy Rag/Cylinder.js Band, the client's PP_3DCYLINDER drawn by
// RenderArcBand): a ring of pieces every 36 degrees, its foot a circle of its inner size, its head one of its outer
// size `height` above (each piece a quarter of the texture across, going round once every four pieces), turned
// about x by its latitude then about y by its longitude, moving up its own axis; its sizes, height and speeds each
// change by their own amounts a tick. It fades in at its speed up to its most, and from its fade-out tick out by its
// end; one that would outlast its effect fades to end with it. Alpha blended. Client units from `base`.
struct Band {
    int duration = 0, cnt = 0, fadeOutCnt = -1;
    float inner[3] = {}, outer[3] = {}, height[3] = {}, maxHeight = 100;
    float rise[2] = {}, lift[3] = {}, moved[3] = {};
    float longitude[3] = {}, latitude = 0;
    float alpha = 254, maxAlpha = 254, alphaSpeed = 0;
    bool shrinks = false, cutShort = false;
    // one tick; `left`: the effect's ticks left. False once past its end.
    bool tick(long left);
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, int r = 255, int g = 255, int b = 255) const;
};

// Enhance (EF_ENHANCE, roBrowserLegacy Rag/CrossStreak.js, CRagEffect Enhance), 80 ticks where it was put: a pillar of
// alpha_down.tga 6 across growing up by 2 a tick, slowing, to no more than 50, at 128, fading over the last third;
// and every 5 ticks a streak (alpha_down.tga, two thin planes crossed, 7 long each way and 0.25 thick) 2 to 6 out,
// shooting up at 2 a tick for 50 ticks (those outliving the effect fade out with it). Alpha blended.
class Enhance {
public:
    Enhance(double born, std::uint32_t seed);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 80; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Streak { float x = 0, z = 0, risen = 0, alpha = 254, alphaSpeed = 0; int cnt = 0; bool cut = false; };
    double born_ = 0.0;
    ClientRand rnd_;
    long ticks_ = 0;
    Band pillar_;
    std::vector<Streak> streaks_;
};

// The ball of light round a character (EF_LIGHTSPHERE 1000 ticks / EF_LIGHTSPHERE2 for good; roBrowserLegacy
// Rag/LightSphere.js, CRagEffect TexturedAura + TexturedSparkle), following it: a glow of thunder_center.bmp facing the
// camera 10 up, 5 across (breathing 5%), its corners from 135 degrees, drawn added six times over in the client's
// fall-through colours, 1 a tick brighter to tick 300 then fainter; and 320 thin beams of white02.bmp from 10 above
// the feet, each two crossed quads tapering to a point in its own direction, blue (105,105,255) or paler (55,55,225),
// added at 40: each reaches from 1 to 10 (2% further a tick) and pulses in and out (1 or 2 degrees a tick); from tick
// 500 they fade 1 a tick.
class LightSphere {
public:
    LightSphere(double born, std::uint32_t seed, int life);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= life_; }
    void draw(QuadBatch& out, const Texture* glow, const Texture* beam, const Vec3& base, const Vec3& camRight,
              const Vec3& camUp) const;

private:
    struct Beam { int rise = 0, turn = 0, pulse = 0, speed = 1, alpha = 40, age = 0; bool pale = false; float reach = 1; };
    double born_ = 0.0;
    int life_ = 1000, glowAlpha_ = 0, glowProcess_ = 0, breath_ = 0;
    long ticks_ = 0;
    std::vector<Beam> beams_;
};

// Circle Power's twinkles round a character (roBrowserLegacy Rag/TwinkleRing.js, CRagEffect TexturedTwinkleRing /
// EmpShockBurst, PP_COLOR_PANEL), following it: at once and at tick 10 four panels of freeze_a.bmp standing up round
// it, one coming in every 20 ticks, each facing its own random way, as wide as tall, from 10 up past 20 (2% a tick,
// wavering 10% as it turns a degree a tick), its foot 10 above the character less half its width; past 20 it fades 3 a
// tick from 100 and starts again small facing a new way, until its 300th tick. Added in the level's colour (levels 2-8;
// 8 grey, its last panel white). Level 0 (EF_CIRCLEPOWER, EF_SU_SOUL_ATTACK): emp shock.tga, blue, from 200, starting
// again for as long as the effect lasts.
class TwinkleRing {
public:
    TwinkleRing(double born, std::uint32_t seed, int level);
    void advance(double now);
    bool finished(double now) const { return level_ >= 2 && now >= born_ && ticks_ >= 400; }
    int level() const { return level_; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Panel { int index = 0, process = 0, phase = 0, facing = 0, alpha = 0; float height = 10, size = 0; bool alive = true; };
    void stand();
    double born_ = 0.0;
    ClientRand rnd_;
    int level_ = 2;
    long ticks_ = 0;
    std::vector<Panel> panels_;
};

// Chimney smoke (EF_SMOKE, roBrowserLegacy Rag/DriftParticle.js chimneyPuff), 50 ticks, following the unit: 1 to 4
// puffs of the sprite 굴뚝연기, 1.5 big, 9 above it, each rising its own way (75 to 104 degrees from flat, any way
// round) at 0.3 to 0.5 a tick, rolling 0.75 degrees a tick, fading out over the last third. pace: 1 = the client's speed;
// 0.5 = the same path in twice the time.
class ChimneyPuffs {
public:
    ChimneyPuffs(double born, std::uint32_t seed, float pace = 1.0f);
    void advance(double now);
    bool finished(double now) const { return paced(now) >= born_ + 50 * kTickSec; }
    double born() const { return born_; }
    double paced(double now) const { return born_ + (now - born_) * pace_; }  // the time its sprite plays by
    // each puff: its world place, size, alpha (0..1) and roll (degrees)
    template <class Fn>
    void eachPuff(const Vec3& base, Fn&& fn) const {
        if (ticks_ <= 0.0f) return;
        for (const Puff& p : puffs_) {
            const float way = p.speed * ticks_;
            const Vec3 w = toWorld(Vec3{p.dir.x * way, p.dir.y * way - 9.0f, p.dir.z * way});
            fn(Vec3{base.x + w.x, base.y + w.y, base.z + w.z}, 1.5f, alpha_ / 255.0f, 0.75f * ticks_);
        }
    }

private:
    struct Puff { Vec3 dir; float speed = 0; };
    double born_ = 0.0;
    float pace_ = 1.0f;
    float ticks_ = 0;  // with the part of a tick, so that a slow puff does not move in steps
    float alpha_ = 254;
    std::vector<Puff> puffs_;
};

// Motes rising round a character (roBrowserLegacy Rag/FrostMotes.js, CRagEffect FreezingCircle, PP_3DAURA_2), for as
// long as it stands: four sets of four motes facing the camera, added, each drawn twice, starting up to 100 under the
// character and rising 0.15 a tick, wandering (eight angles drifting toward random goals); at 250 alpha, fading from
// 20 up to gone at 30 up, where they start again from below. EF_LEVEL99_3: freezing_circle.bmp 1.6 across, white;
// EF_LEVEL99_4: whitelight.tga 4.8 across, blue (80,80,255); EF_GREEN99_3: whitelight.tga 1.6, white. EF_MAP_GHOST: one
// ghost.bmp mote 6.4 across, grey (155), up to 8 to either side, rising 0.6 a tick, fading from 40 up and starting
// again past 50 up. A mote under the ground is not drawn.
class FrostMotes {
public:
    enum class Kind : std::uint8_t { Frost, Blue, Green, Ghost };
    FrostMotes(Kind kind, std::uint32_t seed);
    Kind kind() const { return kind_; }
    void advance(double now);
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp) const;
    static const char* texture(Kind k);

private:
    struct Set {
        bool alive = false;
        Vec3 motes[4];
        float angles[16] = {};
    };
    void drift(float* angles, int at);
    Kind kind_;
    ClientRand rnd_;
    double last_ = -1.0;
    Set sets_[4];
};

// The marks under an actor (roBrowserLegacy Rag/ActorMark.js, PP_3DTEXTURE): EF_TOPRANK, the rank ring
// (LockOn128.tga turning 4.5 degrees a tick, red 250 with green and blue (10 - rank) x 25; rank 11 plain green) and
// EF_PARTY, the party ring (party.tga, blue 50,50,253, still). One square 8 across lying flat 2 above the ground under
// the actor, following it, alpha 254, alpha blended; 9999 ticks.
class GroundMark {
public:
    GroundMark(double born, bool party, int rank = 0);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 9999; }
    bool party() const { return party_; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    double born_ = 0.0;
    bool party_ = false;
    long ticks_ = 0;
    float longitude_ = 0;
    int r_ = 250, g_ = 250, b_ = 250;
};

// The warp portal (EF_PORTAL, roBrowserLegacy Rag/Ripple.js, CRagEffect Portal), 100 ticks where it was put: two
// bands of ring_blue.tga about the spot, 3.5 and 4 across and 40 and 50 high, turning 4 and 5 degrees a tick, fading
// in over 6 ticks to 128 and out over the last 6; and every 14 ticks a flat ring of it 1 above the ground (PP_3DCIRCLE),
// growing from nothing by 1 a tick slowing to half that over its 30 ticks, 8 wide, fading over its last 15.
// `ready` (EF_READYPORTAL, 100 ticks): only the rings (each with ef_readyportal.wav, played by the caller).
class PortalRings {
public:
    PortalRings(double born, bool ready);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 100 && ripples_.empty(); }
    // whether a ring started this tick (for the readied portal's sound)
    int ringsStarted() const { return started_; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Ripple {
        int cnt = 0;
        float radius[3] = {0, 1, -(1.0f / 30.0f) * 0.5f}, alpha = 254, alphaSpeed = 0;
        bool cutShort = false;
    };
    double born_ = 0.0;
    bool ready_ = false;
    long ticks_ = 0;
    int started_ = 0;
    std::vector<Band> bands_;
    std::vector<Ripple> ripples_;
};

// Bowling Bash's burst (EF_BOWLINGBASH, roBrowserLegacy Rag/Ripple.js bowlingBash, CRagEffect BowlingBash), on the
// unit, 250 ticks: a cone band of ring_blue.tga turned the way it faces, 8 across at its mouth and 3 at its foot, 3.5
// tall, widening by 0.5 a tick less 0.03 more each tick, from 240 bright, fading over the last half of its 20 ticks; 5
// ticks on another, 20 degrees round, 7 fainter, for 15. At once a flat ring of ring_yellow.tga round the unit, 8 out
// and 5 wide, growing by 0.7 a tick slowing to nothing over 30 ticks, from its 20th by 0.08 a tick; 45 bright, fading
// over its last 15 of 50. Alpha blended.
class BowlingBash {
public:
    BowlingBash(double born, int facing) : born_(born), facing_(facing) {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 250; }
    void draw(QuadBatch& out, const Texture* blue, const Texture* yellow, const Vec3& base) const;

private:
    double born_ = 0.0;
    int facing_ = 0;
    long ticks_ = 0;
    std::vector<Band> bands_;
    struct Ring { int cnt = 0; float radius[3] = {8.0f, 0.7f, -0.7f / 30.0f}, alpha = 45, alphaSpeed = 0; } ring_;
    bool ringOn_ = false;
};

// Twelve blue spokes round a unit, 5 under its feet (EF_DQ9_CHARGE 895-898, roBrowserLegacy Rag/ChargeFan.js, CRagEffect
// TexturedSpiral*): four spokes a tick for the first three ticks, at (tick * 4 + which) * 30 degrees, added at 255,
// following the unit: 0 slices of alpha_center.tga (blue) out to 100, 10 degrees wide (the client draws them over
// everything; here depth-tested); 1 wedges of shockwave_c.bmp (105,105,255) 50 long, 14 degrees wide; 2 rows of its
// squares (15 to the corners) 15 apart running in 1 a tick, those out to 100 drawn; 3 curling rows (65,65,255) of 7
// running in 0.66 a tick, brightening 2 a tick, 30 degrees about the spoke, and a darker row (35,35,255) 50 degrees
// about it running in 1 a tick, the spoke bending 5 degrees past 20, 33, 46, 59, 71 and 84. 500 ticks (3: 5000).
class ChargeFans {
public:
    ChargeFans(double born, int kind) : born_(born), kind_(kind) {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= (kind_ == 3 ? 5000 : 500); }
    int kind() const { return kind_; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Spokes { int angles[4] = {}; float distance = 0, outer = 0; int alpha = 255; };
    double born_ = 0.0;
    int kind_ = 0;
    long ticks_ = 0;
    std::vector<Spokes> spokes_;
};

// Little round walls scattered on a spot (EF_REDLINE 800 / EF_BLUELINE 899, roBrowserLegacy Rag/SpreadWalls.js +
// TetraVortex.js Walls, CRagEffect TexturedSpreadFlat, PP_HEIGHT_RAMP drawn by RenderArcWalls), where the unit was:
// scatters of four walls each (red: 3 of ring_red.tga, 5 out, 120 high, starting 60 to 99 ticks along; blue: 6 of
// ring_blue.tga, up to 16 out, 30/60/90/120 high, fainter, 50 to 99 along, each scatter blue, darker or darkest),
// each an inner faint red ring (alpha blended) and an outer one in the scatter's colour, half as wide again and turned
// 45 degrees on (added), turning a degree a tick; each rises over 15 ticks from its 100th, then from its 125th sinks
// 5 and fades 15 a tick. Red lasts 75 ticks (cut short), blue 999.
class SpreadWalls {
public:
    SpreadWalls(double born, std::uint32_t seed, bool blue);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && (ticks_ >= life_ || ticks_ >= 140); }
    bool blue() const { return blue_; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Wall { int process = 0, turn = 0, alpha = 0; float top = 0, height = 0, radius = 0, x = 0, z = 0; };
    struct Scatter { int rgb[3] = {255, 255, 255}; Wall walls[4]; };
    double born_ = 0.0;
    long ticks_ = 0, life_ = 999;
    bool blue_ = false;
    std::vector<Scatter> scatters_;
};

// The teleport's rising rings (EF_TELEPORTATION2, roBrowserLegacy Rag/TeleportRings.js, PP_TELEPORTATION2 drawn by
// Render3DCasting), 200 ticks where the unit was: four bands of magic_violet.tga, blue (100,100,255) and added, ever
// wider (1.5 to 5 out), lower (100 to 15 high) and fainter (100 to 40), leaning 90 to 87 degrees, each turning 5, 4,
// 3, 2 degrees a tick. They rise and sink over 90 ticks (a sine), waving round as they do (30% of their height);
// from tick 68 they fade 1 a tick, and from 90 10 a tick.
class TeleportRings {
public:
    explicit TeleportRings(double born);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 200; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Ring {
        int process = 0, rotStart = 0, alphaB = 0, riseAngle = 90, top = 0;
        float maxHeight = 0, distance = 0, height[21] = {};
        bool sinking = false;
    };
    double born_ = 0.0;
    long ticks_ = 0;
    Ring rings_[4];
};

// Sparkles circling a unit (roBrowserLegacy Rag/OrbitParticle.js, PP_3DPARTICLEORBIT Orbiter), and pillars:
// - Exit (EF_EXIT): a pillar of alpha_down.tga 4.5 across and 35 tall fading in to 90 over 30 ticks and out over the
//   last 20 of 100; every 9 ticks a sparkle (particle1, 0.55) 3 out rising at 1.2 a tick, slowing to a third, 50 ticks;
// - SP recovery (EF_HEALSP): three pale blue (32,176,232) pillars (2.5/3.5/4.5 across, 15/25/35 tall, to 16/32/64)
//   turning 5 degrees a tick; every other tick such a sparkle of particle2 over 30 ticks;
// - the sphere (EF_SPHERE): every 10 ticks a sparkle (1.2) 30 below spiralling out 0.15 a tick (8 degrees a tick,
//   slowing 0.01) and rising 0.15, for 300 ticks; from its 95th it comes back in; the effect lasts 251 ticks;
// - the cone (EF_CONE): at once and at 130 a sparkle 30 below spiralling out 0.2 a tick (15 degrees, slowing 0.01),
//   rising 0.1 a tick faster by 0.005; the effect lasts 200 ticks (a sparkle outliving it fades out with it).
// - the warp (EF_WARP, 80 ticks): every 20 ticks a flat ring_yellow.tga ring (a piece every 22.5 degrees) 10 wide
//   spreading from 2 by 1.25 a tick slowing, at 200, fading over its last half (gone with the effect); every other
//   tick a sparkle (0.2) 1 or 1.7 out circling 3 or 6 degrees a tick, rising or falling up to 0.6 a tick slowing by
//   half, over 40 ticks.
class OrbitSparkles {
public:
    enum class Kind : std::uint8_t { Exit, HealSp, Sphere, Cone, Warp };
    OrbitSparkles(Kind kind, double born, std::uint32_t seed);
    void advance(double now);
    bool finished(double now) const;
    double born() const { return born_; }
    void drawPillars(QuadBatch& out, const Texture* tex, const Vec3& base) const;
    void drawRings(QuadBatch& out, const Texture* tex, const Vec3& base) const;  // the warp's (ring_yellow.tga)
    // each sparkle: its sprite (0 particle1, 1 particle2), world place, size and alpha (0..1)
    template <class Fn>
    void eachSparkle(const Vec3& base, Fn&& fn) const {
        for (const Orbiter& o : orbiters_) {
            if (o.cnt < 1 || o.cnt > o.duration || o.alpha <= 0.0f) continue;
            const float h = static_cast<float>(static_cast<int>(o.heading[0]));
            const Vec3 w = toWorld(Vec3{o.lift[0] + sinDeg(h) * o.radius[0], o.lift[1], o.lift[2] + cosDeg(h) * o.radius[0]});
            fn(o.sprite, Vec3{base.x + w.x, base.y + w.y, base.z + w.z}, o.size, o.alpha / 255.0f);
        }
    }

private:
    struct Orbiter {
        int cnt = 0, duration = 0, fadeOutCnt = -1, changeAt = -1, sprite = 0;
        float radius[3] = {}, heading[3] = {}, rise[2] = {}, lift[3] = {}, change[2] = {};
        float size = 1, alpha = 254, alphaSpeed = 0;
        bool fading = false;
    };
    void launch(Orbiter o, float fromY, float fromOut);
    void rising(int sprite, int duration);
    Kind kind_;
    double born_ = 0.0;
    ClientRand rnd_;
    long ticks_ = 0;
    int duration_ = 100;
    std::vector<Orbiter> orbiters_;
    std::vector<Band> pillars_;
    struct FlatRing { int cnt = 0, fadeOutCnt = 40; float radius[3] = {2.0f, 1.25f, -(1.25f / 80.0f) * 0.5f}, alpha = 200, alphaSpeed = 0; };
    std::vector<FlatRing> rings_;
};

// Resurrection's rings (EF_REVIVE, Cylinder.js), 250 ticks where the revived one was: every 25 ticks a yellow band
// (ring_yellow.tga) 7.5 high, turning 1.5 degrees a tick and that 0.03 faster each tick, at 240: the first 11 across
// at the foot and 7.5 at the head for as long as the effect, fading over its last tenth; the others 10.5 and 7.5,
// narrowing 0.12 a tick (less 0.003 each tick), for 60 ticks, fading over the last 30.
class Revive {
public:
    explicit Revive(double born) : born_(born) {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 250 && bands_.empty(); }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
        for (const Band& b : bands_) b.draw(out, tex, base);
    }

private:
    double born_ = 0.0;
    long ticks_ = 0;
    std::vector<Band> bands_;
};

// Bands of light where they were made (roBrowserLegacy Rag/Cylinder.js, CRagEffect's cases of PP_3DCYLINDER):
// 0 the teleport (EF_TELEPORTATION, 100 ticks): a ring_blue.tga band 4 across growing 5 a tick taller and that 0.25
//   more each tick (to 100), turning 2 a tick, fading and narrowing to nothing over its 60 ticks;
// 1 arriving (EF_ENTRY, 100): a ring_blue.tga band 6 to 5 across, 6.5 high and lower by 0.1 a tick, widening 0.08 a
//   tick, turning -10 a tick, brightening 10 a tick to 245, fading over its last 11 of 55; inside it a pillar of it
//   (a piece every 45) 4.5 across turning 10 a tick, growing 2.5 a tick taller slowing to none, at 160, fading over
//   its last 18 of 55;
// 2 a potion's pillar (EF_POTIONPILLAR, 150): every tick a band of alpha_down.tga 4.5 across and 10 high, growing 1 a
//   tick taller and that 0.01 more each tick, brightening to 90 over 20 ticks, fading over its last 10 of 50;
// 3 the Fire Pillar's rings (EF_FIREPILLARON, 8000): as RingStack.
class BandSet {
public:
    BandSet(int kind, double born) : kind_(kind), born_(born) {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= life() && bands_.empty(); }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
        for (const Band& b : bands_) b.draw(out, tex, base);
    }

private:
    long life() const { return kind_ == 3 ? 8000 : kind_ == 2 ? 150 : 100; }
    int kind_;
    double born_ = 0.0;
    long ticks_ = 0;
    std::vector<Band> bands_;
};

// The flash spreading on the ground (roBrowserLegacy Rag/SkillAura.js AuraSheet, CRagEffect TexturedSkillAura):
// Detecting (EF_DETECTING) a white square of effect\fashasha.tga lying flat 5 above the spot, its half-width growing
// 1.5 a tick (faster each tick) for 17 ticks, then 0.1 a tick; opaque, fading from its 40th tick to its 57th.
// `type` (SkillAura.js TYPES): 0 Detecting, 2 EF_DETECT2, 3 EF_DETECT3 (quick: slowing at 10, fading from 30), 4
// EF_DETECT4 (red 255,140,140), 8 EF_WINDCUTTER (green 140,255,140); wave() its sound (or null).
class AuraSheet {
public:
    explicit AuraSheet(double born, int type = 0);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 57; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;
    static const char* wave(int type);

private:
    double born_ = 0.0;
    int slowAt_ = 17, fadeAt_ = 40, r_ = 255, g_ = 255, b_ = 255;
    long ticks_ = 0;
    float width_ = 0.0f, speed_ = 1.5f, growth_ = 1.5f / 14.0f, alpha_ = 254.0f, fade_ = 0.0f;
};

// Blitz Beat (EF_BLITZBEAT, roBrowserLegacy Rag/CrossStreak.js, CRagEffect BlitzBeat), 250 ticks on the hunter: at
// once ten streaks (ac_center2.tga as two crossed planes, 2 to 5.9 long) 15 ahead of the hunter (toward `facing`,
// degrees about y in client space), 3.5 to a random side and 7 up, rushing back at 1.2 a tick, ever faster, until at
// tick 10 they slow to 0.3; they fade in at once and out over the last 2 of their 20 ticks. After its 35th tick,
// every third tick, one small green ring per hit (magic_green.tga band, 1.5 across and 3.5 tall, on its side, ahead
// of the hunter, up to 2 to its side and 2 to 12 up) moving off along its axis and slowing for 12 ticks.
class BlitzBeat {
public:
    BlitzBeat(double born, std::uint32_t seed, float facing, int hits);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 250 && bands_.empty() && streaks_.empty(); }
    void drawStreaks(QuadBatch& out, const Texture* tex, const Vec3& base) const;
    void drawRings(QuadBatch& out, const Texture* tex, const Vec3& base) const {
        for (const Band& b : bands_) b.draw(out, tex, base);
    }

private:
    struct Streak {
        int cnt = 0;
        float start[3] = {}, moved[3] = {};
        float speed = -1.2f, accel = -0.1f, width = 0, widthSpeed = 0.1f, widthAccel = -0.01f;
        float alpha = 0, alphaSpeed = 125;
    };
    double born_ = 0.0;
    ClientRand rnd_;
    float facing_ = 0.0f;
    int hits_ = 0, beats_ = 0;
    long ticks_ = 0;
    std::vector<Streak> streaks_;
    std::vector<Band> bands_;
};

// Remove Trap (EF_REMOVETRAP, roBrowserLegacy Rag/OrbitParticle.js, CRagEffect RemoveTrap), 70 ticks where the trap
// was: at once and 7 ticks on, twelve sparkles (particle1 sprite, 0.8 big) flung up at 2 a tick, each along its own
// heading, falling back ever faster (by 0.08 to 0.089 more a tick) and moving out by 0.2 a tick, fading over their
// last 15 of 50 ticks.
class RemoveTrap {
public:
    RemoveTrap(double born, std::uint32_t seed) : born_(born), rnd_{seed} {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 70; }
    double born() const { return born_; }
    // each sparkle: its world place, size and alpha (0..1)
    template <class Fn>
    void eachSparkle(const Vec3& base, Fn&& fn) const {
        for (const Orbit& o : orbits_) {
            if (o.cnt < 1 || o.cnt > 50 || o.alpha <= 0.0f) continue;
            const Vec3 w = toWorld(Vec3{sinDeg(o.heading) * o.radius, o.y, cosDeg(o.heading) * o.radius});
            fn(Vec3{base.x + w.x, base.y + w.y, base.z + w.z}, 0.8f, o.alpha / 255.0f);
        }
    }

private:
    struct Orbit {
        int cnt = 0;
        float heading = 0, radius = 0, y = 0, rise = -2.0f, falling = 0.08f, alpha = 254, alphaSpeed = 0;
    };
    double born_ = 0.0;
    ClientRand rnd_;
    long ticks_ = 0;
    std::vector<Orbit> orbits_;
};

// The cold hit (EF_COLDHIT, roBrowserLegacy Rag/ColdHit.js, CRagEffect ColdHit): flat on the screen over the hit one
// (following it), 50 ticks: nine shards of ice.tga flying out every 40 degrees (each up to 15 back and 44 on),
// starting 0 to 4 px out and 20 up; every third long (100 to 109 by 10 px) and fast (12.8 to 16.8 px a tick), the rest
// 45 to 49 by 4 and 4.8 to 8.8; each a diamond turned along its heading, slowing to two thirds of its speed over its
// 15 ticks, at alpha 200 fading over the last 10. A puff of smoke.tga rises (up to 20 degrees off) at 0.85 px a tick
// at once and again 7 ticks on, growing 6 px a tick each way, from its 10th tick 0.5, for 25 ticks, fading over its
// last 8.
class ColdHit {
public:
    ColdHit(double born, std::uint32_t seed);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 50; }
    // `ice`: ice.tga, `smoke`: smoke.tga; `k`: world units per screen px at the unit
    void draw(QuadBatch& out, const Texture* ice, const Texture* smoke, const Vec3& base, const Vec3& camRight,
              const Vec3& camUp, float k) const;

private:
    struct Pic {
        float x = 0, y = 0, movedX = 0, movedY = 0, heading = 0, speed = 0, accel = 0;
        float width = 0, height = 0, widthSpeed = 0, heightSpeed = 0, alpha = 254, alphaSpeed = 0;
        int duration = 0, fadeOut = 0, tick = 0;
        bool shard = false;
        bool step();
    };
    double born_ = 0.0;
    ClientRand rnd_;
    int ticks_ = 0;
    std::vector<Pic> pics_;
};

// Sightrasher (EF_SIGHTRASHER, roBrowserLegacy Rag/DriftParticle.js + Ripple.js, CRagEffect Sightrasher), where it was
// cast: every 5 ticks up to the 15th eight fire sprites (이펙트\Sight) in a ring 20 up (less a third of a tick of their
// start), 5 out (1 more each time), flying straight out at 1 a tick until their 35th tick from the effect's start,
// then at half that, turning; smaller (2.5 less a tenth a tick) and fainter each time, fading over their last 20;
// each with its shadow (Shadow) on the ground under it. At the 10th tick a flat yellow ring (ring_yellow.tga, 10 wide)
// spreading out from it at 2.5 a tick, slowing, at 150, fading over the last 10 of its 30 ticks.
class SightRasher {
public:
    SightRasher(double born, std::uint32_t seed) : born_(born), rnd_{seed} {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 100 && drifters_.empty(); }
    double born() const { return born_; }
    // each fire (shadow false) or shadow: its world place, size, alpha (0..1), frame clock start (scene seconds)
    template <class Fn>
    void each(const Vec3& base, bool shadow, Fn&& fn) const {
        for (const Drifter& d : drifters_) {
            if (d.shadow != shadow || d.cnt < 1 || d.alpha <= 0.0f) continue;
            const Vec3 w = toWorld(Vec3{d.lift[0] + d.moved[0], d.lift[1] + d.moved[1], d.lift[2] + d.moved[2]});
            fn(Vec3{base.x + w.x, base.y + w.y, base.z + w.z}, d.size, d.alpha / 255.0f, born_ + d.launched * kTickSec);
        }
    }
    void drawRing(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Drifter {
        bool shadow = false;
        int cnt = 0, duration = 0, changeAt = 0, fadeOut = 0, launched = 0;
        float lift[3] = {}, moved[3] = {}, vel[3] = {}, acc[3] = {}, newVel[3] = {};
        float size = 1, alpha = 0, alphaSpeed = 0;
    };
    double born_ = 0.0;
    ClientRand rnd_;
    long ticks_ = 0;
    std::vector<Drifter> drifters_;
    int ringCnt_ = -1;
    float ringRadius_ = 0, ringSpeed_ = 2.5f, ringAlpha_ = 150, ringFade_ = 0;
};

// Camera-facing textured sheets (roBrowserLegacy Rag/TextureSheet.js, the client's PP_3DTEXTURE drawn by
// DrawEffectPrimitive15 facing the camera), 250 ticks:
// - Kind::WaterSplash (EF_WATERBALL, Water Ball's before-hit on the caster): water_out_a/b/c (a new one every 5
//   ticks), 7 across, 5 up, drifting 25 up over its life, added; it stays where it began.
// - Kind::JupitelHit (EF_YUFITELHIT, Jupitel Thunder's before-hit on the target): every 20 ticks a flash
//   (thunder_pang.bmp) 5 up, growing 2.5 a tick each way for 10 ticks and fading out over them; at the 10th tick a
//   ball of five pictures (thunder_plazma_blast_a/b, thunder_ball_d/e/f, a new one each tick) 15 across, fading out
//   to end with the effect. Added; follows the target.
// The curse's card (EF_CURSEATTACK, roBrowserLegacy Rag/TextureSheet.js curse): one upright sheet of curse.bmp, 8
// across and 8 tall, its middle 30 over the unit, turning about the up axis 4.5 degrees a tick and fading out over the
// effect's 150 ticks. Alpha blended; follows the unit.
class CurseSheet {
public:
    explicit CurseSheet(double born) : born_(born) {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 150; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    double born_ = 0.0;
    long ticks_ = 0;
    float longitude_ = 0, alpha_ = 254, fade_ = 0;
};

class FacingSheets {
public:
    enum class Kind { WaterSplash, JupitelHit, FireIvy };  // FireIvy (EF_FIREIVY): the splash of fire_ivy.bmp
    FacingSheets(Kind kind, double born) : kind_(kind), born_(born) {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 250; }
    // `tex` loads a texture under data/texture/effect/ by name
    template <class Tex>
    void draw(QuadBatch& out, Tex&& tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp) const {
        for (const Sheet& s : sheets_) drawSheet(out, tex(pictures(s)[s.frame]), s, base, camRight, camUp);
    }

private:
    struct Sheet {
        int cnt = 0, duration = 0, stopAt = -1, fadeAt = -1, animSpeed = 4, frame = 0, set = 0;
        float w = 0, h = 0, ws = 0, hs = 0, alpha = 254, alphaSpeed = 0, y = -5, driftY = 0;
        bool disappearing = false;
    };
    const std::vector<std::string>& pictures(const Sheet& s) const;
    void drawSheet(QuadBatch& out, const Texture* tex, const Sheet& s, const Vec3& base, const Vec3& camRight,
                   const Vec3& camUp) const;
    Kind kind_;
    double born_ = 0.0;
    long ticks_ = 0;
    std::vector<Sheet> sheets_;
};

// Fire Pillar's rings (EF_FIREPILLARON, roBrowserLegacy Rag/Cylinder.js ringStack), on its waiting unit: three
// magic_red.tga bands about the cell, 4 / 5 / 6 across at the head and 2.5 / 3.5 / 4.5 at the foot, 28.5 / 17.5 / 9.5
// tall, turning 3 degrees a tick the other way, at 240, for as long as the unit stands.
class RingStack {
public:
    explicit RingStack(double born);
    void advance(double now);
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
        for (const Band& b : bands_) b.draw(out, tex, base);
    }

private:
    double born_ = 0.0;
    long ticks_ = 0;
    std::vector<Band> bands_;
};

// Four rings round a character (roBrowserLegacy Rag/QuadRings.js, CRagEffect QuadRingStack drawn by Render3DCasting),
// 200 ticks, following it: Defender's (EF_DEFENDER, ring_black.tga) and Reflect Shield's (EF_REFLECTSHIELD,
// ring_yellow.tga). Four bands standing straight up, 8 to 7.7 out and 40 to 37 high, white and blended, turning 1 or 2
// degrees a tick and waving (30% of their height), brightening 1 a tick to 80 and fading 5 a tick over the last 20.
class QuadRings {
public:
    explicit QuadRings(double born);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 200; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Ring {
        int process = 0, rotStart = 0, alphaB = 0;
        float maxHeight = 0, distance = 0;
        float height[21] = {};
    };
    double born_ = 0.0;
    long ticks_ = 0;
    Ring rings_[4];
};

// Grand Cross (EF_GRANDCROSS, roBrowserLegacy Rag/GrandCross.js + CastRing.js grandCross, CRagEffect GrandCrossRings),
// on the crusader: four walls a quarter round each (ring_white.tga, pink 255,175,175, added), 19.9 out from four
// points 23 off the middle, standing up to 120 by the sine of their age and narrowing 0.01 a tick, brightening 10 a
// tick for 10 ticks and then dimming 1 a tick (they stay where they began); and a cross of two bars (ring_yellow.tga)
// 48 by 6.4, growing 0.005 a tick each way, its four walls standing up by the sine of its age (to 60 at its 90th
// tick), blended, its face added at half their alpha; it brightens 9 a tick over 9 ticks and dims 1 a tick.
class GrandCross {
public:
    // `dark`: Grand Darkness's (EF_GRANDCROSS2): the walls dark grey (50,50,50) and blended, the cross ring_black.tga
    explicit GrandCross(double born, bool dark = false);
    bool dark() const { return dark_; }
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 200; }
    // `walls`: ring_white.tga at the walls' spot; `cross`: ring_yellow.tga at the crusader
    void draw(QuadBatch& out, const Texture* walls, const Texture* cross, const Vec3& wallsAt, const Vec3& crossAt) const;

private:
    struct Wall {
        bool life = true;
        int process = 0, alphaB = 0, rotStart = 0, side = 0;
        float distance = 19.9f, height = 0, x = 0, z = 0;
    };
    struct Bar {
        bool life = true;
        int process = 0, alpha = 0, turn = 0;
        float lng = 24, wide = 3.2f, up = 0;
    };
    double born_ = 0.0;
    long ticks_ = 0;
    Wall walls_[4];
    Bar bars_[2];
    bool dark_ = false;
};

// Absorb Spirits' blue rings (EF_ABSORBSPIRITS, roBrowserLegacy Rag/Heal.js ringBands(18, 40) + CastRing.js throb),
// 100 ticks on the monk: four ring_blue.tga bands tinted blue (100,100,255, added): two upright, 60 tall, 4.6 and 5
// out, and two short ones (18 tall) leaning out (50 and 48 degrees), 5 and 5.2 out at random turns; their heights
// pulse round them as they rise over 90 ticks; they brighten 5 a tick for 15 ticks and fade 2 a tick from their 40th.
class AbsorbRings {
public:
    // The ring heal EF_HEAL2 (Heal.js ringBands(12, 60), tint 9, ring_white.tga): `shortHeight` 12, `fadeAt` 60, `tint` 9.
    AbsorbRings(double born, std::uint32_t seed, int shortHeight = 18, int fadeAt = 40, int tint = 4);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 100; }
    bool white() const { return tint_ == 9; }  // drawn with ring_white.tga (else ring_blue.tga)
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Ring {
        int process = 0, rotStart = 0, alphaB = 0, riseAngle = 90;
        float maxHeight = 0, distance = 0;
        float height[21] = {};
    };
    double born_ = 0.0;
    long ticks_ = 0;
    int fadeAt_ = 40, tint_ = 4;
    Ring rings_[4];
};

// Heal.js's other columns (roBrowserLegacy Rag/CastRing.js pulse, PrimPulsingColumns), up to four bands from tick
// `start`: kind 0 heights swing round three quarters of the band (the first band's wave 4 degrees a tick, the
// second's 3, the others' 2), rising over 90 ticks and brightening 5 a tick for 15; kind 2 (the portal's) turns
// 4/5/4/5 degrees a tick, brightens 3 a tick and stands whole, shooting up over 22 ticks and gone from its 46th. Each
// fades 2 a tick from its alphaT'th tick. `id`: 325 EF_HEAL4 (its white rings; `second` its alpha_down columns a tick
// on), 314 EF_EXIT2 (ring_purple), 344 EF_ENTRY2 (ring_blue, kind 2), 884 EF_GRADIUS_LASER (white02.bmp).
class PulseBands {
public:
    PulseBands(int id, double born, std::uint32_t seed, bool second = false);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= life_; }
    const char* texture() const { return texture_; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Band {
        int process = 0, rotStart = 0, alphaB = 0, riseAngle = 90, alphaT = 60, kind = 0;
        float maxHeight = 0, distance = 0;
        float height[21] = {};
    };
    double born_ = 0.0;
    long ticks_ = 0, life_ = 100, start_ = 0;
    int tint_ = 9, count_ = 0;
    const char* texture_ = "ring_white.tga";
    Band bands_[4];
};

// The portals' ring clouds (roBrowserLegacy Rag/Portal.js, CRagEffect VioletRingCloud): EF_PORTAL2 (blue: columns of
// magic_violet.tga, ripples of ring_blue.tga, tint 4) and EF_PORTAL3 (`red`: ring_red.tga for both, tint 10). At once
// three columns 50 tall 4 / 3 / 2 out (CastRing pulse kind 1: turning 8 + index degrees a tick, standing whole as they
// rise over 90 ticks, brightening 5 a tick for 15, fading 2 a tick from their 1400th); a tick on a ripple of three low
// bands (CastRing ripple) `lag` 10 (20) ticks apart: blue ones spread 0.5 a tick and past 7 fade 15 a tick, starting
// again from the middle; red ones close in 0.25 a tick from 14 and fade 7 a tick within 7. The arcs are WindArcs::portal.
class PortalCloud {
public:
    // `ready` (EF_READYPORTAL2, CastRing ripple(5, 1, ring_blue), BlueRingWave): only the blue ripple, tint 5, its
    // bands done once faded after 120 ticks, for 200
    PortalCloud(double born, bool red, std::uint32_t seed, bool ready = false);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= (ready_ ? 200 : 9999); }
    bool ready() const { return ready_; }
    bool red() const { return red_; }
    void draw(QuadBatch& out, const Texture* column, const Texture* ripple, const Vec3& base) const;

private:
    struct Band {
        int process = 0, rotStart = 0, alphaB = 0, riseAngle = 90;
        float maxHeight = 0, distance = 0, height = 0;
        bool life = true;
    };
    double born_ = 0.0;
    long ticks_ = 0, clock_ = 0;
    bool red_ = false, ready_ = false;
    Band columns_[3], ripple_[3];
};

// A spinning cross of rings on a caster (roBrowserLegacy Rag/CastRing.js cross(texture, 0), CRagEffect
// TexturedCrossKind): the Sage zones' casts, EF_VOLCANO (ring_red), EF_DELUGE (ring_blue), EF_VIOLENTGALE
// (magic_green), EF_LANDPROTECTOR (ring_white). Four white blended bands 25 tall, a quarter turn apart, 1 to 4 out,
// spinning 5 degrees a tick as they spread 0.3 a tick and lean over from 80 to 40 degrees; they brighten 20 a tick
// for 10 ticks and then fade 2 a tick; their heights ripple 15%.
// `level` 2 (EF_GANBANTEIN, ring_white): 15 tall, leaning from 70, fading 8 a tick. `slow` (EF_GUMGANG2,
// TexturedCrossLevel): spinning 3 degrees a tick, spreading 0.1 and leaning over to 30.
class SpinCross {
public:
    SpinCross(double born, int duration, int level = 0, bool slow = false);
    void advance(double now);
    bool finished(double now) const;
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Ring {
        int process = 0, rotStart = 0, alphaB = 0, riseAngle = 80;
        float distance = 0;
        float height[21] = {};
    };
    double born_ = 0.0;
    int duration_ = 0, level_ = 0;
    bool slow_ = false;
    long ticks_ = 0;
    Ring rings_[4];
};

// A flaring ring on a ground cell (roBrowserLegacy Rag/GroundGlow.js Flare, CRagEffect TexturedFlare): the Sage zones'
// cells, EF_BOTTOM_VO (ring_red), EF_BOTTOM_DE (ring_blue), EF_BOTTOM_VI (magic_green). A full ring of 10 white blended
// panels 15 tall that spreads 0.04 a tick from 2.6 out, leaning over a degree a tick from 80; it brightens 20 a tick
// while within 2.5 and then fades 2 a tick; faded (or leant right over) it starts again 2.14 out, leaning 74; its
// heights ripple 30%. For as long as the unit stands.
class GroundFlare {
public:
    GroundFlare(double born, std::uint32_t seed);
    void advance(double now);
    // tint: the client's tint number (0 white; EF_BOTTOM_SUITON 14, blue 120,120,255)
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, int tint = 0) const;

private:
    double born_ = 0.0;
    long ticks_ = 0;
    int process_ = 0, alpha_ = 0, turn_ = 0, lean_ = 80;
    float radius_ = 2.6f;
    float height_[21] = {};
};

// Wand of Hermode's cells (EF_BOTTOM_HERMODE, roBrowserLegacy Rag/HermodeCube.js, CRagEffect TexturedSpin's PP_HERMODE
// drawn by RenderHermode): a box of white02.bmp 1.6 high, its corners 1.28 to 1.44 out as it breathes (a degree a tick
// from a random phase), about a point 12 up, turning a degree a tick and bobbing by 2 as it turns; its six faces
// added, blue (250, 220, 190, 130, 160, 250 by face) with a random grey (0..30), brightening 2 a tick to 140.
class HermodeBox {
public:
    HermodeBox(double born, std::uint32_t seed);
    void advance(double now);
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    double born_ = 0.0;
    long ticks_ = 0;
    int alpha_ = 0, phase_ = 0, turn_ = 0, grey_ = 0;
};

// Magnetic Earth's cells (EF_BOTTOM_LA, roBrowserLegacy Rag/GroundHalo.js HaloSheet look 1, CRagEffect TexturedHalo):
// "aaa copy.bmp" lying 2 above the ground, its corners 0.8 of 7 out plus up to a tenth more and back as it breathes
// (3 degrees of its beat a tick), white, added, alpha 100. For as long as the unit stands.
// `web` (EF_BOTTOM_SPIDER, Fiber Lock, look 2): spiderweb.tga 12 out, its beat 1 degree a tick.
// `moon` (EF_BOTTOM_RUNNER hanmoon1.tga / EF_BOTTOM_TRANSFER hanmoon2.tga, look 3): 10 out, turned 225, blue
// (55,55,255) at 250.
class GroundHalo {
public:
    GroundHalo(double born, std::uint32_t seed, bool web = false, bool moon = false);
    void advance(double now);
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    double born_ = 0.0;
    long ticks_ = 0;
    int beat_ = 0;
    bool web_ = false, moon_ = false;
};

// Back Stab's sparks (EF_BACKSTAP, roBrowserLegacy Rag/TeiHit.js, CRagEffect TEIHIT2): 20 sets of four
// thunder_center.bmp sparks 8 up on the hit one; each waits 31 to 40 ticks, then flies off (180 degrees, within 30,
// as the client's heading of a hit at the unit itself gives) 0.75 to 1.25 a tick, rising or sinking up to a unit a
// tick, turning 5 degrees a tick in the camera's plane; 0.1 to 0.85 across, pale blue (130,130,250), added; it
// brightens 15 a tick for 9 ticks, then fades 3 a tick until gone. Its sound (rog_back stap.wav) at tick 20.
class TeiSparks {
public:
    TeiSparks(double born, std::uint32_t seed);
    void advance(double now);
    bool finished(double now) const;
    bool soundDue() const { return ticks_ >= 20; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp) const;

private:
    struct Spark {
        int process = 0, way = 0, turn = 0, alpha = 0;
        float size = 0, speed = 0, rise = 0;
        Vec3 at;
        bool life = true;
    };
    double born_ = 0.0;
    long ticks_ = 0;
    ClientRand rnd_;
    std::vector<Spark> sparks_;
};

// Squares sprayed out from a unit (roBrowserLegacy Rag/Spray.js, CRagEffect WhiteSpray / TexturedSprayKind):
// Intimidate's (EF_INTIMIDATE: 20 sets of four white01.bmp squares, 3.5, pale blue 100,150,255, waiting 70 to 99
// ticks, brightening 15 a tick) and Mug's coins (EF_RG_COIN: 30 sets of four coin_a.bmp, 3.5, yellow 250,250,155,
// waiting 18 to 47 ticks, brightening 25 a tick). Each flies out from 12 away along a random direction 1.5 further a
// tick, spinning 5 degrees a tick on its own axis, fading 7 a tick from its 26th; added.
// Disarm's (EF_RG_COIN3): four sets, one per gun picture (골드룩스, 더개리슨, 더블샷건, 더스크; 5 big), each lying flat
// facing the camera and turning 3 degrees a tick there, red (250,100,100), waiting 18 to 47 ticks, brightening 25 a
// tick and flying 1 further a tick; drawn with drawFlat.
class Spray {
public:
    // Arms (EF_RG_COIN2, Full Strip): Disarm's look, eight sets: shield.bmp (5) and sword.bmp (9) in turn
    // ArmsBlue: EF_RG_COIN7's shields and swords, spinning (not flat), blue (5,5,255)
    enum class Kind : std::uint8_t { Intimidate, Coin, Disarm, Arms, ArmsBlue };
    Spray(Kind kind, double born, std::uint32_t seed);
    void advance(double now);
    bool finished(double now) const;
    Kind kind() const { return kind_; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;
    // spinning squares with a texture and size per set, in turn (n of them): ArmsBlue's
    void drawSets(QuadBatch& out, const Texture* const* tex, const float* sizes, int n, const Vec3& base) const;
    // Disarm's / Full Strip's: tex and size per set, in turn (n of them)
    void drawFlat(QuadBatch& out, const Texture* const* tex, const float* sizes, int n, const Vec3& base,
                  const Vec3& camRight, const Vec3& camUp) const;

private:
    struct Square {
        int set = 0, process = 0, alpha = 0, direction = 0, up = 0, turn = 0, brighten = 15;
        float distance = 12, spin = 0;
    };
    Kind kind_;
    double born_ = 0.0;
    long ticks_ = 0;
    std::vector<Square> squares_;
};

// Chemical Protection's rays (EF_CHEMICALPROTECTION, roBrowserLegacy Rag/ShockwaveRing.js, CRagEffect
// ShockwaveRing): eight rays from the unit's feet in the camera's plane, at 30 degrees and every 30 on, each 100
// long: a narrow wedge (3 degrees to a side) of shockwave_c.bmp added in white at half its brightness over a wider
// one (5) in blue (130,130,255). They brighten 18 a tick for 10 ticks, hold, and from the 21st fade 15 a tick.
class ChemRays {
public:
    explicit ChemRays(double born) : born_(born) {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ > 20 && alpha_ <= 0; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp) const;

private:
    double born_ = 0.0;
    long ticks_ = 0;
    int alpha_ = 0;
};

// Beams of light bursting out from a unit (roBrowserLegacy Rag/FanBeam.js, CRagEffect TexturedQuadSpin, drawn by
// RenderFanBeam): sets of four beams of alpha_center.tga from 12 up, a quarter turn apart and 22 degrees further each
// set, each beam's plane tipped at random; a beam is a narrow fan and round it a wider one in the kind's two colours.
// They brighten for 10 ticks, then fade as they lengthen (times 1.15 a tick after a 24 tick wait, or 3 a tick).
// Kinds: Bash3D (EF_BASH3D, Martyr's Reckoning: 5 sets, cyan over red, added), Bash3D3 (EF_BASH3D3: 6 sets, blue
// over yellow), Bash3D4 (EF_BASH3D4: 6 sets, grey over white).
class FanBeams {
public:
    // TrueSight (EF_TRUESIGHT: 12 sets 7 degrees apart, white, slow), Bash3D6 (EF_BASH3D6: 8 sets, blue, added)
    enum class Kind : std::uint8_t { Bash3D, Bash3D3, Bash3D4, Bash3D2, TrueSight, Bash3D6 };
    // `sets`: how many sets of four (-1: the kind's own; Kouenka's EF_BASH3D2-kind beams are 2)
    FanBeams(Kind kind, double born, std::uint32_t seed, int sets = -1);
    void advance(double now);
    bool finished(double now) const;
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Beam { int process = 0, angle = 0, tip = 0, alpha = 0; float length = 2; };
    Kind kind_;
    double born_ = 0.0;
    long ticks_ = 0;
    std::vector<Beam> beams_;
};

// Soul Drain's particles (EF_ENERGYDRAIN, roBrowserLegacy Rag/EnergyDrain.js + SplineParticle.js, CRagEffect
// EnergyDrain2's PP_3DPARTICLESPLINE): three 이펙트\particle1 sprites, blue (100,100,250), 1.7 big, set off 10 above
// the unit toward its target (`to`, client units from the unit) to cover the way in half of their 60 ticks, less a
// fall that slows to none; lifted along an axis turned about their heading by -90, 0 and 90 degrees (one curling
// each way, one straight up), the lift itself slowing. Each trails its last 7 places, dimmer and smaller.
// Indulge's (EF_ENERGYDRAIN3, Rag/SlashFan.js SonicSlashFan, `fan`): three on each of its first 5 ticks, facing a
// point within 3 of the unit and only falling back from it, pale green (160..240,255,160..240), 1 to 1.5 big.
class SplineDrain {
public:
    SplineDrain(double born, const Vec3& to);
    SplineDrain(double born, std::uint32_t seed);  // the fan
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= (fan_ ? 65 : 60); }
    // each place drawn: its world place, size, alpha (0..1), roll (degrees) and colour (0..1)
    template <class Fn>
    void each(const Vec3& base, Fn&& fn) const {
        for (const Particle& p : parts_) {
            if (p.cnt < 1) continue;
            for (int i = 0; i < 7; ++i) {
                const Vec3 w = toWorld(p.trail[i]);
                const float alpha = (254.0f - i * (254.0f / 7.0f)) / 255.0f;
                const float size = p.size - i * (p.size / 7.0f) / 2.0f;
                fn(Vec3{base.x + w.x, base.y + w.y, base.z + w.z}, size, alpha, p.roll, p.color);
            }
        }
    }

private:
    struct Particle {
        int start = 0, cnt = 0;
        float roll = 0, fall = 2, slowing = 0, lift = 0, lifting = -2, liftSlowing = 0, speed = 0, size = 1.7f;
        Vec3 dir{}, axis{}, drift{}, trail[7], color{100.0f / 255.0f, 100.0f / 255.0f, 250.0f / 255.0f};
    };
    void launch(int start, float roll, const Vec3& to, float speed);
    double born_ = 0.0;
    long ticks_ = 0;
    bool fan_ = false;
    std::vector<Particle> parts_;
};

// The wind's arcs (EF_WIND, roBrowserLegacy Rag/StormKick.js Burst 'wind', CRagEffect HealCloudRings, PP_WIND drawn
// by RenderRiseArc): four arcs of cloud11.tga 8 up, 3 to 3.6 out and 3 to 1.5 high, 90 to 30 degrees wide (turned 0
// to 30), turning 5 degrees a tick and opening 3 a tick to 120; blue (100,100,255), added, brightening 10 a tick for 11
// ticks and staying for its 300.
// `portal5` (EF_PORTAL5, Zen's cast, Burst kind 1): four arcs 30 wide a quarter turn apart, 3 to 9 up, 2.5 to 3.5 out
// and 1 high, rising at 80 to 100 degrees, pale yellow (255,255,170); from their 21st tick they fade 2 a tick and
// spread 0.1 a tick; 200 ticks.
// `wide` 2 / 3 (the Storm Kicks' bursts, Burst kinds 2 and 3): four white arcs a quarter turn apart, 48 / 28 up and 14 /
// 6 out (each next 5 lower and 2 / 1 nearer), rising at 80 to 100 degrees, opening to 180; brightening 1 a tick for 11
// ticks, from their 13th tick spreading 0.1 a tick and from their 51st fading 1 a tick; 100 ticks.
class WindArcs {
public:
    // `portal4` (EF_PORTAL4, Burst kind 0): portal5's motion with white arcs 5 to 11 up and 4.5 to 7.5 out
    explicit WindArcs(double born, bool portal5 = false, std::uint32_t seed = 1, int wide = 0, bool portal4 = false);
    // the portals' still arcs (EF_PORTAL2 blue, EF_PORTAL3 `red` = pink; Burst 'portal' / 'portal3'): four 30 wide a
    // quarter turn apart, 9 / 7.5 / 6 / 4.5 out and 1.5 / 3.5 / 5.5 / 7.5 up, for `ticks`
    static WindArcs portal(double born, bool red, long ticks);
    bool lasting() const { return duration_ > 1000; }  // a portal's: gone with its unit
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= duration_; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Arc { int process = 0, open = 0, turn = 0, alpha = 0, rise = 90; float reach = 0, length = 0, height = 8; };
    double born_ = 0.0;
    long ticks_ = 0, duration_ = 300;
    bool portal5_ = false, portal4_ = false, pink_ = false;
    int wide_ = 0;
    Arc arcs_[4];
};

// Gloria Domini's (EF_PRESSURE, roBrowserLegacy Rag/Pressure.js, CRagEffect TexturedRain + TexturedLevelRing): a
// cross (cross_old.bmp, 12 out, white, added) facing the camera, from 115 above the unit, turning 15 degrees and coming
// down 3 a tick for 32 ticks, with a trail of three fainter copies of where it was; it brightens 20 a tick for 10 ticks
// and from the 33rd fades 5 a tick. A ring (explosive_1_128.bmp, white, added) lying 5 above the ground from its 29th
// tick, growing 7% a tick from 15 out, brightening 2 a tick for 10 ticks and then fading 1 a tick.
class Pressure {
public:
    Pressure(double born, std::uint32_t seed);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 300; }
    void drawCross(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp) const;
    void drawRing(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Place { int turn = 0, alpha = 0; float y = 0; };
    double born_ = 0.0;
    long ticks_ = 0;
    int process_ = 0, ringProcess_ = -28, ringAlpha_ = 0;
    float height_ = -115, ringReach_ = 15;
    Place places_[4];
};

// The layered streaks (EF_CHEMICAL2DASH, Chain Crush; roBrowserLegacy Rag/LineStreak.js LineStreakLayered, CRagEffect's
// PP_CHEMICAL3 moved by PrimChemical3, drawn by RenderGroundBar): four rounds of two bundles (kinds `kind` and
// `kind`+1, one each side) of four streaks of line3y.tga (kinds 10/11) or line3.tga (0/1), 6 above the ground,
// running along `angle` (client degrees) on a 200 long track centred on the unit, 15 to 25 off to one side. Kind 10:
// 0.5 to 1 wide, 40 to 70 long, pale yellow (255,255,225..185) blended, speed 1 to 2 gaining 0.05 a tick, brightening
// 20 a tick for 10 ticks and from tick 21 fading 2. Kind 0: 0.3 to 0.7 wide, 20 to 50 long, blue, speed 1.5 to 3.5
// kept, brightening 12 and fading 4. Kind 20 (EF_CHEMICAL4, Piercing Shot): line3y.tga, 0.4 to 0.7 wide, 30 to 60
// long, pale green (225..185,255,225..185), speed 1.5 to 3.5 gaining 0.05 a tick, as kind 10 otherwise.
class LineStreaks {
public:
    LineStreaks(double born, std::uint32_t seed, int kind, int angle, int duration);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= duration_; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;
    // the client's Get_Angle: the heading of (x, z) in client units, whole degrees
    static int heading(float x, float z);

private:
    struct Streak { float offset = 0, position = 0, width = 0, length = 0, speed = 0; int color = 0, process = 0, alpha = 0; };
    double born_ = 0.0;
    long ticks_ = 0, duration_ = 300;
    int angle_ = 0;
    std::vector<Streak> streaks_;
};

// A tube of light from a unit to another (EF_LINELINK2, Soul Change; roBrowserLegacy Rag/LineLink.js, CRagEffect
// TrackTarget, PP_LINELINK drawn by RenderTube): alpha_center.tga, 0.2 round, teal (0,100,150) in an orange sheath
// (255,50,0) twice as wide and twice as bright, both added, from 8 below the one to 8 below the other, reaching it
// over its first 15 ticks; brightening 6 a tick to its 20th tick, fading 3 a tick from its 41st; 200 ticks.
// Cloud (EF_LINELINK, Devotion's, TrackCloud): cloud11.tga, 0.4 round, yellow in a blue sheath, from 45 bright
// brightening and dimming 2 a tick five ticks each way; Wide (EF_LINELINK3, Marionette's, TrackTargetWide):
// alpha_center.tga, 0.7 round, pink (255,89,182) in pink, brightening 1 a tick to its 80th and swelling and shrinking
// slowly. Both stand for as long as the link does.
class LineLink {
public:
    enum class Kind : std::uint8_t { Target, Cloud, Wide };
    explicit LineLink(double born, Kind kind = Kind::Target)
        : born_(born), kind_(kind), alpha_(kind == Kind::Cloud ? 45 : 0), radius_(kind == Kind::Wide ? 0.7f : kind == Kind::Cloud ? 0.4f : 0.2f) {}
    static const char* texture(Kind k) { return k == Kind::Cloud ? "cloud11.tga" : "alpha_center.tga"; }
    Kind kind() const { return kind_; }
    void advance(double now);
    bool finished(double now) const { return kind_ == Kind::Target && now >= born_ && ticks_ >= 200; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& from, const Vec3& to) const;

private:
    double born_ = 0.0;
    Kind kind_ = Kind::Target;
    long ticks_ = 0;
    int process_ = 0, alpha_ = 0;
    float radius_ = 0.2f;
};

// Cart Termination's sparks (EF_CARTTER, roBrowserLegacy Rag/CartSparks.js, CRagEffect TexturedTumble's PP_3DAURA_3
// moved by PrimParticleSpread, drawn by RenderSoulParticle): from the unit's feet at the effect's 30th tick, sixteen
// groups of three sparks of whitelight.tga, each 5 to 6 across facing the camera, added, pink (255,200..120,200..120)
// by group; each flies off its own way (any way round, straight down to straight up) at 1 a tick, from its 26th tick
// slowing by a tenth a tick and fading 6 a tick from 230. None below the feet. 200 ticks.
class CartSparks {
public:
    CartSparks(double born, std::uint32_t seed);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 200; }
    bool soundDue() const { return ticks_ > 30; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp) const;

private:
    struct Spark { int heading = 0, pitch = 0; float alpha = 230; Vec3 at{}; };
    struct Group { float size = 2.5f, speed = 1; int process = 0, shade = 200; Spark sparks[3]; };
    double born_ = 0.0;
    long ticks_ = 0;
    Group groups_[16];
};

// Acid Demonstration's wall (EF_ACIDDEMON, roBrowserLegacy Rag/AcidDemon.js + CastRing.js acid/corrode, CRagEffect
// TexturedFireWall's PP_ACIDDEMON drawn by Render3DCasting): ring_black.tga in magenta (tint 13, blended) where the
// unit stood, three bands of 315 degrees a quarter turn apart (2.4 to 3 out, leaning 70, 57 and 45, 25, 22 and 19 tall)
// and a whole upright one inside (2.2 out, 30 tall); they turn 4..6 (inner 2..3) degrees a tick, grow, rise over 90
// ticks, brighten 5 a tick to 80 for 20 ticks and dim 15 a tick from their 40th. 200 ticks.
class AcidWall {
public:
    AcidWall(double born, std::uint32_t seed);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 200; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Ring { int process = 0, rotStart = 0, alphaB = 0, riseAngle = 90, full = 360; float distance = 0, maxHeight = 0; float height[21] = {}; };
    double born_ = 0.0;
    long ticks_ = 0;
    ClientRand rnd_;
    Ring rings_[4];
};

// The rings of ivy round a unit (EF_SPHEREWIND2, Sheltering Bliss; roBrowserLegacy Rag/FeatherRing.js, CRagEffect
// FeatherRing's PP_SPHEREWIND drawn by RenderSphereWind): five rings tilted 0, 9, 18, 27 and 36 degrees, each of four
// arcs of 180 to 270 degrees at 14 round the unit, tilted a further 45 degrees each, 14 up, 4 to 6 wide, turning 3 to
// 6 degrees a tick; each arc up to 20 panels of fire_ivy.bmp laid once along it, pink (255,89,182), added, at 100.
class FeatherRings {
public:
    // `baby` (EF_BABY, FeatherRing.js burst): the same five rings at 5 out and 10 up, 2 to 4 wide; each arc waits up
    // to 19 ticks, brightens 2 a tick over 25 ticks and from its 70th dims 2 a tick, widening 1% and tilting 1 or 2
    // degrees a tick; 200 ticks
    FeatherRings(double born, std::uint32_t seed, bool baby = false);
    void advance(double now);
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;
    bool baby() const { return baby_; }
    bool finished(double now) const { return baby_ && (now - born_) / kTickSec > 200; }
    // EF_SPHEREWIND: blue_ivy.bmp, CastRings' tint 4 (100,100,255) instead of the pink
    void makeBlue() { blue_ = true; }
    bool blue() const { return blue_; }

private:
    struct Arc {
        float width = 4, radius = 14, lift = -14;
        int turn = 0, tilted = 0, span = 180, speed = 3, process = 0, alpha = 100;
    };
    double born_ = 0.0;
    long ticks_ = 0;
    bool baby_ = false, blue_ = false;
    ClientRand rnd_;
    Arc arcs_[20];
};

// Meteor Assault's slashes (EF_SOULBREAKER2, roBrowserLegacy Rag/SoulBreaker.js spread, CRagEffect PurpleSlash's
// PP_SOULBREAKER2 drawn by RenderFloorSquare): eight sets of four, one every 45 degrees round where the unit stood,
// each set waiting 28 to 33 ticks and its four a tick apart; each a flat square of purpleslash.tga 20 out, 6 to 10
// up, pale blue (200,200,255), blended, going straight out from 0.8 a tick: 2% faster and 10 brighter a tick for 10
// ticks, then 4% faster and 5 dimmer until gone. 300 ticks.
class SoulWaves {
public:
    SoulWaves(double born, std::uint32_t seed);
    // Soul Breaker's four waves (EF_SOULBREAKER, Waves.send): from the unit toward (dx, dz) client units off, each
    // a tick apart after 28 ticks, 15 degrees either way off line
    SoulWaves(double born, std::uint32_t seed, float dx, float dz);
    double born() const { return born_; }
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 300; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Wave { bool there = true; int process = 0, alpha = 0, turn = 0; float speed = 0.8f; Vec3 at{}; };
    double born_ = 0.0;
    long ticks_ = 0;
    Wave waves_[32];
    int count_ = 32;
    // aimed: each wave's heading is drawn as it sets off
    bool aimed_ = false;
    int aim_ = 0;
    ClientRand rnd_;
};

// Arrow Vulcan's streaks (EF_TRIPLEATTACK3, roBrowserLegacy Rag/CloudTrail.js, CRagEffect AlphaCenterStream's
// PP_TRIPLEATTACK drawn by RenderPentaRing): on each of the effect's first 9 ticks four thin pink (255,89,182)
// pentagonal tubes of alpha_center.tga, from near the unit (4 to either side, up to 15 behind, 4 to 10 up), running
// toward the target as far as it and up to 30 more; each waits 30 to 139 ticks, brightens 8 a tick for 5 ticks and
// fades 4 a tick; a thin one blended and one twice as wide added. `to`: the target in client units from the unit.
class StreakTrails {
public:
    // `white` (EF_TRIPLEATTACK2, Sharp Shooting's): on the first 4 ticks, white, 0.05 thick (the added one 0.25
    // thicker), 8 to 12 up, as far as the target and up to 60 more; each waits 45 to 64 ticks, brightens 2 a tick for
    // 5 ticks and fades 1 a tick; 샤프슈팅.wav at tick 30.
    StreakTrails(double born, std::uint32_t seed, const Vec3& to, bool white = false);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 200; }
    bool white() const { return white_; }
    bool soundDue() const { return ticks_ > 30; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Trail { int process = 0, way = 0, alpha = 0; float thickness = 0, up = 0, length = 0; Vec3 from{}, to{}; };
    double born_ = 0.0;
    long ticks_ = 0;
    bool white_ = false;
    std::vector<Trail> trails_;
};

// Estin's spinning square (EF_STIN, roBrowserLegacy Rag/SlashSpin.js, CRagEffect TexturedSlashFan's PP_STIN drawn by
// RenderFloorSquare2): a flat square of 270바람.tga (20 from its middle to its corners), blue (80,80,255), added,
// starting 6 to 10 up where the unit stood; it waits 3 ticks, turns toward the target and slides there turning 30
// degrees a tick, 0.8 a tick growing 2% a tick (4% after its 10th), brightening 25 a tick for 9 ticks and then
// fading 5 a tick until dark. Every 3rd tick its trail of three takes its place, each at four fifths of the one
// before; the trail stays when the square is gone. 200 ticks. `to`: the target in client units from the unit.
// `upright` (EF_STIN5, Kamaitachi's, TexturedSlashCross / RenderRotatedRing): stood on end, green (80,255,80), 1.5 a
// tick, brightening 6 and fading 3, its trail each turned its own random way; `offset` from the unit ([x, z]) and
// `delay` ticks (the five go one a tick, at the unit and 5 to each side).
class SlashSpin {
public:
    SlashSpin(double born, std::uint32_t seed, const Vec3& to, bool upright = false, float offX = 0.0f,
              float offZ = 0.0f, int delay = 0);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 200; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Square { Vec3 center{}; int alpha = 0, spin = 0, way = 0; bool there = true; };
    double born_ = 0.0;
    long ticks_ = 0;
    int process_ = -3;
    float speed_ = 0.8f;
    bool upright_ = false;
    Vec3 to_{};
    Square squares_[4];
};

// Estun's comet (EF_STIN3, roBrowserLegacy Rag/Sma.js, CRagEffect SMA's PP_SMA moved by PrimSMA, launching EF_SMA3,
// Rag/RisingOrbs.js TexturedComet): a point 6 to 10 up where the unit stood that waits 3 ticks and then glides 0.8 a
// tick toward the target (and on past it) for 200 ticks; every tick four balls of light start about it (within 4,
// 6 lower), each a thunder_ball_0002.bmp square 1.2 to 1.92 across facing the camera, blue (150,150,250), added,
// turning 5 degrees a tick and rising 0.1 to 0.29 a tick, brightening 15 a tick for 9 ticks then fading 3 a tick,
// flashing (thunder_ball_0003.bmp) for two ticks; each lasts 50 ticks. `to`: the target in client units.
class Comet {
public:
    Comet(double born, std::uint32_t seed, const Vec3& to);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 250; }
    // tex: thunder_ball_0002, thunder_ball_0003
    void draw(QuadBatch& out, const Texture* const tex[2], const Vec3& base, const Vec3& camRight, const Vec3& camUp) const;

private:
    struct Orb { int index = 0, process = 0, alpha = 0, turn = 0, flash = 0; float size = 0, rise = 0; Vec3 at{}; };
    double born_ = 0.0;
    ClientRand rnd_;
    long ticks_ = 0;
    int process_ = -3, way_ = 0;
    Vec3 to_{}, at_{};
    std::vector<Orb> orbs_;
};

// Esma's homing blades (EF_STIN2, roBrowserLegacy Rag/HomingBlade.js, CRagEffect TexturedSlashLevel's PP_STIN2 moved
// by PrimSTIN3, drawn by RenderFloorSquare2): two flat squares of 270바람.tga (25 out), blue (80,80,255), added,
// 10 up where the unit stood, spinning 30 degrees a tick and gliding 2 a tick. At their first tick they head a quarter
// turn off the way to the target, one to each side; from their 6th they turn 5 degrees a tick (each its own way) until
// within 3 of the way to it; they brighten 15 a tick to 250 by their 20th and after their 140th fade 5 a tick, turning
// a degree a tick. With no target they steer back to where they began and fade from their 51st. Every 3 ticks each
// leaves an echo (up to three, 0.8 of the one before). 200 ticks. Sound due at ticks 5, 20, 35, 50, 65.
// `waves` > 0 (EF_STIN4, Huujin's, TexturedSlashWave / PrimSTIN4: that many, the skill level): green (80,255,80),
// each square 10 to 15 out and each wave gliding 1 to 3 a tick (at random), heading a random 25 to 45 degrees off
// the way to the target, brightening 8 a tick to 120 by their 20th and fading from then, or once within 3 degrees of
// the way to it, or at once with no target; no sounds of their own (풍인.wav at the start, the caller's).
class HomingBlades {
public:
    HomingBlades(double born, std::uint32_t seed = 0, int waves = 0);
    // `target`: where the target stands, in client units from where the blades began; `have`: whether it is there
    void advance(double now, const Vec3& target, bool have);
    bool finished(double now) const { return now >= born_ && ticks_ >= 200; }
    bool soundDue() { return !wave_ && sounds_ < 5 && ticks_ > 5 + 15 * sounds_ ? (++sounds_, true) : false; }
    bool wave() const { return wave_; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Echo { bool life = true; int process = 0, alpha = 0, spin = 0, turn = 0; float size = 25, speed = 2;
                  Vec3 at{0.0f, -10.0f, 0.0f}; };
    struct Blade { int side = 0, mode = 0; Echo echoes[4]; };
    void steer(Blade& b, const Vec3& point);
    double born_ = 0.0;
    ClientRand rnd_;
    long ticks_ = 0;
    int sounds_ = 0;
    bool wave_ = false;
    std::vector<Blade> blades_;
};

// The barrier cage round a unit (roBrowserLegacy Rag/KyrieGuard.js, CRagEffect KyrieGuard's PP_GUARD drawn by
// RenderSphereCage): the front of a sphere 7.8 across and 9.8 up facing the way the unit faces, 5 cells round by 3 up,
// 45 degrees apart, each three panels deep: an inner and a middle one of guardK.tga, added, and an outer lit one of
// guardK2.tga, blended, which drifts out 0.1 a tick once it fades; the middle row's cells a little bigger. It
// brightens 20 a tick to 100 and from its 27th tick fades 6 a tick. `look` (the client's colours): 0 Kyrie's
// EF_GUARD green, 2 EF_GUARD3 (Anti Magic) orange, 3 EF_MAXPAIN, 4 EF_IMMUNE_PROPERTY, 5 EF_GUARD5 blue (no lit outer).
class KyrieCage {
public:
    // `maximize`: Maximize Power's cage (EF_GUARD2): 10 across and 12 up, of a01.bmp (inner and outer), spinning 10
    // degrees a tick from the unit's facing
    KyrieCage(double born, int look, int life, bool maximize = false)
        : born_(born), look_(look), life_(life), maximize_(maximize) {}
    bool maximize() const { return maximize_; }
    // facing: the unit's render angle in degrees ((server direction + 4) * 45)
    void advance(double now, int facing);
    bool finished(double now) const { return now >= born_ && ticks_ >= life_; }
    // tex[0] guardK.tga, tex[1] guardK2.tga
    void draw(QuadBatch& out, const Texture* const tex[2], const Vec3& base) const;

private:
    double born_ = 0.0;
    int look_ = 0, life_ = 200, process_ = 0, alpha_ = 0, facing_ = 0;
    long ticks_ = 0;
    float drift_ = 0.0f;
    bool maximize_ = false;
};

// Square walls round a unit's cell with lights running round them (EF_BOTTOM_BASILICA, EF_BOTTOM_BASILICA2, EF_BOTTOM_BLUE
// and 2; roBrowserLegacy Rag/FloorColumns.js, CRagEffect TexturedFourRing / RenderRectUp2): an inner and an outer set,
// each two low square walls rising over 90 ticks and two lights (lengths of wall) running round half a unit a tick,
// half a lap apart; pale green (Basilica) or blue (the blue cells), added. They sink back after ~2400 ticks (the blue
// cells 90 before they end; Basilica 2's once its unit has moved, after 200).
class FloorColumns {
public:
    // kind 0 BASILICA, 1 BLUE / BLUE2, 2 BASILICA2; life in ticks
    FloorColumns(int kind, double born, int life);
    void advance(double now, bool moved);
    bool finished(double now) const { return now >= born_ && ticks_ >= life_; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;
    bool blue() const { return kind_ == 1; }

private:
    struct Part { int process = 0, alpha = 0, sinks = 0, set = 0; float top = 0, half = 0, height = 0, distance = 0, length = 0; bool light = false; };
    void rise(Part& p, bool moved) const;
    int kind_ = 0, life_ = 0;
    double born_ = 0.0;
    long ticks_ = 0;
    std::vector<Part> parts_;
};

// The Asura Strike casts' moons (EF_BEGINASURA1..7, roBrowserLegacy Rag/SkillIcon.js, CRagEffect TexturedSkillIcon /
// RenderHaloLayers): ten camera-facing layers of the moon, each turned 45 degrees in its own plane, 3 apart round
// a size of 18 (shrinking a tenth a tick for 50 ticks), 30 up, blended. For 20 ticks they brighten 13 a tick to 70
// for the innermost and 20 more a layer out; then all but the outermost fade 5 a tick, and the outermost after 140
// ticks too, growing 1% a tick as it does. Counts frames as ticks (played even when the game does not tick).
class MoonHalo {
public:
    explicit MoonHalo(double born) : born_(born) {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 300; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp) const;

private:
    double born_ = 0.0;
    long ticks_ = 0;
    float size_ = 18.0f;
    float alphas_[10] = {};
};

// Items scattered round the player (EF_TWILIGHT1/2/3, roBrowserLegacy Rag/Twilight.js, CRagEffect ScatterItemIcons):
// 80 sets of four of the item's picture (EF_TWILIGHT3: one of three bottles a set), each a camera-facing square 3 to
// 4 across, added, within 80 of where the player was and 5 to 70 above the ground there; breathing 5% (a degree a
// tick), turning a degree a tick, drifting a tenth a tick along two wandering angles; fading in 5 a tick over 49 and
// out 5 a tick over the last 50 of 300. On ecl_fild01 no brighter than 100. World positions.
class TwilightItems {
public:
    // ground(wx, wz): the ground's world height there
    TwilightItems(int kind, double born, std::uint32_t seed, const Vec3& origin, bool dim,
                  const std::function<float(float, float)>& ground);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 300; }
    // tex: the item pictures (1 or 3)
    void draw(QuadBatch& out, const Texture* const tex[3], const Vec3& camRight, const Vec3& camUp) const;

private:
    struct Item { int process = 0, alpha = 0, turn = 0, breath = 0, pic = 0; float size = 3; int wander[4] = {}; Vec3 at; };
    double born_ = 0.0;
    bool dim_ = false;
    ClientRand rnd_;
    long ticks_ = 0;
    std::vector<Item> items_;
};

// A pale dome over a unit (EF_HALFSPHERE / the dome of EF_ATTACKENERGY, roBrowserLegacy Rag/HalfSphere.js, CRagEffect
// TexturedPulse's PP_HALFSPHERE drawn by RenderHalfSphere): half a ball of white02.bmp 8 round, its middle 8 up, open
// side down, half a turn of its round from behind the unit (its render angle + 180) and 5 out a quarter turn on from
// there; (250,250,255), blended, brightening 5 a tick to 120. Follows the unit.
class Dome {
public:
    explicit Dome(double born, int life) : born_(born), life_(life) {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= life_; }
    // renderAngle: the unit's render angle (client degrees)
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, int renderAngle) const;

private:
    double born_ = 0.0;
    int life_ = 200, process_ = 0, alpha_ = 0;
    long ticks_ = 0;
};

// A bubble (EF_BUBBLE_DROP, roBrowserLegacy Rag/BubbleDrop.js, CRagEffect Bubble_Drop): a camera-facing square of
// 썬더스톰파티클.tga 1 from its middle to its corners, spinning 15 degrees a tick, moving 1 a tick for 50 ticks from
// 50 off the unit's origin (client y -50) toward it, pale blue (130,130,250), added; brightening 20 a tick for 10
// ticks, fading 10 a tick once there; three copies trail it, each where the one before was the tick before and 100
// / 25 / 25 fainter. On ecl_fild01 no brighter than 100. Follows the unit; 200 ticks.
class BubbleDrop {
public:
    BubbleDrop(double born, std::uint32_t seed, bool dim);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 200; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp) const;

private:
    struct B { float y = 0; int alpha = 0, spin = 0; };
    double born_ = 0.0;
    bool dim_ = false;
    int process_ = 0;
    float depth_ = -50.0f;
    long ticks_ = 0;
    B b_[4];
};

// First Aid's sparkle (EF_FIRSTAID, roBrowserLegacy Rag/FirstAid.js, CRagEffect FirstAid's PP_FIRSTAID): pikapika2.bmp
// facing the camera 12 above where the unit was, 10 out breathing 5% (3 degrees a tick from a random phase), turned at
// random, pale blue (150,150,250), added; brightening 4 a tick for 20 ticks, from its 101st fading 1 a tick (on
// ecl_fild01 no brighter than 100). 299 ticks.
class FirstAidSparkle {
public:
    FirstAidSparkle(double born, std::uint32_t seed, bool dim);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 299; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp) const;

private:
    double born_ = 0.0;
    bool dim_ = false;
    int turn_ = 0, alpha_ = 0, age_ = 0;
    float breath_ = 0.0f;
    long ticks_ = 0;
};

// A footprint on the ground (roBrowserLegacy Rag/Footprints.js, CRagEffect TexturedRise's PP_FOOT drawn by
// RenderSizedSquare), following its unit, 340 ticks: a square of foot_l_b / foot_r_b.tga (EF_FOOT / 2: 5 across 0.9 out,
// blended) or foot_l2 / foot_r2.tga (EF_FOOT3 / 4: 6, added twice over), 0.2 up, turned `turn` (the effect's deltaPos
// x: 0 by id), white from 150 fading 1 every other tick.
class Footprint {
public:
    Footprint(double born, bool big, int turn) : born_(born), big_(big), turn_(turn) {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 340; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    double born_ = 0.0;
    bool big_ = false;
    int turn_ = 0, process_ = 0, alpha_ = 150;
    long ticks_ = 0;
};

// GlowAura.js's other kinds (roBrowserLegacy Rag/GlowAura.js Glow KINDS, CRagEffect TexturedAura, PP_EFFECTTEXTURE):
// a camera-facing quad (square, or dart for the marks) some way below the unit's origin, turned in its own plane:
// 2 the frozen hit (EF_HITTEXTURE freeze_a.bmp: 10 across, 10 up, swelling 0.7 a tick from tick 41 while it brightens
// 8 a tick to 62 then fades 8; added in the client's fall-through colours from 0), 3 the marks (EF_TEMP_OK success.bmp /
// EF_TEMP_FAIL failed.bmp: a dart 8 across 30 up from 155, nudged 3.1 / 6, white blended, fading in 10 a tick to 220,
// out 5 from tick 200), 10-13 the map spheres' (70 / 70 / 120 / 300 across, added in colours from 3 or 4, alpha 150 or
// 250, turning half a degree a tick either way), 14 / 15 the map glows (30 across, colours from 1 at 50 or from 5 at
// 250). All but the still ones breathe 5% (2 degrees a tick); random starts where no angle is given.
class AuraGlow {
public:
    AuraGlow(int kind, double born, std::uint32_t seed, int life);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= life_; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp) const;

private:
    int kind_, life_;
    double born_ = 0.0;
    long ticks_ = 0;
    int process_ = 0, alpha_ = 0, angle_ = 0, breath_ = 0;
    float size_ = 0.0f;
};

// A picture facing the camera over a unit (roBrowserLegacy Rag/GlowAura.js, CRagEffect TexturedAura's
// PP_EFFECTTEXTURE drawn by RenderTeiFacingSlots), its kind 4 (EF_NPC_SLOWCAST's clock, blast_mine##clock.bmp): a
// square 6 across the middle, 30 up, its corners from 135 degrees, white, blended; fading in 10 a tick to 220 and,
// from its 200th tick, out 5 a tick; breathing 5% in and out (2 degrees a tick). 300 ticks.
class GlowAura {
public:
    GlowAura(double born, int life) : born_(born), life_(life) {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= life_; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp) const;

private:
    double born_ = 0.0;
    int life_ = 300, process_ = 0, alpha_ = 0, breath_ = 0;
    long ticks_ = 0;
};

// Kouenka's burning petals (EF_KOUENKA, roBrowserLegacy Rag/Kouenka.js, CRagEffect SakuraFireArrow's PP_KOUENKA
// moved by PrimKouenka): for its first 20 ticks a petal a tick, 8 out from where the unit stood at a random way, the
// cherry blossom sprite (이팩트/sakura01, one of its three actions, a frame every 4 ticks, looping) 0.31 to 0.39 its
// size, rising 0.3 to 0.6 a tick and wandering 0.15 a tick each way (Maple.js' drifting angles), from 250 dimming
// 3 a tick (and fading over what is left of the effect's 300 ticks). The caller draws the petals (sprite) and the
// two sets of EF_BASH3D2-kind beams and plays the fire arrow sounds on ticks 12 to 15.
class Kouenka {
public:
    struct Petal { Vec3 at{}; float rise = 0, size = 0, alpha = 250, fade = 0; int action = 0, process = 0; float angles[4] = {}; };
    Kouenka(double born, std::uint32_t seed) : born_(born), rnd_{seed} {}
    void advance(double now);
    bool finished(double now) const;
    const std::vector<Petal>& petals() const { return petals_; }

private:
    void drift(float* angles, int at);
    double born_ = 0.0;
    ClientRand rnd_;
    long ticks_ = 0;
    std::vector<Petal> petals_;
};

// The Storm Kicks' stack of rings (EF_STORMKICK, roBrowserLegacy Rag/StormKick.js Rings, CRagEffect TexturedMark's
// PP_STORMKICK moved by PrimSpinFade, drawn by RenderStackedRings): ten squares of storm2.tga stacked from 50 up to 5
// up, 40 out and each narrower, each turned 45 degrees on from the one under it, all turning 3 to 5 degrees a tick;
// blue (50,50,255), added; brightening 1 a tick for 40 ticks and from the 61st fading 1 a tick. 100 ticks.
// `mark` (StormKick.js MARKS): 0 blue added (EF_STORMKICK); 1 brown (164,136,55) blended (EF_STORMKICK1); 2 pale
// green (155,255,155) blended that never fades (EF_STORMKICK7, 1000 ticks); 3 blue (130,130,255) blended (EF_STORMKICK3);
// 6 white blended (EF_STORMKICK2); 11 white blended at a third over red (255,55,55) added (EF_STORMKICK6).
class StormRings {
public:
    StormRings(double born, std::uint32_t seed, int mark = 0);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= (mark_ == 2 ? 1000 : 100); }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    int mark_ = 0;
    double born_ = 0.0;
    long ticks_ = 0;
    ClientRand rnd_;
    int process_ = 0, alpha_ = 0, turn_ = 0;
};

// The flower cast (EF_FLOWERCAST, the Comforts; roBrowserLegacy Rag/FlowerCast.js + CastRing.js flower/bloom, CRagEffect
// TexturedSlashAir's PP_FLOWERCAST drawn by Render3DCasting): two rings of ring_blue.tga round the unit, each four pale
// blue (tint 4) bands of 315 degrees a quarter turn apart, 4.5 to 6.5 out, leaning 50 to 85 degrees, 27 to 30 tall,
// swaying 2.5 every 90 ticks; rising over 90 ticks, brightening 5 a tick to 180 for 20 ticks and from the 111th
// fading 1 a tick. 400 ticks; its sound (T_안락한마법.wav) at the 6th.
class FlowerCast {
public:
    explicit FlowerCast(double born);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 400; }
    bool soundDue() const { return ticks_ > 5; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Ring { int process = 0, rotStart = 0, alphaB = 0, riseAngle = 90; float distance = 0, standing = 0; float height[21] = {}; };
    double born_ = 0.0;
    long ticks_ = 0;
    Ring rings_[8];
};

// Black Devil's rings (EF_BLACKDEVIL, the Devil status's blinding; roBrowserLegacy Rag/CastRing.js rising /
// outward / spreadOut, CRagEffect TexturedRisingRing's PP_3DCASTING_5 drawn by Render3DCasting2): at its 2nd and 3rd
// ticks a ring of four ring_black.tga bands a quarter turn apart, 2.5 to 10 out (the second a degree round and 0.2
// further), dark grey (tint 12), blended; each band spreads 0.1 a tick out to 13 and starts again at 3 (over after its
// 50th tick), standing to 10 halfway, leaning out as it goes, brightening 2 a tick then dimming 2. 200 ticks.
class BlackDevil {
public:
    explicit BlackDevil(double born) : born_(born) {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 200; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Band { bool live = true; int process = 0, rotStart = 0, alphaB = 0, riseAngle = 0; float distance = 0, maxHeight = 0; };
    double born_ = 0.0;
    long ticks_ = 0;
    std::vector<Band> bands_;
};

// The Soul Link (EF_SOULLINK, the Spirit skills; roBrowserLegacy Rag/SoulLink.js SoulOrbit + Asura.js AsuraLayers
// spell, CRagEffect TexturedOrbit / BeginAsura2): round the caster a blue (125,125,255) whitelight.tga light 2.5
// across, added, 30 to the screen's left and 40 up, coming in over 10 ticks, sweeping to the screen's right and
// dipping, from its 171st tick fading 5 a tick; at its 2nd tick the letters S O U L, at its 22nd L I N K
// (soul_?.tga), white, blended, each ten layers 1 apart 40 up, 5 out, 20 ticks apart, darkening 13 a tick for 20 ticks
// then fading (the outer two from their 101st tick 5 a tick, spreading). T_캐스팅.wav at once, T_영혼.wav at 146.
// While the light is out (its first 180 ticks) it leaves soul lights each tick (EF_SOULLIGHT, Rag/SoulLight.js): two
// sets of three blue (80,80,255) whitelight squares 1 to 2 across, added, where the light is, one rising 0.07 a tick,
// one sinking, one level, each wandering; brightening 20 a tick for 9 ticks, from their 31st fading 3 a tick; 100
// ticks. All on the one linked. 300 ticks.
class SoulLink {
public:
    SoulLink(double born, std::uint32_t seed);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= 300; }
    int ticks() const { return static_cast<int>(ticks_); }
    // letters: soul_s, soul_o, soul_u, soul_l, soul_i, soul_n, soul_k; light: whitelight
    void draw(QuadBatch& out, const Texture* const letters[7], const Texture* light, const Vec3& base,
              const Vec3& camRight, const Vec3& camUp) const;

private:
    struct Letter { int texture = 0, process = 0; float distance = 5, offset = 0; float alphas[11] = {}; };
    struct Light { float along = 0, size = 0, alpha = 0; Vec3 at{}; float sways[4] = {}; int process = 0, kind = 0; };
    void sway(float* sways);
    double born_ = 0.0;
    long ticks_ = 0;
    ClientRand rnd_;
    std::vector<Light> lights_;
    int process_ = 0;
    float alpha_ = 0, angle_ = 0, along_ = -30, up_ = -40;
    std::vector<Letter> letters_;
};

// Asura Strike's cast (EF_BEGINASURA; `later` EF_BEGINASURA11, a Champion's; roBrowserLegacy Rag/Asura.js AsuraLayers
// raise, CRagEffect BeginAsura): at its 2nd tick three pictures (asura3, 2, 1; later asura13, 12, 11), at its 22nd three
// more (asura4, 5, 6; asura14, 15, 16), each ten camera-facing layers 3 apart, 30 up, blended, black (later 10,10,10,
// its outermost layer drawn twice, the first at half its alpha), 6 / 18 / 30 (later 8 / 24 / 40) to the screen's left
// (the second set to its right), 20 ticks apart. Each picture's layers darken 13 a tick for 20 ticks (to 70 for the
// innermost, 20 more each), then all but the outermost fade 5 a tick; from its 141st the outermost fades 5 a tick too,
// spreading 1% a tick. It draws in 0.1 a tick for its first 50 ticks from 18 (later 24). Its rings are CastRings.
class AsuraCast {
public:
    AsuraCast(double born, bool later, long ticks) : born_(born), life_(std::max(ticks, 350L)), later_(later) {}
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ >= life_; }
    bool later() const { return later_; }
    // pictures: asura1..6 (later asura11..16), by number - 1
    void draw(QuadBatch& out, const Texture* const pictures[6], const Vec3& base, const Vec3& camRight,
              const Vec3& camUp) const;

private:
    struct Picture { int texture = 0, process = 0; float distance = 18, offset = 0; float alphas[11] = {}; };
    double born_ = 0.0;
    long ticks_ = 0, life_ = 350;
    bool later_ = false;
    std::vector<Picture> pictures_;
};

// Slashes of light round a unit (EF_KAIZEL, Kaizel; EF_JOBLVUP50_2; EF_STOPEFFECT; roBrowserLegacy Rag/LevelSlash.js,
// CRagEffect JobLvUp50 / RunStop, PP_SLASH1 drawn by RenderSlash1): at its `at` tick two sets of four slashes (a
// quarter turn apart, the second set turned 45 degrees), flat strokes on the ground pointing out, white, added, each
// three thin panels a degree apart (the middle twice as tall and three times as bright), running out 2 a tick and
// standing up to 4 high (0.4 a tick) from `height`, brightening 5 a tick for 7 ticks and from their 10th fading 2 a
// tick; a stop's run 1 a tick to 2 high and brighten for 5 ticks. Where the unit was then. `duration` ticks.
class LevelSlashes {
public:
    LevelSlashes(double born, int at, float height, bool shortSlash, int duration)
        : born_(born), at_(at), duration_(duration), height_(height), short_(shortSlash) {}
    void advance(double now);
    bool started() const { return ticks_ > at_; }
    bool finished(double now) const { return now >= born_ && ticks_ >= duration_; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base) const;

private:
    struct Slash { bool alive = true; int direction = 0, process = 0, alpha = 0; float length = 2, height = 0, inner = 1; };
    double born_ = 0.0;
    long ticks_ = 0;
    int at_ = 0, duration_ = 0;
    float height_ = 2;
    bool short_ = false;
    std::vector<Slash> slashes_;
};

// Bubbles rising off a unit for a while (EF_HATED, Kaahi and others; EF_HATED2, the Warmths; EF_SMA_READY; roBrowserLegacy Rag/RisingBubbles.js
// + RisingOrbs.js Orbs, CRagEffect ParticleTime's PP_PARTICLE_UP drawn by RenderFieldPanel): every 4 ticks from `from`
// to `to` four bubbles start within 5 of the unit's feet (staying where it was then), 6 up, each a pok1.tga square 2
// to 3 across facing the camera, pale blue (150,150,250), added, turning 5 degrees a tick and rising 0.1 to 0.3 a
// tick; brightening 15 a tick for 9 ticks, then fading 3 a tick, each flashing (pok3.tga) for two ticks on its way up.
// `duration` ticks.
class RisingBubbles {
public:
    RisingBubbles(double born, std::uint32_t seed, int from, int to, int duration, bool red = false)
        : born_(born), rnd_{seed}, from_(from), to_(to), duration_(duration), red_(red) {}
    long ticks() const { return ticks_; }
    void advance(double now, const Vec3& unit);
    bool finished(double now) const { return now >= born_ && ticks_ >= duration_; }
    // tex: pok1, pok3
    void draw(QuadBatch& out, const Texture* const tex[2], const Vec3& camRight, const Vec3& camUp) const;

private:
    struct Bubble { bool there = true; int index = 0, process = 0, alpha = 0, turn = 0, flash = 0; float size = 0, rise = 0; Vec3 at{}, base{}; };
    double born_ = 0.0;
    ClientRand rnd_;
    long ticks_ = 0;
    int from_ = 0, to_ = 0, duration_ = 0;
    bool red_ = false;  // EF_HATED2's: red (250,100,100), the picture mirrored
    std::vector<Bubble> bubbles_;
};

// Sand Attack's sparks (EF_SPRINKLESAND, roBrowserLegacy Rag/RisingOrbs.js, CRagEffect ThunderSparks), 300 ticks,
// where the unit stood: 80 sparks of thunder_center.bmp (yellow 250,250,150, additive), each 0.1 to 0.55 across,
// up to 4 out each way, waiting up to 10 ticks, then rising at 0.2 to 0.59 a tick and drifting up to 0.09 a tick
// along a direction picked as it starts, a square facing the camera turning 5 degrees a tick; brightening by 15 a
// tick for 9 ticks, then fading by 3 a tick.
class SandSparks {
public:
    SandSparks(double born, std::uint32_t seed);
    void advance(double now);
    bool finished(double now) const { return now >= born_ && ticks_ > 1 && sparks_.empty(); }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp) const;

private:
    struct Spark {
        int process = 0, turn = 0, heading = 0, alpha = 0;
        float size = 0, x = 0, y = 0, z = 0, rise = 0, drift = 0;
    };
    double born_ = 0.0;
    ClientRand rnd_;
    int ticks_ = 0;
    std::vector<Spark> sparks_;
};

// An item thrown from the unit to its target in an arc (roBrowserLegacy Rag/ThrowItem.js, CRagEffect ThrowItem):
// a small square of the item's picture facing the camera and turning, from 8 above the thrower's feet, along a half
// sine, drifting to the target's height; every other tick it leaves its place behind for a trail of three, dimmer
// and dimmer; once there it fades by 20 a tick. Alpha blended. Client units from the thrower's feet; `to` the
// target's place from there. Kinds: Stone (EF_THROWITEM3, Stone Fling: 돌.bmp, 2 big, 2 a tick, 10 high, white);
// Bottle (EF_THROWITEM, Acid Terror: 빈병.bmp, 3 big, a 25th of the way a tick, 30 high, green 135,255,135); Potion
// (EF_THROWITEM2, Aid Potion: 빈포션병.bmp, as the bottle, tinted by `count` (the skill level): 1 red, 2 orange,
// 3 yellow, 4 white, 5 blue; none past 5).
class ThrownItem {
public:
    // Berserk: EF_THROWITEM5, a potion (thrown at level 4). The spun ninja throws (kind 3: 4 big, 3 a tick, 1 high,
    // turning 45 degrees a tick from 330, pink-white 255,200,255): Shuriken EF_THROWITEM7 수리검.bmp, Kunai
    // EF_THROWITEM8 쿠나이_독.bmp, Huuma EF_THROWITEM9 풍마_열화.bmp, Coin EF_THROWITEM10 effect/coin_a.bmp.
    // VenomKnife: EF_THROWITEM6 베넘나이프.bmp, spun like the ninja throws
    // Shield: EF_SHIELDBOOMERANG (rbl Rag/ShieldBoomerang.js Boomerang): effect/shield_boomerang.bmp, 7 across, turning
    // 15 degrees a tick, from 8 up 2 a tick to the target, then turning 5 a tick back toward the thrower and home,
    // fading 12 a tick; its trail moves up every third tick
    enum class Kind { Stone, Bottle, Potion, Berserk, Shuriken, Kunai, Huuma, Coin, VenomKnife, Shield };
    ThrownItem(Kind kind, double born, const Vec3& to, int count = 0);
    Kind kind() const { return kind_; }
    void advance(double now);
    bool finished(double now) const { return now >= born_ && process_ > 0 && places_[0].alpha <= 0 && places_[1].alpha <= 0 &&
                                             places_[2].alpha <= 0 && places_[3].alpha <= 0; }
    void draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp) const;

private:
    struct Place { Vec3 at{}; int turn = 0, alpha = 0; };
    Kind kind_ = Kind::Stone;
    double born_ = 0.0;
    float size_ = 2, step_ = 2, arc_ = 10, height_ = -8, rise_ = 0;
    int turnSpeed_ = 10, steps_ = 0, process_ = 0;
    int r_ = 255, g_ = 255, b_ = 255;
    float reach_ = 0;           // Shield: how far the target is
    int way_ = 0, phase_ = 0;   // Shield: its heading in degrees; 0 out, 1 turning back, 2 home
    Vec3 dir_{};
    Place places_[4];
};

// The aura a unit at `level` of job `cls` shows (CGameActor::UpdateMaxLevelAura / AM_MAKE_LEVEL99_EFFECT for this
// server's jobs): 0 none, 1 the level 99 aura, 2 the baby's.
int level99AuraKind(unsigned cls, unsigned level);

}  // namespace cfx
}  // namespace uaro
