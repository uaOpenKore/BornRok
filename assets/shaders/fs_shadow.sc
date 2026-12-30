$input v_texcoord0, v_color0

#include <bgfx_shader.sh>

// A figure in the sun's shadow map: its cut-out alone, only the depth is kept (render/SceneLook.hpp).
SAMPLER2D(s_tex, 0);

void main()
{
    if (texture2D(s_tex, v_texcoord0).a < 0.5)
        discard;
    gl_FragColor = vec4_splat(0.0);
}
