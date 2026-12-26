$input a_position, a_texcoord0, i_data0, i_data1
$output v_texcoord0, v_color0

#include <bgfx_shader.sh>

// Instanced ground grass (S. 17.12: 32 bytes a tuft instead of 8 vertices + 12 indices, ~60 MB -> ~8 MB a map).
// The same picture as vs_grass: a_position is the unit tuft (x side -1/+1, y up 0/1, z quad 0 across X /
// 1, 2 = the other two), a_texcoord0 its UV in one atlas cell (v 1 at the root). Per tuft: i_data0 = world x, ground y,
// world z, height; i_data1 = atlas u0, base colour, top colour (24-bit 0xBBGGRR integers), LOD-edge turn 1..255.
uniform vec4 u_spriteBias;  // (kept for parity with vs_sprite3d; grass passes 0)
uniform vec4 u_wind;        // xy wind direction * strength over world XZ, z time, w sway amplitude (0 = off)
uniform vec4 u_grassFade;   // xy player world XZ, z LOD radius, w thinning band (0 = off)
uniform vec4 u_grassInst;   // x tuft half-width, y atlas cell width

vec3 unpackRgb(float c)
{
	float r = mod(c, 256.0);
	float g = mod(floor(c / 256.0), 256.0);
	float b = floor(c / 65536.0);
	return vec3(r, g, b) / 255.0;
}

void main()
{
	float side = a_position.x;
	float up = a_position.y;
	float across = a_position.z;
	vec3 pos = i_data0.xyz;
	// Each tuft turned its own way, its three sheets leaning apart, dark at the root and lit from the sun's side (S. 26.12
	// «траве добавить объём»); GrassRenderer::uploadMesh does the same where there is no instancing.
	float a = mod(i_data1.w * 2.399 + i_data0.x * 7.0 + i_data0.z * 11.0, 6.2832) + across * 2.0944;
	vec2 along = vec2(cos(a), sin(a));
	vec2 lean = vec2(-along.y, along.x);
	pos.xz += along * (side * u_grassInst.x) + lean * ((up * 0.5 + 0.05) * i_data0.w);
	pos.y += up * i_data0.w;
	float light = up > 0.5 ? 1.6 + 0.3 * dot(lean, vec2(0.7071, 0.7071)) : 0.78;
	// sway: the tip bends the most (up*up keeps the base planted)
	float phase = pos.x * 0.35 + pos.z * 0.22;
	float wave = sin(u_wind.z * 1.7 + phase) * 0.6 + sin(u_wind.z * 2.7 + phase * 1.7) * 0.4;
	float s = up * up * u_wind.w * wave;
	pos.x += u_wind.x * s;
	pos.z += u_wind.y * s;
	vec4 p = mul(u_modelViewProj, vec4(pos, 1.0));
	p.z -= u_spriteBias.x * p.w;
	if (u_grassFade.w > 0.0)
	{
		float d = length(i_data0.xz - u_grassFade.xy);
		float keep = clamp((u_grassFade.z - d) / u_grassFade.w, 0.0, 1.0);  // 1 inside, 0 at the radius
		if (i_data1.w / 255.0 > keep)
			p = vec4(2.0, 2.0, 2.0, 1.0);  // past its turn: off-screen, nothing drawn
	}
	gl_Position = p;
	v_texcoord0 = vec2(i_data1.x + a_texcoord0.x * u_grassInst.y, a_texcoord0.y);
	vec3 col = unpackRgb(up > 0.5 ? i_data1.z : i_data1.y) * light;
	v_color0 = vec4(col / max(1.0, max(col.r, max(col.g, col.b))), 1.0);  // a flower keeps its hue
}
