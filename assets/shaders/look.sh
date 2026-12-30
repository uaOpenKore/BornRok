// The sun's live shadows (render/SceneLook.hpp, S. 30.12) for the ground, the models and the grass. LOOK_STAGE = the
// sampler's slot. Not on a phone's GLES nor on GLSL below 330: HAS_LOOK 0.
#if BGFX_SHADER_LANGUAGE_GLSL && BGFX_SHADER_LANGUAGE_GLSL < 330
#	define HAS_LOOK 0
#else
#	define HAS_LOOK 1

SAMPLER2D(s_shadow, LOOK_STAGE);
uniform vec4 u_sunShadow[4];  // 0..2 = world -> x, y of the shadow map and depth; 3: x = on (0 = no shadow here), y = size, z = bias

// How much of the sun is held back at a place, 0..1: nine texels weighted into a soft edge.
float sunShadow(vec3 _pos)
{
    vec4 w = vec4(_pos, 1.0);
    vec3 p = vec3(dot(u_sunShadow[0], w), dot(u_sunShadow[1], w), dot(u_sunShadow[2], w));
    vec2 off = abs(p.xy * 2.0 - 1.0);
    float inside = 1.0 - smoothstep(0.85, 0.98, max(off.x, off.y));  // it thins out towards the map's edge
    if (inside <= 0.0 || p.z <= 0.0 || p.z >= 1.0)
        return 0.0;
    float z = p.z - u_sunShadow[3].z;
    vec2 t = p.xy * u_sunShadow[3].y - 0.5;
    vec2 at = floor(t), f = t - at;
    float sum = 0.0;
    for (int j = -1; j <= 2; ++j)
        for (int i = -1; i <= 2; ++i)
        {
            vec2 d = clamp(vec2_splat(2.0) - abs(vec2(float(i), float(j)) - f), 0.0, 1.0);
            sum += d.x * d.y * step(texture2DLod(s_shadow, (at + vec2(float(i), float(j)) + 0.5) / u_sunShadow[3].y, 0.0).x, z);
        }
    return sum / 9.0 * inside;
}
#endif
