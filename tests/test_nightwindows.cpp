#include "microtest.hpp"
#include "world/NightWindows.hpp"

using namespace uaro;

TEST_CASE(nightwindows_known_by_name) {
    CHECK(nightwin::count() == 747);
    const std::string inn = "\xb1\xe2\xc5\xb8\xb8\xb6\xc0\xbb\\al-01.bmp";  // other towns\al-01.bmp: 100,66-149,196
    CHECK(nightwin::has(inn));
    CHECK(nightwin::has("\xb1\xe2\xc5\xb8\xb8\xb6\xc0\xbb/AL-01.BMP"));
    CHECK(nightwin::has("\xea\xb8\xb0\xed\x83\x80\xeb\xa7\x88\xec\x9d\x84\\al-01.bmp"));  // the same in UTF-8
    CHECK(!nightwin::has("piano-side1.bmp"));
    CHECK(!nightwin::has(""));
}

TEST_CASE(nightwindows_picture) {
    nightwin::Picture p;
    CHECK(!nightwin::picture("no such.bmp", p));
    CHECK(nightwin::picture("\xb1\xe2\xc5\xb8\xb8\xb6\xc0\xbb\\al-01.bmp", p));
    CHECK(p.width == 256 && p.height == 256 && p.levels == 9);
    usize texels = 0;
    for (int l = 0, w = 256; l < 9; ++l, w = w > 1 ? w / 2 : 1) texels += static_cast<usize>(w) * static_cast<usize>(w);
    CHECK(p.rgba.size() == texels * 4);
    const auto at = [&](int x, int y, int c) { return p.rgba[(static_cast<usize>(y) * 256 + static_cast<usize>(x)) * 4 + static_cast<usize>(c)]; };
    int glass = 0, outside = 0;
    for (int y = 0; y < 256; ++y)
        for (int x = 0; x < 256; ++x)
            if (at(x, y, 0)) ++(x >= 100 && x < 149 && y >= 66 && y < 196 ? glass : outside);
    CHECK(glass > 1500);  // a good part of the pane
    CHECK(outside == 0);
    CHECK(at(97, 130, 1) > 20);  // its light beside it
    CHECK(at(10, 10, 1) == 0);
}
