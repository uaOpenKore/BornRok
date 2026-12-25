#include "resource/TexDiskCache.hpp"

#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "core/Log.hpp"

namespace uaro::texcache {
namespace fsys = std::filesystem;

namespace {
constexpr u32 kMagic = 0x43585455;  // "UTXC"
constexpr usize kHeader = 4 + 4 + 2 + 2 + 1 + 4 + 4 + 4 + 4 + 4;
// The version word: low 16 bits = kFormatVersion (also in the keys); kHasUp = 8 more header bytes, the upKey
// (S. 20.12). Files written before it have no flag and read with upKey 0.
constexpr u32 kHasUp = 0x10000;

u64 mix(u64 x) {  // splitmix64 finaliser
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}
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
u32 adlerOf(const u8* p, usize n) {
    uLong c = adler32(0L, Z_NULL, 0);
    while (n > 0) {
        const uInt k = static_cast<uInt>(std::min<usize>(n, 1u << 30));
        c = adler32(c, p, k);
        p += k;
        n -= k;
    }
    return static_cast<u32>(c);
}
void put32(u8*& p, u32 x) {
    for (int i = 0; i < 4; ++i) *p++ = static_cast<u8>(x >> (8 * i));
}
void put16(u8*& p, u16 x) {
    *p++ = static_cast<u8>(x);
    *p++ = static_cast<u8>(x >> 8);
}
u32 get32(const u8* p) { return u32(p[0]) | (u32(p[1]) << 8) | (u32(p[2]) << 16) | (u32(p[3]) << 24); }
u16 get16(const u8* p) { return static_cast<u16>(p[0] | (p[1] << 8)); }
i64 nowTicks() { return static_cast<i64>(fsys::file_time_type::clock::now().time_since_epoch().count()); }
bool parseKey(const std::string& stem, u64& key) {
    if (stem.size() != 16) return false;
    key = 0;
    for (char c : stem) {
        int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
        if (d < 0) return false;
        key = (key << 4) | static_cast<u64>(d);
    }
    return true;
}
}  // namespace

u64 keyOf(char kind, const u8* data, usize n, u64 variant) {
    const u64 content = (static_cast<u64>(crcOf(data, n)) << 32) | adlerOf(data, n);
    return mix(content ^ mix(static_cast<u64>(n) * 31 + static_cast<u8>(kind)) ^ mix(variant + kFormatVersion * 0x1000193ull));
}

Store::~Store() {
    if (scanThread_.joinable()) scanThread_.join();
}

void Store::setLimit(u64 limitBytes) {
    std::lock_guard lk(mu_);
    limit_ = limitBytes;
    evictLocked();
}

bool Store::full() const {
    std::lock_guard lk(mu_);
    return total_ >= limit_;
}

void Store::open(const std::string& dir, u64 limitBytes, bool scanAsync) {
    dir_ = dir;
    limit_ = limitBytes;
    std::error_code ec;
    fsys::create_directories(dir_, ec);
    if (scanAsync) scanThread_ = std::thread([this] { scan(); });
    else scan();
}

std::string Store::pathOf(u64 key) const {
    char name[24];
    std::snprintf(name, sizeof name, "%016llx", static_cast<unsigned long long>(key));
    return dir_ + "/" + std::string(name, 2) + "/" + name + ".bin";
}

void Store::scan() {
    std::unordered_map<u64, Rec> found;
    std::error_code ec;
    for (fsys::recursive_directory_iterator it(dir_, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const fsys::path p = it->path();
        if (p.extension() == ".tmp") {  // a write cut short
            fsys::remove(p, ec);
            continue;
        }
        u64 key = 0;
        if (p.extension() != ".bin" || !parseKey(p.stem().string(), key)) continue;
        const u64 size = it->file_size(ec);
        const auto t = it->last_write_time(ec);
        found[key] = {size, static_cast<i64>(t.time_since_epoch().count())};
    }
    std::lock_guard lk(mu_);
    for (auto& [k, r] : found)
        if (!recs_.count(k)) {  // one put meanwhile is newer
            recs_[k] = r;
            total_ += r.size;
        }
    scanned_ = true;
    evictLocked();
}

bool Store::usedBefore(u64 key, i64 ticks) const {
    std::lock_guard lk(mu_);
    const auto it = recs_.find(key);
    return it == recs_.end() || it->second.used < ticks;
}

void Store::note(u64 key, u64 size, i64 used) {
    std::lock_guard lk(mu_);
    auto [it, fresh] = recs_.try_emplace(key);
    if (!fresh) total_ -= it->second.size;
    it->second = {size, used};
    total_ += size;
    evictLocked();
}

void Store::remove(u64 key) {
    if (dir_.empty()) return;
    {
        std::lock_guard lk(mu_);
        auto it = recs_.find(key);
        if (it == recs_.end()) return;
        total_ -= it->second.size;
        recs_.erase(it);
    }
    std::error_code ec;
    fsys::remove(pathOf(key), ec);
}

void Store::forget(u64 key) {
    std::lock_guard lk(mu_);
    if (auto it = recs_.find(key); it != recs_.end()) {
        total_ -= it->second.size;
        recs_.erase(it);
    }
}

void Store::evictLocked() {
    if (keepAll_ || !scanned_ || total_ <= limit_) return;
    std::vector<std::pair<i64, u64>> order;  // last use, key
    order.reserve(recs_.size());
    for (const auto& [k, r] : recs_) order.push_back({r.used, k});
    std::sort(order.begin(), order.end());
    const u64 target = limit_ - limit_ / 10;  // to 90%: not one file at a time
    std::error_code ec;
    for (const auto& [t, k] : order) {
        if (total_ <= target) break;
        fsys::remove(pathOf(k), ec);
        total_ -= recs_[k].size;
        recs_.erase(k);
        ++evicted;
    }
}

std::optional<Entry> Store::get(u64 key) {
    if (dir_.empty()) return std::nullopt;
    const std::string path = pathOf(key);
    const auto t0 = std::chrono::steady_clock::now();
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        ++misses;
        return std::nullopt;
    }
    const std::streamsize sz = in.tellg();
    std::vector<u8> b(static_cast<usize>(std::max<std::streamsize>(sz, 0)));
    in.seekg(0);
    const bool readOk = sz > 0 && static_cast<bool>(in.read(reinterpret_cast<char*>(b.data()), sz));
    in.close();
    const u32 ms = static_cast<u32>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    for (u32 was = slowestMs; ms > was && !slowestMs.compare_exchange_weak(was, ms);) {}
    auto bad = [&] {
        std::error_code ec;
        fsys::remove(path, ec);
        forget(key);
        ++misses;
        return std::nullopt;
    };
    if (!readOk || b.size() < kHeader || get32(&b[0]) != kMagic || (get32(&b[4]) & 0xffff) != kFormatVersion)
        return bad();
    const usize hdr = kHeader + ((get32(&b[4]) & kHasUp) ? 8 : 0);
    if (b.size() < hdr) return bad();
    Entry e;
    const u8* p = b.data() + 8;
    e.w = get16(p);
    e.h = get16(p + 2);
    e.fmt = p[4];
    std::memcpy(e.avg, p + 5, 4);
    e.keyed = get32(p + 9);
    const u32 nChain = get32(p + 13), nRgba = get32(p + 17), crc = get32(p + 21);
    if (static_cast<u64>(hdr) + nChain + nRgba != b.size()) return bad();
    if (hdr > kHeader) e.upKey = static_cast<u64>(get32(&b[kHeader])) | (static_cast<u64>(get32(&b[kHeader + 4])) << 32);
    const u8* pay = b.data() + hdr;
    if (crcOf(pay, static_cast<usize>(nChain) + nRgba) != crc) return bad();
    e.chain.assign(pay, pay + nChain);
    e.rgba.assign(pay + nChain, pay + nChain + nRgba);
    // used: the last to go. Told to the disk once a day at most -- a write for every texture read otherwise.
    const auto now = fsys::file_time_type::clock::now();
    const i64 ticks = static_cast<i64>(now.time_since_epoch().count());
    if (usedBefore(key, ticks - std::chrono::duration_cast<fsys::file_time_type::duration>(std::chrono::hours(24)).count())) {
        std::error_code ec;
        fsys::last_write_time(path, now, ec);
    }
    note(key, b.size(), ticks);
    ++hits;
    return e;
}

bool Store::roomOnDisk(u64 need) {
    const u64 reserve = reserve_;
    if (!reserve) return true;
    if (freeAsked_++ % 64 == 0) {  // other programs write too
        std::error_code ec;
        const auto sp = fsys::space(dir_, ec);
        freeLeft_ = ec ? static_cast<i64>(1) << 62
                       : static_cast<i64>(std::min<std::uintmax_t>(sp.available, std::uintmax_t{1} << 62));
    }
    if (freeLeft_ < static_cast<i64>(reserve + need)) return false;
    freeLeft_ -= static_cast<i64>(need);
    return true;
}

bool Store::put(u64 key, const Entry& e) {
    if (dir_.empty()) return false;
    const usize hsz = kHeader + (e.upKey ? 8 : 0);
    if (keepAll_) {
        std::lock_guard lk(mu_);
        if (total_ + hsz + e.chain.size() + e.rgba.size() > limit_ && !recs_.count(key)) return false;
    }
    if (!roomOnDisk(hsz + e.chain.size() + e.rgba.size())) return false;
    u8 hdr[kHeader + 8];
    u8* h = hdr;
    put32(h, kMagic);
    put32(h, kFormatVersion | (e.upKey ? kHasUp : 0));
    put16(h, e.w);
    put16(h, e.h);
    *h++ = e.fmt;
    std::memcpy(h, e.avg, 4);
    h += 4;
    put32(h, e.keyed);
    put32(h, static_cast<u32>(e.chain.size()));
    put32(h, static_cast<u32>(e.rgba.size()));
    std::vector<u8> b(hsz + e.chain.size() + e.rgba.size());
    std::copy(e.chain.begin(), e.chain.end(), b.begin() + static_cast<std::ptrdiff_t>(hsz));
    std::copy(e.rgba.begin(), e.rgba.end(), b.begin() + static_cast<std::ptrdiff_t>(hsz + e.chain.size()));
    put32(h, crcOf(b.data() + hsz, b.size() - hsz));
    if (e.upKey) {
        put32(h, static_cast<u32>(e.upKey));
        put32(h, static_cast<u32>(e.upKey >> 32));
    }
    std::memcpy(b.data(), hdr, hsz);
    const std::string path = pathOf(key);
    std::error_code ec;
    fsys::create_directories(fsys::path(path).parent_path(), ec);
    const std::string tmp = path + "." + std::to_string(++tmpSeq_) + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out || !out.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()))) {
            out.close();
            fsys::remove(tmp, ec);
            return false;  // a full disk: the texture is just not kept
        }
    }
    fsys::rename(tmp, path, ec);
    if (ec) {
        fsys::remove(tmp, ec);
        return false;
    }
    ++puts;
    note(key, b.size(), nowTicks());
    return true;
}

bool Store::linkUp(u64 key, u64 upKey) {
    auto e = get(key);
    if (!e || e->upKey == upKey) return e.has_value();
    e->upKey = upKey;
    return put(key, *e);
}

u64 Store::bytes() const {
    std::lock_guard lk(mu_);
    return total_;
}
usize Store::files() const {
    std::lock_guard lk(mu_);
    return recs_.size();
}

Store& global() {
    static Store s;
    return s;
}

}  // namespace uaro::texcache
