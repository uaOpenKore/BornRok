#pragma once
#include <array>
#include <vector>

#include "core/Types.hpp"
#include "formats/Gnd.hpp"

namespace uaro {

// What the water's shader needs to know about the ground under one cell's water, to let the bottom show at the shore and
// to lay foam along it. Corners in the GND's order: 0 = (x, y), 1 = (x + 1, y), 2 = (x, y + 1), 3 = (x + 1, y + 1).
struct WaterShoreCell {
    std::array<f32, 4> depth{};  // water above the ground in cells; below zero where the ground stands out of it
    // The steepest ground around the corner, in cells of height per cell. depth / slope = how far the shore is: depth
    // alone would take a floor flooded ankle-deep (prt_sewb1: 0.15 everywhere) for one long shore.
    std::array<f32, 4> slope{};
    // Sides where the ground beside rises out of the water in one step (a canal's wall): no slope tells of those.
    bool wallLeft = false, wallRight = false, wallNear = false, wallFar = false;  // x, x + 1, y, y + 1
};

// One entry per ground cell (row by row); cells without a top face stay as they are.
std::vector<WaterShoreCell> waterShore(const Gnd& gnd, f32 level);

}  // namespace uaro
