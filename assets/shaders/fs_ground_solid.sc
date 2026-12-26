$input v_texcoord0, v_color0, v_lightcoord, v_wnormal, v_wtangent, v_wpos

// fs_ground for a tile texture with no see-through texel, not for the water mirror (no below-water clip): without the
// discard the GPU rejects the ground behind a house before it shades it, as fs_model_solid does (S. 26.12).
#define GROUND_SOLID 1
#include "fs_ground.sh"
