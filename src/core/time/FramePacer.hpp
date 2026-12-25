#pragma once
#include "core/Types.hpp"

namespace uaro {

// When the next frame of a capped game is due. The due times form a grid of whole periods, so a sleep that wakes up
// late (about 1 ms on Windows) shortens the next wait instead of being lost: a cap of 45 gives 45 fps, not 42.6, and a
// cap of 30 gives 30, not 29. A frame that ran much too long starts a new grid: no burst of short frames after it.
class FramePacer {
public:
    // Called at the end of a frame's work with the current time and the period, in nanoseconds; returns how long to
    // sleep. period 0 = no cap.
    i64 wait(i64 nowNs, i64 periodNs) {
        if (periodNs <= 0) {
            period_ = 0;
            return 0;
        }
        if (periodNs != period_) {  // the first frame, or the cap changed
            period_ = periodNs;
            due_ = nowNs;
            return 0;
        }
        due_ += periodNs;
        if (nowNs - due_ > periodNs / 4) due_ = nowNs;
        return due_ > nowNs ? due_ - nowNs : 0;
    }

private:
    i64 due_ = 0;
    i64 period_ = 0;
};

}  // namespace uaro
