#pragma once
#include <functional>
#include <bgfx/bgfx.h>

#include <atomic>
#include <future>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/math/Frustum.hpp"
#include "core/math/Math.hpp"
#include "formats/Rsm.hpp"
#include "game/WaterRenderer.hpp"  // ReflectionParams
#include "render/TexStream.hpp"
#include "world/ClothSway.hpp"
#include "resource/TexDiskCache.hpp"  // texcache::Entry (the lazy x2 results)   // RsmRotKey — animated node rotation keyframes (spinning airship propellers etc.)
#include "world/MapData.hpp"
#include "world/NeighborGround.hpp"
#include "world/ReliefCut.hpp"

namespace uaro {

class Application;
class Vfs;
struct ModelTexPrep;  // the CPU half of a model load (textures read + decoded), see prepareTextures

// Renders the RSM model objects of a map (buildings, props, trees). Each unique
// model is baked once — its node hierarchy transforms are composed and the
// vertices flattened into a single model-space buffer (validated offline) — then
// drawn once per RSW placement with that placement's world transform. Textures
// come from data/texture/. Shares view 0 with the ground (MapRenderer sets the
// camera); this only sets per-placement model matrices.
class ModelRenderer {
public:
    bool load(Application& app, const MapData& map, std::shared_ptr<ModelTexPrep> prep = nullptr);
    struct Built;  // a model put together, all but what the graphics card holds (buildModel)
    // Read + decode + key + mip every texture the map's models name (pure CPU and VFS reads, safe off the main
    // thread: the seamless-warp prefetch runs it in the background). load() takes the result instead of doing it.
    // half: at half size per side (low video memory, MapPrep::half); only: just these names (the upgrade)
    // hurry (set while it runs: the player is through the portal already): what is not converted yet is left to load(),
    // which shows the map at once and has workers bring those textures in
    static std::shared_ptr<ModelTexPrep> prepareTextures(Vfs& vfs, const MapData& map, unsigned threads,
                                                         bool half = false,
                                                         const std::unordered_set<std::string>* only = nullptr,
                                                         const std::atomic<bool>* hurry = nullptr);
    static std::shared_ptr<ModelTexPrep> prepareNamed(Vfs& vfs, const std::vector<std::string>& names,
                                                      unsigned threads, bool half,
                                                      const std::atomic<bool>* hurry = nullptr);
    // its half-size textures read again at full size on a worker, swapped in by pumpUploads (MapRenderer upgrade)
    void startUpgrade(Vfs& vfs, const MapData& map);
    // Lazy neural x2 (S. 20.12) of the current map's model textures: read again on a background thread (until `stop`)
    // and queued as upscale::kMap jobs tagged "<map>#m:<name>"; MapRenderer hands the results to upscaled(), and
    // pumpUploads swaps them in (shared under 'V'). Only x2 sizes up to maxDim.
    void startUpscale(Vfs& vfs, const std::string& mapName, u32 maxDim, std::shared_ptr<std::atomic<bool>> stop,
                      int prio);
    void upscaled(const std::string& name, texcache::Entry&& e);
    void upscaledRelief(const std::string& name, texcache::Entry&& e);  // the relief made of it (S. 25.12)
    bool originalsWaiting() const;  // the plain textures or reliefs still on their way
    void destroy();
    u64 cpuBytes() const;  // RAM it holds (textures waiting for upload), for the [mem] log
    bool ready() const { return ready_; }
    // The model a flame at `pos` burns on (-1 = none), and how opaque it was drawn last (S. 25.12 «при затухании факела огонь
    // на нём тоже должен затухать»).
    int modelAt(const Vec3& pos) const;
    f32 shownAt(int model) const {
        return model >= 0 && static_cast<usize>(model) < placed_.size() ? placed_[static_cast<usize>(model)].shown : 1.0f;
    }
    bool busy() const;  // a worker still running for it (destroy would wait for it)

    // camPos/playerPos are world-space; placements between the two (near the
    // camera->player line) fade to semi-transparent so they don't hide the player.
    // forceFade < 1 fades EVERY model to that opacity (Camera Lock x-ray), instead of only the
    // placements crossing the camera->player line. (#104)
    // view/proj = the main camera (view 0): placements outside its frustum are skipped.
    // ground: draws the map's ground; called once, after the opaque models and before the see-through ones.
    void render(const MapData& map, const Mat4& view, const Mat4& proj, const Vec3& camPos,
                const Vec3& playerPos, double time, float forceFade = 1.0f, const Mat4* offset = nullptr,
                const std::vector<u8>* hidden = nullptr, const std::function<void()>& ground = {}) const;
    // Seamless warps' seam test (world/NeighborGround): each drawable placement's file, middle, long way and size
    // in this map's world, moved by `offset` (parallel to the `hidden` mask render() takes).
    std::vector<SeamModel> seamModels(const MapData& map, const Mat4& offset) const;
    // Which placements stand on the ground's cells marked 1 (w x h), for that mask; empty = none does.
    std::vector<u8> onCells(const std::vector<u8>& cells, int w, int h) const;

    // Planar-reflection pass (#water): draw every placement OPAQUE into `view` with the mirror
    // camera (mirrorView = main view * reflection matrix), same projection as the scene. No
    // camera-occlude fade (the reflection shows the full world). Used by MapRenderer for the
    // water reflection; cheap-ish — one extra draw per placement into a small offscreen.
    // Placements outside the mirror camera's frustum or the LOD radius around playerPos are skipped.
    // Returns the draws submitted; maxDraws >= 0 caps them (nearest placements first).
    // The nearest fountain within `maxDist` cells of `from` whose water the frustum sees (world/FountainWater.hpp).
    struct Pond {
        bool valid = false;
        usize placed = 0;    // index into placed_
        int surface = 0;     // 0 = its water, 1.. = the bowls above it
        f32 y = 0.0f;        // its surface, world
        Vec3 center{};
        f32 dist = 0.0f;     // from `from`, cells
    };
    Pond nearestPond(const Vec3& from, f32 maxDist, const Frustum& fr) const;
    // Another water level of the same fountain (not valid: it has none).
    Pond levelOf(const Pond& p, int level) const;
    // Its mirrored scene over its surface, `opacity` strong; the model's own texture shows through. `refl`: its mirror.
    void renderPond(const Pond& p, const ReflectionParams& refl, f32 opacity, double time) const;
    // maxDist: nothing farther from playerPos (world units), 0 = as far as the water's mirror goes.
    int renderReflection(const MapData& map, const Mat4& mirrorView, const Mat4& proj,
                         bgfx::ViewId view, double time, const Vec3& playerPos, int maxDraws = -1,
                         f32 maxDist = 0.0f) const;

    // Relief (normal) maps exist only while Normals is on: load() builds them if it is, and
    // MapRenderer::syncNormals() calls these when the setting changes on the current map.
    void buildNormals(Application& app);
    void freeNormals();

    // Upload textures that load() left as placeholders, at most `budgetBytes` per call (the budget is spent).
    // Call once per frame: a map's ~200 textures uploaded in its first frame froze the screen for up to 1.5 s
    // (S. 2026-11-30 hitch log, 'present'); now they arrive over the first frames instead.
    void pumpUploads(u64& budgetBytes);
    usize waitingBytes() const {  // texture data in RAM waiting to be uploaded
        usize n = 0;
        for (const PendingTex& p : pendingTex_) n += p.data.size();
        for (const UpTex& u : upWaiting_) n += u.e.chain.size() + u.e.rgba.size();
        for (const NrmReady& r : pendingNrm_)
            if (r.up) n += r.data.size();
        return n;
    }
    void pumpNormals(u64& budgetBytes);  // the background relief maps (buildNormals), when they are done

    // The models into the sun's shadow map (g_look), after render(); `offset` = a neighbour map's place.
    void renderShadow(const Mat4* offset, double time, const std::vector<u8>* hidden = nullptr) const;

    // The towns' windows lit at night (S. 2027-01-01): over the night's veil, once everything of the world is drawn; what the
    // last render() showed of the houses. `lit` 0..1, by day the pictures are let go (pumpWindows, once a frame).
    void renderWindows(f32 lit) const;
    void pumpWindows(bool night);
    bool hasWindows() const { return !winNames_.empty(); }
    // The street lamps among the map's models: where each glass is, and one light a lamp.
    struct TownLamp {
        Vec3 pos;  // the middle of its glasses, world
        std::vector<std::pair<Vec3, f32>> glass;  // each one's middle and half size, world
        Vec3 always;                              // a crystal: shines in this colour by day too; zero = a lamp
    };
    const std::vector<TownLamp>& townLamps() const { return townLamps_; }

private:
    struct PendingTex {
        std::string name;
        u16 w = 0, h = 0;
        bool mips = false;              // a mip chain (opaque: anisotropic; a cut-out: point, coverage-kept mips)
        bool cut = false;               // a cut-out (foliage, flags): point sampled
        u8 fmt = 0;                     // bc::Format of data (BC1/BC3 when compressed, S. 17.12)
        std::vector<u8> data;           // the mip chain or the plain RGBA
        bgfx::TextureHandle placeholder = BGFX_INVALID_HANDLE;  // 1x1 average colour (cutout: clear)
        bool half = false;  // a half-size copy: shared under 'M'
        bool up = false;    // the lazy x2 (shared under 'V'); a texture whose x2 is in takes no other copy
        bool translucent = false;  // see-through (glass): its batches blend (markTranslucent)
    };
    std::vector<PendingTex> pendingTex_;
    PendingTex texNow_;       // the one going up in pieces (its data is in texNowUp_)
    TexStream texNowUp_;
    // Textures load() found neither prepared nor shared (unlisted, or another map's copy freed since the prepare
    // skipped it): decoded + mipped + compressed on a worker (S. 17.12: not on the game thread), a clear 1x1 meanwhile.
    struct AsyncTex {
        bgfx::TextureHandle placeholder = BGFX_INVALID_HANDLE;
        std::future<PendingTex> fut;
    };
    std::vector<AsyncTex> asyncTex_;
    struct LateTex {
        std::string name;
        std::promise<PendingTex> out;
    };
    std::vector<LateTex> lateTex_;                 // left out by a hurried prepare, met by load()
    std::shared_ptr<std::atomic<bool>> lateStop_;  // tells their threads to stop
    void startLateTextures(const Vfs& vfs);
    struct Batch {
        bgfx::TextureHandle tex = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle nrm = BGFX_INVALID_HANDLE;  // optional _n.png normal map (#107)
        u32 indexStart = 0;
        u32 indexCount = 0;
        std::string texName;  // data/texture/ name of the diffuse (to build its relief map on demand)
        bool blend = false;   // a see-through texture (glass): drawn last, blended by its alpha (S. 20.12)
        bool leaf = false;    // a plant's leaves: in the wind, never cut (the wood is)
        bool solid = false;   // no see-through texel: drawn without the discard (fs_model_solid)
        u32 inner = 0;        // how many of its last indices are the crown's inner leaves: drawn near the player only
        int win = -1;         // its lit windows at night: an index of winNames_ / winTex_
    };
    // A node that carries rotation keyframes (rotKeys) — e.g. an airship propeller. Its geometry is
    // baked in the node's REST space (scale/offset/mat3 only, NOT the animated rotation) into its own
    // buffer, and drawn each frame with matrix = place * before * animRot(time), a step for each turning node from
    // the root down to it. Kept out of the static bake so the rest of the model stays a single static draw.
    struct AnimStep {
        Mat4 before = Mat4::identity();  // the first: T(-modelCenter) * worldOf(parent) * T(node.pos)
        std::vector<RsmRotKey> keys;     // keyframed quaternions (frame-sorted)
    };
    static Mat4 turnAt(const std::vector<AnimStep>& steps, i32 animLength, double time);
    struct AnimNode {
        bgfx::VertexBufferHandle vbh = BGFX_INVALID_HANDLE;
        bgfx::IndexBufferHandle ibh = BGFX_INVALID_HANDLE;
        std::vector<Batch> batches;
        std::vector<AnimStep> steps;  // never empty
        i32 animLength = 0;           // model animation length in frames (loop period)
    };
    struct RawBatch;
    struct PendingAnim;
    static Built buildModel(const Rsm& rsm, const std::string& file);
    static std::vector<std::string> modelFiles(const MapData& map);  // each model's file, parallel to map.rsmCache
    struct Model {
        bgfx::VertexBufferHandle vbh = BGFX_INVALID_HANDLE;
        bgfx::IndexBufferHandle ibh = BGFX_INVALID_HANDLE;
        std::vector<Batch> batches;
        std::vector<AnimNode> animNodes;  // rotating sub-parts drawn per-frame (usually empty)
        f32 radiusXZ = 0.0f;  // model-space horizontal bounding-circle radius (camera-occlude fade)
        f32 halfX = 0.0f, halfZ = 0.0f;  // model-space half extents on X/Z (the seam test's length/width)
        Vec3 boundCenter{};   // model-space bounding sphere of the static geometry (frustum culling)
        f32 boundRadius = 0.0f;
        bool cullable = false;  // false when spinning parts reach outside the sphere
        bool leafy = false;  // a tree or a bush
        bool thick = false;  // a crown with inner leaves (Batch::inner)
        bool ok = false;
        // a fountain's water and its upper bowls': the triangles, the texture's batch, height and extent (model space)
        struct Water {
            bgfx::VertexBufferHandle vbh = BGFX_INVALID_HANDLE;
            u32 count = 0;
            usize batch = 0;
            f32 y = 0.0f, r = 0.0f;
        };
        Water water[3];  // kFountainLevels
    };
    // One RSW placement, composed once at load: world matrix + world-space bounding sphere.
    struct Placed {
        Mat4 place = Mat4::identity();
        Vec3 center{};
        f32 radius = 0.0f;
        f32 sxz = 1.0f;  // max |scale| on X/Z (camera-occlude capture radius)
        int mi = 0;      // index into models_
        usize obj = 0;   // index into map.placements (its .rsw entry)
        bool cull = false;
        mutable f32 shown = 1.0f;  // how opaque the last render() drew it
    };

    // The near walls and roofs really cut (Carved Walls, world/ReliefCut, S. 25.12: «обязательно в фоновых потоках»): what
    // load() baked is kept, a worker cuts one model at a time as the player comes near, render() draws the result
    // instead of the plain mesh within 30 cells; the shader brings it in and out without a jump.
    struct CutMesh {
        std::vector<ClothVertex> verts;
        std::vector<u32> indices;
        std::vector<std::pair<u32, u32>> runs;  // parallel to Model::batches
        bool ok = false;
    };
    struct CutSource {
        CutMesh mesh;
        std::vector<std::string> tex;  // one a run; empty = left alone (glass, leaves)
        f32 down = 1.0f;
        bool plant = false;  // its wood: may lie on one texture with the leaves
    };
    struct Cut {
        enum class State : u8 { None, Working, Ready, Never } state = State::None;
        std::shared_ptr<const CutSource> source;
        bgfx::VertexBufferHandle vbh = BGFX_INVALID_HANDLE;
        bgfx::IndexBufferHandle ibh = BGFX_INVALID_HANDLE;
        std::vector<std::pair<u32, u32>> runs;
        u32 triangles = 0;
        double born = -1.0;    // when it was drawn first: it comes in over half a second
        double wanted = -1e9;  // when the player was last near one
        f32 near2 = 1e30f;     // the nearest one's distance squared, this frame
        u32 around = 0;        // how many stand near, this frame
        f32 amount = 0.0f;     // 0..1, this frame
        f32 upTo = kCutFar;    // how near the player it is cut: a bridge twice as far
        f32 shader() const { return upTo > kCutFar ? -2.0f - amount : -amount; }  // u_lightDir.w (sway.sh cutIn)
    };
    struct CutJob {
        std::atomic<bool> done{false}, stop{false};
        usize model = 0;
        CutMesh out;
        double ms = 0.0;
    };
    struct CutHeight {
        u32 w = 0, h = 0;
        std::vector<u8> up;  // empty = leave this texture's faces alone
        bool cutout = false;  // a fence, leaves: left alone but on a plant's wood
    };
    using CutHeights = std::unordered_map<std::string, CutHeight>;  // the worker's height maps, by texture
    const Vfs* cutVfs_ = nullptr;
    mutable std::vector<Cut> cuts_;  // parallel to models_
    mutable std::shared_ptr<CutJob> cutJob_;
    std::shared_ptr<CutHeights> cutHeights_;  // only the one running job touches it
    mutable std::vector<std::vector<Mat4>> instCut_;
    mutable std::vector<u32> instCutUsed_;
    mutable u32 cutLogged_ = 0;
    void pumpCuts(double time, const Vec3& player) const;  // once a frame: takes a finished one, starts the next, frees old ones
    void freeCuts();
    static void cutWork(const Vfs& vfs, const CutSource& src, CutHeights& heights, CutJob& job);
    std::vector<Model> models_;                  // parallel to map.rsmCache
    std::vector<Placed> placed_;                 // drawable placements in RSW order
    std::vector<bgfx::TextureHandle> textures_;  // owned; deduplicated per name (placeholders, the odd unshared one)
    std::vector<bgfx::TextureHandle> sharedRefs_;  // held in shared_tex (one hold each), released on destroy
    // Low video memory (MapPrep::half): the textures held at half size, by name -> the handle the batches use now
    std::unordered_map<std::string, bgfx::TextureHandle> halfTex_;
    // every texture by name -> the handle its batches use now (the lazy x2 replaces that one)
    std::unordered_map<std::string, bgfx::TextureHandle> texByName_;
    std::unordered_set<std::string> texUp_;  // names whose x2 is in
    struct UpTex {
        std::string name;
        texcache::Entry e;
    };
    std::vector<UpTex> upWaiting_;  // x2 results waiting for their texture's own upload to finish first
    bool half_ = false;
    std::future<std::shared_ptr<ModelTexPrep>> upgradeFut_;
    void dropTexture(bgfx::TextureHandle h);  // released when shared, else destroyed (and out of its list)
    // Relief maps, one hold in shared_tex per texture name (only while Normals is on): 'b' plain, 'B' of the x2. Let go
    // they stay resident like the textures they belong to, so a map entered again has them at once (S. 26.12).
    std::vector<bgfx::TextureHandle> normals_;
    void setNormal(const std::string& name, bgfx::TextureHandle h, bool up);  // takes over one hold of h
    bool normalsBuilt_ = false;
    // Relief maps are built in the background (S. 2026-11-30: 1.2 s of Prontera's 2.9 s load): buildNormals reads
    // the files and starts the work; pumpUploads takes the result when it is done and uploads it in portions,
    // pointing each batch at its map. Until then a batch draws with the flat normal.
    struct NrmReady {
        std::string name;
        u16 w = 0, h = 0;
        bool mips = false;
        u8 fmt = 0;            // bc::Format of data (a derived relief map: BC on the fly like the ground's)
        std::vector<u8> data;  // RGBA or the mip chain; empty = no relief for this texture
        bool up = false;       // made of the lazy x2: takes the plain one's place, never the other way round
    };
    std::future<std::vector<NrmReady>> nrmFuture_;
    std::shared_ptr<std::atomic<bool>> nrmStop_;  // tells its threads to stop
    std::vector<NrmReady> pendingNrm_;
    std::unordered_set<std::string> nrmUp_;  // textures whose relief is the one of their x2
    NrmReady nrmNow_;  // as texNow_
    TexStream nrmNowUp_;
    bgfx::ProgramHandle program_ = BGFX_INVALID_HANDLE;
    // Instanced draws (vs_model_inst): the opaque placements of one model in one draw per texture (S. 17.12)
    bgfx::ProgramHandle programInst_ = BGFX_INVALID_HANDLE;
    // The same two without the discard, for the solid batches; the plain ones where they are missing
    bgfx::ProgramHandle programSolid_ = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle programInstSolid_ = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle shadowProg_ = BGFX_INVALID_HANDLE, shadowProgInst_ = BGFX_INVALID_HANDLE;
    mutable std::vector<std::vector<Mat4>> treeMats_;  // renderShadow's
    void bindLook(const Model& M, const Mat4* places, u32 count) const;
    bgfx::ProgramHandle programFor(const Batch& b, bool inst) const;
    mutable std::vector<std::vector<Mat4>> animScratch_;  // per model: those of them with turning or swinging parts
    mutable std::vector<u32> animUsed_;
    mutable std::vector<Mat4> animMats_;
    void flushTurning(u64 state, double time) const;
    mutable std::vector<std::vector<Mat4>> instScratch_;  // per model: this frame's opaque placements
    mutable std::vector<u32> instUsed_;                   // the models with any (to clear them after)
    mutable std::vector<std::vector<Mat4>> instFar_;      // ... those past kNoReliefFar of the player (flat normal)
    mutable std::vector<u32> instFarUsed_;
    mutable std::vector<std::vector<Mat4>> instThin_;     // ... trees past kThickFar: without the crown's inner leaves
    mutable std::vector<u32> instThinUsed_;
    // This frame's see-through batches (glass, S. 20.12): drawn after everything opaque, farthest first.
    struct Glass {
        Mat4 m;
        const Batch* b = nullptr;
        bgfx::VertexBufferHandle vbh = BGFX_INVALID_HANDLE;
        bgfx::IndexBufferHandle ibh = BGFX_INVALID_HANDLE;
        f32 fade = 1.0f;
        f32 d2 = 0.0f;  // squared distance to the camera
        bool relief = true;
    };
    mutable std::vector<Glass> glass_;
    // This frame's walls with windows that burn (renderWindows): the draws of render() again, transform for transform.
    struct WindowDraw {
        const Batch* b = nullptr;
        bgfx::VertexBufferHandle vbh = BGFX_INVALID_HANDLE;
        bgfx::IndexBufferHandle ibh = BGFX_INVALID_HANDLE;
        u32 first = 0, count = 0;      // indices
        usize place = 0, places = 0;   // of windowMats_; more than one = drawn instanced
        f32 fade = 1.0f, sway = 0.0f;  // sway = u_lightDir.w
        bool relief = true;
    };
    mutable std::vector<WindowDraw> windows_;
    mutable std::vector<Mat4> windowMats_;
    std::vector<std::string> winNames_;            // the map's textures with windows
    std::vector<bgfx::TextureHandle> winTex_;      // parallel; made as the night comes, a few a frame
    bool winNight_ = false;
    std::vector<TownLamp> townLamps_;
    void windowDraw(const Batch& b, bgfx::VertexBufferHandle vbh, bgfx::IndexBufferHandle ibh, std::pair<u32, u32> run,
                    const Mat4* places, usize count, f32 fade, f32 sway, bool relief) const;
    void freeWindows();
    bgfx::ProgramHandle winProg_ = BGFX_INVALID_HANDLE, winProgInst_ = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle winSampler_ = BGFX_INVALID_HANDLE, winParams_ = BGFX_INVALID_HANDLE;
    // This frame's fading placements: drawn after everything opaque and the ground.
    struct SeeThrough {
        const Placed* p = nullptr;
        Mat4 place;
        f32 fade = 1.0f;
        bool noRelief = false;
        const Cut* cut = nullptr;
    };
    mutable std::vector<SeeThrough> seeThrough_;
    mutable Vec3 glassCam_{};      // this frame's camera (the glass order)
    mutable f32 reliefX_ = 0.0f, reliefZ_ = 0.0f;  // the player, for the shader: relief 50 cells round
    mutable bool glassDefer_ = false;  // flushInstanced leaves the glass to render() (not in the water mirror)
    void markTranslucent(const std::string& name);
    void flushNearFirst(u64 state, const Vec3& cam) const;
    void flushInstanced(bgfx::ViewId view, u64 state, bool relief, std::vector<std::vector<Mat4>>& scratch,
                        std::vector<u32>& used, bool cut = false, bool thin = false) const;
    bgfx::UniformHandle sampler_ = BGFX_INVALID_HANDLE;
    // the fountains' mirror: the water's program and its uniforms (only on a map that has one)
    bgfx::ProgramHandle pondProgram_ = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle pondRefl_ = BGFX_INVALID_HANDLE, pondFade_ = BGFX_INVALID_HANDLE, pondParams_ = BGFX_INVALID_HANDLE,
                        pondSky_ = BGFX_INVALID_HANDLE, pondRipple_ = BGFX_INVALID_HANDLE, pondFoam_ = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle fade_ = BGFX_INVALID_HANDLE;  // u_fade.x: per-draw alpha (camera-occlude fade)
    bgfx::TextureHandle white_ = BGFX_INVALID_HANDLE;
    // Normal mapping (#107): a second sampler + the RSW-sun lighting uniforms.
    bgfx::UniformHandle nrmSampler_ = BGFX_INVALID_HANDLE;   // s_nrm
    bgfx::UniformHandle nrmParams_ = BGFX_INVALID_HANDLE;    // u_nrmParams: x=has-map, y=strength
    bgfx::UniformHandle lightDir_ = BGFX_INVALID_HANDLE;     // u_lightDir.xyz
    bgfx::UniformHandle lightColor_ = BGFX_INVALID_HANDLE;   // u_lightColor.rgb
    bgfx::UniformHandle ambient_ = BGFX_INVALID_HANDLE;      // u_ambient.rgb
    bgfx::TextureHandle flatNrm_ = BGFX_INVALID_HANDLE;      // 1x1 (128,128,255) = flat normal
    mutable f32 lightDirV_[4] = {0.0f, 1.0f, 0.0f, 0.0f};            // computed from RSW lat/long; w = the flags' wind
    f32 lightColorV_[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    f32 ambientV_[4] = {0.4f, 0.4f, 0.4f, 1.0f};
    bool ready_ = false;
};

} // namespace uaro
