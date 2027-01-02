#pragma once
#include <utility>
#include <vector>

#include "world/ClothSway.hpp"

namespace uaro {

// Real relief for the walls and roofs near the player, cut out of the height map (S. 25.12 «а вытянуть из нормалей геометрию
// не возможно?», «углы можно делать не в выпирание, а в углубление», «30 клеток»): the triangles are cut finer and every
// point goes INTO the model by as much as its texture is deep there, so the outline of a roof is no straight line.
// Neighbouring triangles are cut alike along their common edge and points at one place move as one: no holes.
// The points themselves stay; how far each has to go is written into its colour, and the vertex shader moves it (sway.sh),
// less and less towards the edge of the 30 cells, so that a house changes without a jump.
inline constexpr f32 kCutReach = 3.0f;   // model units a full colour channel means; the same number in sway.sh
inline constexpr f32 kCutFar = 15.0f;    // world units (30 cells) from the player where it ends; the same there
inline constexpr f32 kCutFarBridge = 2.0f * kCutFar;  // a bridge is seen along its length (S. 01.01)

struct ReliefCut {
    f32 depth = 1.4f;       // the deepest seam, model units
    f32 edge = 2.0f;        // no edge longer than this is left
    u32 maxTriangles = 40000;  // of one model: a big one gets a longer edge
    f32 corner = 0.9f;      // the relief of an edge where two faces meet, against a face's
    f32 standOut = 0.3f;    // how much of that stands out of the model, the rest goes in
    f32 rim = 0.6f;         // the tiles at a roof's free edge stand out past it by up to this much of its depth
    f32 down = 1.0f;        // +1 when y grows downwards (RSM), -1 upwards (RSM2)
};

// Where the cut reads how deep a batch's texture is.
struct HeightReader {
    virtual ~HeightReader() = default;
    virtual bool has(usize batch) const = 0;  // false = it stays as it is (cut-out, glass, no relief)
    // 0 (deepest) .. 1 (the surface) at `n` points: many at once, a house asks for a million of them
    virtual void read(usize batch, const f32* u, const f32* v, f32* out, usize n) const = 0;
};

// `batches` = the runs of `idx` (start, count), kept in their order. False: nothing to cut (or too
// big a model for it), nothing changed.
bool cutRelief(std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<std::pair<u32, u32>>& batches,
               const ReliefCut& cut, const HeightReader& height);

}  // namespace uaro
