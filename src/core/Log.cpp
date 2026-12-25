#include "core/Log.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

#if defined(__ANDROID__)
#include <android/log.h>
#endif

namespace uaro::log {

namespace {
// Info by default so the tester log shows real Info/Warn/Error, not the Debug/Trace spam (missing
// content resources, per-texture diagnostics) that buried actual problems (S.: "много варнингов на
// bmp/act/spr мешает видеть реальные ошибки"). Devs can drop to Debug/Trace via set_level().
Level g_level = Level::Info;
std::FILE* g_file = nullptr;   // optional file sink (output_log.txt); the only sink in a no-console build

// Lines go to the disk on a writer thread: an fprintf + fflush per line on the game thread waited on a busy disk
// (S. 21.12 log: 1.2 s in a frame that only took a finished job and logged one line, while the texture cache was
// being rewritten). flush() drains it at exit and from the crash handler, so a crash still leaves the log.
// Two locks: g_ioMu is held while lines go to the disk, g_mu only for a moment around the queue, so a disk that hangs
// holds the writer alone (S.'s log 25.12: one lock for both held the game 4.4 s at a log line, and the stall watchdog
// with it). Taken in this order: g_ioMu, then g_mu.
std::mutex g_ioMu;
std::mutex g_mu;
std::condition_variable g_cv;
std::deque<std::string> g_queue;
std::thread g_writer;
bool g_stop = false;

void emit(const std::string& line) {
    std::fputs(line.c_str(), stderr);
    if (g_file) std::fputs(line.c_str(), g_file);
}

void writerLoop() {
    std::deque<std::string> batch;
    for (;;) {
        {
            std::unique_lock<std::mutex> lk(g_mu);
            g_cv.wait(lk, [] { return g_stop || !g_queue.empty(); });
            if (g_queue.empty() && g_stop) return;
        }
        std::lock_guard<std::mutex> io(g_ioMu);  // flush() and the writer never interleave
        {
            std::lock_guard<std::mutex> lk(g_mu);
            batch.swap(g_queue);  // empty when flush() was here first
        }
        for (const std::string& l : batch) emit(l);
        if (g_file) std::fflush(g_file);
        batch.clear();
    }
}

void stopWriter() {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_stop = true;
    }
    g_cv.notify_all();
    if (g_writer.joinable()) g_writer.join();
}

const char* tag(Level l) {
    switch (l) {
        case Level::Trace: return "TRC";
        case Level::Debug: return "DBG";
        case Level::Info:  return "INF";
        case Level::Warn:  return "WRN";
        case Level::Error: return "ERR";
        case Level::Off:   return "OFF";
    }
    return "???";
}
} // namespace

void set_level(Level level) { g_level = level; }
Level level() { return g_level; }

void set_log_file(std::string_view path) {
    if (g_file) { std::fclose(g_file); g_file = nullptr; }
    if (path.empty()) return;
    std::string p(path);
    g_file = std::fopen(p.c_str(), "w");  // "w" truncates -> the old log is cleared on each launch (S.)
    if (g_file && !g_writer.joinable()) {
        g_writer = std::thread(writerLoop);
        std::atexit(stopWriter);
    }
}

void flush() {
    // From a crash handler the faulting thread may hold a lock: wait a little, then write what's queued anyway
    std::unique_lock<std::mutex> io(g_ioMu, std::defer_lock), lk(g_mu, std::defer_lock);
    for (int i = 0; i < 50 && !io.try_lock(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(4));
    for (int i = 0; i < 50 && !lk.try_lock(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(4));
    for (const std::string& l : g_queue) emit(l);
    g_queue.clear();
    std::fflush(stderr);
    if (g_file) std::fflush(g_file);
}

void write(Level level, std::string_view message) {
    if (level < g_level) return;
    std::string line;
    line.reserve(message.size() + 7);
    line += '[';
    line += tag(level);
    line += "] ";
    line += message;
    line += '\n';
    bool queued = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_writer.joinable() && !g_stop) {
            g_queue.push_back(std::move(line));
            queued = true;
        } else {
            emit(line);  // before the file is set / after exit: straight out, as before
            if (g_file) std::fflush(g_file);
        }
    }
    if (queued) g_cv.notify_one();
#if defined(__ANDROID__)
    // Also emit to Android logcat (tag "uaRO") -- stderr isn't reliably visible there, and this is
    // the only way to see why the client behaves as it does on device. (S.)
    int prio = ANDROID_LOG_INFO;
    switch (level) {
        case Level::Trace: case Level::Debug: prio = ANDROID_LOG_DEBUG; break;
        case Level::Info:  prio = ANDROID_LOG_INFO;  break;
        case Level::Warn:  prio = ANDROID_LOG_WARN;  break;
        case Level::Error: prio = ANDROID_LOG_ERROR; break;
        default: break;
    }
    __android_log_print(prio, "uaRO", "%.*s", static_cast<int>(message.size()), message.data());
#endif
}

} // namespace uaro::log
