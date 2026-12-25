$input a_position, a_texcoord0, a_color0, a_normal, a_tangent, i_data0, i_data1, i_data2, i_data3
$output v_texcoord0, v_color0, v_wnormal, v_wtangent, v_wpos

#include <bgfx_shader.sh>

// vs_model drawn instanced (S. 17.12: ~10 000 draws with the neighbours beside, GPU 20-30 ms): one draw per model and
// texture with every placement of that model; i_data0..3 = the placement's world matrix (columns, as setTransform).
void main()
{
    mat4 model = mtxFromCols(i_data0, i_data1, i_data2, i_data3);
    vec4 worldPos = mul(model, vec4(a_position, 1.0));
    gl_Position = mul(u_viewProj, worldPos);
    v_texcoord0 = a_texcoord0;
    v_color0 = a_color0;
    v_wnormal  = mul(model, vec4(a_normal,  0.0)).xyz;
    v_wtangent = mul(model, vec4(a_tangent, 0.0)).xyz;
    v_wpos = worldPos.xyz;
}
