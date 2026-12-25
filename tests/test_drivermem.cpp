// Freeing by the driver's video memory figure (S. 26.12: the figure climbed past the budget, the device was lost).
#include "game/DriverMem.hpp"
#include "microtest.hpp"

using namespace uaro;
static constexpr double MB = 1048576.0;

TEST_CASE(drivermem_quiet_under_the_cap) {
    DriverMem d;
    CHECK(d.check(9000 * MB, 8000 * MB, 9784 * MB).bytes == 0.0);
    CHECK(!d.noRoom(9000 * MB));
}

TEST_CASE(drivermem_what_we_hold_stays_level_after_a_round) {
    DriverMem d;
    const auto first = d.check(9793 * MB, 8844 * MB, 9784 * MB);
    CHECK(first.full && first.bytes > 900 * MB);
    d.freed(7857 * MB);
    CHECK(d.check(9793 * MB, 7900 * MB, 9784 * MB).bytes == 0.0);  // nothing new: no second round
    const auto more = d.check(9793 * MB, 8057 * MB, 9784 * MB);    // the driver stands still, ours grew by 200 MB
    CHECK(!more.full && more.bytes > 199 * MB && more.bytes < 201 * MB);
    CHECK(!d.noRoom(8057 * MB));
    CHECK(d.noRoom(8200 * MB));
}

TEST_CASE(drivermem_full_round_again_after_128_mb) {
    DriverMem d;
    d.check(9793 * MB, 8844 * MB, 9784 * MB);
    d.freed(7857 * MB);
    CHECK(!d.check(9900 * MB, 7860 * MB, 9784 * MB).full);
    CHECK(d.check(9930 * MB, 7860 * MB, 9784 * MB).full);
}

TEST_CASE(drivermem_starts_over_when_the_figure_came_down) {
    DriverMem d;
    d.check(9793 * MB, 8844 * MB, 9784 * MB);
    d.freed(7857 * MB);
    CHECK(d.check(8000 * MB, 7000 * MB, 9784 * MB).bytes == 0.0);
    CHECK(!d.noRoom(9000 * MB));
    CHECK(d.check(9790 * MB, 9000 * MB, 9784 * MB).full);
}
