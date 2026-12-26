#pragma once
#include <string>

#include "core/Types.hpp"

namespace uaro {

// System / process memory for the periodic perf log line. On a 4 GB device shared by the OS, the GPU
// and a co-hosted game server (Switch under L4T), "is it swapping" is the first question; these answer
// it from /proc. Every value is -1 when unknown (non-Linux, unreadable, missing field).
struct MemInfo {
    i64 availKb = -1;     // MemAvailable
    i64 swapUsedKb = -1;  // SwapTotal - SwapFree
    i64 totalKb = -1;     // MemTotal: the physical memory (the client's RAM limit is a share of it)
};

// Parsers for the /proc text formats (kept separate from the readers so they can be unit-tested).
MemInfo parseMeminfo(const std::string& meminfoText);
i64 parseStatmRssPages(const std::string& statmText);  // 2nd field of /proc/self/statm

MemInfo readMemInfo();       // /proc/meminfo
i64 readProcessRssBytes();   // resident memory: /proc/self/statm (Linux), the working set (Windows), task_info (macOS)
// What a stretch of the calling thread cost, by the difference of two of these: `ran` of `passed` = the share of it the
// thread was running (the rest it waited: a lock, the disk, another thread's turn); `faults` = page faults of the whole
// process. Same unit for ran and passed; 0 / 0 where unknown. About a microsecond.
struct ThreadCost {
    u64 ran = 0, passed = 0, faults = 0;
};
ThreadCost readThreadCost();

// Memory the process has allocated for itself, resident or paged out (S. 16.12 log: the Windows working set fell
// 6.35 -> 0.87 GB with nothing freed -- the OS trimmed it). Windows: PrivateUsage (commit); Linux: RssAnon + VmSwap
// from /proc/self/status; -1 elsewhere.
i64 readProcessPrivateBytes();
i64 parseStatusPrivateKb(const std::string& statusText);  // RssAnon + VmSwap, kB; -1 without RssAnon
// CPU time this process has used so far (user + system, all threads), in seconds; -1 = unknown. Two readings
// over a wall-clock interval give the CPU load (the on-screen perf counter, S. 2026-11-23).
double readProcessCpuSeconds();
// The same as counters for a precise share: `ran` of `passed` x cores. Windows x64: the threads' own cycles against the
// TSC -- GetProcessTimes only charges whole timer ticks to whoever runs at the tick, so threads that wake for a
// millisecond each frame go uncounted (S. 26.12 «статистика показывает не полную статистику»). Elsewhere the CPU
// seconds above against a steady clock, in ns. 0 / 0 = unknown.
struct CpuUse {
    u64 ran = 0, passed = 0;
};
CpuUse readProcessCpuUse();
double cpuUseShare(const CpuUse& a, const CpuUse& b, unsigned cores);  // a earlier, b later; 0..1, -1 = unknown
// The memory the game takes, for the on-screen counter: its own allocations even where the system has moved them out of
// the working set (S. 26.12 log: 2.9 GB resident of 12.1 taken after the window was minimized), or the resident size
// where that is larger or the only one known. macOS: the footprint Activity Monitor shows. -1 = unknown.
i64 readProcessTakenBytes();
// Temperatures for the on-screen counter (S. 2026-11-23), degrees C; -1 = unknown. Linux: hwmon (k10temp /
// coretemp / zenpower / cpu_thermal; amdgpu / radeon / nouveau). Windows: GPU only for NVIDIA (nvml.dll from the
// driver); the CPU and AMD/Intel GPUs expose no temperature without a vendor SDK or admin rights there.
double readCpuTempC();
double readGpuTempC();

// Whole-system CPU time counters (all cores, all processes), for the lazy upscale's "processor under 60 %" gate
// (S. 20.12). Two readings give the busy share: 1 - d(idle) / d(total). total 0 = unknown.
struct SysCpuTimes {
    u64 idle = 0;
    u64 total = 0;
};
SysCpuTimes parseProcStatCpu(const std::string& procStatText);  // the "cpu " line of /proc/stat
SysCpuTimes readSystemCpuTimes();  // /proc/stat (Linux, ChromeOS), GetSystemTimes (Windows), host_statistics (macOS)
double cpuBusyShare(const SysCpuTimes& a, const SysCpuTimes& b);  // a earlier, b later; -1 = unknown

}  // namespace uaro
