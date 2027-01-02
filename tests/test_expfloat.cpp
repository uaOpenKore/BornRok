#include "microtest.hpp"

#include "game/ExpFloat.hpp"

using namespace uaro;

TEST_CASE(expfloat_gain) {
    CHECK_EQ(expGain(100, 150, 0, 0), 50u);
    CHECK_EQ(expGain(100, 90, 0, 0), 0u);        // the loss of a death
    CHECK_EQ(expGain(900, 30, 1, 1000), 130u);   // the rest of the old level and the new total
    CHECK_EQ(expGain(900, 0, -1, 1000), 0u);
}
TEST_CASE(expfloat_each_kill_its_own) {
    ExpMatcher m;
    for (u32 k = 1; k <= 3; ++k) m.base(k * 10, 5.0), m.job(k, 5.0), m.death(k, true, 5.0);
    const auto o = m.take();
    CHECK_EQ(o.size(), 3u);
    for (u32 k = 0; k < o.size(); ++k) {
        CHECK_EQ(o[k].gid, k + 1);
        CHECK_EQ(o[k].base, (k + 1) * 10);
        CHECK_EQ(o[k].job, k + 1);
    }
    CHECK_EQ(m.take().size(), 0u);
}
TEST_CASE(expfloat_boss_after_its_slaves) {
    ExpMatcher m;
    m.base(500, 1.0), m.job(50, 1.0);
    m.base(200, 1.0), m.job(0, 1.0);  // the MVP's share
    m.death(11, true, 1.0), m.death(12, false, 1.0), m.death(1, true, 1.0);
    m.death(99, false, 1.0);          // somebody else's kill right after
    const auto o = m.take();
    CHECK_EQ(o.size(), 1u);
    CHECK_EQ(o[0].gid, 1u);
    CHECK_EQ(o[0].base, 700u);
    CHECK_EQ(o[0].job, 50u);
}
TEST_CASE(expfloat_nothing_to_show) {
    ExpMatcher m;
    m.death(1, true, 1.0);            // a monster that gave nothing
    m.base(0, 1.0), m.job(0, 1.0), m.death(2, true, 1.0);
    m.base(100, 2.0), m.death(3, true, 3.0);  // a quest's, long before
    CHECK_EQ(m.take().size(), 0u);
}
