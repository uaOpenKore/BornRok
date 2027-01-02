#pragma once
#include <span>
#include <string>

#include "core/Types.hpp"
#include "core/math/Math.hpp"

namespace uaro {

// Where a street lamp's light is (S. 2027-01-01: at night the towns' lamps shine like the dungeons' torches; the maps give
// them no light of their own). In the model's units round the middle of its foot, y down (up = negative), as
// ModelRenderer lays a model; r = the glass's half size.
struct LampHead {
    f32 x = 0, y = 0, z = 0, r = 0;
};
std::span<const LampHead> lampHeads(const std::string& model);  // none = no lamp; a house gives the lamps on its walls

// Rachel's and Veins' turning crystals, Geffen's white ones, the Lighthalzen jeweller's: they shine all the time, by day too (S. 2027-01-01).
struct CrystalHeads {
    std::span<const LampHead> heads;
    Vec3 colour;
};
CrystalHeads crystalHeads(const std::string& model);

}  // namespace uaro
