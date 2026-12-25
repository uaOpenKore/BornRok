#pragma once
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "formats/Gat.hpp"
#include "formats/Gnd.hpp"
#include "formats/Image.hpp"
#include "formats/Rsm.hpp"
#include "formats/Rsw.hpp"
#include "world/GroundMesh.hpp"

namespace uaro {

// Everything needed to render one map, loaded from the VFS: the world definition,
// ground geometry + textures, and the placed models (deduplicated by filename).
// CPU-side only — GPU upload happens in the renderer (v3+).
struct MapData {
    std::string name;
    Rsw rsw;
    Gnd gnd;
    std::optional<Gat> gat;
    GroundMesh ground;
    // Seamless warps (PC): the rim cells by the edge (world/NeighborGround gnd_rim) and the ground's cells as loaded
    // (healed) -- each new set of neighbours blends the rim from these (blend_seam). Empty when the feature is off.
    std::vector<u8> rim;
    std::vector<GndCube> cubesLoaded;
    std::shared_ptr<const std::vector<u8>> rocky;  // GroundMesh::rockyCorners, null = Rocky Cliffs off
    usize surfacesLoaded = 0;  // the GND's own surfaces; the seams append unlit copies past them
    // The ground as loaded (healed), shared with the seam worker: it copies it there instead of the game thread copying
    // every map's ground on each placing (S. 17.12 log: «seams start» 64-114 ms a frame). Never changed after the load.
    std::shared_ptr<const Gnd> gndLoaded;

    // Decoded GND textures, parallel to gnd.textures() (nullopt if missing/undecodable).
    std::vector<std::optional<Image>> textures;

    // Unique loaded models, and the placements that reference them by index (-1 = failed).
    std::vector<Rsm> rsmCache;
    std::vector<std::pair<RswModel, int>> placements;

    usize texturesLoaded() const {
        usize n = 0;
        for (const auto& t : textures)
            if (t && t->valid()) ++n;
        return n;
    }
    usize placementsResolved() const {
        usize n = 0;
        for (const auto& p : placements)
            if (p.second >= 0) ++n;
        return n;
    }
};

} // namespace uaro
