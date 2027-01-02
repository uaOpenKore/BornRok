// A crystal that turns about itself, once in ten seconds, unless it is tilted: `_v` is a way in the world.
bool spins(vec4 _color, float _time, mat4 _model)
{
    vec3 up = mul(_model, vec4(0.0, 1.0, 0.0, 0.0)).xyz;
    return _time > 0.0 && _color.a > 0.0 && _color.g > 0.91 && _color.g < 0.97 && abs(up.y) > 0.98 * length(up);
}
vec3 spun(vec3 _v, float _time, mat4 _model)
{
    vec3 o = mul(_model, vec4(0.0, 0.0, 0.0, 1.0)).xyz;
    float a = _time * 0.6 + o.x * 1.9 + o.z * 2.3;
    float s = sin(a), c = cos(a);
    return vec3(_v.x * c + _v.z * s, _v.y, _v.z * c - _v.x * s);
}

// A flag, a sail, a tent, a plant or a lantern in the wind (world/ClothSway.hpp): moves the point and turns its normal with the wave. _color: rgb = the way the
// cloth swings (0.5 = none), a = how far; _time 0 = still. The wave depends on the place alone, so both sides of a cloth
// and all its triangles move as one; it runs down the cloth and never swings behind its place (a wall may be there).
// Every rate is a multiple of 0.1: the time repeats after 20 pi.
void swayCloth(vec4 _color, float _time, mat4 _model, inout vec3 _pos, inout vec3 _normal)
{
    if (_time > 0.0 && _color.a > 0.0) {
        if (_color.g < 0.25 || _color.g > 0.75) {
            // a plant, a sign or a lantern: each to its own time, by the place it stands at
            vec3 o = mul(_model, vec4(0.0, 0.0, 0.0, 1.0)).xyz;
            float size = length(mul(_model, vec4(0.0, 1.0, 0.0, 0.0)).xyz);
            if (_color.g < 0.25) {
                if (_color.g > 0.06) size = length(mul(_model, vec4(1.0, 0.0, 0.0, 0.0)).xyz);  // a fir's branches
                float w = o.x * 0.35 + o.z * 0.27;  // the gusts go over the land
                float bend = 0.45 + 0.35 * sin(_time * 0.9 - w) + 0.2 * sin(_time * 1.7 - w * 1.3);
                float gust = 0.65 + 0.35 * sin(_time * 0.3 - w * 0.2);
                _pos.xz += vec2(0.8, 0.6) * (_color.a * 8.0 * size * bend * gust);
                vec3 s = vec3(sin(_time * 2.3 + dot(_pos, vec3(2.1, 1.3, 1.7))), 0.6 * sin(_time * 2.9 + dot(_pos, vec3(1.4, 2.3, 1.1))),
                              sin(_time * 2.6 + dot(_pos, vec3(1.8, 1.5, 2.2))));
                _pos += s * (_color.r * 8.0 * size * gust);
            } else if (_color.g > 0.91 && _color.g < 0.97) {
                if (spins(_color, _time, _model)) {
                    _pos = o + spun(_pos - o, _time, _model);
                    _normal = spun(_normal, _time, _model);
                }
            } else if (_color.g < 0.9) {  // a stiff sign: off its face, and a little along it
                float w = o.x * 1.9 + o.z * 2.3;
                vec2 way = _color.rb * 2.0 - 1.0;
                vec3 d = mul(_model, vec4(way.x, 0.0, way.y, 0.0)).xyz * (_color.a * (_color.g < 0.85 ? 32.0 : 128.0));
                _pos += d * (0.11 * sin(_time * 1.4 + w) + 0.05 * sin(_time * 2.3 + w * 1.7));
                _pos.xz += vec2(-d.z, d.x) * (0.03 * sin(_time * 1.7 + w * 0.8));
            } else {
                float w = o.x * 1.9 + o.z * 2.3 + _color.r * 25.0;  // r: which of the lamps of one tree
                vec2 way = vec2(0.10 * sin(_time * 1.3 + w) + 0.04 * sin(_time * 2.1 + w * 1.7), 0.08 * sin(_time * 1.6 + w * 0.8));
                _pos.xz += way * (_color.a * 32.0 * size);
            }
        } else {
            bool tent = _color.g > 0.66;  // it goes up as well: what its level way lacks to a length of 1
            bool sail = _color.g > 0.56 && !tent;
            vec2 way = _color.rb * 2.0 - 1.0;
            vec3 d = mul(_model, vec4(way.x, 0.0, way.y, 0.0)).xyz;
            if (tent) d.y += sqrt(max(0.0, 1.0 - dot(way, way))) * length(mul(_model, vec4(0.0, 1.0, 0.0, 0.0)).xyz);
            d *= _color.a * (sail ? 32.0 : 8.0);
            vec3 k = vec3(0.8, 2.0, 0.6) * (sail ? 0.2 : tent ? 0.7 : 1.0);
            float p = dot(_pos, k), q = p * 1.7 + 1.0;
            float gust = 0.7 + 0.3 * sin(_time * 0.4 + (_pos.x + _pos.z) * 0.05);
            float wave = 0.5 + 0.32 * sin(_time * 1.8 + p) + 0.18 * sin(_time * 3.1 + q);
            float slope = 0.32 * cos(_time * 1.8 + p) + 0.306 * cos(_time * 3.1 + q);
            if (_color.g > 0.72) {  // an awning, a flag on a wall: it rattles as well
                float a = _time * 8.3 + p * 2.9, b = _time * 13.1 + q * 2.3;
                wave = 0.8 * wave + 0.1 + 0.13 * sin(a) + 0.07 * sin(b);
                slope = 0.8 * slope + 0.377 * cos(a) + 0.274 * cos(b);
            }
            _pos += d * (wave * gust);
            vec3 n = normalize(_normal);
            vec3 along = k - n * dot(k, n);  // the wave's rise along the cloth
            _normal = n - along * (dot(d, n) * slope * gust);
        }
    }
}

// How much light gets to a plant's leaf: less in the middle of the crown and at the root of a bush (its colour's b, a plant
// = no green). In a cut model the colour is the cut.
float plantLight(vec4 _color, float _time)
{
    return _time < 0.0 || _color.g > 0.25 ? 1.0 : 1.0 - 0.55 * _color.b;
}

// The real relief of a wall or a roof (world/ReliefCut.hpp): the point goes into the model by what its colour says (rgb, 0.5
// = 0, 3 units at the full), `_time` < 0 = how much of it, 0 .. -1, and less towards 30 cells (15 units) off the player;
// -2 .. -3 = the same for a bridge, twice as far (S. 01.01).
void cutIn(vec4 _color, float _time, vec2 _player, mat4 _model, inout vec3 _pos)
{
    if (_time < 0.0 && _color.a > 0.0) {
        float wide = _time < -1.5 ? 2.0 : 1.0;
        float k = (wide > 1.5 ? -_time - 2.0 : -_time) * (1.0 - smoothstep(11.0 * wide, 15.0 * wide, length(_pos.xz - _player)));
        _pos += mul(_model, vec4((_color.rgb * 2.0 - 1.0) * 3.0, 0.0)).xyz * k;
    }
}
