$input v_texcoord0, v_color0, v_wnormal, v_wtangent, v_wpos

// fs_model for a texture with no see-through texel: without the discard the GPU tests and writes the depth before it
// shades, so a wall behind another costs nothing (S. 26.12: the models are the dearest part of a frame).
#define MODEL_SOLID 1
#include "fs_model.sh"
