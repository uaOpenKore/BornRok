#include "formats/ImageIO.hpp"
#include "core/PrepStats.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "formats/Bmp.hpp"
#include "formats/Png.hpp"
#include "formats/Tga.hpp"
#include "formats/Webp.hpp"

namespace uaro {

bool hasTransparentPixels(const std::vector<u8>& rgba) {
    // A real alpha channel means at least one fully-transparent texel. Proper .webp effect/sprite/icon
    // assets have large alpha==0 regions; legacy opaque .bmp (magenta-keyed) and flattened re-exports
    // decode fully opaque (no alpha==0). This one bit decides whether the legacy keyers must run.
    for (usize i = 3; i < rgba.size(); i += 4)
        if (rgba[i] == 0) return true;
    return false;
}

bool hasTransparentPixels(const Image& img) { return hasTransparentPixels(img.rgba); }

usize keyAndDespillMagenta(Image& img) {
    prepstat::Timer pt(prepstat::KeyXbr);
    const int w = static_cast<int>(img.width), h = static_cast<int>(img.height);
    if (w <= 0 || h <= 0 || img.rgba.size() < static_cast<usize>(w) * h * 4) return 0;
    // Content moving to .webp-with-alpha: if the texture already has a real alpha channel, it is a
    // proper cutout -- do NOT magenta-key/despill it (that would eat real magenta/pink art). Only the
    // legacy opaque .bmp path (magenta as the transparent key) needs this. (S. 2026-08-09.)
    const int n = w * h;
    if (hasTransparentPixels(img)) {
        // ...unless a real AREA of crisp #ff00ff is left: a 4K-pack re-export with a few transparent texels
        // still used magenta as the key (russia_inn5.bmp: 93k pure-magenta texels -> pink balconies on the
        // Moscovia house, S. 2026-12-09). A handful of magenta pixels in a real cutout stays art.
        int crisp = 0;
        for (int i = 0; i < n; ++i) {
            const u8* p = &img.rgba[static_cast<usize>(i) * 4];
            if (p[3] > 0 && p[0] > 200 && p[1] < 50 && p[2] > 200) ++crisp;
        }
        if (crisp < std::max(64, n / 1000)) return 0;
    }
    // Pass 1: hard key. A magenta-dominant texel (high R+B, low G) is the transparent colour key; a
    // slightly-off dither/compression variant counts too. Zero RGBA so no bilinear/mip bleed either.
    std::vector<u8> key(static_cast<usize>(n), 0);
    usize keyed = 0;
    for (int i = 0; i < n; ++i) {
        u8* p = &img.rgba[static_cast<usize>(i) * 4];
        // #ff00ff key OR a strongly magenta-tinted texel whose G crept above 64 (HD-PNG resample /
        // JPEG-DXT compression pushes the key colour to e.g. (200,80,200), which the strict G<64 test
        // misses -> it stayed opaque pink on foliage/leaf edges, S.: "магента пробивается на листве").
        // spill = how far R and B both exceed G; >100 with both channels high is unmistakably the key,
        // never real purple art (a purple robe's spill is ~30-60), so this doesn't over-eat.
        const int spill0 = std::min<int>(p[0], p[2]) - static_cast<int>(p[1]);
        // Three ways to recognise the magenta transparent key:
        //  (1) crisp #ff00ff (G<64);
        //  (2) a strongly magenta-tinted texel (spill>100, both channels high) -- HD/DXT variants;
        //  (3) a COMPRESSED key texel: high spill + LOW green. The leftover pink S. still saw was
        //      SKEWED toward red, e.g. (177,34,126)/(183,14,114) — R≫B, so the old |R-B|<45 gate WRONGLY
        //      excluded it (logged worst=… residPink). The real signature of the magenta key is spill
        //      (both R,B above G) + a LOW G (the key is #ff00ff, G=0; compression keeps G small). Gate on
        //      G, NOT on R≈B. This spares pure blue (spill<0), pure red (spill≈0) and purple BUILDING
        //      stone (its G is high, e.g. (149,120,189) G=120) while catching the red-skewed leaf pink.
        if ((p[0] > 160 && p[1] < 64 && p[2] > 160) || (spill0 > 100 && p[0] > 120 && p[2] > 120) ||
            (spill0 > 55 && p[1] < 70)) {
            key[static_cast<usize>(i)] = 1;
            p[0] = p[1] = p[2] = p[3] = 0;
            ++keyed;
        }
    }
    if (keyed == 0) return 0;  // no key present -> leave real purples/pinks completely alone
    // Pass 2: despill the anti-aliased rim, PROPAGATED outward a few pixels. A hi-res (2x/4x) texture
    // has a rim several pixels wide, so a single 1px-border pass leaves pink fringing (S.: "магента
    // пробивается на листве деревьев"). Iterate: each round despills magenta-tinted pixels bordering an
    // already-keyed/despilled pixel and marks them, so the cleanup spreads only ALONG the magenta rim
    // (a solid purple region far from any key is still never touched). "Spill" = how far R and B sit
    // above G; subtract it from R/B to kill the pink and fade alpha so the edge dissolves to transparent.
    // The anti-aliased magenta rim scales with resolution: a 4x/8x HD (webp) foliage/leaf texture has a
    // rim several times wider than a 64px .bmp, so a fixed 4-ring despill left magenta on HD (S.: "опять
    // магента на листве появилась" after the webp HD switch). Scale the ring count with the texture's
    // larger dimension (still stops at the first non-magenta pixel, so it never over-eats a solid purple).
    const int kDespillRadius = std::clamp(std::max(w, h) / 24, 4, 20);
    for (int pass = 0; pass < kDespillRadius; ++pass) {
        const std::vector<u8> prev = key;  // snapshot: propagate exactly ONE ring per pass (no cascade
                                           // in scan order, so the radius bound holds)
        bool any = false;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const usize i = static_cast<usize>(y) * w + x;
                if (key[i]) continue;
                u8* p = &img.rgba[i * 4];
                const int spill = std::min<int>(p[0], p[2]) - static_cast<int>(p[1]);
                if (spill <= 0) continue;  // not magenta-tinted
                bool nearKey = false;
                for (int dy = -1; dy <= 1 && !nearKey; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = x + dx, ny = y + dy;
                        if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                        if (prev[static_cast<usize>(ny) * w + nx]) { nearKey = true; break; }
                    }
                if (!nearKey) continue;
                p[0] = static_cast<u8>(static_cast<int>(p[0]) - spill);
                p[2] = static_cast<u8>(static_cast<int>(p[2]) - spill);
                const int a = static_cast<int>(p[3]) - spill;
                p[3] = static_cast<u8>(a < 0 ? 0 : a);
                key[i] = 1;  // cleaned -> the NEXT pass propagates one ring further out
                any = true;
            }
        if (!any) break;  // rim fully cleaned
    }
    // Pass 3: a final GLOBAL sweep of any leftover magenta-tinted OPAQUE texel the rim propagation
    // never reached — ISOLATED interior specks an HD upscale / webp compression scatters INSIDE the
    // leaf (not bordering the pure key, so pass 2's chain walk stops short of them). S. still saw "пара
    // розовых точек в середине" after pass 2. Only reached when keyed>0 (this texture uses magenta as
    // its colour key), so a non-keyed texture — real purple art — already returned above untouched. On
    // a magenta-keyed cutout (RO reserves magenta for transparency, never for real colour) any strongly
    // magenta-tinted texel is a key artifact; neutralise R/B down to G. Only a few dozen pixels qualify
    // on a 1 MP foliage texture, so this cannot eat the green (verified offline on newtree_02.webp).
    for (int i = 0; i < n; ++i) {
        if (key[i]) continue;
        u8* p = &img.rgba[static_cast<usize>(i) * 4];
        // A leftover magenta-KEY speck: R and B BOTH above G (spill>0) with a LOW green. Desaturate it by
        // pulling R,B down to G. Gate on LOW G (not on R≈B): the real leftover pink was red-skewed, e.g.
        // (177,34,126) R≫B, which an |R-B| gate wrongly spared (S. still saw it). Blue (spill<0), red
        // (spill≈0) and purple building stone (high G, e.g. (149,120,189) G=120) are spared; only the
        // low-G magenta-key blend is neutralised. (The channel-clamp that once killed UI blue is gone —
        // this is a spill-based subtract, which can never touch blue since blue's spill is negative.)
        const int spill = std::min<int>(p[0], p[2]) - static_cast<int>(p[1]);
        if (spill > 25 && p[1] < 90) {
            p[0] = static_cast<u8>(static_cast<int>(p[0]) - spill);
            p[2] = static_cast<u8>(static_cast<int>(p[2]) - spill);
        }
    }
    return keyed;
}

bool imageSize(const std::vector<u8>& bytes, u32& w, u32& h) {
    if (bytes.size() >= 24 && bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' && bytes[3] == 'G') {
        auto be32 = [&](usize o) {
            return (u32(bytes[o]) << 24) | (u32(bytes[o + 1]) << 16) | (u32(bytes[o + 2]) << 8) | u32(bytes[o + 3]);
        };
        w = be32(16);  // IHDR is always the first chunk: width @16, height @20
        h = be32(20);
        return w > 0 && h > 0 && w < 65536 && h < 65536;
    }
    if (bytes.size() >= 12 && bytes[0] == 'R' && bytes[1] == 'I' && bytes[2] == 'F' && bytes[3] == 'F' &&
        bytes[8] == 'W' && bytes[9] == 'E' && bytes[10] == 'B' && bytes[11] == 'P')
        return Webp::info(bytes, w, h);
    return false;
}

std::optional<Image> decodeImage(const std::vector<u8>& bytes) {
    prepstat::Timer pt(prepstat::Decode);
    if (bytes.size() >= 8 && bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' &&
        bytes[3] == 'G')
        return Png::decode(bytes);  // PNG
    if (bytes.size() >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF)
        return Png::decode(bytes);  // JPEG (stb handles it too)
    if (bytes.size() >= 2 && bytes[0] == 'B' && bytes[1] == 'M')
        return Bmp::decode(bytes);  // BMP (RO 8-bit palette + magenta key)
    if (bytes.size() >= 12 && bytes[0] == 'R' && bytes[1] == 'I' && bytes[2] == 'F' &&
        bytes[3] == 'F' && bytes[8] == 'W' && bytes[9] == 'E' && bytes[10] == 'B' && bytes[11] == 'P')
        return Webp::decode(bytes);  // WebP (libwebp; nullopt if the build lacks it)
    // TGA has no reliable magic; treat anything else as TGA (RO's other native texture format).
    return Tga::decode(bytes);
}

Image normalFromLuminance(const Image& diffuse, float strength) {
    prepstat::Timer pt(prepstat::Relief);
    // Classic "bump from diffuse" (S.): pixel luminance = height field; the Sobel gradient
    // of that field becomes the tangent-space normal (RGB = n*0.5+0.5, Z up), so the #107
    // shaders consume it unchanged. A hand-authored _n.png wins over this at the call sites.
    Image out;
    if (!diffuse.valid()) return out;
    const u32 w = diffuse.width, h = diffuse.height;
    std::vector<float> lum(static_cast<usize>(w) * h);
    for (usize i = 0; i < lum.size(); ++i) {
        const u8* px = &diffuse.rgba[i * 4];
        lum[i] = (0.299f * px[0] + 0.587f * px[1] + 0.114f * px[2]) / 255.0f;
    }
    out.width = w;
    out.height = h;
    out.rgba.resize(static_cast<usize>(w) * h * 4);
    auto L = [&](i32 x, i32 y) {  // clamp-at-edge sampling
        x = x < 0 ? 0 : (x >= static_cast<i32>(w) ? static_cast<i32>(w) - 1 : x);
        y = y < 0 ? 0 : (y >= static_cast<i32>(h) ? static_cast<i32>(h) - 1 : y);
        return lum[static_cast<usize>(y) * w + x];
    };
    for (i32 y = 0; y < static_cast<i32>(h); ++y)
        for (i32 x = 0; x < static_cast<i32>(w); ++x) {
            const float gx = (L(x + 1, y - 1) + 2.0f * L(x + 1, y) + L(x + 1, y + 1)) -
                             (L(x - 1, y - 1) + 2.0f * L(x - 1, y) + L(x - 1, y + 1));
            const float gy = (L(x - 1, y + 1) + 2.0f * L(x, y + 1) + L(x + 1, y + 1)) -
                             (L(x - 1, y - 1) + 2.0f * L(x, y - 1) + L(x + 1, y - 1));
            const float nx = -gx * strength, ny = -gy * strength, nz = 1.0f;
            const float inv = 1.0f / std::sqrt(nx * nx + ny * ny + nz * nz);
            u8* q = &out.rgba[(static_cast<usize>(y) * w + x) * 4];
            q[0] = static_cast<u8>((nx * inv * 0.5f + 0.5f) * 255.0f + 0.5f);
            q[1] = static_cast<u8>((ny * inv * 0.5f + 0.5f) * 255.0f + 0.5f);
            q[2] = static_cast<u8>((nz * inv * 0.5f + 0.5f) * 255.0f + 0.5f);
            q[3] = 255;
        }
    return out;
}

namespace {
// Mean over (2r+1)^2, the edge repeated.
std::vector<float> boxBlur(const std::vector<float>& src, i32 w, i32 h, i32 r) {
    std::vector<float> rows(src.size()), out(src.size());
    const float k = 1.0f / static_cast<float>(2 * r + 1);
    const auto at = [w](i32 x, i32 y) { return static_cast<usize>(y) * static_cast<usize>(w) + static_cast<usize>(x); };
    for (i32 y = 0; y < h; ++y) {
        double sum = 0.0;
        for (i32 x = -r; x <= r; ++x) sum += src[at(std::clamp(x, 0, w - 1), y)];
        for (i32 x = 0; x < w; ++x) {
            rows[at(x, y)] = static_cast<float>(sum) * k;
            sum += static_cast<double>(src[at(std::min(x + r + 1, w - 1), y)]) - src[at(std::max(x - r, 0), y)];
        }
    }
    std::vector<double> sums(static_cast<usize>(w), 0.0);  // all columns at once: a column at a time misses the cache
    for (i32 y = -r; y <= r; ++y)
        for (i32 x = 0; x < w; ++x) sums[static_cast<usize>(x)] += rows[at(x, std::clamp(y, 0, h - 1))];
    for (i32 y = 0; y < h; ++y) {
        const i32 in = std::min(y + r + 1, h - 1), gone = std::max(y - r, 0);
        for (i32 x = 0; x < w; ++x) {
            double& sum = sums[static_cast<usize>(x)];
            out[at(x, y)] = static_cast<float>(sum) * k;
            sum += static_cast<double>(rows[at(x, in)]) - rows[at(x, gone)];
        }
    }
    return out;
}

// The largest (sign 1) or smallest (sign -1) value within r along both axes.
std::vector<float> widen(const std::vector<float>& src, i32 w, i32 h, i32 r, float sign) {
    std::vector<float> rows(src.size()), out(src.size());
    const auto at = [w](i32 x, i32 y) { return static_cast<usize>(y) * static_cast<usize>(w) + static_cast<usize>(x); };
    for (i32 y = 0; y < h; ++y)
        for (i32 x = 0; x < w; ++x) {
            float m = -1.0e9f;
            for (i32 i = std::max(0, x - r); i <= std::min(w - 1, x + r); ++i) m = std::max(m, sign * src[at(i, y)]);
            rows[at(x, y)] = m;
        }
    for (i32 y = 0; y < h; ++y) {
        const auto first = out.begin() + static_cast<std::ptrdiff_t>(at(0, y));
        std::fill(first, first + w, -1.0e9f);
        for (i32 j = std::max(0, y - r); j <= std::min(h - 1, y + r); ++j)
            for (i32 x = 0; x < w; ++x) out[at(x, y)] = std::max(out[at(x, y)], rows[at(x, j)]);
        for (i32 x = 0; x < w; ++x) out[at(x, y)] *= sign;
    }
    return out;
}
}  // namespace

Image spriteRelief(const Image& frame) {
    prepstat::Timer pt(prepstat::Relief);
    Image out;
    if (!frame.valid()) return out;
    const i32 fw = static_cast<i32>(frame.width), fh = static_cast<i32>(frame.height);
    const auto px = [&](i32 x, i32 y) {
        return &frame.rgba[(static_cast<usize>(y) * frame.width + static_cast<usize>(x)) * 4];
    };
    // the figure's own size, not the frame's: its narrower side
    i32 x0 = fw, x1 = -1, y0 = fh, y1 = -1;
    for (i32 y = 0; y < fh; ++y)
        for (i32 x = 0; x < fw; ++x)
            if (px(x, y)[3] >= 128) x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
    out.width = frame.width;
    out.height = frame.height;
    out.rgba.resize(static_cast<usize>(frame.width) * frame.height * 4);
    if (x1 < 0) {  // nothing drawn in it: level
        for (usize i = 0; i < out.rgba.size(); i += 4) out.rgba[i] = out.rgba[i + 1] = 128, out.rgba[i + 2] = out.rgba[i + 3] = 255;
        return out;
    }
    const f32 size = static_cast<f32>(std::min(x1 - x0, y1 - y0) + 1);
    constexpr f32 kRadii[4] = {0.05f, 0.1f, 0.18f, 0.28f};  // of the size: fingers and blades .. the whole body
    const i32 pad = std::max(2, static_cast<i32>(size * kRadii[3]) + 2);  // empty round the frame: its edge is the figure's
    const i32 w = fw + 2 * pad, h = fh + 2 * pad;
    const usize n = static_cast<usize>(w) * static_cast<usize>(h);
    const auto at = [w](i32 x, i32 y) { return static_cast<usize>(y) * static_cast<usize>(w) + static_cast<usize>(x); };
    std::vector<float> mask(n, 0.0f), lum(n, 0.0f);
    for (i32 y = 0; y < fh; ++y)
        for (i32 x = 0; x < fw; ++x) {
            const u8* p = px(x, y);
            if (p[3] < 128) continue;
            mask[at(x + pad, y + pad)] = 1.0f;
            lum[at(x + pad, y + pad)] = (0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]) / 255.0f;
        }
    // The volume: how much of the figure lies round a point, over a few distances. A half of it at the outline, all of
    // it deep inside, so each thickness swells into a round shape of its own with no creases along the middle.
    std::vector<float> height(n, 0.0f);
    for (const f32 k : kRadii) {
        const i32 r = std::max(1, static_cast<i32>(size * k + 0.5f));
        const std::vector<float> b = boxBlur(boxBlur(mask, w, h, std::max(1, r / 2)), w, h, r);
        const f32 rise = 0.55f * static_cast<f32>(r);
        for (usize i = 0; i < n; ++i) height[i] += rise * std::sqrt(std::clamp(2.0f * b[i] - 1.0f, 0.0f, 1.0f));
    }
    // The parts within it, parted by the lines drawn between them -- the boards of a merchant's cart, a sleeve before a
    // coat (S. 25.12 «тележки у торгашей»): each swells a little on its own.
    {
        const i32 lineR = std::max(1, static_cast<i32>(size / 40.0f + 0.5f));
        std::vector<float> filled = lum;
        for (usize i = 0; i < n; ++i)
            if (mask[i] == 0.0f) filled[i] = 0.0f;
        filled = widen(widen(filled, w, h, lineR, 1.0f), w, h, lineR, -1.0f);
        std::vector<float> part(n, 0.0f);
        for (usize i = 0; i < n; ++i)
            if (mask[i] > 0.0f)
                part[i] = 1.0f - std::clamp(((filled[i] - lum[i]) / (filled[i] + 0.1f) - 0.2f) / 0.35f, 0.0f, 1.0f);
        for (const f32 k : {0.035f, 0.08f}) {
            const i32 r = std::max(1, static_cast<i32>(size * k + 0.5f));
            const std::vector<float> b = boxBlur(boxBlur(part, w, h, std::max(1, r / 2)), w, h, r);
            for (usize i = 0; i < n; ++i)
                if (mask[i] > 0.0f) height[i] += 0.45f * static_cast<f32>(r) * std::sqrt(std::clamp(2.0f * b[i] - 1.0f, 0.0f, 1.0f));
        }
    }
    // The folds and seams on it: the brightness against what is round it, only inside the figure (the blur of the
    // brightness over the blur of the mask, or the empty side would pass for a dark one).
    const auto mean = [&](i32 r) {
        std::vector<float> l = boxBlur(lum, w, h, r);
        const std::vector<float> m = boxBlur(mask, w, h, r);
        for (usize i = 0; i < n; ++i) l[i] = m[i] > 1e-4f ? l[i] / m[i] : 0.0f;
        return l;
    };
    const std::vector<float> fine = mean(std::max(1, static_cast<i32>(size / 64.0f)));
    const std::vector<float> round = mean(std::max(2, static_cast<i32>(size / 12.0f)));
    for (usize i = 0; i < n; ++i)
        if (mask[i] > 0.0f) height[i] += size * 0.05f * std::clamp((fine[i] - round[i]) / (round[i] + 0.15f), -0.6f, 0.6f);
    height = boxBlur(height, w, h, std::max(1, static_cast<i32>(size / 80.0f)));

    const auto pack = [](float v) { return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    for (i32 y = 0; y < fh; ++y)
        for (i32 x = 0; x < fw; ++x) {
            const i32 cx = x + pad, cy = y + pad;
            const float nx = 0.5f * (height[at(cx - 1, cy)] - height[at(cx + 1, cy)]);
            const float ny = 0.5f * (height[at(cx, cy - 1)] - height[at(cx, cy + 1)]);
            const float inv = 1.0f / std::sqrt(nx * nx + ny * ny + 1.0f);
            u8* q = &out.rgba[(static_cast<usize>(y) * frame.width + static_cast<usize>(x)) * 4];
            q[0] = pack(nx * inv * 0.5f + 0.5f);
            q[1] = pack(ny * inv * 0.5f + 0.5f);
            q[2] = pack(inv * 0.5f + 0.5f);
            q[3] = 255;
        }
    return out;
}

void pictureVolume(Image& img) {
    if (!img.valid() || img.width < 16 || img.height < 16) return;
    Image fig = img;  // the relief is smooth: made of a small copy, whatever the pack's size
    downscaleToMaxDim(fig, 640);
    const i32 w = static_cast<i32>(fig.width), h = static_cast<i32>(fig.height);
    const usize n = static_cast<usize>(w) * static_cast<usize>(h);
    // An item stands on white: the pale ground reached from the edge is not the figure, nor a glow or a shadow that
    // fades into it (the colour changes little by little; a figure begins with a step).
    const auto dim = [&](usize i) { return std::min({fig.rgba[i * 4], fig.rgba[i * 4 + 1], fig.rgba[i * 4 + 2]}); };
    std::vector<usize> todo;
    const auto pale = [&](i32 x, i32 y, int from) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        const usize i = static_cast<usize>(y) * static_cast<usize>(w) + static_cast<usize>(x);
        u8* p = &fig.rgba[i * 4];
        const int d = dim(i);
        if (p[3] < 128 || (d < 215 && (d < 70 || std::abs(d - from) > 5))) return;
        p[3] = 0;
        todo.push_back(i);
    };
    bool clear = false;  // the colour key left a ground already
    for (usize i = 0; i < n && !clear; ++i) clear = fig.rgba[i * 4 + 3] < 128;
    if (!clear) {
        for (i32 x = 0; x < w; ++x) pale(x, 0, 255), pale(x, h - 1, 255);
        for (i32 y = 0; y < h; ++y) pale(0, y, 255), pale(w - 1, y, 255);
        while (!todo.empty()) {
            const i32 x = static_cast<i32>(todo.back() % static_cast<usize>(w));
            const i32 y = static_cast<i32>(todo.back() / static_cast<usize>(w));
            const int d = dim(todo.back());
            todo.pop_back();
            pale(x - 1, y, d), pale(x + 1, y, d), pale(x, y - 1, d), pale(x, y + 1, d);
        }
    }
    usize solid = 0;
    for (usize i = 0; i < n; ++i) solid += fig.rgba[i * 4 + 3] >= 128;
    if (solid == 0) return;
    const bool full = solid * 10 > n * 9;
    const Image r = full ? reliefMap(fig, 640, true) : spriteRelief(fig);
    if (!r.valid()) return;

    // how much lighter or darker than a level place, there and then between the texels
    constexpr float lx = -0.5f, ly = 0.55f, lz = 0.67f;
    const float amount = full ? 0.45f : 0.85f;
    std::vector<float> f(static_cast<usize>(r.width) * r.height, 0.0f);
    for (usize i = 0; i < f.size(); ++i) {
        const u8* q = &r.rgba[i * 4];
        const float x = static_cast<float>(q[0]) / 127.5f - 1.0f, y = 1.0f - static_cast<float>(q[1]) / 127.5f;
        const float z = static_cast<float>(q[2]) / 127.5f - 1.0f;
        const float len = std::max(1e-3f, std::sqrt(x * x + y * y + z * z));
        f[i] = std::clamp(amount * ((x * lx + y * ly + z * lz) / len - lz), -0.45f, 0.3f);
    }
    if (!full) {
        // On white the edge found is a guess: the light fades out towards it, so that it never draws a line of its own.
        std::vector<float> in(n);
        for (usize i = 0; i < n; ++i) in[i] = fig.rgba[i * 4 + 3] >= 128 ? 1.0f : 0.0f;
        if (!clear) in = boxBlur(boxBlur(in, w, h, std::max(1, w / 90)), w, h, std::max(1, w / 90));
        for (usize i = 0; i < n; ++i) f[i] *= clear ? in[i] : std::clamp(2.0f * in[i] - 1.0f, 0.0f, 1.0f);
    }
    const i32 rw = static_cast<i32>(r.width), rh = static_cast<i32>(r.height);
    const auto at = [&](i32 x, i32 y) {
        return f[static_cast<usize>(std::clamp(y, 0, rh - 1)) * r.width + static_cast<usize>(std::clamp(x, 0, rw - 1))];
    };
    for (u32 y = 0; y < img.height; ++y) {
        const float v = (static_cast<float>(y) + 0.5f) * static_cast<float>(rh) / static_cast<float>(img.height) - 0.5f;
        const i32 y0 = static_cast<i32>(std::floor(v));
        const float ty = v - static_cast<float>(y0);
        for (u32 x = 0; x < img.width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) * static_cast<float>(rw) / static_cast<float>(img.width) - 0.5f;
            const i32 x0 = static_cast<i32>(std::floor(u));
            const float tx = u - static_cast<float>(x0);
            const float k = (at(x0, y0) * (1.0f - tx) + at(x0 + 1, y0) * tx) * (1.0f - ty) +
                            (at(x0, y0 + 1) * (1.0f - tx) + at(x0 + 1, y0 + 1) * tx) * ty;
            u8* p = &img.rgba[(static_cast<usize>(y) * img.width + x) * 4];
            for (int c = 0; c < 3; ++c) {  // lighter: towards white, so a pale colour does not burn out
                const float q = static_cast<float>(p[c]);
                p[c] = static_cast<u8>(std::clamp(k > 0.0f ? q + (255.0f - q) * k * 0.6f + q * k * 0.4f : q * (1.0f + k),
                                                  0.0f, 255.0f) + 0.5f);
            }
        }
    }
}

Image reliefMap(const Image& diffuse, u32 maxDim, bool model) {
    prepstat::Timer pt(prepstat::Relief);
    Image out;
    if (!diffuse.valid()) return out;
    // brightness, averaged down to maxDim; the cut-out texels (keyed to black) take no part
    u32 f = 1;
    while (diffuse.width / f > maxDim || diffuse.height / f > maxDim) f *= 2;
    const u32 uw = std::max(1u, diffuse.width / f), uh = std::max(1u, diffuse.height / f);
    const i32 w = static_cast<i32>(uw), h = static_cast<i32>(uh);
    const usize n = static_cast<usize>(uw) * uh;
    std::vector<float> lum(n);
    double total = 0.0;
    usize solid = 0;
    for (u32 y = 0; y < uh; ++y)
        for (u32 x = 0; x < uw; ++x) {
            float sum = 0.0f;
            u32 cnt = 0;
            for (u32 j = y * f; j < std::min((y + 1) * f, diffuse.height); ++j)
                for (u32 i = x * f; i < std::min((x + 1) * f, diffuse.width); ++i) {
                    const u8* p = &diffuse.rgba[(static_cast<usize>(j) * diffuse.width + i) * 4];
                    if (p[3] < 128) continue;
                    sum += (0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]) / 255.0f;
                    ++cnt;
                }
            lum[static_cast<usize>(y) * uw + x] = cnt ? sum / static_cast<float>(cnt) : -1.0f;
            if (cnt) total += sum / static_cast<float>(cnt), ++solid;
        }
    const float mean = solid ? static_cast<float>(total / static_cast<double>(solid)) : 0.0f;
    for (float& v : lum)
        if (v < 0.0f) v = mean;

    // the pack's textures are drawn all over with fine grain (S. 25.12: ra_fild01's cliffs looked like hammered metal):
    // what is smaller than ~1/100 of the texture is no relief, in an enlarged one too
    // A model's texture is a sheet of small things (a roof's row of tiles is 1/45 of it, S. 25.12 «на крышах черепица
    // выглядит плоской»): there a third of that.
    const i32 side = std::max(w, h), fine = std::max(1, side * (model ? 1 : 3) / 512);
    const i32 seamR = std::max(2, side * (model ? 7 : 12) / 512);
    const std::vector<float> soft = boxBlur(boxBlur(lum, w, h, fine), w, h, fine);         // no speckle
    const std::vector<float> filled = widen(widen(soft, w, h, seamR, 1.0f), w, h, seamR, -1.0f);  // dark lines closed
    const std::vector<float> around = boxBlur(soft, w, h, std::max(2, side / 32));
    // the bulk of the rock: broad light and dark, against the texture's own shading over a quarter of it
    const i32 broadR = std::max(1, side / 40);
    const std::vector<float> broad = boxBlur(boxBlur(lum, w, h, broadR), w, h, broadR);
    const std::vector<float> wide = boxBlur(broad, w, h, std::max(2, side / 8));
    std::vector<float> height(n);
    for (usize i = 0; i < n; ++i) {
        float seam = std::clamp(((filled[i] - soft[i]) / (filled[i] + 0.12f) - 0.08f) / 0.40f, 0.0f, 1.0f);
        seam = seam * seam * (3.0f - 2.0f * seam);
        const float body = std::clamp((soft[i] - around[i]) / (around[i] + 0.12f), -0.5f, 0.5f);
        const float bulk = std::clamp((broad[i] - wide[i]) / (wide[i] + 0.12f), -0.5f, 0.5f);
        height[i] = std::clamp(0.72f - 0.62f * seam + 0.35f * body + (model ? 1.6f : 0.8f) * bulk, 0.0f, 1.0f);
    }
    height = boxBlur(height, w, h, fine);

    out.width = uw;
    out.height = uh;
    out.rgba.resize(n * 4);
    // a small texture's texel covers more of the surface: the same step in height is a gentler slope there
    const float slope = 2.6f * std::clamp(static_cast<float>(side) / static_cast<float>(kReliefDim), 0.5f, 2.0f);
    const auto at = [&](i32 x, i32 y) {
        return height[static_cast<usize>(std::clamp(y, 0, h - 1)) * uw + static_cast<usize>(std::clamp(x, 0, w - 1))];
    };
    const auto pack = [](float v) { return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    for (i32 y = 0; y < h; ++y)
        for (i32 x = 0; x < w; ++x) {
            const float gx = (at(x + 1, y - 1) + 2.0f * at(x + 1, y) + at(x + 1, y + 1)) -
                             (at(x - 1, y - 1) + 2.0f * at(x - 1, y) + at(x - 1, y + 1));
            const float gy = (at(x - 1, y + 1) + 2.0f * at(x, y + 1) + at(x + 1, y + 1)) -
                             (at(x - 1, y - 1) + 2.0f * at(x, y - 1) + at(x + 1, y - 1));
            const float nx = -gx * slope, ny = -gy * slope;
            const float inv = 1.0f / std::sqrt(nx * nx + ny * ny + 1.0f);
            u8* q = &out.rgba[(static_cast<usize>(y) * uw + static_cast<usize>(x)) * 4];
            q[0] = pack(nx * inv * 0.5f + 0.5f);
            q[1] = pack(ny * inv * 0.5f + 0.5f);
            q[2] = pack(inv * 0.5f + 0.5f);
            q[3] = pack(at(x, y));
        }
    return out;
}

std::string normalMapPath(const std::string& diffusePath) {
    // Replace the extension after the last '.' (only if that '.' is in the final path segment) with
    // "_n.png"; if there is no extension, just append "_n.png".
    const usize slash = diffusePath.find_last_of("/\\");
    const usize dot = diffusePath.find_last_of('.');
    const bool hasExt = dot != std::string::npos && (slash == std::string::npos || dot > slash);
    const std::string stem = hasExt ? diffusePath.substr(0, dot) : diffusePath;
    return stem + "_n.png";
}

void downscaleToMaxDim(Image& img, u32 maxDim) {
    prepstat::Timer pt(prepstat::Resize);
    if (maxDim == 0 || !img.valid()) return;
    while (img.width > maxDim || img.height > maxDim) {
        const u32 w = img.width, h = img.height;
        const u32 nw = std::max<u32>(1, w >> 1), nh = std::max<u32>(1, h >> 1);
        std::vector<u8> out(static_cast<usize>(nw) * nh * 4);
        for (u32 y = 0; y < nh; ++y) {
            const u32 ys[2] = {std::min(h - 1, y * 2), std::min(h - 1, y * 2 + 1)};
            for (u32 x = 0; x < nw; ++x) {
                const u32 xs[2] = {std::min(w - 1, x * 2), std::min(w - 1, x * 2 + 1)};
                const u8* p[4] = {&img.rgba[(static_cast<usize>(ys[0]) * w + xs[0]) * 4],
                                  &img.rgba[(static_cast<usize>(ys[0]) * w + xs[1]) * 4],
                                  &img.rgba[(static_cast<usize>(ys[1]) * w + xs[0]) * 4],
                                  &img.rgba[(static_cast<usize>(ys[1]) * w + xs[1]) * 4]};
                const u32 sumA = static_cast<u32>(p[0][3]) + p[1][3] + p[2][3] + p[3][3];
                u8* q = &out[(static_cast<usize>(y) * nw + x) * 4];
                for (int c = 0; c < 3; ++c) {
                    if (sumA > 0) {
                        const u32 s = static_cast<u32>(p[0][c]) * p[0][3] + static_cast<u32>(p[1][c]) * p[1][3] +
                                      static_cast<u32>(p[2][c]) * p[2][3] + static_cast<u32>(p[3][c]) * p[3][3];
                        q[c] = static_cast<u8>((s + sumA / 2) / sumA);
                    } else {
                        q[c] = static_cast<u8>((static_cast<u32>(p[0][c]) + p[1][c] + p[2][c] + p[3][c] + 2) / 4);
                    }
                }
                q[3] = static_cast<u8>((sumA + 2) / 4);
            }
        }
        img.width = nw;
        img.height = nh;
        img.rgba.swap(out);
    }
}

}  // namespace uaro
