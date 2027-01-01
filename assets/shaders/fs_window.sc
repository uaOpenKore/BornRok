$input v_texcoord0, v_color0, v_wnormal, v_wtangent, v_wpos

#include <bgfx_shader.sh>

// The windows of the towns' houses lit at night (S. 2027-01-01; after uaRO Graphics' townWindows, MIT, (c) 2026 kwebmn):
// the same triangles as fs_model drew, once more over the night's veil, so the glass keeps its own brightness. Blended
// ONE, INV_SRC_ALPHA: the glass covers the wall, its light on the wall beside it is added.
SAMPLER2D(s_tex, 0);
SAMPLER2D(s_nrm, 1);  // the relief map: the glass moves with the wall's surface depth
SAMPLER2D(s_win, 3);  // r = the glass, g = its light beside it, b = the tone, a = the brightest of the window's picture

uniform vec4 u_fade;       // as fs_model: x = the camera fade, zw = the player's x and z
uniform vec4 u_nrmParams;  // as fs_model
uniform vec4 u_window;     // x = how far the night has them lit, 0..1

#include "relief.sh"

void main()
{
    vec2 uv = v_texcoord0;
    vec3 n = normalize(v_wnormal);
#if HAS_RELIEF
    vec2 uvx = dFdx(v_texcoord0), uvy = dFdy(v_texcoord0);
    vec3 px = dFdx(v_wpos), py = dFdy(v_wpos);
    n = reliefPlane(px, py, v_wnormal);
    vec3 V = normalize(mul(u_invView, vec4(0.0, 0.0, 0.0, 1.0)).xyz - v_wpos);
    float around = 1.0;
    if (dot(abs(u_fade.zw), vec2_splat(1.0)) > 0.0)
        around = 1.0 - smoothstep(u_nrmParams.x * 0.84, u_nrmParams.x, length(v_wpos.xz - u_fade.zw));
    float depth = u_nrmParams.z * around;
    if (u_nrmParams.x > 0.5 && depth > 0.001)
        uv += reliefShift(uv, uvx, uvy, px, py, n, V, depth);
    vec4 t = texture2DGrad(s_tex, uv, uvx, uvy);
    vec4 w = texture2DGrad(s_win, uv, uvx, uvy);
#else
    vec4 t = texture2D(s_tex, uv);
    vec4 w = texture2D(s_win, uv);
#endif
    if (t.a < 0.5)
        discard;
    // a wall's, not a flat roof's that has the same picture (leaning walls up to 0.8 are such walls)
    float lit = u_window.x * (1.0 - smoothstep(0.78, 0.86, abs(n.y)));
    float d = clamp((dot(t.rgb, vec3(0.299, 0.587, 0.114)) / max(w.a, 0.1) - 0.3) / 0.6, 0.0, 1.0);
    d = mix(0.5, d, smoothstep(0.12, 0.3, w.a));  // black glass burns evenly, not dark orange
    vec3 glass = mix(vec3(0.95, 0.62, 0.26), vec3(1.0, 0.89, 0.58), clamp(0.06 + 0.84 * d + 0.10 * w.b, 0.0, 1.0));
    // among the glass the bars stand against the light
    float beside = w.g * (1.0 - 0.75 * smoothstep(0.35, 0.6, w.g));
    vec3 light = vec3(1.0, 0.77, 0.40) * (beside * 0.85) * (0.35 + 0.65 * clamp(t.rgb * 1.7, 0.0, 1.0)) * lit;
    float a = w.r * lit;
    gl_FragColor = vec4(mix(light, glass, a), a) * u_fade.x;
}
