// A flag in the wind (world/ClothSway.hpp): moves the point and turns its normal with the wave. _color: rgb = the way the
// cloth swings (0.5 = none), a = how far; _time 0 = still. The wave depends on the place alone, so both sides of a cloth
// and all its triangles move as one; it runs down the cloth and never swings behind its place (a wall may be there).
// Every rate is a multiple of 0.1: the time repeats after 20 pi.
void swayCloth(vec4 _color, float _time, mat4 _model, inout vec3 _pos, inout vec3 _normal)
{
    if (_time > 0.0 && _color.a > 0.0) {
        vec3 d = mul(_model, vec4(_color.r * 2.0 - 1.0, 0.0, _color.b * 2.0 - 1.0, 0.0)).xyz * (_color.a * 8.0);
        vec3 k = vec3(0.8, 2.0, 0.6);
        float p = dot(_pos, k), q = p * 1.7 + 1.0;
        float gust = 0.7 + 0.3 * sin(_time * 0.4 + (_pos.x + _pos.z) * 0.05);
        float wave = 0.5 + 0.32 * sin(_time * 1.8 + p) + 0.18 * sin(_time * 3.1 + q);
        float slope = 0.32 * cos(_time * 1.8 + p) + 0.306 * cos(_time * 3.1 + q);
        _pos += d * (wave * gust);
        vec3 n = normalize(_normal);
        vec3 along = k - n * dot(k, n);  // the wave's rise along the cloth
        _normal = n - along * (dot(d, n) * slope * gust);
    }
}

// The real relief of a wall or a roof (world/ReliefCut.hpp): the point goes into the model by what its colour says (rgb, 0.5
// = 0, 3 units at the full), `_time` < 0 = how much of it, 0 .. -1, and less towards 30 cells (15 units) off the player.
void cutIn(vec4 _color, float _time, vec2 _player, mat4 _model, inout vec3 _pos)
{
    if (_time < 0.0 && _color.a > 0.0) {
        float k = -_time * (1.0 - smoothstep(11.0, 15.0, length(_pos.xz - _player)));
        _pos += mul(_model, vec4((_color.rgb * 2.0 - 1.0) * 3.0, 0.0)).xyz * k;
    }
}
