#pragma once
// The experience number over a killed monster. The server does not say which monster the experience is for: it sends the
// new totals and then, within the same call, the monster's death. A boss takes its slaves with it, and their deaths come
// between its experience and its own death; several monsters killed at once come one after another.
#include <vector>

#include "core/Types.hpp"

namespace uaro {

// What was gained when the total went from `old` to `now`. `levels`: how many levels were gained in between (the total
// starts anew with each), `oldNext`: what the level that ended needed. 0 for a loss (a death, a level taken away).
inline u32 expGain(u32 old, u32 now, int levels, u32 oldNext) {
    if (levels == 0) return now > old ? now - old : 0;
    if (levels < 0 || oldNext < old) return 0;
    return oldNext - old + now;
}

class ExpMatcher {
public:
    struct Out { u32 gid, base, job; };
    static constexpr double kKeep = 0.5;  // no death in this time: it was a quest's, or of a monster out of sight

    void base(u32 gain, double now) {
        if (gid_) flush();
        if (now - at_ > kKeep) base_ = job_ = 0;
        base_ += gain;
        at_ = now;
    }
    void job(u32 gain, double now) {
        if (gid_) flush();
        if (now - at_ > kKeep) base_ = job_ = 0;
        job_ += gain;
        at_ = now;
    }
    void death(u32 gid, bool mine, double now) {  // the last one counts, but one that I hit before others
        if ((base_ == 0 && job_ == 0) || now - at_ > kKeep) return;
        if (gid_ && mine_ && !mine) return;
        gid_ = gid;
        mine_ = mine;
    }
    void flush() {  // at the end of the frame
        if (!gid_) return;
        out_.push_back({gid_, base_, job_});
        gid_ = base_ = job_ = 0;
        mine_ = false;
    }
    std::vector<Out> take() {
        flush();
        std::vector<Out> o;
        o.swap(out_);
        return o;
    }
    void clear() { *this = ExpMatcher{}; }

private:
    u32 gid_ = 0, base_ = 0, job_ = 0;
    bool mine_ = false;
    double at_ = -1.0;
    std::vector<Out> out_;
};

}  // namespace uaro
