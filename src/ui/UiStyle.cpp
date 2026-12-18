#include "ui/UiStyle.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <vector>

#include "render/SpriteBatch.hpp"
#include "render/Texture.hpp"

namespace uaro {
namespace ui {
namespace style {

namespace {

inline float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

// Signed distance from (px,py) to a rounded rect centred at (cx,cy), half-extents (hx,hy), corner radius r.
inline float sdRoundRect(float px, float py, float cx, float cy, float hx, float hy, float r) {
    float qx = std::fabs(px - cx) - (hx - r);
    float qy = std::fabs(py - cy) - (hy - r);
    float ax = qx > 0.0f ? qx : 0.0f;
    float ay = qy > 0.0f ? qy : 0.0f;
    return std::sqrt(ax * ax + ay * ay) + std::fmin(std::fmax(qx, qy), 0.0f) - r;
}

// Nine-slice coverage masks. Each shape is baked ONCE per (kind, physical corner size) as a small square
// texture N = 2c+1 px (white RGB, alpha = coverage): c x c corners, a 1 px middle row/column stretched
// along the edges, and a centre pixel stretched over the inside. So a window of any size costs no new
// texture (resizing a window never grows the cache), and the masks are rasterised in PHYSICAL pixels
// (the UI scale) so the corners stay crisp at UI scale 2x.
enum Kind { kRound = 0, kRing = 1, kShadow = 2 };
struct Nine {
    Texture tex;
    int c = 0;  // corner size in physical px; the texture is (2c+1)^2
};
using Key = std::array<int, 4>;
std::map<Key, Nine>& cache() {
    static std::map<Key, Nine> m;
    return m;
}
int q(float v) { return static_cast<int>(v * 8.0f + 0.5f); }

// r / width / spread in physical px. Shadow: the box sits `spread` in from every side of the mask.
const Nine& nine(Kind kind, float r, float width, float spread) {
    const Key key{kind, q(r), q(width), q(spread)};
    Nine& n = cache()[key];
    if (n.tex.valid()) return n;
    const int sp = kind == kShadow ? static_cast<int>(std::ceil(spread)) : 0;
    n.c = sp + static_cast<int>(std::ceil(r)) + 1;
    const int N = 2 * n.c + 1;
    const float half = N * 0.5f;
    std::vector<u8> px(static_cast<usize>(N) * N * 4u);
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            const float fx = x + 0.5f, fy = y + 0.5f;
            float cov;
            if (kind == kRound) {
                cov = 0.5f - sdRoundRect(fx, fy, half, half, half, half, r);
            } else if (kind == kRing) {
                const float sd = sdRoundRect(fx, fy, half, half, half, half, r);
                cov = clamp01(0.5f + (sd + width)) * clamp01(0.5f - sd);
            } else {
                const float sd = sdRoundRect(fx, fy, half, half, half - sp, half - sp, r);
                const float t = sd <= 0.0f ? 0.0f : clamp01(1.0f - sd / spread);
                cov = t * t;
            }
            u8* p = &px[(static_cast<usize>(y) * N + x) * 4u];
            p[0] = p[1] = p[2] = 255;
            p[3] = static_cast<u8>(clamp01(cov) * 255.0f + 0.5f);
        }
    n.tex.create(static_cast<u16>(N), static_cast<u16>(N), px.data(), /*smooth=*/true);
    return n;
}

// Draw nine-slice `n` over the box (x,y,w,h) in logical units, only the part inside rows [clipY0, clipY1).
// ps = physical px per logical unit, so a corner piece is c/ps logical units big. `solid`: if the mask is
// missing, fill the box flat (fills only -- a ring or shadow then draws nothing).
void drawNine(SpriteBatch& sb, const Nine& n, float x, float y, float w, float h, u32 color, float ps,
              bool solid, float clipY0 = -1e9f, float clipY1 = 1e9f) {
    if (w <= 0.0f || h <= 0.0f) return;
    if (!n.tex.valid() || n.c <= 0) {
        const float a = std::fmax(y, clipY0), b = std::fmin(y + h, clipY1);
        if (solid && b > a) sb.draw(x, a, w, b - a, color);
        return;
    }
    const float N = static_cast<float>(2 * n.c + 1);
    float cw = n.c / ps, ch = cw;
    if (cw * 2.0f > w) cw = w * 0.5f;  // a box smaller than two corners: squeeze them
    if (ch * 2.0f > h) ch = h * 0.5f;
    const float xs[4] = {x, x + cw, x + w - cw, x + w};
    const float ys[4] = {y, y + ch, y + h - ch, y + h};
    const float mid = (n.c + 0.5f) / N;
    const float us[4] = {0.0f, static_cast<float>(n.c) / N, (n.c + 1.0f) / N, 1.0f};
    for (int j = 0; j < 3; ++j) {
        const float y0 = ys[j], y1 = ys[j + 1];
        if (y1 <= y0) continue;
        const float a = std::fmax(y0, clipY0), b = std::fmin(y1, clipY1);
        if (b <= a) continue;
        float v0 = j == 1 ? mid : us[j], v1 = j == 1 ? mid : us[j + 1];
        if (j != 1) {  // a clipped corner row keeps its texels where they were
            const float t0 = (a - y0) / (y1 - y0), t1 = (b - y0) / (y1 - y0);
            const float nv0 = v0 + (v1 - v0) * t0, nv1 = v0 + (v1 - v0) * t1;
            v0 = nv0;
            v1 = nv1;
        }
        for (int i = 0; i < 3; ++i) {
            const float x0 = xs[i], x1 = xs[i + 1];
            if (x1 <= x0) continue;
            const float u0 = i == 1 ? mid : us[i], u1 = i == 1 ? mid : us[i + 1];
            sb.draw(x0, a, x1 - x0, b - a, u0, v0, u1, v1, color, n.tex);
        }
    }
}

float pxScale(const SpriteBatch& sb) { return sb.pixelScale() > 0.01f ? sb.pixelScale() : 1.0f; }

// Aqua "gel" (Mac OS X 2000s): a three-slice texture (2c+1) wide x H tall, H = the control's physical
// height, baked in full RGBA. RGB = a vertical shade (lit top, darker middle, a soft glow back up at the
// bottom) that the tint multiplies; alpha = the rounded-rect coverage. A second texture of the same shape
// holds the white glass highlight over the top half. Cached per (radius, height) -- controls come in a
// handful of heights, so only a few textures ever exist.
struct Gel {
    Texture body, gloss;
    int c = 0, H = 0;
};
const Gel& gelTex(float r, int H, bool topOnly = false) {
    static std::map<std::array<int, 3>, Gel> m;
    Gel& g = m[{q(r), H, topOnly ? 1 : 0}];
    if (g.body.valid()) return g;
    g.c = static_cast<int>(std::ceil(r)) + 1;
    g.H = H;
    const int W = 2 * g.c + 1;
    const float hw = W * 0.5f, hh = H * 0.5f;
    const float rr = std::fmin(r, std::fmin(hw, hh));
    std::vector<u8> body(static_cast<usize>(W) * H * 4u), gloss(static_cast<usize>(W) * H * 4u);
    const float gh = H * 0.5f;  // the glass highlight covers the top half, inset 1px
    for (int y = 0; y < H; ++y) {
        const float t = (y + 0.5f) / static_cast<float>(H);
        // shade: 1.0 at the top -> 0.80 at 55% -> 0.97 at the bottom (the Aqua under-glow)
        const float shade = t < 0.55f ? 1.0f - 0.20f * (t / 0.55f) : 0.80f + 0.17f * ((t - 0.55f) / 0.45f);
        for (int x = 0; x < W; ++x) {
            const float fx = x + 0.5f, fy = y + 0.5f;
            // topOnly (a window title bar): the box runs on below the texture, so only the top corners round
            const float cov = topOnly ? clamp01(0.5f - sdRoundRect(fx, fy, hw, static_cast<float>(H), hw,
                                                                    static_cast<float>(H), std::fmin(r, hw)))
                                      : clamp01(0.5f - sdRoundRect(fx, fy, hw, hh, hw, hh, rr));
            u8* p = &body[(static_cast<usize>(y) * W + x) * 4u];
            p[0] = p[1] = p[2] = static_cast<u8>(clamp01(shade) * 255.0f + 0.5f);
            p[3] = static_cast<u8>(cov * 255.0f + 0.5f);
            const float gr = std::fmax(rr - 1.0f, 0.5f);
            const float gcov = clamp01(0.5f - sdRoundRect(fx, fy, hw, 1.0f + gh * 0.5f, hw - 1.5f, gh * 0.5f, gr));
            const float galpha = gcov * (0.85f - 0.55f * clamp01((fy - 1.0f) / gh));
            u8* q2 = &gloss[(static_cast<usize>(y) * W + x) * 4u];
            q2[0] = q2[1] = q2[2] = 255;
            q2[3] = static_cast<u8>(clamp01(galpha) * 255.0f + 0.5f);
        }
    }
    g.body.create(static_cast<u16>(W), static_cast<u16>(H), body.data(), /*smooth=*/true);
    g.gloss.create(static_cast<u16>(W), static_cast<u16>(H), gloss.data(), /*smooth=*/true);
    return g;
}

// Stretch a three-slice (2c+1) x H texture over (x,y,w,h): the caps keep their width, the middle column stretches.
void drawThree(SpriteBatch& sb, const Texture& t, int c, float x, float y, float w, float h, u32 color, float ps) {
    const float W = static_cast<float>(2 * c + 1);
    float cw = c / ps;
    if (cw * 2.0f > w) cw = w * 0.5f;
    const float mid = (c + 0.5f) / W;
    sb.draw(x, y, cw, h, 0.0f, 0.0f, static_cast<float>(c) / W, 1.0f, color, t);
    if (w > 2.0f * cw) sb.draw(x + cw, y, w - 2.0f * cw, h, mid, 0.0f, mid, 1.0f, color, t);
    sb.draw(x + w - cw, y, cw, h, (c + 1.0f) / W, 0.0f, 1.0f, 1.0f, color, t);
}

}  // namespace

void gel(SpriteBatch& sb, float x, float y, float w, float h, float radius, u32 tint, float gloss) {
    if (w <= 0.0f || h <= 0.0f) return;
    const float ps = pxScale(sb);
    const int H = std::max(2, static_cast<int>(std::lround(h * ps)));
    const Gel& g = gelTex(radius * ps, H);
    if (!g.body.valid()) { roundedFill(sb, x, y, w, h, radius, tint); return; }
    drawThree(sb, g.body, g.c, x, y, w, h, tint, ps);
    if (gloss > 0.0f && g.gloss.valid())
        drawThree(sb, g.gloss, g.c, x, y, w, h, withOpacity(kWhite, gloss), ps);
}

void pinstripe(SpriteBatch& sb, float x, float y, float w, float h, u32 color) {
    for (float ly = y + 1.0f; ly < y + h; ly += 2.0f) sb.draw(x, ly, w, 1.0f, color);
}

void roundedFill(SpriteBatch& sb, float x, float y, float w, float h, float radius, u32 color) {
    const float ps = pxScale(sb);
    drawNine(sb, nine(kRound, radius * ps, 0.0f, 0.0f), x, y, w, h, color, ps, true);
}

void roundedRing(SpriteBatch& sb, float x, float y, float w, float h, float radius, float width, u32 color) {
    const float ps = pxScale(sb);
    drawNine(sb, nine(kRing, radius * ps, width * ps, 0.0f), x, y, w, h, color, ps, false);
}

void shadow(SpriteBatch& sb, float x, float y, float w, float h, float radius) {
    const float ps = pxScale(sb);
    const float sp = kShadowSpread;
    drawNine(sb, nine(kShadow, radius * ps, 0.0f, sp * ps), x - sp, y - sp + kShadowDrop, w + 2.0f * sp,
             h + 2.0f * sp, withOpacity(kBlack, kShadowAlpha), ps, false);
}

void windowFrame(SpriteBatch& sb, float x, float y, float w, float h, float radius, u32 ground, float opacity) {
    shadow(sb, x, y, w, h, radius);
    roundedFill(sb, x, y, w, h, radius, withOpacity(ground, opacity));
    roundedRing(sb, x, y, w, h, radius, kRingWidth, withOpacity(kGold2, kRingAlpha));
}

void windowTop(SpriteBatch& sb, float x, float y, float w, float th, float radius, u32 ground, float opacity) {
    const float ps = pxScale(sb);
    // the top `th` rows of a taller rounded box: top corners round, the bottom open (the body continues)
    drawNine(sb, nine(kRound, radius * ps, 0.0f, 0.0f), x, y, w, th + radius * 2.0f + 4.0f,
             withOpacity(ground, opacity), ps, true, y, y + th);
}

void windowBody(SpriteBatch& sb, float x, float y, float w, float h, float th, float radius, u32 ground,
                float opacity, u32 ring, u32 hairline) {
    const float ps = pxScale(sb);
    shadow(sb, x, y, w, h, radius);
    drawNine(sb, nine(kRound, radius * ps, 0.0f, 0.0f), x, y, w, h, withOpacity(ground, opacity), ps, true,
             y + th);
    roundedRing(sb, x, y, w, h, radius, kRingWidth, ring);
    if (th > 0.0f && w > 2.0f && (hairline >> 24) != 0)
        sb.draw(x + 1.0f, y + th - 1.0f, w - 2.0f, 1.0f, hairline);  // line under the title
}

void windowTopGel(SpriteBatch& sb, float x, float y, float w, float th, float radius, u32 tint, float gloss) {
    if (w <= 0.0f || th <= 0.0f) return;
    const float ps = pxScale(sb);
    const int H = std::max(2, static_cast<int>(std::lround(th * ps)));
    const Gel& g = gelTex(radius * ps, H, /*topOnly=*/true);
    if (!g.body.valid()) { sb.draw(x, y, w, th, tint); return; }
    drawThree(sb, g.body, g.c, x, y, w, th, tint, ps);
    if (gloss > 0.0f && g.gloss.valid()) drawThree(sb, g.gloss, g.c, x, y, w, th, withOpacity(kWhite, gloss), ps);
}

void hudPanel(SpriteBatch& sb, float x, float y, float w, float h, float radius, u32 ground, float opacity) {
    roundedFill(sb, x, y, w, h, radius, withOpacity(ground, opacity));
    roundedRing(sb, x, y, w, h, radius, 1.0f, withOpacity(kWhite, 0.09f));
}

}  // namespace style
}  // namespace ui
}  // namespace uaro
