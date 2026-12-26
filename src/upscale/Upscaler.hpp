#pragma once
// Lazy neural x2 upscale (S. 20.12, docs/specs/2026-12-20-lazy-upscale-design.md): waifu2x cunet x2, denoise 3 --
// the model S. made the HD packs with -- on ncnn's own Vulkan device, on one background thread, only while the machine has room (system CPU < 80 %, our GPU
// load < 80 %, video memory under its limit), only for the images in use now. Results go to a disk cache of their
// own (cache/upscale) that never ages out; the owner swaps its texture in when a result is ready.
//
// The upscaled image is twice as dense but stands for the same image: owners keep the LOGICAL size (sprite frame
// size, anchors, UVs) and only the texture changes (S. 20.12 «движок должен учитывать масштаб»).
//
// PC only (Windows / Linux / macOS / ChromeOS). Built without ncnn (CLIENT_WITH_UPSCALE unset: Android, consoles,
// Windows ARM) every call is a no-op and available() is false.
#include <cstdint>
#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "core/Types.hpp"
#include "core/thread/ThreadRole.hpp"
#include "resource/TexDiskCache.hpp"

namespace uaro::upscale {

// Bump when the model or the pre/post-processing changes: every kept result is then another key.
constexpr u32 kModelVersion = 1;
// Upscale factor, Settings "Upscale Size" (S. 20.12): x2, x4 = the x2 net run twice (the default since S. 22.12), x8 =
// three times (S. 22.12). Read when a job is queued; results of each are kept apart (modelKey).
inline std::atomic<int> g_scale{4};
inline int scale() {
    const int s = g_scale.load(std::memory_order_relaxed);
    return s >= 8 ? 8 : s >= 4 ? 4 : 2;
}
// The engine (S. 21.12 «давай»): 0 Auto (DirectML on Windows when ml/ is beside the exe, else ncnn Vulkan), 1 ncnn
// Vulkan, 2 DirectML. Read once when the engine starts (game.cfg `upscale_engine`; a change applies after a restart).
inline std::atomic<int> g_backend{0};
// The writable data folder: the DirectML runtime inside the exe (onnxruntime.dll, DirectML.dll, the ONNX model -- RCDATA
// resources, S. 21.12 «только ехе») is written out to <it>/cache/ml/<tag>/ and loaded from there. Set before the
// service starts. (UARO_UPSCALE_ORT_TEST: <it>/ml/libonnxruntime.so + the model, no resources.)
inline std::string g_runtimeDir;
// What the owners fold into a result's cache key: the model version and the factor (x4 has its own entries).
inline u32 modelKey() { return kModelVersion | (scale() == 8 ? 0x80u : scale() == 4 ? 0x40u : 0u); }
// The block format the sprites' / effects' / UI's results are kept and uploaded in when their size is whole 4x4
// blocks (a bc::Format): BC7 (S. 20.12 «Б», near-lossless, a quarter of RGBA8), BC3 on a GPU without BC7 (S. 20.12
// «если БЦ7 не поддерживается использовать БЦ3»), 0 = RGBA8 (neither). Set by the game thread from bgfx caps.
inline std::atomic<u8> g_upFmt{0};
// An asset's lasting name -> Job::src. Not the pixels, not the factor: when either changes, the same source comes with
// another key and its old result is deleted (S. 20.12: the cache expires on an asset change or a factor change).
inline u64 sourceId(const std::string& name) {
    return name.empty() ? 0 : texcache::keyOf('I', reinterpret_cast<const u8*>(name.data()), name.size(), 0);
}

// What the owners ask for. A group's results are taken by its owner; dropGroup forgets the group's queue.
// kUi: effects / icons / UI art. kHistory (internal): the session history (S. 21.12 «если локация меняется, то была
// история для этой сессии для апскейла») -- what an owner dropped (a location left, the sprite cache cleared) is not
// thrown away but runs last, when nothing else waits; its results only go to the disk cache (no owner takes them).
enum Group : u32 { kSprites = 0, kMap = 1, kUi = 2, kHistory = 3, kGroups = 4 };

// Queue order (S. 20.12, lower first): 1 the own character's sprites, 2 the location's textures (ground + models),
// 3 its mobs, 4 its NPCs, 5 other players seen, 6 icons and effects, 7 emotions, 8 the neighbour maps' assets.
// Guild emblems (S. 20.12 «на 2 позицию») come before the location's textures: one queue per priority runs in order,
// so sharing the location's place left them behind its hundreds of textures.
// Mobs before the location's ground and models (S. 20.12 «спрайты мобов поставить выше текстур земли»).
// NPCs before the location's textures, after the mobs (S. 21.12 «апскейл нпц нужно поставить над текстурами, за мобами»).
// Other players before the mobs (S. 21.12 «других игроков над мобами»).
// Item / skill / status icons after the NPCs, before the location's textures; effects stay after them (S. 21.12).
enum Prio : int { kPrioOwn = 0, kPrioEmblem = 1, kPrioPc = 2, kPrioMob = 3, kPrioNpc = 4, kPrioIcon = 5, kPrioMap = 6,
                  kPrioFx = 7, kPrioEmote = 8, kPrioNeighbour = 9,
                  // everything else used in the game -- the window art, the minimap, NPC illustrations, the world map:
                  // after the neighbour maps (S. 21.12 «за соседними картами остальные ассеты»)
                  kPrioRest = 10,
                  kPrioHistory = 100 };  // the session history: after everything (internal)
// The priority a sprite frame drawn now is queued with: set by GameScene around each actor it draws (game thread).
inline int g_spritePrio = kPrioFx;

// The lazy x2 waits from this share of the Max VRAM limit on (its results are textures too).
inline constexpr float kVramMax = 0.90f;

// Gate inputs, written by the game thread every frame (Application::run).
struct Load {
    std::atomic<float> gpuBusy{0.0f};    // our frame's GPU time / frame time
    std::atomic<float> vramShare{0.0f};  // used / the Max VRAM limit (0 = no limit known)
    std::atomic<bool> paused{true};      // no work (until the first frames; a minimized window works too, S. 20.12)
    // The world's original textures, with their relief, are still being prepared or uploaded: the x2 waits, they go
    // first (S. 25.12 «апскейлер должен ждать»). What is kept on disk comes in all the same.
    std::atomic<bool> originals{false};
    std::atomic<bool> minimized{false};  // nothing to stutter: tiles back to back, no frame pacing (S. 20.12)
    std::atomic<float> frameMs{33.3f};   // the frame time the fps cap allows (a tile should take under half of it)
    std::atomic<bool> late{false};       // the fps (averaged over ~10 frames) fell over 10 % under the cap: the x2 backs
                                         // off (S. 20.12: «фпс мог падать до 10%»)
    std::atomic<bool> headroom{false};   // the fps is within 5 % of the cap: one more tile a frame may go
    // The GPU time a frame leaves free (ms): the frame interval (vsync step) minus the game's own GPU time, both
    // averaged; tiles go into it (S. 20.12: «апскейл в окне считает запас по видеокарте, а не по FPS»). <0: unknown
    std::atomic<float> gpuFreeMs{-1.0f};
    std::atomic<float> gameGpuMs{-1.0f};  // the game's own GPU time a frame, averaged (tile frames left out); <0: unknown
    std::atomic<u64> tileFrame{0};       // the frame the last tile ran in: the game's GPU time is taken from the others
                                         // (a tile on the GPU at the same time stretches the game's own timers)
    std::atomic<float> lastTileMs{0.0f};  // how long the last tile took (the hitch line, S. 21.12)
    std::atomic<u64> tilesUs{0};         // time all the tiles took so far: their share of the counter's GPU load
    std::atomic<u64> frames{0};          // frames presented: a few tiles a frame at most, as many as the fps allows
                                         // (the GPU is shared with the game: back-to-back tiles held its frames
                                         // 30-110 ms, S. 20.12 log)
};
Load& load();

struct Job {
    u32 group = kSprites;
    std::string tag;       // the owner's id of the image (one queued per tag)
    u64 key = 0;           // the result's key in the upscale cache
    char keyKind = 0;      // set with key 0: the cache thread makes the key, texcache::keyOf(keyKind, rgba, keyVariant)
    u64 keyVariant = 0;    // (reading 12 MB through two checksums on the game thread is a hitch)
    std::vector<u8> rgba;  // the source, RGBA8 straight alpha
    int w = 0, h = 0;
    int prio = 0;          // lower first
    int scale = 0;         // 4: always x4 (guild emblems, S. 20.12); else push sets the factor of the moment (2 or 4)
    u64 src = 0;           // which asset this is (sourceId; 0 = unnamed): its older result expires (S. 20.12)
    // Optional, run on the upscale thread after the x2: turns e.rgba (w*2 x h*2) into what the owner uploads
    // (mips + BC for a map texture). What it leaves in the entry is what the cache keeps.
    std::function<void(texcache::Entry&)> finish;
    // Optional: the relief (normal + height) made of the enlarged picture, before finish, or of a kept one that has none
    // yet (S. 25.12). Kept on disk beside it under reliefKey(key) and handed over in Done::relief.
    std::function<texcache::Entry(const texcache::Entry&)> relief;
    bool reliefOnly = false;  // the owner has the picture already: only its relief, and only when the picture is kept
};
// Bump when the relief is made another way: the kept ones are made again from the kept pictures.
inline constexpr u64 kReliefVersion = 2;  // 2: models' finer
inline u64 reliefKey(u64 key) {
    return texcache::keyOf('Y', reinterpret_cast<const u8*>(&key), sizeof key, kReliefVersion);
}
struct Done {
    u32 group = 0;
    u32 epoch = 0;          // the group's epoch when the job was queued (stale ones are already dropped)
    std::string tag;
    texcache::Entry e;      // e.w/e.h = the upscaled size; e.rgba or e.chain as finish left it
    bool fromCache = false;
    texcache::Entry relief;  // the picture's relief, or empty; it may also come later on its own (e.w == 0 then)
};

struct Stats {
    u64 queued = 0, done = 0, cached = 0, failed = 0, dropped = 0;
    u64 history = 0;  // session-history results kept on disk (S. 21.12)
    u64 waitMs = 0;   // time spent waiting for the machine to have room
    u64 workMs = 0;   // time spent upscaling
    u64 pixels = 0;   // source pixels upscaled
    u64 tiles = 0;    // tiles run
    u64 maxTileMs = 0;  // the longest one (what a frame can wait for it)
    u64 expired = 0;    // older results deleted: their asset or the factor changed (S. 20.12)
};

// Results / sources nobody wants any more, freed on a thread of their own: a map's x4 textures are 5-22 MB each, and
// giving hundreds of MB back to the system takes the game thread a visible part of a second.
template <class T>
void freeLater(std::vector<T>&& v) {
    if (v.empty()) return;
    std::thread([old = std::move(v)]() mutable {
        configureCurrentThread(ThreadRole::Background, "upscale free");
        old.clear();
    }).detach();
}

// Built with ncnn (the PC builds).
bool available();

// One per process. Everything is thread-safe.
class Service {
public:
    static Service& get();
    ~Service();
    // Stop the thread and free the engine; call before exit (Application::run's teardown), while ncnn is alive.
    void shutdown();

    // The disk cache (made if missing) and its cap; no work until setEnabled(true). Call once.
    void open(const std::string& cacheDir, u64 limitBytes);
    void setLimit(u64 limitBytes);
    // On: the thread starts (first time: ncnn and the model are set up on it). Off: the queues are dropped and the
    // thread idles; results already kept stay on disk.
    void setEnabled(bool on);
    bool enabled() const { return enabled_.load(); }
    bool ready() const { return ready_.load(); }   // the engine is up
    bool broken() const { return broken_.load(); }  // no usable Vulkan device: stays off for this run
    std::string device() const;

    // Queue an image (no-op while off / broken, or when `tag` is already queued in its group). The kept result is
    // looked up first, so an image upscaled once comes back at once, without waiting for room.
    void push(Job j);
    bool queued(u32 group, const std::string& tag) const;
    // Results ready for `group`, at most `max` (only those whose tag starts with `prefix`, when given: one map's).
    void takeDone(u32 group, std::vector<Done>& out, usize max, const std::string& prefix = {},
                  usize maxBytes = SIZE_MAX);  // stops once this many bytes are out (at least one result)
    // Forget the jobs and results of `group` whose tag starts with `prefix` (a map freed or re-queued).
    void dropTags(u32 group, const std::string& prefix);
    // Forget `group`'s queue and its results not taken yet (a map change); returns the new epoch.
    u32 dropGroup(u32 group);
    u32 epoch(u32 group) const;
    usize pending() const;
    usize historyPending() const;  // the textures of maps left behind, worked on when nothing else waits
    // A map's results come from the disk far faster than it uploads them (S. 25.12 log: 10 GB waiting in RAM, freezes
    // all the while): one with kOwnerHold bytes of them not taken yet gets no more until it takes some, the others go
    // on. Its feeder asks feedOn before each file: false while enough of its images wait to be looked up.
    static constexpr usize kOwnerHold = 128u << 20;
    bool feedOn(const std::string& prefix) const;
    usize heldBytes() const;  // results of all maps not taken yet

    texcache::Store& store() { return store_; }
    Stats stats() const;
    // "upscale: on, 12 queued, 340 done (120 from cache), waited 3.2 s for room, 2.1 GB / 60 GB kept"
    std::string statusLine() const;

private:
    Service() = default;
    struct Impl;
    Impl* impl();
    void run();
    void probeRun();
    void keepRun();

    texcache::Store store_;
    std::atomic<bool> enabled_{false}, ready_{false}, broken_{false};
    Impl* impl_ = nullptr;
};

// The x2 itself, on the calling thread (the service's thread and tests). `mayGo` is asked before every tile: false
// aborts (returns false). Returns false without a usable engine. `rows`: in, how many source rows `out` holds already;
// out, after an abort, how many it holds now (whole bands).
bool upscaleNow(const u8* rgba, int w, int h, std::vector<u8>& out, const std::function<bool()>& mayGo,
                int* rows = nullptr);
// Set up the engine on the calling thread (the one that will call upscaleNow); `why` says what failed.
bool initEngine(std::string& why, std::string& device);
void shutdownEngine();

}  // namespace uaro::upscale
