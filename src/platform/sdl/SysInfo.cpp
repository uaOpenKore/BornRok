// System facts for the log (S. 19.12: «добавь в лог версию драйвера и доп инфу всю, что может криво или неправильно
// запускаться/инициализироваться»): OS + build, CPU, RAM, every GPU adapter with its driver version and video
// memory (Windows: DXGI), the displays with their modes and scales, the SDL version. Read-only queries, no device is
// created; a query that fails just logs less.
#include "platform/sdl/SysInfo.hpp"

#include <SDL3/SDL.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi.h>
#elif !defined(__ANDROID__)
#include <sys/utsname.h>
#endif

#include "core/ClientFacts.hpp"
#include "core/Log.hpp"

namespace uaro::sysinfo {
namespace {

#if defined(_WIN32)
std::string narrow(const wchar_t* w) {
    if (!w) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

void logWindows() {
    // RtlGetVersion: the real version (GetVersionEx lies to an unmanifested exe)
    OSVERSIONINFOW vi{};
    vi.dwOSVersionInfoSize = sizeof(vi);
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    if (HMODULE nt = GetModuleHandleW(L"ntdll.dll"))
        if (auto fn = reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void*>(GetProcAddress(nt, "RtlGetVersion"))))
            fn(&vi);
    char disp[64] = {0};
    DWORD dn = sizeof(disp);
    RegGetValueA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", "DisplayVersion", RRF_RT_REG_SZ,
                 nullptr, disp, &dn);
    log::info("sys: Windows {} {}.{} build {} {}", vi.dwBuildNumber >= 22000 ? "11" : "10", vi.dwMajorVersion,
              vi.dwMinorVersion, vi.dwBuildNumber, disp);
    facts::os = std::string("Windows ") + (vi.dwBuildNumber >= 22000 ? "11" : "10") + " (build " +
                std::to_string(vi.dwBuildNumber) + (disp[0] ? std::string(" ") + disp : std::string()) + ")";
    char cpu[128] = {0};
    DWORD cn = sizeof(cpu);
    if (RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "ProcessorNameString",
                     RRF_RT_REG_SZ, nullptr, cpu, &cn) == ERROR_SUCCESS)
        log::info("sys: CPU {}", cpu);

    // Every adapter DXGI sees (a laptop's two GPUs, a remote/basic display driver...) with its user-mode driver
    // version -- the number the GPU maker's driver page shows (NVIDIA: the last 5 digits, 32.0.15.6094 = 560.94).
    HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
    if (!dxgi) {
        log::warn("sys: dxgi.dll not loadable -- no adapter list");
        return;
    }
    using CreateFn = HRESULT(WINAPI*)(REFIID, void**);
    auto create = reinterpret_cast<CreateFn>(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1")));
    IDXGIFactory1* fac = nullptr;
    if (!create || FAILED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&fac))) || !fac) {
        log::warn("sys: CreateDXGIFactory1 failed -- no adapter list");
        FreeLibrary(dxgi);
        return;
    }
    IDXGIAdapter1* ad = nullptr;
    for (UINT i = 0; fac->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 d{};
        ad->GetDesc1(&d);
        const bool soft = (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
        LARGE_INTEGER umd{};
        std::string drv = "?";
        if (SUCCEEDED(ad->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd))) {
            const unsigned a = HIWORD(umd.HighPart), b = LOWORD(umd.HighPart), c = HIWORD(umd.LowPart),
                           e = LOWORD(umd.LowPart);
            drv = std::to_string(a) + "." + std::to_string(b) + "." + std::to_string(c) + "." + std::to_string(e);
            if (d.VendorId == 0x10de) {  // NVIDIA's own numbering
                const unsigned nv = (c % 10) * 10000 + e;
                drv += " (NVIDIA " + std::to_string(nv / 100) + "." + (nv % 100 < 10 ? "0" : "") +
                       std::to_string(nv % 100) + ")";
            }
        }
        // output count = displays wired to this adapter (0 on a laptop's discrete GPU behind the iGPU)
        UINT outs = 0;
        for (IDXGIOutput* o = nullptr; ad->EnumOutputs(outs, &o) != DXGI_ERROR_NOT_FOUND; ++outs) o->Release();
        log::info("sys: GPU {} '{}' vendor 0x{:04x} device 0x{:04x} rev {} | driver {} | VRAM {} MB, shared {} MB | "
                  "{} display(s){}",
                  i, narrow(d.Description), d.VendorId, d.DeviceId, d.Revision, drv,
                  static_cast<unsigned long long>(d.DedicatedVideoMemory >> 20),
                  static_cast<unsigned long long>(d.SharedSystemMemory >> 20), outs,
                  soft ? " | SOFTWARE adapter" : "");
        if (facts::gpu.empty() && !soft) {  // the first hardware adapter: the one the renderer takes by default
            facts::gpu = narrow(d.Description);
            facts::driver = drv;
        }
        ad->Release();
    }
    fac->Release();
    FreeLibrary(dxgi);
}
#endif

#if !defined(_WIN32) && !defined(__ANDROID__)
void logUnix() {
    utsname u{};
    if (uname(&u) == 0) log::info("sys: {} {} {}", u.sysname, u.release, u.machine);
    std::ifstream os("/etc/os-release");
    std::string distro;
    for (std::string line; std::getline(os, line);)
        if (line.rfind("PRETTY_NAME=", 0) == 0) {
            log::info("sys: distro {}", line.substr(12));
            distro = line.substr(12);
            if (distro.size() >= 2 && distro.front() == '"' && distro.back() == '"') distro = distro.substr(1, distro.size() - 2);
            break;
        }
    // a Steam Deck: Valve's board (SteamOS sets SteamDeck=1 in Game Mode too)
    std::string board;
    std::ifstream bv("/sys/class/dmi/id/board_vendor");
    std::getline(bv, board);
    const char* sd = std::getenv("SteamDeck");
    const bool deck = board.rfind("Valve", 0) == 0 || (sd && std::strcmp(sd, "1") == 0);
    if (!distro.empty()) facts::os = std::string(deck ? "SteamDeck " : "Linux ") + distro;
    else if (deck) facts::os = "SteamDeck";
    std::ifstream ci("/proc/cpuinfo");
    for (std::string line; std::getline(ci, line);)
        if (line.rfind("model name", 0) == 0 || line.rfind("Hardware", 0) == 0) {
            const auto p = line.find(':');
            if (p != std::string::npos) log::info("sys: CPU{}", line.substr(p + 1));
            break;
        }
}
#endif

}  // namespace

void logSystem() {
    const int v = SDL_GetVersion();
    log::info("sys: platform {}, SDL {}.{}.{}, {} logical cores, RAM {} MB", SDL_GetPlatform(), SDL_VERSIONNUM_MAJOR(v),
              SDL_VERSIONNUM_MINOR(v), SDL_VERSIONNUM_MICRO(v), SDL_GetNumLogicalCPUCores(), SDL_GetSystemRAM());
    facts::os = SDL_GetPlatform();  // macOS / iOS / Android / Linux...; Windows and Linux name it closer below
#if defined(_WIN32)
    logWindows();
#elif !defined(__ANDROID__)
    logUnix();
#endif
    int n = 0;
    if (SDL_DisplayID* ids = SDL_GetDisplays(&n)) {
        const SDL_DisplayID primary = SDL_GetPrimaryDisplay();
        for (int i = 0; i < n; ++i) {
            const SDL_DisplayMode* m = SDL_GetCurrentDisplayMode(ids[i]);
            const char* name = SDL_GetDisplayName(ids[i]);
            log::info("sys: display {} '{}'{}: {}x{} @ {:.0f} Hz, pixel density {:.2f}, content scale {:.2f}", i,
                      name ? name : "?", ids[i] == primary ? " (primary)" : "", m ? m->w : 0, m ? m->h : 0,
                      m ? m->refresh_rate : 0.0f, m ? m->pixel_density : 0.0f, SDL_GetDisplayContentScale(ids[i]));
        }
        SDL_free(ids);
    } else {
        log::warn("sys: no displays reported ({})", SDL_GetError());
    }
}

bool windowDisplayPixels(void* sdlWindow, int& w, int& h) {
    w = h = 0;
    SDL_Window* win = static_cast<SDL_Window*>(sdlWindow);
    const SDL_DisplayID id = win ? SDL_GetDisplayForWindow(win) : 0;
    const SDL_DisplayMode* m = id ? SDL_GetCurrentDisplayMode(id) : nullptr;
    if (!m) return false;
    const float d = m->pixel_density > 0.0f ? m->pixel_density : 1.0f;  // macOS Retina: points x 2
    w = static_cast<int>(m->w * d + 0.5f);
    h = static_cast<int>(m->h * d + 0.5f);
    return w > 0 && h > 0;
}

void logWindow(void* sdlWindow) {
    SDL_Window* w = static_cast<SDL_Window*>(sdlWindow);
    if (!w) return;
    int lw = 0, lh = 0, pw = 0, ph = 0;
    SDL_GetWindowSize(w, &lw, &lh);
    SDL_GetWindowSizeInPixels(w, &pw, &ph);
    const SDL_DisplayID d = SDL_GetDisplayForWindow(w);
    const char* name = SDL_GetDisplayName(d);
    log::info("sys: window {}x{} (pixels {}x{}), pixel density {:.2f}, display scale {:.2f}, on '{}'{}", lw, lh, pw, ph,
              SDL_GetWindowPixelDensity(w), SDL_GetWindowDisplayScale(w), name ? name : "?",
              (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN) ? ", fullscreen" : "");
}

}  // namespace uaro::sysinfo
