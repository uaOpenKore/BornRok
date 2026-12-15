#include "world/NeighborGround.hpp"

#include <algorithm>
#include <cctype>
#include <deque>
#include <vector>

namespace uaro {

bool gnd_filler_texture(const std::string& name) {
    const std::size_t cut = name.find_last_of("\\/");
    std::string file = cut == std::string::npos ? name : name.substr(cut + 1);
    for (char& c : file) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return file == "backside.bmp" || file == "black.bmp";
}

namespace {
// whether a cube's top is the filler picture
bool fillerTop(const Gnd& g, const GndCube& c) {
    if (c.tileUp < 0 || static_cast<usize>(c.tileUp) >= g.surfaces().size()) return false;
    const int t = g.surfaces()[static_cast<usize>(c.tileUp)].textureId;
    return t >= 0 && static_cast<usize>(t) < g.textures().size() && gnd_filler_texture(g.textures()[static_cast<usize>(t)]);
}

float dryMedian(const Gnd& g, bool water, float level) {
    std::vector<float> all, dry;
    for (const GndCube& c : g.cubes()) {
        if (c.tileUp < 0 || fillerTop(g, c)) continue;
        for (float h : c.height) {
            all.push_back(h);
            if (!water || h < level) dry.push_back(h);  // up is -h: above the water = smaller
        }
    }
    std::vector<float>& v = dry.size() * 10 <= all.size() ? all : dry;
    if (v.empty()) return 0.0f;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
    return v[v.size() / 2];
}
}  // namespace

usize heal_gnd_filler(Gnd& g) {
    const int w = static_cast<int>(g.width()), h = static_cast<int>(g.height());
    std::vector<GndCube>& cubes = g.cubesMutable();
    if (w <= 0 || h <= 0 || cubes.size() < static_cast<usize>(w) * h) return 0;
    // multi-source BFS from every real top: each filler cell learns its nearest real cell
    std::vector<int> from(static_cast<usize>(w) * h, -1);
    std::vector<char> filler(from.size(), 0);
    std::deque<int> q;
    for (int i = 0; i < w * h; ++i) {
        const GndCube& c = cubes[static_cast<usize>(i)];
        if (fillerTop(g, c)) {
            filler[static_cast<usize>(i)] = 1;
        } else if (c.tileUp >= 0) {
            from[static_cast<usize>(i)] = i;
            q.push_back(i);
        }
    }
    while (!q.empty()) {
        const int i = q.front();
        q.pop_front();
        const int x = i % w, y = i / w;
        const int nb[4][2] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
        for (const auto& n : nb) {
            if (n[0] < 0 || n[1] < 0 || n[0] >= w || n[1] >= h) continue;
            const int j = n[1] * w + n[0];
            if (!filler[static_cast<usize>(j)] || from[static_cast<usize>(j)] >= 0) continue;
            from[static_cast<usize>(j)] = from[static_cast<usize>(i)];
            q.push_back(j);
        }
    }
    usize healed = 0;
    for (int i = 0; i < w * h; ++i) {
        if (!filler[static_cast<usize>(i)] || from[static_cast<usize>(i)] < 0) continue;
        const GndCube& src = cubes[static_cast<usize>(from[static_cast<usize>(i)])];
        const float mean = (src.height[0] + src.height[1] + src.height[2] + src.height[3]) * 0.25f;
        GndCube& c = cubes[static_cast<usize>(i)];
        for (float& v : c.height) v = mean;
        c.tileUp = src.tileUp;
        c.tileFront = -1;
        c.tileRight = -1;
        ++healed;
    }
    // A real cell's wall towards a healed one would now stand over flat ground: drop it too.
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            GndCube& c = cubes[static_cast<usize>(y) * w + x];
            if (x + 1 < w && filler[static_cast<usize>(y) * w + x + 1]) c.tileRight = -1;
            if (y + 1 < h && filler[static_cast<usize>(y + 1) * w + x]) c.tileFront = -1;
        }
    return healed;
}

float neighbor_lift_world(const Gnd& ours, bool ourWater, float ourLevel, const Gnd& theirs, bool theirWater,
                          float theirLevel) {
    if (ourWater && theirWater) {
        usize under = 0, all = 0;
        for (const GndCube& c : theirs.cubes())
            if (c.tileUp >= 0)
                for (float hh : c.height) under += hh > theirLevel ? 1 : 0, ++all;  // up is -h
        if (under * 3 > all) return (theirLevel - ourLevel) * 0.1f;
    }
    return (dryMedian(theirs, theirWater, theirLevel) - dryMedian(ours, ourWater, ourLevel)) * 0.1f;
}

}  // namespace uaro
