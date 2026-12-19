#pragma once
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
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
    // pack's 1.47M entries; the full index would cost hundreds of MB).
    bool open(const std::string& path, std::function<bool(const std::string&)> keep);
    void close();
    bool isOpen() const { return stream_.is_open() || pf_.isOpen(); }

    const std::map<std::string, ZipEntry>& entries() const { return entries_; }
    bool contains(const std::string& vpath) const;
    const ZipEntry* find(const std::string& vpath) const;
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
    std::map<std::string, ZipEntry> entries_;
    std::function<bool(const std::string&)> keep_;  // empty = keep every entry
};

}  // namespace uaro
