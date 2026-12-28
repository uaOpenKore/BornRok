#pragma once
#include <vector>

#include "core/Types.hpp"
#include "formats/Gat.hpp"
#include "formats/Gnd.hpp"
#include "formats/Rsw.hpp"

namespace uaro {

// Settings -> Video -> Rocky Cliffs (S. 25.12): the steep ground cut finer and pushed in and out. Read at map load.
inline bool g_rockyCliffs = false;

// One ground vertex, ready to upload to a bgfx vertex buffer.
struct GroundVertex {
    f32 x, y, z;       // position
    f32 nx, ny, nz;    // normal, smoothed over the cells that share the corner (not on upright walls)
    f32 u, v;          // texture coords
    u32 color;         // 0xAABBGGRR (bgfx Color0)
};

// A contiguous run of indices that all use one texture (index into gnd.textures()).
struct GroundBatch {
    i16 textureId = -1;
    u32 indexStart = 0;
    u32 indexCount = 0;
    // Bounding sphere (mesh space) for frustum culling: a batch is one texture within one kChunk x kChunk block
    // of cells (S. 15.12: don't draw what the camera does not see), so the parts behind the camera are skipped.
    f32 cx = 0, cy = 0, cz = 0, radius = 1e30f;
};

// Triangle mesh built from a GND: top tiles plus front/right wall tiles. Vertices
// are interleaved; indices are grouped into per-texture batches so the renderer
// binds each texture once. Geometry only — texture pixels come from the BMPs named
// in gnd.textures(), uploaded by the renderer (v3+).
struct GroundMesh {
    std::vector<GroundVertex> vertices;
    std::vector<u32> indices;
    std::vector<GroundBatch> batches;

    // loaded: the cubes before the seams' cut (seamless warps). Given, every cell whose neighbour the cut dropped gets
    // a wall of its own ground texture down to the map's lowest ground (S. 16.12: «текстурами земли нужно также как и
    // водой закрывать края, а то горы пустые получаются»).
    // rocky: the corners a cliff may be pushed at (rockyCorners); none = the ground as the makers left it.
    // floating: islands in the sky (floating_map): no walls of ours from their edges down to the lowest ground.
    static GroundMesh build(const Gnd& gnd, const std::vector<GndCube>* loaded = nullptr,
                            const std::vector<u8>* rocky = nullptr, bool floating = false);

    // Which corners of the grid, (width + 1) x (height + 1), may leave their place: not those of a cell one can walk on,
    // nor by the water line (the shore is worked out from the GND), nor the map's edge (another map may join there), nor
    // under a model (a tree on a slope would hang in the air). No GAT that fits = empty, the ground stays as it is.
    static std::vector<u8> rockyCorners(const Gnd& gnd, const Gat* gat, f32 waterLevel,
                                        const std::vector<RswModel>& models);

    // Build the per-pixel lightmap image for a map: a (width*lmW) x (height*lmH) RGBA
    // texture, each ground cell's lmW*lmH (usually 8x8) lightmap tile placed at its map
    // position, so the ground shader can sample it continuously (smooth shadows, no
    // per-tile banding). RGB = the cell's coloured light (torches/lamps), A = the baked
    // brightness/shadow. Cells with no lightmap get neutral (A=255, RGB=0). The ground
    // vertex shader derives the lightmap UV from the world XZ, so no vertex attribute is
    // needed. outW/outH receive the texture size (0 if the map has no lightmap data).
    static std::vector<u8> buildLightmap(const Gnd& gnd, int& outW, int& outH);
};

} // namespace uaro
