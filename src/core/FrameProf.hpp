#pragma once
// Frame hitch profiler (S. 2026-11-30: "бывает фрапает, особенно по началу, будто что-то догружает").
// Cheap per-category counters (count, time, bytes) that the asset loaders bump while they work; the main
// loop takes() them once per frame and, when the frame ran long, logs which loads happened inside it.
// Times are inclusive (a sprite load counts its own GRF reads too), so the categories can overlap.
// Atomics: the VFS is also read from the patcher / audio threads; those reads land in whatever frame is
// current, which is fine for a diagnostic.
#include <atomic>
#include <chrono>
#include <cstdint>

namespace uaro::prof {

enum Cat : int {
    Vfs,       // archive / loose-file read (GRF inflate + decrypt), bytes = decompressed size
    Sprite,    // .spr/.act parse + palette work for a new appearance / mob / NPC (CharacterActor)
    FrameTex,  // one sprite frame expanded to RGBA + edge bleed + xBR + texture create (first draw)
    Xbr,       // the xBR upscale part of FrameTex
    Texture,   // texture creates (any), bytes = RGBA size handed to bgfx
    Effect,    // skill effect .str load (+ its layer textures)
    Sound,     // sound effect decode on first play
    Map,       // map load (ground, models, water) on a map change
    VfsMiss,   // the part of Vfs that found nothing (every loose dir + archive probed in vain)
    Loose,     // loose-folder probes/reads (disk, not archives) inside Vfs
    IoWait,    // waiting for an archive's I/O lock (another thread -- a background map prepare -- was reading)
    kCount
};

inline const char* name(Cat c) {
    static const char* n[kCount] = {"vfs", "spr", "frame", "xbr", "tex", "fx", "sfx", "map", "miss", "loose", "iowait"};
    return n[c];
}

struct Slot {
    std::atomic<uint32_t> n{0};
    std::atomic<uint64_t> us{0};
    std::atomic<uint64_t> bytes{0};
};

inline Slot g_slots[kCount];

// Set on a background thread (the seamless-warp map prepare): its work is not part of any frame, so it is
// left out of the per-frame counters (the hitch log would blame the frame it overlapped).
inline thread_local bool g_background = false;
inline void addBytes(Cat c, uint64_t b) {
    if (!g_background) g_slots[c].bytes.fetch_add(b, std::memory_order_relaxed);
}

// RAII: counts one event of `c` and its wall time.
struct Scope {
    Cat c;
    std::chrono::steady_clock::time_point t0;
    explicit Scope(Cat cat) : c(cat), t0(std::chrono::steady_clock::now()) {}
    ~Scope() {
        if (g_background || c >= kCount) return;  // kCount: cancelled (e.g. a Vfs read that did find its file)
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0);
        g_slots[c].n.fetch_add(1, std::memory_order_relaxed);
        g_slots[c].us.fetch_add(static_cast<uint64_t>(us.count()), std::memory_order_relaxed);
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};

struct Snapshot {
    uint32_t n[kCount];
    uint64_t us[kCount];
    uint64_t bytes[kCount];
};

// Read and reset all counters (called once per frame by the main loop).
inline Snapshot take() {
    Snapshot s{};
    for (int i = 0; i < kCount; ++i) {
        s.n[i] = g_slots[i].n.exchange(0, std::memory_order_relaxed);
        s.us[i] = g_slots[i].us.exchange(0, std::memory_order_relaxed);
        s.bytes[i] = g_slots[i].bytes.exchange(0, std::memory_order_relaxed);
    }
    return s;
}

}  // namespace uaro::prof

namespace uaro::prof {
// Where the game thread is (S. 20.12 logs: 1.6 s and 3.5 s "update" freezes with no asset loads, the cause not seen):
// cheap marks along a frame's update; a watchdog thread names the last one when a frame runs past a second.
inline std::atomic<const char*> g_where{"-"};
inline std::atomic<int64_t> g_frameStartUs{0};  // 0 = between frames (steady clock, microseconds)
inline void where(const char* w) { g_where.store(w, std::memory_order_relaxed); }
inline int64_t nowUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
}  // namespace uaro::prof
