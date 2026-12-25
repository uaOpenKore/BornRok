#include "formats/ImageIO.hpp"

#include <algorithm>
#include <string>
#include <vector>

#include "microtest.hpp"

using namespace uaro;

TEST_CASE(imageio_normal_map_path) {
    // Extension replaced with _n.png (S.'s "texture_n.png" convention).
    CHECK_EQ(normalMapPath("data/texture/foo.bmp"), std::string("data/texture/foo_n.png"));
    CHECK_EQ(normalMapPath("data/sprite/bar.png"), std::string("data/sprite/bar_n.png"));
    CHECK_EQ(normalMapPath("baz.tga"), std::string("baz_n.png"));
    // No extension -> just append.
    CHECK_EQ(normalMapPath("noext"), std::string("noext_n.png"));
    // A dot in a directory but none in the filename must not be treated as an extension.
    CHECK_EQ(normalMapPath("a.b/qux"), std::string("a.b/qux_n.png"));
}

TEST_CASE(imageio_decode_png) {
    // A minimal 1x1 opaque-red PNG (magic-routed to the stb path).
    const std::vector<u8> png = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48,
        0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x02, 0x00, 0x00,
        0x00, 0x90, 0x77, 0x53, 0xDE, 0x00, 0x00, 0x00, 0x0C, 0x49, 0x44, 0x41, 0x54, 0x08,
        0xD7, 0x63, 0xF8, 0xCF, 0xC0, 0x00, 0x00, 0x00, 0x03, 0x00, 0x01, 0x6E, 0xF4, 0x8D,
        0x8C, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
    auto img = decodeImage(png);
    CHECK(img.has_value());
    CHECK_EQ(img->width, 1u);
    CHECK_EQ(img->height, 1u);
    CHECK_EQ(img->rgba.size(), 4u);
    CHECK_EQ(img->rgba[0], 255);  // R
    CHECK_EQ(img->rgba[1], 0);    // G
    CHECK_EQ(img->rgba[2], 0);    // B
}

TEST_CASE(imageio_key_and_despill_magenta) {
    // 3x1: [pure magenta key][pink AA rim, adjacent to key][clean green leaf].
    Image im;
    im.width = 3;
    im.height = 1;
    im.rgba = {255, 0, 255, 255,   // key
               170, 90, 170, 255,  // rim (magenta-tinted, G>=64 so hard key spares it)
               60, 150, 40, 255};  // leaf
    const usize keyed = keyAndDespillMagenta(im);
    CHECK_EQ(keyed, 1u);
    // Key -> fully transparent black.
    CHECK_EQ(im.rgba[0], 0);
    CHECK_EQ(im.rgba[3], 0);
    // Rim -> magenta excess (min(R,B)-G = 80) removed from R/B, alpha faded by it.
    CHECK_EQ(im.rgba[4], 90);   // 170-80
    CHECK_EQ(im.rgba[6], 90);   // 170-80
    CHECK_EQ(im.rgba[7], 175);  // 255-80: dissolves toward transparent
    // Leaf -> untouched.
    CHECK_EQ(im.rgba[8], 60);
    CHECK_EQ(im.rgba[9], 150);
    CHECK_EQ(im.rgba[11], 255);
}

TEST_CASE(imageio_despill_leaves_solid_purple_alone) {
    // A solid purple region with NO neighbouring pure-magenta key must be 100% untouched (no key
    // present at all), so real purple/pink textures never get eaten. Its green keeps it apart from the key: a strong
    // magenta with little green (spill over 100) IS the key, squeezed by a texture pack's compression.
    Image im;
    im.width = 2;
    im.height = 1;
    im.rgba = {128, 70, 128, 255, 128, 70, 128, 255};
    CHECK_EQ(keyAndDespillMagenta(im), 0u);
    CHECK_EQ(im.rgba[0], 128);
    CHECK_EQ(im.rgba[2], 128);
    CHECK_EQ(im.rgba[3], 255);
    CHECK_EQ(im.rgba[7], 255);
}

TEST_CASE(imageio_normal_from_luminance) {
    // A vertical brightness edge (dark left half, bright right) must tilt normals along X
    // at the seam and stay flat (128,128,255) far from it.
    Image img;
    img.width = 8;
    img.height = 8;
    img.rgba.resize(8 * 8 * 4);
    for (u32 y = 0; y < 8; ++y)
        for (u32 x = 0; x < 8; ++x) {
            u8* p = &img.rgba[(y * 8 + x) * 4];
            const u8 v = x < 4 ? 40 : 220;
            p[0] = p[1] = p[2] = v;
            p[3] = 255;
        }
    const Image n = normalFromLuminance(img, 2.0f);
    CHECK(n.valid());
    CHECK_EQ(n.width, 8u);
    // Far from the edge: flat normal.
    const u8* flat = &n.rgba[(4 * 8 + 1) * 4];
    CHECK(flat[0] > 120 && flat[0] < 136);
    CHECK(flat[2] > 240);
    // At the edge (x=3..4): X component pushed off-centre, Z reduced.
    const u8* edge = &n.rgba[(4 * 8 + 3) * 4];
    CHECK(edge[0] < 110);       // normal leans -X (brightness rises toward +X)
    CHECK(edge[2] < flat[2]);   // less "straight up" than the flat area
    // Invalid input -> invalid output.
    CHECK(!normalFromLuminance(Image{}, 2.0f).valid());
}

namespace {
// size x size, opaque green, the first row fully transparent (a texture that already has real alpha).
Image partlyTransparent(u32 size) {
    Image im;
    im.width = im.height = size;
    im.rgba.resize(static_cast<usize>(size) * size * 4);
    for (u32 i = 0; i < size * size; ++i) {
        u8* p = &im.rgba[static_cast<usize>(i) * 4];
        p[0] = 60; p[1] = 150; p[2] = 40; p[3] = (i < size) ? 0 : 255;
    }
    return im;
}
}  // namespace

TEST_CASE(imageio_partial_alpha_still_keys_a_magenta_area) {
    // S. 2026-12-09: a 4K-pack model texture (russia_inn5.bmp) had some transparent texels AND whole panels
    // of opaque #ff00ff: the "already has alpha -> not a magenta-keyed texture" rule skipped it and the
    // Moscovia house showed pink balconies. A big pure-magenta area is the key, alpha or not.
    Image im = partlyTransparent(64);
    for (u32 y = 16; y < 48; ++y)
        for (u32 x = 16; x < 48; ++x) {
            u8* p = &im.rgba[(static_cast<usize>(y) * 64 + x) * 4];
            p[0] = 255; p[1] = 0; p[2] = 255; p[3] = 255;
        }
    CHECK(keyAndDespillMagenta(im) >= 32u * 32u);
    CHECK_EQ(im.rgba[(static_cast<usize>(32) * 64 + 32) * 4 + 3], 0);  // the panel is transparent
    CHECK_EQ(im.rgba[(static_cast<usize>(60) * 64 + 2) * 4 + 3], 255);  // the green stays
}

TEST_CASE(imageio_alpha_cutout_keeps_a_few_magenta_pixels) {
    // A real cutout (webp with alpha) with a few pure-magenta texels of actual art: untouched, as before.
    Image im = partlyTransparent(64);
    for (u32 x = 10; x < 20; ++x) {
        u8* p = &im.rgba[(static_cast<usize>(30) * 64 + x) * 4];
        p[0] = 255; p[1] = 0; p[2] = 255; p[3] = 255;
    }
    CHECK_EQ(keyAndDespillMagenta(im), 0u);
    CHECK_EQ(im.rgba[(static_cast<usize>(30) * 64 + 12) * 4 + 3], 255);
}

TEST_CASE(imageio_relief_map_seams_deep_specks_flat) {
    // 1024 x 1024: stones of 128 with dark seams of 12 between them, and single dark specks on the stones
    Image img;
    img.width = img.height = 1024;
    img.rgba.assign(static_cast<usize>(1024) * 1024 * 4, 255);
    for (u32 y = 0; y < 1024; ++y)
        for (u32 x = 0; x < 1024; ++x) {
            const bool seam = x % 128 < 12 || y % 128 < 12;
            const bool speck = x % 16 == 0 && y % 16 == 0;
            u8* p = &img.rgba[(static_cast<usize>(y) * 1024 + x) * 4];
            p[0] = p[1] = p[2] = static_cast<u8>(seam ? 50 : (speck ? 90 : 180));
        }
    const Image r = reliefMap(img);
    CHECK(r.valid());
    CHECK_EQ(r.width, kReliefDim);
    CHECK_EQ(r.height, kReliefDim);
    const auto px = [&](u32 x, u32 y) { return &r.rgba[(static_cast<usize>(y) * r.width + x) * 4]; };
    const u8* seam = px(64 * 3 + 3, 64 * 3 + 35);
    const u8* top = px(64 * 3 + 35, 64 * 3 + 35);
    CHECK(seam[3] < 60);
    CHECK(top[3] > 160);
    CHECK(top[2] > 245);  // the stone's top is level, specks and all
    // the sides lean away from the stone: left of it to -x, right of it to +x
    CHECK(px(64 * 3 + 6, 64 * 3 + 35)[0] < 100);
    CHECK(px(64 * 4 - 1, 64 * 3 + 35)[0] > 155);
    CHECK(!reliefMap(Image{}).valid());

    // one colour: level everywhere; tiny and odd sizes pass
    for (u32 side : {1u, 3u, 64u}) {
        Image even;
        even.width = side;
        even.height = side == 3u ? 5u : side;
        even.rgba.assign(static_cast<usize>(even.width) * even.height * 4, 200);
        const Image e = reliefMap(even);
        CHECK(e.valid());
        CHECK_EQ(e.width, even.width);
        CHECK_EQ(e.height, even.height);
        for (usize i = 0; i < e.rgba.size(); i += 4) CHECK(e.rgba[i + 2] == 255 && e.rgba[i + 3] == e.rgba[3]);
    }
}

TEST_CASE(imageio_sprite_relief_swells_from_the_outline) {
    // a disc of one colour, 60 across, in an 80 x 80 frame: a ball
    Image img;
    img.width = img.height = 80;
    img.rgba.assign(static_cast<usize>(80) * 80 * 4, 0);
    for (int y = 0; y < 80; ++y)
        for (int x = 0; x < 80; ++x)
            if ((x - 40) * (x - 40) + (y - 40) * (y - 40) <= 900) {
                u8* p = &img.rgba[(static_cast<usize>(y) * 80 + static_cast<usize>(x)) * 4];
                p[0] = p[1] = p[2] = 150, p[3] = 255;
            }
    const Image r = spriteRelief(img);
    CHECK_EQ(r.width, 80u);
    CHECK_EQ(r.height, 80u);
    const auto px = [&](usize x, usize y) { return &r.rgba[(y * 80 + x) * 4]; };
    CHECK(px(40, 40)[2] > 250);  // the middle faces us
    CHECK(px(14, 40)[0] < 90);   // the left side leans left, the right one right, the top up
    CHECK(px(66, 40)[0] > 165);
    CHECK(px(40, 14)[1] < 90);
    CHECK(px(40, 66)[1] > 165);
    CHECK(px(25, 40)[0] < 128 && px(25, 40)[0] > px(14, 40)[0]);  // steeper towards the outline
    // empty and tiny frames
    CHECK(!spriteRelief(Image{}).valid());
    Image none;
    none.width = none.height = 1;
    none.rgba.assign(4, 0);
    CHECK_EQ(static_cast<int>(spriteRelief(none).rgba[2]), 255);
}

TEST_CASE(imageio_relief_map_of_an_enlarged_texture) {
    Image img;
    img.width = img.height = 2048;
    img.rgba.assign(static_cast<usize>(2048) * 2048 * 4, 200);
    CHECK_EQ(reliefMap(img).width, kReliefDim);
    CHECK_EQ(reliefMap(img, kReliefDimUp).width, kReliefDimUp);
}

TEST_CASE(imageio_model_relief_keeps_rows_of_tiles) {
    // rows of tiles 11 texels high with a dark line between them, as a roof's sheet: the ground's filter takes most of
    // them for grain, the model's keeps them
    Image img;
    img.width = img.height = 512;
    img.rgba.assign(static_cast<usize>(512) * 512 * 4, 255);
    for (usize y = 0; y < 512; ++y)
        for (usize x = 0; x < 512; ++x) {
            u8* p = &img.rgba[(y * 512 + x) * 4];
            p[0] = p[1] = p[2] = y % 11 < 2 ? 40 : 150;
        }
    const auto depth = [](const Image& r) {  // of the middle column's heights
        int lo = 255, hi = 0;
        for (usize y = 200; y < 300; ++y) {
            const int v = r.rgba[(y * r.width + 256) * 4 + 3];
            lo = std::min(lo, v), hi = std::max(hi, v);
        }
        return hi - lo;
    };
    const int ground = depth(reliefMap(img)), model = depth(reliefMap(img, kReliefDim, true));
    CHECK(model > 80);
    CHECK(model > ground);
}

TEST_CASE(imageio_picture_volume_lights_the_figure_not_the_ground) {
    Image img;  // a grey disc on white, as an item's illustration
    img.width = img.height = 200;
    img.rgba.assign(static_cast<usize>(200) * 200 * 4, 255);
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 200; ++x)
            if ((x - 100) * (x - 100) + (y - 100) * (y - 100) < 70 * 70) {
                u8* p = &img.rgba[(static_cast<usize>(y) * 200 + static_cast<usize>(x)) * 4];
                p[0] = p[1] = p[2] = 128;
            }
    pictureVolume(img);
    const auto at = [&](usize x, usize y) { return static_cast<int>(img.rgba[(y * 200 + x) * 4]); };
    CHECK(at(5, 5) == 255);
    CHECK(at(195, 100) == 255);
    CHECK(at(60, 60) > at(100, 100));  // the light comes from the upper left
    CHECK(at(140, 140) < at(100, 100));
    CHECK(img.rgba[3] == 255);
    Image tiny;
    pictureVolume(tiny);  // nothing to do, no crash
    CHECK(!tiny.valid());
}
