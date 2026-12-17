// The CPU kernels built twice into one exe (S. 17.12: one BornRok.exe for old and new CPUs): the AVX2 build must give
// the same bytes as the baseline one, and the baseline the same mips as the box filter it replaced.
#include <algorithm>
#include <cstdlib>
#include <vector>

#include "core/simd/Kernels.hpp"

#include "microtest.hpp"

using namespace uaro;

namespace {
std::vector<u8> noise(u32 w, u32 h, unsigned seed, bool halfAlpha) {
    std::vector<u8> px(static_cast<usize>(w) * h * 4);
    std::srand(seed);
    for (usize i = 0; i < px.size(); ++i) px[i] = static_cast<u8>(std::rand() & 255);
    if (!halfAlpha)
        for (usize i = 3; i < px.size(); i += 4) px[i] = px[i] < 64 ? 0 : 255;
    return px;
}
}  // namespace

TEST_CASE(kernels_mipdown_is_the_box_filter) {
    const u32 pw = 7, ph = 5, nw = 3, nh = 2;  // odd sizes: the edge texel repeats
    const std::vector<u8> src = noise(pw, ph, 3, true);
    std::vector<u8> got(static_cast<usize>(nw) * nh * 4);
    kern::baseTable().mipDown(src.data(), pw, ph, got.data(), nw, nh);
    for (u32 y = 0; y < nh; ++y)
        for (u32 x = 0; x < nw; ++x)
            for (int c = 0; c < 4; ++c) {
                const u32 x0 = std::min(pw - 1, x * 2), x1 = std::min(pw - 1, x * 2 + 1);
                const u32 y0 = std::min(ph - 1, y * 2), y1 = std::min(ph - 1, y * 2 + 1);
                const u32 s = src[(y0 * pw + x0) * 4 + c] + src[(y0 * pw + x1) * 4 + c] + src[(y1 * pw + x0) * 4 + c] +
                              src[(y1 * pw + x1) * 4 + c];
                CHECK(got[(y * nw + x) * 4 + c] == s / 4);
            }
}

TEST_CASE(kernels_avx2_build_matches_the_baseline) {
    const kern::Table* a = kern::avx2Table();
    if (!a || !kern::cpuHasAvx2()) return;  // not built in / this CPU cannot run it
    const kern::Table& b = kern::baseTable();
    for (int f : {1, 3}) {
        const u32 w = 64, h = 32;
        const std::vector<u8> src = noise(w, h, 7 + f, f == 3);
        const usize bytes = static_cast<usize>(w / 4) * (h / 4) * (f == 1 ? 8 : 16);
        std::vector<u8> ob(bytes), oa(bytes);
        b.bcEncodeLevel(src.data(), w, h, f, ob.data());
        a->bcEncodeLevel(src.data(), w, h, f, oa.data());
        CHECK(ob == oa);
    }
    const std::vector<u8> src = noise(33, 17, 11, true);
    std::vector<u8> mb(17 * 8 * 4), ma(17 * 8 * 4);
    b.mipDown(src.data(), 33, 17, mb.data(), 17, 8);
    a->mipDown(src.data(), 33, 17, ma.data(), 17, 8);
    CHECK(mb == ma);
}
