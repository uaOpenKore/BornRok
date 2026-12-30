#pragma once
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/Types.hpp"
#include "resource/EmbeddedReference.hpp"

namespace uaro {

// The way to a far place, over the portals and the NPCs that take somewhere (S. 30.12, from uaRO-HD: "lead me there").
// The data are the server's (EmbeddedReference): each portal and NPC knows the walkable part of its map it stands in, for
// the rooms of a house map have no way between them.
struct RouteGoal {
    std::string map;
    u16 x = 0, y = 0;  // with `cell`: this cell; else anywhere on the map
    bool cell = false;
    u8 part = 0;       // the walkable part the cell is in, 0 = not known
};

struct RoutePlan {
    bool found = false;
    usize goal = 0;                        // which of the goals
    std::vector<const ref::Warp*> steps;   // to take one after another; empty = the goal is on the map one stands on
};

// `reach(x, y, portal)`: the walk in cells from where one stands to a cell of `map`, below 0 = no way there. `portal`: that
// very cell; else (an NPC, a place) one beside it will do.
using RouteReach = std::function<int(int, int, bool)>;
RoutePlan plan_route(std::string_view map, const RouteReach& reach, const std::vector<RouteGoal>& goals);

// The walk from one cell to all the others, for `reach`: a flood of the map in steps of a cell, diagonals too, no corners
// cut, as the server walks. dist < 0 = no way.
struct WalkField {
    int w = 0, h = 0;
    std::vector<i32> dist;
    void build(int width, int height, const std::function<bool(int, int)>& walkable, int sx, int sy);
    // the nearest cell one can stand on within `radius` of (x, y); false = none
    bool near_cell(int x, int y, int radius, u16& ox, u16& oy) const;
    // the cells from (x, y), not itself, to the cell the field was built from; empty = there already, or no way
    void way(int x, int y, std::vector<std::pair<u16, u16>>& out) const;
};

}  // namespace uaro
