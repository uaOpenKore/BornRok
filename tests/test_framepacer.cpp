#include "core/time/FramePacer.hpp"

#include "microtest.hpp"

using namespace uaro;

namespace {
constexpr i64 kMs = 1000000;
// `frames` frames of `work` each, every sleep `late` longer than asked; returns the time they took
i64 run(FramePacer& p, i64& now, int frames, i64 period, i64 work, i64 late) {
    const i64 t0 = now;
    for (int i = 0; i < frames; ++i) {
        now += work;
        const i64 w = p.wait(now, period);
        if (w > 0) now += w + late;
    }
    return now - t0;
}
}  // namespace

TEST_CASE(framepacer_late_sleep_does_not_lower_the_rate) {
    for (const int cap : {25, 30, 45, 60, 144}) {
        FramePacer p;
        i64 now = 5 * kMs;
        const i64 period = 1000 * kMs / cap;
        run(p, now, 2, period, 2 * kMs, 1200000);
        const i64 took = run(p, now, cap * 10, period, 2 * kMs, 1200000);  // ten seconds of frames
        CHECK(took > 9990 * kMs);
        CHECK(took < 10010 * kMs);
    }
}

TEST_CASE(framepacer_no_burst_after_a_freeze) {
    FramePacer p;
    i64 now = 0;
    const i64 period = 20 * kMs;
    run(p, now, 10, period, 2 * kMs, 0);
    now += 500 * kMs;  // a freeze
    CHECK_EQ(p.wait(now, period), 0);
    now += 2 * kMs;
    CHECK_EQ(p.wait(now, period), 18 * kMs);  // the very next frame has its whole period again
}

TEST_CASE(framepacer_no_cap_and_slow_frames_never_sleep) {
    FramePacer p;
    i64 now = 0;
    for (int i = 0; i < 50; ++i) CHECK_EQ(p.wait(now += kMs, 0), 0);
    for (int i = 0; i < 50; ++i) CHECK_EQ(p.wait(now += 40 * kMs, 20 * kMs), 0);
}
