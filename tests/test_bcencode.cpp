// On-the-fly BC1/BC3 compression of map textures (S. 17.12: less RAM/VRAM without rebuilding the assets).
// A reference decoder here checks what the encoder writes.
#include <cmath>
#include <cstdlib>
#include <vector>

#include "core/BcEncode.hpp"
#include "bc7decomp.h"

#include "microtest.hpp"

using namespace uaro;

namespace {
void rgb565(u16 c, int out[3]) {
    const int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    out[0] = (r << 3) | (r >> 2);
    out[1] = (g << 2) | (g >> 4);
    out[2] = (b << 3) | (b >> 2);
}
// decode one colour block (BC1 rules when bc1, BC3's always-4-colour block otherwise) into 16 RGBA texels
void decodeColour(const u8* b, bool bc1, u8 out[64]) {
    const u16 c0 = static_cast<u16>(b[0] | (b[1] << 8)), c1 = static_cast<u16>(b[2] | (b[3] << 8));
    int p[4][4];
    rgb565(c0, p[0]);
    rgb565(c1, p[1]);
    p[0][3] = p[1][3] = 255;
    const bool four = !bc1 || c0 > c1;
    for (int k = 0; k < 3; ++k) {
        if (four) {
            p[2][k] = (2 * p[0][k] + p[1][k]) / 3;
            p[3][k] = (p[0][k] + 2 * p[1][k]) / 3;
        } else {
            p[2][k] = (p[0][k] + p[1][k]) / 2;
            p[3][k] = 0;
        }
    }
    p[2][3] = 255;
    p[3][3] = four ? 255 : 0;
    const u32 idx = static_cast<u32>(b[4] | (b[5] << 8) | (b[6] << 16) | (static_cast<u32>(b[7]) << 24));
    for (int i = 0; i < 16; ++i)
        for (int k = 0; k < 4; ++k) out[i * 4 + k] = static_cast<u8>(p[(idx >> (2 * i)) & 3][k]);
}
void decodeAlpha(const u8* b, u8 out[64]) {
    const int a0 = b[0], a1 = b[1];
    int pal[8] = {a0, a1};
    if (a0 > a1)
        for (int i = 2; i < 8; ++i) pal[i] = ((8 - i) * a0 + (i - 1) * a1) / 7;
    else {
        for (int i = 2; i < 6; ++i) pal[i] = ((6 - i) * a0 + (i - 1) * a1) / 5;
        pal[6] = 0;
        pal[7] = 255;
    }
    u64 bits = 0;
    for (int i = 0; i < 6; ++i) bits |= static_cast<u64>(b[2 + i]) << (8 * i);
    for (int i = 0; i < 16; ++i) out[i * 4 + 3] = static_cast<u8>(pal[(bits >> (3 * i)) & 7]);
}
std::vector<u8> gradient(u32 w, u32 h, bool alphaRamp) {
    std::vector<u8> px(static_cast<usize>(w) * h * 4);
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            u8* p = &px[(static_cast<usize>(y) * w + x) * 4];
            p[0] = static_cast<u8>(x * 255 / (w - 1));
            p[1] = static_cast<u8>(y * 255 / (h - 1));
            p[2] = static_cast<u8>(128 + 60 * std::sin(x * 0.3));
            p[3] = alphaRamp ? static_cast<u8>((x + y) * 255 / (w + h - 2)) : 255;
        }
    return px;
}
// the decoded level 0 against the source: mean absolute error per channel
double meanError(const std::vector<u8>& src, const std::vector<u8>& enc, u32 w, u32 h, bc::Format f, int channel) {
    const usize bs = f == bc::Format::BC1 ? 8 : 16;
    double sum = 0;
    for (u32 by = 0; by < h / 4; ++by)
        for (u32 bx = 0; bx < w / 4; ++bx) {
            const u8* blk = &enc[(static_cast<usize>(by) * (w / 4) + bx) * bs];
            u8 out[64];
            if (f == bc::Format::BC1) decodeColour(blk, true, out);
            else {
                decodeColour(blk + 8, false, out);
                decodeAlpha(blk, out);
            }
            for (int i = 0; i < 16; ++i) {
                const u32 x = bx * 4 + i % 4, y = by * 4 + i / 4;
                sum += std::abs(int(out[i * 4 + channel]) - int(src[(static_cast<usize>(y) * w + x) * 4 + channel]));
            }
        }
    return sum / (static_cast<double>(w) * h);
}
}  // namespace

TEST_CASE(bc_chain_size_counts_every_mip_in_blocks) {
    // 8x8: mips 8,4,2,1 -> 4 + 1 + 1 + 1 blocks
    CHECK_EQ(bc::chainBytes(8, 8, bc::Format::BC1), 7u * 8u);
    CHECK_EQ(bc::chainBytes(8, 8, bc::Format::BC3), 7u * 16u);
    CHECK_EQ(bc::chainBytes(16, 4, bc::Format::BC1), (4u + 2u + 1u + 1u + 1u) * 8u);  // 16x4 8x2 4x1 2x1 1x1
}

TEST_CASE(bc_pick_format_by_alpha) {
    std::vector<u8> px = gradient(8, 8, false);
    CHECK(bc::pickFormat(px.data(), 64) == bc::Format::BC1);
    px[3] = 0;  // a cut-out texel: BC1's transparent colour
    CHECK(bc::pickFormat(px.data(), 64) == bc::Format::BC1);
    px[7] = 200;  // a visible half-transparent texel needs real alpha
    CHECK(bc::pickFormat(px.data(), 64) == bc::Format::BC3);
}

TEST_CASE(bc1_encodes_a_gradient_closely) {
    const u32 w = 64, h = 64;
    const std::vector<u8> src = gradient(w, h, false);
    const std::vector<u8> enc = bc::encodeChain(src, w, h, bc::Format::BC1);  // one level is enough here
    CHECK(enc.size() >= static_cast<usize>(w / 4) * (h / 4) * 8);
    for (int c = 0; c < 3; ++c) CHECK(meanError(src, enc, w, h, bc::Format::BC1, c) < 4.0);
}

TEST_CASE(bc1_keeps_cutout_texels_transparent) {
    const u32 w = 8, h = 8;
    std::vector<u8> src = gradient(w, h, false);
    for (u32 i = 0; i < w * h; i += 3) src[i * 4 + 3] = 0;
    const std::vector<u8> enc = bc::encodeChain(src, w, h, bc::Format::BC1);
    for (u32 by = 0; by < 2; ++by)
        for (u32 bx = 0; bx < 2; ++bx) {
            u8 out[64];
            decodeColour(&enc[(by * 2 + bx) * 8], true, out);
            for (int i = 0; i < 16; ++i) {
                const u32 x = bx * 4 + i % 4, y = by * 4 + i / 4;
                CHECK_EQ(out[i * 4 + 3] >= 128, src[(y * w + x) * 4 + 3] >= 128);
            }
        }
}

TEST_CASE(bc3_encodes_alpha_closely) {
    const u32 w = 64, h = 64;  // the same steepness as the BC1 case (a 32 ramp moves 8 a texel in two directions)
    const std::vector<u8> src = gradient(w, h, true);
    const std::vector<u8> enc = bc::encodeChain(src, w, h, bc::Format::BC3);
    CHECK(meanError(src, enc, w, h, bc::Format::BC3, 3) < 3.0);
    for (int c = 0; c < 3; ++c) CHECK(meanError(src, enc, w, h, bc::Format::BC3, c) < 4.0);
}

TEST_CASE(bc_encode_chain_takes_the_rgba_mip_chain) {
    // an RGBA chain 8x8 + 4x4 + 2x2 + 1x1 in, the BC chain of the same levels out
    std::vector<u8> chain(static_cast<usize>(64 + 16 + 4 + 1) * 4, 255);
    CHECK_EQ(bc::encodeChain(chain, 8, 8, bc::Format::BC1).size(), bc::chainBytes(8, 8, bc::Format::BC1));
    CHECK_EQ(bc::encodeChain(chain, 8, 8, bc::Format::BC3).size(), bc::chainBytes(8, 8, bc::Format::BC3));
}

TEST_CASE(bc7_encodes_colour_and_alpha_closely) {
    // the lazy upscale's sprites / UI (S. 20.12): near-lossless, alpha included; 30x18 = partial edge blocks
    for (const auto [w, h] : {std::pair<u32, u32>{64, 64}, std::pair<u32, u32>{30, 18}}) {
        const std::vector<u8> src = gradient(w, h, true);
        const std::vector<u8> enc = bc::encodeChain(src, w, h, bc::Format::BC7);
        const u32 bw = (w + 3) / 4, bh = (h + 3) / 4;
        CHECK_EQ(enc.size(), static_cast<usize>(bw) * bh * 16);
        double err[4] = {0, 0, 0, 0};
        for (u32 by = 0; by < bh; ++by)
            for (u32 bx = 0; bx < bw; ++bx) {
                bc7decomp::color_rgba px[16];
                CHECK(bc7decomp::unpack_bc7(&enc[(static_cast<usize>(by) * bw + bx) * 16], px));
                for (u32 i = 0; i < 16; ++i) {
                    const u32 x = bx * 4 + i % 4, y = by * 4 + i / 4;
                    if (x >= w || y >= h) continue;
                    for (int c = 0; c < 4; ++c)
                        err[c] += std::abs(static_cast<int>(px[i].m_comps[c]) - src[(static_cast<usize>(y) * w + x) * 4 + c]);
                }
            }
        // a worst case (four channels ramping apart, 30x18 at ~9 levels a texel): measured 1.3-3.4
        for (double e : err) CHECK(e / (static_cast<double>(w) * h) < 3.5);
    }
}

TEST_CASE(bc7_chain_size_is_bc3s) {
    std::vector<u8> chain(static_cast<usize>(64 + 16 + 4 + 1) * 4, 200);
    CHECK_EQ(bc::encodeChain(chain, 8, 8, bc::Format::BC7).size(), bc::chainBytes(8, 8, bc::Format::BC3));
}
