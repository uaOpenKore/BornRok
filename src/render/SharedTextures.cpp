#include "render/SharedTextures.hpp"

#include <chrono>
#include <map>
#include <mutex>
#include <unordered_map>

#include "render/SamplerFilter.hpp"
#include "render/Texture.hpp"  // texup::reset: a handle's lazy x2 goes with it

namespace uaro::shared_tex {

namespace {
struct Entry {
    bgfx::TextureHandle h = BGFX_INVALID_HANDLE;
    u32 refs = 0;
    u64 bytes = 0;
    u64 freeSeq = 0;  // its place in g_free while it has no holder (0 = held)
};
std::mutex g_mu;
std::unordered_map<std::string, Entry> g_byKey;
std::unordered_map<u16, std::string> g_keyOf;  // texture handle idx -> key
// the free ones by when they were let go: the first is the longest unused (warm cache: oldest first, S. 17.12)
std::map<u64, std::string> g_free;
std::unordered_map<u64, double> g_freedAt;  // seq -> seconds (steady clock), for the log
u64 g_seq = 0;
u64 g_freeBytes = 0;
u64 g_hits = 0, g_hitBytes = 0, g_freeHits = 0, g_evicted = 0, g_evictedBytes = 0;

double nowSecs() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// a free entry taken back or destroyed: out of the free list (lock held)
void unfree(Entry& e) {
    if (!e.freeSeq) return;
    g_free.erase(e.freeSeq);
    g_freedAt.erase(e.freeSeq);
    g_freeBytes -= e.bytes;
    e.freeSeq = 0;
}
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
    if (it->second.freeSeq) ++g_freeHits;
    unfree(it->second);
    ++it->second.refs;
    ++g_hits;
    g_hitBytes += it->second.bytes;
    return it->second.h;
}

bgfx::TextureHandle publish(const std::string& key, bgfx::TextureHandle h, u64 bytes) {
    if (!bgfx::isValid(h)) return h;
    std::lock_guard<std::mutex> lk(g_mu);
    const auto it = g_byKey.find(key);
    if (it != g_byKey.end()) {  // uploaded by another map meanwhile (or resident free): theirs, ours goes
        texup::reset(h);
        bgfx::destroy(h);
        unfree(it->second);
        ++it->second.refs;
        return it->second.h;
    }
    g_byKey.emplace(key, Entry{h, 1, bytes, 0});
    g_keyOf[h.idx] = key;
    return h;
}

void release(bgfx::TextureHandle h) {
    if (!bgfx::isValid(h)) return;
    std::lock_guard<std::mutex> lk(g_mu);
    const auto k = g_keyOf.find(h.idx);
    if (k == g_keyOf.end()) return;
    const auto it = g_byKey.find(k->second);
    if (it == g_byKey.end() || it->second.h.idx != h.idx || it->second.refs == 0) return;
    if (--it->second.refs > 0) return;
    // the last holder: stays resident, free, at the young end of the line
    it->second.freeSeq = ++g_seq;
    g_free.emplace(it->second.freeSeq, it->first);
    g_freedAt.emplace(it->second.freeSeq, nowSecs());
    g_freeBytes += it->second.bytes;
}

u64 evictFree(u64 bytes, usize count, usize* freedCount) {
    std::lock_guard<std::mutex> lk(g_mu);
    u64 freed = 0;
    usize n = 0;
    while (!g_free.empty() && (freed < bytes || n < count)) {
        const auto f = g_free.begin();  // the longest unused
        const auto it = g_byKey.find(f->second);
        if (it == g_byKey.end()) {  // cannot happen; keep the line consistent anyway
            g_freedAt.erase(f->first);
            g_free.erase(f);
            continue;
        }
        Entry e = it->second;
        unfree(it->second);
        texup::reset(e.h);
        bgfx::destroy(e.h);
        g_keyOf.erase(e.h.idx);
        g_byKey.erase(it);
        freed += e.bytes;
        ++n;
    }
    g_evicted += n;
    g_evictedBytes += freed;
    if (freedCount) *freedCount = n;
    return freed;
}

void evictAllFree() { evictFree(~0ull); }

void freeAges(std::vector<std::pair<double, u64>>& out) {
    std::lock_guard<std::mutex> lk(g_mu);
    const double now = nowSecs();
    for (const auto& [seq, key] : g_free) {
        const auto t = g_freedAt.find(seq);
        const auto it = g_byKey.find(key);
        if (t != g_freedAt.end() && it != g_byKey.end()) out.emplace_back(now - t->second, it->second.bytes);
    }
}

u64 evictFreeOlderThan(double idleSec, usize* freedCount) {
    usize n = 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        const double now = nowSecs();
        for (const auto& [seq, key] : g_free) {  // seq order = freed order: the oldest first
            const auto t = g_freedAt.find(seq);
            if (t == g_freedAt.end() || now - t->second < idleSec) break;
            ++n;
        }
    }
    return evictFree(0, n, freedCount);
}

Stats stats() {
    std::lock_guard<std::mutex> lk(g_mu);
    Stats s;
    s.textures = g_byKey.size();
    for (const auto& [k, e] : g_byKey) s.bytes += e.bytes;
    s.freeTextures = g_free.size();
    s.freeBytes = g_freeBytes;
    if (!g_free.empty())
        if (const auto t = g_freedAt.find(g_free.begin()->first); t != g_freedAt.end()) s.oldestFreeSecs = nowSecs() - t->second;
    s.hits = g_hits;
    s.hitBytes = g_hitBytes;
    s.freeHits = g_freeHits;
    s.evicted = g_evicted;
    s.evictedBytes = g_evictedBytes;
    return s;
}

}  // namespace uaro::shared_tex
