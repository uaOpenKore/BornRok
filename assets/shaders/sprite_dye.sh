// The element mark's colour over a monster (S. 2026-12-30). _dye = the colour times its strength; a colour's largest
// part is 1, so the largest part here IS the strength, and 0 leaves the picture as it is. The drawing keeps its light
// and dark (the dark parts a little lifted, or a dark monster would show no colour) and takes the colour whatever its
// own was: multiplied, a blue mark would only darken a red monster.
vec3 dyed(vec3 _rgb, vec3 _dye)
{
    float k = max(_dye.x, max(_dye.y, _dye.z));
    if (k <= 0.0)
        return _rgb;
    float lum = dot(_rgb, vec3(0.30, 0.59, 0.11));
    return mix(_rgb, _dye / k * (1.3 * pow(max(lum, 0.0001), 0.7)), min(k, 1.0));
}
