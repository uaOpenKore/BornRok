$input v_texcoord0, v_color0, v_wpos

#include <bgfx_shader.sh>

// fs_sprite3d for the grass, with the sun's live shadows on it.
SAMPLER2D(s_tex, 0);
#define LOOK_STAGE 1
#include "look.sh"

uniform vec4 u_spriteFade;

void main()
{
    vec4 t = texture2D(s_tex, v_texcoord0);
    if (t.a < 0.5)
        discard;
    vec3 rgb = t.rgb * v_color0.rgb;
#if HAS_LOOK
    if (u_sunShadow[3].x > 0.0)
        rgb *= 1.0 - 0.4 * u_sunShadow[3].x * sunShadow(v_wpos);
#endif
    gl_FragColor = vec4(rgb, u_spriteFade.x * v_color0.a);
}
