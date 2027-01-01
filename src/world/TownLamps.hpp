#pragma once
#include <span>
#include <string>

#include "core/Types.hpp"

namespace uaro {

// Where a street lamp's light is (S. 2027-01-01: at night the towns' lamps shine like the dungeons' torches; the maps give
// them no light of their own). In the model's units round the middle of its foot, y down (up = negative), as
// ModelRenderer lays a model; r = the glass's half size.
struct LampHead {
    f32 x = 0, y = 0, z = 0, r = 0;
};
std::span<const LampHead> lampHeads(std::string model);  // none = not a lamp

}  // namespace uaro
