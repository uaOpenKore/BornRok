#pragma once
#include <bgfx/bgfx.h>

#include <atomic>
#include <future>
#include <memory>
#include <string>
#include <optional>
#include <vector>

#include "core/math/Math.hpp"
#include "game/GrassRenderer.hpp"
#include "game/ModelRenderer.hpp"
#include "render/TexStream.hpp"
#include "game/WaterRenderer.hpp"
#include "world/MapData.hpp"
#include "world/NeighborGround.hpp"

namespace uaro {

class Application;
class Vfs;

// The CPU half of a map load (MapRenderer::prepare): everything that needs no GPU -- the map files read and
// parsed, the ground tiles keyed / upscaled / mipped, the lightmap's mip chain, the per-cell light, the sand
// mask, the relief maps (if Normals is on) and the models' textures. Made on a background thread by the
// seamless-warp prefetch (S. 2026-12-15), turned into GPU resources by MapRenderer::finish on the main thread.
struct MapPrep {
    std::string name;
    MapData map;
    struct Tile {
        u16 w = 0, h = 0;
        std::vector<u8> chain;  // empty = no valid image (white)
        u8 fmt = 0;             // bc::Format of chain (RGBA8 / BC1 / BC3, render/TexCompress.hpp)
        u8 avg[4] = {255, 255, 255, 255};  // the 1x1 mip (the placeholder until the upload)
        bool shared = false;    // resident for another map (shared_tex): not keyed nor mipped, finish takes that one
        char kind = 0;          // the shared_tex kind it is resident under ('g' full, 'G' half, 'n' / 'N' relief)
    };
    std::vector<Tile> ground;   // parallel to map.textures
    std::vector<Tile> relief;   // parallel to gnd.textures(), or empty when Normals was off
    bool reliefBuilt = false;
    LiftStats lift;             // the ground's height numbers for levelling a neighbour (made here, on the worker)
    std::vector<u8> lightmap;   // mip chain, empty = neutral 1x1
    int lightmapW = 0, lightmapH = 0;
    std::vector<Vec3> cellLight;
    std::vector<u8> sandCells;
    u32 sandW = 0, sandH = 0;
    Vec3 center{0, 0, 0};
    std::shared_ptr<ModelTexPrep> models;
    std::vector<Image> water;   // the 32 water frames decoded (WaterRenderer::decodeFrames); empty = decode later
    std::shared_ptr<WaterRenderer::Mesh> waterMesh;
    std::shared_ptr<GrassRenderer::Prepared> grass;  // the tufts + mesh (GrassRenderer::prepare); null/!ok = in finish
    double msRead = 0, msCpu = 0;  // timings for the log
    // Low video memory (S. 17.12: «что будет на видеокартах с маленькой памятью»): a neighbour's textures at half
    // size per side (a quarter of the memory), shared under their own keys; full again when it becomes current.
    bool half = false;
};

// Owns the GPU resources for one map's ground mesh and draws it with a
// caller-supplied camera. GameScene uses it with a player-centred one. Ground only for now; RSM models,
// water and effects are layered on later.
class MapRenderer {
public:
    // The CPU half (see MapPrep): VFS reads and image work only, safe on a background thread. nullptr when the
    // map cannot be read or has no ground. `threads` = worker threads for the image work (1 = this one only).
    static std::unique_ptr<MapPrep> prepare(Vfs& vfs, const std::string& mapName, unsigned threads,
                                            bool healFiller = false, bool half = false,
                                            const std::atomic<bool>* stop = nullptr,    // set: give up, nullptr
                                            const std::atomic<bool>* hurry = nullptr);  // see prepareTextures
    // A map prepared at half size (MapPrep::half) made current: its ground and model textures read again at full
    // size on a worker and swapped in by pumpUploads (its relief maps stay as they are).
    void startTextureUpgrade(Vfs& vfs);
    // Lazy neural x2 (S. 20.12) of this map's ground tiles: only for the current map. Its tiles are read again on a
    // background thread and queued (upscale::kMap); pumpUploads swaps the results in. stopUpscale: no longer current.
    // prio: upscale::kPrioMap for the current map, kPrioNeighbour for a standby one; calling it again re-queues what
    // is left at the new priority (a neighbour made current, the map left). Not for a half-size one.
    void startUpscale(Vfs& vfs, int prio);
    void stopUpscale();
    bool upscaling() const { return upOwner_; }  // its x2 queued / being taken in
    void releaseTile(usize ti);
    bool halfTextures() const { return half_; }
    // The GPU half, on the main thread: buffers, uniforms, placeholders (the real textures follow through
    // pumpUploads), models, water, grass. The renderer must be empty (fresh or destroyed).
    bool finish(Application& app, std::unique_ptr<MapPrep> prep);
    // A neighbour's grass and water later (S. 20.12 «траву и воду подгружать потом»): set before finish, which then
    // keeps them prepared but not uploaded; loadExtras uploads them (GameScene: one map at a time, the nearest first,
    // and at once when it becomes the current map).
    void setDeferExtras(bool on) { deferExtras_ = on; }
    bool extrasPending() const { return extrasPending_; }
    void loadExtras(Application& app);
    void destroy();
    // RAM this map holds, by part, for the [mem] log (S. 16.12: «можешь померять через лог»): "ground 12.3, ..."
    u64 cpuBytes(std::string* parts = nullptr) const;
    bool ready() const { return ready_; }
    bool busy() const;  // a worker still running for it or its models (destroy would wait for it)
    // Its original textures or their relief are still being prepared or uploaded: the lazy x2 waits for them.
    bool originalsWaiting() const;
    // Is the ground at world (wx, wz) sand? Footprints (uaRO-HD 3.0.25). Decided once per map at load from the
    // colour of the part of its texture each ground cell shows (S. 2026-12-13: sand is yellow with shades, and
    // has no grass).
    bool sandAt(float wx, float wz) const { return groundKind(wx, wz) != 0; }
    // 0 = neither, 1 = sand, 2 = snow (the Lutie xmas* maps only, S. 2026-12-13: white stone elsewhere is not snow)
    u8 groundKind(float wx, float wz) const;
    // Relief (normal) maps for the ground and the models exist only while Normals is on; call once a
    // frame - it builds them when Normals gets switched on and frees them when it gets switched off.
    void syncNormals(Application& app);
    void syncGrass(Application& app);  // grass built/freed with its setting (#grass)
    // Upload the ground and model textures load() left as placeholders, ~budget bytes per frame (S. 2026-11-30:
    // all of a map's textures in its first frame froze the screen for up to 1.5 s). Call once per frame.
    bool pumpUploads(u64 budgetBytes = 8ull << 20);  // true when it uploaded something

    // Sets the view 0 transform and submits every ground batch, the models, and the
    // animated water surface (which uses `time` to pick its frame). camPos/playerPos
    // (world space) drive the model camera-occlude fade; leave them equal (the
    // default) to disable the fade.
    // worldFade < 1 draws the ground + all models semi-transparent (Camera Lock x-ray: see the floor
    // layout + objects through interior walls; actors are drawn on top by the caller). (#104)
    void render(const Mat4& view, const Mat4& proj, double time = 0.0,
                const Vec3& camPos = Vec3{0, 0, 0}, const Vec3& playerPos = Vec3{0, 0, 0},
                float worldFade = 1.0f, const ReflectionParams& refl = {}, bool drawWater = true) const;
    // The animated water surface on its own: GameScene draws it AFTER the units so a unit standing in
    // water has its legs under the surface (the official look), instead of walking on top of it.
    void renderWater(double time, const ReflectionParams& refl) const;
    // The fountain near `from` (ModelRenderer::Pond), its mirror pass and its surface; `refl` from GameScene.
    ModelRenderer::Pond nearestPond(const Vec3& from, float maxDist, const Frustum& fr) const {
        return ready_ ? models_.nearestPond(from, maxDist, fr) : ModelRenderer::Pond{};
    }
    ModelRenderer::Pond pondLevel(const ModelRenderer::Pond& p, int lv) const { return models_.levelOf(p, lv); }
    void renderPondMirror(const ModelRenderer::Pond& p, const ReflectionParams& refl, double time) const;
    void renderPond(const ModelRenderer::Pond& p, const ReflectionParams& refl, float opacity, double time) const {
        if (ready_) models_.renderPond(p, refl, opacity, time);
    }
    // Seamless warps (S. 2026-12-15, after uaRO Graphics' "neighbour maps beside"): this map drawn as a neighbour of
    // the current one -- its ground and models moved by `offset` (a translation into the current map's world). The
    // view transform is the current map's (render() set it this frame); camPos/playerPos in the current map's world.
    void renderNeighbor(const Mat4& view, const Mat4& proj, const Mat4& offset, double time, const Vec3& camPos,
                        const Vec3& playerPos, const std::vector<u8>* hiddenModels = nullptr, int drawMask = 15) const;
    // The windows lit at night (ModelRenderer): the pictures come and go with the night; drawn over its veil.
    bool hasWindows() const { return ready_ && models_.hasWindows(); }
    const std::vector<ModelRenderer::TownLamp>& townLamps() const { return models_.townLamps(); }
    void pumpWindows(bool night) {
        if (ready_) models_.pumpWindows(night);
    }
    void renderWindows(float lit) const {
        if (ready_) models_.renderWindows(lit);
    }
    // Its models for the seam test (world/NeighborGround), moved by `offset` (identity: the current map's own).
    int modelAt(const Vec3& pos) const { return ready_ ? models_.modelAt(pos) : -1; }
    float modelShown(int model) const { return models_.shownAt(model); }
    std::vector<SeamModel> seamModels(const Mat4& offset) const { return models_.seamModels(map_, offset); }

    // World Y of the water plane (RSW water level in world units), or NaN if the map has no water.
    // GameScene uses it to build the mirror camera for planar reflections (#water).
    float waterLevelY() const;
    bool hasWater() const { return water_.ready(); }
    // ground below its water level anywhere: known from the map itself, before its (deferred) water is in (S. 21.12:
    // alb2trea placed before its water loaded was levelled as dry land, 9 up over Alberta's sea, and cached so)
    bool hasSea() const { return hasSea_; }
    const LiftStats& liftStats() const { return liftStats_; }  // made by the prepare (seamless levelling)

    const MapData& data() const { return map_; }
    // Seamless warps: the ground rebuilt with its rim blended towards the neighbours (cubes + their mesh, made on a
    // worker from data().cubesLoaded); the vertex/index buffers recreated. blended=false: back to the loaded ground.
    void applyGround(std::vector<GndCube> cubes, std::vector<GndSurface> surfaces, GroundMesh mesh, bool blended,
                     GrassRenderer::Prepared* grass = nullptr,  // grass: regrounded on the worker (null: here)
                     std::vector<u8>* lightmap = nullptr, int lmW = 0, int lmH = 0);  // lightmapChain of the cubes (taken)
    // The ground's lightmap atlas with its mips (as the prepare uploads it), for a GND.
    static std::vector<u8> lightmapChain(const Gnd& gnd, int& w, int& h);
    std::shared_ptr<GrassRenderer::Prepared> grassSnapshot() const { return grass_.snapshot(); }
    // Seamless warps: the sides with another map beside them (WaterRenderer::render's edgeBlock bits).
    void setWaterEdgeBlock(u8 mask) { waterEdgeBlock_ = mask; }
    // The current map: its strips to the horizon stop at these maps' rects (x0,z0,x1,z1 in its world units).
    void setWaterStripBlocks(const std::vector<std::array<float, 4>>& rects) { water_.setStripBlocks(rects); }
    // Drawn beside another map with water: its water at that world height (one sea); nullopt = its own, moved.
    void setNeighborWaterY(std::optional<float> y) { neighborWaterY_ = y; }
    // Drawn beside the current map: its water walled on the `mask` sides from its own plane to local height y (the
    // current map's water in this map's coordinates); mask 0 = none.
    void setWaterWall(u8 mask, float localY) {
        if (water_.ready()) water_.setWall(mask, localY + map_.rsw.water().level * 0.1f);
    }
    // Seamless warps: its models left out (under a docked town's ground), by placement; empty = all drawn.
    void setOwnHidden(std::vector<u8> hidden) { ownHidden_ = std::move(hidden); }
    // Drawn beside another map: its models on these of its ground's cells (1) are left out, the ground was cut away from
    // under them (world/NeighborGround cut_from_under); as the current map all of them are drawn. Empty = none.
    void setCutAway(const std::vector<u8>& cells);
    bool groundBlended() const { return groundBlended_; }
    Vec3 center() const { return center_; }
    // World Y of the ground vertex nearest to (wx,wz); centre height if no mesh.
    float heightAt(float wx, float wz) const;
    // Environment light colour (0..1 rgb) at the ground cell under (wx,wz): RSW ambient + diffuse
    // modulated by the baked shadow there. Used to tint actor sprites so a char/mob standing in a
    // building's shadow is dimmed (S., #118). White (full light) if no lightmap.
    Vec3 lightAt(float wx, float wz) const;

private:
    void buildNormalMaps(Application& app);  // per-tile relief maps (hand-authored _n or from luminance)
    // The decoded ground textures (map_.textures) are needed only to build things from them -- the upload, the
    // grass, the relief maps -- and are freed after (S. 2026-11-24: "зачем хранить текстуры в ОЗУ, если они есть
    // в видеопамяти"; 13 tiles of 4k are ~0.8 GB). A later rebuild (grass / Normals turned on) decodes them again.
    bool cpuTexturesBack(Application& app);
    void dropCpuBack();
    void releaseCpuTextures();
    bool cpuTexReleased_ = false;
    std::vector<u8> sandCells_;  // per GND cell, 1 = sand (see sandAt)
    u32 sandW_ = 0, sandH_ = 0;
    static void buildSandMask(const MapData& map, bool snowMap, std::vector<u8>& cells, u32& w, u32& h);
    static std::vector<MapPrep::Tile> buildReliefTiles(Vfs& vfs, const MapData& map, unsigned threads,
                                                       bool half = false);
    static MapPrep::Tile reliefTile(const std::vector<u8>* authored, const Image* diffuse);
    std::string reliefKey(usize ti) const;  // shared_tex key of ground tile ti's relief map
    void releaseNormalTextures();
    void freeNormalMaps();

    struct PendingGround {
        usize ti = 0;
        u16 w = 0, h = 0;
        u8 fmt = 0;  // bc::Format of chain
        std::vector<u8> chain;
        bool half = false;  // a half-size copy: shared under 'G'
        char kind = 0;      // 'U': the lazy neural x2 of the tile (shared under 'U'), in the relief queue 'Y': made of
                            // the x2 (shared under 'Y'); 0: 'g' / 'G' by half, 'n' / 'N' for a relief
    };
    std::vector<PendingGround> pendingGround_;
    struct UploadNow {  // the one going up in pieces (TexStream)
        PendingGround p;
        TexStream tex;
    };
    UploadNow groundNow_, reliefNow_;
    std::vector<PendingGround> pendingRelief_;  // the ground's relief maps from the prepare, uploaded a few a frame
    // tiles finish() found neither prepared nor shared any more: keyed / mipped / compressed on a worker (S. 17.12:
    // not on the game thread), into pendingGround_ / pendingRelief_ when done
    std::vector<std::future<PendingGround>> asyncGround_, asyncRelief_;
    std::shared_ptr<std::atomic<bool>> reliefStop_, cpuBackStop_;  // tell buildNormalMaps' / cpuTexturesBack's threads
    std::future<std::vector<std::optional<Image>>> cpuBack_;       // cpuTexturesBack, under way
    MapData map_;
    bool normalsBuilt_ = false;  // normalTextures_ holds real relief maps (Normals was on at build time)
    bool deferExtras_ = false, extrasPending_ = false;
    bool extrasWaterDone_ = false;
    bool hasSea_ = false;  // hasSea()  // loadExtras: the water went in, the grass next call
    std::vector<Image> deferredWater_;
    std::shared_ptr<WaterRenderer::Mesh> deferredWaterMesh_;
    std::shared_ptr<GrassRenderer::Prepared> deferredGrass_;
    bool grassLoaded_ = false;  // grass was loaded for this map (Grass on); off frees it
    bool ready_ = false;
    u8 waterEdgeBlock_ = 0;       // setWaterEdgeBlock
    std::optional<float> neighborWaterY_;  // setNeighborWaterY
    std::vector<u8> ownHidden_;   // setOwnHidden
    std::vector<u8> cutAway_;     // setCutAway, by placement
    mutable std::vector<u8> leftOut_;  // renderNeighbor's: the caller's and cutAway_
    bool groundBlended_ = false;  // applyGround(blended=true) in effect
    bgfx::VertexBufferHandle vbh_ = BGFX_INVALID_HANDLE;
    // The ground buffers handed to bgfx by reference after a seam rebuild (no copy on the game thread, S. 21.12: 20-25 ms
    // "seams" frames): kept until bgfx has read them AND the mesh is replaced / freed (a count of 3: two refs + us)
    struct GroundRef;
    GroundRef* groundRef_ = nullptr;
    void dropGroundRef();
    void uploadGround();
    static void groundRefRelease(void*, void* user);
    bgfx::IndexBufferHandle ibh_ = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle program_ = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle programSolid_ = BGFX_INVALID_HANDLE;  // without the discard, for the solid tiles (tileSolid_)
    bgfx::ProgramHandle programFor(int textureId) const;
    bgfx::UniformHandle sampler_ = BGFX_INVALID_HANDLE;
    std::vector<bgfx::TextureHandle> textures_;  // parallel to map_.textures
    bgfx::TextureHandle white_ = BGFX_INVALID_HANDLE;
    // Optional per-tile normal maps (<tex>_n.png), parallel to textures_; flatNrm_ (a
    // 128,128,255 = tangent-space "up" texel) stands in where a tile ships no _n.png so the
    // ground shader always has a valid slot-2 binding and renders relief-free. (#107)
    std::vector<u8> tileSolid_;  // parallel to textures_: 1 = the texture in place has no see-through texel
    void noteSolid(usize ti);    // ... from what its last upload was found to be
    std::vector<u8> texShared_;  // parallel to textures_: 1 = held in shared_tex (released, not destroyed)
    std::vector<u8> texHalf_;    // parallel to textures_: 1 = a half-size copy (MapPrep::half)
    bool half_ = false;          // prepared with half-size textures, not upgraded yet
    bool reliefHalf_ = false;    // its relief maps were made from the half-size tiles (shared under 'N')
    struct GroundUpgrade {
        usize ti = 0;
        bool shared = false;  // the full copy is resident for another map: acquired instead
        PendingGround tile;   // else the full one, uploaded by pumpUploads
    };
    std::future<std::vector<GroundUpgrade>> groundUpgrade_;
    int upPrio_ = 0;                            // startUpscale's, to ask again
    bool upOwner_ = false;                      // queued for the lazy x2: takes its own upscale::kMap results
    std::shared_ptr<std::atomic<bool>> upStop_; // tells the feed thread of startUpscale to stop
    std::vector<u8> texUp_;                     // parallel to textures_: 1 = its x2 is in (later plain ones skipped)
    std::vector<bgfx::TextureHandle> normalTextures_;
    LiftStats liftStats_;
    std::vector<u8> nrmShared_;  // parallel to normalTextures_: 1 = held in shared_tex (released, not destroyed)
    std::vector<u8> nrmUp_;      // parallel to normalTextures_: 1 = made of the tile's x2 (a later plain one is skipped)
    bgfx::TextureHandle flatNrm_ = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle nrmSampler_ = BGFX_INVALID_HANDLE;  // s_nrm (slot 2)
    bgfx::UniformHandle nrmParams_ = BGFX_INVALID_HANDLE;   // u_nrmParams (has-map, strength)
    bgfx::UniformHandle lightDir_ = BGFX_INVALID_HANDLE;    // u_lightDir (RSW sun direction)
    // Per-pixel lightmap (baked shadows + coloured light) sampled by the ground shader.
    bgfx::TextureHandle lightmap_ = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle lightmapSampler_ = BGFX_INVALID_HANDLE;  // s_lightmap (slot 1)
    bgfx::UniformHandle mapDim_ = BGFX_INVALID_HANDLE;           // u_mapDim (cells -> UV)
    bgfx::UniformHandle ambient_ = BGFX_INVALID_HANDLE;          // u_ambient (RSW)
    bgfx::UniformHandle diffuse_ = BGFX_INVALID_HANDLE;          // u_diffuse (RSW)
    bgfx::UniformHandle fade_ = BGFX_INVALID_HANDLE;            // u_fade (ground x-ray opacity, #104)
    bgfx::UniformHandle clip_ = BGFX_INVALID_HANDLE;            // u_clip (below-water reflection clip, #water)
    std::vector<Vec3> cellLight_;  // per-cell env light (W*H), for tinting actors in shadow (#118)
    ModelRenderer models_;  // RSM building/object meshes
    mutable int lastReflDraws_ = 0;  // the mirror pass's draws last frame (Vulkan draw budget)
    WaterRenderer water_;   // animated water surface
    // mutable: render() is const but grass needs to rebuild its mesh live when the height
    // (Normals level) changes, so grass_.render() mutates. (#grass)
    mutable GrassRenderer grass_;   // ground-grass billboards
    Vec3 center_{0, 0, 0};
};

} // namespace uaro
