// The Vulkan driver behind the running Vulkan backend, for the log (S. 19.12): loader + instance version and, per
// physical device, its name, type, Vulkan API version and DRIVER version (decoded the way each vendor numbers it).
// Called only once bgfx already runs on Vulkan, so the driver is known to start; nothing is kept.
#include "render/VulkanProbe.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#if defined(CLIENT_CONSOLE) || defined(CLIENT_UWP)
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "core/ClientFacts.hpp"
#include "core/Log.hpp"

#if !defined(CLIENT_CONSOLE) && !defined(CLIENT_UWP)
namespace uaro::vkprobe {
namespace {

// The few Vulkan types needed, laid out as vulkan_core.h has them (no Vulkan SDK headers in the build).
using VkInstance = struct VkInstance_T*;
using VkPhysicalDevice = struct VkPhysicalDevice_T*;
using PFN_void = void (*)();
struct VkApplicationInfo {
    int sType;  // 0
    const void* pNext;
    const char* pApplicationName;
    uint32_t applicationVersion;
    const char* pEngineName;
    uint32_t engineVersion;
    uint32_t apiVersion;
};
struct VkInstanceCreateInfo {
    int sType;  // 1
    const void* pNext;
    uint32_t flags;
    const VkApplicationInfo* pApplicationInfo;
    uint32_t enabledLayerCount;
    const char* const* ppEnabledLayerNames;
    uint32_t enabledExtensionCount;
    const char* const* ppEnabledExtensionNames;
};
// VkPhysicalDeviceProperties: these leading members, then limits + sparse properties (~800 bytes more)
struct VkPhysicalDevicePropertiesHead {
    uint32_t apiVersion;
    uint32_t driverVersion;
    uint32_t vendorID;
    uint32_t deviceID;
    int deviceType;
    char deviceName[256];
};
using PFN_GetInstanceProcAddr = PFN_void (*)(VkInstance, const char*);
using PFN_EnumerateInstanceVersion = int (*)(uint32_t*);
using PFN_CreateInstance = int (*)(const VkInstanceCreateInfo*, const void*, VkInstance*);
using PFN_DestroyInstance = void (*)(VkInstance, const void*);
using PFN_EnumeratePhysicalDevices = int (*)(VkInstance, uint32_t*, VkPhysicalDevice*);
using PFN_GetPhysicalDeviceProperties = void (*)(VkPhysicalDevice, void*);

std::string api(uint32_t v) {
    return std::to_string(v >> 22 & 0x7f) + "." + std::to_string(v >> 12 & 0x3ff) + "." + std::to_string(v & 0xfff);
}

std::string driver(uint32_t vendor, uint32_t v) {
    if (vendor == 0x10de)  // NVIDIA: 10.8.8.6 bits
        return std::to_string(v >> 22 & 0x3ff) + "." + std::to_string(v >> 14 & 0xff) + "." +
               std::to_string(v >> 6 & 0xff) + "." + std::to_string(v & 0x3f);
#if defined(_WIN32)
    if (vendor == 0x8086)  // Intel on Windows: 18.14
        return std::to_string(v >> 14) + "." + std::to_string(v & 0x3fff);
#endif
    return api(v) + " (raw 0x" + [&] {
        char b[16];
        std::snprintf(b, sizeof(b), "%08x", v);
        return std::string(b);
    }() + ")";
}

const char* typeName(int t) {
    switch (t) {
        case 1: return "integrated";
        case 2: return "discrete";
        case 3: return "virtual";
        case 4: return "CPU (software)";
        default: return "other";
    }
}

}  // namespace

void logDrivers() {
#if defined(_WIN32)
    HMODULE lib = LoadLibraryW(L"vulkan-1.dll");
    auto sym = [&](const char* n) { return lib ? reinterpret_cast<void*>(GetProcAddress(lib, n)) : nullptr; };
#elif defined(__APPLE__)
    void* lib = dlopen("libvulkan.1.dylib", RTLD_NOW | RTLD_LOCAL);
    if (!lib) lib = dlopen("libMoltenVK.dylib", RTLD_NOW | RTLD_LOCAL);
    auto sym = [&](const char* n) { return lib ? dlsym(lib, n) : nullptr; };
#else
    void* lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!lib) lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    auto sym = [&](const char* n) { return lib ? dlsym(lib, n) : nullptr; };
#endif
    auto gipa = reinterpret_cast<PFN_GetInstanceProcAddr>(sym("vkGetInstanceProcAddr"));
    if (!gipa) {
        log::warn("render: Vulkan loader not found for the driver report");
        return;
    }
    uint32_t inst = 0x400000;  // 1.0 when vkEnumerateInstanceVersion is missing
    if (auto eiv = reinterpret_cast<PFN_EnumerateInstanceVersion>(gipa(nullptr, "vkEnumerateInstanceVersion"))) eiv(&inst);
    auto create = reinterpret_cast<PFN_CreateInstance>(gipa(nullptr, "vkCreateInstance"));
    VkApplicationInfo app{0, nullptr, "BornRok", 1, "bgfx", 1, 0x400000};
    VkInstanceCreateInfo ci{1, nullptr, 0, &app, 0, nullptr, 0, nullptr};
    VkInstance vi = nullptr;
    if (!create || create(&ci, nullptr, &vi) != 0 || !vi) {
        log::warn("render: Vulkan loader {} -- a probe instance did not start", api(inst));
        return;
    }
    auto destroy = reinterpret_cast<PFN_DestroyInstance>(gipa(vi, "vkDestroyInstance"));
    auto enumPd = reinterpret_cast<PFN_EnumeratePhysicalDevices>(gipa(vi, "vkEnumeratePhysicalDevices"));
    auto props = reinterpret_cast<PFN_GetPhysicalDeviceProperties>(gipa(vi, "vkGetPhysicalDeviceProperties"));
    uint32_t n = 0;
    if (enumPd && props && enumPd(vi, &n, nullptr) == 0 && n > 0) {
        std::vector<VkPhysicalDevice> pds(n);
        enumPd(vi, &n, pds.data());
        log::info("render: Vulkan loader {}, {} device(s)", api(inst), n);
        for (uint32_t i = 0; i < n; ++i) {
            alignas(8) unsigned char buf[4096] = {0};  // the full struct is < 1 KB
            props(pds[i], buf);
            VkPhysicalDevicePropertiesHead h{};
            std::memcpy(&h, buf, sizeof(h));
            h.deviceName[255] = 0;
            log::info("render: Vulkan device {} '{}' ({}) vendor 0x{:04x} device 0x{:04x} | API {} | driver {}", i,
                      h.deviceName, typeName(h.deviceType), h.vendorID, h.deviceID, api(h.apiVersion),
                      driver(h.vendorID, h.driverVersion));
            if (facts::driver.empty() && (h.deviceType == 1 || h.deviceType == 2)) {  // integrated / discrete, when
                facts::gpu = h.deviceName;                                          // the OS gave none (not Windows)
                facts::driver = driver(h.vendorID, h.driverVersion);
            }
        }
    } else {
        log::warn("render: Vulkan loader {} -- no physical devices listed", api(inst));
    }
    if (destroy) destroy(vi, nullptr);
}

}  // namespace uaro::vkprobe
#else
namespace uaro::vkprobe {
void logDrivers() {}  // consoles / UWP: no Vulkan loader to ask
}  // namespace uaro::vkprobe
#endif
