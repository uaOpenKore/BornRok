#include "formats/Gnd.hpp"

#include <cstring>
#include <string>
#include <vector>

#include "microtest.hpp"

using namespace uaro;

namespace {
void pu8(std::vector<u8>& v, u8 x) { v.push_back(x); }
void pu32(std::vector<u8>& v, u32 x) {
    for (int i = 0; i < 4; ++i) v.push_back(static_cast<u8>((x >> (i * 8)) & 0xff));
}
void pi32(std::vector<u8>& v, i32 x) { pu32(v, static_cast<u32>(x)); }
void pi16(std::vector<u8>& v, i16 x) {
    auto u = static_cast<u16>(x);
    v.push_back(static_cast<u8>(u & 0xff));
    v.push_back(static_cast<u8>((u >> 8) & 0xff));
}
void pf32(std::vector<u8>& v, float f) {
    u32 u;
    std::memcpy(&u, &f, 4);
    pu32(v, u);
}
void pname(std::vector<u8>& v, const std::string& s, int len) {
    for (char c : s) v.push_back(static_cast<u8>(c));
    for (int i = static_cast<int>(s.size()); i < len; ++i) v.push_back(0);
}
} // namespace

TEST_CASE(gnd_parses_v17) {
    std::vector<u8> b{'G', 'R', 'G', 'N'};
    pu8(b, 1);
    pu8(b, 7);          // version 1.7
    pu32(b, 1);         // width
    pu32(b, 1);         // height
    pf32(b, 10.0f);     // zoom
    pu32(b, 1);         // texture count
    pu32(b, 8);         // texture name length
    pname(b, "tex.bmp", 8);
    // lightmaps
    pi32(b, 1);         // lightmap count
    pi32(b, 8);         // per cell x
    pi32(b, 8);         // per cell y
    pi32(b, 1);         // size/mipmap
    for (int i = 0; i < 8 * 8 * 4; ++i) pu8(b, 0);  // lightmap pixel data
    // surfaces
    pu32(b, 1);         // surface count
    pf32(b, 0); pf32(b, 1); pf32(b, 0); pf32(b, 1);  // u[4]
    pf32(b, 0); pf32(b, 0); pf32(b, 1); pf32(b, 1);  // v[4]
    pi16(b, 2);         // texture id
    pi16(b, 0);         // lightmap id
    pu8(b, 10); pu8(b, 20); pu8(b, 30); pu8(b, 255);  // color BGRA
    // cubes (width*height = 1)
    pf32(b, 1); pf32(b, 2); pf32(b, 3); pf32(b, 4);  // heights
    pi32(b, 0);         // tile up
    pi32(b, -1);        // tile front
    pi32(b, -1);        // tile right

    auto g = Gnd::parse(b);
    CHECK(g.has_value());
    if (!g) return;
    CHECK_EQ(g->width(), 1u);
    CHECK_EQ(g->height(), 1u);
    CHECK_NEAR(g->zoom(), 10.0, 1e-5);
    CHECK_EQ(g->textures().size(), static_cast<usize>(1));
    if (!g->textures().empty()) CHECK(g->textures()[0] == "tex.bmp");
    CHECK_EQ(g->lightmapCount(), 1);
    CHECK_EQ(g->surfaces().size(), static_cast<usize>(1));
    CHECK_EQ(g->cubes().size(), static_cast<usize>(1));
    if (!g->surfaces().empty()) {
        CHECK_EQ(g->surfaces()[0].textureId, 2);
        CHECK_EQ(g->surfaces()[0].color[0], 10);
    }
    if (!g->cubes().empty()) {
        CHECK_EQ(g->cubes()[0].tileUp, 0);
        CHECK_EQ(g->cubes()[0].tileFront, -1);
        CHECK_NEAR(g->cubes()[0].height[3], 4.0, 1e-5);
    }
}

TEST_CASE(gnd_rejects_bad_signature) {
    std::vector<u8> b(32, 0);
    b[0] = 'X';
    CHECK(!Gnd::parse(b).has_value());
}

// A damaged count must be refused, not turned into an allocation of gigabytes.
TEST_CASE(gnd_refuses_counts_past_the_file) {
    auto head = [](u32 textures) {
        std::vector<u8> b{'G', 'R', 'G', 'N'};
        pu8(b, 1); pu8(b, 7);
        pu32(b, 1); pu32(b, 1);
        pf32(b, 10.0f);
        pu32(b, textures);
        pu32(b, 8);
        return b;
    };
    std::vector<u8> lm = head(0);
    pi32(lm, 30000000); pi32(lm, 8); pi32(lm, 8); pi32(lm, 1);
    CHECK(!Gnd::parse(lm).has_value());
    std::vector<u8> sf = head(0);
    pi32(sf, 0); pi32(sf, 8); pi32(sf, 8); pi32(sf, 1);
    pu32(sf, 19000000);
    CHECK(!Gnd::parse(sf).has_value());
}

// The outermost row left white by the map's makers takes the colour of the row behind it, on surfaces of its own.
TEST_CASE(gnd_white_edge_takes_the_colour_beside_it) {
    const auto make = [](u32 painted, int whiteCells) {
        std::vector<u8> b{'G', 'R', 'G', 'N', 1, 7};
        pu32(b, 10); pu32(b, 8); pf32(b, 10.0f);
        pu32(b, 1); pu32(b, 8); pname(b, "tex.bmp", 8);
        pi32(b, 1); pi32(b, 8); pi32(b, 8); pi32(b, 1);
        for (int i = 0; i < 8 * 8 * 4; ++i) pu8(b, 0);
        pu32(b, 2);  // 0 = white, 1 = painted
        for (const u32 c : {0xffffffffu, painted}) {
            for (int i = 0; i < 8; ++i) pf32(b, 0);
            pi16(b, 0); pi16(b, 0); pu32(b, c);
        }
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 10; ++x) {
                for (int i = 0; i < 4; ++i) pf32(b, 0);
                pi32(b, y == 0 && x < whiteCells ? 0 : 1); pi32(b, -1); pi32(b, -1);
            }
        return Gnd::parse(b);
    };
    auto g = make(0xff6478a0u, 10);
    CHECK(g.has_value());
    if (!g) return;
    CHECK_EQ(g->mendWhiteEdge(), static_cast<usize>(10));
    for (const GndCube& c : g->cubes()) CHECK_EQ(static_cast<int>(g->surfaces()[static_cast<usize>(c.tileUp)].color[0]), 0xa0);
    CHECK_EQ(static_cast<int>(g->surfaces()[0].color[0]), 255);  // the shared surface itself is left alone
    CHECK_EQ(g->mendWhiteEdge(), static_cast<usize>(0));
    if (auto shortRun = make(0xff6478a0u, 5)) CHECK_EQ(shortRun->mendWhiteEdge(), static_cast<usize>(0));
    if (auto black = make(0xff202020u, 10)) CHECK_EQ(black->mendWhiteEdge(), static_cast<usize>(0));
}
