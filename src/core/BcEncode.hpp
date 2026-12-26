#pragma once
// On-the-fly BC1 / BC3 (DXT1 / DXT5) compression of map textures (S. 17.12: "без пересборки ассетов ... более
// компактный формат для работы с видеокартой ... конвертировать на лету"). BC1 is 1/8 of RGBA8, BC3 1/4; the
// mip chains wait for their upload and sit in video memory that much smaller. Pure CPU, no GPU calls: the map
// prepare runs it on its worker threads.
#include <vector>

#include "core/Types.hpp"

namespace uaro::bc {

// BC7 (S. 20.12): the lazy upscale's sprites / effects / UI, near-lossless at BC3's size (third_party/bc7enc).
enum class Format : u8 { RGBA8 = 0, BC1 = 1, BC3 = 3, BC7 = 7 };

// BC1 when every texel is opaque or a cut-out (alpha < 128, which the shaders discard); BC3 when some texel is
// visibly half-transparent (alpha 128..254) and needs its real alpha.
Format pickFormat(const u8* rgba, usize pixels);
// Bytes of the whole mip chain (down to 1x1) in 4x4 blocks: 8 a block for BC1, 16 for BC3 / BC7.
usize chainBytes(u32 w, u32 h, Format f);
// A tightly packed RGBA8 mip chain (level 0 w x h, each next one half, down to 1x1) in, the same levels as BC
// blocks out. Only level 0 is required: missing levels are left out. w and h should be multiples of 4.
std::vector<u8> encodeChain(const std::vector<u8>& rgbaChain, u32 w, u32 h, Format f);

// No clear texel in level 0 of a compressed chain: BC1 only (pickFormat gives it to the solid and to the hard cut-outs, where
// a clear texel is index 3 of a block with c0 <= c1); false for the other formats.
bool solid(const std::vector<u8>& chain, u32 w, u32 h, Format f);

}  // namespace uaro::bc
