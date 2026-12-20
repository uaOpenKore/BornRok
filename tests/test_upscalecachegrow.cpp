// Upscale cache auto-grow (S. 20.12): at 95 % full, the next step if the disk has twice the step free.
#include "microtest.hpp"
#include "upscale/CacheGrow.hpp"

using namespace uaro;
static constexpr u64 GB = 1ull << 30;

TEST_CASE(upscale_cache_grows_at_95_percent_with_room) {
    CHECK_EQ(upscale::nextCacheGb(30, 29 * GB, 60 * GB), 60);    // 96.7 %, 30 -> 60 needs 60 free
    CHECK_EQ(upscale::nextCacheGb(60, 57 * GB, 80 * GB), 100);   // 95 %, 60 -> 100 needs 80 free
    CHECK_EQ(upscale::nextCacheGb(100, 96 * GB, 200 * GB), 200); // S.'s example: 100 -> 200 with 200 free
}

TEST_CASE(upscale_cache_stays_below_95_or_without_room) {
    CHECK_EQ(upscale::nextCacheGb(100, 94 * GB, 500 * GB), 0);   // 94 %: not yet
    CHECK_EQ(upscale::nextCacheGb(100, 96 * GB, 199 * GB), 0);   // 1 GB short of twice the step
    CHECK_EQ(upscale::nextCacheGb(60, 58 * GB, 79 * GB), 0);
    CHECK_EQ(upscale::nextCacheGb(200, 199 * GB, 4000 * GB), 0); // 200 is the top step
}
