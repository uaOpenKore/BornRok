// Ported from uaRO Graphics (ragnarok-graphics, MIT) src/core/world_place.cpp, 3.0.24-beta.63.
#include "world/WorldPlace.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>


namespace uaro::worldplace {
namespace {

enum class Side { West, East, South, North, None };

// the edge of a w x h map the cell (x, y) lies within `reach` of - the nearest - or None further in
Side exitOf(int x, int y, int w, int h, int reach) {
    const int d[4] = {x, w - x, y, h - y};
    int best = 0;
    for (int k = 1; k < 4; ++k)
        if (d[k] < d[best]) best = k;
    return d[best] <= reach ? Side(best) : Side::None;
}

// how far the cell (x, y) of a w x h map lies from the edge facing a map it was entered from across `s`
int fromFacing(Side s, int x, int y, int w, int h) {
    switch (s) {
        case Side::South: return h - y;  // we left south: it lies south, we come in at its north edge
        case Side::North: return y;
        case Side::West: return w - x;
        case Side::East: return x;
        default: return 1 << 30;
    }
}

float overlap(float a0, float a1, float b0, float b1) { return std::min(a1, b1) - std::max(a0, b0); }

// the share of a w x h map with its middle at (x, z) that lies over a bw x bh one with its middle at (bx, bz)
float overShare(float x, float z, int w, int h, float bx, float bz, int bw, int bh) {
    const float ox = overlap(x - float(w) * 0.5f, x + float(w) * 0.5f, bx - float(bw) * 0.5f, bx + float(bw) * 0.5f);
    const float oz = overlap(z - float(h) * 0.5f, z + float(h) * 0.5f, bz - float(bh) * 0.5f, bz + float(bh) * 0.5f);
    return ox > 0.0f && oz > 0.0f && w > 0 && h > 0 ? ox * oz / (float(w) * float(h)) : 0.0f;
}

}  // namespace

void place(const Map& ours, std::vector<Map>& theirs, const std::vector<Link>& links) {
    const size_t n = theirs.size();
    std::vector<uint8_t> placed(n, 0);
    for (Map& m : theirs) m.via = 0, m.keep = true;
    const auto mapAt = [&](int i) -> const Map& { return i < 0 ? ours : theirs[size_t(i)]; };
    const auto middleOf = [&](int i, float& x, float& z) {
        x = i < 0 ? 0.0f : theirs[size_t(i)].dx;
        z = i < 0 ? 0.0f : theirs[size_t(i)].dz;
    };
    const auto indexOf = [&](const std::string& name) {
        for (size_t i = 0; i < n; ++i)
            if (theirs[i].map == name) return int(i);
        return -1;
    };
    // 1. by the warps, from ours outwards: a map one leads to across an edge of one placed - their edges touching,
    // along it the warp's cell beside its landing
    std::deque<int> todo{-1};
    while (!todo.empty()) {
        const int p = todo.front();
        todo.pop_front();
        const Map& at = mapAt(p);
        float px = 0, pz = 0;
        middleOf(p, px, pz);
        for (const Link& k : links) {
            int q = -1, ax = 0, ay = 0, bx = 0, by = 0;
            if (k.from == at.map)
                q = indexOf(k.to), ax = k.x, ay = k.y, bx = k.tx, by = k.ty;
            else if (k.to == at.map)
                q = indexOf(k.from), ax = k.tx, ay = k.ty, bx = k.x, by = k.y;
            if (q < 0 || placed[size_t(q)]) continue;
            Map& m = theirs[size_t(q)];
            // one end near its edge, the other no further than kLandReach from the facing one - either way round, so
            // the pair places the two maps the same from both (S. 17.12: ve_fild05 69 cells in, ve_fild03 42)
            const Side s = exitOf(ax, ay, at.w, at.h, kLandReach);
            if (s == Side::None) continue;
            const int near = fromFacing(s == Side::South ? Side::North : s == Side::North ? Side::South
                                        : s == Side::West ? Side::East : Side::West, ax, ay, at.w, at.h);
            const int their = fromFacing(s, bx, by, m.w, m.h);
            if (!((near <= kExitReach && their <= kLandReach) || (their <= kExitReach && near <= kLandReach))) continue;
            float dx = 0, dz = 0;
            if (s == Side::South || s == Side::North) {
                dx = px + (float(ax) - float(at.w) * 0.5f) - (float(bx) - float(m.w) * 0.5f);
                dz = pz + (s == Side::South ? -1.0f : 1.0f) * float(at.h + m.h) * 0.5f;
            } else {
                dz = pz + (float(ay) - float(at.h) * 0.5f) - (float(by) - float(m.h) * 0.5f);
                dx = px + (s == Side::West ? -1.0f : 1.0f) * float(at.w + m.w) * 0.5f;
            }
            if (std::fabs(dx - m.dx) > kWarpAside || std::fabs(dz - m.dz) > kWarpAside) continue;  // not this edge
            bool over = overShare(dx, dz, m.w, m.h, 0.0f, 0.0f, ours.w, ours.h) > kMostOver;
            for (size_t o = 0; o < n && !over; ++o)
                over = placed[o] && overShare(dx, dz, m.w, m.h, theirs[o].dx, theirs[o].dz, theirs[o].w,
                                              theirs[o].h) > kMostOver;
            if (over) continue;  // where another lies already: the world is not flat here
            m.dx = dx, m.dz = dz, m.via = 2;
            placed[size_t(q)] = 1;
            todo.push_back(q);
        }
    }
    // 2. the others touching the placed maps they lie beside on the sheet: first those beside ours, then the rest by
    // any placed one (a corner's by its two sides' fields), ours' corner when nothing else
    const auto touch = [&](Map& m, int p, bool& xDone, bool& zDone) {
        const Map& b = mapAt(p);
        float bx = 0, bz = 0;
        middleOf(p, bx, bz);
        if (!xDone && overlap(m.t, m.t + m.sh, b.t, b.t + b.sh) > 1.0f) {
            if (std::fabs(m.l - (b.l + b.sw)) <= kSheetSlack)
                m.dx = bx + float(b.w + m.w) * 0.5f, xDone = true;
            else if (std::fabs(m.l + m.sw - b.l) <= kSheetSlack)
                m.dx = bx - float(b.w + m.w) * 0.5f, xDone = true;
        }
        if (!zDone && overlap(m.l, m.l + m.sw, b.l, b.l + b.sw) > 1.0f) {  // the sheet's y down: below it is south
            if (std::fabs(m.t - (b.t + b.sh)) <= kSheetSlack)
                m.dz = bz - float(b.h + m.h) * 0.5f, zDone = true;
            else if (std::fabs(m.t + m.sh - b.t) <= kSheetSlack)
                m.dz = bz + float(b.h + m.h) * 0.5f, zDone = true;
        }
    };
    for (int pass = 0; pass < 2; ++pass)
        for (size_t i = 0; i < n; ++i) {
            if (placed[i]) continue;
            Map& m = theirs[i];
            bool xDone = false, zDone = false;
            touch(m, -1, xDone, zDone);
            for (size_t p = 0; pass == 1 && p < n && !(xDone && zDone); ++p)
                if (placed[p] && p != i) touch(m, int(p), xDone, zDone);
            if (pass == 1 && !xDone && !zDone) {  // a corner of ours on the sheet
                const bool east = std::fabs(m.l - (ours.l + ours.sw)) <= kSheetSlack;
                const bool west = std::fabs(m.l + m.sw - ours.l) <= kSheetSlack;
                const bool south = std::fabs(m.t - (ours.t + ours.sh)) <= kSheetSlack;
                const bool north = std::fabs(m.t + m.sh - ours.t) <= kSheetSlack;
                if ((east || west) && (south || north)) {
                    m.dx = (east ? 1.0f : -1.0f) * float(ours.w + m.w) * 0.5f;
                    m.dz = (north ? 1.0f : -1.0f) * float(ours.h + m.h) * 0.5f;
                    xDone = zDone = true;
                }
            }
            if (xDone || zDone) m.via = 1, placed[i] = 1;
        }
    // 3. kept: by the warps' first, then the touching ones', then the sheet's - none over ours or one kept before it
    for (int via = 2; via >= 0; --via)
        for (size_t i = 0; i < n; ++i) {
            Map& m = theirs[i];
            if (m.via != via) continue;
            m.keep = overShare(m.dx, m.dz, m.w, m.h, 0.0f, 0.0f, ours.w, ours.h) <= kMostOver;
            for (size_t o = 0; o < n && m.keep; ++o)
                if (o != i && theirs[o].keep && (theirs[o].via > via || (theirs[o].via == via && o < i)))
                    m.keep = overShare(m.dx, m.dz, m.w, m.h, theirs[o].dx, theirs[o].dz, theirs[o].w, theirs[o].h) <=
                             kMostOver;
        }
}

}  // namespace uaro::worldplace
