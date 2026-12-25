#pragma once
#include <utility>
#include <vector>

#include "core/Types.hpp"
#include "formats/Gnd.hpp"
#include "formats/Rsm.hpp"
#include "formats/Rsw.hpp"

namespace uaro {

// Rocky Cliffs: GroundMesh::rockyCorners keeps the cell under each model's middle, but a cave's mouth is ten cells wide.
// This keeps every corner of the cells where a model's triangles meet the ground, and one cell around the models wider
// than two (the push goes further than a cell). A tree's crown high above a slope does not count.
// placements: the RSW object and its index into `models`, -1 = no such file.
void keepUnderModels(std::vector<u8>& corners, const Gnd& gnd, const std::vector<std::pair<RswModel, int>>& placements,
                     const std::vector<Rsm>& models);

} // namespace uaro
