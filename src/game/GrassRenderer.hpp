#pragma once
#include <bgfx/bgfx.h>

#include <atomic>
#include <memory>
#include <vector>

#include "core/Types.hpp"

namespace uaro {

struct Frustum;

class Application;
struct MapData;

// Scatters grass tufts on the ground cells whose top texture is "grassy" (green-dominant), the way
// roBrowser dresses fields (#grass). Each tuft is a cross of two world-vertical billboards textured
// with a procedural grass-blade sprite, alpha-cutout, tinted by nothing (the sprite is green). Height
// is a fraction of character height driven by the Normals level (g_grassHeightFrac); the on/off toggle
// is g_grassEnabled. Reuses the sprite3d shaders (no dedicated program). Owned by MapRenderer, drawn
// after the ground.
class Gnd;
struct GndCube;
class GrassRenderer {
public:
    struct Prepared;  // below: the CPU half of load()
    // hasWater: the map actually draws water (WaterRenderer built a surface) -> skip under-water cells.
    // When false the water level is meaningless, so the under-water skip is not applied.
    bool load(Application& app, const MapData& map, bool hasWater, Prepared* pre = nullptr);
    void destroy();
    u64 cpuBytes() const { return clumps_.capacity() * sizeof(Clump) + chunks_.capacity() * sizeof(Chunk); }
    bool ready() const { return ready_; }

    // Draws the grass on view 0. Rebuilds the mesh first if the height fraction changed; skips entirely
    // when g_grassEnabled is false. When LOD is on (g_lodRadius > 0) only the chunks within that radius
    // of the player (playerX/playerZ, world XZ) are drawn (#lod).
    // offset: a neighbour map's grass (seamless warps) moved into the current map's world; playerX/Z then in this
    // map's own coordinates (the LOD fade compares them with the local vertex positions).
    // fr: the camera frustum in this grass's own space -- chunks outside it are skipped (S. 15.12).
    void render(double time, float playerX, float playerZ, const float* offset = nullptr,
                const Frustum* fr = nullptr, float maxDist = 0.0f);  // maxDist > 0: chunks past it left out
    // The ground's heights changed (seamless warps' rim rebuilt): each tuft is set on it again and the mesh rebuilt on a
    // worker (10 ms a map on the game thread, S. 25.12); render() takes the result.
    void reground(const Gnd& gnd);

    struct Clump {
        float x, z, groundY;  // world position (X already mirrored) + ground height
        u32 abgr;             // per-tuft tint = the cell tile's mean colour
        u8 model;             // which of the 5 tuft variants in the atlas (0..4)
        u8 scale = 255;       // height share (edge of the field: tufts go down to nothing), /255
        bool gone = false;    // its cell has no top (seamless warps: under the other map's ground) -- not drawn
    };
    // A spatial block of tufts -> one index-buffer range, drawn only when within the LOD radius (#lod).
    struct Chunk {
        float cx, cz, radius;   // bounding circle (world XZ)
        float cy = 0.0f, halfY = 1e6f;  // vertical middle and half-extent (tips included), for the frustum
        u32 idxStart, idxCount; // range of tufts (instances)
    };
    // The CPU half of load() -- the tufts and their mesh -- made on a worker (seamless warps' background prepare,
    // S. 15.12: 107-270 ms of grass on the game thread when a neighbour came in); load() then only uploads.
    struct Prepared {
        std::vector<Clump> clumps;
        u32 grassyTex = 0;
        std::vector<u8> vb;
        std::vector<u32> idx;
        std::vector<Chunk> chunks;
        float frac = -1.0f;
        bool flowers = false;
        bool ok = false;
        bool none = false;  // worked out: no cell of this map grows grass (nothing to redo on the game thread)
    };
    static std::shared_ptr<Prepared> prepare(const MapData& map, bool hasWater);
    // reground() split for a worker (seamless warps' seams): a copy of the tufts now, set on the new ground and
    // meshed on the worker, then adopt() uploads (S. 15.12: 53-111 ms of seams on the game thread).
    std::shared_ptr<Prepared> snapshot() const;  // null: no grass
    static void regroundPrepared(Prepared& p, const Gnd& gnd);
    void adopt(Prepared& p);

private:
    void buildMesh(float heightFrac);  // (re)upload the cross-quad mesh at the given height fraction
    static void regroundClumps(std::vector<Clump>& clumps, int W, int H, const std::vector<GndCube>& cubes);
    static bool prepareClumps(const MapData& map, bool hasWater, std::vector<Clump>& clumps, u32& grassyTex);
    static void meshOf(const std::vector<Clump>& clumps, float heightFrac, bool flowers, std::vector<u8>& vb,
                       std::vector<u32>& idx, std::vector<Chunk>& chunks);
    void uploadMesh(std::vector<u8>&& vb, std::vector<u32>&& idx, std::vector<Chunk> chunks, float heightFrac,
                    bool flowers);

    bgfx::ProgramHandle program_ = BGFX_INVALID_HANDLE;  // vs_grass + fs_sprite3d
    bgfx::UniformHandle sampler_ = BGFX_INVALID_HANDLE;   // s_tex
    bgfx::UniformHandle fade_ = BGFX_INVALID_HANDLE;      // u_spriteFade (.x = 1)
    bgfx::UniformHandle bias_ = BGFX_INVALID_HANDLE;      // u_spriteBias (0)
    bgfx::UniformHandle wind_ = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle gfade_ = BGFX_INVALID_HANDLE;     // u_grassFade (xy player, z LOD radius, w band)      // u_wind (xy dir, z time, w amplitude)
    bgfx::TextureHandle grassTex_ = BGFX_INVALID_HANDLE;  // procedural grass-blade sprite
    bgfx::VertexBufferHandle vbh_ = BGFX_INVALID_HANDLE;    // the tufts' instance data (or CPU quads, no instancing)
    bgfx::VertexBufferHandle unitVb_ = BGFX_INVALID_HANDLE; // the unit tuft (instanced)
    bgfx::IndexBufferHandle unitIb_ = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle inst_ = BGFX_INVALID_HANDLE;        // u_grassInst (x half-width, y atlas cell width)
    bool instanced_ = false;
    float builtHw_ = 0.0f;
    bgfx::IndexBufferHandle ibh_ = BGFX_INVALID_HANDLE;
    std::vector<Clump> clumps_;  // generated at load (chunk-sorted); mesh rebuilt from these on a height change
    std::vector<Chunk> chunks_;  // index ranges for per-frame LOD-radius culling
    u32 quadCount_ = 0;          // tufts uploaded
    float builtHeight_ = -1.0f;  // height fraction the current VB was built at
    bool builtFlowers_ = false;  // whether the current VB was built with flower heads (#grassflowers)
    bool ready_ = false;
    struct Reground {  // held by the worker and by us: one replaced meanwhile just finishes
        std::atomic<bool> done{false};
        Prepared p;
    };
    std::shared_ptr<Reground> reground_;
};

} // namespace uaro
