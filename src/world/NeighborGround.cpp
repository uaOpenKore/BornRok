#include "world/NeighborGround.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>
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

usize heal_gnd_filler(Gnd& g, int openEdge) {
    const int w = static_cast<int>(g.width()), h = static_cast<int>(g.height());
    std::vector<GndCube>& cubes = g.cubesMutable();
    if (w <= 0 || h <= 0 || cubes.size() < static_cast<usize>(w) * h) return 0;
    // multi-source BFS from every real top: each filler cell learns its nearest real cell
    std::vector<int> from(static_cast<usize>(w) * h, -1);
    std::vector<char> filler(from.size(), 0);
    std::deque<int> q;
    for (int i = 0; i < w * h; ++i) {
        const GndCube& c = cubes[static_cast<usize>(i)];
        const int x = i % w, y = i / w;
        const bool margin = c.tileUp < 0 && std::min({x, y, w - 1 - x, h - 1 - y}) < openEdge;
        if (fillerTop(g, c) || margin) {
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

namespace {
std::string lowerAscii(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');  // CP949 lead bytes left alone
    for (char& c : s)
        if (c == '/') c = '\\';
    return s;
}
bool goesOn(const SeamModel& m, const std::vector<std::pair<float, float>>& ours) {
    if (!(m.length >= 1.5f * m.width) || m.length <= 0.0f || ours.empty()) return false;  // no long way: a copy
    const float axis = std::sqrt(m.axisX * m.axisX + m.axisZ * m.axisZ);
    if (axis <= 0.0f) return false;
    float best = 1e30f, bx = 0.0f, bz = 0.0f;
    for (const auto& p : ours) {
        const float d = std::hypot(m.x - p.first, m.z - p.second);
        if (d < best) best = d, bx = m.x - p.first, bz = m.z - p.second;
    }
    if (best > 1.5f * m.length + 0.1f) return false;  // too far on to be its next span
    const float along = std::fabs(bx * m.axisX + bz * m.axisZ) / axis;
    return along >= 0.9f * best;  // within some 25 degrees of its long way: end to end
}
}  // namespace

bool portal_lift_world(const Gat& ours, int px, int py, const Gat& theirs, int tx, int ty, float& lift) {
    const auto mean = [](const Gat& g, int x, int y, float& out) {
        if (x < 0 || y < 0 || static_cast<u32>(x) >= g.width() || static_cast<u32>(y) >= g.height()) return false;
        const GatCell& c = g.cells()[static_cast<usize>(y) * g.width() + static_cast<usize>(x)];
        out = (c.h[0] + c.h[1] + c.h[2] + c.h[3]) * 0.25f;
        return true;
    };
    float ho = 0.0f, ht = 0.0f;
    if (!mean(ours, px, py, ho) || !mean(theirs, tx, ty, ht)) return false;
    lift = (ht - ho) * 0.1f;  // up is -h: theirs at -ht*0.1 + lift == ours at -ho*0.1
    return true;
}

bool seam_copy(const std::string& ourMap, const std::string& theirMap, const std::string& file) {
    const auto field = [](const std::string& m) { return m.find("fild") != std::string::npos; };
    if (field(ourMap) && field(theirMap)) return false;  // two fields: no backdrops between them
    static const char* const kCommon[] = {
        "\xB3\xAA\xB9\xAB\xC0\xE2\xC3\xCA\xB2\xC9",  // 나무잡초꽃: trees, weeds, flowers
        "\xBF\xDC\xBA\xCE\xBC\xD2\xC7\xB0",            // 외부소품: outdoor props
        "\xB3\xBB\xBA\xCE\xBC\xD2\xC7\xB0"};           // 내부소품: indoor props
    const std::string f = lowerAscii(file);
    const std::string folder = f.substr(0, f.find('\\'));
    for (const char* c : kCommon)
        if (folder == c) return false;
    return true;
}

std::vector<u8> neighbor_seam_copies(const std::string& ourMap, const std::string& theirMap,
                                     const std::vector<SeamModel>& ours, float ourW, float ourH,
                                     const std::vector<SeamModel>& theirs, float reach) {
    std::vector<u8> out(theirs.size(), 0);
    std::map<std::string, std::vector<std::pair<float, float>>> ourAt;
    for (const SeamModel& m : ours) ourAt[lowerAscii(m.file)].push_back({m.x, m.z});
    std::vector<usize> copies;
    for (usize k = 0; k < theirs.size(); ++k) {
        const SeamModel& m = theirs[k];
        const bool bySeam = m.x > -reach && m.x < ourW + reach && m.z > -reach && m.z < ourH + reach;
        if (bySeam && ourAt.count(lowerAscii(m.file)) && seam_copy(ourMap, theirMap, m.file)) {
            out[k] = 1;
            copies.push_back(k);
        }
    }
    for (bool more = !copies.empty(); more;) {  // spans going on from ours, then from those
        more = false;
        for (const usize k : copies) {
            if (!out[k]) continue;
            auto& places = ourAt[lowerAscii(theirs[k].file)];
            if (!goesOn(theirs[k], places)) continue;
            places.push_back({theirs[k].x, theirs[k].z});
            out[k] = 0;
            more = true;
        }
    }
    return out;
}

}  // namespace uaro
