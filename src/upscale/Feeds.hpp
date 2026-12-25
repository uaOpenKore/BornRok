#pragma once
#include <atomic>
#include <chrono>
#include <thread>

namespace uaro::upscale {

// The detached threads that read a map's textures from the archives for the lazy x2 (MapRenderer / ModelRenderer
// startUpscale). A map being freed only asks them to stop, so its freeing never waits for a file read; what must not
// happen under a running read -- the archives closed (a remount, the end of the game) -- waits for them here.
inline std::atomic<int> g_feeds{0};

// Made before the thread starts and moved into it: counted from the start to the thread's end.
class Feed {
public:
    Feed() { g_feeds.fetch_add(1); }
    Feed(Feed&& o) noexcept : on_(o.on_) { o.on_ = false; }
    Feed(const Feed&) = delete;
    Feed& operator=(const Feed&) = delete;
    Feed& operator=(Feed&&) = delete;
    ~Feed() {
        if (on_) g_feeds.fetch_sub(1);
    }

private:
    bool on_ = true;
};

// Every map freed before this has told its threads to stop: the wait is for the file each one is at.
inline void waitFeeds() {
    while (g_feeds.load() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

}  // namespace uaro::upscale
