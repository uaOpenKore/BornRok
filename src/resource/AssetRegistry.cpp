#include "resource/AssetRegistry.hpp"

#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <system_error>

#include "core/Log.hpp"

namespace uaro {

namespace {

constexpr u32 kMagic = 0x43575242;  // "BRWC"
constexpr u32 kVersion = 1;

void putU8(std::vector<u8>& v, u8 x) { v.push_back(x); }
void putU16(std::vector<u8>& v, u16 x) {
    v.push_back(static_cast<u8>(x));
    v.push_back(static_cast<u8>(x >> 8));
}
void putU32(std::vector<u8>& v, u32 x) {
    for (int i = 0; i < 4; ++i) v.push_back(static_cast<u8>(x >> (8 * i)));
}
void putU64(std::vector<u8>& v, u64 x) {
    for (int i = 0; i < 8; ++i) v.push_back(static_cast<u8>(x >> (8 * i)));
}
void putStr(std::vector<u8>& v, const std::string& s) {
    putU32(v, static_cast<u32>(s.size()));
    v.insert(v.end(), s.begin(), s.end());
}

struct Reader {
    const u8* p;
    usize n;
    usize at = 0;
    bool ok = true;
    bool need(usize k) {
        if (!ok || n - at < k) ok = false;
        return ok;
    }
    u8 u8_() { return need(1) ? p[at++] : 0; }
    u16 u16_() {
        if (!need(2)) return 0;
        const u16 x = static_cast<u16>(p[at] | (p[at + 1] << 8));
        at += 2;
        return x;
    }
    u32 u32_() {
        if (!need(4)) return 0;
        u32 x = 0;
        for (int i = 0; i < 4; ++i) x |= static_cast<u32>(p[at + i]) << (8 * i);
        at += 4;
        return x;
    }
    u64 u64_() {
        if (!need(8)) return 0;
        u64 x = 0;
        for (int i = 0; i < 8; ++i) x |= static_cast<u64>(p[at + i]) << (8 * i);
        at += 8;
        return x;
    }
    std::string str() {
        const u32 len = u32_();
        if (!need(len)) return {};
        std::string s(reinterpret_cast<const char*>(p + at), len);
        at += len;
        return s;
    }
};

u32 crcOf(const u8* p, usize n) {
    uLong c = crc32(0L, Z_NULL, 0);
    while (n > 0) {  // crc32 takes a uInt length
        const uInt k = static_cast<uInt>(std::min<usize>(n, 1u << 30));
        c = crc32(c, p, k);
        p += k;
        n -= k;
    }
    return static_cast<u32>(c);
}

}  // namespace

AssetRegistry::AssetRegistry() = default;

AssetRegistry::~AssetRegistry() {
    {
        std::lock_guard<std::mutex> l(wakeMu_);
        stopping_ = true;
    }
    wake_.notify_all();
    if (loader_.joinable()) loader_.join();
    if (saver_.joinable()) saver_.join();
}

AssetRegistry::Shard& AssetRegistry::shardOf(const std::string& key) {
    return shards_[std::hash<std::string>{}(key) % kShards];
}

i64 AssetRegistry::now() const {
    if (testNow_) return testNow_;
    return static_cast<i64>(std::time(nullptr));
}

void AssetRegistry::bind(std::vector<ArchiveId> ids) {
    std::lock_guard<std::mutex> l(bindMu_);
    if (ids != ids_) {
        // another mount list: a hint might now skip a higher-priority archive -> all go
        usize dropped = 0;
        for (Shard& s : shards_) {
            std::lock_guard<std::mutex> sl(s.mu);
            dropped += s.map.size();
            s.map.clear();
        }
        if (dropped) log::info("[warm] mounts changed: {} path hints dropped", dropped);
        ids_ = std::move(ids);
    }
    bound_.store(true, std::memory_order_release);
    takePending();
}

void AssetRegistry::unbind() { bound_.store(false, std::memory_order_release); }

void AssetRegistry::takePending() {
    if (!pendingReady_ || !bound_.load(std::memory_order_acquire)) return;
    pendingReady_ = false;
    if (pendingIds_ != ids_) {
        log::info("[warm] cache/warm/paths.bin was made with other content packs: {} path hints not used",
                  pending_.size());
        pending_.clear();
        return;
    }
    usize taken = 0;
    for (auto& [key, rec] : pending_) {
        Shard& s = shardOf(key);
        std::lock_guard<std::mutex> sl(s.mu);
        if (s.map.emplace(key, rec).second) ++taken;  // what this session found already wins
    }
    log::info("[warm] {} path hints taken from cache/warm/paths.bin", taken);
    pending_.clear();
    pending_.shrink_to_fit();
}

std::optional<AssetRegistry::PathHint> AssetRegistry::findPath(const std::string& key) {
    maybeLog();
    Shard& s = shardOf(key);
    std::lock_guard<std::mutex> l(s.mu);
    auto it = s.map.find(key);
    if (it == s.map.end()) return std::nullopt;
    it->second.lastUsed = now();
    it->second.lastSession = 0;  // this session (numbered when saved)
    ++it->second.uses;
    return it->second.hint;
}

void AssetRegistry::putPath(const std::string& key, const PathHint& h) {
    if (!bound()) return;
    Shard& s = shardOf(key);
    std::lock_guard<std::mutex> l(s.mu);
    PathRec& r = s.map[key];
    r.hint = h;
    r.lastUsed = now();
    r.lastSession = 0;
    ++r.uses;
}

usize AssetRegistry::size() const {
    usize n = 0;
    for (const Shard& s : shards_) {
        std::lock_guard<std::mutex> l(s.mu);
        n += s.map.size();
    }
    return n;
}

AssetRegistry::Stats AssetRegistry::stats() const {
    Stats st;
    st.records = size();
    st.hits = hits_.load(std::memory_order_relaxed);
    st.knownMiss = knownMiss_.load(std::memory_order_relaxed);
    st.stale = stale_.load(std::memory_order_relaxed);
    st.searches = searches_.load(std::memory_order_relaxed);
    return st;
}

void AssetRegistry::maybeLog() {
    if (testNow_) return;
    const i64 t = now();
    i64 due = nextLog_.load(std::memory_order_relaxed);
    if (due == 0) {
        nextLog_.compare_exchange_strong(due, t + 60);
        return;
    }
    if (t < due || !nextLog_.compare_exchange_strong(due, t + 60)) return;
    const Stats st = stats();
    log::info("[warm] paths: {} records; reads by hint {}, known absent {}, stale hints {}, full searches {}",
              st.records, st.hits, st.knownMiss, st.stale, st.searches);
}

std::optional<AssetRegistry::MapFoot> AssetRegistry::findMap(const std::string& key) const {
    std::lock_guard<std::mutex> l(mapsMu_);
    const auto it = maps_.find(key);
    if (it == maps_.end()) return std::nullopt;
    return it->second;
}

void AssetRegistry::putMap(const std::string& key, u64 ram, u64 vram) {
    std::lock_guard<std::mutex> l(mapsMu_);
    maps_[key] = MapFoot{ram, vram, now()};
}

usize AssetRegistry::mapCount() const {
    std::lock_guard<std::mutex> l(mapsMu_);
    return maps_.size();
}

namespace {
constexpr u32 kMapsMagic = 0x464d5242;  // "BRMF"
constexpr u32 kMapsVersion = 1;
}  // namespace

std::vector<u8> AssetRegistry::encodeMaps(i64 t) const {
    std::vector<std::pair<std::string, MapFoot>> recs;
    {
        std::lock_guard<std::mutex> l(mapsMu_);
        recs.assign(maps_.begin(), maps_.end());
    }
    recs.erase(std::remove_if(recs.begin(), recs.end(),
                              [&](const auto& kv) { return t - kv.second.lastUsed > 2 * kStaleSecs; }),
               recs.end());
    std::vector<u8> v;
    putU32(v, kMapsMagic);
    putU32(v, kMapsVersion);
    putU32(v, static_cast<u32>(recs.size()));
    for (const auto& [key, f] : recs) {
        putStr(v, key);
        putU64(v, f.ram);
        putU64(v, f.vram);
        putU64(v, static_cast<u64>(f.lastUsed));
    }
    putU32(v, crcOf(v.data(), v.size()));
    return v;
}

bool AssetRegistry::decodeMaps(const std::vector<u8>& bytes) {
    if (bytes.size() < 16) return false;
    const usize body = bytes.size() - 4;
    Reader tail{bytes.data() + body, 4};
    if (tail.u32_() != crcOf(bytes.data(), body)) return false;
    Reader r{bytes.data(), body};
    if (r.u32_() != kMapsMagic || r.u32_() != kMapsVersion) return false;
    const u32 n = r.u32_();
    if (!r.ok || n > 100000) return false;
    std::vector<std::pair<std::string, MapFoot>> recs;
    for (u32 i = 0; i < n && r.ok; ++i) {
        std::string key = r.str();
        MapFoot f;
        f.ram = r.u64_();
        f.vram = r.u64_();
        f.lastUsed = static_cast<i64>(r.u64_());
        recs.emplace_back(std::move(key), f);
    }
    if (!r.ok || r.at != body) return false;
    std::lock_guard<std::mutex> l(mapsMu_);
    for (auto& [k, f] : recs) maps_.emplace(k, f);  // measured this session already: that one wins
    return true;
}

// ---- file ---------------------------------------------------------------------------------------------------

std::vector<u8> AssetRegistry::encode(i64 t) const {
    std::vector<std::pair<std::string, PathRec>> recs;
    for (const Shard& s : shards_) {
        std::lock_guard<std::mutex> l(s.mu);
        for (const auto& kv : s.map) recs.push_back(kv);
    }
    for (auto& kv : recs)
        if (kv.second.lastSession == 0) kv.second.lastSession = session_;
    // the stale ones go: not asked for in 180 days AND in 200 sessions
    recs.erase(std::remove_if(recs.begin(), recs.end(),
                              [&](const auto& kv) {
                                  return t - kv.second.lastUsed > kStaleSecs &&
                                         session_ >= kv.second.lastSession + kStaleSessions;
                              }),
               recs.end());
    if (recs.size() > kMaxRecords) {  // the oldest go
        std::nth_element(recs.begin(), recs.begin() + static_cast<std::ptrdiff_t>(kMaxRecords), recs.end(),
                         [](const auto& a, const auto& b) { return a.second.lastUsed > b.second.lastUsed; });
        recs.resize(kMaxRecords);
    }
    std::vector<u8> v;
    v.reserve(64 + recs.size() * 80);
    putU32(v, kMagic);
    putU32(v, kVersion);
    putU32(v, session_);
    std::vector<ArchiveId> ids;
    {
        std::lock_guard<std::mutex> l(bindMu_);
        ids = ids_;
    }
    putU32(v, static_cast<u32>(ids.size()));
    for (const ArchiveId& a : ids) {
        putStr(v, a.path);
        putU64(v, a.size);
        putU64(v, static_cast<u64>(a.mtime));
        putU8(v, a.tag);
        putU8(v, a.zip ? 1 : 0);
    }
    putU32(v, static_cast<u32>(recs.size()));
    for (const auto& [key, r] : recs) {
        putStr(v, key);
        putU8(v, static_cast<u8>(r.hint.where));
        putU16(v, r.hint.slot);
        putU32(v, r.hint.bytes);
        putStr(v, r.hint.path);
        putU64(v, static_cast<u64>(r.lastUsed));
        putU32(v, r.lastSession);
        putU32(v, r.uses);
    }
    putU32(v, crcOf(v.data(), v.size()));
    return v;
}

bool AssetRegistry::decode(const std::vector<u8>& bytes) {
    if (bytes.size() < 16) return false;
    const usize body = bytes.size() - 4;
    Reader tail{bytes.data() + body, 4};
    if (tail.u32_() != crcOf(bytes.data(), body)) return false;
    Reader r{bytes.data(), body};
    if (r.u32_() != kMagic || r.u32_() != kVersion) return false;
    const u32 sess = r.u32_();
    const u32 nIds = r.u32_();
    if (!r.ok || nIds > 4096) return false;
    std::vector<ArchiveId> ids(nIds);
    for (ArchiveId& a : ids) {
        a.path = r.str();
        a.size = r.u64_();
        a.mtime = static_cast<i64>(r.u64_());
        a.tag = r.u8_();
        a.zip = r.u8_() != 0;
    }
    const u32 n = r.u32_();
    if (!r.ok || n > kMaxRecords * 2) return false;
    std::vector<std::pair<std::string, PathRec>> recs;
    recs.reserve(n);
    for (u32 i = 0; i < n && r.ok; ++i) {
        std::string key = r.str();
        PathRec rec;
        const u8 w = r.u8_();
        if (w > static_cast<u8>(Where::Miss)) return false;
        rec.hint.where = static_cast<Where>(w);
        rec.hint.slot = r.u16_();
        rec.hint.bytes = r.u32_();
        rec.hint.path = r.str();
        rec.lastUsed = static_cast<i64>(r.u64_());
        rec.lastSession = r.u32_();
        rec.uses = r.u32_();
        if (rec.hint.where == Where::Archive && rec.hint.slot >= nIds) continue;
        recs.emplace_back(std::move(key), rec);
    }
    if (!r.ok || r.at != body) return false;
    std::lock_guard<std::mutex> l(bindMu_);
    session_ = sess + 1;
    pendingIds_ = std::move(ids);
    pending_ = std::move(recs);
    pendingReady_ = true;
    takePending();
    return true;
}

namespace {
std::optional<std::vector<u8>> readAll(const std::string& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return std::nullopt;
    const std::streamsize sz = in.tellg();
    in.seekg(0);
    std::vector<u8> bytes(static_cast<usize>(std::max<std::streamsize>(sz, 0)));
    if (sz > 0 && !in.read(reinterpret_cast<char*>(bytes.data()), sz)) return std::nullopt;
    return bytes;
}

bool writeAtomic(const std::string& path, const std::vector<u8>& v) {
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out || !out.write(reinterpret_cast<const char*>(v.data()), static_cast<std::streamsize>(v.size()))) {
            log::warn("[warm] could not write {}", tmp);
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        log::warn("[warm] could not replace {}: {}", path, ec.message());
        return false;
    }
    return true;
}
}  // namespace

bool AssetRegistry::loadNow() {
    if (dir_.empty()) return false;
    if (auto mb = readAll(dir_ + "/maps.bin")) {
        if (decodeMaps(*mb)) log::info("[warm] read cache/warm/maps.bin: {} map footprints", mapCount());
        else log::warn("[warm] cache/warm/maps.bin is damaged or of an older format: ignored");
    }
    const auto t0 = std::chrono::steady_clock::now();
    const std::string path = dir_ + "/paths.bin";
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        log::info("[warm] no cache/warm/paths.bin yet: a cold start");
        return false;
    }
    const std::streamsize sz = in.tellg();
    in.seekg(0);
    std::vector<u8> bytes(static_cast<usize>(std::max<std::streamsize>(sz, 0)));
    if (sz > 0 && !in.read(reinterpret_cast<char*>(bytes.data()), sz)) return false;
    if (!decode(bytes)) {
        log::warn("[warm] cache/warm/paths.bin is damaged or of an older format: ignored (a cold start)");
        return false;
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0);
    log::info("[warm] read cache/warm/paths.bin ({} KB, session {}) in {} ms", bytes.size() / 1024, session_,
              ms.count());
    return true;
}

void AssetRegistry::loadAsync() {
    if (loader_.joinable()) return;
    loader_ = std::thread([this] { loadNow(); });
}

bool AssetRegistry::saveNow() {
    if (dir_.empty()) return false;
    std::lock_guard<std::mutex> l(saveMu_);
    std::error_code ec;
    std::filesystem::create_directories(dir_, ec);
    const i64 t = now();
    bool ok = true;
    if (mapCount() > 0) ok = writeAtomic(dir_ + "/maps.bin", encodeMaps(t)) && ok;
    {
        // nothing bound yet = nothing that could be checked against the mounts
        std::lock_guard<std::mutex> bl(bindMu_);
        if (ids_.empty()) return false;
    }
    return writeAtomic(dir_ + "/paths.bin", encode(t)) && ok;
}

void AssetRegistry::requestSave() {
    {
        std::lock_guard<std::mutex> l(wakeMu_);
        saveSoon_ = true;
    }
    wake_.notify_all();
}

void AssetRegistry::startAutosave(double periodSec) {
    if (saver_.joinable()) return;
    saver_ = std::thread([this, periodSec] {
        std::unique_lock<std::mutex> l(wakeMu_);
        for (;;) {
            wake_.wait_for(l, std::chrono::duration<double>(periodSec), [this] { return stopping_ || saveSoon_; });
            if (stopping_) return;
            saveSoon_ = false;
            l.unlock();
            saveNow();
            l.lock();
        }
    });
}

void AssetRegistry::stop() {
    {
        std::lock_guard<std::mutex> l(wakeMu_);
        stopping_ = true;
    }
    wake_.notify_all();
    if (loader_.joinable()) loader_.join();
    if (saver_.joinable()) saver_.join();
    if (saveNow()) {
        const Stats st = stats();
        log::info("[warm] saved cache/warm/paths.bin: {} records; this session reads by hint {}, known absent {}, "
                  "stale hints {}, full searches {}",
                  st.records, st.hits, st.knownMiss, st.stale, st.searches);
    }
}

}  // namespace uaro
