#include "resource/Zip.hpp"
#include "core/FrameProf.hpp"

#include <zlib.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <system_error>
#include <thread>

#include "core/Log.hpp"
#include "resource/Cp949.hpp"  // portable UTF-8 -> cp949 (identical on every platform)
#include "resource/Grf.hpp"  // GrfArchive::normalize (shared vpath normalization)

namespace uaro {

namespace {

// A ZIP written by a modern tool (7-Zip, Windows Explorer) stores non-ASCII filenames as UTF-8 and
// sets general-purpose bit 11. RO assets are requested by their cp949 (EUC-KR) bytes (as the GND/GRF
// index stores them), so a UTF-8 entry name would never match. Convert UTF-8 -> cp949 so a content
// maker can just zip a folder of Korean-named overrides and it works; a char not representable in cp949
// (non-Korean name) keeps its raw bytes. Uses the embedded Unicode->cp949 table for IDENTICAL behaviour
// on EVERY platform (S. 2026-08-06 "проверь для всех платформ"): the old Windows-only OS-codepage path
// was a no-op on Android/Linux/consoles, so their whole Korean-folder content (유저인터페이스 UI skin,
// 몬스터 sprites, 이펙트 ...) silently missed every lookup and nothing textured rendered. See resource/Cp949.
std::string utf8ToCp949(const std::string& s) { return utf8ToCp949Portable(s); }

// Some content packs are zipped from INSIDE a data/ folder, so their entries are rooted at a data
// subdir ("texture/...", "model/...", "palette/...", "wav/...") instead of the "data/texture/..."
// the client (and GRF convention) looks up -> every asset in that zip misses and, for textures,
// the model/ground renders white (S.: "текстур нету на флагах"; texture_x4.zip is rooted at
// texture/). If a normalized entry isn't already under data/ but its top segment is a known RO
// data root, prepend "data/" so it matches lookups. bgm/ is deliberately NOT in the set (BGM is
// loaded loose from the client root, not via data/).
std::string rerootUnderData(std::string n, bool langPack) {
    if (n.rfind("data/", 0) == 0) return n;
    const usize slash = n.find('/');
    if (slash == std::string::npos) return n;
    const std::string top = n.substr(0, slash);
    if (top == "addons") return "data/" + n.substr(slash + 1);  // the first addons.zip: addons/<language>/...
    if (langPack) return "data/" + n;                           // addons.zip: <language>/... at the root (S. 23.12)
    static const char* kDataRoots[] = {"texture", "model", "sprite", "palette",
                                       "wav", "luafiles514", "effect", "book", "memo", "map"};
    for (const char* r : kDataRoots)
        if (top == r) return "data/" + n;
    return n;
}

// Little-endian readers over an in-memory buffer.
u16 rd16(const u8* p) { return static_cast<u16>(p[0] | (p[1] << 8)); }
u32 rd32(const u8* p) {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) |
           (static_cast<u32>(p[2]) << 16) | (static_cast<u32>(p[3]) << 24);
}
u64 rd64(const u8* p) {
    return static_cast<u64>(rd32(p)) | (static_cast<u64>(rd32(p + 4)) << 32);
}

// True only for a string that contains at least one multi-byte sequence AND is entirely valid UTF-8.
// Used to recognise UTF-8 entry names in zips that forgot to set the general-purpose UTF-8 flag (bit
// 11) — some repackers store Korean names as UTF-8 bytes without flagging them (S. sprite.zip).
bool isValidUtf8(const std::string& s) {
    bool sawMultibyte = false;
    for (usize i = 0; i < s.size();) {
        const u8 c = static_cast<u8>(s[i]);
        if (c < 0x80) { ++i; continue; }
        int n;
        if ((c & 0xE0) == 0xC0) n = 1;
        else if ((c & 0xF0) == 0xE0) n = 2;
        else if ((c & 0xF8) == 0xF0) n = 3;
        else return false;
        if (i + n >= s.size()) return false;
        for (int k = 1; k <= n; ++k)
            if ((static_cast<u8>(s[i + k]) & 0xC0) != 0x80) return false;
        sawMultibyte = true;
        i += n + 1;
    }
    return sawMultibyte;
}

constexpr u32 kSigLocal = 0x04034b50;      // "PK\3\4" local file header
constexpr u32 kSigCentral = 0x02014b50;    // "PK\1\2" central directory file header
constexpr u32 kSigEOCD = 0x06054b50;       // "PK\5\6" end of central directory
constexpr u32 kSigEOCD64 = 0x06064b50;     // "PK\6\6" Zip64 end of central directory
constexpr u32 kSigEOCD64Loc = 0x07064b50;  // "PK\6\7" Zip64 EOCD locator
constexpr u32 kU32Max = 0xFFFFFFFFu;       // Zip64 sentinel in a 32-bit field

// Inflate a RAW deflate stream (RFC1951, no zlib header) — this is what ZIP stores, unlike
// GRF which wraps its streams in a zlib header. Negative window bits selects raw mode.
std::optional<std::vector<u8>> rawInflate(const u8* src, usize srcLen, u32 outLen) {
    std::vector<u8> out(outLen);
    if (outLen == 0) return out;
    z_stream s;
    std::memset(&s, 0, sizeof(s));
    if (inflateInit2(&s, -MAX_WBITS) != Z_OK) return std::nullopt;
    s.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(src));
    s.avail_in = static_cast<uInt>(srcLen);
    s.next_out = out.data();
    s.avail_out = static_cast<uInt>(outLen);
    const int rc = inflate(&s, Z_FINISH);
    const uLong got = s.total_out;
    inflateEnd(&s);
    if (rc != Z_STREAM_END || got != outLen) {
        log::error("ZIP raw inflate failed (rc={}, got={}, want={})", rc,
                   static_cast<u64>(got), outLen);
        return std::nullopt;
    }
    return out;
}

// fn(0) .. fn(n - 1), each on a thread of its own, the last one here; no thread to be had -> here as well
template <class Fn>
void runParts(usize n, const Fn& fn) {
    std::vector<std::thread> threads;
    for (usize i = 0; i + 1 < n; ++i) {
        try {
            threads.emplace_back([&fn, i] { fn(i); });
        } catch (const std::system_error&) {
            fn(i);
        }
    }
    if (n > 0) fn(n - 1);
    for (std::thread& t : threads) t.join();
}

}  // namespace

bool ZipArchive::open(const std::string& path, std::function<bool(const std::string&)> keep) {
    close();
    keep_ = std::move(keep);
    return openImpl(path);
}

bool ZipArchive::open(const std::string& path) {
    close();
    keep_ = nullptr;
    return openImpl(path);
}

bool ZipArchive::openImpl(const std::string& path) {
    stream_.open(path, std::ios::binary);
    if (!stream_) {
        log::error("ZIP: cannot open {}", path);
        return false;
    }
    path_ = path;
    pf_.open(path);
    if (!parseCentralDirectory()) {
        close();
        return false;
    }
    // Reads go through pf_ (Windows: FILE_SHARE_DELETE). The std::ifstream denies delete/rename on Windows, so
    // keeping it open locked the pack against the patcher (S. 19.12: "texture.orig is in use and cannot be moved
    // aside"). It stays only as the fallback when pf_ could not open.
    if (pf_.isOpen()) stream_.close();
    return true;
}

void ZipArchive::close() {
    if (stream_.is_open()) stream_.close();
    pf_.close();
    index_ = ZipIndex{};
    path_.clear();
}

bool ZipArchive::parseCentralDirectory() {
    // Locate the End Of Central Directory record: it lives at the end of the file, possibly
    // followed by a <=65535-byte archive comment, so scan back over the last chunk for its
    // signature.
    stream_.seekg(0, std::ios::end);
    const std::streamoff fileSize = stream_.tellg();
    if (fileSize < 22) {  // EOCD is 22 bytes minimum
        log::error("ZIP: {} too small to be a zip", path_);
        return false;
    }
    const std::streamoff scanLen =
        std::min<std::streamoff>(fileSize, 22 + 65535);
    std::vector<u8> tail(static_cast<usize>(scanLen));
    stream_.seekg(fileSize - scanLen);
    stream_.read(reinterpret_cast<char*>(tail.data()), scanLen);
    if (stream_.gcount() != scanLen) {
        log::error("ZIP: short tail read in {}", path_);
        return false;
    }
    // Find the last EOCD signature (last, in case the comment happens to contain the bytes).
    std::streamoff eocd = -1;
    for (std::streamoff i = scanLen - 22; i >= 0; --i) {
        if (rd32(&tail[static_cast<usize>(i)]) == kSigEOCD) { eocd = i; break; }
    }
    if (eocd < 0) {
        log::error("ZIP: no EOCD record in {} (not a zip?)", path_);
        return false;
    }
    const u8* e = &tail[static_cast<usize>(eocd)];
    u64 totalEntries = rd16(e + 10);
    u64 cdSize = rd32(e + 12);
    u64 cdOffset = rd32(e + 16);

    // Zip64: when the archive is >4 GiB or has >65535 entries, the 32-bit EOCD fields carry
    // sentinels and the real 64-bit values live in a Zip64 EOCD record, pointed at by a
    // locator sitting 20 bytes before the classic EOCD. Needed for multi-GB packs.
    if (cdOffset == kU32Max || cdSize == kU32Max || totalEntries == 0xFFFFu) {
        if (eocd < 20 || rd32(&tail[static_cast<usize>(eocd - 20)]) != kSigEOCD64Loc) {
            log::error("ZIP: {} looks like Zip64 but has no EOCD64 locator", path_);
            return false;
        }
        const u64 eocd64Ofs = rd64(&tail[static_cast<usize>(eocd - 20) + 8]);
        u8 rec[56];
        stream_.seekg(static_cast<std::streamoff>(eocd64Ofs));
        stream_.read(reinterpret_cast<char*>(rec), 56);
        if (stream_.gcount() != 56 || rd32(rec) != kSigEOCD64) {
            log::error("ZIP: bad Zip64 EOCD record in {}", path_);
            return false;
        }
        totalEntries = rd64(rec + 32);
        cdSize = rd64(rec + 40);
        cdOffset = rd64(rec + 48);
    }

    // Read the whole central directory and walk its (variable-length) headers.
    if (cdSize > static_cast<u64>(fileSize)) {  // damaged: not an allocation of that size (bad_alloc ends the game)
        log::error("ZIP: implausible central directory size {} in {}", cdSize, path_);
        return false;
    }
    std::vector<u8> cd(static_cast<usize>(cdSize));
    stream_.seekg(static_cast<std::streamoff>(cdOffset));
    stream_.read(reinterpret_cast<char*>(cd.data()), static_cast<std::streamsize>(cdSize));
    if (static_cast<u64>(stream_.gcount()) != cdSize) {
        log::error("ZIP: short central-directory read in {}", path_);
        return false;
    }

    const usize dirEnd = path_.find_last_of("/\\");
    const std::string file = GrfArchive::normalize(dirEnd == std::string::npos ? path_ : path_.substr(dirEnd + 1));
    const bool langPack = file == "addons.zip";  // every folder in it is a language
    // Where each entry's header begins (their length varies): one quick walk, then the names are worked out in parts.
    std::vector<usize> at;
    at.reserve(static_cast<usize>(std::min<u64>(totalEntries, cd.size() / 46)));
    usize pos = 0;
    for (u64 n = 0; n < totalEntries; ++n) {
        if (pos + 46 > cd.size() || rd32(&cd[pos]) != kSigCentral) {
            log::error("ZIP: malformed central directory in {} at entry {}", path_, n);
            return false;
        }
        const u16 nameLen = rd16(&cd[pos + 28]);
        const u16 extraLen = rd16(&cd[pos + 30]);
        if (pos + 46 + nameLen + extraLen > cd.size()) {
            log::error("ZIP: truncated entry in central directory of {}", path_);
            return false;
        }
        at.push_back(pos);
        pos += 46 + nameLen + extraLen + rd16(&cd[pos + 32]);
    }

    struct Part {
        std::vector<ZipIndex::Rec> recs;
        std::vector<char> names;
    };
    const u32 total = static_cast<u32>(at.size());
    // An entry's rank decides which of two with one name stays: the last real entry, else the first alias.
    const auto add = [](Part& p, const std::string& name, ZipIndex::Rec r, u32 rank) {
        r.nameAt = static_cast<u32>(p.names.size());
        r.nameLen = static_cast<u16>(std::min<usize>(name.size(), 0xFFFF));
        r.rank = rank;
        p.names.insert(p.names.end(), name.begin(), name.begin() + r.nameLen);
        p.recs.push_back(r);
    };
    const auto work = [&](Part& part, usize from, usize to) {
        part.recs.reserve(to - from);
        part.names.reserve((to - from) * 64);
        for (usize n = from; n < to; ++n) {
            const u8* h = &cd[at[n]];
            const u16 flag = rd16(h + 8);  // general-purpose bit flag; bit 11 (0x0800) = UTF-8 name
            u64 compressed = rd32(h + 20);
            u64 uncompressed = rd32(h + 24);
            const u16 nameLen = rd16(h + 28);
            const u16 extraLen = rd16(h + 30);
            u64 localOffset = rd32(h + 42);
            const std::string rawName(reinterpret_cast<const char*>(h + 46), nameLen);
            // A zip that flags UTF-8 (bit 11) needs its names converted to cp949 to match the client's
            // cp949 asset requests. Some repacks store UTF-8 names WITHOUT the flag, though — recognise a
            // valid non-ASCII UTF-8 name and convert it too, so Korean sprite paths keep matching (S.
            // 2026-09-10: "спрайты вчера были, сегодня перестали" — a re-packed sprite.zip lost the flag).
            const bool utf8Flagged = (flag & 0x0800) != 0;
            const bool utf8Unflagged = !utf8Flagged && isValidUtf8(rawName);

            // Zip64 extended-information extra field (header id 0x0001): the true 64-bit values,
            // present in order only for those 32-bit fields that held the 0xFFFFFFFF sentinel.
            const u8* extra = h + 46 + nameLen;
            for (u32 ep = 0; ep + 4 <= extraLen;) {
                const u16 id = rd16(extra + ep);
                const u16 sz = rd16(extra + ep + 2);
                if (ep + 4 + sz > extraLen) break;
                if (id == 0x0001) {
                    usize q = ep + 4;
                    if (uncompressed == kU32Max && q + 8 <= ep + 4u + sz) { uncompressed = rd64(extra + q); q += 8; }
                    if (compressed == kU32Max && q + 8 <= ep + 4u + sz) { compressed = rd64(extra + q); q += 8; }
                    if (localOffset == kU32Max && q + 8 <= ep + 4u + sz) { localOffset = rd64(extra + q); q += 8; }
                    break;
                }
                ep += 4u + sz;
            }

            // lowercase + '/'; matches GRF vpaths. Re-root data-subdir zips under data/ (see helper).
            const std::string name = rerootUnderData(
                GrfArchive::normalize(utf8Flagged || utf8Unflagged ? utf8ToCp949(rawName) : rawName), langPack);
            if (name.empty() || name.back() == '/' || (keep_ && !keep_(name))) continue;  // a folder, or filtered out
            ZipIndex::Rec r;
            r.localHeaderOffset = localOffset;
            r.compressed = static_cast<u32>(std::min<u64>(compressed, kU32Max));
            r.uncompressed = static_cast<u32>(std::min<u64>(uncompressed, kU32Max));
            r.method = rd16(h + 10);
            const u32 seq = static_cast<u32>(n);
            // When we converted an UNFLAGGED name on a UTF-8 guess, also register the RAW name as an
            // alias (never over a real entry): if the guess was wrong and the bytes were
            // already cp949, the raw name is the one asset requests use. Non-destructive either way.
            if (utf8Unflagged) {
                const std::string rawKey = rerootUnderData(GrfArchive::normalize(rawName), langPack);
                if (rawKey != name) add(part, rawKey, r, total - seq);
            }
            add(part, name, r, total + 1 + seq);
        }
        std::sort(part.recs.begin(), part.recs.end(), [&part](const ZipIndex::Rec& a, const ZipIndex::Rec& b) {
            const int c = std::string_view(part.names.data() + a.nameAt, a.nameLen)
                              .compare(std::string_view(part.names.data() + b.nameAt, b.nameLen));
            return c != 0 ? c < 0 : a.rank < b.rank;
        });
    };

    const usize nParts = at.size() < 20000 ? 1 : std::clamp<usize>(std::thread::hardware_concurrency(), 1, 8);
    std::vector<Part> parts(nParts);
    runParts(nParts, [&](usize i) { work(parts[i], at.size() * i / nParts, at.size() * (i + 1) / nParts); });
    std::vector<u8>().swap(cd);  // 200 MB for sprite.zip: not held through the merge
    std::vector<usize>().swap(at);

    // One block of names, one sorted table
    usize nameBytes = 0, count = 0;
    for (const Part& p : parts) nameBytes += p.names.size(), count += p.recs.size();
    if (nameBytes > kU32Max) {
        log::error("ZIP: the names of {} take over 4 GB", path_);
        return false;
    }
    index_.names_.reserve(nameBytes);
    std::vector<ZipIndex::Rec>& recs = index_.recs_;
    recs.reserve(count);
    std::vector<usize> bounds{0};
    for (Part& p : parts) {
        const u32 base = static_cast<u32>(index_.names_.size());
        for (ZipIndex::Rec& r : p.recs) r.nameAt += base;
        index_.names_.insert(index_.names_.end(), p.names.begin(), p.names.end());
        recs.insert(recs.end(), p.recs.begin(), p.recs.end());
        bounds.push_back(recs.size());
        p = Part{};
    }
    const auto less = [this](const ZipIndex::Rec& a, const ZipIndex::Rec& b) {
        const int c = index_.name(a).compare(index_.name(b));
        return c != 0 ? c < 0 : a.rank < b.rank;
    };
    using Diff = std::vector<ZipIndex::Rec>::difference_type;
    for (usize step = 1; step < nParts; step *= 2)  // neighbouring sorted runs merged in pairs, the pairs side by side
        runParts((nParts + 2 * step - 1) / (2 * step), [&](usize i) {
            const usize a = i * 2 * step, m = std::min(a + step, nParts), b = std::min(a + 2 * step, nParts);
            if (m < b)
                std::inplace_merge(recs.begin() + static_cast<Diff>(bounds[a]), recs.begin() + static_cast<Diff>(bounds[m]),
                                   recs.begin() + static_cast<Diff>(bounds[b]), less);
        });
    // of equal names the last (highest rank) stays
    usize out = 0;
    for (usize i = 0; i < recs.size(); ++i) {
        if (i + 1 < recs.size() && index_.name(recs[i]) == index_.name(recs[i + 1])) continue;
        recs[out++] = recs[i];
    }
    recs.resize(out);
    return true;
}

usize ZipIndex::lowerBound(std::string_view n) const {
    const auto it = std::lower_bound(recs_.begin(), recs_.end(), n,
                                     [this](const Rec& r, std::string_view v) { return name(r) < v; });
    return static_cast<usize>(it - recs_.begin());
}

const ZipIndex::Rec* ZipIndex::find(std::string_view n) const {
    const usize i = lowerBound(n);
    return i < recs_.size() && name(recs_[i]) == n ? &recs_[i] : nullptr;
}

bool ZipArchive::contains(const std::string& vpath) const {
    return index_.find(GrfArchive::normalize(vpath)) != nullptr;
}

std::optional<ZipEntry> ZipArchive::find(const std::string& vpath) const {
    std::string norm = GrfArchive::normalize(vpath);
    const ZipIndex::Rec* r = index_.find(norm);
    if (r == nullptr) return std::nullopt;
    ZipEntry e;
    e.name = std::move(norm);
    e.method = r->method;
    e.compressed = r->compressed;
    e.uncompressed = r->uncompressed;
    e.localHeaderOffset = r->localHeaderOffset;
    return e;
}

std::optional<std::vector<u8>> ZipArchive::read(const std::string& vpath) {
    const std::optional<ZipEntry> ent = find(vpath);
    if (!ent || (!pf_.isOpen() && !stream_.is_open())) return std::nullopt;
    if (ent->method != 0 && ent->method != 8) {
        log::error("ZIP: {} unsupported compression method {}", ent->name, ent->method);
        return std::nullopt;
    }

    // The local header repeats the name/extra lengths, which may differ from the central
    // directory's, so read them here to find the true data start.
    // The local header + the data: one seek/read sequence under the archive's I/O lock (more than one thread
    // reads, see ioMu_); the inflate below runs outside it.
    constexpr u64 kMaxAsset = 512ull * 1024 * 1024;  // as in Grf.cpp: a damaged size field
    if (ent->compressed > kMaxAsset || ent->uncompressed > kMaxAsset) {
        log::warn("ZIP: implausible entry size, skipping {} ({} -> {})", ent->name, ent->compressed, ent->uncompressed);
        return std::nullopt;
    }
    std::vector<u8> comp(static_cast<usize>(ent->compressed));
    if (pf_.isOpen()) {  // by offset, no lock: another thread's big read does not hold this one up
        u8 lh[30];
        if (pf_.readAt(ent->localHeaderOffset, lh, 30) != 30 || rd32(lh) != kSigLocal) {
            log::error("ZIP: bad local header for {}", ent->name);
            return std::nullopt;
        }
        const u64 dataStart = ent->localHeaderOffset + 30 + rd16(lh + 26) + rd16(lh + 28);
        if (ent->compressed > 0 &&
            static_cast<u64>(pf_.readAt(dataStart, comp.data(), static_cast<usize>(ent->compressed))) != ent->compressed) {
            log::error("ZIP: short data read for {}", ent->name);
            return std::nullopt;
        }
    } else {
        std::unique_lock<std::mutex> l(ioMu_, std::defer_lock);
        {
            prof::Scope wait(prof::IoWait);  // the hitch log: time lost to another thread's read
            l.lock();
        }
        stream_.clear();
        u8 lh[30];
        stream_.seekg(static_cast<std::streamoff>(ent->localHeaderOffset));
        stream_.read(reinterpret_cast<char*>(lh), 30);
        if (stream_.gcount() != 30 || rd32(lh) != kSigLocal) {
            log::error("ZIP: bad local header for {}", ent->name);
            return std::nullopt;
        }
        const u16 nameLen = rd16(lh + 26);
        const u16 extraLen = rd16(lh + 28);
        const std::streamoff dataStart =
            static_cast<std::streamoff>(ent->localHeaderOffset) + 30 + nameLen + extraLen;
        stream_.seekg(dataStart);
        if (ent->compressed > 0) {
            stream_.read(reinterpret_cast<char*>(comp.data()),
                         static_cast<std::streamsize>(ent->compressed));
            if (static_cast<u64>(stream_.gcount()) != ent->compressed) {
                log::error("ZIP: short data read for {}", ent->name);
                return std::nullopt;
            }
        }
    }

    if (ent->method == 0) {  // stored
        if (ent->compressed != ent->uncompressed) return std::nullopt;
        return comp;
    }
    return rawInflate(comp.data(), comp.size(), static_cast<u32>(ent->uncompressed));  // deflate
}

}  // namespace uaro
