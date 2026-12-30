#include "game/GrassRenderer.hpp"
#include "core/math/Frustum.hpp"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <array>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "app/Application.hpp"
#include "core/FrameProf.hpp"
#include "core/Log.hpp"
#include "core/thread/FreeLater.hpp"
#include "core/thread/ThreadRole.hpp"
#include "render/SamplerFilter.hpp"  // g_grassEnabled / g_grassHeightFrac
#include "render/BgfxCompat.hpp"
#include "render/SceneLook.hpp"
#include "render/Shader.hpp"
#include "world/MapData.hpp"

namespace uaro {

namespace {
struct GVertex {
    f32 x, y, z, u, v;
    u32 abgr;
};
// One tuft for vs_grass_inst (i_data0 = x, ground y, z, height; i_data1 = atlas u0, base rgb, top rgb, turn; the
// colours are 24-bit integers, exact in a float)
struct GInstance {
    f32 x, y, z, height;
    f32 u0, col, top, turn;
};
static_assert(sizeof(GInstance) == 32, "two vec4 of instance data");
// Tuft height and (half-)width are independent fractions of the Normals level (x1 = 0.20, x1.5 = 0.30,
// x2 = 0.40). Height was reduced 1.5x from the earlier 2.0 base (S.: "высоту уменьшить в 1.5 раза");
// width kept where it was. Decoupled so height/width tune separately.
constexpr float kHeightBase = 2.0f / 1.5f * 0.7f * 0.7f * 1.15f;  // ~0.751 (2.0 base, -1.5x, -30%, -30% again, then +15%, S. 16.12)
constexpr float kWidthBase = 0.9f;          // unchanged half-width (= old 0.45 * 2.0)
constexpr u32 kMaxClumps = 500000;  // cap the scatter so a huge field can't flood the frame pool
constexpr float kChunkSize = 16.0f;  // grass spatial chunk = 16x16 world units, for LOD-radius culling
inline int grassChunkId(float x, float z) {
    return static_cast<int>(z / kChunkSize) * 100000 + static_cast<int>(x / kChunkSize);  // x,z >= 0
}

// Deterministic per-cell jitter in [0,1) (no RNG -> identical every load).
inline float hash01(u32 a, u32 b, u32 c) {
    u32 h = a * 73856093u ^ b * 19349663u ^ c * 83492791u;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return static_cast<float>(h & 0xffffffu) / static_cast<float>(0x1000000u);
}

// Pack straight RGB (0..1) into the Color0 vertex format (ABGR byte order: R in the low byte), alpha 255.
inline u32 packABGR(float r, float g, float b) {
    auto q = [](float v) { return static_cast<u32>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return 0xff000000u | (q(b) << 16) | (q(g) << 8) | q(r);
}
// Flower-head palette (#grassflowers): a handful of bright heads scattered through the field, keyed by a
// cell hash so the same tufts flower every load. Colours follow the source client's flower palette
// (whites/pinks, reds/oranges/yellows, magentas). The head colour tints only a tuft's TOP vertices; the
// base stays the grass green and the vertex colour interpolates up the blade -> green stem, bright head.
constexpr int kNumFlowers = 6;
inline u32 flowerColour(int i) {
    switch (i) {
        case 0: return packABGR(0.98f, 0.80f, 0.86f);  // pale pink
        case 1: return packABGR(0.98f, 0.90f, 0.42f);  // yellow
        case 2: return packABGR(0.95f, 0.35f, 0.45f);  // red
        case 3: return packABGR(0.99f, 0.65f, 0.25f);  // orange
        case 4: return packABGR(0.90f, 0.55f, 0.80f);  // magenta
        default: return packABGR(0.98f, 0.95f, 0.97f); // white
    }
}

// S. 26.12: three sheets a tuft up to 20 cells from the player, two up to 40, one past that (world units = 2 cells)
constexpr float kThreeSheets = 10.0f, kTwoSheets = 20.0f;
constexpr u32 kSheetIdx = 12;  // indices of one sheet of the instanced tuft
constexpr int kTuftW = 128, kTuftH = 128, kNumModels = 5, kNumBlades = 15;

// A horizontal ATLAS of kNumModels distinct procedural grass tufts (S.: "сгенерируй 5 разных моделей
// ... заполняй тайл случайными"). Each tuft = curved, tapering blades of varied height/lean/brightness
// fanning WIDE from a clustered base (S.: "увеличь веер"), with a darker central midrib. GRAYSCALE —
// colour comes from the per-tuft tint (the tile mean); alpha-cutout silhouette. Each tuft occupies a
// kTuftW-wide column so a draw can pick a variant by UV.
std::vector<u8> grassAtlasPixels();
bgfx::TextureHandle makeGrassAtlas() {
    // The pixels are the same for every map: made once (a few ms of blade maths each map before, 17.12 log)
    static const std::vector<u8> px = grassAtlasPixels();
    return bgfx::createTexture2D(static_cast<u16>(kTuftW * kNumModels), static_cast<u16>(kTuftH), false, 1,
                                 bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
                                 bgfx::makeRef(px.data(), static_cast<u32>(px.size())));
}
std::vector<u8> grassAtlasPixels() {
    const int AW = kTuftW * kNumModels;
    std::vector<u8> px(static_cast<usize>(AW) * kTuftH * 4, 0);
    const float sc = static_cast<float>(kTuftW) / 64.0f;  // pixel params were tuned at 64px -> scale up
    struct Blade { float bx, lean, hFrac, baseHW, lum; };
    for (int v = 0; v < kNumModels; ++v) {
        Blade bl[kNumBlades];
        const float fan = (15.0f + static_cast<float>(v) * 2.5f) * sc;  // 15..25 px @64 — each model differs
        for (int i = 0; i < kNumBlades; ++i) {
            const u32 s = static_cast<u32>(i + v * 31);           // per-(variant,blade) seed
            const float u = (static_cast<float>(i) + 0.5f) / kNumBlades;
            bl[i].bx = (0.40f + 0.20f * u + (hash01(s, 11u, 1u) - 0.5f) * 0.06f) * kTuftW;  // clustered base
            bl[i].lean = (u - 0.5f) * 2.0f * fan + (hash01(s, 13u, 2u) - 0.5f) * 5.0f * sc; // fan outward
            bl[i].hFrac = 0.55f + 0.42f * hash01(s, 17u, 3u);
            bl[i].baseHW = (1.2f + 1.5f * hash01(s, 19u, 4u)) * sc;
            bl[i].lum = 0.74f + 0.26f * hash01(s, 23u, 5u);
        }
        for (int y = 0; y < kTuftH; ++y) {
            const float yf = static_cast<float>(kTuftH - 1 - y) / (kTuftH - 1);  // 0 base -> 1 top
            for (int xl = 0; xl < kTuftW; ++xl) {
                float bestCov = 0.0f, bestLum = 0.0f;
                for (int i = 0; i < kNumBlades; ++i) {
                    if (yf > bl[i].hFrac) continue;
                    const float yb = yf / bl[i].hFrac;
                    const float cx = bl[i].bx + bl[i].lean * (yb * yb);          // parabolic lean
                    const float hw = std::max(0.35f * sc, bl[i].baseHW * (1.0f - yb));
                    const float off = static_cast<float>(xl) + 0.5f - cx, d = std::fabs(off);
                    const float cov = std::clamp((hw - d) / sc + 0.5f, 0.0f, 1.0f);  // ~1px AA at this res
                    if (cov > bestCov) {
                        bestCov = cov;
                        const float nd = std::clamp(d / std::max(hw, 0.001f), 0.0f, 1.0f);
                        const float core = 0.68f + 0.32f * std::clamp(nd / 0.35f, 0.0f, 1.0f);  // midrib
                        const float round = 1.0f - 0.22f * std::clamp(off / std::max(hw, 0.001f), -1.0f, 1.0f);  // lit from the left
                        bestLum = bl[i].lum * (0.72f + 0.28f * yb) * core * round;
                    }
                }
                u8* o = &px[(static_cast<usize>(y) * AW + v * kTuftW + xl) * 4];
                if (bestCov < 0.5f) { o[3] = 0; continue; }
                const u8 lum = static_cast<u8>(std::clamp(bestLum * 255.0f, 0.0f, 255.0f));
                o[0] = lum; o[1] = lum; o[2] = lum; o[3] = 255;
            }
        }
    }
    return px;
}

// Mean colour over ALL pixels of a decoded texture (S.: the grass tone must equal the tile's average
// of every pixel). Cheap — run once per ground texture at load.
// each ground texture's mean colour, once a session by its name (S. 21.12: every map, standby ones too, summed all
// pixels of every texture again -- 1k / 4k pack textures -- and logged it, 1500-2700 lines a session)
struct AvgRgb {
    float r, g, b;
};
std::mutex g_avgMu;
std::unordered_map<std::string, AvgRgb> g_avgByName;

void avgColor(const Image& img, float& ar, float& ag, float& ab) {
    ar = ag = ab = 0.0f;
    if (!img.valid()) return;
    u64 r = 0, g = 0, b = 0;
    const usize n = static_cast<usize>(img.width) * img.height;
    for (usize i = 0; i < n; ++i) {
        const u8* p = &img.rgba[i * 4];
        r += p[0]; g += p[1]; b += p[2];
    }
    if (n == 0) return;
    ar = static_cast<float>(r) / n; ag = static_cast<float>(g) / n; ab = static_cast<float>(b) / n;
}

// Is the texture "grassy" (green-dominant field)? Green must lead red (excludes red-dominant sand/
// dirt/stone) AND clearly exceed the mean of red+blue — i.e. little red/blue beside the green (S.:
// "уменьшить если много красного/синего"). This rejects greenish-GREY mossy rock, whose red and blue
// sit much closer to green than real grass does. Grass tiles (118,125,54)/(98,102,41)/(82,87,31) have
// a green-excess ~30-39; mossy rock ~17; sand/stone are red-dominant.
bool isGrassy(float ar, float ag, float ab) {
    const float greenExcess = ag - (ar + ab) * 0.5f;  // how much green stands out over the red/blue mean
    return ag > 45.0f && ag >= ar && greenExcess > 28.0f;
}

// Per-cell grass test, after uaRO HD's core/ground_cells (S. 2026-11-23): each cell looks at the part of its top's
// texture it actually shows (its UVs, 8x8 points), not the whole tile's mean. Green by ratios, soft: green/red from
// 0.96 (none) to 1.01 (all), green/blue from 1.08 to 1.16, not too dark -- olive meadows in, sand out, no flicker
// at an edge. Pale grey stone (luma >= 0.55, saturation <= 0.22) marks paving: a paved cell grows grass only where
// it is as green as a lawn (the moss in Prontera's / Hugel's joints is not).
float greenOf(float r, float g, float b) {
    const float a = std::min((g / std::max(r, 1e-4f) - 0.96f) / 0.05f, (g / std::max(b, 1e-4f) - 1.08f) / 0.08f);
    return std::clamp(std::min(a, (g - 0.08f) / 0.04f), 0.0f, 1.0f);
}
float stoneOf(float r, float g, float b) {
    const float luma = 0.30f * r + 0.59f * g + 0.11f * b;
    const float top = std::max({r, g, b}), low = std::min({r, g, b});
    const float sat = top > 1e-4f ? (top - low) / top : 0.0f;
    return (luma >= 0.55f && sat <= 0.22f) ? 1.0f : 0.0f;
}
constexpr float kGrassyGreen = 0.12f, kPavingStone = 0.45f, kLawnGreen = 0.40f;
// the cell's look: mean green and the share of pale stone over its shown part; green < 0 = no picture
void cellLook(const Image& img, const GndSurface& s, float& green, float& stone) {
    green = -1.0f;
    stone = 0.0f;
    if (!img.valid()) return;
    const float u0 = std::min({s.u[0], s.u[1], s.u[2], s.u[3]}), u1 = std::max({s.u[0], s.u[1], s.u[2], s.u[3]});
    const float v0 = std::min({s.v[0], s.v[1], s.v[2], s.v[3]}), v1 = std::max({s.v[0], s.v[1], s.v[2], s.v[3]});
    constexpr int kAcross = 8;
    float sum = 0.0f, st = 0.0f;
    for (int j = 0; j < kAcross; ++j)
        for (int k = 0; k < kAcross; ++k) {
            const float u = u0 + (u1 - u0) * (k + 0.5f) / kAcross, v = v0 + (v1 - v0) * (j + 0.5f) / kAcross;
            const int x = std::clamp(static_cast<int>(std::floor(u * img.width)), 0, static_cast<int>(img.width) - 1);
            const int y = std::clamp(static_cast<int>(std::floor(v * img.height)), 0, static_cast<int>(img.height) - 1);
            const u8* p = &img.rgba[(static_cast<usize>(y) * img.width + x) * 4];
            const float r = p[0] / 255.0f, g = p[1] / 255.0f, b = p[2] / 255.0f;
            sum += greenOf(r, g, b);
            st += stoneOf(r, g, b);
        }
    green = sum / (kAcross * kAcross);
    stone = st / (kAcross * kAcross);
}
// a hall's floor texture (a folder ...내부 = "interior", cp949): never grass (castle carpets, Payon's tiles)
bool interiorTexture(const std::string& name) { return name.find("\xB3\xBB\xBA\xCE") != std::string::npos; }
}  // namespace

bool GrassRenderer::prepareClumps(const MapData& map, bool hasWater, std::vector<Clump>& clumps_, u32& grassyTexOut) {
    const Gnd& g = map.gnd;
    const u32 W = g.width(), H = g.height();
    const auto& cubes = g.cubes();
    const auto& surfs = g.surfaces();
    if (W == 0 || H == 0 || cubes.size() < static_cast<usize>(W) * H) {
        return false;
    }

    // Which ground textures are grass (green-dominant)? Also keep each tile's MEAN colour as the tuft
    // tint (S.: "цвет кустика ... по среднему цвету тайла"). Log the verdict for GPU-less diagnosis.
    std::vector<bool> grassy(map.textures.size(), false);
    std::vector<u32> texTint(map.textures.size(), 0xffffffffu);
    u32 grassyTex = 0;
    for (usize ti = 0; ti < map.textures.size(); ++ti) {
        if (!map.textures[ti]) continue;
        float ar = 0.0f, ag = 0.0f, ab = 0.0f;
        const std::string tname = ti < g.textures().size() ? g.textures()[ti] : std::string();
        bool known = false;
        if (!tname.empty()) {
            std::lock_guard lk(g_avgMu);
            if (const auto it = g_avgByName.find(tname); it != g_avgByName.end())
                ar = it->second.r, ag = it->second.g, ab = it->second.b, known = true;
        }
        if (!known) {
            avgColor(*map.textures[ti], ar, ag, ab);
            if (!tname.empty()) {
                std::lock_guard lk(g_avgMu);
                g_avgByName[tname] = {ar, ag, ab};
            }
        }
        // Tint = the tile's EXACT mean colour (S.: match the average of all pixels, no brightening).
        const auto ch = [](float v) { return static_cast<u32>(std::clamp(v, 0.0f, 255.0f)); };
        texTint[ti] = ch(ar) | (ch(ag) << 8) | (ch(ab) << 16) | 0xff000000u;  // R | G<<8 | B<<16 | A<<24
        const bool gr = isGrassy(ar, ag, ab);
        if (gr) { grassy[ti] = true; ++grassyTex; }
        if (ti < 20 && !known)
            log::info("Grass: tex[{}] avg rgb=({},{},{}) grassy={}", ti,
                      static_cast<int>(ar), static_cast<int>(ag), static_cast<int>(ab), gr ? 1 : 0);
    }
    log::info("GrassRenderer: {}/{} ground textures green on the whole (the cells decide now)", grassyTex,
              map.textures.size());
    // Which cells grow grass: by the part of their texture they show (cellLook), interiors never.
    const auto& texNames = g.textures();
    std::vector<u8> cellGrass(static_cast<usize>(W) * H, 0);
    u32 grassyCells = 0, pavedOut = 0;
    for (u32 y = 0; y < H; ++y)
        for (u32 x = 0; x < W; ++x) {
            const GndCube& c = cubes[x + y * W];
            if (c.tileUp < 0 || static_cast<usize>(c.tileUp) >= surfs.size()) continue;
            const GndSurface& sf = surfs[c.tileUp];
            const int tid = sf.textureId;
            if (tid < 0 || static_cast<usize>(tid) >= map.textures.size() || !map.textures[tid]) continue;
            if (static_cast<usize>(tid) < texNames.size() && interiorTexture(texNames[tid])) continue;
            float green = 0.0f, stone = 0.0f;
            cellLook(*map.textures[tid], sf, green, stone);
            if (green < kGrassyGreen) continue;
            if (stone >= kPavingStone && green < kLawnGreen) { ++pavedOut; continue; }
            cellGrass[x + y * W] = 1;
            ++grassyCells;
        }
    log::info("GrassRenderer: {} of {} cells grow grass ({} paved cells left out)", grassyCells, W * H, pavedOut);
    if (grassyCells == 0) {  // no grass on this map -> nothing to do (indoor/desert/etc.)
        return false;
    }
    // the share of grass cells round a point (itself and four points 0.8 of a cell off): a tuft's height goes
    // down to nothing toward the field's edge (none under a quarter, whole from 0.85) instead of a wall along it
    auto grassAt = [&](float fx, float fy) -> float {
        const int cx = static_cast<int>(std::floor(fx)), cy = static_cast<int>(std::floor(fy));
        if (cx < 0 || cy < 0 || cx >= static_cast<int>(W) || cy >= static_cast<int>(H)) return 0.0f;
        return cellGrass[static_cast<usize>(cx) + static_cast<usize>(cy) * W] ? 1.0f : 0.0f;
    };
    auto edgeScale = [&](float fx, float fy) -> float {
        const float share = (grassAt(fx, fy) + grassAt(fx + 0.8f, fy) + grassAt(fx - 0.8f, fy) +
                             grassAt(fx, fy + 0.8f) + grassAt(fx, fy - 0.8f)) / 5.0f;
        return std::clamp((share - 0.25f) / 0.6f, 0.0f, 1.0f);
    };

    // Skip cells that are under water: use the SAME test as WaterRenderer (a corner above the
    // level-waveHeight threshold means the ground there is below the water surface), so grass never
    // grows where water is drawn (S.: "трава ... под водой").
    const float wthresh = map.rsw.water().level - map.rsw.water().waveHeight;

    // Tufts per grass cell, spread EVENLY via stratified sampling (S.: "12 ... равномерно расбрасывать"):
    // split the cell into a gx*gy grid and drop one jittered tuft per sub-cell, so they cover the tile
    // uniformly instead of clumping like pure random jitter did.
    // The baked shadow (GND lightmap alpha) per cell, the way the ground draws it (GroundMesh::buildLightmap:
    // gamma 1.9, floor 0.12), read between cell centres at each tuft: a tuft in a house's or a tree's shadow is
    // as dark as the ground under it (S. 15.12: трава в тени объектов была яркой, будто под солнцем).
    std::vector<float> cellShade(static_cast<usize>(W) * H, 1.0f);
    {
        const int lmW = g.lightmapW(), lmH = g.lightmapH();
        const std::vector<u8>& lm = g.lightmap();
        const usize stride = static_cast<usize>(std::max(0, lmW)) * std::max(0, lmH) * 4;
        // the inner texels: the outer ring of an 8x8 lightmap is the border shared with the neighbours
        const int x0 = lmW > 2 ? 1 : 0, x1 = lmW > 2 ? lmW - 1 : lmW, y0 = lmH > 2 ? 1 : 0, y1 = lmH > 2 ? lmH - 1 : lmH;
        for (u32 i = 0; i < W * H && stride > 0; ++i) {
            const GndCube& c = cubes[i];
            if (c.tileUp < 0 || static_cast<usize>(c.tileUp) >= surfs.size()) continue;
            const int lid = surfs[c.tileUp].lightmapId;
            if (lid < 0 || static_cast<usize>(lid) * stride + stride > lm.size()) continue;
            const usize tb = static_cast<usize>(lid) * stride;
            int sum = 0, n = 0;
            for (int ly = y0; ly < y1; ++ly)
                for (int lx = x0; lx < x1; ++lx) { sum += lm[tb + static_cast<usize>(ly) * lmW + lx]; ++n; }
            if (n > 0) cellShade[i] = std::max(0.12f, std::pow(static_cast<float>(sum) / n / 255.0f, 1.9f));
        }
    }
    auto shadeAt = [&](float fx, float fy) -> float {  // cell space; cell centres at +0.5
        const float gx = fx - 0.5f, gy = fy - 0.5f;
        const int ix = static_cast<int>(std::floor(gx)), iy = static_cast<int>(std::floor(gy));
        const float tx = gx - ix, ty = gy - iy;
        auto at = [&](int cx, int cy) {
            cx = std::clamp(cx, 0, static_cast<int>(W) - 1);
            cy = std::clamp(cy, 0, static_cast<int>(H) - 1);
            return cellShade[static_cast<usize>(cx) + static_cast<usize>(cy) * W];
        };
        const float a = at(ix, iy) + (at(ix + 1, iy) - at(ix, iy)) * tx;
        const float b = at(ix, iy + 1) + (at(ix + 1, iy + 1) - at(ix, iy + 1)) * tx;
        return a + (b - a) * ty;
    };
    auto shaded = [](u32 abgr, float k) -> u32 {
        const auto ch = [&](u32 v) { return static_cast<u32>(std::clamp(static_cast<float>(v) * k + 0.5f, 0.0f, 255.0f)); };
        return ch(abgr & 0xffu) | (ch((abgr >> 8) & 0xffu) << 8) | (ch((abgr >> 16) & 0xffu) << 16) | (abgr & 0xff000000u);
    };

    constexpr int kPerCell = 9;
    constexpr int kGx = 3, kGy = 3;  // 3*3 = 9 sub-cells
    for (u32 y = 0; y < H && clumps_.size() < kMaxClumps; ++y) {
        for (u32 x = 0; x < W && clumps_.size() < kMaxClumps; ++x) {
            const GndCube& c = cubes[x + y * W];
            if (c.tileUp < 0 || static_cast<usize>(c.tileUp) >= surfs.size()) continue;
            const int tid = surfs[c.tileUp].textureId;
            if (!cellGrass[x + y * W] || tid < 0 || static_cast<usize>(tid) >= texTint.size()) continue;
            // Under-water cell (any corner below the water surface) -> no grass. Only when the map
            // actually has water (else the water level is meaningless and would wrongly cull the field).
            if (hasWater && (c.height[0] > wthresh || c.height[1] > wthresh ||
                             c.height[2] > wthresh || c.height[3] > wthresh)) continue;
            // Steep cell (cliff / rock face) -> no grass: grass fields are near-flat, rock slopes aren't
            // (S.: трава лезет на камни). Skip when the corner height spread is large (> ~1.2 world units).
            float hmin = c.height[0], hmax = c.height[0];
            for (int k = 1; k < 4; ++k) { hmin = std::min(hmin, c.height[k]); hmax = std::max(hmax, c.height[k]); }
            if (hmax - hmin > 12.0f) continue;
            // Between a spread of 6 and that cutoff the slope thins the grass out gradually (fewer and shorter
            // tufts), so a hillside does not end in a sharp grass line (uaRO-HD 3.0.24-beta.128).
            const float slopeKeep = std::clamp((12.0f - (hmax - hmin)) / 6.0f, 0.0f, 1.0f);
            const u32 tint = texTint[tid];
            for (int k = 0; k < kPerCell; ++k) {
                // Stratified: sub-cell (sc,sr) + a jittered position inside it -> even coverage.
                const int sc = k % kGx, sr = k / kGx;
                const float jx = (static_cast<float>(sc) + 0.2f + 0.6f * hash01(x, y, 1u + k * 7u)) / kGx;
                const float jz = (static_cast<float>(sr) + 0.2f + 0.6f * hash01(x, y, 2u + k * 7u)) / kGy;
                // Bilinear corner height (same mapping as MapRenderer::heightAt), world Y = -h*0.1.
                const float top = c.height[0] + (c.height[1] - c.height[0]) * jx;
                const float bot = c.height[2] + (c.height[3] - c.height[2]) * jx;
                const float gy = -(top + (bot - top) * jz) * 0.1f;
                const float wx = static_cast<float>(W) - (static_cast<float>(x) + jx);  // X mirror (world = W - cell)
                const float wz = static_cast<float>(y) + jz;
                const int m = std::min(kNumModels - 1,
                                       static_cast<int>(hash01(x, y, 3u + k * 7u) * kNumModels));  // random model
                if (hash01(x, y, 4u + k * 7u) > slopeKeep) continue;  // thinned out by the slope
                const float es = edgeScale(static_cast<float>(x) + jx, static_cast<float>(y) + jz) * (0.5f + 0.5f * slopeKeep);
                if (es < 0.05f) continue;  // the very edge of the field: no tuft
                const u32 lit = shaded(tint, shadeAt(static_cast<float>(x) + jx, static_cast<float>(y) + jz));
                clumps_.push_back({wx, wz, gy, lit, static_cast<u8>(m), static_cast<u8>(es * 255.0f + 0.5f)});
            }
        }
    }
    if (clumps_.empty()) { return false; }

    // Group tufts into spatial chunks so render() can draw only the chunks within the LOD radius (#lod).
    std::stable_sort(clumps_.begin(), clumps_.end(), [](const Clump& a, const Clump& b) {
        return grassChunkId(a.x, a.z) < grassChunkId(b.x, b.z);
    });

    grassyTexOut = grassyTex;
    return true;
}

std::shared_ptr<GrassRenderer::Prepared> GrassRenderer::prepare(const MapData& map, bool hasWater) {
    auto p = std::make_shared<Prepared>();
    if (!g_grassEnabled) return p;  // built when the setting turns on (MapRenderer::syncGrass)
    if (!prepareClumps(map, hasWater, p->clumps, p->grassyTex)) {
        p->none = true;  // S. 17.12 log: a desert map redid this on the game thread, 100-160 ms when it came in
        return p;
    }
    p->frac = g_grassHeightFrac;
    p->flowers = g_grassFlowers;
    meshOf(p->clumps, p->frac, p->flowers, p->vb, p->idx, p->chunks);
    p->ok = true;
    return p;
}

namespace {
// a step's time since the last one (ms): where a 20-40 ms grass load / seam regrass goes (S. 21.12 «оптимизация»)
struct Laps {
    std::chrono::steady_clock::time_point t = std::chrono::steady_clock::now();
    double all = 0.0;
    std::string parts;
    void lap(const char* what) {
        const auto n = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(n - t).count();
        t = n;
        all += ms;
        char b[48];
        std::snprintf(b, sizeof(b), "%s%s %.1f", parts.empty() ? "" : ", ", what, ms);
        parts += b;
    }
};
}  // namespace

bool GrassRenderer::load(Application& app, const MapData& map, bool hasWater, Prepared* pre) {
    Laps laps;
    // Instanced tufts (32 bytes each) where the GPU can; else the CPU-built crossed quads with vs_grass
    instanced_ = false;
    if (bgfxc::hasInstancing(bgfx::getCaps())) {
        program_ = acquire_program(app.assetDir(), "vs_grass_inst", "fs_grass");
        instanced_ = bgfx::isValid(program_);
    }
    if (!instanced_) program_ = acquire_program(app.assetDir(), "vs_grass", "fs_grass");
    if (!bgfx::isValid(program_)) {
        log::warn("GrassRenderer: sprite shader unavailable; no grass");
        return false;
    }
    u32 grassyTex = 0;
    const bool prepared = pre && pre->ok && pre->frac == g_grassHeightFrac && pre->flowers == g_grassFlowers;
    if (prepared) {
        clumps_ = std::move(pre->clumps);
        grassyTex = pre->grassyTex;
    } else if (!prepareClumps(map, hasWater, clumps_, grassyTex)) {
        clumps_.clear();
        release_program(program_); program_ = BGFX_INVALID_HANDLE; return false;
    }
    laps.lap("clumps");
    const u32 W = map.gnd.width(), H = map.gnd.height();
    grassTex_ = makeGrassAtlas();  // 5 tuft variants side by side (UV picks one per clump)
    sampler_ = bgfx::createUniform("s_tex", bgfx::UniformType::Sampler);
    fade_ = bgfx::createUniform("u_spriteFade", bgfx::UniformType::Vec4);
    bias_ = bgfx::createUniform("u_spriteBias", bgfx::UniformType::Vec4);
    wind_ = bgfx::createUniform("u_wind", bgfx::UniformType::Vec4);
    gfade_ = bgfx::createUniform("u_grassFade", bgfx::UniformType::Vec4);
    if (instanced_) {
        inst_ = bgfx::createUniform("u_grassInst", bgfx::UniformType::Vec4);
        // The unit tuft: three sheets, turned and leant by the shader; position = (side -1..+1, up 0..1, sheet 0..2),
        // texcoord = (u within the atlas cell, v 1 at the root). A sheet is cut to the fan of its blades (narrow at the
        // root, whole at 0.58, a little in at the top): 31 % less of the empty texture to shade (S. 26.12 log: the fields
        // cost 17 ms of GPU instead of 11 since the third sheet).
        static const float kRow[3][2] = {{0.0f, 0.34f}, {0.58f, 1.0f}, {0.95f, 0.78f}};  // up, half-width
        static const auto kUnit = [] {
            std::array<float, 3 * 6 * 5> v{};
            usize at = 0;
            for (int sheet = 0; sheet < 3; ++sheet)
                for (const auto& row : kRow)
                    for (const float side : {-row[1], row[1]})
                        for (const float f : {side, row[0], static_cast<float>(sheet), 0.5f + 0.5f * side, 1.0f - row[0]}) v[at++] = f;
            return v;
        }();
        static const auto kUnitIdx = [] {
            std::array<u16, 3 * kSheetIdx> v{};
            usize at = 0;
            for (int sheet = 0; sheet < 3; ++sheet)
                for (const int q : {0, 1, 3, 0, 3, 2, 2, 3, 5, 2, 5, 4}) v[at++] = static_cast<u16>(sheet * 6 + q);
            return v;
        }();
        bgfx::VertexLayout ul;
        ul.begin()
            .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
            .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
            .end();
        unitVb_ = bgfx::createVertexBuffer(bgfx::makeRef(kUnit.data(), sizeof(kUnit)), ul);
        unitIb_ = bgfx::createIndexBuffer(bgfx::makeRef(kUnitIdx.data(), sizeof(kUnitIdx)));
    }
    ready_ = true;
    laps.lap("gpu objects");
    if (prepared) {  // the mesh made on the worker: upload only
        uploadMesh(std::move(pre->vb), std::move(pre->idx), std::move(pre->chunks), pre->frac, pre->flowers);
        pre->vb.clear(), pre->idx.clear();
    } else {
        buildMesh(g_grassHeightFrac);
    }
    laps.lap(prepared ? "mesh upload" : "mesh build");
    if (laps.all >= 8.0) log::info("GrassRenderer: load {:.1f} ms ({})", laps.all, laps.parts);
    log::info("GrassRenderer: {} tufts on {} grassy textures ({}x{}), height frac {}",
              clumps_.size(), grassyTex, W, H, g_grassHeightFrac);
    return true;
}

void GrassRenderer::buildMesh(float heightFrac) {
    if (!ready_ || clumps_.empty()) { quadCount_ = 0; return; }
    std::vector<u8> vb;
    std::vector<u32> idx;
    std::vector<Chunk> chunks;
    meshOf(clumps_, heightFrac, g_grassFlowers, vb, idx, chunks);
    uploadMesh(std::move(vb), std::move(idx), std::move(chunks), heightFrac, g_grassFlowers);
}

void GrassRenderer::meshOf(const std::vector<Clump>& clumps_, float heightFrac, bool flowers, std::vector<u8>& vbOut,
                           std::vector<u32>& idx, std::vector<Chunk>& chunks_) {
    // One 32-byte instance per tuft (S. 17.12: 8 vertices + 12 indices were ~240 bytes a tuft, ~60 MB a grassy map);
    // the shader (vs_grass_inst) builds its quads. Chunks count instances.
    const float frac = std::clamp(heightFrac, 0.05f, 1.0f);
    const float h = kHeightBase * frac;    // tuft height
    const float hw = kWidthBase * frac;    // tuft half-width (independent of height now)
    std::vector<GInstance> inst;
    idx.clear();
    inst.reserve(clumps_.size());
    chunks_.clear();
    const float tuftReach = hw + h + 0.5f;  // pad the chunk circle by a tuft's size so edge tufts aren't culled
    int curChunk = INT_MIN;
    u32 chunkStart = 0;
    float cMinX = 0, cMaxX = 0, cMinZ = 0, cMaxZ = 0, cMinY = 0, cMaxY = 0;
    auto closeChunk = [&](u32 end) {
        if (curChunk == INT_MIN || end == chunkStart) return;
        Chunk ch;
        ch.cx = (cMinX + cMaxX) * 0.5f;
        ch.cz = (cMinZ + cMaxZ) * 0.5f;
        const float ex = (cMaxX - cMinX) * 0.5f, ez = (cMaxZ - cMinZ) * 0.5f;
        ch.radius = std::sqrt(ex * ex + ez * ez) + tuftReach;
        ch.cy = (cMinY + cMaxY) * 0.5f;
        ch.halfY = (cMaxY - cMinY) * 0.5f + tuftReach;
        ch.idxStart = chunkStart;
        ch.idxCount = end - chunkStart;
        chunks_.push_back(ch);
    };

    const float uStep = 1.0f / static_cast<float>(kNumModels);
    for (const Clump& c : clumps_) {
        if (c.gone) continue;
        const int cid = grassChunkId(c.x, c.z);
        if (cid != curChunk) {
            closeChunk(static_cast<u32>(inst.size()));
            curChunk = cid;
            chunkStart = static_cast<u32>(inst.size());
            cMinX = cMaxX = c.x; cMinZ = cMaxZ = c.z; cMinY = cMaxY = c.groundY;
        }
        cMinX = std::min(cMinX, c.x); cMaxX = std::max(cMaxX, c.x);
        cMinZ = std::min(cMinZ, c.z); cMaxZ = std::max(cMaxZ, c.z);
        const float height = h * (c.scale / 255.0f);
        cMinY = std::min(cMinY, c.groundY); cMaxY = std::max(cMaxY, c.groundY + height);
        // Flower head (#grassflowers): a scattered subset gets a bright head colour on the TOP verts only.
        const u32 cellX = static_cast<u32>(c.x * 2.0f), cellZ = static_cast<u32>(c.z * 2.0f);
        // The tuft's random turn to appear at the LOD edge (vs_grass u_grassFade). 1..255: a tuft at 0 never goes.
        const u32 turn = 1u + static_cast<u32>(hash01(cellX, cellZ, 0x7du) * 254.0f);
        const u32 col = c.abgr & 0x00FFFFFFu;  // base (rooted) colour = the cell tile's mean grass green
        u32 topCol = col;
        if (flowers && hash01(cellX, cellZ, 0x51u) < 0.16f)
            topCol = flowerColour(static_cast<int>(hash01(cellX, cellZ, 0x9cu) * kNumFlowers) % kNumFlowers) & 0x00FFFFFFu;
        inst.push_back({c.x, c.groundY, c.z, height, static_cast<float>(c.model) * uStep, static_cast<float>(col),
                        static_cast<float>(topCol), static_cast<float>(turn)});
    }
    closeChunk(static_cast<u32>(inst.size()));  // finalise the last chunk
    vbOut.resize(inst.size() * sizeof(GInstance));
    if (!inst.empty()) std::memcpy(vbOut.data(), inst.data(), vbOut.size());
}

namespace {
// Hand a vector to bgfx without a copy: bgfx frees it once uploaded (S. 17.12 log: a map's 200-260k tufts are
// ~60 MB of vertices + indices; bgfx::copy of that on the game thread was most of the 20-123 ms "grass" step).
template <class T>
const bgfx::Memory* ownedMemory(std::vector<T>&& v) {
    auto* held = new std::vector<T>(std::move(v));
    return bgfx::makeRef(held->data(), static_cast<u32>(held->size() * sizeof(T)),
                         [](void*, void* user) { deleteVector(static_cast<std::vector<T>*>(user)); }, held);
}
}  // namespace

void GrassRenderer::uploadMesh(std::vector<u8>&& vb, std::vector<u32>&& idx, std::vector<Chunk> chunks,
                               float heightFrac, bool flowers) {
    if (bgfx::isValid(vbh_)) { bgfx::destroy(vbh_); vbh_ = BGFX_INVALID_HANDLE; }
    if (bgfx::isValid(ibh_)) { bgfx::destroy(ibh_); ibh_ = BGFX_INVALID_HANDLE; }
    idx.clear();
    const u32 n = static_cast<u32>(vb.size() / sizeof(GInstance));
    builtHeight_ = heightFrac;
    builtFlowers_ = flowers;
    builtHw_ = kWidthBase * std::clamp(heightFrac, 0.05f, 1.0f);
    if (n == 0) {  // every tuft on a dropped cell
        chunks_.clear();
        quadCount_ = 0;
        return;
    }
    quadCount_ = n;  // tufts (instances)
    chunks_ = std::move(chunks);
    if (instanced_) {
        bgfx::VertexLayout layout;  // 32 bytes a tuft: read as i_data0 / i_data1
        layout.begin()
            .add(bgfx::Attrib::TexCoord7, 4, bgfx::AttribType::Float)
            .add(bgfx::Attrib::TexCoord6, 4, bgfx::AttribType::Float)
            .end();
        vbh_ = bgfx::createVertexBuffer(ownedMemory(std::move(vb)), layout);
        return;
    }
    // No instancing on this GPU: the quads of vs_grass_inst made on the CPU (12 vertices, 18 indices a tuft)
    const GInstance* in = reinterpret_cast<const GInstance*>(vb.data());
    const float hw = builtHw_, uStep = 1.0f / static_cast<float>(kNumModels);
    std::vector<GVertex> verts;
    std::vector<u32> ix;
    verts.reserve(static_cast<usize>(n) * 12);
    ix.reserve(static_cast<usize>(n) * 18);
    const auto lit = [](u32 rgb, float k) {  // a flower keeps its hue
        float c[3], most = 255.0f;
        for (int q = 0; q < 3; ++q) c[q] = static_cast<float>((rgb >> (q * 8)) & 0xffu) * k, most = std::max(most, c[q]);
        u32 out = 0;
        for (int q = 0; q < 3; ++q) out |= static_cast<u32>(c[q] * 255.0f / most + 0.5f) << (q * 8);
        return out;
    };
    for (u32 i = 0; i < n; ++i) {
        const GInstance& t = in[i];
        const u32 turn = static_cast<u32>(t.turn) << 24;
        const float by = t.y, ty = t.y + t.height, u0 = t.u0, u1 = t.u0 + uStep;
        const float way = std::fmod(t.turn * 2.399f + t.x * 7.0f + t.z * 11.0f, 6.2832f);
        for (int sheet = 0; sheet < 3; ++sheet) {
            const float a = way + static_cast<float>(sheet) * 2.0944f, ca = std::cos(a), sa = std::sin(a);
            const float ax = ca * hw, az = sa * hw, root = 0.05f * t.height, tip = 0.55f * t.height;
            const u32 col = lit(static_cast<u32>(t.col), 0.78f) | turn;
            const u32 top = lit(static_cast<u32>(t.top), 1.6f + 0.3f * 0.7071f * (ca - sa)) | turn;
            const u32 base = static_cast<u32>(verts.size());
            verts.push_back({t.x - ax - sa * root, by, t.z - az + ca * root, u0, 1.0f, col});
            verts.push_back({t.x + ax - sa * root, by, t.z + az + ca * root, u1, 1.0f, col});
            verts.push_back({t.x + ax - sa * tip, ty, t.z + az + ca * tip, u1, 0.0f, top});
            verts.push_back({t.x - ax - sa * tip, ty, t.z - az + ca * tip, u0, 0.0f, top});
            for (u32 k : {0u, 1u, 2u, 0u, 2u, 3u}) ix.push_back(base + k);
        }
    }
    vb.clear();
    std::vector<u8> bytes(verts.size() * sizeof(GVertex));
    std::memcpy(bytes.data(), verts.data(), bytes.size());
    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Uint8, true)
        .end();
    vbh_ = bgfx::createVertexBuffer(ownedMemory(std::move(bytes)), layout);
    ibh_ = bgfx::createIndexBuffer(ownedMemory(std::move(ix)), BGFX_BUFFER_INDEX32);
}

void GrassRenderer::destroy() {
    if (bgfx::isValid(vbh_)) bgfx::destroy(vbh_);
    if (bgfx::isValid(ibh_)) bgfx::destroy(ibh_);
    if (bgfx::isValid(grassTex_)) bgfx::destroy(grassTex_);
    if (bgfx::isValid(sampler_)) bgfx::destroy(sampler_);
    if (bgfx::isValid(fade_)) bgfx::destroy(fade_);
    if (bgfx::isValid(bias_)) bgfx::destroy(bias_);
    if (bgfx::isValid(wind_)) bgfx::destroy(wind_);
    if (bgfx::isValid(gfade_)) bgfx::destroy(gfade_);
    if (bgfx::isValid(program_)) release_program(program_);
    if (bgfx::isValid(inst_)) bgfx::destroy(inst_);
    if (bgfx::isValid(unitVb_)) bgfx::destroy(unitVb_);
    if (bgfx::isValid(unitIb_)) bgfx::destroy(unitIb_);
    inst_ = BGFX_INVALID_HANDLE; unitVb_ = BGFX_INVALID_HANDLE; unitIb_ = BGFX_INVALID_HANDLE;
    vbh_ = BGFX_INVALID_HANDLE; ibh_ = BGFX_INVALID_HANDLE; grassTex_ = BGFX_INVALID_HANDLE;
    sampler_ = BGFX_INVALID_HANDLE; fade_ = BGFX_INVALID_HANDLE; bias_ = BGFX_INVALID_HANDLE;
    wind_ = BGFX_INVALID_HANDLE;
    gfade_ = BGFX_INVALID_HANDLE;
    program_ = BGFX_INVALID_HANDLE;
    clumps_.clear();
    reground_.reset();
    quadCount_ = 0;
    builtHeight_ = -1.0f;
    ready_ = false;
}

void GrassRenderer::reground(const Gnd& gnd) {
    if (!ready_ || clumps_.empty()) return;
    if (builtHeight_ < 0.0f) {  // no mesh yet: the first render builds it
        regroundClumps(clumps_, static_cast<int>(gnd.width()), static_cast<int>(gnd.height()), gnd.cubes());
        return;
    }
    auto job = std::make_shared<Reground>();
    job->p.clumps = clumps_;
    job->p.frac = builtHeight_;
    job->p.flowers = builtFlowers_;
    reground_ = job;
    std::thread([job, W = static_cast<int>(gnd.width()), H = static_cast<int>(gnd.height()), cubes = gnd.cubes()] {
        prof::g_background = true;  // not a frame's work
        configureCurrentThread(ThreadRole::Logic, "grass");
        Prepared& q = job->p;
        regroundClumps(q.clumps, W, H, cubes);
        meshOf(q.clumps, q.frac, q.flowers, q.vb, q.idx, q.chunks);
        q.ok = true;
        job->done.store(true);
    }).detach();
}

std::shared_ptr<GrassRenderer::Prepared> GrassRenderer::snapshot() const {
    if (!ready_ || clumps_.empty() || builtHeight_ < 0.0f) return nullptr;
    auto p = std::make_shared<Prepared>();
    p->clumps = clumps_;
    p->frac = builtHeight_;
    p->flowers = builtFlowers_;
    return p;
}

void GrassRenderer::regroundPrepared(Prepared& p, const Gnd& gnd) {
    regroundClumps(p.clumps, static_cast<int>(gnd.width()), static_cast<int>(gnd.height()), gnd.cubes());
    meshOf(p.clumps, p.frac, p.flowers, p.vb, p.idx, p.chunks);
    p.ok = true;
}

void GrassRenderer::adopt(Prepared& p) {
    if (!ready_ || !p.ok || p.clumps.size() != clumps_.size()) return;
    reground_.reset();  // for a ground older than this one
    Laps laps;
    clumps_ = std::move(p.clumps);
    laps.lap("clumps");
    if (p.frac == builtHeight_ && p.flowers == builtFlowers_)
        uploadMesh(std::move(p.vb), std::move(p.idx), std::move(p.chunks), p.frac, p.flowers);
    else if (builtHeight_ >= 0.0f)
        buildMesh(builtHeight_);  // the setting changed meanwhile
    laps.lap("mesh");
    if (laps.all >= 8.0) log::info("GrassRenderer: adopt {:.1f} ms ({}; {} tufts)", laps.all, laps.parts, clumps_.size());
}

void GrassRenderer::regroundClumps(std::vector<Clump>& clumps, int W, int H, const std::vector<GndCube>& cubes) {
    if (W <= 0 || H <= 0 || cubes.size() < static_cast<usize>(W) * H) return;
    for (Clump& c : clumps) {
        const float gx = static_cast<float>(W) - c.x;  // un-mirror (world = W - cell)
        const int ix = std::clamp(static_cast<int>(std::floor(gx)), 0, W - 1);
        const int iy = std::clamp(static_cast<int>(std::floor(c.z)), 0, H - 1);
        const float jx = std::clamp(gx - static_cast<float>(ix), 0.0f, 1.0f);
        const float jz = std::clamp(c.z - static_cast<float>(iy), 0.0f, 1.0f);
        const GndCube& q = cubes[static_cast<usize>(iy) * W + ix];
        // no ground there any more (dropped under the other map's): no grass (S. 15.12)
        c.gone = q.tileUp < 0;
        const float top = q.height[0] + (q.height[1] - q.height[0]) * jx;
        const float bot = q.height[2] + (q.height[3] - q.height[2]) * jx;
        c.groundY = -(top + (bot - top) * jz) * 0.1f;
    }
}

void GrassRenderer::render(double time, float playerX, float playerZ, const float* offset, const Frustum* fr,
                           float maxDist) {
    if (!ready_ || !g_grassEnabled) return;
    if (reground_ && reground_->done.load()) {
        const std::shared_ptr<Reground> job = std::move(reground_);
        adopt(job->p);
    }
    if (g_grassHeightFrac != builtHeight_ || g_grassFlowers != builtFlowers_) buildMesh(g_grassHeightFrac);
    if (quadCount_ == 0 || !bgfx::isValid(vbh_) || g_gpuTest.without(GpuTest::Grass)) return;
    const float fade[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    // Wind sway of the blade tips (#grasswind, default on). One slow wind for the whole field; the tip
    // amplitude scales with the tuft height so short grass barely stirs and tall grass leans. Toggle off
    // -> amplitude 0, so vs_grass keeps drawing but holds the blades still.
    static const float kWindDirX = 0.9578f, kWindDirZ = 0.2873f;  // fixed over-the-ground direction (unit)
    const float amp = g_grassWind ? (kHeightBase * g_grassHeightFrac * 0.18f) : 0.0f;
    const float wind[4] = {kWindDirX, kWindDirZ, static_cast<float>(time), amp};
    // No depth bias: grass uses honest depth so 3D models (fences/trees/buildings) occlude it correctly
    // (a forward bias made grass punch THROUGH models — S.: "почему трава перекрывает 3д модели?").
    // Foreground grass (nearer the camera than an actor) still covers the char/mobs' lower body via
    // normal depth, so they read as standing in the grass without the bias.
    const float bias[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    // Alpha-cutout foliage: opaque where the blade is (fs_sprite3d discards a<0.5), writes depth so it
    // occludes / is occluded correctly. No blending.
    const u64 state = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS;
    const float lodR = g_lodRadius;  // #lod: grass also honours the LOD radius (S.)
    // the outer fifth of the radius (at least 4 cells) is where tufts thin out one by one (vs_grass)
    const float gfade[4] = {playerX, playerZ, lodR, lodR > 0.5f ? std::max(4.0f, lodR * 0.2f) : 0.0f};

    const float three = kThreeSheets * g_nearDetail, two = kTwoSheets * g_nearDetail;  // nearer on a busy GPU
    const float instU[4] = {builtHw_, 1.0f / static_cast<float>(kNumModels), three, two};
    auto submitRange = [&](u32 start, u32 count, u32 sheets) {  // in tufts
        if (offset) bgfx::setTransform(offset);
        if (instanced_) {
            bgfx::setVertexBuffer(0, unitVb_);
            bgfx::setIndexBuffer(unitIb_, 0, sheets * kSheetIdx);
            bgfx::setInstanceDataBuffer(vbh_, start, count);
            bgfx::setUniform(inst_, instU);
        } else {
            bgfx::setVertexBuffer(0, vbh_);
            bgfx::setIndexBuffer(ibh_, start * 18u, count * 18u);
        }
        bgfx::setTexture(0, sampler_, grassTex_);
        bgfx::setUniform(fade_, fade);
        bgfx::setUniform(bias_, bias);
        bgfx::setUniform(wind_, wind);
        bgfx::setUniform(gfade_, gfade);
        bgfx::setState(state);
        g_look.bindSun(1, true);
        bgfx::submit(0, program_);
    };

    if ((lodR <= 0.5f && !fr && maxDist <= 0.0f) || chunks_.empty()) {
        submitRange(0, quadCount_, 3);  // LOD off: draw the whole grass in one call
        return;
    }
    // Only the chunks within the LOD radius of the player (LOD on) and inside the camera (S. 15.12).
    for (const Chunk& ch : chunks_) {
        const float dx = ch.cx - playerX, dz = ch.cz - playerZ;
        if (lodR > 0.5f && std::sqrt(dx * dx + dz * dz) - ch.radius > lodR) continue;
        if (maxDist > 0.0f && std::sqrt(dx * dx + dz * dz) - ch.radius > maxDist) continue;  // a neighbour's far part
        if (fr && !fr->sphereVisible(Vec3{ch.cx, ch.cy, ch.cz}, std::sqrt(ch.radius * ch.radius + ch.halfY * ch.halfY)))
            continue;
        // The shader leaves sheets out tuft by tuft; a chunk wholly past a border does not even send them
        const float d = std::sqrt(dx * dx + dz * dz) - ch.radius;
        submitRange(ch.idxStart, ch.idxCount, d < three + 1.0f ? 3u : d < two + 1.0f ? 2u : 1u);
    }
}

} // namespace uaro
