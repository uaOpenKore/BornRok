$input v_texcoord0

#include <bgfx_shader.sh>

// What lies far off (S. 30.12): the haze of the air and the soft background of a photograph, both read out of the scene's
// depth in one pass.
SAMPLER2D(s_tex, 0);
SAMPLER2D(s_depth, 1);
uniform vec4 u_aoParams;  // xy = 1 / the scene's size, z = near, w = far
uniform vec4 u_farHaze;   // rgb = the sky's colour, w = the most of it (0 = off)
uniform vec4 u_farPlace;  // x = where the haze begins, y = over what distance it thickens, z = where the blur begins, w = where it is full
uniform vec4 u_farBlur;   // x = the blur's radius (part of the height), y = width / height, z = homogeneous depth, w = 1: the last pass, grade too
uniform vec4 u_grade;

float farDepth(vec2 _uv)
{
    float d = texture2DLod(s_depth, _uv, 0.0).x;
    float zn = u_aoParams.z, zf = u_aoParams.w;
    return u_farBlur.z > 0.5 ? (2.0 * zn * zf) / (zf + zn - (d * 2.0 - 1.0) * (zf - zn)) : (zn * zf) / (zf - d * (zf - zn));
}

float farHaze(float _z)
{
    return _z > u_aoParams.w * 0.9 ? 0.0 : u_farHaze.w * (1.0 - exp(-max(_z - u_farPlace.x, 0.0) / u_farPlace.y));
}

float farSoft(float _z)
{
    return smoothstep(u_farPlace.z, u_farPlace.w, _z);
}

void main()
{
    vec3 c = texture2DLod(s_tex, v_texcoord0, 0.0).rgb;
    float z = farDepth(v_texcoord0);
    if (u_farBlur.x > 0.0)
    {
        float soft = farSoft(z);
        if (soft > 0.02)
        {
            // Points on a spiral; what is sharp itself (a figure in front) gives nothing, so it gets no halo.
            vec3 sum = c;
            float weight = 1.0;
            for (int i = 1; i <= 16; ++i)
            {
                float a = float(i) * 2.39996, r = sqrt(float(i) / 16.0) * soft * u_farBlur.x;
                vec2 uv = v_texcoord0 + vec2(cos(a) / u_farBlur.y, sin(a)) * r;
                float w = farSoft(farDepth(uv));
                sum += texture2DLod(s_tex, uv, 0.0).rgb * w;
                weight += w;
            }
            c = sum / weight;
        }
    }
    if (u_farHaze.w > 0.0)
    {
        // four places of the pixel: a roof's edge against the distance stays smooth
        vec2 h = u_aoParams.xy * 0.5;
        float k = 0.25 * (farHaze(farDepth(v_texcoord0 + h)) + farHaze(farDepth(v_texcoord0 - h)) +
                          farHaze(farDepth(v_texcoord0 + vec2(h.x, -h.y))) + farHaze(farDepth(v_texcoord0 + vec2(-h.x, h.y))));
        c = mix(c, u_farHaze.rgb, k);
    }
    if (u_farBlur.w > 0.5)
        c = clamp((c - 0.5) * (u_grade.y * 2.0) + 0.5 + (u_grade.x - 0.5), 0.0, 1.0);  // as fs_grade
    gl_FragColor = vec4(c, 1.0);
}
