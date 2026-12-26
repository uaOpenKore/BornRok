#include "core/SysMem.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <sstream>
#include <string>
#if defined(__linux__)
#include <filesystem>
#endif

#if defined(__linux__) || defined(__APPLE__)
#include <time.h>
#include <unistd.h>
#include <sys/resource.h>
#endif
#if defined(__APPLE__)
#include <mach/mach.h>
#include <sys/sysctl.h>
#endif
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#if !defined(WINAPI_FAMILY) || WINAPI_FAMILY == WINAPI_FAMILY_DESKTOP_APP
#ifndef PSAPI_VERSION
#define PSAPI_VERSION 2  // K32GetProcessMemoryInfo from kernel32: no psapi.lib to link
#endif
#include <psapi.h>
#if defined(_M_X64) || defined(__x86_64__)
#include <intrin.h>  // __rdtsc
#endif
#define UARO_WIN_DESKTOP 1
#endif
#endif

namespace uaro {

namespace {
std::string slurp(const char* path) {
    std::ifstream in(path);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
}  // namespace

MemInfo parseMeminfo(const std::string& text) {
    MemInfo m;
    i64 swapTotal = -1, swapFree = -1;
    std::istringstream in(text);
    std::string key;
    i64 value = 0;
    std::string unit;
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream ls(line);
        if (!(ls >> key >> value)) continue;
        if (key == "MemAvailable:") m.availKb = value;
        else if (key == "MemTotal:") m.totalKb = value;
        else if (key == "SwapTotal:") swapTotal = value;
        else if (key == "SwapFree:") swapFree = value;
    }
    if (swapTotal >= 0 && swapFree >= 0) m.swapUsedKb = swapTotal - swapFree;
    return m;
}

i64 parseStatmRssPages(const std::string& text) {
    std::istringstream in(text);
    i64 size = 0, resident = 0;
    if (!(in >> size >> resident)) return -1;
    return resident;
}

MemInfo readMemInfo() {
#if defined(__linux__)
    return parseMeminfo(slurp("/proc/meminfo"));
#elif defined(_WIN32) && defined(UARO_WIN_DESKTOP)
    MemInfo m;
    MEMORYSTATUSEX st{};
    st.dwLength = sizeof(st);
    if (GlobalMemoryStatusEx(&st)) {
        m.availKb = static_cast<i64>(st.ullAvailPhys / 1024);
        m.totalKb = static_cast<i64>(st.ullTotalPhys / 1024);
    }
    return m;
#elif defined(__APPLE__)
    MemInfo m;
    u64 bytes = 0;
    size_t len = sizeof(bytes);
    if (sysctlbyname("hw.memsize", &bytes, &len, nullptr, 0) == 0) m.totalKb = static_cast<i64>(bytes / 1024);
    return m;
#else
    return {};
#endif
}

i64 readProcessRssBytes() {
#if defined(__linux__)
    const i64 pages = parseStatmRssPages(slurp("/proc/self/statm"));
    const long page = sysconf(_SC_PAGESIZE);
    return (pages >= 0 && page > 0) ? pages * static_cast<i64>(page) : -1;
#elif defined(UARO_WIN_DESKTOP)
    PROCESS_MEMORY_COUNTERS pmc{};
    pmc.cb = sizeof(pmc);
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return static_cast<i64>(pmc.WorkingSetSize);
    return -1;
#elif defined(__APPLE__)
    mach_task_basic_info info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS)
        return static_cast<i64>(info.resident_size);
    return -1;
#else
    return -1;
#endif
}

i64 parseStatusPrivateKb(const std::string& text) {
    std::istringstream in(text);
    std::string line, key;
    i64 anon = -1, swap = 0, v = 0;
    while (std::getline(in, line)) {
        std::istringstream ls(line);
        if (!(ls >> key >> v)) continue;
        if (key == "RssAnon:") anon = v;
        else if (key == "VmSwap:") swap = v;
    }
    return anon < 0 ? -1 : anon + swap;
}

ThreadCost readThreadCost() {
    ThreadCost c;
#if defined(__linux__) || defined(__APPLE__)
    const auto ns = [](clockid_t id) {
        timespec t{};
        clock_gettime(id, &t);
        return static_cast<u64>(t.tv_sec) * 1000000000ull + static_cast<u64>(t.tv_nsec);
    };
    c.ran = ns(CLOCK_THREAD_CPUTIME_ID);
    c.passed = ns(CLOCK_MONOTONIC);
    rusage ru{};
    if (getrusage(RUSAGE_SELF, &ru) == 0) c.faults = static_cast<u64>(ru.ru_minflt) + static_cast<u64>(ru.ru_majflt);
#elif defined(UARO_WIN_DESKTOP)
#if defined(_M_X64) || defined(__x86_64__)
    ULONG64 cycles = 0;
    if (QueryThreadCycleTime(GetCurrentThread(), &cycles)) {
        c.ran = cycles;
        c.passed = __rdtsc();
    }
#endif
    PROCESS_MEMORY_COUNTERS pmc{};
    pmc.cb = sizeof(pmc);
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) c.faults = pmc.PageFaultCount;
#endif
    return c;
}

i64 readProcessPrivateBytes() {
#if defined(__linux__)
    const i64 kb = parseStatusPrivateKb(slurp("/proc/self/status"));
    return kb < 0 ? -1 : kb * 1024;
#elif defined(UARO_WIN_DESKTOP)
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc)))
        return static_cast<i64>(pmc.PrivateUsage);
    return -1;
#else
    return -1;
#endif
}

double readProcessCpuSeconds() {
#if defined(__linux__) || defined(__APPLE__)
    rusage ru{};
    if (getrusage(RUSAGE_SELF, &ru) != 0) return -1.0;
    return static_cast<double>(ru.ru_utime.tv_sec + ru.ru_stime.tv_sec) +
           static_cast<double>(ru.ru_utime.tv_usec + ru.ru_stime.tv_usec) / 1e6;
#elif defined(_WIN32)
    FILETIME c, e, k, u;
    if (!GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) return -1.0;
    auto t = [](const FILETIME& f) {
        return static_cast<double>((static_cast<unsigned long long>(f.dwHighDateTime) << 32) | f.dwLowDateTime) / 1e7;
    };
    return t(k) + t(u);
#else
    return -1.0;
#endif
}

CpuUse readProcessCpuUse() {
    CpuUse c;
#if defined(UARO_WIN_DESKTOP) && (defined(_M_X64) || defined(__x86_64__))
    ULONG64 cycles = 0;
    if (QueryProcessCycleTime(GetCurrentProcess(), &cycles)) {
        c.ran = cycles;
        c.passed = __rdtsc();
    }
#else
    const double sec = readProcessCpuSeconds();
    if (sec < 0.0) return c;
    c.ran = static_cast<u64>(sec * 1e9);
    c.passed = static_cast<u64>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
    return c;
}

double cpuUseShare(const CpuUse& a, const CpuUse& b, unsigned cores) {
    if (a.passed == 0 || b.passed <= a.passed || b.ran < a.ran || cores == 0) return -1.0;
    return std::min(1.0, static_cast<double>(b.ran - a.ran) / (static_cast<double>(b.passed - a.passed) * cores));
}

i64 readProcessTakenBytes() {
#if defined(__APPLE__)
    task_vm_info_data_t info{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS)
        return static_cast<i64>(info.phys_footprint);
#endif
    return std::max(readProcessPrivateBytes(), readProcessRssBytes());
}

#if defined(__linux__)
namespace {
// The first hwmon sensor whose driver name is in `names`: its temp1_input (millidegrees) in degrees C.
double hwmonTemp(std::initializer_list<const char*> names) {
    namespace fsys = std::filesystem;
    std::error_code ec;
    for (const auto& e : fsys::directory_iterator("/sys/class/hwmon", ec)) {
        std::string nm = slurp((e.path() / "name").string().c_str());
        while (!nm.empty() && (nm.back() == '\n' || nm.back() == ' ')) nm.pop_back();
        for (const char* want : names)
            if (nm == want) {
                const std::string t = slurp((e.path() / "temp1_input").string().c_str());
                if (!t.empty()) return std::atof(t.c_str()) / 1000.0;
            }
    }
    return -1.0;
}
}  // namespace
#endif

#if defined(_WIN32) && defined(UARO_WIN_DESKTOP)
namespace {
// NVIDIA's NVML ships with the driver (nvml.dll in System32): GPU 0's core temperature.
double nvmlGpuTemp() {
    using InitFn = int (*)();
    using HandleFn = int (*)(unsigned, void**);
    using TempFn = int (*)(void*, int, unsigned*);
    static HMODULE dll = nullptr;
    static void* dev = nullptr;
    static TempFn temp = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        dll = LoadLibraryA("nvml.dll");
        if (dll) {
            auto init = reinterpret_cast<InitFn>(GetProcAddress(dll, "nvmlInit_v2"));
            auto handle = reinterpret_cast<HandleFn>(GetProcAddress(dll, "nvmlDeviceGetHandleByIndex_v2"));
            temp = reinterpret_cast<TempFn>(GetProcAddress(dll, "nvmlDeviceGetTemperature"));
            if (!init || !handle || !temp || init() != 0 || handle(0, &dev) != 0) temp = nullptr;
        }
    }
    unsigned t = 0;
    if (temp && dev && temp(dev, 0 /*NVML_TEMPERATURE_GPU*/, &t) == 0) return static_cast<double>(t);
    return -1.0;
}
}  // namespace
#endif

double readCpuTempC() {
#if defined(__linux__)
    return hwmonTemp({"k10temp", "zenpower", "coretemp", "cpu_thermal", "soc_thermal", "acpitz"});
#else
    return -1.0;
#endif
}

double readGpuTempC() {
#if defined(__linux__)
    return hwmonTemp({"amdgpu", "radeon", "nouveau"});
#elif defined(_WIN32) && defined(UARO_WIN_DESKTOP)
    return nvmlGpuTemp();
#else
    return -1.0;
#endif
}

SysCpuTimes parseProcStatCpu(const std::string& text) {
    SysCpuTimes t;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("cpu ", 0) != 0) continue;
        std::istringstream ls(line.substr(4));
        u64 v[10] = {};
        int n = 0;
        while (n < 10 && (ls >> v[n])) ++n;
        if (n < 4) return t;
        // user nice system idle iowait irq softirq steal (guest/guest_nice are already inside user/nice)
        for (int i = 0; i < std::min(n, 8); ++i) t.total += v[i];
        t.idle = v[3] + (n > 4 ? v[4] : 0);
        return t;
    }
    return t;
}

SysCpuTimes readSystemCpuTimes() {
#if defined(__linux__)
    return parseProcStatCpu(slurp("/proc/stat"));
#elif defined(UARO_WIN_DESKTOP)
    FILETIME idle, kernel, user;
    if (!GetSystemTimes(&idle, &kernel, &user)) return {};
    auto u = [](const FILETIME& f) { return (static_cast<u64>(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    SysCpuTimes t;
    t.idle = u(idle);
    t.total = u(kernel) + u(user);  // kernel time includes the idle time
    return t;
#elif defined(__APPLE__)
    host_cpu_load_info_data_t info;
    mach_msg_type_number_t count = HOST_CPU_LOAD_INFO_COUNT;
    if (host_statistics(mach_host_self(), HOST_CPU_LOAD_INFO, reinterpret_cast<host_info_t>(&info), &count) !=
        KERN_SUCCESS)
        return {};
    SysCpuTimes t;
    for (int i = 0; i < CPU_STATE_MAX; ++i) t.total += info.cpu_ticks[i];
    t.idle = info.cpu_ticks[CPU_STATE_IDLE];
    return t;
#else
    return {};
#endif
}

double cpuBusyShare(const SysCpuTimes& a, const SysCpuTimes& b) {
    if (a.total == 0 || b.total <= a.total || b.idle < a.idle) return -1.0;
    const double dt = static_cast<double>(b.total - a.total);
    const double di = static_cast<double>(b.idle - a.idle);
    return std::clamp(1.0 - di / dt, 0.0, 1.0);
}

}  // namespace uaro
