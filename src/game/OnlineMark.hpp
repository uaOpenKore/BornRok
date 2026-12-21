#pragma once
// "This login plays in another window" (uaRO-HD 3.0.21, S.: take what we need). While in game, every client writes
// settings/online/<login>.txt = "<unix time> <process token>" every 5 s and removes it on leaving the game; the
// login screen warns when the typed login has a fresh mark (< 20 s) from another process -- logging in here would
// disconnect that window. A crashed client leaves a stale mark that simply ages out.
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <atomic>
#include <random>
#include <string>
#include <thread>

#include "platform/FileSystem.hpp"

namespace uaro::onlinemark {

inline std::uint64_t token() {
    static const std::uint64_t t = std::random_device{}() * 0x9E3779B97F4A7C15ull + 1;
    return t;
}

inline long long now() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

inline std::filesystem::path path(const std::string& login) {
    std::string root = fs::data_dir();
    if (!root.empty() && (root.back() == '/' || root.back() == '\\')) root.pop_back();
    std::string safe;  // a login is ASCII (the field allows nothing else); keep it a plain file name
    for (char c : login) safe += (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') ? c : '_';
    return std::filesystem::path(root) / "settings" / "online" / (safe + ".txt");
}

inline void beat(const std::string& login) {
    if (login.empty()) return;
    // On a thread (S. 21.12 log: 255 and 572 ms game-thread freezes in this write while the disk was busy with the
    // texture caches); one at a time -- a beat still writing makes the next one wait its turn 5 s later.
    static std::atomic<bool> busy{false};
    if (busy.exchange(true)) return;
    std::thread([p = path(login), stamp = now()]() {
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
        {
            std::ofstream f(p, std::ios::trunc);
            f << stamp << ' ' << token() << '\n';
        }
        busy.store(false);
    }).detach();
}

inline void clear(const std::string& login) {
    if (login.empty()) return;
    std::ifstream f(path(login));
    long long t = 0;
    std::uint64_t tok = 0;
    const bool mine = (f >> t >> tok) && tok == token();
    f.close();
    std::error_code ec;
    if (mine) std::filesystem::remove(path(login), ec);  // never remove another window's mark
}

/// True when another client process is in game with this login right now.
inline bool elsewhere(const std::string& login) {
    if (login.empty()) return false;
    std::ifstream f(path(login));
    long long t = 0;
    std::uint64_t tok = 0;
    if (!(f >> t >> tok)) return false;
    return tok != token() && now() - t < 20;
}

}  // namespace uaro::onlinemark
