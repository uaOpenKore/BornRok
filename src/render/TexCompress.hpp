#pragma once
// The map texture compression step (S. 17.12) between the RGBA8 mip chain the prepare builds and its upload:
// BC1 (opaque / cut-out) or BC7 / BC3 (half-transparent texels) when g_texCompress is on, else untouched.
#include <bgfx/bgfx.h>

#include <vector>

#include "core/BcEncode.hpp"
#include "core/FrameProf.hpp"
#include "core/PrepStats.hpp"
#include "core/thread/FreeLater.hpp"
#include "render/SamplerFilter.hpp"

namespace uaro {

// Compress `chain` (a full RGBA8 mip chain of a w x h texture) in place; `fmt` gets the bc::Format it is in now.
// Left as RGBA8 when compression is off or the size is no multiple of 4 (D3D wants whole blocks at level 0).
inline void compressMipChain(std::vector<u8>& chain, u32 w, u32 h, u8& fmt) {
    prepstat::Timer pt(prepstat::Bc);
    fmt = static_cast<u8>(bc::Format::RGBA8);
    if (!g_texCompress || w < 4 || h < 4 || (w & 3) != 0 || (h & 3) != 0) return;
    if (chain.size() < static_cast<usize>(w) * h * 4) return;
    bc::Format f = bc::pickFormat(chain.data(), static_cast<usize>(w) * h);
    // the half-transparent ones in BC7 when the GPU takes it, BC3 the fallback; BC1 (half the size) stays for the rest
    // (S. 21.12 «BC7 использовать если видеокарта может, BC3 как резерв... BC1 можно оставить»)
    if (f == bc::Format::BC3 && g_texBc7.load()) f = bc::Format::BC7;
    std::vector<u8> out = bc::encodeChain(chain, w, h, f);
    if (out.size() != bc::chainBytes(w, h, f)) return;  // a chain without all its levels: keep it as it is
    chain.swap(out);
    fmt = static_cast<u8>(f);
}

// The bytes handed to bgfx without a copy (S. 17.12 log: one 4096^2 relief map's bgfx::copy -- 89 MB -- froze the game
// thread 200-260 ms): bgfx frees them when the upload is done (on its render thread).
inline const bgfx::Memory* takeMemory(std::vector<u8>&& v) {
    prof::countUpload(v.size());
    auto* owned = new std::vector<u8>(std::move(v));
    return bgfx::makeRef(
        owned->data(), static_cast<u32>(owned->size()),
        [](void*, void* user) { deleteVector(static_cast<std::vector<u8>*>(user)); }, owned);
}

inline bgfx::TextureFormat::Enum texFormatOf(u8 fmt) {
    switch (static_cast<bc::Format>(fmt)) {
        case bc::Format::BC1: return bgfx::TextureFormat::BC1;
        case bc::Format::BC3: return bgfx::TextureFormat::BC3;
        case bc::Format::BC7: return bgfx::TextureFormat::BC7;
        default: return bgfx::TextureFormat::RGBA8;
    }
}

}  // namespace uaro
