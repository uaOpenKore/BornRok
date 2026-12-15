#pragma once
#include <optional>
#include <string>

#include "resource/Vfs.hpp"
#include "world/MapData.hpp"

namespace uaro {

// Loads and assembles all CPU-side data for a map from the VFS:
//   data/<name>.rsw -> GND/GAT -> ground mesh -> textures (data/texture/...) ->
//   models (data/model/...). Ties the whole asset pipeline together.
class MapLoader {
public:
    // healFiller: the makers' black filler at the map's edge healed to the nearest real ground before the mesh is
    // built (seamless warps draw neighbour maps beyond the edge; world/NeighborGround).
    static std::optional<MapData> load(Vfs& vfs, const std::string& mapName, bool healFiller = false);
};

} // namespace uaro
