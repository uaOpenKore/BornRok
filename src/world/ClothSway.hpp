#pragma once
#include <string>
#include <utility>
#include <vector>

#include "core/Types.hpp"

namespace uaro {

// Flags in the wind (S. 25.12 «а можно флагам добавить качание на ветру?»). A flag of the maps' models is a flat sheet of
// two triangles: it is found by its shape, cut into a fine mesh and told how far and which way each point may move; the
// wave itself is the vertex shader's (sway.sh). The amount rides in the vertex colour, which the model shaders do not use:
// rgb = the way (model space, 0.5 = none), a = how far (kSwayReach at 1). 0 = still.
struct ClothVertex {  // the model renderers' vertex
    f32 x, y, z;
    f32 u, v;
    u32 abgr;
    f32 nx, ny, nz;
    f32 tx, ty, tz;
};

inline constexpr f32 kSwayReach = 8.0f;  // model units; the same number in sway.sh

// A sheet that hangs from its upper edge.
struct ClothSheet {
    std::vector<usize> tris;  // its triangles: their places in the index list / 3
    f32 dirX = 0.0f, dirZ = 0.0f;  // the way it swings: level, off its face
    f32 top = 0.0f, height = 0.0f;
    f32 width = 0.0f;
    f32 longest = 0.0f;  // its longest edge
};

// A model that holds a flag, by its file's name (cp949 or UTF-8, any folder).
bool isFlagModel(const std::string& file);

// Every vertex still: before the sheets are marked, for a model without any too.
void stillCloth(std::vector<ClothVertex>& verts);

// The thin upright sheets among the triangles `idx`; `down` = +1 when y grows downwards (RSM), -1 upwards (gr2).
std::vector<ClothSheet> findCloth(const std::vector<ClothVertex>& verts, const std::vector<u32>& idx, f32 down);

// Cuts the sheet's triangles finer (their places in `idx` are filled, the rest appended) and marks all its points.
void swayCloth(std::vector<ClothVertex>& verts, std::vector<u32>& idx, const ClothSheet& sheet, f32 down);

// Marks every sheet of a model; `batches` = the runs of `idx` (start, count), kept in their order and lengthened. Returns
// how many sheets there were.
int swayModel(std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<std::pair<u32, u32>>& batches, f32 down);

// The seconds the shaders get: repeats without a jump (every wave in sway.sh is a multiple of 0.1), never 0 (= still).
f32 swayTime(double seconds);

}  // namespace uaro
