// The AVX2 build of the kernels: this file alone is compiled with /arch:AVX2 (-mavx2), see src/CMakeLists.txt.
#define KERNEL_NS avx2
#include "core/simd/KernelsImpl.inl"
