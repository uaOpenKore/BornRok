#include "resource/PosFile.hpp"

#if defined(_WIN32)
#include <winapifamily.h>
#endif
// Desktop Windows / POSIX only; elsewhere (consoles, UWP) open() fails and the archives keep their locked stream.
#if defined(CLIENT_CONSOLE) || (defined(WINAPI_FAMILY) && WINAPI_FAMILY != WINAPI_FAMILY_DESKTOP_APP)
#define UARO_POSFILE_STUB 1
#elif defined(_WIN32)
#define UARO_POSFILE_WIN 1
#endif

#if defined(UARO_POSFILE_WIN)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif !defined(UARO_POSFILE_STUB)
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#endif

namespace uaro {

#if defined(UARO_POSFILE_STUB)

bool PosFile::open(const std::string&) { return false; }
void PosFile::close() {}
bool PosFile::isOpen() const { return false; }
i64 PosFile::readAt(u64, void*, usize) const { return -1; }

#elif defined(UARO_POSFILE_WIN)

bool PosFile::open(const std::string& path) {
    close();
    HANDLE h = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    h_ = h;
    return true;
}

void PosFile::close() {
    if (h_) CloseHandle(static_cast<HANDLE>(h_));
    h_ = nullptr;
}

bool PosFile::isOpen() const { return h_ != nullptr; }

i64 PosFile::readAt(u64 offset, void* dst, usize n) const {
    if (!h_) return -1;
    usize done = 0;
    while (done < n) {
        const DWORD want = static_cast<DWORD>(n - done > (1u << 30) ? (1u << 30) : n - done);
        OVERLAPPED ov{};  // an offset on a synchronous handle: no shared file position, so threads do not collide
        const u64 at = offset + done;
        ov.Offset = static_cast<DWORD>(at & 0xffffffffu);
        ov.OffsetHigh = static_cast<DWORD>(at >> 32);
        DWORD got = 0;
        if (!ReadFile(static_cast<HANDLE>(h_), static_cast<u8*>(dst) + done, want, &got, &ov)) {
            if (GetLastError() == ERROR_HANDLE_EOF) break;
            return done ? static_cast<i64>(done) : -1;
        }
        if (got == 0) break;
        done += got;
    }
    return static_cast<i64>(done);
}

#else

bool PosFile::open(const std::string& path) {
    close();
    fd_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    return fd_ >= 0;
}

void PosFile::close() {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
}

bool PosFile::isOpen() const { return fd_ >= 0; }

i64 PosFile::readAt(u64 offset, void* dst, usize n) const {
    if (fd_ < 0) return -1;
    usize done = 0;
    while (done < n) {
        const ssize_t got = ::pread(fd_, static_cast<u8*>(dst) + done, n - done, static_cast<off_t>(offset + done));
        if (got < 0) {
            if (errno == EINTR) continue;
            return done ? static_cast<i64>(done) : -1;
        }
        if (got == 0) break;
        done += static_cast<usize>(got);
    }
    return static_cast<i64>(done);
}

#endif

}  // namespace uaro
