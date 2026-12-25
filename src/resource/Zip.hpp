#pragma once
#include <fstream>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/Types.hpp"
#include "resource/PosFile.hpp"

namespace uaro {

// One entry in a ZIP central directory.
struct ZipEntry {
    std::string name;         // normalized: lowercase, '/' separators
    u16 method = 0;           // 0 = stored, 8 = deflate (only these two are supported)
    u64 compressed = 0;       // stored (compressed) size
    u64 uncompressed = 0;     // size after inflate
    u64 localHeaderOffset = 0;  // offset of the local file header in the archive (64-bit: Zip64)
    bool isFile() const { return !name.empty() && name.back() != '/'; }
};

// The names of an archive and where their data is: one sorted table and one block of characters. sprite.zip has 1.47
// million entries; a std::map with two strings an entry took hundreds of MB and most of the client's start (S.'s log
// 25.12: 3.7 s to open the packs).
class ZipIndex {
public:
    struct Rec {
        u64 localHeaderOffset = 0;
        u32 compressed = 0, uncompressed = 0;  // 0xFFFFFFFF = 4 GB or more (read() refuses such an entry anyway)
        u32 nameAt = 0;
        u32 rank = 0;  // of two entries with one name the higher one stays, see Zip.cpp
        u16 nameLen = 0;
        u16 method = 0;
    };
    usize size() const { return recs_.size(); }
    std::string_view name(const Rec& r) const { return {names_.data() + r.nameAt, r.nameLen}; }
    const Rec* find(std::string_view name) const;
    // fn(std::string_view) for every name that starts with `prefix`, in order
    template <class Fn>
    void forPrefix(std::string_view prefix, Fn&& fn) const {
        for (usize i = lowerBound(prefix); i < recs_.size(); ++i) {
            const std::string_view n = name(recs_[i]);
            if (n.substr(0, prefix.size()) != prefix) break;
            fn(n);
        }
    }

private:
    friend class ZipArchive;
    usize lowerBound(std::string_view name) const;
    std::vector<Rec> recs_;  // sorted by name, no name twice
    std::vector<char> names_;
};

// Reader for standard (PKZIP) .zip archives, exposing the same read(vpath) interface as
// GrfArchive so the VFS can mount a zip exactly like a GRF. The content team can then ship
// loose assets as a .zip instead of repacking a GRF (S.). Parses the central directory
// eagerly; reads + inflates file data lazily on demand.
//
// Supports store (0) and deflate (8), the only methods RO/asset zips use, and Zip64
// (archives >4 GiB or >65535 entries — multi-GB asset packs). Entry
// names are normalized (lowercase, '/') to match GRF vpaths.
class ZipArchive {
public:
    ZipArchive() = default;
    ~ZipArchive() = default;
    ZipArchive(const ZipArchive&) = delete;
    ZipArchive& operator=(const ZipArchive&) = delete;

    bool open(const std::string& path);
    // Open keeping only the entries whose normalized name `keep` accepts (the 1k dye guide needs ~600 of a
    // pack's 1.47M entries). `keep` is called from several threads at once.
    bool open(const std::string& path, std::function<bool(const std::string&)> keep);
    void close();
    bool isOpen() const { return stream_.is_open() || pf_.isOpen(); }

    const ZipIndex& entries() const { return index_; }
    bool contains(const std::string& vpath) const;
    std::optional<ZipEntry> find(const std::string& vpath) const;
    const std::string& path() const { return path_; }  // archive file path (for source diagnostics)

    // Decompressed file bytes; nullopt if missing, a directory, an unsupported method,
    // or on a read/inflate error.
    std::optional<std::vector<u8>> read(const std::string& vpath);

private:
    bool openImpl(const std::string& path);
    bool parseCentralDirectory();

    std::ifstream stream_;
    // One stream, one position: a seek + read pair runs under this lock, so files can be read from more than
    // one thread (the background map load, seamless warps). The inflate stays outside it.
    std::mutex ioMu_;
    // The entry reads, by offset with no lock (S. 17.12: the game thread waited 105 ms behind a background read);
    // not open (consoles) -> stream_ + ioMu_ as before
    PosFile pf_;
    std::string path_;
    ZipIndex index_;
    std::function<bool(const std::string&)> keep_;  // empty = keep every entry
};

}  // namespace uaro
