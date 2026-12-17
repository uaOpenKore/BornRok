#pragma once
#include <bgfx/bgfx.h>

#include <string>

#include "core/Types.hpp"

namespace uaro::shared_tex {

// Map textures shared between the maps loaded at once (S. 16.12: «если используются одни и те же деревья,
// текстуры и т.п. как у текущей, то использовать из кеша, а не загружать заново»): the current map and its
// neighbours in standby hold one GPU copy of a texture they both name, counted; the last holder frees it.
// The key carries what shapes the pixels (kind, the Texture Size cap, xBR) so a settings change never mixes.

// 'g' ground tile, 'n' its relief map, 'm' model texture; the name as the map names it (case and slashes folded).
std::string key(char kind, const std::string& name);
// Is it resident? Any thread (the background prepare skips decoding what is). May be gone by the time it is acquired.
bool has(const std::string& key);
// The resident texture with one more holder, or invalid. Game thread.
bgfx::TextureHandle acquire(const std::string& key);
// A texture just uploaded: shared from now on, held once by the caller. If another map uploaded the same key
// meanwhile, `h` is destroyed and that one is returned (held). Game thread.
bgfx::TextureHandle publish(const std::string& key, bgfx::TextureHandle h, u64 bytes);
// One holder fewer; the texture goes with the last. Game thread.
void release(bgfx::TextureHandle h);
struct Stats {
    usize textures = 0;
    u64 bytes = 0;
    u64 hits = 0;      // acquires that found it resident (an upload saved)
    u64 hitBytes = 0;  // their sizes
};
Stats stats();

}  // namespace uaro::shared_tex
