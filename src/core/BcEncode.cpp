#include "core/BcEncode.hpp"
#include "core/simd/Kernels.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace uaro::bc {

Format pickFormat(const u8* rgba, usize pixels) {
    for (usize i = 0; i < pixels; ++i) {
        const u8 a = rgba[i * 4 + 3];
        if (a >= 128 && a < 255) return Format::BC3;
    }
    return Format::BC1;
}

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
        kern::kernels().bcEncodeLevel(chain.data() + off, w, h, static_cast<int>(f), out.data() + at);
        off += levelBytes;
        if (w <= 1 && h <= 1) break;
        w = std::max<u32>(1, w >> 1);
        h = std::max<u32>(1, h >> 1);
    }
    return out;
}

}  // namespace uaro::bc
