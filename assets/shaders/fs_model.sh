// The body of fs_model.sc and fs_model_solid.sc (MODEL_SOLID 0 / 1).
#include <bgfx_shader.sh>

SAMPLER2D(s_tex, 0);
SAMPLER2D(s_nrm, 1);  // normal map (texture_n.png); only sampled when u_nrmParams.x > 0.5

// u_fade.x scales the final alpha: 1.0 = opaque, <1.0 = camera-occlude fade so a
// building between the camera and the player goes semi-transparent (set per draw).
// zw = the player's x and z: the relief is drawn 50 cells round (S. 25.12), 0 0 = everywhere.
uniform vec4 u_fade;
// Normal-mapping controls (#107): x = 0 no normal map, else how far from the player relief and gloss reach, y = bump strength; z = surface depth (world units, 0 off),
// w = gloss (0 off).
uniform vec4 u_nrmParams;
// RSW "sun": u_lightDir.xyz = normalized world direction TO the light; the others carry colours.
uniform vec4 u_lightDir;
uniform vec4 u_lightColor;  // diffuse
uniform vec4 u_ambient;     // ambient

#include "relief.sh"
#define LOOK_STAGE 2
#include "look.sh"
#if HAS_LOOK
// The lamps and torches about (S. 30.12): x = how many; two each: the place and 1 / range squared, the colour.
uniform vec4 u_lampCount;
uniform vec4 u_lamps[32];

vec3 lampLight(vec3 _pos, vec3 _n)
{
    vec3 sum = vec3_splat(0.0);
    int n = int(u_lampCount.x + 0.5);
    for (int i = 0; i < 16; ++i)
    {
        if (i >= n)
            break;
        vec4 at = u_lamps[i * 2];
        vec3 d = at.xyz - _pos;
        float d2 = dot(d, d), in1 = max(1.0 - d2 * at.w, 0.0);
        sum += u_lamps[i * 2 + 1].rgb * (in1 * in1 * (0.12 + 0.88 * max(dot(_n, d) / sqrt(d2 + 0.25), 0.0)));
    }
    return sum;
}
#endif

void main()
{
    // Cut out on the texture's own alpha (magenta key set it to 0). RSM vertex
    // colours often store alpha 0, so they must NOT gate the cutout.
    vec4 t = texture2D(s_tex, v_texcoord0);
#if !MODEL_SOLID
    if (t.a < 0.5)
        discard;
#endif
    vec2 uv = v_texcoord0;
#if HAS_RELIEF
    // The derivatives are taken outside the branches (undefined inside them).
    vec2 uvx = dFdx(v_texcoord0), uvy = dFdy(v_texcoord0);
    vec3 px = dFdx(v_wpos), py = dFdy(v_wpos);
    vec3 V = normalize(mul(u_invView, vec4(0.0, 0.0, 0.0, 1.0)).xyz - v_wpos);
    float around = 1.0;
    vec3 plane = reliefPlane(px, py, v_wnormal);  // a tree's normals are its crown's, not its sheets'
    if (dot(abs(u_fade.zw), vec2_splat(1.0)) > 0.0)
        around = 1.0 - smoothstep(u_nrmParams.x * 0.84, u_nrmParams.x, length(v_wpos.xz - u_fade.zw));  // a cell is half a unit
    float depth = u_nrmParams.z * around, gloss = u_nrmParams.w * around;
    if (u_nrmParams.x > 0.5 && depth > 0.001) {
        vec2 moved = uv + reliefShift(uv, uvx, uvy, px, py, plane, V, depth);
        vec4 m = texture2DGrad(s_tex, moved, uvx, uvy);
        if (m.a > 0.5) {  // not over the edge of a cut-out
            uv = moved;
            t = m;
        }
    }
#endif

    vec3 rgb = t.rgb;
#if HAS_LOOK
    vec3 face = dot(plane, V) < 0.0 ? -plane : plane, side = face;
#endif
    if (u_nrmParams.x > 0.5) {
        // Rebuild the tangent frame and light the surface with the RSW sun. Without a normal map
        // (this branch skipped) the output is byte-identical to the classic unlit look.
        vec3 N = normalize(v_wnormal);
        vec3 T = normalize(v_wtangent);
        vec3 B = cross(N, T);
#if HAS_RELIEF
        reliefAxes(N, px, py, uvx, uvy, T, B);
#endif
        vec4 relief = texture2D(s_nrm, uv);
        vec3 nt = relief.xyz * 2.0 - 1.0;
        nt.xy *= u_nrmParams.y;  // bump strength
        vec3 Nw = normalize(nt.x * T + nt.y * B + nt.z * N);
#if HAS_LOOK
        face = normalize(face + 0.8 * (nt.x * T + nt.y * B));  // the lamps show the relief too
#endif
        float ndl = max(dot(Nw, normalize(u_lightDir.xyz)), 0.0);
        vec3 lit = u_ambient.rgb + u_lightColor.rgb * ndl;
#if HAS_RELIEF
        if (u_nrmParams.w > 0.0 || u_nrmParams.z > 0.0)
            lit *= reliefFill(nt.x * T + nt.y * B, nt.z, N, V, relief.a);
        if (depth > 0.001) {
            vec3 facing = dot(plane, V) < 0.0 ? -plane : plane;
            // the sun where it reaches the wall, else the light from above and aside
            vec3 from = dot(facing, normalize(u_lightDir.xyz)) > 0.1 ? normalize(u_lightDir.xyz) : vec3(0.4, 0.9, 0.2);
            lit *= reliefShade(uv, uvx, uvy, px, py, facing, from, depth);
        }
        // All of it together no stronger than this against the flat wall (S. 25.12: the colours looked «перенасыщенная»: the
        // seams went black and the rims burnt out, for the sun, the fill and the shadows each did its share). And the wall
        // itself never brighter than its texture: ambient and sun together came to 1.5, which burnt the gold of the flags.
        vec3 flatLit = u_ambient.rgb + u_lightColor.rgb * max(dot(N, normalize(u_lightDir.xyz)), 0.0);
        vec3 grey = vec3(0.3, 0.59, 0.11);
        float ratio = dot(lit, grey) / max(dot(flatLit, grey), 0.01);
        flatLit /= max(max(flatLit.r, max(flatLit.g, flatLit.b)), 1.0);
        lit = mix(vec3_splat(1.0), flatLit, 0.5);
        rgb = reliefTone(rgb * lit, clamp(1.1 * pow(max(ratio, 0.01), 0.45), 0.7, 1.25));
#else
        rgb *= lit;
#endif
#if HAS_RELIEF
        if (gloss > 0.001) {
            vec3 soft = texture2DGrad(s_tex, uv, uvx * 4.0, uvy * 4.0).rgb;
            vec3 fwd = mul(u_invView, vec4(0.0, 0.0, 1.0, 0.0)).xyz;
            float rough = reliefRoughness(soft);
            vec3 Ns = normalize(Nw + N);  // the glint lies over a whole stone, not on each speck of it
            rgb = reliefGlint(rgb * (1.0 - 0.08 * (1.0 - rough) * gloss), mix(vec3_splat(1.0), soft, 0.8) * gloss *
                   (u_lightColor.rgb * reliefSpecular(Ns, V, normalize(u_lightDir.xyz), rough) +
                    min(lit, 1.0) * reliefSky(Ns, V, fwd, rough)));
        }
#endif
        rgb *= v_color0.r;  // the shade inside a crown
    }
#if HAS_LOOK
    if (u_sunShadow[3].x > 0.0)
    {
        float sunny = smoothstep(0.0, 0.25, -dot(face, normalize(u_sunShadow[2].xyz)));  // a wall with its back to the sun has no shadow on it
        if (sunny > 0.0)
            rgb *= 1.0 - 0.55 * u_sunShadow[3].x * sunny * sunShadow(v_wpos + side * 0.1);  // off the wall: it casts itself
    }
    if (u_lampCount.x > 0.5)
        rgb = reliefGlint(rgb, t.rgb * lampLight(v_wpos, face));
#endif
    // u_fade.y = 1: a see-through texture (glass, S. 20.12) keeps its own alpha; else opaque (x = the camera fade)
    gl_FragColor = vec4(rgb, u_fade.x * mix(1.0, t.a, u_fade.y));
}
