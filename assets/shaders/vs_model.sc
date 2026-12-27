$input a_position, a_texcoord0, a_color0, a_normal, a_tangent
$output v_texcoord0, v_color0, v_wnormal, v_wtangent, v_wpos

#include <bgfx_shader.sh>
#include "sway.sh"

uniform vec4 u_lightDir;  // w = the seconds of the flags' wind, 0 = still, < 0 = a cut relief (sway.sh)
uniform vec4 u_fade;      // zw = the player's x and z

void main()
{
    // World-space normal/tangent for normal mapping (#107). w=0 drops the translation; assumes
    // near-uniform scale in the node transform, which RSM models use.
    vec3 n = mul(u_model[0], vec4(a_normal, 0.0)).xyz;
    vec3 p = mul(u_model[0], vec4(a_position, 1.0)).xyz;
    vec3 rest = p;
    swayCloth(a_color0, u_lightDir.w, u_model[0], p, n);
    cutIn(a_color0, u_lightDir.w, u_fade.zw, u_model[0], p);
    // What does not sway keeps the one-step transform, bit for bit the classic one.
    gl_Position = mul(u_modelViewProj, vec4(a_position, 1.0)) + mul(u_viewProj, vec4(p - rest, 0.0));
    v_texcoord0 = a_texcoord0;
    v_color0 = vec4_splat(plantLight(a_color0, u_lightDir.w));
    v_wnormal = n;
    v_wtangent = mul(u_model[0], vec4(a_tangent, 0.0)).xyz;
    if (spins(a_color0, u_lightDir.w, u_model[0])) v_wtangent = spun(v_wtangent, u_lightDir.w, u_model[0]);
    v_wpos = p;
}
