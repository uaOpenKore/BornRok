#pragma once
// The built-in bot's program (S. 23.12): uOK210 with its Perl, a program of its own inside the exe. It is written out
// to <data>/cache/bot/<tag>/ once per version, started without a window and attached to the game through bProxy on
// 127.0.0.1. What it says comes over its standard output, commands go to it through BProxy::sendLine().
// docs/bot.md; the packed files: tools/pack_bot_core.py.
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "core/Types.hpp"

namespace uaro::bot {

class BotCore {
public:
    enum class State { Off, Starting, Running };
    struct Line {
        char type = 'm';     // m message, s success, w warning, e error, d debug, i ours
        std::string domain;  // "attacked", "drop", ... as the bot names it
        std::string text;    // UTF-8
    };
    struct Setup {
        std::string dataDir;     // where the program is written out
        std::string charDir;     // <data>/bot/chars/<name>: its control/ goes first, logs/ are kept there
        std::string pluginsDir;  // the player's own plugins
        std::string lang;        // UI language code
        unsigned charId = 0;
        u16 port = 0;            // bProxy
        std::string login, password;
    };
    static constexpr usize kMaxLines = 1000;

    BotCore();
    ~BotCore();
    BotCore(const BotCore&) = delete;
    BotCore& operator=(const BotCore&) = delete;

    // This build carries the bot for this system.
    static bool available();

    void start(Setup s);  // returns at once: the first start of a version writes ~1400 files
    void stop();          // ends the program at once
    void stopSoon(double seconds);  // it was asked to quit: ended if it has not by then
    unsigned charId() const { return charId_; }  // whom it plays
    State state() const { return state_.load(); }
    bool stopping() const { return stopping_; }
    void poll();  // once per frame: what the bot said, whether it still runs

    const std::deque<Line>& lines() const { return lines_; }
    void say(char type, const std::string& text, const std::string& domain = {});  // a line of our own
    u64 lineCount() const { return total_; }       // all lines so far: tells the log view about new ones

    // Random, so that no other program on this computer can take the bot's place.
    static std::string secret();

private:
    struct Process;
    void unpack();  // on the worker
    void launch();  // on the thread of poll()
    void take(const char* p, usize n);

    Setup setup_;
    std::filesystem::path dir_;  // where the bot is unpacked
    std::atomic<bool> unpacked_{false};
    std::unique_ptr<Process> proc_;
    std::atomic<State> state_{State::Off};
    std::thread worker_;
    std::string error_;   // the worker's until unpacked_
    std::string partial_;
    unsigned charId_ = 0;
    std::chrono::steady_clock::time_point stopAt_{};
    bool stopping_ = false;
    std::deque<Line> lines_;
    u64 total_ = 0;
};

}  // namespace uaro::bot
