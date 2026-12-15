#include "world/WarpLinks.hpp"

#include <algorithm>

namespace uaro {

bool warp_run_in_start(u32 w, u32 h, u16 ax, u16 ay, const std::function<bool(u16, u16)>& walkable, u16& sx,
                       u16& sy) {
    if (ax >= w || ay >= h) return false;
    // Distance to each edge; the nearest one is where the char came in from.
    const int dW = ax, dE = static_cast<int>(w) - 1 - ax, dS = ay, dN = static_cast<int>(h) - 1 - ay;
    const int best = std::min({dW, dE, dS, dN});
    if (best > kRunInEdgeZone) return false;
    int stepX = 0, stepY = 0;
    if (best == dE) stepX = 1;
    else if (best == dW) stepX = -1;
    else if (best == dN) stepY = 1;
    else stepY = -1;
    int x = ax, y = ay, n = 0;
    for (int k = 1; k <= kRunInCells; ++k) {
        const int nx = ax + stepX * k, ny = ay + stepY * k;
        if (nx < 0 || ny < 0 || nx >= static_cast<int>(w) || ny >= static_cast<int>(h)) break;
        if (!walkable(static_cast<u16>(nx), static_cast<u16>(ny))) break;
        x = nx;
        y = ny;
        n = k;
    }
    if (n == 0) return false;
    sx = static_cast<u16>(x);
    sy = static_cast<u16>(y);
    return true;
}

}  // namespace uaro
