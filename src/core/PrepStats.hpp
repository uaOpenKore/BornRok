#pragma once
// Where a map's prepare spends its CPU (S. 17.12, before a disk cache of converted textures: «делай замер»): time
// by kind, summed over every thread working for one prepare, each scope counted without the scopes inside it.
// A thread works for a prepare while a prepstat::Bind holds its stats; with none bound a Timer costs nothing.
#include <atomic>
#include <chrono>

#include "core/Types.hpp"

namespace uaro::prepstat {

enum Kind { Decode, KeyXbr, Resize, Mips, Bc, Relief, Diag, kKinds };

struct Stats {
    std::atomic<u64> ns[kKinds] = {};
    std::atomic<u64> poolNs{0};  // the helper threads' busy time (the preparing thread's own is its wall time)
};

inline thread_local Stats* t_cur = nullptr;

struct Bind {  // this thread works for `s` until the end of the scope
    Stats* prev;
    explicit Bind(Stats* s) : prev(t_cur) { t_cur = s; }
    ~Bind() { t_cur = prev; }
    Bind(const Bind&) = delete;
    Bind& operator=(const Bind&) = delete;
};

class Timer {
public:
    explicit Timer(Kind k) : k_(k), s_(t_cur) {
        if (!s_) return;
        parent_ = top();
        top() = this;
        t0_ = std::chrono::steady_clock::now();
    }
    ~Timer() {
        if (!s_) return;
        const u64 el = static_cast<u64>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0_).count());
        s_->ns[k_] += el > child_ ? el - child_ : 0;
        if (parent_) parent_->child_ += el;
        top() = parent_;
    }
    Timer(const Timer&) = delete;
    Timer& operator=(const Timer&) = delete;

private:
    static Timer*& top() {
        static thread_local Timer* t = nullptr;
        return t;
    }
    Kind k_;
    Stats* s_;
    Timer* parent_ = nullptr;
    u64 child_ = 0;
    std::chrono::steady_clock::time_point t0_{};
};

// A helper thread of a prepare: bound to the caller's stats, its busy time counted.
template <class F>
void onHelper(Stats* s, F&& f) {
    Bind b(s);
    const auto t0 = std::chrono::steady_clock::now();
    f();
    if (s)
        s->poolNs += static_cast<u64>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
}

}  // namespace uaro::prepstat
