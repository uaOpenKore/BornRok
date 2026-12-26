// Surface depth (parallax occlusion mapping) and gloss for the ground and the models (S. 25.12), the depth read
// out of the relief map (s_nrm: rgb = normal, a = height, made from the colour texture by reliefMap in ImageIO.cpp), the
// gloss out of the colours. Included by fs_ground.sc and fs_model.sc after s_tex and s_nrm; HAS_RELIEF is 0 where the
// profile has no texture2DGrad (GLSL 120) and the surface stays flat there.
#if BGFX_SHADER_LANGUAGE_GLSL && BGFX_SHADER_LANGUAGE_GLSL < 130
#	define HAS_RELIEF 0
#else
#	define HAS_RELIEF 1

// The mip of the relief map for a pixel `_len` wide in the texture, the same whatever the angle.
float reliefLod(float _len)
{
    vec2 size = vec2(textureSize(s_nrm, 0));
    return log2(max(_len * max(size.x, size.y), 1.0e-6));
}

// By the mip itself, not by gradients: the same texel, with less for the card to work out.
float reliefHeight(vec2 _uv, float _lod)
{
    return texture2DLod(s_nrm, _uv, _lod).a;
}

// The normal map's axes: along the picture's u and v as it lies on the surface. A tangent and its cross product do not
// give them where the picture is turned or mirrored, and there the relief was lit from the wrong side.
void reliefAxes(vec3 _n, vec3 _dpx, vec3 _dpy, vec2 _dx, vec2 _dy, inout vec3 _t, inout vec3 _b)
{
    vec3 x = cross(_dpy, _n), y = cross(_n, _dpx);
    vec3 gu = x * _dx.x + y * _dy.x, gv = x * _dx.y + y * _dy.y;
    if (dot(gu, gu) <= 0.0 || dot(gv, gv) <= 0.0)
        return;
    float side = dot(_dpx, x) < 0.0 ? -1.0 : 1.0;
    _t = normalize(gu) * side;
    _b = normalize(gv) * side;
}

// The polygon's own normal (the ground's is smoothed over its neighbours: that one is for the light).
vec3 reliefPlane(vec3 _dpx, vec3 _dpy, vec3 _n)
{
    vec3 c = cross(_dpx, _dpy);
    float l = dot(c, c);
    return l > 1.0e-20 ? c / sqrt(l) : normalize(_n);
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

    float pix = max(max(length(_dx), length(_dy)), 1.0e-6);
    float slide = length(full) / pix;  // top to bottom, in pixels of the screen
    if (slide < 1.0)
        return vec2(0.0, 0.0);  // too far away to be seen
    float lod = reliefLod(max(pix * 1.5, 0.004));  // finer than this is paint, not relief
    float mean = reliefHeight(_uv, reliefLod(0.25));  // a hand-made map without a height (a = 1 all over) stays flat
    float stepH = 1.0 / clamp(ceil(slide * 0.5), 3.0, 8.0);  // two pixels a step: the line between two steps gives the rest (S.'s log 26.12: 3-5 ms)
    float ray = 1.0, t = 0.0;
    float h = clamp(0.5 + reliefHeight(_uv - full * 0.5, lod) - mean, 0.0, 1.0);
    for (int i = 0; i < 8; ++i)
    {
        float prevRay = ray, prevH = h;
        ray -= stepH;
        h = clamp(0.5 + reliefHeight(_uv + full * (0.5 - ray), lod) - mean, 0.0, 1.0);
        if (h >= ray)
        {
            // between the last two steps, where the ray meets the line through both heights
            float a = prevRay - prevH, b = h - ray;
            t = mix(prevRay, ray, a / max(a + b, 1.0e-4));
            break;
        }
    }
    return full * (0.5 - t);
}

// How much light the relief takes from or gives to a wall, a roof or a flag whatever way it looks (S. 25.12 «флаги выглядят
// плоско - стены тоже»): half of the houses' sides have their back to the map's sun, and there the bumps did not show at
// all. A soft light from above and a little from the side, measured against the flat surface (1 = no change), and the
// deep places, where less of the sky reaches. _bump: the normal map's part across the surface, _z along it, _h height.
float reliefFill(vec3 _bump, float _z, vec3 _n, vec3 _v, float _h)
{
    if (dot(_n, _v) < 0.0)
        _n = -_n;  // seen from behind, or stored inside out
    vec3 up = vec3(0.0, 1.0, 0.0);
    vec3 l = normalize(_n * 0.5 + up * 0.7 + cross(up, _n) * 0.35);
    float d = dot(normalize(_bump + _z * _n), l) - dot(_n, l);
    return clamp(1.0 + 1.1 * d, 0.45, 1.5) * mix(0.72, 1.0, smoothstep(0.1, 0.6, _h));
}

// The relief as it shows from straight ahead too (S. 25.12 «при виде сбоку тоже был объём, а не только под косым углом»;
// the shift above is nothing there): what stands out throws a small shadow into the seams beside it, away from the light
// _l, and its rim is lighter, the foot beside it darker. 1 = no change.
float reliefShade(vec2 _uv, vec2 _dx, vec2 _dy, vec3 _dpx, vec3 _dpy, vec3 _n, vec3 _l, float _depth)
{
    vec3 px = cross(_dpy, _n), py = cross(_n, _dpx);
    float det = dot(_dpx, px);
    if (abs(det) < 1.0e-12)
        return 1.0;
    // where the light comes from, across the texture; a low light, whatever way the wall looks
    vec3 side = _l - _n * dot(_n, _l);
    side *= _depth * 2.2 / max(length(side), 0.2);
    vec2 way = vec2(dot(side, px * _dx.x + py * _dy.x), dot(side, px * _dx.y + py * _dy.y)) / det;
    float pix = max(max(length(_dx), length(_dy)), 1.0e-6);
    float seen = smoothstep(0.8, 2.5, length(way) / pix);  // far away it is finer than a pixel
    if (seen <= 0.0)
        return 1.0;
    float len = max(pix, 0.002);
    float lod = reliefLod(len);
    float h = reliefHeight(_uv, lod), over = 0.0;
    for (int i = 1; i <= 3; ++i)
    {
        float t = float(i) / 3.0;
        over = max(over, reliefHeight(_uv + way * t, lod) - h - 0.5 * t);
    }
    float rim = h - reliefHeight(_uv, reliefLod(max(len * 4.0, 0.03)));
    return mix(1.0, (1.0 - 0.6 * smoothstep(0.02, 0.25, over)) * clamp(1.0 + 1.4 * rim, 0.65, 1.2), seen);
}

// The relief's light and shade on a colour, _k = 1 no change (S. 25.12 «перенасыщенно», twice): the lit side goes towards
// white only as far as there is room, so pale stones and gold do not burn out; the dark side loses some of its colour, for a
// brown made darker by itself looks a deeper brown.
vec3 reliefTone(vec3 _c, float _k)
{
    float dark = min(_k, 1.0);
    vec3 c = _c * dark;
    float grey = dot(c, vec3(0.3, 0.59, 0.11));
    c = mix(vec3_splat(grey), c, 1.0 - 0.6 * (1.0 - dark));
    return c + _c * max(vec3_splat(1.0) - _c, vec3_splat(0.0)) * max(_k - 1.0, 0.0);
}

// A glint on a colour: only as far as there is room above it (S. 25.12: the square of Prontera, pale already, burnt white).
vec3 reliefGlint(vec3 _c, vec3 _glint)
{
    return _c + _glint * clamp(vec3_splat(1.0) - _c, vec3_splat(0.0), vec3_splat(1.0));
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

// The sky's glint, seen from every side (S. 25.12: with the sun alone the gloss «какой-то не явный»: it shows only against
// the light). A bright patch of sky stands where the middle of the picture would mirror it on level ground, so the stones
// flash one after another as the player walks. _fwd: the view space's z axis.
float reliefSky(vec3 _n, vec3 _v, vec3 _fwd, float _rough)
{
    if (dot(_fwd, _v) > 0.0)
        _fwd = -_fwd;  // the view space looks along -z in the client (right-handed), along +z elsewhere
    vec3 l = normalize(vec3(_fwd.x, max(-_fwd.y, 0.2), _fwd.z));
    float smooth1 = 1.0 - _rough;
    return pow(max(dot(reflect(-_v, _n), l), 0.0), mix(4.0, 24.0, smooth1)) * smooth1 * 0.65;
}
#endif
