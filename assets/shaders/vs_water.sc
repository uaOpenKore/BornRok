$input a_position, a_texcoord0, a_color0
$output v_texcoord0, v_color0, v_wpos

#include <bgfx_shader.sh>

// Water surface vertex shader (reflections, #water). Same MVP transform as vs_sprite3d but
// WITHOUT the per-layer depth bias (the water plane is flat, one layer). The reflection lookup
// in fs_water uses gl_FragCoord / u_viewRect, so no screen-position varying is needed here --
// keeping the varying set identical to what fs_water reads avoids the DX11 link trap where a
// varying the FS ignores fails to link.
// a_texcoord0: xy = the texture, z = depth of the water, w = steepness of the ground (WaterShore.hpp); a_color0 = the
// distances to the cell's four sides, 1 where there is no wall.
void main()
{
	gl_Position = mul(u_modelViewProj, vec4(a_position, 1.0));
	v_texcoord0 = a_texcoord0;
	v_color0 = a_color0;
	v_wpos = mul(u_model[0], vec4(a_position, 1.0)).xyz;
}
