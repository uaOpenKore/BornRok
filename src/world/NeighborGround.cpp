#include "world/NeighborGround.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>
#include <cctype>
#include <deque>
#include <vector>

namespace uaro {

bool floating_map(const std::string& name) { return name == "sch_gld"; }

bool gnd_filler_texture(const std::string& name) {
    const std::size_t cut = name.find_last_of("\\/");
    std::string file = cut == std::string::npos ? name : name.substr(cut + 1);
    for (char& c : file) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return file == "backside.bmp" || file == "black.bmp";
}

namespace {
// whether a cube's top is the filler picture
class FillerTop {  // asked of every cell: the pictures' names are read once
public:
    explicit FillerTop(const Gnd& g) : surfaces_(g.surfaces()) {
        for (const std::string& name : g.textures()) filler_.push_back(gnd_filler_texture(name) ? 1 : 0);
    }
    bool operator()(const GndCube& c) const {
        if (c.tileUp < 0 || static_cast<usize>(c.tileUp) >= surfaces_.size()) return false;
        const int t = surfaces_[static_cast<usize>(c.tileUp)].textureId;
        return t >= 0 && static_cast<usize>(t) < filler_.size() && filler_[static_cast<usize>(t)];
    }

private:
    const std::vector<GndSurface>& surfaces_;
    std::vector<u8> filler_;
};

float dryMedian(const Gnd& g, bool water, float level) {
    std::vector<float> all, dry;
    const FillerTop fillerTop(g);
    for (const GndCube& c : g.cubes()) {
        if (c.tileUp < 0 || fillerTop(c)) continue;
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
    const FillerTop fillerTop(g);
    std::deque<int> q;
    for (int i = 0; i < w * h; ++i) {
        const GndCube& c = cubes[static_cast<usize>(i)];
        const int x = i % w, y = i / w;
        const bool margin = c.tileUp < 0 && std::min({x, y, w - 1 - x, h - 1 - y}) < openEdge;
        if (fillerTop(c) || margin) {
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

LiftStats neighbor_lift_stats(const Gnd& g, float level) {
    LiftStats st;
    usize under = 0, corners = 0;
    for (const GndCube& c : g.cubes())
        if (c.tileUp >= 0)
            for (float hh : c.height) under += hh > level ? 1 : 0, ++corners;  // up is -h
    st.underShare = corners ? static_cast<float>(under) / static_cast<float>(corners) : 0.0f;
    st.medAll = dryMedian(g, false, level);
    st.medDry = dryMedian(g, true, level);
    st.valid = true;
    return st;
}

float neighbor_lift_world(const LiftStats& ours, bool ourWater, float ourLevel, const LiftStats& theirs, bool theirWater,
                          float theirLevel) {
    if (ourWater && theirWater && theirs.underShare * 3.0f > 1.0f) return (theirLevel - ourLevel) * 0.1f;
    const float t = theirWater ? theirs.medDry : theirs.medAll, o = ourWater ? ours.medDry : ours.medAll;
    return (t - o) * 0.1f;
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

std::vector<u8> gnd_rim(const Gnd& g, const Gat* gat) {
    const int w = static_cast<int>(g.width()), h = static_cast<int>(g.height());
    const usize n = static_cast<usize>(w) * static_cast<usize>(std::max(h, 0));
    std::vector<u8> rim(n, 0);
    if (w <= 0 || h <= 0 || g.cubes().size() < n) return rim;
    // walkable ground cells: any of its 2 x 2 .gat cells
    std::vector<u8> walk;
    if (gat && gat->width() == g.width() * 2 && gat->height() == g.height() * 2) {
        walk.assign(n, 0);
        const u32 gw = gat->width();
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                for (int k = 0; k < 4; ++k) {
                    const u32 ax = static_cast<u32>(x * 2 + (k & 1)), ay = static_cast<u32>(y * 2 + (k >> 1));
                    if (gat->cells()[static_cast<usize>(ay) * gw + ax].walkable()) walk[static_cast<usize>(y) * w + x] = 1;
                }
    }
    const FillerTop fillerTop(g);
    const auto cut = [&](int x, int y) {
        const usize i = static_cast<usize>(y) * w + x;
        const GndCube& c = g.cubes()[i];
        if (c.tileUp < 0 || fillerTop(c)) return true;
        return !walk.empty() && !walk[i];
    };
    // S. 15.12: «обрезать до проходимых краёв» -- along every row and column, from each edge in up to the first walkable
    // cell (at most kRimMax); the side it was reached from as a bit, so only the sides with a neighbour are cut
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < std::min(w, kRimMax) && cut(x, y); ++x) rim[static_cast<usize>(y) * w + x] |= kRimCellXLow;
        for (int x = w - 1; x >= std::max(0, w - kRimMax) && cut(x, y); --x) rim[static_cast<usize>(y) * w + x] |= kRimCellXHigh;
    }
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < std::min(h, kRimMax) && cut(x, y); ++y) rim[static_cast<usize>(y) * w + x] |= kRimYLow;
        for (int y = h - 1; y >= std::max(0, h - kRimMax) && cut(x, y); --y) rim[static_cast<usize>(y) * w + x] |= kRimYHigh;
    }
    return rim;
}

int rim_side_depth(const std::vector<u8>& rim, int w, int h, u8 side) {
    if (w <= 0 || h <= 0 || rim.size() < static_cast<usize>(w) * h) return 0;
    const bool rows = side == kRimCellXLow || side == kRimCellXHigh;  // scanned along rows (x) or columns (y)
    const int lines = rows ? h : w, len = rows ? w : h;
    std::vector<int> depth;
    depth.reserve(static_cast<usize>(lines));
    for (int l = 0; l < lines; ++l) {
        int d = 0;
        for (; d < len; ++d) {
            const int k = (side == kRimCellXLow || side == kRimYLow) ? d : len - 1 - d;
            const int x = rows ? k : l, y = rows ? l : k;
            if (!(rim[static_cast<usize>(y) * w + x] & side)) break;
        }
        if (d < kRimMax && d < len) depth.push_back(d);  // a line cut all the way (no walkable within reach) says nothing
    }
    if (depth.empty()) return 0;
    // the walkable ground's outermost reach along the side, past a stray line or two: the 10th percentile
    std::sort(depth.begin(), depth.end());
    return depth[depth.size() / 10];
}

std::vector<u8> rim_on_sides(const std::vector<u8>& rim, u8 sides) {
    std::vector<u8> out(rim.size(), 0);
    for (usize i = 0; i < rim.size(); ++i) out[i] = (rim[i] & sides) ? 1 : 0;
    return out;
}

namespace {
constexpr int kJointSpan = 8;  // the widest gap between the two maps' walkable ground a slope fills (cells)
}  // namespace

std::vector<u8> cut_from_under(const Gnd& loaded, const Gnd& now, const std::vector<OtherGround>& others) {
    const int w = static_cast<int>(loaded.width()), h = static_cast<int>(loaded.height());
    const usize n = static_cast<usize>(w) * static_cast<usize>(h);
    std::vector<u8> out(n, 0);
    if (loaded.cubes().size() < n || now.cubes().size() < n) return out;
    const auto top = [](const GndCube& c) { return -(c.height[0] + c.height[1] + c.height[2] + c.height[3]) * 0.025f; };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const usize i = static_cast<usize>(y) * static_cast<usize>(w) + static_cast<usize>(x);
            if (loaded.cubes()[i].tileUp < 0 || now.cubes()[i].tileUp >= 0) continue;  // never had ground, or has it still
            const float was = top(loaded.cubes()[i]);
            out[i] = 1;
            for (const OtherGround& o : others) {
                const int ox = x + o.sx, oy = y + o.sy;
                const int ow = static_cast<int>(o.ground->width()), oh = static_cast<int>(o.ground->height());
                if (ox < 0 || oy < 0 || ox >= ow || oy >= oh) continue;
                const GndCube& c = o.ground->cubes()[static_cast<usize>(oy) * static_cast<usize>(ow) + static_cast<usize>(ox)];
                if (c.tileUp >= 0 && top(c) + o.lift >= was - kHangs) {
                    out[i] = 0;
                    break;
                }
            }
        }
    return out;
}

usize blend_seam(Gnd& ours, const std::vector<u8>& ourRim, Gnd& theirs, const std::vector<u8>& theirRim, int sx,
                 int sy, float lift, int reach) {
    const int wo = static_cast<int>(ours.width()), ho = static_cast<int>(ours.height());
    const int wt = static_cast<int>(theirs.width()), ht = static_cast<int>(theirs.height());
    if (wo <= 0 || ho <= 0 || wt <= 0 || ht <= 0) return 0;
    if (ourRim.size() < static_cast<usize>(wo) * ho || theirRim.size() < static_cast<usize>(wt) * ht) return 0;
    std::vector<GndCube>& oc = ours.cubesMutable();
    std::vector<GndCube>& tc = theirs.cubesMutable();
    // The merged grid (our cell indices; theirs moved by sx, sy).
    const int x0 = std::min(0, sx), y0 = std::min(0, sy);
    const int x1 = std::max(wo, sx + wt), y1 = std::max(ho, sy + ht);
    const int W = x1 - x0, H = y1 - y0;
    const usize N = static_cast<usize>(W) * static_cast<usize>(H);
    // Each merged cell: whose (0 none, 1 ours, 2 theirs) and whether a rim cell; ours first where both lie.
    std::vector<u8> who(N, 0), isRim(N, 0);
    std::vector<GndCube*> cube(N, nullptr);
    const auto mi = [&](int X, int Y) { return static_cast<usize>(Y - y0) * W + static_cast<usize>(X - x0); };
    for (int y = 0; y < ht; ++y)
        for (int x = 0; x < wt; ++x) {
            const usize m = mi(x + sx, y + sy), i = static_cast<usize>(y) * wt + x;
            who[m] = 2, cube[m] = &tc[i], isRim[m] = theirRim[i];
        }
    // Where both lie (the maps docked by their walkable edges overlap by their rims, S. 15.12): real ground over rim,
    // ours over theirs; the cell left under is dropped with its own map's walls towards it.
    const auto drop = [&](u8 side, int lx, int ly) {
        std::vector<GndCube>& cs = side == 1 ? oc : tc;
        const int lw = side == 1 ? wo : wt;
        GndCube& c = cs[static_cast<usize>(ly) * lw + lx];
        c.tileUp = c.tileFront = c.tileRight = -1;
        if (lx > 0) cs[static_cast<usize>(ly) * lw + lx - 1].tileRight = -1;
        if (ly > 0) cs[static_cast<usize>(ly - 1) * lw + lx].tileFront = -1;
    };
    usize covered = 0;
    for (int y = 0; y < ho; ++y)
        for (int x = 0; x < wo; ++x) {
            const usize m = mi(x, y), i = static_cast<usize>(y) * wo + x;
            const bool ourReal = !ourRim[i] && oc[i].tileUp >= 0;
            if (who[m] == 2) {
                const bool theirReal = !isRim[m] && cube[m]->tileUp >= 0;
                if (theirReal && !ourReal) {  // their real ground wins: ours under it goes
                    if (oc[i].tileUp >= 0) drop(1, x, y), ++covered;
                    continue;
                }
                if (cube[m]->tileUp >= 0) drop(2, x - sx, y - sy), ++covered;
            }
            who[m] = 1, cube[m] = &oc[i], isRim[m] = ourRim[i];
        }
    const auto worldY = [&](usize m, int k) { return -cube[m]->height[k] * 0.1f + (who[m] == 2 ? lift : 0.0f); };
    const auto kept = [&](usize m) { return who[m] != 0 && !isRim[m] && cube[m]->tileUp >= 0; };
    // From each map's real ground: the distance (steps), its mean height (world y) and its top.
    struct Near {
        int d = 1 << 20;
        float y = 0.0f;
        i32 top = -1;
    };
    const auto spread = [&](u8 side) {
        std::vector<Near> out(N);
        std::deque<usize> q;
        for (usize m = 0; m < N; ++m)
            if (who[m] == side && kept(m)) {
                out[m].d = 0;
                out[m].y = (worldY(m, 0) + worldY(m, 1) + worldY(m, 2) + worldY(m, 3)) * 0.25f;
                out[m].top = cube[m]->tileUp;
                q.push_back(m);
            }
        while (!q.empty()) {
            const usize m = q.front();
            q.pop_front();
            const int X = static_cast<int>(m % W), Y = static_cast<int>(m / W);
            const int nb[4][2] = {{X - 1, Y}, {X + 1, Y}, {X, Y - 1}, {X, Y + 1}};
            for (const auto& p : nb) {
                if (p[0] < 0 || p[1] < 0 || p[0] >= W || p[1] >= H) continue;
                const usize j = static_cast<usize>(p[1]) * W + p[0];
                if (out[j].d <= out[m].d + 1 || out[m].d + 1 > reach) continue;
                out[j] = {out[m].d + 1, out[m].y, out[m].top};
                q.push_back(j);
            }
        }
        return out;
    };
    const std::vector<Near> nO = spread(1), nT = spread(2);
    // The rim cells within reach of both: their height, one function of the place.
    std::vector<float> val(N, 0.0f);
    std::vector<u8> blended(N, 0);
    usize count = 0;
    for (usize m = 0; m < N; ++m) {
        if (who[m] == 0 || !isRim[m] || nO[m].d > reach || nT[m].d > reach) continue;
        // only the joint between the two walkable edges: where a rim runs deeper (Izlude's cliffs down to the sea)
        // it keeps its own shape and pictures (S. 15.12: «в излюде, вместо склонов лишние текстуры»)
        if (nO[m].d + nT[m].d > kJointSpan) continue;
        const float t = static_cast<float>(nO[m].d) / static_cast<float>(nO[m].d + nT[m].d);
        const float s = t * t * (3.0f - 2.0f * t);
        val[m] = nO[m].y + (nT[m].y - nO[m].y) * s;
        blended[m] = 1;
        ++count;
    }
    // Where the two maps' cells meet (real ground docked to real ground, or a rim cell), their shared corners at one
    // height -- no crack between the grids (there are no walls between two maps).
    const auto stitch = [&]() -> usize {
    usize stitched = 0;
    for (int cy = y0; cy <= y1; ++cy)
        for (int cx = x0; cx <= x1; ++cx) {
            usize ms[4];
            int ks[4], n = 0;
            bool one = false, two = false;
            for (int k = 0; k < 4; ++k) {
                const int X = cx - (k & 1), Y = cy - (k >> 1);
                if (X < x0 || Y < y0 || X >= x1 || Y >= y1) continue;
                const usize m = mi(X, Y);
                if (who[m] == 0 || !cube[m] || cube[m]->tileUp < 0) continue;
                (who[m] == 1 ? one : two) = true;
                ms[n] = m, ks[n] = k, ++n;
            }
            if (!one || !two) continue;
            float sum = 0.0f;
            for (int j = 0; j < n; ++j) sum += worldY(ms[j], ks[j]);
            const float y = sum / static_cast<float>(n);
            for (int j = 0; j < n; ++j)
                cube[ms[j]]->height[ks[j]] = -(y - (who[ms[j]] == 2 ? lift : 0.0f)) * 10.0f;
            ++stitched;
        }
    return stitched ? 1 : 0;
    };
    if (count == 0) { const usize st = stitch(); return covered ? covered : st; }  // stitched only: 1, to apply it
    // Corners: a real cell's own height where one meets it, else the mean of the rim cells round it.
    const auto cornerY = [&](int cx, int cy) {
        float keptSum = 0.0f, blendSum = 0.0f;
        int keptN = 0, blendN = 0;
        for (int k = 0; k < 4; ++k) {
            const int X = cx - (k & 1), Y = cy - (k >> 1);
            if (X < x0 || Y < y0 || X >= x1 || Y >= y1) continue;
            const usize m = mi(X, Y);
            if (kept(m)) keptSum += worldY(m, k), ++keptN;
            else if (blended[m]) blendSum += val[m], ++blendN;
        }
        return keptN ? keptSum / static_cast<float>(keptN) : blendSum / static_cast<float>(std::max(blendN, 1));
    };
    std::vector<float> newY(N * 4, 0.0f);
    for (int Y = y0; Y < y1; ++Y)
        for (int X = x0; X < x1; ++X) {
            const usize m = mi(X, Y);
            if (!blended[m]) continue;
            for (int k = 0; k < 4; ++k) newY[m * 4 + static_cast<usize>(k)] = cornerY(X + (k & 1), Y + (k >> 1));
        }
    // A rim cell's top: its map's nearest real cell's picture, without that cell's baked light (its shadows -- a wall's
    // merlons -- repeated down the rim as stripes, S. 15.12): a copy of the surface with no lightmap, once per surface.
    std::map<std::pair<int, i32>, i32> unlit;
    const auto unlitTop = [&](int side, i32 top) -> i32 {
        Gnd& g = side == 1 ? ours : theirs;
        std::vector<GndSurface>& sf = g.surfacesMutable();
        if (top < 0 || static_cast<usize>(top) >= sf.size() || sf[static_cast<usize>(top)].lightmapId < 0) return top;
        const auto key = std::make_pair(side, top);
        if (auto it = unlit.find(key); it != unlit.end()) return it->second;
        GndSurface c = sf[static_cast<usize>(top)];
        c.lightmapId = -1;
        sf.push_back(c);
        const i32 id = static_cast<i32>(sf.size() - 1);
        unlit[key] = id;
        return id;
    };
    for (int Y = y0; Y < y1; ++Y)
        for (int X = x0; X < x1; ++X) {
            const usize m = mi(X, Y);
            if (!blended[m]) continue;
            GndCube& c = *cube[m];
            const float lf = who[m] == 2 ? lift : 0.0f;
            for (int k = 0; k < 4; ++k) c.height[k] = -(newY[m * 4 + static_cast<usize>(k)] - lf) * 10.0f;
            c.tileUp = unlitTop(who[m], who[m] == 1 ? nO[m].top : nT[m].top);
        }
    // Walls round a slope cell towards the same map's cells: where the slope meets a cell kept as it was (a deeper
    // rim's cliff, the real ground) their edges can differ in height -- a wall there (its own if it had one, else the
    // slope's top), else a hole (S. 15.12, 0.0.264: «у соседей много пробелов»). Between two slope cells the edges
    // match and the wall is flat (none drawn).
    const auto wallOf = [&](usize m, i32 own) { return own >= 0 ? own : cube[m]->tileUp; };
    for (int Y = y0; Y < y1; ++Y)
        for (int X = x0; X < x1; ++X) {
            const usize m = mi(X, Y);
            if (!blended[m]) continue;
            GndCube& c = *cube[m];
            const auto same = [&](int x, int y) {
                if (x < x0 || y < y0 || x >= x1 || y >= y1) return false;
                const usize j = mi(x, y);
                return who[j] == who[m] && cube[j] && cube[j]->tileUp >= 0;
            };
            c.tileRight = same(X + 1, Y) && !blended[mi(X + 1, Y)] ? wallOf(m, c.tileRight) : -1;
            c.tileFront = same(X, Y + 1) && !blended[mi(X, Y + 1)] ? wallOf(m, c.tileFront) : -1;
            if (same(X - 1, Y) && !blended[mi(X - 1, Y)]) {
                GndCube& l = *cube[mi(X - 1, Y)];
                l.tileRight = wallOf(mi(X - 1, Y), l.tileRight);
            }
            if (same(X, Y - 1) && !blended[mi(X, Y - 1)]) {
                GndCube& d = *cube[mi(X, Y - 1)];
                d.tileFront = wallOf(mi(X, Y - 1), d.tileFront);
            }
        }
    stitch();
    return count + covered;
}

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
