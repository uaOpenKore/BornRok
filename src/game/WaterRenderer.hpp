#pragma once
#include <bgfx/bgfx.h>

#include <array>
#include <memory>
#include <vector>

#include "core/Types.hpp"
#include "formats/Gnd.hpp"
#include "formats/Image.hpp"
#include "core/math/Math.hpp"

namespace uaro {

class Application;
struct MapData;

// Per-frame water reflection inputs (#water), filled by GameScene from RenderDevice. mode 0 = off
// (classic water), 1 = light (sky tint only), 2 = ssr / 3 = planar (sample reflectTex rendered from
// the mirror camera). For modes 2/3 MapRenderer re-renders the terrain into the reflection view with
// `mirror`+`proj`; WaterRenderer samples reflectTex. Default = off, so the old call sites are unchanged.
struct ReflectionParams {
    int mode = 0;
    bgfx::ViewId view = 4;  // == RenderDevice::kReflectView (kept raw to avoid a render/ include here)
    Mat4 mirror;            // mirror-camera view matrix (reflected across the water plane)
    Mat4 proj;              // projection (same as the main camera)
    bgfx::TextureHandle reflectTex = BGFX_INVALID_HANDLE;
    bool reflectReady = false;  // reflectTex has been rendered into: the water may sample it (RenderDevice::reflectSampleable)
    int flipY = 0;              // 1 => flip the reflection UV's Y (render-target origin)
    float sky[3] = {0.45f, 0.58f, 0.78f};  // sky/ambient reflection colour (Light tier)
    float reflectivity = 0.5f;  // 0 = water only, 1 = full reflection
    float ripple = 0.02f;       // reflection UV distortion amount
    float alpha = 0.5f;         // water surface opacity for reflective modes (0 = invisible, 1 = opaque)
};

// Renders a map's animated water surface: one translucent plane at the RSW water
// level spanning the map, textured with the cycling data/texture/<워터>/water<type>NN.jpg
// frames. Drawn with the model vertex shader + the sprite-fade fragment shader (which
// gives the constant translucency), depth-tested against the already-drawn terrain so
// the water only shows where the ground dips below the water level (canals, ponds,
// flooded dungeon floors). Owned by MapRenderer, rendered after the ground and models.
class Vfs;
class WaterRenderer {
public:
    // The 32 animation frames read + decoded off the game thread (seamless warps' background prepare); none when
    // the map has no water level. load() takes them instead of decoding on the game thread (S. log 15.12: 253 ms).
    static std::vector<Image> decodeFrames(const Vfs& vfs, const MapData& map);
    struct Mesh;
    // The surface's vertices and indices (CPU), made on the preparing thread; load() makes them itself without.
    static std::shared_ptr<Mesh> buildMesh(const MapData& map);
    bool load(Application& app, const MapData& map, std::vector<Image>* frames = nullptr, std::shared_ptr<Mesh> mesh = nullptr);
    void destroy();
    u64 cpuBytes() const;  // RAM it holds (frames waiting for upload, the cell table)
    bool ready() const { return ready_; }
    // The decoded frames load() left for later, uploaded within `budgetBytes` (the budget is spent).
    void pumpFrames(u64& budgetBytes);
    // The ground's cells changed (seamless warps' seams): the water of a cell that went (no top) is left out.
    void reshape(const Gnd& gnd);

    // Submits the water quad on view 0 with the animation frame chosen from `time`. `refl` selects the
    // reflection mode + supplies the reflection texture (modes 2/3); default = off (classic look).
    // offset: a neighbour map's water (seamless warps), moved into the current map's world.
    // edgeBlock: the sides (1 world z low, 2 z high, 4 world x high, 8 world x low) with another map beside them,
    // whose strips to the horizon are left out (S. 15.12: a neighbour's sea strip flooded the current map).
    void render(double time, const ReflectionParams& refl = {}, const float* offset = nullptr, u8 edgeBlock = 0) const;
    // Seamless warps (S. 16.12: «у соседа вода у края пусть тайлится вертикальной стеной на краю, нужно свести воду
    // соседей с водой текущей карты»): a vertical sheet of water on the `mask` sides' edges, by the columns whose
    // water reaches the edge, from this map's water plane dy up (or down) to the current map's. mask 0 / dy ~0: none.
    void setWall(u8 mask, float dy);
    // The current map's strips to the horizon stop where another map's ground lies (S. 16.12: «из текущей локации
    // вода должна протягиваться на 300 клеток»; a whole side used to go for any neighbour on it): rects x0,z0,x1,z1
    // in this map's world units. Rebuilt only when they change.
    void setStripBlocks(const std::vector<std::array<float, 4>>& rects);

private:
    bgfx::ProgramHandle program_ = BGFX_INVALID_HANDLE;  // vs_water + fs_water (or sprite3d fallback)
    bool newShader_ = false;  // true if the dedicated water program loaded (reflections available)
    bgfx::UniformHandle sampler_ = BGFX_INVALID_HANDLE;   // s_tex (slot 0)
    bgfx::UniformHandle reflSampler_ = BGFX_INVALID_HANDLE;  // s_refl (slot 1, reflection colour)
    bgfx::UniformHandle fade_ = BGFX_INVALID_HANDLE;      // u_spriteFade (.x = alpha)
    bgfx::UniformHandle bias_ = BGFX_INVALID_HANDLE;      // u_spriteBias (sprite3d fallback only, kept 0)
    bgfx::UniformHandle reflParams_ = BGFX_INVALID_HANDLE;  // u_waterRefl (mode, reflectivity, flipY, ripple)
    bgfx::UniformHandle sky_ = BGFX_INVALID_HANDLE;        // u_waterSky (rgb sky/ambient reflection colour)
    bgfx::UniformHandle rippleAnim_ = BGFX_INVALID_HANDLE; // u_waterRipple (x amount, y time) (#waterripples)
    bgfx::UniformHandle sunUniform_ = BGFX_INVALID_HANDLE;   // u_waterSun (xyz towards the sun, w its strength)
    bgfx::UniformHandle foamUniform_ = BGFX_INVALID_HANDLE;  // u_waterFoam (rgb, w = 1 shore + foam + glints)
    std::array<float, 4> sun_{};
    std::array<float, 3> foam_{};
    bgfx::VertexBufferHandle vbh_ = BGFX_INVALID_HANDLE;
    bgfx::IndexBufferHandle ibh_ = BGFX_INVALID_HANDLE;
    std::vector<bgfx::TextureHandle> frames_;  // 32 animated water textures
    std::vector<Image> pending_;               // decoded frames still to upload (pumpFrames)
    struct Strip { u8 mask; u32 start, count; };
    std::vector<Strip> strips_;                // the strips to the horizon, by side (index ranges after the cells)
    u32 cellIdx_ = 0;                          // indices of the water cells themselves (from 0)
    std::vector<u32> quadCell_;                // each water quad's cell (load order)
    std::vector<u32> idx0_;                    // the indices as loaded (all cells, then the strips)
    std::vector<Strip> strips0_;
    u32 cellIdx0_ = 0;
    struct StripDef { float cx0, cx1, cz0, cz1; u8 dir; };  // cell space (x unmirrored), dir = the side bits
    std::vector<StripDef> stripDefs_;
    std::vector<std::array<float, 4>> stripBlocks_;
    bool stripsBuilt_ = false;
    bgfx::VertexBufferHandle stripVbh_ = BGFX_INVALID_HANDLE;
    u32 stripVerts_ = 0;
    std::array<std::vector<u32>, 4> edgeCells_;  // per side (1, 2, 4, 8): the cells along it with water by the edge
    u32 w_ = 0, h_ = 0;
    std::vector<u8> wet_;                        // cells with water now (reshape drops the ones cut away)
    bool wallDirty_ = false;                     // the cut changed: the wall moves with it
    float waterY_ = 0.0f;                        // the plane's local height
    bgfx::VertexBufferHandle wallVbh_ = BGFX_INVALID_HANDLE;
    u32 wallVerts_ = 0;
    u8 wallMask_ = 0;
    float wallDy_ = 0.0f;
    int animSpeed_ = 3;
    int type_ = 0;                              // RSW water type (the shared frames' key)                         // RSW water anim speed (frame pacing)
    bool ready_ = false;

public:
    struct Mesh {
        std::vector<u8> vb;  // empty = no water on this map
        std::vector<u32> idx, quadCell;
        std::vector<Strip> strips;
        std::vector<StripDef> stripDefs;
        std::array<std::vector<u32>, 4> edgeCells;
        std::vector<u8> wet;
        u32 cellIdx = 0, edgeStrips = 0, w = 0, h = 0;
        float waterY = 0.0f;
    };
};

} // namespace uaro
