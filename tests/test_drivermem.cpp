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

TEST_CASE(drivermem_new_textures_may_fill_the_holes) {
    DriverMem d;
    const auto first = d.check(9793 * MB, 8844 * MB, 9784 * MB);
    CHECK(first.full && first.bytes > 900 * MB);
    d.freed(4400 * MB);
    for (double held = 4400; held <= 7000; held += 200)  // the driver stands still: they go where the freed ones were
        CHECK(d.check(9793 * MB, held * MB, 9784 * MB).bytes == 0.0);
    CHECK(!d.noRoom(7100 * MB));
}

TEST_CASE(drivermem_what_we_hold_stays_level_once_the_driver_grows) {
    DriverMem d;
    d.check(9793 * MB, 8844 * MB, 9784 * MB);
    d.freed(7857 * MB);
    CHECK(d.check(9793 * MB, 8000 * MB, 9784 * MB).bytes == 0.0);
    CHECK(d.check(9857 * MB, 8100 * MB, 9784 * MB).bytes == 0.0);
    const auto more = d.check(9857 * MB, 8200 * MB, 9784 * MB);  // a slab more, and ours 200 MB over what fitted
    CHECK(!more.full && more.bytes > 199 * MB && more.bytes < 201 * MB);
    CHECK(!d.noRoom(8200 * MB));
    CHECK(d.noRoom(8300 * MB));
}

TEST_CASE(drivermem_strict_by_the_budgets_edge) {
    DriverMem d;
    d.check(10060 * MB, 8844 * MB, 9784 * MB);
    d.freed(7857 * MB);
    const auto more = d.check(10060 * MB, 8057 * MB, 9784 * MB);  // the driver stands still, but there is no room to err
    CHECK(!more.full && more.bytes > 199 * MB && more.bytes < 201 * MB);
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
