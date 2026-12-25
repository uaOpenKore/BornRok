$input v_texcoord0, v_color0, v_wpos

#include <bgfx_shader.sh>

// Animated water surface with optional reflections (#water). One program drives all four
// quality modes (u_waterRefl.x): 0 = Off (classic translucent texture, byte-for-byte the old
// look), 1 = Light (blend a sky/ambient colour in -> cheap reflective sheen, no extra pass),
// 2 = SSR / 3 = Planar (sample a planar-reflection texture rendered from the mirror camera).
// Modes 2/3 differ only on the CPU side (reflection resolution + strength/ripple); the shader
// path is the same. s_refl is ALWAYS bound (DX11 requires every declared sampler set) -- in
// modes 0/1 it just isn't read.
SAMPLER2D(s_tex,  0);  // current water animation frame (opaque JPG/PNG)
SAMPLER2D(s_refl, 1);  // planar reflection colour (modes 2/3)

uniform vec4 u_spriteFade;  // x = surface alpha (translucency)
uniform vec4 u_waterRefl;   // x = mode(0..3), y = reflectivity 0..1, z = flipReflY, w = ripple amount
uniform vec4 u_waterSky;    // rgb = sky/ambient reflection colour (Light tier)
uniform vec4 u_waterRipple; // x = surface-ripple amount (0 = off), y = time (s) (#waterripples)

uniform vec4 u_waterSun;    // xyz = towards the sun, w = strength of its glints
uniform vec4 u_waterFoam;   // rgb = the foam's colour in this map's light, w = 1: shore, foam and glints (0 = classic water)

float waterHash(vec2 _p)
{
    vec3 q = fract(vec3(_p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

float waterNoise(vec2 _p)
{
    vec2 i = floor(_p), f = _p - i;
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(waterHash(i), waterHash(i + vec2(1.0, 0.0)), f.x),
               mix(waterHash(i + vec2(0.0, 1.0)), waterHash(i + vec2(1.0, 1.0)), f.x), f.y);
}

// The shore: x = opacity of the water (the bottom shows where it is shallow), y = foam. _p = place on the map in cells.
vec2 waterShoreLook(float _depth, float _slope, vec4 _sides, vec2 _p, float _time)
{
    float away = _depth / max(_slope, 0.05);  // cells to the shore line, along the slope
    float opacity = smoothstep(-0.05, 1.0, max(_depth * 1.1, away * 0.4));
    float side = min(min(_sides.x, _sides.y), min(_sides.z, _sides.w));  // cells to a canal's wall
    float dist = min(away, side);
    if (dist > 1.2)
        return vec2(opacity, 0.0);
    float wob = waterNoise(_p * 1.3 + vec2(_time * 0.12, -_time * 0.1));
    // bubbles: the thin seams between two drifting noises, in patches
    float a = waterNoise(_p * 5.0 + vec2(-_time * 0.22, _time * 0.18));
    float b = waterNoise(_p * 8.5 + vec2(_time * 0.2, _time * 0.26));
    float lace = 1.0 - smoothstep(0.05, 0.32, abs(a - b));
    // foam that stays at the edge, and a line that comes in from the water and dies there
    float edge = (1.0 - smoothstep(0.05, 0.12 + 0.30 * wob, dist)) * smoothstep(-0.02, 0.05, dist);
    float beat = fract(_time * 0.13 + waterNoise(_p * 0.4) * 1.5);
    float line1 = 1.0 - smoothstep(0.0, 0.05 + 0.09 * wob, abs(dist - (1.0 - beat) * 0.9));
    line1 *= smoothstep(0.0, 0.4, beat) * smoothstep(0.0, 0.15, 1.0 - beat);
    float patch1 = smoothstep(0.25, 0.65, wob);
    float foam = edge * mix(0.25, 1.0, lace) * mix(0.35, 1.0, patch1) + line1 * lace * 0.55 * patch1;
    return vec2(opacity, clamp(foam, 0.0, 1.0));
}

// The shore, the foam and the glints laid over the water's colour.
vec4 waterLook(vec3 _col, float _alpha, vec2 _shore, float _glint)
{
    float a = _alpha * mix(0.18, 1.0, _shore.x);
    float over = clamp(_shore.y * 0.6 + min(_glint, 1.0) * 0.8, 0.0, 1.0);
    vec3 col = mix(_col, max(u_waterFoam.rgb, vec3_splat(min(_glint, 1.0))), over);
    return vec4(col, mix(a, 1.0, over));
}

void main()
{
    // Animated surface ripple (#waterripples): wobble the texture lookup with crossing sine waves so
    // the water shimmers over time. Amount 0 -> no change (the Off/classic look stays byte-identical).
    vec2 wuv = v_texcoord0.xy;
    if (u_waterRipple.x > 0.0) {
        float tm = u_waterRipple.y;
        wuv += u_waterRipple.x * vec2(sin(tm * 1.1 + v_texcoord0.y * 38.0),
                                      cos(tm * 1.3 + v_texcoord0.x * 38.0));
    }
    vec4 t = texture2D(s_tex, wuv);
    vec3 base = t.rgb;
    float alpha = u_spriteFade.x;

    vec2 shore = vec2(1.0, 0.0);
    float glint = 0.0;
    if (u_waterFoam.w > 0.5) {
        float tm = u_waterRipple.y;
        shore = waterShoreLook(v_texcoord0.z, v_texcoord0.w, v_color0, v_wpos.xz, tm);
        // glints: small waves (their slopes from the noise) that mirror the sun, or the bright patch of sky opposite the
        // eye -- the sun itself stands behind the camera half of the time (as the stones' gloss, relief.sh). They flash up
        // in drifting patches, a few sparks each.
        vec2 at = v_wpos.xz;
        float spot = smoothstep(0.5, 0.85, waterNoise(at * 0.55 + vec2(tm * 0.10, -tm * 0.07)));
        float spark = smoothstep(0.62, 0.9, waterNoise(at * 7.0 + vec2(tm * 0.9, tm * 0.6)) * 0.6 +
                                                waterNoise(at * 11.0 - vec2(tm * 0.8, tm * 1.1)) * 0.5);
        if (spot * spark > 0.0) {
            vec3 V = normalize(mul(u_invView, vec4(0.0, 0.0, 0.0, 1.0)).xyz - v_wpos);
            vec2 p = at * 2.2 + vec2(tm * 0.45, tm * 0.3);
            float n0 = waterNoise(p);
            vec3 N = normalize(vec3((n0 - waterNoise(p + vec2(0.35, 0.0))) * 0.9, 1.0, (n0 - waterNoise(p + vec2(0.0, 0.35))) * 0.9));
            vec3 R = reflect(-V, N);
            vec3 fwd = mul(u_invView, vec4(0.0, 0.0, 1.0, 0.0)).xyz;
            if (dot(fwd, V) < 0.0)
                fwd = -fwd;  // towards the eye whichever way the view space looks
            vec3 sky = normalize(vec3(-fwd.x, max(fwd.y, 0.2), -fwd.z));
            glint = (pow(max(dot(R, u_waterSun.xyz), 0.0), 40.0) + pow(max(dot(R, sky), 0.0), 24.0)) * spot * spark * 1.6;
        }
        glint *= u_waterSun.w * smoothstep(0.05, 0.5, shore.x);
    }

    int mode = int(u_waterRefl.x + 0.5);
    if (mode == 0) {
        // Off: identical to the classic fs_sprite3d water path (no cutout -- water texels are opaque).
        gl_FragColor = vec4(base, alpha);
        return;
    }

    // Reflective modes use the surface opacity passed in u_waterSky.w (S. transparency control).
    float surfA = clamp(u_waterSky.w, 0.0, 1.0);

    if (mode == 1) {
        // Light: fold a sky/ambient colour into the surface for a cheap reflective tint. The water
        // texture's own luma gives a subtle animated sheen so it isn't a flat wash.
        float sheen = dot(t.rgb, vec3(0.299, 0.587, 0.114));
        vec3 sky = u_waterSky.rgb * (0.7 + 0.3 * sheen);
        vec3 col = mix(base, sky, clamp(u_waterRefl.y, 0.0, 1.0));
        gl_FragColor = waterLook(col, surfA, shore, glint);
        return;
    }

    // SSR / Planar: the reflection texture was rendered with the mirror camera + the SAME
    // projection, so this fragment's own screen position indexes the reflected geometry.
    vec2 suv = gl_FragCoord.xy / u_viewRect.zw;
    if (u_waterRefl.z > 0.5) suv.y = 1.0 - suv.y;  // RT origin flip (CPU passes caps.originBottomLeft)
    // Ripple: perturb the lookup by the water texture's deviation from grey so the mirror shimmers.
    vec2 ripple = (t.rg - vec2(0.5, 0.5)) * (u_waterRefl.w);
    vec3 refl = texture2D(s_refl, clamp(suv + ripple, vec2(0.0, 0.0), vec2(1.0, 1.0))).rgb;
    // Keep a little of the water's own colour so it still reads as water, not a mirror.
    vec3 col = mix(base, refl, clamp(u_waterRefl.y, 0.0, 1.0));
    gl_FragColor = waterLook(col, surfA, shore, glint);
}
