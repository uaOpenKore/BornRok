#pragma once
// The lazy upscale's cache grows by itself (S. 20.12): once 95 % full, to the next of 30 / 60 / 100 / 200 GB, but
// only while the disk holding it has at least twice that step free (100 -> 200 needs 200 GB free).
#include "core/Types.hpp"

namespace uaro::upscale {

// The cache size to move to, in GB, or 0 to stay.
inline int nextCacheGb(int curGb, u64 keptBytes, u64 freeBytes) {
    const int next = curGb < 60 ? 60 : curGb < 100 ? 100 : curGb < 200 ? 200 : 0;
    if (!next) return 0;
    const u64 limit = static_cast<u64>(curGb) << 30;
    if (keptBytes * 100 < limit * 95) return 0;
    const u64 need = 2 * (static_cast<u64>(next - curGb) << 30);
    return freeBytes >= need ? next : 0;
}

}  // namespace uaro::upscale
