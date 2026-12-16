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
    if (quads_.empty() || !bgfx::isValid(pass.program) || !pass.layout) {
        quads_.clear();
        return;
    }
    // runs of the same texture and blend, in the order they were made (the client's draw order)
    std::size_t i = 0;
    while (i < quads_.size()) {
        std::size_t j = i + 1;
        while (j < quads_.size() && quads_[j].tex == quads_[i].tex && quads_[j].src == quads_[i].src &&
               quads_[j].dst == quads_[i].dst)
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
            const auto b = static_cast<std::uint16_t>(k * 4);
            // v0 v1 v2 / v1 v3 v2 (the client's triangle strip of the four corners)
            id[k * 6 + 0] = b, id[k * 6 + 1] = b + 1, id[k * 6 + 2] = b + 2;
            id[k * 6 + 3] = b + 1, id[k * 6 + 4] = b + 3, id[k * 6 + 5] = b + 2;
        }
        bgfx::setVertexBuffer(0, &tvb);
        bgfx::setIndexBuffer(&tib);
        bgfx::setTexture(0, pass.sampler, first.tex->handle());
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
        bgfx::submit(pass.view, pass.program);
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
                       const Vec3& camUp) const {
    static const float kCx[4] = {-1, 1, -1, 1}, kCy[4] = {1, 1, -1, -1};
    static const float kU[4] = {0, 1, 0, 1}, kV[4] = {0, 0, 1, 1};
    const auto at = [&](const Vec3& c) {
        const Vec3 w = toWorld(c);
        return Vec3{base.x + w.x, base.y + w.y, base.z + w.z};
    };
    // the sparkles: whole texture, white, alpha 200
    if (t.sparkle)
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
    if (t.ring)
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
    if (t.orb) {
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

int level99AuraKind(unsigned cls, unsigned level) {
    if (level != 99) return 0;
    if (cls >= 4023 && cls <= 4045) return 2;               // the baby jobs: the frozen circles
    if (cls < 1000 || (cls >= 4001 && cls < 4054)) return 1;  // first, second, transcendent, expanded jobs
    return 0;  // monsters, mercenaries, the third jobs (their aura is at 200)
}

}  // namespace uaro::cfx
