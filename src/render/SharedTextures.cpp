#include "render/SharedTextures.hpp"

#include <mutex>
#include <unordered_map>

#include "render/SamplerFilter.hpp"

namespace uaro::shared_tex {

namespace {
struct Entry {
    bgfx::TextureHandle h = BGFX_INVALID_HANDLE;
    u32 refs = 0;
    u64 bytes = 0;
};
std::mutex g_mu;
std::unordered_map<std::string, Entry> g_byKey;
std::unordered_map<u16, std::string> g_keyOf;  // texture handle idx -> key
u64 g_hits = 0, g_hitBytes = 0;
}  // namespace

std::string key(char kind, const std::string& name) {
    std::string k;
    k.reserve(name.size() + 24);
    k += kind;
    k += '|';
    k += std::to_string(g_texMaxDim);
    k += g_xbrUpscale ? "|x|" : "|-|";
    for (char c : name) k += c == '\\' ? '/' : (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    return k;
}

bool has(const std::string& key) {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_byKey.count(key) != 0;
}

bgfx::TextureHandle acquire(const std::string& key) {
    std::lock_guard<std::mutex> lk(g_mu);
    const auto it = g_byKey.find(key);
    if (it == g_byKey.end()) return BGFX_INVALID_HANDLE;
    ++it->second.refs;
    ++g_hits;
    g_hitBytes += it->second.bytes;
    return it->second.h;
}

bgfx::TextureHandle publish(const std::string& key, bgfx::TextureHandle h, u64 bytes) {
    if (!bgfx::isValid(h)) return h;
    std::lock_guard<std::mutex> lk(g_mu);
    const auto it = g_byKey.find(key);
    if (it != g_byKey.end()) {  // uploaded by another map meanwhile: theirs, ours goes
        bgfx::destroy(h);
        ++it->second.refs;
        return it->second.h;
    }
    g_byKey.emplace(key, Entry{h, 1, bytes});
    g_keyOf[h.idx] = key;
    return h;
}

void release(bgfx::TextureHandle h) {
    if (!bgfx::isValid(h)) return;
    std::lock_guard<std::mutex> lk(g_mu);
    const auto k = g_keyOf.find(h.idx);
    if (k == g_keyOf.end()) return;
    const auto it = g_byKey.find(k->second);
    if (it == g_byKey.end() || it->second.h.idx != h.idx) return;
    if (--it->second.refs > 0) return;
    bgfx::destroy(h);
    g_byKey.erase(it);
    g_keyOf.erase(k);
}

Stats stats() {
    std::lock_guard<std::mutex> lk(g_mu);
    Stats s;
    s.textures = g_byKey.size();
    for (const auto& [k, e] : g_byKey) s.bytes += e.bytes;
    s.hits = g_hits;
    s.hitBytes = g_hitBytes;
    return s;
}

}  // namespace uaro::shared_tex
