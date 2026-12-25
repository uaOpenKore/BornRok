#include "world/ModelFoot.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>

#include "core/math/Math.hpp"

namespace uaro {
namespace {
constexpr f32 kPushReach = 1.6f;  // the furthest GroundMesh pushes the rock, in cells

// A model's corners, three a triangle, set on its origin as ModelRenderer bakes them (a turning node stands at rest).
std::vector<Vec3> modelTriangles(const Rsm& rsm) {
    const auto& nodes = rsm.nodes();
    std::unordered_map<std::string, usize> byName;
    for (usize i = 0; i < nodes.size(); ++i) byName[nodes[i].name] = i;
    std::vector<Vec3> out;
    for (usize i = 0; i < nodes.size(); ++i) {
        Mat4 m = Mat4::identity();
        usize at = i;
        for (usize depth = 0; depth <= nodes.size(); ++depth) {  // up the parents; a broken file may go in circles
            const RsmNode& n = nodes[at];
            Mat4 local = Mat4::translation({n.pos[0], n.pos[1], n.pos[2]});
            if (n.rotAngle != 0.0f)
                local = local * Mat4::rotationAxis(n.rotAngle, {n.rotAxis[0], n.rotAxis[1], n.rotAxis[2]});
            m = local * Mat4::scaling({n.scale[0], n.scale[1], n.scale[2]}) * m;
            const auto p = byName.find(n.parentName);
            if (p == byName.end() || p->second == at) break;
            at = p->second;
        }
        const RsmNode& n = nodes[i];
        if (nodes.size() > 1) m = m * Mat4::translation({n.offset[0], n.offset[1], n.offset[2]});
        Mat4 turn = Mat4::identity();
        for (int c = 0; c < 3; ++c)
            for (int r = 0; r < 3; ++r) turn.at(c, r) = n.mat3[c * 3 + r];
        m = m * turn;
        for (const RsmFace& f : n.faces) {
            if (f.vertIdx[0] >= n.vertices.size() || f.vertIdx[1] >= n.vertices.size() || f.vertIdx[2] >= n.vertices.size())
                continue;
            for (const auto k : f.vertIdx) {
                const auto& v = n.vertices[k];
                const Vec4 w = m * Vec4{v[0], v[1], v[2], 1.0f};
                out.push_back({w.x, w.y, w.z});
            }
        }
    }
    if (out.empty()) return out;
    Vec3 lo = out[0], hi = out[0];
    for (const Vec3& v : out) {
        lo.x = std::min(lo.x, v.x), hi.x = std::max(hi.x, v.x);
        lo.z = std::min(lo.z, v.z), hi.z = std::max(hi.z, v.z);
        hi.y = std::max(hi.y, v.y);
    }
    for (Vec3& v : out) v.x -= (lo.x + hi.x) * 0.5f, v.y -= hi.y, v.z -= (lo.z + hi.z) * 0.5f;
    return out;
}
} // namespace

void keepUnderModels(std::vector<u8>& corners, const Gnd& gnd, const std::vector<std::pair<RswModel, int>>& placements,
                     const std::vector<Rsm>& models) {
    const i32 w = static_cast<i32>(gnd.width()), h = static_cast<i32>(gnd.height());
    const usize row = static_cast<usize>(w) + 1;
    if (w == 0 || h == 0 || corners.size() != row * (static_cast<usize>(h) + 1)) return;
    if (gnd.cubes().size() < static_cast<usize>(w) * static_cast<usize>(h)) return;
    const auto keep = [&](i32 x, i32 y) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        const usize at = static_cast<usize>(y) * row + static_cast<usize>(x);
        corners[at] = corners[at + 1] = corners[at + row] = corners[at + row + 1] = 0;
    };
    std::vector<std::vector<Vec3>> shapes(models.size());
    std::vector<u8> made(models.size(), 0);
    std::vector<Vec3> at;
    std::vector<std::pair<i32, i32>> cells;
    for (const auto& [obj, index] : placements) {
        if (index < 0 || static_cast<usize>(index) >= models.size()) continue;
        const usize mi = static_cast<usize>(index);
        if (!made[mi]) shapes[mi] = modelTriangles(models[mi]), made[mi] = 1;
        const Mat4 place =  // ModelRenderer's, without the mirroring of the drawn map: here x is the GND's
            Mat4::translation({obj.pos[0] * 0.1f + static_cast<f32>(w) * 0.5f, -obj.pos[1] * 0.1f,
                               obj.pos[2] * 0.1f + static_cast<f32>(h) * 0.5f}) *
            Mat4::rotationZ(-radians(obj.rot[2])) * Mat4::rotationX(-radians(obj.rot[0])) *
            Mat4::rotationY(radians(obj.rot[1])) *
            Mat4::scaling({obj.scale[0] * 0.1f, obj.scale[1] * -0.1f, obj.scale[2] * 0.1f});
        at.clear();
        for (const Vec3& v : shapes[mi]) {
            const Vec4 p = place * Vec4{v.x, v.y, v.z, 1.0f};
            at.push_back({p.x, p.y, p.z});
        }
        cells.clear();
        for (usize t = 0; t + 2 < at.size(); t += 3) {
            const auto [x0, x1] = std::minmax({at[t].x, at[t + 1].x, at[t + 2].x});
            const auto [y0, y1] = std::minmax({at[t].y, at[t + 1].y, at[t + 2].y});
            const auto [z0, z1] = std::minmax({at[t].z, at[t + 1].z, at[t + 2].z});
            if (!(x1 >= 0.0f && z1 >= 0.0f && x0 < static_cast<f32>(w) && z0 < static_cast<f32>(h))) continue;
            const i32 cx1 = static_cast<i32>(std::min(x1, static_cast<f32>(w - 1)));
            const i32 cz1 = static_cast<i32>(std::min(z1, static_cast<f32>(h - 1)));
            for (i32 cz = static_cast<i32>(std::max(z0, 0.0f)); cz <= cz1; ++cz)
                for (i32 cx = static_cast<i32>(std::max(x0, 0.0f)); cx <= cx1; ++cx) {
                    const GndCube& c = gnd.cubes()[static_cast<usize>(cz) * static_cast<usize>(w) + static_cast<usize>(cx)];
                    const auto [high, low] = std::minmax({c.height[0], c.height[1], c.height[2], c.height[3]});  // up = -h
                    if (y1 >= low * -0.1f - kPushReach && y0 <= high * -0.1f + kPushReach)
                        cells.emplace_back(cx, cz);
                }
        }
        if (cells.empty()) continue;
        i32 lx = w, ly = h, hx = 0, hy = 0;
        for (const auto& [x, y] : cells) lx = std::min(lx, x), hx = std::max(hx, x), ly = std::min(ly, y), hy = std::max(hy, y);
        const i32 ring = hx - lx >= 2 || hy - ly >= 2 ? 1 : 0;
        std::sort(cells.begin(), cells.end());
        cells.erase(std::unique(cells.begin(), cells.end()), cells.end());
        for (const auto& [x, y] : cells)
            for (i32 dy = -ring; dy <= ring; ++dy)
                for (i32 dx = -ring; dx <= ring; ++dx) keep(x + dx, y + dy);
    }
}

} // namespace uaro
