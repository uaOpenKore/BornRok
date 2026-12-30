// The UI font's one-pixel strokes (ui/GlyphFit.hpp), on the two faces that are baked into the client.
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "third_party/stb_truetype.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#include "ui/GlyphFit.hpp"

#include <cstddef>

#include "microtest.hpp"

namespace uaro {
extern const unsigned char kEmbeddedSansTtf[];
extern const unsigned char kEmbeddedSansThinTtf[];
}  // namespace uaro

using namespace uaro;

namespace {
struct Faces {
    stbtt_fontinfo regular{}, thin{};
    bool ok = false;
    Faces() { ok = stbtt_InitFont(&regular, kEmbeddedSansTtf, 0) && stbtt_InitFont(&thin, kEmbeddedSansThinTtf, 0); }
};
// The ink of the middle row: how many pixels are touched and how many of them are solid.
void middleRow(const glyphfit::Bitmap& b, int& touched, int& solid) {
    touched = solid = 0;
    for (int x = 0; x < b.w; ++x) {
        const int c = b.a[static_cast<std::size_t>(b.h / 2) * static_cast<std::size_t>(b.w) + static_cast<std::size_t>(x)];
        touched += c > 8;
        solid += c > 247;
    }
}
}  // namespace

TEST_CASE(glyphfit_faces_match) {
    Faces f;
    CHECK(f.ok);
    int bad = 0;
    for (int g = 0; g < f.regular.numGlyphs; ++g) {
        stbtt_vertex* v = nullptr;
        const int n = stbtt_GetGlyphShape(&f.regular, g, &v);
        if (v) stbtt_FreeShape(&f.regular, v);
        glyphfit::Bitmap b;
        if (n > 0 && !glyphfit::raster(&f.regular, &f.thin, g, stbtt_ScaleForPixelHeight(&f.regular, 20.0f), b)) ++bad;
    }
    CHECK_EQ(bad, 0);
}

TEST_CASE(glyphfit_stems_are_whole_pixels) {
    Faces f;
    CHECK(f.ok);
    struct Case { int cp, stems; };
    for (const Case c : {Case{'l', 1}, Case{'I', 1}, Case{'U', 2}, Case{0x43F, 2} /* п */, Case{0x448, 3} /* ш */}) {
        for (int px = 14; px <= 46; ++px) {
            const float sc = stbtt_ScaleForPixelHeight(&f.regular, static_cast<float>(px));
            glyphfit::Bitmap b;
            CHECK(glyphfit::raster(&f.regular, &f.thin, stbtt_FindGlyphIndex(&f.regular, c.cp), sc, b));
            int touched = 0, solid = 0;
            middleRow(b, touched, solid);
            const int stroke = px < 35 ? 1 : 2;
            CHECK_EQ(solid, c.stems * stroke);
            CHECK_EQ(touched, c.stems * stroke);  // no grey fringe beside a stem
        }
    }
}

TEST_CASE(glyphfit_ring_is_one_pixel) {
    // A 1 px stem 3 px tall: the ring is 3 x 5, solid, one pixel further out on every side.
    const unsigned char stem[3] = {255, 255, 255};
    const glyphfit::Bitmap r = glyphfit::ring(stem, 1, 3, 4, -3);
    CHECK_EQ(r.w, 3);
    CHECK_EQ(r.h, 5);
    CHECK_EQ(r.xoff, 3);
    CHECK_EQ(r.yoff, -4);
    int solid = 0;
    for (const unsigned char c : r.a) solid += c == 255;
    CHECK_EQ(solid, 15);
    // The faint side of a curve's stroke grows no ring of its own.
    const unsigned char curve[3] = {60, 255, 60};
    const glyphfit::Bitmap q = glyphfit::ring(curve, 3, 1, 0, 0);
    CHECK_EQ(q.w, 5);
    CHECK_EQ(static_cast<int>(q.a[0]), 0);
    CHECK_EQ(static_cast<int>(q.a[1]), 255);
    CHECK_EQ(static_cast<int>(q.a[4]), 0);
}
