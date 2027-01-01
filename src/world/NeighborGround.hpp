#pragma once
#include <string>
#include <vector>

#include "core/Types.hpp"
#include "formats/Gat.hpp"
#include "formats/Gnd.hpp"

namespace uaro {

// Seamless warps, neighbour maps drawn beside the current one (S. 2026-12-15; after uaRO Graphics core/near_ring and
// core/outskirts, MIT). GND heights: up is -h; the world's y = -h * 0.1.

// The map makers' filler picture at a map's edge (BLACK.BMP, BACKSIDE.BMP; any folder, any case).
bool gnd_filler_texture(const std::string& name);

// Every cell whose top is filler (sunk 30-120 under the ground round each field, a black trench at the seam with a
// neighbour) takes the top and the mean height of the nearest real cell (flat; its walls dropped). Returns the cells
// healed; none when the map has no real top.
// openEdge > 0: the makers' open margin too (cells with no top within openEdge of the map's edge, uaRO Graphics'
// fillGaps: «два ряда пустоты за краем»), so two neighbours' grounds meet; a hole deeper in stays the map's own.
constexpr int kOpenEdge = 8;
usize heal_gnd_filler(Gnd& g, int openEdge = 0);

// A map of islands in the sky (S. 28.12, sch_gld): nothing lies beside it. The world map's sheet puts fields next to it
// that no portal leads to, and docked by its empty margin they lay 7-8 thousand cells over the islands.
bool floating_map(const std::string& name);

// How far (world y) to raise `theirs` to sit level with `ours`: the median of their dry tops' corners (filler left
// out; over water only the corners above it, unless fewer than a tenth are); two water maps with `theirs` mostly
// under its water (a sea map): their water levels matched instead.
float neighbor_lift_world(const Gnd& ours, bool ourWater, float ourLevel, const Gnd& theirs, bool theirWater,
                          float theirLevel);
// The same from each map's own numbers, made once (the prepare's worker) so the placing on the game thread only
// subtracts (S. 17.12 log: 10-40 ms a placing went into the medians). `level` = the map's RSW water level.
struct LiftStats {
    float medAll = 0.0f;      // median of the real tops' corners
    float medDry = 0.0f;      // ... of those above the water (medAll when fewer than a tenth are)
    float underShare = 0.0f;  // share of all top corners under the water
    bool valid = false;
};
LiftStats neighbor_lift_stats(const Gnd& g, float level);
float neighbor_lift_world(const LiftStats& ours, bool ourWater, float ourLevel, const LiftStats& theirs, bool theirWater,
                          float theirLevel);

// S. 15.12, option 2 («обрезать по периметру у обеих и сводить по шву»), then «обрезать до проходимых краёв для
// состыковки с соседями, если соседа нету, то не обрезать край вообще»: a map's rim -- along each row and column, from
// each edge in to the first walkable cell (.gat; without one only the makers' filler and the open margin), at most
// kRimMax deep. Each rim cell holds the sides it was reached from (kRim* bits, the world sides: y low = world z low,
// cell x low = world x high, as the X mirror puts it); rim_on_sides() keeps those with a neighbour beside them.
// Computed before heal_gnd_filler (it reads the filler's pictures).
constexpr int kRimMax = 40;
constexpr u8 kRimYLow = 1, kRimYHigh = 2, kRimCellXLow = 4, kRimCellXHigh = 8;
std::vector<u8> gnd_rim(const Gnd& g, const Gat* gat);
std::vector<u8> rim_on_sides(const std::vector<u8>& rim, u8 sides);  // 0/1 per cell, for blend_seam
// How deep a side's rim is (cells from the edge to the walkable ground, the 10th percentile of its rows/columns; lines
// with no walkable ground within kRimMax left out): the maps are docked by their walkable edges (placeNeighbors).
int rim_side_depth(const std::vector<u8>& rim, int w, int h, u8 side);

// The rims of two neighbours rebuilt as one slope across the seam: theirs placed with its cell (x, y) at our cell
// (x + sx, y + sy) (whole cells, the X mirror the same in both), its heights raised `lift` (world y). Each rim cell
// within `reach` of both maps' real ground (non-rim with a top) takes the height eased (smoothstep) from our nearest
// real cell's to theirs by its distances to each -- one function of the place, so both sides meet at the seam -- and
// its own map's nearest real top; a corner by a real cell keeps that cell's height. Walls in and towards the rim
// dropped. Returns the rim cells rebuilt (both maps).
usize blend_seam(Gnd& ours, const std::vector<u8>& ourRim, Gnd& theirs, const std::vector<u8>& theirRim, int sx,
                 int sy, float lift, int reach = 2 * kRimMax + 4);

// Where a map's ground was cut away at the seams and what is left there lies lower (or nothing does), its models hang in
// the air (S. 01.01: «если земля обрезана, то объекты нужно тоже убирать»): 1 for such a cell. Where another map's ground
// goes on at about the same height (a town's wall on its rim) the cell stays 0. `loaded` / `now`: its cells before and
// after blend_seam. A cell (x, y) of it is the other's (x + sx, y + sy); `lift`: the other's height over it (world y).
struct OtherGround {
    const Gnd* ground = nullptr;
    int sx = 0, sy = 0;
    float lift = 0.0f;
};
constexpr float kHangs = 1.0f;  // world units the ground may drop
std::vector<u8> cut_from_under(const Gnd& loaded, const Gnd& now, const std::vector<OtherGround>& others);

// S. 15.12 («высоты свести по одному общему уровню точек телепортации»): the lift (world y) that puts the
// neighbour's landing cell (tx, ty) level with our portal cell (px, py), by the .gat heights (the ground one walks
// on; each cell's corners' mean). False (lift untouched) when either cell is off its map.
bool portal_lift_world(const Gat& ours, int px, int py, const Gat& theirs, int tx, int ty, float& lift);

// Seam copies (uaRO Graphics 3.0.24-beta.71/.72/.85, S. 15.12 «сшивка некорректная»: two walls at prt_fild06's west
// edge): a field keeps by its edge a painted copy of the town's wall; with the town drawn beside it there stood two.
// Whether a neighbour's model of a file of ours by the seam counts as such a copy: never between two fields (a map
// with "fild" in its name is a field), never of the common folders (나무잡초꽃 trees/flowers, 외부소품 and
// 내부소품 props). `file` as the .rsw names it (CP949).
bool seam_copy(const std::string& ourMap, const std::string& theirMap, const std::string& file);

// One model placement for the seam test, in OUR world (cells; our map [0,W] x [0,H]): its file, its middle, its
// long way (unit, on the ground) and its length/width along/across it.
struct SeamModel {
    std::string file;
    float x = 0, z = 0, axisX = 1, axisZ = 0, length = 0, width = 0;
};
constexpr float kSeamCopyReach = 20.0f;  // cells off our edge a copy is looked for (uaRO Graphics' kSeamCopy 200)
// The neighbour's models to leave out (1) -- the seam copies of ours. One that goes on from one of ours end to end
// (elongated, 1.5x as long as wide, offset along its long way, no more than 1.5 lengths off: a bridge's next span,
// a road's) stays, and the next from it, one after another.
std::vector<u8> neighbor_seam_copies(const std::string& ourMap, const std::string& theirMap,
                                     const std::vector<SeamModel>& ours, float ourW, float ourH,
                                     const std::vector<SeamModel>& theirs, float reach = kSeamCopyReach);

}  // namespace uaro
