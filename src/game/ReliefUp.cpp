#include "game/ReliefUp.hpp"

#include <algorithm>
#include <bimg/bimg.h>
#include <bx/allocator.h>

#include "core/simd/Kernels.hpp"
#include "formats/ImageIO.hpp"
#include "render/TexCompress.hpp"

namespace uaro {

namespace {
std::vector<u8> mipChain(const std::vector<u8>& rgba, u32 w, u32 h) {  // 2 x 2 box, as the plain reliefs'
    std::vector<u8> out(rgba), prev(rgba);
    while (w > 1 || h > 1) {
        const u32 nw = std::max(1u, w >> 1), nh = std::max(1u, h >> 1);
        std::vector<u8> cur(static_cast<usize>(nw) * nh * 4);
        kern::kernels().mipDown(prev.data(), w, h, cur.data(), nw, nh);
        out.insert(out.end(), cur.begin(), cur.end());
        prev.swap(cur);
        w = nw, h = nh;
    }
    return out;
}
}  // namespace

bool hasAuthoredNormal(const Vfs& vfs, const std::string& name) {
    const std::string np = normalMapPath("data/texture/" + name);  // ..._n.png
    return (np.size() > 4 && vfs.existsQuiet(np.substr(0, np.size() - 4) + ".webp")) || vfs.existsQuiet(np);
}

Image upscaledPixels(const texcache::Entry& e, u32 maxDim) {
    Image out;
    const usize whole = static_cast<usize>(e.w) * e.h * 4;
    if (whole == 0) return out;
    if (e.rgba.size() == whole) {
        out.width = e.w, out.height = e.h;
        out.rgba = e.rgba;
        return out;
    }
    const auto fmt = static_cast<bc::Format>(e.fmt);
    const auto levelBytes = [fmt](u32 w, u32 h) {
        if (fmt == bc::Format::RGBA8) return static_cast<usize>(w) * h * 4;
        return static_cast<usize>((w + 3) / 4) * ((h + 3) / 4) * (fmt == bc::Format::BC1 ? 8 : 16);
    };
    u32 w = e.w, h = e.h;
    usize at = 0;
    while (std::max(w, h) > maxDim && std::min(w, h) > 4) {  // down the mips there are
        const u32 nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
        if (at + levelBytes(w, h) + levelBytes(nw, nh) > e.chain.size()) break;
        at += levelBytes(w, h);
        w = nw, h = nh;
    }
    if (at + levelBytes(w, h) > e.chain.size()) return out;
    const u8* src = e.chain.data() + at;
    out.width = w, out.height = h;
    out.rgba.resize(static_cast<usize>(w) * h * 4);
    if (fmt == bc::Format::RGBA8) {
        std::copy_n(src, out.rgba.size(), out.rgba.begin());
        return out;
    }
    const bimg::TextureFormat::Enum f = fmt == bc::Format::BC1   ? bimg::TextureFormat::BC1
                                        : fmt == bc::Format::BC3 ? bimg::TextureFormat::BC3
                                        : fmt == bc::Format::BC7 ? bimg::TextureFormat::BC7
                                                                 : bimg::TextureFormat::Unknown;
    if (f == bimg::TextureFormat::Unknown || (w & 3) != 0 || (h & 3) != 0) return Image{};
    bx::DefaultAllocator alloc;
    bimg::imageDecodeToRgba8(&alloc, out.rgba.data(), src, w, h, w * 4, f);
    return out;
}

static texcache::Entry reliefOf(const Image& img, u32 maxDim, bool model) {
    texcache::Entry n;
    const Image r = reliefMap(img, maxDim, model);
    if (!r.valid() || r.width > 0xffff || r.height > 0xffff) return n;
    n.w = static_cast<u16>(r.width);
    n.h = static_cast<u16>(r.height);
    n.chain = mipChain(r.rgba, r.width, r.height);
    compressMipChain(n.chain, n.w, n.h, n.fmt);
    return n;
}

texcache::Entry mapReliefOf(const texcache::Entry& up) { return reliefOf(upscaledPixels(up, kReliefDimUp), kReliefDimUp, false); }
texcache::Entry modelReliefOf(const texcache::Entry& up) { return reliefOf(upscaledPixels(up, kReliefDimUp), kReliefDimUp, true); }
texcache::Entry modelRelief(const Image& img, u32 maxDim) { return reliefOf(img, maxDim, true); }

texcache::Entry spriteReliefOf(const texcache::Entry& up, u8 blockFormat) {
    texcache::Entry n;
    Image r = spriteRelief(upscaledPixels(up, 0xffff));
    if (!r.valid() || r.width > 0xffff || r.height > 0xffff) return n;
    n.w = static_cast<u16>(r.width);
    n.h = static_cast<u16>(r.height);
    if (blockFormat != 0 && (r.width & 3) == 0 && (r.height & 3) == 0) {
        n.chain = bc::encodeChain(r.rgba, r.width, r.height, static_cast<bc::Format>(blockFormat));
        n.fmt = blockFormat;
    } else {
        n.rgba = std::move(r.rgba);
    }
    return n;
}

}  // namespace uaro
