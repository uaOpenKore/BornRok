#include "world/WaterShore.hpp"

#include <algorithm>
#include <cmath>

namespace uaro {

std::vector<WaterShoreCell> waterShore(const Gnd& gnd, f32 level) {
    const usize w = gnd.width(), h = gnd.height();
    const auto& cubes = gnd.cubes();
    if (w == 0 || h == 0 || cubes.size() < w * h) return {};
    std::vector<WaterShoreCell> out(w * h);

    // the steepest cell around each corner of the grid
    std::vector<f32> steep((w + 1) * (h + 1), 0.0f);
    const auto corner = [w](usize x, usize y) { return x + y * (w + 1); };
    for (usize y = 0; y < h; ++y)
        for (usize x = 0; x < w; ++x) {
            const GndCube& c = cubes[x + y * w];
            if (c.tileUp < 0) continue;
            const f32 dx = ((c.height[1] - c.height[0]) + (c.height[3] - c.height[2])) * 0.05f;
            const f32 dy = ((c.height[2] - c.height[0]) + (c.height[3] - c.height[1])) * 0.05f;
            const f32 s = std::sqrt(dx * dx + dy * dy);
            for (const usize i : {corner(x, y), corner(x + 1, y), corner(x, y + 1), corner(x + 1, y + 1)})
                steep[i] = std::max(steep[i], s);
        }

    for (usize y = 0; y < h; ++y)
        for (usize x = 0; x < w; ++x) {
            const GndCube& c = cubes[x + y * w];
            if (c.tileUp < 0) continue;
            WaterShoreCell& o = out[x + y * w];
            for (usize k = 0; k < 4; ++k) {
                o.depth[k] = (c.height[k] - level) * 0.1f;  // up is -h
                o.slope[k] = steep[corner(x + (k & 1), y + (k >> 1))];
            }
            // our side (corners a, b) under water, the neighbour's (na, nb) out of it
            const auto wall = [&](bool there, usize nx, usize ny, int a, int b, int na, int nb) {
                if (!there || c.height[a] <= level || c.height[b] <= level) return false;
                const GndCube& n = cubes[nx + ny * w];
                return n.tileUp >= 0 && n.height[na] <= level && n.height[nb] <= level;
            };
            o.wallLeft = wall(x > 0, x - 1, y, 0, 2, 1, 3);
            o.wallRight = wall(x + 1 < w, x + 1, y, 1, 3, 0, 2);
            o.wallNear = wall(y > 0, x, y - 1, 0, 1, 2, 3);
            o.wallFar = wall(y + 1 < h, x, y + 1, 2, 3, 0, 1);
        }
    return out;
}

}  // namespace uaro
