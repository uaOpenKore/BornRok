$input v_texcoord0, v_color0

#include <bgfx_shader.sh>
#include "sprite_dye.sh"

SAMPLER2D(s_tex, 0);
SAMPLER2D(s_nrm, 1);  // per-frame normal map of the sprite's volume and folds (spriteRelief)

// x = sprite alpha (corpse dissolve), yzw = the element mark's colour: same contract as fs_sprite3d.
uniform vec4 u_spriteFade;
// xyz = the map's sun direction transformed into BILLBOARD (tangent) space — x along the
// quad's right, y along its up, z toward the camera; w = relief strength (0 = byte-identical
// to fs_sprite3d, ~0.35 = subtle emboss). Uniform, not a varying, so this pair shares
// vs_sprite3d's varyings exactly (no DX11 link trap).
uniform vec4 u_spriteLight;
// The lamps and torches near the figure (world/PointLights.hpp), red, green, blue: xyz = from where, in billboard
// space, times strength; w = the even part.
uniform vec4 u_spritePoint[3];
// The bright edge towards the sun (S. 30.12): x = strength (0 = off), yz = one of the sprite's own pixels that way.
uniform vec4 u_spriteRim;

float rimInside(vec2 _uv)
{
    vec2 in1 = step(vec2_splat(0.0), _uv) * step(_uv, vec2_splat(1.0));  // past the picture there is nothing
    return texture2DLod(s_tex, _uv, 0.0).a * in1.x * in1.y;
}

void main()
{
    vec4 t = texture2D(s_tex, v_texcoord0);
    if (t.a < 0.5)
        discard;
    t.rgb = dyed(t.rgb, u_spriteFade.yzw);
    // Tangent-space normal from the luminance bump; N.z points at the camera. The quad "up"
    // in the normal map is texture -v, hence the y flip.
    vec3 n = texture2D(s_nrm, v_texcoord0).xyz * 2.0 - 1.0;
    n.y = -n.y;
    n.xy *= 1.0 + 0.5 * u_spriteLight.w;
    n = normalize(n);
    float ndl = max(dot(n, u_spriteLight.xyz), 0.0);
    // A level place keeps its brightness, the shaded side and the outline turn dark (S. 26.12 «у мобов объём слабоват»);
    // blended by strength so 0 stays identity.
    float lit = mix(1.0, (0.47 + 0.97 * ndl) * (0.75 + 0.25 * n.z), u_spriteLight.w);
    vec3 lamps = max(vec3(dot(n, u_spritePoint[0].xyz) + u_spritePoint[0].w,
                          dot(n, u_spritePoint[1].xyz) + u_spritePoint[1].w,
                          dot(n, u_spritePoint[2].xyz) + u_spritePoint[2].w), vec3_splat(0.0));
    vec3 rgb = t.rgb * (v_color0.rgb * lit + lamps);
    if (u_spriteRim.x > 0.0)
    {
        float edge = 1.0 - 0.6 * rimInside(v_texcoord0 + u_spriteRim.yz) - 0.4 * rimInside(v_texcoord0 + 2.0 * u_spriteRim.yz);
        rgb += max(vec3(1.0, 0.95, 0.85) * v_color0.rgb - rgb, vec3_splat(0.0)) * (clamp(edge, 0.0, 1.0) * u_spriteRim.x);
    }
    gl_FragColor = vec4(rgb, u_spriteFade.x * v_color0.a);
}
