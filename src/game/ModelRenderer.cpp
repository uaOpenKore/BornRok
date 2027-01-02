#include "game/ModelRenderer.hpp"
#include "world/ClothSway.hpp"
#include "game/ReliefUp.hpp"
#include "game/OrigTextures.hpp"
#include "core/PrepStats.hpp"

#include <mutex>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <optional>
#include <future>
#include <thread>
#include <unordered_set>
#include <unordered_map>
#include <vector>

#include "app/Application.hpp"
#include "core/FrameProf.hpp"
#include "core/thread/ThreadRole.hpp"
#include "render/MipChain.hpp"
#include "render/SharedTextures.hpp"
#include "resource/TexDiskCache.hpp"
#include "upscale/Upscaler.hpp"
#include "upscale/Feeds.hpp"
#include "core/simd/Kernels.hpp"
#include "core/Log.hpp"
#include "core/math/Frustum.hpp"
#include "formats/ImageIO.hpp"
#include "render/SamplerFilter.hpp"
#include "render/SceneLook.hpp"
#include "render/Shader.hpp"
#include "render/BgfxCompat.hpp"
#include "render/TexCompress.hpp"
#include "world/FountainWater.hpp"
#include "world/NightWindows.hpp"
#include "world/ReliefCut.hpp"
#include "world/TownLamps.hpp"
#include "world/ModelMesh.hpp"

namespace uaro {

namespace {
using GpuVertex = ClothVertex;  // its colour = how a flag sways

void modelLayout(bgfx::VertexLayout& layout) {
    layout.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Uint8, true)
        .add(bgfx::Attrib::Normal, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Tangent, 3, bgfx::AttribType::Float)
        .end();
}

// 3x3 RSM node matrix (column-major) -> 4x4.
Mat4 mat3to4(const f32* m3) {
    Mat4 m = Mat4::identity();
    m.m[0] = m3[0]; m.m[1] = m3[1]; m.m[2] = m3[2];
    m.m[4] = m3[3]; m.m[5] = m3[4]; m.m[6] = m3[5];
    m.m[8] = m3[6]; m.m[9] = m3[7]; m.m[10] = m3[8];
    return m;
}

// Unit quaternion (x,y,z,w) -> 4x4 rotation, same column-major layout as mat3to4 (glMatrix
// convention, matching roBrowser's RSM node animation). Used to spin animated nodes (propellers).
Mat4 quatToMat4(const f32* q) {
    const f32 x = q[0], y = q[1], z = q[2], w = q[3];
    Mat4 m = Mat4::identity();
    m.m[0] = 1 - 2 * (y * y + z * z); m.m[1] = 2 * (x * y + w * z);     m.m[2] = 2 * (x * z - w * y);
    m.m[4] = 2 * (x * y - w * z);     m.m[5] = 1 - 2 * (x * x + z * z); m.m[6] = 2 * (y * z + w * x);
    m.m[8] = 2 * (x * z + w * y);     m.m[9] = 2 * (y * z - w * x);     m.m[10] = 1 - 2 * (x * x + y * y);
    return m;
}

// Spherical interpolation of two quaternions (shortest arc), nlerp fallback when near-parallel.
void quatSlerp(const f32* a, const f32* b, f32 t, f32* out) {
    f32 d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    f32 bb[4] = {b[0], b[1], b[2], b[3]};
    if (d < 0.0f) { d = -d; bb[0] = -bb[0]; bb[1] = -bb[1]; bb[2] = -bb[2]; bb[3] = -bb[3]; }
    f32 s0, s1;
    if (d > 0.9995f) { s0 = 1.0f - t; s1 = t; }  // nearly parallel -> linear
    else {
        const f32 th = std::acos(d), st = std::sin(th);
        s0 = std::sin((1.0f - t) * th) / st;
        s1 = std::sin(t * th) / st;
    }
    for (int i = 0; i < 4; ++i) out[i] = s0 * a[i] + s1 * bb[i];
    const f32 l = std::sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2] + out[3] * out[3]);
    if (l > 1e-8f) for (int i = 0; i < 4; ++i) out[i] /= l;
}

// Interpolated rotation of a keyframed node at wall-clock `timeSec`. roBrowser advances RSM node
// animation by frame = (now_ms % animLength); keyframe .frame values are those ms positions.
Mat4 animRotAt(const std::vector<RsmRotKey>& keys, i32 animLen, double timeSec) {
    if (keys.empty()) return Mat4::identity();
    if (keys.size() == 1 || animLen <= 0) return quatToMat4(keys[0].q);
    double tf = std::fmod(timeSec * 1000.0, static_cast<double>(animLen));
    if (tf < 0) tf += animLen;
    usize k1 = 0;
    while (k1 < keys.size() && static_cast<double>(keys[k1].frame) < tf) ++k1;
    if (k1 == 0) return quatToMat4(keys.front().q);
    if (k1 >= keys.size()) return quatToMat4(keys.back().q);
    const usize k0 = k1 - 1;
    const double f0 = keys[k0].frame, f1 = keys[k1].frame;
    const f32 frac = (f1 > f0) ? static_cast<f32>((tf - f0) / (f1 - f0)) : 0.0f;
    f32 q[4];
    quatSlerp(keys[k0].q, keys[k1].q, frac, q);
    return quatToMat4(q);
}

// A cut-out's (foliage, flags) mip chain, RGBA8, that keeps its coverage (S. 21.12: their x2 had no mips, so a far
// tree read the whole 4x texture -- ~10 ms of GPU on a 780M). Plain mips thinned them to "only stumps" far off, so
// each level is the alpha-weighted average (no dark fringe from the keyed-out texels) with its alpha scaled until as
// many texels pass the shader's a >= 0.5 test as in the full-size one (Castano's coverage-preserving mips). Point
// sampled as before: the nearest level, crisp.
std::vector<u8> cutoutMipChain(const u8* rgba0, u32 w, u32 h) {
    prepstat::Timer pt(prepstat::Mips);
    auto coverage = [](const std::vector<u8>& img, float scale) {
        usize n = 0;
        for (usize i = 3; i < img.size(); i += 4) n += static_cast<float>(img[i]) * scale >= 127.5f;
        return static_cast<double>(n) / static_cast<double>(std::max<usize>(1, img.size() / 4));
    };
    std::vector<u8> prev(rgba0, rgba0 + static_cast<usize>(w) * h * 4);
    const double cov0 = coverage(prev, 1.0f);
    std::vector<u8> out(prev);
    u32 pw = w, ph = h;
    while (pw > 1 || ph > 1) {
        const u32 nw = std::max<u32>(1, pw >> 1), nh = std::max<u32>(1, ph >> 1);
        std::vector<u8> cur(static_cast<usize>(nw) * nh * 4);
        for (u32 y = 0; y < nh; ++y)
            for (u32 x = 0; x < nw; ++x) {
                u32 sum[4] = {0, 0, 0, 0}, cnt = 0, plain[3] = {0, 0, 0};
                for (u32 dy = 0; dy < 2; ++dy)
                    for (u32 dx = 0; dx < 2; ++dx) {
                        const u32 sx = std::min(pw - 1, x * 2 + dx), sy = std::min(ph - 1, y * 2 + dy);
                        const u8* q = &prev[(static_cast<usize>(sy) * pw + sx) * 4];
                        for (int c = 0; c < 3; ++c) {
                            sum[c] += q[c] * q[3];
                            plain[c] += q[c];
                        }
                        sum[3] += q[3];
                        ++cnt;
                    }
                u8* d = &cur[(static_cast<usize>(y) * nw + x) * 4];
                for (int c = 0; c < 3; ++c)
                    d[c] = static_cast<u8>(sum[3] ? (sum[c] + sum[3] / 2) / sum[3] : (plain[c] + cnt / 2) / cnt);
                d[3] = static_cast<u8>((sum[3] + cnt / 2) / cnt);
            }
        // the alpha scale that keeps the coverage (it only grows with the scale)
        float lo = 0.0f, hi = 8.0f;
        for (int it = 0; it < 12; ++it) {
            const float mid = 0.5f * (lo + hi);
            (coverage(cur, mid) < cov0 ? lo : hi) = mid;
        }
        std::vector<u8> scaled(cur);
        for (usize i = 3; i < scaled.size(); i += 4)
            scaled[i] = static_cast<u8>(std::min(255.0f, static_cast<float>(scaled[i]) * hi + 0.5f));
        out.insert(out.end(), scaled.begin(), scaled.end());
        prev.swap(cur);  // the next level from the unscaled one
        pw = nw;
        ph = nh;
    }
    return out;
}

// A cut-out's chain as it is kept and uploaded: the coverage-keeping mips, BC7 when the GPU takes it (S. 21.12).
void cutoutChain(const u8* rgba0, u32 w, u32 h, bool bc7, std::vector<u8>& chain, u8& fmt) {
    chain = cutoutMipChain(rgba0, w, h);
    fmt = static_cast<u8>(bc::Format::RGBA8);
    if (!bc7 || w < 4 || h < 4 || (w & 3) != 0 || (h & 3) != 0) return;
    prepstat::Timer pt(prepstat::Bc);
    std::vector<u8> out = bc::encodeChain(chain, w, h, bc::Format::BC7);
    if (out.size() != bc::chainBytes(w, h, bc::Format::BC7)) return;
    chain.swap(out);
    fmt = static_cast<u8>(bc::Format::BC7);
}

// A cut-out kept from before (RGBA8 level 0 only) uploaded with its coverage-keeping mips (point sampled).
bgfx::TextureHandle createCutout(u16 w, u16 h, const u8* rgba) {
    const std::vector<u8> chain = cutoutMipChain(rgba, w, h);
    return bgfx::createTexture2D(w, h, true, 1, bgfx::TextureFormat::RGBA8,
                                 BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_POINT,
                                 bgfx::copy(chain.data(), static_cast<u32>(chain.size())));
}

// A model texture decoded and prepared on the CPU (decode, magenta key + despill, size cap, mip chain).
// Pure CPU work with no bgfx calls, so a map's textures are prepared on all cores; the uploads stay on
// the game thread (uploadPrepared). Prontera's 209 model textures took ~11 s one by one (S. 2026-11-30).
struct PreparedTex {
    Image img;
    usize keyed = 0;
    std::vector<u8> chain;  // mip chain for the opaque (mipmapped) ones, else empty
    u8 fmt = 0;             // bc::Format of chain (BC1/BC3 on the fly, S. 17.12)
    u8 avg[4] = {0, 0, 0, 0};  // its 1x1 mip: the placeholder until the upload
    std::string logLine;    // the modeltex diagnostic, logged by the game thread
    bool ok = false;
    bool translucent = false;  // see-through (glass): enough texels with a partial alpha (isTranslucent)
};

// A see-through texture (S. 20.12, yuno_in03 museum glass: sageculti_00.tga is alpha ~200 all over, medium01.tga
// ~170 on half of it): at least a tenth of its texels partly transparent. A cut-out's anti-aliased rim stays under.
bool isTranslucent(const Image& img) {
    const usize n = static_cast<usize>(img.width) * img.height;
    usize semi = 0;
    for (usize i = 0; i < n; ++i) {
        const u8 a = img.rgba[i * 4 + 3];
        if (a >= 16 && a <= 240) ++semi;
    }
    return n > 0 && semi * 10 >= n;
}

// The see-through textures met so far, by name (game thread only): a map that takes one resident for another map
// marks its batches from here (S. 20.12).
std::unordered_set<std::string> g_translucent;
// The textures without one see-through texel, by name (game thread only): what bc::solid found at the last upload.
std::unordered_set<std::string> g_solid;
// Where the plants' textures are see-through (ClothSway splitLeaves), by name; made by prepareTextures on any thread. A node
// stays where it is, so a mask once found may be read without the lock.
std::mutex g_leafMutex;
std::unordered_map<std::string, std::vector<u8>> g_leafMasks;
const std::vector<u8>* leafMask(const std::string& name) {
    std::lock_guard lock(g_leafMutex);
    const auto it = g_leafMasks.find(name);
    return it == g_leafMasks.end() ? nullptr : &it->second;
}
std::vector<u8> makeLeafMask(const std::vector<u8>& bytes) {
    const bool cache = texcache::global().isOpen();
    const u64 key = cache ? texcache::keyOf('L', bytes.data(), bytes.size(), 1) : 0;
    const usize n = static_cast<usize>(kLeafMask) * kLeafMask;
    if (auto e = cache ? texcache::global().get(key) : std::nullopt; e && e->rgba.size() == n) return std::move(e->rgba);
    std::vector<u8> out(n, 0);
    auto img = decodeImage(bytes);
    if (!img || !img->valid()) return out;
    keyAndDespillMagenta(*img);
    for (u32 y = 0; y < kLeafMask; ++y)
        for (u32 x = 0; x < kLeafMask; ++x) {
            const usize at = static_cast<usize>((2 * y + 1) * img->height / (2 * kLeafMask)) * img->width +
                             (2 * x + 1) * img->width / (2 * kLeafMask);
            out[static_cast<usize>(y) * kLeafMask + x] = img->rgba[at * 4 + 3] < 128 ? 1 : 0;
        }
    if (cache) {
        texcache::Entry e;
        e.w = kLeafMask, e.h = kLeafMask / 4;
        e.rgba = out;
        texcache::global().put(key, e);
    }
    return out;
}
constexpr u32 kTranslucentBit = 0x80000000u;  // in texcache::Entry::keyed (a texel count, far below it)

// A texture pack's override of a see-through .tga came out opaque (S. 20.12: 0.0.746 glass still solid with the packs
// — their re-exports drop the alpha, as the effect .webp did): when the original .tga is see-through, the override
// takes its alpha (bilinear, pixel centres on pixel centres). Only .tga: the other originals carry no alpha.
void glassAlphaFromOriginal(Image& img, const std::string& vpath, const Vfs& vfs) {
    if (vpath.size() < 4) return;
    std::string ext = vpath.substr(vpath.size() - 4);
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext != ".tga") return;
    for (usize i = 3; i < img.rgba.size(); i += 4)
        if (img.rgba[i] != 255) return;  // it has an alpha of its own
    // the .tga in the game's files, else in the pack of originals (S. 20.12: «тга можно брать с ориг пака»)
    std::optional<Image> orig;
    if (auto raw = vfs.readQuiet(vpath)) orig = decodeImage(*raw);
    if (!orig || !orig->valid() || !isTranslucent(*orig)) {
        orig.reset();
        if (auto raw = readOriginalTexture(vpath)) orig = decodeImage(*raw);
    }
    if (!orig || !orig->valid() || !isTranslucent(*orig)) return;
    const auto a = [&](int x, int y) {
        x = std::clamp(x, 0, static_cast<int>(orig->width) - 1);
        y = std::clamp(y, 0, static_cast<int>(orig->height) - 1);
        return static_cast<float>(orig->rgba[(static_cast<usize>(y) * orig->width + x) * 4 + 3]);
    };
    const float sx = static_cast<float>(orig->width) / img.width, sy = static_cast<float>(orig->height) / img.height;
    for (u32 y = 0; y < img.height; ++y)
        for (u32 x = 0; x < img.width; ++x) {
            const float fx = (x + 0.5f) * sx - 0.5f, fy = (y + 0.5f) * sy - 0.5f;
            const int x0 = static_cast<int>(std::floor(fx)), y0 = static_cast<int>(std::floor(fy));
            const float tx = fx - x0, ty = fy - y0;
            const float v = (a(x0, y0) * (1 - tx) + a(x0 + 1, y0) * tx) * (1 - ty) +
                            (a(x0, y0 + 1) * (1 - tx) + a(x0 + 1, y0 + 1) * tx) * ty;
            img.rgba[(static_cast<usize>(y) * img.width + x) * 4 + 3] = static_cast<u8>(std::clamp(v + 0.5f, 0.0f, 255.0f));
        }    log::info("models: '{}' opaque override, the original's see-through alpha taken", vpath);
}

PreparedTex prepareTex(const std::vector<u8>& bytes, const char* dbgName, bool compress = true, bool half = false,
                       const std::string* vpath = nullptr, const Vfs* vfs = nullptr) {
    PreparedTex out;
    // converted before (S. 17.12 disk cache): keyed by the file bytes + the settings that shape the result
    u64 ckey = 0;
    const bool cache = texcache::global().isOpen() && bytes.size() >= 4096;
    if (cache) {
        ckey = texcache::keyOf('m', bytes.data(), bytes.size(),
                               static_cast<u64>(std::max(0, g_texMaxDim)) | (u64(half) << 32) | (u64(compress) << 33) |
                                   (u64(g_texCompress.load()) << 34) | (u64(1) << 36) | (u64(1) << 37));  // 36: the glass flag + its alpha; 37: cut-outs with mips (BC7)
        if (auto e = texcache::global().get(ckey); e && e->w > 0 && e->h > 0 && (!e->chain.empty() || !e->rgba.empty())) {
            out.keyed = e->keyed & ~kTranslucentBit;
            out.translucent = (e->keyed & kTranslucentBit) != 0;
            out.chain = std::move(e->chain);
            out.fmt = e->fmt;
            std::copy_n(e->avg, 4, out.avg);
            out.img.width = e->w;
            out.img.height = e->h;
            out.img.rgba = std::move(e->rgba);
            out.ok = true;
            return out;
        }
    }
    auto img = decodeImage(bytes);  // BMP/PNG/TGA/JPG by magic (model textures may ship as PNG)
    if (!img || !img->valid()) return out;
    // RO magenta colour key + rim despill (shared with the ground path): punch out the magenta-
    // dominant transparent key AND fade the anti-aliased pink halo a content maker's PNG foliage
    // leaves behind (S.: "вокруг листьев розовый контур"). Edge-local, so real purples survive.
    if (vpath && vfs) glassAlphaFromOriginal(*img, *vpath, *vfs);
    out.keyed = keyAndDespillMagenta(*img);
    out.translucent = isTranslucent(*img);
    // Diagnostic (S.: magenta persists on foliage): prove which model textures hit the despill and how
    // many key texels were punched out. Also scan for OPAQUE magenta-ish pixels that SURVIVED all passes
    // and report the worst one's RGB — that pins the exact colour of the leftover pink so the key/despill
    // thresholds can be matched to it instead of guessed.
    if (dbgName) {
        prepstat::Timer ptd(prepstat::Diag);  // the leftover-pink scan (a diagnostic)
        usize resid = 0;
        int wr = 0, wg = 0, wb = 0, worst = 0;
        const usize np = static_cast<usize>(img->width) * img->height;
        for (usize i = 0; i < np; ++i) {
            const u8* p = &img->rgba[i * 4];
            if (p[3] < 128) continue;  // discarded by the a<0.5 cutout anyway
            const int sp = std::min<int>(p[0], p[2]) - static_cast<int>(p[1]);
            if (sp > 15) {
                ++resid;
                if (sp > worst) { worst = sp; wr = p[0]; wg = p[1]; wb = p[2]; }
            }
        }
        out.logLine = "modeltex " + std::string(dbgName) + " " + std::to_string(img->width) + "x" +
                      std::to_string(img->height) + " keyed=" + std::to_string(out.keyed) + " residPink=" +
                      std::to_string(resid) + " worst=(" + std::to_string(wr) + "," + std::to_string(wg) + "," +
                      std::to_string(wb) + ")";
    }
    // Texture size cap (g_texMaxDim, Settings -> Video -> Texture Size): shrink before the upload/mips.
    downscaleToMaxDim(*img, static_cast<u32>(std::max(0, g_texMaxDim)));
    if (half && std::max(img->width, img->height) > 32)  // low video memory: half size per side
        downscaleToMaxDim(*img, std::max(img->width, img->height) / 2);
    // Alpha-cutout textures (foliage, flags) stay POINT-sampled with no mips: any blend bleeds
    // their thin geometry below the discard cutoff so it frays at distance ("only stumps"). Opaque
    // building textures take mips + anisotropic filtering so they stay crisp far away (S.).
    if (out.keyed <= 8) {
        out.chain = mipChain(img->rgba, img->width, img->height);
        std::copy_n(out.chain.end() - 4, 4, out.avg);
        if (compress) compressMipChain(out.chain, img->width, img->height, out.fmt);  // not relief maps (RGBA8)
        if (out.fmt != 0) img->rgba = std::vector<u8>();  // only the compressed chain is uploaded
    } else {  // a cut-out: coverage-keeping mips, BC7 (S. 21.12); point sampled at the upload
        cutoutChain(img->rgba.data(), img->width, img->height, compress && g_texBc7.load(), out.chain, out.fmt);
        img->rgba = std::vector<u8>();  // level 0 is in the chain
    }
    out.img = std::move(*img);
    out.ok = true;
    if (cache && out.img.width <= 0xffff && out.img.height <= 0xffff) {
        texcache::Entry e;
        e.w = static_cast<u16>(out.img.width);
        e.h = static_cast<u16>(out.img.height);
        e.fmt = out.fmt;
        e.keyed = static_cast<u32>(out.keyed) | (out.translucent ? kTranslucentBit : 0u);
        std::copy_n(out.avg, 4, e.avg);
        e.chain = out.chain;
        e.rgba = out.img.rgba;
        texcache::global().put(ckey, e);
    }
    return out;
}

bgfx::TextureHandle uploadPrepared(const PreparedTex& t) {
    if (!t.ok) return BGFX_INVALID_HANDLE;
    if (!t.logLine.empty()) log::info("{}", t.logLine);
    const u16 w = static_cast<u16>(t.img.width), h = static_cast<u16>(t.img.height);
    if (t.chain.empty()) return createCutout(w, h, t.img.rgba.data());
    const u64 flags = t.keyed > 8 ? (BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_POINT)
                                  : (BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_MIN_ANISOTROPIC |
                                     BGFX_SAMPLER_MAG_ANISOTROPIC);
    return bgfx::createTexture2D(w, h, true, 1, texFormatOf(t.fmt), flags,
                                 bgfx::copy(t.chain.data(), static_cast<u32>(t.chain.size())));
}

} // namespace

struct ModelRenderer::RawBatch {
    std::string tex;
    u32 start, count;
    bool leaf = false;
    u32 inner = 0;
};
struct ModelRenderer::PendingAnim {
    std::vector<GpuVertex> v;
    std::vector<u32> i;
    std::vector<RawBatch> r;
    std::vector<AnimStep> steps;
    i32 animLen;
};
struct ModelRenderer::Built {
    std::vector<GpuVertex> verts;
    std::vector<u32> indices;
    std::vector<RawBatch> raw;
    std::vector<PendingAnim> pending;
    f32 cx = 0.0f, cz = 0.0f, by = 0.0f, hx = 0.0f, hy = 0.0f, hz = 0.0f;  // its box: middle, foot, half sizes
    f32 swingReach = 0.0f;
    bool ok = false, anySpin = false, flag = false, plant = false;
    bool sways = false, plantWood = false, canvasFrame = false;
};

struct ModelTexPrep {
    std::vector<ModelRenderer::Built> built;  // parallel to map.rsmCache; empty = not built ahead
    std::unordered_map<std::string, PreparedTex> prepared;
    usize sharedSkipped = 0;  // resident for another map: not read nor decoded
    bool half = false;        // made at half size per side (low video memory)
    std::unordered_set<std::string> late;  // not made: the player went through the portal first (hurry)
};

std::shared_ptr<ModelTexPrep> ModelRenderer::prepareTextures(Vfs& vfs, const MapData& map, unsigned threads,
                                                             bool half, const std::unordered_set<std::string>* only,
                                                             const std::atomic<bool>* hurry) {
    std::vector<std::string> list;
    std::unordered_set<std::string> seen;
    for (const Rsm& rsm : map.rsmCache)
        for (const std::string& n : rsm.textures())
            if (!n.empty() && (!only || only->count(n)) && seen.insert(n).second) list.push_back(n);
    // the plants' leaves are told from their wood by the texture (once a texture, kept on disk)
    std::vector<std::string> leafNames;
    std::vector<std::vector<u8>> leafBytes;
    std::unordered_set<int> plants;
    for (const auto& [obj, mi] : map.placements)
        if (mi >= 0 && static_cast<usize>(mi) < map.rsmCache.size() && !plants.count(mi) && isPlantModel(obj.filename)) plants.insert(mi);
    std::unordered_set<std::string> asked;
    for (const int mi : plants)
        for (const std::string& n : map.rsmCache[static_cast<usize>(mi)].textures())
            if (!n.empty() && !leafMask(n) && asked.insert(n).second)
                if (auto bytes = vfs.readPreferPng("data/texture/" + n)) {
                    leafNames.push_back(n);
                    leafBytes.push_back(std::move(*bytes));
                }
    std::atomic<usize> next{0};
    const auto work = [&] {
        for (usize i; (i = next.fetch_add(1)) < leafNames.size();) {
            std::vector<u8> mask = makeLeafMask(leafBytes[i]);
            std::lock_guard lock(g_leafMutex);
            g_leafMasks.emplace(leafNames[i], std::move(mask));
        }
    };
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < std::max(1u, threads) && t < leafNames.size(); ++t) pool.emplace_back(work);
    work();
    for (std::thread& t : pool) t.join();
    // the models put together (the leaf masks above are theirs); the upgrade to full-size textures needs none
    std::vector<Built> built(only ? 0 : map.rsmCache.size());
    const std::vector<std::string> files = modelFiles(map);
    std::atomic<usize> nextModel{0};
    const auto build = [&] {
        for (usize i; (i = nextModel.fetch_add(1)) < built.size();) built[i] = buildModel(map.rsmCache[i], files[i]);
    };
    pool.clear();
    prepstat::Stats* const ps = prepstat::t_cur;
    for (unsigned t = 1; t < std::max(1u, threads) && t < built.size(); ++t)
        pool.emplace_back([&build, ps] { prepstat::onHelper(ps, build); });
    build();
    for (std::thread& t : pool) t.join();
    std::shared_ptr<ModelTexPrep> out = prepareNamed(vfs, list, threads, half, hurry);
    out->built = std::move(built);
    return out;
}

// The bytes of `v` for a bgfx buffer, not copied: `owner` holds them until the render thread has read them.
template <class T>
static const bgfx::Memory* sharedMemory(const std::vector<T>& v, std::shared_ptr<const void> owner) {
    return bgfx::makeRef(v.data(), static_cast<u32>(v.size() * sizeof(T)),
                         [](void*, void* p) { delete static_cast<std::shared_ptr<const void>*>(p); },
                         new std::shared_ptr<const void>(std::move(owner)));
}
template <class T>
static const bgfx::Memory* handedOver(std::vector<T>&& v) {
    const auto own = std::make_shared<std::vector<T>>(std::move(v));
    return sharedMemory(*own, own);
}

// What load() needs of a model beyond its textures: the nodes put together, the wind's marks, the leaves told from the
// wood. Any thread (a map's were up to 41 ms of one frame, S. 02.01 log).
ModelRenderer::Built ModelRenderer::buildModel(const Rsm& rsm, const std::string& file) {
    Built out;
    ModelMesh mesh = ModelMesh::build(rsm);
    const auto& nodes = rsm.nodes();

    // Node world matrices (compose the hierarchy by parent name).
    std::vector<Mat4> world(nodes.size());
    std::vector<char> done(nodes.size(), 0), visiting(nodes.size(), 0);
    std::function<Mat4(int)> worldOf = [&](int i) -> Mat4 {
        if (done[i]) return world[i];
        if (visiting[i]) return Mat4::identity();  // guard against malformed cycles
        visiting[i] = 1;
        const RsmNode& n = nodes[i];
        Mat4 local = Mat4::translation({n.pos[0], n.pos[1], n.pos[2]});
        if (n.rotAngle != 0.0f)
            local = local * Mat4::rotationAxis(n.rotAngle, {n.rotAxis[0], n.rotAxis[1], n.rotAxis[2]});
        local = local * Mat4::scaling({n.scale[0], n.scale[1], n.scale[2]});
        const int p = modelParent(rsm, static_cast<usize>(i));
        Mat4 m = p >= 0 ? worldOf(p) * local : local;
        visiting[i] = 0;
        done[i] = 1;
        world[i] = m;
        return m;
    };

    // Flatten node meshes into one model-space buffer.
    std::vector<GpuVertex>& verts = out.verts;
    std::vector<u32>& indices = out.indices;
    std::vector<RawBatch>& raw = out.raw;

    // Transform a node mesh by `m` and append its verts/indices/batches to (vv,ii,rr).
    auto bakeInto = [&](const ModelNodeMesh& nm, const Mat4& m, std::vector<GpuVertex>& vv,
                        std::vector<u32>& ii, std::vector<RawBatch>& rr) {
        const u32 base = static_cast<u32>(vv.size());
        for (const ModelVertex& v : nm.vertices) {
            const Vec4 r = m * Vec4{v.x, v.y, v.z, 1.0f};
            // Rotate the normal/tangent into model space (w=0 drops translation). #107.
            const Vec4 rn = m * Vec4{v.nx, v.ny, v.nz, 0.0f};
            const Vec4 rt = m * Vec4{v.tx, v.ty, v.tz, 0.0f};
            auto norm3 = [](f32 x, f32 y, f32 z, f32& ox, f32& oy, f32& oz, f32 dx, f32 dy, f32 dz) {
                const f32 l = std::sqrt(x * x + y * y + z * z);
                if (l > 1e-8f) { ox = x / l; oy = y / l; oz = z / l; }
                else { ox = dx; oy = dy; oz = dz; }
            };
            GpuVertex gv{r.x, r.y, r.z, v.u, v.v, v.color, 0, 0, 0, 0, 0, 0};
            norm3(rn.x, rn.y, rn.z, gv.nx, gv.ny, gv.nz, 0.0f, 1.0f, 0.0f);
            norm3(rt.x, rt.y, rt.z, gv.tx, gv.ty, gv.tz, 1.0f, 0.0f, 0.0f);
            vv.push_back(gv);
        }
        const u32 ibase = static_cast<u32>(ii.size());
        for (u32 idx : nm.indices) ii.push_back(base + idx);
        for (const ModelBatch& b : nm.batches) {
            std::string texName;
            if (b.textureId >= 0 && static_cast<usize>(b.textureId) < rsm.textures().size())
                texName = rsm.textures()[b.textureId];
            rr.push_back({texName, ibase + b.indexStart, b.indexCount});
        }
    };

    // A node with >=2 rotation keyframes (and the model animates) SPINS -- e.g. an airship
    // propeller. Bake it in its REST space (scale/offset/mat3, its animated rotation applied per
    // frame at draw), keeping its parent-world*T(pos) as the step before. What hangs on such a node goes with it, turning by
    // its own keys too (S. 01.01 «краны крутятся - а тросы с грузами на месте стоят»); the rest bakes statically.
    std::vector<PendingAnim>& pending = out.pending;
    const auto parentOf = [&rsm](int i) { return modelParent(rsm, static_cast<usize>(i)); };
    const bool swings = isSwingingModel(file, rsm.textures());
    f32& swingReach = out.swingReach;   // how far a swinging part goes from its rest
    bool& anySpin = out.anySpin;

    for (const ModelNodeMesh& nm : mesh.nodes) {
        const RsmNode& n = nodes[nm.nodeIndex];
        // Only a node whose rotation keyframes sweep a MEANINGFUL angle is a real spin (airship
        // propeller). A slight SWAY (rope bridges, bells, chains) plays too (S. 01.01), but not where the
        // wind has the part.
        const auto bigSpin = [&rsm](const RsmNode& k) {
            if (rsm.animLength() <= 0 || k.rotKeys.size() < 2) return false;
            const f32* q0 = k.rotKeys[0].q;
            f32 minDot = 1.0f;
            for (const auto& r : k.rotKeys) {
                const f32 dot = std::fabs(q0[0] * r.q[0] + q0[1] * r.q[1] + q0[2] * r.q[2] + q0[3] * r.q[3]);
                minDot = std::min(minDot, dot);
            }
            return minDot < 0.924f;  // 2*acos(0.924) ~= 45deg total sweep -> genuine rotation
        };
        const auto turns = [&](const RsmNode& k) {
            if (bigSpin(k)) return true;
            if (!swings || rsm.animLength() <= 0 || k.rotKeys.size() < 2) return false;
            const f32* q0 = k.rotKeys[0].q;
            return std::any_of(k.rotKeys.begin(), k.rotKeys.end(), [q0](const RsmRotKey& r) {
                return std::fabs(q0[0] * r.q[0] + q0[1] * r.q[1] + q0[2] * r.q[2] + q0[3] * r.q[3]) < 0.99998f;  // 0.7 deg
            });
        };
        const bool windCloth = std::any_of(nm.batches.begin(), nm.batches.end(), [&rsm](const ModelBatch& b) {
            return b.textureId >= 0 && static_cast<usize>(b.textureId) < rsm.textures().size() &&
                   isCanvasTexture(rsm.textures()[static_cast<usize>(b.textureId)]);
        });
        std::vector<int> line;  // from the root down to this node
        for (int i = static_cast<int>(nm.nodeIndex); i >= 0 && line.size() < nodes.size(); i = parentOf(i))
            line.insert(line.begin(), i);
        usize first = 0;  // the first of them that spins
        const bool spun = std::any_of(line.begin(), line.end(), [&](int i) { return bigSpin(nodes[static_cast<usize>(i)]); });
        while (first < line.size() && ((windCloth && !spun) || !turns(nodes[static_cast<usize>(line[first])]))) ++first;
        if (first == line.size()) {
            // Per-node vertex matrix = world * T(offset) * mat3 (roBrowser order); offset applied
            // BEFORE mat3 and only for multi-node models (#105 Amatsu guild building fix).
            Mat4 vm = worldOf(static_cast<int>(nm.nodeIndex));
            if (nodes.size() > 1)
                vm = vm * Mat4::translation({n.offset[0], n.offset[1], n.offset[2]});
            vm = vm * mat3to4(n.mat3);
            bakeInto(nm, vm, verts, indices, raw);
        } else {
            // animatedVm(t) = the locals from the root on, T(pos) * rot(t) * S each, * [T(offset)] * mat3. A step ends
            // with a turning rotation; what follows the last (baked into the node buffer) = the tail.
            PendingAnim pa;
            pa.animLen = rsm.animLength();
            Mat4 m = first > 0 ? worldOf(line[first - 1]) : Mat4::identity();
            for (usize i = first; i < line.size(); ++i) {
                const RsmNode& k = nodes[static_cast<usize>(line[i])];
                m = m * Mat4::translation({k.pos[0], k.pos[1], k.pos[2]});
                if (k.rotKeys.size() >= 2) {  // below a spinning one a slight swing counts too: a load on its rope
                    pa.steps.push_back({m, k.rotKeys});
                    m = Mat4::identity();
                } else if (k.rotAngle != 0.0f) {
                    m = m * Mat4::rotationAxis(k.rotAngle, {k.rotAxis[0], k.rotAxis[1], k.rotAxis[2]});
                }
                m = m * Mat4::scaling({k.scale[0], k.scale[1], k.scale[2]});
            }
            Mat4 own = mat3to4(n.mat3);
            if (nodes.size() > 1) own = Mat4::translation({n.offset[0], n.offset[1], n.offset[2]}) * own;
            bakeInto(nm, m * own, pa.v, pa.i, pa.r);
            anySpin = anySpin || spun;
            const Mat4 rest = worldOf(static_cast<int>(nm.nodeIndex)) * own;
            if (!spun && !nm.vertices.empty()) {
                Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
                for (const ModelVertex& v : nm.vertices)
                    lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)},
                    hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
                for (const AnimStep& s : pa.steps)
                    for (const RsmRotKey& key : s.keys) {
                        const Mat4 then = turnAt(pa.steps, pa.animLen, key.frame * 0.001) * (m * own);
                        for (int c = 0; c < 8; ++c) {
                            const Vec4 q{c & 1 ? hi.x : lo.x, c & 2 ? hi.y : lo.y, c & 4 ? hi.z : lo.z, 1.0f};
                            const Vec4 a = then * q, b = rest * q;
                            swingReach = std::max(swingReach, std::hypot(a.x - b.x, a.y - b.y, a.z - b.z));
                        }
                    }
            }
            if (!pa.v.empty() && !pa.i.empty()) pending.push_back(std::move(pa));
        }
    }
    if ((verts.empty() || indices.empty()) && pending.empty()) return out;
    out.ok = true;

    // Centre horizontally (X/Z) and sit the base (max RSM Y) at 0, by every vertex the model has (modelBox);
    // the same offset is folded into each animated node so it stays aligned to the body.
    f32 &cx = out.cx, &cz = out.cz, &by = out.by, &hx = out.hx, &hy = out.hy, &hz = out.hz;
    if (const ModelBox box = modelBox(rsm); box.valid) {
        const Vec3 mn = box.lo, mx = box.hi;
        cx = (mn.x + mx.x) * 0.5f; cz = (mn.z + mx.z) * 0.5f; by = mx.y;
        hx = (mx.x - mn.x) * 0.5f; hy = (mx.y - mn.y) * 0.5f; hz = (mx.z - mn.z) * 0.5f;
        for (auto& v : verts) { v.x -= cx; v.y -= by; v.z -= cz; }
    }
    // The flags (S. 25.12 «качание на ветру»): their cloth cut finer and marked, all the rest still.
    stillCloth(verts);
    for (PendingAnim& pa : pending) stillCloth(pa.v);
    const f32 yDown = rsm.version() >= 0x202 ? -1.0f : 1.0f;  // RSM2: y up
    const bool sails = std::any_of(raw.begin(), raw.end(), [](const RawBatch& b) { return isSailTexture(b.tex); });
    bool& sways = out.sways;  // its vertex colours are the wind's
    bool &plantWood = out.plantWood, &canvasFrame = out.canvasFrame;
    std::vector<std::pair<u32, u32>> vineRuns;
    std::vector<std::string> signTex;
    for (const RawBatch& b : raw) vineRuns.emplace_back(b.start, b.count), signTex.push_back(b.tex);
    if (swaySign(verts, indices, vineRuns, signTex, file, yDown) ||
        (isVineModel(file) && swayVines(verts, indices, vineRuns, yDown))) {
        for (usize b = 0; b < raw.size(); ++b) raw[b].start = vineRuns[b].first, raw[b].count = vineRuns[b].second;
        sways = true;
    } else if (isFlagModel(file) || sails) {
        std::vector<std::pair<u32, u32>> runs;
        std::vector<std::string> tex;
        for (const RawBatch& b : raw) runs.emplace_back(b.start, b.count), tex.push_back(b.tex);
        sways = (sails ? swaySails(verts, indices, runs, tex) : swayModel(verts, indices, runs, yDown)) != 0;
        out.flag = sways;
        for (usize b = 0; b < raw.size(); ++b) raw[b].start = runs[b].first, raw[b].count = runs[b].second;
    } else if (isPlantModel(file)) {
        std::vector<PlantRun> runs;
        std::vector<std::string> tex;
        for (const RawBatch& b : raw) runs.push_back({b.start, b.count, isRailTexture(b.tex) ? nullptr : leafMask(b.tex)}), tex.push_back(b.tex);
        splitLeaves(verts, indices, runs);
        const LeafRule own = leafRule(file);
        if (own.soft <= 0.0f) thickenCrown(verts, indices, runs);
        swayPlant(verts, indices, runs, yDown, own);
        swayLamps(verts, indices, runs, tex, yDown);
        std::vector<RawBatch> parts;
        for (const PlantRun& r : runs) parts.push_back({raw[r.from].tex, r.start, r.count, r.leaf, r.inner});
        raw = std::move(parts);
        // bark for the relief: a stem that holds leaves, or a bare tree; low grass bends whole
        plantWood = std::none_of(verts.begin(), verts.end(), [&](const GpuVertex& v) { return v.abgr != 0; }) ||
                    (std::any_of(raw.begin(), raw.end(), [](const RawBatch& b) { return !b.leaf; }) &&
                     std::any_of(raw.begin(), raw.end(), [](const RawBatch& b) { return b.leaf; }));
        sways = true;
        out.plant = true;
    } else if (std::any_of(raw.begin(), raw.end(), [](const RawBatch& b) { return isCanvasTexture(b.tex); })) {
        std::vector<PlantRun> runs;
        std::vector<std::string> tex;
        for (const RawBatch& b : raw) runs.push_back({b.start, b.count}), tex.push_back(b.tex);
        if (swayCanvas(verts, indices, runs, tex, yDown)) {
            std::vector<RawBatch> parts;
            for (const PlantRun& r : runs) parts.push_back({raw[r.from].tex, r.start, r.count, r.leaf});
            raw = std::move(parts);
            sways = canvasFrame = true;  // the frame keeps its relief
        }
    } else if (swayBalloons(verts, indices, file, yDown)) {
        sways = true;
    } else if (isSpinningModel(file)) {
        spinModel(verts);
        sways = true;
    } else if (isHangingModel(file)) {
        swayHanging(verts, yDown);
        sways = true;
    }
    return out;
}

std::vector<std::string> ModelRenderer::modelFiles(const MapData& map) {
    std::vector<std::string> files(map.rsmCache.size());
    for (const auto& [obj, mi] : map.placements)
        if (mi >= 0 && static_cast<usize>(mi) < files.size() && files[static_cast<usize>(mi)].empty())
            files[static_cast<usize>(mi)] = obj.filename;
    return files;
}

std::shared_ptr<ModelTexPrep> ModelRenderer::prepareNamed(Vfs& vfs, const std::vector<std::string>& list,
                                                          unsigned threads, bool half, const std::atomic<bool>* hurry) {
    const auto hurried = [hurry] { return hurry && hurry->load(std::memory_order_relaxed); };
    auto out = std::make_shared<ModelTexPrep>();
    out->half = half;
    auto& prepared = out->prepared;
    std::vector<std::string> names;
    std::vector<std::vector<u8>> blobs;
    for (const std::string& n : list) {
        // resident for another map already (S. 16.12): not read nor decoded, load() takes the shared one
        if (shared_tex::has(shared_tex::key('m', n)) || (half && shared_tex::has(shared_tex::key('M', n)))) {
            ++out->sharedSkipped;
            continue;
        }
        if (hurried()) {
            out->late.insert(n);
            continue;
        }
        prepared.emplace(n, PreparedTex{});
        if (auto bytes = vfs.readPreferPng("data/texture/" + n)) {  // hi-res .png first (S.)
            names.push_back(n);
            blobs.push_back(std::move(*bytes));
        }
    }
    std::vector<PreparedTex> results(names.size());
    std::vector<char> made(names.size(), 0);
    std::atomic<usize> next{0};
    auto work = [&] {
        for (usize i; !hurried() && (i = next.fetch_add(1)) < names.size();) {
            const std::string vp = "data/texture/" + names[i];
            results[i] = prepareTex(blobs[i], names[i].c_str(), true, half, &vp, &vfs);
            made[i] = 1;
        }
    };
    const unsigned nThreads = std::max(1u, threads);
    std::vector<std::thread> pool;
    prepstat::Stats* const ps = prepstat::t_cur;
    for (unsigned t = 1; t < nThreads && t < names.size(); ++t)
        pool.emplace_back([&work, ps] { prepstat::onHelper(ps, work); });
    work();
    for (auto& t : pool) t.join();
    for (usize i = 0; i < names.size(); ++i) {
        if (made[i]) {
            prepared[names[i]] = std::move(results[i]);
        } else {
            prepared.erase(names[i]);
            out->late.insert(names[i]);
        }
    }
    return out;
}

Mat4 ModelRenderer::turnAt(const std::vector<AnimStep>& steps, i32 animLength, double time) {
    Mat4 m = Mat4::identity();
    for (const AnimStep& s : steps) m = m * s.before * animRotAt(s.keys, animLength, time);
    return m;
}

bool ModelRenderer::load(Application& app, const MapData& map, std::shared_ptr<ModelTexPrep> prep) {
    program_ = acquire_program(app.assetDir(), "vs_model", "fs_model");
    if (bgfxc::hasInstancing(bgfx::getCaps())) programInst_ = acquire_program(app.assetDir(), "vs_model_inst", "fs_model");
    programSolid_ = acquire_program(app.assetDir(), "vs_model", "fs_model_solid");
    shadowProg_ = acquire_program(app.assetDir(), "vs_model", "fs_shadow_model");
    if (bgfx::isValid(programInst_)) shadowProgInst_ = acquire_program(app.assetDir(), "vs_model_inst", "fs_shadow_model");
    if (bgfx::isValid(programInst_)) programInstSolid_ = acquire_program(app.assetDir(), "vs_model_inst", "fs_model_solid");
    if (Application::kSceneLook) winProg_ = acquire_program(app.assetDir(), "vs_model", "fs_window");
    if (bgfx::isValid(winProg_) && bgfx::isValid(programInst_)) winProgInst_ = acquire_program(app.assetDir(), "vs_model_inst", "fs_window");
    winSampler_ = bgfx::createUniform("s_win", bgfx::UniformType::Sampler);
    winParams_ = bgfx::createUniform("u_window", bgfx::UniformType::Vec4);
    if (!bgfx::isValid(program_)) {
        log::warn("ModelRenderer: model shader unavailable; objects not drawn");
        return false;
    }
    sampler_ = bgfx::createUniform("s_tex", bgfx::UniformType::Sampler);
    fade_ = bgfx::createUniform("u_fade", bgfx::UniformType::Vec4);
    nrmSampler_ = bgfx::createUniform("s_nrm", bgfx::UniformType::Sampler);
    nrmParams_ = bgfx::createUniform("u_nrmParams", bgfx::UniformType::Vec4);
    lightDir_ = bgfx::createUniform("u_lightDir", bgfx::UniformType::Vec4);
    lightColor_ = bgfx::createUniform("u_lightColor", bgfx::UniformType::Vec4);
    ambient_ = bgfx::createUniform("u_ambient", bgfx::UniformType::Vec4);
    const u8 whitePx[4] = {255, 255, 255, 255};
    white_ = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_NONE,
                                   bgfx::copy(whitePx, 4));
    const u8 flatPx[4] = {128, 128, 255, 255};  // tangent-space "up" = no perturbation
    flatNrm_ = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_NONE,
                                     bgfx::copy(flatPx, 4));

    // RSW "sun": lat/long -> world direction TO the light (roBrowser convention), plus its
    // diffuse/ambient colours. Drives the normal-mapped lighting (#107).
    {
        const RswLight& L = map.rsw.light();
        const f32 lon = static_cast<f32>(L.longitude) * 3.14159265f / 180.0f;
        const f32 lat = static_cast<f32>(L.latitude) * 3.14159265f / 180.0f;
        f32 dx = std::cos(lat) * std::sin(lon);
        f32 dy = std::cos(lon);
        f32 dz = std::sin(lat) * std::sin(lon);
        const f32 dl = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (dl > 1e-6f) { dx /= dl; dy /= dl; dz /= dl; }
        lightDirV_[0] = dx; lightDirV_[1] = dy; lightDirV_[2] = dz; lightDirV_[3] = 0.0f;
        lightColorV_[0] = L.diffuse[0]; lightColorV_[1] = L.diffuse[1]; lightColorV_[2] = L.diffuse[2];
        // Clamp very high indoor ambient (prt_in 0.8) so map models don't blow out white (S.). 0.55
        // = prontera's ambient; outdoor maps (<=0.55) unchanged. Matches MapRenderer's ground clamp.
        const f32 kAmbMax = 0.55f;
        ambientV_[0] = std::min(L.ambient[0], kAmbMax);
        ambientV_[1] = std::min(L.ambient[1], kAmbMax);
        ambientV_[2] = std::min(L.ambient[2], kAmbMax);
    }

    bgfx::VertexLayout layout;
    modelLayout(layout);

    // Every texture the map's models name: read here (the VFS stays on this thread), decoded and prepared
    // on all cores, uploaded on first use below.
    using LoadClock = std::chrono::steady_clock;
    auto tLap = LoadClock::now();
    auto lapMs = [&tLap]() {
        const auto now = LoadClock::now();
        const double ms = std::chrono::duration<double, std::milli>(now - tLap).count();
        tLap = now;
        return ms;
    };
    // Prepared in the background already (seamless-warp prefetch), or here on all cores.
    if (!prep) prep = prepareTextures(app.vfs(), map, std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
    std::unordered_map<std::string, PreparedTex>& prepared = prep->prepared;
    half_ = prep->half;
    halfTex_.clear();
    const double msTex = lapMs();  // read + decode + key + mips (the uploads land in 'meshes', on first use)
    std::unordered_map<std::string, bgfx::TextureHandle> texCache;
    usize sharedHits = 0;
    const usize sharedSkipped = prep->sharedSkipped;
    auto getTexture = [&](const std::string& name) -> bgfx::TextureHandle {
        auto it = texCache.find(name);
        if (it != texCache.end()) return it->second;
        bgfx::TextureHandle h = shared_tex::acquire(shared_tex::key('m', name));  // another map's copy (S. 16.12)
        bool halfHit = false;
        if (!bgfx::isValid(h) && half_) h = shared_tex::acquire(shared_tex::key('M', name)), halfHit = bgfx::isValid(h);
        if (bgfx::isValid(h)) {
            sharedRefs_.push_back(h);
            ++sharedHits;
            texCache.emplace(name, h);
            if (halfHit) halfTex_[name] = h;
            return h;
        }
        if (auto pi = prepared.find(name); pi != prepared.end()) {
            // Deferred: a 1x1 placeholder now (the texture's average colour; a cutout one is clear), the real
            // upload from pumpUploads over the first frames.
            PreparedTex& pt = pi->second;
            if (pt.ok) {
                if (!pt.logLine.empty()) log::info("{}", pt.logLine);
                u8 px[4] = {0, 0, 0, 0};
                if (!pt.chain.empty())  // the 1x1 average (the last mip level)
                    for (int c = 0; c < 4; ++c) px[c] = pt.avg[c];
                h = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_POINT,
                                          bgfx::copy(px, 4));
                PendingTex p;
                p.name = name;
                p.w = static_cast<u16>(pt.img.width);
                p.h = static_cast<u16>(pt.img.height);
                p.mips = !pt.chain.empty();
                p.cut = pt.keyed > 8;
                p.fmt = pt.fmt;
                p.data = p.mips ? std::move(pt.chain) : std::move(pt.img.rgba);
                p.placeholder = h;
                p.translucent = pt.translucent;
                p.half = half_;
                if (half_) halfTex_[name] = h;
                pendingTex_.push_back(std::move(p));
            }
            prepared.erase(pi);
        } else if (prep->late.count(name)) {
            // clear for the plants' (or they stand as boards), else the grey of a wall
            const bool plant = leafMask(name) != nullptr;
            const u8 px[4] = {u8(plant ? 0 : 118), u8(plant ? 0 : 112), u8(plant ? 0 : 104), u8(plant ? 0 : 255)};
            h = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_POINT, bgfx::copy(px, 4));
            LateTex l;
            l.name = name;
            AsyncTex a;
            a.placeholder = h;
            a.fut = l.out.get_future();
            asyncTex_.push_back(std::move(a));
            lateTex_.push_back(std::move(l));
        } else if (auto bytes = app.vfs().readPreferPng("data/texture/" + name)) {
            // a name no model listed up front, or a shared one freed since the prepare skipped it: a worker
            // decodes + mips + compresses it (S. 17.12: that took up to 287 ms of a frame here), pumpUploads swaps it in
            const u8 clear[4] = {0, 0, 0, 0};
            h = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_POINT,
                                      bgfx::copy(clear, 4));
            AsyncTex a;
            a.placeholder = h;
            a.fut = std::async(std::launch::async, [name, vfsp = &app.vfs(), bytes = std::move(*bytes)]() {
                prof::g_background = true;  // not a frame's work
                PendingTex p;
                p.name = name;
                const std::string vp = "data/texture/" + name;
                PreparedTex pt = prepareTex(bytes, nullptr, true, false, &vp, vfsp);
                if (!pt.ok) return p;
                p.w = static_cast<u16>(pt.img.width);
                p.h = static_cast<u16>(pt.img.height);
                p.mips = !pt.chain.empty();
                p.cut = pt.keyed > 8;
                p.fmt = pt.fmt;
                p.translucent = pt.translucent;
                p.data = p.mips ? std::move(pt.chain) : std::move(pt.img.rgba);
                return p;
            });
            asyncTex_.push_back(std::move(a));
        }
        if (bgfx::isValid(h)) textures_.push_back(h);
        texCache.emplace(name, h);
        return h;
    };
    models_.resize(map.rsmCache.size());
    cuts_.resize(models_.size());
    cutVfs_ = &app.vfs();
    cutHeights_ = std::make_shared<CutHeights>();
    const std::vector<std::string> modelFile = modelFiles(map);
    const bool builtAhead = prep->built.size() == map.rsmCache.size();
    Built here;
    int fountains = 0, flags = 0, plants = 0;
    for (usize mi = 0; mi < map.rsmCache.size(); ++mi) {
        const Rsm& rsm = map.rsmCache[mi];
        if (!builtAhead) here = buildModel(rsm, modelFile[mi]);
        Built& made = builtAhead ? prep->built[mi] : here;
        if (!made.ok) continue;
        flags += made.flag, plants += made.plant;
        std::vector<PendingAnim>& pending = made.pending;
        const std::vector<RawBatch>& raw = made.raw;
        const f32 hx = made.hx, hy = made.hy, hz = made.hz;
        // One copy of the mesh for the graphics card and for the relief cut
        const auto geometry = std::make_shared<CutSource>();
        geometry->mesh.verts = std::move(made.verts);
        geometry->mesh.indices = std::move(made.indices);
        const std::vector<GpuVertex>& verts = geometry->mesh.verts;
        const std::vector<u32>& indices = geometry->mesh.indices;

        Model& M = models_[mi];
        // Horizontal bounding-circle radius about the (now centred) origin, for the camera-occlude fade.
        M.radiusXZ = std::sqrt(hx * hx + hz * hz);
        M.halfX = hx;
        M.halfZ = hz;
        // Bounding sphere of the static geometry for the frustum test, in the centred model space (Y spans
        // [-2*hy, 0] after the base was moved to 0), wider by what its parts swing. Spinning parts (propellers) reach
        // outside it, so a model that has them is never culled.
        M.boundCenter = {0.0f, -hy, 0.0f};
        M.boundRadius = std::sqrt(hx * hx + hy * hy + hz * hz) + 1.1f * made.swingReach;
        M.cullable = !made.anySpin;
        // a placeholder may be clear: only the texture itself, resident for another map, counts
        const auto residentSolid = [&](const std::string& name, bgfx::TextureHandle t) {
            return g_solid.count(name) != 0 &&
                   std::any_of(sharedRefs_.begin(), sharedRefs_.end(), [&](bgfx::TextureHandle s) { return s.idx == t.idx; });
        };
        const auto windowIndex = [&](const std::string& name) {  // the towns' windows that burn at night
            if (!bgfx::isValid(winProg_) || !nightwin::has(name)) return -1;
            const auto it = std::find(winNames_.begin(), winNames_.end(), name);
            if (it != winNames_.end()) return static_cast<int>(it - winNames_.begin());
            winNames_.push_back(name);
            winTex_.push_back(BGFX_INVALID_HANDLE);
            return static_cast<int>(winNames_.size()) - 1;
        };
        auto buildBatches = [&](const std::vector<RawBatch>& rr, std::vector<Batch>& out) {
            for (const RawBatch& rb : rr) {
                bgfx::TextureHandle t = rb.tex.empty() ? white_ : getTexture(rb.tex);
                // NB: BGFX_INVALID_HANDLE expands to a braced initializer { ... }, which can't be a
                // ternary operand (MSVC C2059), so assign it plainly then overwrite.
                bgfx::TextureHandle n = BGFX_INVALID_HANDLE;  // relief map: buildNormals() fills it in
                out.push_back({bgfx::isValid(t) ? t : white_, n, rb.start, rb.count, rb.tex,
                               g_translucent.count(rb.tex) != 0, rb.leaf, residentSolid(rb.tex, t), rb.inner, windowIndex(rb.tex)});
            }
        };
        if (!verts.empty() && !indices.empty()) {
            M.vbh = bgfx::createVertexBuffer(sharedMemory(verts, geometry), layout);
            M.ibh = bgfx::createIndexBuffer(sharedMemory(indices, geometry), BGFX_BUFFER_INDEX32);
            buildBatches(raw, M.batches);
            if (const FountainRule* fr = mi < modelFile.size() ? fountainRule(modelFile[mi]) : nullptr) {
                for (int lv = 0; lv < kFountainLevels; ++lv) {
                    Model::Water& W = M.water[lv];
                    if (lv && !M.water[lv - 1].count) break;
                    const FountainRule::Upper up = lv ? fr->up[lv - 1] : FountainRule::Upper{};
                    std::vector<u32> cand;
                    for (usize b = 0; b < raw.size(); ++b)
                        if (fountainTexture(*fr, raw[b].tex, lv)) {
                            if (cand.empty()) W.batch = b;
                            cand.insert(cand.end(), indices.begin() + raw[b].start,
                                        indices.begin() + raw[b].start + raw[b].count);
                        }
                    const std::vector<u32> wi =
                        lv ? fountainSurface(verts, cand, up.band, W.y, M.water[lv - 1].y - 1.0f)
                           : fountainSurface(verts, cand, fr->band, W.y, 1e30f, fr->up[0].tex ? 1.0f : 1e30f);
                    if (wi.empty()) continue;
                    std::vector<GpuVertex> wv;
                    f32 mx = 0.0f, mz = 0.0f;
                    for (const u32 i : wi) wv.push_back(verts[i]), mx += verts[i].x, mz += verts[i].z;
                    mx /= static_cast<f32>(wv.size());
                    mz /= static_cast<f32>(wv.size());
                    fountainRim(wv, mx, mz, fr->rim[lv]);
                    for (GpuVertex& v : wv) {
                        if (lv) v.x = mx + (v.x - mx) * up.inner, v.z = mz + (v.z - mz) * up.inner;
                        W.r = std::max(W.r, std::hypot(v.x, v.z));
                    }
                    W.vbh = bgfx::createVertexBuffer(
                        bgfx::copy(wv.data(), static_cast<u32>(wv.size() * sizeof(GpuVertex))), layout);
                    W.count = static_cast<u32>(wv.size());
                    if (!lv) ++fountains;
                }
            }
        }
        // Animated (spinning) sub-parts: own buffer + steps with the model centre folded in.
        const Mat4 unCentre = Mat4::translation({-made.cx, -made.by, -made.cz});
        for (PendingAnim& pa : pending) {
            AnimNode an;
            an.vbh = bgfx::createVertexBuffer(handedOver(std::move(pa.v)), layout);
            an.ibh = bgfx::createIndexBuffer(handedOver(std::move(pa.i)), BGFX_BUFFER_INDEX32);
            an.steps = std::move(pa.steps);
            an.steps.front().before = unCentre * an.steps.front().before;
            an.animLength = pa.animLen;
            buildBatches(pa.r, an.batches);
            M.animNodes.push_back(std::move(an));
        }
        M.leafy = std::any_of(M.batches.begin(), M.batches.end(), [](const Batch& b) { return b.leaf; });
        M.thick = std::any_of(M.batches.begin(), M.batches.end(), [](const Batch& b) { return b.inner != 0; });
        M.ok = true;
        // Kept for the relief cut near the player: nothing that sways (its colours are the wind's), not a huge one
        if (!M.batches.empty() && (!made.sways || made.plantWood || made.canvasFrame) && indices.size() <= 18000) {
            const auto& src = geometry;
            for (const Batch& b : M.batches) {
                src->mesh.runs.emplace_back(b.indexStart, b.indexCount);
                src->tex.push_back(b.blend || b.leaf ? std::string() : b.texName);
            }
            src->down = rsm.version() >= 0x202 ? -1.0f : 1.0f;
            src->plant = made.plantWood;
            cuts_[mi].source = src;
            cuts_[mi].upTo = mi < modelFile.size() && isBridgeModel(modelFile[mi]) ? kCutFarBridge : kCutFar;
        }
    }

    // Placements never move: compose each world matrix once here, plus a world-space bounding sphere for
    // the per-frame frustum test (the matrix used to be rebuilt for every placement every frame).
    placed_.clear();
    townLamps_.clear();
    placed_.reserve(map.placements.size());
    {
        const f32 hw = map.gnd.width() * 0.5f, hh = map.gnd.height() * 0.5f;
        // Mirror the X axis (x -> width - x) so models match the left<->right-flipped ground.
        const Mat4 mirror = Mat4::translation({static_cast<f32>(map.gnd.width()), 0.0f, 0.0f}) *
                            Mat4::scaling({-1.0f, 1.0f, 1.0f});
        for (usize oi = 0; oi < map.placements.size(); ++oi) {
            const auto& [obj, mi] = map.placements[oi];
            if (mi < 0 || static_cast<usize>(mi) >= models_.size() || !models_[mi].ok) continue;
            const Model& M = models_[mi];
            Placed pl;
            pl.mi = mi;
            pl.obj = oi;
            // RSW placement -> world. pos maps with the /10 + half-extent offset found empirically; the
            // model is scaled 1/10 with Y flipped (RSM Y points down).
            pl.place = mirror *
                       Mat4::translation({obj.pos[0] * 0.1f + hw, -obj.pos[1] * 0.1f, obj.pos[2] * 0.1f + hh}) *
                       Mat4::rotationZ(-radians(obj.rot[2])) * Mat4::rotationX(-radians(obj.rot[0])) *
                       Mat4::rotationY(radians(obj.rot[1])) *
                       Mat4::scaling({obj.scale[0], obj.scale[1], obj.scale[2]}) *
                       Mat4::scaling({0.1f, -0.1f, 0.1f});
            pl.sxz = std::max(std::fabs(obj.scale[0]), std::fabs(obj.scale[2]));
            const Vec4 c = pl.place * Vec4{M.boundCenter.x, M.boundCenter.y, M.boundCenter.z, 1.0f};
            pl.center = {c.x, c.y, c.z};
            auto colLen = [&pl](int col) {
                return std::sqrt(pl.place.at(col, 0) * pl.place.at(col, 0) + pl.place.at(col, 1) * pl.place.at(col, 1) +
                                 pl.place.at(col, 2) * pl.place.at(col, 2));
            };
            pl.radius = M.boundRadius * std::max({colLen(0), colLen(1), colLen(2)});
            pl.cull = M.cullable;
            placed_.push_back(pl);
            // a post's heads are one light, a house's lamps and crystals each their own
            const auto light = [&](std::span<const LampHead> heads, const Vec3& always) {
                constexpr f32 kOneLight = 3.0f;  // cells
                const usize first = townLamps_.size();
                for (const LampHead& h : heads) {
                    const Vec4 g = pl.place * Vec4{h.x, h.y, h.z, 1.0f};
                    const Vec3 at{g.x, g.y, g.z};
                    // a heap of small crystals (Thanatos, Lutie) shines as one, not as their sum
                    const auto heaped = [&](const TownLamp& l) {
                        const Vec3 d = l.glass.front().first - at;
                        return l.always.z > 0.0f && d.x * d.x + d.y * d.y + d.z * d.z < 2.0f * 2.0f;
                    };
                    if (always.z > 0.0f && std::any_of(townLamps_.begin(), townLamps_.begin() + static_cast<std::ptrdiff_t>(first), heaped))
                        continue;
                    TownLamp* lamp = nullptr;
                    for (usize k = first; k < townLamps_.size() && !lamp; ++k) {
                        const Vec3 d = townLamps_[k].glass.front().first - at;
                        if (d.x * d.x + d.y * d.y + d.z * d.z < kOneLight * kOneLight) lamp = &townLamps_[k];
                    }
                    if (!lamp) lamp = &townLamps_.emplace_back();
                    lamp->always = always;
                    lamp->glass.push_back({at, h.r * std::max({colLen(0), colLen(1), colLen(2)})});
                }
                for (usize k = first; k < townLamps_.size(); ++k)
                    for (const auto& gl : townLamps_[k].glass)
                        townLamps_[k].pos = townLamps_[k].pos + gl.first * (1.0f / static_cast<f32>(townLamps_[k].glass.size()));
            };
            if (static_cast<usize>(mi) < modelFile.size()) {
                light(lampHeads(modelFile[static_cast<usize>(mi)]), {});
                const CrystalHeads cr = crystalHeads(modelFile[static_cast<usize>(mi)]);
                light(cr.heads, cr.colour);
            }
        }
    }

    const double msMeshes = lapMs();
    normalsBuilt_ = false;
    if (g_normalsFactor > 0.001f) buildNormals(app);  // relief maps only while Normals is on
    const double msNormals = lapMs();

    texByName_ = std::move(texCache);
    texUp_.clear();
    upWaiting_.clear();
    if (flags || plants) log::info("ModelRenderer: {} flag or sail and {} plant model(s) in the wind", flags, plants);
    if (fountains) {
        pondProgram_ = acquire_program(app.assetDir(), "vs_water", "fs_water");
        pondRefl_ = bgfx::createUniform("s_refl", bgfx::UniformType::Sampler);
        pondFade_ = bgfx::createUniform("u_spriteFade", bgfx::UniformType::Vec4);
        pondParams_ = bgfx::createUniform("u_waterRefl", bgfx::UniformType::Vec4);
        pondSky_ = bgfx::createUniform("u_waterSky", bgfx::UniformType::Vec4);
        pondRipple_ = bgfx::createUniform("u_waterRipple", bgfx::UniformType::Vec4);
        pondFoam_ = bgfx::createUniform("u_waterFoam", bgfx::UniformType::Vec4);
        log::info("ModelRenderer: {} fountain model(s) with water to mirror in", fountains);
    }
    ready_ = true;
    startLateTextures(app.vfs());
    log::info("ModelRenderer: {} model(s), {} placement(s), {} texture(s) ready, {} of them shared with the maps loaded "
              "({} not decoded) ({:.0f} ms: textures {:.0f}, meshes {:.0f}, relief maps {:.0f})",
              models_.size(), placed_.size(), textures_.size() + sharedRefs_.size(), sharedHits, sharedSkipped,
              msTex + msMeshes + msNormals, msTex, msMeshes, msNormals);
    return true;
}

// The textures a hurried prepare left out (S. 26.12 log: 7.5 s frozen on Payon's portal, waiting for them): made on
// workers, uploaded by pumpUploads one after another.
void ModelRenderer::startLateTextures(const Vfs& vfs) {
    if (lateTex_.empty()) return;
    log::info("ModelRenderer: {} texture(s) come in after the map (the prepare was cut short)", lateTex_.size());
    lateStop_ = std::make_shared<std::atomic<bool>>(false);
    auto todo = std::make_shared<std::vector<LateTex>>(std::move(lateTex_));
    lateTex_.clear();
    auto next = std::make_shared<std::atomic<usize>>(0);
    const usize workers = std::min<usize>(todo->size(), std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u));
    for (usize w = 0; w < workers; ++w)
        std::thread([feed = upscale::Feed(), vfsp = &vfs, stop = lateStop_, todo, next]() {
            configureCurrentThread(ThreadRole::NetSend, "late textures");  // below normal: he is looking at them
            prof::g_background = true;                                     // not a frame's work
            for (usize i; (i = next->fetch_add(1)) < todo->size();) {
                LateTex& t = (*todo)[i];
                PendingTex p;
                p.name = t.name;
                const std::string vp = "data/texture/" + t.name;
                if (const auto bytes = stop->load() ? std::nullopt : vfsp->readPreferPng(vp)) {
                    PreparedTex pt = prepareTex(*bytes, nullptr, true, false, &vp, vfsp);
                    if (pt.ok) {
                        p.w = static_cast<u16>(pt.img.width);
                        p.h = static_cast<u16>(pt.img.height);
                        p.mips = !pt.chain.empty();
                        p.cut = pt.keyed > 8;
                        p.fmt = pt.fmt;
                        p.translucent = pt.translucent;
                        p.data = p.mips ? std::move(pt.chain) : std::move(pt.img.rgba);
                    }
                }
                t.out.set_value(std::move(p));  // every promise is kept, or its future would throw
            }
        }).detach();
}

void ModelRenderer::buildNormals(Application& app) {
    freeNormals();
    // Optional companion normal map ("<name>_n.png"), one per texture name; invalid = none. With no
    // hand-authored map, derive the relief from the diffuse's own luminance (S.: "bump из яркости") --
    // dark seams become grooves; a real _n.png always wins.
    // The files are read, decoded, reliefed and mipped in the background (the Vfs is thread-safe: the map prefetch
    // reads on a worker too), and pumpUploads uploads the result over the next frames (S. 2026-11-30: 1.2 s of the
    // load; S. 16.12 log: izlude's 214 textures read HERE on the game thread -- 4.2 s frozen while the disk was busy).
    std::vector<std::string> names;
    {
        std::unordered_map<std::string, bool> seen;
        auto collect = [&](const std::vector<Batch>& batches) {
            for (const Batch& b : batches)
                if (!b.texName.empty() && seen.emplace(b.texName, true).second) names.push_back(b.texName);
        };
        for (const Model& m : models_) {
            collect(m.batches);
            for (const AnimNode& an : m.animNodes) collect(an.batches);
        }
    }
    // Resident already, held by another map or left by one: taken as it is (S. 26.12 «перезахожу на карту и у меня
    // постоянно waiting for the originals»). Each map used to read, upload and keep its own copy of every one: 5486
    // uploads in his log for 2110 textures, a texture every second frame.
    std::erase_if(names, [&](const std::string& n) {
        bgfx::TextureHandle h = shared_tex::acquire(shared_tex::key('B', n));
        const bool up = bgfx::isValid(h);
        if (!up) h = shared_tex::acquire(shared_tex::key('b', n));
        if (!bgfx::isValid(h)) return false;
        setNormal(n, h, up);
        return true;
    });
    normalsBuilt_ = true;  // built or being built (freeNormals stops it)
    if (names.empty()) return;
    struct In {
        std::string name;
        std::vector<u8> bytes;
        bool authored = false;
    };
    const Vfs* vfs = &app.vfs();
    const int texMax = std::max(0, g_texMaxDim);
    nrmStop_ = std::make_shared<std::atomic<bool>>(false);
    nrmFuture_ = std::async(std::launch::async, [names = std::move(names), vfs, texMax, stop = nrmStop_]() mutable {
    prof::g_background = true;  // not a frame's work: out of the hitch log
    std::vector<In> in(names.size());
    for (usize i = 0; i < names.size() && !stop->load(); ++i) {
        in[i].name = names[i];
        // Optional companion normal map: try _n.webp then _n.png, QUIETLY. Its absence is normal (most
        // tiles ship none, and all content is .webp), so it must NOT spam the missing-resource log for a
        // _n.png that only exists as .webp -- or not at all (S.: "в лог не должно писаться, если webp").
        const std::string np = normalMapPath("data/texture/" + names[i]);  // ..._n.png
        std::optional<std::vector<u8>> nb;
        if (np.size() > 4) nb = vfs->readQuiet(np.substr(0, np.size() - 4) + ".webp");
        if (!nb) nb = vfs->readQuiet(np);
        if (nb) {
            in[i].bytes = std::move(*nb);
            in[i].authored = true;
        } else if (auto bytes = vfs->readPreferPng("data/texture/" + names[i])) {  // hi-res diffuse -> bump
            in[i].bytes = std::move(*bytes);
        }
    }
        std::vector<NrmReady> out(in.size());
        std::atomic<usize> next{0};
        auto work = [&] {
            for (usize i; (i = next.fetch_add(1)) < in.size() && !stop->load();) {
                NrmReady& r = out[i];
                r.name = in[i].name;
                if (in[i].bytes.empty()) continue;
                if (in[i].authored) {  // a hand-made map: like a diffuse (key, size cap, mips)
                    PreparedTex t = prepareTex(in[i].bytes, nullptr, /*compress=*/false);
                    if (t.ok) {
                        r.w = static_cast<u16>(t.img.width);
                        r.h = static_cast<u16>(t.img.height);
                        r.mips = !t.chain.empty();
                        r.data = r.mips ? std::move(t.chain) : std::move(t.img.rgba);
                    }
                } else {
                    // derived from the diffuse's luminance: read back from the disk cache when made before, else made
                    // and compressed like the ground's (S. 17.12: these uploaded RGBA8, up to 89 MB a texture)
                    const bool cache = texcache::global().isOpen() && in[i].bytes.size() >= 4096;
                    const u64 ckey = cache ? texcache::keyOf('M', in[i].bytes.data(), in[i].bytes.size(),
                                                             static_cast<u64>(texMax) | (u64(g_texCompress.load()) << 33) |
                                                                 (u64(1) << 40))  // 40: the key colour left out
                                           : 0;
                    if (auto e = cache ? texcache::global().get(ckey) : std::nullopt; e && !e->chain.empty()) {
                        r.w = e->w, r.h = e->h, r.mips = true, r.fmt = e->fmt;
                        r.data = std::move(e->chain);
                    } else if (auto img = decodeImage(in[i].bytes); img && img->valid()) {
                        keyAndDespillMagenta(*img);  // or the pink round the leaves is the deepest relief of all
                        downscaleToMaxDim(*img, static_cast<u32>(texMax));  // same cap as the diffuse
                        const Image gen = reliefMap(*img, kReliefDim, true);  // scaled live by g_normalsFactor
                        if (gen.valid() && gen.width <= 0xffff && gen.height <= 0xffff) {
                            r.w = static_cast<u16>(gen.width);
                            r.h = static_cast<u16>(gen.height);
                            r.mips = true;
                            r.data = mipChain(gen.rgba, gen.width, gen.height);
                            compressMipChain(r.data, r.w, r.h, r.fmt);
                            if (cache) {
                                texcache::Entry ce;
                                ce.w = r.w, ce.h = r.h, ce.fmt = r.fmt;
                                ce.chain = r.data;
                                texcache::global().put(ckey, ce);
                            }
                        }
                    }
                }
                in[i].bytes.clear();
                in[i].bytes.shrink_to_fit();
            }
        };
        const unsigned nThreads = std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
        std::vector<std::thread> pool;
        for (unsigned t = 1; t < nThreads && t < in.size(); ++t) pool.emplace_back(work);
        work();
        for (auto& t : pool) t.join();
        return out;
    });
}

// The relief of texture `name` for all its batches; the one it had (the plain one, when the x2's comes) is let go.
void ModelRenderer::setNormal(const std::string& name, bgfx::TextureHandle h, bool up) {
    if (up) nrmUp_.insert(name);
    bgfx::TextureHandle old = BGFX_INVALID_HANDLE;
    auto fill = [&](std::vector<Batch>& batches) {
        for (Batch& b : batches)
            if (b.texName == name) {
                if (bgfx::isValid(b.nrm)) old = b.nrm;
                b.nrm = h;
            }
    };
    for (Model& m : models_) {
        fill(m.batches);
        for (AnimNode& an : m.animNodes) fill(an.batches);
    }
    normals_.push_back(h);
    if (!bgfx::isValid(old)) return;
    // one hold only: two spellings of a name share a texture
    const auto it = std::find_if(normals_.begin(), normals_.end(), [&](bgfx::TextureHandle t) { return t.idx == old.idx; });
    if (it == normals_.end()) return;
    normals_.erase(it);
    shared_tex::release(old);
}

void ModelRenderer::pumpNormals(u64& budgetBytes) {
    if (nrmFuture_.valid() && nrmFuture_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        std::vector<NrmReady> plain = nrmFuture_.get();
        log::info("ModelRenderer: relief maps ready ({} textures), uploading", plain.size());
        pendingNrm_.insert(pendingNrm_.end(), std::make_move_iterator(plain.begin()), std::make_move_iterator(plain.end()));
    }
    while ((nrmNowUp_.active() || !pendingNrm_.empty()) && budgetBytes > 0) {
        NrmReady& r = nrmNow_;
        if (!nrmNowUp_.active()) {
            r = std::move(pendingNrm_.back());
            pendingNrm_.pop_back();
            if (r.data.empty() || nrmUp_.count(r.name)) continue;
            // another map's came in meanwhile
            if (const bgfx::TextureHandle there = shared_tex::acquire(shared_tex::key(r.up ? 'B' : 'b', r.name));
                bgfx::isValid(there)) {
                setNormal(r.name, there, r.up);
                upscale::freeLater(std::exchange(r.data, {}));
                continue;
            }
            const u64 flags = r.mips ? (BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_MIN_ANISOTROPIC |
                                        BGFX_SAMPLER_MAG_ANISOTROPIC)
                                     : (BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_POINT);
            nrmNowUp_.begin(r.w, r.h, r.mips, r.fmt, flags, std::move(r.data));
        }
        const usize nBytes = nrmNowUp_.bytes();
        if (!nrmNowUp_.step(budgetBytes)) break;
        const bgfx::TextureHandle h = nrmNowUp_.take();
        if (!bgfx::isValid(h)) continue;
        setNormal(r.name, shared_tex::publish(shared_tex::key(r.up ? 'B' : 'b', r.name), h, nBytes), r.up);
    }
}

void ModelRenderer::freeNormals() {
    if (nrmStop_) nrmStop_->store(true);
    nrmStop_.reset();
    if (nrmFuture_.valid()) nrmFuture_.get();  // a running build stops at the texture it is at; its result dropped
    upscale::freeLater(std::exchange(pendingNrm_, {}));
    nrmNowUp_.reset();
    for (auto t : normals_) shared_tex::release(t);
    normals_.clear();
    nrmUp_.clear();
    auto clear = [](std::vector<Batch>& batches) {
        for (Batch& b : batches) b.nrm = BGFX_INVALID_HANDLE;
    };
    for (Model& m : models_) {
        clear(m.batches);
        for (AnimNode& an : m.animNodes) clear(an.batches);
    }
    normalsBuilt_ = false;
}

void ModelRenderer::pumpUploads(u64& budgetBytes) {
    using PClk = std::chrono::steady_clock;
    const auto tp0 = PClk::now();
    // the full-size textures of a map made current (startUpgrade): each half one replaced as the placeholders are
    if (upgradeFut_.valid() && upgradeFut_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        std::shared_ptr<ModelTexPrep> up = upgradeFut_.get();
        if (!up) up = std::make_shared<ModelTexPrep>();
        for (auto& [name, old] : halfTex_) {
            auto pi = up->prepared.find(name);
            if (pi != up->prepared.end() && pi->second.ok) {
                PreparedTex& pt = pi->second;
                PendingTex p;
                p.name = name;
                p.w = static_cast<u16>(pt.img.width);
                p.h = static_cast<u16>(pt.img.height);
                p.mips = !pt.chain.empty();
                p.cut = pt.keyed > 8;
                p.fmt = pt.fmt;
                p.data = p.mips ? std::move(pt.chain) : std::move(pt.img.rgba);
                p.placeholder = old;  // swapped and let go when it is uploaded
                p.translucent = pt.translucent;
                pendingTex_.push_back(std::move(p));
                continue;
            }
            // the full one resident for another map
            const bgfx::TextureHandle h = shared_tex::acquire(shared_tex::key('m', name));
            if (!bgfx::isValid(h)) continue;  // neither: the half one stays
            if (auto t = texByName_.find(name); t != texByName_.end() && t->second.idx == old.idx) t->second = h;
            auto swap = [&](std::vector<Batch>& batches) {
                for (Batch& b : batches)
                    if (b.tex.idx == old.idx) b.tex = h, b.solid = g_solid.count(name) != 0;
            };
            for (Model& m : models_) {
                swap(m.batches);
                for (AnimNode& an : m.animNodes) swap(an.batches);
            }
            sharedRefs_.push_back(h);
            dropTexture(old);
        }
        halfTex_.clear();  // the pending ones above are full-size (half = false)
    }
    for (auto it = asyncTex_.begin(); it != asyncTex_.end();) {  // the worker's textures, as they are done
        if (it->fut.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            ++it;
            continue;
        }
        PendingTex p = it->fut.get();
        p.placeholder = it->placeholder;
        if (!p.data.empty()) pendingTex_.push_back(std::move(p));  // else the clear placeholder stays
        it = asyncTex_.erase(it);
    }
    // the lazy x2 results (S. 20.12), once the texture's own upload (placeholder, half copy, upgrade) is through:
    // swapping a handle another pending upload still names would let that one drop a handle reused meanwhile
    if (!upWaiting_.empty()) {
        std::vector<UpTex> keep;
        for (UpTex& u : upWaiting_) {
            const auto t = texByName_.find(u.name);
            if (t == texByName_.end() || !bgfx::isValid(t->second) || texUp_.count(u.name)) continue;
            const bgfx::TextureHandle cur = t->second;
            const bool busy = upgradeFut_.valid() || halfTex_.count(u.name) != 0 ||
                              std::any_of(pendingTex_.begin(), pendingTex_.end(), [&](const PendingTex& p) {
                                  return p.name == u.name || p.placeholder.idx == cur.idx;
                              }) ||
                              (texNowUp_.active() && (texNow_.name == u.name || texNow_.placeholder.idx == cur.idx)) ||
                              std::any_of(asyncTex_.begin(), asyncTex_.end(),
                                          [&](const AsyncTex& a) { return a.placeholder.idx == cur.idx; });
            if (busy) {
                keep.push_back(std::move(u));
                continue;
            }
            PendingTex p;
            p.name = u.name;
            p.w = u.e.w;
            p.h = u.e.h;
            p.mips = !u.e.chain.empty();
            p.cut = (u.e.keyed & ~kTranslucentBit) > 8;
            p.fmt = u.e.fmt;
            p.data = p.mips ? std::move(u.e.chain) : std::move(u.e.rgba);
            p.placeholder = cur;
            p.up = true;
            const usize need = static_cast<usize>(p.w) * p.h * 4;
            if (!p.mips && (p.fmt != 0 || p.data.size() != need)) continue;  // not what a cut-out upload takes
            pendingTex_.push_back(std::move(p));
        }
        upWaiting_ = std::move(keep);
    }
    const auto tp1 = PClk::now();
    while ((texNowUp_.active() || !pendingTex_.empty()) && budgetBytes > 0) {
        // where one upload's time goes (S. 17.12 log, 0.0.619: one Prontera model texture a frame, 30-140 ms each)
        using Clk = std::chrono::steady_clock;
        const auto t0 = Clk::now();
        bgfx::TextureHandle real = BGFX_INVALID_HANDLE;
        PendingTex& p = texNow_;
        usize pBytes = 0;
        if (!texNowUp_.active()) {
            p = std::move(pendingTex_.back());
            pendingTex_.pop_back();
            if (!p.up) {  // the x2 of a solid one is solid
                if (!p.cut && !p.translucent && p.mips && bc::solid(p.data, p.w, p.h, static_cast<bc::Format>(p.fmt))) g_solid.insert(p.name);
                else g_solid.erase(p.name);
            }
            const u64 flags = p.mips && !p.cut ? (BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP |
                                                  BGFX_SAMPLER_MIN_ANISOTROPIC | BGFX_SAMPLER_MAG_ANISOTROPIC)
                                               : (BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_POINT);
            if (!p.mips && p.fmt == 0 && p.data.size() == static_cast<usize>(p.w) * p.h * 4) {
                pBytes = p.data.size();
                real = createCutout(p.w, p.h, p.data.data());
                budgetBytes = budgetBytes > pBytes ? budgetBytes - pBytes : 0;
            } else {
                texNowUp_.begin(p.w, p.h, p.mips, p.fmt, flags, std::move(p.data));
            }
        }
        const auto t1 = Clk::now();
        if (texNowUp_.active()) {
            pBytes = texNowUp_.bytes();
            if (!texNowUp_.step(budgetBytes)) break;
            real = texNowUp_.take();
        }
        const auto t2 = Clk::now();
        if (!bgfx::isValid(real)) continue;  // refused: the placeholder stays
        // shared with the other maps from now on (another map may have uploaded it meanwhile: that one is used)
        const bgfx::TextureHandle shared =
            shared_tex::publish(shared_tex::key(p.up ? 'V' : p.half ? 'M' : 'm', p.name), real, pBytes);
        if (auto t = texByName_.find(p.name); t != texByName_.end() && t->second.idx == p.placeholder.idx)
            t->second = shared;
        if (p.up) texUp_.insert(p.name);
        if (p.translucent) markTranslucent(p.name);
        const auto t3 = Clk::now();
        const bool solid = g_solid.count(p.name) != 0;
        auto swap = [&](std::vector<Batch>& batches) {
            for (Batch& b : batches)
                if (b.tex.idx == p.placeholder.idx) b.tex = shared, b.solid = solid;
        };
        for (Model& m : models_) {
            swap(m.batches);
            for (AnimNode& an : m.animNodes) swap(an.batches);
        }
        const auto t4 = Clk::now();
        dropTexture(p.placeholder);  // the 1x1 placeholder, or the half-size copy it replaces
        sharedRefs_.push_back(shared);
        if (p.half) halfTex_[p.name] = shared;
        else if (auto hi = halfTex_.find(p.name); hi != halfTex_.end() && hi->second.idx == p.placeholder.idx)
            halfTex_.erase(hi);
        const auto t5 = Clk::now();
        auto ms = [](Clk::time_point a, Clk::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
        if (ms(t0, t5) >= 20.0)
            log::info("ModelRenderer: upload of '{}' {}x{} ({} KB, fmt {}, mips {}) took {} ms: copy {}, create {}, "
                      "share {}, swap {}, drop {} ({} models, {} shared refs, {} own textures)",
                      p.name, p.w, p.h, pBytes / 1024, static_cast<int>(p.fmt), p.mips ? 1 : 0,
                      static_cast<int>(ms(t0, t5)), static_cast<int>(ms(t0, t1)), static_cast<int>(ms(t1, t2)),
                      static_cast<int>(ms(t2, t3)), static_cast<int>(ms(t3, t4)), static_cast<int>(ms(t4, t5)),
                      models_.size(), sharedRefs_.size(), textures_.size());
    }
    const auto tp2 = PClk::now();
    pumpNormals(budgetBytes);  // the relief maps once the diffuse textures are in
    const auto tp3 = PClk::now();
    auto pms = [](PClk::time_point a, PClk::time_point c) { return std::chrono::duration<double, std::milli>(c - a).count(); };
    if (pms(tp0, tp1) >= 20.0 || pms(tp2, tp3) >= 20.0)
        log::info("ModelRenderer: uploads step: collect {} ms, uploads {} ms, relief {} ms", static_cast<int>(pms(tp0, tp1)),
                  static_cast<int>(pms(tp1, tp2)), static_cast<int>(pms(tp2, tp3)));
}

bool ModelRenderer::busy() const {
    auto running = [](const auto& f) { return f.valid() && f.wait_for(std::chrono::seconds(0)) != std::future_status::ready; };
    if (running(upgradeFut_) || running(nrmFuture_)) return true;
    for (const auto& a : asyncTex_)
        if (running(a.fut)) return true;
    return false;
}

void ModelRenderer::dropTexture(bgfx::TextureHandle h) {
    if (!bgfx::isValid(h)) return;
    if (auto it = std::find_if(sharedRefs_.begin(), sharedRefs_.end(), [&](bgfx::TextureHandle t) { return t.idx == h.idx; });
        it != sharedRefs_.end()) {
        sharedRefs_.erase(it);
        shared_tex::release(h);
        return;
    }
    std::erase_if(textures_, [&](bgfx::TextureHandle t) { return t.idx == h.idx; });
    bgfx::destroy(h);
}

void ModelRenderer::markTranslucent(const std::string& name) {
    if (g_translucent.insert(name).second) log::info("models: see-through texture '{}' (blended)", name);
    auto mark = [&](std::vector<Batch>& batches) {
        for (Batch& b : batches)
            if (b.texName == name) b.blend = true;
    };
    for (Model& m : models_) {
        mark(m.batches);
        for (AnimNode& an : m.animNodes) mark(an.batches);
    }
}

void ModelRenderer::upscaled(const std::string& name, texcache::Entry&& e) {
    if (!ready_ || e.w == 0 || e.h == 0 || (e.chain.empty() && e.rgba.empty())) return;
    upWaiting_.push_back({name, std::move(e)});
}

void ModelRenderer::upscaledRelief(const std::string& name, texcache::Entry&& e) {
    if (!ready_ || !normalsBuilt_ || e.chain.empty() || !texByName_.count(name)) return;
    NrmReady r;
    r.name = name;
    r.w = e.w, r.h = e.h, r.mips = true, r.fmt = e.fmt;
    r.data = std::move(e.chain);
    r.up = true;
    pendingNrm_.push_back(std::move(r));
}

bool ModelRenderer::originalsWaiting() const {
    return busy() || (texNowUp_.active() && !texNow_.up) || (nrmNowUp_.active() && !nrmNow_.up) ||
           std::any_of(pendingTex_.begin(), pendingTex_.end(), [](const PendingTex& p) { return !p.up; }) ||
           std::any_of(pendingNrm_.begin(), pendingNrm_.end(), [](const NrmReady& r) { return !r.up; });
}

void ModelRenderer::startUpscale(Vfs& vfs, const std::string& mapName, u32 maxDim,
                                 std::shared_ptr<std::atomic<bool>> stop, int prio) {
    if (!ready_ || !stop) return;
    upscale::freeLater(std::exchange(upWaiting_, {}));  // re-queued: what was waiting comes again
    prof::done("x2 queue: waiting ones let go");
    // its x2 not in yet, or in without its relief (as MapRenderer's)
    const bool relief = normalsBuilt_;
    std::vector<std::pair<std::string, bool>> names;  // name, only the relief
    for (const auto& [n, h] : texByName_)
        if (bgfx::isValid(h) && (!texUp_.count(n) || (relief && !nrmUp_.count(n)))) names.push_back({n, texUp_.count(n) != 0});
    log::info("ModelRenderer: '{}': {} model textures queued for the lazy x2", mapName, names.size());
    std::thread([feed = upscale::Feed(), vfsp = &vfs, stop = std::move(stop), mapName, names = std::move(names), maxDim, prio, relief,
                 bc = g_texCompress.load(), bc7 = g_texBc7.load()]() {
        configureCurrentThread(ThreadRole::Background, "upscale feed");
        for (const auto& [name, reliefOnly] : names) {
            while (!stop->load() && !upscale::Service::get().feedOn(mapName + "#"))  // its earlier ones first
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            if (stop->load()) return;
            auto bytes = vfsp->readPreferPng("data/texture/" + name);
            if (!bytes) continue;
            auto img = decodeImage(*bytes);
            if (!img || !img->valid()) continue;
            glassAlphaFromOriginal(*img, "data/texture/" + name, *vfsp);  // as prepareTex
            // as prepareTex (full size, compressed): colour key, the Texture Size cap
            const usize keyed = keyAndDespillMagenta(*img);
            downscaleToMaxDim(*img, static_cast<u32>(std::max(0, g_texMaxDim)));
            if (std::max(img->width, img->height) * upscale::scale() > maxDim) continue;
            const bool cutout = keyed > 8;  // foliage / flags: point sampled, coverage-keeping mips, BC7 (prepareTex)
            const u64 plainKey =
                bytes->size() >= 4096
                    ? texcache::keyOf('m', bytes->data(), bytes->size(),
                                      static_cast<u64>(std::max(0, g_texMaxDim)) | (u64(1) << 33) | (u64(bc) << 34) |
                                          (u64(1) << 36) | (u64(1) << 37))
                    : 0;
            upscale::Job j;
            j.group = upscale::kMap;
            j.tag = mapName + "#m:" + name;
            j.src = upscale::sourceId("rsm:" + name);  // the texture file: new pixels / factor expire its old x2
            const u64 keyBits = img->width | (u64(img->height) << 16) | (u64(bc) << 33) |
                                (u64(upscale::modelKey()) << 40) | (u64(cutout) << 48);
            // a cut-out's x2 kept with its mips (BC7) since 0.0.820 (S. 21.12): its own key; one kept before as plain
            // RGBA is converted here, on this thread, rather than upscaled again
            j.key = texcache::keyOf('V', img->rgba.data(), img->rgba.size(), keyBits | (u64(cutout) << 49));
            if (cutout) {
                texcache::Store& st = upscale::Service::get().store();
                if (!st.get(j.key)) {
                    const u64 oldKey = texcache::keyOf('V', img->rgba.data(), img->rgba.size(), keyBits);
                    if (auto old = st.get(oldKey); old && old->chain.empty() &&
                                                   old->rgba.size() == static_cast<usize>(old->w) * old->h * 4) {
                        texcache::Entry e = std::move(*old);
                        cutoutChain(e.rgba.data(), e.w, e.h, bc7, e.chain, e.fmt);
                        e.rgba.clear();
                        if (st.put(j.key, e)) {
                            st.remove(oldKey);
                            if (plainKey) texcache::global().linkUp(plainKey, j.key);
                        }
                    }
                }
            }
            j.w = static_cast<int>(img->width);
            j.h = static_cast<int>(img->height);
            j.rgba = std::move(img->rgba);
            j.prio = prio;  // the location's textures: with its ground
            if (relief && !hasAuthoredNormal(*vfsp, name)) j.relief = modelReliefOf;
            j.reliefOnly = reliefOnly;
            if (reliefOnly && !j.relief) continue;
            j.finish = [cutout, keyed, plainKey, bc7, upKey = j.key](texcache::Entry& e) {
                e.keyed = static_cast<u32>(keyed);
                if (!cutout) {
                    e.chain = mipChain(e.rgba, e.w, e.h);
                    if (e.chain.size() >= 4) std::copy_n(e.chain.end() - 4, 4, e.avg);
                    compressMipChain(e.chain, e.w, e.h, e.fmt);
                    e.rgba.clear();
                } else {  // coverage-keeping mips, BC7 (S. 21.12)
                    cutoutChain(e.rgba.data(), e.w, e.h, bc7, e.chain, e.fmt);
                    e.rgba.clear();
                }
                if (plainKey) texcache::global().linkUp(plainKey, upKey);
            };
            upscale::Service::get().push(std::move(j));
        }
    }).detach();
}

void ModelRenderer::startUpgrade(Vfs& vfs, const MapData& map) {
    if (!half_ || upgradeFut_.valid()) return;
    half_ = false;
    (void)map;  // the names are copied: a seamless swap moves the map while the worker runs
    std::vector<std::string> names;
    for (const auto& [n, h] : halfTex_) names.push_back(n);
    // the half-size uploads still waiting: dropped, their placeholders stay until the full ones come
    std::erase_if(pendingTex_, [](const PendingTex& p) { return p.half; });
    if (texNowUp_.active() && texNow_.half) texNowUp_.reset();
    upgradeFut_ = std::async(std::launch::async, [vfsp = &vfs, names = std::move(names)]() {
        prof::g_background = true;
        return prepareNamed(*vfsp, names, 2, false);
    });
}

void ModelRenderer::freeWindows() {
    for (bgfx::TextureHandle& t : winTex_) {
        if (bgfx::isValid(t)) bgfx::destroy(t);
        t = BGFX_INVALID_HANDLE;
    }
    windows_.clear();
    windowMats_.clear();
    winNight_ = false;
}

void ModelRenderer::pumpWindows(bool night) {
    if (!night || winNames_.empty()) {
        if (winNight_) freeWindows();
        return;
    }
    if (!winNight_) log::info("night windows: {} texture(s) of this map have some", winNames_.size());
    winNight_ = true;
    int left = 2;  // a frame: each is 1-2 ms of work
    for (usize i = 0; i < winTex_.size() && left > 0; ++i) {
        if (bgfx::isValid(winTex_[i])) continue;
        nightwin::Picture p;
        if (!nightwin::picture(winNames_[i], p)) continue;
        winTex_[i] = bgfx::createTexture2D(static_cast<u16>(p.width), static_cast<u16>(p.height), p.levels > 1, 1,
                                           bgfx::TextureFormat::RGBA8, 0, bgfx::copy(p.rgba.data(), static_cast<u32>(p.rgba.size())));
        --left;
    }
}

void ModelRenderer::windowDraw(const Batch& b, bgfx::VertexBufferHandle vbh, bgfx::IndexBufferHandle ibh,
                               std::pair<u32, u32> run, const Mat4* places, usize count, f32 fade, f32 sway, bool relief) const {
    if (!winNight_ || b.win < 0 || b.blend || !bgfx::isValid(winTex_[static_cast<usize>(b.win)]) || !bgfx::isValid(b.tex)) return;
    windows_.push_back({&b, vbh, ibh, run.first, run.second, windowMats_.size(), count, fade, sway, relief});
    windowMats_.insert(windowMats_.end(), places, places + count);
}

void ModelRenderer::renderWindows(f32 lit) const {
    const f32 params[4] = {lit, 0.0f, 0.0f, 0.0f};
    if (ready_ && lit > 0.0f && bgfx::isValid(winProg_)) {
        for (const WindowDraw& w : windows_) {
            const Batch& b = *w.b;
            const Mat4* const mats = &windowMats_[w.place];
            const u32 n = static_cast<u32>(w.places);
            if (n > 1) {  // instanced like the house itself: the other shader's depth is not the same to the bit
                if (!bgfx::isValid(winProgInst_) || bgfx::getAvailInstanceDataBuffer(n, sizeof(Mat4)) != n) continue;
                bgfx::InstanceDataBuffer idb{};
                bgfx::allocInstanceDataBuffer(&idb, n, sizeof(Mat4));
                std::memcpy(idb.data, mats, static_cast<usize>(n) * sizeof(Mat4));
                bgfx::setInstanceDataBuffer(&idb);
            } else {
                bgfx::setTransform(mats->m);
            }
            const bool hasNrm = w.relief && bgfx::isValid(b.nrm) && g_normalsFactor > 0.001f;
            const f32 np[4] = {hasNrm ? reliefReach() : 0.0f, g_normalsFactor, surfaceDepth(true), surfaceGloss(true)};
            const f32 fade[4] = {w.fade, 0.0f, reliefX_, reliefZ_};
            const f32 light[4] = {lightDirV_[0], lightDirV_[1], lightDirV_[2], w.sway};
            bgfx::setVertexBuffer(0, w.vbh);
            bgfx::setIndexBuffer(w.ibh, w.first, w.count);
            bgfx::setTexture(0, sampler_, b.tex);
            bgfx::setTexture(1, nrmSampler_, hasNrm ? b.nrm : flatNrm_);
            bgfx::setTexture(3, winSampler_, winTex_[static_cast<usize>(b.win)]);
            bgfx::setUniform(nrmParams_, np);
            bgfx::setUniform(lightDir_, light);
            bgfx::setUniform(fade_, fade);
            bgfx::setUniform(winParams_, params);
            bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LEQUAL |
                           BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));
            bgfx::submit(0, n > 1 ? winProgInst_ : winProg_);
        }
    }
    windows_.clear();
    windowMats_.clear();
}

void ModelRenderer::destroy() {
    freeWindows();
    winNames_.clear();
    winTex_.clear();
    townLamps_.clear();
    for (bgfx::ProgramHandle* p : {&winProg_, &winProgInst_}) {
        if (bgfx::isValid(*p)) release_program(*p);
        *p = BGFX_INVALID_HANDLE;
    }
    for (bgfx::UniformHandle* u : {&winSampler_, &winParams_}) {
        if (bgfx::isValid(*u)) bgfx::destroy(*u);
        *u = BGFX_INVALID_HANDLE;
    }
    freeCuts();
    cuts_.clear();
    cutHeights_.reset();
    instCut_.clear();
    instCutUsed_.clear();
    if (upgradeFut_.valid()) upgradeFut_.wait();  // it reads this map's model list
    upgradeFut_ = {};
    halfTex_.clear();
    half_ = false;
    texByName_.clear();
    texUp_.clear();
    upscale::freeLater(std::exchange(upWaiting_, {}));
    texNowUp_.reset();
    upscale::freeLater(std::exchange(pendingTex_, {}));  // their placeholders are in textures_, freed below
    if (lateStop_) lateStop_->store(true);
    lateStop_.reset();
    lateTex_.clear();
    for (auto& a : asyncTex_)
        if (a.fut.valid()) a.fut.wait();  // the workers (they own copies of their bytes); placeholders as above
    upscale::freeLater(std::exchange(asyncTex_, {}));
    freeNormals();
    placed_.clear();
    for (auto& m : models_) {
        if (bgfx::isValid(m.vbh)) bgfx::destroy(m.vbh);
        if (bgfx::isValid(m.ibh)) bgfx::destroy(m.ibh);
        for (const Model::Water& w : m.water)
            if (bgfx::isValid(w.vbh)) bgfx::destroy(w.vbh);
        for (auto& an : m.animNodes) {
            if (bgfx::isValid(an.vbh)) bgfx::destroy(an.vbh);
            if (bgfx::isValid(an.ibh)) bgfx::destroy(an.ibh);
        }
    }
    models_.clear();
    for (auto t : textures_)
        if (bgfx::isValid(t)) bgfx::destroy(t);
    textures_.clear();
    for (auto t : sharedRefs_) shared_tex::release(t);  // the last map holding one frees it
    sharedRefs_.clear();
    if (bgfx::isValid(white_)) bgfx::destroy(white_);
    if (bgfx::isValid(flatNrm_)) bgfx::destroy(flatNrm_);  // was left behind on every map change
    if (bgfx::isValid(sampler_)) bgfx::destroy(sampler_);
    if (bgfx::isValid(pondProgram_)) release_program(pondProgram_);
    pondProgram_ = BGFX_INVALID_HANDLE;
    for (bgfx::UniformHandle* u : {&pondRefl_, &pondFade_, &pondParams_, &pondSky_, &pondRipple_, &pondFoam_}) {
        if (bgfx::isValid(*u)) bgfx::destroy(*u);
        *u = BGFX_INVALID_HANDLE;
    }
    if (bgfx::isValid(fade_)) bgfx::destroy(fade_);
    if (bgfx::isValid(program_)) release_program(program_);
    if (bgfx::isValid(programInst_)) release_program(programInst_);
    programInst_ = BGFX_INVALID_HANDLE;
    if (bgfx::isValid(programSolid_)) release_program(programSolid_);
    programSolid_ = BGFX_INVALID_HANDLE;
    if (bgfx::isValid(programInstSolid_)) release_program(programInstSolid_);
    programInstSolid_ = BGFX_INVALID_HANDLE;
    if (bgfx::isValid(shadowProg_)) release_program(shadowProg_);
    shadowProg_ = BGFX_INVALID_HANDLE;
    if (bgfx::isValid(shadowProgInst_)) release_program(shadowProgInst_);
    shadowProgInst_ = BGFX_INVALID_HANDLE;
    treeMats_.clear();
    animScratch_.clear();
    animUsed_.clear();
    instScratch_.clear();
    instUsed_.clear();
    instFar_.clear();
    instFarUsed_.clear();
    instThin_.clear();
    instThinUsed_.clear();
    white_ = BGFX_INVALID_HANDLE;
    flatNrm_ = BGFX_INVALID_HANDLE;
    sampler_ = BGFX_INVALID_HANDLE;
    fade_ = BGFX_INVALID_HANDLE;
    program_ = BGFX_INVALID_HANDLE;
    ready_ = false;
}

namespace {
constexpr f32 kNeighborSmallFar = 50.0f;  // world units (ground cells) = 100 map cells
constexpr f32 kNeighborSmallW = 1.5f;     // world units = 3 map cells across
constexpr f32 kNeighborFar = 200.0f;      // world units = 400 map cells (S. 17.12: simplified past that)
constexpr f32 kNeighborFarW = 4.0f;       // world units = 8 map cells across
constexpr f32 kThickFar = 12.5f;          // world units = 25 map cells: past it a crown without its inner leaves (S. 26.12)
constexpr f32 kNoReliefFar = 100.0f;      // world units = 200 map cells: no normal map past it
}  // namespace

// On a worker: the height of each texture (as the relief maps', from the picture itself), then the cut.
void ModelRenderer::cutWork(const Vfs& vfs, const CutSource& src, CutHeights& heights, CutJob& job) {
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<const CutHeight*> maps(src.tex.size(), nullptr);
    for (usize b = 0; b < src.tex.size(); ++b) {
        if (job.stop) return;
        const std::string& name = src.tex[b];
        if (name.empty()) continue;
        auto it = heights.find(name);
        if (it == heights.end()) {
            CutHeight h;
            if (auto bytes = vfs.readPreferPng("data/texture/" + name))
                if (auto img = decodeImage(*bytes); img && img->valid()) {
                    keyAndDespillMagenta(*img);
                    usize clear = 0;  // the key colour, or a .png / .webp's own alpha
                    const usize all = static_cast<usize>(img->width) * img->height;
                    for (usize i = 0; i < all; ++i) clear += img->rgba[i * 4 + 3] < 128;
                    h.cutout = clear * 50 >= all;  // a fence, leaves
                    downscaleToMaxDim(*img, kReliefDim);
                    const Image relief = reliefMap(*img, kReliefDim, true);
                    h.w = relief.width, h.h = relief.height;
                    h.up.resize(relief.rgba.size() / 4);
                    for (usize i = 0; i < h.up.size(); ++i) h.up[i] = relief.rgba[i * 4 + 3];
                }
            it = heights.emplace(name, std::move(h)).first;
        }
        if (!it->second.up.empty() && (src.plant || !it->second.cutout)) maps[b] = &it->second;
    }
    struct Heights final : HeightReader {
        explicit Heights(const std::vector<const CutHeight*>& m) : maps(m) {}
        bool has(usize batch) const override { return maps[batch] != nullptr; }
        void read(usize batch, const f32* u, const f32* v, f32* out, usize n) const override {
            const CutHeight& m = *maps[batch];
            const auto texel = [](f32 t, u32 side) {  // the texture repeats
                f32 whole = static_cast<f32>(static_cast<i32>(t));
                if (whole > t) whole -= 1.0f;
                return std::min(static_cast<u32>((t - whole) * static_cast<f32>(side)), side - 1);
            };
            for (usize i = 0; i < n; ++i)
                out[i] = static_cast<f32>(m.up[static_cast<usize>(texel(v[i], m.h)) * m.w + texel(u[i], m.w)]) / 255.0f;
        }
        const std::vector<const CutHeight*>& maps;
    };
    const Heights height(maps);
    job.out = src.mesh;
    ReliefCut how;
    how.down = src.down;
    if (src.plant) how.depth = 3.2f, how.edge = 1.6f, how.maxTriangles = 10000, how.corner = 0.45f, how.rim = 0.0f;  // bark is rough; and trees stand in crowds
    job.out.ok = cutRelief(job.out.verts, job.out.indices, job.out.runs, how, height);
    job.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

void ModelRenderer::pumpCuts(double time, const Vec3& player) const {
    const bool on = g_carvedWalls && g_normalsFactor > 0.001f && cutVfs_ && cutHeights_;
    if (cuts_.size() != models_.size()) return;
    for (Cut& c : cuts_) c.near2 = 1e30f, c.around = 0, c.amount = 0.0f;
    if (on)
        for (const Placed& P : placed_) {
            Cut& c = cuts_[P.mi];
            if (!c.source || c.state == Cut::State::Never) continue;
            const f32 dx = P.center.x - player.x, dz = P.center.z - player.z;
            const f32 d = std::max(0.0f, std::sqrt(dx * dx + dz * dz) - P.radius);
            if (d > c.upTo) continue;
            c.near2 = std::min(c.near2, d * d);
            c.wanted = time;
            ++c.around;
        }
    if (cutJob_ && cutJob_->done.load(std::memory_order_acquire)) {
        const std::shared_ptr<CutJob> job = std::exchange(cutJob_, nullptr);
        Cut& c = cuts_[job->model];
        c.state = job->out.ok ? Cut::State::Ready : Cut::State::Never;
        if (job->out.ok) {
            c.triangles = static_cast<u32>(job->out.indices.size() / 3);
            c.runs = std::move(job->out.runs);
            c.born = -1.0;
            bgfx::VertexLayout layout;
            modelLayout(layout);
            c.vbh = bgfx::createVertexBuffer(handedOver(std::move(job->out.verts)), layout);
            c.ibh = bgfx::createIndexBuffer(handedOver(std::move(job->out.indices)), BGFX_BUFFER_INDEX32);
            if (cutLogged_ < 12) {
                ++cutLogged_;
                log::info("carved walls: a model of {} triangles cut to {} in {:.0f} ms on a worker",
                          c.source->mesh.indices.size() / 3, c.triangles, job->ms);
            }
        } else {
            c.source.reset();
        }
    }
    u64 around = 0;
    usize next = models_.size();
    for (usize i = 0; i < cuts_.size(); ++i) {
        Cut& c = cuts_[i];
        if (c.state == Cut::State::Ready) {
            if (!on || time - c.wanted > 60.0 || time < c.wanted) {  // long left behind, or switched off
                bgfx::destroy(c.vbh);
                bgfx::destroy(c.ibh);
                c.vbh = BGFX_INVALID_HANDLE;
                c.ibh = BGFX_INVALID_HANDLE;
                c.state = Cut::State::None;
                continue;
            }
            around += static_cast<u64>(c.triangles) * c.around;
            if (!c.around) continue;
            if (c.born < 0.0 || time < c.born) c.born = time;
            c.amount = std::clamp(static_cast<f32>((time - c.born) * 2.0), 0.01f, 1.0f);
        } else if (c.state == Cut::State::None && c.around && (next == models_.size() || c.near2 < cuts_[next].near2)) {
            next = i;
        }
    }
    if (!on || cutJob_ || next == models_.size() || around > 600000) return;  // enough triangles about for any card
    cutJob_ = std::make_shared<CutJob>();
    cutJob_->model = next;
    cuts_[next].state = Cut::State::Working;
    std::thread([job = cutJob_, src = cuts_[next].source, heights = cutHeights_, vfs = cutVfs_] {
        configureCurrentThread(ThreadRole::Background, "carved walls");
        prof::g_background = true;
        cutWork(*vfs, *src, *heights, *job);
        job->done.store(true, std::memory_order_release);
    }).detach();
}

void ModelRenderer::freeCuts() {
    if (cutJob_) cutJob_->stop = true;  // it holds what it works on: nobody waits for it
    cutJob_.reset();
    for (Cut& c : cuts_) {
        if (bgfx::isValid(c.vbh)) bgfx::destroy(c.vbh);
        if (bgfx::isValid(c.ibh)) bgfx::destroy(c.ibh);
        c.vbh = BGFX_INVALID_HANDLE;
        c.ibh = BGFX_INVALID_HANDLE;
        c.state = Cut::State::None;
    }
}

void ModelRenderer::render(const MapData& map, const Mat4& view, const Mat4& proj, const Vec3& camPos,
                           const Vec3& playerPos, double time, float forceFade, const Mat4* offset,
                           const std::vector<u8>* hidden, const std::function<void()>& ground) const {
    (void)map;  // placements were composed at load (placed_)
    windows_.clear();
    windowMats_.clear();
    if (!ready_ || !bgfx::isValid(program_)) {
        if (ground) ground();
        return;
    }
    lightDirV_[3] = swayTime(time);
    pumpCuts(time, playerPos);
    const bool xray = forceFade < 0.999f;  // Camera Lock: fade every model, not just line occluders
    // Skip placements whose bounding sphere is entirely outside the camera frustum: at the default zoom
    // the camera sees a small part of a town, and every placement used to be submitted every frame
    // (one draw per node x texture - ~3 000+ draws in Prontera, a lot for a slow CPU and its GL driver).
    // A neighbour map drawn beside ours (seamless warps): its models moved by `offset`; camPos/playerPos come in its
    // own coordinates, so the culling and the fade below work unchanged.
    const Frustum frustum = Frustum::fromViewProj(offset ? proj * view * *offset : proj * view);
    // the player as the shader sees the world: the relief lies 50 cells round (fs_model.sc)
    const Vec4 at = offset ? *offset * Vec4{playerPos.x, playerPos.y, playerPos.z, 1.0f}
                           : Vec4{playerPos.x, playerPos.y, playerPos.z, 1.0f};
    reliefX_ = at.x, reliefZ_ = at.z;
    // Opaque world geometry: write colour+alpha+depth, depth-test less.
    const u64 opaqueState = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z |
                            BGFX_STATE_DEPTH_TEST_LESS;
    // Camera-occlude fade: alpha-blended, depth-TEST only. We drop WRITE_Z so the
    // faded building's depth doesn't occlude the player drawn afterwards, and drop
    // WRITE_A so it can't poison later alpha tests.
    const u64 fadeState =
        BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LESS | BGFX_STATE_BLEND_ALPHA;
    // Tunables (the user will adjust): a placement counts as an occluder when its
    // world origin is within kFadeRadius world units of the camera->player segment
    // and lies between them; occluders are drawn at kFadeAlpha opacity.
    // A closer camera (max zoom / Camera Lock indoors) lets walls intrude far more, and the short
    // cam->player segment makes a fixed perpendicular threshold miss them -> widen the capture radius
    // as the camera nears the player (no change to the normal far camera). (S.: ama_in01 walls.) (#104)
    const f32 segDx = camPos.x - playerPos.x, segDz = camPos.z - playerPos.z;
    const f32 segLen = std::sqrt(segDx * segDx + segDz * segDz);
    // Closer camera (max zoom / Camera Lock) widens the capture radius so RSM furniture/props along
    // the short cam->player sightline fade. (Structural interior walls are GND, not models -- those
    // are handled by drawing the player's sprite on top in Camera Lock.) (#104)
    const f32 kFadeRadius = 6.0f + std::clamp((14.0f - segLen) / 14.0f, 0.0f, 1.0f) * 9.0f;
    constexpr f32 kFadeAlpha = 0.30f;  // occluder opacity (1.0 = opaque)
    // (The X mirror that matches models to the left<->right-flipped ground is baked into placed_[].place;
    // the -1 scale also mirrors each model's own geometry, and there's no back-face culling, so winding
    // is moot.)

    // Camera->player line for the occlusion test, FLATTENED to the XZ (top-down) plane: a building's
    // origin sits at ground level, far below the elevated camera->player line, so a full-3D distance
    // disqualified tall occluders at close zoom (S.: fade failed at max zoom). Test the footprint
    // horizontally from the player's feet, ignoring height.
    // At close zoom the camera sits almost on top of the player, so the real cam->player
    // segment is too short to catch the buildings the low eye still looks through. Push the
    // CONCEPTUAL camera point to twice its distance from the player FOR THE OCCLUSION TEST
    // ONLY (S.: "для фейда при ближнем зуме условную точку камеры отдалить в 2 раза"); the
    // actual draw/view still uses the real camera.
    const f32 tcamX = playerPos.x + (camPos.x - playerPos.x) * 2.0f;
    const f32 tcamZ = playerPos.z + (camPos.z - playerPos.z) * 2.0f;
    const f32 abx = playerPos.x - tcamX, abz = playerPos.z - tcamZ;
    const f32 abXZ2 = abx * abx + abz * abz;

    // LOD (#lod, Switch/Android perf): when g_lodRadius > 0 draw only objects within that radius of the
    // player (in every direction — S. decided to KEEP objects behind the char). Radius is in world
    // units == map cells (1 cell = 1 unit).
    const f32 lodR = g_lodRadius;
    const bool lodOn = lodR > 0.5f;
    const f32 lodR2 = lodR * lodR;
    // a busy GPU draws a neighbour's small things from nearer on (g_neighborDetail, S. 21.12)
    const f32 nd = std::clamp(g_neighborDetail, 0.25f, 1.0f);
    const f32 smallFar2 = (kNeighborSmallFar * nd) * (kNeighborSmallFar * nd);
    const f32 far2 = (kNeighborFar * nd) * (kNeighborFar * nd);

    const bool instOn = bgfx::isValid(programInst_);
    glass_.clear();
    glassCam_ = camPos;
    if (instOn && instScratch_.size() != models_.size()) instScratch_.assign(models_.size(), {});
    if (instOn && animScratch_.size() != models_.size()) animScratch_.assign(models_.size(), {}), animUsed_.clear();
    if (instOn && instFar_.size() != models_.size()) instFar_.assign(models_.size(), {});
    if (instOn && instThin_.size() != models_.size()) instThin_.assign(models_.size(), {});
    if (instOn && instCut_.size() != models_.size()) instCut_.assign(models_.size(), {});
    // One placement's own draws: its batches and its spinning parts.
    const auto drawOne = [&](const Placed& P, const Mat4& place, f32 fadeVal, bool faded, bool noRelief, const Cut* cut) {
        const Model& M = models_[P.mi];
        const f32 fade[4] = {fadeVal, 0.0f, reliefX_, reliefZ_};
        const f32 fadeGlass[4] = {fadeVal, 1.0f, reliefX_, reliefZ_};  // y: the texture's alpha counts (glass)
        const u64 state = faded ? fadeState : opaqueState;
        for (const Batch& b : M.batches) {
            if (b.blend && !faded) {  // glass: after everything opaque (below)
                const f32 dx = place.m[12] - camPos.x, dy = place.m[13] - camPos.y, dz = place.m[14] - camPos.z;
                glass_.push_back({place, &b, M.vbh, M.ibh, 1.0f, dx * dx + dy * dy + dz * dz, !noRelief});
                continue;
            }
            bgfx::setTransform(place.m);
            const Cut* const carved = b.leaf ? nullptr : cut;  // the leaves of a carved tree stay in the wind
            const f32 lightCut[4] = {lightDirV_[0], lightDirV_[1], lightDirV_[2], carved ? carved->shader() : lightDirV_[3]};
            const std::pair<u32, u32> run = carved ? carved->runs[static_cast<usize>(&b - M.batches.data())]
                                                   : std::pair<u32, u32>{b.indexStart, b.indexCount};
            bgfx::setVertexBuffer(0, carved ? carved->vbh : M.vbh);
            bgfx::setIndexBuffer(carved ? carved->ibh : M.ibh, run.first, run.second);
            bgfx::setTexture(0, sampler_, bgfx::isValid(b.tex) ? b.tex : white_);
            // Normal mapping (#107): bind the map + enable lighting only when the batch has one;
            // otherwise a flat normal + hasMap=0 -> the classic unlit look is preserved exactly.
            const bool hasNrm = !noRelief && bgfx::isValid(b.nrm) && g_normalsFactor > 0.001f;
            bgfx::setTexture(1, nrmSampler_, hasNrm ? b.nrm : flatNrm_);
            const f32 np[4] = {hasNrm ? reliefReach() : 0.0f, g_normalsFactor, surfaceDepth(true), surfaceGloss(true)};
            bgfx::setUniform(nrmParams_, np);
            bgfx::setUniform(lightDir_, lightCut);
            bgfx::setUniform(lightColor_, lightColorV_);
            bgfx::setUniform(ambient_, ambientV_);
            bgfx::setUniform(fade_, b.blend ? fadeGlass : fade);
            bgfx::setState(b.blend ? fadeState : state);
            bindLook(M, &place, 1);
            bgfx::submit(0, faded ? program_ : programFor(b, false));
            windowDraw(b, carved ? carved->vbh : M.vbh, carved ? carved->ibh : M.ibh, run, &place, 1, fadeVal, lightCut[3], !noRelief);
        }

        // Spinning sub-parts (e.g. airship propellers): each animated node draws with its own
        // per-frame matrix = place * turnAt(time), on top of the static body above.
        for (const AnimNode& an : M.animNodes) {
            const Mat4 nodeMat = place * turnAt(an.steps, an.animLength, time);
            for (const Batch& b : an.batches) {
                if (b.blend && !faded) {  // see-through: with the glass, after the ground
                    const f32 dx = nodeMat.m[12] - camPos.x, dy = nodeMat.m[13] - camPos.y, dz = nodeMat.m[14] - camPos.z;
                    glass_.push_back({nodeMat, &b, an.vbh, an.ibh, 1.0f, dx * dx + dy * dy + dz * dz, true});
                    continue;
                }
                bgfx::setTransform(nodeMat.m);
                bgfx::setVertexBuffer(0, an.vbh);
                bgfx::setIndexBuffer(an.ibh, b.indexStart, b.indexCount);
                bgfx::setTexture(0, sampler_, bgfx::isValid(b.tex) ? b.tex : white_);
                const bool hasNrm = bgfx::isValid(b.nrm) && g_normalsFactor > 0.001f;
                bgfx::setTexture(1, nrmSampler_, hasNrm ? b.nrm : flatNrm_);
                const f32 np[4] = {hasNrm ? reliefReach() : 0.0f, g_normalsFactor, surfaceDepth(true), surfaceGloss(true)};
                bgfx::setUniform(nrmParams_, np);
                bgfx::setUniform(lightDir_, lightDirV_);
                bgfx::setUniform(lightColor_, lightColorV_);
                bgfx::setUniform(ambient_, ambientV_);
                bgfx::setUniform(fade_, b.blend ? fadeGlass : fade);
                bgfx::setState(b.blend ? fadeState : state);
                bindLook(M, &place, 1);
                bgfx::submit(0, faded ? program_ : programFor(b, false));
                windowDraw(b, an.vbh, an.ibh, {b.indexStart, b.indexCount}, &nodeMat, 1, fadeVal, lightDirV_[3], true);
            }
        }
    };
    seeThrough_.clear();
    for (usize pi = 0; pi < placed_.size(); ++pi) {
        const Placed& P = placed_[pi];
        if (hidden && pi < hidden->size() && (*hidden)[pi]) continue;  // a seam copy of the current map's model
        if (g_gpuTest.without(GpuTest::Models)) break;
        const Model& M = models_[P.mi];
        const Mat4& place0 = P.place;  // RSW placement -> world (composed once at load), in the map's own coordinates

        // LOD cull: skip objects outside the radius (all directions).
        if (lodOn) {
            const f32 ox = place0.m[12] - playerPos.x, oz = place0.m[14] - playerPos.z;
            if (ox * ox + oz * oz > lodR2) continue;
        }
        // A neighbour map's small things far off (S. 17.12: «100 клеток как минимум»): past kNeighborSmallFar of the
        // player only what is wider than kNeighborSmallW is drawn there (houses, trees, walls); our own map whole.
        if (offset) {
            const f32 ox = place0.m[12] - playerPos.x, oz = place0.m[14] - playerPos.z;
            const f32 d2 = ox * ox + oz * oz, w = M.radiusXZ * 0.1f * P.sxz * 2.0f;
            if (d2 > smallFar2 && w < kNeighborSmallW) continue;
            if (d2 > far2 && w < kNeighborFarW) continue;  // past 400 cells (less on a busy GPU): the biggest only
            if (d2 > g_neighborModelFar * g_neighborModelFar) continue;  // past the threshold: none (S. 21.12)
        }
        // Frustum cull (see above).
        if (P.cull && !frustum.sphereVisible(P.center, P.radius)) continue;
        const Mat4 placeMoved = offset ? *offset * place0 : Mat4{};  // only for what is drawn: most of a neighbour is not
        const Mat4& place = offset ? placeMoved : place0;
        if (offset) {  // the neighbours' cost by distance (log)
            const f32 ox = place0.m[12] - playerPos.x, oz = place0.m[14] - playerPos.z;
            const f32 cells = std::sqrt(ox * ox + oz * oz) * 2.0f;
            const int band = cells < 100.0f ? 0 : cells < 300.0f ? 1 : cells < 600.0f ? 2 : 3;
            u64 tris = 0;
            for (const Batch& b : M.batches) tris += b.indexCount / 3;
            ++g_nbModelPlaced[band];
            g_nbModelTris[band] += tris;
        }

        // Occlusion test in the XZ plane: project the placement footprint (origin x/z) onto the
        // flattened cam->player line. Occludes when t in (0.05..1.0) (between the camera and the
        // player) and the horizontal distance to the line is under kFadeRadius — height is ignored
        // so a tall wall always counts, at any zoom.
        const f32 px = place0.m[12] - tcamX, pz = place0.m[14] - tcamZ;
        bool occludes = false;
        if (g_cameraFade && abXZ2 > 1e-4f) {
            const f32 t = (px * abx + pz * abz) / abXZ2;
            if (t > 0.05f && t < 1.0f) {
                const f32 ex = px - abx * t, ez = pz - abz * t;
                // Capture radius = the constant slack PLUS this placement's own horizontal
                // footprint (model radius * the baked 0.1 RSM scale * the placement scale), so a
                // wide building is detected by its walls, not just its centre point. This is what
                // fixed "плохо определяются элементы которые скрывать нужно" — big meshes were
                // missed because only their origin was tested.
                const f32 capR = kFadeRadius + M.radiusXZ * 0.1f * P.sxz;
                occludes = (ex * ex + ez * ez) < capR * capR;
            }
        }
        // x-ray fades every model; otherwise only the line occluders fade.
        const f32 fadeVal = xray ? forceFade : (occludes ? kFadeAlpha : 1.0f);
        P.shown = fadeVal;

        // Past 200 cells of the player no relief (S. 17.12: «нормали дальше 200 клеток не нужны»)
        const f32 rx = place0.m[12] - playerPos.x, rz = place0.m[14] - playerPos.z;
        const bool noRelief = rx * rx + rz * rz > kNoReliefFar * kNoReliefFar;
        const Cut* cut = nullptr;
        if (static_cast<usize>(P.mi) < cuts_.size() && cuts_[P.mi].amount > 0.0f) {
            const f32 cdx = P.center.x - playerPos.x, cdz = P.center.z - playerPos.z, reach = cuts_[P.mi].upTo + P.radius;
            if (cdx * cdx + cdz * cdz < reach * reach && !g_gpuTest.without(GpuTest::Cuts)) cut = &cuts_[P.mi];
        }
        // What fades is blended: after everything opaque and the ground (below).
        if (xray || occludes) {
            seeThrough_.push_back({&P, place, fadeVal, noRelief, cut});
            continue;
        }
        // An opaque one: kept for the model's instanced draws after the loop, its spinning parts too
        if (instOn) {
            const f32 thickFar = kThickFar * g_nearDetail;
            const bool thin = M.thick && (rx * rx + rz * rz > thickFar * thickFar || g_gpuTest.without(GpuTest::InnerLeaves));
            auto& sc = cut ? instCut_ : noRelief ? instFar_ : thin ? instThin_ : instScratch_;
            auto& used = cut ? instCutUsed_ : noRelief ? instFarUsed_ : thin ? instThinUsed_ : instUsed_;
            if (sc[P.mi].empty()) used.push_back(static_cast<u32>(P.mi));
            sc[P.mi].push_back(place);
            if (!M.animNodes.empty()) {
                if (animScratch_[P.mi].empty()) animUsed_.push_back(static_cast<u32>(P.mi));
                animScratch_[P.mi].push_back(place);
            }
            continue;
        }
        drawOne(P, place, 1.0f, false, noRelief, cut);
    }
    if (instOn) {
        flushTurning(opaqueState, time);
        glassDefer_ = true;
        const Vec4 cam = offset ? *offset * Vec4{camPos.x, camPos.y, camPos.z, 1.0f} : Vec4{camPos.x, camPos.y, camPos.z, 1.0f};
        flushNearFirst(opaqueState, {cam.x, cam.y, cam.z});
        glassDefer_ = false;
    }
    // The ground after the houses that hide it (S. 26.12): its relief is the dearest pixel there is, and in a town or a
    // wood up to half of it was painted over.
    if (ground) ground();
    for (const SeeThrough& f : seeThrough_) drawOne(*f.p, f.place, f.fade, true, f.noRelief, f.cut);
    seeThrough_.clear();
    // The glass (S. 20.12, yuno_in03 museum cases): over everything opaque, farthest first, blended by the texture's
    // alpha, depth-tested but not written (what stands behind another pane still shows through it).
    std::sort(glass_.begin(), glass_.end(), [](const Glass& a, const Glass& b) { return a.d2 > b.d2; });
    for (const Glass& g : glass_) {
        const Batch& b = *g.b;
        const bool hasNrm = g.relief && bgfx::isValid(b.nrm) && g_normalsFactor > 0.001f;
        const f32 np[4] = {hasNrm ? reliefReach() : 0.0f, g_normalsFactor, surfaceDepth(true), surfaceGloss(true)};
        const f32 fg[4] = {g.fade, 1.0f, reliefX_, reliefZ_};
        bgfx::setTransform(g.m.m);
        bgfx::setVertexBuffer(0, g.vbh);
        bgfx::setIndexBuffer(g.ibh, b.indexStart, b.indexCount);
        bgfx::setTexture(0, sampler_, bgfx::isValid(b.tex) ? b.tex : white_);
        bgfx::setTexture(1, nrmSampler_, hasNrm ? b.nrm : flatNrm_);
        bgfx::setUniform(nrmParams_, np);
        bgfx::setUniform(lightDir_, lightDirV_);
        bgfx::setUniform(lightColor_, lightColorV_);
        bgfx::setUniform(ambient_, ambientV_);
        bgfx::setUniform(fade_, fg);
        bgfx::setState(fadeState);
        g_look.bindSun(2, true);
        g_look.bindLamps({g.m.m[12], g.m.m[13], g.m.m[14]}, 3.0f);
        bgfx::submit(0, program_);
    }
    glass_.clear();
}

// The sun's shadows and the lamps on a model (render/SceneLook.hpp). A tree takes no shadow: its own crown would lie on it.
void ModelRenderer::bindLook(const Model& M, const Mat4* places, u32 count) const {
    g_look.bindSun(2, !M.leafy);
    if (g_look.lamps.empty()) {
        g_look.noLamps();
        return;
    }
    Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    f32 r = 0.0f;
    for (u32 i = 0; i < count; ++i) {
        const Mat4& m = places[i];
        const Vec4 c = m * Vec4{M.boundCenter.x, M.boundCenter.y, M.boundCenter.z, 1.0f};
        lo = {std::min(lo.x, c.x), std::min(lo.y, c.y), std::min(lo.z, c.z)};
        hi = {std::max(hi.x, c.x), std::max(hi.y, c.y), std::max(hi.z, c.z)};
        for (int k = 0; k < 3; ++k)
            r = std::max(r, M.boundRadius * std::sqrt(m.at(k, 0) * m.at(k, 0) + m.at(k, 1) * m.at(k, 1) + m.at(k, 2) * m.at(k, 2)));
    }
    const Vec3 d = hi - lo;
    g_look.bindLamps((lo + hi) * 0.5f, r + 0.5f * std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z));
}

// The models in the sun's shadow map (all of them since S. 30.12 «не хватает теней от объектов»: on the ground a live shadow
// never adds to the one the map has there). After render() (the wind's clock).
void ModelRenderer::renderShadow(const Mat4* offset, double time, const std::vector<u8>* hidden) const {
    constexpr f32 kTooBig = 30.0f;  // skies and rock walls round a map would shade all of it
    if (!ready_ || !g_look.on || !bgfx::isValid(shadowProg_)) return;
    if (treeMats_.size() != models_.size()) treeMats_.assign(models_.size(), {});
    std::vector<u32> used;
    for (usize pi = 0; pi < placed_.size(); ++pi) {
        const Placed& P = placed_[pi];
        if (P.radius > kTooBig || (hidden && pi < hidden->size() && (*hidden)[pi])) continue;
        const Vec4 c = offset ? *offset * Vec4{P.center.x, P.center.y, P.center.z, 1.0f} : Vec4{P.center.x, P.center.y, P.center.z, 1.0f};
        // a tall tree's shadow runs into the square from outside
        if (std::hypot(c.x - g_look.centre.x, c.z - g_look.centre.z) > g_look.half * 1.42f + 2.0f * P.radius) continue;
        if (treeMats_[P.mi].empty()) used.push_back(static_cast<u32>(P.mi));
        treeMats_[P.mi].push_back(offset ? *offset * P.place : P.place);
    }
    const f32 one[4] = {1.0f, 0.0f, reliefX_, reliefZ_};
    const auto submit = [&](const Batch& b, bgfx::ProgramHandle prog) {
        bgfx::setTexture(0, sampler_, bgfx::isValid(b.tex) ? b.tex : white_);
        bgfx::setUniform(lightDir_, lightDirV_);
        bgfx::setUniform(fade_, one);
        bgfx::setState(BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS);
        bgfx::submit(g_look.view, prog);
    };
    for (const u32 mi : used) {
        std::vector<Mat4>& mats = treeMats_[mi];
        const Model& M = models_[mi];
        const u32 n = static_cast<u32>(mats.size());
        bgfx::InstanceDataBuffer idb{};
        const bool inst = n >= 2 && bgfx::isValid(shadowProgInst_) && bgfx::getAvailInstanceDataBuffer(n, sizeof(Mat4)) == n;
        if (inst) {
            bgfx::allocInstanceDataBuffer(&idb, n, sizeof(Mat4));
            std::memcpy(idb.data, mats.data(), static_cast<usize>(n) * sizeof(Mat4));
        }
        for (const Batch& b : M.batches) {
            if (b.blend) continue;
            for (u32 k = 0; k < (inst ? 1u : n); ++k) {
                if (inst) bgfx::setInstanceDataBuffer(&idb);
                else bgfx::setTransform(mats[k].m);
                bgfx::setVertexBuffer(0, M.vbh);
                bgfx::setIndexBuffer(M.ibh, b.indexStart, b.indexCount - b.inner);
                submit(b, inst ? shadowProgInst_ : shadowProg_);
            }
        }
        for (const AnimNode& an : M.animNodes) {  // the sails of a mill
            const Mat4 turned = turnAt(an.steps, an.animLength, time);
            animMats_.clear();
            for (const Mat4& place : mats) animMats_.push_back(place * turned);
            bgfx::InstanceDataBuffer turnedIdb{};
            const bool together = n >= 2 && bgfx::isValid(shadowProgInst_) && bgfx::getAvailInstanceDataBuffer(n, sizeof(Mat4)) == n;
            if (together) {
                bgfx::allocInstanceDataBuffer(&turnedIdb, n, sizeof(Mat4));
                std::memcpy(turnedIdb.data, animMats_.data(), static_cast<usize>(n) * sizeof(Mat4));
            }
            for (const Batch& b : an.batches) {
                if (b.blend) continue;
                for (u32 k = 0; k < (together ? 1u : n); ++k) {
                    if (together) bgfx::setInstanceDataBuffer(&turnedIdb);
                    else bgfx::setTransform(animMats_[k].m);
                    bgfx::setVertexBuffer(0, an.vbh);
                    bgfx::setIndexBuffer(an.ibh, b.indexStart, b.indexCount);
                    submit(b, together ? shadowProgInst_ : shadowProg_);
                }
            }
        }
        mats.clear();
    }
}

bgfx::ProgramHandle ModelRenderer::programFor(const Batch& b, bool inst) const {
    const bgfx::ProgramHandle solid = inst ? programInstSolid_ : programSolid_;
    if (b.solid && !b.blend && bgfx::isValid(solid) && !g_gpuTest.without(GpuTest::Solid)) return solid;
    return inst ? programInst_ : program_;
}

// This frame's opaque placements, the nearest to the camera first (S. 26.12): what stands behind them is then hidden
// already and not shaded. In steps of 8 cells and stable, so two models in one plane do not swap at every step.
void ModelRenderer::flushNearFirst(u64 state, const Vec3& cam) const {
    struct Set {
        std::vector<std::vector<Mat4>>* mats;
        std::vector<u32>* used;
        bool relief, cut, thin;
    };
    const Set sets[] = {{&instScratch_, &instUsed_, true, false, false},
                        {&instCut_, &instCutUsed_, true, true, false},
                        {&instThin_, &instThinUsed_, true, false, true},
                        {&instFar_, &instFarUsed_, false, false, true}};
    if (g_gpuTest.without(GpuTest::NearFirst)) {
        for (const Set& s : sets) flushInstanced(0, state, s.relief, *s.mats, *s.used, s.cut, s.thin);
        return;
    }
    const auto step = [&](const Mat4& p) {
        const f32 dx = p.m[12] - cam.x, dy = p.m[13] - cam.y, dz = p.m[14] - cam.z;
        return static_cast<int>(std::sqrt(dx * dx + dy * dy + dz * dz) * 0.25f);
    };
    struct Group {
        int step;
        const Set* set;
        u32 model;
    };
    std::vector<Group> groups;
    std::vector<std::pair<int, u32>> byStep;  // each placement's step once, and its number: the matrices move once too
    std::vector<Mat4> sorted;
    for (const Set& s : sets) {
        for (const u32 mi : *s.used) {
            std::vector<Mat4>& mats = (*s.mats)[mi];
            if (mats.size() > 1) {
                byStep.clear();
                for (const Mat4& m : mats) byStep.emplace_back(step(m), static_cast<u32>(byStep.size()));
                if (!std::is_sorted(byStep.begin(), byStep.end())) {
                    std::sort(byStep.begin(), byStep.end());  // by number among equals: they keep their order
                    sorted.clear();
                    for (const auto& [away, number] : byStep) sorted.push_back(mats[number]);
                    mats.swap(sorted);
                }
            }
            groups.push_back({step(mats.front()), &s, mi});
        }
        s.used->clear();
    }
    std::stable_sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) { return a.step < b.step; });
    std::vector<u32> one;
    for (const Group& g : groups) {
        one.assign(1, g.model);
        flushInstanced(0, state, g.set->relief, *g.set->mats, one, g.set->cut, g.set->thin);
    }
}

// The placements collected in instScratch_, one draw per model and texture (vs_model_inst); a model met once draws
// with its own transform. `relief` false: the flat normal (the water mirror keeps it cheap).
void ModelRenderer::flushInstanced(bgfx::ViewId view, u64 state, bool relief,
                                   std::vector<std::vector<Mat4>>& scratch, std::vector<u32>& used, bool cut,
                                   bool thin) const {
    const f32 opaque[4] = {1.0f, 0.0f, reliefX_, reliefZ_};
    for (u32 mi : used) {
        std::vector<Mat4>& mats = scratch[mi];
        const Model& M = models_[mi];
        const u32 n = static_cast<u32>(mats.size());
        bgfx::InstanceDataBuffer idb{};
        const bool inst = n >= 2 && bgfx::getAvailInstanceDataBuffer(n, sizeof(Mat4)) == n;
        if (inst) {
            bgfx::allocInstanceDataBuffer(&idb, n, sizeof(Mat4));
            std::memcpy(idb.data, mats.data(), static_cast<usize>(n) * sizeof(Mat4));
        }
        for (const Batch& b : M.batches) {
            if (b.leaf && g_gpuTest.without(GpuTest::Leaves)) continue;
            if (b.blend && glassDefer_) {  // glass: drawn by render() after everything opaque
                for (const Mat4& m : mats) {
                    const f32 dx = m.m[12] - glassCam_.x, dy = m.m[13] - glassCam_.y, dz = m.m[14] - glassCam_.z;
                    glass_.push_back({m, &b, M.vbh, M.ibh, 1.0f, dx * dx + dy * dy + dz * dz, relief});
                }
                continue;
            }
            const Cut* c = cut && !b.leaf ? &cuts_[mi] : nullptr;
            const f32 light[4] = {lightDirV_[0], lightDirV_[1], lightDirV_[2], c ? c->shader() : lightDirV_[3]};
            const bool hasNrm = relief && bgfx::isValid(b.nrm) && g_normalsFactor > 0.001f;
            const f32 np[4] = {hasNrm ? reliefReach() : 0.0f, relief ? g_normalsFactor : 0.0f, surfaceDepth(true), surfaceGloss(true)};
            for (u32 k = 0; k < (inst ? 1u : n); ++k) {
                if (inst) bgfx::setInstanceDataBuffer(&idb);
                else bgfx::setTransform(mats[k].m);
                const std::pair<u32, u32> run = c ? c->runs[static_cast<usize>(&b - M.batches.data())]
                                                  : std::pair<u32, u32>{b.indexStart, b.indexCount - (thin ? b.inner : 0u)};
                bgfx::setVertexBuffer(0, c ? c->vbh : M.vbh);
                bgfx::setIndexBuffer(c ? c->ibh : M.ibh, run.first, run.second);
                bgfx::setTexture(0, sampler_, bgfx::isValid(b.tex) ? b.tex : white_);
                bgfx::setTexture(1, nrmSampler_, hasNrm ? b.nrm : flatNrm_);
                bgfx::setUniform(nrmParams_, np);
                bgfx::setUniform(lightDir_, light);
                bgfx::setUniform(lightColor_, lightColorV_);
                bgfx::setUniform(ambient_, ambientV_);
                bgfx::setUniform(fade_, opaque);
                bgfx::setState(state);
                if (view == 0) {
                    bindLook(M, &mats[k], inst ? n : 1);
                } else {
                    g_look.bindSun(2, false);
                    g_look.noLamps();
                }
                bgfx::submit(view, programFor(b, inst));
                if (view == 0) windowDraw(b, c ? c->vbh : M.vbh, c ? c->ibh : M.ibh, run, &mats[k], inst ? n : 1, 1.0f, light[3], relief);
            }
        }
        mats.clear();
    }
    used.clear();
}

// The turning and swinging parts of this frame's opaque placements: a part has one pose for all of them, so each batch is
// one draw (S. 01.01 «для всех включи»: Yggdrasil's 142 fruits are of 9 parts each).
void ModelRenderer::flushTurning(u64 state, double time) const {
    const f32 opaque[4] = {1.0f, 0.0f, reliefX_, reliefZ_};
    for (const u32 mi : animUsed_) {
        std::vector<Mat4>& places = animScratch_[mi];
        const Model& M = models_[mi];
        const u32 n = static_cast<u32>(places.size());
        for (const AnimNode& an : M.animNodes) {
            const Mat4 turned = turnAt(an.steps, an.animLength, time);
            animMats_.clear();
            for (const Mat4& p : places) animMats_.push_back(p * turned);
            bgfx::InstanceDataBuffer idb{};
            const bool inst = n >= 2 && bgfx::getAvailInstanceDataBuffer(n, sizeof(Mat4)) == n;
            if (inst) {
                bgfx::allocInstanceDataBuffer(&idb, n, sizeof(Mat4));
                std::memcpy(idb.data, animMats_.data(), static_cast<usize>(n) * sizeof(Mat4));
            }
            for (const Batch& b : an.batches) {
                if (b.blend) {  // see-through: with the glass, after the ground
                    for (const Mat4& m : animMats_) {
                        const f32 dx = m.m[12] - glassCam_.x, dy = m.m[13] - glassCam_.y, dz = m.m[14] - glassCam_.z;
                        glass_.push_back({m, &b, an.vbh, an.ibh, 1.0f, dx * dx + dy * dy + dz * dz, true});
                    }
                    continue;
                }
                const bool hasNrm = bgfx::isValid(b.nrm) && g_normalsFactor > 0.001f;
                const f32 np[4] = {hasNrm ? reliefReach() : 0.0f, g_normalsFactor, surfaceDepth(true), surfaceGloss(true)};
                for (u32 k = 0; k < (inst ? 1u : n); ++k) {
                    if (inst) bgfx::setInstanceDataBuffer(&idb);
                    else bgfx::setTransform(animMats_[k].m);
                    bgfx::setVertexBuffer(0, an.vbh);
                    bgfx::setIndexBuffer(an.ibh, b.indexStart, b.indexCount);
                    bgfx::setTexture(0, sampler_, bgfx::isValid(b.tex) ? b.tex : white_);
                    bgfx::setTexture(1, nrmSampler_, hasNrm ? b.nrm : flatNrm_);
                    bgfx::setUniform(nrmParams_, np);
                    bgfx::setUniform(lightDir_, lightDirV_);
                    bgfx::setUniform(lightColor_, lightColorV_);
                    bgfx::setUniform(ambient_, ambientV_);
                    bgfx::setUniform(fade_, opaque);
                    bgfx::setState(state);
                    bindLook(M, &places[k], inst ? n : 1);
                    bgfx::submit(0, programFor(b, inst));
                    windowDraw(b, an.vbh, an.ibh, {b.indexStart, b.indexCount}, &animMats_[k], inst ? n : 1, 1.0f, lightDirV_[3], true);
                }
            }
        }
        places.clear();
    }
    animUsed_.clear();
}

int ModelRenderer::modelAt(const Vec3& pos) const {
    int best = -1;
    for (usize i = 0; i < placed_.size(); ++i) {
        const Placed& P = placed_[i];
        const Model& M = models_[P.mi];
        const f32 y = std::fabs(P.place.at(1, 1));
        if (std::hypot(pos.x - P.center.x, pos.z - P.center.z) > M.radiusXZ * 0.1f * P.sxz + 0.5f ||
            std::fabs(pos.y - P.center.y) > std::fabs(M.boundCenter.y) * y + 1.5f)
            continue;
        if (best < 0 || P.radius < placed_[static_cast<usize>(best)].radius) best = static_cast<int>(i);  // a brazier, not the hall
    }
    return best;
}

ModelRenderer::Pond ModelRenderer::nearestPond(const Vec3& from, f32 maxDist, const Frustum& fr) const {
    Pond best;
    if (!ready_ || !bgfx::isValid(pondProgram_)) return best;
    for (usize i = 0; i < placed_.size(); ++i) {
        const Placed& P = placed_[i];
        const Model& M = models_[P.mi];
        if (!M.water[0].count || std::fabs(P.place.at(1, 1)) < 0.99f * std::hypot(P.place.at(1, 0), P.place.at(1, 1), P.place.at(1, 2)))
            continue;  // none, or placed tilted: no level surface
        const Vec4 c = P.place * Vec4{0.0f, M.water[0].y, 0.0f, 1.0f};
        const f32 d = std::hypot(c.x - from.x, c.z - from.z);
        if (d > maxDist || (best.valid && d >= best.dist)) continue;
        if (!fr.sphereVisible({c.x, c.y, c.z}, M.water[0].r * 0.1f * P.sxz)) continue;
        best.valid = true;
        best.placed = i;
        best.y = c.y;
        best.center = {c.x, c.y, c.z};
        best.dist = d;
    }
    return best;
}

ModelRenderer::Pond ModelRenderer::levelOf(const Pond& p, int level) const {
    if (!p.valid || p.placed >= placed_.size()) return {};
    const Placed& P = placed_[p.placed];
    const Model::Water& W = models_[P.mi].water[level];
    if (!W.count) return {};
    Pond t = p;
    t.surface = level;
    t.y = t.center.y = (P.place * Vec4{0.0f, W.y, 0.0f, 1.0f}).y;
    return t;
}

void ModelRenderer::renderPond(const Pond& p, const ReflectionParams& refl, f32 opacity, double time) const {
    if (!ready_ || !p.valid || p.placed >= placed_.size() || !refl.reflectReady || !bgfx::isValid(refl.reflectTex)) return;
    const Placed& P = placed_[p.placed];
    const Model& M = models_[P.mi];
    const Model::Water& W = M.water[p.surface];
    if (!bgfx::isValid(W.vbh) || W.batch >= M.batches.size()) return;
    const Mat4 at = Mat4::translation({0.0f, 0.03f, 0.0f}) * P.place;  // just over the model's own surface
    const bgfx::TextureHandle tex = M.batches[W.batch].tex;       // only its ripple is read (reflectivity 1)
    bgfx::setTransform(at.m);
    bgfx::setVertexBuffer(0, W.vbh, 0, W.count);
    bgfx::setTexture(0, sampler_, bgfx::isValid(tex) ? tex : white_);
    bgfx::setTexture(1, pondRefl_, refl.reflectTex);
    const f32 one[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    const f32 rp[4] = {3.0f, 1.0f, refl.flipY ? 1.0f : 0.0f, 0.006f};
    const f32 sky[4] = {refl.sky[0], refl.sky[1], refl.sky[2], opacity};
    const f32 rip[4] = {g_waterRipples ? 0.02f : 0.0f, static_cast<f32>(time), 0.0f, 0.0f};
    bgfx::setUniform(pondFade_, one);
    bgfx::setUniform(pondParams_, rp);
    bgfx::setUniform(pondSky_, sky);
    bgfx::setUniform(pondRipple_, rip);
    const float noShore[4] = {0.0f, 0.0f, 0.0f, 0.0f};  // a fountain's basin: no shore, no foam (the map's water leaves its own)
    bgfx::setUniform(pondFoam_, noShore);
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LEQUAL | BGFX_STATE_BLEND_ALPHA);
    bgfx::submit(0, pondProgram_);
}

int ModelRenderer::renderReflection(const MapData& map, const Mat4& mirrorView, const Mat4& proj,
                                    bgfx::ViewId view, double time, const Vec3& playerPos, int maxDraws,
                                    f32 maxDist) const {
    (void)map;  // placements were composed at load (placed_)
    if (!ready_ || !bgfx::isValid(program_)) return 0;
    lightDirV_[3] = swayTime(time);
    bgfx::setViewTransform(view, mirrorView.m, proj.m);
    int draws = 0;
    const u64 state = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z |
                      BGFX_STATE_DEPTH_TEST_LESS;  // opaque; no fade/occlusion in the reflection
    const f32 fade[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    const f32 noNrm[4] = {0.0f, 0.0f, 0.0f, 0.0f};  // skip relief in the reflection (keep it cheap)
    // The mirror pass draws the same placements again, so it gets the same LOD radius as render() and
    // its own frustum (the mirror camera's), instead of every placement on the map.
    const Frustum frustum = Frustum::fromViewProj(proj * mirrorView);
    const f32 lodR = g_lodRadius;
    const bool lodOn = lodR > 0.5f;
    const f32 lodR2 = lodR * lodR;
    // Nearest first, so a draw budget (Vulkan, see MapRenderer) keeps what is close to the player.
    std::vector<std::pair<f32, const Placed*>> order;
    order.reserve(placed_.size());
    for (const Placed& P : placed_) {
        const f32 ox = P.place.m[12] - playerPos.x, oz = P.place.m[14] - playerPos.z;
        const f32 d2 = ox * ox + oz * oz;
        if (lodOn && d2 > lodR2) continue;
        if (maxDist > 0.0f && std::sqrt(d2) - P.radius > maxDist) continue;
        if (d2 > kNoReliefFar * kNoReliefFar) continue;  // not mirrored past 200 cells (S. 17.12)
        // 100-200 cells: only the bigger ones mirrored (S. 17.12: «от 100 клеток до 200 можно удешевить»)
        if (d2 > kNeighborSmallFar * kNeighborSmallFar &&
            models_[P.mi].radiusXZ * 0.1f * P.sxz * 2.0f < kNeighborSmallW)
            continue;
        if (P.cull && !frustum.sphereVisible(P.center, P.radius)) continue;
        order.push_back({d2, &P});
    }
    if (maxDraws >= 0)
        std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    const bool instOn = bgfx::isValid(programInst_);
    if (instOn && instScratch_.size() != models_.size()) instScratch_.assign(models_.size(), {});
    for (const auto& op : order) {
        const Placed& P = *op.second;
        const Model& M = models_[P.mi];
        const Mat4& place = P.place;
        int need = static_cast<int>(M.batches.size());
        for (const AnimNode& an : M.animNodes) need += static_cast<int>(an.batches.size());
        if (maxDraws >= 0 && draws + need > maxDraws) break;
        draws += need;
        if (instOn) {  // drawn instanced after the loop (S. 17.12: ~2700 mirror draws with the neighbours)
            if (instScratch_[P.mi].empty()) instUsed_.push_back(static_cast<u32>(P.mi));
            instScratch_[P.mi].push_back(place);
        } else
        for (const Batch& b : M.batches) {
            bgfx::setTransform(place.m);
            bgfx::setVertexBuffer(0, M.vbh);
            bgfx::setIndexBuffer(M.ibh, b.indexStart, b.indexCount);
            bgfx::setTexture(0, sampler_, bgfx::isValid(b.tex) ? b.tex : white_);
            bgfx::setTexture(1, nrmSampler_, flatNrm_);
            bgfx::setUniform(nrmParams_, noNrm);
            bgfx::setUniform(lightDir_, lightDirV_);
            bgfx::setUniform(lightColor_, lightColorV_);
            bgfx::setUniform(ambient_, ambientV_);
            bgfx::setUniform(fade_, fade);
            bgfx::setState(state);
            g_look.bindSun(2, false);
            g_look.noLamps();
            bgfx::submit(view, program_);
        }
        for (const AnimNode& an : M.animNodes) {
            const Mat4 nodeMat = place * turnAt(an.steps, an.animLength, time);
            for (const Batch& b : an.batches) {
                bgfx::setTransform(nodeMat.m);
                bgfx::setVertexBuffer(0, an.vbh);
                bgfx::setIndexBuffer(an.ibh, b.indexStart, b.indexCount);
                bgfx::setTexture(0, sampler_, bgfx::isValid(b.tex) ? b.tex : white_);
                bgfx::setTexture(1, nrmSampler_, flatNrm_);
                bgfx::setUniform(nrmParams_, noNrm);
                bgfx::setUniform(lightDir_, lightDirV_);
                bgfx::setUniform(lightColor_, lightColorV_);
                bgfx::setUniform(ambient_, ambientV_);
                bgfx::setUniform(fade_, fade);
                bgfx::setState(state);
                g_look.bindSun(2, false);
                g_look.noLamps();
                bgfx::submit(view, program_);
            }
        }
    }
    if (instOn) flushInstanced(view, state, false, instScratch_, instUsed_, false, true);
    return draws;
}

} // namespace uaro

namespace uaro {
std::vector<SeamModel> ModelRenderer::seamModels(const MapData& map, const Mat4& offset) const {
    std::vector<SeamModel> out;
    out.reserve(placed_.size());
    for (const Placed& P : placed_) {
        const Model& M = models_[P.mi];
        const Mat4 pl = offset * P.place;
        // the model's own X and Z axes in the world (with its scale): their lengths size it, the longer one its way
        const float c0x = pl.at(0, 0), c0z = pl.at(0, 2), c2x = pl.at(2, 0), c2z = pl.at(2, 2);
        const float l0 = std::sqrt(c0x * c0x + c0z * c0z), l2 = std::sqrt(c2x * c2x + c2z * c2z);
        const float ex = 2.0f * M.halfX * l0, ez = 2.0f * M.halfZ * l2;
        SeamModel s;
        s.file = P.obj < map.placements.size() ? map.placements[P.obj].first.filename : std::string{};
        const Vec4 mid = pl * Vec4{0.0f, 0.0f, 0.0f, 1.0f};
        s.x = mid.x;
        s.z = mid.z;
        if (ex >= ez && l0 > 0.0f) s.axisX = c0x / l0, s.axisZ = c0z / l0;
        else if (l2 > 0.0f) s.axisX = c2x / l2, s.axisZ = c2z / l2;
        s.length = std::max(ex, ez);
        s.width = std::min(ex, ez);
        out.push_back(std::move(s));
    }
    return out;
}
std::vector<u8> ModelRenderer::onCells(const std::vector<u8>& cells, int w, int h) const {
    std::vector<u8> out;
    if (w <= 0 || h <= 0 || cells.size() < static_cast<usize>(w) * static_cast<usize>(h)) return out;
    for (usize i = 0; i < placed_.size(); ++i) {
        const Mat4& p = placed_[i].place;
        const int x = static_cast<int>(std::floor(static_cast<f32>(w) - p.m[12])), y = static_cast<int>(std::floor(p.m[14]));  // X mirrored
        if (x < 0 || y < 0 || x >= w || y >= h || !cells[static_cast<usize>(y) * static_cast<usize>(w) + static_cast<usize>(x)]) continue;
        if (out.empty()) out.assign(placed_.size(), 0);
        out[i] = 1;
    }
    return out;
}
u64 ModelRenderer::cpuBytes() const {
    u64 b = 0;
    b += texNowUp_.bytes() + nrmNowUp_.bytes();
    for (const PendingTex& p : pendingTex_) b += p.data.capacity();
    for (const NrmReady& n : pendingNrm_) b += n.data.capacity();
    return b;
}

}  // namespace uaro

