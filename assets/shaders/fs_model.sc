$input v_texcoord0, v_color0, v_wnormal, v_wtangent, v_wpos

#include <bgfx_shader.sh>

SAMPLER2D(s_tex, 0);
SAMPLER2D(s_nrm, 1);  // normal map (texture_n.png); only sampled when u_nrmParams.x > 0.5

// u_fade.x scales the final alpha: 1.0 = opaque, <1.0 = camera-occlude fade so a
// building between the camera and the player goes semi-transparent (set per draw).
uniform vec4 u_fade;
// Normal-mapping controls (#107): x = has-normal-map (1/0), y = bump strength; z = surface depth (world units, 0 off),
// w = gloss (0 off).
uniform vec4 u_nrmParams;
// RSW "sun": u_lightDir.xyz = normalized world direction TO the light; the others carry colours.
uniform vec4 u_lightDir;
uniform vec4 u_lightColor;  // diffuse
uniform vec4 u_ambient;     // ambient

#include "relief.sh"

void main()
{
    // Cut out on the texture's own alpha (magenta key set it to 0). RSM vertex
    // colours often store alpha 0, so they must NOT gate the cutout.
    vec4 t = texture2D(s_tex, v_texcoord0);
    if (t.a < 0.5)
        discard;
    vec2 uv = v_texcoord0;
#if HAS_RELIEF
    // The derivatives are taken outside the branches (undefined inside them).
    vec2 uvx = dFdx(v_texcoord0), uvy = dFdy(v_texcoord0);
    vec3 px = dFdx(v_wpos), py = dFdy(v_wpos);
    vec3 V = normalize(mul(u_invView, vec4(0.0, 0.0, 0.0, 1.0)).xyz - v_wpos);
    if (u_nrmParams.x > 0.5 && u_nrmParams.z > 0.0) {
        vec2 moved = uv + reliefShift(uv, uvx, uvy, px, py, normalize(v_wnormal), V, u_nrmParams.z);
        vec4 m = texture2DGrad(s_tex, moved, uvx, uvy);
        if (m.a > 0.5) {  // not over the edge of a cut-out
            uv = moved;
            t = m;
        }
    }
#endif

    vec3 rgb = t.rgb;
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
        float ndl = max(dot(Nw, normalize(u_lightDir.xyz)), 0.0);
        vec3 lit = u_ambient.rgb + u_lightColor.rgb * ndl;
#if HAS_RELIEF
        if (u_nrmParams.w > 0.0 || u_nrmParams.z > 0.0)
            lit *= reliefFill(nt.x * T + nt.y * B, nt.z, N, V, relief.a);
#endif
        rgb *= lit;
#if HAS_RELIEF
        if (u_nrmParams.w > 0.0) {
            vec3 soft = texture2DGrad(s_tex, uv, uvx * 4.0, uvy * 4.0).rgb;
            vec3 fwd = mul(u_invView, vec4(0.0, 0.0, 1.0, 0.0)).xyz;
            float rough = reliefRoughness(soft);
            vec3 Ns = normalize(Nw + N);  // the glint lies over a whole stone, not on each speck of it
            rgb = rgb * (1.0 - 0.3 * (1.0 - rough) * u_nrmParams.w) + mix(vec3_splat(1.0), soft, 0.5) * u_nrmParams.w *
                   (u_lightColor.rgb * reliefSpecular(Ns, V, normalize(u_lightDir.xyz), rough) +
                    min(lit, 1.0) * reliefSky(Ns, V, fwd, rough));
        }
#endif
    }
    // u_fade.y = 1: a see-through texture (glass, S. 20.12) keeps its own alpha; else opaque (x = the camera fade)
    gl_FragColor = vec4(rgb, u_fade.x * mix(1.0, t.a, u_fade.y));
}
