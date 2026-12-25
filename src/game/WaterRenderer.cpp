#include "game/WaterRenderer.hpp"

#include "render/TexCompress.hpp"

#include <cstring>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>

#include "app/Application.hpp"
#include "core/Log.hpp"
#include "render/SamplerFilter.hpp"  // g_waterRipples
#include "render/SharedTextures.hpp"
#include "render/Texture.hpp"  // texup: the water frames' lazy x2
#include "upscale/Upscaler.hpp"
#include "render/Shader.hpp"
#include "world/MapData.hpp"
#include "world/WaterShore.hpp"

#include "formats/ImageIO.hpp"

namespace uaro {

namespace {
struct WVertex {
    f32 x, y, z, u, v;
    f32 depth, slope;  // of the ground under it (WaterShore.hpp)
    u32 sides;         // distances to the cell's sides x, x + 1, y, y + 1 with a wall, 255 = none: a byte each
};
constexpr f32 kOpenDepth = 3.0f;  // the strips to the horizon and the walls between maps: open water, no shore
constexpr u32 kNoSides = 0xffffffffu;

bgfx::VertexLayout waterLayout() {
    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Uint8, true)
        .end();
    return layout;
}
constexpr float kWaterAlpha = 0.55f;  // surface translucency
// 워터 (water texture folder), EUC-KR.
const char* const kWaterDir = "data/texture/\xbf\xf6\xc5\xcd/";

std::optional<Image> decodeFrame(const std::vector<u8>& bytes) {
    auto img = decodeImage(bytes);  // JPG/PNG/BMP/TGA by magic (water textures are usually JPG)
    if (!img || !img->valid()) return std::nullopt;
    // Texture size cap (g_texMaxDim): 32 animation frames of 512^2-1024^2 are 32-128 MB uncapped.
    downscaleToMaxDim(*img, static_cast<u32>(std::max(0, g_texMaxDim)));
    return img;
}
bgfx::TextureHandle frameTexture(const Image* img) {
    if (!img || !img->valid()) return BGFX_INVALID_HANDLE;
    // Default (wrap) sampling so the tiled UVs repeat the texture across the map.
    return bgfx::createTexture2D(
        static_cast<u16>(img->width), static_cast<u16>(img->height), false, 1,
        bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_NONE,
        bgfx::copy(img->rgba.data(), static_cast<u32>(img->rgba.size())));
}
// The frames are the same for every map with that water type: shared (S. 16.12: «все ассеты должны идти через кеш»;
// 0.0.294 log: 31 MB of frames per map with water). By the frame's place in the animation.
std::string frameKey(int type, usize i) { return shared_tex::key('w', std::to_string(type) + "#" + std::to_string(i)); }

// Shared under its place in the animation; the one kept (not another map's same frame) goes to the lazy x2 with the
// location's textures (S. 20.12).
std::string frameName(int type, int nn);
bgfx::TextureHandle publishFrame(int type, usize i, bgfx::TextureHandle t, const Image& img) {
    const bgfx::TextureHandle p = shared_tex::publish(frameKey(type, i), t, img.rgba.size());
    if (p.idx == t.idx)
        texup::adopt(p, img.rgba.data(), static_cast<u16>(img.width), static_cast<u16>(img.height), texup::kWrap,
                     upscale::kPrioMap, upscale::sourceId("water:" + frameName(type, static_cast<int>(i))));
    return p;
}

std::string frameName(int type, int nn) {
    char name[32];
    std::snprintf(name, sizeof(name), "water%d%02d.jpg", type, nn);
    return std::string(kWaterDir) + name;
}
}  // namespace

std::vector<Image> WaterRenderer::decodeFrames(const Vfs& vfs, const MapData& map) {
    std::vector<Image> out;
    bool under = false;  // any ground below the water level (up is -h)? A dry map decodes nothing
    for (const GndCube& c : map.gnd.cubes())
        for (float h : c.height) under = under || h > map.rsw.water().level;
    if (!under) return out;
    const int type = std::clamp(map.rsw.water().type, 0, 7);
    if (shared_tex::has(frameKey(type, 31))) return out;  // all resident for another map: load() takes those
    for (int nn = 0; nn < 32; ++nn)
        if (auto bytes = vfs.readPreferPng(frameName(type, nn)))  // hi-res .png over .jpg (S.)
            if (auto img = decodeFrame(*bytes)) out.push_back(std::move(*img));
    return out;
}

std::shared_ptr<WaterRenderer::Mesh> WaterRenderer::buildMesh(const MapData& map) {
    // Water plane Y uses the same -h*0.1 world convention as the ground/models, so it
    // sits in one Y space with the terrain. Span the whole map in X/Z.
    const float waterY = -map.rsw.water().level * 0.1f;
    const u32 W = map.gnd.width(), H = map.gnd.height();
    if (W == 0 || H == 0 || map.ground.vertices.empty()) {
        return nullptr;
    }
    // Build the water surface PER CELL, exactly like roBrowser (Ground.js compile): a cell gets a
    // water quad only when it has a top face AND at least one corner dips below the water plane
    // (height > level - waveHeight in RO's raw height units -> the ground there sits under the
    // surface). This replaces the old single map-wide quad + terrain min/max cull, which could only
    // flood or hide the whole map and so missed canal maps where water fills just the sunken
    // channels (ptr_sewb1 — S.: "в каналах должна быть вода"). Indoor maps whose leftover water.level
    // is under every floor produce no qualifying cells, so they stay dry with no special-case.
    const auto& cubes = map.gnd.cubes();
    if (cubes.size() < static_cast<usize>(W) * H) {
        return nullptr;
    }
    const float level = map.rsw.water().level;
    const float threshold = level - map.rsw.water().waveHeight;  // corner above this => underwater
    auto urepeat = [](u32 a) { return static_cast<float>(a % 5) / 5.0f; };  // texture tiles every 5 cells
    auto out = std::make_shared<Mesh>();
    const std::vector<WaterShoreCell> shore = waterShore(map.gnd, level);
    std::vector<WVertex> verts;
    std::vector<u32> idx;
    // Diagnostics (S.: canal water not appearing) -- the GND height range vs the water level tells us
    // at a glance whether ANY cell is underwater and whether the height sign is what we expect.
    float minH = 1e9f, maxH = -1e9f;
    u32 topCells = 0, underCells = 0;
    std::vector<u8> wet(static_cast<usize>(W) * H, 0);  // cells that got a water quad
    for (u32 y = 0; y < H; ++y) {
        for (u32 x = 0; x < W; ++x) {
            const GndCube& c = cubes[x + y * W];
            for (int k = 0; k < 4; ++k) { minH = std::min(minH, c.height[k]); maxH = std::max(maxH, c.height[k]); }
            const bool under = c.height[0] > threshold || c.height[1] > threshold ||
                               c.height[2] > threshold || c.height[3] > threshold;
            if (under) ++underCells;
            if (c.tileUp < 0) continue;  // no top surface -> no water (roBrowser gates on tile_up)
            ++topCells;
            if (!under) continue;  // this cell's ground stays above the water plane
            wet[x + y * W] = 1;
            out->quadCell.push_back(x + y * W);
            // Mirror X exactly like GroundMesh (xm = W - x) -- it bakes an X flip into the terrain for
            // the original client's handedness. The old map-wide quad spanned 0..W symmetrically so the
            // flip didn't matter, but a PER-CELL quad must sit on the mirrored cell or it lands on the
            // dry walkway (mirror image of the channel) and is hidden under the terrain (S.: no canal water).
            const float x0 = static_cast<float>(W - x), x1 = static_cast<float>(W - (x + 1));
            const float z0 = static_cast<float>(y), z1 = z0 + 1.0f;
            const float u0 = urepeat(x);
            float u1 = urepeat(x + 1);
            if (u1 == 0.0f) u1 = 1.0f;  // ||1 wrap so a quad ending on a 5-cell boundary spans a full tile
            const float v0 = urepeat(y);
            float v1 = urepeat(y + 1);
            if (v1 == 0.0f) v1 = 1.0f;
            const u32 b = static_cast<u32>(verts.size());
            const WaterShoreCell& sc = shore[x + y * W];
            const auto vert = [&](float px, float pz, float pu, float pv, usize k) {  // k = the ground cell's corner
                const bool right = (k & 1) != 0, far = (k & 2) != 0;
                const u32 sides = (sc.wallLeft && !right ? 0u : 0xffu) | (sc.wallRight && right ? 0u : 0xff00u) |
                                  (sc.wallNear && !far ? 0u : 0xff0000u) | (sc.wallFar && far ? 0u : 0xff000000u);
                verts.push_back({px, waterY, pz, pu, pv, sc.depth[k], sc.slope[k], sides});
            };
            vert(x0, z0, u0, v0, 0);
            vert(x1, z0, u1, v0, 1);
            vert(x1, z1, u1, v1, 3);
            vert(x0, z1, u0, v1, 2);
            idx.push_back(b + 0); idx.push_back(b + 1); idx.push_back(b + 2);
            idx.push_back(b + 0); idx.push_back(b + 2); idx.push_back(b + 3);
        }
    }
    // Water by the map's edge goes on to the horizon (S. 15.12: «если вода у края, то её нужно продолжать до
    // горизонта»): from the outermost water cell within kEdgeReach of an edge, a strip out to kHorizon cells past
    // it, per column/row, and the corner squares where both sides go on. The ground in between (the healed rim)
    // stands above the plane and hides it; so does a neighbour map's ground drawn beside us.
    u32 edgeStrips = 0;
    out->w = W;
    out->h = H;
    out->waterY = waterY;
    out->cellIdx = static_cast<u32>(idx.size());
    if (!verts.empty()) {
        constexpr int kEdgeReach = 20;
        constexpr float kHorizon = 150.0f;  // gnd cubes = 300 cells (S. 16.12: «до 300 клеток»; was 1000 = 2000)
        const int iW = static_cast<int>(W), iH = static_cast<int>(H);
        auto isWet = [&](int x, int y) { return wet[static_cast<usize>(x) + static_cast<usize>(y) * W] != 0; };
        // a rectangle in cell space [cx0,cx1] x [cz0,cz1] (cx unmirrored), UVs continuous with the cells' tiling
        // strips by the side they go out from (bits: 1 world z low, 2 z high, 4 world x high = cell x low, 8 world
        // x low): drawn only where no other map lies beside that side (render's edgeBlock)
        std::vector<std::pair<u8, std::vector<u32>>> groups;
        auto groupIdx = [&](u8 mask) -> std::vector<u32>& {
            for (auto& g : groups)
                if (g.first == mask) return g.second;
            groups.push_back({mask, {}});
            return groups.back().second;
        };
        u8 cur = 0;
        auto quad = [&](float cx0, float cx1, float cz0, float cz1) {
            out->stripDefs.push_back({cx0, cx1, cz0, cz1, cur});
            const float wx0 = static_cast<float>(W) - cx0, wx1 = static_cast<float>(W) - cx1;
            const u32 b = static_cast<u32>(verts.size());
            verts.push_back({wx0, waterY, cz0, cx0 / 5.0f, cz0 / 5.0f, kOpenDepth, 0.0f, kNoSides});
            verts.push_back({wx1, waterY, cz0, cx1 / 5.0f, cz0 / 5.0f, kOpenDepth, 0.0f, kNoSides});
            verts.push_back({wx1, waterY, cz1, cx1 / 5.0f, cz1 / 5.0f, kOpenDepth, 0.0f, kNoSides});
            verts.push_back({wx0, waterY, cz1, cx0 / 5.0f, cz1 / 5.0f, kOpenDepth, 0.0f, kNoSides});
            std::vector<u32>& gi = groupIdx(cur);
            gi.push_back(b + 0); gi.push_back(b + 1); gi.push_back(b + 2);
            gi.push_back(b + 0); gi.push_back(b + 2); gi.push_back(b + 3);
            ++edgeStrips;
        };
        bool low0 = false, lowW = false, highW = false, high0 = false;  // corner flags: (x side, z side)
        bool zLo0 = false, zLoW = false, zHi0 = false, zHiW = false;
        for (int x = 0; x < iW; ++x) {
            for (int y = 0; y < std::min(kEdgeReach, iH); ++y)
                if (isWet(x, y)) {
                    out->edgeCells[0].push_back(static_cast<u32>(x));
                    cur = 1;
                    quad(static_cast<float>(x), static_cast<float>(x + 1), -kHorizon, static_cast<float>(y));
                    if (x == 0) zLo0 = true;
                    if (x == iW - 1) zLoW = true;
                    break;
                }
            for (int y = iH - 1; y >= std::max(0, iH - kEdgeReach); --y)
                if (isWet(x, y)) {
                    out->edgeCells[1].push_back(static_cast<u32>(x));
                    cur = 2;
                    quad(static_cast<float>(x), static_cast<float>(x + 1), static_cast<float>(y + 1), iH + kHorizon);
                    if (x == 0) zHi0 = true;
                    if (x == iW - 1) zHiW = true;
                    break;
                }
        }
        for (int y = 0; y < iH; ++y) {
            for (int x = 0; x < std::min(kEdgeReach, iW); ++x)
                if (isWet(x, y)) {
                    out->edgeCells[2].push_back(static_cast<u32>(y));
                    cur = 4;
                    quad(-kHorizon, static_cast<float>(x), static_cast<float>(y), static_cast<float>(y + 1));
                    if (y == 0) low0 = true;
                    if (y == iH - 1) high0 = true;
                    break;
                }
            for (int x = iW - 1; x >= std::max(0, iW - kEdgeReach); --x)
                if (isWet(x, y)) {
                    out->edgeCells[3].push_back(static_cast<u32>(y));
                    cur = 8;
                    quad(static_cast<float>(x + 1), iW + kHorizon, static_cast<float>(y), static_cast<float>(y + 1));
                    if (y == 0) lowW = true;
                    if (y == iH - 1) highW = true;
                    break;
                }
        }
        // the corners: open water past both edges there
        if (zLo0 && low0) { cur = 1 | 4; quad(-kHorizon, 0.0f, -kHorizon, 0.0f); }
        if (zLoW && lowW) { cur = 1 | 8; quad(static_cast<float>(iW), iW + kHorizon, -kHorizon, 0.0f); }
        if (zHi0 && high0) { cur = 2 | 4; quad(-kHorizon, 0.0f, static_cast<float>(iH), iH + kHorizon); }
        if (zHiW && highW) { cur = 2 | 8; quad(static_cast<float>(iW), iW + kHorizon, static_cast<float>(iH), iH + kHorizon); }
        out->cellIdx = static_cast<u32>(idx.size());
        for (auto& [mask, gi] : groups) {
            out->strips.push_back({mask, static_cast<u32>(idx.size()), static_cast<u32>(gi.size())});
            idx.insert(idx.end(), gi.begin(), gi.end());
        }
    }
    if (verts.empty()) {
        // underCells>0 but no quads => the underwater cells lack a top tile (channel bottom is an RSM
        // model, not GND). underCells==0 with maxH<=level => nothing dips below; if maxH is well above
        // level the sign/scale would be wrong (it isn't -- see below), so this is genuinely a dry GND.
        log::info("WaterRenderer: no water. level={} threshold={} GND height range [{}..{}] "
                  "underwaterCells={} cellsWithTopTile={}",
                  level, threshold, minH, maxH, underCells, topCells);
        return out;  // empty: worked out, load() does not look again
    }
    out->edgeStrips = edgeStrips;
    out->wet = std::move(wet);
    out->idx = std::move(idx);
    out->vb.resize(verts.size() * sizeof(WVertex));
    std::memcpy(out->vb.data(), verts.data(), out->vb.size());
    return out;
}

bool WaterRenderer::load(Application& app, const MapData& map, std::vector<Image>* pre, std::shared_ptr<Mesh> mesh) {
    // Pair fs_sprite3d with vs_sprite3d, NOT vs_model: vs_model emits v_wnormal/v_wtangent varyings
    // that fs_sprite3d doesn't read, so that program fails to LINK on strict backends (DX11) and the
    // water silently vanished (S. log: "createProgram vs_model+fs_sprite3d FAILED (dx11)"). vs_sprite3d
    // does the same u_modelViewProj transform and outputs exactly {v_texcoord0,v_color0}; its extra
    // u_spriteBias depth nudge is zeroed at draw time so the flat plane isn't pushed off its depth.
    // Dedicated water program (reflections). Fall back to the sprite shaders if it's missing so a
    // build without the new shaders still renders classic water (never worse than before). (#water)
    // step times (S. 21.12 log: a neighbour's water 12-31 ms in one frame) -- logged when 8 ms or more
    auto tLap = std::chrono::steady_clock::now();
    double lapAll = 0.0;
    std::string laps;
    auto lap = [&](const char* what) {
        const auto now = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(now - tLap).count();
        tLap = now;
        lapAll += ms;
        char b[48];
        std::snprintf(b, sizeof(b), "%s%s %.1f", laps.empty() ? "" : ", ", what, ms);
        laps += b;
    };
    program_ = acquire_program(app.assetDir(), "vs_water", "fs_water");
    newShader_ = bgfx::isValid(program_);
    if (!newShader_) {
        program_ = acquire_program(app.assetDir(), "vs_sprite3d", "fs_sprite3d");
        if (bgfx::isValid(program_)) log::info("WaterRenderer: vs_water/fs_water missing -> classic sprite shader");
    }
    if (!bgfx::isValid(program_)) {
        log::warn("WaterRenderer: shader unavailable; no water");
        return false;
    }

    if (!mesh) mesh = buildMesh(map);
    if (!mesh || mesh->vb.empty()) {
        release_program(program_);
        program_ = BGFX_INVALID_HANDLE;
        return false;
    }
    const float waterY = waterY_ = mesh->waterY;
    const u32 W = w_ = mesh->w, H = h_ = mesh->h;
    const u32 edgeStrips = mesh->edgeStrips;
    quadCell_ = std::move(mesh->quadCell);
    strips_ = std::move(mesh->strips);
    stripDefs_ = std::move(mesh->stripDefs);
    edgeCells_ = std::move(mesh->edgeCells);
    wet_ = std::move(mesh->wet);
    cellIdx_ = mesh->cellIdx;
    std::vector<u32> idx = std::move(mesh->idx);
    const usize nVerts = mesh->vb.size() / sizeof(WVertex);
    lap("program+mesh");
    // the sun and its light, for the glints and the foam (as MapRenderer's ground gets them)
    const RswLight& light = map.rsw.light();
    const float lon = radians(static_cast<float>(light.longitude)), lat = radians(static_cast<float>(light.latitude));
    sun_ = {std::cos(lat) * std::sin(lon), std::cos(lon), std::sin(lat) * std::sin(lon),
            std::clamp(std::max({light.diffuse[0], light.diffuse[1], light.diffuse[2]}), 0.0f, 1.0f)};
    for (usize i = 0; i < 3; ++i)
        foam_[i] = std::clamp(0.15f + std::min(light.ambient[i], 0.55f) + 0.55f * light.diffuse[i], 0.0f, 1.0f);
    animSpeed_ = map.rsw.water().animSpeed > 0 ? map.rsw.water().animSpeed : 3;
    const int type = std::clamp(map.rsw.water().type, 0, 7);

    // The frames another map uploaded already, then the rest: the 32 animation frames water<type>00..31.jpg.
    type_ = type;
    for (usize i = 0; i < 32; ++i) {
        const bgfx::TextureHandle h = shared_tex::acquire(frameKey(type, i));
        if (!bgfx::isValid(h)) break;
        frames_.push_back(h);
    }
    const auto add = [&](const Image* img) {  // uploaded and shared under its place in the animation
        const bgfx::TextureHandle t = frameTexture(img);
        if (bgfx::isValid(t)) frames_.push_back(publishFrame(type, frames_.size(), t, *img));
    };
    if (frames_.size() >= 32) {
        if (pre) pre->clear();
    } else if (pre && pre->size() > frames_.size()) {  // decoded in the background: one now, the rest a few a frame
        const usize have = frames_.size();
        if (have == 0) add(&(*pre)[0]);
        pending_.assign(std::make_move_iterator(pre->begin() + static_cast<std::ptrdiff_t>(std::max<usize>(have, 1))),
                        std::make_move_iterator(pre->end()));
        pre->clear();
    } else if (frames_.empty()) {
        for (int nn = 0; nn < 32; ++nn) {
            std::optional<Image> img;
            if (auto bytes = app.vfs().readPreferPng(frameName(type, nn))) img = decodeFrame(*bytes);  // .png over .jpg (S.)
            if (img) add(&*img);
        }
    }
    if (frames_.empty()) {
        log::warn("WaterRenderer: no water textures decoded (type {})", type);
        destroy();
        return false;
    }

    lap("frames");
    sampler_ = bgfx::createUniform("s_tex", bgfx::UniformType::Sampler);
    reflSampler_ = bgfx::createUniform("s_refl", bgfx::UniformType::Sampler);  // reflection colour (slot 1)
    fade_ = bgfx::createUniform("u_spriteFade", bgfx::UniformType::Vec4);
    bias_ = bgfx::createUniform("u_spriteBias", bgfx::UniformType::Vec4);  // sprite3d fallback depth nudge (kept 0)
    reflParams_ = bgfx::createUniform("u_waterRefl", bgfx::UniformType::Vec4);  // mode, reflectivity, flipY, ripple
    sky_ = bgfx::createUniform("u_waterSky", bgfx::UniformType::Vec4);          // sky/ambient reflection colour
    rippleAnim_ = bgfx::createUniform("u_waterRipple", bgfx::UniformType::Vec4);  // surface ripple (#waterripples)
    sunUniform_ = bgfx::createUniform("u_waterSun", bgfx::UniformType::Vec4);
    foamUniform_ = bgfx::createUniform("u_waterFoam", bgfx::UniformType::Vec4);

    // Upload the per-cell water mesh built above (only the underwater cells).
    const bgfx::VertexLayout layout = waterLayout();
    vbh_ = bgfx::createVertexBuffer(
        takeMemory(std::move(mesh->vb)), layout);
    ibh_ = bgfx::createIndexBuffer(
        bgfx::copy(idx.data(), static_cast<u32>(idx.size() * sizeof(u32))), BGFX_BUFFER_INDEX32);
    idx0_ = std::move(idx);
    cellIdx0_ = cellIdx_;
    strips0_ = strips_;
    lap("upload");

    ready_ = true;
    stripsBuilt_ = false;
    setStripBlocks({});  // to the horizon on every side until told where other maps lie
    lap("strips");
    if (lapAll >= 8.0)
        log::info("WaterRenderer: load {:.1f} ms ({}; {}x{} cells, {} quads)", lapAll, laps, W, H, nVerts / 4);
    log::info("WaterRenderer: type {} ({} frames) at y={}, {} water cells on {}x{} + {} strips to the horizon "
              "(level={})",
              type, frames_.size(), waterY, nVerts / 4 - edgeStrips, W, H, edgeStrips, map.rsw.water().level);
    return true;
}

void WaterRenderer::reshape(const Gnd& gnd) {
    if (!ready_ || idx0_.empty()) return;
    const auto& cubes = gnd.cubes();
    std::vector<u32> idx;
    idx.reserve(idx0_.size());
    for (usize q = 0; q < quadCell_.size() && q * 6 + 6 <= cellIdx0_; ++q) {
        const u32 c = quadCell_[q];
        if (c < cubes.size() && cubes[c].tileUp < 0) continue;  // the cell went (under the other map's ground)
        idx.insert(idx.end(), idx0_.begin() + static_cast<std::ptrdiff_t>(q * 6),
                   idx0_.begin() + static_cast<std::ptrdiff_t>(q * 6 + 6));
    }
    const u32 cells = static_cast<u32>(idx.size());
    idx.insert(idx.end(), idx0_.begin() + cellIdx0_, idx0_.end());
    strips_ = strips0_;
    for (Strip& st : strips_) st.start = st.start - cellIdx0_ + cells;
    cellIdx_ = cells;
    // the water left after the cut (the wall stands at its outer edge, not the map's)
    std::fill(wet_.begin(), wet_.end(), u8{0});
    for (const u32 c : quadCell_)
        if (c < wet_.size() && !(c < cubes.size() && cubes[c].tileUp < 0)) wet_[c] = 1;
    wallDirty_ = true;
    if (bgfx::isValid(ibh_)) bgfx::destroy(ibh_);
    ibh_ = bgfx::createIndexBuffer(bgfx::copy(idx.data(), static_cast<u32>(idx.size() * sizeof(u32))),
                                   BGFX_BUFFER_INDEX32);
}

void WaterRenderer::pumpFrames(u64& budgetBytes) {
    while (!pending_.empty() && budgetBytes > 0) {
        const Image img = std::move(pending_.front());
        pending_.erase(pending_.begin());
        const u64 bytes = img.rgba.size();
        bgfx::TextureHandle t = frameTexture(&img);
        if (bgfx::isValid(t))  // the animation cycles the frames in so far; shared with the other maps of that type
            frames_.push_back(publishFrame(type_, frames_.size(), t, img));
        budgetBytes = budgetBytes > bytes ? budgetBytes - bytes : 0;
    }
}

void WaterRenderer::destroy() {
    for (auto t : frames_) shared_tex::release(t);  // the last map with this water type frees them
    frames_.clear();
    pending_.clear();
    quadCell_.clear();
    idx0_.clear();
    strips0_.clear();
    cellIdx0_ = 0;
    if (bgfx::isValid(vbh_)) bgfx::destroy(vbh_);
    if (bgfx::isValid(ibh_)) bgfx::destroy(ibh_);
    if (bgfx::isValid(wallVbh_)) bgfx::destroy(wallVbh_);
    wallVbh_ = BGFX_INVALID_HANDLE;
    wallVerts_ = 0;
    wallMask_ = 0;
    if (bgfx::isValid(stripVbh_)) bgfx::destroy(stripVbh_);
    stripVbh_ = BGFX_INVALID_HANDLE;
    stripVerts_ = 0;
    stripDefs_.clear();
    stripBlocks_.clear();
    stripsBuilt_ = false;
    wallDy_ = 0.0f;
    for (auto& e : edgeCells_) e.clear();
    wet_.clear();
    if (bgfx::isValid(sampler_)) bgfx::destroy(sampler_);
    if (bgfx::isValid(reflSampler_)) bgfx::destroy(reflSampler_);
    if (bgfx::isValid(fade_)) bgfx::destroy(fade_);
    if (bgfx::isValid(bias_)) bgfx::destroy(bias_);
    if (bgfx::isValid(reflParams_)) bgfx::destroy(reflParams_);
    if (bgfx::isValid(sky_)) bgfx::destroy(sky_);
    if (bgfx::isValid(rippleAnim_)) bgfx::destroy(rippleAnim_);
    if (bgfx::isValid(sunUniform_)) bgfx::destroy(sunUniform_);
    if (bgfx::isValid(foamUniform_)) bgfx::destroy(foamUniform_);
    sunUniform_ = BGFX_INVALID_HANDLE;
    foamUniform_ = BGFX_INVALID_HANDLE;
    if (bgfx::isValid(program_)) release_program(program_);
    vbh_ = BGFX_INVALID_HANDLE;
    ibh_ = BGFX_INVALID_HANDLE;
    sampler_ = BGFX_INVALID_HANDLE;
    reflSampler_ = BGFX_INVALID_HANDLE;
    fade_ = BGFX_INVALID_HANDLE;
    bias_ = BGFX_INVALID_HANDLE;
    reflParams_ = BGFX_INVALID_HANDLE;
    sky_ = BGFX_INVALID_HANDLE;
    rippleAnim_ = BGFX_INVALID_HANDLE;
    program_ = BGFX_INVALID_HANDLE;
    newShader_ = false;
    ready_ = false;
}

void WaterRenderer::render(double time, const ReflectionParams& refl, const float* offset, u8 edgeBlock) const {
    if (!ready_ || frames_.empty()) return;
    // Cycle one texture every ~animSpeed*50ms (animSpeed 3 -> 0.15s/frame, ~5s loop).
    const double framePeriod = 0.05 * static_cast<double>(animSpeed_ > 0 ? animSpeed_ : 3);
    int frame = static_cast<int>(time / framePeriod) % static_cast<int>(frames_.size());
    if (frame < 0) frame = 0;

    const float fade[4] = {kWaterAlpha, 0.0f, 0.0f, 0.0f};
    // Translucent, depth-TESTED against the terrain (LEQUAL) so it only shows where the
    // ground dips below the water level, but it does NOT write depth — so actors/objects
    // drawn afterwards stay visible rather than being clipped by the water plane. Drawn
    // after the opaque ground/models.
    const u64 state = BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LEQUAL | BGFX_STATE_BLEND_ALPHA;
    // the cells, then each side's strips to the horizon unless a map lies beside that side
    // (the strips come from stripVbh_, clipped at the other maps' ground; edgeBlock 0x0f = a neighbour: none)
    std::vector<std::pair<u32, u32>> ranges{{0u, cellIdx_}};
    const auto draw = [&](u32 rs, u32 rc, int what) {  // 0 cells, 1 wall, 2 strips
    if (offset) bgfx::setTransform(offset);
    if (what == 1) bgfx::setVertexBuffer(0, wallVbh_, 0, wallVerts_);
    else if (what == 2) bgfx::setVertexBuffer(0, stripVbh_, 0, stripVerts_);
    else {
        bgfx::setVertexBuffer(0, vbh_);
        bgfx::setIndexBuffer(ibh_, rs, rc);
    }
    bgfx::setTexture(0, sampler_, texup::resolve(frames_[frame]));
    bgfx::setUniform(fade_, fade);
    if (newShader_) {
        // The reflection sampler (slot 1) must ALWAYS be bound (DX11 requires every declared sampler
        // set); in modes 0/1 the shader ignores it. Use the reflection texture when a mirror pass ran
        // this frame (modes 2/3 with a valid target), else a water frame as a harmless stand-in.
        const bool haveRefl = refl.mode >= 2 && bgfx::isValid(refl.reflectTex) && refl.reflectReady;
        bgfx::setTexture(1, reflSampler_, haveRefl ? refl.reflectTex : texup::resolve(frames_[frame]));
        const int shaderMode = haveRefl ? refl.mode : (refl.mode == 1 ? 1 : 0);  // drop to Light/Off if no RT
        const float rp[4] = {static_cast<float>(shaderMode), refl.reflectivity,
                             refl.flipY ? 1.0f : 0.0f, refl.ripple};
        const float sky[4] = {refl.sky[0], refl.sky[1], refl.sky[2], refl.alpha};  // .w = surface opacity
        bgfx::setUniform(reflParams_, rp);
        bgfx::setUniform(sky_, sky);
        // Animated surface ripple (#waterripples): tiny time-driven UV wobble; 0 when the toggle is off.
        const float rip[4] = {g_waterRipples ? 0.013f : 0.0f, static_cast<float>(time), 0.0f, 0.0f};
        bgfx::setUniform(rippleAnim_, rip);
        // the shore, its foam and the glints (S. 25.12): with the reflections, none on lava (types 4 and 6)
        const bool lively = refl.mode >= 1 && type_ != 4 && type_ != 6;
        const float foam[4] = {foam_[0], foam_[1], foam_[2], lively ? 1.0f : 0.0f};
        bgfx::setUniform(sunUniform_, sun_.data());
        bgfx::setUniform(foamUniform_, foam);
    } else {
        const float bias[4] = {0.0f, 0.0f, 0.0f, 0.0f};  // sprite3d fallback: flat plane -> no depth bias
        bgfx::setUniform(bias_, bias);
    }
    bgfx::setState(state);
    bgfx::submit(0, program_);
    };
    for (const auto& [rs, rc] : ranges)
        if (rc) draw(rs, rc, 0);
    if (edgeBlock != 0x0f && bgfx::isValid(stripVbh_) && stripVerts_) draw(0, 0, 2);  // to the horizon
    if (bgfx::isValid(wallVbh_) && wallVerts_) draw(0, 0, 1);  // the wall down/up to the current map's water
}

void WaterRenderer::setWall(u8 mask, float dy) {
    if (!ready_) return;
    if (std::fabs(dy) < 0.05f) mask = 0;
    if (!wallDirty_ && mask == wallMask_ && std::fabs(dy - wallDy_) < 0.01f) return;
    wallDirty_ = false;
    wallMask_ = mask;
    wallDy_ = dy;
    if (bgfx::isValid(wallVbh_)) bgfx::destroy(wallVbh_);
    wallVbh_ = BGFX_INVALID_HANDLE;
    wallVerts_ = 0;
    if (!mask) return;
    // quads on the cut line (S. 16.12: «стена должна быть на крае обрезки, иначе она заходит на другую карту»): per
    // column/row, the outer side of its outermost water cell left after the cut; the texture tiling every 5 cells
    // along the edge and up the wall like the surface
    std::vector<WVertex> v;
    const float W = static_cast<float>(w_), y0 = waterY_, y1 = waterY_ + dy;
    const float v0 = 0.0f, v1 = dy / 5.0f;
    auto quad = [&](float ax, float az, float bx, float bz, float ua, float ub) {
        const WVertex p0{ax, y0, az, ua, v0, kOpenDepth, 0.0f, kNoSides}, p1{bx, y0, bz, ub, v0, kOpenDepth, 0.0f, kNoSides};
        const WVertex p2{bx, y1, bz, ub, v1, kOpenDepth, 0.0f, kNoSides}, p3{ax, y1, az, ua, v1, kOpenDepth, 0.0f, kNoSides};
        v.insert(v.end(), {p0, p1, p2, p0, p2, p3});
    };
    for (int side = 0; side < 4; ++side) {
        if (!(mask & (1u << side))) continue;
        const int iW = static_cast<int>(w_), iH = static_cast<int>(h_);
        constexpr int kReach = 40;  // past the cut: the rim cut reaches up to ~30 cells in
        auto wetAt = [&](int x, int y) { return wet_[static_cast<usize>(x) + static_cast<usize>(y) * w_] != 0; };
        for (const u32 c : edgeCells_[side]) {
            const int ci = static_cast<int>(c);
            const float a = static_cast<float>(c), b = a + 1.0f, ua = a / 5.0f, ub = b / 5.0f;
            int at = -1;  // the outermost cell with water left along this column/row
            switch (side) {
                case 0:
                    for (int y = 0; y < std::min(kReach, iH) && at < 0; ++y) if (wetAt(ci, y)) at = y;
                    if (at >= 0) quad(W - a, static_cast<float>(at), W - b, static_cast<float>(at), ua, ub);
                    break;
                case 1:
                    for (int y = iH - 1; y >= std::max(0, iH - kReach) && at < 0; --y) if (wetAt(ci, y)) at = y;
                    if (at >= 0) quad(W - a, static_cast<float>(at + 1), W - b, static_cast<float>(at + 1), ua, ub);
                    break;
                case 2:
                    for (int x = 0; x < std::min(kReach, iW) && at < 0; ++x) if (wetAt(x, ci)) at = x;
                    if (at >= 0) quad(W - static_cast<float>(at), a, W - static_cast<float>(at), b, ua, ub);
                    break;
                default:
                    for (int x = iW - 1; x >= std::max(0, iW - kReach) && at < 0; --x) if (wetAt(x, ci)) at = x;
                    if (at >= 0) quad(W - static_cast<float>(at + 1), a, W - static_cast<float>(at + 1), b, ua, ub);
                    break;
            }
        }
    }
    if (v.empty()) return;
    const bgfx::VertexLayout layout = waterLayout();
    wallVbh_ = bgfx::createVertexBuffer(bgfx::copy(v.data(), static_cast<u32>(v.size() * sizeof(WVertex))), layout);
    wallVerts_ = static_cast<u32>(v.size());
}

void WaterRenderer::setStripBlocks(const std::vector<std::array<float, 4>>& rects) {
    if (!ready_) return;
    if (stripsBuilt_ && rects == stripBlocks_) return;
    stripsBuilt_ = true;
    stripBlocks_ = rects;
    if (bgfx::isValid(stripVbh_)) bgfx::destroy(stripVbh_);
    stripVbh_ = BGFX_INVALID_HANDLE;
    stripVerts_ = 0;
    const float W = static_cast<float>(w_), y = waterY_;
    // the blocks in cell space: world x = W - cell x
    std::vector<std::array<float, 4>> cb;
    for (const auto& r : rects) cb.push_back({W - r[2], r[1], W - r[0], r[3]});  // cx0, cz0, cx1, cz1
    constexpr float e = 1e-3f;
    std::vector<WVertex> v;
    for (StripDef s : stripDefs_) {
        bool drop = false;
        for (const auto& b : cb) {
            const bool ovX = s.cx0 < b[2] - e && s.cx1 > b[0] + e, ovZ = s.cz0 < b[3] - e && s.cz1 > b[1] + e;
            if (!ovX || !ovZ) continue;
            switch (s.dir) {  // shorten it to the map in its way, from its far end
                case 1: s.cz0 = std::max(s.cz0, b[3]); break;  // goes to world z low
                case 2: s.cz1 = std::min(s.cz1, b[1]); break;  // goes to world z high
                case 4: s.cx0 = std::max(s.cx0, b[2]); break;  // goes to cell x low (world x high)
                case 8: s.cx1 = std::min(s.cx1, b[0]); break;  // goes to cell x high (world x low)
                default: drop = true; break;                   // a corner square: gone where a map lies
            }
        }
        if (drop || s.cx1 - s.cx0 < e || s.cz1 - s.cz0 < e) continue;
        const float wx0 = W - s.cx0, wx1 = W - s.cx1;
        const WVertex p0{wx0, y, s.cz0, s.cx0 / 5.0f, s.cz0 / 5.0f, kOpenDepth, 0.0f, kNoSides};
        const WVertex p1{wx1, y, s.cz0, s.cx1 / 5.0f, s.cz0 / 5.0f, kOpenDepth, 0.0f, kNoSides};
        const WVertex p2{wx1, y, s.cz1, s.cx1 / 5.0f, s.cz1 / 5.0f, kOpenDepth, 0.0f, kNoSides};
        const WVertex p3{wx0, y, s.cz1, s.cx0 / 5.0f, s.cz1 / 5.0f, kOpenDepth, 0.0f, kNoSides};
        v.insert(v.end(), {p0, p1, p2, p0, p2, p3});
    }
    if (v.empty()) return;
    const bgfx::VertexLayout layout = waterLayout();
    stripVbh_ = bgfx::createVertexBuffer(bgfx::copy(v.data(), static_cast<u32>(v.size() * sizeof(WVertex))), layout);
    stripVerts_ = static_cast<u32>(v.size());
}

u64 WaterRenderer::cpuBytes() const {
    u64 b = quadCell_.capacity() * sizeof(u32);
    for (const Image& im : pending_) b += im.rgba.capacity();
    return b;
}

} // namespace uaro
