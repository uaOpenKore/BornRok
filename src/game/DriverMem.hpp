#pragma once
// When to free by the driver's own figure of video memory. It hardly comes down after freeing (the holes stay in bgfx's
// 64 MB slabs, where small textures sit among large ones), so a round for every check would free everything. A full
// round comes once per 128 MB the figure grew; that alone let it climb step by step past the budget (S. 25.12 log:
// 9793 -> 10812 of 10300 MB in six rounds, then VK_ERROR_DEVICE_LOST). So between the rounds what WE hold must not
// grow either: new textures then go into the holes instead of new slabs. As long as the figure stands still they do go
// there, and may: held at the level of the round itself, the caches stayed at 5 GB beside 4-5 GB of holes to the end of
// the session and were freed as soon as unused (S. 26.12 log). Past 2.5 % over the cap there is no room to err: level.
#include "core/Types.hpp"

namespace uaro {

struct DriverMem {
    static constexpr double kStep = 134217728.0;  // 128 MB
    static constexpr double kSame = 16777216.0;   // 16 MB: less than a slab, the figure stands still
    double roundAt = 0.0;  // the driver's figure at the last full round
    double heldAt = 0.0;   // the most we held since it while the figure stood still; 0 = under the cap since

    struct Need {
        double bytes = 0.0;
        bool full = false;  // a full round: standby maps go too
    };
    // `driver` / `held`: bytes by the driver / by our own textures and targets; `cap`: where freeing starts.
    Need check(double driver, double held, double cap) {
        if (driver < 0.85 * cap) roundAt = heldAt = 0.0;
        if (driver <= cap) return {};
        if (driver > roundAt + kStep) {
            roundAt = driver;
            return {driver - 0.90 * cap, true};
        }
        if (heldAt > 0.0 && held > heldAt && driver <= roundAt + kSame && driver <= 1.025 * cap) heldAt = held;
        if (heldAt > 0.0 && held > heldAt + kStep) return {held - heldAt, false};
        return {};
    }
    // after a full round freed what it could
    void freed(double heldNow) { heldAt = heldNow; }
    // over the cap, and more held than after the last round although the unused ones went: no room for extras (the x2)
    bool noRoom(double held) const { return heldAt > 0.0 && held > heldAt + 2.0 * kStep; }
};

}  // namespace uaro
