// The body of fs_ground.sc and fs_ground_solid.sc (GROUND_SOLID 0 / 1).
#include <bgfx_shader.sh>

SAMPLER2D(s_tex, 0);
SAMPLER2D(s_lightmap, 1);
SAMPLER2D(s_nrm, 2);     // optional tangent-space normal map (only read when u_nrmParams.x > 0.5)

uniform vec4 u_ambient;   // rgb = RSW ambient light
uniform vec4 u_diffuse;   // rgb = RSW diffuse (sun) light
uniform vec4 u_fade;      // x = global ground opacity (1 = opaque; <1 in Camera Lock x-ray)
                          // zw = the player's x and z: the relief's own shade lies 50 cells round
uniform vec4 u_nrmParams; // x = 0 no normal map, else how far from the player relief and gloss reach, y = bump strength (#107), z = surface depth (world units), w = gloss
uniform vec4 u_lightDir;  // xyz = normalized direction TO the RSW sun (#107)
uniform vec4 u_clip;      // x = enable below-water clip (water reflection), y = water plane world Y (#water)

#include "relief.sh"
#define LOOK_STAGE 3
#include "look.sh"

void main()
{
    // Water-reflection clip (#water): when rendering the reflection pass, keep ONLY above-water ground
    // (world Y >= water level). Disabled (u_clip.x = 0) for the normal pass -> no effect there.
#if !GROUND_SOLID
    if (u_clip.x > 0.5 && v_wpos.y < u_clip.y)
        discard;
#endif
    // Cut out the magenta colour-key (the texture load set those texels to alpha 0): RO uses
    // #ff00ff as the transparent border of floating walkways/platforms (S.: "розовый в текстурах
    // должен быть прозрачным"). Test the TEXTURE alpha, not texel — the ground vertex colour can
    // carry a low alpha that must not gate the cutout.
    vec4 tex0 = texture2D(s_tex, v_texcoord0);
#if !GROUND_SOLID
    if (tex0.a < 0.5)
        discard;
#endif
    vec2 uv = v_texcoord0;
#if HAS_RELIEF
    // The derivatives are taken outside the branches (undefined inside them).
    vec2 uvx = dFdx(v_texcoord0), uvy = dFdy(v_texcoord0);
    vec3 px = dFdx(v_wpos), py = dFdy(v_wpos);
    vec3 V = normalize(mul(u_invView, vec4(0.0, 0.0, 0.0, 1.0)).xyz - v_wpos);
    vec3 plane = reliefPlane(px, py, v_wnormal);
    float deep = u_nrmParams.z * (abs(plane.y) < 0.4 ? 1.5 : 1.0);  // a town's walls as deep as its houses (S. 25.12)
    float around = 1.0 - smoothstep(u_nrmParams.x * 0.84, u_nrmParams.x, length(v_wpos.xz - u_fade.zw));  // a cell is half a unit
    deep *= around;
    if (u_nrmParams.x > 0.5 && deep > 0.001)
    {
        vec2 moved = uv + reliefShift(uv, uvx, uvy, px, py, plane, V, deep);
        vec4 m = texture2DGrad(s_tex, moved, uvx, uvy);
        if (m.a > 0.5)  // not over the edge of a cut-out
        {
            uv = moved;
            tex0 = m;
        }
    }
#endif
    vec4 texel = tex0 * v_color0;              // texture * per-tile GND vertex colour
    vec4 lm    = texture2D(s_lightmap, v_lightcoord);
#if HAS_LOOK
    // the live shadow, never darker on top of a shadow the map has already
    if (u_sunShadow[3].x > 0.0)
        lm.a = min(lm.a, 1.0 - 0.68 * u_sunShadow[3].x * sunShadow(v_wpos));
#endif

    // Ground lighting ported 1:1 from GRF Editor's map preview (gnd.vert/gnd.frag) — S.: "повтори
    // источник света вместо штатного". Directional N·L off the terrain normal with GRF Editor's
    // ambient/diffuse cross-mix `mult`, times the shadowmap alpha at FULL strength (no floor — the
    // pale 0.30 floor was what washed the shadows out; the baked a=0 "black dots" are already filled
    // in GroundMesh::buildLightmap, so no floor is needed), plus the coloured lightmap added on top.
    // A normal map (#107) perturbs N when present. u_lightDir = RSW sun direction (set every frame).
    vec3 N = normalize(v_wnormal);
    float shade = 1.0;
    if (u_nrmParams.x > 0.5)
    {
        vec3 T = normalize(v_wtangent);
        vec3 B = cross(N, T);
#if HAS_RELIEF
        reliefAxes(N, px, py, uvx, uvy, T, B);
#endif
        vec4 relief = texture2D(s_nrm, uv);
        vec3 nt = relief.xyz * 2.0 - 1.0;
        nt.xy *= u_nrmParams.y;                 // bump strength
        vec3 flatN = N;
        N = normalize(nt.x * T + nt.y * B + nt.z * N);
#if HAS_RELIEF
        // In the shadow of a house, and where the map's light is at its full, the sun shows no relief at all (S. 25.12
        // «не хватает объёма текстурам на земле»): the side of each stone towards the light is lighter, the other darker,
        // the seams deeper, and each throws a small shadow. Bounded, so that nothing turns black.
        if (deep > 0.001)
        {
            vec3 from = normalize(u_lightDir.xyz);
            if (dot(flatN, from) < 0.1)
                from = normalize(vec3(0.4, 0.8, 0.3));
            from = normalize(from - flatN * (0.5 * dot(from, flatN)));  // lower: the slopes tell more
            float k = (1.0 + 2.2 * (dot(N, from) - dot(flatN, from))) * mix(0.5, 1.0, smoothstep(0.1, 0.6, relief.a)) *
                      reliefShade(uv, uvx, uvy, px, py, flatN, from, deep);
            shade = mix(1.0, clamp(pow(max(k, 0.01), 0.8), 0.45, 1.4), around);
        }
#endif
    }
    float NL = clamp(dot(N, normalize(u_lightDir.xyz)), 0.0, 1.0);
    vec3 ambC = u_ambient.rgb, difC = u_diffuse.rgb;
    vec3 aF = (1.0 - ambC) * ambC;
    vec3 amb = ambC - aF + aF * difC;
    vec3 dF = (1.0 - difC) * difC;
    vec3 dif = difC - dF + dF * ambC;
    vec3 m1 = min(NL * dif + amb, 1.0);
    vec3 mxc = max(difC, ambC), mnc = min(difC, ambC);
    vec3 m2 = min(mxc + (1.0 - mxc) * mnc, 1.0);   // cap when ambient+diffuse > 1 (no blow-out)
    vec3 mult = clamp(min(m1, m2), 0.0, 1.0);

    vec3 lit = texel.rgb * mult * lm.a + lm.rgb;   // lm.a at full range = crisp dark shadows
#if HAS_RELIEF
    lit = reliefTone(lit, shade);
#endif
#if HAS_RELIEF
    float gloss = u_nrmParams.w * around;
    if (u_nrmParams.x > 0.5 && gloss > 0.001)
    {
        vec3 soft = texture2DGrad(s_tex, uv, uvx * 4.0, uvy * 4.0).rgb;
        vec3 fwd = mul(u_invView, vec4(0.0, 0.0, 1.0, 0.0)).xyz;
        float rough = reliefRoughness(soft);
        vec3 Ns = normalize(N + normalize(v_wnormal));  // the glint lies over a whole stone, not on each speck of it
        lit = reliefGlint(lit * (1.0 - 0.08 * (1.0 - rough) * gloss), mix(vec3_splat(1.0), soft, 0.8) * gloss *
               (difC * (reliefSpecular(Ns, V, normalize(u_lightDir.xyz), rough) * lm.a) +
                mult * (reliefSky(Ns, V, fwd, rough) * mix(0.3, 1.0, lm.a))));
    }
#endif
    gl_FragColor = vec4(lit, texel.a * u_fade.x);
}
