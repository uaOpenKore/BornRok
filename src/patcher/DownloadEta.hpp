#pragma once
// The current download's speed and time left for the patcher screen (S. 2026-12-18: «добавить расчет
// оставшегося времени при загрузке в патчере»). The manifest has no sizes, so it is per file: the speed is
// measured over >= 0.5 s steps, smoothed, and starts over with each file.
#include <cstdio>
#include <string>

#include "core/Types.hpp"

namespace uaro {

struct DownloadEta {
    std::string file;
    double lastT = -1.0;
    u64 lastBytes = 0;
    double rate = 0.0;  // bytes per second, 0 = not measured yet

    void sample(const std::string& f, u64 done, double t) {
        if (f != file || lastT < 0.0 || done < lastBytes) {  // a new file (or a restarted one): measure again
            file = f;
            lastT = t;
            lastBytes = done;
            rate = 0.0;
            return;
        }
        const double dt = t - lastT;
        if (dt < 0.5) return;
        const double now = static_cast<double>(done - lastBytes) / dt;
        rate = rate <= 0.0 ? now : rate * 0.7 + now * 0.3;
        lastT = t;
        lastBytes = done;
    }

    // "  10.0 MB/s, 0:09 left", or "" while nothing is measured
    std::string label(u64 done, u64 total) const {
        if (rate <= 0.0 || total == 0 || done > total) return {};
        char speed[32];
        if (rate >= 1048576.0)
            std::snprintf(speed, sizeof(speed), "%.1f MB/s", rate / 1048576.0);
        else
            std::snprintf(speed, sizeof(speed), "%.0f KB/s", rate / 1024.0);
        const u64 s = static_cast<u64>(static_cast<double>(total - done) / rate + 0.5);
        char left[32];
        if (s >= 3600)
            std::snprintf(left, sizeof(left), "%llu:%02llu:%02llu", static_cast<unsigned long long>(s / 3600),
                          static_cast<unsigned long long>(s / 60 % 60), static_cast<unsigned long long>(s % 60));
        else
            std::snprintf(left, sizeof(left), "%llu:%02llu", static_cast<unsigned long long>(s / 60),
                          static_cast<unsigned long long>(s % 60));
        return std::string("  ") + speed + ", " + left + " left";
    }
};

}  // namespace uaro
