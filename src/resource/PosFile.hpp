#pragma once
// A read-only file read at an offset (pread / ReadFile with an offset), safe from several threads at once with no
// lock: the archives' entry reads used one stream + one lock, so the game thread waited for the background map load's
// big reads (S. 17.12 log: 105 ms "waiting for the archive lock" for a 90-byte effect texture).
#include <string>

#include "core/Types.hpp"

namespace uaro {

class PosFile {
public:
    PosFile() = default;
    ~PosFile() { close(); }
    PosFile(const PosFile&) = delete;
    PosFile& operator=(const PosFile&) = delete;

    bool open(const std::string& path);  // the path as std::ifstream takes it (narrow: the ANSI code page on Windows)
    void close();
    bool isOpen() const;
    // Up to n bytes at `offset` into dst; the count read (short at the end of the file), or -1 on an error.
    i64 readAt(u64 offset, void* dst, usize n) const;

private:
    void* h_ = nullptr;  // Windows HANDLE
    int fd_ = -1;        // POSIX descriptor
};

}  // namespace uaro
