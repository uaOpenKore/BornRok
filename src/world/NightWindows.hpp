#pragma once
#include <string>
#include <vector>

#include "core/Types.hpp"

namespace uaro::nightwin {

// The windows of the towns' houses that burn at night (S. 2027-01-01, as in uaRO-HD): known by the texture's name
// (data/texture/ path, CP949), marked by hand on the game's own textures -- tools/gen_night_windows.py.
struct Picture {
    int width = 0, height = 0;
    int levels = 0;
    std::vector<u8> rgba;  // every mip level: r = the burning glass, g = its light on the wall beside it, b = the tone,
                           // a = how bright the brightest of the window's own picture is (128 elsewhere)
};

int count();
bool has(const std::string& texture);
bool picture(const std::string& texture, Picture& out);  // false: no window burns on it

extern const unsigned long kRawSize, kPackedSize;
extern const unsigned char kPacked[];

}  // namespace uaro::nightwin
