#include "core/simd/Kernels.hpp"

#if defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__)
#define UARO_X86 1
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#endif

namespace uaro::kern {

namespace base {
void bcEncodeLevel(const u8* rgba, u32 w, u32 h, int f, u8* out);
void mipDown(const u8* src, u32 pw, u32 ph, u8* dst, u32 nw, u32 nh);
}  // namespace base
#if defined(UARO_KERNELS_AVX2)
namespace avx2 {
void bcEncodeLevel(const u8* rgba, u32 w, u32 h, int f, u8* out);
void mipDown(const u8* src, u32 pw, u32 ph, u8* dst, u32 nw, u32 nh);
}  // namespace avx2
#endif

bool cpuHasAvx2() {
#if defined(UARO_X86)
    unsigned c = 0;
#if defined(_MSC_VER)
    int r[4];
    __cpuid(r, 0);
    if (r[0] < 7) return false;
    __cpuid(r, 1);
    c = static_cast<unsigned>(r[2]);
#else
    if (__get_cpuid_max(0, nullptr) < 7) return false;
    unsigned a = 0, b = 0, d = 0;  // GCC/Clang only: on MSVC a/d were never read (C4189)
    __cpuid(1, a, b, c, d);
#endif
    const bool osxsave = (c >> 27) & 1, avx = (c >> 28) & 1, fma = (c >> 12) & 1;
    if (!osxsave || !avx || !fma) return false;
#if defined(_MSC_VER)
    const unsigned long long xcr0 = _xgetbv(0);
#else
    unsigned lo = 0, hi = 0;
    __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    const unsigned long long xcr0 = (static_cast<unsigned long long>(hi) << 32) | lo;
#endif
    if ((xcr0 & 6) != 6) return false;  // XMM + YMM state saved on a context switch
#if defined(_MSC_VER)
    __cpuidex(r, 7, 0);
    return (static_cast<unsigned>(r[1]) >> 5) & 1;  // EBX bit 5 = AVX2
#else
    __cpuid_count(7, 0, a, b, c, d);
    return (b >> 5) & 1;  // EBX bit 5 = AVX2
#endif
#else
    return false;
#endif
}

const Table& baseTable() {
    static const Table t{&base::bcEncodeLevel, &base::mipDown, false};
    return t;
}

const Table* avx2Table() {
#if defined(UARO_KERNELS_AVX2)
    static const Table t{&avx2::bcEncodeLevel, &avx2::mipDown, true};
    return &t;
#else
    return nullptr;
#endif
}

const Table& kernels() {
    static const Table& t = (avx2Table() && cpuHasAvx2()) ? *avx2Table() : baseTable();
    return t;
}

}  // namespace uaro::kern
