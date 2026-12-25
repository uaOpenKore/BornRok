#include "resource/Vfs.hpp"

#include "core/FrameProf.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#include <filesystem>
#include <string>
#include <windows.h>
#endif

#include "core/Ini.hpp"
#include "core/Log.hpp"
#include "resource/GrfAlias.hpp"

namespace uaro {

namespace {

// Open a loose file for binary reading. The path may carry raw cp949 (EUC-KR) bytes straight from the
// GND/GRF index (Korean texture/sprite folders). A narrow ifstream on Windows pushes those bytes
// through the process ANSI codepage (e.g. cp1251 on a Russian install) and CANNOT open a Korean-named
// override -- so a content maker's drop-in file silently never loads. Convert cp949 -> UTF-16 via the
// OS codepage (949, no embedded table) and open the WIDE path, so a loose Korean-named file opens on
// ANY locale. On Linux the filesystem is byte-oriented and the cp949 bytes match the on-disk name
// directly, so the plain narrow open is correct. (S.: drop replacement files with their real names.)
std::ifstream open_loose_binary(const std::string& path) {
#if defined(_WIN32)
    const int wlen = MultiByteToWideChar(949, 0, path.c_str(), static_cast<int>(path.size()), nullptr, 0);
    if (wlen > 0) {
        std::wstring w(static_cast<usize>(wlen), L'\0');
        MultiByteToWideChar(949, 0, path.c_str(), static_cast<int>(path.size()), w.data(), wlen);
        return std::ifstream(std::filesystem::path(w), std::ios::binary | std::ios::ate);
    }
#endif
    return std::ifstream(path, std::ios::binary | std::ios::ate);
}

std::optional<std::vector<u8>> read_loose(const std::string& root, const std::string& vpath) {
    std::ifstream in = open_loose_binary(root + vpath);
    if (!in) return std::nullopt;
    const std::streamsize size = in.tellg();
    in.seekg(0);
    std::vector<u8> data(static_cast<usize>(size));
    if (size > 0 && !in.read(reinterpret_cast<char*>(data.data()), size)) return std::nullopt;
    return data;
}

} // namespace

bool Vfs::mountGrf(const std::string& path, ContentSource tag) {
    auto grf = std::make_unique<GrfArchive>();
    if (!grf->open(path)) return false;
    grfs_.push_back({std::move(grf), tag});
    return true;
}

bool Vfs::mountZip(const std::string& path, ContentSource tag) {
    auto zip = std::make_unique<ZipArchive>();
    if (!zip->open(path)) {
        log::warn("Vfs: zip open FAILED '{}'", path);  // diagnostic: pack present but unreadable
        return false;
    }
    // Diagnostic (S. 2026-08-06: Android mounted packs but showed no textures/sprites). A pack that
    // opens but parses 0 entries = its central directory didn't read (e.g. a big/partial pack) -> every
    // asset lookup into it misses. This log tells at a glance whether e.g. texture.zip actually has entries.
    log::info("Vfs: mounted zip '{}' ({} entries)", path, zip->entries().size());
    zips_.push_back({std::move(zip), tag});
    return true;
}

bool Vfs::sameFile(const std::string& a, const std::string& b) {
    try {
        std::error_code ec;
        if (std::filesystem::equivalent(std::filesystem::path(a), std::filesystem::path(b), ec)) return true;
        if (!ec) return false;  // both exist and are different files
    } catch (...) {
        // MSVC: std::filesystem::path(std::string) throws on bytes the ANSI code page can't map.
    }
    const auto norm = [](const std::string& s) {
        std::string out;
        out.reserve(s.size());
        for (char c : s) {
            if (c == '\\') c = '/';
            if (c == '/' && !out.empty() && out.back() == '/') continue;  // collapse "//"
            out.push_back(c);
        }
        while (out.size() > 1 && out.back() == '/') out.pop_back();
        return out;
    };
    return norm(a) == norm(b);
}

bool Vfs::isMounted(const std::string& path, ContentSource tag) const {
    for (const auto& z : zips_)
        if (z.tag == tag && sameFile(path, z.arc->path())) return true;
    for (const auto& g : grfs_)
        if (g.tag == tag && sameFile(path, g.arc->path())) return true;
    return false;
}

void Vfs::mountDir(const std::string& dirPath) {
    std::string root = dirPath;
    if (!root.empty() && root.back() != '/' && root.back() != '\\') root.push_back('/');
    dirs_.push_back(std::move(root));
    std::lock_guard<std::mutex> l(looseDirsMu_);
    looseDirs_.clear();
}

// Does the folder that would hold `vpath` exist under the loose root? Cached per folder for the session (a
// loose override added while the game runs needs a restart to be seen -- a mount/remount clears the cache).
bool Vfs::looseDirExists(const std::string& root, const std::string& vpath) const {
    const usize slash = vpath.find_last_of('/');
    if (slash == std::string::npos) return true;  // a root-level file: just try it
    const std::string key = root + vpath.substr(0, slash + 1);
    {
        std::lock_guard<std::mutex> l(looseDirsMu_);
        if (auto it = looseDirs_.find(key); it != looseDirs_.end()) return it->second;
    }
    std::error_code ec;
    bool exists = false;
#if defined(_WIN32)
    const int wlen = MultiByteToWideChar(949, 0, key.c_str(), static_cast<int>(key.size()), nullptr, 0);
    if (wlen > 0) {
        std::wstring w(static_cast<usize>(wlen), L'\0');
        MultiByteToWideChar(949, 0, key.c_str(), static_cast<int>(key.size()), w.data(), wlen);
        exists = std::filesystem::is_directory(std::filesystem::path(w), ec);
    }
#else
    exists = std::filesystem::is_directory(std::filesystem::path(key), ec);
#endif
    std::lock_guard<std::mutex> l(looseDirsMu_);
    looseDirs_[key] = exists;
    return exists;
}

int Vfs::mountDataIni(const std::string& iniText, const std::string& baseDir) {
    Ini ini = Ini::parse(iniText);
    const auto& secs = ini.sections();
    auto it = secs.find("Data");
    if (it == secs.end()) {
        log::warn("Vfs: data.ini has no [Data] section");
        return 0;
    }

    // Keys are numeric indices ("0","1","2",...); mount in numeric order.
    std::vector<std::pair<long, std::string>> ordered;
    for (const auto& [key, value] : it->second) {
        char* end = nullptr;
        long idx = std::strtol(key.c_str(), &end, 10);
        ordered.emplace_back(end && *end == '\0' ? idx : 1 << 30, value);
    }
    std::sort(ordered.begin(), ordered.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });

    std::string base = baseDir;
    if (!base.empty() && base.back() != '/' && base.back() != '\\') base.push_back('/');

    // A listed archive ending in .zip is mounted as a ZIP, anything else as a GRF — so the
    // content team can drop a .zip into data.ini exactly where a GRF would go (S.).
    int mounted = 0;
    for (const auto& [idx, name] : ordered) {
        (void)idx;
        const bool isZip = name.size() >= 4 &&
                           (name.compare(name.size() - 4, 4, ".zip") == 0 ||
                            name.compare(name.size() - 4, 4, ".ZIP") == 0);
        // texture.orig / sprite_1k.dyeguide are ZIPs the client opens on its own (alpha source, dye guide), never
        // mounted: as a GRF they only logged "GRF: bad signature" (S.'s LDPlayer logcat 22.12)
        auto endsWith = [&](const char* sfx) {
            const std::size_t n = std::char_traits<char>::length(sfx);
            return name.size() >= n && name.compare(name.size() - n, n, sfx) == 0;
        };
        if (endsWith(".orig") || endsWith(".dyeguide")) continue;
        if (isMounted(base + name, ContentSource::Uaro)) continue;  // addons.zip goes first, before the list
        if (isZip ? mountZip(base + name) : mountGrf(base + name)) ++mounted;
    }
    return mounted;
}

bool Vfs::exists(const std::string& vpath) const {
    return read(vpath).has_value();
}

bool Vfs::hasSource(ContentSource tag) const {
    for (const auto& z : zips_)
        if (z.tag == tag) return true;
    for (const auto& g : grfs_)
        if (g.tag == tag) return true;
    return false;
}

// One archive pass restricted to a source tag: ZIPs first (they shadow GRFs), then GRFs in
// mount order.
std::optional<std::vector<u8>> Vfs::readTagged(const std::string& norm, ContentSource tag, u16* slot) const {
    for (usize i = 0; i < zips_.size(); ++i)
        if (zips_[i].tag == tag)
            if (auto data = zips_[i].arc->read(norm)) {
                if (slot) *slot = static_cast<u16>(i);
                return data;
            }
    for (usize i = 0; i < grfs_.size(); ++i)
        if (grfs_[i].tag == tag)
            if (auto data = grfs_[i].arc->read(norm)) {
                if (slot) *slot = static_cast<u16>(zips_.size() + i);
                return data;
            }
    return std::nullopt;
}

std::optional<std::vector<u8>> Vfs::readSlot(u16 slot, const std::string& entry) const {
    if (slot < zips_.size()) return zips_[slot].arc->read(entry);
    if (slot - zips_.size() < grfs_.size()) return grfs_[slot - zips_.size()].arc->read(entry);
    return std::nullopt;
}

std::vector<ArchiveId> Vfs::mountIds() const {
    auto idOf = [](const std::string& path, ContentSource tag, bool zip) {
        ArchiveId a;
        a.path = path;
        a.tag = static_cast<u8>(tag);
        a.zip = zip;
        try {
            std::error_code ec;
            const std::filesystem::path p(path);
            const auto sz = std::filesystem::file_size(p, ec);
            if (!ec) a.size = static_cast<u64>(sz);
            const auto t = std::filesystem::last_write_time(p, ec);
            if (!ec) a.mtime = static_cast<i64>(t.time_since_epoch().count());
        } catch (...) {
            // MSVC: a path the ANSI code page can't map -- the name alone still tells a change of packs
        }
        return a;
    };
    std::vector<ArchiveId> ids;
    ids.reserve(zips_.size() + grfs_.size());
    for (const auto& z : zips_) ids.push_back(idOf(z.arc->path(), z.tag, true));
    for (const auto& g : grfs_) ids.push_back(idOf(g.arc->path(), g.tag, false));
    return ids;
}

bool Vfs::existsFrom(ContentSource tag, const std::string& vpath) const {
    const std::string norm = GrfArchive::normalize(vpath);
    for (const auto& zip : zips_)
        if (zip.tag == tag && zip.arc->contains(norm)) return true;
    for (const auto& grf : grfs_)
        if (grf.tag == tag && grf.arc->entries().count(norm)) return true;
    return false;
}

std::vector<std::string> Vfs::listFrom(ContentSource tag, const std::string& prefix) const {
    const std::string norm = GrfArchive::normalize(prefix);
    std::vector<std::string> out;
    // Both archive types keep their vpaths sorted: walk the [prefix, ...) range.
    const auto scan = [&](const auto& entries) {
        for (auto it = entries.lower_bound(norm); it != entries.end(); ++it) {
            if (it->first.compare(0, norm.size(), norm) != 0) break;
            out.push_back(it->first);
        }
    };
    for (const auto& zip : zips_)
        if (zip.tag == tag) zip.arc->entries().forPrefix(norm, [&](std::string_view n) { out.emplace_back(n); });
    for (const auto& grf : grfs_)
        if (grf.tag == tag) scan(grf.arc->entries());
    return out;
}

std::vector<std::string> Vfs::list(const std::string& prefix) const {
    const std::string norm = GrfArchive::normalize(prefix);
    std::set<std::string> uniq;  // dedup the same vpath present in multiple archives
    const auto scan = [&](const auto& entries) {
        for (auto it = entries.lower_bound(norm); it != entries.end(); ++it) {
            if (it->first.compare(0, norm.size(), norm) != 0) break;
            uniq.insert(it->first);
        }
    };
    for (const auto& zip : zips_) zip.arc->entries().forPrefix(norm, [&](std::string_view n) { uniq.emplace(n); });
    for (const auto& grf : grfs_) scan(grf.arc->entries());
    return {uniq.begin(), uniq.end()};
}

void Vfs::preload(const std::string& vpath) {
    const std::string norm = GrfArchive::normalize(vpath);
    {
        std::shared_lock<std::shared_mutex> l(preloadMu_);
        if (preloadCache_.count(norm)) return;      // already warm
    }
    // Quiet: the bulk warms probe thousands of maybe-absent files (every item's icon/spr, dye .pal),
    // so a miss here is expected, not a fault -> don't log it as a missing resource. (S.)
    if (auto data = readQuiet(vpath)) {
        std::unique_lock<std::shared_mutex> l(preloadMu_);
        preloadCache_.emplace(norm, std::move(*data));
    }
}

void Vfs::reportMiss(const std::string& norm) const {
    // Log every resource the client tried to load and couldn't find in ANY loose dir / zip / GRF,
    // once per path (S.: "в лог ошибок писать все ресурсы которые не смог загрузить"). Grep the log
    // for "missing resource" to get the full content-gap list.
    std::lock_guard<std::mutex> l(missMu_);
    if (missReported_.insert(norm).second)
        log::debug("missing resource (not in loose/zip/grf): {}", norm);  // content gap, not an error -> debug (S.: не спамить)
}

namespace {
// One read on the game thread over 5 ms is logged with its path and size (at most 300 a session): the S. 15.12
// log showed 3-4 found sprite files costing ~20 ms together while 66 misses cost 1 ms.
struct SlowReadLog {
    const std::string& path;
    usize bytes = 0;  // set after the read (the result itself dies before this does)
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    u64 wait0 = prof::g_slots[prof::IoWait].us.load();
    explicit SlowReadLog(const std::string& p) : path(p) {}
    ~SlowReadLog() {
        if (prof::g_background) return;
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        static std::atomic<int> logged{0};
        // the long ones always (S. 21.12 log: a 1063 ms read in a frame after the 300 were used up by 5-18 ms ones)
        if (ms < 5.0 || (logged.fetch_add(1) >= 300 && ms < 50.0)) return;
        const double waitMs = (prof::g_slots[prof::IoWait].us.load() - wait0) / 1000.0;
        log::info("slow vfs read {:.1f} ms ({:.1f} ms waiting for the archive lock): '{}' {} bytes", ms, waitMs, path,
                  bytes);
    }
};
}  // namespace

std::optional<std::vector<u8>> Vfs::read(const std::string& vpath) const {
    prof::Scope ps(prof::Vfs);  // hitch log: archive reads inside a long frame
    SlowReadLog slow(vpath);
    std::optional<prof::Scope> miss(std::in_place, prof::VfsMiss);
    auto r = readImpl(GrfArchive::normalize(vpath), /*recordMiss=*/true);
    slow.bytes = r ? r->size() : 0;
    if (r) {
        prof::addBytes(prof::Vfs, r->size());
        miss->c = prof::kCount;  // found: not a miss
    }
    return r;
}

std::optional<std::vector<u8>> Vfs::readQuiet(const std::string& vpath) const {
    prof::Scope ps(prof::Vfs);  // hitch log: archive reads inside a long frame
    SlowReadLog slow(vpath);
    std::optional<prof::Scope> miss(std::in_place, prof::VfsMiss);
    auto r = readImpl(GrfArchive::normalize(vpath), /*recordMiss=*/false);
    slow.bytes = r ? r->size() : 0;
    if (r) {
        prof::addBytes(prof::Vfs, r->size());
        miss->c = prof::kCount;  // found: not a miss
    }
    return r;
}

bool Vfs::existsQuiet(const std::string& vpath) const {
    const std::string norm = GrfArchive::normalize(vpath);
    {
        std::shared_lock<std::shared_mutex> l(preloadMu_);
        if (preloadCache_.count(norm)) return true;
    }
    std::array<ContentSource, 3> chain;
    const usize chainLen = sourceChain(modes_[static_cast<usize>(categorizeVpath(norm))], chain);
    // the same candidate paths as readImpl, in its order
    const std::string eng = aliasKoreanPath(norm);
    auto stripData = [](const std::string& p) { return p.rfind("data/", 0) == 0 ? p.substr(5) : p; };
    auto addData = [](const std::string& p) { return p.rfind("data/", 0) == 0 ? p : "data/" + p; };
    const std::array<std::string, 6> cands{eng, norm, addData(eng), addData(norm), stripData(eng), stripData(norm)};
    for (const std::string& c : cands) {
        for (const auto& root : dirs_)
            if (looseDirExists(root, c) && read_loose(root, c)) return true;
        for (usize i = 0; i < chainLen; ++i)
            if (existsFrom(chain[i], c)) return true;
    }
    return false;
}

std::optional<std::vector<u8>> Vfs::readQuietAnySource(const std::string& vpath) const {
    prof::Scope ps(prof::Vfs);  // hitch log: archive reads inside a long frame
    auto r = readImpl(GrfArchive::normalize(vpath), /*recordMiss=*/false, /*allSources=*/true);
    if (r) prof::addBytes(prof::Vfs, r->size());
    return r;
}

std::optional<std::vector<u8>> Vfs::readImpl(const std::string& norm, bool recordMiss,
                                             bool allSources) const {
    {
        std::shared_lock<std::shared_mutex> l(preloadMu_);
        if (auto it = preloadCache_.find(norm); it != preloadCache_.end())
            return it->second;  // warmed bytes -> skip the GRF inflate/decrypt
    }

    // Content-source chain for this path's category (Settings -> Use content). Loose dirs are
    // walked before every archive pass; within the archives each source family is exhausted
    // before falling back to the next (ROM -> UARO -> GRO / UARO -> GRO / GRO).
    std::array<ContentSource, 3> chain;
    // allSources: probe every archive tag regardless of the category's content-mode routing (a model
    // texture must resolve whether Chars/Mobs are set to UaRO/GRO). Otherwise route by category.
    usize chainLen;
    if (allSources) {
        chain = {ContentSource::Uaro, ContentSource::Gro};
        chainLen = 3;
    } else {
        chainLen = sourceChain(modes_[static_cast<usize>(categorizeVpath(norm))], chain);
    }

    // Candidate paths, in priority order:
    //  1. English-aliased path  — lets the content team migrate GRF names to English gradually
    //     (aliasKoreanPath() is a no-op for pure-ASCII / unaliasable paths).
    //  2. the path as requested (Korean original).
    //  3/4. the same two WITHOUT the leading "data/" — so a content maker's archive or folder can
    //     drop the mandatory data/ prefix and hold e.g. texture\...\foo.png (S.: "texture.zip без
    //     data в пути").
    //  5/6. the same two WITH "data/" added when it is absent — so a request that OMITS data/ (e.g. a
    //     .gr2 model's texture name, or a loose model path) still resolves against an archive that keeps
    //     the full data/ prefix. Net effect: "data/" is OPTIONAL in the path either way (S.).
    //  Full (data/) paths win over the data-less form.
    const std::string eng = aliasKoreanPath(norm);
    auto stripData = [](const std::string& p) {
        return p.rfind("data/", 0) == 0 ? p.substr(5) : p;
    };
    auto addData = [](const std::string& p) {
        return p.rfind("data/", 0) == 0 ? p : "data/" + p;
    };
    std::array<std::string, 6> cands{eng, norm, addData(eng), addData(norm), stripData(eng), stripData(norm)};
    std::array<bool, 6> dupl{};
    for (usize k = 0; k < cands.size(); ++k)
        for (usize j = 0; j < k; ++j)
            if (cands[j] == cands[k]) { dupl[k] = true; break; }  // identical (pure-ASCII / no data/ prefix)

    // Loose dirs override everything; found there -> `where` gets the file's full path.
    auto probeLoose = [&](const std::string& cand, std::string* where) -> std::optional<std::vector<u8>> {
        prof::Scope lp(prof::Loose);  // disk probes: the hitch log tells them from archive reads
        for (const auto& root : dirs_)
            if (looseDirExists(root, cand))
                if (auto data = read_loose(root, cand)) {
                    if (where) *where = root + cand;
                    return data;
                }
        return std::nullopt;
    };

    // The warm cache (S. 17.12): where this path was found before, or that it is nowhere. The key carries the
    // source chain, so a content-mode switch never reuses a hint of another chain.
    AssetRegistry* const warm = warm_ && warm_->bound() ? warm_ : nullptr;
    std::string key;
    if (warm) {
        key.reserve(norm.size() + 4);
        if (allSources) key += '*';
        else
            for (usize i = 0; i < chainLen; ++i) key += static_cast<char>('0' + static_cast<int>(chain[i]));
        key += '|';
        key += norm;
        if (auto h = warm->findPath(key)) {
            for (usize k = 0; k < cands.size(); ++k) {  // a loose override still wins, as without the hint
                if (dupl[k]) continue;
                std::string where;
                if (auto data = probeLoose(cands[k], &where)) {
                    if (h->where != AssetRegistry::Where::Loose || h->path != where)
                        warm->putPath(key, {AssetRegistry::Where::Loose, 0, static_cast<u32>(data->size()), where});
                    warm->noteHit();
                    return data;
                }
            }
            if (h->where == AssetRegistry::Where::Miss) {
                warm->noteKnownMiss();
                if (recordMiss) reportMiss(norm);
                return std::nullopt;
            }
            if (h->where == AssetRegistry::Where::Archive)
                if (auto data = readSlot(h->slot, h->path); data && data->size() == h->bytes) {
                    warm->noteHit();
                    return data;
                }
            warm->noteStale();  // gone or changed: search as if there were no record
        } else {
            warm->noteSearch();
        }
    }

    for (usize k = 0; k < cands.size(); ++k) {
        if (dupl[k]) continue;
        std::string where;
        if (auto data = probeLoose(cands[k], warm ? &where : nullptr)) {
            if (warm) warm->putPath(key, {AssetRegistry::Where::Loose, 0, static_cast<u32>(data->size()), where});
            return data;
        }
        for (usize i = 0; i < chainLen; ++i) {
            u16 slot = 0;
            if (auto data = readTagged(cands[k], chain[i], &slot)) {
                if (warm)
                    warm->putPath(key, {AssetRegistry::Where::Archive, slot, static_cast<u32>(data->size()), cands[k]});
                return data;
            }
        }
    }
    if (warm) warm->putPath(key, {AssetRegistry::Where::Miss, 0, 0, {}});
    if (recordMiss) reportMiss(norm);  // genuinely not found anywhere -> log it once (S.)
    return std::nullopt;
}

std::optional<std::vector<u8>> Vfs::readPreferPng(const std::string& vpath) const {
    // Swap a trailing .bmp/.tga/.jpg for a hi-res override and try that first (through the normal VFS
    // priority: loose data/ then GRFs). Preference order (S.): .webp > .png > the original raster.
    // WebP wins (smallest HD format with alpha); .png is the fallback override; the original .bmp/.tga
    // is last. decodeImage() sniffs the format by magic, so the caller decodes whichever hits.
    if (const auto dot = vpath.find_last_of('.'); dot != std::string::npos) {
        std::string ext = vpath.substr(dot + 1);
        for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext == "bmp" || ext == "tga" || ext == "jpg" || ext == "jpeg" || ext == "png") {
            const std::string stem = vpath.substr(0, dot);
#if defined(CLIENT_WITH_WEBP)
            // (edit bumps this TU's timestamp so MSBuild recompiles it with the CLIENT_WITH_WEBP flag;
            //  an incremental build otherwise keeps a stale .obj compiled before the define existed.)
            // Only prefer a .webp when this build can actually decode it. Otherwise a content maker's
            // .webp override resolves to bytes decodeImage() can't handle -> the texture renders white
            // (S.: "ни одна текстура webp не загрузилась"). Without libwebp we fall through to .png/.bmp.
            if (auto webp = readQuiet(stem + ".webp")) return webp;        // WebP top priority (optional)
#endif
            if (ext != "png")
                if (auto png = readQuiet(stem + ".png")) return png;       // then .png override (optional)
        }
    }
    return read(vpath);
}

std::string Vfs::whence(const std::string& vpath) const {
    // Report where a path resolves without reading it, mirroring read()'s order: english-alias then
    // normal, loose dirs before archives, and within a source family zips shadow grfs.
    auto locate = [&](const std::string& p) -> std::string {
        const std::string norm = GrfArchive::normalize(p);
        auto stripData = [](const std::string& s) {
            return s.rfind("data/", 0) == 0 ? s.substr(5) : s;
        };
        const std::string eng = aliasKoreanPath(norm);
        std::array<std::string, 4> all{eng, norm, stripData(eng), stripData(norm)};
        std::array<std::string, 4> cands;  // de-duplicated, preserving order (mirrors read())
        usize nCand = 0;
        for (const auto& c : all) {
            bool dup = false;
            for (usize j = 0; j < nCand; ++j) if (cands[j] == c) { dup = true; break; }
            if (!dup) cands[nCand++] = c;
        }
        for (usize ci = 0; ci < nCand; ++ci)
            for (const auto& root : dirs_) {
                std::ifstream in = open_loose_binary(root + cands[ci]);
                if (in.good()) return "loose:" + root + cands[ci];
            }
        std::array<ContentSource, 3> chain;
        const usize chainLen = sourceChain(modes_[static_cast<usize>(categorizeVpath(norm))], chain);
        for (usize ci = 0; ci < nCand; ++ci)
            for (usize i = 0; i < chainLen; ++i) {
                for (const auto& z : zips_)
                    if (z.tag == chain[i] && z.arc->contains(cands[ci])) return "zip:" + z.arc->path();
                for (const auto& g : grfs_)
                    if (g.tag == chain[i] && g.arc->contains(cands[ci])) return "grf:" + g.arc->path();
            }
        return {};
    };
    // Prefer the hi-res .png exactly like readPreferPng, and say so when it wins.
    if (const auto dot = vpath.find_last_of('.'); dot != std::string::npos) {
        std::string ext = vpath.substr(dot + 1);
        for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext == "bmp" || ext == "tga" || ext == "jpg" || ext == "jpeg")
            if (auto s = locate(vpath.substr(0, dot) + ".png"); !s.empty()) return s + "  (png override)";
    }
    if (auto s = locate(vpath); !s.empty()) return s;
    return "MISSING";
}

} // namespace uaro
