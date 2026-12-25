#include "game/ClientFx.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include <bgfx/bgfx.h>

#include "game/CharacterActor.hpp"  // WorldSpritePass

namespace uaro::cfx {

Mat34 Mat34::xRotation(float rad) {
    Mat34 r;
    const float s = std::sin(rad), c = std::cos(rad);
    r.m[4] = c, r.m[8] = c, r.m[5] = s, r.m[7] = -s;
    return r;
}

Mat34 Mat34::yRotation(float rad) {
    Mat34 r;
    const float s = std::sin(rad), c = std::cos(rad);
    r.m[0] = c, r.m[8] = c, r.m[2] = -s, r.m[6] = s;
    return r;
}

Mat34 Mat34::zRotation(float rad) {
    Mat34 r;
    const float s = std::sin(rad), c = std::cos(rad);
    r.m[0] = c, r.m[4] = c, r.m[3] = -s, r.m[1] = s;
    return r;
}

Mat34 Mat34::translate(float x, float y, float z) {
    Mat34 r;
    r.m[9] = x, r.m[10] = y, r.m[11] = z;
    return r;
}

Mat34 Mat34::scale(float x, float y, float z) {
    Mat34 r;
    r.m[0] = x, r.m[4] = y, r.m[8] = z;
    return r;
}

Mat34 Mat34::compose(const Mat34& first, const Mat34& second) {
    const float* a = first.m;
    const float* b = second.m;
    Mat34 out;
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 3; ++col) {
            float sum = a[row * 3] * b[col] + a[row * 3 + 1] * b[3 + col] + a[row * 3 + 2] * b[6 + col];
            if (row == 3) sum += b[9 + col];
            out.m[row * 3 + col] = sum;
        }
    return out;
}

namespace {

struct V {
    float x, y, z, u, v;
    std::uint32_t abgr;
};

std::uint64_t blendOf(std::uint8_t d3d) {
    switch (d3d) {
        case 1: return BGFX_STATE_BLEND_ZERO;
        case 2: return BGFX_STATE_BLEND_ONE;
        case 3: return BGFX_STATE_BLEND_SRC_COLOR;
        case 4: return BGFX_STATE_BLEND_INV_SRC_COLOR;
        case 5: return BGFX_STATE_BLEND_SRC_ALPHA;
        case 6: return BGFX_STATE_BLEND_INV_SRC_ALPHA;
        case 7: return BGFX_STATE_BLEND_DST_ALPHA;
        case 8: return BGFX_STATE_BLEND_INV_DST_ALPHA;
        case 9: return BGFX_STATE_BLEND_DST_COLOR;
        case 10: return BGFX_STATE_BLEND_INV_DST_COLOR;
        default: return BGFX_STATE_BLEND_ONE;
    }
}

}  // namespace

void QuadBatch::flush(const WorldSpritePass& pass) {
    const bgfx::ProgramHandle prog = bgfx::isValid(program) ? program : pass.program;
    if (quads_.empty() || !bgfx::isValid(prog) || !pass.layout) {
        quads_.clear();
        return;
    }
    // runs of the same texture and blend, in the order they were made (the client's draw order)
    std::size_t i = 0;
    while (i < quads_.size()) {
        std::size_t j = i + 1;
        while (j < quads_.size() && quads_[j].tex == quads_[i].tex && quads_[j].src == quads_[i].src &&
               quads_[j].dst == quads_[i].dst && quads_[j].clamp == quads_[i].clamp)
            ++j;
        const Quad& first = quads_[i];
        if (!first.tex || !first.tex->valid()) {
            i = j;
            continue;
        }
        const std::uint32_t n = static_cast<std::uint32_t>(j - i);
        if (bgfx::getAvailTransientVertexBuffer(n * 4, *pass.layout) < n * 4 ||
            bgfx::getAvailTransientIndexBuffer(n * 6) < n * 6)
            break;
        bgfx::TransientVertexBuffer tvb;
        bgfx::TransientIndexBuffer tib;
        bgfx::allocTransientVertexBuffer(&tvb, n * 4, *pass.layout);
        bgfx::allocTransientIndexBuffer(&tib, n * 6);
        V* vd = reinterpret_cast<V*>(tvb.data);
        std::uint16_t* id = reinterpret_cast<std::uint16_t*>(tib.data);
        for (std::uint32_t k = 0; k < n; ++k) {
            const Quad& q = quads_[i + k];
            for (int c = 0; c < 4; ++c) vd[k * 4 + c] = {q.p[c].x, q.p[c].y, q.p[c].z, q.u[c], q.v[c], q.abgr};
            if (pass.glow && q.dst == kOne) {
                const Vec3 rgb = glowOf(q.abgr, first.tex->glow());
                pass.glow->addTriangle(q.p[0], q.p[1], q.p[2], rgb);
                pass.glow->addTriangle(q.p[1], q.p[3], q.p[2], rgb);
            }
            const auto b = static_cast<std::uint16_t>(k * 4);
            // v0 v1 v2 / v1 v3 v2 (the client's triangle strip of the four corners)
            id[k * 6 + 0] = b, id[k * 6 + 1] = b + 1, id[k * 6 + 2] = b + 2;
            id[k * 6 + 3] = b + 1, id[k * 6 + 4] = b + 3, id[k * 6 + 5] = b + 2;
        }
        bgfx::setVertexBuffer(0, &tvb);
        bgfx::setIndexBuffer(&tib);
        bgfx::setTexture(0, pass.sampler, first.tex->handle(),
                         first.clamp ? (BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP) : UINT32_MAX);
        if (bgfx::isValid(pass.bias)) {
            const float z[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            bgfx::setUniform(pass.bias, z);
        }
        if (bgfx::isValid(pass.fade)) {
            const float f[4] = {1.0f, 0.0f, 0.0f, 0.0f};
            bgfx::setUniform(pass.fade, f);
        }
        bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LEQUAL |
                       BGFX_STATE_BLEND_FUNC(blendOf(first.src), blendOf(first.dst)));
        bgfx::submit(pass.view, prog);
        i = j;
    }
    quads_.clear();
}

// ---- Level 99 aura ---------------------------------------------------------------------------------------------

namespace {
constexpr int kStrips = 21;
constexpr float kOrbSpeed = 0.15000000596046448f;
}  // namespace

Level99Aura::Level99Aura(bool baby, double born, std::uint32_t seed) : baby_(baby), born_(born) {
    rand_.seed = seed;
    // Level99Effect::Open: two sparkles 22 degrees and half a pulse apart
    for (int i = 0; i < 2; ++i) {
        sparkles_[i].angle = static_cast<float>(i * 22);
        sparkles_[i].phase = static_cast<float>(i * 180);
        sparkles_[i].scale = 9.0f;
    }
    // three rings of 22 segments: tilted 55, 50, 45 degrees, each a quarter turn on, narrower and wider
    for (int row = 0, start = 0, tilt = 55; tilt > 40; ++row, start += 90, tilt -= 5) {
        Ring& r = rings_[row];
        r.row = row;
        r.angle = start;
        const float speed = 15.0f - static_cast<float>(row * 2);
        const float scale = static_cast<float>(row) * 0.20000000298023224f + 3.9000000953674316f;
        for (int seg = 0; seg <= kStrips; ++seg) {
            // placeRingSegment: its radius swells along the ring (a sine over 9 degrees a segment)
            const float radius = sinDeg(static_cast<float>(seg * 9)) * speed;
            const int angle = (static_cast<int>(315.0f / 20.0f) * seg + start) % 360;
            const float spread = radius * cosDeg(static_cast<float>(tilt));
            const Vec3 inner{scale * cosDeg(static_cast<float>(angle)), 0.0f, scale * sinDeg(static_cast<float>(angle))};
            r.inner[seg] = inner;
            r.outer[seg] = {inner.x + spread * cosDeg(static_cast<float>(angle)),
                            0.0f - radius * sinDeg(static_cast<float>(tilt)),
                            spread * sinDeg(static_cast<float>(angle)) + inner.z};
        }
    }
    // Level99Orb*Effect::Open: 16 orbs, each from a random depth under the feet (unseen until they rise past them)
    for (Orb& o : orbs_) {
        o.offset = {0.0f, static_cast<float>(rand_.range(100)), 0.0f};
        o.alpha = 0;
        wander(o);
    }
    tick();
}

void Level99Aura::wander(Orb& o) {
    for (int& h : o.heading) h = rand_.range(360);
}

void Level99Aura::tick() {
    ++ticks_;
    // the sparkles lie flat, turned by their angle, and pulse 10% of their size, 3 degrees a tick
    for (Sparkle& s : sparkles_) {
        s.phase += 3.0f;
        if (s.phase >= 360.0f) s.phase -= 360.0f;
        Mat34 rotation = Mat34::zRotation(radians(s.angle));
        rotation.appendX(1.570796012878418f);
        const float size = (sinDeg(s.phase) + 1.0f) * (s.scale * 0.10000000149011612f) + s.scale;
        s.transform = Mat34::compose(Mat34::scale(size, size, 1.0f), rotation);
    }
    // a ring turns 3 degrees a tick, and its row's number more
    for (Ring& r : rings_) r.angle = r.row + r.angle + 3;
    for (Orb& o : orbs_) {
        if (o.offset.y < 0.0f) {
            if (o.offset.y < -30.0f) {
                // high enough: it starts again, unseen
                o.offset = {0.0f, static_cast<float>(rand_.range(100)), 0.0f};
                wander(o);
                o.alpha = 0;
            } else {
                // each heading turns toward its target, 3 degrees up or 2 down a tick, and picks another there
                for (int i = 0; i < 2; ++i) {
                    const int current = o.heading[i];
                    const int delta = o.heading[i + 2] - current;
                    o.heading[i] = current + (delta > 0 ? 3 : -2);
                    if (std::abs(delta) < 3) o.heading[i + 2] = delta > 0 ? rand_.range(current) : 359 - rand_.range(current);
                }
                o.offset.x += kOrbSpeed * sinDeg(static_cast<float>(o.heading[0]));
                o.offset.z += kOrbSpeed * sinDeg(static_cast<float>(o.heading[1]));
                if (o.offset.y < -20.0f) o.alpha = std::max(o.alpha - 4, 0);
                else o.alpha = 255;
            }
        }
        o.offset.y -= kOrbSpeed;
    }
}

void Level99Aura::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    // far behind (unseen a while): catch up at most a few seconds, then carry on from now
    if (due - ticks_ > 400) ticks_ = due - 400;
    while (ticks_ < due) tick();
}

void Level99Aura::draw(QuadBatch& out, const Textures& t, const Vec3& base, const Vec3& camRight,
                       const Vec3& camUp, bool ground) const {
    static const float kCx[4] = {-1, 1, -1, 1}, kCy[4] = {1, 1, -1, -1};
    static const float kU[4] = {0, 1, 0, 1}, kV[4] = {0, 0, 1, 1};
    const auto at = [&](const Vec3& c) {
        const Vec3 w = toWorld(c);
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    // the sparkles: whole texture, white, alpha 200
    if (ground && t.sparkle)
        for (const Sparkle& s : sparkles_) {
            Quad q;
            q.tex = t.sparkle;
            q.abgr = packColor(255, 255, 255, 200);
            for (int c = 0; c < 4; ++c) {
                q.p[c] = at(s.transform.apply({kCx[c], kCy[c], 1.0f}));
                q.u[c] = kU[c], q.v[c] = kV[c];
            }
            out.add(q);
        }
    // the rings: a strip a segment (the first only starts it), ring_blue tinted (100, 100, 255), alpha 120
    if (ground && t.ring)
        for (const Ring& r : rings_) {
            const Mat34 rot = Mat34::yRotation(radians(static_cast<float>(r.angle)));
            for (int seg = 1; seg <= kStrips; ++seg) {
                Quad q;
                q.tex = t.ring;
                q.abgr = packColor(100, 100, 255, 120);
                const Vec3 corner[4] = {r.outer[seg - 1], r.outer[seg], r.inner[seg - 1], r.inner[seg]};
                const float left = static_cast<float>(seg - 1) / kStrips, right = static_cast<float>(seg) / kStrips;
                const float us[4] = {left, right, left, right}, vs[4] = {0, 0, 1, 1};
                for (int c = 0; c < 4; ++c) {
                    q.p[c] = at(rot.apply(corner[c]));
                    q.u[c] = us[c], q.v[c] = vs[c];
                }
                out.add(q);
            }
        }
    // the orbs: facing the camera (the circles upside down), each drawn twice for its glow
    if (!ground && t.orb) {
        const float scale = baby_ ? 0.550000011920929f : 1.7999999523162842f;
        for (const Orb& o : orbs_) {
            if (o.alpha <= 0) continue;
            Quad q;
            q.tex = t.orb;
            q.abgr = baby_ ? packColor(255, 255, 255, o.alpha) : packColor(80, 80, 255, o.alpha);
            const Vec3 centre = at(o.offset);
            const float flip = baby_ ? -1.0f : 1.0f;
            for (int c = 0; c < 4; ++c) {
                const float rx = kCx[c] * scale * kWorldPerUnit;
                const float uy = -kCy[c] * flip * scale * kWorldPerUnit;  // client y down
                q.p[c] = {centre.x + camRight.x * rx + camUp.x * uy, centre.y + camRight.y * rx + camUp.y * uy,
                          centre.z + camRight.z * rx + camUp.z * uy};
                q.u[c] = kU[c], q.v[c] = kV[c];
            }
            out.add(q);
            out.add(q);
        }
    }
}

// ---- Bard / Dancer song marks ----------------------------------------------------------------------------------

bool SongMark::specFor(std::uint8_t unitId, ClientRand& rnd, Spec& s) {
    s = Spec{};
    const auto bottom = [&](float distance, std::string tex, int r, int g, int b, bool additive = true) {
        s.mode = kBottom, s.distance = distance, s.texture = std::move(tex), s.r = r, s.g = g, s.b = b;
        s.additive = additive;
    };
    const auto plane = [&](int kind, std::string tex, int r, int g, int b, bool additive) {
        s.mode = kColorPlane, s.kind = kind, s.texture = std::move(tex), s.r = r, s.g = g, s.b = b;
        s.additive = additive;
    };
    const auto glow = [&](int r, int g, int b) { s.mode = kGlow, s.texture = "twirl.bmp", s.r = r, s.g = g, s.b = b; };
    switch (unitId) {
        case 0x9e: bottom(5.0f, "zz.bmp", 130, 130, 250); return true;         // Lullaby (278)
        case 0x9f: bottom(3.0f, "pocket.bmp", 200, 200, 100); return true;     // Mr. Kim A Rich Man (279)
        case 0xa0: glow(255, 255, 170); return true;                           // Eternal Chaos (280)
        case 0xa1: bottom(3.0f, rnd.range(2) ? "melody_b.bmp" : "melody_a.bmp", 130, 130, 250); return true;  // Drum
        case 0xa2: bottom(3.0f, "twirl.bmp", 255, 255, 255); s.spin = true; return true;  // Ring of Nibelungen (282)
        case 0xa3:                                                             // Loki's Veil (283): Bottom_Out
            s.mode = kBottomOut, s.count = 2, s.texture = "safeline.bmp", s.r = 130, s.g = 130, s.b = 250;
            return true;
        case 0xa4: {  // Into the Abyss (284): a red, blue or yellow gemstone (레드/블루/옐로우젬스톤)
            static const char* const kGems[3] = {"\xb7\xb9\xb5\xe5\xc1\xaa\xbd\xba\xc5\xe6.bmp",
                                                 "\xba\xed\xb7\xe7\xc1\xaa\xbd\xba\xc5\xe6.bmp",
                                                 "\xbf\xbb\xb7\xce\xbf\xec\xc1\xaa\xbd\xba\xc5\xe6.bmp"};
            bottom(3.0f, kGems[rnd.range(3)], 255, 255, 255, false);
            return true;
        }
        case 0xa5: glow(100, 100, 255); return true;                           // Invulnerable Siegfried (285)
        case 0xa6: plane(0, "ring_blue.tga", 255, 255, 255, true); return true;  // Dissonance (277)
        case 0xa7: bottom(3.0f, "melody_b.bmp", 130, 130, 250); return true;   // Whistle (286)
        case 0xa8: plane(1, "ring_red.tga", 255, 155, 155, false); return true;  // Assassin Cross of Sunset (287)
        case 0xa9: bottom(3.0f, "spell_0" + std::to_string(rnd.range(8) + 1) + ".bmp", 130, 130, 250); return true;
        case 0xaa: bottom(8.0f, "idun_apple.bmp", 255, 255, 255, false); return true;  // Apple of Idun (289)
        case 0xab: plane(0, "ring_red.tga", 255, 255, 255, true); return true;   // Ugly Dance (290)
        case 0xac: bottom(3.0f, "melody_a.bmp", 130, 130, 250); return true;   // Humming (291)
        case 0xad: plane(2, "magic_green.tga", 155, 255, 155, false); return true;  // Please Don't Forget Me (292)
        case 0xae: bottom(15.0f, "kiss.bmp", 130, 130, 250); return true;      // Fortune's Kiss (293)
        case 0xaf: plane(4, "safeline.bmp", 255, 150, 150, true); return true;   // Service for You (294)
        default: return false;
    }
}

namespace {
constexpr double kSongTickSec = 1.0 / 60.0;  // PRIM_TICK_MS
}  // namespace

SongMark::SongMark(const Spec& spec, double born, std::uint32_t seed) : spec_(spec), born_(born) {
    rand_.seed = seed;
    switch (spec_.mode) {
        case kBottom:
            distance_ = spec_.distance, rotStart_ = rand_.range(360), phase_ = 0, angle_ = 45, alpha_ = 200;
            break;
        case kBottomOut:
            for (int i = 0; i < spec_.count; ++i) {
                Slot sl;
                sl.process = rand_.range(11);
                sl.distance = static_cast<float>(rand_.range(6)) + 5.0f;
                sl.angle = 45;
                slots_.push_back(sl);
            }
            break;
        case kColorPlane:
            angleSpeed_ = spec_.kind == 1 ? 4 : 2;
            if (spec_.kind == 0) {
                for (int i = 0; i < 4; ++i) {
                    Slot sl;
                    sl.angle = rand_.range(360);
                    sl.x0 = static_cast<float>(rand_.range(40) - 20);
                    sl.y0 = static_cast<float>(rand_.range(40) - 20);
                    sl.alpha = 15;
                    slots_.push_back(sl);
                }
            } else if (spec_.kind == 1 || spec_.kind == 2) {
                for (int i = 0; i < 4; ++i) {
                    Slot sl;
                    sl.angle = rand_.range(360);
                    if (i < 2) sl.x0 = static_cast<float>(rand_.range(7) - 3), sl.y0 = -3, sl.x1 = -sl.x0, sl.y1 = 3;
                    else sl.x0 = -3, sl.y0 = static_cast<float>(rand_.range(7) - 3), sl.x1 = 3, sl.y1 = -sl.y0;
                    sl.alpha = 50;
                    slots_.push_back(sl);
                }
            } else {
                Slot a, b;
                a.angle = rand_.range(360), a.x0 = 6, a.x1 = -6, a.alpha = 100;
                b.angle = rand_.range(360), b.y0 = -6, b.y1 = 6, b.alpha = 100;
                slots_.push_back(a);
                slots_.push_back(b);
            }
            break;
        case kGlow:
            rotStart_ = rand_.range(360), alphaT_ = rand_.range(360);
            maxHeight_ = static_cast<float>(rand_.range(10)) + 25.0f;
            distance_ = 3.0f, alpha_ = 50 - rand_.range(10);
            break;
    }
}

void SongMark::tick() {
    ++ticks_;
    switch (spec_.mode) {
        case kBottom:
            phase_ = (phase_ + 5) % 360, rotStart_ = (rotStart_ + 1) % 360;
            if (spec_.spin) angle_ = (angle_ + 10) % 360;
            break;
        case kBottomOut:
            for (Slot& sl : slots_) {
                if (++sl.process <= 10) {
                    sl.alpha += 25;
                } else {
                    sl.alpha -= 5;
                    if (sl.alpha <= 0) sl.alpha = 0, sl.process = 0, sl.up = 0;
                    else sl.up += 0.2f;
                }
                sl.phase = (sl.phase + 5) % 360;
            }
            break;
        case kColorPlane:
            for (Slot& sl : slots_) {
                sl.angle = (sl.angle + angleSpeed_) % 360;
                sl.maxHeight = 20.0f + 10.0f * sinDeg(static_cast<float>(sl.angle));
            }
            break;
        case kGlow:
            ++process_, alphaT_ = (alphaT_ + 1) % 360, rotStart_ = (rotStart_ + 3) % 360;
            distance_ = sinDeg(static_cast<float>(alphaT_)) + 3.0f;
            break;
    }
}

void SongMark::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kSongTickSec));
    if (due - ticks_ > 120) ticks_ = due - 120;  // the cap SongEffectSim keeps
    while (ticks_ < due) tick();
}

namespace {
// a corner of a song mark: (x, y) on the ground in client units (y north), `up` above it
inline Vec3 songAt(const Vec3& base, float x, float y, float up) {
    const Vec3 w = toWorld({x, -up, y});
    return {base.x + w.x, base.y + w.y, base.z + w.z};
}
// writeQuad's corners A B C D (triangles A B C, A C D) as the batch's v0 v1 v2 v3 (v0 v1 v2, v1 v3 v2)
void songQuad(QuadBatch& out, const Texture* tex, const SongMark::Spec& s, int alpha, const Vec3 (&p)[4],
              const float (&u)[4], const float (&v)[4]) {
    Quad q;
    q.tex = tex;
    q.abgr = packColor(s.r, s.g, s.b, alpha);
    q.src = kSrcAlpha, q.dst = s.additive ? kOne : kInvSrcAlpha;
    static const int kOrder[4] = {0, 1, 3, 2};
    for (int c = 0; c < 4; ++c) q.p[c] = p[kOrder[c]], q.u[c] = u[kOrder[c]], q.v[c] = v[kOrder[c]];
    out.add(q);
}
}  // namespace

void SongMark::fieldQuad(QuadBatch& out, const Texture* tex, const Vec3& base, float distance, int phase, int angle,
                         float up, int alpha) const {
    const float rx = distance * (1.0f + 0.05f * sinDeg(static_cast<float>(phase)));
    Vec3 p[4];
    for (int i = 0; i < 4; ++i) {
        const float a = static_cast<float>((angle + 90 * i) % 360);
        p[i] = songAt(base, rx * cosDeg(a), rx * sinDeg(a), up);
    }
    songQuad(out, tex, spec_, alpha, p, {0, 1, 1, 0}, {0, 0, 1, 1});
}

void SongMark::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    switch (spec_.mode) {
        case kBottom:
            fieldQuad(out, tex, base, distance_, phase_, angle_, 6.0f - 3.0f * sinDeg(static_cast<float>(rotStart_)),
                      alpha_);
            break;
        case kBottomOut:
            for (const Slot& sl : slots_) fieldQuad(out, tex, base, sl.distance, sl.phase, sl.angle, sl.up, sl.alpha);
            break;
        case kColorPlane:
            for (const Slot& sl : slots_) {
                const Vec3 p[4] = {songAt(base, sl.x1, sl.y1, 0), songAt(base, sl.x0, sl.y0, 0),
                                   songAt(base, sl.x0, sl.y0, sl.maxHeight), songAt(base, sl.x1, sl.y1, sl.maxHeight)};
                songQuad(out, tex, spec_, sl.alpha, p, {0, 1, 1, 0}, {1, 1, 0, 0});
            }
            break;
        case kGlow: {
            const float mod = sinDeg(static_cast<float>(process_ % 360));
            float px = 0, py = 0, ph = 0;
            for (int order = 0; order <= 20; ++order) {
                const float a = static_cast<float>(((order == 20 ? 0 : order * 18) + rotStart_) % 360);
                const float cx = cosDeg(a) * distance_, cy = sinDeg(a) * distance_;
                const float baseH = sinDeg(static_cast<float>(order * 9)) * maxHeight_;
                const float ch = baseH + baseH * 0.3f * mod;
                if (order > 0) {
                    const Vec3 p[4] = {songAt(base, px, py, 0), songAt(base, cx, cy, 0), songAt(base, cx, cy, ch),
                                       songAt(base, px, py, ph)};
                    songQuad(out, tex, spec_, alpha_, p, {0, 1, 1, 0}, {1, 1, 0, 0});
                }
                px = cx, py = cy, ph = ch;
            }
            break;
        }
    }
}

// ---- Cold Bolt / Fire Bolt -------------------------------------------------------------------------------------

namespace {
constexpr int kBoltFirst = 12, kBoltEvery = 10, kBoltLife = 70, kBoltLandAge = 45, kBoltFadeStart = 50;
constexpr float kBoltSpeed = 2.75f, kBoltHeight = 60.0f, kBoltAlpha = 254.0f;
// a ground point (x, y in client units, `up` above) -> the world
inline Vec3 groundAt(const Vec3& base, float x, float y, float up) {
    const Vec3 w = toWorld({x, -up, y});
    return {base.x + w.x, base.y + w.y, base.z + w.z};
}
}  // namespace

BoltRain::BoltRain(bool fire, int count, double born, std::uint32_t seed) : fire_(fire), born_(born) {
    ClientRand rnd{seed};
    const int n = std::clamp(count, 1, 50);
    for (int i = 0; i < n; ++i) {
        Bolt b;
        b.start = {25.0f + static_cast<float>(rnd.range(10)), 15.0f + static_cast<float>(rnd.range(10)), kBoltHeight};
        const float aimX = static_cast<float>(rnd.range(4)) - 2.0f, aimY = static_cast<float>(rnd.range(4)) - 2.0f;
        const float heading = std::atan2(aimY - b.start.y, aimX - b.start.x);
        const float elevation = std::atan2(kBoltHeight, std::hypot(b.start.x, b.start.y));
        const float flat = std::cos(elevation) * kBoltSpeed;
        b.step = {std::cos(heading) * flat, std::sin(heading) * flat, -std::sin(elevation) * kBoltSpeed};
        b.spawn = kBoltFirst + kBoltEvery * i;
        b.flight = static_cast<int>(std::ceil(kBoltHeight / -b.step.z));
        const float len = std::sqrt(b.step.x * b.step.x + b.step.y * b.step.y + b.step.z * b.step.z);
        const float dx = b.step.x / len, dy = b.step.y / len, dz = b.step.z / len;
        float fl = std::hypot(dx, dy);
        if (fl == 0.0f) fl = 1.0f;
        const float sx = -dy / fl, sy = dx / fl;
        b.axes[0] = {dx, dy, dz};
        b.axes[1] = {sx, sy, 0.0f};
        b.axes[2] = {sy * dz, -sx * dz, sx * dy - sy * dx};
        bolts_.push_back(b);
    }
    if (!fire_) return;
    // Fire Bolt's sparks (BoltRainSim.js planSparks / SPARK): every 4 ticks while the effect lasts (160)
    ClientRand srnd{seed ^ 0x9e3779b9u};
    constexpr float kDeg = 0.017453292f;
    for (int tick = 4; tick < 160; tick += 4) {
        const Bolt* bolt = nullptr;
        for (const Bolt& b : bolts_)
            if (b.spawn <= tick) bolt = &b;
        if (!bolt) continue;
        const int age = std::min(tick - bolt->spawn, bolt->flight);
        Spark sp;
        sp.tick = tick;
        sp.start = {bolt->start.x + bolt->step.x * age, bolt->start.y + bolt->step.y * age,
                    bolt->start.z + bolt->step.z * age};
        sp.life = 6 + srnd.range(24);
        const float heading = std::atan2(bolt->step.y, bolt->step.x) + static_cast<float>(srnd.range(40) - 20) * kDeg;
        const float elevation = std::atan2(-bolt->step.z, std::hypot(bolt->step.x, bolt->step.y)) +
                                static_cast<float>(srnd.range(20) - 10) * kDeg;
        sp.speed = static_cast<float>(60 + srnd.range(90)) / 100.0f;
        sp.scale = static_cast<float>(20 + srnd.range(30)) / 100.0f;
        const float life = static_cast<float>(sp.life);
        sp.slow = sp.speed / life / 1.5f;
        sp.distance = sp.speed * life - sp.slow * life * (life + 1.0f) / 2.0f;
        const float flat = std::cos(elevation) * sp.distance;
        sp.end = {sp.start.x - std::cos(heading) * flat, sp.start.y - std::sin(heading) * flat,
                  sp.start.z + std::sin(elevation) * sp.distance};
        sparks_.push_back(sp);
    }
}

double BoltRain::landTime(int i) const {
    const Bolt& b = bolts_[static_cast<std::size_t>(i)];
    return born_ + (b.spawn + b.flight) * kTickSec;
}

void BoltRain::draw(QuadBatch& out, const Texture* const* frames, int frameCount, const Texture* ring,
                    const Vec3& base, double now) const {
    const int tick = static_cast<int>(std::floor((now - born_) / kTickSec));
    const float L = fire_ ? 14.0f : 11.5f, W = fire_ ? 3.5f : 3.8f;
    for (const Bolt& b : bolts_) {
        const int age = tick - b.spawn;
        if (age < 0) continue;
        // the bolt: flying, then stuck where it landed with 25 ticks left (5 full, then fading)
        const int moving = std::min(age, b.flight);
        const int own = age <= b.flight ? age : kBoltLandAge + (age - b.flight);
        if (own < kBoltLife && frameCount > 0) {
            const float alpha = own <= kBoltFadeStart ? kBoltAlpha
                                                      : kBoltAlpha * static_cast<float>(kBoltLife - own) /
                                                            static_cast<float>(kBoltLife - kBoltFadeStart);
            const Vec3 p{b.start.x + b.step.x * moving, b.start.y + b.step.y * moving, b.start.z + b.step.z * moving};
            const Texture* tex = frames[age % frameCount];
            if (tex)
                for (int k = 1; k <= 2; ++k) {
                    const Vec3& ax = b.axes[k];
                    const Vec3 t{p.x - b.axes[0].x * L, p.y - b.axes[0].y * L, p.z - b.axes[0].z * L};
                    const Vec3 h{p.x + b.axes[0].x * L, p.y + b.axes[0].y * L, p.z + b.axes[0].z * L};
                    const Vec3 w{ax.x * W, ax.y * W, ax.z * W};
                    Quad q;
                    q.tex = tex;
                    q.abgr = packColor(255, 255, 255, static_cast<int>(alpha));
                    q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
                    q.p[0] = groundAt(base, t.x - w.x, t.y - w.y, t.z - w.z), q.u[0] = 0, q.v[0] = 1;
                    q.p[1] = groundAt(base, h.x - w.x, h.y - w.y, h.z - w.z), q.u[1] = 1, q.v[1] = 1;
                    q.p[2] = groundAt(base, t.x + w.x, t.y + w.y, t.z + w.z), q.u[2] = 0, q.v[2] = 0;
                    q.p[3] = groundAt(base, h.x + w.x, h.y + w.y, h.z + w.z), q.u[3] = 1, q.v[3] = 0;
                    out.add(q);
                }
        }
        // its ring at the feet (primitive 12): 30 ticks, radius speed 1.2 slowing by 2.4/70 a tick, band 10, alpha
        // up 25.4 a tick to 254, from tick 20 a straight fade to 0
        const int rf = tick - (b.spawn + b.flight);
        if (rf < 0 || rf >= 30 || !ring) continue;
        float radius = 0, rspeed = 1.2f, alpha = 0, aspeed = 254.0f / 10.0f;
        for (int f = 0; f < rf; ++f) {
            if (f == 20) aspeed = -alpha / static_cast<float>(30 - 20);
            alpha = std::clamp(alpha + aspeed, 0.0f, 254.0f);
            rspeed += (1.2f / 70.0f) * -2.0f;
            radius += rspeed;
        }
        const float inner = radius - std::min(10.0f, radius);
        float u = 0;
        for (int i = 0; i < 10; ++i) {
            const float a0 = static_cast<float>(i) * 6.2831853f / 10.0f, a1 = a0 + 6.2831853f / 10.0f;
            const float u1 = u + 0.25f;
            Quad q;
            q.tex = ring;
            q.abgr = packColor(255, 255, 255, static_cast<int>(alpha));
            q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
            q.p[0] = groundAt(base, std::cos(a0) * radius, std::sin(a0) * radius, 0), q.u[0] = u, q.v[0] = 0;
            q.p[1] = groundAt(base, std::cos(a1) * radius, std::sin(a1) * radius, 0), q.u[1] = u1, q.v[1] = 0;
            q.p[2] = groundAt(base, std::cos(a0) * inner, std::sin(a0) * inner, 0), q.u[2] = u, q.v[2] = 1;
            q.p[3] = groundAt(base, std::cos(a1) * inner, std::sin(a1) * inner, 0), q.u[3] = u1, q.v[3] = 1;
            out.add(q);
            u = u1 >= 1.0f ? 0.0f : u1;
        }
    }
}

// ---- Soul Strike ----------------------------------------------------------------------------------------------

bool SoulStrike::roll(int hits, int k, float& out) {
    static const int kSteps[8] = {0, 1, 180, 90, 60, 45, 30, 25};
    if (hits < 1 || hits > 7) return false;
    out = static_cast<float>(k * kSteps[hits] + (hits == 1 ? 0 : -90));
    return true;
}

Vec3 SoulStrike::at(float rollDeg, float dirX, float dirY, float distance, int n) {
    constexpr float kBack = 3.5f, kBow = -2.0f, kUp = 10.0f;
    const float fn = static_cast<float>(n);
    const float speed = distance / kLife;
    const float backStep = 2.0f * kBack / kLife;
    const float bowStep = -2.0f * kBow / kLife;
    const float along = fn * speed - (kBack * fn - backStep * fn * (fn + 1.0f) / 2.0f);
    const float across = kBow * fn + bowStep * fn * (fn - 1.0f) / 2.0f;
    // the bow turns round the line: 0 is up (the client's y runs down), 90 to the side
    const float side = across * sinDeg(rollDeg);
    return {dirX * along + dirY * side, dirY * along - dirX * side, kUp - across * cosDeg(rollDeg)};
}

// ---- Cast auras -------------------------------------------------------------------------------------------------

int castAuraEffect(unsigned skillId, unsigned element) {
    struct Row {
        unsigned skill;
        int effect;
    };
    static const Row kRows[] = {
#include "game/CastAuraTable.inc"
    };
    const Row* end = kRows + sizeof(kRows) / sizeof(kRows[0]);
    const Row* it = std::lower_bound(kRows, end, skillId, [](const Row& r, unsigned s) { return r.skill < s; });
    if (it == end || it->skill != skillId) {
        const bool none = (skillId >= 5401 && skillId <= 5507) || (skillId >= 6001 && skillId <= 6006) ||
                          (skillId >= 6525 && skillId <= 6606);
        return none ? -1 : 16;  // EF_BASH
    }
    if (it->effect != -2) return it->effect;
    switch (element) {  // EF_BEGINSPELL by the cast's element
        case 1: return 54;  // water: EF_BEGINSPELL2
        case 2: return 56;  // earth: EF_BEGINSPELL4
        case 3: return 55;  // fire: EF_BEGINSPELL3
        case 4: return 57;  // wind: EF_BEGINSPELL5
        case 5: return 59;  // poison: EF_BEGINSPELL7
        case 6: return 58;  // holy: EF_BEGINSPELL6
        default: return 12;  // EF_BEGINSPELL
    }
}

namespace {
// the tints (a ring's size): colour, own alpha (-1 the band's) and destination blend (2 added, 6 blended)
struct Tint {
    int r = 255, g = 255, b = 255, alpha = -1, blend = 2;
};
Tint tintOf(int n) {
    switch (n) {
        case 0: return {255, 255, 255, -1, 6};
        case 1: return {255, 175, 175, -1, 2};
        case 2: return {195, 195, 255, -1, 6};
        case 3: return {255, 255, 255, 80, 6};
        case 4: return {100, 100, 255, -1, 2};
        case 6: return {255, 100, 100, -1, 2};
        case 7: return {100, 255, 100, -1, 2};
        case 8: return {255, 255, 170, -1, 2};
        case 9: return {140, 210, 140, -1, 2};
        case 10: return {255, 89, 182, -1, 2};
        case 11: return {170, 170, 255, -1, 2};
        case 12: return {50, 50, 50, -1, 6};
        case 13: return {255, 50, 255, -1, 6};
        case 14: return {120, 120, 255, -1, 6};
        case 15: return {10, 255, 10, -1, 2};
        case 16: return {20, 255, 20, -1, 2};
        case 17: return {0, 0, 255, -1, 2};
        case 18: return {255, 0, 0, -1, 2};
        case 19: return {0, 255, 0, -1, 2};
        case 20: return {255, 255, 0, -1, 2};
        case 21: return {255, 0, 255, -1, 2};
        case 22: return {0, 255, 255, -1, 2};
        case 23: return {41, 94, 188, -1, 6};
        case 24: return {10, 66, 114, -1, 2};
        case 25: return {35, 146, 185, -1, 2};
        case 26: return {164, 205, 254, -1, 2};
        case 27: return {84, 169, 205, -1, 2};
        case 31: return {244, 187, 124, -1, 2};
        default: return {};
    }
}
// a gathering circle's kind -> its tint (others 5: white, added)
int gatherTint(int kind) {
    switch (kind) {
        case 1: return 8;
        case 3: return 10;
        case 4: return 11;
        case 5: return 4;
        case 6: return 12;
        case 15: return 7;
        case 20: return 24;
        case 21: return 25;
        case 22: return 26;
        case 23: return 27;
        case 31: return 31;
        default: return 5;
    }
}
}  // namespace

bool CastRings::handles(int id) {
    switch (id) {
        case 12: case 54: case 55: case 56: case 57: case 58: case 59:
        case 342: case 367: case 441: case 454: case 564: case 911: case 328: case 510:
        case 830: case 831: case 840: case 841: case 842: case 843: case 844: case 845:
            return true;
        default: return false;
    }
}

CastRings::CastRings(int id, double born, int castTicks, std::uint32_t seed) : born_(born), duration_(castTicks) {
    // a casting circle of two rings (alpha 45 and 25)
    const auto pair = [&](const char* tex, int kind) {
        duration_ = std::max(duration_, 56);
        gather(45, tex, kind);
        gather(25, tex, kind);
    };
    const auto stacked = [&](const char* tex, int kind) {
        duration_ = std::max(duration_, 70);
        stack(tex, kind);
    };
    switch (id) {
        case 12: pair("ring_yellow.tga", 1); break;     // EF_BEGINSPELL
        case 54: stacked("ring_blue.tga", 2); break;    // EF_BEGINSPELL2 (water)
        case 55: stacked("ring_yellow.tga", 1); break;  // EF_BEGINSPELL3 (fire)
        case 56: stacked("Magic_Green.tga", 33); break; // EF_BEGINSPELL4 (earth)
        case 57: stacked("ring_yellow.tga", 0); break;  // EF_BEGINSPELL5 (wind)
        case 58: pair("ring_white.tga", 0); break;      // EF_BEGINSPELL6 (holy)
        case 59: stacked("Magic_Violet.tga", 33); break; // EF_BEGINSPELL7 (poison)
        case 342: pair("ring_red.tga", 3); break;       // EF_COUPLECASTING
        case 328: case 510:                             // EF_BEGINASURA / 11 (Asura.js): white, kind 2, 350 ticks at least
            pair("ring_white.tga", 2);
            duration_ = std::max(duration_, 350);
            break;
        case 367:                                       // EF_AURABLADE: white and yellow, kind 22
            duration_ = std::max(duration_, 60);
            gather(45, "ring_white.tga", 22);
            gather(25, "ring_yellow.tga", 22);
            break;
        case 441: pair("ring_blue.tga", 5); break;      // EF_BLUECASTING
        case 454: pair("ring_black.tga", 6); break;     // EF_DARKCASTING
        case 564: pair("ring_red.tga", 3); break;       // EF_HOMUNCASTING
        // the monsters' element changes (NPC_CHANGE*, CastRing.js stack, kind 3)
        case 172: stacked("ring_black.tga", 3); break;  // EF_CHANGEDARK
        case 173: stacked("ring_red.tga", 3); break;    // EF_CHANGEFIRE
        case 174: stacked("ring_blue.tga", 3); break;   // EF_CHANGECOLD
        case 175: stacked("ring_yellow.tga", 3); break; // EF_CHANGEWIND
        case 176: stacked("ring_jadu.tga", 3); break;   // EF_CHANGEFLAME (telekinesis)
        case 177: stacked("ring_brown.tga", 3); break;  // EF_CHANGEEARTH
        case 178: stacked("ring_white.tga", 3); break;  // EF_CHAINGEHOLY
        case 179: stacked("ring_purple.tga", 3); break; // EF_CHANGEPOISON
        case 911: pair("ring_white.tga", 15); break;    // EF_GREENCASTING
        case 830:                                       // EF_BEGINSPELL_N1: BubbleSpiral's arc, pale blue
            bubbles(45, 1, true);
            bubbles(25, 1, true);
            break;
        case 831: case 840: case 841: case 842:         // EF_BEGINSPELL_N2..N8: swirls 0, 3, 4, 5, 6, 7, 8
        case 843: case 844: case 845:
            duration_ = std::max(duration_, 120);
            swirl(id == 831 ? 0 : id - 837);
            twin_ = id == 831;
            break;
        case 200: case 397: triple("ring_blue.tga", false); break;  // EF_LEVEL99 / EF_LEVEL99_5: lasts for good
        case 679: triple("ring_white.tga", true); break;            // EF_GREEN99_5 (tint 7)
        case 514: closing("ring_blue.tga", seed); break; // EF_GI_EXPLOSION (300 ticks)
        default: break;
    }
}

void CastRings::gather(int baseAlpha, const char* texture, int kind) {
    Ring r;
    r.motion = kGather;
    r.tint = gatherTint(kind);
    r.texture = texture;
    const int top = kind == 2 ? 25 : kind == 22 ? 15 : 20;
    const bool shortCast = duration_ <= 60;
    static const int kRot[4] = {180, 270, 0, 90};
    for (int i = 0; i < 4; ++i) {
        Band& b = r.bands[i];
        b.maxHeight = static_cast<float>(top - i);
        b.rotStart = kRot[i];
        b.alphaB = shortCast ? 0 : baseAlpha + 45 * (3 - i);
        b.alphaT = kind;
        b.distance = 4.1f;
        b.riseAngle = 80;
        b.process = shortCast ? i * -5 : 0;  // a short cast starts its bands 5 ticks apart
    }
    rings_.push_back(r);
}

void CastRings::stack(const char* texture, int kind) {
    Ring r;
    r.motion = kind == 33 ? kWall : kRise;
    r.tint = kind == 33 ? 0 : kind;
    r.texture = texture;
    const struct { int full; float h; int rot, alpha; float d; int rise; } kB[4] = {
        {315, 25, 0, 180, 4.5f, 70}, {315, 22, 90, 180, 5.0f, 57}, {315, 19, 180, 180, 5.5f, 45}, {360, 250, 0, 70, 4.0f, 89}};
    for (int i = 0; i < 4; ++i) {
        Band& b = r.bands[i];
        b.fullDisplayAngle = kB[i].full, b.maxHeight = kB[i].h, b.rotStart = kB[i].rot, b.alphaB = kB[i].alpha;
        b.distance = kB[i].d, b.riseAngle = kB[i].rise;
    }
    rings_.push_back(r);
}

void CastRings::triple(const char* texture, bool large) {
    Ring r;
    r.motion = kRise;
    r.tint = large ? 7 : 4;
    r.texture = texture;
    const struct { float h; int rot; float d; int rise; } kB[3] = {{15, 0, 3.9f, 55}, {13, 90, 4.1f, 50}, {11, 180, 4.3f, 45}};
    for (int i = 0; i < 3; ++i) {
        Band& b = r.bands[i];
        b.fullDisplayAngle = 315, b.maxHeight = kB[i].h, b.rotStart = kB[i].rot, b.alphaB = 120;
        b.distance = kB[i].d, b.riseAngle = kB[i].rise;
    }
    // the fourth band is not alive (life 0): nothing of it is drawn
    r.bands[3].maxHeight = 0, r.bands[3].distance = 0, r.bands[3].alphaB = 0;
    rings_.push_back(r);
}

void CastRings::closing(const char* texture, std::uint32_t seed) {
    ClientRand rnd{seed};
    Ring r;
    r.motion = kClose;
    r.tint = 4;
    r.texture = texture;
    for (int i = 0; i < 4; ++i) {
        Band& b = r.bands[i];
        b.fullDisplayAngle = 315, b.maxHeight = 15, b.rotStart = rnd.range(360);
        b.distance = 20.0f - static_cast<float>(i) * 0.5f, b.riseAngle = 50;
    }
    rings_.push_back(r);
}

void CastRings::bubbles(int baseAlpha, int kind, bool arc) {
    Ring r;
    r.motion = arc ? kArc : kGather;
    r.tint = kind == 1 ? 4 : 0;
    r.frames = 27;
    static const int kRot[4] = {180, 270, 0, 90};
    for (int i = 0; i < 4; ++i) {
        Band& b = r.bands[i];
        b.maxHeight = static_cast<float>(30 - i);
        b.rotStart = kRot[i];
        b.alphaB = baseAlpha + 45 * (3 - i);
        b.alphaT = kind;
        b.distance = arc ? 3.5f : 4.1f;
        b.riseAngle = 80;
    }
    rings_.push_back(r);
}

void CastRings::swirl(int kind) {
    Ring r;
    r.motion = kSwirl;
    r.frames = 27;
    // the glow: (tint, times brighter) by kind (SWIRL_GLOWS)
    switch (kind) {
        case 0: r.glow = 17, r.glowTimes = 3; break;
        case 3: r.glow = 18, r.glowTimes = 3; break;
        case 4: r.glow = 19, r.glowTimes = 2; break;
        case 5: r.glow = 20, r.glowTimes = 2; break;
        case 6: r.glow = 5, r.glowTimes = 2; break;
        case 7: r.glow = 21, r.glowTimes = 2; break;
        case 8: r.glow = 22, r.glowTimes = 2; break;
        default: r.glow = 0, r.glowTimes = 1; break;
    }
    static const int kB[4][2] = {{180, 75}, {270, 63}, {0, 52}, {90, 40}};
    for (int i = 0; i < 4; ++i) {
        Band& b = r.bands[i];
        b.maxHeight = 23, b.rotStart = kB[i][0], b.distance = 4.3f, b.riseAngle = kB[i][1], b.alphaT = kind;
    }
    rings_.push_back(r);
}

void CastRings::tick() {
    ++ticks_;
    if (ticks_ > duration_) return;
    if (twin_)
        for (int i = 0; i < 2; ++i) {
            twinPhase_[i] = (twinPhase_[i] + 3) % 360;
            if (ticks_ > duration_ - 25) twinAlpha_[i] = std::max(0, twinAlpha_[i] - 8);
        }
    for (Ring& r : rings_) {
        for (int index = 0; index < 4; ++index) {
            Band& b = r.bands[index];
            if (r.motion == kArc || r.motion == kSwirl) {
                ++b.process;
                int phase;
                float depth = 0.3f;
                if (r.motion == kArc) {
                    if (b.process <= 0) continue;
                    b.distance += 0.07f;
                    if (--b.riseAngle < 10) b.riseAngle = 10, b.alphaB = 0;
                    if (b.distance < 3.5f) {
                        b.alphaB += 10;
                    } else {
                        b.alphaB -= 3;
                        if (b.alphaB <= 0) b.alphaB = 0, b.distance = 3.5f - 0.63f, b.riseAngle = 74;
                    }
                    depth = 0.15f;
                    phase = (index < 2 ? b.process + index * 90 : (b.process + index * 45) * 2) % 360;
                } else {
                    b.rotStart += 3;
                    if (b.rotStart >= 360) b.rotStart -= 360;
                    if (b.process < 30) b.alphaB = std::min(100, b.alphaB + 3);
                    if (b.process > duration_ - 46) b.alphaB = std::max(0, b.alphaB - 2);
                    phase = ((index < 2 ? b.process : b.process * 2) + index * 90) % 360;
                }
                for (int s = 0; s < kSamples; ++s)
                    b.height[s] = b.maxHeight + sinDeg(static_cast<float>(s * 9)) * b.maxHeight * depth *
                                                    sinDeg(static_cast<float>(phase));
                continue;
            }
            if (r.motion == kClose) {
                // turning 4 a tick and closing in 0.2, brightening 8 a tick (to 160) for 30 ticks; the heights, a
                // half sine along it, rise over 90 ticks
                ++b.process;
                b.rotStart += 4;
                if (b.rotStart > 359) b.rotStart -= 360;
                if (b.process < 31) b.alphaB = std::min(160, b.alphaB + 8);
                b.distance -= 0.2f;
                if (b.process < 91)
                    for (int s = 0; s < kSamples; ++s)
                        b.height[s] = sinDeg(static_cast<float>(s * 9)) * b.maxHeight * sinDeg(static_cast<float>(b.process));
                continue;
            }
            if (r.motion == kGather) {
                // creep: outward and leaning over, fading; faded, again further in (till 30 ticks before the end)
                if (++b.process <= 0) continue;
                b.distance += 0.07f;
                if (--b.riseAngle < 10) b.riseAngle = 10, b.alphaB = 0;
                if (b.distance < 4.0f) {
                    b.alphaB += b.alphaT == 22 ? 5 : 10;
                } else {
                    b.alphaB -= 3;
                    if (b.alphaB < 1) {
                        b.alphaB = 0;
                        if (b.process < duration_ - 30) b.distance = 3.37f, b.riseAngle = b.alphaT == 22 ? 64 : 74;
                    }
                }
                // the heights ripple round the band: the inner two at a tick a tick, a quarter turn apart, the
                // outer two at two
                const int phase = index < 2 ? b.process + index * 90 : (b.process + index * 45) * 2;
                for (int s = 0; s < kSamples; ++s)
                    b.height[s] = sinDeg(static_cast<float>(s * 9)) * b.maxHeight * 0.3f *
                                      sinDeg(static_cast<float>(phase % 360)) + b.maxHeight;
            } else {
                // rise: (with tint 3 only the inner band moves)
                if (r.tint == 3 && index < 3) continue;
                ++b.process;
                const bool inner = index == 3, wall = r.motion == kWall;
                if (!inner) b.rotStart += index + 3;
                if (b.rotStart >= 360) b.rotStart -= 360;
                if (b.process >= duration_ - 40) b.alphaB = std::max(0, b.alphaB - (!inner ? 5 : wall ? 3 : 2));
                else if (b.process < 20 && (wall || b.alphaT != 1))
                    b.alphaB = inner ? std::min(wall ? 100 : 60, b.alphaB + 8) : std::min(180, b.alphaB + 10);
                // the wall kind's inner band, once up, breathes between 55% and 100% of its height
                const bool breathing = wall && inner && b.process > 91;
                if (b.process > 90 && !breathing) continue;
                for (int s = 0; s < kSamples; ++s) {
                    const float full = b.maxHeight * sinDeg(static_cast<float>(s * 9));
                    b.height[s] = breathing ? full * 0.45f * sinDeg(static_cast<float>(b.process % 360)) + full * 0.55f
                                            : full * sinDeg(static_cast<float>(b.process));
                }
            }
        }
    }
}

void CastRings::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    if (due - ticks_ > 400) ticks_ = due - 400;
    while (ticks_ < due && ticks_ <= duration_) tick();
}

bool CastRings::finished(double now) const { return (now - born_) / kTickSec > duration_ + 1; }

namespace {
// one band of a ring (Render3DCasting): 20 panels edge to edge round it, from its foot `distance` out leaning out
// to its heights at riseAngle, the texture laid across it in 21sts
void drawBand(QuadBatch& out, const Texture* tex, const Tint& t, int fullDisplayAngle, int rotStart, float distance,
              int riseAngle, const float* height, int alphaB, const Vec3& base, int pieces = 20, float lift = 0.0f) {
    const int step = fullDisplayAngle / pieces;
    int order = 0;
    Vec3 pFoot{}, pHead{};
    for (int count = 0; count <= fullDisplayAngle; count += step) {
        const int angle = (count + rotStart) % 360;
        const float cs = cosDeg(static_cast<float>(angle)), sn = sinDeg(static_cast<float>(angle));
        const Vec3 foot{cs * distance, lift, sn * distance};
        const float outward = cosDeg(static_cast<float>(riseAngle)) * height[order];
        const float up = sinDeg(static_cast<float>(riseAngle)) * height[order];
        const Vec3 head{foot.x + cs * outward, lift - up, foot.z + sn * outward};
        if (order > 0) {
            const int part = order - 1;
            const float left = part == 0 ? 0.0f : static_cast<float>(part) / 21.0f;
            const float right = static_cast<float>(part + 1) / 21.0f;
            Quad q;
            q.tex = tex;
            q.abgr = packColor(t.r, t.g, t.b, t.alpha >= 0 ? t.alpha : alphaB);
            q.src = kSrcAlpha, q.dst = static_cast<std::uint8_t>(t.blend);
            const Vec3 c[4] = {pHead, head, pFoot, foot};
            const float us[4] = {left, right, left, right}, vs[4] = {0, 0, 1, 1};
            for (int k = 0; k < 4; ++k) {
                const Vec3 w = toWorld(c[k]);
                q.p[k] = {base.x + w.x, base.y + w.y, base.z + w.z};
                q.u[k] = us[k], q.v[k] = vs[k];
            }
            out.add(q);
        }
        order = std::min(order + 1, pieces);
        pFoot = foot, pHead = head;
    }
}
}  // namespace

void CastRings::drawFramedBand(QuadBatch& out, const Texture* tex, const Ring& r, const Band& b, const Vec3& base) const {
    if (!tex) return;
    if (r.motion != kSwirl) {
        // a bubble ring: its tint; the arc's stands 5 down
        drawBand(out, tex, tintOf(r.tint), b.fullDisplayAngle, b.rotStart, b.distance, b.riseAngle, b.height, b.alphaB,
                 base, 20, r.motion == kArc ? 5.0f : 0.0f);
        return;
    }
    // a swirl's band sways in and out as it turns; each panel drawn plain, then in its glow, brighter
    const float d = sinDeg(static_cast<float>(b.rotStart)) + b.distance;
    drawBand(out, tex, tintOf(0), b.fullDisplayAngle, b.rotStart, d, b.riseAngle, b.height, b.alphaB, base);
    drawBand(out, tex, tintOf(r.glow), b.fullDisplayAngle, b.rotStart, d, b.riseAngle, b.height,
             std::min(255, b.alphaB * r.glowTimes), base);
}

void CastRings::drawTwin(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    static const int kTurn[2] = {0, 23};
    for (int i = 0; i < 2; ++i) {
        if (twinAlpha_[i] <= 0) continue;
        // (the client's breath adds its projection's depth numerator, 1, to the sine)
        const float radius = 24.0f * 0.8f + 2.4f * (sinDeg(static_cast<float>(twinPhase_[i])) + 1.0f);
        Vec3 c[4];
        for (int k = 0; k < 4; ++k) {
            const float a = static_cast<float>((kTurn[i] + k * 90) % 360);
            const Vec3 w = toWorld(Vec3{cosDeg(a) * radius, -1.0f, sinDeg(a) * radius});
            c[k] = {base.x + w.x, base.y + w.y, base.z + w.z};
        }
        Quad q;
        q.tex = tex;
        q.abgr = packColor(35, 35, 255, twinAlpha_[i]);
        q.src = kSrcAlpha, q.dst = kOne;
        q.p[0] = c[0], q.u[0] = 0, q.v[0] = 0;
        q.p[1] = c[1], q.u[1] = 1, q.v[1] = 0;
        q.p[2] = c[3], q.u[2] = 0, q.v[2] = 1;
        q.p[3] = c[2], q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    }
}

void CastRings::drawRing(QuadBatch& out, const Texture* tex, const Ring& r, const Vec3& base) const {
    if (!tex) return;
    const Tint t = tintOf(r.tint);
    for (const Band& b : r.bands)
        drawBand(out, tex, t, b.fullDisplayAngle, b.rotStart, b.distance, b.riseAngle, b.height, b.alphaB, base);
}

// ---- Enhance --------------------------------------------------------------------------------------------------------

Enhance::Enhance(double born, std::uint32_t seed) : born_(born), rnd_{seed} {
    pillar_.duration = 80;
    pillar_.outer[0] = pillar_.inner[0] = 6.0f;
    pillar_.height[1] = 2.0f, pillar_.height[2] = -(2.0f / 80.0f) / 1.5f;
    pillar_.maxHeight = 50.0f;
    pillar_.alpha = 128.0f;
    pillar_.fadeOutCnt = 80 - 80 / 3;
}

void Enhance::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 80) {
        const long left = 80 - ticks_;
        pillar_.tick(left);
        if (ticks_ % 5 == 0) {
            Streak s;
            const float h = static_cast<float>(rnd_.range(360)), r = static_cast<float>(rnd_.range(5) + 2);
            s.x = sinDeg(h) * r, s.z = cosDeg(h) * r;
            streaks_.push_back(s);
        }
        for (Streak& s : streaks_) {
            if (s.cnt > 50) continue;
            s.risen += 2.0f;
            if (!s.cut && 50 - s.cnt > left + 1) s.cut = true, s.alphaSpeed = -s.alpha / static_cast<float>(left);
            s.alpha = std::clamp(s.alpha + s.alphaSpeed, 0.0f, 254.0f);
            ++s.cnt;
        }
        ++ticks_;
    }
}

void Enhance::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    pillar_.draw(out, tex, base);
    for (const Streak& s : streaks_) {
        if (s.cnt < 1 || s.cnt > 50 || s.alpha <= 0.0f) continue;
        // turned a quarter about x: (x, y, z) -> (x, -z, y); its place s.risen up
        const auto at = [&](float x, float y, float z) {
            const Vec3 w = toWorld(Vec3{s.x + x, -s.risen - z, s.z + y});
            return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
        };
        const float w = 7.0f, h = 0.25f;
        const Vec3 planes[2][4] = {{at(-h, 0, w), at(-h, 0, -w), at(h, 0, w), at(h, 0, -w)},
                                   {at(0, -h, w), at(0, -h, -w), at(0, h, w), at(0, h, -w)}};
        for (const auto& p : planes) {
            Quad q;
            q.tex = tex;
            q.abgr = packColor(255, 255, 255, static_cast<int>(s.alpha));
            q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
            q.p[0] = p[0], q.u[0] = 0, q.v[0] = 1;
            q.p[1] = p[1], q.u[1] = 1, q.v[1] = 1;
            q.p[2] = p[2], q.u[2] = 0, q.v[2] = 0;
            q.p[3] = p[3], q.u[3] = 1, q.v[3] = 0;
            out.add(q);
        }
    }
}

// ---- The ball of light ----------------------------------------------------------------------------------------------

LightSphere::LightSphere(double born, std::uint32_t seed, int life) : born_(born), life_(life) {
    ClientRand rnd{seed};
    rnd.next();  // the one random number the glow draws and does not use (its turn is fixed at 135)
    beams_.reserve(320);
    for (int i = 0; i < 320; ++i) {
        Beam b;
        b.rise = rnd.range(360), b.turn = rnd.range(360), b.pulse = rnd.range(360);
        b.speed = rnd.range(2) + 1;
        b.pale = rnd.range(2) != 0;
        beams_.push_back(b);
    }
}

void LightSphere::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    if (due - ticks_ > 600) ticks_ = due - 600;
    while (ticks_ < due && ticks_ < life_) {
        const int p = ++glowProcess_;
        if (p < 300) ++glowAlpha_;
        else if (p > 300 && glowAlpha_ > 0) --glowAlpha_;
        breath_ = (breath_ + 2) % 360;
        for (Beam& b : beams_) {
            ++b.age;
            if (b.reach < 10.0f) b.reach *= 1.02f;
            if (b.age > 500 && b.alpha > 0) --b.alpha;
            b.pulse += b.speed;
            if (b.pulse >= 360) b.pulse -= 360;
        }
        ++ticks_;
    }
}

void LightSphere::draw(QuadBatch& out, const Texture* glow, const Texture* beam, const Vec3& base,
                       const Vec3& camRight, const Vec3& camUp) const {
    if (ticks_ < 1) return;
    if (glow && glowAlpha_ > 0) {
        static constexpr int kPasses[6][3] = {{130, 130, 250}, {255, 255, 255}, {125, 255, 125},
                                              {150, 150, 150}, {50, 50, 50},    {51, 153, 153}};
        const float size = (5.0f * sinDeg(static_cast<float>(breath_)) * 0.05f + 5.0f) * kWorldPerUnit;
        const Vec3 c = toWorld(Vec3{0, -10.0f, 0});
        const auto corner = [&](int a) {
            const float cx = cosDeg(static_cast<float>(a)) * size, cy = -sinDeg(static_cast<float>(a)) * size;
            return Vec3{base.x + c.x + camRight.x * cx + camUp.x * cy, base.y + c.y + camRight.y * cx + camUp.y * cy,
                        base.z + c.z + camRight.z * cx + camUp.z * cy};
        };
        Quad q;
        q.tex = glow;
        q.src = kSrcAlpha, q.dst = kOne;
        // its corners 135, 45, 315, 225 degrees round
        q.p[0] = corner(135), q.u[0] = 0, q.v[0] = 0;
        q.p[1] = corner(45), q.u[1] = 1, q.v[1] = 0;
        q.p[2] = corner(225), q.u[2] = 0, q.v[2] = 1;
        q.p[3] = corner(315), q.u[3] = 1, q.v[3] = 1;
        for (const auto& col : kPasses) {
            q.abgr = packColor(col[0], col[1], col[2], std::min(glowAlpha_, 255));
            out.add(q);
        }
    }
    if (!beam) return;
    const auto place = [&](float x, float y, float z) {
        const Vec3 w = toWorld(Vec3{x, y, z});
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    for (const Beam& b : beams_) {
        if (b.alpha <= 0) continue;
        const float length = b.reach * sinDeg(static_cast<float>(b.pulse)) + b.reach;
        const float reach = length * cosDeg(static_cast<float>(b.rise));
        const Vec3 tip = place(reach * cosDeg(static_cast<float>(b.turn)), length * sinDeg(static_cast<float>(b.rise)) - 10.0f,
                               reach * sinDeg(static_cast<float>(b.turn)));
        Quad q;
        q.tex = beam;
        q.abgr = b.pale ? packColor(55, 55, 225, b.alpha) : packColor(105, 105, 255, b.alpha);
        q.src = kSrcAlpha, q.dst = kOne;
        q.p[0] = place(0.5f, -10.0f, 0), q.u[0] = 0, q.v[0] = 1;
        q.p[1] = place(-0.5f, -10.0f, 0), q.u[1] = 1, q.v[1] = 1;
        q.p[2] = tip, q.u[2] = 0, q.v[2] = 0;
        q.p[3] = tip, q.u[3] = 1, q.v[3] = 0;
        out.add(q);
        q.p[0] = place(0, -10.0f, 0.5f), q.p[1] = place(0, -10.0f, -0.5f);
        out.add(q);
    }
}

// ---- Circle Power's twinkles ---------------------------------------------------------------------------------------

TwinkleRing::TwinkleRing(double born, std::uint32_t seed, int level) : born_(born), rnd_{seed}, level_(level) {}

void TwinkleRing::stand() {
    for (int i = 0; i < 4; ++i) {
        Panel p;
        p.index = i, p.process = i * -20;
        p.phase = rnd_.range(360);
        p.facing = rnd_.range(360);
        p.alpha = level_ < 2 ? 200 : 100;
        panels_.push_back(p);
    }
}

void TwinkleRing::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    if (due - ticks_ > 400) ticks_ = due - 400;
    while (ticks_ < due && (level_ < 2 || ticks_ < 400)) {
        if (ticks_ == 0 || ticks_ == 10) stand();
        for (Panel& p : panels_) {
            if (!p.alive || ++p.process <= 0) continue;
            if (++p.phase > 359) p.phase -= 360;
            p.height *= 1.02f;
            if (p.height > 20.0f) {
                p.alpha -= 3;
                if (p.alpha < 1) {
                    if (level_ < 2) p.height = 10, p.facing = rnd_.range(360), p.alpha = 200;
                    else if (p.process > 300) p.alpha = 0, p.alive = false;
                    else p.height = 10, p.facing = rnd_.range(360), p.alpha = 100;
                }
            }
            p.size = std::max(0.0f, p.height * sinDeg(static_cast<float>(p.phase)) * 0.1f + p.height * 0.9f);
        }
        ++ticks_;
    }
}

void TwinkleRing::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    static constexpr int kShades[4] = {105, 5, 55, 155};
    for (const Panel& p : panels_) {
        if (!p.alive || p.alpha <= 0 || p.process <= 0 || p.size <= 0.0f) continue;
        const int s = kShades[p.index];
        int r = s, g = s, b = 255;
        switch (level_) {
            case 2: r = s, g = 255, b = s; break;
            case 4: r = 255, g = 255, b = s; break;
            case 5: r = 255, g = s, b = s; break;
            case 6: r = 255, g = s, b = 255; break;
            case 7: r = s, g = 255, b = 255; break;
            case 8: r = g = b = p.index == 3 ? 255 : s; break;
            default: break;
        }
        const float half = p.size * 0.5f, foot = half - 10.0f;
        const int back = p.facing >= 180 ? p.facing - 180 : p.facing + 180;
        const auto side = [&](int a, float y) {
            const Vec3 w = toWorld(Vec3{half * cosDeg(static_cast<float>(a)), y, half * sinDeg(static_cast<float>(a))});
            return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
        };
        Quad q;
        q.tex = tex;
        q.abgr = packColor(r, g, b, std::min(p.alpha, 255));
        q.src = kSrcAlpha, q.dst = kOne;
        q.p[0] = side(p.facing, foot - p.size), q.u[0] = 0, q.v[0] = 0;
        q.p[1] = side(back, foot - p.size), q.u[1] = 1, q.v[1] = 0;
        q.p[2] = side(p.facing, foot), q.u[2] = 0, q.v[2] = 1;
        q.p[3] = side(back, foot), q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    }
}

// ---- Chimney smoke --------------------------------------------------------------------------------------------------

ChimneyPuffs::ChimneyPuffs(double born, std::uint32_t seed) : born_(born) {
    ClientRand rnd{seed};
    const int count = rnd.range(4) + 1;
    for (int i = 0; i < count; ++i) {
        Puff p;
        const float up = static_cast<float>(rnd.range(30) + 75), round = static_cast<float>(rnd.range(360));
        p.dir = Vec3{sinDeg(round) * cosDeg(up), -sinDeg(up), cosDeg(round) * cosDeg(up)};
        p.speed = static_cast<float>(rnd.range(3) + 3) / 10.0f;
        puffs_.push_back(p);
    }
}

void ChimneyPuffs::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 50) {
        for (Puff& p : puffs_) {
            p.moved.x += p.dir.x * p.speed, p.moved.y += p.dir.y * p.speed, p.moved.z += p.dir.z * p.speed;
            p.roll += 0.75f;
        }
        if (ticks_ == 50 - 50 / 3) alphaSpeed_ = -alpha_ / static_cast<float>(50 / 3);
        alpha_ = std::clamp(alpha_ + alphaSpeed_, 0.0f, 254.0f);
        ++ticks_;
    }
}

// ---- Motes rising round a character ---------------------------------------------------------------------------------

namespace {
struct MoteKind { float size, rise; int sets; bool aside; int again0, again, fades; int r, g, b, drawn, times; };
const MoteKind& moteKind(FrostMotes::Kind k) {
    static const MoteKind kKinds[4] = {
        {0.8f, 0.15f, 4, false, -30, -30, -20, 255, 255, 255, 4, 2},
        {2.4f, 0.15f, 4, false, -30, -30, -20, 80, 80, 255, 4, 2},
        {0.8f, 0.15f, 4, false, -30, -30, -20, 255, 255, 255, 4, 2},
        {3.2f, 0.6f, 1, true, -50, -30, -40, 155, 155, 155, 1, 1},
    };
    return kKinds[static_cast<int>(k)];
}
}  // namespace

const char* FrostMotes::texture(Kind k) {
    return k == Kind::Frost ? "freezing_circle.bmp" : k == Kind::Ghost ? "ghost.bmp" : "whitelight.tga";
}

FrostMotes::FrostMotes(Kind kind, std::uint32_t seed) : kind_(kind), rnd_{seed} {
    const MoteKind& k = moteKind(kind);
    for (int s = 0; s < 4; ++s) {
        Set& set = sets_[s];
        for (int m = 0; m < 4; ++m) {
            const float x = k.aside ? static_cast<float>(rnd_.range(15) - 8) : 0.0f;
            const float z = k.aside ? static_cast<float>(rnd_.range(15) - 8) : 0.0f;
            set.motes[m] = Vec3{x, static_cast<float>(rnd_.range(100)), z};
            for (int a = 0; a < 4; ++a) set.angles[m * 4 + a] = static_cast<float>(rnd_.range(360));
        }
        set.alive = s < k.sets;
    }
}

void FrostMotes::drift(float* angles, int at) {
    const auto randomOrNone = [&](int range) { return range == 0 ? 0 : rnd_.range(range); };
    if (angles[at + 1] > angles[at]) {
        angles[at] = std::min(359.0f, angles[at] + 3.0f);
        if (angles[at] > angles[at + 1]) angles[at + 1] = static_cast<float>(randomOrNone(static_cast<int>(angles[at])));
    } else {
        angles[at] = std::max(0.0f, angles[at] - 2.0f);
        if (angles[at] <= angles[at + 1]) angles[at + 1] = static_cast<float>(359 - randomOrNone(static_cast<int>(angles[at])));
    }
}

void FrostMotes::advance(double now) {
    if (last_ < 0.0) last_ = now;
    long steps = static_cast<long>(std::floor((now - last_) / kTickSec));
    if (steps <= 0) return;
    last_ += steps * kTickSec;
    steps = std::min(steps, 400L);
    static constexpr bool kWays[4][2] = {{false, false}, {true, true}, {false, true}, {true, false}};
    const MoteKind& k = moteKind(kind_);
    while (steps-- > 0)
        for (Set& set : sets_) {
            if (!set.alive) continue;
            for (int pair = 0; pair < 16; pair += 2) drift(set.angles, pair);
            for (int i = 0; i < 4; ++i) {
                Vec3& mote = set.motes[i];
                float height = mote.y;
                if (height < 0.0f) {
                    const float across = sinDeg(static_cast<float>(static_cast<int>(set.angles[i * 4]))) * 0.15f;
                    const float along = sinDeg(static_cast<float>(static_cast<int>(set.angles[i * 4 + 2]))) * 0.15f;
                    mote.x = kWays[i][0] ? mote.x - across : mote.x + across;
                    mote.z = kWays[i][1] ? mote.z - along : mote.z + along;
                    if (height < static_cast<float>(i == 0 ? k.again0 : k.again)) {
                        mote.x = k.aside ? static_cast<float>(rnd_.range(15) - 8) : 0.0f;
                        mote.z = k.aside ? static_cast<float>(rnd_.range(15) - 8) : 0.0f;
                        height = static_cast<float>(rnd_.range(100));
                    }
                }
                mote.y = height - k.rise;
            }
        }
}

void FrostMotes::draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight,
                      const Vec3& camUp) const {
    if (!tex || last_ < 0.0) return;
    const MoteKind& k = moteKind(kind_);
    const float r = k.size * kWorldPerUnit;
    static constexpr int kCorners[4] = {45, 135, 225, 315};
    for (const Set& set : sets_) {
        if (!set.alive) continue;
        for (int m = 0; m < k.drawn; ++m) {
            const Vec3& mote = set.motes[m];
            if (mote.y > 0.0f) continue;  // under the ground
            int alpha = 250;
            if (mote.y < static_cast<float>(k.fades))
                alpha = std::max(0, static_cast<int>((mote.y - static_cast<float>(k.fades)) * 25.0f + 250.0f));
            if (alpha <= 0) continue;
            const Vec3 c = toWorld(mote);
            Quad q;
            q.tex = tex;
            q.abgr = packColor(k.r, k.g, k.b, alpha);
            q.src = kSrcAlpha, q.dst = kOne;
            const float us[4] = {1, 0, 0, 1}, vs[4] = {0, 0, 1, 1};
            const int order[4] = {1, 0, 2, 3};  // p[0] top-left .. p[3] bottom-right
            for (int i = 0; i < 4; ++i) {
                const float a = static_cast<float>(kCorners[order[i]]);
                const float cx = cosDeg(a) * r, cy = -sinDeg(a) * r;
                q.p[i] = {base.x + c.x + camRight.x * cx + camUp.x * cy, base.y + c.y + camRight.y * cx + camUp.y * cy,
                          base.z + c.z + camRight.z * cx + camUp.z * cy};
                q.u[i] = us[order[i]], q.v[i] = vs[order[i]];
            }
            for (int t = 0; t < k.times; ++t) out.add(q);
        }
    }
}

// ---- The marks under an actor ---------------------------------------------------------------------------------------

GroundMark::GroundMark(double born, bool party, int rank) : born_(born), party_(party) {
    if (party) r_ = 50, g_ = 50, b_ = 253;
    else if (rank == 11) r_ = 0, g_ = 250, b_ = 0;
    else r_ = 250, g_ = b_ = std::clamp(static_cast<int>(static_cast<unsigned>(10 - rank) * 25u), 0, 255);
}

void GroundMark::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    if (due - ticks_ > 400) {  // a long gap: skip ahead (the ring only turns)
        longitude_ += (party_ ? 0.0f : 4.5f) * static_cast<float>(due - ticks_ - 400);
        longitude_ = std::fmod(longitude_, 360.0f);
        ticks_ = due - 400;
    }
    while (ticks_ < due && ticks_ < 9999) {
        if (!party_) longitude_ = std::fmod(longitude_ + 4.5f, 360.0f);
        ++ticks_;
    }
}

void GroundMark::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1) return;
    const float a = static_cast<float>(static_cast<int>(longitude_));
    const float cs = cosDeg(a), sn = sinDeg(a);
    const auto point = [&](float x, float z) {
        const Vec3 w = toWorld(Vec3{x * cs + z * sn, -2.0f, -x * sn + z * cs});
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    Quad q;
    q.tex = tex;
    q.abgr = packColor(r_, g_, b_, 254);
    q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
    q.p[0] = point(-4, 4), q.u[0] = 0, q.v[0] = 0;
    q.p[1] = point(-4, -4), q.u[1] = 1, q.v[1] = 0;
    q.p[2] = point(4, 4), q.u[2] = 0, q.v[2] = 1;
    q.p[3] = point(4, -4), q.u[3] = 1, q.v[3] = 1;
    out.add(q);
}

// ---- The warp portal ------------------------------------------------------------------------------------------------

PortalRings::PortalRings(double born, bool ready) : born_(born), ready_(ready) {
    if (ready) return;
    static constexpr float kBands[2][3] = {{3.5f, 4, 40}, {4, 5, 50}};
    for (const auto& k : kBands) {
        Band b;
        b.duration = 100;
        b.longitude[1] = k[1];
        b.outer[0] = b.inner[0] = k[0];
        b.height[0] = k[2];
        b.alpha = 0, b.maxAlpha = 128, b.alphaSpeed = 128.0f / 6.0f;
        b.fadeOutCnt = 94;
        bands_.push_back(b);
    }
}

void PortalRings::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && (ticks_ < 100 || !ripples_.empty())) {
        const long t = ticks_;
        const long left = 100 - t;
        if (t < 100 && t % 14 == 0) ripples_.push_back({}), ++started_;
        for (Band& b : bands_) b.tick(left);
        for (Ripple& r : ripples_) {
            r.radius[1] += r.radius[2];
            r.radius[0] += r.radius[1];
            if (!r.cutShort && left > 0 && 30 - r.cnt > left + 1) {
                r.cutShort = true;
                r.alphaSpeed = -r.alpha / static_cast<float>(left);
            }
            if (r.cnt == 15) r.alphaSpeed = -r.alpha / 15.0f;
            r.alpha = std::clamp(r.alpha + r.alphaSpeed, 0.0f, 254.0f);
            ++r.cnt;
        }
        std::erase_if(ripples_, [](const Ripple& r) { return r.cnt > 30; });
        ++ticks_;
    }
}

void PortalRings::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    for (const Band& b : bands_) b.draw(out, tex, base);
    for (const Ripple& r : ripples_) {
        if (r.cnt < 1 || r.alpha <= 0.0f) continue;
        const float radius = r.radius[0], inner = radius - std::min(radius, 8.0f);
        const auto point = [&](float size, int deg) {
            const Vec3 w = toWorld(Vec3{size * cosDeg(static_cast<float>(deg)), -1.0f, size * sinDeg(static_cast<float>(deg))});
            return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
        };
        float u = 0.0f;
        for (int a = 0; a <= 360 - 36; a += 36) {
            const float across = u + 0.25f;
            Quad q;
            q.tex = tex;
            q.abgr = packColor(255, 255, 255, static_cast<int>(r.alpha));
            q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
            q.p[0] = point(radius, a), q.u[0] = u, q.v[0] = 0;
            q.p[1] = point(radius, a + 36), q.u[1] = across, q.v[1] = 0;
            q.p[2] = point(inner, a), q.u[2] = u, q.v[2] = 1;
            q.p[3] = point(inner, a + 36), q.u[3] = across, q.v[3] = 1;
            out.add(q);
            u = across >= 1.0f ? 0.0f : across;
        }
    }
}

// ---- DQ9 charge spokes (ChargeFan.js) -------------------------------------------------------------------------------

void ChargeFans::advance(double now) {
    const long life = kind_ == 3 ? 5000 : 500;
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < life) {
        if (ticks_ <= 2) {
            Spokes s;
            for (int i = 0; i < 4; ++i) s.angles[i] = (static_cast<int>(ticks_) * 4 + i) * 30;
            if (kind_ == 3) s.alpha = 0;
            else if (kind_ == 2) s.distance = 100.0f;
            spokes_.push_back(s);
        }
        for (Spokes& s : spokes_) {
            if (kind_ == 2) {
                s.distance -= 1.0f;
                if (s.distance < 0) s.distance += 15.0f;
            } else if (kind_ == 3) {
                s.alpha = std::min(s.alpha + 2, 255);
                s.distance -= 0.66f;
                s.outer -= 1.0f;
                if (s.distance < 0) s.distance += 15.0f;
                if (s.outer < 0) s.outer += 15.0f;
            }
        }
        ++ticks_;
    }
}

void ChargeFans::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    const auto around = [](int d) { return ((d % 360) + 360) % 360; };
    // a point so far out at an angle, 5 under the unit (client units), plus an offset
    const auto pt = [&](float reach, int angle, float ox = 0, float oz = 0) {
        const float a = static_cast<float>(angle);
        return Vec3{reach * cosDeg(a) + ox, -5.0f, reach * sinDeg(a) + oz};
    };
    // teiRect: one (0,1), two (1,1), three (1,0), four (0,0), added
    const auto quad = [&](const Vec3 (&c)[4], int alpha, const int (&rgb)[3]) {
        const auto w = [&](const Vec3& p) {
            const Vec3 v = toWorld(p);
            return Vec3{base.x + v.x, base.y + v.y, base.z + v.z};
        };
        Quad q;
        q.tex = tex;
        q.abgr = packColor(rgb[0], rgb[1], rgb[2], alpha);
        q.src = kSrcAlpha, q.dst = kOne;
        q.p[0] = w(c[0]), q.u[0] = 0, q.v[0] = 1;
        q.p[1] = w(c[1]), q.u[1] = 1, q.v[1] = 1;
        q.p[2] = w(c[3]), q.u[2] = 0, q.v[2] = 0;
        q.p[3] = w(c[2]), q.u[3] = 1, q.v[3] = 0;
        out.add(q);
    };
    static constexpr int kBlue[3] = {0, 0, 255}, kPale[3] = {105, 105, 255}, kCurl[3] = {65, 65, 255},
                         kDark[3] = {35, 35, 255};
    static constexpr int kBends[6][2] = {{20, 20}, {33, 13}, {46, 13}, {59, 13}, {71, 12}, {84, 13}};
    const auto curl = [&](int angle, float distance, int spread, int alpha, const int (&rgb)[3]) {
        for (int step = 0; step < 7; ++step) {
            const float reach = step * 15.0f + distance;
            if (reach > 100.0f) break;
            int passed = 0;
            for (const auto& b : kBends) passed += reach > b[0] ? 1 : 0;
            const int turned = around(angle + passed * 5);
            float ox = 0, oz = 0, rest = reach;
            int way = angle;
            for (int i = 0; i < 6; ++i) {
                if (reach <= kBends[i][0]) continue;
                if (i > 0) way = around(way + 5);
                rest = reach - kBends[i][0];
                ox += cosDeg(static_cast<float>(way)) * kBends[i][1];
                oz += sinDeg(static_cast<float>(way)) * kBends[i][1];
            }
            if (passed > 0) way = around(way + 5);
            ox += rest * cosDeg(static_cast<float>(way)), oz += rest * sinDeg(static_cast<float>(way));
            if (reach > 0) {
                const Vec3 c[4] = {pt(15, around(turned + spread - 180), ox, oz), pt(15, around(turned - spread), ox, oz),
                                   pt(15, around(turned + spread), ox, oz), pt(15, around(turned + 180 - spread), ox, oz)};
                quad(c, alpha, rgb);
            }
        }
    };
    for (const Spokes& s : spokes_)
        for (const int angle : s.angles) {
            if (kind_ == 0) {
                const Vec3 mid{0, -5.0f, 0};
                const Vec3 c[4] = {pt(100, around(angle - 5)), pt(100, around(angle + 5)), mid, mid};
                quad(c, s.alpha, kBlue);
            } else if (kind_ == 1) {
                const Vec3 c[4] = {pt(7, around(angle - 90)), pt(50, around(angle - 7)), pt(50, around(angle + 7)),
                                   pt(7, around(angle + 90))};
                quad(c, s.alpha, kPale);
            } else if (kind_ == 2) {
                for (int step = 0; step < 6; ++step) {
                    const float reach = step * 15.0f + s.distance;
                    if (reach > 100.0f) break;
                    if (reach <= 0) continue;
                    const float ox = reach * cosDeg(static_cast<float>(angle)), oz = reach * sinDeg(static_cast<float>(angle));
                    // [backRight, left, right, backLeft] of the turns [-20, 20, -160, 160]
                    const Vec3 c[4] = {pt(15, around(angle - 160), ox, oz), pt(15, around(angle - 20), ox, oz),
                                       pt(15, around(angle + 20), ox, oz), pt(15, around(angle + 160), ox, oz)};
                    quad(c, s.alpha, kPale);
                }
            } else {
                curl(angle, s.distance, 15, s.alpha, kCurl);
                curl(angle, s.outer, 25, s.alpha, kDark);
            }
        }
}

// ---- Little round walls (SpreadWalls) -------------------------------------------------------------------------------

SpreadWalls::SpreadWalls(double born, std::uint32_t seed, bool blue) : born_(born), life_(blue ? 999 : 75), blue_(blue) {
    ClientRand rnd{seed};
    static constexpr int kColors[3][3] = {{100, 100, 255}, {70, 70, 255}, {30, 30, 255}};  // WALL_COLORS 4, 40, 41
    for (int s = 0; s < (blue ? 6 : 3); ++s) {
        Scatter sc;
        if (blue) {
            const int* c = kColors[rnd.next() % 3];
            sc.rgb[0] = c[0], sc.rgb[1] = c[1], sc.rgb[2] = c[2];
        } else {
            sc.rgb[0] = 255, sc.rgb[1] = 100, sc.rgb[2] = 100;  // WALL_COLORS 6
        }
        for (int i = 0; i < 4; ++i) {
            Wall& w = sc.walls[i];
            w.process = blue ? rnd.next() % 50 + 50 : rnd.next() % 40 + 60;
            const float reach = blue ? static_cast<float>(rnd.next() % 17) : 5.0f;
            const int angle = rnd.range(360);
            w.x = reach * cosDeg(static_cast<float>(angle)), w.z = reach * sinDeg(static_cast<float>(angle));
            w.radius = (rnd.next() % 11) * 0.015f + 0.15f;
            w.turn = i * 90;
            w.alpha = blue ? 130 : 150;
            w.top = blue ? i * 30.0f + 30.0f : 120.0f;
        }
        scatters_.push_back(sc);
    }
}

void SpreadWalls::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < life_) {
        for (Scatter& sc : scatters_)
            for (Wall& w : sc.walls) {
                ++w.process;
                if (++w.turn >= 360) w.turn -= 360;
                if (w.process >= 125) {
                    w.alpha = std::max(0, w.alpha - 15);
                    w.top = std::max(0.0f, w.top - 5.0f);
                }
                if (w.process < 100) w.height = 0.0f;
                else if (w.process <= 115) w.height = std::max(0.0f, sinDeg(static_cast<float>(6 * w.process - 600)) * w.top);
                else w.height = w.top;
            }
        ++ticks_;
    }
}

void SpreadWalls::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1) return;
    for (const Scatter& sc : scatters_)
        for (const Wall& w : sc.walls) {
            if (w.alpha <= 0 || w.height <= 0.0f) continue;
            // a wall's foot and top at an angle (client units; y down), the outer one half as far out again
            const auto edge = [&](int angle, bool outer, Vec3& foot, Vec3& top) {
                const float a = static_cast<float>(angle), k = outer ? w.radius * 1.5f : w.radius;
                const float bx = cosDeg(a) * k, bz = sinDeg(a) * k;
                const Vec3 f = toWorld(Vec3{bx + w.x, 0.0f, bz + w.z});
                const Vec3 t = toWorld(Vec3{bx + w.x, -w.height, bz + w.z});
                foot = Vec3{base.x + f.x, base.y + f.y, base.z + f.z};
                top = Vec3{base.x + t.x, base.y + t.y, base.z + t.z};
            };
            Vec3 lf, lt, nf, nt;
            // the inner wall, faint red
            edge(w.turn, false, lf, lt);
            for (int q4 = 1; q4 <= 4; ++q4) {
                edge((w.turn + q4 * 90) % 360, false, nf, nt);
                Quad q;
                q.tex = tex;
                q.abgr = packColor(255, 10, 10, w.alpha / 5);
                q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
                q.p[0] = lf, q.u[0] = 0, q.v[0] = 1;
                q.p[1] = nf, q.u[1] = 1, q.v[1] = 1;
                q.p[2] = lt, q.u[2] = 0, q.v[2] = 0;
                q.p[3] = nt, q.u[3] = 1, q.v[3] = 0;
                out.add(q);
                lf = nf, lt = nt;
            }
            // the outer one, 45 degrees on, a 21st of the picture to each quarter (its last a sliver, as the client)
            edge((w.turn + 45) % 360, true, lf, lt);
            for (int q4 = 1; q4 <= 4; ++q4) {
                edge(q4 == 4 ? w.turn : (w.turn + 45 + q4 * 90) % 360, true, nf, nt);
                const float left = (q4 - 1) / 21.0f, right = q4 / 21.0f;
                Quad q;
                q.tex = tex;
                q.abgr = packColor(sc.rgb[0], sc.rgb[1], sc.rgb[2], w.alpha);
                q.src = kSrcAlpha, q.dst = kOne;
                q.p[0] = lf, q.u[0] = left, q.v[0] = 1;
                q.p[1] = nf, q.u[1] = right, q.v[1] = 1;
                q.p[2] = lt, q.u[2] = left, q.v[2] = 0;
                q.p[3] = nt, q.u[3] = right, q.v[3] = 0;
                out.add(q);
                lf = nf, lt = nt;
            }
        }
}

// ---- Bowling Bash's burst -------------------------------------------------------------------------------------------

void BowlingBash::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 250) {
        const long t = ticks_;
        const long left = 250 - t;
        if (t == 0 || t == 5) {
            Band b;
            b.duration = static_cast<int>(20 - t);
            b.longitude[0] = static_cast<float>((facing_ < 0 ? facing_ + 360 : facing_) + t * 20);
            b.outer[0] = 8, b.outer[1] = 0.5f, b.outer[2] = -0.03f;
            b.inner[0] = 3, b.inner[1] = 0.5f, b.inner[2] = -0.03f;
            b.height[0] = 3.5f;
            b.alpha = static_cast<float>(240 - 7 * t);
            b.fadeOutCnt = b.duration - b.duration / 2;
            bands_.push_back(b);
        }
        if (t == 0) ringOn_ = true;
        std::erase_if(bands_, [&](Band& b) { return !b.tick(left); });
        if (ringOn_) {
            Ring& r = ring_;
            if (r.cnt == 20) r.radius[1] = 0.08f, r.radius[2] = 0.0f;
            r.radius[1] += r.radius[2];
            r.radius[0] += r.radius[1];
            if (r.cnt == 35) r.alphaSpeed = -r.alpha / 15.0f;
            r.alpha = std::clamp(r.alpha + r.alphaSpeed, 0.0f, 254.0f);
            if (++r.cnt > 50) ringOn_ = false;
        }
        ++ticks_;
    }
}

void BowlingBash::draw(QuadBatch& out, const Texture* blue, const Texture* yellow, const Vec3& base) const {
    for (const Band& b : bands_) b.draw(out, blue, base);
    if (!yellow || !ringOn_ || ring_.cnt < 1 || ring_.alpha <= 0.0f) return;
    const float radius = ring_.radius[0], inner = radius - std::min(radius, 5.0f);
    const auto point = [&](float size, int deg) {
        const Vec3 w = toWorld(Vec3{size * cosDeg(static_cast<float>(deg)), 0.0f, size * sinDeg(static_cast<float>(deg))});
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    float u = 0.0f;
    for (int a = 0; a <= 360 - 36; a += 36) {
        const float across = u + 0.25f;
        Quad q;
        q.tex = yellow;
        q.abgr = packColor(255, 255, 255, static_cast<int>(ring_.alpha));
        q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
        q.p[0] = point(radius, a), q.u[0] = u, q.v[0] = 0;
        q.p[1] = point(radius, a + 36), q.u[1] = across, q.v[1] = 0;
        q.p[2] = point(inner, a), q.u[2] = u, q.v[2] = 1;
        q.p[3] = point(inner, a + 36), q.u[3] = across, q.v[3] = 1;
        out.add(q);
        u = across >= 1.0f ? 0.0f : across;
    }
}

// ---- The teleport's rising rings ------------------------------------------------------------------------------------

TeleportRings::TeleportRings(double born) : born_(born) {
    static constexpr int kBands[4][5] = {{100, 180, 100, 15, 90}, {70, 270, 80, 30, 89}, {40, 0, 60, 40, 88}, {15, 90, 40, 50, 87}};
    for (int i = 0; i < 4; ++i) {
        Ring& r = rings_[i];
        r.top = kBands[i][0], r.maxHeight = static_cast<float>(kBands[i][0]);
        r.rotStart = kBands[i][1], r.alphaB = kBands[i][2];
        r.distance = kBands[i][3] / 10.0f, r.riseAngle = kBands[i][4];
    }
}

void TeleportRings::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 200) {
        for (int i = 0; i < 4; ++i) {
            Ring& r = rings_[i];
            ++r.process;
            r.rotStart += 5 - i;
            if (r.rotStart >= 360) r.rotStart -= 360;
            const int half = r.process * 2;
            if (!r.sinking) {
                if (half < 180) {
                    if (half > 134) r.alphaB = std::max(0, r.alphaB - 1);
                } else {
                    r.sinking = true;
                }
                r.maxHeight = static_cast<float>(r.top) * sinDeg(static_cast<float>(half));
            } else {
                r.alphaB = std::max(0, r.alphaB - 10);
            }
            const int wave = i * 90 < 180 ? r.process + i * 90 : (r.process + i * 30) * 3;
            for (int v = 0; v < 21; ++v)
                r.height[v] = r.maxHeight + sinDeg(static_cast<float>(v * 9)) * r.maxHeight * 0.3f *
                                                sinDeg(static_cast<float>(wave % 360));
        }
        ++ticks_;
    }
}

void TeleportRings::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1) return;
    const Tint t = tintOf(4);
    for (const Ring& r : rings_)
        if (r.alphaB > 0) drawBand(out, tex, t, 360, r.rotStart, r.distance, r.riseAngle, r.height, r.alphaB, base);
}

// ---- The Soul Link (the Spirit skills) -------------------------------------------------------------------------------

SoulLink::SoulLink(double born, std::uint32_t seed) : born_(born), rnd_{seed} {}

void SoulLink::sway(float* sways) {
    const auto safeRandom = [&](int range) { return range <= 0 ? 0 : rnd_.range(range); };
    for (int i = 0; i < 4; i += 2) {
        const float mark = sways[i + 1];
        if (mark > sways[i]) {
            sways[i] = std::min(359.0f, sways[i] + 3.0f);
            if (sways[i] > mark) sways[i + 1] = static_cast<float>(safeRandom(static_cast<int>(sways[i])));
        } else {
            sways[i] = std::max(0.0f, sways[i] - 2.0f);
            if (sways[i] <= sways[i + 1]) sways[i + 1] = static_cast<float>(359 - safeRandom(static_cast<int>(sways[i])));
        }
    }
}

void SoulLink::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 300) {
        if (ticks_ == 1 || ticks_ == 21) {
            const bool second = ticks_ == 21;
            static constexpr int kWords[2][4] = {{3, 2, 1, 0}, {6, 5, 4, 3}};  // l u o s, k n i l
            for (int i = 0; i < 4; ++i) {
                Letter l;
                l.texture = kWords[second ? 1 : 0][i];
                l.process = i * 20 - (second ? 120 : 60);
                l.offset = static_cast<float>((second ? 22 : -4) - i * 6);
                letters_.push_back(l);
            }
        }
        const int process = ++process_;
        if (process <= 10) alpha_ += 20.0f;
        else if (process > 170) alpha_ = std::max(0.0f, alpha_ - 5.0f);
        angle_ = std::min(359.0f, process / 10.0f / 3.0f + angle_);
        const int angle = static_cast<int>(angle_);
        along_ = angle / 6.0f - 30.0f;
        up_ = -sinDeg(static_cast<float>(angle)) * 20.0f - 40.0f;
        std::erase_if(lights_, [](const Light& l) { return l.process >= 100; });
        if (process < 180)  // soul lights where the light is (the client's: one launch a frame)
            for (int set = 0; set < 2; ++set) {
                const float size = rnd_.range(11) * 0.1f + 1.0f;
                for (int kind = 0; kind < 3; ++kind) {
                    Light l;
                    l.kind = kind, l.size = size, l.along = along_, l.at = {0.0f, up_, 0.0f};
                    for (float& s : l.sways) s = static_cast<float>(rnd_.range(360));
                    lights_.push_back(l);
                }
            }
        for (Light& l : lights_) {
            ++l.process;
            sway(l.sways);
            if (l.process < 10) l.alpha += 20.0f;
            else if (l.process > 30) l.alpha = std::max(0.0f, l.alpha - 3.0f);
            const float step = 0.07f;
            const float sx = sinDeg(static_cast<float>(static_cast<int>(l.sways[0]))),
                        sz = sinDeg(static_cast<float>(static_cast<int>(l.sways[2])));
            if (l.kind == 0) {  // rising
                if (l.at.y < 0.0f) l.at.x += step * sx, l.at.z += step * sz;
                l.at.y -= step;
            } else if (l.kind == 1) {  // sinking
                if (l.at.y < 0.0f) l.at.x -= step * sx, l.at.z -= step * sz;
                l.at.y += step;
            } else if (l.at.y < 0.0f) {  // level
                l.at.x += step * 1.2f * sx, l.at.z -= step * 1.2f * sz;
            }
        }
        for (Letter& l : letters_) {
            if (++l.process <= 0) continue;
            if (l.process < 20) {
                for (int layer = 1; layer <= 10; ++layer) l.alphas[layer] = std::min(l.alphas[layer] + 13.0f, 10.0f + layer * 23.0f);
                continue;
            }
            for (int layer = 1; layer < 9; ++layer) l.alphas[layer] = std::max(0.0f, l.alphas[layer] - 2.0f);
            if (l.process > 100)
                for (int layer : {9, 10}) {
                    const float left = l.alphas[layer] - 5.0f;
                    if (left > 0.0f) l.distance *= 1.005f;
                    l.alphas[layer] = std::max(0.0f, left);
                }
        }
        ++ticks_;
    }
}

void SoulLink::draw(QuadBatch& out, const Texture* const letters[7], const Texture* light, const Vec3& base,
                    const Vec3& camRight, const Vec3& camUp) const {
    // a square facing the camera: `right` along the screen, `up` above the ground (client units), its corners at
    // (cos, -sin) of 225, 315, 135 and 45 degrees times `radius` (teiRect's four, three, one, two)
    const auto square = [&](const Texture* t, float right, float lift, float radius, int r, int g, int b, int alpha,
                            bool added) {
        if (!t || alpha <= 0) return;
        const Vec3 c{base.x + camRight.x * right * kWorldPerUnit, base.y + lift * kWorldPerUnit + camRight.y * right * kWorldPerUnit,
                     base.z + camRight.z * right * kWorldPerUnit};
        static constexpr int kAngles[4] = {225, 315, 135, 45};
        static constexpr float kU[4] = {0, 1, 0, 1}, kV[4] = {0, 0, 1, 1};
        Quad q;
        q.tex = t;
        q.abgr = packColor(r, g, b, std::min(255, alpha));
        q.src = kSrcAlpha, q.dst = added ? kOne : kInvSrcAlpha;
        for (int k = 0; k < 4; ++k) {
            const float rx = cosDeg(static_cast<float>(kAngles[k])) * radius * kWorldPerUnit;
            const float uy = -sinDeg(static_cast<float>(kAngles[k])) * radius * kWorldPerUnit;
            q.p[k] = {c.x + camRight.x * rx + camUp.x * uy, c.y + camRight.y * rx + camUp.y * uy, c.z + camRight.z * rx + camUp.z * uy};
            q.u[k] = kU[k], q.v[k] = kV[k];
        }
        out.add(q);
    };
    for (const Letter& l : letters_)
        for (int layer = 10; layer >= 1; --layer)  // the outermost first
            square(letters[l.texture], l.offset, 40.0f, (10 - layer) + l.distance, 255, 255, 255,
                   static_cast<int>(l.alphas[layer]), false);
    if (process_ > 0) square(light, along_, -up_, 2.5f, 125, 125, 255, static_cast<int>(alpha_), true);
    if (!light) return;
    for (const Light& l : lights_) {
        if (l.process <= 0 || l.alpha <= 0.0f || l.at.y + l.size * 0.7f > 0.0f) continue;
        const Vec3 drift = toWorld(Vec3{l.at.x, 0.0f, l.at.z});
        const Vec3 c{base.x + camRight.x * l.along * kWorldPerUnit + drift.x, base.y - l.at.y * kWorldPerUnit,
                     base.z + camRight.z * l.along * kWorldPerUnit + drift.z};
        static constexpr int kAngles[4] = {315, 225, 45, 135};
        static constexpr float kU[4] = {0, 1, 0, 1}, kV[4] = {0, 0, 1, 1};
        Quad q;
        q.tex = light;
        q.abgr = packColor(80, 80, 255, std::min(255, static_cast<int>(l.alpha)));
        q.src = kSrcAlpha, q.dst = kOne;
        for (int k = 0; k < 4; ++k) {
            const float rx = cosDeg(static_cast<float>(kAngles[k])) * l.size * kWorldPerUnit;
            const float uy = -sinDeg(static_cast<float>(kAngles[k])) * l.size * kWorldPerUnit;
            q.p[k] = {c.x + camRight.x * rx + camUp.x * uy, c.y + camRight.y * rx + camUp.y * uy, c.z + camRight.z * rx + camUp.z * uy};
            q.u[k] = kU[k], q.v[k] = kV[k];
        }
        out.add(q);
    }
}

// ---- Asura Strike's cast --------------------------------------------------------------------------------------------

void AsuraCast::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < life_) {
        if (ticks_ == 1 || ticks_ == 21) {
            const int side = ticks_ == 1 ? -1 : 1;
            static constexpr int kNumbers[2][3] = {{3, 2, 1}, {4, 5, 6}};
            for (int i = 0; i < 3; ++i) {
                Picture p;
                p.texture = kNumbers[side < 0 ? 0 : 1][i] - 1;
                p.process = side < 0 ? i * 20 - 40 : -40 - i * 20;
                p.distance = later_ ? 24.0f : 18.0f;
                p.offset = static_cast<float>(side * (later_ ? 8 + i * 16 : 6 + i * 12));
                pictures_.push_back(p);
            }
        }
        for (Picture& p : pictures_) {
            if (++p.process <= 0) continue;
            if (p.process < 20) {
                for (int layer = 1; layer <= 10; ++layer) p.alphas[layer] = std::min(p.alphas[layer] + 13.0f, 50.0f + layer * 20.0f);
            } else {
                for (int layer = 1; layer < 10; ++layer) p.alphas[layer] = std::max(0.0f, p.alphas[layer] - 5.0f);
                if (p.process > 140) {
                    const float outermost = p.alphas[10] - 5.0f;
                    if (outermost > 0.0f) p.distance *= 1.01f;
                    p.alphas[10] = std::max(0.0f, outermost);
                }
            }
            if (p.process < 50) p.distance -= 0.1f;
        }
        ++ticks_;
    }
}

void AsuraCast::draw(QuadBatch& out, const Texture* const pictures[6], const Vec3& base, const Vec3& camRight,
                     const Vec3& camUp) const {
    const auto square = [&](const Texture* t, float right, float radius, int shade, int alpha) {
        if (!t || alpha <= 0) return;
        const Vec3 c{base.x + camRight.x * right * kWorldPerUnit, base.y + 30.0f * kWorldPerUnit + camRight.y * right * kWorldPerUnit,
                     base.z + camRight.z * right * kWorldPerUnit};
        static constexpr int kAngles[4] = {225, 315, 135, 45};
        static constexpr float kU[4] = {0, 1, 0, 1}, kV[4] = {0, 0, 1, 1};
        Quad q;
        q.tex = t;
        q.abgr = packColor(shade, shade, shade, std::min(255, alpha));
        q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
        for (int k = 0; k < 4; ++k) {
            const float rx = cosDeg(static_cast<float>(kAngles[k])) * radius * kWorldPerUnit;
            const float uy = -sinDeg(static_cast<float>(kAngles[k])) * radius * kWorldPerUnit;
            q.p[k] = {c.x + camRight.x * rx + camUp.x * uy, c.y + camRight.y * rx + camUp.y * uy, c.z + camRight.z * rx + camUp.z * uy};
            q.u[k] = kU[k], q.v[k] = kV[k];
        }
        out.add(q);
    };
    for (const Picture& p : pictures_)
        for (int layer = 10; layer >= 1; --layer) {  // the outermost first
            const float radius = (10 - layer) * 3.0f + p.distance;
            const int alpha = static_cast<int>(p.alphas[layer]);
            if (alpha <= 0) continue;
            const Texture* t = pictures[p.texture];
            if (!later_) {
                square(t, p.offset, radius, 0, alpha);
                continue;
            }
            if (layer == 10) square(t, p.offset, radius, 10, alpha / 2);
            square(t, p.offset, radius, 10, alpha);
        }
}

// ---- Black Devil's rings (Hatred) ------------------------------------------------------------------------------------

void BlackDevil::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 200) {
        if (ticks_ == 1 || ticks_ == 2) {
            const int turn = ticks_ == 2 ? 1 : 0;
            const float growth = ticks_ == 2 ? 0.2f : 0.0f;
            static constexpr std::pair<int, float> kBands[4] = {{270, 2.5f}, {0, 5.0f}, {90, 7.5f}, {180, 10.0f}};
            for (const auto& [rot, distance] : kBands) {
                Band b;
                b.rotStart = rot + turn;
                b.distance = b.maxHeight = distance + growth;
                bands_.push_back(b);
            }
        }
        for (Band& b : bands_) {
            if (!b.live) continue;
            ++b.process;
            b.distance += 0.1f;
            if (b.distance >= 13.0f) {
                b.distance = 3.0f, b.alphaB = 0;
                if (b.process > 50) b.live = false;
            }
            float height = b.distance - 3.0f;
            if (height > 5.0f) {
                height = 10.0f - height;
                if (b.alphaB > 0) b.alphaB -= 2;
            } else {
                b.alphaB += 2;
            }
            b.maxHeight = height * 2.0f;
            b.riseAngle = static_cast<int>(90.0f - (b.distance - 3.0f) * 5.0f);
        }
        ++ticks_;
    }
}

void BlackDevil::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    const Tint t = tintOf(12);
    for (const Band& b : bands_) {
        if (!b.live || b.alphaB <= 0) continue;
        float h[21];
        std::fill(std::begin(h), std::end(h), b.maxHeight < 0.0f ? 0.0f : b.maxHeight);
        drawBand(out, tex, t, 360, b.rotStart, b.distance, b.riseAngle, h, b.alphaB, base);
    }
}

// ---- The flower cast (the Warmths) ----------------------------------------------------------------------------------

FlowerCast::FlowerCast(double born) : born_(born) {
    static constexpr float kBands[8][4] = {{4.5f, 85, 27, 0},  {5, 80, 28, 90},  {5.5f, 70, 29, 180}, {5, 75, 30, 270},
                                           {5.5f, 50, 30, 90}, {6, 55, 29, 180}, {6.5f, 65, 28, 270}, {6, 60, 27, 0}};
    for (int i = 0; i < 8; ++i)
        rings_[i].distance = kBands[i][0], rings_[i].riseAngle = static_cast<int>(kBands[i][1]),
        rings_[i].standing = kBands[i][2], rings_[i].rotStart = static_cast<int>(kBands[i][3]);
}

void FlowerCast::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 400) {
        for (Ring& r : rings_) {
            const int process = ++r.process;
            const float maxHeight = r.standing + sinDeg(static_cast<float>((process % 90) * 4)) * 2.5f;
            if (process > 110) r.alphaB = std::max(0, r.alphaB - 1);
            else if (process < 20) r.alphaB = std::min(180, r.alphaB + 5);
            for (int s = 0; s < 21; ++s) {
                const float full = maxHeight * sinDeg(static_cast<float>(90 + (s - 10) * 9));
                const float h = process <= 90 ? full * sinDeg(static_cast<float>(process)) : full;
                r.height[s] = h < 0.0f ? 0.0f : h;
            }
        }
        ++ticks_;
    }
}

void FlowerCast::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1) return;
    const Tint t = tintOf(4);
    for (const Ring& r : rings_)
        drawBand(out, tex, t, 315, r.rotStart, r.distance, r.riseAngle, r.height, r.alphaB, base);
}

// ---- The Storm Kicks' rings -----------------------------------------------------------------------------------------

StormRings::StormRings(double born, std::uint32_t seed, int mark) : mark_(mark), born_(born), rnd_{seed} {
    turn_ = rnd_.range(360);
}

void StormRings::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < (mark_ == 2 ? 1000 : 100)) {
        ++process_;
        turn_ += rnd_.range(3) + 3;
        if (turn_ >= 360) turn_ -= 360;
        if (process_ > 60 && mark_ != 2) alpha_ -= 1;
        if (process_ <= 40) alpha_ += 1;
        alpha_ = std::max(0, alpha_);
        ++ticks_;
    }
}

void StormRings::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || alpha_ <= 0) return;
    float y = -50.0f, radius = 40.0f;
    for (int ring = 0; ring < 10; ++ring) {
        if (ring > 0) y += 5.0f, radius -= (2.2f - ring * 0.2f) * 2.0f;
        const int angle = (turn_ + 45 * ring) % 360;
        Vec3 c[4];
        for (int k = 0; k < 4; ++k) {
            const float a = static_cast<float>((angle + 90 * k) % 360);
            const Vec3 w = toWorld(Vec3{radius * cosDeg(a), k < 2 ? y - 1.0f : y, radius * sinDeg(a)});
            c[k] = {base.x + w.x, base.y + w.y, base.z + w.z};
        }
        // one (0,1), two (1,1), three (1,0), four (0,0)
        const auto quad = [&](int r, int g, int b, int alpha, bool added) {
            Quad q;
            q.tex = tex;
            q.abgr = packColor(r, g, b, alpha);
            q.src = kSrcAlpha, q.dst = added ? kOne : kInvSrcAlpha;
            q.p[0] = c[3], q.u[0] = 0, q.v[0] = 0;
            q.p[1] = c[2], q.u[1] = 1, q.v[1] = 0;
            q.p[2] = c[0], q.u[2] = 0, q.v[2] = 1;
            q.p[3] = c[1], q.u[3] = 1, q.v[3] = 1;
            out.add(q);
        };
        switch (mark_) {
            case 1: quad(164, 136, 55, alpha_, false); break;
            case 2: quad(155, 255, 155, alpha_, false); break;
            case 3: quad(130, 130, 255, alpha_, false); break;
            case 6: quad(255, 255, 255, alpha_, false); break;
            case 11: quad(255, 255, 255, alpha_ / 3, false), quad(255, 55, 55, alpha_, true); break;
            default: quad(50, 50, 255, alpha_, true); break;
        }
    }
}

// ---- Arrow Vulcan's streaks -----------------------------------------------------------------------------------------

StreakTrails::StreakTrails(double born, std::uint32_t seed, const Vec3& to, bool white) : born_(born), white_(white) {
    ClientRand rnd{seed};
    const float reach = std::sqrt(to.z * to.z + to.x * to.x);
    const int way = LineStreaks::heading(to.x, to.z);
    for (int launch = 0; launch <= (white ? 3 : 8); ++launch)  // its first 4 (9) ticks, all from where the unit stood
        for (int i = 0; i < 4; ++i) {
            Trail t;
            t.process = (white ? -45 - rnd.range(20) : -30 - rnd.range(110)) - launch;  // (launched a tick apart)
            t.way = way;
            const float x = rnd.range(100) * 0.08f - 4.0f;
            const float z = rnd.range(100) * 0.08f - 4.0f;
            const float behind = rnd.range(100) * 0.15f;
            t.from = {x - cosDeg(static_cast<float>(way)) * behind, 0.0f, z - sinDeg(static_cast<float>(way)) * behind};
            t.thickness = white ? 0.05f : rnd.range(11) * 0.008f + 0.02f;
            t.up = white ? rnd.range(100) * 0.04f + 8.0f : rnd.range(100) * 0.06f + 4.0f;
            t.length = rnd.range(100) * (white ? 0.6f : 0.3f) + reach;
            t.to = t.from;
            trails_.push_back(t);
        }
}

void StreakTrails::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 200) {
        for (Trail& t : trails_) {
            if (++t.process <= 0) continue;
            if (t.process < 6) t.alpha += white_ ? 2 : 8;
            else t.alpha = std::max(0, t.alpha - (white_ ? 1 : 4));
            t.to.x = t.length * cosDeg(static_cast<float>(t.way)) + t.from.x;
            t.to.z = t.length * sinDeg(static_cast<float>(t.way)) + t.from.z;
        }
        ++ticks_;
    }
}

void StreakTrails::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1) return;
    const auto place = [&](const Vec3& c) {
        const Vec3 w = toWorld(c);
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    for (const Trail& t : trails_) {
        if (t.alpha <= 0) continue;
        const float across = static_cast<float>((t.way + 90) % 360);
        const float radii[2] = {t.thickness, white_ ? t.thickness + 0.25f : t.thickness * 2.0f};
        for (int pass = 0; pass < 2; ++pass) {
            Vec3 lastBase{}, lastTip{};
            for (int angle = 0; angle <= 360; angle += 72) {
                const float side = radii[pass] * cosDeg(static_cast<float>(angle));
                const float x = side * cosDeg(across), z = side * sinDeg(across);
                const float y = radii[pass] * sinDeg(static_cast<float>(angle)) - t.up;
                const Vec3 b{x + t.from.x, y + t.from.y, z + t.from.z}, tip{x + t.to.x, y + t.to.y, z + t.to.z};
                if (angle > 0) {
                    // RenderTeiRect(prevBase, base, tip, prevTip): one (0,1), two (1,1), three (1,0), four (0,0)
                    Quad q;
                    q.tex = tex;
                    q.abgr = white_ ? packColor(255, 255, 255, std::min(255, t.alpha))
                                    : packColor(255, 89, 182, std::min(255, t.alpha));
                    q.src = kSrcAlpha, q.dst = pass == 0 ? kInvSrcAlpha : kOne;
                    q.p[0] = place(lastTip), q.u[0] = 0, q.v[0] = 0;
                    q.p[1] = place(tip), q.u[1] = 1, q.v[1] = 0;
                    q.p[2] = place(lastBase), q.u[2] = 0, q.v[2] = 1;
                    q.p[3] = place(b), q.u[3] = 1, q.v[3] = 1;
                    out.add(q);
                }
                lastBase = b, lastTip = tip;
            }
        }
    }
}

// ---- Estin's spinning square ----------------------------------------------------------------------------------------

SlashSpin::SlashSpin(double born, std::uint32_t seed, const Vec3& to, bool upright, float offX, float offZ, int delay)
    : born_(born), process_(-3 - delay), speed_(upright ? 1.5f : 0.8f), upright_(upright), to_(to) {
    ClientRand rnd{seed};
    for (int i = 0; i < 4; ++i) {
        squares_[i].center = {offX, static_cast<float>(rnd.range(5)) - 10.0f, offZ};
        squares_[i].way = upright ? rnd.range(360) : 0;
        squares_[i].spin = i;
    }
}

void SlashSpin::advance(double now) {
    const int brightens = upright_ ? 6 : 25, fades = upright_ ? 3 : 5;
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 200) {
        Square& head = squares_[0];
        if (head.there && ++process_ > 0) {
            bool gone = false;
            head.spin = (head.spin + 30) % 360;
            if (process_ == 1) {
                head.way = LineStreaks::heading(to_.x, to_.z);  // (from where the unit stood)
            } else if (process_ < 11) {
                head.alpha += brightens;
                speed_ *= 1.02f;
            } else {
                head.alpha -= fades;
                speed_ *= 1.04f;
                gone = head.alpha < 0;
            }
            head.center.x += speed_ * cosDeg(static_cast<float>(head.way));
            head.center.z += speed_ * sinDeg(static_cast<float>(head.way));
            if (process_ % 3 == 0)
                for (int i = 3; i > 0; --i) {
                    squares_[i].center = squares_[i - 1].center;
                    squares_[i].alpha = static_cast<int>(squares_[i - 1].alpha * 0.8f);
                    squares_[i].spin = squares_[i - 1].spin;
                }
            if (gone) head.there = false;  // (its trail stays as it is)
        }
        ++ticks_;
    }
}

void SlashSpin::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1) return;
    const auto place = [&](const Vec3& c) {
        const Vec3 w = toWorld(c);
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    for (const Square& s : squares_) {
        if (!s.there || s.alpha <= 0) continue;
        Vec3 c[4];  // teiRect's one, two, three, four
        for (int k = 0; k < 4; ++k) {
            const float angle = static_cast<float>((s.spin + 90 * (k + 1)) % 360);
            if (upright_) {
                const float radial = 20.0f * cosDeg(angle);
                const float way = static_cast<float>(s.way);
                c[k] = {cosDeg(way) * radial + s.center.x, 20.0f * sinDeg(angle) + s.center.y,
                        radial * sinDeg(way) + s.center.z};
            } else {
                c[k] = {20.0f * cosDeg(angle) + s.center.x, s.center.y, 20.0f * sinDeg(angle) + s.center.z};
            }
        }
        Quad q;
        q.tex = tex;
        q.abgr = upright_ ? packColor(80, 255, 80, std::min(255, s.alpha)) : packColor(80, 80, 255, std::min(255, s.alpha));
        q.src = kSrcAlpha, q.dst = kOne;
        q.p[0] = place(c[3]), q.u[0] = 0, q.v[0] = 0;
        q.p[1] = place(c[2]), q.u[1] = 1, q.v[1] = 0;
        q.p[2] = place(c[0]), q.u[2] = 0, q.v[2] = 1;
        q.p[3] = place(c[1]), q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    }
}

// ---- The barrier cage ---------------------------------------------------------------------------------------------

void KyrieCage::advance(double now, int facing) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < life_) {
        ++process_;
        // it faces the way the unit faces (a spinning one at first, then turns 10 a tick)
        facing_ = maximize_ && process_ > 1 ? (facing_ + 10) % 360 : ((facing + 270) % 360 + 360) % 360;
        if (process_ > 26) {
            drift_ += 0.1f;
            if (alpha_ > 0) alpha_ = std::max(0, alpha_ - 6);
        } else if (alpha_ < 100) {
            alpha_ += 20;
        }
        ++ticks_;
    }
}

void KyrieCage::draw(QuadBatch& out, const Texture* const tex[2], const Vec3& base) const {
    if (ticks_ < 1 || alpha_ <= 0) return;
    static constexpr int kLooks[6][3][3] = {
        {{205, 255, 205}, {155, 255, 155}, {225, 255, 225}}, {{255, 255, 255}, {255, 255, 255}, {255, 255, 255}},
        {{255, 155, 0}, {255, 155, 0}, {255, 155, 0}},       {{255, 100, 0}, {255, 100, 0}, {255, 100, 0}},
        {{255, 150, 255}, {255, 150, 255}, {255, 150, 255}}, {{100, 100, 255}, {100, 100, 255}, {100, 100, 255}}};
    const int look = std::clamp(look_, 0, 5);
    const bool outerLit = look != 5;
    const auto wrap = [](int a) { return a >= 360 ? a - 360 : a < 0 ? a + 360 : a; };
    const float inner = maximize_ ? 10.0f : 7.8f;
    const float layers[3][2] = {{inner, inner + 2.0f}, {inner + 0.2f, inner}, {inner + 0.4f + drift_, inner}};
    for (int row = 0; row < 3; ++row) {
        const float half = row == 1 ? 3.0f : 2.0f;
        const int up = row * 45 - 45;
        for (int column = 0; column < 5; ++column) {
            const int round = facing_ + column * 45 - 90;
            for (int layer = 0; layer < 3; ++layer) {
                const float radius = layers[layer][0], drop = layers[layer][1];
                const float across = radius * cosDeg(static_cast<float>(wrap(up)));
                const Vec3 middle{across * cosDeg(static_cast<float>(wrap(round))),
                                  radius * sinDeg(static_cast<float>(wrap(up))) - drop,
                                  across * sinDeg(static_cast<float>(wrap(round)))};
                const float tilt = static_cast<float>(wrap(90 + up)), turn = static_cast<float>(wrap(round - 90));
                const auto corner = [&](float x, float y) {
                    const float z = y * cosDeg(tilt);
                    const Vec3 c{x * cosDeg(turn) - z * sinDeg(turn) + middle.x, y * sinDeg(tilt) + middle.y,
                                 x * sinDeg(turn) + z * cosDeg(turn) + middle.z};
                    const Vec3 w = toWorld(c);
                    return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
                };
                const bool lit = layer == 2 && outerLit;
                const Texture* t = tex[lit ? 1 : 0];
                if (!t) continue;
                const int* rgb = kLooks[look][layer];
                Quad q;
                q.tex = t;
                q.abgr = packColor(rgb[0], rgb[1], rgb[2], alpha_);
                q.src = kSrcAlpha, q.dst = lit ? kInvSrcAlpha : kOne;
                // one (h,h) 0,1; two (-h,h) 1,1; three (-h,-h) 1,0; four (h,-h) 0,0
                q.p[0] = corner(half, -half), q.u[0] = 0, q.v[0] = 0;
                q.p[1] = corner(-half, -half), q.u[1] = 1, q.v[1] = 0;
                q.p[2] = corner(half, half), q.u[2] = 0, q.v[2] = 1;
                q.p[3] = corner(-half, half), q.u[3] = 1, q.v[3] = 1;
                out.add(q);
            }
        }
    }
}

// ---- A picture facing the camera over a unit ------------------------------------------------------------------------

namespace {
struct AuraKind { float size, below; int corners[3]; bool lit, nudge; int from, to; int angle; int shows, alpha, turns; };
// shows: 0 at once (alpha), 1 fades, 2 swells. Colours: the client's fall-through rows from..to-1.
const AuraKind* auraKind(int k) {
    static const AuraKind k2{10, 10, {90, 90, 90}, false, false, 0, 6, 135, 2, 0, 0};
    static const AuraKind k3{8, 30, {130, 50, 130}, true, true, -1, 0, 155, 1, 0, 0};
    static const AuraKind k10{70, 0, {90, 90, 90}, false, false, 3, 6, -1, 0, 150, 1};
    static const AuraKind k11{70, 0, {90, 90, 90}, false, false, 3, 6, -1, 0, 150, -1};
    static const AuraKind k12{120, 0, {90, 90, 90}, false, false, 4, 6, -1, 0, 150, -1};
    static const AuraKind k13{300, 0, {90, 90, 90}, false, false, 4, 6, -1, 0, 250, 1};
    static const AuraKind k14{30, 0, {90, 90, 90}, false, false, 1, 6, -1, 0, 50, 1};
    static const AuraKind k15{30, 0, {90, 90, 90}, false, false, 5, 6, -1, 0, 250, 1};
    switch (k) {
        case 2: return &k2; case 3: return &k3; case 10: return &k10; case 11: return &k11;
        case 12: return &k12; case 13: return &k13; case 14: return &k14; default: return &k15;
    }
}
const int kFallThrough[6][3] = {{130, 130, 250}, {255, 255, 255}, {125, 255, 125}, {150, 150, 150}, {50, 50, 50}, {51, 153, 153}};
}  // namespace

FloorColumns::FloorColumns(int kind, double born, int life) : kind_(kind), life_(life), born_(born) {
    for (int s = 0; s < 2; ++s) {
        const int set = kind * 10 + s;  // the client's kinds: 0/1, 10/11, 20/21
        const bool inner = s == 0, blue = kind == 1, small = kind >= 1;
        const auto top = [&](int index) { return index + (inner ? 30.0f : 20.0f); };
        const auto sinking = [&](int fades) { return blue ? (life > 30000 ? 30000 : life - 90) : fades; };
        for (int i = 0; i < 2; ++i) {
            Part w;
            w.set = set, w.top = top(i);
            w.alpha = set == 0 || set == 10 || set == 20 ? 65 : 32;
            w.sinks = sinking(set == 0 || set == 10 ? 2415 : set == 20 ? 2170 : set == 21 ? 2140 : 2385);
            w.half = i * 0.4f + (small ? (inner ? 7.0f : 8.5f) : inner ? 12.5f : 14.0f);
            parts_.push_back(w);
        }
        const float side = small ? 30.2f : 53.2f;
        for (int i = 2; i < 4; ++i) {
            Part l;
            l.light = true, l.set = set, l.top = top(i), l.alpha = 15;
            l.sinks = sinking(set >= 20 ? 2170 : 2415);
            l.distance = inner ? (i - 2) * side : (i - 2) * side + side / 2;
            l.half = small ? (inner ? 7.8f : 9.3f) : inner ? 13.3f : 14.8f;
            l.length = small ? 18.6f : 26.6f;
            parts_.push_back(l);
        }
    }
}

void FloorColumns::rise(Part& p, bool moved) const {
    if (p.set >= 20 && p.process > 200 && moved && p.sinks > 2000) p.sinks = p.process;
    if (p.process > p.sinks) {
        int angle;
        if (p.set >= 20) angle = (p.sinks - p.process + 18) * 5;
        else if (p.set >= 10) angle = p.sinks - p.process + 90;
        else angle = (p.set == 0 ? 2505 : 2475) - p.process;
        p.height = sinDeg(static_cast<float>(std::clamp(angle, 0, 90))) * p.top;
    } else if (p.process < 90) {
        p.height = sinDeg(static_cast<float>(p.process)) * p.top;
    } else {
        p.height = p.top;
    }
}

void FloorColumns::advance(double now, bool moved) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < life_) {
        for (Part& p : parts_) {
            p.process = std::min(29000, p.process + 1);
            if (p.light) {
                p.distance += 0.5f;
                const float lap = p.half * 8;
                if (p.distance > lap) p.distance -= lap;
            }
            rise(p, moved);
        }
        ++ticks_;
    }
}

void FloorColumns::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    struct P { float x, y, z; };
    const auto quad = [&](const P& one, const P& two, const P& three, const P& four, int alpha, int r, int g, int b) {
        const auto w = [&](const P& c) {
            const Vec3 v = toWorld(Vec3{c.x, c.y, c.z});
            return Vec3{base.x + v.x, base.y + v.y, base.z + v.z};
        };
        Quad q;
        q.tex = tex;
        q.abgr = packColor(r, g, b, alpha);
        q.src = kSrcAlpha, q.dst = kOne;
        q.p[0] = w(four), q.u[0] = 0, q.v[0] = 0;
        q.p[1] = w(three), q.u[1] = 1, q.v[1] = 0;
        q.p[2] = w(one), q.u[2] = 0, q.v[2] = 1;
        q.p[3] = w(two), q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    };
    for (const Part& p : parts_) {
        if (p.alpha <= 0) continue;
        const bool blueWalls = p.set >= 10 && p.set < 20;
        const float h = p.half;
        P a{h, -1, -h}, b{-h, -1, -h}, c{h, -1, h}, d{-h, -1, h};
        int side = -1;
        float bent = 0;
        if (p.light) {
            const float dist = p.distance, len = p.length;
            if (dist < h * 2) {
                side = 0, c.z = h - dist, a.z = c.z - len;
                if (a.z < -h) bent = -h - a.z, a.z = -h, b.x = a.x - bent;
            } else if (dist < h * 4) {
                side = 1, a.x = h - (dist - h * 2), b.x = a.x - len;
                if (b.x < -h) bent = -h - b.x, b.x = -h, d.z = b.z + bent;
            } else if (dist < h * 6) {
                side = 2, b.z = (dist - h * 4) - h, d.z = b.z + len;
                if (d.z > h) bent = d.z - h, d.z = h, c.x = d.x + bent;
            } else {
                side = 3, d.x = (dist - h * 6) - h, c.x = d.x + len;
                if (c.x > h) bent = c.x - h, c.x = h, a.z = c.z - bent;
            }
        }
        const float y = -1 - p.height;
        const P aU{a.x, y, a.z}, bU{b.x, y, b.z}, cU{c.x, y, c.z}, dU{d.x, y, d.z};
        const P sides[4][4] = {{c, a, aU, cU}, {a, b, bU, aU}, {b, d, dU, bU}, {d, c, cU, dU}};
        int r, g, bl;
        if (p.light) r = blueWalls ? 50 : 150, g = blueWalls ? 50 : 250, bl = 250;
        else r = blueWalls ? 100 : 200, g = blueWalls ? 100 : 250, bl = blueWalls ? 250 : 200;
        if (!p.light) {
            for (const auto& s : sides) quad(s[0], s[1], s[2], s[3], p.alpha, r, g, bl);
        } else {
            const auto& s = sides[side];
            quad(s[0], s[1], s[2], s[3], p.alpha, r, g, bl);
            if (bent > 0) {
                const auto& n = sides[(side + 1) % 4];
                quad(n[0], n[1], n[2], n[3], p.alpha, r, g, bl);
            }
        }
    }
}

void MoonHalo::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 300) {
        const long process = ticks_ + 1;
        if (process < 20) {
            for (int l = 0; l < 10; ++l) alphas_[l] = std::min(alphas_[l] + 13.0f, 70.0f + l * 20.0f);
        } else {
            for (int l = 0; l < 9; ++l) alphas_[l] = std::max(0.0f, alphas_[l] - 5.0f);
            if (process > 140) {
                const float last = alphas_[9] - 5.0f;
                alphas_[9] = std::max(0.0f, last);
                if (last > 0) size_ *= 1.01f;
            }
        }
        if (process < 50) size_ -= 0.1f;
        ++ticks_;
    }
}

void MoonHalo::draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp) const {
    if (!tex) return;
    // 30 up: the camera-facing plane's centre over the unit
    const Vec3 at{base.x, base.y + 30.0f * kWorldPerUnit, base.z};
    for (int layer = 9; layer >= 0; --layer) {
        const int alpha = static_cast<int>(alphas_[layer]);
        if (alpha <= 0) continue;
        const float radius = ((9 - layer) * 3 + size_) * kWorldPerUnit;
        Vec3 k[4];  // right 45, left 135, back 225, front 315
        static const int kAngles[4] = {45, 135, 225, 315};
        for (int i = 0; i < 4; ++i) {
            const float cx = cosDeg(static_cast<float>(kAngles[i])) * radius, cy = sinDeg(static_cast<float>(kAngles[i])) * radius;
            k[i] = Vec3{at.x + camRight.x * cx + camUp.x * cy, at.y + camRight.y * cx + camUp.y * cy,
                        at.z + camRight.z * cx + camUp.z * cy};
        }
        // quad [left, right, front, back]: one (0,1), two (1,1), three (1,0), four (0,0)
        Quad q;
        q.tex = tex;
        q.abgr = packColor(255, 255, 255, std::min(255, alpha));
        q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
        q.p[0] = k[2], q.u[0] = 0, q.v[0] = 0;
        q.p[1] = k[3], q.u[1] = 1, q.v[1] = 0;
        q.p[2] = k[1], q.u[2] = 0, q.v[2] = 1;
        q.p[3] = k[0], q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    }
}

TwilightItems::TwilightItems(int kind, double born, std::uint32_t seed, const Vec3& origin, bool dim,
                             const std::function<float(float, float)>& ground)
    : born_(born), dim_(dim), rnd_{seed} {
    for (int set = 0; set < 80; ++set) {
        const int pic = kind == 3 ? rnd_.range(3) : 0;
        for (int i = 0; i < 4; ++i) {
            Item it;
            it.pic = pic;
            it.turn = rnd_.range(360);
            const int x = rnd_.range(160) - 80, z = rnd_.range(160) - 80, drop = rnd_.range(66);
            const float wx = origin.x - x * kWorldPerUnit, wz = origin.z + z * kWorldPerUnit;
            it.at = Vec3{wx, ground(wx, wz) + (5 + drop) * kWorldPerUnit, wz};
            for (int& w : it.wander) w = rnd_.range(360);
            it.size = rnd_.range(11) * 0.1f + 3.0f;
            it.breath = rnd_.range(360);
            items_.push_back(it);
        }
    }
}

void TwilightItems::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    const auto wander = [&](int* w, int axis) {
        const auto randomOrNone = [&](int r) { return r == 0 ? 0 : rnd_.range(r); };
        if (w[axis + 1] > w[axis]) {
            w[axis] = std::min(359, w[axis] + 1);
            if (w[axis] > w[axis + 1]) w[axis + 1] = randomOrNone(w[axis]);
        } else {
            w[axis] = std::max(0, w[axis] - 1);
            if (w[axis] <= w[axis + 1]) w[axis + 1] = 359 - randomOrNone(w[axis]);
        }
    };
    while (ticks_ < due && ticks_ < 300) {
        for (Item& it : items_) {
            ++it.process;
            if (it.process < 50) it.alpha += 5;
            if (it.process > 250) it.alpha -= 5;
            wander(it.wander, 0);
            wander(it.wander, 2);
            it.at.x -= sinDeg(static_cast<float>(it.wander[0])) * 0.1f * kWorldPerUnit;
            it.at.z += sinDeg(static_cast<float>(it.wander[2])) * 0.1f * kWorldPerUnit;
            it.breath = (it.breath + 1) % 360;
            it.turn = (it.turn + 1) % 360;
        }
        ++ticks_;
    }
}

void TwilightItems::draw(QuadBatch& out, const Texture* const tex[3], const Vec3& camRight, const Vec3& camUp) const {
    for (const Item& it : items_) {
        const Texture* t = tex[it.pic];
        int alpha = dim_ ? std::min(it.alpha, 100) : it.alpha;
        if (!t || alpha <= 0) continue;
        const float size = (it.size * sinDeg(static_cast<float>(it.breath)) * 0.05f + it.size) * kWorldPerUnit;
        Vec3 k[4];
        int angle = it.turn;
        for (int i = 0; i < 4; ++i) {
            if (i > 0) angle = angle + 90 < 360 ? angle + 90 : angle - 270;
            const float cx = cosDeg(static_cast<float>(angle)) * size, cy = sinDeg(static_cast<float>(angle)) * size;
            k[i] = Vec3{it.at.x + camRight.x * cx + camUp.x * cy, it.at.y + camRight.y * cx + camUp.y * cy,
                        it.at.z + camRight.z * cx + camUp.z * cy};
        }
        // drawn as [two, one, four, three]: one (0,1), two (1,1), three (1,0), four (0,0)
        Quad q;
        q.tex = t;
        q.abgr = packColor(255, 255, 255, std::min(255, alpha));
        q.src = kSrcAlpha, q.dst = kOne;
        q.p[0] = k[2], q.u[0] = 0, q.v[0] = 0;
        q.p[1] = k[3], q.u[1] = 1, q.v[1] = 0;
        q.p[2] = k[1], q.u[2] = 0, q.v[2] = 1;
        q.p[3] = k[0], q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    }
}

void Dome::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < life_) {
        ++process_;
        if (process_ <= 50 && alpha_ < 120) alpha_ += 5;
        ++ticks_;
    }
}

void Dome::draw(QuadBatch& out, const Texture* tex, const Vec3& base, int renderAngle) const {
    if (!tex || alpha_ <= 0) return;
    int turn = (renderAngle + 180) % 360;
    const int side = turn + (turn < 270 ? 90 : -270);
    const float ox = cosDeg(static_cast<float>(side)) * 5.0f, oz = sinDeg(static_cast<float>(side)) * 5.0f;
    const auto point = [&](int down, int round) {
        const float across = sinDeg(static_cast<float>(down)) * 8.0f;
        const Vec3 w = toWorld(Vec3{cosDeg(static_cast<float>(round)) * across + ox, cosDeg(static_cast<float>(down)) * 8.0f - 8.0f,
                                    sinDeg(static_cast<float>(round)) * across + oz});
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    for (int down = 0; down < 180; down += 18) {
        Vec3 lastUpper, lastLower;
        for (int count = 0; count <= 180; count += 18) {
            const int round = count + turn >= 360 ? count + turn - 360 : count + turn;
            const Vec3 upper = point(down, round), lower = point(down + 18, round);
            if (count > 0) {
                // [last.upper, upper, lower, last.lower]: one (0,1), two (1,1), three (1,0), four (0,0)
                Quad q;
                q.tex = tex;
                q.abgr = packColor(250, 250, 255, alpha_);
                q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
                q.p[0] = lastLower, q.u[0] = 0, q.v[0] = 0;
                q.p[1] = lower, q.u[1] = 1, q.v[1] = 0;
                q.p[2] = lastUpper, q.u[2] = 0, q.v[2] = 1;
                q.p[3] = upper, q.u[3] = 1, q.v[3] = 1;
                out.add(q);
            }
            lastUpper = upper, lastLower = lower;
        }
    }
}

BubbleDrop::BubbleDrop(double born, std::uint32_t seed, bool dim) : born_(born), dim_(dim) {
    ClientRand rnd{seed};
    b_[0].spin = rnd.range(360);
}

void BubbleDrop::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    static const int kFainter[3] = {100, 25, 25};
    while (ticks_ < due && ticks_ < 200) {
        ++process_;
        for (int i = 3; i > 0; --i)
            if (process_ > i) b_[i] = B{b_[i - 1].y, b_[i - 1].alpha - kFainter[i - 1], b_[i - 1].spin};
        if (process_ <= 10) b_[0].alpha += 20;
        if (process_ < 50) {
            b_[0].spin = (b_[0].spin + 345) % 360;
            depth_ += 1.0f;
            b_[0].y = depth_;
        } else {
            b_[0].alpha = std::max(0, b_[0].alpha - 10);
        }
        if (dim_)
            for (B& b : b_) b.alpha = std::min(b.alpha, 100);
        ++ticks_;
    }
}

void BubbleDrop::draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp) const {
    if (!tex) return;
    for (const B& b : b_) {
        if (b.alpha <= 0) continue;
        const Vec3 w = toWorld(Vec3{0.0f, b.y, 0.0f});
        const Vec3 c{base.x + w.x, base.y + w.y, base.z + w.z};
        Vec3 k[4];
        for (int i = 0; i < 4; ++i) {
            const int a = (b.spin + 90 * i) % 360;
            const float cx = cosDeg(static_cast<float>(a)) * kWorldPerUnit, cy = sinDeg(static_cast<float>(a)) * kWorldPerUnit;
            k[i] = Vec3{c.x + camRight.x * cx + camUp.x * cy, c.y + camRight.y * cx + camUp.y * cy, c.z + camRight.z * cx + camUp.z * cy};
        }
        // drawn as [two, one, four, three]: one (0,1), two (1,1), three (1,0), four (0,0)
        Quad q;
        q.tex = tex;
        q.abgr = packColor(130, 130, 250, std::min(255, b.alpha));
        q.src = kSrcAlpha, q.dst = kOne;
        q.p[0] = k[2], q.u[0] = 0, q.v[0] = 0;
        q.p[1] = k[3], q.u[1] = 1, q.v[1] = 0;
        q.p[2] = k[1], q.u[2] = 0, q.v[2] = 1;
        q.p[3] = k[0], q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    }
}

FirstAidSparkle::FirstAidSparkle(double born, std::uint32_t seed, bool dim) : born_(born), dim_(dim) {
    ClientRand rnd{seed};
    turn_ = rnd.range(360);
    breath_ = static_cast<float>(rnd.range(360));
}

void FirstAidSparkle::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 299) {
        ++age_;
        breath_ += 3.0f;
        if (breath_ >= 360.0f) breath_ -= 360.0f;
        if (age_ <= 20) alpha_ += 4;
        if (age_ > 100) alpha_ = std::max(0, alpha_ - 1);
        if (dim_) alpha_ = std::min(alpha_, 100);
        ++ticks_;
    }
}

void FirstAidSparkle::draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight,
                           const Vec3& camUp) const {
    if (!tex || alpha_ <= 0) return;
    const float radius = (10.0f * sinDeg(static_cast<float>(static_cast<int>(breath_))) * 0.05f + 10.0f) * kWorldPerUnit;
    const Vec3 c{base.x, base.y + 12.0f * kWorldPerUnit, base.z};
    Vec3 k[4];
    int angle = turn_;
    for (int i = 0; i < 4; ++i) {
        if (i > 0) angle = angle + 90 < 360 ? angle + 90 : angle - 270;
        const float cx = cosDeg(static_cast<float>(angle)) * radius, cy = sinDeg(static_cast<float>(angle)) * radius;
        k[i] = Vec3{c.x + camRight.x * cx + camUp.x * cy, c.y + camRight.y * cx + camUp.y * cy, c.z + camRight.z * cx + camUp.z * cy};
    }
    Quad q;
    q.tex = tex;
    q.abgr = packColor(150, 150, 250, std::min(255, alpha_));
    q.src = kSrcAlpha, q.dst = kOne;
    // one (0,1), two (1,1), three (1,0), four (0,0)
    q.p[0] = k[3], q.u[0] = 0, q.v[0] = 0;
    q.p[1] = k[2], q.u[1] = 1, q.v[1] = 0;
    q.p[2] = k[0], q.u[2] = 0, q.v[2] = 1;
    q.p[3] = k[1], q.u[3] = 1, q.v[3] = 1;
    out.add(q);
}

void Footprint::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 340) {
        if (++process_ % 2 > 0) alpha_ = std::max(0, alpha_ - 1);
        ++ticks_;
    }
}

void Footprint::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1 || alpha_ <= 0) return;
    const float size = big_ ? 6.0f : 5.0f, radius = size * 0.9f;
    Vec3 c[4];
    int angle = turn_;
    for (int k = 0; k < 4; ++k) {
        const Vec3 w = toWorld(Vec3{cosDeg(static_cast<float>(angle)) * radius, -0.2f, sinDeg(static_cast<float>(angle)) * radius});
        c[k] = {base.x + w.x, base.y + w.y, base.z + w.z};
        angle += 90;
        if (angle >= 360) angle -= 360;
    }
    for (int time = 0; time < (big_ ? 2 : 1); ++time) {
        Quad q;
        q.tex = tex;
        q.abgr = packColor(255, 255, 255, alpha_);
        q.src = kSrcAlpha, q.dst = big_ ? kOne : kInvSrcAlpha;
        // one (0,1), two (1,1), three (1,0), four (0,0)
        q.p[0] = c[3], q.u[0] = 0, q.v[0] = 0;
        q.p[1] = c[2], q.u[1] = 1, q.v[1] = 0;
        q.p[2] = c[0], q.u[2] = 0, q.v[2] = 1;
        q.p[3] = c[1], q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    }
}

AuraGlow::AuraGlow(int kind, double born, std::uint32_t seed, int life) : kind_(kind), life_(life), born_(born) {
    const AuraKind& k = *auraKind(kind);
    ClientRand rnd{seed};
    size_ = k.size;
    angle_ = k.angle >= 0 ? k.angle : rnd.range(360);
}

void AuraGlow::advance(double now) {
    const AuraKind& k = *auraKind(kind_);
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    if (due - ticks_ > 1440) ticks_ += ((due - ticks_ - 720) / 720) * 720;  // (whole turns of the spinning ones skipped)
    while (ticks_ < due && ticks_ < life_) {
        ++process_;
        if (k.shows == 1) {
            alpha_ = process_ < 200 ? std::min(220, alpha_ + 10) : std::max(0, alpha_ - 5);
        } else if (k.shows == 2) {
            if (process_ > 40) {
                alpha_ += process_ >= 62 ? -8 : 8;
                if (alpha_ > 0) size_ += 0.7f;
            }
        } else {
            alpha_ = k.alpha;
        }
        if (k.turns != 0 && process_ % 2 == 0) angle_ = (angle_ + k.turns + 360) % 360;
        alpha_ = std::clamp(alpha_, 0, 255);
        breath_ = (breath_ + 2) % 360;
        ++ticks_;
    }
}

void AuraGlow::draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight,
                    const Vec3& camUp) const {
    if (!tex || ticks_ < 1 || alpha_ <= 0) return;
    const AuraKind& k = *auraKind(kind_);
    const float size = size_ * sinDeg(static_cast<float>(breath_)) * 0.05f + size_;
    const Vec3 c{base.x, base.y + k.below * kWorldPerUnit, base.z};
    int angles[4] = {angle_, 0, 0, 0};
    for (int i = 0; i < 3; ++i) angles[i + 1] = angles[i] - k.corners[i] < 0 ? angles[i] - k.corners[i] + 360 : angles[i] - k.corners[i];
    Vec3 p[4];
    for (int i = 0; i < 4; ++i) {
        float cx = cosDeg(static_cast<float>(angles[i])) * size, cy = -sinDeg(static_cast<float>(angles[i])) * size;
        if (k.nudge) cx += 3.1f, cy -= 6.0f;
        cx *= kWorldPerUnit, cy *= kWorldPerUnit;
        p[i] = Vec3{c.x + camRight.x * cx + camUp.x * cy, c.y + camRight.y * cx + camUp.y * cy, c.z + camRight.z * cx + camUp.z * cy};
    }
    // lit: one..four as they come; added: the other way round (two, one, four, three)
    if (!k.lit) std::swap(p[0], p[1]), std::swap(p[2], p[3]);
    const auto quad = [&](int r, int g, int b) {
        Quad q;
        q.tex = tex;
        q.abgr = packColor(r, g, b, alpha_);
        q.src = kSrcAlpha, q.dst = k.lit ? kInvSrcAlpha : kOne;
        // one (0,1), two (1,1), three (1,0), four (0,0)
        q.p[0] = p[3], q.u[0] = 0, q.v[0] = 0;
        q.p[1] = p[2], q.u[1] = 1, q.v[1] = 0;
        q.p[2] = p[0], q.u[2] = 0, q.v[2] = 1;
        q.p[3] = p[1], q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    };
    if (k.lit) quad(255, 255, 255);
    else
        for (int i = k.from; i < k.to; ++i) quad(kFallThrough[i][0], kFallThrough[i][1], kFallThrough[i][2]);
}

void GlowAura::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < life_) {
        ++process_;
        alpha_ = process_ < 200 ? std::min(220, alpha_ + 10) : std::max(0, alpha_ - 5);
        breath_ = (breath_ + 2) % 360;
        ++ticks_;
    }
}

void GlowAura::draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight,
                    const Vec3& camUp) const {
    if (!tex || ticks_ < 1 || alpha_ <= 0) return;
    const float size = (6.0f * sinDeg(static_cast<float>(breath_)) * 0.05f + 6.0f) * kWorldPerUnit;
    const Vec3 c{base.x, base.y + 30.0f * kWorldPerUnit, base.z};
    const auto corner = [&](int angle) {
        const float a = static_cast<float>(((angle % 360) + 360) % 360);
        const float cx = cosDeg(a) * size, cy = -sinDeg(a) * size;
        return Vec3{c.x + camRight.x * cx + camUp.x * cy, c.y + camRight.y * cx + camUp.y * cy,
                    c.z + camRight.z * cx + camUp.z * cy};
    };
    // one (135) 0,1; two (45) 1,1; three (315) 1,0; four (225) 0,0
    Quad q;
    q.tex = tex;
    q.abgr = packColor(255, 255, 255, alpha_);
    q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
    q.p[0] = corner(135 - 270), q.u[0] = 0, q.v[0] = 0;
    q.p[1] = corner(135 - 180), q.u[1] = 1, q.v[1] = 0;
    q.p[2] = corner(135), q.u[2] = 0, q.v[2] = 1;
    q.p[3] = corner(135 - 90), q.u[3] = 1, q.v[3] = 1;
    out.add(q);
}

// ---- Kouenka's burning petals -----------------------------------------------------------------------------------------

void Kouenka::drift(float* angles, int at) {
    if (angles[at + 1] > angles[at]) {
        angles[at] = std::min(359.0f, angles[at] + 3.0f);
        if (angles[at] > angles[at + 1]) {
            const int r = static_cast<int>(angles[at]);
            angles[at + 1] = static_cast<float>(r == 0 ? 0 : rnd_.range(r));
        }
    } else {
        angles[at] = std::max(0.0f, angles[at] - 2.0f);
        if (angles[at] <= angles[at + 1]) {
            const int r = static_cast<int>(angles[at]);
            angles[at + 1] = 359.0f - static_cast<float>(r == 0 ? 0 : rnd_.range(r));
        }
    }
}

bool Kouenka::finished(double now) const {
    if (now < born_) return false;
    if (ticks_ >= 300) return true;
    if (ticks_ < 20) return false;
    for (const Petal& p : petals_)
        if (p.alpha > 0.0f) return false;
    return true;
}

void Kouenka::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 300) {
        for (Petal& p : petals_) {
            drift(p.angles, 0);
            drift(p.angles, 2);
            p.at.y -= p.rise;
            p.alpha -= 3.0f;
            if (p.alpha < 3.0f) p.alpha = 0.0f;
            p.at.x += 0.15f * sinDeg(static_cast<float>(static_cast<int>(p.angles[0])));
            p.at.z += 0.15f * sinDeg(static_cast<float>(static_cast<int>(p.angles[2])));
            if (p.process == 0 && p.fade != 0.0f) p.fade = -p.alpha / p.fade;  // (fade held the time left)
            p.alpha = std::clamp(p.alpha + p.fade, 0.0f, 254.0f);
            ++p.process;
        }
        if (ticks_ < 20) {
            Petal p;
            p.rise = static_cast<float>(rnd_.range(3) + 2) * 0.15f;
            p.size = static_cast<float>(rnd_.range(6) + 22) / 70.0f;
            const int way = rnd_.range(360);
            p.at = {cosDeg(static_cast<float>(way)) * 8.0f, 0.0f, sinDeg(static_cast<float>(way)) * 8.0f};
            for (float& a : p.angles) a = static_cast<float>(rnd_.range(360));
            p.action = rnd_.range(3);
            // it would outlast the effect: it fades over the effect's time left (Leaf.fadeOut), from its first tick
            if (ticks_ >= 1) p.fade = static_cast<float>(299 - ticks_);
            petals_.push_back(p);
        }
        ++ticks_;
    }
}

// ---- Estun's comet ---------------------------------------------------------------------------------------------------

Comet::Comet(double born, std::uint32_t seed, const Vec3& to) : born_(born), rnd_{seed}, to_(to) {
    at_ = {0.0f, static_cast<float>(rnd_.range(5)) - 10.0f, 0.0f};
}

void Comet::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 250) {
        if (ticks_ < 200) {
            if (++process_ > 0) {
                if (process_ == 1) way_ = LineStreaks::heading(to_.x, to_.z);
                at_.x += 0.8f * cosDeg(static_cast<float>(way_));
                at_.z += 0.8f * sinDeg(static_cast<float>(way_));
            }
            // (the client launches EF_SMA3 each frame it draws the point; here each tick)
            for (int index = 0; index < 4; ++index) {
                Orb o;
                o.index = index;
                o.size = rnd_.range(10) * 0.08f + 1.2f;
                const float x = static_cast<float>(rnd_.range(9)) + at_.x - 4.0f;
                const float z = static_cast<float>(rnd_.range(9)) + at_.z - 4.0f;
                o.rise = rnd_.range(20) * 0.01f + 0.1f;
                o.at = {x, at_.y - 6.0f, z};
                orbs_.push_back(o);
            }
        }
        for (Orb& o : orbs_) {
            if (++o.process <= 0) continue;
            o.turn -= 5;
            if (o.turn < 0) o.turn += 360;
            if (o.process == 1) {
            } else if (o.process <= 10) {
                o.alpha += 15;
            } else {
                const int flash = 36 - 7 * o.index;
                o.flash = o.process == flash - 1 || o.process == flash ? 1 : 0;
                o.alpha = std::max(0, o.alpha - 3);
            }
            o.at.y -= o.rise;
        }
        std::erase_if(orbs_, [](const Orb& o) { return o.process > 50 || (o.process > 10 && o.alpha <= 0); });
        ++ticks_;
    }
}

void Comet::draw(QuadBatch& out, const Texture* const tex[2], const Vec3& base, const Vec3& camRight,
                 const Vec3& camUp) const {
    for (const Orb& o : orbs_) {
        const Texture* t = tex[o.flash];
        if (!t || o.alpha <= 0) continue;
        const Vec3 w = toWorld(o.at);
        const Vec3 c{base.x + w.x, base.y + w.y, base.z + w.z};
        const float r = o.size * kWorldPerUnit;
        const auto corner = [&](int angle) {
            const float cx = cosDeg(static_cast<float>(angle % 360)) * r, cy = -sinDeg(static_cast<float>(angle % 360)) * r;
            return Vec3{c.x + camRight.x * cx + camUp.x * cy, c.y + camRight.y * cx + camUp.y * cy, c.z + camRight.z * cx + camUp.z * cy};
        };
        // one (turn) (0,1), two (+90) (1,1), three (+180) (1,0), four (+270) (0,0)
        Quad q;
        q.tex = t;
        q.abgr = packColor(150, 150, 250, std::min(o.alpha, 255));
        q.src = kSrcAlpha, q.dst = kOne;
        q.p[0] = corner(o.turn + 270), q.u[0] = 0, q.v[0] = 0;
        q.p[1] = corner(o.turn + 180), q.u[1] = 1, q.v[1] = 0;
        q.p[2] = corner(o.turn), q.u[2] = 0, q.v[2] = 1;
        q.p[3] = corner(o.turn + 90), q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    }
}

// ---- Esma's homing blades ------------------------------------------------------------------------------------------

namespace {
int wrapTurn(int degrees) { return degrees < 0 ? degrees + 360 : degrees >= 360 ? degrees - 360 : degrees; }
}  // namespace

HomingBlades::HomingBlades(double born, std::uint32_t seed, int waves) : born_(born), rnd_{seed}, wave_(waves > 0) {
    const int count = wave_ ? waves : 2;
    blades_.resize(count);
    for (int i = 0; i < count; ++i) {
        blades_[i].side = i % 2;
        for (int k = 0; k < 4; ++k) {
            Echo& e = blades_[i].echoes[k];
            e.spin = k;
            if (wave_) {
                e.size = rnd_.range(11) * 0.5f + 10.0f;
                e.speed = rnd_.range(21) * 0.1f + 1.0f;
            }
        }
    }
}

void HomingBlades::steer(Blade& b, const Vec3& point) {
    Echo& e = b.echoes[0];
    const int way = LineStreaks::heading(point.x - e.at.x, point.z - e.at.z);
    if (e.turn < way - 3 || e.turn > way + 3) e.turn = wrapTurn(e.turn + (b.side == 0 ? -5 : 5));
    else if (wave_) b.mode = 10;
}

void HomingBlades::advance(double now, const Vec3& target, bool have) {
    constexpr int kHome = 0, kFade = 10, kBack = 20;
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 200) {
        for (Blade& b : blades_) {
            Echo& e = b.echoes[0];
            if (!e.life || ++e.process <= 0) continue;
            const int process = e.process;
            if (!have && b.mode < kFade) {
                b.mode = wave_ ? kFade : kBack;
                if (process == 1) continue;
            }
            e.spin = wrapTurn(e.spin + 30);
            if (process == 1) {
                const int way = LineStreaks::heading(target.x, target.z);
                const int off = wave_ ? rnd_.range(21) + 25 : 90;
                e.turn = wrapTurn(b.side == 0 ? way + off : way - off);
            } else if (process <= 20) {
                e.alpha = wave_ ? std::min(120, e.alpha + 8) : std::min(250, e.alpha + 15);
            } else if (wave_ || process > 140) {
                b.mode = kFade;
            }
            if (process > 5) {
                if (b.mode == kHome) {
                    steer(b, target);
                } else if (b.mode == kFade) {
                    for (Echo& each : b.echoes) {
                        each.alpha -= 5;
                        if (each.alpha < 0) each.alpha = 0, each.life = false;
                    }
                    e.turn = wrapTurn(e.turn + (b.side == 0 ? -1 : 1));
                } else {
                    steer(b, Vec3{0.0f, 0.0f, 0.0f});
                    if (process > 50) b.mode = kFade;
                }
            }
            e.at.x += e.speed * cosDeg(static_cast<float>(e.turn));
            e.at.z += e.speed * sinDeg(static_cast<float>(e.turn));
            if (process % 3 == 0)
                for (int k = 3; k > 0; --k) {
                    b.echoes[k].at = b.echoes[k - 1].at;
                    b.echoes[k].alpha = static_cast<int>(b.echoes[k - 1].alpha * 0.8f);
                    b.echoes[k].spin = b.echoes[k - 1].spin;
                }
        }
        ++ticks_;
    }
}

void HomingBlades::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1) return;
    const auto place = [&](const Vec3& c) {
        const Vec3 w = toWorld(c);
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    for (const Blade& b : blades_)
        for (const Echo& e : b.echoes) {
            if (!e.life || e.alpha <= 0) continue;
            Vec3 c[4];  // teiRect's one, two, three, four
            for (int k = 0; k < 4; ++k) {
                const float angle = static_cast<float>((e.spin + 90 * (k + 1)) % 360);
                c[k] = {e.size * cosDeg(angle) + e.at.x, e.at.y, e.size * sinDeg(angle) + e.at.z};
            }
            Quad q;
            q.tex = tex;
            q.abgr = wave_ ? packColor(80, 255, 80, std::min(255, e.alpha)) : packColor(80, 80, 255, std::min(255, e.alpha));
            q.src = kSrcAlpha, q.dst = kOne;
            q.p[0] = place(c[3]), q.u[0] = 0, q.v[0] = 0;
            q.p[1] = place(c[2]), q.u[1] = 1, q.v[1] = 0;
            q.p[2] = place(c[0]), q.u[2] = 0, q.v[2] = 1;
            q.p[3] = place(c[1]), q.u[3] = 1, q.v[3] = 1;
            out.add(q);
        }
}

// ---- Meteor Assault's slashes ---------------------------------------------------------------------------------------

SoulWaves::SoulWaves(double born, std::uint32_t seed) : born_(born) {
    ClientRand rnd{seed};
    for (int set = 0; set < 8; ++set) {
        const int wait = rnd.range(6);
        for (int i = 0; i < 4; ++i) {
            Wave& w = waves_[set * 4 + i];
            w.process = i - 28 - wait;
            w.turn = set * 45;
            w.at = {0.0f, rnd.range(5) - 10.0f, 0.0f};
        }
    }
}

SoulWaves::SoulWaves(double born, std::uint32_t seed, float dx, float dz) : born_(born), count_(4), aimed_(true), rnd_{seed} {
    for (int i = 0; i < 4; ++i) {
        Wave& w = waves_[i];
        w.process = i - 28;
        w.at = {0.0f, rnd_.range(5) - 10.0f, 0.0f};
    }
    // the client's Get_Angle: the first whole degree whose cosine the heading's x reaches
    const float len = std::sqrt(dx * dx + dz * dz);
    const float nx = len > 0 ? dx / len : 1.0f, ny = len > 0 ? dz / len : 0.0f;
    aim_ = 180;
    for (int a = 0; a <= 180; ++a)
        if (nx >= cosDeg(static_cast<float>(a))) { aim_ = ny >= 0 ? a : 360 - a; break; }
}

void SoulWaves::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 300) {
        for (int k = 0; k < count_; ++k) {
            Wave& w = waves_[k];
            if (!w.there) continue;
            const int process = w.process++;
            if (w.process <= 0) continue;
            if (process == 0 && aimed_) {
                w.turn = aim_ + rnd_.range(31) - 15;
                if (w.turn >= 360) w.turn -= 360;
                if (w.turn < 0) w.turn += 360;
            } else if (process > 0 && process < 10) {
                w.alpha += 10;
                w.speed *= 1.02f;
            } else if (process >= 10) {
                w.alpha -= 5;
                w.speed *= 1.04f;
                if (w.alpha < 0) { w.alpha = 0; w.there = false; }
            }
            w.at.x += w.speed * cosDeg(static_cast<float>(w.turn));
            w.at.z += w.speed * sinDeg(static_cast<float>(w.turn));
        }
        ++ticks_;
    }
}

void SoulWaves::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1) return;
    for (int k = 0; k < count_; ++k) {
        const Wave& w = waves_[k];
        if (!w.there || w.alpha <= 0) continue;
        Vec3 c[4];
        int angle = (w.turn + 45) % 360;
        for (int v = 0; v < 4; ++v) {
            const Vec3 p = toWorld(Vec3{20.0f * cosDeg(static_cast<float>(angle)) + w.at.x, w.at.y,
                                        20.0f * sinDeg(static_cast<float>(angle)) + w.at.z});
            c[v] = {base.x + p.x, base.y + p.y, base.z + p.z};
            angle = (angle + 90) % 360;
        }
        // RenderTeiRect(one, two, three, four): one (0,1), two (1,1), three (1,0), four (0,0)
        Quad q;
        q.tex = tex;
        q.abgr = packColor(200, 200, 255, std::min(255, w.alpha));
        q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
        q.p[0] = c[3], q.u[0] = 0, q.v[0] = 0;
        q.p[1] = c[2], q.u[1] = 1, q.v[1] = 0;
        q.p[2] = c[0], q.u[2] = 0, q.v[2] = 1;
        q.p[3] = c[1], q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    }
}

// ---- Wand of Hermode's boxes ----------------------------------------------------------------------------------------

HermodeBox::HermodeBox(double born, std::uint32_t seed) : born_(born) {
    ClientRand rnd{seed};
    phase_ = rnd.range(360);
    turn_ = rnd.range(360);
    grey_ = rnd.range(31);
}

void HermodeBox::advance(double now) {
    long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    if (due - ticks_ > 400) ticks_ = due - 400, alpha_ = 140;
    while (ticks_ < due) {
        if (alpha_ < 140) alpha_ += 2;
        phase_ = phase_ == 359 ? 0 : phase_ + 1;
        turn_ = turn_ == 359 ? 0 : turn_ + 1;
        ++ticks_;
    }
}

void HermodeBox::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1 || alpha_ <= 0) return;
    const float size = 1.6f;
    const float radius = size * 0.8f + size * 0.1f * (sinDeg(static_cast<float>(phase_)) + 1.0f);
    const float top = -12.0f + sinDeg(static_cast<float>(turn_)) * 2.0f;
    Vec3 hi[4], lo[4];
    for (int k = 0; k < 4; ++k) {
        const float a = static_cast<float>((turn_ + k * 90) % 360);
        const float x = cosDeg(a) * radius, z = sinDeg(a) * radius;
        const Vec3 wh = toWorld(Vec3{x, top, z}), wl = toWorld(Vec3{x, top - size, z});
        hi[k] = {base.x + wh.x, base.y + wh.y, base.z + wh.z};
        lo[k] = {base.x + wl.x, base.y + wl.y, base.z + wl.z};
    }
    static constexpr int kBlues[6] = {250, 220, 190, 130, 160, 250};
    const Vec3 faces[6][4] = {{hi[0], hi[1], hi[2], hi[3]}, {hi[0], hi[1], lo[1], lo[0]}, {hi[1], hi[2], lo[2], lo[1]},
                              {hi[2], hi[3], lo[3], lo[2]}, {hi[3], hi[0], lo[0], lo[3]}, {lo[0], lo[1], lo[2], lo[3]}};
    for (int i = 0; i < 6; ++i) {
        // RenderTeiRect(one, two, three, four): one (0,1), two (1,1), three (1,0), four (0,0)
        Quad q;
        q.tex = tex;
        q.abgr = packColor(grey_, grey_, kBlues[i], alpha_);
        q.src = kSrcAlpha, q.dst = kOne;
        q.p[0] = faces[i][3], q.u[0] = 0, q.v[0] = 0;
        q.p[1] = faces[i][2], q.u[1] = 1, q.v[1] = 0;
        q.p[2] = faces[i][0], q.u[2] = 0, q.v[2] = 1;
        q.p[3] = faces[i][1], q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    }
}

// ---- The rings of ivy (Sheltering Bliss) ----------------------------------------------------------------------------

FeatherRings::FeatherRings(double born, std::uint32_t seed, bool baby) : born_(born), baby_(baby), rnd_{seed} {
    ClientRand& rnd = rnd_;  // one stream, as the client's rand(): the arcs, then the burst's tilts each tick
    for (int ring = 0; ring < 5; ++ring)
        for (int i = 0; i < 4; ++i) {
            Arc& a = arcs_[ring * 4 + i];
            if (baby) {
                a.process = -rnd.range(20);
                a.width = rnd.range(11) * 0.2f + 2.0f;
                a.turn = rnd.range(360);
                a.tilted = i * 45 + ring * 9;
                a.span = rnd.range(91) + 180;
                a.speed = rnd.range(4) + 3;
                a.radius = 5, a.lift = -10, a.alpha = 0;
                continue;
            }
            a.width = rnd.range(11) * 0.2f + 4.0f;
            a.turn = rnd.range(360);
            a.tilted = i * 45 + ring * 9;
            a.span = rnd.range(91) + 180;
            a.speed = rnd.range(4) + 3;
        }
}

void FeatherRings::advance(double now) {
    long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    if (due - ticks_ > 400) ticks_ = due - 400;
    while (ticks_ < due) {
        for (Arc& a : arcs_) {
            if (baby_) {
                if (++a.process <= 0) continue;
                if (a.process <= 25) a.alpha += 2;
                else if (a.process > 70) a.alpha -= 2;
                if (a.alpha < 0) a.alpha = 0;
                a.radius *= 1.01f;
                a.tilted += 1 + (rnd_.range(2) == 0 ? 1 : 0);
                if (a.tilted >= 360) a.tilted -= 360;
            }
            a.turn += a.speed;
            if (a.turn >= 360) a.turn -= 360;
        }
        ++ticks_;
    }
}

void FeatherRings::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1) return;
    const auto place = [&](const Vec3& c) {
        const Vec3 w = toWorld(c);
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    for (const Arc& a : arcs_) {
        const int step = std::max(1, a.span / 20);
        const float tx = cosDeg(static_cast<float>(a.tilted)), ty = sinDeg(static_cast<float>(a.tilted));
        const Vec3 across{-a.width * ty, a.width * tx, 0.0f};
        int order = 0;
        Vec3 lastFoot{}, lastHead{};
        for (int count = 0; count <= a.span; count += step) {
            int angle = a.turn + count;
            if (angle >= 360) angle -= 360;
            const float cs = cosDeg(static_cast<float>(angle)), sn = sinDeg(static_cast<float>(angle));
            const Vec3 mid{cs * tx * a.radius, cs * ty * a.radius, sn * a.radius};
            const Vec3 foot{mid.x + across.x, mid.y + across.y + a.lift, mid.z + across.z};
            const Vec3 head{mid.x - across.x, mid.y - across.y + a.lift, mid.z - across.z};
            if (order > 0) {
                const int part = order - 1;
                const float l = part == 0 ? 0.0f : part / 21.0f, r = (part + 1) / 21.0f;
                Quad q;
                q.tex = tex;
                q.abgr = blue_ ? packColor(100, 100, 255, a.alpha) : packColor(255, 89, 182, a.alpha);
                q.src = kSrcAlpha, q.dst = kOne;
                q.p[0] = place(lastHead), q.u[0] = l, q.v[0] = 0;
                q.p[1] = place(head), q.u[1] = r, q.v[1] = 0;
                q.p[2] = place(lastFoot), q.u[2] = l, q.v[2] = 1;
                q.p[3] = place(foot), q.u[3] = r, q.v[3] = 1;
                out.add(q);
            }
            order = std::min(order + 1, 20);
            lastFoot = foot, lastHead = head;
        }
    }
}

// ---- Acid Demonstration's wall ---------------------------------------------------------------------------------------

AcidWall::AcidWall(double born, std::uint32_t seed) : born_(born), rnd_{seed} {
    static constexpr struct { int full; float height; int rot; float dist; int rise; } kBands[4] = {
        {315, 25, 0, 2.4f, 70}, {315, 22, 90, 2.7f, 57}, {315, 19, 180, 3.0f, 45}, {360, 30, 0, 2.2f, 90}};
    for (int i = 0; i < 4; ++i)
        rings_[i].full = kBands[i].full, rings_[i].maxHeight = kBands[i].height, rings_[i].rotStart = kBands[i].rot,
        rings_[i].distance = kBands[i].dist, rings_[i].riseAngle = kBands[i].rise;
}

void AcidWall::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 200) {
        for (int index = 0; index < 4; ++index) {
            Ring& r = rings_[index];
            const int process = ++r.process;
            const bool inner = index == 3;
            r.rotStart += inner ? 2 + rnd_.range(2) : 4 + rnd_.range(3);
            if (r.rotStart >= 360) r.rotStart -= 360;
            if (process >= 40) r.alphaB = std::max(0, r.alphaB - 15);
            else if (process < 20) r.alphaB = std::min(80, r.alphaB + 5);
            r.maxHeight *= inner ? 1.025f : 1.005f;
            if (process > 90) continue;
            for (int s = 0; s < 21; ++s) {
                const float h = sinDeg(static_cast<float>(90 + (s - 10) * 9)) * r.maxHeight * sinDeg(static_cast<float>(process));
                r.height[s] = h < 0.0f ? 0.0f : h;
            }
        }
        ++ticks_;
    }
}

void AcidWall::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1) return;
    const Tint t = tintOf(13);
    for (const Ring& r : rings_)
        drawBand(out, tex, t, r.full, r.rotStart, r.distance, r.riseAngle, r.height, r.alphaB, base);
}

// ---- Cart Termination's sparks --------------------------------------------------------------------------------------

CartSparks::CartSparks(double born, std::uint32_t seed) : born_(born) {
    ClientRand rnd{seed};
    static constexpr int kShades[3] = {200, 160, 120};
    for (Group& g : groups_) {  // each group's size, its sparks' directions, then its colour
        g.size = rnd.range(6) * 0.1f + 2.5f;
        for (Spark& s : g.sparks) s.heading = rnd.range(360), s.pitch = rnd.range(180);
        g.shade = kShades[rnd.range(3)];
    }
}

void CartSparks::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 200) {
        if (ticks_ > 30)  // they start at the effect's 30th tick
            for (Group& g : groups_) {
                ++g.process;
                for (Spark& s : g.sparks) {
                    s.at.y -= g.speed * sinDeg(static_cast<float>(s.pitch));
                    const float along = g.speed * cosDeg(static_cast<float>(s.pitch));
                    s.at.x += along * sinDeg(static_cast<float>(s.heading));
                    s.at.z += along * cosDeg(static_cast<float>(s.heading));
                }
                if (g.process > 25) {
                    g.speed *= 0.9f;
                    for (Spark& s : g.sparks) s.alpha = std::max(0.0f, s.alpha - 6.0f);
                }
            }
        ++ticks_;
    }
}

void CartSparks::draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight,
                      const Vec3& camUp) const {
    if (!tex || ticks_ <= 31) return;
    for (const Group& g : groups_) {
        const float r = g.size * 0.7071f * kWorldPerUnit;
        for (const Spark& s : g.sparks) {
            if (s.alpha <= 0.0f) continue;
            const Vec3 w = toWorld(s.at);
            const Vec3 c{base.x + w.x, base.y + w.y, base.z + w.z};
            const auto corner = [&](float x, float y) {
                return Vec3{c.x + camRight.x * x + camUp.x * y, c.y + camRight.y * x + camUp.y * y,
                            c.z + camRight.z * x + camUp.z * y};
            };
            const Vec3 tr = corner(r, r), tl = corner(-r, r), bl = corner(-r, -r), br = corner(r, -r);
            if (tr.y < base.y) continue;  // (none whose first corner is below the feet)
            Quad q;
            q.tex = tex;
            q.abgr = packColor(255, g.shade, g.shade, static_cast<int>(s.alpha));
            q.src = kSrcAlpha, q.dst = kOne;
            q.p[0] = tl, q.u[0] = 0, q.v[0] = 0;
            q.p[1] = tr, q.u[1] = 1, q.v[1] = 0;
            q.p[2] = bl, q.u[2] = 0, q.v[2] = 1;
            q.p[3] = br, q.u[3] = 1, q.v[3] = 1;
            out.add(q);
        }
    }
}

// ---- The tube of light (Soul Change) --------------------------------------------------------------------------------

void LineLink::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    if (kind_ != Kind::Target && due - ticks_ > 400) {  // (a link can stand for minutes: catch up a few seconds' ticks)
        const long skip = due - 400 - ticks_;
        ticks_ += skip, process_ += static_cast<int>(skip);
        if (kind_ == Kind::Cloud) alpha_ = 45;
        if (kind_ == Kind::Wide) alpha_ = std::min(80, process_);
    }
    while (ticks_ < due && (kind_ != Kind::Target || ticks_ < 200)) {
        ++process_;
        if (kind_ == Kind::Target) {
            if (process_ > 40) alpha_ = std::max(0, alpha_ - 3);
            else if (process_ < 20) alpha_ += 6;
        } else if (kind_ == Kind::Wide) {
            if (process_ <= 80) ++alpha_;
            radius_ += sinDeg(static_cast<float>(process_ % 360)) * 0.005f;
        } else {
            alpha_ += process_ % 10 < 5 ? 2 : -2;
        }
        ++ticks_;
    }
}

void LineLink::draw(QuadBatch& out, const Texture* tex, const Vec3& from, const Vec3& to) const {
    if (!tex || ticks_ < 1 || alpha_ <= 0) return;
    // client units relative to `from` (toWorld's inverse): 8 below each end
    const Vec3 fromC{0.0f, -8.0f, 0.0f};
    const Vec3 toC{-(to.x - from.x) / kWorldPerUnit, -(to.y - from.y) / kWorldPerUnit - 8.0f, (to.z - from.z) / kWorldPerUnit};
    int side = LineStreaks::heading(fromC.x - toC.x, fromC.z - toC.z) + 90;
    if (side >= 360) side -= 360;
    Vec3 end = toC;
    if (process_ < 15) {
        const float t = sinDeg(static_cast<float>(6 * process_));
        end = {(toC.x - fromC.x) * t + fromC.x, (toC.y - fromC.y) * t + fromC.y, (toC.z - fromC.z) * t + fromC.z};
    }
    const auto place = [&](const Vec3& c) {
        const Vec3 w = toWorld(c);
        return Vec3{from.x + w.x, from.y + w.y, from.z + w.z};
    };
    struct Pass { float radius; int alpha, r, g, b; };
    const Pass target[2] = {{radius_, alpha_, 0, 100, 150}, {radius_ * 2.0f, 2 * alpha_, 255, 50, 0}};
    const Pass cloud[2] = {{radius_, alpha_, 255, 255, 0}, {radius_ * 2.0f, 2 * alpha_, 0, 0, 255}};
    const Pass wide[2] = {{radius_, alpha_, 255, 89, 182}, {radius_ * 2.0f, 2 * alpha_, 255, 89, 182}};
    const Pass* passes = kind_ == Kind::Cloud ? cloud : kind_ == Kind::Wide ? wide : target;
    for (int pi = 0; pi < 2; ++pi) {
        const Pass& p = passes[pi];
        Vec3 lastS{}, lastF{};
        for (int step = 0; step <= 10; ++step) {
            const float angle = static_cast<float>(step * 36);
            const float across = p.radius * cosDeg(angle), up = p.radius * sinDeg(angle);
            const float x = across * cosDeg(static_cast<float>(side)), z = across * sinDeg(static_cast<float>(side));
            const Vec3 s{x + fromC.x, up + fromC.y, z + fromC.z}, fi{end.x + x, end.y + up, end.z + z};
            if (step > 0) {
                Quad q;
                q.tex = tex;
                q.abgr = packColor(p.r, p.g, p.b, std::min(255, p.alpha));
                q.src = kSrcAlpha, q.dst = kOne;
                q.p[0] = place(lastF), q.u[0] = 0, q.v[0] = 0;
                q.p[1] = place(fi), q.u[1] = 1, q.v[1] = 0;
                q.p[2] = place(lastS), q.u[2] = 0, q.v[2] = 1;
                q.p[3] = place(s), q.u[3] = 1, q.v[3] = 1;
                out.add(q);
            }
            lastS = s, lastF = fi;
        }
    }
}

// ---- The layered streaks (Chain Crush) ------------------------------------------------------------------------------

int LineStreaks::heading(float x, float z) {
    const float length = std::sqrt(x * x + z * z);
    if (length <= 0.0f) return 0;
    const float ny = z / length, nx = x / length;
    for (int a = 0; a <= 180; ++a)
        if (nx >= cosDeg(static_cast<float>(a))) return ny >= 0 ? a : 360 - a;
    return 180;
}

LineStreaks::LineStreaks(double born, std::uint32_t seed, int kind, int angle, int duration)
    : born_(born), duration_(duration), angle_(angle) {
    ClientRand rnd{seed};
    struct Layer { int widths; float width; int length, color, speeds; float speed; };
    static constexpr Layer kLayers[3] = {{4, 0.3f, 20, 0, 21, 1.5f}, {6, 0.5f, 40, 10, 11, 1.0f}, {4, 0.4f, 30, 20, 21, 1.5f}};
    const Layer& l = kLayers[std::min(2, kind / 10)];
    for (int round = 0; round < 4; ++round)
        for (int k = kind; k <= kind + 1; ++k)
            for (int i = 0; i < 4; ++i) {
                Streak s;
                s.offset = k % 10 == 0 ? -15.0f - rnd.range(11) : rnd.range(11) + 15.0f;
                s.position = static_cast<float>(rnd.range(200));
                s.width = rnd.range(l.widths) * 0.1f + l.width;
                s.length = static_cast<float>(rnd.range(31) + l.length);
                s.color = rnd.range(3) + l.color;
                s.speed = rnd.range(l.speeds) * 0.1f + l.speed;
                streaks_.push_back(s);
            }
}

void LineStreaks::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < duration_) {
        for (Streak& s : streaks_) {
            const bool blue = s.color < 10;  // keep their speed, brighten and fade faster
            ++s.process;
            if (s.process <= 10) s.alpha += blue ? 12 : 20;
            if (!blue) s.speed += 0.05f;
            s.position += s.speed;
            if (s.position >= 200.0f) s.position -= 200.0f;
            if (s.process > 20) s.alpha = std::max(0, s.alpha - (blue ? 4 : 2));
        }
        ++ticks_;
    }
}

void LineStreaks::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1) return;
    const int a = angle_;
    const auto along = [&](float length, float& x, float& z) {  // so far along the track, from its far end
        if (length < 100.0f) {
            const float opp = static_cast<float>(a < 180 ? a + 180 : a - 180);
            x = (100.0f - length) * cosDeg(opp), z = (100.0f - length) * sinDeg(opp);
        } else {
            x = (length - 100.0f) * cosDeg(static_cast<float>(a)), z = (length - 100.0f) * sinDeg(static_cast<float>(a));
        }
    };
    const float side = static_cast<float>(a >= 90 ? a - 90 : a + 270);
    const float back = static_cast<float>(a - 90 < 0 ? a + 270 : a - 90);
    const float front = static_cast<float>(a < 270 ? a + 90 : a - 270);
    const auto place = [&](float x, float z) {
        const Vec3 w = toWorld(Vec3{x, -6.0f, z});
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    for (const Streak& s : streaks_) {
        if (s.alpha <= 0) continue;
        const float bx = s.offset * cosDeg(side), bz = s.offset * sinDeg(side);
        const float farX = s.width * cosDeg(back) + bx, farZ = s.width * sinDeg(back) + bz;
        const float nearX = s.width * cosDeg(front) + bx, nearZ = s.width * sinDeg(front) + bz;
        float sx, sz, ex, ez;
        along(s.position, sx, sz);
        along(s.position + s.length, ex, ez);
        const Vec3 one = place(nearX + ex, nearZ + ez), two = place(nearX + sx, nearZ + sz);
        const Vec3 three = place(sx + farX, sz + farZ), four = place(ex + farX, ez + farZ);
        static constexpr std::uint8_t kCol[23][3] = {{225, 225, 255}, {205, 205, 255}, {185, 185, 255}, {}, {}, {}, {}, {}, {}, {},
                                                     {255, 255, 225}, {255, 255, 205}, {255, 255, 185}, {}, {}, {}, {}, {}, {}, {},
                                                     {225, 255, 225}, {205, 255, 205}, {185, 255, 185}};
        const std::uint8_t* c = s.color < 23 ? kCol[s.color] : kCol[10];
        Quad q;
        q.tex = tex;
        q.abgr = packColor(c[0], c[1], c[2], std::min(255, s.alpha));
        q.src = kSrcAlpha, q.dst = kInvSrcAlpha;  // the lit ones are blended
        q.p[0] = four, q.u[0] = 0, q.v[0] = 0;
        q.p[1] = three, q.u[1] = 1, q.v[1] = 0;
        q.p[2] = one, q.u[2] = 0, q.v[2] = 1;
        q.p[3] = two, q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    }
}

// ---- Gloria Domini's falling cross and ring ----------------------------------------------------------------------

Pressure::Pressure(double born, std::uint32_t seed) : born_(born) {
    ClientRand rnd{seed};
    places_[0].turn = rnd.range(360);
}

void Pressure::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 300) {
        ++process_;
        for (int i = 3; i > 0; --i) {  // the trail takes the places the cross had, fainter
            places_[i] = places_[i - 1];
            places_[i].alpha = places_[i - 1].alpha - (i == 1 ? 100 : 25);
        }
        Place& lead = places_[0];
        if (process_ <= 10) lead.alpha += 20;
        if (process_ <= 32) {
            lead.turn -= 15;
            if (lead.turn < 0) lead.turn += 360;
            height_ += 3.0f;
            lead.y = height_;
        } else {
            lead.alpha = std::max(0, lead.alpha - 5);
        }
        if (++ringProcess_ > 0) {
            if (ringProcess_ <= 10) ringAlpha_ += 2;
            ringReach_ *= 1.07f;
            if (ringProcess_ > 10) ringAlpha_ = std::max(0, ringAlpha_ - 1);
        }
        ++ticks_;
    }
}

void Pressure::drawCross(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight,
                         const Vec3& camUp) const {
    if (!tex || ticks_ < 1) return;
    for (const Place& p : places_) {
        if (p.alpha <= 0) continue;
        const Vec3 w = toWorld(Vec3{0.0f, p.y, 0.0f});
        const Vec3 c{base.x + w.x, base.y + w.y, base.z + w.z};
        const float r = 12.0f * kWorldPerUnit;
        Vec3 k[4];
        int angle = p.turn;
        for (int i = 0; i < 4; ++i) {
            if (i > 0) angle = angle + 90 < 360 ? angle + 90 : angle - 270;
            const float cx = cosDeg(static_cast<float>(angle)) * r, cy = sinDeg(static_cast<float>(angle)) * r;
            k[i] = {c.x + camRight.x * cx + camUp.x * cy, c.y + camRight.y * cx + camUp.y * cy,
                    c.z + camRight.z * cx + camUp.z * cy};
        }
        // RenderTeiRect(two, one, four, three): one (0,1), two (1,1), three (1,0), four (0,0)
        Quad q;
        q.tex = tex;
        q.abgr = packColor(255, 255, 255, std::min(255, p.alpha));
        q.src = kSrcAlpha, q.dst = kOne;
        q.p[0] = k[2], q.u[0] = 0, q.v[0] = 0;
        q.p[1] = k[3], q.u[1] = 1, q.v[1] = 0;
        q.p[2] = k[1], q.u[2] = 0, q.v[2] = 1;
        q.p[3] = k[0], q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    }
}

void Pressure::drawRing(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ringProcess_ <= 0 || ringAlpha_ <= 0) return;
    const float radius = ringReach_ * 0.9f;
    Vec3 c[4];
    for (int i = 0; i < 4; ++i) {
        const float a = static_cast<float>(i * 90);
        const Vec3 w = toWorld(Vec3{cosDeg(a) * radius, -5.0f, sinDeg(a) * radius});
        c[i] = {base.x + w.x, base.y + w.y, base.z + w.z};
    }
    Quad q;
    q.tex = tex;
    q.abgr = packColor(255, 255, 255, std::min(255, ringAlpha_));
    q.src = kSrcAlpha, q.dst = kOne;
    q.p[0] = c[3], q.u[0] = 0, q.v[0] = 0;
    q.p[1] = c[2], q.u[1] = 1, q.v[1] = 0;
    q.p[2] = c[0], q.u[2] = 0, q.v[2] = 1;
    q.p[3] = c[1], q.u[3] = 1, q.v[3] = 1;
    out.add(q);
}

// ---- The wind's arcs (Ganbantein) ---------------------------------------------------------------------------------

WindArcs::WindArcs(double born, bool portal5, std::uint32_t seed, int wide, bool portal4)
    : born_(born), portal5_(portal5 || portal4), portal4_(portal4), wide_(wide) {
    if (wide) {
        duration_ = 100;
        ClientRand rnd{seed};
        for (int i = 0; i < 4; ++i) {
            Arc& a = arcs_[i];
            a.open = 30, a.turn = i * 90, a.length = 1.0f;
            a.height = wide == 2 ? 48.0f - i * 5 : 28.0f - i * 5;
            a.reach = wide == 2 ? 14.0f - i * 2 : 6.0f - i;
            a.rise = rnd.range(21) + 80;
        }
        return;
    }
    if (portal5) {
        duration_ = 200;
        ClientRand rnd{seed};
        for (int i = 0; i < 4; ++i) {
            Arc& a = arcs_[i];
            a.open = 30, a.turn = i * 90, a.height = static_cast<float>(i * 2 + (portal4 ? 5 : 3)), a.length = 1.0f;
            a.reach = portal4 ? rnd.range(101) * 0.03f + 4.5f : rnd.range(101) * 0.01f + 2.5f;
            a.rise = rnd.range(21) + 80;
        }
        return;
    }
    static constexpr float kArcs[4][4] = {{90, 0, 3, 3}, {70, 10, 3.2f, 2.5f}, {50, 20, 3.4f, 2}, {30, 30, 3.6f, 1.5f}};
    for (int i = 0; i < 4; ++i)
        arcs_[i].open = static_cast<int>(kArcs[i][0]), arcs_[i].turn = static_cast<int>(kArcs[i][1]),
        arcs_[i].reach = kArcs[i][2], arcs_[i].length = kArcs[i][3];
}

WindArcs WindArcs::portal(double born, bool red, long ticks) {
    WindArcs w(born);
    w.duration_ = ticks;
    w.pink_ = red;
    static constexpr float kArcs[4][5] = {{30, 0, 9, 1.5f, 1.5f}, {30, 90, 7.5f, 1.5f, 3.5f}, {30, 180, 6, 1.5f, 5.5f},
                                          {30, 270, 4.5f, 1.5f, 7.5f}};
    for (int i = 0; i < 4; ++i)
        w.arcs_[i].open = static_cast<int>(kArcs[i][0]), w.arcs_[i].turn = static_cast<int>(kArcs[i][1]),
        w.arcs_[i].reach = kArcs[i][2], w.arcs_[i].length = kArcs[i][3], w.arcs_[i].height = kArcs[i][4];
    return w;
}

void WindArcs::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < duration_) {
        for (Arc& a : arcs_) {
            ++a.process;
            a.turn += 5;
            if (a.turn >= 360) a.turn -= 360;
            a.open = std::min(a.open + 3, wide_ ? 180 : 120);
            if (wide_) {
                if (a.process > 50) a.alpha = std::max(0, a.alpha - 1);
                if (a.process > 12) a.reach += 0.1f;
                if (a.process < 12) a.alpha += 1;
                continue;
            }
            if (portal5_ && a.process > 20) a.alpha = std::max(0, a.alpha - 2), a.reach += 0.1f;
            if (a.process > 1400) a.alpha = std::max(0, a.alpha - 3);
            if (a.process < 12) a.alpha = std::min(250, a.alpha + 10);
        }
        ++ticks_;
    }
}

void WindArcs::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1) return;
    const auto place = [&](const Vec3& c) {
        const Vec3 w = toWorld(c);
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    for (const Arc& a : arcs_) {
        if (a.alpha <= 0) continue;
        const int step = std::max(1, a.open / 21);
        const float outX = cosDeg(static_cast<float>(a.rise)) * a.length, up = sinDeg(static_cast<float>(a.rise)) * a.length;
        Vec3 lastLow{}, lastHigh{};
        int strip = 0;
        for (int offset = 0; offset < a.open; offset += step) {
            const float angle = static_cast<float>((a.turn + offset) % 360);
            const Vec3 low{cosDeg(angle) * a.reach, -a.height, sinDeg(angle) * a.reach};
            const Vec3 high{low.x + cosDeg(angle) * outX, -(up + a.height), low.z + sinDeg(angle) * outX};
            if (strip > 0) {
                const int part = strip - 1;
                const float l = part == 0 ? 0.0f : part / 21.0f, r = (part + 1) / 21.0f;
                Quad q;
                q.tex = tex;
                q.abgr = wide_     ? packColor(255, 255, 255, a.alpha)
                         : portal4_ ? packColor(255, 255, 255, a.alpha)
                         : portal5_ ? packColor(255, 255, 170, a.alpha)
                         : pink_    ? packColor(255, 89, 182, a.alpha)
                                    : packColor(100, 100, 255, a.alpha);
                q.src = kSrcAlpha, q.dst = kOne;
                q.p[0] = place(lastHigh), q.u[0] = l, q.v[0] = 0;
                q.p[1] = place(high), q.u[1] = r, q.v[1] = 0;
                q.p[2] = place(lastLow), q.u[2] = l, q.v[2] = 1;
                q.p[3] = place(low), q.u[3] = r, q.v[3] = 1;
                out.add(q);
            }
            strip = std::min(strip + 1, 20);
            lastLow = low, lastHigh = high;
        }
    }
}

// ---- Soul Drain's spline particles ----------------------------------------------------------------------------------

void SplineDrain::launch(int start, float roll, const Vec3& to, float speed) {
    Particle p;
    p.start = start;
    p.roll = roll;
    p.speed = speed;
    const float radius = std::sqrt(to.x * to.x + to.z * to.z);
    if (radius > 0.0f) p.dir = {to.x / radius, 0.0f, to.z / radius};
    p.axis = {-p.dir.x, 0.0f, -p.dir.z};  // the heading's "ahead" the client turns the lift about
    p.slowing = 2.0f * -(2.0f / 60.0f);
    p.liftSlowing = 2.0f * -(-2.0f / 60.0f);
    for (Vec3& t : p.trail) t = Vec3{0.0f, -10.0f, 0.0f};
    parts_.push_back(p);
}

SplineDrain::SplineDrain(double born, const Vec3& to) : born_(born) {
    const float radius = std::sqrt(to.x * to.x + to.z * to.z);
    for (float roll : {-90.0f, 0.0f, 90.0f}) launch(0, roll, to, 2.0f * radius / 60.0f);  // the way in half its time
}

SplineDrain::SplineDrain(double born, std::uint32_t seed) : born_(born), fan_(true) {
    ClientRand rnd{seed};
    for (int tick = 0; tick <= 4; ++tick)
        for (float roll : {-90.0f, 0.0f, 90.0f}) {
            // (the client's arguments are drawn last first: z, then x)
            const float z = rnd.range(7) - 3.0f;
            const float x = rnd.range(7) - 3.0f;
            launch(tick, roll, Vec3{x, 0.0f, z}, 0.0f);
            Particle& p = parts_.back();
            const int r = rnd.range(81) + 160;
            const int b = rnd.range(81) + 160;
            p.color = {r / 255.0f, 1.0f, b / 255.0f};
            p.size = rnd.range(6) * 0.1f + 1.0f;
        }
}

void SplineDrain::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    const long last = fan_ ? 65 : 60;
    while (ticks_ < due && ticks_ < last) {
        for (Particle& p : parts_) {
            if (ticks_ < p.start || p.cnt >= 60) continue;
            ++p.cnt;
            p.lift += p.lifting;
            p.lifting += p.liftSlowing;
            p.fall += p.slowing;
            const float step = p.speed - p.fall;
            p.drift = {p.drift.x + p.dir.x * step, p.drift.y, p.drift.z + p.dir.z * step};
            // (0, lift, 0) turned about the heading's axis by the roll (Rodrigues; the axis is level)
            const float c = cosDeg(p.roll), s = sinDeg(p.roll);
            const Vec3 lifted{-p.axis.z * p.lift * s, p.lift * c, p.axis.x * p.lift * s};
            for (int i = 6; i > 0; --i) p.trail[i] = p.trail[i - 1];
            p.trail[0] = {p.drift.x + lifted.x, -10.0f + p.drift.y + lifted.y, p.drift.z + lifted.z};
        }
        ++ticks_;
    }
}

// ---- Fan beams (the bash bursts) -----------------------------------------------------------------------------------

namespace {
struct FanKind {
    bool wait;
    int brighten, fade, fadeAfter;
    struct Fan { int half, r, g, b; bool added; } fans[2];
};
const FanKind& fanKind(FanBeams::Kind k) {
    static const FanKind k0{true, 20, 15, 12, {{2, 0, 250, 250, true}, {5, 250, 0, 0, true}}};
    static const FanKind k4{true, 20, 15, 12, {{2, 0, 0, 250, true}, {5, 250, 250, 0, false}}};
    static const FanKind k5{true, 20, 15, 12, {{2, 50, 50, 50, true}, {5, 250, 250, 250, false}}};
    static const FanKind k2{false, 10, 3, 11, {{1, 0, 0, 250, true}, {2, 250, 250, 0, true}}};  // EF_BASH3D2
    static const FanKind k3{false, 6, 1, 11, {{2, 250, 250, 250, true}, {5, 250, 250, 250, false}}};  // EF_TRUESIGHT
    // EF_BASH3D6 (its fans draw over everything in the client; here depth-tested like the others)
    static const FanKind k6{false, 10, 3, 11, {{2, 0, 0, 255, true}, {5, 50, 50, 255, true}}};
    switch (k) {
        case FanBeams::Kind::Bash3D: return k0;
        case FanBeams::Kind::Bash3D3: return k4;
        case FanBeams::Kind::Bash3D2: return k2;
        case FanBeams::Kind::TrueSight: return k3;
        case FanBeams::Kind::Bash3D6: return k6;
        default: return k5;
    }
}
}  // namespace

FanBeams::FanBeams(Kind kind, double born, std::uint32_t seed, int setCount) : kind_(kind), born_(born) {
    ClientRand rnd{seed};
    const int sets = setCount > 0 ? setCount
                     : kind == Kind::Bash3D ? 5
                     : kind == Kind::Bash3D2 || kind == Kind::Bash3D6 ? 8
                     : kind == Kind::TrueSight ? 12 : 6;
    const int turn = kind == Kind::TrueSight ? 7 : 22;  // the slow kind's sets turn 7 degrees apart
    for (int set = 0; set < sets; ++set)
        for (int i = 0; i < 4; ++i) {
            Beam b;
            b.process = fanKind(kind).wait ? -24 : 0;
            b.angle = (i * 90 + set * turn) % 360;
            b.tip = rnd.range(360);
            beams_.push_back(b);
        }
}

bool FanBeams::finished(double now) const {
    if (now < born_) return false;
    if (ticks_ >= 200) return true;
    for (const Beam& b : beams_)
        if (b.process <= 10 || b.alpha > 0) return false;
    return true;
}

void FanBeams::advance(double now) {
    const FanKind& k = fanKind(kind_);
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 200) {
        for (Beam& b : beams_) {
            if (++b.process <= 0) continue;
            if (b.process <= 10) b.alpha += k.brighten;
            else if (b.process > k.fadeAfter) b.alpha = std::max(0, b.alpha - k.fade);
            b.length = k.wait ? b.length * 1.15f : b.length + 3.0f;
        }
        ++ticks_;
    }
}

void FanBeams::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    const FanKind& k = fanKind(kind_);
    const auto place = [&](const Vec3& c) {
        const Vec3 w = toWorld(c);
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    const Vec3 origin = place(Vec3{0.0f, -12.0f, 0.0f});
    for (const Beam& b : beams_) {
        if (b.alpha <= 0) continue;
        const float tc = cosDeg(static_cast<float>(b.tip)), ts = sinDeg(static_cast<float>(b.tip));
        const auto edge = [&](int angle) {
            const float across = cosDeg(static_cast<float>(angle)) * b.length;
            return place(Vec3{tc * across, ts * across - 12.0f, sinDeg(static_cast<float>(angle)) * b.length});
        };
        for (const FanKind::Fan& fan : k.fans) {
            const int left = (b.angle - fan.half + 360) % 360, right = (b.angle + fan.half) % 360;
            Quad q;
            q.tex = tex;
            q.abgr = packColor(fan.r, fan.g, fan.b, std::min(255, b.alpha));
            q.src = kSrcAlpha, q.dst = fan.added ? kOne : kInvSrcAlpha;
            // RenderTeiRect(edge left, edge right, origin, origin): one (0,1), two (1,1), three (1,0), four (0,0)
            q.p[0] = origin, q.u[0] = 0, q.v[0] = 0;
            q.p[1] = origin, q.u[1] = 1, q.v[1] = 0;
            q.p[2] = edge(left), q.u[2] = 0, q.v[2] = 1;
            q.p[3] = edge(right), q.u[3] = 1, q.v[3] = 1;
            out.add(q);
        }
    }
}

// ---- Chemical Protection's rays ------------------------------------------------------------------------------------

void ChemRays::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 300) {
        ++ticks_;
        if (ticks_ <= 10) alpha_ += 18;
        else if (ticks_ > 20) alpha_ = std::max(0, alpha_ - 15);
    }
}

void ChemRays::draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight,
                    const Vec3& camUp) const {
    if (!tex || alpha_ <= 0) return;
    const float len = 100.0f * kWorldPerUnit;
    const auto edge = [&](int angle) {
        const float x = cosDeg(static_cast<float>(angle % 360)) * len, y = sinDeg(static_cast<float>(angle % 360)) * len;
        return Vec3{base.x + camRight.x * x + camUp.x * y, base.y + camRight.y * x + camUp.y * y,
                    base.z + camRight.z * x + camUp.z * y};
    };
    for (int first : {30, 60})
        for (int i = 0; i < 4; ++i) {
            const int angle = i * 90 + first + 360;
            for (int wedge = 0; wedge < 2; ++wedge) {
                const int spread = wedge == 0 ? 3 : 5;
                Quad q;
                q.tex = tex;
                q.abgr = wedge == 0 ? packColor(255, 255, 255, alpha_ / 2) : packColor(130, 130, 255, std::min(255, alpha_));
                q.src = kSrcAlpha, q.dst = kOne;
                // RenderTeiRect(middle, edge-, edge+, middle): one (0,1), two (1,1), three (1,0), four (0,0)
                q.p[0] = base, q.u[0] = 0, q.v[0] = 0;
                q.p[1] = edge(angle + spread), q.u[1] = 1, q.v[1] = 0;
                q.p[2] = base, q.u[2] = 0, q.v[2] = 1;
                q.p[3] = edge(angle - spread), q.u[3] = 1, q.v[3] = 1;
                out.add(q);
            }
        }
}

// ---- Back Stab's sparks, Intimidate's / Mug's sprays ----------------------------------------------------------

TeiSparks::TeiSparks(double born, std::uint32_t seed) : born_(born), rnd_{seed} {
    for (int i = 0; i < 20 * 4; ++i) {
        Spark s;
        s.process = rnd_.range(10) - 40;
        s.size = rnd_.range(16) * 0.05f + 0.1f;
        s.speed = rnd_.range(50) * 0.01f + 0.75f;
        s.rise = rnd_.range(200) * 0.01f - 1.0f;
        s.at = Vec3{0.0f, -8.0f, 0.0f};
        sparks_.push_back(s);
    }
}

bool TeiSparks::finished(double now) const {
    if (now < born_) return false;
    if (ticks_ >= 300) return true;
    for (const Spark& s : sparks_)
        if (s.life) return false;
    return ticks_ > 20;
}

void TeiSparks::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 300) {
        for (Spark& s : sparks_) {
            if (!s.life || ++s.process <= 0) continue;
            s.turn = s.turn - 5 < 0 ? s.turn - 5 + 360 : s.turn - 5;
            if (s.process == 1) {
                int way = 180 + (rnd_.range(60) - 30);
                s.way = way >= 360 ? way - 360 : way < 0 ? way + 360 : way;
            } else if (s.process <= 10) {
                s.alpha += 15;
            } else if ((s.alpha -= 3) < 0) {
                s.alpha = 0, s.life = false;
            }
            s.at.y += s.rise;
            s.at.x += s.speed * cosDeg(static_cast<float>(s.way));
            s.at.z += s.speed * sinDeg(static_cast<float>(s.way));
        }
        ++ticks_;
    }
}

void TeiSparks::draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight,
                     const Vec3& camUp) const {
    if (!tex) return;
    for (const Spark& s : sparks_) {
        if (!s.life || s.alpha <= 0) continue;
        const Vec3 c = toWorld(s.at);
        const float r = s.size * kWorldPerUnit;
        Vec3 p[4];
        int angle = s.turn;
        for (int k = 0; k < 4; ++k) {
            if (k > 0) angle = angle + 90 < 360 ? angle + 90 : angle - 270;
            const float cx = r * cosDeg(static_cast<float>(angle)), cy = r * sinDeg(static_cast<float>(angle));
            p[k] = {base.x + c.x + camRight.x * cx + camUp.x * cy, base.y + c.y + camRight.y * cx + camUp.y * cy,
                    base.z + c.z + camRight.z * cx + camUp.z * cy};
        }
        Quad q;
        q.tex = tex;
        q.abgr = packColor(130, 130, 250, std::min(255, s.alpha));
        q.src = kSrcAlpha, q.dst = kOne;
        q.p[0] = p[0], q.u[0] = 0, q.v[0] = 0;
        q.p[1] = p[1], q.u[1] = 1, q.v[1] = 0;
        q.p[2] = p[3], q.u[2] = 0, q.v[2] = 1;
        q.p[3] = p[2], q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    }
}

Spray::Spray(Kind kind, double born, std::uint32_t seed) : kind_(kind), born_(born) {
    ClientRand rnd{seed};
    const int sets = kind == Kind::Intimidate ? 20 : kind == Kind::Disarm ? 4
                   : kind == Kind::Arms || kind == Kind::ArmsBlue ? 8 : 30;
    for (int set = 0; set < sets; ++set)
        for (int i = 0; i < 4; ++i) {
            Square q;
            q.set = set;
            q.process = kind == Kind::Intimidate ? -70 - rnd.range(30) : -18 - rnd.range(30);
            q.brighten = kind == Kind::Intimidate ? 15 : 25;
            q.direction = rnd.range(360), q.up = rnd.range(360), q.turn = rnd.range(360);
            q.spin = static_cast<float>(rnd.range(360));
            squares_.push_back(q);
        }
}

bool Spray::finished(double now) const {
    if (now < born_) return false;
    if (ticks_ >= 999) return true;
    for (const Square& q : squares_)
        if (q.process <= 25 || q.alpha > 0) return false;
    return true;
}

void Spray::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 999) {
        for (Square& q : squares_) {
            ++q.process;
            const bool flat = kind_ == Kind::Disarm || kind_ == Kind::Arms;
            if (q.process > 0) q.distance += flat || kind_ == Kind::ArmsBlue ? 1.0f : 1.5f;
            if (flat) q.turn = q.turn + 3 >= 360 ? q.turn + 3 - 360 : q.turn + 3;
            if (q.process > 0 && q.process <= 10) q.alpha += q.brighten;
            else if (q.process > 25) q.alpha = std::max(0, q.alpha - 7);
            q.spin += 5.0f;
            if (q.spin >= 360.0f) q.spin -= 360.0f;
        }
        ++ticks_;
    }
}

void Spray::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    const float size = 3.5f;
    drawSets(out, &tex, &size, 1, base);
}

void Spray::drawSets(QuadBatch& out, const Texture* const* texs, const float* sizes, int n, const Vec3& base) const {
    const std::uint32_t abgr0 = kind_ == Kind::Intimidate ? 0 : kind_ == Kind::ArmsBlue ? 2 : 1;
    for (const Square& q : squares_) {
        const Texture* tex = texs[q.set % n];
        const float size = sizes[q.set % n];
        if (!tex || q.alpha <= 0) continue;
        const float out1 = cosDeg(static_cast<float>(q.up)) * q.distance;
        const float lift = sinDeg(static_cast<float>(q.up)) * q.distance;
        const float across = out1 * cosDeg(static_cast<float>(q.direction));
        const float along = out1 * sinDeg(static_cast<float>(q.direction));
        const int spin = static_cast<int>(q.spin);
        Vec3 c[4];
        int angle = q.turn;
        for (int k = 0; k < 4; ++k) {
            if (k > 0) angle = angle + 90 < 360 ? angle + 90 : angle - 270;
            const float flat = size * cosDeg(static_cast<float>(angle));
            const Vec3 local{across + cosDeg(static_cast<float>(spin)) * flat, lift + size * sinDeg(static_cast<float>(angle)),
                             along + sinDeg(static_cast<float>(spin)) * flat};
            const Vec3 w = toWorld(local);
            c[k] = {base.x + w.x, base.y + w.y, base.z + w.z};
        }
        Quad sq;
        sq.tex = tex;
        const int a = std::min(255, q.alpha);
        sq.abgr = abgr0 == 0 ? packColor(100, 150, 255, a) : abgr0 == 2 ? packColor(5, 5, 255, a) : packColor(250, 250, 155, a);
        sq.src = kSrcAlpha, sq.dst = kOne;
        // one (0,1), two (1,1), three (1,0), four (0,0)
        sq.p[0] = c[3], sq.u[0] = 0, sq.v[0] = 0;
        sq.p[1] = c[2], sq.u[1] = 1, sq.v[1] = 0;
        sq.p[2] = c[0], sq.u[2] = 0, sq.v[2] = 1;
        sq.p[3] = c[1], sq.u[3] = 1, sq.v[3] = 1;
        out.add(sq);
    }
}

void Spray::drawFlat(QuadBatch& out, const Texture* const* tex, const float* sizes, int n, const Vec3& base,
                     const Vec3& camRight, const Vec3& camUp) const {
    for (const Square& q : squares_) {
        const Texture* t = tex[q.set % n];
        const float r = sizes[q.set % n] * kWorldPerUnit;
        if (!t || q.alpha <= 0) continue;
        const float out1 = cosDeg(static_cast<float>(q.up)) * q.distance;
        const Vec3 local{out1 * cosDeg(static_cast<float>(q.direction)), sinDeg(static_cast<float>(q.up)) * q.distance,
                         out1 * sinDeg(static_cast<float>(q.direction))};
        const Vec3 w = toWorld(local);
        const Vec3 c{base.x + w.x, base.y + w.y, base.z + w.z};
        const auto corner = [&](int angle) {
            const float cx = cosDeg(static_cast<float>(angle % 360)) * r, cy = -sinDeg(static_cast<float>(angle % 360)) * r;
            return Vec3{c.x + camRight.x * cx + camUp.x * cy, c.y + camRight.y * cx + camUp.y * cy, c.z + camRight.z * cx + camUp.z * cy};
        };
        Quad sq;
        sq.tex = t;
        sq.abgr = packColor(250, 100, 100, std::min(255, q.alpha));
        sq.src = kSrcAlpha, sq.dst = kOne;
        // one (turn) (0,1), two (+90) (1,1), three (+180) (1,0), four (+270) (0,0)
        sq.p[0] = corner(q.turn + 270), sq.u[0] = 0, sq.v[0] = 0;
        sq.p[1] = corner(q.turn + 180), sq.u[1] = 1, sq.v[1] = 0;
        sq.p[2] = corner(q.turn), sq.u[2] = 0, sq.v[2] = 1;
        sq.p[3] = corner(q.turn + 90), sq.u[3] = 1, sq.v[3] = 1;
        out.add(sq);
    }
}

// ---- Sage zones: the cast's spinning cross, the cells' flares and halos -------------------------------------------

SpinCross::SpinCross(double born, int duration, int level, bool slow)
    : born_(born), duration_(duration), level_(level), slow_(slow) {
    for (int i = 0; i < 4; ++i)
        rings_[i].rotStart = i * 90, rings_[i].distance = static_cast<float>(i + 1),
        rings_[i].riseAngle = level == 2 ? 70 : 80;
}

bool SpinCross::finished(double now) const {
    if (now < born_) return false;
    if (ticks_ >= duration_) return true;
    if (ticks_ <= 10) return false;
    for (const Ring& r : rings_)
        if (r.alphaB > 0) return false;
    return true;
}

void SpinCross::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < duration_) {
        for (int index = 0; index < 4; ++index) {
            Ring& r = rings_[index];
            ++r.process;
            r.rotStart += slow_ ? 3 : 5;
            if (r.rotStart >= 360) r.rotStart -= 360;
            r.distance += slow_ ? 0.1f : 0.3f;
            r.riseAngle = std::max(slow_ ? 30 : 40, r.riseAngle - 1);
            if (r.process > 10) r.alphaB = std::max(0, r.alphaB - (level_ == 2 ? 8 : 2));
            else r.alphaB += level_ == 1 ? 10 : 20;
            const int phase = (index * 90 + r.process) % 360;
            for (int s = 0; s < 21; ++s) {
                const float full = sinDeg(static_cast<float>(s * 9)) * (level_ == 2 ? 15.0f : 25.0f);
                r.height[s] = full * 0.15f * sinDeg(static_cast<float>(phase)) + full;
            }
        }
        ++ticks_;
    }
}

void SpinCross::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1) return;
    const Tint t = tintOf(0);
    for (const Ring& r : rings_)
        drawBand(out, tex, t, 360, r.rotStart, r.distance, r.riseAngle, r.height, r.alphaB, base);
}

GroundFlare::GroundFlare(double born, std::uint32_t seed) : born_(born) {
    ClientRand rnd{seed};
    turn_ = rnd.range(360);
    alpha_ = rnd.range(100);
}

void GroundFlare::advance(double now) {
    long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    if (due - ticks_ > 400) ticks_ = due - 400;
    while (ticks_ < due) {
        ++process_;
        radius_ += 0.04f;
        if (--lean_ < 10) lean_ = 10, alpha_ = 0;
        if (radius_ < 2.5f) {
            alpha_ += 20;
        } else {
            alpha_ -= 2;
            if (alpha_ < 1) alpha_ = 0, radius_ = 2.1399999f, lean_ = 74;  // faded: it starts again further in
        }
        const float ripple = sinDeg(static_cast<float>(process_ % 360));
        for (int e = 0; e < 21; ++e) height_[e] = sinDeg(static_cast<float>(e * 9)) * 15.0f * 0.3f * ripple + 15.0f;
        ++ticks_;
    }
}

void GroundFlare::draw(QuadBatch& out, const Texture* tex, const Vec3& base, int tint) const {
    if (!tex || ticks_ < 1 || alpha_ <= 0) return;
    drawBand(out, tex, tintOf(tint), 360, turn_, radius_, lean_, height_, std::min(alpha_, 255), base, 10);
}

GroundHalo::GroundHalo(double born, std::uint32_t seed, bool web, bool moon) : born_(born), web_(web), moon_(moon) {
    ClientRand rnd{seed};
    beat_ = rnd.range(360);
}

void GroundHalo::advance(double now) {
    long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    if (due - ticks_ > 400) ticks_ = due - 400;
    while (ticks_ < due) {
        beat_ += web_ ? 1 : 3;
        if (beat_ >= 360) beat_ -= 360;
        ++ticks_;
    }
}

void GroundHalo::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1) return;
    const float reach = web_ ? 12.0f : moon_ ? 10.0f : 7.0f;
    const float radius = reach * 0.8f + reach * 0.1f * (sinDeg(static_cast<float>(beat_)) + 1.0f);
    Vec3 c[4];
    for (int k = 0; k < 4; ++k) {
        const float a = static_cast<float>((k * 90 + (moon_ ? 225 : 0)) % 360);
        const Vec3 w = toWorld(Vec3{cosDeg(a) * radius, -2.0f, sinDeg(a) * radius});
        c[k] = {base.x + w.x, base.y + w.y, base.z + w.z};
    }
    // RenderSizedSquare: one (0,1), two (1,1), three (1,0), four (0,0)
    Quad q;
    q.tex = tex;
    q.abgr = moon_ ? packColor(55, 55, 255, 250) : packColor(255, 255, 255, 100);
    q.src = kSrcAlpha, q.dst = kOne;
    q.p[0] = c[3], q.u[0] = 0, q.v[0] = 0;
    q.p[1] = c[2], q.u[1] = 1, q.v[1] = 0;
    q.p[2] = c[0], q.u[2] = 0, q.v[2] = 1;
    q.p[3] = c[1], q.u[3] = 1, q.v[3] = 1;
    out.add(q);
}

// ---- Absorb Spirits' rings ------------------------------------------------------------------------------------------

AbsorbRings::AbsorbRings(double born, std::uint32_t seed, int shortHeight, int fadeAt, int tint)
    : born_(born), fadeAt_(fadeAt), tint_(tint) {
    ClientRand rnd{seed};
    rings_[0].rotStart = 0, rings_[0].maxHeight = 60, rings_[0].distance = 4.6f;
    rings_[1].rotStart = 180, rings_[1].maxHeight = 60, rings_[1].distance = 5.0f;
    const float sh = static_cast<float>(shortHeight);
    rings_[2].rotStart = rnd.range(360), rings_[2].maxHeight = sh, rings_[2].distance = 5.0f, rings_[2].riseAngle = 50;
    rings_[3].rotStart = rnd.range(360), rings_[3].maxHeight = sh, rings_[3].distance = 5.2f, rings_[3].riseAngle = 48;
}

void AbsorbRings::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 100) {
        for (int index = 0; index < 4; ++index) {
            Ring& r = rings_[index];
            const int process = ++r.process;
            if (process < fadeAt_) {
                if (process < 16) r.alphaB += 5;
            } else {
                r.alphaB = std::max(0, r.alphaB - 2);
            }
            const float swing = r.maxHeight * 0.25f, middle = r.maxHeight * 0.75f;
            for (int col = 0; col < 21; ++col) {
                const int phase = index < 2 ? col * 34 + process * (index == 0 ? 4 : 3) : (process + col * 17) * 2;
                float h = swing * sinDeg(static_cast<float>(phase % 360)) + middle;
                if (process <= 90) h *= sinDeg(static_cast<float>(process));
                r.height[col] = h;
            }
        }
        ++ticks_;
    }
}

void AbsorbRings::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1) return;
    const Tint t = tintOf(tint_);
    for (const Ring& r : rings_)
        drawBand(out, tex, t, 360, r.rotStart, r.distance, r.riseAngle, r.height, r.alphaB, base);
}

PortalCloud::PortalCloud(double born, bool red, std::uint32_t seed, bool ready) : born_(born), red_(red), ready_(ready) {
    ClientRand rnd{seed};
    static constexpr float kOut[3] = {4, 3, 2};
    for (int i = 0; i < 3; ++i) columns_[i].rotStart = rnd.range(360), columns_[i].maxHeight = 50, columns_[i].distance = kOut[i];
    const int lag = red ? 20 : 10;
    for (int i = 0; i < 3; ++i) {
        Band& b = ripple_[i];
        b.process = -lag * i, b.maxHeight = 6.001f, b.rotStart = 25 * i, b.riseAngle = 2 + i;
    }
}

void PortalCloud::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    const long life = ready_ ? 200 : 9999;
    while (ticks_ < due && ticks_ < life) {
        for (int i = 0; i < 3 && !ready_; ++i) {  // the columns (pulse kind 1)
            Band& c = columns_[i];
            const int process = ++c.process;
            c.rotStart += i + 8;
            if (c.rotStart >= 360) c.rotStart -= 360;
            if (process < 1400) {
                if (process < 16) c.alphaB += 5;
            } else {
                c.alphaB = std::max(0, c.alphaB - 2);
            }
            c.height = process <= 90 ? c.maxHeight * sinDeg(static_cast<float>(process)) : c.maxHeight;
        }
        if (ticks_ >= (ready_ ? 0 : 1))
            for (int i = 0; i < 3; ++i) {  // the ripple (the portal's from the next tick)
                Band& r = ripple_[i];
                if (!r.life) continue;
                ++r.process;
                if (i == 0) ++clock_;
                if (r.process <= 0) continue;
                if (red_) {  // close3
                    r.distance -= 0.25f;
                    if (r.distance < 7.0f) {
                        if (r.distance < 0.0f) r.distance = 0.0f;
                        r.alphaB -= 7;
                        if (r.alphaB < 0) {
                            r.alphaB = 0;
                            if (clock_ > 1400) r.life = false;
                            else r.process = 0, r.distance = 14.0f;
                        }
                    }
                    if (r.process < 20) r.alphaB = std::min(240, r.alphaB + 12);
                } else {  // spread, pace 0
                    r.distance += 0.5f;
                    if (r.distance > 7.0f) {
                        r.alphaB -= 15;
                        if (r.alphaB < 0) {
                            r.alphaB = 0;
                            if (ready_ && clock_ > 120) r.life = false;  // pace 1: once
                            else r.process = 0, r.distance = 0.0f;
                        }
                    }
                    if (r.process < 10) r.alphaB = std::min(240, r.alphaB + 24);
                }
                r.height = r.process <= 10 ? r.maxHeight * sinDeg(static_cast<float>(r.process * 9)) : r.maxHeight;
            }
        ++ticks_;
    }
}

void PortalCloud::draw(QuadBatch& out, const Texture* column, const Texture* ripple, const Vec3& base) const {
    if (ticks_ < 1) return;
    const Tint t = tintOf(ready_ ? 5 : red_ ? 10 : 4);
    float h[21];
    if (column && !ready_)
        for (const Band& c : columns_) {
            std::fill(std::begin(h), std::end(h), c.height);
            drawBand(out, column, t, 360, c.rotStart, c.distance, c.riseAngle, h, c.alphaB, base);
        }
    if (ripple)
        for (const Band& r : ripple_) {
            if (!r.life || r.process <= 0) continue;
            std::fill(std::begin(h), std::end(h), r.height);
            drawBand(out, ripple, t, 360, r.rotStart, r.distance, r.riseAngle, h, r.alphaB, base);
        }
}

PulseBands::PulseBands(int id, double born, std::uint32_t seed, bool second) : born_(born) {
    ClientRand rnd{seed};
    const auto set = [&](int i, int rot, float h, float d, int rise, int alphaT, int kind = 0) {
        bands_[i].rotStart = rot, bands_[i].maxHeight = h, bands_[i].distance = d, bands_[i].riseAngle = rise;
        bands_[i].alphaT = alphaT, bands_[i].kind = kind;
    };
    switch (id) {
        case 325:
            if (!second) {  // ringBands(18, 40)
                tint_ = 9, texture_ = "ring_white.tga", count_ = 4;
                set(0, 0, 60, 4.6f, 90, 40), set(1, 180, 60, 5.0f, 90, 40);
                set(2, rnd.range(360), 18, 5.0f, 50, 40);
                set(3, rnd.range(360), 18, 5.2f, 48, 40);
            } else {
                tint_ = 9, texture_ = "alpha_down.tga", count_ = 4, start_ = 1;
                set(0, 0, 90, 4.2f, 90, 40), set(1, 90, 90, 4.3f, 90, 40);
                set(2, rnd.range(360), 10, 5.3f, 46, 30);
                set(3, rnd.range(360), 10, 5.4f, 44, 30);
            }
            break;
        case 314:
            tint_ = 4, texture_ = "ring_purple.tga", count_ = 4, life_ = 200;
            set(0, 270, 180, 1.8f, 90, 58), set(1, 180, 70, 2.0f, 88, 60);
            set(2, 90, 45, 2.2f, 86, 60), set(3, 0, 20, 2.4f, 84, 60);
            break;
        case 344: {
            tint_ = 4, texture_ = "ring_blue.tga", count_ = 4;
            static constexpr float kB[4][3] = {{30, 3.7f, 90}, {30, 3.4f, 90}, {4, 3.6f, 10}, {4, 3.7f, 5}};
            for (int i = 0; i < 4; ++i) set(i, rnd.range(360), kB[i][0], kB[i][1], static_cast<int>(kB[i][2]), 1400, 2);
            break;
        }
        default:  // 884
            tint_ = 16, texture_ = "white02.bmp", count_ = 3, life_ = 500;
            set(0, rnd.range(360), 74, 1.3f, 90, 3080);
            set(1, rnd.range(360), 77, 1.0f, 90, 3080);
            set(2, rnd.range(360), 80, 0.7f, 90, 3080);
            break;
    }
}

void PulseBands::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < life_) {
        if (ticks_ >= start_)
            for (int index = 0; index < count_; ++index) {
                Band& r = bands_[index];
                const int process = ++r.process;
                const bool portal = r.kind == 2;
                if (portal) {
                    r.rotStart += index < 2 ? index + 4 : index + 2;
                    if (r.rotStart >= 360) r.rotStart -= 360;
                }
                if (process < r.alphaT) {
                    if (process < 16) r.alphaB += portal ? 3 : 5;
                } else {
                    r.alphaB = std::max(0, r.alphaB - 2);
                }
                if (portal) {
                    const float h = process <= 45 ? r.maxHeight * sinDeg(static_cast<float>(process * 4)) : 0.0f;
                    for (float& v : r.height) v = h;
                    continue;
                }
                const float swing = r.maxHeight * 0.25f, middle = r.maxHeight * 0.75f;
                for (int col = 0; col < 21; ++col) {
                    const int phase = index < 2 ? col * 34 + process * (index == 0 ? 4 : 3) : (process + col * 17) * 2;
                    float h = swing * sinDeg(static_cast<float>(phase % 360)) + middle;
                    if (process <= 90) h *= sinDeg(static_cast<float>(process));
                    r.height[col] = h;
                }
            }
        ++ticks_;
    }
}

void PulseBands::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ <= start_) return;
    const Tint t = tintOf(tint_);
    for (int i = 0; i < count_; ++i) {
        const Band& r = bands_[i];
        drawBand(out, tex, t, 360, r.rotStart, r.distance, r.riseAngle, r.height, r.alphaB, base);
    }
}

// ---- Grand Cross ----------------------------------------------------------------------------------------------------

GrandCross::GrandCross(double born, bool dark) : born_(born), dark_(dark) {
    static constexpr int kWalls[4][3] = {{180, 23, 23}, {90, 23, -23}, {0, -23, -23}, {270, -23, 23}};
    for (int i = 0; i < 4; ++i)
        walls_[i].rotStart = kWalls[i][0], walls_[i].x = static_cast<float>(kWalls[i][1]),
        walls_[i].z = static_cast<float>(kWalls[i][2]), walls_[i].side = i;
    bars_[1].turn = 90;
}

void GrandCross::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 200) {
        for (Wall& w : walls_) {
            if (!w.life) continue;
            ++w.process;
            w.distance -= 0.01f;
            if (w.process >= 10) {
                if (--w.alphaB <= 0) w.life = false;
            } else {
                w.alphaB += 10;
            }
            w.height = 120.0f * sinDeg(static_cast<float>(w.process % 360));
        }
        for (Bar& b : bars_) {
            if (!b.life) continue;
            const int process = ++b.process;
            if (process < 10) {
                b.alpha += 9;
            } else if (--b.alpha < 1) {
                b.life = false;
            }
            b.wide += 0.005f, b.lng += 0.005f;
            b.up = sinDeg(static_cast<float>(process % 360)) * 60.0f;
        }
        ++ticks_;
    }
}

void GrandCross::draw(QuadBatch& out, const Texture* wallTex, const Texture* crossTex, const Vec3& wallsAt,
                      const Vec3& crossAt) const {
    const auto place = [](const Vec3& base, const Vec3& c) {
        const Vec3 w = toWorld(c);
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    if (wallTex)
        for (const Wall& w : walls_) {
            if (!w.life || w.alphaB <= 0) continue;
            // nine edges 10 degrees apart round its quarter, upright, the wall moved by its offset
            Vec3 prevFoot{}, prevHead{};
            for (int part = -1, count = 0; count < 90; count += 10) {
                const float angle = static_cast<float>((w.rotStart + count) % 360);
                const Vec3 foot{cosDeg(angle) * w.distance + w.x, 0.0f, sinDeg(angle) * w.distance + w.z};
                const Vec3 head{foot.x, -w.height, foot.z};
                if (part >= 0) {
                    Quad q;
                    q.tex = wallTex;
                    q.abgr = dark_ ? packColor(50, 50, 50, std::min(255, w.alphaB))
                                   : packColor(255, 175, 175, std::min(255, w.alphaB));
                    q.src = kSrcAlpha, q.dst = dark_ ? kInvSrcAlpha : kOne;
                    const float l = part == 0 ? 0.0f : part / 21.0f, r = (part + 1) / 21.0f;
                    q.p[0] = place(wallsAt, prevHead), q.u[0] = l, q.v[0] = 0;
                    q.p[1] = place(wallsAt, head), q.u[1] = r, q.v[1] = 0;
                    q.p[2] = place(wallsAt, prevFoot), q.u[2] = l, q.v[2] = 1;
                    q.p[3] = place(wallsAt, foot), q.u[3] = r, q.v[3] = 1;
                    out.add(q);
                }
                ++part;
                prevFoot = foot, prevHead = head;
            }
        }
    if (crossTex)
        for (const Bar& b : bars_) {
            if (!b.life || b.alpha <= 0) continue;
            const float cs = cosDeg(static_cast<float>(b.turn)), sn = sinDeg(static_cast<float>(b.turn));
            const auto corner = [&](float x, float z, float up) {
                return place(crossAt, Vec3{cs * x - sn * z, -1.0f - up, sn * x + cs * z});
            };
            const Vec3 one = corner(b.lng, -b.wide, 0), two = corner(-b.lng, -b.wide, 0);
            const Vec3 three = corner(b.lng, b.wide, 0), four = corner(-b.lng, b.wide, 0);
            const Vec3 upOne = corner(b.lng, -b.wide, b.up), upTwo = corner(-b.lng, -b.wide, b.up);
            const Vec3 upThree = corner(b.lng, b.wide, b.up), upFour = corner(-b.lng, b.wide, b.up);
            // RenderTeiRect(one, two, three, four): one / two along the bottom, four / three along the top
            const auto rect = [&](const Vec3& p1, const Vec3& p2, const Vec3& p3, const Vec3& p4, int alpha, bool added) {
                Quad q;
                q.tex = crossTex;
                q.abgr = packColor(255, 255, 255, std::clamp(alpha, 0, 255));
                q.src = kSrcAlpha, q.dst = added ? kOne : kInvSrcAlpha;
                q.p[0] = p4, q.u[0] = 0, q.v[0] = 0;
                q.p[1] = p3, q.u[1] = 1, q.v[1] = 0;
                q.p[2] = p1, q.u[2] = 0, q.v[2] = 1;
                q.p[3] = p2, q.u[3] = 1, q.v[3] = 1;
                out.add(q);
            };
            rect(three, one, upOne, upThree, b.alpha, false);
            rect(one, two, upTwo, upOne, b.alpha, false);
            rect(two, four, upFour, upTwo, b.alpha, false);
            rect(four, three, upThree, upFour, b.alpha, false);
            const int half = b.alpha / 2;
            rect(three, one, two, four, half, true);
            rect(four, two, one, three, half, true);
        }
}

// ---- Four rings (Defender, Reflect Shield) ------------------------------------------------------------------------

QuadRings::QuadRings(double born) : born_(born) {
    static constexpr float kBands[4][3] = {{40, 180, 8}, {39, 270, 7.9f}, {38, 0, 7.8f}, {37, 90, 7.7f}};
    for (int i = 0; i < 4; ++i)
        rings_[i].maxHeight = kBands[i][0], rings_[i].rotStart = static_cast<int>(kBands[i][1]),
        rings_[i].distance = kBands[i][2];
}

void QuadRings::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 200) {
        for (int index = 0; index < 4; ++index) {
            Ring& r = rings_[index];
            ++r.process;
            r.rotStart += index % 2 == 0 ? 1 : 2;
            if (r.rotStart >= 360) r.rotStart -= 360;
            if (r.process < 200 - 20) {
                if (r.process < 100) r.alphaB = std::min(80, r.alphaB + 1);
            } else {
                r.alphaB = std::max(0, r.alphaB - 5);
            }
            const int wave = index * 45 < 90 ? r.process + index * 90 : (r.process + index * 45) * 2;
            for (int s = 0; s < 21; ++s) {
                const float high = r.maxHeight * sinDeg(static_cast<float>(s * 9));
                r.height[s] = high * 0.3f * sinDeg(static_cast<float>(wave % 360)) + high;
            }
        }
        ++ticks_;
    }
}

void QuadRings::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1) return;
    const Tint t = tintOf(0);
    for (const Ring& r : rings_)
        drawBand(out, tex, t, 360, r.rotStart, r.distance, 90, r.height, r.alphaB, base);
}

// ---- Heal ---------------------------------------------------------------------------------------------------------

HealBurst::HealBurst(bool strong, double born, std::uint32_t seed, bool ringBubbles)
    : strong_(strong), ringBubbles_(ringBubbles), born_(born), rnd_{seed} {
    if (!strong) {  // EF_HEAL: two green columns of alpha_down.tga, 40 tall, fading from their 60th tick
        tint_ = 9;
        for (int i = 0; i < 2; ++i) {
            Column& c = cols_[i];
            c.rotStart = rnd_.range(360), c.maxHeight = 40.0f, c.distance = i == 0 ? 4.6f : 4.8f, c.fadeAt = 60;
        }
    } else {  // EF_HEAL3: two white ones, 40 to 59 tall and a little wider, fading from their 30th
        tint_ = 5;
        Column& a = cols_[0];
        a.rotStart = rnd_.range(360);
        a.maxHeight = static_cast<float>(rnd_.range(20) + 40);
        a.distance = 4.5f + static_cast<float>(rnd_.range(100)) * 0.005f;
        a.fadeAt = 30;
        Column& b = cols_[1];
        b.rotStart = rnd_.range(360), b.maxHeight = a.maxHeight, b.distance = a.distance + 0.2f, b.fadeAt = 30;
    }
}

void HealBurst::tick() {
    const int t = ticks_++;
    if (t >= kLife) return;
    // the columns pulse: their heights swing round them (the first's wave at 4 degrees a tick, the second's at 3),
    // rising from nothing over 90 ticks; brighter 5 a tick for 15 ticks, fading 2 a tick from their fade tick
    for (int index = 0; index < 2; ++index) {
        Column& c = cols_[index];
        const int process = ++c.process;
        if (process < c.fadeAt) {
            if (process < 16) c.alphaB += 5;
        } else {
            c.alphaB = std::max(0, c.alphaB - 2);
        }
        const float swing = c.maxHeight * 0.25f, middle = c.maxHeight * 0.75f;
        for (int col = 0; col < kSamples; ++col) {
            const int phase = col * 34 + process * (index == 0 ? 4 : 3);
            float h = swing * sinDeg(static_cast<float>(phase % 360)) + middle;
            if (process <= 90) h *= sinDeg(static_cast<float>(process));
            c.height[col] = h;
        }
    }
    // bubbles: every 6 ticks (for 50, the stronger kind's 25) four rise off the ground about the feet
    for (Wave& w : waves_)
        for (int i = 0; i < 4; ++i) {
            Bubble& b = w.b[i];
            if (!b.there) continue;
            ++b.process;
            b.turn -= 5;
            if (b.turn < 0) b.turn += 360;
            if (b.process == 1) {
                rnd_.range(360);  // a heading the client picks and does not use here
            } else if (b.process <= 10) {
                b.alpha += 15;
            } else {
                if (strong_ || ringBubbles_) {  // each flashes at its own two ticks
                    const int flash = 36 - 7 * i;
                    b.flash = b.process == flash - 1 || b.process == flash;
                }
                b.alpha -= 3;
                if (b.alpha < 0) b.alpha = 0, b.there = false;
            }
            b.y -= b.rise;
        }
    if (t > 0 && t <= (strong_ ? 25 : 50) && t % 6 == 0) {
        Wave w;
        for (int i = 0; i < 4; ++i) {
            Bubble& b = w.b[i];
            b.size = static_cast<float>(rnd_.range(10)) * 0.1f + 2.0f;
            b.x = static_cast<float>(rnd_.range(13)) - 6.0f;
            b.z = static_cast<float>(rnd_.range(13)) - 6.0f;
            b.rise = static_cast<float>(rnd_.range(40)) * 0.01f + (strong_ || ringBubbles_ ? 0.4f : 0.3f);
        }
        waves_.push_back(w);
    }
}

void HealBurst::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ <= kLife) tick();
}

bool HealBurst::finished(double now) const { return (now - born_) / kTickSec > kLife + 1; }

void HealBurst::draw(QuadBatch& out, const Texture* column, const Texture* bubble, const Texture* flash,
                     const Vec3& base, const Vec3& camRight, const Vec3& camUp) const {
    if (ticks_ > kLife) return;
    if (column && !ringBubbles_) {
        const Tint t = tintOf(tint_);
        for (const Column& c : cols_)
            drawBand(out, column, t, 360, c.rotStart, c.distance, 90, c.height, c.alphaB, base);
    }
    for (const Wave& w : waves_)
        for (const Bubble& b : w.b) {
            const Texture* tex = b.flash ? flash : bubble;
            if (!b.there || b.alpha <= 0 || !tex) continue;
            // a square facing the camera, turned by its turn; its corners in the client's mirrored order
            const Vec3 at = toWorld(Vec3{b.x, b.y, b.z});
            const Vec3 c{base.x + at.x, base.y + at.y, base.z + at.z};
            const float r = b.size * kWorldPerUnit;
            Vec3 k[4];
            for (int i = 0; i < 4; ++i) {
                const float a = static_cast<float>(b.turn + 90 * i);
                const float ca = cosDeg(a) * r, sa = sinDeg(a) * r;
                k[i] = {c.x + camRight.x * ca + camUp.x * sa, c.y + camRight.y * ca + camUp.y * sa,
                        c.z + camRight.z * ca + camUp.z * sa};
            }
            const Vec3 one = k[1], two = k[0], three = k[3], four = k[2];
            Quad q;
            q.tex = tex;
            q.abgr = packColor(220, 250, 220, b.alpha);
            q.src = kSrcAlpha, q.dst = kOne;
            q.p[0] = one, q.u[0] = 0, q.v[0] = 1;
            q.p[1] = two, q.u[1] = 1, q.v[1] = 1;
            q.p[2] = four, q.u[2] = 0, q.v[2] = 0;
            q.p[3] = three, q.u[3] = 1, q.v[3] = 0;
            out.add(q);
        }
}

// ---- Increase Agility ---------------------------------------------------------------------------------------------

void AgiStreaks::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ <= kLife + kStreak + 2) {
        const int t = ticks_++;
        for (Streak& s : streaks_) {
            if (s.tick > kStreak) continue;
            s.speed += s.accel;
            s.risen += s.speed;
            if (s.tick == kStreak - 20) s.alphaSpeed = -s.alpha / 20.0f;
            s.alpha = std::clamp(s.alpha + s.alphaSpeed, 0.0f, s.maxAlpha);
            ++s.tick;
        }
        if (t < kLife && (t & 1) == 0) {
            Streak s;
            if (dance_ != 0) {  // Dance.js: turn, out, width, colour
                const int turn = rnd_.range(360);
                const float out = static_cast<float>(rnd_.range(7) + 3);
                s.startX = sinDeg(static_cast<float>(turn)) * out;
                s.startZ = cosDeg(static_cast<float>(turn)) * out;
                s.risen = 5.0f, s.speed = 0.0f, s.accel = 0.015f;
                s.width = static_cast<float>(rnd_.range(60) + 30) / 10.0f;
                s.alphaSpeed = 200.0f / 20.0f;
                const int c = rnd_.range(256);
                if (dance_ == 1) s.g = c, s.b = c;
                else s.r = c, s.g = c;
                streaks_.push_back(s);
                continue;
            }
            const int turn = rnd_.range(360);
            const float out = static_cast<float>(rnd_.range(7) + 2);
            // (0, 0, out) turned about up: row 2 of a Y turn
            s.startX = sinDeg(static_cast<float>(turn)) * out;
            s.startZ = cosDeg(static_cast<float>(turn)) * out;
            s.speed = static_cast<float>(rnd_.range(50) + (quick_ ? 40 : 20)) / 100.0f;
            if (quick_) {
                s.width = static_cast<float>(rnd_.range(100) + 40) / 10.0f;
                s.thick = rnd_.range(6) * 0.05f + 0.1f;
                s.maxAlpha = 60.0f, s.alphaSpeed = 60.0f / 20.0f;
            } else if (agiUp_) {
                s.width = static_cast<float>(rnd_.range(100) + 20) / 10.0f;
                s.thick = rnd_.range(4) * 0.1f + 0.1f;
                s.maxAlpha = 60.0f, s.alphaSpeed = 60.0f / 20.0f;
            } else {
                s.width = static_cast<float>(rnd_.range(60) + 30) / 10.0f;
                s.alphaSpeed = 200.0f / 20.0f;
            }
            streaks_.push_back(s);
        }
    }
}

void AgiStreaks::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    for (const Streak& s : streaks_) {
        if (s.tick < 1 || s.tick > kStreak || s.alpha <= 0.0f) continue;
        const float h = s.thick;
        // turned a quarter about x: (x, y, z) -> (x, -z, y); its place s.risen up
        const auto at = [&](float x, float y, float z) {
            const Vec3 w = toWorld(Vec3{s.startX + x, -s.risen - z, s.startZ + y});
            return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
        };
        const float w = s.width;
        const Vec3 planes[2][4] = {{at(-h, 0, w), at(-h, 0, -w), at(h, 0, w), at(h, 0, -w)},
                                   {at(0, -h, w), at(0, -h, -w), at(0, h, w), at(0, h, -w)}};
        for (const auto& p : planes) {
            Quad q;
            q.tex = tex;
            q.abgr = packColor(s.r, s.g, s.b, static_cast<int>(s.alpha));
            q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
            // (one 0,1) (two 1,1) (three 0,0) / (four 1,0) (three) (two)
            q.p[0] = p[0], q.u[0] = 0, q.v[0] = 1;
            q.p[1] = p[1], q.u[1] = 1, q.v[1] = 1;
            q.p[2] = p[2], q.u[2] = 0, q.v[2] = 0;
            q.p[3] = p[3], q.u[3] = 1, q.v[3] = 0;
            out.add(q);
        }
    }
}

// ---- Melee hit ----------------------------------------------------------------------------------------------------

MeleeHit::MeleeHit(double born, std::uint32_t seed, int facing, Kind kind)
    : kind_(kind), born_(born), rnd_{seed}, facing_(facing) {
    if (kind == Kind::Hit4) {
        bandDur_ = 15, inner_ = 0.5f, outer_ = 4.0f, height_ = 0.0f, growth_ = 0.25f, faster_ = 0.15f;
        sparkCount_ = 5;
    } else if (kind == Kind::Hit3) {
        bandDur_ = 15, inner_ = 1.5f, outer_ = 1.5f, height_ = 0.0f, growth_ = 0.5f, faster_ = 0.2f;
        second_ = true, inner2_ = 1.5f, outer2_ = 4.0f, growth2_ = 0.25f, faster2_ = 0.2f;
        sparkCount_ = 8;
    } else if (kind == Kind::SonicBlow) {
        bandDur_ = 12, inner_ = 4.0f, outer_ = 7.0f, height_ = 3.5f, rise_ = 0.4f;
        sparkCount_ = 0;
    }
    // the band: turned -90 about x (lying along the way), then `facing` about up; 10 up
    riseAccel_ = -(rise_ / static_cast<float>(bandDur_)) * 0.5f;
    const float cy = cosDeg(static_cast<float>(facing)), sy = sinDeg(static_cast<float>(facing));
    const float t[3][3] = {{cy, 0, -sy}, {-sy, 0, -cy}, {0, 1, 0}};
    std::copy(&t[0][0], &t[0][0] + 9, &turn_[0][0]);
    bandAt_ = {0, -10, 0};
    if (kind == Kind::SonicBlow) {
        const int across = rnd_.range(10), up = rnd_.range(20);
        rnd_.range(1);
        // its lift, and 2 on along the way: (0, -2, 0) turned
        bandAt_ = {static_cast<float>((across + 1) / 4) - 2.0f * turn_[1][0],
                   static_cast<float>((up + 1) / 2 - 11) - 2.0f * turn_[1][1], -2.0f * turn_[1][2]};
    }
    for (int k = 0; k < sparkCount_; ++k) {
        Spark& s = sparks_[k];
        s.falls = (kind == Kind::Hit1 || kind == Kind::Dark) && k >= 2;
        // aim: a heading up to 40 either side of the way (the falling ones: of behind), a pitch up to 50 up or down,
        // 4 to 7 out (the client's order of random numbers)
        const int heading = rnd_.range(80) + (s.falls ? facing + 140 : facing - 40);
        const int pitch = rnd_.range(100) - 50;
        const int out = rnd_.range(4) + 4;
        // Y(heading) then X(pitch): row 2 = (cp sy, -sp, cp cy)
        const float hy = static_cast<float>(heading), pp = static_cast<float>(pitch);
        const float r2[3] = {cosDeg(pp) * sinDeg(hy), -sinDeg(pp), cosDeg(pp) * cosDeg(hy)};
        s.offset = {r2[0] * out, r2[1] * out - 10.0f, r2[2] * out};
        if (s.falls) {
            s.duration = rnd_.range(24) + 6;
            s.speed = static_cast<float>(rnd_.range(90) + 60) / 100.0f;
            s.lift = -static_cast<float>(rnd_.range(90) + 30) / 100.0f;
            s.pull = -(s.lift / s.duration) * 2.0f;
            // it flies level: its turn is the heading's alone
            s.row[0] = sinDeg(hy), s.row[1] = 0, s.row[2] = cosDeg(hy);
        } else {
            s.speed = kind == Kind::Hit3 ? static_cast<float>(rnd_.range(120) + 80) / 100.0f
                                         : static_cast<float>(rnd_.range(90) + 60) / 100.0f;
            s.duration = rnd_.range(24) + 6;
            std::copy(r2, r2 + 3, s.row);
        }
        s.size = static_cast<float>(rnd_.range(100) + 60) / 100.0f;
        if (kind == Kind::Hit4 || kind == Kind::Hit3) s.shrinking = -s.size / s.duration;  // shrink to nothing
        s.slowing = -(s.speed / s.duration) / 2.0f;
        s.fading = -s.alpha / s.duration;  // fades out all its time
        for (Vec3& p : s.trail) p = s.offset;
    }
}

void MeleeHit::tick() {
    const int t = ticks_++;
    // the band
    if (t < bandDur_) {
        rise_ += riseAccel_;
        growth_ += faster_;
        if (second_) growth2_ += faster2_, height2_ += growth2_;
        // (0, -rise, 0) turned: along the way
        bandAt_ = {bandAt_.x - rise_ * turn_[1][0], bandAt_.y - rise_ * turn_[1][1], bandAt_.z - rise_ * turn_[1][2]};
        height_ += growth_;
        const int fadeFor = kind_ == Kind::SonicBlow ? 6 : 5;  // its last ticks
        if (t == bandDur_ - fadeFor) bandFade_ = -bandAlpha_ / static_cast<float>(fadeFor);
        bandAlpha_ = std::clamp(bandAlpha_ + bandFade_, 0.0f, 254.0f);
    }
    for (int k = 0; k < sparkCount_; ++k) {
        Spark& s = sparks_[k];
        if (s.tick > s.duration) {
            ++s.tick;
            continue;
        }
        s.speed += s.slowing;
        if (s.falls) s.lift += s.pull;
        s.flown.x += s.speed * s.row[0];
        s.flown.y += s.falls ? s.lift : s.speed * s.row[1];
        s.flown.z += s.speed * s.row[2];
        Vec3 p{s.offset.x + s.flown.x, s.offset.y + s.flown.y, s.offset.z + s.flown.z};
        // a falling one bounces off the ground (down is +y), a third as fast again
        if (s.falls && s.lift > 0 && p.y > 0.0f) s.lift /= -1.5f;
        s.size = std::max(0.0f, s.size + s.shrinking);
        s.alpha = std::max(0.0f, s.alpha + s.fading);
        s.trail[2] = s.trail[1], s.trail[1] = s.trail[0], s.trail[0] = p;
        ++s.tick;
    }
}

void MeleeHit::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ <= 32) tick();
}

void MeleeHit::drawBand(QuadBatch& out, const Texture* ring, const Vec3& base) const {
    if (!ring || ticks_ < 1 || ticks_ > bandDur_ || bandAlpha_ <= 0) return;
    drawCone(out, ring, base, inner_, outer_, height_);
    if (second_) drawCone(out, ring, base, inner2_, outer2_, height2_);
}

void MeleeHit::drawCone(QuadBatch& out, const Texture* ring, const Vec3& base, float inner, float outer,
                        float height) const {
    const auto point = [&](float x, float y, float z) {
        const Vec3 c{x * turn_[0][0] + y * turn_[1][0] + z * turn_[2][0] + bandAt_.x,
                     x * turn_[0][1] + y * turn_[1][1] + z * turn_[2][1] + bandAt_.y,
                     x * turn_[0][2] + y * turn_[1][2] + z * turn_[2][2] + bandAt_.z};
        const Vec3 w = toWorld(c);
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    float u = 0.0f;
    for (int a = 0; a <= 360 - 36; a += 36) {
        const float a0 = static_cast<float>(a), a1 = static_cast<float>(a + 36);
        const float across = u + 0.25f;
        Quad q;
        q.tex = ring;
        q.abgr = packColor(255, 255, 255, static_cast<int>(bandAlpha_));
        q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
        q.p[0] = point(inner * cosDeg(a0), 0, inner * sinDeg(a0)), q.u[0] = u, q.v[0] = 1;
        q.p[1] = point(inner * cosDeg(a1), 0, inner * sinDeg(a1)), q.u[1] = across, q.v[1] = 1;
        q.p[2] = point(outer * cosDeg(a0), -height, outer * sinDeg(a0)), q.u[2] = u, q.v[2] = 0;
        q.p[3] = point(outer * cosDeg(a1), -height, outer * sinDeg(a1)), q.u[3] = across, q.v[3] = 0;
        out.add(q);
        u = across >= 1.0f ? 0.0f : across;
    }
}

// ---- Critical hit burst -------------------------------------------------------------------------------------------

ScreenBurst::ScreenBurst(double born, std::uint32_t seed) : born_(born), rnd_{seed} {
    for (int i = 0; i < 8; ++i) {
        Spark& s = sparks_[i];
        const float degree = static_cast<float>(i * 45);
        s.duration = rnd_.range(20) + 10;
        s.heading = degree - 15.0f + static_cast<float>(rnd_.range(30));
        s.speed = static_cast<float>(rnd_.range(45) + 5) / 10.0f;
        s.accel = -(s.speed / s.duration) * 0.5f;
        s.width = static_cast<float>(rnd_.range(15) + 5);
        s.height = static_cast<float>(rnd_.range(20) + 20);
        s.widthSpeed = -s.width / s.duration;
        const float spread = static_cast<float>(rnd_.range(5));
        s.startX = sinDeg(degree) * spread;
        s.startY = cosDeg(degree) * -spread - 20.0f;
    }
}

void ScreenBurst::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ <= 32) {
        ++ticks_;
        for (Spark& s : sparks_) {
            if (s.tick > s.duration) continue;
            s.speed += s.accel;
            s.heightSpeed += 0.25f;
            s.width += s.widthSpeed;
            s.height += s.heightSpeed;
            s.movedX += sinDeg(static_cast<float>(static_cast<int>(s.heading))) * s.speed;
            s.movedY -= cosDeg(static_cast<float>(static_cast<int>(s.heading))) * s.speed;
            s.alpha = std::min(254.0f, s.alpha + 254.0f * 0.125f);
            ++s.tick;
        }
    }
}

void ScreenBurst::draw(QuadBatch& out, const Texture* const lens[2], const Vec3& base, const Vec3& camRight,
                       const Vec3& camUp, float k) const {
    for (int i = 0; i < 8; ++i) {
        const Spark& s = sparks_[i];
        const Texture* tex = lens[i % 2];
        if (!tex || s.tick < 1 || s.tick > s.duration || s.width <= 0.0f) continue;
        // standing on its place, along its roll (= its heading): from 0 to -2 x height
        const float sn = sinDeg(static_cast<float>(static_cast<int>(s.heading)));
        const float cs = cosDeg(static_cast<float>(static_cast<int>(s.heading)));
        const float x = s.startX + s.movedX, y = s.startY + s.movedY, w = s.width, head = -2.0f * s.height;
        const auto at = [&](float px, float py) {  // screen px from the character's place -> world
            const float sx = (x + px) * k, sy = -(y + py) * k;
            return Vec3{base.x + camRight.x * sx + camUp.x * sy, base.y + camRight.y * sx + camUp.y * sy,
                        base.z + camRight.z * sx + camUp.z * sy};
        };
        Quad q;
        q.tex = tex;
        q.abgr = packColor(255, 255, 255, static_cast<int>(s.alpha));
        q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
        q.p[0] = at(-w * cs, -w * sn), q.u[0] = 0, q.v[0] = 1;                            // bottom left
        q.p[1] = at(w * cs, w * sn), q.u[1] = 1, q.v[1] = 1;                              // bottom right
        q.p[2] = at(-w * cs - head * sn, -w * sn + head * cs), q.u[2] = 0, q.v[2] = 0;  // top left
        q.p[3] = at(w * cs - head * sn, w * sn + head * cs), q.u[3] = 1, q.v[3] = 0;    // top right
        out.add(q);
    }
}

// ---- The crossed hit flashes ---------------------------------------------------------------------------------------

ScreenFlash::ScreenFlash(double born, std::uint32_t seed, bool small) : born_(born) {
    ClientRand rnd{seed};
    const int angle = rnd.range(360);
    for (int i = 0; i < 2; ++i) {
        Pic& p = pics_[i];
        p.roll = static_cast<float>(angle + i * 90);
        p.rollAccel = -(p.rollSpeed / 17.0f) / 1.5f;
        p.width = static_cast<float>(rnd.range(5) + (small ? 10 : 20));
        p.height = static_cast<float>(rnd.range(small ? 5 : 10) + (small ? 15 : 30));
        p.widthSpeed = -p.width / 17.0f;
        p.heightSpeed = small ? 1.7f : 2.5f;
    }
}

void ScreenFlash::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ <= 17) {
        ++ticks_;
        for (Pic& p : pics_) {
            if (p.tick > 17) continue;
            p.rollSpeed += p.rollAccel;
            p.heightSpeed += 0.5f;
            p.roll += p.rollSpeed;
            p.width += p.widthSpeed;
            p.height += p.heightSpeed;
            if (p.tick == 9) p.alphaSpeed = -p.alpha / 8.0f;
            p.alpha = std::clamp(p.alpha + p.alphaSpeed, 0.0f, 254.0f);
            ++p.tick;
        }
    }
}

void ScreenFlash::draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp,
                       float k) const {
    if (!tex) return;
    for (const Pic& p : pics_) {
        if (p.tick < 1 || p.tick > 17 || p.width <= 0.0f || p.alpha <= 0.0f) continue;
        const float sn = sinDeg(static_cast<float>(static_cast<int>(p.roll)));
        const float cs = cosDeg(static_cast<float>(static_cast<int>(p.roll)));
        const float w = p.width, foot = p.height, head = -p.height, y = -20.0f;
        const auto at = [&](float px, float py) {  // screen px from the character's place -> world
            const float sx = px * k, sy = -(y + py) * k;
            return Vec3{base.x + camRight.x * sx + camUp.x * sy, base.y + camRight.y * sx + camUp.y * sy,
                        base.z + camRight.z * sx + camUp.z * sy};
        };
        Quad q;
        q.tex = tex;
        q.abgr = packColor(255, 255, 255, static_cast<int>(p.alpha));
        q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
        q.p[0] = at(-w * cs - foot * sn, -w * sn + foot * cs), q.u[0] = 0, q.v[0] = 1;
        q.p[1] = at(w * cs - foot * sn, w * sn + foot * cs), q.u[1] = 1, q.v[1] = 1;
        q.p[2] = at(-w * cs - head * sn, -w * sn + head * cs), q.u[2] = 0, q.v[2] = 0;
        q.p[3] = at(w * cs - head * sn, w * sn + head * cs), q.u[3] = 1, q.v[3] = 0;
        out.add(q);
    }
}

// ---- Magnum Break's blast ------------------------------------------------------------------------------------------

void FlungShields::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 60) {
        const int tick = static_cast<int>(ticks_);
        if (tick <= 12 && tick % 3 == 0) {
            Shield s;
            s.way = rnd_.range(360);
            const float behind = 2.5f * 15.0f;
            s.places[0].at = {-behind * cosDeg(static_cast<float>(s.way)), -8.0f, -behind * sinDeg(static_cast<float>(s.way))};
            s.places[0].alpha = 25;
            shields_.push_back(s);
        }
        for (Shield& s : shields_) {
            ++s.process;
            if (s.process % 3 == 0)
                for (int k = 3; k > 0; --k)
                    s.places[k] = {s.places[k - 1].at, s.places[k - 1].turn, s.places[k - 1].alpha - (k == 1 ? 150 : 25)};
            Place& p = s.places[0];
            p.turn -= 15;
            if (p.turn < 0) p.turn += 360;
            if (s.process <= 5) p.alpha += 45;
            if (s.process >= 15) p.alpha = std::max(0, p.alpha - 10);
            p.at.x += 2.5f * cosDeg(static_cast<float>(s.way));
            p.at.z += 2.5f * sinDeg(static_cast<float>(s.way));
        }
        ++ticks_;
    }
}

void FlungShields::draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight,
                        const Vec3& camUp) const {
    if (!tex) return;
    const float k = kWorldPerUnit * 5.0f;
    for (const Shield& s : shields_)
        for (const Place& p : s.places) {
            if (p.alpha <= 0) continue;
            const Vec3 w = toWorld(p.at);
            const Vec3 c{base.x + w.x, base.y + w.y, base.z + w.z};
            Vec3 corner[4];
            for (int i = 0; i < 4; ++i) {
                const float a = static_cast<float>((p.turn + i * 90) % 360);
                const float x = cosDeg(a) * k, y = sinDeg(a) * k;
                corner[i] = {c.x + camRight.x * x + camUp.x * y, c.y + camRight.y * x + camUp.y * y,
                             c.z + camRight.z * x + camUp.z * y};
            }
            // RenderTeiRect(one, two, three, four): one (0,1), two (1,1), three (1,0), four (0,0)
            Quad q;
            q.tex = tex;
            q.abgr = packColor(255, 255, 255, std::min(255, p.alpha));
            q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
            q.p[0] = corner[3], q.u[0] = 0, q.v[0] = 0;
            q.p[1] = corner[2], q.u[1] = 1, q.v[1] = 0;
            q.p[2] = corner[0], q.u[2] = 0, q.v[2] = 1;
            q.p[3] = corner[1], q.u[3] = 1, q.v[3] = 1;
            out.add(q);
        }
}

namespace {
int clientHeading(float x, float y);
}  // namespace

void RisingOrbs::advance(double now, const Vec3& at) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    const long life = kind_ == 2 ? 100 : 300;
    while (ticks_ < due && ticks_ < life) {
        for (auto& set : sets_)
            for (Bubble& b : set.second) {
                if (!b.there || ++b.process <= 0) continue;
                b.turn -= 5;
                if (b.turn < 0) b.turn += 360;
                if (b.process == 1) {
                    rnd_.range(360);  // (a heading the client picks and moves only sparks in)
                } else if (b.process <= 10) {
                    b.alpha += 15;
                } else {
                    const int flash = 36 - 7 * b.index;
                    b.flash = b.process == flash - 1 || b.process == flash ? 1 : 0;
                    b.alpha -= 3;
                    if (b.alpha < 0) b.alpha = 0, b.there = false;
                }
                b.at.y -= b.rise;
            }
        if (ticks_ <= 20 && ticks_ % 4 == 0) {
            const bool repair = kind_ == 3;
            const int count = repair ? 2 : 4, spread = repair ? 19 : 7;
            const float middle = (spread - 1) / 2.0f;
            std::vector<Bubble> bubbles;
            for (int i = 0; i < 4; ++i) {
                Bubble b;
                b.index = i;
                b.there = i < count;
                b.size = b.there ? (repair ? rnd_.range(11) * 0.1f + 2.0f : rnd_.range(10) * 0.1f + 1.5f) : 0.0f;
                b.at.x = rnd_.range(spread) - middle;
                b.at.z = rnd_.range(spread) - middle;
                b.rise = rnd_.range(20) * 0.01f + 0.2f;
                b.at.y = -6.0f;
                bubbles.push_back(b);
            }
            sets_.emplace_back(at, std::move(bubbles));
        }
        ++ticks_;
    }
}

void RisingOrbs::draw(QuadBatch& out, const Texture* const tex[2], const Vec3& camRight, const Vec3& camUp) const {
    static const int kColors[4][3] = {{220, 250, 220}, {150, 150, 250}, {255, 255, 255}, {220, 250, 220}};
    const bool mirrored = kind_ != 1;
    for (const auto& [base, bubbles] : sets_)
        for (const Bubble& b : bubbles) {
            if (!b.there || b.alpha <= 0) continue;
            const Texture* t = tex[b.flash];
            if (!t) continue;
            int alpha = dim_ ? std::min(b.alpha, 100) : b.alpha;
            if (kind_ == 2) alpha /= 2;
            const Vec3 w = toWorld(b.at);
            const Vec3 c{base.x + w.x, base.y + w.y, base.z + w.z};
            Vec3 k[4];
            int angle = b.turn;
            for (int i = 0; i < 4; ++i) {
                if (i > 0) angle = angle + 90 < 360 ? angle + 90 : angle - 270;
                const float cx = cosDeg(static_cast<float>(angle)) * b.size * kWorldPerUnit;
                const float cy = sinDeg(static_cast<float>(angle)) * b.size * kWorldPerUnit;
                k[i] = Vec3{c.x + camRight.x * cx + camUp.x * cy, c.y + camRight.y * cx + camUp.y * cy,
                            c.z + camRight.z * cx + camUp.z * cy};
            }
            if (mirrored) std::swap(k[0], k[1]), std::swap(k[2], k[3]);
            Quad q;
            q.tex = t;
            q.abgr = packColor(kColors[kind_][0], kColors[kind_][1], kColors[kind_][2], std::min(255, alpha));
            q.src = kSrcAlpha, q.dst = kOne;
            // one (0,1), two (1,1), three (1,0), four (0,0)
            q.p[0] = k[3], q.u[0] = 0, q.v[0] = 0;
            q.p[1] = k[2], q.u[1] = 1, q.v[1] = 0;
            q.p[2] = k[0], q.u[2] = 0, q.v[2] = 1;
            q.p[3] = k[1], q.u[3] = 1, q.v[3] = 1;
            out.add(q);
        }
}

void SaintWings::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    if (due - ticks_ > 720) ticks_ += ((due - ticks_ - 360) / 360) * 360;  // (only the beat matters: whole beats skipped)
    while (ticks_ < due) {
        if (++beat_ >= 360) beat_ -= 360;
        open_ = static_cast<int>(sinDeg(static_cast<float>(beat_)) * 20.0f + 20.0f);
        ++ticks_;
    }
}

void SaintWings::draw(QuadBatch& out, const Texture* tex, const Vec3& base, int facing) const {
    if (!tex) return;
    const float kHigh = -9.0f;  // (see the class: the client's formula with 115, 9 up)
    const auto wrap = [](int a) { return a >= 360 ? a - 360 : a < 0 ? a + 360 : a; };
    static const int kTurns[2] = {135, 45};
    for (int wing = 0; wing < 2; ++wing) {
        const int turn = wrap((facing + kTurns[wing]) % 360);
        const int left = wrap(turn - 65), right = wrap(turn + 65), way = turn;
        const Vec3 root[2] = {{2.0f * cosDeg(static_cast<float>(left)), kHigh, 2.0f * sinDeg(static_cast<float>(left))},
                              {2.0f * cosDeg(static_cast<float>(right)), kHigh, 2.0f * sinDeg(static_cast<float>(right))}};
        for (int feather = 0; feather < 10; ++feather) {
            const bool lit = feather < 5;
            const int step = feather % 5;
            const float len = lit ? 10.0f : 10.0f + 0.5f * sinDeg(static_cast<float>(beat_)) + 0.5f;
            const int angle = (lit ? 0 : 45) + step * 3 + (lit ? open_ : 0);
            const float reach = cosDeg(static_cast<float>(angle)) * len, rise = sinDeg(static_cast<float>(angle)) * len;
            const float ox = cosDeg(static_cast<float>(way)) * reach, oz = sinDeg(static_cast<float>(way)) * reach;
            Vec3 c[4] = {root[0], {root[0].x + ox, root[0].y - rise, root[0].z + oz},
                         {root[1].x + ox, root[1].y - rise, root[1].z + oz}, root[1]};
            if (wing == 0) std::swap(c[0], c[3]), std::swap(c[1], c[2]);  // (drawn the other way round)
            for (Vec3& p : c) {
                const Vec3 w = toWorld(p);
                p = Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
            }
            Quad q;
            q.tex = tex;
            q.src = kSrcAlpha;
            if (step < 4) {
                int alpha = 200;
                for (int fade = 3; fade >= step; --fade) alpha = static_cast<int>(alpha * 0.7f);
                q.abgr = packColor(105, 105, 255, alpha), q.dst = kOne;
            } else {
                q.abgr = packColor(205, 205, 255, 200), q.dst = kInvSrcAlpha;
            }
            // one (0,1), two (1,1), three (1,0), four (0,0)
            q.p[0] = c[3], q.u[0] = 0, q.v[0] = 0;
            q.p[1] = c[2], q.u[1] = 1, q.v[1] = 0;
            q.p[2] = c[0], q.u[2] = 0, q.v[2] = 1;
            q.p[3] = c[1], q.u[3] = 1, q.v[3] = 1;
            out.add(q);
        }
    }
}

SpeckPuffs::SpeckPuffs(int kind, double born, std::uint32_t seed)
    : kind_(kind), life_(kind == 2 ? 200 : 300), born_(born), rnd_{seed} {}

void SpeckPuffs::start() {
    const bool white = kind_ == 0;
    const int count = white ? 1 : 4;
    const int riseN = white ? 16 : 11, sizeN = 11;
    const float riseK = white ? 0.01f : 0.005f, riseB = white ? 0.1f : 0.08f;
    const float sizeK = white ? 0.1f : 0.05f, sizeB = white ? 3.0f : 2.0f, reach = white ? 2.5f : 3.5f;
    for (int set = 0; set < 30; ++set)
        for (int i = 0; i < count; ++i) {
            Speck s;
            s.sink = rnd_.range(riseN) * riseK + riseB;
            s.size = rnd_.range(sizeN) * sizeK + sizeB;
            s.process = -rnd_.range(26);
            s.at.y = static_cast<float>(-rnd_.range(8));
            const int way = rnd_.range(360);
            s.at.x = cosDeg(static_cast<float>(way)) * reach;
            s.at.z = sinDeg(static_cast<float>(way)) * reach;
            for (float& a : s.angles) a = static_cast<float>(rnd_.range(360));
            specks_.push_back(s);
        }
    if (kind_ >= 2) return;
    static const int kTex[4] = {1, 2, 3, 2};
    for (int quarter = 0; quarter < 4; ++quarter)
        for (int t = 0; t < 4; ++t)
            for (int i = 0; i < 4; ++i) {
                Puff p;
                p.tex = kTex[t];
                p.size = rnd_.range(11) * 0.2f + 2.5f;
                p.heading = rnd_.range(90) + quarter * 90;
                if (p.heading >= 360) p.heading -= 360;
                p.process = -rnd_.range(11);
                for (int unread = 0; unread < 4; ++unread) rnd_.range(360);
                p.at = Vec3{cosDeg(static_cast<float>(p.heading)) * 4.0f, 0.0f, sinDeg(static_cast<float>(p.heading)) * 4.0f};
                puffs_.push_back(p);
            }
}

void SpeckPuffs::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    const long at = kind_ == 0 ? 35 : 0;
    // an angle drifting toward its goal (3 a tick up, 2 down), and once past it a new goal beyond
    const auto drift = [&](float* a) {
        if (a[1] > a[0]) {
            a[0] = std::min(359.0f, a[0] + 3.0f);
            if (a[0] > a[1]) { const int r = static_cast<int>(a[0]); a[1] = static_cast<float>(r == 0 ? 0 : rnd_.range(r)); }
        } else {
            a[0] = std::max(0.0f, a[0] - 2.0f);
            if (a[0] <= a[1]) { const int r = static_cast<int>(a[0]); a[1] = static_cast<float>(359 - (r == 0 ? 0 : rnd_.range(r))); }
        }
    };
    while (ticks_ < due && ticks_ < life_) {
        for (Speck& s : specks_) {
            if (++s.process <= 0) continue;
            s.alpha = std::max(0, s.alpha + (s.process >= 30 ? -2 : 5));
            drift(&s.angles[0]);
            drift(&s.angles[2]);
            if (s.at.y < 0) {
                s.at.x += sinDeg(static_cast<float>(static_cast<int>(s.angles[0]))) * 0.03f;
                s.at.z += sinDeg(static_cast<float>(static_cast<int>(s.angles[2]))) * 0.03f;
            }
            s.at.y -= s.sink;
        }
        for (Puff& p : puffs_) {
            if (++p.process <= 0) continue;
            if (p.process <= 90) {
                p.at.x += cosDeg(static_cast<float>(p.heading)) * 0.03f;
                p.at.z += sinDeg(static_cast<float>(p.heading)) * 0.03f;
                p.at.y = -4.0f - sinDeg(static_cast<float>((p.process * 2) % 360)) * 0.03f * 50.0f;
            }
            if (p.process <= 25) p.alpha += 2;
            if (p.process > 70) p.alpha = std::max(0, p.alpha - 1);
        }
        if (ticks_ == at) start();  // (the master launches them after its primitives have moved)
        ++ticks_;
    }
}

void SpeckPuffs::draw(QuadBatch& out, const Texture* const tex[4], const Vec3& base, const Vec3& camRight,
                      const Vec3& camUp) const {
    const auto square = [&](const Vec3& at, float size, const Texture* t, int alpha, int r, int g, int b, bool added) {
        if (!t || alpha <= 0) return;
        const Vec3 w = toWorld(at);
        const Vec3 c{base.x + w.x, base.y + w.y, base.z + w.z};
        const auto corner = [&](int angle) {
            const float cx = cosDeg(static_cast<float>(angle)) * size * kWorldPerUnit;
            const float cy = sinDeg(static_cast<float>(angle)) * size * kWorldPerUnit;
            return Vec3{c.x + camRight.x * cx + camUp.x * cy, c.y + camRight.y * cx + camUp.y * cy,
                        c.z + camRight.z * cx + camUp.z * cy};
        };
        Quad q;
        q.tex = t;
        q.abgr = packColor(r, g, b, std::min(255, alpha));
        q.src = kSrcAlpha, q.dst = added ? kOne : kInvSrcAlpha;
        // one (45) (0,1), two (135) (1,1), three (225) (1,0), four (315) (0,0)
        q.p[0] = corner(315), q.u[0] = 0, q.v[0] = 0;
        q.p[1] = corner(225), q.u[1] = 1, q.v[1] = 0;
        q.p[2] = corner(45), q.u[2] = 0, q.v[2] = 1;
        q.p[3] = corner(135), q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    };
    const bool white = kind_ == 0;
    for (const Speck& s : specks_)
        if (s.process > 0 && s.at.y <= 0.0f)  // (one below the ground is not drawn)
            square(s.at, s.size, tex[0], s.alpha, white ? 255 : 105, white ? 255 : 105, white ? 255 : 225, true);
    for (const Puff& p : puffs_)
        if (p.process > 0) square(p.at, p.size, tex[p.tex], p.alpha, 255, 255, 255, false);
}

void Rainbow::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 300) {
        ++ticks_;
        if (ticks_ <= 180) ++alpha_, ++roll_;
        else if (ticks_ <= 360) --alpha_, ++roll_;
        alpha_ = std::clamp(alpha_, 0, 250);
    }
}

void Rainbow::draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& across) const {
    if (!tex || alpha_ <= 0) return;
    static const int kBands[7][3] = {{255, 0, 0},   {255, 126, 0}, {255, 255, 0}, {0, 255, 0},
                                     {0, 0, 255},   {115, 50, 200}, {255, 0, 255}};
    // a point of the half circle (client units: 50 round, twice as high), the share of it in
    const auto point = [&](int angle, int band) {
        const float scale = 1.0f - band * 0.05f;
        const float a = cosDeg(static_cast<float>(angle)) * 50.0f * scale * kWorldPerUnit;
        const float up = sinDeg(static_cast<float>(angle)) * 50.0f * scale * 2.0f * kWorldPerUnit;
        return Vec3{base.x + across.x * a, base.y - up, base.z + across.z * a};  // (client y down: world up is -y)
    };
    const auto wrap = [](int a) { return a >= 360 ? a - 360 : a; };
    for (int band = 0; band < 7; ++band) {
        int piece = 0;
        for (int count = 0; count <= 180; count += 9) {
            const int from = wrap(count + roll_ % 360), to = wrap(count + roll_ % 360 + 9);
            const float top = piece == 0 ? 0.0f : piece / 21.0f, bottom = (piece + 1) / 21.0f;
            Quad q;
            q.tex = tex;
            q.abgr = packColor(kBands[band][0], kBands[band][1], kBands[band][2], alpha_);
            q.src = kSrcAlpha, q.dst = kOne;
            // one = outer far end (1,top), two = inner far end (1,bottom), three = inner near (0,bottom), four = outer near (0,top)
            q.p[0] = point(from, band), q.u[0] = 0, q.v[0] = top;
            q.p[1] = point(to, band), q.u[1] = 1, q.v[1] = top;
            q.p[2] = point(from, band + 1), q.u[2] = 0, q.v[2] = bottom;
            q.p[3] = point(to, band + 1), q.u[3] = 1, q.v[3] = bottom;
            out.add(q);
            piece = std::min(piece + 1, 20);
        }
    }
}

Confetti::Confetti(double born, std::uint32_t seed) : born_(born), rnd_{seed} {
    for (int handful = 0; handful < 50; ++handful)
        for (int i = 0; i < 4; ++i) {
            Paper p;
            p.size = rnd_.range(31) * 0.01f + 0.3f;
            p.turn = rnd_.range(360);
            p.r = rnd_.range(360) & 0xff, p.g = rnd_.range(360) & 0xff, p.b = rnd_.range(360) & 0xff;
            p.tumble = i * 45;
            p.at.x = static_cast<float>(rnd_.range(101) - 50);
            p.at.y = static_cast<float>(-110 - rnd_.range(50));
            p.at.z = static_cast<float>(rnd_.range(101) - 50);
            p.speed = rnd_.range(26) * 0.01f + 0.25f;
            papers_.push_back(p);
        }
}

bool Confetti::finished(double now) const {
    if (now < born_) return false;
    if (ticks_ >= 9999) return true;
    for (const Paper& p : papers_)
        if (p.falls < 3) return false;
    return true;
}

void Confetti::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 9999) {
        for (Paper& p : papers_) {
            if (p.falls >= 3) continue;
            ++p.age;
            p.tumble += 2;
            if (p.tumble >= 360) p.tumble -= 360;
            p.at.y += p.speed;
            if (p.at.y > -10.0f) {
                p.alpha -= 10;
                if (p.alpha < 0) {
                    p.alpha = 0;
                    if (++p.falls < 3) {
                        p.at.x = static_cast<float>(rnd_.range(101) - 50);
                        p.at.z = static_cast<float>(rnd_.range(101) - 50);
                        p.at.y = static_cast<float>(-110 - rnd_.range(50));
                        p.age = 0;
                    }
                }
            }
            if (p.age < 60) p.alpha = std::min(250, p.alpha + 5);
        }
        ++ticks_;
    }
}

void Confetti::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    for (const Paper& p : papers_) {
        if (p.alpha <= 0 || p.falls >= 3) continue;
        const float tx = cosDeg(static_cast<float>(p.tumble)), ty = sinDeg(static_cast<float>(p.tumble));
        Vec3 c[4];
        for (int k = 0; k < 4; ++k) {
            int angle = p.turn + k * 90;
            if (angle >= 360) angle -= 360;
            // a square in its own plane, tipped over by its tumble
            const float up = p.size * sinDeg(static_cast<float>(angle));
            const Vec3 w = toWorld(Vec3{p.size * cosDeg(static_cast<float>(angle)) + p.at.x, up * tx + p.at.y, up * ty + p.at.z});
            c[k] = {base.x + w.x, base.y + w.y, base.z + w.z};
        }
        Quad q;
        q.tex = tex;
        q.abgr = packColor(p.r, p.g, p.b, p.alpha);
        q.src = kSrcAlpha, q.dst = kOne;
        q.p[0] = c[3], q.u[0] = 0, q.v[0] = 0;
        q.p[1] = c[2], q.u[1] = 1, q.v[1] = 0;
        q.p[2] = c[0], q.u[2] = 0, q.v[2] = 1;
        q.p[3] = c[1], q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    }
}

Fireworks::Fireworks(double born, std::uint32_t seed, const Vec3& player) : origin_(player), born_(born), rnd_{seed} {
    for (Spark& s : sparks_) {
        s.process = -300 - rnd_.range(50);
        s.spin = rnd_.range(360);
        s.kind = rnd_.range(5);
        s.twinkle = rnd_.range(4) * 20;
        s.speed = rnd_.range(100) * 0.004f + 0.4f;
        s.slope = rnd_.range(360);
        s.heading = rnd_.range(360);
        s.at = s.trail = Vec3{-15.0f, 0.0f, 0.0f};
    }
}

void Fireworks::advance(double now, const Vec3& player) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    if (due - ticks_ > 2100) ticks_ = due - 2100;  // (long away: only the last round matters)
    while (ticks_ < due) {
        for (Spark& s : sparks_) {
            if (++s.process <= 0) continue;
            const int p = s.process;
            if (p % 3 == 0) s.trail = s.at;
            s.flash = 0;
            if (p >= 160 + s.twinkle && p <= 180 + s.twinkle) {
                const int beat = p % 20;
                s.flash = beat == 15 || beat == 19 ? 1 : beat == 17 ? 2 : 0;
            }
            s.spin += 5;
            if (s.spin >= 360) s.spin -= 360;
            if (!s.burst) {
                s.at.y -= 0.25f;
                if (p > 154) s.burst = true, s.alpha = 250;
            } else {
                s.at.y += sinDeg(static_cast<float>(s.slope)) * s.speed;
                const float across = cosDeg(static_cast<float>(s.slope)) * s.speed;
                s.at.y += 0.02f;
                s.at.x += cosDeg(static_cast<float>(s.heading)) * across;
                s.at.z += sinDeg(static_cast<float>(s.heading)) * across;
                s.speed *= 0.98f;
                s.alpha -= 1;
                if (rnd_.range(2) == 0) s.alpha -= 1;
                s.alpha = std::max(s.alpha, 0);
            }
            if (p > 2000) {
                s.process = 0;
                s.burst = false;
                s.heading = rnd_.range(360);
                // from where the player is now (client units from the origin: x and y flipped, 10 a world unit)
                s.at = Vec3{-(player.x - origin_.x) / kWorldPerUnit - 15.0f, 0.0f, (player.z - origin_.z) / kWorldPerUnit};
                s.speed = 0.4f + rnd_.range(100) * 0.004f;
            }
        }
        ++ticks_;
    }
}

void Fireworks::draw(QuadBatch& out, const Texture* const tex[3], const Vec3& camRight, const Vec3& camUp) const {
    static const int kColors[5][3] = {{70, 70, 255}, {255, 70, 70}, {70, 255, 70}, {255, 255, 90}, {255, 70, 255}};
    for (const Spark& s : sparks_) {
        if (s.alpha <= 0) continue;
        const Texture* t = tex[s.flash];
        if (!t) continue;
        for (int pass = 0; pass < 2; ++pass) {
            const Vec3& place = pass == 0 ? s.at : s.trail;
            const float r = (pass == 0 ? 2.0f : 1.5f) * kWorldPerUnit;
            const int alpha = s.alpha / (pass == 0 ? 1 : 2);
            const Vec3 w = toWorld(place);
            const Vec3 c{origin_.x + w.x, origin_.y + w.y, origin_.z + w.z};
            const auto corner = [&](int turn) {
                const float a = static_cast<float>((s.spin + turn) % 360);
                const float cx = cosDeg(a) * r, cy = sinDeg(a) * r;
                return Vec3{c.x + camRight.x * cx + camUp.x * cy, c.y + camRight.y * cx + camUp.y * cy,
                            c.z + camRight.z * cx + camUp.z * cy};
            };
            Quad q;
            q.tex = t;
            if (s.flash == 0)
                q.abgr = packColor(kColors[s.kind][0], kColors[s.kind][1], kColors[s.kind][2], std::min(255, alpha));
            else
                q.abgr = packColor(255, 255, 255, std::min(255, alpha / 4));
            q.src = kSrcAlpha, q.dst = kOne;
            // one (0) (0,1), two (90) (1,1), three (180) (1,0), four (270) (0,0)
            q.p[0] = corner(270), q.u[0] = 0, q.v[0] = 0;
            q.p[1] = corner(180), q.u[1] = 1, q.v[1] = 0;
            q.p[2] = corner(0), q.u[2] = 0, q.v[2] = 1;
            q.p[3] = corner(90), q.u[3] = 1, q.v[3] = 1;
            out.add(q);
        }
    }
}

HitStreaks::HitStreaks(int kind, double born, std::uint32_t seed, float awayX, float awayZ)
    : kind_(kind), away_(kind == 5 ? clientHeading(awayX, awayZ) : 0), born_(born), rnd_{seed} {}

void HitStreaks::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 200) {
        const int tick = static_cast<int>(ticks_);
        const int first = kind_ == 4 ? 6 : 0, last = kind_ == 4 ? 9 : kind_ == 5 ? 2 : kind_ == 6 ? 4 : 1;
        // the lines already out move first (the client's primitives process before the master launches more)
        for (Line& l : lines_) {
            if (++l.process <= 0) continue;
            if (l.process > 35) l.alpha = std::max(0, l.alpha - 5);
            l.arcs[0] = std::min(180.0f, l.arcs[0] + 6.0f);
            for (int k = l.length; k > 0; --k) l.arcs[k] = l.arcs[k - 1];
        }
        if (tick >= first && tick <= last)
            for (int i = 0; i < 4; ++i) {
                Line l;
                if (kind_ == 4 || kind_ == 5) {
                    const bool ring = kind_ == 5;
                    l.process = ring ? -(25 + rnd_.range(21)) : -rnd_.range(31);
                    l.alpha = rnd_.range(121) + 125;
                    if (ring) {
                        l.angle = away_ + rnd_.range(121) - 60;
                        if (l.angle >= 360) l.angle -= 360;
                        if (l.angle < 0) l.angle += 360;
                    } else {
                        l.angle = rnd_.range(360);
                    }
                    l.reach = static_cast<float>(ring ? rnd_.range(7) + 6 : rnd_.range(6) + 6);
                    l.thickness = rnd_.range(7) * 0.1f + 0.8f;
                    l.radius = ring ? 0.06f : 0.05f;
                    l.length = ring ? 3 : 4;
                } else {
                    if (kind_ == 7) l.process = -rnd_.range(11), l.alpha = rnd_.range(51) + 125;
                    else l.process = -30 - rnd_.range(41), l.radius = 0.07f, l.alpha = rnd_.range(121) + 125;
                    l.angle = rnd_.range(360);
                    l.reach = static_cast<float>(kind_ == 7 ? rnd_.range(5) + 5 : rnd_.range(6) + 6);
                    l.length = kind_ == 7 ? 3 : 4;
                    l.thickness = rnd_.range(7) * 0.1f + 0.6f;
                    if (kind_ == 7)  // already part flown
                        for (int s = 0; s < 10; ++s) {
                            l.arcs[0] = std::min(180.0f, l.arcs[0] + 6.0f);
                            for (int k = l.length; k > 0; --k) l.arcs[k] = l.arcs[k - 1];
                        }
                }
                lines_.push_back(l);
            }
        ++ticks_;
    }
}

Vec3 HitStreaks::place(const Line& l, int back) const {
    const float arc = l.arcs[back];
    const float reach = arc > 0 ? arc / 90.0f * l.reach : 0.0f;
    const float y = -l.reach * sinDeg(static_cast<float>(static_cast<int>(arc))) * l.thickness;
    return {reach * cosDeg(static_cast<float>(l.angle)), y, reach * sinDeg(static_cast<float>(l.angle))};
}

void HitStreaks::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    const auto world = [&](const Vec3& c) {
        const Vec3 w = toWorld(c);
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    const auto tube = [&](const Vec3& a, const Vec3& b, float radius, int alpha, int r, int g, int bl) {
        if (alpha <= 0) return;
        const float across = static_cast<float>((clientHeading(a.x - b.x, a.z - b.z) + 90) % 360);
        Vec3 lastA{}, lastB{};
        for (int side = 0; side <= 3; ++side) {
            const float o = radius * cosDeg(static_cast<float>(side * 120));
            const float up = radius * sinDeg(static_cast<float>(side * 120)) - 5.0f;
            const float x = o * cosDeg(across), z = o * sinDeg(across);
            const Vec3 na = world(Vec3{a.x + x, a.y + up, a.z + z}), nb = world(Vec3{b.x + x, b.y + up, b.z + z});
            if (side > 0) {
                // RenderTeiRect(nextA (0,1), nextB (1,1), lastB (1,0), lastA (0,0))
                Quad q;
                q.tex = tex;
                q.abgr = packColor(r, g, bl, std::min(255, alpha));
                q.src = kSrcAlpha, q.dst = kOne;
                q.p[0] = lastA, q.u[0] = 0, q.v[0] = 0;
                q.p[1] = lastB, q.u[1] = 1, q.v[1] = 0;
                q.p[2] = na, q.u[2] = 0, q.v[2] = 1;
                q.p[3] = nb, q.u[3] = 1, q.v[3] = 1;
                out.add(q);
            }
            lastA = na, lastB = nb;
        }
    };
    for (const Line& l : lines_) {
        if (l.alpha <= 0 || l.process <= 0) continue;
        for (int back = 0; back < l.length; ++back) {
            const Vec3 a = place(l, back), b = place(l, back + 1);
            const int alpha = l.alpha - back * 10, shade = 5 - back;
            if (kind_ == 7) {
                tube(a, b, l.radius, alpha, 120 - shade * 22, 120 - shade * 22, 255);
            } else {
                const int c = 255 - shade * 30;
                tube(a, b, l.radius, alpha, c, c, c);
                // a blue glow round it, 4 times as wide (the client's effect icon radius)
                tube(a, b, l.radius * 4.0f, static_cast<int>((l.alpha - back * 10) * 0.5f), 0, 0, 255);
            }
        }
    }
}

void MagnumRings::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 100) {
        const int tick = static_cast<int>(ticks_);
        for (Band& b : bands_) {
            if (!b.alive) continue;
            if (++b.process < 9) b.alpha = b.second ? std::min(40, b.alpha + 5) : std::min(80, b.alpha + 10);
            else if ((b.alpha -= 30) < 0) b.alpha = 0, b.alive = false;
        }
        if (tick >= 25 && tick <= 55 && tick % 3 == 0) {
            const int time = tick - 25;
            for (int i = 0; i < 2; ++i) {
                Band b;
                b.second = i == 1;
                b.height = 20.0f - time * 0.7f;
                b.turn = (i * 9 + time * 6) % 360;
                b.radius = time * 0.2f + 5.0f;
                b.lean = 70 - i * 8 - time * 2;
                bands_.push_back(b);
            }
        }
        ++ticks_;
    }
}

void MagnumRings::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    const auto place = [&](const Vec3& c) {
        const Vec3 w = toWorld(c);
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    for (const Band& b : bands_) {
        if (!b.alive || b.alpha <= 0) continue;
        const float outw = cosDeg(static_cast<float>(b.lean)) * b.height, up = sinDeg(static_cast<float>(b.lean)) * b.height;
        int order = 0;
        Vec3 pFoot{}, pHead{};
        for (int count = 0; count <= 360; count += 18) {
            int angle = b.turn + count;
            if (angle >= 360) angle -= 360;
            if (order == 20) angle = b.turn;
            const float cs = cosDeg(static_cast<float>(angle)), sn = sinDeg(static_cast<float>(angle));
            const Vec3 foot{cs * b.radius, -3.0f, sn * b.radius};
            const Vec3 head{cs * outw + foot.x, -(up + 3.0f), sn * outw + foot.z};
            if (order > 0) {
                const int part = order - 1;
                const float l = part == 0 ? 0.0f : part / 21.0f, r = (part + 1) / 21.0f;
                Quad q;
                q.tex = tex;
                q.abgr = packColor(255, 255, 255, b.alpha);
                q.src = kSrcAlpha, q.dst = kOne;
                q.p[0] = place(pHead), q.u[0] = l, q.v[0] = 0;
                q.p[1] = place(head), q.u[1] = r, q.v[1] = 0;
                q.p[2] = place(pFoot), q.u[2] = l, q.v[2] = 1;
                q.p[3] = place(foot), q.u[3] = r, q.v[3] = 1;
                out.add(q);
            }
            order = std::min(order + 1, 20);
            pFoot = foot, pHead = head;
        }
    }
}

Blast::Blast(Kind kind, double born) : born_(born) {
    const bool magnum = kind == Kind::Magnum;
    const int durations[3] = {30, 30, magnum ? 30 : 20};
    const int fades[3] = {magnum ? 15 : 10, magnum ? 15 : 10, magnum ? 15 : 10};
    Part* parts[3] = {&rings_[0], &sphere_, &rings_[1]};
    for (int i = 0; i < 3; ++i) {
        Part& p = *parts[i];
        p.duration = durations[i], p.fadeOut = fades[i];
        p.speed = i == 1 ? 1.15f : 1.75f;
        p.accel = -(p.speed / p.duration) * 0.5f;
    }
    if (kind == Kind::Cart) {
        ringWidth_ = 5.0f;
        rings_[0].duration = sphere_.duration = 20;
        rings_[0].fadeOut = sphere_.fadeOut = 5;
        rings_[0].accel = -(1.75f / 20.0f) * 0.5f;
        rings_[0].alphaSpeed = 12.0f;
        sphere_.speed = 1.35f;
        sphere_.accel = -(1.35f / 20.0f) * 0.5f;
        sphere_.alphaSpeed = 240.0f / 7.0f;
        rings_[1].duration = 0;  // one ring
    }
    if (kind == Kind::Barrier) {
        rings_[0].duration = rings_[1].duration = 0;
        sphere_.duration = 250, sphere_.fadeOut = -1;
        sphere_.radius = 13.5f, sphere_.speed = sphere_.accel = 0.0f;
        sphere_.alpha = 100.0f, sphere_.alphaSpeed = 0.0f, sphere_.turn = 2.0f;
        lift_ = 10.0f;
        life_ = 251;
    }
}

void Blast::Part::step(float turnSpeed) {
    if (tick > duration) return;
    speed += accel;
    radius += speed;
    turn += turnSpeed;
    if (tick == fadeOut) alphaSpeed = -alpha / static_cast<float>(duration - tick);
    alpha = std::clamp(alpha + alphaSpeed, 0.0f, 254.0f);
    ++tick;
}

void Blast::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ <= life_) {
        ++ticks_;
        rings_[0].step(0), rings_[1].step(0), sphere_.step(life_ > 31 ? 0.0f : 3.0f);
    }
}

void Blast::draw(QuadBatch& out, const Texture* ring, const Texture* sphere, const Vec3& base) const {
    const auto at = [&](float x, float y, float z) {
        const Vec3 w = toWorld(Vec3{x, y, z});
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    // the rings, flat on the ground: 12 wide (or the whole radius, while it is less)
    for (const Part& r : rings_) {
        if (!ring || !r.live() || r.alpha <= 0) continue;
        const float size = std::min(r.radius, ringWidth_), inner = r.radius - size;
        float u = 0.0f;
        for (int a = 0; a <= 360 - 36; a += 36) {
            const float a0 = static_cast<float>(a), a1 = static_cast<float>(a + 36), across = u + 0.25f;
            Quad q;
            q.tex = ring;
            q.abgr = packColor(255, 255, 255, static_cast<int>(r.alpha));
            q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
            q.p[0] = at(inner * cosDeg(a0), -0.3f, inner * sinDeg(a0)), q.u[0] = u, q.v[0] = 1;
            q.p[1] = at(inner * cosDeg(a1), -0.3f, inner * sinDeg(a1)), q.u[1] = across, q.v[1] = 1;
            q.p[2] = at(r.radius * cosDeg(a0), -0.3f, r.radius * sinDeg(a0)), q.u[2] = u, q.v[2] = 0;
            q.p[3] = at(r.radius * cosDeg(a1), -0.3f, r.radius * sinDeg(a1)), q.u[3] = across, q.v[3] = 0;
            out.add(q);
            u = across >= 1.0f ? 0.0f : across;
        }
    }
    // the sphere: latitude -90 (the bottom, +y in the client) up to 90, longitude turning
    const Part& s = sphere_;
    if (!sphere || !s.live() || s.alpha <= 0) return;
    const float r = s.radius;
    const auto point = [&](float lat, float lon) {
        return at(r * cosDeg(lat) * sinDeg(lon), -r * sinDeg(lat) - lift_, r * cosDeg(lat) * cosDeg(lon));
    };
    float v = 0.0f;
    for (int lat = -90; lat <= 90 - 36; lat += 36) {
        float u = 0.0f;
        const float l0 = static_cast<float>(lat), l1 = static_cast<float>(lat + 36);
        for (int lon = 0; lon <= 360 - 36; lon += 36) {
            const float left = static_cast<float>(lon) + s.turn, right = left + 36.0f;
            Quad q;
            q.tex = sphere;
            q.abgr = packColor(255, 255, 255, static_cast<int>(s.alpha));
            q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
            q.p[0] = point(l0, left), q.u[0] = u, q.v[0] = v;
            q.p[1] = point(l0, right), q.u[1] = u + 0.1f, q.v[1] = v;
            q.p[2] = point(l1, left), q.u[2] = u, q.v[2] = v + 0.2f;
            q.p[3] = point(l1, right), q.u[3] = u + 0.1f, q.v[3] = v + 0.2f;
            out.add(q);
            u += 0.1f;
        }
        v += 0.2f;
    }
}

// ---- Endure -------------------------------------------------------------------------------------------------------

EndureSign::EndureSign(double born, std::uint32_t seed) : born_(born), rnd_{seed} {
    sign_.duration = 80;
    sign_.width = sign_.height = 150;
    sign_.widthSpeed = sign_.heightSpeed = -5;
    sign_.settles = 80 - 35;
    sign_.widthAccel = sign_.heightAccel = 5.0f / sign_.settles;
    sign_.fadeOut = 80 - 80 / 3;
}

bool EndureSign::Pic::step() {
    if (tick > duration) return false;
    speed += accel;
    widthSpeed += widthAccel, heightSpeed += heightAccel;
    if (settles >= 0 && tick >= settles) widthAccel = widthSpeed = heightAccel = heightSpeed = 0;
    width += widthSpeed, height += heightSpeed;
    movedX += sinDeg(static_cast<float>(static_cast<int>(heading))) * speed;
    movedY -= cosDeg(static_cast<float>(static_cast<int>(heading))) * speed;
    if (tick == fadeOut) alphaSpeed = -alpha / static_cast<float>(duration - tick);
    alpha = std::clamp(alpha + alphaSpeed, 0.0f, 254.0f);
    ++tick;
    return true;
}

void EndureSign::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 80) {
        const int t = ticks_++;
        if (t < 50) {
            Pic s;
            s.duration = 40;
            const int heading = rnd_.range(360);
            s.heading = static_cast<float>(heading);
            s.speed = -4.0f;
            s.accel = 4.0f / 40.0f;
            s.width = static_cast<float>(rnd_.range(100) + 60) / 100.0f;
            s.height = static_cast<float>(rnd_.range(20) + 30);
            s.fadeOut = 40 - 40 / 3;
            const float radius = static_cast<float>(rnd_.range(40) + 100);
            s.x = sinDeg(s.heading) * radius;
            s.y = cosDeg(s.heading) * -radius - 20.0f;
            if (t > 40) s.alphaSpeed = 0;  // would outlive the effect: the client's stays dark
            streaks_.push_back(s);
        }
        sign_.step();
        for (Pic& s : streaks_) s.step();
    }
}

void EndureSign::draw(QuadBatch& out, const Texture* sign, const Texture* streak, const Vec3& base,
                      const Vec3& camRight, const Vec3& camUp, float k) const {
    const auto put = [&](const Pic& p, const Texture* tex, bool rolled) {
        if (!tex || p.tick < 1 || p.alpha <= 0 || p.width <= 0 || p.height <= 0) return;
        // standing on its middle, turned by its roll (the streaks': their heading); the picture's height runs
        // from `height` below to `height` above
        const float sn = rolled ? sinDeg(static_cast<float>(static_cast<int>(p.heading))) : 0.0f;
        const float cs = rolled ? cosDeg(static_cast<float>(static_cast<int>(p.heading))) : 1.0f;
        const float cx = p.x + p.movedX, cy = p.y + p.movedY, w = p.width, foot = p.height, head = -p.height;
        const auto at = [&](float px, float py) {
            const float sx = (cx + px) * k, sy = -(cy + py) * k;
            return Vec3{base.x + camRight.x * sx + camUp.x * sy, base.y + camRight.y * sx + camUp.y * sy,
                        base.z + camRight.z * sx + camUp.z * sy};
        };
        Quad q;
        q.tex = tex;
        q.abgr = packColor(255, 255, 255, static_cast<int>(p.alpha));
        q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
        q.p[0] = at(-w * cs - foot * sn, -w * sn + foot * cs), q.u[0] = 0, q.v[0] = 1;
        q.p[1] = at(w * cs - foot * sn, w * sn + foot * cs), q.u[1] = 1, q.v[1] = 1;
        q.p[2] = at(-w * cs - head * sn, -w * sn + head * cs), q.u[2] = 0, q.v[2] = 0;
        q.p[3] = at(w * cs - head * sn, w * sn + head * cs), q.u[3] = 1, q.v[3] = 0;
        out.add(q);
    };
    put(sign_, sign, false);
    for (const Pic& s : streaks_) put(s, streak, true);
}

// ---- Poison puffs -------------------------------------------------------------------------------------------------


void PoisonPuffs::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && (ticks_ < life_ || !puffs_.empty())) {
        const int t = ticks_++;
        if (t < life_ && t % every_ == 0) {
            Puff p;
            p.launched = t;
            const float heading = static_cast<float>(rnd_.range(360));
            const float out = static_cast<float>(rnd_.range(6) + 2);
            p.offset = {sinDeg(heading) * out, 0.0f, cosDeg(heading) * out};
            p.speed = static_cast<float>(rnd_.range(edp_ ? 50 : 30) + 30) / 100.0f;
            p.slowing = -(p.speed / 40.0f) * 0.5f;
            p.size = edp_ ? static_cast<float>(rnd_.range(20) + 20) / 100.0f : static_cast<float>(rnd_.range(50) + 40) / 100.0f;
            if (40 > life_ - t) p.fading = 0;  // would outlive the effect: never shows
            puffs_.push_back(p);
        }
        for (Puff& p : puffs_) {
            p.speed += p.slowing;
            p.rise += p.speed;
            p.roll += 3.0f;
            if (p.tick == 32) p.fading = -p.alpha / 8.0f;
            p.alpha = std::clamp(p.alpha + p.fading, 0.0f, 254.0f);
            ++p.tick;
        }
        puffs_.erase(std::remove_if(puffs_.begin(), puffs_.end(), [](const Puff& p) { return p.tick > 40; }),
                     puffs_.end());
    }
}

// ---- Scatter (Steal, Mammonite's coins) ----------------------------------------------------------------------------

Scatter::Scatter(Kind kind, double born, std::uint32_t seed) : kind_(kind), born_(born), rnd_{seed} {}

void Scatter::launch(int heading, int pitch, int out, Spark s) {
    const float hy = static_cast<float>(heading), pp = static_cast<float>(pitch);
    s.offset = {cosDeg(pp) * sinDeg(hy) * out, -sinDeg(pp) * out - 10.0f, cosDeg(pp) * cosDeg(hy) * out};
    s.row[0] = sinDeg(hy), s.row[1] = 0, s.row[2] = cosDeg(hy);  // it flies level, and is thrown up
    s.trail[0] = s.trail[1] = s.offset;
    s.started = born_ + ticks_ * kTickSec;
    sparks_.push_back(s);
}

void Scatter::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && (!launched_ || !sparks_.empty())) {
        const int t = ticks_;
        if (!launched_ && kind_ == Kind::Steal && t == 0) {
            launched_ = true;
            for (int i = 0; i < 10; ++i) {
                const int heading = rnd_.range(360), pitch = rnd_.range(100) - 50, out = rnd_.range(4) + 4;
                Spark s;
                s.duration = 50;
                s.speed = static_cast<float>(rnd_.range(50) + 50) / 100.0f;
                s.lift = -static_cast<float>(rnd_.range(90) + 60) / 100.0f;
                s.size = static_cast<float>(rnd_.range(100) + 100) / 100.0f;
                s.slowing = -(s.speed / s.duration) / 2.0f;
                s.pull = -(s.lift / s.duration) * 2.0f;
                s.shrinking = -s.size / s.duration;
                s.fadeOut = s.duration - s.duration / 3;
                launch(heading, pitch, out, s);
            }
        } else if (!launched_ && kind_ == Kind::Coins && t == 20) {
            launched_ = true;
            for (int i = 0; i < 5; ++i) {
                Spark s;
                s.duration = rnd_.range(30) + 40;
                const int heading = rnd_.range(12) * 30, out = rnd_.range(2) + 2;
                s.speed = static_cast<float>(rnd_.range(50) + 50) / 100.0f;
                s.lift = -static_cast<float>(rnd_.range(100) + 50) / 25.0f;
                s.size = 2.0f;
                s.slowing = -(s.speed / s.duration) / 3.5f;
                s.pull = -(s.lift / s.duration) * 4.0f;
                s.fadeOut = s.duration - s.duration / 3;
                s.segments = 2;
                launch(heading, 0, out, s);
            }
        }
        ++ticks_;
        for (Spark& s : sparks_) {
            s.speed += s.slowing;
            s.lift += s.pull;
            s.flown.x += s.speed * s.row[0];
            s.flown.y += s.lift;
            s.flown.z += s.speed * s.row[2];
            const Vec3 p{s.offset.x + s.flown.x, s.offset.y + s.flown.y, s.offset.z + s.flown.z};
            if (s.lift > 0 && p.y > 0.0f) s.lift /= -1.5f;  // bounces off the ground (down is +y)
            s.size += s.shrinking;
            if (s.tick == s.fadeOut) s.fading = -s.alpha / static_cast<float>(s.duration - s.tick);
            s.alpha = std::max(0.0f, s.alpha + s.fading);
            s.trail[1] = s.trail[0], s.trail[0] = p;
            ++s.tick;
        }
        sparks_.erase(std::remove_if(sparks_.begin(), sparks_.end(), [](const Spark& s) { return s.tick > s.duration; }),
                      sparks_.end());
    }
}

// ---- Screen ring -------------------------------------------------------------------------------------------------

ScreenRing::ScreenRing(double born, int duration) : born_(born), duration_(duration) {
    const float slowing = -(7.0f / static_cast<float>(duration + 40));
    accel_ = slowing + slowing;
}

void ScreenRing::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ <= duration_) {
        speed_ += accel_;
        radius_ += speed_;
        size_ = radius_ < 10.0f ? radius_ : 10.0f;
        if (ticks_ == 0) alphaSpeed_ = -alpha_ / static_cast<float>(duration_);  // fades out over all its ticks
        alpha_ = std::clamp(alpha_ + alphaSpeed_, 0.0f, 254.0f);
        ++ticks_;
    }
}

void ScreenRing::draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight, const Vec3& camUp,
                      float k) const {
    if (!tex || ticks_ < 1 || ticks_ > duration_ || alpha_ <= 0.0f || radius_ <= 0.0f) return;
    // its middle: 20 px above the feet on the screen (screen y runs down; up is camUp)
    const Vec3 c{base.x + camUp.x * 20.0f * k, base.y + camUp.y * 20.0f * k, base.z + camUp.z * 20.0f * k};
    const float inner = radius_ - size_;
    const auto at = [&](float r, float deg) {
        const float x = r * cosDeg(deg) * k, y = r * sinDeg(deg) * k;
        return Vec3{c.x + camRight.x * x + camUp.x * y, c.y + camRight.y * x + camUp.y * y,
                    c.z + camRight.z * x + camUp.z * y};
    };
    float u = 0.0f;
    for (int a = 0; a <= 350; a += 10) {
        const float from = static_cast<float>(a), to = static_cast<float>(a + 10), across = u + 0.25f;
        Quad q;
        q.tex = tex;
        q.abgr = packColor(255, 255, 255, static_cast<int>(alpha_));
        q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
        q.p[0] = at(radius_, from), q.u[0] = u, q.v[0] = 0;
        q.p[1] = at(radius_, to), q.u[1] = across, q.v[1] = 0;
        q.p[2] = at(inner, from), q.u[2] = u, q.v[2] = 1;
        q.p[3] = at(inner, to), q.u[3] = across, q.v[3] = 1;
        out.add(q);
        u = across >= 1.0f ? 0.0f : across;
    }
}

// ---- Adrenaline Rush ----------------------------------------------------------------------------------------------

HasteUp::HasteUp(double born, std::uint32_t seed) : born_(born), rnd_{seed} {
    for (Spark& s : sparks_) {  // the client's order of random numbers
        s.heading = static_cast<float>(rnd_.range(360));
        s.turn = static_cast<float>(rnd_.range(60) + 10) / 10.0f;
        s.slowing = -(s.turn / 80.0f) / 1.5f;
        s.spread = static_cast<float>(rnd_.range(25) + 5) / 10.0f;
        s.growth = static_cast<float>(rnd_.range(20) + 50) / 13.0f;
        s.after = static_cast<float>(rnd_.range(10) + 15) / 10.0f;
    }
    for (int i = 0; i < 4; ++i) orbits_[i].heading = static_cast<float>(i * 90);
}

void HasteUp::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ <= 100) {
        if (ticks_ < 80)
            for (Spark& s : sparks_) {
                if (ticks_ == 40) s.growth = 0, s.turn = s.after, s.slowing = 0;
                if (s.length < 0) s.growth = -s.growth, s.length = 0;
                s.turn += s.slowing;
                s.heading += s.turn;
                s.length += s.growth;
            }
        for (Orbit& o : orbits_) {
            o.rise += -0.002f;
            o.speed += 0.2f;
            o.heading += o.speed;
            o.y += o.rise;
            if (ticks_ == 90) o.alphaSpeed = -o.alpha / 10.0f;
            o.alpha = std::clamp(o.alpha + o.alphaSpeed, 0.0f, 254.0f);
        }
        ++ticks_;
    }
}

void HasteUp::drawSparks(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight,
                         const Vec3& camUp, float k) const {
    if (!tex || ticks_ < 1 || ticks_ > 80) return;
    const Vec3 c{base.x + camUp.x * 40.0f * k, base.y + camUp.y * 40.0f * k, base.z + camUp.z * 40.0f * k};
    for (const Spark& s : sparks_) {
        const auto edge = [&](float deg) {
            const float x = s.length * cosDeg(deg) * k, y = s.length * sinDeg(deg) * k;
            return Vec3{c.x + camRight.x * x + camUp.x * y, c.y + camRight.y * x + camUp.y * y,
                        c.z + camRight.z * x + camUp.z * y};
        };
        // one triangle: the middle at the texture's tip, the edges along its foot
        Quad q;
        q.tex = tex;
        q.abgr = packColor(255, 255, 255, 254);
        q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
        q.p[0] = c, q.u[0] = 0.5f, q.v[0] = 0;
        q.p[1] = edge(s.heading - s.spread), q.u[1] = 1, q.v[1] = 1;
        q.p[2] = edge(s.heading + s.spread), q.u[2] = 0, q.v[2] = 1;
        q.p[3] = q.p[2], q.u[3] = 0, q.v[3] = 1;
        out.add(q);
    }
}

// ---- Blind's darkness ----------------------------------------------------------------------------------------------

void Darkness::draw(QuadBatch& out, const Texture* hole, const Texture* frame, const Vec3& base, const Vec3& camRight,
                    const Vec3& camUp, double now) const {
    const int alpha = std::min(255, static_cast<int>((now - born_) / kTickSec) + 1);
    if (alpha <= 0) return;
    // client units across (x: the screen's right) and down (z: the screen's up), 0.1 world each
    const auto at = [&](float x, float z) {
        return Vec3{base.x + (camRight.x * x + camUp.x * z) * 0.1f, base.y + (camRight.y * x + camUp.y * z) * 0.1f,
                    base.z + (camRight.z * x + camUp.z * z) * 0.1f};
    };
    const std::uint32_t abgr = packColor(shade_, shade_, shade_, alpha);
    // corners first, second, third, fourth with the client's (0,1) (1,1) (1,0) (0,0)
    const auto quad = [&](const Texture* tex, float x1, float z1, float x2, float z2, float x3, float z3, float x4,
                          float z4) {
        if (!tex) return;
        Quad q;
        q.tex = tex;
        q.abgr = abgr;
        q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
        // p0 = fourth (0,0), p1 = third (1,0), p2 = first (0,1), p3 = second (1,1)
        q.p[0] = at(x4, z4), q.u[0] = 0, q.v[0] = 0;
        q.p[1] = at(x3, z3), q.u[1] = 1, q.v[1] = 0;
        q.p[2] = at(x1, z1), q.u[2] = 0, q.v[2] = 1;
        q.p[3] = at(x2, z2), q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    };
    const float n = size_, f = size_ + 100.0f;
    for (const auto& s : {std::pair{1.0f, 1.0f}, {1.0f, -1.0f}, {-1.0f, 1.0f}, {-1.0f, -1.0f}}) {
        const float across = s.first * n, down = s.second * n;
        quad(hole, 0, 0, 0, down, across, down, across, 0);
    }
    quad(frame, n, -n, f, -n, f, f, n, f);
    quad(frame, n, n, n, f, -f, f, -f, n);
    quad(frame, -n, n, -f, n, -f, -f, -n, -f);
    quad(frame, -n, -n, -n, -f, f, -f, f, -n);
}

// ---- Bash's flash and its kin ------------------------------------------------------------------------------------

BashFlash::BashFlash(Kind kind, double born, std::uint32_t seed) : kind_(kind), born_(born), rnd_{seed} {
    const auto spark = [&](int duration, int lenRange, int lenBase, float growth, float maxAlpha, float alphaSpeed) {
        Spark s;
        s.heading = static_cast<float>(rnd_.range(360));
        s.turn = static_cast<float>(rnd_.range(60) + 10) / 10.0f;
        s.slowing = -(s.turn / static_cast<float>(duration)) / 1.5f;
        s.spread = static_cast<float>(rnd_.range(25) + 5) / 10.0f;
        s.length = static_cast<float>(rnd_.range(lenRange) + lenBase);
        s.growth = growth;
        s.fade.maxAlpha = maxAlpha, s.fade.speed = alphaSpeed, s.fade.duration = duration;
        s.fade.fadeAt = duration - duration / 3;
        return s;
    };
    switch (kind) {
        case Kind::Bash:
        case Kind::SummonSlave:
            life_ = 40;
            if (kind == Kind::Bash) {
                disc_ = true, discRadius_ = 100;
                discFade_.maxAlpha = 170, discFade_.speed = 170.0f / 6.0f, discFade_.duration = 40, discFade_.fadeAt = 30;
            }
            for (int i = 0; i < 20; ++i) {
                Spark s = spark(40, 40, 20, 0, 200, 20);
                // the growth is the client's next random number, after the length
                s.growth = static_cast<float>(rnd_.range(30) + 20) / 10.0f;
                sparks_.push_back(s);
            }
            break;
        case Kind::Flasher:
            life_ = 70;
            flashFade_.maxAlpha = 200, flashFade_.speed = 200.0f / 6.0f, flashFade_.duration = 70, flashFade_.fadeAt = 60;
            for (int i = 0; i < 20; ++i) {
                Spark s = spark(70, 40, 20, 0, 200, 20);
                s.growth = static_cast<float>(rnd_.range(30) + 50) / 10.0f;
                sparks_.push_back(s);
            }
            break;
        case Kind::TurnUndead:
            life_ = 80;
            disc_ = true, discRadius_ = 370, discSpeed_ = -370.0f / 20.0f;
            discFade_.maxAlpha = 130, discFade_.speed = 130.0f / 6.0f, discFade_.duration = 20, discFade_.fadeAt = 10;
            for (int i = 0; i < 5; ++i) {
                Spark s = spark(20, 30, 350, 0, 150, 15);
                s.growth = -static_cast<float>(rnd_.range(30) + 150) / 10.0f;
                sparks_.push_back(s);
            }
            break;
    }
}

void BashFlash::drawRing(QuadBatch& out, const Texture* ringLiner, const Vec3& base) const {
    if (!ring_ || !ringLiner || ticks_ > 81 || ringFade_.alpha <= 0.0f || ringSize_ <= 0.0f) return;
    const float s = ringSize_;
    const auto at = [&](float x, float z) {
        const Vec3 w = toWorld(Vec3{x, -7.0f, z});
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    Quad q;
    q.tex = ringLiner;
    q.abgr = packColor(255, 255, 255, static_cast<int>(ringFade_.alpha));
    q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
    q.p[0] = at(s, s), q.u[0] = 0, q.v[0] = 0;
    q.p[1] = at(s, -s), q.u[1] = 1, q.v[1] = 0;
    q.p[2] = at(-s, s), q.u[2] = 0, q.v[2] = 1;
    q.p[3] = at(-s, -s), q.u[3] = 1, q.v[3] = 1;
    out.add(q);
}

void BashFlash::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ <= life_) {
        if (disc_ && ticks_ <= discFade_.duration) {
            discRadius_ = std::max(0.0f, discRadius_ + discSpeed_);
            discFade_.step(ticks_);
        }
        for (Spark& s : sparks_) {
            if (ticks_ > s.fade.duration) continue;
            if (s.length < 0) s.growth = -s.growth, s.length = 0;
            s.turn += s.slowing;
            s.heading += s.turn;
            s.length += s.growth;
            s.fade.step(ticks_);
        }
        if (kind_ == Kind::Flasher) {
            if (ticks_ == 40) flashFade_.alpha = 120, flashFade_.speed = 0;
            flashFade_.step(ticks_);
        }
        if (kind_ == Kind::TurnUndead && ticks_ >= 50 && ticks_ <= 80) {
            const int t = ticks_ - 50;
            if (t == 0) ring_ = true, ringFade_.alpha = 150, ringFade_.duration = 30, ringFade_.fadeAt = 20;
            if (t == 15) ringSpeed_ = 0.5f, ringAccel_ = -0.5f / 15.0f;
            ringSpeed_ += ringAccel_;
            ringSize_ += ringSpeed_;
            ringFade_.step(t);
        }
        ++ticks_;
    }
}

void BashFlash::draw(QuadBatch& out, const Texture* alphaDown, const Texture* alphaCenter, const Texture* flash,
                     const Vec3& base, const Vec3& camRight, const Vec3& camUp, float k) const {
    if (ticks_ < 1) return;
    const Vec3 c{base.x + camUp.x * 40.0f * k, base.y + camUp.y * 40.0f * k, base.z + camUp.z * 40.0f * k};
    const auto at = [&](float r, float deg) {
        const float x = r * cosDeg(deg) * k, y = r * sinDeg(deg) * k;
        return Vec3{c.x + camRight.x * x + camUp.x * y, c.y + camRight.y * x + camUp.y * y,
                    c.z + camRight.z * x + camUp.z * y};
    };
    // the disc: pieces of 36 degrees from the middle out, the texture going round once every four
    if (alphaDown && disc_ && ticks_ <= discFade_.duration && discFade_.alpha > 0 && discRadius_ > 0) {
        float u = 0.0f;
        for (int a = 0; a < 360; a += 36) {
            const float from = static_cast<float>(a), to = static_cast<float>(a + 36), across = u + 0.25f;
            Quad q;
            q.tex = alphaDown;
            q.abgr = packColor(255, 255, 255, static_cast<int>(discFade_.alpha));
            q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
            q.p[0] = at(discRadius_, from), q.u[0] = u, q.v[0] = 0;
            q.p[1] = at(discRadius_, to), q.u[1] = across, q.v[1] = 0;
            q.p[2] = c, q.u[2] = u, q.v[2] = 1;
            q.p[3] = c, q.u[3] = across, q.v[3] = 1;
            out.add(q);
            u = across >= 1.0f ? 0.0f : across;
        }
    }
    if (alphaCenter)
        for (const Spark& s : sparks_) {
            if (ticks_ > s.fade.duration || s.fade.alpha <= 0) continue;
            Quad q;
            q.tex = alphaCenter;
            q.abgr = packColor(255, 255, 255, static_cast<int>(s.fade.alpha));
            q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
            q.p[0] = c, q.u[0] = 0.5f, q.v[0] = 0;
            q.p[1] = at(s.length, s.heading - s.spread), q.u[1] = 1, q.v[1] = 1;
            q.p[2] = at(s.length, s.heading + s.spread), q.u[2] = 0, q.v[2] = 1;
            q.p[3] = q.p[2], q.u[3] = 0, q.v[3] = 1;
            out.add(q);
        }
    // Flasher's flash: 20 across (2 world), facing the camera 10 above the feet, added
    if (flash && kind_ == Kind::Flasher && ticks_ <= 70 && flashFade_.alpha > 0) {
        const float h = 1.0f;
        const Vec3 m{base.x, base.y + 1.0f, base.z};
        Quad q;
        q.tex = flash;
        q.abgr = packColor(255, 255, 255, static_cast<int>(flashFade_.alpha));
        q.src = kSrcAlpha, q.dst = kOne;
        const auto corner = [&](float sx, float sy) {
            return Vec3{m.x + camRight.x * sx * h + camUp.x * sy * h, m.y + camRight.y * sx * h + camUp.y * sy * h,
                        m.z + camRight.z * sx * h + camUp.z * sy * h};
        };
        q.p[0] = corner(-1, 1), q.u[0] = 0, q.v[0] = 0;
        q.p[1] = corner(1, 1), q.u[1] = 1, q.v[1] = 0;
        q.p[2] = corner(-1, -1), q.u[2] = 0, q.v[2] = 1;
        q.p[3] = corner(1, -1), q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    }
}

// ---- Triple Attack's clouds --------------------------------------------------------------------------------------

namespace {
// the client's Get_Angle: the heading of (x, y) in whole degrees (180 for none)
int clientHeading(float x, float y) {
    const float length = std::sqrt(x * x + y * y);
    if (length <= 0.0f) return 180;
    const float nx = x / length, ny = y / length;
    for (int angle = 0; angle <= 180; ++angle)
        if (nx >= cosDeg(static_cast<float>(angle))) return ny >= 0 ? angle : 360 - angle;
    return 180;
}
}  // namespace

CloudTrail::CloudTrail(double born, std::uint32_t seed, const Vec3& to) : born_(born), rnd_{seed}, to_(to) {}

void CloudTrail::launch() {
    for (int i = 0; i < 4; ++i) {
        Trail t;
        t.process = -rnd_.range(20);
        t.way = clientHeading(to_.x, to_.z);
        const float x = static_cast<float>(rnd_.range(100)) * 0.06f - 3.0f;
        const float z = static_cast<float>(rnd_.range(100)) * 0.06f - 3.0f;
        const float behind = static_cast<float>(rnd_.range(100)) * 0.15f;
        t.fromX = x - cosDeg(static_cast<float>(t.way)) * behind;
        t.fromZ = z - sinDeg(static_cast<float>(t.way)) * behind;
        t.up = static_cast<float>(rnd_.range(100)) * 0.04f + 8.0f;
        t.length = static_cast<float>(rnd_.range(100)) * 0.2f + 20.0f;
        t.toX = t.fromX, t.toZ = t.fromZ;
        trails_.push_back(t);
    }
}

void CloudTrail::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ <= 100) {
        if (ticks_ <= 1) launch();  // at its first two ticks (the new ones move from the next)
        for (std::size_t i = 0; i + (ticks_ <= 1 ? 4 : 0) < trails_.size(); ++i) {
            Trail& t = trails_[i];
            if (++t.process <= 0) continue;
            t.alpha = t.process < 6 ? t.alpha + 8 : std::max(0, t.alpha - 4);
            t.toX = t.length * cosDeg(static_cast<float>(t.way)) + t.fromX;
            t.toZ = t.length * sinDeg(static_cast<float>(t.way)) + t.fromZ;
        }
        ++ticks_;
    }
}

void CloudTrail::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    const auto world = [&](float x, float y, float z) {
        const Vec3 w = toWorld(Vec3{x, y, z});
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    for (const Trail& t : trails_) {
        if (t.alpha <= 0) continue;
        const float across = static_cast<float>((t.way + 90) % 360);
        for (int pass = 0; pass < 2; ++pass) {
            const float radius = pass == 0 ? 0.25f : 0.5f;
            Vec3 prevBase{}, prevTip{};
            for (int angle = 0; angle <= 360; angle += 72) {
                const float side = radius * cosDeg(static_cast<float>(angle));
                const float x = side * cosDeg(across), z = side * sinDeg(across);
                const float y = radius * sinDeg(static_cast<float>(angle)) - t.up;
                const Vec3 b = world(x + t.fromX, y, z + t.fromZ), tip = world(x + t.toX, y, z + t.toZ);
                if (angle > 0) {
                    Quad q;
                    q.tex = tex;
                    q.abgr = pass == 0 ? packColor(255, 255, 55, t.alpha) : packColor(255, 255, 200, t.alpha);
                    q.src = kSrcAlpha, q.dst = pass == 0 ? kInvSrcAlpha : kOne;
                    q.p[0] = prevTip, q.u[0] = 0, q.v[0] = 0;
                    q.p[1] = tip, q.u[1] = 1, q.v[1] = 0;
                    q.p[2] = prevBase, q.u[2] = 0, q.v[2] = 1;
                    q.p[3] = b, q.u[3] = 1, q.v[3] = 1;
                    out.add(q);
                }
                prevBase = b, prevTip = tip;
            }
        }
    }
}

// ---- Steel Body's bubbles -----------------------------------------------------------------------------------------

SteelBubbles::SteelBubbles(double born, double until, std::uint32_t seed, bool npc, int rings, bool doubleRed)
    : born_(born), until_(until), rnd_{seed},
      count_(doubleRed ? 8 : rings > 0 ? std::min(rings, 4) * 4 : npc ? 8 : 16), npc_(npc), double_(doubleRed) {
    static const float kAlphas[4] = {70, 130, 190, 250};
    static const float kDoubleAlphas[4] = {40, 80, 120, 160};
    for (int i = 0; i < count_; ++i) {  // four rings of four, the client's order of random numbers
        Bubble& b = bubbles_[i];
        b.y = -static_cast<float>(rnd_.range(10));
        b.picture = rnd_.range(5);
        b.angle = rnd_.range(360);
        b.alpha = double_ ? kDoubleAlphas[i % 4] : kAlphas[i % 4];
    }
}

void SteelBubbles::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    if (due - ticks_ > 200) ticks_ = due - 200;  // a long stall: they only cycle
    while (ticks_ < due) {
        for (int i = 0; i < count_; ++i) {
            Bubble& b = bubbles_[i];
            b.age += 1;
            if (b.age < 10) {
                b.alpha += 25;
            } else {
                b.alpha -= 12;
                if (b.alpha < 12) {  // it starts again
                    b.age = 0, b.alpha = 0;
                    b.angle = rnd_.range(360);
                    b.picture = rnd_.range(5);
                    b.y = -3.0f - static_cast<float>(rnd_.range(8));
                }
            }
        }
        ++ticks_;
    }
}

void SteelBubbles::draw(QuadBatch& out, const Texture* const pictures[5], const Vec3& base, const Vec3& camRight,
                        const Vec3& camUp, int camYaw) const {
    if (ticks_ < 1) return;
    struct Layer { int r, g, b; float scale; };
    static const Layer kBlue[1] = {{100, 100, 255, 1.0f}}, kNpc[1] = {{255, 20, 20, 1.0f}};
    static const Layer kDouble[3] = {{255, 100, 100, 1.0f}, {120, 0, 0, 1.2f}, {120, 0, 0, 2.0f}};
    const Layer* layers = double_ ? kDouble : npc_ ? kNpc : kBlue;
    const int nLayers = double_ ? 3 : 1;
    for (int l = 0; l < nLayers; ++l)
    for (int i = 0; i < count_; ++i) {
        const float h = (double_ ? 2.0f : 3.5f) * layers[l].scale * 0.70710678f * kWorldPerUnit;  // corners at 45..315
        const Bubble& b = bubbles_[i];
        const Texture* tex = pictures[b.picture];
        int alpha = std::clamp(static_cast<int>(b.alpha), 0, 255);
        if (double_) alpha = std::min<int>(alpha, static_cast<int>(ticks_));  // none brighter than its ticks
        if (!tex || alpha <= 0) continue;
        const Vec3 w = toWorld(Vec3{cosDeg(static_cast<float>(b.angle)) * 4.0f, b.y, sinDeg(static_cast<float>(b.angle)) * 4.0f});
        const Vec3 c{base.x + w.x, base.y + w.y, base.z + w.z};
        const auto at = [&](float x, float y) {
            return Vec3{c.x + camRight.x * x + camUp.x * y, c.y + camRight.y * x + camUp.y * y,
                        c.z + camRight.z * x + camUp.z * y};
        };
        const int difference = b.angle - camYaw;
        const bool front = (difference < 70 && difference > -80) || difference < -270 || difference > 270;
        const bool plain = b.picture == 0 || b.picture == 2;
        const float flip = plain == front ? 1.0f : -1.0f;  // the other way round: mirrored
        Quad q;
        q.tex = tex;
        q.abgr = packColor(layers[l].r, layers[l].g, layers[l].b, alpha);
        q.src = kSrcAlpha, q.dst = kOne;
        q.p[0] = at(-h * flip, h), q.u[0] = 0, q.v[0] = 0;
        q.p[1] = at(h * flip, h), q.u[1] = 1, q.v[1] = 0;
        q.p[2] = at(-h * flip, -h), q.u[2] = 0, q.v[2] = 1;
        q.p[3] = at(h * flip, -h), q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    }
}

// ---- Chain Combo's plates ------------------------------------------------------------------------------------------

HitPlates::HitPlates(double born, std::uint32_t seed, bool raid, bool white)
    : raid_(raid), white_(white), born_(born), rnd_{seed}, plates_(white ? 96 : 80) {
    for (Plate& p : plates_) {  // 20 (EF_TEIHIT1X 24) sets of 4, the client's order of random numbers
        p.process = raid ? -20 - rnd_.range(10) : -10 - rnd_.range(25);
        p.heading = rnd_.range(360);
        p.tilt = rnd_.range(360);
    }
}

void HitPlates::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ <= 90) {
        for (Plate& p : plates_) {
            p.process += 1;
            if (p.process > 0) p.distance += raid_ ? 2.0f : 3.0f;
            if (p.process >= 11 && p.process <= 20) p.alpha += 15;
            else p.alpha = std::max(0, p.alpha - 5);
        }
        ++ticks_;
    }
}

void HitPlates::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    const float width = raid_ ? 1.0f : 0.7f, half = raid_ ? 16.0f : 24.0f * 0.7f;
    for (const Plate& p : plates_) {
        if (p.alpha <= 0) continue;
        const float tc = cosDeg(static_cast<float>(p.tilt)), ts = sinDeg(static_cast<float>(p.tilt));
        const float hc = cosDeg(static_cast<float>(p.heading)), hs = sinDeg(static_cast<float>(p.heading));
        // (along, across) turned by the tilt into (out, y), then out turned by the heading into (x, z)
        const auto corner = [&](float along, float across) {
            const float o = along * tc - across * ts, y = along * ts + across * tc;
            const Vec3 w = toWorld(Vec3{o * hc, y, o * hs});
            return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
        };
        const float outer = half + p.distance, inner = p.distance - half;
        Quad q;
        q.tex = tex;
        q.abgr = raid_    ? packColor(65, 184, 240, std::min(p.alpha, 255))
                 : white_ ? packColor(255, 255, 255, std::min(p.alpha, 255))
                          : packColor(225, 225, 80, std::min(p.alpha, 255));
        q.src = kSrcAlpha, q.dst = kOne;
        // RenderTeiRect: one (0,1), two (1,1), three (1,0), four (0,0)
        q.p[0] = corner(inner, -width), q.u[0] = 0, q.v[0] = 0;   // four
        q.p[1] = corner(inner, width), q.u[1] = 1, q.v[1] = 0;    // three
        q.p[2] = corner(outer, -width), q.u[2] = 0, q.v[2] = 1;   // one
        q.p[3] = corner(outer, width), q.u[3] = 1, q.v[3] = 1;    // two
        out.add(q);
    }
}

// ---- Combo Finish's sparks ----------------------------------------------------------------------------------------

HitLineSparks::HitLineSparks(double born, std::uint32_t seed, int kind) : born_(born), kind_(kind), rnd_{seed} {}

void HitLineSparks::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ <= 200) {
        for (Line& l : lines_) {
            if (++l.process <= 0) continue;
            if (l.process > 35) l.alpha = std::max(0, l.alpha - 5);
            l.arcs[0] += 8.0f;
            if (l.arcs[0] > 180.0f) l.arcs[0] -= 180.0f, l.bounces[0] += 1;
            for (int i = 20; i > 0; --i) l.arcs[i] = l.arcs[i - 1], l.bounces[i] = l.bounces[i - 1];
        }
        if (ticks_ <= 3)  // four sparks a tick for its first four (they move from the next)
            for (int i = 0; i < 4; ++i) {
                Line l;
                l.process = -rnd_.range(26);
                l.alpha = rnd_.range(51) + 125;
                l.angle = rnd_.range(360);
                l.reach = static_cast<float>(rnd_.range(8) + 6);
                lines_.push_back(l);
            }
        ++ticks_;
    }
}

bool HitLineSparks::finished(double now) const {
    if (now < born_ || ticks_ <= 4) return false;
    if (ticks_ > 200) return true;
    for (const Line& l : lines_)
        if (l.alpha > 0) return false;
    return true;
}

Vec3 HitLineSparks::place(const Line& l, int back) const {
    float reach = 0.0f, scale = 1.0f;
    for (int b = 0; b < l.bounces[back]; ++b) {
        reach += l.reach * 2.0f * scale;
        scale *= 0.7f;
    }
    if (l.arcs[back] > 0.0f) reach += l.arcs[back] / 90.0f * (l.reach * scale);
    const float y = -l.reach * sinDeg(static_cast<float>(static_cast<int>(l.arcs[back]))) * 1.5f * scale;
    return Vec3{reach * cosDeg(static_cast<float>(l.angle)), y, reach * sinDeg(static_cast<float>(l.angle))};
}

void HitLineSparks::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    const auto world = [&](const Vec3& c) {
        const Vec3 w = toWorld(c);
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    for (const Line& l : lines_) {
        if (l.alpha <= 0 || l.process <= 0) continue;
        for (int back = 0; back < 20; ++back) {
            const int alpha = l.alpha - back * 5;
            if (alpha <= 0) break;
            const Vec3 a = place(l, back), b = place(l, back + 1);
            const int tail = (20 - back) * 7;
            const float across = static_cast<float>((clientHeading(a.x - b.x, a.z - b.z) + 90) % 360);
            Vec3 lastA{}, lastB{};
            for (int side = 0; side <= 3; ++side) {
                const float o = 0.1f * cosDeg(static_cast<float>(side * 120));
                const float up = 0.1f * sinDeg(static_cast<float>(side * 120));
                const float x = o * cosDeg(across), z = o * sinDeg(across);
                const Vec3 na = world(Vec3{a.x + x, a.y + up, a.z + z}), nb = world(Vec3{b.x + x, b.y + up, b.z + z});
                if (side > 0) {
                    Quad q;
                    q.tex = tex;
                    q.abgr = kind_ == 2 ? packColor(255, std::max(0, 200 - tail), std::max(0, 200 - tail), alpha)
                                        : packColor(255, 200, std::max(0, 150 - tail), alpha);
                    q.src = kSrcAlpha, q.dst = kOne;
                    q.p[0] = lastB, q.u[0] = 0, q.v[0] = 0;
                    q.p[1] = nb, q.u[1] = 1, q.v[1] = 0;
                    q.p[2] = lastA, q.u[2] = 0, q.v[2] = 1;
                    q.p[3] = na, q.u[3] = 1, q.v[3] = 1;
                    out.add(q);
                }
                lastA = na, lastB = nb;
            }
        }
    }
}

// ---- Venom Dust's sparks -------------------------------------------------------------------------------------------

void VenomSparks::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    if (due - ticks_ > 30) ticks_ = due - 30;  // (a cell can stand a while: only the last few sparks matter)
    while (ticks_ < due) {
        if (ticks_ % 5 == 0) {
            rnd_.range(360);  // (the client draws a heading, then sets it upright over it)
            Spark s;
            s.speed = static_cast<float>(rnd_.range(20) + 20) / 80.0f;
            s.accel = -(s.speed / 10.0f) * 0.5f;
            s.born = born_ + static_cast<double>(ticks_) * kTickSec;
            sparks_.push_back(s);
        }
        for (Spark& s : sparks_) {
            s.speed += s.accel;
            s.y -= s.speed;  // up
            s.roll += 3.0f;
            if (s.cnt == 8) s.alphaSpeed = -s.alpha / 2.0f;
            s.alpha = std::clamp(s.alpha + s.alphaSpeed, 0.0f, 254.0f);
            ++s.cnt;
        }
        sparks_.erase(std::remove_if(sparks_.begin(), sparks_.end(), [](const Spark& s) { return s.cnt > 10; }),
                      sparks_.end());
        ++ticks_;
    }
}

// ---- Pulse walls ----------------------------------------------------------------------------------------------------

PulseWall::PulseWall(Kind kind, double born, std::uint32_t seed) : kind_(kind), born_(born) {
    ClientRand rnd{seed};
    phase_ = rnd.range(360);
    alpha_ = kind == Kind::Sanctuary ? 120 : 30;
}

void PulseWall::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    const float top = kind_ == Kind::Magnus ? 50.0f : kind_ == Kind::Fog ? 32.0f : 16.0f;
    const int fades = kind_ == Kind::Magnus ? 864 : kind_ == Kind::Fog ? 29999 : 1880;
    // (a cell can stand for minutes: catch up at most a few seconds' ticks at once)
    if (due - ticks_ > 400) ticks_ = due - 400;
    while (ticks_ < due) {
        ++process_;
        if (++phase_ >= 360) phase_ -= 360;
        if (process_ > fades) alpha_ = std::max(0, alpha_ - 2);
        height_ = top * sinDeg(static_cast<float>(phase_)) * 0.35f + top * 0.65f;
        if (process_ < 90) height_ *= sinDeg(static_cast<float>(process_));
        ++ticks_;
    }
}

void PulseWall::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || alpha_ <= 0 || process_ < 1) return;
    const bool mag = kind_ == Kind::Magnus;
    const float half = mag ? 5.0f : 2.5f;
    const bool fog = kind_ == Kind::Fog;
    const int r = fog ? 80 : mag ? 255 : 235, g = fog ? 80 : 255, b = fog ? 80 : mag ? 255 : 235;
    const auto at = [&](float x, float z, float y) {
        const Vec3 w = toWorld(Vec3{x, y, z});
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    const float lo = -1.0f, hi = -1.0f - height_;
    const float c[4][2] = {{half, half}, {half, -half}, {-half, -half}, {-half, half}};  // c, a, b, d
    for (int i = 0; i < 4; ++i) {
        const float* p = c[i];
        const float* q = c[(i + 1) % 4];
        // RenderTeiRect(one=low1, two=low2, three=high2, four=high1) -> p0=four, p1=three, p2=one, p3=two
        Quad quad;
        quad.tex = tex;
        quad.abgr = packColor(r, g, b, alpha_);
        quad.src = kSrcAlpha, quad.dst = mag ? kOne : kInvSrcAlpha;
        quad.p[0] = at(p[0], p[1], hi), quad.u[0] = 0, quad.v[0] = 0;
        quad.p[1] = at(q[0], q[1], hi), quad.u[1] = 1, quad.v[1] = 0;
        quad.p[2] = at(p[0], p[1], lo), quad.u[2] = 0, quad.v[2] = 1;
        quad.p[3] = at(q[0], q[1], lo), quad.u[3] = 1, quad.v[3] = 1;
        out.add(quad);
    }
    if (fog)  // the two walls across: c to b and a to d, twice as bright
        for (int i = 0; i < 2; ++i) {
            const float* p = c[i];
            const float* q = c[i + 2];
            Quad quad;
            quad.tex = tex;
            quad.abgr = packColor(r, g, b, std::min(255, alpha_ * 2));
            quad.src = kSrcAlpha, quad.dst = kInvSrcAlpha;
            quad.p[0] = at(p[0], p[1], hi), quad.u[0] = 0, quad.v[0] = 0;
            quad.p[1] = at(q[0], q[1], hi), quad.u[1] = 1, quad.v[1] = 0;
            quad.p[2] = at(p[0], p[1], lo), quad.u[2] = 0, quad.v[2] = 1;
            quad.p[3] = at(q[0], q[1], lo), quad.u[3] = 1, quad.v[3] = 1;
            out.add(quad);
        }
}

// ---- The spreading ground flash -------------------------------------------------------------------------------------

AuraSheet::AuraSheet(double born, int type) : born_(born) {
    if (type == 3 || type == 6) slowAt_ = 10, fadeAt_ = 30;
    switch (type) {
        case 4: r_ = 0xff, g_ = 0x8c, b_ = 0x8c; break;
        case 5: r_ = 0xd2, g_ = 0xfa, b_ = 0xd2; break;
        case 6: r_ = g_ = b_ = 10; break;
        case 7: r_ = 0xfa, g_ = 0xd2, b_ = 0x8c; break;
        case 8: r_ = 0x8c, g_ = 0xff, b_ = 0x8c; break;
        default: break;
    }
}

const char* AuraSheet::wave(int type) {
    switch (type) {
        case 0: return "effect/hunter_detecting.wav";
        case 2: return "effect/priest_benedictio.wav";
        case 4: return "effect/cru_grand cross.wav";
        case 5: return "effect/analyze.wav";
        default: return nullptr;
    }
}

void AuraSheet::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 57) {
        if (ticks_ == slowAt_) speed_ = 0.1f, growth_ = 0.1f / 30.0f;
        speed_ += growth_;
        width_ += speed_;
        if (ticks_ == fadeAt_) fade_ = -alpha_ / static_cast<float>(57 - fadeAt_);
        alpha_ = std::clamp(alpha_ + fade_, 0.0f, 254.0f);
        ++ticks_;
    }
}

void AuraSheet::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1 || alpha_ <= 0.0f) return;
    const auto at = [&](float x, float z) {
        const Vec3 w = toWorld(Vec3{x, -5.0f, z});
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    const float s = width_;
    Quad q;
    q.tex = tex;
    q.abgr = packColor(r_, g_, b_, static_cast<int>(alpha_));
    q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
    q.p[0] = at(-s, -s), q.u[0] = 0, q.v[0] = 0;
    q.p[1] = at(s, -s), q.u[1] = 1, q.v[1] = 0;
    q.p[2] = at(-s, s), q.u[2] = 0, q.v[2] = 1;
    q.p[3] = at(s, s), q.u[3] = 1, q.v[3] = 1;
    out.add(q);
}

// ---- Bands --------------------------------------------------------------------------------------------------------

namespace {
// X(lat) then Y(lon), the rows a point (x, y, z) is taken by: x*r0 + y*r1 + z*r2
void bandTurn(float lat, float lon, float r[3][3]) {
    const float cx = cosDeg(lat), sx = sinDeg(lat), cy = cosDeg(lon), sy = sinDeg(lon);
    const float t[3][3] = {{cy, 0, -sy}, {sx * sy, cx, sx * cy}, {cx * sy, -sx, cx * cy}};
    std::copy(&t[0][0], &t[0][0] + 9, &r[0][0]);
}
}  // namespace

// ---- Sparkles circling a unit ----------------------------------------------------------------------------------------

OrbitSparkles::OrbitSparkles(Kind kind, double born, std::uint32_t seed) : kind_(kind), born_(born), rnd_{seed} {
    duration_ = kind == Kind::Cone ? 200 : kind == Kind::Sphere ? 500 : kind == Kind::Warp ? 80 : 100;
    if (kind == Kind::Exit || kind == Kind::HealSp) {
        static constexpr float kExit[1][3] = {{4.5f, 35, 90}};
        static constexpr float kSp[3][3] = {{2.5f, 15, 16}, {3.5f, 25, 32}, {4.5f, 35, 64}};
        const bool sp = kind == Kind::HealSp;
        for (int i = 0; i < (sp ? 3 : 1); ++i) {
            const float* p = sp ? kSp[i] : kExit[i];
            Band b;
            b.duration = 100;
            b.longitude[1] = sp ? 5.0f : 0.0f;
            b.outer[0] = b.inner[0] = p[0];
            b.height[0] = p[1];
            b.alpha = 0, b.maxAlpha = p[2], b.alphaSpeed = p[2] / 30.0f;
            b.fadeOutCnt = 80;
            pillars_.push_back(b);
        }
    }
}

void OrbitSparkles::launch(Orbiter o, float fromY, float fromOut) {
    const float h = static_cast<float>(static_cast<int>(o.heading[0]));
    o.lift[0] = sinDeg(h) * fromOut, o.lift[1] = fromY, o.lift[2] = cosDeg(h) * fromOut;
    orbiters_.push_back(o);
}

void OrbitSparkles::rising(int sprite, int duration) {
    rnd_.next();
    Orbiter o;
    o.sprite = sprite, o.duration = duration;
    o.heading[0] = static_cast<float>(rnd_.range(360));
    o.radius[0] = 3.0f;
    o.rise[0] = -1.2f, o.rise[1] = (1.2f / duration) / 1.5f;
    o.size = 0.55f;
    o.fadeOutCnt = duration - duration / 3;
    launch(o, 0.0f, 3.0f);
}

bool OrbitSparkles::finished(double now) const {
    if (now < born_ || ticks_ < duration_) return false;
    for (const Orbiter& o : orbiters_)
        if (o.cnt <= o.duration && o.alpha > 0.0f) return false;
    return true;
}

void OrbitSparkles::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 600) {
        const int t = static_cast<int>(ticks_);
        if (t < duration_) {
            switch (kind_) {
                case Kind::Exit: if (t % 9 == 0) rising(0, 50); break;
                case Kind::HealSp: if ((t & 1) == 0) rising(1, 30); break;
                case Kind::Sphere:
                    if (t % 10 == 0) {
                        duration_ = 500 - t;
                        Orbiter o;
                        o.duration = 300, o.size = 1.2f;
                        o.radius[0] = 0.1f, o.radius[1] = 0.15f;
                        o.rise[0] = 0.15f;
                        o.heading[0] = 2, o.heading[1] = 8, o.heading[2] = -0.01f;
                        o.changeAt = 95, o.change[0] = -0.15f, o.change[1] = 0;
                        launch(o, -30.0f, 0.1f);
                    }
                    break;
                case Kind::Warp:
                    if (t % 20 == 0) rings_.push_back(FlatRing{});
                    if ((t & 1) == 0) {
                        const int band = rnd_.range(200) / 100;
                        const float radius = band * 0.7f + 1.0f;
                        Orbiter o;
                        o.duration = 40, o.size = 0.2f, o.fadeOutCnt = 40 - 40 / 3;
                        o.radius[0] = radius;
                        o.heading[0] = static_cast<float>(rnd_.range(360)), o.heading[1] = band * 3.0f + 3.0f;
                        const float rise = (60 - rnd_.range(240)) / 100.0f;
                        o.rise[0] = rise, o.rise[1] = -(rise / 40.0f) * 0.5f;
                        launch(o, 0.0f, radius);
                    }
                    break;
                case Kind::Cone:
                    if (t % 130 == 0) {
                        Orbiter o;
                        o.duration = 300, o.size = 1.2f;
                        o.radius[0] = 0.1f, o.radius[1] = 0.2f;
                        o.rise[0] = 0.1f, o.rise[1] = 0.005f;
                        o.heading[0] = 2, o.heading[1] = 15, o.heading[2] = -0.01f;
                        launch(o, -30.0f, 0.1f);
                    }
                    break;
            }
        }
        const long left = duration_ - t;
        for (Band& b : pillars_) b.tick(left);
        if (t >= duration_) rings_.clear();  // (they go with the effect)
        for (FlatRing& r : rings_) {
            r.radius[1] += r.radius[2];
            r.radius[0] += r.radius[1];
            if (r.cnt == r.fadeOutCnt) r.alphaSpeed = -r.alpha / 40.0f;
            r.alpha = std::clamp(r.alpha + r.alphaSpeed, 0.0f, 254.0f);
            ++r.cnt;
        }
        for (Orbiter& o : orbiters_) {
            if (o.cnt > o.duration) continue;
            o.radius[1] += o.radius[2];
            o.rise[0] += o.rise[1];
            o.heading[1] += o.heading[2];
            o.radius[0] += o.radius[1];
            o.heading[0] += o.heading[1];
            o.lift[1] += o.rise[0];
            if (o.cnt == o.changeAt) o.radius[1] = o.change[0], o.radius[2] = o.change[1];
            // one that would outlast the effect fades out with it
            if (!o.fading && left > 0 && o.duration - o.cnt > left + 1) {
                o.fading = true;
                o.alphaSpeed = -o.alpha / static_cast<float>(left);
            }
            if (o.cnt == o.fadeOutCnt) o.alphaSpeed = -o.alpha / static_cast<float>(std::max(1, o.duration - o.cnt));
            o.alpha = std::clamp(o.alpha + o.alphaSpeed, 0.0f, 254.0f);
            ++o.cnt;
        }
        ++ticks_;
    }
}

void OrbitSparkles::drawRings(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    for (const FlatRing& r : rings_) {
        if (r.cnt < 1 || r.alpha <= 0.0f) continue;
        const float radius = r.radius[0], inner = radius - std::min(radius, 10.0f);
        const auto point = [&](float size, float deg) {
            const Vec3 w = toWorld(Vec3{size * cosDeg(deg), 0.0f, size * sinDeg(deg)});
            return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
        };
        float u = 0.0f;
        for (float a = 0.0f; a <= 360.0f - 22.5f; a += 22.5f) {
            const float across = u + 0.25f;
            const float a0 = static_cast<float>(static_cast<int>(a)), a1 = static_cast<float>(static_cast<int>(a + 22.5f));
            Quad q;
            q.tex = tex;
            q.abgr = packColor(255, 255, 255, static_cast<int>(r.alpha));
            q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
            q.p[0] = point(radius, a0), q.u[0] = u, q.v[0] = 0;
            q.p[1] = point(radius, a1), q.u[1] = across, q.v[1] = 0;
            q.p[2] = point(inner, a0), q.u[2] = u, q.v[2] = 1;
            q.p[3] = point(inner, a1), q.u[3] = across, q.v[3] = 1;
            out.add(q);
            u = across >= 1.0f ? 0.0f : across;
        }
    }
}

void OrbitSparkles::drawPillars(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    for (const Band& b : pillars_)
        if (kind_ == Kind::HealSp) b.draw(out, tex, base, 0x20, 0xb0, 0xe8);
        else b.draw(out, tex, base);
}

bool Band::tick(long left) {
    rise[0] += rise[1];
    for (float* s : {height, outer, inner}) s[1] += s[2];
    longitude[1] += longitude[2];
    longitude[0] += longitude[1];
    float r[3][3];
    bandTurn(static_cast<float>(static_cast<int>(latitude)), static_cast<float>(static_cast<int>(longitude[0])), r);
    for (int k = 0; k < 3; ++k) moved[k] += -rise[0] * r[1][k];  // (0, -rise, 0) turned
    longitude[0] += longitude[1];  // (the client turns it twice a tick)
    for (float* s : {outer, inner, height}) s[0] += s[1];
    height[0] = std::min(height[0], maxHeight);
    if (shrinks && cnt == fadeOutCnt) outer[1] = -outer[0] / static_cast<float>(duration - cnt + 1);
    if (!cutShort && duration - cnt > left + 1 && left > 0) {
        cutShort = true;
        alphaSpeed = -alpha / static_cast<float>(left);
    }
    if (cnt == fadeOutCnt) alphaSpeed = -alpha / static_cast<float>(std::max(1, duration - cnt));
    alpha = std::clamp(alpha + alphaSpeed, 0.0f, maxAlpha);
    ++cnt;
    return cnt <= duration;
}

void Band::draw(QuadBatch& out, const Texture* tex, const Vec3& base, int red, int green, int blue) const {
    if (!tex || cnt < 1 || alpha <= 0.0f) return;
    float r[3][3];
    bandTurn(static_cast<float>(static_cast<int>(latitude)), static_cast<float>(static_cast<int>(longitude[0])), r);
    const auto point = [&](float size, float deg, float y) {
        const float p[3] = {size * cosDeg(deg), y, size * sinDeg(deg)};
        Vec3 c{};
        float* cc[3] = {&c.x, &c.y, &c.z};
        for (int k = 0; k < 3; ++k) *cc[k] = p[0] * r[0][k] + p[1] * r[1][k] + p[2] * r[2][k] + lift[k] + moved[k];
        const Vec3 w = toWorld(c);
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    float u = 0.0f;
    for (int a = 0; a <= 360 - 36; a += 36) {
        const float a0 = static_cast<float>(a), a1 = static_cast<float>(a + 36), across = u + 0.25f;
        Quad q;
        q.tex = tex;
        q.abgr = packColor(red, green, blue, static_cast<int>(alpha));
        q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
        q.p[0] = point(outer[0], a0, -height[0]), q.u[0] = u, q.v[0] = 0;
        q.p[1] = point(outer[0], a1, -height[0]), q.u[1] = across, q.v[1] = 0;
        q.p[2] = point(inner[0], a0, 0), q.u[2] = u, q.v[2] = 1;
        q.p[3] = point(inner[0], a1, 0), q.u[3] = across, q.v[3] = 1;
        out.add(q);
        u = across >= 1.0f ? 0.0f : across;
    }
}

RingStack::RingStack(double born) : born_(born) {
    for (int i = 0; i < 3; ++i) {
        Band b;
        b.duration = 8000;
        b.longitude[1] = -3.0f;
        b.outer[0] = static_cast<float>(i + 4);
        b.inner[0] = static_cast<float>(i) + 2.5f;
        b.height[0] = static_cast<float>((6 - 2 * i) * (4 - i) + 1) + 2.5f;
        b.alpha = 240.0f;
        bands_.push_back(b);
    }
}

void RingStack::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    if (due - ticks_ > 400) ticks_ = due - 400;  // (only the turn depends on it: catch up a few seconds at most)
    while (ticks_ < due && ticks_ < 8000) {
        for (Band& b : bands_) b.tick(8000 - ticks_);
        ++ticks_;
    }
}

void Revive::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 400) {
        if (ticks_ < 250 && ticks_ % 25 == 0) {
            const bool first = ticks_ == 0;
            Band b;
            b.duration = first ? 250 : 60;
            b.longitude[1] = 1.5f, b.longitude[2] = 0.03f;
            b.outer[0] = first ? 11.0f : 10.5f;
            b.inner[0] = 7.5f;
            if (!first) b.outer[1] = b.inner[1] = -0.12f, b.outer[2] = b.inner[2] = 0.003f;
            b.height[0] = 7.5f;
            b.alpha = 240.0f;
            b.fadeOutCnt = b.duration - b.duration / (first ? 10 : 2);
            bands_.push_back(b);
        }
        const long left = 250 - ticks_;
        bands_.erase(std::remove_if(bands_.begin(), bands_.end(), [&](Band& b) { return !b.tick(left); }), bands_.end());
        ++ticks_;
    }
}

void BandSet::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    if (kind_ == 3 && due - ticks_ > 400) ticks_ = std::max(ticks_, due - 400);  // (only the turn depends on it)
    while (ticks_ < due && ticks_ < life()) {
        if (ticks_ == 0 && kind_ == 0) {
            Band b;
            b.duration = 60, b.shrinks = true, b.longitude[1] = 2.0f;
            b.outer[0] = b.inner[0] = 4.0f;
            b.height[1] = 5.0f, b.height[2] = 0.25f;
            b.fadeOutCnt = 0;
            bands_.push_back(b);
        } else if (ticks_ == 0 && kind_ == 1) {
            Band ring;
            ring.duration = 55, ring.rise[1] = -0.00007f, ring.longitude[1] = -10.0f;
            ring.outer[0] = 6.0f, ring.outer[1] = 0.08f, ring.inner[0] = 5.0f;
            ring.height[0] = 6.5f, ring.height[1] = -0.1f;
            ring.alpha = 5.0f, ring.maxAlpha = 245.0f, ring.alphaSpeed = 10.0f, ring.fadeOutCnt = 55 - 11;
            bands_.push_back(ring);
            Band pillar;  // (its pieces every 45: drawn every 36 here, as all bands)
            const float slowing = -2.5f / 55.0f;
            pillar.duration = 55, pillar.longitude[1] = 10.0f;
            pillar.outer[0] = pillar.inner[0] = 4.5f;
            pillar.height[1] = 2.5f, pillar.height[2] = slowing + slowing;
            pillar.alpha = 160.0f, pillar.fadeOutCnt = 55 - 18;
            bands_.push_back(pillar);
        } else if (kind_ == 2) {
            Band b;
            b.duration = 50;
            b.inner[0] = b.outer[0] = 4.5f;
            b.height[0] = 10.0f, b.height[1] = 1.0f, b.height[2] = 0.01f;
            b.alpha = 0.0f, b.maxAlpha = 90.0f, b.alphaSpeed = 90.0f / 20.0f, b.fadeOutCnt = 50 - 10;
            bands_.push_back(b);
        } else if (ticks_ == 0 && kind_ == 3) {
            for (int i = 0; i < 3; ++i) {
                Band b;
                b.duration = 8000, b.longitude[1] = -3.0f;
                b.outer[0] = static_cast<float>(i + 4), b.inner[0] = static_cast<float>(i) + 2.5f;
                b.height[0] = static_cast<float>((6 - 2 * i) * (4 - i) + 1) + 2.5f;
                b.alpha = 240.0f;
                bands_.push_back(b);
            }
        }
        const long left = life() - ticks_;
        bands_.erase(std::remove_if(bands_.begin(), bands_.end(), [&](Band& b) { return !b.tick(left); }), bands_.end());
        ++ticks_;
    }
    if (ticks_ >= life()) bands_.clear();
}

// ---- Blitz Beat -----------------------------------------------------------------------------------------------------

BlitzBeat::BlitzBeat(double born, std::uint32_t seed, float facing, int hits)
    : born_(born), rnd_{seed}, facing_(facing), hits_(hits) {}

void BlitzBeat::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    const int face = static_cast<int>(facing_);
    float yr[3][3];
    bandTurn(0.0f, static_cast<float>(face), yr);  // Y(facing): (0,0,z) -> z * yr[2]
    while (ticks_ < due && ticks_ < 260) {
        const long tick = ticks_;
        if (tick == 0)
            for (int i = 0; i < 10; ++i) {
                Streak s;
                const float spin = static_cast<float>(rnd_.range(360));
                for (int k = 0; k < 3; ++k) s.moved[k] = 15.0f * yr[2][k];
                s.start[0] = sinDeg(spin) * 3.5f, s.start[1] = -7.0f, s.start[2] = cosDeg(spin) * -3.5f;
                s.width = static_cast<float>(rnd_.range(40) + 20) / 10.0f;
                streaks_.push_back(s);
            }
        if (tick > 35 && tick < 250 && tick % 3 == 0 && beats_ < hits_) {
            const int driftX = rnd_.range(10), driftY = rnd_.range(20);
            rnd_.next();
            float xr[3][3];
            bandTurn(-90.0f, static_cast<float>(face), xr);
            Band b;
            b.duration = 12;
            b.longitude[0] = static_cast<float>(face);
            b.latitude = -90.0f;
            for (int k = 0; k < 3; ++k) b.moved[k] = -2.0f * xr[1][k] + 1.0f * xr[2][k];
            b.lift[0] = static_cast<float>((driftX + 1) / 5);
            b.lift[1] = static_cast<float>((driftY + 1) / 2 - 12);
            b.rise[0] = 0.4f, b.rise[1] = -(0.4f / 12.0f) * 0.5f;
            b.outer[0] = 1.5f, b.inner[0] = 0.5f, b.height[0] = 3.5f;
            b.fadeOutCnt = 6;
            bands_.push_back(b);
            ++beats_;
        }
        for (Streak& s : streaks_) {
            if (s.cnt == 10) s.speed = -0.3f, s.accel = 0.001f;
            s.widthSpeed += s.widthAccel;
            s.speed += s.accel;
            for (int k = 0; k < 3; ++k) s.moved[k] += s.speed * yr[2][k];
            s.width += s.widthSpeed;
            if (s.cnt == 18) s.alphaSpeed = -s.alpha / 2.0f;
            s.alpha = std::clamp(s.alpha + s.alphaSpeed, 0.0f, 250.0f);
            ++s.cnt;
        }
        streaks_.erase(std::remove_if(streaks_.begin(), streaks_.end(), [](const Streak& s) { return s.cnt > 20; }),
                       streaks_.end());
        const long left = 250 - tick;
        bands_.erase(std::remove_if(bands_.begin(), bands_.end(), [&](Band& b) { return !b.tick(left); }), bands_.end());
        ++ticks_;
    }
}

void BlitzBeat::drawStreaks(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    float yr[3][3];
    bandTurn(0.0f, static_cast<float>(static_cast<int>(facing_)), yr);
    for (const Streak& s : streaks_) {
        if (s.alpha <= 0.0f || s.cnt < 1) continue;
        const float w = s.width, h = 0.2f;
        const auto at = [&](float x, float y, float z) {
            Vec3 c{};
            float* cc[3] = {&c.x, &c.y, &c.z};
            for (int k = 0; k < 3; ++k) *cc[k] = x * yr[0][k] + y * yr[1][k] + z * yr[2][k] + s.start[k] + s.moved[k];
            const Vec3 wv = toWorld(c);
            return Vec3{base.x + wv.x, base.y + wv.y, base.z + wv.z};
        };
        for (int plane = 0; plane < 2; ++plane) {
            // corners one (-h, w) two (-h, -w) three (h, w) four (h, -w) across x (plane 0) or y (plane 1)
            const auto c = [&](float a, float z) { return plane == 0 ? at(a, 0, z) : at(0, a, z); };
            Quad q;
            q.tex = tex;
            q.abgr = packColor(255, 255, 255, static_cast<int>(s.alpha));
            q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
            q.p[0] = c(h, w), q.u[0] = 0, q.v[0] = 0;     // three
            q.p[1] = c(h, -w), q.u[1] = 1, q.v[1] = 0;    // four
            q.p[2] = c(-h, w), q.u[2] = 0, q.v[2] = 1;    // one
            q.p[3] = c(-h, -w), q.u[3] = 1, q.v[3] = 1;   // two
            out.add(q);
        }
    }
}

// ---- Remove Trap ----------------------------------------------------------------------------------------------------

void RemoveTrap::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 70) {
        if (ticks_ == 0 || ticks_ == 7)
            for (int i = 0; i < 12; ++i) {
                rnd_.next();
                Orbit o;
                o.falling = static_cast<float>(rnd_.range(10)) / 1000.0f + 0.08f;
                o.heading = static_cast<float>(rnd_.range(360));
                orbits_.push_back(o);
            }
        for (Orbit& o : orbits_) {
            if (o.cnt > 50) continue;
            o.rise += o.falling;
            o.radius += 0.2f;
            o.y += o.rise;
            if (o.cnt == 35) o.alphaSpeed = -o.alpha / 15.0f;
            o.alpha = std::clamp(o.alpha + o.alphaSpeed, 0.0f, 254.0f);
            ++o.cnt;
        }
        ++ticks_;
    }
}

// ---- The cold hit ---------------------------------------------------------------------------------------------------

bool ColdHit::Pic::step() {
    if (tick > duration) return false;
    if (!shard && tick == 10) widthSpeed = heightSpeed = 0.5f;
    speed += accel;
    width += widthSpeed, height += heightSpeed;
    movedX += sinDeg(static_cast<float>(static_cast<int>(heading))) * speed;
    movedY -= cosDeg(static_cast<float>(static_cast<int>(heading))) * speed;
    if (tick == fadeOut) alphaSpeed = -alpha / static_cast<float>(duration - tick);
    alpha = std::clamp(alpha + alphaSpeed, 0.0f, 254.0f);
    ++tick;
    return true;
}

ColdHit::ColdHit(double born, std::uint32_t seed) : born_(born), rnd_{seed} {}

void ColdHit::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 50) {
        const int t = ticks_++;
        if (t == 0)
            for (int i = 0; i < 9; ++i) {
                Pic s;
                s.shard = true;
                s.duration = 15;
                const float degree = static_cast<float>(i * 40);
                s.heading = degree - 15.0f + static_cast<float>(rnd_.range(60));
                if (i % 3 == 0) {
                    s.height = static_cast<float>(rnd_.range(10) + 100), s.width = 10;
                    s.speed = static_cast<float>(rnd_.range(45) / 10) + 12.8f;
                } else {
                    s.height = static_cast<float>(rnd_.range(5) + 45), s.width = 4;
                    s.speed = static_cast<float>(rnd_.range(45) / 10) + 4.8f;
                }
                s.accel = -(s.speed / 15.0f) / 1.5f;
                const float spread = static_cast<float>(rnd_.range(5));
                s.x = sinDeg(degree) * spread;
                s.y = cosDeg(degree) * -spread - 20.0f;
                s.alpha = 200;
                s.fadeOut = 5;
                pics_.push_back(s);
            }
        if (t == 0 || t == 7) {
            Pic p;
            p.duration = 25;
            p.speed = 0.85f;
            p.heading = static_cast<float>(rnd_.range(40) - 20);
            p.width = p.height = 1;
            p.widthSpeed = p.heightSpeed = 6;
            p.fadeOut = 25 - 25 / 3;
            pics_.push_back(p);
        }
        for (Pic& p : pics_) p.step();
        pics_.erase(std::remove_if(pics_.begin(), pics_.end(), [](const Pic& p) { return p.tick > p.duration; }),
                    pics_.end());
    }
}

void ColdHit::draw(QuadBatch& out, const Texture* ice, const Texture* smoke, const Vec3& base, const Vec3& camRight,
                   const Vec3& camUp, float k) const {
    for (const Pic& p : pics_) {
        const Texture* tex = p.shard ? ice : smoke;
        if (!tex || p.tick < 1 || p.alpha <= 0) continue;
        const float cx = p.x + p.movedX, cy = p.y + p.movedY;
        const float sn = p.shard ? sinDeg(static_cast<float>(static_cast<int>(p.heading))) : 0.0f;
        const float cs = p.shard ? cosDeg(static_cast<float>(static_cast<int>(p.heading))) : 1.0f;
        // a point (px, py) on the screen about the picture's middle, turned by its roll (screen y down)
        const auto at = [&](float px, float py) {
            const float sx = (cx + px * cs - py * sn) * k, sy = -(cy + py * cs + px * sn) * k;
            return Vec3{base.x + camRight.x * sx + camUp.x * sy, base.y + camRight.y * sx + camUp.y * sy,
                        base.z + camRight.z * sx + camUp.z * sy};
        };
        Quad q;
        q.tex = tex;
        q.abgr = packColor(255, 255, 255, static_cast<int>(p.alpha));
        q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
        if (p.shard) {
            // a diamond: each half a triangle from its side corner to the middle edge (tip to tip)
            const float hh = p.height * 0.5f, hw = p.width * 0.5f, notch = hh / 1.2f;
            for (int side = 0; side < 2; ++side) {
                const float x = side ? hw : -hw, y = side ? hh - notch : notch - hh;
                q.p[0] = at(0, -hh), q.u[0] = 0.5f, q.v[0] = 0;
                q.p[1] = at(x, y), q.u[1] = side ? 1.0f : 0.0f, q.v[1] = 0.5f;
                q.p[2] = at(0, hh), q.u[2] = 0.5f, q.v[2] = 1;
                q.p[3] = q.p[2], q.u[3] = q.u[2], q.v[3] = q.v[2];
                out.add(q);
            }
        } else {
            const float w = p.width, foot = p.height, head = -p.height;
            q.p[0] = at(-w, head), q.u[0] = 0, q.v[0] = 0;
            q.p[1] = at(w, head), q.u[1] = 1, q.v[1] = 0;
            q.p[2] = at(-w, foot), q.u[2] = 0, q.v[2] = 1;
            q.p[3] = at(w, foot), q.u[3] = 1, q.v[3] = 1;
            out.add(q);
        }
    }
}

// ---- Sightrasher ----------------------------------------------------------------------------------------------------

void SightRasher::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 100) {
        const int tick = static_cast<int>(ticks_);
        if (tick % 5 == 0 && tick < 20) {
            const float reach = static_cast<float>(tick / 5 + 5);
            for (int shadow = 0; shadow < 2; ++shadow)
                for (int i = 0; i < 8; ++i) {
                    const float angle = static_cast<float>(i * -45), sn = sinDeg(angle), cs = cosDeg(angle);
                    Drifter d;
                    d.shadow = shadow != 0;
                    d.launched = tick;
                    d.duration = 85 - tick;
                    d.lift[0] = reach * sn, d.lift[1] = shadow ? 0.0f : static_cast<float>(tick / 3 - 20),
                    d.lift[2] = -reach * cs;
                    d.vel[0] = sn, d.vel[2] = -cs;
                    if (!shadow) rnd_.range(2);  // its frame pace (3 or 4 ticks)
                    d.size = shadow ? 1.0f - tick / 30.0f : 2.5f - tick / 10.0f;
                    d.alpha = static_cast<float>((75 - tick) * 2);
                    d.changeAt = 35 - tick;
                    d.newVel[0] = sn * 0.5f, d.newVel[2] = cs * -0.5f;
                    d.fadeOut = 65 - tick;
                    drifters_.push_back(d);
                }
        }
        if (tick == 10) ringCnt_ = 0;
        for (Drifter& d : drifters_) {
            if (d.cnt == d.changeAt) {
                std::copy(d.newVel, d.newVel + 3, d.vel);
                d.acc[0] = -0.004f, d.acc[2] = 0.004f;
            }
            for (int k = 0; k < 3; ++k) d.vel[k] += d.acc[k], d.moved[k] += d.vel[k];
            if (d.cnt == d.fadeOut) d.alphaSpeed = -d.alpha / static_cast<float>(d.duration - d.cnt);
            d.alpha = std::clamp(d.alpha + d.alphaSpeed, 0.0f, 254.0f);
            ++d.cnt;
        }
        drifters_.erase(std::remove_if(drifters_.begin(), drifters_.end(), [](const Drifter& d) { return d.cnt > d.duration; }),
                        drifters_.end());
        if (ringCnt_ >= 0 && ringCnt_ <= 30) {
            ringSpeed_ += -(2.5f / 30.0f) / 1.5f;
            ringRadius_ += ringSpeed_;
            if (ringCnt_ == 20) ringFade_ = -ringAlpha_ / 10.0f;
            ringAlpha_ = std::clamp(ringAlpha_ + ringFade_, 0.0f, 254.0f);
            ++ringCnt_;
        }
        ++ticks_;
    }
}

void SightRasher::drawRing(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ringCnt_ < 1 || ringCnt_ > 30 || ringAlpha_ <= 0.0f) return;
    // flat on the ground, from its radius out to 10 past it (its width is -10)
    const float inner = ringRadius_ + 10.0f, outer = ringRadius_;
    const auto at = [&](float size, float deg) {
        const Vec3 w = toWorld(Vec3{size * cosDeg(deg), 0.0f, size * sinDeg(deg)});
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    float u = 0.0f;
    for (int a = 0; a < 360; a += 36) {
        const float a0 = static_cast<float>(a), a1 = static_cast<float>(a + 36), across = u + 0.25f;
        Quad q;
        q.tex = tex;
        q.abgr = packColor(255, 255, 255, static_cast<int>(ringAlpha_));
        q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
        q.p[0] = at(outer, a0), q.u[0] = u, q.v[0] = 0;
        q.p[1] = at(outer, a1), q.u[1] = across, q.v[1] = 0;
        q.p[2] = at(inner, a0), q.u[2] = u, q.v[2] = 1;
        q.p[3] = at(inner, a1), q.u[3] = across, q.v[3] = 1;
        out.add(q);
        u = across >= 1.0f ? 0.0f : across;
    }
}

// ---- Camera-facing sheets -------------------------------------------------------------------------------------------

const std::vector<std::string>& FacingSheets::pictures(const Sheet& s) const {
    static const std::vector<std::string> kSets[] = {
        {"water_out_a.bmp", "water_out_b.bmp", "water_out_c.bmp"},
        {"thunder_pang.bmp"},
        {"thunder_plazma_blast_a.bmp", "thunder_plazma_blast_b.bmp", "thunder_ball_d.bmp", "thunder_ball_e.bmp",
         "thunder_ball_f.bmp"},
        {"fire_ivy.bmp"},
    };
    return kSets[s.set];
}

void CurseSheet::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 150) {
        // (its own time is 9999: it fades out over what is left of the effect's from its first tick)
        if (ticks_ == 0) fade_ = -alpha_ / 149.0f;
        longitude_ += 4.5f;
        alpha_ = std::max(0.0f, alpha_ + fade_);
        ++ticks_;
    }
}

void CurseSheet::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex || ticks_ < 1 || alpha_ <= 0.0f) return;
    const float yaw = static_cast<float>(static_cast<int>(longitude_));
    const float cy = cosDeg(yaw), sy = sinDeg(yaw);
    // (0, y, z) turned about the up axis, 30 up: z runs across, y up and down 4 either way
    const auto at = [&](float y, float z) {
        const Vec3 w = toWorld(Vec3{z * sy, y - 30.0f, z * cy});
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    Quad q;
    q.tex = tex;
    q.abgr = packColor(255, 255, 255, static_cast<int>(alpha_));
    q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
    q.p[0] = at(-4, 4), q.u[0] = 0, q.v[0] = 0;
    q.p[1] = at(-4, -4), q.u[1] = 1, q.v[1] = 0;
    q.p[2] = at(4, 4), q.u[2] = 0, q.v[2] = 1;
    q.p[3] = at(4, -4), q.u[3] = 1, q.v[3] = 1;
    out.add(q);
}

void FacingSheets::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 250) {
        const int tick = static_cast<int>(ticks_);
        if ((kind_ == Kind::WaterSplash || kind_ == Kind::FireIvy) && tick == 0) {
            Sheet s;
            s.duration = 250, s.w = s.h = 3.5f, s.driftY = -25.0f / 250.0f, s.animSpeed = 5;
            s.set = kind_ == Kind::FireIvy ? 3 : 0;
            sheets_.push_back(s);
        }
        if (kind_ == Kind::JupitelHit && tick % 20 == 0) {
            Sheet s;
            s.duration = 10, s.ws = s.hs = 2.5f, s.stopAt = 10, s.fadeAt = 1, s.set = 1;
            sheets_.push_back(s);
        }
        if (kind_ == Kind::JupitelHit && tick == 10) {
            Sheet s;
            s.duration = 300, s.w = s.h = 7.5f, s.animSpeed = 1, s.set = 2;
            sheets_.push_back(s);
        }
        const int left = 250 - tick;
        for (Sheet& s : sheets_) {
            if (s.cnt == s.stopAt) s.ws = s.hs = 0;
            s.y += s.driftY;
            s.w += s.ws, s.h += s.hs;
            if (!s.disappearing && s.duration - s.cnt > left + 1) {
                s.disappearing = true;
                s.alphaSpeed = -s.alpha / static_cast<float>(left);
            }
            if (s.cnt == s.fadeAt) s.alphaSpeed = -s.alpha / static_cast<float>(s.duration - s.cnt);
            s.alpha = std::clamp(s.alpha + s.alphaSpeed, 0.0f, 254.0f);
            if (s.cnt % s.animSpeed == 0) s.frame = (s.frame + 1) % static_cast<int>(pictures(s).size());
            ++s.cnt;
        }
        sheets_.erase(std::remove_if(sheets_.begin(), sheets_.end(), [](const Sheet& s) { return s.cnt > s.duration; }),
                      sheets_.end());
        ++ticks_;
    }
}

void FacingSheets::drawSheet(QuadBatch& out, const Texture* tex, const Sheet& s, const Vec3& base,
                             const Vec3& camRight, const Vec3& camUp) const {
    if (!tex || s.cnt < 1 || s.alpha <= 0.0f || s.w <= 0.0f || s.h <= 0.0f) return;
    const float k = kWorldPerUnit;
    const Vec3 c{base.x, base.y - s.y * k, base.z};  // its middle, s.y client units (up negative) from the base
    const auto at = [&](float x, float y) {
        return Vec3{c.x + camRight.x * x * k + camUp.x * y * k, c.y + camRight.y * x * k + camUp.y * y * k,
                    c.z + camRight.z * x * k + camUp.z * y * k};
    };
    Quad q;
    q.tex = tex;
    q.abgr = packColor(255, 255, 255, static_cast<int>(s.alpha));
    q.src = kSrcAlpha, q.dst = kOne;
    q.p[0] = at(-s.w, s.h), q.u[0] = 0, q.v[0] = 0;
    q.p[1] = at(s.w, s.h), q.u[1] = 1, q.v[1] = 0;
    q.p[2] = at(-s.w, -s.h), q.u[2] = 0, q.v[2] = 1;
    q.p[3] = at(s.w, -s.h), q.u[3] = 1, q.v[3] = 1;
    out.add(q);
}

// ---- Sand Attack's sparks -----------------------------------------------------------------------------------------

SandSparks::SandSparks(double born, std::uint32_t seed) : born_(born), rnd_{seed} {
    for (int i = 0; i < 80; ++i) {
        Spark s;
        s.process = rnd_.range(10) - 10;
        s.size = static_cast<float>(rnd_.range(16)) * 0.03f + 0.1f;
        s.x = static_cast<float>(rnd_.range(9)) - 4.0f;
        s.z = static_cast<float>(rnd_.range(9)) - 4.0f;
        s.drift = static_cast<float>(rnd_.range(10)) * 0.01f;
        s.rise = static_cast<float>(rnd_.range(40)) * 0.01f + 0.2f;
        sparks_.push_back(s);
    }
}

void SandSparks::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && !sparks_.empty() && ticks_ < 300) {
        ++ticks_;
        for (Spark& s : sparks_) {
            if (++s.process <= 0) continue;
            s.turn -= 5;
            if (s.turn < 0) s.turn += 360;
            if (s.process == 1) s.heading = rnd_.range(360);
            else if (s.process <= 10) s.alpha += 15;
            else s.alpha -= 3;
            s.y -= s.rise;
            s.x += s.drift * cosDeg(static_cast<float>(s.heading));
            s.z += s.drift * sinDeg(static_cast<float>(s.heading));
        }
        sparks_.erase(std::remove_if(sparks_.begin(), sparks_.end(), [](const Spark& s) { return s.process > 10 && s.alpha <= 0; }),
                      sparks_.end());
    }
}

void SandSparks::draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight,
                      const Vec3& camUp) const {
    if (!tex) return;
    for (const Spark& s : sparks_) {
        if (s.process < 1 || s.alpha <= 0) continue;
        const Vec3 w = toWorld(Vec3{s.x, s.y, s.z});
        const Vec3 c{base.x + w.x, base.y + w.y, base.z + w.z};
        const float r = s.size * kWorldPerUnit;
        const auto corner = [&](int angle) {
            const float cx = cosDeg(static_cast<float>(angle)) * r, cy = sinDeg(static_cast<float>(angle)) * r;
            return Vec3{c.x + camRight.x * cx + camUp.x * cy, c.y + camRight.y * cx + camUp.y * cy,
                        c.z + camRight.z * cx + camUp.z * cy};
        };
        // the four corners a quarter turn apart, in turn; the picture drawn the other way round (mirrored)
        Quad q;
        q.tex = tex;
        q.abgr = packColor(250, 250, 150, std::min(s.alpha, 255));
        q.p[0] = corner(s.turn + 90), q.u[0] = 0, q.v[0] = 1;
        q.p[1] = corner(s.turn), q.u[1] = 1, q.v[1] = 1;
        q.p[2] = corner(s.turn + 180), q.u[2] = 0, q.v[2] = 0;
        q.p[3] = corner(s.turn + 270), q.u[3] = 1, q.v[3] = 0;
        out.add(q);
    }
}

// ---- Slashes of light (Kaizel) ---------------------------------------------------------------------------------------

void LevelSlashes::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < duration_) {
        if (ticks_ == at_)
            for (int turn : {0, 45})
                for (int i = 0; i < 4; ++i) {
                    Slash s;
                    s.direction = i * 90 + turn, s.height = height_;
                    slashes_.push_back(s);
                }
        for (Slash& s : slashes_) {
            if (!s.alive) continue;
            ++s.process;
            s.inner += 1.0f;
            if (s.inner > 10.0f) {
                s.alpha -= 2;
                if (s.alpha < 0) s.alpha = 0, s.alive = false;
            }
            const float stretch = short_ ? 1.0f : 2.0f, rise = short_ ? 0.2f : 0.4f, top = short_ ? 2.0f : 4.0f;
            const int brightening = short_ ? 5 : 7;
            s.length += stretch;
            if (s.height < top) s.height += rise;
            if (s.process <= brightening) s.alpha += 5;
        }
        ++ticks_;
    }
}

void LevelSlashes::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    const auto point = [&](float x, float y, float z) {
        const Vec3 w = toWorld(Vec3{x, y, z});
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    for (const Slash& s : slashes_) {
        if (!s.alive || s.alpha <= 0) continue;
        for (int panel = 0; panel <= 2; ++panel) {
            const int angle = (s.direction - 1 + panel + 360) % 360;
            const float x = cosDeg(static_cast<float>(angle)), z = sinDeg(static_cast<float>(angle));
            const bool middle = panel == 1;
            const float reach = s.inner + s.length;
            const float nearTop = -s.height * (middle ? 0.2f : 0.1f), farTop = middle ? -s.height : -s.height * 0.4f;
            const int alpha = middle ? s.alpha : s.alpha / 3;
            // one (near, 0,1), two (far, 1,1), three (far top, 1,0), four (near top, 0,0)
            Quad q;
            q.tex = tex;
            q.abgr = packColor(255, 255, 255, std::min(255, alpha));
            q.src = kSrcAlpha, q.dst = kOne;
            q.p[0] = point(x * s.inner, nearTop, z * s.inner), q.u[0] = 0, q.v[0] = 0;
            q.p[1] = point(x * reach, farTop, z * reach), q.u[1] = 1, q.v[1] = 0;
            q.p[2] = point(x * s.inner, 0.0f, z * s.inner), q.u[2] = 0, q.v[2] = 1;
            q.p[3] = point(x * reach, 0.0f, z * reach), q.u[3] = 1, q.v[3] = 1;
            out.add(q);
        }
    }
}

// ---- Rising bubbles (Kaahi, Kaupe) ----------------------------------------------------------------------------------

void RisingBubbles::advance(double now, const Vec3& unit) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < duration_) {
        if (ticks_ >= from_ && ticks_ <= to_ && ticks_ % 4 == 0)
            for (int index = 0; index < 4; ++index) {
                Bubble b;
                b.index = index, b.base = unit;
                b.size = rnd_.range(10) * 0.1f + 2.0f;
                const float x = static_cast<float>(rnd_.range(11)) - 5.0f, z = static_cast<float>(rnd_.range(11)) - 5.0f;
                b.rise = rnd_.range(20) * 0.01f + 0.1f;
                b.at = {x, -6.0f, z};
                bubbles_.push_back(b);
            }
        for (Bubble& b : bubbles_) {
            if (!b.there) continue;
            if (++b.process <= 0) continue;
            b.turn -= 5;
            if (b.turn < 0) b.turn += 360;
            if (b.process == 1) {
            } else if (b.process <= 10) {
                b.alpha += 15;
            } else {
                const int flash = 36 - 7 * b.index;
                b.flash = b.process == flash - 1 || b.process == flash ? 1 : 0;
                b.alpha -= 3;
                if (b.alpha < 0) b.alpha = 0, b.there = false;
            }
            b.at.y -= b.rise;
        }
        std::erase_if(bubbles_, [](const Bubble& b) { return !b.there; });
        ++ticks_;
    }
}

void RisingBubbles::draw(QuadBatch& out, const Texture* const tex[2], const Vec3& camRight, const Vec3& camUp) const {
    for (const Bubble& b : bubbles_) {
        const Texture* t = tex[b.flash];
        if (!t || b.alpha <= 0) continue;
        const Vec3 w = toWorld(b.at);
        const Vec3 c{b.base.x + w.x, b.base.y + w.y, b.base.z + w.z};
        const float r = b.size * kWorldPerUnit;
        const auto corner = [&](int angle) {
            const float cx = cosDeg(static_cast<float>(angle % 360)) * r, cy = -sinDeg(static_cast<float>(angle % 360)) * r;
            return Vec3{c.x + camRight.x * cx + camUp.x * cy, c.y + camRight.y * cx + camUp.y * cy, c.z + camRight.z * cx + camUp.z * cy};
        };
        // one (turn) (0,1), two (+90) (1,1), three (+180) (1,0), four (+270) (0,0)
        Quad q;
        q.tex = t;
        q.abgr = red_ ? packColor(250, 100, 100, std::min(b.alpha, 255)) : packColor(150, 150, 250, std::min(b.alpha, 255));
        q.src = kSrcAlpha, q.dst = kOne;
        // mirrored: one and two swapped, three and four swapped
        const int k1 = red_ ? 90 : 0, k2 = red_ ? 0 : 90, k3 = red_ ? 270 : 180, k4 = red_ ? 180 : 270;
        q.p[0] = corner(b.turn + k4), q.u[0] = 0, q.v[0] = 0;
        q.p[1] = corner(b.turn + k3), q.u[1] = 1, q.v[1] = 0;
        q.p[2] = corner(b.turn + k1), q.u[2] = 0, q.v[2] = 1;
        q.p[3] = corner(b.turn + k2), q.u[3] = 1, q.v[3] = 1;
        out.add(q);
    }
}

// ---- Thrown item --------------------------------------------------------------------------------------------------

namespace {
// the client's Get_Angle: the heading of (x, z) in whole degrees (the first angle whose cosine x reaches)
int shieldHeading(float x, float z) {
    const float len = std::sqrt(x * x + z * z);
    if (len <= 0.0f) return 0;
    const int a = static_cast<int>(std::ceil(std::acos(std::clamp(x / len, -1.0f, 1.0f)) * 180.0f / 3.14159265f - 1e-3f));
    return z / len >= 0.0f ? a : (360 - a) % 360;
}
}  // namespace

ThrownItem::ThrownItem(Kind kind, double born, const Vec3& to, int count) : kind_(kind), born_(born) {
    const float length = std::sqrt(to.x * to.x + to.z * to.z);
    places_[0].alpha = 255;
    if (kind == Kind::Shield) {
        size_ = 7, step_ = 2;
        reach_ = length;
        rise_ = length > 0.0f ? step_ / length * to.y : 0.0f;
        places_[0].at = {0.0f, -8.0f, 0.0f};
        way_ = shieldHeading(to.x, to.z);
        return;
    }
    if (kind == Kind::Shuriken || kind == Kind::Kunai || kind == Kind::Huuma || kind == Kind::Coin ||
        kind == Kind::VenomKnife) {
        size_ = 4, step_ = 3, arc_ = 1, turnSpeed_ = 45, places_[0].turn = 330;
        r_ = 255, g_ = 200, b_ = 255;
    } else if (kind != Kind::Stone) {
        size_ = 3, arc_ = 30, step_ = length > 0.0f ? length / 25.0f : 1.0f;
        if (kind == Kind::Bottle) {
            r_ = 135, g_ = 255, b_ = 135;
        } else {
            static constexpr int kTints[6][3] = {{255, 135, 135}, {255, 205, 135}, {255, 255, 135},
                                                 {255, 255, 255}, {135, 135, 255}, {255, 255, 255}};
            if (count < 1 || count > 5) places_[0].alpha = 0;  // none past 5 (6, flashed, is not a level here)
            else r_ = kTints[count - 1][0], g_ = kTints[count - 1][1], b_ = kTints[count - 1][2];
        }
    }
    if (length > 0.0f) dir_ = {to.x / length, 0.0f, to.z / length};
    rise_ = length > 0.0f ? step_ / length * to.y : 0.0f;
    steps_ = 1;
    for (int s = 0; s < 100; ++s)
        if (length < s * step_) {
            steps_ = std::max(1, s);
            break;
        }
}

void ThrownItem::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    if (kind_ == Kind::Shield) {
        while (process_ < due && process_ < 400) {
            ++process_;
            if (process_ % 3 == 0)  // the trail moves up, each place dimmer
                for (int at = 3; at > 0; --at) {
                    places_[at] = places_[at - 1];
                    places_[at].alpha = places_[at - 1].alpha - (at == 1 ? 150 : 25);
                }
            Place& item = places_[0];
            item.turn = (item.turn - 15 + 360) % 360;
            if (phase_ == 0) {
                if (reach_ < step_ * process_) phase_ = 1;
                item.at.y += rise_;
            } else if (phase_ == 1) {
                const int back = shieldHeading(-item.at.x, -item.at.z);
                if (way_ < back - 4 || way_ > back + 4) way_ = (way_ + 5) % 360;
                else phase_ = 2;
            } else {
                item.alpha = std::max(0, item.alpha - 12);
                item.at.y -= rise_;
            }
            item.at.x += step_ * cosDeg(static_cast<float>(way_));
            item.at.z += step_ * sinDeg(static_cast<float>(way_));
        }
        return;
    }
    while (process_ < due && process_ < 400) {
        ++process_;
        if (process_ % 2 == 1)  // the trail moves up
            for (int at = 3; at > 0; --at)
                if (process_ > at) {
                    places_[at] = places_[at - 1];
                    places_[at].alpha = std::max(0, places_[at - 1].alpha - (at == 1 ? 150 : 25));
                }
        Place& item = places_[0];
        item.turn = (item.turn + turnSpeed_) % 360;
        const float done = static_cast<float>(process_) / steps_;
        if (done > 1.05f) {
            item.alpha = std::max(0, item.alpha - 20);
        } else {
            const float arc = static_cast<float>(static_cast<int>(180.0f * std::min(done, 1.0f)));
            height_ += rise_;
            item.at.y = height_ - sinDeg(arc) * arc_;
            item.at.x += step_ * dir_.x;
            item.at.z += step_ * dir_.z;
        }
    }
}

void ThrownItem::draw(QuadBatch& out, const Texture* tex, const Vec3& base, const Vec3& camRight,
                      const Vec3& camUp) const {
    if (!tex || process_ < 1) return;
    for (const Place& p : places_) {
        if (p.alpha <= 0) continue;
        const Vec3 w = toWorld(p.at);
        const Vec3 c{base.x + w.x, base.y + w.y, base.z + w.z};
        const float r = size_ * kWorldPerUnit;
        const auto corner = [&](int angle) {
            const float cx = cosDeg(static_cast<float>(angle)) * r, cy = sinDeg(static_cast<float>(angle)) * r;
            return Vec3{c.x + camRight.x * cx + camUp.x * cy, c.y + camRight.y * cx + camUp.y * cy,
                        c.z + camRight.z * cx + camUp.z * cy};
        };
        Quad q;
        q.tex = tex;
        q.abgr = packColor(r_, g_, b_, p.alpha);
        q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
        q.p[0] = corner(p.turn), q.u[0] = 0, q.v[0] = 1;
        q.p[1] = corner(p.turn + 90), q.u[1] = 1, q.v[1] = 1;
        q.p[2] = corner(p.turn + 270), q.u[2] = 0, q.v[2] = 0;
        q.p[3] = corner(p.turn + 180), q.u[3] = 1, q.v[3] = 0;
        out.add(q);
    }
}

// ---- Ice spikes ---------------------------------------------------------------------------------------------------

IceSpikes IceSpikes::trail(double born, std::uint32_t seed, float targetX, float targetZ) {
    IceSpikes e(born, seed);
    e.trail_ = true;
    e.targetX_ = targetX, e.targetZ_ = targetZ;
    const float d = std::hypot(targetX, targetZ);
    if (d > 0.0f) e.dirX_ = targetX / d, e.dirZ_ = targetZ / d;
    e.atX_ = e.dirX_ * 5.0f, e.atZ_ = e.dirZ_ * 5.0f;  // from 5 toward the target
    return e;
}

IceSpikes IceSpikes::burst(double born, std::uint32_t seed) {
    IceSpikes e(born, seed);
    for (int i = 0; i < 8; ++i) {  // the order the client draws its random numbers in
        const int angle = e.rnd_.range(360);
        const float off = static_cast<float>(e.rnd_.range(4) + 1) / 10.0f;
        const float size = static_cast<float>(e.rnd_.range(250) + 100) / 100.0f;
        const float height = static_cast<float>(e.rnd_.range(100) + 200) / 10.0f;
        const int lon = e.rnd_.range(360);
        const int lat = e.rnd_.range(20) + 80;
        e.launch(0.0f, 0.0f, off, angle, size, height, lat, lon, 200.0f);
    }
    e.done_ = true;
    return e;
}

void IceSpikes::launch(float liftX, float liftZ, float off, int angle, float size, float height, int lat, int lon,
                       float alpha) {
    Spike s;
    s.lift[0] = sinDeg(static_cast<float>(angle)) * off + liftX;
    s.lift[1] = 30.0f;  // 30 below the ground
    s.lift[2] = -off * cosDeg(static_cast<float>(angle)) + liftZ;
    s.size = size, s.height = height, s.alpha = alpha;
    s.accel = -(3.0f / 40.0f) * 2.0f;  // slows to nothing over its life, twice over
    tilt(s, lat, lon);
    spikes_.push_back(s);
}

void IceSpikes::tilt(Spike& s, int lat, int lon) {
    // tilted lat degrees from up (an X turn), then turned lon about up (a Y turn): rows of X * Y
    const float cx = cosDeg(static_cast<float>(lat)), sx = sinDeg(static_cast<float>(lat));
    const float cy = cosDeg(static_cast<float>(lon)), sy = sinDeg(static_cast<float>(lon));
    const float r[3][3] = {{cy, 0, -sy}, {sx * sy, cx, sx * cy}, {cx * sy, -sx, cx * cy}};
    std::copy(&r[0][0], &r[0][0] + 9, &s.row[0][0]);
}

IceSpikes IceSpikes::grimTrail(double born, std::uint32_t seed, float targetX, float targetZ) {
    IceSpikes e(born, seed);
    e.stone_ = e.grim_ = e.trail_ = true;
    e.masterDur_ = 250;
    e.targetX_ = targetX, e.targetZ_ = targetZ;
    const float d = std::hypot(targetX, targetZ);
    if (d > 0.0f) e.dirX_ = targetX / d, e.dirZ_ = targetZ / d;
    e.atX_ = e.dirX_ * 2.0f, e.atZ_ = e.dirZ_ * 2.0f;
    return e;
}

IceSpikes IceSpikes::grimClaws(double born) {
    IceSpikes e(born, 0);
    e.stone_ = e.done_ = true;
    static const float kCorners[3][2] = {{0, -12}, {12, 6}, {-12, 6}};
    for (int i = 0; i < 3; ++i) {
        Spike s;
        s.lift[0] = kCorners[i][0], s.lift[1] = 40.0f, s.lift[2] = kCorners[i][1];
        s.size = 0.9f, s.height = 25.0f, s.speed = 3.5f, s.accel = 0.001f;
        s.duration = 1000, s.stopAt = 10, s.fadeAt = 990;
        tilt(s, 75, ((6 - i) * 120) % 360);
        e.spikes_.push_back(s);
    }
    return e;
}

IceSpikes IceSpikes::iceSpike(double born, std::uint32_t seed, bool stone) {
    IceSpikes e(born, seed);
    e.done_ = true;
    e.stone_ = stone;
    e.masterDur_ = 250;
    if (!stone) e.rnd_.range(3);  // the sound the client picks (EF_IceArrow1-3; the caller's)
    e.rnd_.range(360);  // a heading the client draws and does not use
    e.rnd_.range(1);
    Spike big;
    big.duration = 240;
    big.lift[0] = 0, big.lift[1] = 10.0f, big.lift[2] = 0;
    big.size = static_cast<float>(e.rnd_.range(50) + 300) / 100.0f;
    big.height = 18.0f;
    const int lon = e.rnd_.range(360);
    tilt(big, e.rnd_.range(20) + 80, lon);
    big.speed = 1.0f, big.accel = 0.01f;
    big.stopAt = 15, big.changeAt = 12, big.changeSpeed = -1.2f, big.changeAccel = 0.0f;
    big.fadeAt = -1, big.sinks = true;
    e.spikes_.push_back(big);
    for (int step = 60; step < 420; step += 60) {
        const int offset = e.rnd_.range(step);
        const int angle = e.rnd_.range(360);
        e.rnd_.range(1);
        Spike s;
        s.duration = 240;
        s.lift[0] = sinDeg(static_cast<float>(angle)) * 3.5f, s.lift[1] = 20.0f, s.lift[2] = cosDeg(static_cast<float>(angle)) * -3.5f;
        s.size = static_cast<float>(e.rnd_.range(100) + 400) / 100.0f;
        s.height = 20.0f;
        tilt(s, 100, std::min(offset + step - 60, 360));
        s.speed = 1.5f, s.accel = 0.0f;
        s.alpha = 250.0f;
        s.stopAt = 2, s.fadeAt = 230;
        e.spikes_.push_back(s);
    }
    return e;
}

void IceSpikes::tick() {
    const long t = ticks_++;
    for (Spike& s : spikes_) {
        if (s.tick > s.duration) continue;
        if (s.tick == s.changeAt) s.speed = s.changeSpeed, s.accel = s.changeAccel;
        s.speed += s.accel;
        for (int k = 0; k < 3; ++k) s.moved[k] += s.speed * s.row[2][k];  // along its own axis
        if (s.tick == s.stopAt) s.speed = s.accel = 0.0f;
        if (s.sinks) {
            if (s.tick == s.duration - 30) s.speed = s.accel = 0.0f;
            ++s.tick;
            continue;
        }
        // one that would outlive the effect fades out with it
        const long left = masterDur_ - t;
        if (masterDur_ > 0 && !s.vanishing && left > 0 && s.duration - s.tick > left + 1) {
            s.vanishing = true;
            s.alphaSpeed = -s.alpha / static_cast<float>(left);
        }
        if (s.tick == s.fadeAt) s.alphaSpeed = -s.alpha / static_cast<float>(s.duration - s.tick);  // its last ticks
        s.alpha = std::clamp(s.alpha + s.alphaSpeed, 0.0f, 254.0f);
        ++s.tick;
    }
    if (grim_ && !done_) {
        // a stone spike every third tick, stepping 2 a tick (the caster never nears the target: all 250 ticks)
        if (t >= masterDur_ - 1) done_ = true;
        if (t % 3 == 0) {
            rnd_.range(360);  // a heading the client draws and does not use
            rnd_.range(1);
            Spike s;
            s.lift[0] = atX_, s.lift[1] = 20.0f, s.lift[2] = atZ_;
            s.size = static_cast<float>(rnd_.range(40) + 60) / 100.0f;
            s.height = 10.0f;
            const int lon = rnd_.range(360);
            tilt(s, rnd_.range(30) + 75, lon);
            s.speed = 3.0f, s.accel = -(3.0f / 40.0f) * 2.0f;
            s.stopAt = 6, s.fadeAt = 30;
            spikes_.push_back(s);
        }
        atX_ += dirX_ * 2.0f, atZ_ += dirZ_ * 2.0f;
    } else if (trail_ && !done_) {
        // a spike a tick; the last within 2.5 of the target
        if (std::hypot(atX_ - targetX_, atZ_ - targetZ_) <= 2.5f || t > 400) done_ = true;
        const int angle = rnd_.range(360);
        const float off = static_cast<float>(rnd_.range(10) + 5) / 10.0f;
        const float size = static_cast<float>(rnd_.range(40) + 60) / 100.0f;
        const float height = static_cast<float>(rnd_.range(30) + 150) / 10.0f;
        const int lon = rnd_.range(360);
        const int lat = rnd_.range(30) + 75;
        launch(atX_, atZ_, off, angle, size, height, lat, lon, 254.0f);
        atX_ += dirX_ * 2.0f, atZ_ += dirZ_ * 2.0f;
    }
}

void IceSpikes::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    while (ticks_ < due && ticks_ < 1100) tick();
}

bool IceSpikes::finished(double now) const {
    if (now < born_) return false;
    if (!done_) return false;
    for (const Spike& s : spikes_)
        if (s.tick <= s.duration) return false;
    return true;
}

void IceSpikes::drawSpike(QuadBatch& out, const Texture* tex, const Spike& s, const Vec3& base, float groundY) const {
    if (s.tick > s.duration || s.alpha <= 0.0f) return;
    const float sz = s.size;
    const float apex[3] = {0, 0, s.height};
    const float faces[4][2][3] = {{{-sz, -sz, 0}, {sz, -sz, 0}},
                                  {{-sz, -sz, 0}, {-sz, sz, 0}},
                                  {{-sz, sz, 0}, {sz, sz, 0}},
                                  {{sz, sz, 0}, {sz, -sz, 0}}};
    // a point of the pyramid, turned, at its place: client units -> world
    const auto place = [&](const float* p) {
        Vec3 c{};
        float* cc[3] = {&c.x, &c.y, &c.z};
        for (int k = 0; k < 3; ++k)
            *cc[k] = p[0] * s.row[0][k] + p[1] * s.row[1][k] + p[2] * s.row[2][k] + s.lift[k] + s.moved[k];
        const Vec3 w = toWorld(c);
        return Vec3{base.x + w.x, groundY + w.y, base.z + w.z};
    };
    const Vec3 top = place(apex);
    float u = 0.0f;
    for (const auto& f : faces) {
        const float left = u;
        u += 0.2f;
        Quad q;
        q.tex = tex;
        q.abgr = packColor(255, 255, 255, static_cast<int>(s.alpha));
        q.src = kSrcAlpha, q.dst = kInvSrcAlpha;
        // one triangle: from (left, 1), apex (left, 0), to (u, 1); the fourth corner repeats the third
        q.p[0] = place(f[0]), q.p[1] = top, q.p[2] = place(f[1]), q.p[3] = q.p[2];
        q.u[0] = left, q.v[0] = 1, q.u[1] = left, q.v[1] = 0, q.u[2] = u, q.v[2] = 1, q.u[3] = u, q.v[3] = 1;
        out.add(q);
    }
}

// ---- Lock-on ring ------------------------------------------------------------------------------------------------

void LockOn::tick() {
    const long t = ticks_++;
    if (t == 20) speed_ = 0.0f;  // its size stops changing
    width_ += speed_;
    longitude_ += 4.5f;
    // the colours step every tick, but every 20 ticks while one of them is at 254; they wrap 0..254
    bool step = true;
    if (rgb_[0] == 254 || rgb_[1] == 254 || rgb_[2] == 254) {
        ++cycleCount_;
        step = cycleCount_ == 20;
        if (step) cycleCount_ = 0;
    }
    static const int kSpeed[3] = {0, -15, -15};
    for (int c = 0; c < 3; ++c) {
        int v = rgb_[c] + (step ? kSpeed[c] : 0);
        rgb_[c] = v > 254 ? 0 : v < 0 ? 254 : v;
    }
}

void LockOn::advance(double now) {
    const long due = static_cast<long>(std::floor((now - born_) / kTickSec)) + 1;
    if (due - ticks_ > 400) {  // a long stall: skip ahead (only the colours and turn drift)
        while (ticks_ < 21) tick();
        ticks_ = std::max(ticks_, due - 400);
    }
    while (ticks_ < due) tick();
}

void LockOn::draw(QuadBatch& out, const Texture* tex, const Vec3& base) const {
    if (!tex) return;
    const float w = width_;
    for (const float start : {0.0f, 45.0f}) {
        const float lon = start + longitude_;
        const float c = cosDeg(lon), s = sinDeg(lon);
        Quad q;
        q.tex = tex;
        q.abgr = packColor(rgb_[0], rgb_[1], rgb_[2], 254);
        q.src = kSrcAlpha, q.dst = kOne;
        // the sheet's corners (0, y, z), laid flat by its roll (90: (-y, 0, z)), turned by its longitude
        const float ys[4] = {-w, -w, w, w}, zs[4] = {w, -w, w, -w};
        const float us[4] = {0, 1, 0, 1}, vs[4] = {0, 0, 1, 1};
        for (int k = 0; k < 4; ++k) {
            const float x = -ys[k], z = zs[k];
            const Vec3 w3 = toWorld(Vec3{x * c + z * s, -2.0f, -x * s + z * c});
            q.p[k] = {base.x + w3.x, base.y + w3.y, base.z + w3.z};
            q.u[k] = us[k], q.v[k] = vs[k];
        }
        out.add(q);
    }
}

// ---- Ground skills' target square ---------------------------------------------------------------------------------

int GroundScope::size(unsigned skillId) {
    // the client's area by skill (roBrowserLegacy MagicTargetSim.js AREAS); unlisted: 0
    struct Row {
        unsigned skill;
        int area;
    };
    static const Row kRows[] = {
        {11, 3},  // MG_NAPALMBEAT
        {17, 5},  // MG_FIREBALL
        {21, 5},  // MG_THUNDERSTORM
        {25, 3},  // AL_PNEUMA
        {47, 3},  // AC_SHOWER
        {69, 3},  // PR_BENEDICTIO
        {70, 5},  // PR_SANCTUARY
        {79, 7},  // PR_MAGNUS
        {80, 3},  // WZ_FIREPILLAR
        {83, 9},  // WZ_METEOR
        {85, 11},  // WZ_VERMILION
        {86, 3},  // WZ_WATERBALL
        {88, 3},  // WZ_FROSTNOVA
        {89, 9},  // WZ_STORMGUST
        {91, 5},  // WZ_HEAVENDRIVE
        {92, 5},  // WZ_QUAGMIRE
        {110, 3},  // BS_HAMMERFALL
        {129, 3},  // HT_BLITZBEAT
        {130, 3},  // HT_DETECTING
        {137, 3},  // AS_GRIMTOOTH
        {140, 3},  // AS_VENOMDUST
        {381, 3},  // SN_FALCONASSAULT
        {478, 7},  // CR_SLIMPITCHER
        {483, 3},  // HW_GANBANTEIN
        {484, 5},  // HW_GRAVITATION
        {708, 18},  // NPC_COMET
        {723, 9},  // NPC_STORMGUST2
        {731, 9},  // NPC_DRAGONBREATH
        {733, 7},  // NPC_MAGMA_ERUPTION
        {736, -2},  // NPC_PSYCHIC_WAVE
        {739, 7},  // NPC_CLOUD_KILL
        {769, 9},  // NPC_RAINOFMETEOR
        {770, 5},  // NPC_GROUNDDRIVE
        {2005, 5},  // RK_WINDCUTTER
        {2008, 9},  // RK_DRAGONBREATH
        {2032, 5},  // GC_POISONSMOKE
        {2044, 5},  // AB_EPICLESIS
        {2213, 18},  // WL_COMET
        {2237, 7},  // RA_DETONATOR
        {2260, 9},  // NC_COLDSLOWER
        {2261, 3},  // NC_ARMSCANNON
        {2446, 9},  // SO_EARTHGRAVE
        {2447, -2},  // SO_DIAMONDDUST
        {2449, -2},  // SO_PSYCHIC_WAVE
        {2450, 7},  // SO_CLOUD_KILL
        {2452, 7},  // SO_WARMER
        {2453, 7},  // SO_VACUUM_EXTREME
        {2454, 7},  // SO_VARETYR_SPEAR
        {5004, 9},  // RK_DRAGONBREATH_WATER
        {5006, 7},  // NC_MAGMA_ERUPTION
        {5013, 7},  // LG_KINGS_GRACE
        {5028, 7},  // SU_CN_METEOR
        {5042, 7},  // SU_CN_METEOR2
        {5217, 11},  // AG_MYSTERY_ILLUSION
        {5218, 9},  // AG_VIOLENT_QUAKE
        {5222, 9},  // AG_ALL_BLOOM
        {5227, 7},  // AG_TORNADO_STORM
        {5229, 7},  // AG_FLORAL_FLARE_ROAD
        {5230, 7},  // AG_ASTRAL_STRIKE
        {5267, 9},  // IG_CROSS_RAIN
        {5278, 19},  // CD_COMPETENTIA
        {5279, 7},  // CD_PNEUMATICUS_PROCELLA
        {5319, 9},  // ABC_ABYSS_STRIKE
        {5369, 9},  // EM_DIAMOND_STORM
        {5370, 9},  // EM_LIGHTNING_LAND
        {5371, 9},  // EM_VENOM_SWAMP
        {5372, 9},  // EM_CONFLAGRATION
        {5373, 9},  // EM_TERRA_DRIVE
        {5409, 5},  // NW_WILD_FIRE
        {5410, 3},  // NW_BASIC_GRENADE
        {5411, 5},  // NW_HASTY_FIRE_IN_THE_HOLE
        {5412, 3},  // NW_GRENADES_DROPPING
        {5415, 9},  // NW_MISSION_BOMBARD
        {5422, 7},  // SOA_TOTEM_OF_TUTELARY
        {5429, 9},  // SOA_TALISMAN_OF_BLACK_TORTOISE
        {5445, 9},  // SH_HYUN_ROKS_BREEZE
        {5455, 7},  // HN_METEOR_STORM_BUSTER
        {5457, -2},  // HN_JACK_FROST_NOVA
        {5501, 7},  // NW_MIDNIGHT_FALLEN
        {6561, 7},  // KR_ICE_PILLAR
        {6592, 9},  // AT_GLACIER_MONOLITH
    };
    const Row* end = kRows + sizeof(kRows) / sizeof(kRows[0]);
    const Row* it = std::lower_bound(kRows, end, skillId, [](const Row& r, unsigned s) { return r.skill < s; });
    const int area = it != end && it->skill == skillId ? it->area : 0;
    return std::max(0, area + 2);
}

const char* GroundScope::texture(unsigned skillId, float& alphaScale) {
    alphaScale = 1.0f;
    switch (skillId) {
        case 2032: return "new_poisonsmoke/new_poisonsmoke_cast/poi_magic_circle_1.tga";  // GC_POISONSMOKE
        case 2213: return "new_comet/new_comet_cast_magicrune/new_comet_cast_magicrune.tga";  // WL_COMET
        case 5278: alphaScale = 0.6f; return "competentia/competentia_cast_bottom/com_rune_01.tga";  // CD_COMPETENTIA
        default: return "magic_target.tga";
    }
}

int level99AuraKind(unsigned cls, unsigned level) {
    if (level != 99) return 0;
    if (cls >= 4023 && cls <= 4045) return 2;               // the baby jobs: the frozen circles
    if (cls < 1000 || (cls >= 4001 && cls < 4054)) return 1;  // first, second, transcendent, expanded jobs
    return 0;  // monsters, mercenaries, the third jobs (their aura is at 200)
}

}  // namespace uaro::cfx
