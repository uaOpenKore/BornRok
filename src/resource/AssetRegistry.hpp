#pragma once
#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/Types.hpp"

namespace uaro {

// The warm asset cache (S. 17.12, docs/specs/2026-12-17-warm-cache-design.md). Records about assets that outlive
// the assets themselves, kept on disk in cache/warm/ between sessions.
//
// Phase 1 (this file): PATH records. For each path the VFS was asked for: where it was found the last time (which
// archive and which spelling of the name) or that it is nowhere. A later read goes straight to that archive
// instead of walking every archive of the source chain, and a known-absent path is answered without a search.
// Loose override folders are still probed first by the VFS, so a dropped-in file wins at once.
//
// The hints are only valid for the mount list they were recorded under (archives, their order, size and time):
// any change -- a patch, a new pack -- drops all of them, so a hint never skips a higher-priority archive.

// One mounted archive as the hints know it.
struct ArchiveId {
    std::string path;
    u64 size = 0;
    i64 mtime = 0;
    u8 tag = 0;      // ContentSource
    bool zip = false;
    bool operator==(const ArchiveId& o) const {
        return path == o.path && size == o.size && mtime == o.mtime && tag == o.tag && zip == o.zip;
    }
};

class AssetRegistry {
public:
    enum class Where : u8 { Archive = 0, Loose = 1, Miss = 2 };
    struct PathHint {
        Where where = Where::Miss;
        u16 slot = 0;   // Archive: the mount slot (Vfs::mountIds order)
        u32 bytes = 0;  // the file's size when found (a hint whose read differs is stale)
        // where it is (S. 17.12 «хранить путь к ассету»): the entry name inside the archive -- the spelling that
        // matched (English alias, with or without data/) -- or the loose file's full path; empty for a miss
        std::string path;
    };
    // A path record: the hint + when it was last asked for (S. 17.12: how stale it is).
    struct PathRec {
        PathHint hint;
        i64 lastUsed = 0;     // Unix seconds
        u32 lastSession = 0;
        u32 uses = 0;
    };
    struct Stats {
        u64 records = 0;
        u64 hits = 0;       // read straight from the hinted archive
        u64 knownMiss = 0;  // answered "not there" without a search
        u64 stale = 0;      // the hint did not hold -> searched
        u64 searches = 0;   // full searches (no record)
    };

    AssetRegistry();
    ~AssetRegistry();
    AssetRegistry(const AssetRegistry&) = delete;
    AssetRegistry& operator=(const AssetRegistry&) = delete;

    // The mounts the hints refer to (after every mount). Hints recorded under another list are dropped, records
    // loaded from disk under another list are not taken.
    void bind(std::vector<ArchiveId> ids);
    void unbind();  // Vfs::clear(): no hints until the next bind
    bool bound() const { return bound_.load(std::memory_order_acquire); }

    std::optional<PathHint> findPath(const std::string& key);  // also marks it used now
    void putPath(const std::string& key, const PathHint& h);
    void noteHit() { hits_.fetch_add(1, std::memory_order_relaxed); }
    void noteKnownMiss() { knownMiss_.fetch_add(1, std::memory_order_relaxed); }
    void noteStale() { stale_.fetch_add(1, std::memory_order_relaxed); }
    void noteSearch() { searches_.fetch_add(1, std::memory_order_relaxed); }
    Stats stats() const;
    usize size() const;

    // Map footprints (warm cache, S. 17.12 «прогнозировать хватит ли памяти»): what a map in standby held, measured
    // when it was freed (RAM and video memory that came back), by map name and texture size. Kept in maps.bin, so a
    // neighbour is judged before it is loaded, in later sessions too.
    struct MapFoot {
        u64 ram = 0;
        u64 vram = 0;
        i64 lastUsed = 0;
    };
    std::optional<MapFoot> findMap(const std::string& key) const;
    void putMap(const std::string& key, u64 ram, u64 vram);
    usize mapCount() const;
    std::vector<u8> encodeMaps(i64 now) const;
    bool decodeMaps(const std::vector<u8>& bytes);

    // Persistence: <dir>/paths.bin (+ maps.bin). loadAsync reads it on a background thread and takes its records once they
    // match the bound mounts (now or at the next bind); startAutosave writes every `periodSec`; stop() ends both
    // threads and writes a last time.
    void setDir(const std::string& dir) { dir_ = dir; }
    const std::string& dir() const { return dir_; }
    void loadAsync();
    bool loadNow();
    bool saveNow();
    void requestSave();  // on the autosave thread, soon (map-server disconnect)
    void startAutosave(double periodSec = 300.0);
    void stop();
    u32 session() const { return session_; }

    // The file image (tests): encode the current records, decode into this registry's pending load.
    std::vector<u8> encode(i64 now) const;
    bool decode(const std::vector<u8>& bytes);

    // Records not asked for in 180 days AND in 200 sessions (S. 17.12) go when saved (both: a long break from the game keeps
    // the cache); above kMaxRecords the oldest go.
    static constexpr i64 kStaleSecs = 180ll * 24 * 3600;
    static constexpr u32 kStaleSessions = 200;
    static constexpr usize kMaxRecords = 1600000;  // S. 17.12: ×4 (was 200 000); S. 21.12: ×2 again («теплый кеш увеличим в 2 раза»)

    // Tests: a fixed clock instead of time(nullptr).
    void setClockForTest(i64 now) { testNow_ = now; }

private:
    static constexpr usize kShards = 64;
    struct Shard {
        mutable std::mutex mu;
        std::unordered_map<std::string, PathRec> map;
    };
    Shard& shardOf(const std::string& key);
    i64 now() const;
    void maybeLog();
    void takePending();  // under bindMu_: merge a loaded file whose mounts match the bound ones

    std::array<Shard, kShards> shards_;
    mutable std::mutex mapsMu_;
    std::unordered_map<std::string, MapFoot> maps_;
    std::atomic<bool> bound_{false};
    mutable std::mutex bindMu_;
    std::vector<ArchiveId> ids_;  // what the live records refer to
    // a loaded file waiting for a matching bind
    bool pendingReady_ = false;
    std::vector<ArchiveId> pendingIds_;
    std::vector<std::pair<std::string, PathRec>> pending_;
    u32 session_ = 1;

    std::atomic<u64> hits_{0}, knownMiss_{0}, stale_{0}, searches_{0};
    std::atomic<i64> nextLog_{0};
    i64 testNow_ = 0;

    std::string dir_;
    std::thread loader_;
    std::thread saver_;
    std::mutex saveMu_;  // one write at a time
    std::mutex wakeMu_;
    std::condition_variable wake_;
    bool stopping_ = false;
    bool saveSoon_ = false;
};

}  // namespace uaro
