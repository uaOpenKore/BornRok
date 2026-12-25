#include "game/UpscaleTex.hpp"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <string>
#include <vector>

#include "core/BcEncode.hpp"
#include "render/TexCompress.hpp"
#include "render/TexStream.hpp"
#include "render/Texture.hpp"
#include "resource/TexDiskCache.hpp"
#include "upscale/Upscaler.hpp"

namespace uaro::upscaletex {
namespace {
constexpr usize kUploadsPerFrame = 6;
constexpr usize kUploadBytesPerFrame = 8u << 20;
// A result going up in pieces, a few MB a frame (S. 25.12 log: the x4 of a 2048^2 effect texture is 64 MB, and in one
// upload it held the frame 37-43 ms). It takes its texture's place once it is whole.
struct Going {
    TexStream tex;
    u16 idx = 0;
    u32 gen = 0;
    u32 bytes = 0;
};
std::deque<Going> g_going;
constexpr u64 kStreamBytesPerFrame = 4u << 20;

// Every mip level, tightly packed (2x2 box, alpha-weighted colour so a clear texel's colour does not bleed in).
std::vector<u8> mipChain(const std::vector<u8>& rgba0, u32 w, u32 h) {
    std::vector<u8> out(rgba0);
    std::vector<u8> cur(rgba0);
    while (w > 1 || h > 1) {
        const u32 nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
        std::vector<u8> nxt(static_cast<usize>(nw) * nh * 4);
        for (u32 y = 0; y < nh; ++y)
            for (u32 x = 0; x < nw; ++x) {
                u32 a = 0, c[3] = {0, 0, 0};
                for (u32 dy = 0; dy < 2; ++dy)
                    for (u32 dx = 0; dx < 2; ++dx) {
                        const u32 sx = std::min(w - 1, x * 2 + dx), sy = std::min(h - 1, y * 2 + dy);
                        const u8* p = &cur[(static_cast<usize>(sy) * w + sx) * 4];
                        a += p[3];
                        for (int k = 0; k < 3; ++k) c[k] += p[k] * p[3];
                    }
                u8* q = &nxt[(static_cast<usize>(y) * nw + x) * 4];
                for (int k = 0; k < 3; ++k) q[k] = static_cast<u8>(a ? c[k] / a : 0);
                q[3] = static_cast<u8>(a / 4);
            }
        out.insert(out.end(), nxt.begin(), nxt.end());
        cur.swap(nxt);
        w = nw, h = nh;
    }
    return out;
}

void queue(bgfx::TextureHandle h, u32 gen, const void* rgba, std::vector<u8>* owned, u16 w, u16 hgt, u8 mode, int prio,
           u64 src) {
    // too small to gain anything (1x1 placeholders, tiny glyph-like bits)
    if (w < 8 || hgt < 8 || static_cast<u32>(w) * hgt < 256) return;
    const bgfx::Caps* caps = bgfx::getCaps();
    const u32 maxDim = caps ? caps->limits.maxTextureSize : 4096;
    const bool x4 = (mode & texup::kModeX4) != 0;
    const int factor = x4 ? 4 : upscale::scale();
    if (static_cast<u32>(std::max(w, hgt)) * factor > maxDim) return;
    auto& svc = upscale::Service::get();
    if (!svc.enabled()) return;
    const usize n = static_cast<usize>(w) * hgt * 4;
    const u8* px = static_cast<const u8*>(rgba);
    upscale::Job j;
    j.group = upscale::kUi;
    j.tag = std::to_string(h.idx) + ":" + std::to_string(gen) + ":" + std::to_string(mode);
    const u32 mk = x4 ? (upscale::kModelVersion | 0x40u) : upscale::modelKey();
    const u8 bcf = (w % 2) == 0 && (hgt % 2) == 0 ? upscale::g_upFmt.load() : u8(0);  // x2 / x4: whole 4x4 blocks
    const bool bc7 = bcf != 0;
    const bool mips = (mode & texup::kModeMips) != 0;
    j.keyKind = 'T';  // the key itself: on the cache thread
    j.keyVariant = w | (u64(hgt) << 16) | (u64(mk) << 40) | (u64(bcf) << 56);
    if (x4) j.scale = 4;
    if (bc7)
        j.finish = [mips, bcf](texcache::Entry& e) {  // on the upscale thread, before it is kept
            if (e.rgba.empty() || (e.w % 4) != 0 || (e.h % 4) != 0) return;
            const std::vector<u8> src = mips ? mipChain(e.rgba, e.w, e.h) : e.rgba;
            e.chain = bc::encodeChain(src, e.w, e.h, static_cast<bc::Format>(bcf));
            e.fmt = bcf;
            e.rgba.clear();
        };
    if (owned && owned->size() == n) j.rgba = std::move(*owned);
    else j.rgba.assign(px, px + n);
    j.w = w;
    j.h = hgt;
    j.src = src;
    j.prio = prio >= 0 ? prio : upscale::kPrioRest;  // default: the rest, after the neighbour maps (S. 21.12)
    svc.push(std::move(j));
}
}  // namespace

void setEnabled(bool on) {
    texup::g_queue = on ? &queue : nullptr;
    if (!on) {
        upscale::Service::get().dropGroup(upscale::kUi);
        g_going.clear();
    }
}

void pump() {
    if (!texup::g_queue) return;
    static std::vector<upscale::Done> done;
    done.clear();
    if (g_going.empty())  // the last ones are up
        upscale::Service::get().takeDone(upscale::kUi, done, kUploadsPerFrame, {}, kUploadBytesPerFrame);
    for (upscale::Done& d : done) {
        unsigned idx = 0, gen = 0, mode = 0;
        if (std::sscanf(d.tag.c_str(), "%u:%u:%u", &idx, &gen, &mode) != 3 || idx > 0xffff) continue;
        const bool mips = (mode & texup::kModeMips) != 0;
        mode &= ~static_cast<unsigned>(texup::kModeX4 | texup::kModeMips);
        texup::Slot* s = texup::slot(static_cast<u16>(idx));
        if (s->gen != gen) continue;  // that texture is gone (or its handle holds another one now)
        const usize n = static_cast<usize>(d.e.w) * d.e.h * 4;
        const bool isBc7 = (d.e.fmt == static_cast<u8>(bc::Format::BC7) || d.e.fmt == static_cast<u8>(bc::Format::BC3)) &&
                           !d.e.chain.empty();  // BC7, or BC3 on a GPU without it
        if (d.e.w == 0 || d.e.h == 0 || (!isBc7 && d.e.rgba.size() != n)) continue;
        const u64 flags = mode == texup::kClamp       ? (BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP)
                          : mode == texup::kWrap      ? BGFX_SAMPLER_NONE
                          : mode == texup::kWrapAniso ? (BGFX_SAMPLER_MIN_ANISOTROPIC | BGFX_SAMPLER_MAG_ANISOTROPIC)
                                                      : BGFX_SAMPLER_POINT;
        Going g;
        g.idx = static_cast<u16>(idx);
        g.gen = gen;
        if (isBc7) {  // kept as BC7 (with its mips when asked): uploaded as it is
            const bool hasMips = d.e.chain.size() == bc::chainBytes(d.e.w, d.e.h, static_cast<bc::Format>(d.e.fmt));
            if (!hasMips && d.e.chain.size() != static_cast<usize>(d.e.w / 4) * (d.e.h / 4) * 16) continue;
            const u64 f = hasMips ? (BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_MIN_ANISOTROPIC |
                                     BGFX_SAMPLER_MAG_ANISOTROPIC)
                                  : flags;
            g.bytes = static_cast<u32>(d.e.chain.size());
            g.tex.begin(static_cast<u16>(d.e.w), static_cast<u16>(d.e.h), hasMips, d.e.fmt, f, std::move(d.e.chain));
        } else if (mips) {  // emblems on castle flags (S. 20.12 «сглаживание»): smooth far off and at a slant
            std::vector<u8> chain = mipChain(d.e.rgba, d.e.w, d.e.h);
            g.bytes = static_cast<u32>(n);
            g.tex.begin(static_cast<u16>(d.e.w), static_cast<u16>(d.e.h), true, static_cast<u8>(bc::Format::RGBA8),
                        BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_MIN_ANISOTROPIC |
                            BGFX_SAMPLER_MAG_ANISOTROPIC,
                        std::move(chain));
        } else {
            g.bytes = static_cast<u32>(n);
            g.tex.begin(static_cast<u16>(d.e.w), static_cast<u16>(d.e.h), false, static_cast<u8>(bc::Format::RGBA8), flags,
                        std::move(d.e.rgba));
        }
        g_going.push_back(std::move(g));
    }
    u64 budget = kStreamBytesPerFrame;
    while (budget > 0 && !g_going.empty()) {
        Going& g = g_going.front();
        texup::Slot* s = texup::slot(g.idx);
        if (s->gen != g.gen) {  // its texture went meanwhile
            g_going.pop_front();
            continue;
        }
        if (!g.tex.step(budget)) break;
        const bgfx::TextureHandle up = g.tex.take();
        const u32 upBytes = g.bytes;
        g_going.pop_front();
        if (!bgfx::isValid(up)) continue;  // refused: the original stays
        if (bgfx::isValid(s->up)) {
            bgfx::destroy(s->up);
            g_textureClassBytes -= s->bytes;
        }
        s->up = up;
        s->bytes = upBytes;
        g_textureClassBytes += s->bytes;
        texup::g_any = true;
    }
}

}  // namespace uaro::upscaletex
