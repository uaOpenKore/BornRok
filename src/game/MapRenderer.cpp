#include "game/MapRenderer.hpp"
#include "game/ReliefUp.hpp"
#include "core/BcEncode.hpp"
#include "core/PrepStats.hpp"
#include "core/math/Frustum.hpp"

#include "core/FrameProf.hpp"
#include "core/thread/ThreadRole.hpp"
#include "render/SharedTextures.hpp"
#include "resource/TexDiskCache.hpp"
#include "upscale/Upscaler.hpp"
#include "upscale/Feeds.hpp"

#include <algorithm>
#include <cstdio>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <optional>
#include <thread>
#include <utility>
#include <unordered_set>

#include "app/Application.hpp"
#include "core/simd/Kernels.hpp"
#include "core/Log.hpp"
#include "core/thread/FreeLater.hpp"
#include "formats/ImageIO.hpp"
#include "render/SamplerFilter.hpp"
#include "render/SceneLook.hpp"
#include "render/Shader.hpp"
#include "render/TexCompress.hpp"
#include "render/Xbr.hpp"
#include "world/MapLoader.hpp"
#include "resource/EmbeddedReference.hpp"

namespace uaro {

namespace {
// CLAMP wrap kills the ground texture seams (S.: "полоски сгонки текстур ... свести 1 пиксель"):
// ~87% of GND tiles sit on the texture border (u/v at 0 or 1), and with the default REPEAT wrap
// the bilinear/anisotropic tap there bleeds in the OPPOSITE edge's texels — a thin line at every
// tile join, worst at the lower mips. No tile tiles past [0,1] (verified across dungeon+city maps
// via maptest UVRANGE), so clamping to the edge is lossless for the tiling and removes the bleed.
constexpr u64 kGroundTexFlags = BGFX_SAMPLER_MIN_ANISOTROPIC | BGFX_SAMPLER_MAG_ANISOTROPIC |
                                BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
// The draws give their own flags, so they name it again.
constexpr u32 kGroundAniso = static_cast<u32>(BGFX_SAMPLER_MIN_ANISOTROPIC | BGFX_SAMPLER_MAG_ANISOTROPIC);

// xBR 4x upscale of a ground texture (#xbr), in place. Ground UVs are normalised [0,1] per tile, so an
// upscaled tile needs no logical bookkeeping -- just denser pixels. No-op when the toggle is off.
void xbrUpscaleImage(Image& img) {
    if (!g_xbrUpscale || !img.valid()) return;
    prepstat::Timer pt(prepstat::KeyXbr);
    const int w = static_cast<int>(img.width), h = static_cast<int>(img.height);
    // A tile that is already hi-res (texture_x4 pack: 1024 px instead of RO's 256) gains nothing from a
    // pixel-art upscale -- it only became a 4096x4096 texture (64 MB + mips each) and most of a 25 s map
    // load (S. 2026-11-30 hitch log). xBR stays for the original-size tiles.
    if (w > 256 || h > 256) return;
    if (static_cast<usize>(w) * static_cast<usize>(h) * 4u != img.rgba.size()) return;
    std::vector<uint32_t> argb(static_cast<usize>(w) * static_cast<usize>(h));
    for (usize i = 0; i < argb.size(); ++i) {
        const u8* p = &img.rgba[i * 4];
        argb[i] = (uint32_t(p[3]) << 24) | (uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | uint32_t(p[2]);
    }
    std::vector<uint32_t> up = xbr::scale4(argb.data(), w, h);
    if (up.empty()) return;
    img.width = static_cast<u32>(w * 4);
    img.height = static_cast<u32>(h * 4);
    img.rgba.resize(static_cast<usize>(img.width) * static_cast<usize>(img.height) * 4u);
    for (usize i = 0; i < up.size(); ++i) {
        const uint32_t c = up[i];
        u8* p = &img.rgba[i * 4];
        p[0] = u8((c >> 16) & 255);
        p[1] = u8((c >> 8) & 255);
        p[2] = u8(c & 255);
        p[3] = u8((c >> 24) & 255);
    }
}
// Build a tightly-packed RGBA mip chain (2x2 box filter) so ground textures can
// use mipmaps + anisotropic filtering — removes the shimmer/moire at distance.
std::vector<u8> buildMipChain(const Image& img) {
    prepstat::Timer pt(prepstat::Mips);
    std::vector<u8> out(img.rgba);  // level 0
    std::vector<u8> prev = img.rgba;
    u32 pw = img.width, ph = img.height;
    while (pw > 1 || ph > 1) {
        const u32 nw = std::max<u32>(1, pw >> 1);
        const u32 nh = std::max<u32>(1, ph >> 1);
        std::vector<u8> cur(static_cast<usize>(nw) * nh * 4);
        kern::kernels().mipDown(prev.data(), pw, ph, cur.data(), nw, nh);  // AVX2 when the CPU has it
        out.insert(out.end(), cur.begin(), cur.end());
        prev.swap(cur);
        pw = nw;
        ph = nh;
    }
    return out;
}
} // namespace

namespace {
// One ground tile as the GPU takes it: colour key + despill, xBR, the mip chain, its 1x1 average, BC on the fly.
// Below this many texels a tile is converted faster than its file is read back (no disk cache).
constexpr usize kCacheMinTexels = 64 * 64;
MapPrep::Tile fromCache(texcache::Entry&& e) {
    MapPrep::Tile t;
    t.w = e.w;
    t.h = e.h;
    t.fmt = e.fmt;
    std::copy_n(e.avg, 4, t.avg);
    t.chain = std::move(e.chain);
    return t;
}
void toCache(u64 key, const MapPrep::Tile& t) {
    texcache::Entry e;
    e.w = t.w;
    e.h = t.h;
    e.fmt = t.fmt;
    std::copy_n(t.avg, 4, e.avg);
    e.chain = t.chain;
    texcache::global().put(key, e);
}
MapPrep::Tile groundTile(Image keyed) {
    // converted before (S. 17.12 disk cache): keyed by the decoded pixels + the settings that shape the result
    u64 ckey = 0;
    const bool cache = texcache::global().isOpen() && keyed.valid() &&
                       static_cast<usize>(keyed.width) * keyed.height >= kCacheMinTexels;
    if (cache) {
        ckey = texcache::keyOf('g', keyed.rgba.data(), keyed.rgba.size(),
                               keyed.width | (u64(keyed.height) << 16) | (u64(g_xbrUpscale) << 32) |
                                   (u64(g_texCompress.load()) << 33));
        if (auto e = texcache::global().get(ckey); e && !e->chain.empty()) return fromCache(std::move(*e));
    }
    MapPrep::Tile t;
    keyAndDespillMagenta(keyed);
    xbrUpscaleImage(keyed);  // #xbr: optional 4x pixel-art upscale (normalised UVs -> safe)
    t.chain = buildMipChain(keyed);
    t.w = static_cast<u16>(keyed.width);
    t.h = static_cast<u16>(keyed.height);
    std::copy_n(t.chain.end() - 4, 4, t.avg);
    compressMipChain(t.chain, t.w, t.h, t.fmt);  // BC1/BC3 on the fly (S. 17.12)
    if (cache && !t.chain.empty()) toCache(ckey, t);
    return t;
}
// Half size per side (low video memory, MapPrep::half), never under 16.
void halveImage(Image& img) {
    prepstat::Timer pt(prepstat::Resize);
    if (!img.valid()) return;
    const u32 m = std::max(img.width, img.height);
    if (m > 32) downscaleToMaxDim(img, m / 2);
}
constexpr float kNoReliefFar = 100.0f;  // world units = 200 map cells: no ground relief past it (S. 17.12)
// Run work(i) for i in [0, n) on `threads` threads (this one included).
template <class F>
void parallelFor(usize n, unsigned threads, F&& work) {
    std::atomic<usize> next{0};
    auto run = [&] {
        for (usize i; (i = next.fetch_add(1)) < n;) work(i);
    };
    std::vector<std::thread> pool;
    prepstat::Stats* const ps = prepstat::t_cur;  // the helpers work for the same prepare (S. 17.12 measuring)
    for (unsigned t = 1; t < threads && t < n; ++t) pool.emplace_back([&run, ps] { prepstat::onHelper(ps, run); });
    run();
    for (auto& t : pool) t.join();
}
}  // namespace

std::vector<u8> MapRenderer::lightmapChain(const Gnd& gnd, int& w, int& h) {
    w = h = 0;
    int lw = 0, lh = 0;
    std::vector<u8> limg = GroundMesh::buildLightmap(gnd, lw, lh);
    if (limg.empty() || lw <= 0 || lh <= 0) return {};
    Image lmImg;
    lmImg.width = static_cast<u32>(lw);
    lmImg.height = static_cast<u32>(lh);
    lmImg.rgba = std::move(limg);
    w = lw, h = lh;
    return buildMipChain(lmImg);  // 2x2 box mips, tightly packed
}

std::unique_ptr<MapPrep> MapRenderer::prepare(Vfs& vfs, const std::string& mapName, unsigned threads,
                                              bool healFiller, bool half, const std::atomic<bool>* stop,
                                              const std::atomic<bool>* hurry) {
    const auto stopped = [stop] { return stop && stop->load(std::memory_order_relaxed); };
    using LoadClock = std::chrono::steady_clock;
    const auto t0 = LoadClock::now();
    threads = std::max(1u, threads);
    prepstat::Stats pst;
    prepstat::Bind pbind(&pst);
    texcache::global().slowestMs = 0;
    const u64 cacheHits0 = texcache::global().hits, cacheMiss0 = texcache::global().misses;
    // The filler is healed only on a map of the world sheet (one that can have neighbours beside it): a dungeon's
    // maze walls are topped with that same BLACK / BACKSIDE picture (in_sphinx1, moc_pryd01: S. 17.12 «нету стен у
    // лабиринта»), and healing them laid the maze flat.
    if (healFiller) {
        std::string key = mapName;
        if (const auto dot = key.rfind('.'); dot != std::string::npos) key.resize(dot);
        for (char& ch : key) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        std::size_t n = 0;
        int sw = 0, sh = 0;
        const ref::WorldTile* tiles = ref::worldSheet(n, sw, sh);
        bool onSheet = false;
        for (std::size_t i = 0; i < n && !onSheet; ++i) onSheet = key == tiles[i].map && tiles[i].w > 0 && tiles[i].h > 0;
        healFiller = onSheet;
    }
    auto md = MapLoader::load(vfs, mapName, healFiller, threads, stop);
    if (stopped()) return nullptr;
    if (!md) {
        log::error("MapRenderer: failed to load map '{}'", mapName);
        return nullptr;
    }
    if (md->ground.vertices.empty()) {
        log::warn("MapRenderer: '{}' has no ground geometry", mapName);
        return nullptr;
    }
    auto p = std::make_unique<MapPrep>();
    p->name = mapName;
    p->map = std::move(*md);
    MapData& map = p->map;
    const auto t1 = LoadClock::now();
    p->msRead = std::chrono::duration<double, std::milli>(t1 - t0).count();

    // Texture size cap (g_texMaxDim, Settings -> Video -> Texture Size): shrink the decoded tiles IN
    // PLACE, so the upload, the relief maps made from them and the copy kept in RAM for the whole map
    // (grass reads its tint from it) are all capped.
    if (g_texMaxDim > 0)
        for (auto& img : map.textures)
            if (img && img->valid()) downscaleToMaxDim(*img, static_cast<u32>(g_texMaxDim));
    p->half = half;
    if (half)  // low video memory: a neighbour at half size per side (the relief maps made from these too)
        for (auto& img : map.textures)
            if (img) halveImage(*img);
    p->lift = neighbor_lift_stats(map.gnd, map.rsw.water().level);  // for the placing beside another map
    // Key + xBR + mip chain of every tile (pure CPU work on independent images).
    p->ground.resize(map.textures.size());
    parallelFor(map.textures.size(), threads, [&](usize i) {
        const auto& img = map.textures[i];
        if (stopped() || !img || !img->valid()) return;
        // resident for another map already (S. 16.12: one copy of a tile the maps share)
        if (i < map.gnd.textures().size()) {
            if (shared_tex::has(shared_tex::key('g', map.gnd.textures()[i]))) {  // the full one: no more memory
                p->ground[i].shared = true;
                p->ground[i].kind = 'g';
                return;
            }
            if (half && shared_tex::has(shared_tex::key('G', map.gnd.textures()[i]))) {
                p->ground[i].shared = true;
                p->ground[i].kind = 'G';
                return;
            }
        }
        // Punch out the magenta colour-key (#ff00ff) to alpha 0 so fs_ground can discard it --
        // RO's floating walkways/platforms use it for their transparent border (S.: "розовый
        // должен быть прозрачным") -- and despill the anti-aliased rim so a PNG override with
        // soft edges over magenta doesn't leave a pink halo (shared with the model path).
        p->ground[i] = groundTile(*img);
    });

    auto tSec = LoadClock::now();  // the sections after the load, wall time on this thread (S. 21.12)
    const auto sec = [&tSec] {
        const auto now = LoadClock::now();
        const double ms = std::chrono::duration<double, std::milli>(now - tSec).count();
        tSec = now;
        return ms;
    };
    const double msTiles = sec();
    if (stopped()) return nullptr;
    // The per-tile relief maps exist only while Normals is on (see syncNormals).
    if (g_normalsFactor > 0.001f) {
        p->relief = buildReliefTiles(vfs, map, threads, half);
        p->reliefBuilt = true;
    }

    // Lightmap (baked shadows + coloured light) with its mips (trilinear, S.: "трилинейные мипы на лайтмапу").
    const double msRelief = sec();
    if (stopped()) return nullptr;
    p->lightmap = lightmapChain(map.gnd, p->lightmapW, p->lightmapH);
    const double msLightmap = sec();
    if (stopped()) return nullptr;

    // Per-cell environment light for tinting actors (#118): RSW ambient + diffuse * baked shadow, so a
    // sprite standing in a building's shadow is dimmed (RO does this). Same world->cell mapping as
    // heightAt; shadow = the cell's average lightmap alpha, gamma-matched (1.9) to the ground shader.
    {
        const Gnd& g = map.gnd;
        const int W = static_cast<int>(g.width()), H = static_cast<int>(g.height());
        const int lmW = g.lightmapW(), lmH = g.lightmapH();
        const std::vector<u8>& lm = g.lightmap();
        const auto& cubes = g.cubes();
        const auto& surfs = g.surfaces();
        const RswLight& L = map.rsw.light();
        p->cellLight.assign(static_cast<usize>(std::max(0, W)) * std::max(0, H), Vec3{1.0f, 1.0f, 1.0f});
        const usize tileStride = static_cast<usize>(lmW) * lmH * 4;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const GndCube& c = cubes[static_cast<usize>(y) * W + x];
                float s = 1.0f;
                if (c.tileUp >= 0 && static_cast<usize>(c.tileUp) < surfs.size()) {
                    const int lid = surfs[c.tileUp].lightmapId;
                    if (lid >= 0 && static_cast<usize>(lid) * tileStride + tileStride <= lm.size()) {
                        const usize tb = static_cast<usize>(lid) * tileStride;
                        int sum = 0;
                        for (int k = 0; k < lmW * lmH; ++k) sum += lm[tb + static_cast<usize>(k)];
                        if (lmW * lmH > 0) s = static_cast<float>(sum) / (lmW * lmH) / 255.0f;
                    }
                }
                s = std::pow(s, 1.9f);  // match the ground shader's kShadowGamma
                p->cellLight[static_cast<usize>(y) * W + x] = {
                    std::clamp(L.ambient[0] + L.diffuse[0] * s, 0.0f, 1.0f),
                    std::clamp(L.ambient[1] + L.diffuse[1] * s, 0.0f, 1.0f),
                    std::clamp(L.ambient[2] + L.diffuse[2] * s, 0.0f, 1.0f)};
            }
    }

    float minx = 1e30f, maxx = -1e30f, miny = 1e30f, maxy = -1e30f, minz = 1e30f, maxz = -1e30f;
    for (const auto& v : map.ground.vertices) {
        minx = std::min(minx, v.x); maxx = std::max(maxx, v.x);
        miny = std::min(miny, v.y); maxy = std::max(maxy, v.y);
        minz = std::min(minz, v.z); maxz = std::max(maxz, v.z);
    }
    p->center = {(minx + maxx) * 0.5f, (miny + maxy) * 0.5f, (minz + maxz) * 0.5f};

    const double msCellLight = sec();
    buildSandMask(map, mapName.rfind("xmas", 0) == 0, p->sandCells, p->sandW, p->sandH);  // Lutie: xmas*
    const double msSand = sec();
    p->models = ModelRenderer::prepareTextures(vfs, map, threads, false, nullptr, hurry);
    // the game waits for the rest: not at the lowest priority
    std::optional<NormalPriorityScope> awaited;
    if (hurry && hurry->load()) awaited.emplace();
    const double msModels = sec();
    if (stopped()) return nullptr;
    p->water = WaterRenderer::decodeFrames(vfs, p->map);
    p->waterMesh = WaterRenderer::buildMesh(p->map);
    const double msWater = sec();
    if (stopped()) return nullptr;
    p->grass = GrassRenderer::prepare(p->map, !p->water.empty());  // the tufts + their mesh (CPU), off the game thread
    const double msGrass = sec();
    log::info("MapRenderer: '{}' prepare steps ms (wall): load {:.0f} (see 'load steps'), ground tiles {:.0f}, relief "
              "{:.0f}, lightmap {:.0f}, cell light + bounds {:.0f}, sand {:.0f}, model textures {:.0f}, water {:.0f}, grass "
              "{:.0f}",
              mapName, p->msRead, msTiles, msRelief, msLightmap, msCellLight, msSand, msModels, msWater, msGrass);
    p->msCpu = std::chrono::duration<double, std::milli>(LoadClock::now() - t1).count();
    {  // S. 17.12 («делай замер»): what a disk cache of converted textures would save -- thread time by kind
        const auto ms = [&](prepstat::Kind k) { return static_cast<double>(pst.ns[k].load()) / 1e6; };
        const double all = p->msRead + p->msCpu + static_cast<double>(pst.poolNs.load()) / 1e6;
        double kinds = 0.0;
        for (int k = 0; k < prepstat::kKinds; ++k) kinds += ms(static_cast<prepstat::Kind>(k));
        const double conv = ms(prepstat::Decode) + ms(prepstat::KeyXbr) + ms(prepstat::Resize) + ms(prepstat::Mips) +
                            ms(prepstat::Bc);
        log::info("MapRenderer: '{}' prepare thread time {} ms ({} threads): decode {}, key/xBR {}, resize {}, mips {}, "
                  "BC {}, relief {}, pink scan {}, the rest {} (reads, meshes, lightmap, water, grass); a disk cache "
                  "would save about {} ms = {}%",
                  mapName, static_cast<int>(all), threads, static_cast<int>(ms(prepstat::Decode)),
                  static_cast<int>(ms(prepstat::KeyXbr)), static_cast<int>(ms(prepstat::Resize)),
                  static_cast<int>(ms(prepstat::Mips)), static_cast<int>(ms(prepstat::Bc)),
                  static_cast<int>(ms(prepstat::Relief)), static_cast<int>(ms(prepstat::Diag)),
                  static_cast<int>(std::max(0.0, all - kinds)), static_cast<int>(conv + ms(prepstat::Relief)),
                  all > 0.0 ? static_cast<int>((conv + ms(prepstat::Relief)) * 100.0 / all) : 0);
        const u64 hits = texcache::global().hits - cacheHits0, miss = texcache::global().misses - cacheMiss0;
        if (hits + miss > 0)
            log::info("MapRenderer: '{}' textures from the disk cache (slowest read {} ms): {} of {} (the rest converted and "
                      "kept; cache {} MB in {} files)",
                      mapName, texcache::global().slowestMs.load(), hits, hits + miss, texcache::global().bytes() >> 20, texcache::global().files());
    }
    return p;
}

bool MapRenderer::finish(Application& app, std::unique_ptr<MapPrep> prep) {
    if (!prep) return false;
    using LoadClock = std::chrono::steady_clock;
    const auto tLoad0 = LoadClock::now();
    auto lapMs = [](LoadClock::time_point& t) {
        const auto now = LoadClock::now();
        const double ms = std::chrono::duration<double, std::milli>(now - t).count();
        t = now;
        return ms;
    };
    auto tLap = tLoad0;
    const std::string mapName = prep->name;
    map_ = std::move(prep->map);
    cpuTexReleased_ = false;

    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Normal, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Uint8, true)
        .end();
    vbh_ = bgfx::createVertexBuffer(
        bgfx::copy(map_.ground.vertices.data(),
                   static_cast<u32>(map_.ground.vertices.size() * sizeof(GroundVertex))),
        layout);
    ibh_ = bgfx::createIndexBuffer(
        bgfx::copy(map_.ground.indices.data(),
                   static_cast<u32>(map_.ground.indices.size() * sizeof(u32))),
        BGFX_BUFFER_INDEX32);

    sampler_ = bgfx::createUniform("s_tex", bgfx::UniformType::Sampler);
    const u8 whitePx[4] = {255, 255, 255, 255};
    white_ = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_NONE,
                                   bgfx::copy(whitePx, 4));
    constexpr u64 kTexFlags = kGroundTexFlags;
    textures_.reserve(prep->ground.size());
    texShared_.clear();
    tileSolid_.assign(prep->ground.size(), 0);
    usize groundShared = 0;
    half_ = prep->half;
    reliefHalf_ = prep->half;
    texHalf_.clear();
    const auto tileKey = [this](usize ti, char kind) {
        return shared_tex::key(kind, ti < map_.gnd.textures().size() ? map_.gnd.textures()[ti] : std::string());
    };
    for (usize ti = 0; ti < prep->ground.size(); ++ti) {
        MapPrep::Tile& t = prep->ground[ti];
        if (t.shared) {
            const bgfx::TextureHandle h = shared_tex::acquire(tileKey(ti, t.kind ? t.kind : 'g'));
            if (bgfx::isValid(h)) {
                textures_.push_back(h);
                noteSolid(ti);
                texShared_.push_back(1);
                texHalf_.push_back(t.kind == 'G' ? 1 : 0);
                ++groundShared;
                continue;
            }
            // freed since the prepare skipped it: keyed + mipped + compressed on a worker after all (white meanwhile)
            if (ti < map_.textures.size() && map_.textures[ti] && map_.textures[ti]->valid()) {
                asyncGround_.push_back(std::async(std::launch::async, [ti, img = *map_.textures[ti], half = half_]() {
                    prof::g_background = true;  // not a frame's work
                    MapPrep::Tile gt = groundTile(img);
                    return PendingGround{ti, gt.w, gt.h, gt.fmt, std::move(gt.chain), half};
                }));
            }
        }
        texShared_.push_back(0);
        texHalf_.push_back(half_ ? 1 : 0);
        if (t.chain.size() >= 4) {  // deferred: the 1x1 average now (the last mip), the real one from pumpUploads
            textures_.push_back(bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_POINT,
                                                      bgfx::copy(t.avg, 4)));
            pendingGround_.push_back({ti, t.w, t.h, t.fmt, std::move(t.chain), half_});
        } else if (!t.chain.empty()) {
            textures_.push_back(shared_tex::publish(
                tileKey(ti, half_ ? 'G' : 'g'),
                bgfx::createTexture2D(t.w, t.h, true, 1, texFormatOf(t.fmt), kTexFlags,
                                      bgfx::copy(t.chain.data(), static_cast<u32>(t.chain.size()))),
                t.chain.size()));
            texShared_.back() = bgfx::isValid(textures_.back()) ? 1 : 0;
        } else {
            textures_.push_back(white_);
        }
    }
    prep->ground.clear();
    const double msGround = lapMs(tLap);

    // Optional normal maps (#107): see buildReliefTiles. Missing maps fall back to flatNrm_ (tangent-space
    // up) so the shader's slot-2 sampler is always bound.
    nrmSampler_ = bgfx::createUniform("s_nrm", bgfx::UniformType::Sampler);
    nrmParams_ = bgfx::createUniform("u_nrmParams", bgfx::UniformType::Vec4);
    lightDir_ = bgfx::createUniform("u_lightDir", bgfx::UniformType::Vec4);
    const u8 flatPx[4] = {128, 128, 255, 255};  // (0,0,1) in tangent space = no perturbation
    flatNrm_ = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_NONE,
                                     bgfx::copy(flatPx, 4));
    normalTextures_.clear();
    normalsBuilt_ = false;
    if (g_normalsFactor > 0.001f) {
        if (prep->reliefBuilt) {  // flat placeholders now, the real ones a few a frame (pumpUploads)
            for (usize i = 0; i < prep->relief.size(); ++i) {
                MapPrep::Tile& r = prep->relief[i];
                normalTextures_.push_back(flatNrm_);
                nrmShared_.push_back(0);
                if (r.shared) {  // another map's copy (S. 17.12: one copy of what the maps share)
                    const bgfx::TextureHandle h = shared_tex::acquire(reliefKey(i));
                    if (bgfx::isValid(h)) {
                        normalTextures_.back() = h;
                        nrmShared_.back() = 1;
                        continue;
                    }
                    // freed since the prepare skipped it: derived on a worker after all (flat meanwhile)
                    if (i < map_.textures.size() && map_.textures[i] && map_.textures[i]->valid())
                        asyncRelief_.push_back(std::async(std::launch::async, [i, img = *map_.textures[i]]() {
                            prof::g_background = true;
                            MapPrep::Tile t = reliefTile(nullptr, &img);
                            return PendingGround{i, t.w, t.h, t.fmt, std::move(t.chain)};
                        }));
                    continue;
                }
                if (!r.chain.empty()) pendingRelief_.push_back({i, r.w, r.h, r.fmt, std::move(r.chain)});
            }
            normalsBuilt_ = true;
        } else {
            buildNormalMaps(app);  // Normals got switched on after the background prepare
        }
    }
    prep->relief.clear();
    liftStats_ = prep->lift;
    // up is -h: a topped cell with a corner past (level - wave height) gets water -- WaterRenderer::load's own test
    hasSea_ = false;
    const float seaAt = map_.rsw.water().level - map_.rsw.water().waveHeight;
    for (const GndCube& c : map_.gnd.cubes()) {
        if (c.tileUp < 0) continue;
        for (float h : c.height)
            if (h > seaAt) { hasSea_ = true; break; }
        if (hasSea_) break;
    }

    lightmapSampler_ = bgfx::createUniform("s_lightmap", bgfx::UniformType::Sampler);
    mapDim_ = bgfx::createUniform("u_mapDim", bgfx::UniformType::Vec4);
    ambient_ = bgfx::createUniform("u_ambient", bgfx::UniformType::Vec4);
    diffuse_ = bgfx::createUniform("u_diffuse", bgfx::UniformType::Vec4);
    fade_ = bgfx::createUniform("u_fade", bgfx::UniformType::Vec4);  // ground x-ray opacity (#104)
    clip_ = bgfx::createUniform("u_clip", bgfx::UniformType::Vec4);  // below-water reflection clip (#water)
    {
        // Bilinear + clamp so it interpolates across cells; with a mip chain bgfx goes trilinear. A map without
        // lightmaps uploads a 1x1 neutral texel (full bright, no colour).
        const u64 lmFlags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
        if (!prep->lightmap.empty()) {
            lightmap_ = bgfx::createTexture2D(
                static_cast<u16>(prep->lightmapW), static_cast<u16>(prep->lightmapH), true /*mips*/, 1,
                bgfx::TextureFormat::RGBA8, lmFlags,
                bgfx::copy(prep->lightmap.data(), static_cast<u32>(prep->lightmap.size())));
        } else {
            const u8 neutral[4] = {0, 0, 0, 255};  // no coloured light, full brightness
            lightmap_ = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, lmFlags,
                                              bgfx::copy(neutral, 4));
        }
    }
    cellLight_ = std::move(prep->cellLight);

    program_ = acquire_program(app.assetDir(), "vs_ground", "fs_ground");
    programSolid_ = acquire_program(app.assetDir(), "vs_ground", "fs_ground_solid");
    if (!bgfx::isValid(program_))
        log::warn("MapRenderer: ground shader program unavailable (shaders not compiled?)");

    center_ = prep->center;
    sandCells_ = std::move(prep->sandCells);
    sandW_ = prep->sandW;
    sandH_ = prep->sandH;
    ready_ = true;
    log::info("MapRenderer: '{}' ready ({} verts, {} textures, {} batches)", mapName,
              map_.ground.vertices.size(), map_.textures.size(), map_.ground.batches.size());

    const double msOther = lapMs(tLap);
    models_.load(app, map_, std::move(prep->models));  // RSM objects (best-effort; ground renders regardless)
    const double msModels = lapMs(tLap);
    if (deferExtras_) {  // a neighbour: its water and grass come later (loadExtras)
        deferredWater_ = std::move(prep->water);
        deferredWaterMesh_ = std::move(prep->waterMesh);
        deferredGrass_ = std::move(prep->grass);
        extrasPending_ = true;
        extrasWaterDone_ = false;
        grassLoaded_ = g_grassEnabled;  // syncGrass leaves it alone until then
        log::info("MapRenderer: '{}' loaded: files {:.0f} ms, cpu {:.0f} ms (prepare) + gpu {:.0f} ms (ground {:.0f}, "
                  "lightmap/normals {:.0f}, models {:.0f}); water and grass later",
                  mapName, prep->msRead, prep->msCpu,
                  std::chrono::duration<double, std::milli>(LoadClock::now() - tLoad0).count(), msGround, msOther,
                  msModels);
        return true;
    }
    water_.load(app, map_, &prep->water, std::move(prep->waterMesh));  // animated water surface (best-effort; skipped if none)
    const double msWater = lapMs(tLap);
    grassLoaded_ = false;
    if (prep->grass && prep->grass->ok && g_grassEnabled) {  // tufts and mesh made in the background: upload only
        grass_.load(app, map_, water_.ready(), prep->grass.get());
        grassLoaded_ = true;
        prep->grass.reset();
    } else if (prep->grass && prep->grass->none && g_grassEnabled) {
        grassLoaded_ = true;  // no grassy cell (worked out in the background): nothing to build here
        prep->grass.reset();
        log::info("MapRenderer: grass none on this map");
    }
    syncGrass(app);  // ground-grass billboards on grassy cells (best-effort; #grass) -- only while Grass is on
    const double msGrass = lapMs(tLap);
    // Where a slow map load goes (S. 2026-11-30: Prontera took 25 s). files + cpu ran on the preparing thread
    // (the background one for a seamless-warp prefetch); the rest on this one.
    log::info("MapRenderer: '{}' loaded: files {:.0f} ms, cpu {:.0f} ms (prepare) + gpu {:.0f} ms (ground {:.0f}, "
              "lightmap/normals {:.0f}, models {:.0f}, water {:.0f}, grass {:.0f}); {} of {} ground tiles shared with the "
              "maps loaded",
              mapName, prep->msRead, prep->msCpu,
              std::chrono::duration<double, std::milli>(LoadClock::now() - tLoad0).count(), msGround, msOther,
              msModels, msWater, msGrass, groundShared, textures_.size());
    return true;
}

// The ground's pixels, read and decoded again on a worker when they were freed; false = not there yet, ask next frame.
bool MapRenderer::cpuTexturesBack(Application& app) {
    if (!cpuTexReleased_) return true;
    if (!cpuBack_.valid()) {
        std::promise<std::vector<std::optional<Image>>> out;
        cpuBack_ = out.get_future();
        cpuBackStop_ = std::make_shared<std::atomic<bool>>(false);
        std::thread([feed = upscale::Feed(), vfs = &app.vfs(), stop = cpuBackStop_, names = map_.gnd.textures(),
                     texMax = g_texMaxDim, out = std::move(out)]() mutable {
            configureCurrentThread(ThreadRole::Background, "ground again");
            prof::g_background = true;  // not a frame's work
            std::vector<std::optional<Image>> imgs(names.size());
            for (usize i = 0; i < names.size() && !stop->load(); ++i)
                if (const auto bytes = vfs->readPreferPng("data/texture/" + names[i])) {  // as MapLoader read them
                    imgs[i] = decodeImage(*bytes);
                    if (imgs[i] && imgs[i]->valid() && texMax > 0) downscaleToMaxDim(*imgs[i], static_cast<u32>(texMax));
                }
            out.set_value(std::move(imgs));
        }).detach();
        return false;
    }
    if (cpuBack_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
    map_.textures = cpuBack_.get();
    cpuTexReleased_ = false;
    log::info("MapRenderer: ground textures decoded again for a rebuild");
    return true;
}

void MapRenderer::dropCpuBack() {
    if (cpuBackStop_) cpuBackStop_->store(true);
    cpuBackStop_.reset();
    if (!cpuBack_.valid()) return;
    std::vector<std::future<std::vector<std::optional<Image>>>> gone;
    gone.push_back(std::move(cpuBack_));
    upscale::freeLater(std::move(gone));
}

void MapRenderer::releaseCpuTextures() {
    if (cpuTexReleased_) return;
    usize bytes = 0;
    for (const auto& img : map_.textures)
        if (img) bytes += img->rgba.size();
    // on a thread of its own: giving 44 MB back held the game thread 675 ms once (S. 25.12 log, prt_fild07)
    upscale::freeLater(std::exchange(map_.textures, {}));
    cpuTexReleased_ = true;
    log::info("MapRenderer: ground textures freed from RAM ({} MB; they stay in video memory)", bytes >> 20);
}

// Normals switched on in the middle of a map: flat for now, the reliefs made on workers and uploaded by pumpUploads
// (S. 26.12 log: the ground's textures decoded again HERE held the game thread 490 ms).
void MapRenderer::buildNormalMaps(Application& app) {
    freeNormalMaps();
    reliefHalf_ = false;  // made from the full tiles read again
    normalsBuilt_ = true;
    const auto& names = map_.gnd.textures();
    normalTextures_.assign(names.size(), flatNrm_);
    nrmShared_.assign(names.size(), 0);
    struct Todo {
        usize ti;
        std::string file;
        std::promise<PendingGround> out;
    };
    auto todo = std::make_shared<std::vector<Todo>>();
    for (usize ti = 0; ti < names.size(); ++ti) {
        if (const bgfx::TextureHandle h = shared_tex::acquire(reliefKey(ti)); bgfx::isValid(h)) {  // another map's copy
            normalTextures_[ti] = h;
            nrmShared_[ti] = 1;
            continue;
        }
        todo->push_back({ti, "data/texture/" + names[ti], {}});
        asyncRelief_.push_back(todo->back().out.get_future());
    }
    if (todo->empty()) return;
    reliefStop_ = std::make_shared<std::atomic<bool>>(false);
    auto next = std::make_shared<std::atomic<usize>>(0);
    const usize workers = std::min<usize>(todo->size(), std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u));
    for (usize w = 0; w < workers; ++w)
        std::thread([feed = upscale::Feed(), vfs = &app.vfs(), stop = reliefStop_, todo, next, texMax = g_texMaxDim]() {
            configureCurrentThread(ThreadRole::Background, "ground relief");
            prof::g_background = true;  // not a frame's work
            for (usize i; (i = next->fetch_add(1)) < todo->size();) {
                Todo& t = (*todo)[i];
                PendingGround g;
                g.ti = t.ti;
                if (!stop->load()) {  // every promise is kept, or its future would throw
                    const std::string np = normalMapPath(t.file);  // ..._n.png, or .webp
                    std::optional<std::vector<u8>> authored;
                    if (np.size() > 4) authored = vfs->readQuiet(np.substr(0, np.size() - 4) + ".webp");
                    if (!authored) authored = vfs->readQuiet(np);
                    std::optional<Image> img;
                    if (!authored) {
                        if (const auto bytes = vfs->readPreferPng(t.file)) img = decodeImage(*bytes);
                        if (img && img->valid() && texMax > 0) downscaleToMaxDim(*img, static_cast<u32>(texMax));
                    }
                    MapPrep::Tile r = reliefTile(authored ? &*authored : nullptr, img ? &*img : nullptr);
                    g.w = r.w, g.h = r.h, g.fmt = r.fmt;
                    g.chain = std::move(r.chain);
                }
                t.out.set_value(std::move(g));
            }
        }).detach();
}

std::string MapRenderer::reliefKey(usize ti) const {
    return shared_tex::key(reliefHalf_ ? 'N' : 'n', ti < map_.gnd.textures().size() ? map_.gnd.textures()[ti] : std::string());
}

// Read the optional _n maps, decode / derive the relief + mips on `threads` threads (S. 2026-11-30: 0.6 s for
// Prontera one tile after another). VFS + CPU only: runs in the background for a seamless-warp prefetch.
std::vector<MapPrep::Tile> MapRenderer::buildReliefTiles(Vfs& vfs, const MapData& map, unsigned threads, bool half) {
    const usize n = map.gnd.textures().size();
    std::vector<std::optional<std::vector<u8>>> nbytes(n);
    for (usize ti = 0; ti < n; ++ti) {
        const auto& name = map.gnd.textures()[ti];
        // Optional hand-authored normal map: probe _n.webp then _n.png QUIETLY -- most tiles have none, and
        // all content ships as .webp, so an absent _n.png must NOT spam the missing-resource log (S.).
        const std::string np = normalMapPath("data/texture/" + name);  // ..._n.png
        if (np.size() > 4) nbytes[ti] = vfs.readQuiet(np.substr(0, np.size() - 4) + ".webp");
        if (!nbytes[ti]) nbytes[ti] = vfs.readQuiet(np);
    }
    std::vector<MapPrep::Tile> out(n);
    parallelFor(n, std::max(1u, threads), [&](usize ti) {
        // resident for another map already: finish takes that copy
        if (shared_tex::has(shared_tex::key(half ? 'N' : 'n', map.gnd.textures()[ti]))) {
            out[ti].shared = true;
            nbytes[ti].reset();
            return;
        }
        out[ti] = reliefTile(nbytes[ti] ? &*nbytes[ti] : nullptr,
                             ti < map.textures.size() ? (map.textures[ti] ? &*map.textures[ti] : nullptr) : nullptr);
        nbytes[ti].reset();
    });
    return out;
}

// One tile's relief map: the hand-authored _n bytes when there are any (kept RGBA8, like the models'), else
// derived from the diffuse by reliefMap (S.: "исходя из яркости пикселя сделать высоту нормали"): the dark seams of
// stone / brick become grooves, painted detail is left out, the alpha keeps the height for the surface depth -- and
// compressed like the ground tiles (S. 17.12: these were most of the RAM a standby map still held).
MapPrep::Tile MapRenderer::reliefTile(const std::vector<u8>* authored, const Image* diffuse) {
    // converted before (S. 17.12 disk cache): the authored bytes, or the diffuse pixels it is derived from
    u64 ckey = 0;
    bool cache = false;
    if (texcache::global().isOpen()) {
        if (authored && authored->size() >= 4096) {
            cache = true;
            ckey = texcache::keyOf('R', authored->data(), authored->size(), static_cast<u64>(std::max(0, g_texMaxDim)));
        } else if (!authored && diffuse && diffuse->valid() &&
                   static_cast<usize>(diffuse->width) * diffuse->height >= kCacheMinTexels) {
            cache = true;
            ckey = texcache::keyOf('i', diffuse->rgba.data(), diffuse->rgba.size(),
                                   diffuse->width | (u64(diffuse->height) << 16) | (u64(g_texCompress.load()) << 33));
        }
        if (cache)
            if (auto e = texcache::global().get(ckey); e && !e->chain.empty()) return fromCache(std::move(*e));
    }
    MapPrep::Tile t;
    Image img;
    bool derived = false;
    if (authored) {
        if (auto d = decodeImage(*authored); d && d->valid()) {
            downscaleToMaxDim(*d, static_cast<u32>(std::max(0, g_texMaxDim)));
            img = std::move(*d);
        }
    } else if (diffuse && diffuse->valid()) {
        img = reliefMap(*diffuse);  // scaled live by g_normalsFactor
        derived = true;
    }
    if (img.valid()) {
        t.chain = buildMipChain(img);
        t.w = static_cast<u16>(img.width);
        t.h = static_cast<u16>(img.height);
        if (derived) compressMipChain(t.chain, t.w, t.h, t.fmt);
    }
    if (cache && !t.chain.empty()) toCache(ckey, t);
    return t;
}

void MapRenderer::releaseNormalTextures() {
    for (usize i = 0; i < normalTextures_.size(); ++i) {
        const bgfx::TextureHandle t = normalTextures_[i];
        if (i < nrmShared_.size() && nrmShared_[i]) shared_tex::release(t);  // the last map holding it frees it
        else if (bgfx::isValid(t) && t.idx != flatNrm_.idx) bgfx::destroy(t);
    }
    normalTextures_.clear();
    nrmShared_.clear();
    nrmUp_.clear();
}

void MapRenderer::freeNormalMaps() {
    releaseNormalTextures();
    pendingRelief_.clear();
    reliefNow_.tex.reset();
    if (reliefStop_) reliefStop_->store(true);
    reliefStop_.reset();
    asyncRelief_.clear();
    normalsBuilt_ = false;
}

void MapRenderer::syncNormals(Application& app) {
    if (!ready_) return;
    const bool want = g_normalsFactor > 0.001f;
    if (want == normalsBuilt_) return;
    if (want) {
        buildNormalMaps(app);
        models_.buildNormals(app);
        if (upOwner_) startUpscale(app.vfs(), upPrio_);  // the reliefs of the x2 already in, from the disk
    } else {
        freeNormalMaps();
        models_.freeNormals();
    }
    log::info("MapRenderer: relief maps {} ({} ground)", want ? "built" : "freed", normalTextures_.size());
}

// Grass follows its setting live, like the relief maps: built when it is turned on, freed when it is turned off.
// Off used to only skip the draw -- the clumps, mesh and texture were built at every map load and kept.
void MapRenderer::loadExtras(Application& app) {
    if (!ready_ || !extrasPending_) return;
    const auto t0 = std::chrono::steady_clock::now();
    // the water in one call, the grass in the next (S. 21.12 log: both in one frame took 19-75 ms)
    if (!extrasWaterDone_) {
        extrasWaterDone_ = true;
        water_.load(app, map_, &deferredWater_, std::move(deferredWaterMesh_));
        if (groundBlended_) water_.reshape(map_.gnd);  // the seams were cut before it came in
        deferredWater_.clear();
        deferredWater_.shrink_to_fit();
        log::info("MapRenderer: '{}' water in ({:.0f} ms)", map_.name,
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        return;
    }
    const auto msSince = [t0] {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    };
    double loadMs = 0.0;
    extrasPending_ = false;
    deferExtras_ = false;
    grassLoaded_ = false;
    if (deferredGrass_ && deferredGrass_->ok && g_grassEnabled) {
        grass_.load(app, map_, water_.ready(), deferredGrass_.get());
        grassLoaded_ = true;
        loadMs = msSince();
        if (groundBlended_) grass_.reground(map_.gnd);  // the seams moved the ground after the tufts were made
    } else if (deferredGrass_ && deferredGrass_->none && g_grassEnabled) {
        grassLoaded_ = true;
    }
    deferredGrass_.reset();
    const double groundMs = msSince();
    if (!cpuTexReleased_) syncGrass(app);  // else once this map is the current one
    log::info("MapRenderer: '{}' grass in ({:.0f} ms: load {:.0f}, on the seams' ground {:.0f}, the rest {:.0f})",
              map_.name, msSince(), loadMs, groundMs - loadMs, msSince() - groundMs);
}

void MapRenderer::syncGrass(Application& app) {
    if (!ready_ || extrasPending_) return;
    if (g_grassEnabled == grassLoaded_) {
        releaseCpuTextures();  // first frame of the map with the grass off: nothing else needs them (no-op after)
        dropCpuBack();         // turned off again before they were back
        return;
    }
    if (g_grassEnabled) {
        if (!cpuTexturesBack(app)) return;
        grass_.load(app, map_, water_.ready());  // a map without grassy cells stays empty; not retried
        releaseCpuTextures();
    } else {
        grass_.destroy();
    }
    grassLoaded_ = g_grassEnabled;
    log::info("MapRenderer: grass {}", g_grassEnabled ? (grass_.ready() ? "built" : "none on this map") : "freed");
}

namespace {
// The ground textures without one see-through texel, by name (game thread only): what bc::solid found at the last upload.
std::unordered_set<std::string> g_groundSolid;
}  // namespace

void MapRenderer::noteSolid(usize ti) {
    if (ti < tileSolid_.size())
        tileSolid_[ti] = ti < map_.gnd.textures().size() && g_groundSolid.count(map_.gnd.textures()[ti]) != 0 ? 1 : 0;
}

bgfx::ProgramHandle MapRenderer::programFor(int textureId) const {
    const bool solid = textureId >= 0 && static_cast<usize>(textureId) < tileSolid_.size() && tileSolid_[textureId] != 0;
    return solid && bgfx::isValid(programSolid_) && !g_gpuTest.without(GpuTest::SolidGround) ? programSolid_ : program_;
}

// Ground tile ti's texture let go: released when shared, destroyed when its own (the 1x1 placeholders), never white.
void MapRenderer::releaseTile(usize ti) {
    if (ti >= textures_.size()) return;
    const bgfx::TextureHandle t = textures_[ti];
    if (ti < texShared_.size() && texShared_[ti]) shared_tex::release(t);
    else if (bgfx::isValid(t) && t.idx != white_.idx) bgfx::destroy(t);
    if (ti < texShared_.size()) texShared_[ti] = 0;
    if (ti < tileSolid_.size()) tileSolid_[ti] = 0;
    textures_[ti] = white_;
}

bool MapRenderer::busy() const {
    auto running = [](const auto& f) { return f.valid() && f.wait_for(std::chrono::seconds(0)) != std::future_status::ready; };
    if (running(groundUpgrade_)) return true;
    for (const auto& f : asyncGround_)
        if (running(f)) return true;
    for (const auto& f : asyncRelief_)
        if (running(f)) return true;
    return models_.busy();
}

bool MapRenderer::originalsWaiting() const {
    if (!ready_) return false;
    const auto plain = [](const PendingGround& p) { return p.kind != 'U' && p.kind != 'Y'; };
    return busy() || (groundNow_.tex.active() && plain(groundNow_.p)) || (reliefNow_.tex.active() && plain(reliefNow_.p)) ||
           std::any_of(pendingGround_.begin(), pendingGround_.end(), plain) ||
           std::any_of(pendingRelief_.begin(), pendingRelief_.end(), plain) || models_.originalsWaiting();
}

void MapRenderer::stopUpscale() {
    if (upStop_) upStop_->store(true);
    upStop_.reset();
    if (upOwner_) {
        upscale::Service::get().dropTags(upscale::kMap, map_.name + "#");
        prof::done("x2 queue: dropped");
    }
    upOwner_ = false;
}

void MapRenderer::startUpscale(Vfs& vfs, int prio) {
    stopUpscale();
    if (!ready_ || half_ || !g_upscaleTextures || !upscale::Service::get().enabled()) return;
    upOwner_ = true;
    upPrio_ = prio;
    if (texUp_.size() < textures_.size()) texUp_.resize(textures_.size(), 0);
    upStop_ = std::make_shared<std::atomic<bool>>(false);
    // the x2 must fit the GPU and the Texture Size setting (S. 20.12: the engine keeps the logical size -- ground
    // UVs are normalised per tile, so a denser tile needs nothing else)
    const bgfx::Caps* caps = bgfx::getCaps();
    u32 maxDim = caps ? caps->limits.maxTextureSize : 4096;
    if (g_texMaxDim > 0) maxDim = std::min(maxDim, static_cast<u32>(g_texMaxDim));
    // its x2 not in yet, or in without its relief (Normals switched on later, or the queue dropped between the two)
    const bool relief = normalsBuilt_;
    struct Todo {
        usize ti;
        std::string file;
        bool reliefOnly;
    };
    std::vector<Todo> todo;
    for (usize ti = 0; ti < textures_.size() && ti < map_.gnd.textures().size(); ++ti)
        if (!texUp_[ti] || (relief && (ti >= nrmUp_.size() || !nrmUp_[ti])))
            todo.push_back({ti, map_.gnd.textures()[ti], texUp_[ti] != 0});
    log::info("MapRenderer: '{}' {}: {} ground tiles queued for the lazy x2", map_.name,
              prio == upscale::kPrioMap ? "current" : "neighbour", todo.size());
    std::thread([feed = upscale::Feed(), vfsp = &vfs, stop = upStop_, name = map_.name, todo = std::move(todo), maxDim, prio, relief, xbr = g_xbrUpscale,
                 bc = g_texCompress.load()]() {
        configureCurrentThread(ThreadRole::Background, "upscale feed");
        for (const auto& [ti, file, reliefOnly] : todo) {
            while (!stop->load() && !upscale::Service::get().feedOn(name + "#"))  // its earlier ones first
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            if (stop->load()) return;
            auto bytes = vfsp->readPreferPng("data/texture/" + file);
            if (!bytes) continue;
            auto img = decodeImage(*bytes);
            if (!img || !img->valid()) continue;
            if (g_texMaxDim > 0) downscaleToMaxDim(*img, static_cast<u32>(g_texMaxDim));
            if (std::max(img->width, img->height) * upscale::scale() > maxDim) continue;
            // the plain tile's disk-cache key (as groundTile makes it): its entry gets the link to the x2
            const u64 plainKey = texcache::keyOf('g', img->rgba.data(), img->rgba.size(),
                                                 img->width | (u64(img->height) << 16) | (u64(xbr) << 32) | (u64(bc) << 33));
            keyAndDespillMagenta(*img);  // the colour key out first: no pink fringe in the x2
            upscale::Job j;
            j.group = upscale::kMap;
            j.tag = name + "#" + std::to_string(ti);
            j.src = upscale::sourceId("gnd:" + file);  // the texture file: new pixels / factor expire its old x2
            j.key = texcache::keyOf('U', img->rgba.data(), img->rgba.size(),
                                    img->width | (u64(img->height) << 16) | (u64(bc) << 33) |
                                        (u64(upscale::modelKey()) << 40));
            j.w = static_cast<int>(img->width);
            j.h = static_cast<int>(img->height);
            j.rgba = std::move(img->rgba);
            j.prio = prio;
            // S. 25.12: the normal and the height of the enlarged tile; a hand-made _n map stays the one used
            if (relief && !hasAuthoredNormal(*vfsp, file)) j.relief = mapReliefOf;
            j.reliefOnly = reliefOnly;
            if (reliefOnly && !j.relief) continue;
            j.finish = [plainKey, upKey = j.key](texcache::Entry& e) {
                // as groundTile: the mip chain, its 1x1 average, BC on the fly
                Image up;
                up.width = e.w;
                up.height = e.h;
                up.rgba = std::move(e.rgba);
                e.rgba.clear();
                e.chain = buildMipChain(up);
                if (e.chain.size() >= 4) std::copy_n(e.chain.end() - 4, 4, e.avg);
                compressMipChain(e.chain, e.w, e.h, e.fmt);
                texcache::global().linkUp(plainKey, upKey);
            };
            upscale::Service::get().push(std::move(j));
        }
    }).detach();
    models_.startUpscale(vfs, map_.name, maxDim, upStop_, prio);  // its model textures after the ground
}

void MapRenderer::startTextureUpgrade(Vfs& vfs) {
    if (!ready_ || !half_ || groundUpgrade_.valid()) return;
    half_ = false;
    // the half-size uploads still waiting are dropped: the full ones take their place
    std::erase_if(pendingGround_, [](const PendingGround& p) { return p.half; });
    std::vector<std::pair<usize, std::string>> todo;
    for (usize ti = 0; ti < texHalf_.size() && ti < map_.gnd.textures().size(); ++ti)
        if (texHalf_[ti]) todo.push_back({ti, map_.gnd.textures()[ti]});
    log::info("MapRenderer: '{}' current now: {} half-size ground tiles read again at full size", map_.name, todo.size());
    groundUpgrade_ = std::async(std::launch::async, [vfsp = &vfs, todo = std::move(todo)]() {
        prof::g_background = true;
        configureCurrentThread(ThreadRole::Background, "texture upgrade");
        std::vector<GroundUpgrade> out;
        for (const auto& [ti, name] : todo) {
            GroundUpgrade u;
            u.ti = ti;
            if (shared_tex::has(shared_tex::key('g', name))) {
                u.shared = true;
            } else if (auto bytes = vfsp->readPreferPng("data/texture/" + name)) {
                auto img = decodeImage(*bytes);
                if (!img || !img->valid()) continue;
                if (g_texMaxDim > 0) downscaleToMaxDim(*img, static_cast<u32>(g_texMaxDim));
                MapPrep::Tile t = groundTile(std::move(*img));
                u.tile = PendingGround{ti, t.w, t.h, t.fmt, std::move(t.chain), false};
            } else {
                continue;
            }
            out.push_back(std::move(u));
        }
        return out;
    });
    models_.startUpgrade(vfs, map_);
}

bool MapRenderer::pumpUploads(u64 budgetBytes) {
    const u64 budget0 = budgetBytes;
    // where a slow call goes (S. 17.12 log: one "standby upload" step took 325 ms, nothing in the log said why)
    using Clk = std::chrono::steady_clock;
    const auto tStart = Clk::now();
    auto tLast = tStart;
    std::string parts;
    auto lap = [&](const char* what) {
        const auto now = Clk::now();
        const double ms = std::chrono::duration<double, std::milli>(now - tLast).count();
        tLast = now;
        if (ms >= 5.0) {
            char b[64];
            std::snprintf(b, sizeof b, " %s %.0f", what, ms);
            parts += b;
        }
    };
    auto collect = [](std::vector<std::future<PendingGround>>& from, std::vector<PendingGround>& to) {
        std::erase_if(from, [&](std::future<PendingGround>& f) {
            if (f.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
            PendingGround g = f.get();
            if (!g.chain.empty()) to.push_back(std::move(g));
            return true;
        });
    };
    collect(asyncGround_, pendingGround_);
    if (normalsBuilt_) collect(asyncRelief_, pendingRelief_);
    // the lazy neural x2 of the current map's tiles (S. 20.12): uploaded like the deferred tiles, shared under 'U'
    if (upOwner_) {
        std::vector<upscale::Done> done;
        const std::string prefix = map_.name + "#";
        // no more than it can upload soon: what it holds itself counts too (Service::kOwnerHold)
        usize mine = models_.waitingBytes();
        for (const PendingGround& p : pendingGround_) mine += p.chain.size();
        for (const PendingGround& p : pendingRelief_) mine += p.chain.size();
        if (mine < upscale::Service::kOwnerHold)
            upscale::Service::get().takeDone(upscale::kMap, done, 4, prefix, upscale::Service::kOwnerHold / 2);
        for (upscale::Done& d : done) {
            if (d.tag.rfind(prefix, 0) != 0) continue;
            if (d.tag.compare(prefix.size(), 2, "m:") == 0) {  // a model texture
                const std::string name = d.tag.substr(prefix.size() + 2);
                models_.upscaledRelief(name, std::move(d.relief));
                models_.upscaled(name, std::move(d.e));
                continue;
            }
            const usize ti = static_cast<usize>(std::strtoull(d.tag.c_str() + prefix.size(), nullptr, 10));
            if (!d.relief.chain.empty() && normalsBuilt_ && ti < normalTextures_.size())
                pendingRelief_.push_back(
                    PendingGround{ti, d.relief.w, d.relief.h, d.relief.fmt, std::move(d.relief.chain), false, 'Y'});
            if (d.e.chain.empty()) continue;
            if (ti >= textures_.size() || half_) continue;
            pendingGround_.push_back(PendingGround{ti, d.e.w, d.e.h, d.e.fmt, std::move(d.e.chain), false, 'U'});
        }
    }
    // the full-size tiles of a map made current (startTextureUpgrade)
    if (groundUpgrade_.valid() && groundUpgrade_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        for (GroundUpgrade& u : groundUpgrade_.get()) {
            if (u.ti >= textures_.size() || (u.ti < texUp_.size() && texUp_[u.ti])) continue;  // x2 in already
            if (u.shared) {
                const bgfx::TextureHandle h = shared_tex::acquire(
                    shared_tex::key('g', u.ti < map_.gnd.textures().size() ? map_.gnd.textures()[u.ti] : std::string()));
                if (!bgfx::isValid(h)) continue;  // gone meanwhile: the half one stays
                releaseTile(u.ti);
                textures_[u.ti] = h;
                noteSolid(u.ti);
                if (u.ti < texShared_.size()) texShared_[u.ti] = 1;
                if (u.ti < texHalf_.size()) texHalf_[u.ti] = 0;
            } else if (!u.tile.chain.empty()) {
                pendingGround_.push_back(std::move(u.tile));
            }
        }
    }
    lap("collect");
    constexpr u64 kTexFlags = kGroundTexFlags;
    // the ground's relief maps finish() left for later
    while ((reliefNow_.tex.active() || !pendingRelief_.empty()) && budgetBytes > 0) {
        PendingGround& p = reliefNow_.p;
        if (!reliefNow_.tex.active()) {
            p = std::move(pendingRelief_.back());
            pendingRelief_.pop_back();
            if (p.ti >= normalTextures_.size() || !normalsBuilt_) continue;
            if (p.kind != 'Y' && p.ti < nrmUp_.size() && nrmUp_[p.ti]) continue;  // the one of its x2 is in already
            reliefNow_.tex.begin(p.w, p.h, true, p.fmt, kTexFlags, std::move(p.chain));
        }
        const usize pBytes = reliefNow_.tex.bytes();
        if (!reliefNow_.tex.step(budgetBytes)) break;
        const bgfx::TextureHandle own = reliefNow_.tex.take();
        if (!bgfx::isValid(own) || p.ti >= normalTextures_.size()) continue;
        const std::string key =
            p.kind == 'Y' ? shared_tex::key('Y', p.ti < map_.gnd.textures().size() ? map_.gnd.textures()[p.ti] : std::string())
                          : reliefKey(p.ti);
        const bgfx::TextureHandle h = shared_tex::publish(key, own, pBytes);
        if (!bgfx::isValid(h)) continue;
        if (const bgfx::TextureHandle old = normalTextures_[p.ti]; bgfx::isValid(old) && old.idx != flatNrm_.idx) {
            if (p.ti < nrmShared_.size() && nrmShared_[p.ti]) shared_tex::release(old);
            else bgfx::destroy(old);
        }
        normalTextures_[p.ti] = h;
        if (nrmUp_.size() < normalTextures_.size()) nrmUp_.resize(normalTextures_.size(), 0);
        nrmUp_[p.ti] = p.kind == 'Y' ? 1 : 0;
        if (p.ti < nrmShared_.size()) nrmShared_[p.ti] = 1;
    }
    lap("relief");
    water_.pumpFrames(budgetBytes);
    lap("water");
    const auto stale = [this](const PendingGround& p) {
        return p.ti >= textures_.size() ||
               (p.half && !half_) ||  // a late half-size one after the upgrade began: the full one comes instead
               (p.kind != 'U' && p.ti < texUp_.size() && texUp_[p.ti]);  // its x2 is in already
    };
    while ((groundNow_.tex.active() || !pendingGround_.empty()) && budgetBytes > 0) {
        PendingGround& p = groundNow_.p;
        if (!groundNow_.tex.active()) {
            p = std::move(pendingGround_.back());
            pendingGround_.pop_back();
            if (stale(p)) continue;
            if (p.kind != 'U' && p.ti < map_.gnd.textures().size()) {  // the x2 of a solid one is solid
                const std::string& name = map_.gnd.textures()[p.ti];
                if (bc::solid(p.chain, p.w, p.h, static_cast<bc::Format>(p.fmt))) g_groundSolid.insert(name);
                else g_groundSolid.erase(name);
            }
            groundNow_.tex.begin(p.w, p.h, true, p.fmt, kTexFlags, std::move(p.chain));
        } else if (stale(p)) {
            groundNow_.tex.reset();
            continue;
        }
        const usize pBytes = groundNow_.tex.bytes();
        if (!groundNow_.tex.step(budgetBytes)) break;
        const bgfx::TextureHandle real = groundNow_.tex.take();
        if (!bgfx::isValid(real)) continue;
        releaseTile(p.ti);  // the 1x1 placeholder, or the half-size copy it replaces
        // shared with the other maps from now on (or theirs, uploaded meanwhile)
        textures_[p.ti] = shared_tex::publish(
            shared_tex::key(p.kind ? p.kind : p.half ? 'G' : 'g',
                            p.ti < map_.gnd.textures().size() ? map_.gnd.textures()[p.ti] : std::string()),
            real, pBytes);
        noteSolid(p.ti);
        if (p.kind == 'U') {
            if (texUp_.size() < textures_.size()) texUp_.resize(textures_.size(), 0);
            texUp_[p.ti] = 1;
        }
        if (p.ti < texShared_.size()) texShared_[p.ti] = 1;
        if (p.ti < texHalf_.size()) texHalf_[p.ti] = p.half ? 1 : 0;
    }
    lap("ground");
    models_.pumpUploads(budgetBytes);
    lap("models");
    if (const double all = std::chrono::duration<double, std::milli>(Clk::now() - tStart).count(); all >= 30.0)
        log::info("MapRenderer: '{}' uploads took {:.0f} ms (ms:{})", map_.name, all, parts);
    return budgetBytes < budget0;
}

// Sand cells for footprints. A cell's top face samples the part of its texture it shows (8x8 points, like the
// grass test) and is sand when the mean is yellow-ish: red >= green > blue, warm (red well above blue), green
// close to red (yellow, not the red-brown of dirt), not dark, not pale grey stone. Green-led (grass) fails red >=
// green on its own. Interiors (a ...내부 folder) never.
void MapRenderer::buildSandMask(const MapData& map, bool snowMap, std::vector<u8>& cells, u32& outW, u32& outH) {
    cells.clear();
    outW = outH = 0;
    const Gnd& g = map.gnd;
    const u32 W = g.width(), H = g.height();
    const auto& cubes = g.cubes();
    const auto& surfs = g.surfaces();
    const auto& names = g.textures();
    if (W == 0 || H == 0 || cubes.size() < static_cast<usize>(W) * H) return;
    cells.assign(static_cast<usize>(W) * H, 0);
    u32 n = 0;
    for (u32 y = 0; y < H; ++y)
        for (u32 x = 0; x < W; ++x) {
            const GndCube& c = cubes[x + y * W];
            if (c.tileUp < 0 || static_cast<usize>(c.tileUp) >= surfs.size()) continue;
            const GndSurface& s = surfs[c.tileUp];
            const int tid = s.textureId;
            if (tid < 0 || static_cast<usize>(tid) >= map.textures.size() || !map.textures[tid]) continue;
            if (static_cast<usize>(tid) < names.size() && names[tid].find("\xB3\xBB\xBA\xCE") != std::string::npos) continue;
            const Image& img = *map.textures[tid];
            if (!img.valid() || img.width == 0 || img.height == 0) continue;
            const float u0 = std::min({s.u[0], s.u[1], s.u[2], s.u[3]}), u1 = std::max({s.u[0], s.u[1], s.u[2], s.u[3]});
            const float v0 = std::min({s.v[0], s.v[1], s.v[2], s.v[3]}), v1 = std::max({s.v[0], s.v[1], s.v[2], s.v[3]});
            float r = 0, gg = 0, b = 0;
            for (int j = 0; j < 8; ++j)
                for (int k = 0; k < 8; ++k) {
                    const float u = u0 + (u1 - u0) * (k + 0.5f) / 8.0f, v = v0 + (v1 - v0) * (j + 0.5f) / 8.0f;
                    const int px = std::clamp(static_cast<int>(std::floor(u * img.width)), 0, static_cast<int>(img.width) - 1);
                    const int py = std::clamp(static_cast<int>(std::floor(v * img.height)), 0, static_cast<int>(img.height) - 1);
                    const u8* p = &img.rgba[(static_cast<usize>(py) * img.width + px) * 4];
                    r += p[0]; gg += p[1]; b += p[2];
                }
            r /= 64.0f * 255.0f; gg /= 64.0f * 255.0f; b /= 64.0f * 255.0f;
            const float luma = 0.30f * r + 0.59f * gg + 0.11f * b;
            const float sat = r > 1e-4f ? (r - b) / r : 0.0f;
            const bool sand = r >= gg && gg > b && gg >= r * 0.72f && sat >= 0.22f && luma >= 0.30f && luma <= 0.92f;
            // snow: near-white, barely tinted (bluish or neutral), on a snow map only
            const float top = std::max({r, gg, b}), low = std::min({r, gg, b});
            const bool snow = snowMap && luma >= 0.62f && top > 1e-4f && (top - low) / top <= 0.18f && b >= r * 0.92f;
            if (sand || snow) { cells[x + y * W] = sand ? 1 : 2; ++n; }
        }
    outW = W;
    outH = H;
    log::info("MapRenderer: {} of {} ground cells are sand/snow (footprints{})", n, W * H, snowMap ? ", snow map" : "");
    if (n == 0) { cells.clear(); outW = outH = 0; }
}

u8 MapRenderer::groundKind(float wx, float wz) const {
    if (sandCells_.empty()) return 0;
    const int x = static_cast<int>(std::floor(static_cast<float>(sandW_) - wx)), y = static_cast<int>(std::floor(wz));
    if (x < 0 || y < 0 || x >= static_cast<int>(sandW_) || y >= static_cast<int>(sandH_)) return 0;
    return sandCells_[static_cast<usize>(x) + static_cast<usize>(y) * sandW_];
}

void MapRenderer::destroy() {
    groundBlended_ = false;  // the next map loaded into this one has its own ground
    cutAway_.clear();
    deferExtras_ = extrasPending_ = extrasWaterDone_ = false;
    deferredWater_.clear();
    deferredWaterMesh_.reset();
    deferredGrass_.reset();
    sandCells_.clear();
    sandW_ = sandH_ = 0;
    stopUpscale();
    texUp_.clear();
    groundNow_.tex.reset();
    // hundreds of MB while a map's textures wait their turn: given back on another thread (S. 25.12 log: 220 ms)
    upscale::freeLater(std::exchange(pendingGround_, {}));  // their placeholders are in textures_, freed below
    upscale::freeLater(std::exchange(pendingRelief_, {}));
    reliefNow_.tex.reset();
    if (reliefStop_) reliefStop_->store(true);
    reliefStop_.reset();
    dropCpuBack();
    for (auto* v : {&asyncGround_, &asyncRelief_}) {
        for (auto& f : *v)
            if (f.valid()) f.wait();  // the workers (they own copies of their images)
        upscale::freeLater(std::exchange(*v, {}));
    }
    if (groundUpgrade_.valid()) groundUpgrade_.wait();
    groundUpgrade_ = {};
    texHalf_.clear();
    half_ = reliefHalf_ = false;
    for (usize i = 0; i < textures_.size(); ++i) {
        const bgfx::TextureHandle t = textures_[i];
        if (i < texShared_.size() && texShared_[i]) shared_tex::release(t);  // the last map holding it frees it
        else if (bgfx::isValid(t) && t.idx != white_.idx) bgfx::destroy(t);
    }
    textures_.clear();
    texShared_.clear();
    tileSolid_.clear();
    releaseNormalTextures();
    normalsBuilt_ = false;
    if (bgfx::isValid(flatNrm_)) bgfx::destroy(flatNrm_);
    if (bgfx::isValid(nrmSampler_)) bgfx::destroy(nrmSampler_);
    if (bgfx::isValid(nrmParams_)) bgfx::destroy(nrmParams_);
    if (bgfx::isValid(lightDir_)) bgfx::destroy(lightDir_);
    if (bgfx::isValid(white_)) bgfx::destroy(white_);
    if (bgfx::isValid(vbh_)) bgfx::destroy(vbh_);
    if (bgfx::isValid(ibh_)) bgfx::destroy(ibh_);
    dropGroundRef();
    if (bgfx::isValid(sampler_)) bgfx::destroy(sampler_);
    if (bgfx::isValid(program_)) release_program(program_);
    if (bgfx::isValid(programSolid_)) release_program(programSolid_);
    programSolid_ = BGFX_INVALID_HANDLE;
    if (bgfx::isValid(lightmap_)) bgfx::destroy(lightmap_);
    if (bgfx::isValid(lightmapSampler_)) bgfx::destroy(lightmapSampler_);
    if (bgfx::isValid(mapDim_)) bgfx::destroy(mapDim_);
    if (bgfx::isValid(ambient_)) bgfx::destroy(ambient_);
    if (bgfx::isValid(diffuse_)) bgfx::destroy(diffuse_);
    if (bgfx::isValid(fade_)) bgfx::destroy(fade_);
    if (bgfx::isValid(clip_)) bgfx::destroy(clip_);
    models_.destroy();
    water_.destroy();
    grass_.destroy();
    grassLoaded_ = false;
    white_ = BGFX_INVALID_HANDLE;
    flatNrm_ = BGFX_INVALID_HANDLE;
    nrmSampler_ = BGFX_INVALID_HANDLE;
    nrmParams_ = BGFX_INVALID_HANDLE;
    lightDir_ = BGFX_INVALID_HANDLE;
    vbh_ = BGFX_INVALID_HANDLE;
    ibh_ = BGFX_INVALID_HANDLE;
    sampler_ = BGFX_INVALID_HANDLE;
    program_ = BGFX_INVALID_HANDLE;
    lightmap_ = BGFX_INVALID_HANDLE;
    lightmapSampler_ = BGFX_INVALID_HANDLE;
    mapDim_ = BGFX_INVALID_HANDLE;
    ambient_ = BGFX_INVALID_HANDLE;
    diffuse_ = BGFX_INVALID_HANDLE;
    fade_ = BGFX_INVALID_HANDLE;
    ready_ = false;
}

struct MapRenderer::GroundRef {
    std::atomic<int> refs{3};
    std::vector<GroundVertex> v;
    std::vector<u32> i;
};

void MapRenderer::groundRefRelease(void*, void* user) {
    auto* g = static_cast<GroundRef*>(user);
    if (g->refs.fetch_sub(1) == 1) delete g;
}

namespace {
void heapBytesRelease(void*, void* user) { deleteVector(static_cast<std::vector<u8>*>(user)); }
}  // namespace

// the mesh bgfx may still read: its buffers move into the GroundRef (their memory stays where it is), ours let go
void MapRenderer::dropGroundRef() {
    if (!groundRef_) return;
    groundRef_->v = std::move(map_.ground.vertices);
    groundRef_->i = std::move(map_.ground.indices);
    groundRefRelease(nullptr, groundRef_);
    groundRef_ = nullptr;
}

void MapRenderer::applyGround(std::vector<GndCube> cubes, std::vector<GndSurface> surfaces, GroundMesh mesh, bool blended,
                              GrassRenderer::Prepared* grass,
                              std::vector<u8>* lightmap, int lmW, int lmH) {
    if (!ready_ || cubes.size() != map_.gnd.cubes().size()) return;
    const auto t0 = std::chrono::steady_clock::now();
    auto lap = [t = t0]() mutable {
        const auto n = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(n - t).count();
        t = n;
        return ms;
    };
    map_.gnd.cubesMutable() = std::move(cubes);
    if (!surfaces.empty()) map_.gnd.surfacesMutable() = std::move(surfaces);
    dropGroundRef();  // the last rebuilt mesh, if bgfx still reads it
    map_.ground = std::move(mesh);
    if (bgfx::isValid(vbh_)) bgfx::destroy(vbh_);
    if (bgfx::isValid(ibh_)) bgfx::destroy(ibh_);
    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Normal, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Uint8, true)
        .end();
    groundRef_ = new GroundRef;
    vbh_ = bgfx::createVertexBuffer(bgfx::makeRef(map_.ground.vertices.data(),
                                                  static_cast<u32>(map_.ground.vertices.size() * sizeof(GroundVertex)),
                                                  groundRefRelease, groundRef_),
                                    layout);
    ibh_ = bgfx::createIndexBuffer(bgfx::makeRef(map_.ground.indices.data(),
                                                 static_cast<u32>(map_.ground.indices.size() * sizeof(u32)), groundRefRelease,
                                                 groundRef_),
                                   BGFX_BUFFER_INDEX32);
    const double msMesh = lap();
    groundBlended_ = blended;
    water_.reshape(map_.gnd);
    const double msWater = lap();  // the water of the cells that went (under the other map's ground) goes too
    // the baked light by position follows the new tops (S. 15.12: the rim kept its old dark lightmap -- prt_fild08's
    // painted copy of Prontera's south wall showed as a black band)
    if (lightmap && !lightmap->empty() && lmW > 0 && lmH > 0) {
        if (bgfx::isValid(lightmap_)) bgfx::destroy(lightmap_);
        auto* lm = new std::vector<u8>(std::move(*lightmap));  // by reference too, freed once bgfx has it
        lightmap_ = bgfx::createTexture2D(static_cast<u16>(lmW), static_cast<u16>(lmH), true, 1, bgfx::TextureFormat::RGBA8,
                                          BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
                                          bgfx::makeRef(lm->data(), static_cast<u32>(lm->size()), heapBytesRelease, lm));
    }
    const double msLight = lap();
    if (grass && grass->ok)
        grass_.adopt(*grass);  // its tufts on the new heights, set and meshed on the worker
    else
        grass_.reground(map_.gnd);
    const double msGrass = lap();
    const double all = msMesh + msWater + msLight + msGrass;
    if (all >= 8.0)
        log::info("MapRenderer: '{}' seam ground applied in {:.1f} ms (mesh {:.1f}, water {:.1f}, lightmap {:.1f}, grass {:.1f})",
                  map_.name, all, msMesh, msWater, msLight, msGrass);
}

float MapRenderer::heightAt(float wx, float wz) const {
    // O(1) grid lookup (the old brute-force nearest-vertex scan was O(verts) per
    // call, called several times a frame). The ground is baked with X mirrored
    // (x -> W - x), so un-mirror to index the GND grid; Z maps straight through.
    // Bilinear over the cube's 4 corner heights, then to world Y like makeVert
    // (-h * 0.1) so terrain and models share one Y space.
    const Gnd& g = map_.gnd;
    const int W = static_cast<int>(g.width()), H = static_cast<int>(g.height());
    if (W <= 0 || H <= 0 || g.cubes().empty()) return center_.y;
    const float gx = static_cast<float>(W) - wx, gz = wz;
    const int ix = std::clamp(static_cast<int>(std::floor(gx)), 0, W - 1);
    const int iy = std::clamp(static_cast<int>(std::floor(gz)), 0, H - 1);
    const float fx = std::clamp(gx - static_cast<float>(ix), 0.0f, 1.0f);
    const float fy = std::clamp(gz - static_cast<float>(iy), 0.0f, 1.0f);
    const GndCube& c = g.cubes()[static_cast<usize>(iy) * W + ix];
    const float top = c.height[0] + (c.height[1] - c.height[0]) * fx;
    const float bot = c.height[2] + (c.height[3] - c.height[2]) * fx;
    return -(top + (bot - top) * fy) * 0.1f;
}

Vec3 MapRenderer::lightAt(float wx, float wz) const {
    const Gnd& g = map_.gnd;
    const int W = static_cast<int>(g.width()), H = static_cast<int>(g.height());
    if (W <= 0 || H <= 0 || cellLight_.empty()) return Vec3{1.0f, 1.0f, 1.0f};
    const int ix = std::clamp(static_cast<int>(std::floor(static_cast<float>(W) - wx)), 0, W - 1);
    const int iy = std::clamp(static_cast<int>(std::floor(wz)), 0, H - 1);  // same map as heightAt
    return cellLight_[static_cast<usize>(iy) * W + ix];
}

void MapRenderer::setCutAway(const std::vector<u8>& cells) {
    cutAway_ = models_.onCells(cells, static_cast<int>(map_.gnd.width()), static_cast<int>(map_.gnd.height()));
    if (const auto n = std::count(cutAway_.begin(), cutAway_.end(), u8{1}))
        log::info("[seamless] '{}': {} of {} models left out, their ground is cut away", map_.name, n, cutAway_.size());
}

void MapRenderer::renderNeighbor(const Mat4& view, const Mat4& proj, const Mat4& offset, double time,
                                 const Vec3& camPos, const Vec3& playerPos, const std::vector<u8>* hiddenModels,
                                 int drawMask) const {
    if (!ready_ || !bgfx::isValid(program_)) return;
    // what of it is drawn: 1 ground, 2 models, 4 grass, 8 water (the GPU-load shedding, S. 21.12; /nbdbg)
    const int dm = g_neighborDrawMask & drawMask;
    const RswLight& L = map_.rsw.light();
    const float mapDim[4] = {static_cast<float>(map_.gnd.width()), static_cast<float>(map_.gnd.height()), 0.0f, 0.0f};
    const float kAmbMax = 0.55f;  // as render()
    const float amb[4] = {std::min(L.ambient[0], kAmbMax), std::min(L.ambient[1], kAmbMax),
                          std::min(L.ambient[2], kAmbMax), 1.0f};
    const float dif[4] = {L.diffuse[0], L.diffuse[1], L.diffuse[2], 1.0f};
    const float lon = radians(static_cast<float>(L.longitude));
    const float lat = radians(static_cast<float>(L.latitude));
    const float ldir[4] = {std::cos(lat) * std::sin(lon), std::cos(lon), std::sin(lat) * std::sin(lon), 0.0f};
    const u64 state = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS;
    const float fadeVec[4] = {1.0f, 0.0f, playerPos.x, playerPos.z};
    const float clipOff[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const u32 wFlags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | (g_worldFilterMode == 0 ? BGFX_SAMPLER_POINT : kGroundAniso);
    const Frustum nfr = Frustum::fromViewProj(proj * view * offset);  // in the neighbour's own (mesh) space
    // Past 400 cells of the player it is simplified (S. 17.12: «упрощать можно всё что дальше 400 клеток»): its
    // ground without relief, only the biggest models (ModelRenderer), no grass.
    constexpr float kFarDetail = 200.0f;  // world units = 400 map cells
    // a point of ours in this map's own world: the offset's rotation (a map turned 180°, S. 17.12) undone, then its move
    const auto toLocal = [&offset](const Vec3& p) {
        const float dx = p.x - offset.m[12], dy = p.y - offset.m[13], dz = p.z - offset.m[14];
        return Vec3{offset.m[0] * dx + offset.m[1] * dy + offset.m[2] * dz,
                    offset.m[4] * dx + offset.m[5] * dy + offset.m[6] * dz,
                    offset.m[8] * dx + offset.m[9] * dy + offset.m[10] * dz};
    };
    const Vec3 playerLocal = toLocal(playerPos);
    const float plx = playerLocal.x, plz = playerLocal.z;
    for (const auto& b : map_.ground.batches) {
        if (!(dm & 1)) break;  // no neighbour ground
        if (!nfr.sphereVisible(Vec3{b.cx, b.cy, b.cz}, b.radius)) continue;  // a block outside the camera
        // no relief past 200 cells (S. 17.12: «нормали дальше 200 клеток не нужны»)
        const bool far = std::hypot(b.cx - plx, b.cz - plz) - b.radius > kNoReliefFar;
        bgfx::TextureHandle tex = white_;
        if (b.textureId >= 0 && static_cast<usize>(b.textureId) < textures_.size() &&
            bgfx::isValid(textures_[b.textureId]))
            tex = textures_[b.textureId];
        bgfx::setTransform(offset.m);
        bgfx::setVertexBuffer(0, vbh_);
        bgfx::setIndexBuffer(ibh_, b.indexStart, b.indexCount);
        bgfx::setTexture(0, sampler_, tex, wFlags);
        bgfx::setTexture(1, lightmapSampler_, lightmap_);
        // its relief too, as the current map's (S. 15.12: without it Izlude's ground beside prt_fild08 looked flat,
        // «будто текстур не хватает»)
        bgfx::TextureHandle nrm = flatNrm_;
        if (b.textureId >= 0 && static_cast<usize>(b.textureId) < normalTextures_.size() &&
            bgfx::isValid(normalTextures_[b.textureId]) && normalTextures_[b.textureId].idx != flatNrm_.idx)
            nrm = normalTextures_[b.textureId];
        if (far) nrm = flatNrm_;
        const float nrmParams[4] = {(nrm.idx != flatNrm_.idx && g_normalsFactor > 0.001f) ? reliefReach() : 0.0f,
                                    g_normalsFactor, surfaceDepth(false), surfaceGloss(false)};
        bgfx::setTexture(2, nrmSampler_, nrm, wFlags);
        bgfx::setUniform(mapDim_, mapDim);
        bgfx::setUniform(ambient_, amb);
        bgfx::setUniform(diffuse_, dif);
        bgfx::setUniform(fade_, fadeVec);
        bgfx::setUniform(nrmParams_, nrmParams);
        bgfx::setUniform(lightDir_, ldir);
        bgfx::setUniform(clip_, clipOff);
        bgfx::setState(state);
        g_look.bindSun(3, true);
        bgfx::submit(0, programFor(b.textureId));
    }
    // The models: culled and faded in this map's own coordinates.
    const Vec3 camLocal = toLocal(camPos);
    if (dm & 2) {
        if (!cutAway_.empty()) {
            leftOut_ = cutAway_;
            for (usize i = 0; hiddenModels && i < leftOut_.size() && i < hiddenModels->size(); ++i) leftOut_[i] |= (*hiddenModels)[i];
            hiddenModels = &leftOut_;
        }
        models_.render(map_, view, proj, camLocal, playerLocal, time, 1.0f, &offset, hiddenModels);
        models_.renderShadow(&offset, time, hiddenModels);
    }
    // its grass too (S. 15.12), LOD-faded as ours; nearer on a busy GPU (g_neighborDetail, S. 21.12)
    if (dm & 4)
        grass_.render(time, playerLocal.x, playerLocal.z, offset.m, &nfr, kFarDetail * std::clamp(g_neighborDetail, 0.25f, 1.0f));
    // and its water (S. 15.12), no mirror pass (that is the current map's); one sea: at the current map's water height
    // when both have water (S. 15.12: izlude's sea stood above prt_fild08's -- the levels differ, the maps are levelled
    // by the portal's ground)
    Mat4 wofs = offset;
    if (neighborWaterY_) wofs.m[13] = *neighborWaterY_ + map_.rsw.water().level * 0.1f;  // its plane is at -level*0.1
    // only its own water cells: a neighbour's water never runs on past its edge, only the current map's does
    // (S. 16.12: «у соседей вода не должна выходить за край их локальной карты»)
    if (dm & 8) water_.render(time, {}, wofs.m, 0x0f);
}

void MapRenderer::render(const Mat4& view, const Mat4& proj, double time, const Vec3& camPos,
                         const Vec3& playerPos, float worldFade, const ReflectionParams& refl,
                         bool drawWater) const {
    if (!ready_ || !bgfx::isValid(program_)) return;
    bgfx::setViewTransform(0, view.m, proj.m);

    // Lighting uniforms: map size (for the lightmap UV) + the RSW global ambient/diffuse.
    const RswLight& L = map_.rsw.light();
    const float mapDim[4] = {static_cast<float>(map_.gnd.width()),
                             static_cast<float>(map_.gnd.height()), 0.0f, 0.0f};
    // Clamp very high RSW ambient: indoor maps (prt_in = 0.8,0.8,1.0) authored their ambient far
    // higher than outdoor (~0.3) and blew out to white with our flat application (S.: "prt_in очень
    // яркая, остальные локи нормально"). 0.55 = prontera's ambient, which reads correctly. Outdoor
    // maps (<=0.55) are untouched.
    const float kAmbMax = 0.55f;
    const float amb[4] = {std::min(L.ambient[0], kAmbMax), std::min(L.ambient[1], kAmbMax),
                          std::min(L.ambient[2], kAmbMax), 1.0f};
    const float dif[4] = {L.diffuse[0], L.diffuse[1], L.diffuse[2], 1.0f};
    // RSW sun direction (lat/long -> unit vector), same derivation as ModelRenderer, for the
    // optional normal-map N·L relief. Only consumed when a tile ships a _n.png. (#107)
    const float lon = radians(static_cast<float>(L.longitude));
    const float lat = radians(static_cast<float>(L.latitude));
    const float ldir[4] = {std::cos(lat) * std::sin(lon), std::cos(lon),
                           std::sin(lat) * std::sin(lon), 0.0f};

    // x-ray (worldFade<1): blend the ground at the given opacity but KEEP writing depth, so the
    // feet-occlusion test driving the x-ray stays stable (a non-Z fade flips visible<->occluded every
    // frame -> flicker). Opaque otherwise. (#104)
    const bool xray = worldFade < 0.999f;
    // Drawn after the opaque models (below): LEQUAL, so where a model's floor lies in the ground's plane the ground still wins.
    const u64 state = xray ? (BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS |
                              BGFX_STATE_BLEND_ALPHA)
                           : (BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z |
                              BGFX_STATE_DEPTH_TEST_LEQUAL);  // no culling for now
    const float fadeVec[4] = {xray ? worldFade : 1.0f, 0.0f, playerPos.x, playerPos.z};
    const Frustum fr = Frustum::fromViewProj(proj * view);  // blocks of ground outside the camera are skipped
    const auto drawGround = [&] {
        for (const auto& b : map_.ground.batches) {
            if (!fr.sphereVisible(Vec3{b.cx, b.cy, b.cz}, b.radius)) continue;
            bgfx::TextureHandle tex = white_;
            if (b.textureId >= 0 && static_cast<usize>(b.textureId) < textures_.size() &&
                bgfx::isValid(textures_[b.textureId]))
                tex = textures_[b.textureId];

            bgfx::setVertexBuffer(0, vbh_);
            bgfx::setIndexBuffer(ibh_, b.indexStart, b.indexCount);
            // World texture filter from Setup Video (#104): 0=point (crisp), else linear. Keep the clamp.
            const u32 wFlags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP |
                               (g_worldFilterMode == 0 ? BGFX_SAMPLER_POINT : kGroundAniso);
            // Slot-2 normal map (#107): the tile's <name>_n.png if present, else flatNrm_ (no relief).
            // s_nrm must always be bound (DX11 requires every declared sampler set) — hasNrm gates the
            // shader's lighting branch so the flat fallback is a no-op.
            bgfx::TextureHandle nrm = flatNrm_;
            bool hasNrm = false;
            if (b.textureId >= 0 && static_cast<usize>(b.textureId) < normalTextures_.size() &&
                bgfx::isValid(normalTextures_[b.textureId]) &&
                normalTextures_[b.textureId].idx != flatNrm_.idx &&
                std::hypot(b.cx - playerPos.x, b.cz - playerPos.z) - b.radius <= kNoReliefFar) {  // none past 200 cells (S.)
                nrm = normalTextures_[b.textureId];
                hasNrm = true;
            }
            const float nrmParams[4] = {(hasNrm && g_normalsFactor > 0.001f) ? reliefReach() : 0.0f,
                                        g_normalsFactor, surfaceDepth(false), surfaceGloss(false)};  // y = live bump strength (Normals toggle)

            bgfx::setTexture(0, sampler_, tex, wFlags);
            bgfx::setTexture(1, lightmapSampler_, lightmap_);
            bgfx::setTexture(2, nrmSampler_, nrm, wFlags);
            bgfx::setUniform(mapDim_, mapDim);
            bgfx::setUniform(ambient_, amb);
            bgfx::setUniform(diffuse_, dif);
            bgfx::setUniform(fade_, fadeVec);
            bgfx::setUniform(nrmParams_, nrmParams);
            bgfx::setUniform(lightDir_, ldir);
            const float clipOff[4] = {0.0f, 0.0f, 0.0f, 0.0f};  // no below-water clip in the normal pass (#water)
            bgfx::setUniform(clip_, clipOff);
            bgfx::setState(state);
            g_look.bindSun(3, true);
            bgfx::submit(0, xray ? program_ : programFor(b.textureId));
        }
    };

    models_.render(map_, view, proj, camPos, playerPos, time, worldFade, nullptr,
                   ownHidden_.empty() ? nullptr : &ownHidden_, drawGround);  // RSM objects (faded too in x-ray; time spins animated nodes)
    models_.renderShadow(nullptr, time, ownHidden_.empty() ? nullptr : &ownHidden_);
    grass_.render(time, playerPos.x, playerPos.z, nullptr, &fr);  // ground-grass (#grass); LOD radius + camera culled

    // Planar water reflection pass (#water): re-render the terrain from the mirror camera into the
    // reflection view (its FB was bound in RenderDevice::beginFrame). Ground only for now (RSM models
    // are a follow-up). Opaque, no culling (the mirror flips winding, and the ground never culls
    // anyway). The water shader samples the result (one frame of latency — see kReflectView).
    if (refl.mode >= 2 && bgfx::isValid(refl.reflectTex)) {
        static bool loggedRefl = false;  // one-shot diagnostic: confirm the mirror pass runs + has content
        if (!loggedRefl) {
            loggedRefl = true;
            log::info("water-reflect pass: mode={} view={} groundBatches={} placements={} reflectTexValid={}",
                      refl.mode, static_cast<int>(refl.view), map_.ground.batches.size(),
                      map_.placements.size(), bgfx::isValid(refl.reflectTex) ? 1 : 0);
        }
        // Reflect the ground that is ABOVE the water, CLIPPING everything at/below the water level
        // (S.: "нужно ещё отражать граунд который над водой, всё что ниже уровня воды - не отражать").
        // The below-water clip (u_clip) stops the near-water terrain from mirroring onto itself, which
        // is what made the earlier full-ground reflection look like a see-through to the lakebed.
        bgfx::setViewTransform(refl.view, refl.mirror.m, refl.proj.m);
        const u64 rstate = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z |
                           BGFX_STATE_DEPTH_TEST_LESS;
        const float one[4] = {1.0f, 0.0f, 0.0f, 0.0f};
        const float noNrm[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        const float clipOn[4] = {1.0f, waterLevelY(), 0.0f, 0.0f};  // discard ground with world Y < waterY
        const Frustum rfr = Frustum::fromViewProj(refl.proj * refl.mirror);
        for (const auto& b : map_.ground.batches) {
            if (!rfr.sphereVisible(Vec3{b.cx, b.cy, b.cz}, b.radius)) continue;
            // nothing mirrored past 200 cells of the player (S. 17.12: «отражения воды дальше 200 клеток не нужны»)
            if (std::hypot(b.cx - playerPos.x, b.cz - playerPos.z) - b.radius > kNoReliefFar) continue;
            bgfx::TextureHandle tex = white_;
            if (b.textureId >= 0 && static_cast<usize>(b.textureId) < textures_.size() &&
                bgfx::isValid(textures_[b.textureId]))
                tex = textures_[b.textureId];
            const u32 wFlags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP |
                               (g_worldFilterMode == 0 ? BGFX_SAMPLER_POINT : kGroundAniso);
            bgfx::setVertexBuffer(0, vbh_);
            bgfx::setIndexBuffer(ibh_, b.indexStart, b.indexCount);
            bgfx::setTexture(0, sampler_, tex, wFlags);
            bgfx::setTexture(1, lightmapSampler_, lightmap_);
            bgfx::setTexture(2, nrmSampler_, flatNrm_, wFlags);
            bgfx::setUniform(mapDim_, mapDim);
            bgfx::setUniform(ambient_, amb);
            bgfx::setUniform(diffuse_, dif);
            bgfx::setUniform(fade_, one);
            bgfx::setUniform(nrmParams_, noNrm);
            bgfx::setUniform(lightDir_, ldir);
            bgfx::setUniform(clip_, clipOn);
            bgfx::setState(rstate);
            g_look.bindSun(3, false);
            bgfx::submit(refl.view, program_);
        }
        // Objects too (trees/buildings above water). Same mirror camera + reflection view.
        // Vulkan: vcpkg's bgfx (1.129.8940) allocates one descriptor set per draw from a single fixed pool of
        // 1024 x frame-latency sets that never grows; the mirror pass doubling a town's draws ran it dry and
        // the null set crashed the AMD driver (S. 2026-11-23, the validation layer: "vkUpdateDescriptorSets():
        // pDescriptorWrites[0].dstSet is VK_NULL_HANDLE"). So on Vulkan the mirror pass gets what is left of a
        // per-frame budget after the last frame's other draws, nearest models first.
        // Prontera alone made 2734 draws a frame with no mirror at all and crashed the same way (S. 2026-11-29,
        // 0.0.121), so vcpkg-ports/bgfx patches the pool to BGFX_UARO_VK_DESCRIPTOR_SETS_PER_FRAME; a bgfx
        // built without that patch keeps the old 900.
        // bgfx API 147+ grows its descriptor pools on demand (#3793): no budget at all there.
#if BGFX_API_VERSION >= 147
        constexpr int kVkFrameDraws = -1;
#elif defined(BGFX_UARO_VK_DESCRIPTOR_SETS_PER_FRAME)
        constexpr int kVkFrameDraws = BGFX_UARO_VK_DESCRIPTOR_SETS_PER_FRAME - 512;
#else
        constexpr int kVkFrameDraws = 900;
#endif
        int budget = -1;
        if (kVkFrameDraws > 0 && bgfx::getRendererType() == bgfx::RendererType::Vulkan) {
            const bgfx::Stats* st = bgfx::getStats();
            const int others = st ? static_cast<int>(st->numDraw) - lastReflDraws_ : 0;
            budget = std::max(0, kVkFrameDraws - std::max(0, others) - static_cast<int>(map_.ground.batches.size()));
            static int logged = 0;
            if (logged < 3 && st && st->numDraw > 0) {  // the headroom, for the record
                ++logged;
                log::info("water-reflect (Vulkan): {} draws last frame, {} of them the mirror pass -> mirror budget {}",
                          st->numDraw, lastReflDraws_, budget);
            }
        }
        lastReflDraws_ = static_cast<int>(map_.ground.batches.size()) +
                         models_.renderReflection(map_, refl.mirror, refl.proj, refl.view, time, playerPos, budget);
    }

    if (drawWater)
        water_.render(time, refl, nullptr, waterEdgeBlock_);   // animated water surface, blended over the terrain it covers
}

void MapRenderer::renderWater(double time, const ReflectionParams& refl) const {
    if (!ready_) return;
    water_.render(time, refl, nullptr, waterEdgeBlock_);
}

void MapRenderer::renderPondMirror(const ModelRenderer::Pond& p, const ReflectionParams& refl, double time) const {
    if (!ready_ || !p.valid) return;
    // models only (the ground lies under a fountain's water), within 60 cells of it, the nearest 400 draws
    models_.renderReflection(map_, refl.mirror, refl.proj, refl.view, time, p.center, 400, 30.0f);
}

float MapRenderer::waterLevelY() const {
    if (!water_.ready()) return std::numeric_limits<float>::quiet_NaN();
    return -map_.rsw.water().level * 0.1f;  // same -h*0.1 world convention as WaterRenderer/ground
}

u64 MapRenderer::cpuBytes(std::string* parts) const {
    const MapData& m = map_;
    auto vb = [](const auto& v) {
        return static_cast<u64>(v.capacity()) * sizeof(typename std::decay_t<decltype(v)>::value_type);
    };
    u64 texDecoded = 0;
    for (const auto& t : m.textures)
        if (t) texDecoded += t->rgba.capacity();
    u64 rsm = 0;
    for (const Rsm& r : m.rsmCache)
        for (const RsmNode& n : r.nodes())
            rsm += vb(n.vertices) + vb(n.tvertices) + vb(n.faces) + vb(n.posKeys) + vb(n.rotKeys);
    u64 pend = 0;
    pend += groundNow_.tex.bytes() + reliefNow_.tex.bytes();
    for (const auto& p : pendingGround_) pend += p.chain.capacity();
    for (const auto& p : pendingRelief_) pend += p.chain.capacity();
    const u64 mesh = vb(m.ground.vertices) + vb(m.ground.indices) + vb(m.ground.batches);
    const u64 gnd = vb(m.gnd.cubes()) + vb(m.gnd.surfaces()) + vb(m.gnd.lightmap());
    const u64 seam = vb(m.cubesLoaded) + vb(m.rim);
    const u64 gat = m.gat ? vb(m.gat->cells()) : 0;
    const u64 cells = vb(cellLight_) + vb(sandCells_) + vb(ownHidden_) + vb(cutAway_);
    const u64 models = models_.cpuBytes(), water = water_.cpuBytes(), grass = grass_.cpuBytes();
    const u64 total = mesh + gnd + seam + gat + cells + texDecoded + rsm + pend + models + water + grass;
    if (parts) {
        auto mb = [](u64 b) { return static_cast<double>(b) / 1048576.0; };
        char buf[512];
        std::snprintf(buf, sizeof(buf),
                      "ground mesh %.1f, gnd %.1f, seam copies %.1f, gat %.1f, cell tables %.1f, decoded textures %.1f, "
                      "rsm %.1f, ground uploads waiting %.1f, model uploads waiting %.1f, water %.1f, grass %.1f",
                      mb(mesh), mb(gnd), mb(seam), mb(gat), mb(cells), mb(texDecoded), mb(rsm), mb(pend), mb(models),
                      mb(water), mb(grass));
        *parts = buf;
    }
    return total;
}

} // namespace uaro
