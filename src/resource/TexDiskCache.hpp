#pragma once
// Converted textures kept on disk (S. 17.12: «кешировать отконвертированные картинки на диск», limit 10 GB): a map
// tile's or a model's texture as the GPU takes it -- keyed, xBR'd, mipped and BC-compressed -- so the next time it
// is a file read instead of minutes of CPU over a walk (his 0.0.627 log: 80% of the prepare thread time).
// Keyed by the source pixels / bytes themselves plus the settings that shape the result, so a changed content pack
// or setting is simply another key; the least recently used files go past the limit. Thread-safe.
#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "core/Types.hpp"

namespace uaro::texcache {

// Bump when the conversion itself changes (key/despill, xBR, mips, BC encoder): every old file is then a miss.
constexpr u32 kFormatVersion = 1;

struct Entry {
    u16 w = 0, h = 0;
    u8 fmt = 0;          // bc::Format of chain
    u8 avg[4] = {0, 0, 0, 0};
    u32 keyed = 0;       // colour-key texels punched out (model textures: cut-out or not)
    std::vector<u8> chain;  // the mip chain as uploaded
    std::vector<u8> rgba;   // level 0 kept as RGBA8 (a cut-out model texture: no chain)
    // The link to this image's lazy x2 upscale in the upscale cache (S. 20.12 «у кеша должно быть ещё одно поле со
    // ссылкой на апскейленную картинку»); 0 = none yet. Set with Store::linkUp once the upscale is kept.
    u64 upKey = 0;
};

// The key of `n` bytes of source (file bytes or decoded pixels) as converted by `kind` with `variant` (the settings).
u64 keyOf(char kind, const u8* data, usize n, u64 variant);

class Store {
public:
    Store() = default;
    ~Store();
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    // Files under `dir` (made if missing), at most `limitBytes` of them; the ones already there are counted in the
    // background (scanAsync) or before this returns.
    void open(const std::string& dir, u64 limitBytes, bool scanAsync = true);
    bool isOpen() const { return !dir_.empty(); }

    std::optional<Entry> get(u64 key);
    bool put(u64 key, const Entry& e);  // false: not kept (full disk, or at the cap of a keep-all store)
    // Record `upKey` in the entry kept under `key` (no-op when there is none).
    bool linkUp(u64 key, u64 upKey);
    // Delete the entry kept under `key` (no-op when there is none): the lazy upscale's expiry (S. 20.12).
    void remove(u64 key);

    // Keep-all (the upscale cache, S. 20.12: never ages out): nothing is evicted, at the cap new entries are refused.
    void setKeepAll(bool on) { keepAll_ = on; }
    void setLimit(u64 limitBytes);
    u64 limit() const { return limit_; }
    // Leave this much of the disk free: below it nothing new is kept (S. 26.12: the limits went up three times).
    void setReserve(u64 bytes) { reserve_ = bytes; }
    bool full() const;
    const std::string& dir() const { return dir_; }

    u64 bytes() const;
    usize files() const;
    std::string pathOf(u64 key) const;

    std::atomic<u64> hits{0}, misses{0}, puts{0}, evicted{0};
    std::atomic<u32> slowestMs{0};  // the slowest file read since it was last set to 0

private:
    struct Rec {
        u64 size = 0;
        i64 used = 0;  // file-clock ticks of the last use
    };
    void scan();
    void note(u64 key, u64 size, i64 used);
    bool usedBefore(u64 key, i64 ticks) const;  // or not known yet
    void forget(u64 key);
    void evictLocked();

    std::string dir_;
    std::atomic<u64> limit_{0};
    bool roomOnDisk(u64 need);
    std::atomic<u64> reserve_{0};
    std::atomic<i64> freeLeft_{0};     // the free space last asked, less what was written since
    std::atomic<u32> freeAsked_{0};    // puts since: asked again every 64
    bool keepAll_ = false;
    mutable std::mutex mu_;
    std::unordered_map<u64, Rec> recs_;
    u64 total_ = 0;
    std::atomic<bool> scanned_{false};
    std::thread scanThread_;
    std::atomic<u32> tmpSeq_{0};
};

// The game's store (cache/warm/tex); closed (every get a miss, puts ignored) until Application opens it.
Store& global();

}  // namespace uaro::texcache
