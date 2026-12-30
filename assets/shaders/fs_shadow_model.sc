$input v_texcoord0, v_color0, v_wnormal, v_wtangent, v_wpos

#include <bgfx_shader.sh>

// A tree in the sun's shadow map (fs_shadow for vs_model and vs_model_inst: the inputs must be the same on D3D11).
SAMPLER2D(s_tex, 0);

void main()
{
    if (texture2D(s_tex, v_texcoord0).a < 0.5)
        discard;
    gl_FragColor = vec4_splat(0.0);
}
