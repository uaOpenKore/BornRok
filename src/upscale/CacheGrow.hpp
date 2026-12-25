#pragma once
// The lazy upscale's cache sizes: 90 / 180 / 300 / 600 GB (S. 26.12: three times the old 30 / 60 / 100 / 200). It
// grows by itself (S. 20.12): once 95 % full, to the next size, but only while the disk holding it has at least twice
// that step free (300 -> 600 needs 600 GB free).
#include "core/Types.hpp"

namespace uaro::upscale {

inline constexpr int kCacheGbDefault = 180;
inline constexpr int kCacheGbTop = 600;

// The size after this one, or 0 at the top.
inline int cacheStepAfter(int gb) { return gb < 90 ? 90 : gb < 180 ? 180 : gb < 300 ? 300 : gb < kCacheGbTop ? kCacheGbTop : 0; }

// A size from game.cfg: the old four become their triples, anything else the nearest size below.
inline int cacheGbFromConfig(int gb) {
    if (gb == 30 || gb == 60 || gb == 100 || gb == 200) return gb * 3;
    return gb >= kCacheGbTop ? kCacheGbTop : gb >= 300 ? 300 : gb >= 180 ? 180 : 90;
}

// The cache size to move to, in GB, or 0 to stay.
inline int nextCacheGb(int curGb, u64 keptBytes, u64 freeBytes) {
    const int next = cacheStepAfter(curGb);
    if (!next) return 0;
    const u64 limit = static_cast<u64>(curGb) << 30;
    if (keptBytes * 100 < limit * 95) return 0;
    const u64 need = 2 * (static_cast<u64>(next - curGb) << 30);
    return freeBytes >= need ? next : 0;
}

}  // namespace uaro::upscale
