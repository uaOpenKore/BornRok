#include "core/BcEncode.hpp"
#include "core/simd/Kernels.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

#include "bc7enc.h"  // third_party/bc7enc (Rich Geldreich, MIT / public domain)

namespace uaro::bc {

Format pickFormat(const u8* rgba, usize pixels) {
    for (usize i = 0; i < pixels; ++i) {
        const u8 a = rgba[i * 4 + 3];
        if (a >= 128 && a < 255) return Format::BC3;
    }
    return Format::BC1;
}

namespace {
// One level as BC7 blocks; a partial block at the right / bottom edge repeats the last texels.
void bc7EncodeLevel(const u8* rgba, u32 w, u32 h, u8* out) {
    static std::once_flag once;
    std::call_once(once, [] { bc7enc_compress_block_init(); });
    bc7enc_compress_block_params p;
    bc7enc_compress_block_params_init(&p);
    bc7enc_compress_block_params_init_linear_weights(&p);  // sprites / UI: alpha and colour alike, no perceptual bias
    // uber 0, 16 partitions, the mode 1/7 filterbank: 1.8-2.3x faster than uber 1 / 64 partitions for 0.4-0.5 dB PSNR
    // (bench 21.12, 512x512 cut-out: 151 -> 65 ms smooth, 163 -> 90 ms noisy; 39.6 -> 39.1 dB). The BC7 of new maps'
    // model textures was most of their background prepare: 169 s of thread time a session (S. 21.12 «оптимизация»)
    p.m_uber_level = 0;
    p.m_max_partitions = 16;
    p.m_mode17_partition_estimation_filterbank = true;
    const u32 bw = std::max<u32>(1, (w + 3) / 4), bh = std::max<u32>(1, (h + 3) / 4);
    u8 blk[64];
    for (u32 by = 0; by < bh; ++by)
        for (u32 bx = 0; bx < bw; ++bx) {
            for (u32 y = 0; y < 4; ++y)
                for (u32 x = 0; x < 4; ++x) {
                    const u32 sx = std::min(w - 1, bx * 4 + x), sy = std::min(h - 1, by * 4 + y);
                    std::memcpy(blk + (y * 4 + x) * 4, rgba + (static_cast<usize>(sy) * w + sx) * 4, 4);
                }
            bc7enc_compress_block(out + (static_cast<usize>(by) * bw + bx) * 16, blk, &p);
        }
}
}  // namespace

usize chainBytes(u32 w, u32 h, Format f) {
    const usize bs = f == Format::BC1 ? 8 : 16;
    usize total = 0;
    for (;;) {
        total += static_cast<usize>(std::max<u32>(1, (w + 3) / 4)) * std::max<u32>(1, (h + 3) / 4) * bs;
        if (w <= 1 && h <= 1) break;
        w = std::max<u32>(1, w >> 1);
        h = std::max<u32>(1, h >> 1);
    }
    return total;
}

std::vector<u8> encodeChain(const std::vector<u8>& chain, u32 w, u32 h, Format f) {
    std::vector<u8> out;
    if (f == Format::RGBA8 || w == 0 || h == 0) return out;
    out.reserve(chainBytes(w, h, f));
    const usize bs = f == Format::BC1 ? 8 : 16;
    usize off = 0;
    for (;;) {
        const usize levelBytes = static_cast<usize>(w) * h * 4;
        if (off + levelBytes > chain.size()) break;  // the levels it has
        const usize blocks = static_cast<usize>(std::max<u32>(1, (w + 3) / 4)) * std::max<u32>(1, (h + 3) / 4);
        const usize at = out.size();
        out.resize(at + blocks * bs);
        if (f == Format::BC7) bc7EncodeLevel(chain.data() + off, w, h, out.data() + at);
        else kern::kernels().bcEncodeLevel(chain.data() + off, w, h, static_cast<int>(f), out.data() + at);
        off += levelBytes;
        if (w <= 1 && h <= 1) break;
        w = std::max<u32>(1, w >> 1);
        h = std::max<u32>(1, h >> 1);
    }
    return out;
}

bool solid(const std::vector<u8>& chain, u32 w, u32 h, Format f) {
    if (f != Format::BC1) return false;
    const usize blocks = static_cast<usize>((w + 3) / 4) * ((h + 3) / 4);
    if (blocks == 0 || chain.size() < blocks * 8) return false;
    for (usize i = 0; i < blocks; ++i) {
        const u8* const b = chain.data() + i * 8;
        if ((b[0] | b[1] << 8) > (b[2] | b[3] << 8)) continue;  // four colours, none clear
        u32 idx = 0;
        std::memcpy(&idx, b + 4, 4);
        if ((idx & (idx >> 1) & 0x55555555u) != 0) return false;
    }
    return true;
}

}  // namespace uaro::bc
