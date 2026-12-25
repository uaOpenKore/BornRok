// Surface depth (parallax occlusion mapping) and gloss for the ground and the models (S. 25.12), both read out of the
// colour texture itself: bright = high, dark seams = deep -- what the relief (normal) maps are made from too. No other
// texture is needed. Included by fs_ground.sc and fs_model.sc after s_tex; HAS_RELIEF is 0 where the profile has no
// texture2DGrad (GLSL 120) and the surface stays flat there.
#if BGFX_SHADER_LANGUAGE_GLSL && BGFX_SHADER_LANGUAGE_GLSL < 130
#	define HAS_RELIEF 0
#else
#	define HAS_RELIEF 1

float reliefLum(vec2 _uv, float _len)
{
    // the same mip whatever the angle: `_len` = the size of a pixel in the texture
    return dot(texture2DGrad(s_tex, _uv, vec2(_len, 0.0), vec2(0.0, _len)).rgb, vec3(0.299, 0.587, 0.114));
}

// How far the texture moves at this pixel. _p: world position, _n: geometric normal, _v: direction to the eye,
// _dx/_dy: the texture coordinate's screen derivatives, _depth: from the lowest to the highest point, world units.
// The polygon stands at the middle height, so an even texture does not move.
vec2 reliefShift(vec2 _uv, vec2 _dx, vec2 _dy, vec3 _dpx, vec3 _dpy, vec3 _n, vec3 _v, float _depth)
{
    // the texture coordinate's gradient over the surface, from the derivatives (no tangents needed, scale included)
    if (dot(_n, _v) < 0.0)
        _n = -_n;  // a face seen from behind, or one stored inside out
    vec3 px = cross(_dpy, _n);
    vec3 py = cross(_n, _dpx);
    float det = dot(_dpx, px);
    float vn = max(dot(_n, _v), 0.35);  // at a grazing angle the texture would slide too far
    if (abs(det) < 1.0e-12)
        return vec2(0.0, 0.0);
    vec3 gu = (px * _dx.x + py * _dy.x) / det;
    vec3 gv = (px * _dx.y + py * _dy.y) / det;
    vec2 full = -vec2(dot(_v, gu), dot(_v, gv)) * (_depth / vn);  // from the top of the relief to its bottom

    float len = max(max(length(_dx), length(_dy)) * 1.5, 0.004);  // finer than this is paint, not relief
    float mean = reliefLum(_uv, 0.25);
    const int kSteps = 12;
    float stepH = 1.0 / float(kSteps);
    float ray = 1.0, prevRay = 1.0, prevH = 0.0, t = 1.0;
    float h = clamp(0.5 + (reliefLum(_uv - full * 0.5, len) - mean) * 1.6, 0.0, 1.0);
    float hit = 0.0;
    prevH = h;
    for (int i = 0; i < kSteps; ++i)
    {
        if (hit < 0.5)
        {
            prevRay = ray;
            prevH = h;
            ray -= stepH;
            h = clamp(0.5 + (reliefLum(_uv + full * (0.5 - ray), len) - mean) * 1.6, 0.0, 1.0);
            if (h >= ray)
            {
                // between the last two steps, where the ray meets the line through both heights
                float a = prevRay - prevH, b = h - ray;
                t = mix(prevRay, ray, a / max(a + b, 1.0e-4));
                hit = 1.0;
            }
        }
    }
    if (hit < 0.5)
        t = 0.0;
    return full * (0.5 - t);
}

// 0 = a mirror, 1 = chalk. Grey and bright (metal, polished or wet stone) is smooth, coloured or dark is dull; the
// middle of a stone is smoother than its seam.
float reliefRoughness(vec3 _soft)
{
    float mx = max(_soft.r, max(_soft.g, _soft.b));
    float mn = min(_soft.r, min(_soft.g, _soft.b));
    float sat = (mx - mn) / max(mx, 0.05);
    return clamp(0.92 - 0.5 * (1.0 - smoothstep(0.1, 0.5, sat)) * smoothstep(0.25, 0.75, mx), 0.3, 1.0);
}

// The sun's highlight (GGX, a dielectric's 4 % base reflection), to be multiplied by the light's colour.
float reliefSpecular(vec3 _n, vec3 _v, vec3 _l, float _rough)
{
    vec3 hv = normalize(_v + _l);
    float nl = max(dot(_n, _l), 0.0), nv = max(dot(_n, _v), 0.05), nh = max(dot(_n, hv), 0.0);
    float a = _rough * _rough, a2 = a * a;
    float d = nh * nh * (a2 - 1.0) + 1.0;
    float k = (_rough + 1.0) * (_rough + 1.0) / 8.0;
    float g = 1.0 / ((nl * (1.0 - k) + k) * (nv * (1.0 - k) + k));  // the 4 nl nv of the formula is taken in here
    float f = 0.04 + 0.96 * pow(1.0 - max(dot(hv, _v), 0.0), 5.0);
    return min(a2 / (d * d) * g * f * 0.25 * nl, 4.0);
}
#endif
