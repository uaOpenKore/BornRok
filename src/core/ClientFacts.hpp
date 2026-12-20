#pragma once
// What the client runs on, sent once to the map server for its log (S. 20.12: «клиент отправлял на сервер для
// логирования платформу: ос, сборка, видео карта, версия видео драйвера … и на каком рендере»). Filled on the main
// thread at start (SysInfo, VulkanProbe, RenderDevice); read when the map connection is up.
#include <string>

namespace uaro::facts {

inline std::string os;        // "Windows 11 (build 26100)", "Linux Ubuntu 24.04", "SteamDeck SteamOS 3.6", "Android"...
inline std::string gpu;       // the adapter's name
inline std::string driver;    // its driver version, as the maker numbers it
inline std::string renderer;  // the bgfx backend: Vulkan, Direct3D 11, Metal, OpenGL ES...

inline const char* arch() {
#if defined(_M_ARM64) || defined(__aarch64__)
    return "arm64";
#elif defined(_M_X64) || defined(__x86_64__)
    return "x64";
#elif defined(_M_ARM) || defined(__arm__)
    return "arm32";
#elif defined(_M_IX86) || defined(__i386__)
    return "x86";
#else
    return "other";
#endif
}

}  // namespace uaro::facts
