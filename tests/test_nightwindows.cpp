#include "microtest.hpp"
#include "world/NightWindows.hpp"
#include "world/TownLamps.hpp"

using namespace uaro;

TEST_CASE(nightwindows_known_by_name) {
    CHECK(nightwin::count() == 779);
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

TEST_CASE(townlamps_known_by_model) {
    const std::string lamp = "\xbf\xdc\xba\xce\xbc\xd2\xc7\xb0\\\xb0\xa1\xb7\xce\xb5\xee" "01.rsm";  // the three-armed one
    CHECK(lampHeads(lamp).size() == 3);
    CHECK(lampHeads("\xec\x99\xb8\xeb\xb6\x80\xec\x86\x8c\xed\x92\x88/\xea\xb0\x80\xeb\xa1\x9c\xeb\x93\xb1" "01.RSM").size() == 3);  // in UTF-8
    for (const LampHead& h : lampHeads(lamp)) CHECK(h.y < -25.0f && h.r > 0.0f);
    CHECK(lampHeads("house.rsm").empty());
    const std::string chapel = "\xbb\xe7\xb8\xb7\xb5\xb5\xbd\xc3\\\xbf\xb9\xb9\xe8\xb4\xe7.rsm";  // Veins: lamps on its walls, crystals above
    CHECK(lampHeads(chapel).size() == 4);
    CHECK(crystalHeads(chapel).heads.size() == 4);
    CHECK(crystalHeads(chapel).colour.z > 0.5f);
    CHECK(crystalHeads(lamp).heads.empty());
    CHECK(crystalHeads("\xbb\xe7\xb8\xb7\xb5\xb5\xbd\xc3\\\xb0\xa1\xb7\xce\xb5\xee.rsm").heads.size() == 1);  // the desert's post
    CHECK(crystalHeads("\xb0\xd4\xc6\xe4\xb4\xcf\xbe\xc6\\\xc5\xa9\xb8\xae\xbd\xba\xc5\xbb.rsm").heads.size() == 1);  // Geffen's white crystal
    CHECK(lampHeads("\xb6\xf3\xc7\xef\\\xbf\xa9\xb0\xfc.rsm").size() == 12);  // Rachel's inn
    CHECK(nightwin::has("\xc7\xc1\xb7\xd0\xc5\xd7\xb6\xf3\\pron-lamp1.bmp"));  // its glass burns like a window
}
