#pragma once
#include <algorithm>
#include <atomic>
#include <utility>
#include <vector>

#include <bgfx/bgfx.h>

#include "core/FrameProf.hpp"
#include "core/Log.hpp"
#include "core/Types.hpp"
#include "core/math/Math.hpp"
#include "core/thread/FreeLater.hpp"

namespace uaro {

// Minimal 2D texture wrapper. v0 only needs to upload RGBA pixels (solid colours
// and a generated checker for the test scene). Real image decoding (BMP/TGA/SPR
// and large modern formats) lands with the asset layer in v2.
// Bytes of every live Texture (RGBA8 uploads through this class: sprites, effects, UI) -- for the perf log
inline std::atomic<u64> g_textureClassBytes{0};

// Lazy neural x2 of effect / icon / UI textures (S. 20.12, src/upscale; game/UpscaleTex.cpp): the x2 is drawn in
// place of a texture -- Texture::handle() answers it -- by the texture's bgfx handle. Game thread only. A handle's
// generation moves on every create / destroy, so a result for a texture since gone (its handle reused) is dropped.
namespace texup {
struct Slot {
    u32 gen = 0;
    bgfx::TextureHandle up = BGFX_INVALID_HANDLE;
    u32 bytes = 0;
};
inline std::vector<Slot>& slots() {
    static std::vector<Slot> s;
    return s;
}
inline bool g_any = false;  // any x2 in: handle() looks
// How the x2 is sampled: as the original was created.
enum Mode : u8 { kPoint = 0, kClamp = 1, kWrap = 2, kWrapAniso = 3 };
constexpr u8 kModeX4 = 0x80;    // or'ed into a mode: x4 whatever the setting (guild emblems, S. 20.12)
constexpr u8 kModeMips = 0x40;  // or'ed: the result gets mips + anisotropic filtering (emblems on castle flags)
// Opt-in sites (Texture::createUp, adopt) hand the pixels here; set by the game layer while the upscale is on.
// prio: upscale::Prio, -1 = the rest (kPrioRest, after the neighbour maps). src: the asset's upscale::sourceId (0 = unnamed), so its
// older x2 in the cache expires when the asset changes (S. 20.12).
// owned: the same pixels in a vector it may take (null = it copies them).
inline void (*g_queue)(bgfx::TextureHandle h, u32 gen, const void* rgba, std::vector<u8>* owned, u16 w, u16 hgt, u8 mode,
                       int prio, u64 src) = nullptr;
inline Slot* slot(u16 idx) {
    auto& s = slots();
    if (idx >= s.size()) s.resize(static_cast<usize>(idx) + 1);
    return &s[idx];
}
inline void reset(bgfx::TextureHandle h) {  // the texture under this handle is new or gone
    if (!bgfx::isValid(h)) return;
    Slot* s = slot(h.idx);
    ++s->gen;
    if (bgfx::isValid(s->up)) {
        bgfx::destroy(s->up);
        g_textureClassBytes -= s->bytes;
        s->up = BGFX_INVALID_HANDLE;
        s->bytes = 0;
    }
}
// A texture made with bgfx::createTexture2D directly (water, effect glows, GR2 models, S. 20.12): hand its pixels to
// the upscale. Its owner binds texup::resolve(h) and calls texup::reset(h) before bgfx::destroy(h).
inline void adopt(bgfx::TextureHandle h, const void* rgba, u16 w, u16 hgt, u8 mode, int prio = -1, u64 src = 0) {
    if (!bgfx::isValid(h)) return;
    reset(h);  // a new texture under this handle
    if (g_queue) g_queue(h, slot(h.idx)->gen, rgba, nullptr, w, hgt, mode, prio, src);
}
inline bgfx::TextureHandle resolve(bgfx::TextureHandle h) {
    if (!g_any || !bgfx::isValid(h)) return h;
    const auto& s = slots();
    return h.idx < s.size() && bgfx::isValid(s[h.idx].up) ? s[h.idx].up : h;
}
}  // namespace texup

class Texture {
public:
    Texture() = default;

    // `smooth` selects bilinear filtering (bgfx default) + edge clamp instead of
    // the crisp point sampling — used for sprites so upscaled pixels don't look
    // blocky. The caller must edge-bleed transparent texels first, else bilinear
    // pulls their RGB into opaque edges (a dark/magenta fringe).
    void create(u16 w, u16 h, const void* rgba8, bool smooth = false) { createFrom(w, h, rgba8, nullptr, smooth); }
    // The same for pixels the caller is done with: handed to bgfx, not copied.
    void create(u16 w, u16 h, std::vector<u8>&& rgba8, bool smooth = false) {
        if (rgba8.size() != static_cast<usize>(w) * h * 4) return destroy();
        createFrom(w, h, rgba8.data(), &rgba8, smooth);
    }
    void createFrom(u16 w, u16 h, const void* rgba8, std::vector<u8>* owned, bool smooth) {
        destroy();
        // Defensive: never hand bgfx a zero-sized/null texture or one past the GPU's max size --
        // bgfx asserts/aborts on bad args, which on a weak GPU or a corrupt asset reads to the
        // user as a hard crash / "disconnect" (S.: "не падать, если текстура не создалась"). On
        // any such case leave an INVALID handle; SpriteBatch already swaps in its white fallback,
        // so the worst outcome is a missing image, not a dead client.
        if (w == 0 || h == 0 || rgba8 == nullptr) {
            log::warn("Texture::create: skipped bad input {}x{} data={}", w, h, rgba8 ? "ok" : "null");
            return;  // handle_ stays BGFX_INVALID_HANDLE
        }
        const u32 maxSz = bgfx::getCaps()->limits.maxTextureSize;
        if (w > maxSz || h > maxSz) {
            log::warn("Texture::create: skipped {}x{}, exceeds GPU max texture size {}", w, h, maxSz);
            return;
        }
        prof::Scope ps(prof::Texture);
        prof::addBytes(prof::Texture, static_cast<u64>(w) * h * 4);
        meanGlow(static_cast<const u8*>(rgba8), w, h);
        const bgfx::Memory* mem = nullptr;
        if (owned) {
            auto* px = new std::vector<u8>(std::move(*owned));
            mem = bgfx::makeRef(px->data(), static_cast<u32>(px->size()),
                                [](void*, void* user) { deleteVector(static_cast<std::vector<u8>*>(user)); }, px);
        } else {
            mem = bgfx::copy(rgba8, static_cast<u32>(w) * h * 4);
        }
        u64 flags = BGFX_TEXTURE_NONE;
        if (smooth) flags |= BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;  // bilinear + clamp
        else flags |= BGFX_SAMPLER_POINT;
        handle_ = bgfx::createTexture2D(w, h, false, 1, bgfx::TextureFormat::RGBA8, flags, mem);
        if (!bgfx::isValid(handle_))  // GPU refused it (out of memory / unsupported) -> degrade, don't die
            log::warn("Texture::create: bgfx rejected a {}x{} texture (GPU out of memory?)", w, h);
        else
            bytes_ = static_cast<u32>(w) * h * 4, g_textureClassBytes += bytes_, texup::reset(handle_);
    }
    // create + queue its lazy neural x2 (effects, icons, UI art -- not generated / data textures): drawn in its
    // place once ready, same logical size (S. 20.12).
    // `prio`: its queue place (upscale::Prio), -1 = the rest (kPrioRest).
    // `x4`: x4 whatever the Upscale Size setting; `mips`: the result is mipmapped and anisotropic (seen far and slanted).
    void createUp(u16 w, u16 h, const void* rgba8, bool smooth = false, u64 src = 0, int prio = -1, bool x4 = false,
                  bool mips = false, std::vector<u8>* owned = nullptr) {
        create(w, h, rgba8, smooth);
        if (texup::g_queue && bgfx::isValid(handle_))
            texup::g_queue(handle_, texup::slot(handle_.idx)->gen, rgba8, owned, w, h,
                           static_cast<u8>((smooth ? texup::kClamp : texup::kPoint) | (x4 ? texup::kModeX4 : 0) |
                                           (mips ? texup::kModeMips : 0)),
                           prio, src);
    }

    // The same for pixels the caller is done with: the x2's queue takes the vector instead of copying it.
    void createUp(u16 w, u16 h, std::vector<u8>&& rgba8, bool smooth = false, u64 src = 0, int prio = -1) {
        if (rgba8.size() < static_cast<usize>(w) * h * 4) return destroy();
        createUp(w, h, rgba8.data(), smooth, src, prio, false, false, &rgba8);
    }

    // Create an EMPTY, updatable RGBA8 texture (no initial data). This matters on D3D11: a texture
    // created WITH initial pixels becomes D3D11_USAGE_IMMUTABLE, and update() (UpdateSubresource) is
    // then a no-op -- so a dynamically-filled atlas (the font glyph cache) must be created this way,
    // then filled via update(). Content is undefined until updated; the caller clears it first.
    void createDynamic(u16 w, u16 h, bool smooth = false) {
        destroy();
        if (w == 0 || h == 0) {
            log::warn("Texture::createDynamic: skipped bad size {}x{}", w, h);
            return;
        }
        const u32 maxSz = bgfx::getCaps()->limits.maxTextureSize;
        if (w > maxSz || h > maxSz) {
            log::warn("Texture::createDynamic: skipped {}x{}, exceeds GPU max {}", w, h, maxSz);
            return;
        }
        u64 flags = smooth ? (BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP) : BGFX_SAMPLER_POINT;
        handle_ = bgfx::createTexture2D(w, h, false, 1, bgfx::TextureFormat::RGBA8, flags, nullptr);
        if (!bgfx::isValid(handle_))
            log::warn("Texture::createDynamic: bgfx rejected a {}x{} texture", w, h);
        else
            bytes_ = static_cast<u32>(w) * h * 4, g_textureClassBytes += bytes_, texup::reset(handle_);
    }

    // Upload an RGBA8 sub-rect into an existing texture WITHOUT recreating the handle -- safe to call
    // mid-frame (bgfx defers the copy), so a SpriteBatch that already recorded this handle stays valid.
    // Used by the font's dynamic glyph atlas to add glyphs on demand. No-op on an invalid handle.
    void update(int x, int y, int w, int h, const void* rgba8) {
        if (!bgfx::isValid(handle_) || w <= 0 || h <= 0 || rgba8 == nullptr) return;
        const bgfx::Memory* mem = bgfx::copy(rgba8, static_cast<u32>(w) * static_cast<u32>(h) * 4);
        bgfx::updateTexture2D(handle_, 0, 0, static_cast<u16>(x), static_cast<u16>(y),
                              static_cast<u16>(w), static_cast<u16>(h), mem);
    }

    // 1x1 solid colour (RGBA, 0xAABBGGRR byte order in memory: r,g,b,a).
    void createSolid(u8 r, u8 g, u8 b, u8 a = 255) {
        const u8 px[4] = {r, g, b, a};
        create(1, 1, px);
    }

    // A block-compressed image (one level): `fmt` a bgfx format, `data` its blocks. Bilinear + clamp like create(smooth).
    void createCompressed(u16 w, u16 h, bgfx::TextureFormat::Enum fmt, const std::vector<u8>& data) {
        destroy();
        if (w == 0 || h == 0 || data.empty()) return;
        const u32 maxSz = bgfx::getCaps()->limits.maxTextureSize;
        if (w > maxSz || h > maxSz) return;
        handle_ = bgfx::createTexture2D(w, h, false, 1, fmt, BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
                                        bgfx::copy(data.data(), static_cast<u32>(data.size())));
        if (!bgfx::isValid(handle_)) return;
        bytes_ = static_cast<u32>(data.size());
        g_textureClassBytes += bytes_;
    }

    void destroy() {
        if (bgfx::isValid(handle_)) {
            texup::reset(handle_);
            bgfx::destroy(handle_);
            handle_ = BGFX_INVALID_HANDLE;
            g_textureClassBytes -= bytes_;
        }
        bytes_ = 0;
    }
    u32 bytes() const { return bytes_; }  // GPU bytes of this upload (RGBA8), 0 when invalid

    bgfx::TextureHandle handle() const { return texup::resolve(handle_); }  // its lazy x2 when that is in
    bool valid() const { return bgfx::isValid(handle_); }
    // The mean of its colours times their alpha, 0..1: how much and what light it gives when drawn glowing
    // (EffectLights). 0 for the textures made without plain pixels.
    const Vec3& glow() const { return glow_; }

private:
    void meanGlow(const u8* px, u32 w, u32 h) {
        const u32 nx = std::min(w, 16u), ny = std::min(h, 16u);
        u32 sum[3] = {0, 0, 0};
        for (u32 y = 0; y < ny; ++y)
            for (u32 x = 0; x < nx; ++x) {
                const u8* p = px + (static_cast<usize>((2 * y + 1) * h / (2 * ny)) * w + (2 * x + 1) * w / (2 * nx)) * 4;
                for (int c = 0; c < 3; ++c) sum[c] += static_cast<u32>(p[c]) * p[3];
            }
        const float k = 1.0f / (static_cast<float>(nx * ny) * 65025.0f);
        glow_ = {static_cast<float>(sum[0]) * k, static_cast<float>(sum[1]) * k, static_cast<float>(sum[2]) * k};
    }
    Vec3 glow_{0, 0, 0};
    bgfx::TextureHandle handle_ = BGFX_INVALID_HANDLE;
    u32 bytes_ = 0;
};

} // namespace uaro
