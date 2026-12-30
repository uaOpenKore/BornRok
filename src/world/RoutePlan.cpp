#include "world/RoutePlan.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <queue>
#include <unordered_map>

namespace uaro {
namespace {
constexpr int kWarpCost = 10;   // the loading of a map
// An NPC may ask for zeny or take only those on its quest (the Monks' to Payon), so it is used where no portals lead: any
// way on foot is shorter than this.
constexpr int kTalkCost = 20000;
int cells(int ax, int ay, int bx, int by) { return std::max(std::abs(ax - bx), std::abs(ay - by)); }
}  // namespace

RoutePlan plan_route(std::string_view map, const RouteReach& reach, const std::vector<RouteGoal>& goals) {
    static const std::unordered_map<std::string_view, std::vector<const ref::Warp*>> byMap = [] {
        std::unordered_map<std::string_view, std::vector<const ref::Warp*>> m;
        std::size_t n = 0;
        const ref::Warp* w = ref::warps(n);
        for (std::size_t i = 0; i < n; ++i) m[w[i].map].push_back(&w[i]);
        return m;
    }();
    // Dijkstra over the warps: a node = "this warp was taken"
    struct Node { int cost; const ref::Warp* warp; int goal; };  // goal >= 0: reached, `warp` the last taken
    const auto later = [](const Node& a, const Node& b) { return a.cost > b.cost; };
    std::priority_queue<Node, std::vector<Node>, decltype(later)> todo(later);
    std::unordered_map<const ref::Warp*, int> best;
    std::unordered_map<const ref::Warp*, const ref::Warp*> from;
    const auto warps_of = [&](std::string_view m) -> const std::vector<const ref::Warp*>& {
        static const std::vector<const ref::Warp*> none;
        const auto it = byMap.find(m);
        return it != byMap.end() ? it->second : none;
    };
    const auto push = [&](const ref::Warp* w, int cost, const ref::Warp* prev) {
        cost += w->talk ? kTalkCost : kWarpCost;
        const auto it = best.find(w);
        if (it != best.end() && it->second <= cost) return;
        best[w] = cost;
        from[w] = prev;
        todo.push({cost, w, -1});
    };
    for (usize g = 0; g < goals.size(); ++g) {
        if (goals[g].map != map) continue;
        const int d = goals[g].cell ? reach(goals[g].x, goals[g].y, false) : 0;
        if (d >= 0) todo.push({d, nullptr, static_cast<int>(g)});
    }
    for (const ref::Warp* w : warps_of(map))
        if (const int d = reach(w->x, w->y, !w->talk); d >= 0) push(w, d, nullptr);
    while (!todo.empty()) {
        const Node n = todo.top();
        todo.pop();
        if (n.goal >= 0) {
            RoutePlan p;
            p.found = true;
            p.goal = static_cast<usize>(n.goal);
            for (const ref::Warp* w = n.warp; w; w = from[w]) p.steps.push_back(w);
            std::reverse(p.steps.begin(), p.steps.end());
            return p;
        }
        const ref::Warp* at = n.warp;
        if (n.cost > best[at]) continue;
        const auto same = [&](u8 part) { return part == 0 || at->toPart == 0 || part == at->toPart; };
        for (usize g = 0; g < goals.size(); ++g)
            if (goals[g].map == at->to && (!goals[g].cell || same(goals[g].part)))
                todo.push({n.cost + (goals[g].cell ? cells(at->tx, at->ty, goals[g].x, goals[g].y) : 0), at, static_cast<int>(g)});
        for (const ref::Warp* w : warps_of(at->to))
            if (same(w->part)) push(w, n.cost + cells(at->tx, at->ty, w->x, w->y), at);
    }
    return {};
}

void WalkField::build(int width, int height, const std::function<bool(int, int)>& walkable, int sx, int sy) {
    w = std::max(0, width), h = std::max(0, height);
    dist.assign(static_cast<usize>(w) * static_cast<usize>(h), -1);
    if (sx < 0 || sy < 0 || sx >= w || sy >= h) return;
    std::vector<u8> open(dist.size());
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) open[static_cast<usize>(y) * w + x] = walkable(x, y) ? 1 : 0;
    std::vector<i32> todo{sy * w + sx};
    dist[static_cast<usize>(todo[0])] = 0;
    for (usize i = 0; i < todo.size(); ++i) {
        const int c = todo[i], x = c % w, y = c / w;
        const auto free = [&](int cx, int cy) { return cx >= 0 && cy >= 0 && cx < w && cy < h && open[static_cast<usize>(cy) * w + cx]; };
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                if ((!dx && !dy) || !free(x + dx, y + dy)) continue;
                if (dx && dy && (!free(x + dx, y) || !free(x, y + dy))) continue;
                i32& d = dist[static_cast<usize>(y + dy) * w + (x + dx)];
                if (d >= 0) continue;
                d = dist[static_cast<usize>(c)] + 1;
                todo.push_back((y + dy) * w + x + dx);
            }
    }
}

bool WalkField::near_cell(int x, int y, int radius, u16& ox, u16& oy) const {
    int bestR = radius + 1;
    i32 bestD = 0;
    for (int cy = std::max(0, y - radius); cy <= std::min(h - 1, y + radius); ++cy)
        for (int cx = std::max(0, x - radius); cx <= std::min(w - 1, x + radius); ++cx) {
            const i32 d = dist[static_cast<usize>(cy) * w + cx];
            if (d < 0) continue;
            const int r = cells(x, y, cx, cy);
            if (r > bestR || (r == bestR && d >= bestD)) continue;
            bestR = r, bestD = d;
            ox = static_cast<u16>(cx), oy = static_cast<u16>(cy);
        }
    return bestR <= radius;
}

void WalkField::way(int x, int y, std::vector<std::pair<u16, u16>>& out) const {
    out.clear();
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    const auto at = [&](int cx, int cy) { return cx >= 0 && cy >= 0 && cx < w && cy < h ? dist[static_cast<usize>(cy) * w + cx] : -1; };
    int px = 0, py = 0;  // the last step: kept while it brings nearer, so the line does not zigzag
    for (i32 d = at(x, y); d > 0; --d) {
        const auto good = [&](int dx, int dy) {
            if ((!dx && !dy) || at(x + dx, y + dy) != d - 1) return false;
            return !(dx && dy) || (at(x + dx, y) >= 0 && at(x, y + dy) >= 0);
        };
        if (!good(px, py)) {
            bool found = false;
            for (int k = 0; k < 9 && !found; ++k)
                if (good(k % 3 - 1, k / 3 - 1)) px = k % 3 - 1, py = k / 3 - 1, found = true;
            if (!found) return;
        }
        x += px, y += py;
        out.push_back({static_cast<u16>(x), static_cast<u16>(y)});
    }
}

}  // namespace uaro
