// bc::solid: which compressed model textures are drawn without the discard (ModelRenderer, fs_model_solid).
#include "microtest.hpp"
#include "core/BcEncode.hpp"

using namespace uaro;

namespace {
std::vector<u8> picture(u32 w, u32 h) {
    std::vector<u8> px(static_cast<usize>(w) * h * 4);
    u32 seed = 7;
    for (usize i = 0; i < px.size(); ++i) {
        seed = seed * 1664525u + 1013904223u;
        px[i] = i % 4 == 3 ? u8{255} : i / 4 % w < w / 2 ? static_cast<u8>(seed >> 24) : u8{90};  // noise, then one flat colour
    }
    return px;
}
}  // namespace

TEST_CASE(bc_solid_finds_one_clear_texel) {
    constexpr u32 w = 64, h = 32;
    const std::vector<u8> full = picture(w, h);
    CHECK(bc::pickFormat(full.data(), static_cast<usize>(w) * h) == bc::Format::BC1);
    CHECK(bc::solid(bc::encodeChain(full, w, h, bc::Format::BC1), w, h, bc::Format::BC1));
    for (const usize at : {usize{0}, usize{w * 13 + 50}, usize{w * h - 1}}) {
        std::vector<u8> holed = full;
        holed[at * 4 + 3] = 0;
        CHECK(!bc::solid(bc::encodeChain(holed, w, h, bc::Format::BC1), w, h, bc::Format::BC1));
    }
    CHECK(!bc::solid(bc::encodeChain(full, w, h, bc::Format::BC7), w, h, bc::Format::BC7));
    CHECK(!bc::solid({}, w, h, bc::Format::BC1));
}
