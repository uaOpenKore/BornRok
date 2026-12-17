#pragma once
// The map texture compression step (S. 17.12) between the RGBA8 mip chain the prepare builds and its upload:
// BC1 (opaque / cut-out) or BC3 (half-transparent texels) when g_texCompress is on, else untouched.
#include <bgfx/bgfx.h>

#include <vector>

#include "core/BcEncode.hpp"
#include "core/PrepStats.hpp"
#include "render/SamplerFilter.hpp"

namespace uaro {

// Compress `chain` (a full RGBA8 mip chain of a w x h texture) in place; `fmt` gets the bc::Format it is in now.
// Left as RGBA8 when compression is off or the size is no multiple of 4 (D3D wants whole blocks at level 0).
inline void compressMipChain(std::vector<u8>& chain, u32 w, u32 h, u8& fmt) {
    prepstat::Timer pt(prepstat::Bc);
    fmt = static_cast<u8>(bc::Format::RGBA8);
    if (!g_texCompress || w < 4 || h < 4 || (w & 3) != 0 || (h & 3) != 0) return;
    if (chain.size() < static_cast<usize>(w) * h * 4) return;
    const bc::Format f = bc::pickFormat(chain.data(), static_cast<usize>(w) * h);
    std::vector<u8> out = bc::encodeChain(chain, w, h, f);
    if (out.size() != bc::chainBytes(w, h, f)) return;  // a chain without all its levels: keep it as it is
    chain.swap(out);
    fmt = static_cast<u8>(f);
}

inline bgfx::TextureFormat::Enum texFormatOf(u8 fmt) {
    switch (static_cast<bc::Format>(fmt)) {
        case bc::Format::BC1: return bgfx::TextureFormat::BC1;
        case bc::Format::BC3: return bgfx::TextureFormat::BC3;
        default: return bgfx::TextureFormat::RGBA8;
    }
}

}  // namespace uaro
