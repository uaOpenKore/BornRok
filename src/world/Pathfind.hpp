#pragma once
#include <functional>
#include <utility>
#include <vector>

#include "core/Types.hpp"

namespace uaro {

class Gat;

// A* over an 8-connected cell grid (diagonals cost 14, orthogonals 10, octile
// heuristic), with no corner-cutting through blocked diagonals — matching how RO
// walks. Returns the cell path EXCLUDING the start and INCLUDING the destination,
// or an empty vector if the destination is blocked/unreachable or the search expands
// more than `maxNodes` cells (0 = no limit, the default: walking plans the full route).
// `walkable(x, y)` must report whether a cell can be stepped on.
std::vector<std::pair<u16, u16>> findPath(int width, int height,
                                          const std::function<bool(int, int)>& walkable, u16 sx,
                                          u16 sy, u16 dx, u16 dy, int maxNodes = 0);

// findPath that keeps `radius` cells off each of `portals` (S. 17.12: a route walked into a warp by accident): the
// cells in a portal's circle count as blocked, except a portal whose circle holds the start or the goal (he is
// leaving it or walking to it). With no such route, the plain one.
std::vector<std::pair<u16, u16>> findPathAvoiding(int width, int height, const std::function<bool(int, int)>& walkable,
                                                  const std::vector<std::pair<u16, u16>>& portals, int radius, u16 sx,
                                                  u16 sy, u16 dx, u16 dy, int maxNodes = 0);

// Convenience overload over a parsed GAT (uses GatCell::walkable() and the
// server's border rule: the last row/column is impassable).
std::vector<std::pair<u16, u16>> findPath(const Gat& gat, u16 sx, u16 sy, u16 dx, u16 dy,
                                          int maxNodes = 0);

} // namespace uaro
