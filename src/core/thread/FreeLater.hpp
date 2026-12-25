#pragma once
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "core/thread/ThreadRole.hpp"

namespace uaro {

// Big buffers freed on one thread of their own. Giving megabytes back to the system takes milliseconds, and tens of
// them while another thread is freeing a map (S. 25.12 log: 38 ms of a 43 ms frame, in bgfx's render thread letting the
// textures' source bytes go).
class FreeThread {
public:
    static FreeThread& get() {
        static FreeThread* const t = new FreeThread;  // never destroyed: bgfx may still hand it something at exit
        return *t;
    }
    void add(std::shared_ptr<void> p) {
        const NormalPriorityScope prio;
        {
            std::lock_guard<std::mutex> l(m_);
            queue_.push_back(std::move(p));
        }
        cv_.notify_one();
    }

private:
    FreeThread() {
        std::thread([this] {
            configureCurrentThread(ThreadRole::Logic, "free buffers");
            std::vector<std::shared_ptr<void>> now;
            for (;;) {
                {
                    std::unique_lock<std::mutex> l(m_);
                    cv_.wait(l, [this] { return !queue_.empty(); });
                    now.swap(queue_);
                }
                now.clear();
            }
        }).detach();
    }
    std::mutex m_;
    std::condition_variable cv_;
    std::vector<std::shared_ptr<void>> queue_;
};

// `v` (from new) deleted: here when small, else on that thread.
template <class T>
void deleteVector(std::vector<T>* v) {
    if (!v) return;
    if (v->capacity() * sizeof(T) < (1u << 20)) delete v;
    else FreeThread::get().add(std::shared_ptr<std::vector<T>>(v));
}

}  // namespace uaro
