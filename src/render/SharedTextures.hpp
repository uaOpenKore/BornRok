#pragma once
#include <bgfx/bgfx.h>

#include <string>
#include <utility>
#include <vector>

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
// One holder fewer. With the last one gone the texture stays resident but FREE (S. 17.12, warm cache: «если не
// используется, его можно выгрузить»): a map or neighbour that names it again takes it with no decode or upload.
// Free textures go only when memory asks for it (evictFree), the longest unused first. Game thread.
void release(bgfx::TextureHandle h);
// Destroy free textures, the longest unused first, until `bytes` are freed AND at least `count` textures are gone
// (either may be 0). Returns the bytes freed; `freedCount` gets how many. Game thread.
u64 evictFree(u64 bytes, usize count = 0, usize* freedCount = nullptr);
void evictAllFree();  // map-server disconnect / shutdown (bgfx still up)
// Warm cache F4 (S. 17.12): the free ones' idle seconds and sizes, for one line by age with the idle sprite frames,
// and freeing the ones free for at least `idleSec`. Game thread.
void freeAges(std::vector<std::pair<double, u64>>& out);
u64 evictFreeOlderThan(double idleSec, usize* freedCount = nullptr);
struct Stats {
    usize textures = 0;      // resident, held or free
    u64 bytes = 0;
    usize freeTextures = 0;  // resident with no holder (the warm cache's free part)
    u64 freeBytes = 0;
    double oldestFreeSecs = 0;  // how long the longest unused free one has been unused
    u64 hits = 0;      // acquires that found it resident (an upload saved)
    u64 hitBytes = 0;  // their sizes
    u64 freeHits = 0;  // ...of them, taken back from the free ones
    u64 evicted = 0, evictedBytes = 0;
};
Stats stats();

}  // namespace uaro::shared_tex
