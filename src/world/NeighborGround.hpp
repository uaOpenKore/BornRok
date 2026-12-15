#pragma once
#include <string>

#include "core/Types.hpp"
#include "formats/Gnd.hpp"

namespace uaro {

// Seamless warps, neighbour maps drawn beside the current one (S. 2026-12-15; after uaRO Graphics core/near_ring and
// core/outskirts, MIT). GND heights: up is -h; the world's y = -h * 0.1.

// The map makers' filler picture at a map's edge (BLACK.BMP, BACKSIDE.BMP; any folder, any case).
bool gnd_filler_texture(const std::string& name);

// Every cell whose top is filler (sunk 30-120 under the ground round each field, a black trench at the seam with a
// neighbour) takes the top and the mean height of the nearest real cell (flat; its walls dropped). Returns the cells
// healed; none when the map has no real top.
usize heal_gnd_filler(Gnd& g);

// How far (world y) to raise `theirs` to sit level with `ours`: the median of their dry tops' corners (filler left
// out; over water only the corners above it, unless fewer than a tenth are); two water maps with `theirs` mostly
// under its water (a sea map): their water levels matched instead.
float neighbor_lift_world(const Gnd& ours, bool ourWater, float ourLevel, const Gnd& theirs, bool theirWater,
                          float theirLevel);

}  // namespace uaro
