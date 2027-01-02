#pragma once
#include <algorithm>
#include <vector>

#include "core/PrepStats.hpp"
#include "core/simd/Kernels.hpp"

namespace uaro {

// A picture with its mips (2x2 box filter) behind it, RGBA8, tightly packed: trilinear + anisotropic filtering instead of
// shimmering at distance (S.: trilinear on the map). Each level is made in its place, from the one before it.
inline std::vector<u8> mipChain(const std::vector<u8>& rgba, u32 w, u32 h) {
    prepstat::Timer pt(prepstat::Mips);
    const auto half = [](u32 v) { return std::max<u32>(1, v >> 1); };
    const auto bytes = [](u32 a, u32 b) { return static_cast<usize>(a) * b * 4; };
    usize all = rgba.size();
    for (u32 a = w, b = h; a > 1 || b > 1;) a = half(a), b = half(b), all += bytes(a, b);
    std::vector<u8> out;
    out.reserve(all);
    out = rgba;
    out.resize(all);
    usize from = 0, to = rgba.size();
    while (w > 1 || h > 1) {
        const u32 nw = half(w), nh = half(h);
        kern::kernels().mipDown(out.data() + from, w, h, out.data() + to, nw, nh);  // AVX2 when the CPU has it
        from = to;
        to += bytes(nw, nh);
        w = nw, h = nh;
    }
    return out;
}

}  // namespace uaro
