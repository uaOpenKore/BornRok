#pragma once
// CPU kernels with a baseline and an AVX2 build in the same exe, picked once by cpuid (S. 17.12: one BornRok.exe
// instead of BornRok + BornRok-avx2). See KernelsImpl.inl for the rule they are written under.
#include "core/Types.hpp"

namespace uaro::kern {

struct Table {
    void (*bcEncodeLevel)(const u8* rgba, u32 w, u32 h, int f, u8* out);  // one BC1 (f=1) / BC3 (f=3) level
    void (*mipDown)(const u8* src, u32 pw, u32 ph, u8* dst, u32 nw, u32 nh);  // 2x2 box filter, RGBA8
    bool avx2 = false;
};

// The kernels this CPU runs: AVX2 when the CPU and the OS support it (and it was built in), else the baseline.
const Table& kernels();
// The baseline / AVX2 table regardless of the CPU (tests compare them); avx2Table() is null when not built in.
const Table& baseTable();
const Table* avx2Table();
// cpuid + xgetbv: AVX2 and FMA in the CPU, YMM state saved by the OS.
bool cpuHasAvx2();

}  // namespace uaro::kern
