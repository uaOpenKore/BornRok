#pragma once
// Ported from uaRO Graphics (ragnarok-graphics, MIT) src/core/world_place.hpp, 3.0.24-beta.63, for BornRok's
// seamless warps (S. 2026-12-15: «посмотри как юаро-хд сшивает карты»). The links come from the server's warps
// (world/WarpLinks) instead of the reference pack; the sheet from EmbeddedWorldSheet.
// 3.0.24-beta.63 (R-NV4XPK, R-JKZHES - the owner 29.11 on Payon's south bridge: «мосты не сходятся. и таких много
// мест»): the near ring's neighbours placed as one world. The world sheet's tiles (core/world_map) are a picture's:
// a tile's size is not its map's (Payon 57 px high = 393 cells for its 360), so by their middles the maps stood up to
// 100 cells apart or over each other and their roads aside. The reference pack's warps (its routes) say where two
// maps meet: the edges touching, and along the edge the warp's cell on one beside its landing cell on the other.
// No Windows here.
#include <string>
#include <vector>

namespace uaro::worldplace {

// a warp between two maps: from cell (x, y) of `from` to (tx, ty) of `to` (the game's cells, y to the north)
struct Link {
    std::string from;
    int x = 0, y = 0;
    std::string to;
    int tx = 0, ty = 0;
};

struct Map {
    std::string map;
    int w = 0, h = 0;                    // its size, the game's cells
    float l = 0, t = 0, sw = 0, sh = 0;  // its tile on the world sheet (pixels, y down)
    float dx = 0, dz = 0;                // its middle from ours, cells (+x east, +z north): the sheet's in, placed out
    int via = 0;                         // 0 the sheet's, 1 an edge touching a placed map's, 2 a warp's cells
    bool keep = true;                    // false: it lies over ours or one placed before it (left out)
    bool rot = false;                    // turned 180° (S. 17.12: a dungeon floor whose landing is by the same edge
                                         // as our exit, moc_pryd01 -> 02): dx/dz are of the turned map
};

constexpr int kExitReach = 48;     // a warp this near its map's edge leads across it
constexpr int kLandReach = 72;     // its landing this near the other map's facing edge
constexpr float kWarpAside = 200;  // a warp's place this far (cells, either way) from the sheet's: not that edge's
constexpr float kSheetSlack = 4;   // tiles this near (pixels) are side by side
constexpr float kMostOver = 0.2f;  // a map placed this much of it over ours or another: not there (a warp's skipped)

// `theirs` placed round `ours` (its middle at 0, 0): from ours outwards each one a warp leads to from ours or from one
// placed before it (via 2); then the others in their order touching the placed maps they lie beside on the sheet -
// ours first - on each axis (via 1); the sheet's offset on an axis where none lies beside (via 0 when on both). The
// world is not flat everywhere (south of prt_fild01 both Prontera and its guilds' map): a warp that would lay a map
// over ours or one placed is not taken, and a map left over one at the end is not kept
void place(const Map& ours, std::vector<Map>& theirs, const std::vector<Link>& links);

}  // namespace uaro::worldplace
