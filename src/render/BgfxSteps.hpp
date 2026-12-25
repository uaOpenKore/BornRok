#pragma once
// What bgfx's render thread spent its time on, from its own profiler scopes (BGFX_CONFIG_PROFILER, vcpkg-ports/bgfx).
// The present of a slow frame only says that the game thread waited; this names the step (S. 25.12 log: 40 presents of
// 45-170 ms in the first minutes with a render thread that showed 1-2 ms of work).
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "core/Types.hpp"

namespace uaro {

class BgfxSteps {
public:
    using Clock = std::chrono::steady_clock;

    // A scope opened / closed on this thread. `literal`: the name outlives the scope (a view's name does not).
    void begin(const char* name, bool literal) {
        Stack& s = stack();
        if (s.depth < kDepth) s.at[s.depth] = {literal ? name : nullptr, Clock::now()};
        ++s.depth;
    }
    void end() {
        Stack& s = stack();
        if (s.depth == 0) return;
        if (--s.depth >= kDepth) return;
        const Open& o = s.at[s.depth];
        if (!o.name || std::strcmp(o.name, "bgfx::renderFrame") == 0 || std::strcmp(o.name, "bgfx/API thread frame") == 0) {
            if (o.name) flush(s);  // the whole frame: says nothing by itself
            return;
        }
        const Clock::time_point now = Clock::now();
        const double ms = std::chrono::duration<double, std::milli>(now - o.t0).count();
        Sum* f = nullptr;
        for (Sum& x : s.sums)
            if (x.name == o.name) { f = &x; break; }
        if (!f) f = &s.sums.emplace_back(Sum{o.name, 0.0, 0});
        f->ms += ms;
        ++f->count;
        if (f->ms >= 2.0) {  // at once: the frame it belongs to may still be going on when the game thread asks
            add(*f, now);
            f->ms = 0.0, f->count = 0;
        }
    }
    // The steps of the last `ms` milliseconds that took 2 ms or more, the longest first; a step holds the ones inside it.
    std::string longest(double ms, usize most = 5) const {
        const Clock::time_point from = Clock::now() - std::chrono::microseconds(static_cast<i64>(ms * 1000.0));
        std::vector<Sum> all;
        {
            std::lock_guard lk(mu_);
            for (const Slow& e : slow_) {
                if (!e.sum.name || e.at < from) continue;
                const auto it = std::find_if(all.begin(), all.end(),
                                             [&](const Sum& x) { return std::strcmp(x.name, e.sum.name) == 0; });
                if (it == all.end()) all.push_back(e.sum);
                else it->ms += e.sum.ms, it->count += e.sum.count;
            }
        }
        std::sort(all.begin(), all.end(), [](const Sum& a, const Sum& b) { return a.ms > b.ms; });
        std::string out;
        for (usize i = 0; i < all.size() && i < most; ++i) {
            char b[128];
            std::snprintf(b, sizeof(b), "%s%s %.1f (%dx)", i ? ", " : "", all[i].name, all[i].ms, all[i].count);
            out += b;
        }
        return out;
    }

private:
    static constexpr int kDepth = 32;
    struct Open { const char* name = nullptr; Clock::time_point t0; };
    struct Sum { const char* name = nullptr; double ms = 0.0; int count = 0; };
    struct Slow { Sum sum; Clock::time_point at; };
    struct Stack { Open at[kDepth]; int depth = 0; std::vector<Sum> sums; };
    static Stack& stack() {
        static thread_local Stack s;
        return s;
    }
    void add(const Sum& x, Clock::time_point at) {
        std::lock_guard lk(mu_);
        slow_[next_] = {x, at};
        next_ = (next_ + 1) % kSlow;
    }
    void flush(Stack& s) {  // the frame is over: many short ones of a kind count too
        const Clock::time_point now = Clock::now();
        for (Sum& x : s.sums) {
            if (x.ms >= 1.0) add(x, now);
            x.ms = 0.0, x.count = 0;
        }
    }
    static constexpr usize kSlow = 128;
    mutable std::mutex mu_;
    Slow slow_[kSlow];
    usize next_ = 0;
};

}  // namespace uaro
