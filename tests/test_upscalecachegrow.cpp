// Upscale cache auto-grow (S. 20.12): at 95 % full, the next step if the disk has twice the step free.
#include "microtest.hpp"
#include "upscale/CacheGrow.hpp"

using namespace uaro;
static constexpr u64 GB = 1ull << 30;

TEST_CASE(upscale_cache_grows_at_95_percent_with_room) {
    CHECK_EQ(upscale::nextCacheGb(90, 87 * GB, 180 * GB), 180);    // 96.7 %, 90 -> 180 needs 180 free
    CHECK_EQ(upscale::nextCacheGb(180, 171 * GB, 240 * GB), 300);  // 95 %, 180 -> 300 needs 240 free
    CHECK_EQ(upscale::nextCacheGb(300, 288 * GB, 600 * GB), 600);
}

TEST_CASE(upscale_cache_stays_below_95_or_without_room) {
    CHECK_EQ(upscale::nextCacheGb(300, 282 * GB, 1500 * GB), 0);   // 94 %: not yet
    CHECK_EQ(upscale::nextCacheGb(300, 288 * GB, 599 * GB), 0);    // 1 GB short of twice the step
    CHECK_EQ(upscale::nextCacheGb(180, 174 * GB, 239 * GB), 0);
    CHECK_EQ(upscale::nextCacheGb(600, 599 * GB, 9000 * GB), 0);   // the top step
}

TEST_CASE(upscale_cache_old_sizes_become_their_triples) {
    CHECK_EQ(upscale::cacheGbFromConfig(30), 90);
    CHECK_EQ(upscale::cacheGbFromConfig(60), 180);
    CHECK_EQ(upscale::cacheGbFromConfig(100), 300);
    CHECK_EQ(upscale::cacheGbFromConfig(200), 600);
    for (int gb : {90, 180, 300, 600}) CHECK_EQ(upscale::cacheGbFromConfig(gb), gb);  // saved again: unchanged
}
