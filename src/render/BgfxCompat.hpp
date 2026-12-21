#pragma once
// Both bgfx generations this client builds with (S. 2026-11-29, "давай попробуем обновить вулкан"):
//  - the old API (vcpkg's 1.129 and the consoles' vendor forks): Init::resolution, reset(w, h, flags),
//    bgfx/platform.h's setPlatformData, the BGFX_CAPS_INSTANCING / TEXTURE_BLIT / OCCLUSION_QUERY caps;
//  - the swap-chain API (bgfx 1.15x+, vcpkg-ports/bgfx is 1.172): Init::swapChain, reset(flags, &swapChain),
//    MSAA as a per-surface BGFX_SWAP_CHAIN_* flag, a new nwh through reset, blit(view, TextureRegion, ...),
//    and those three caps gone because every backend has them now (bgfx #3962).
#include <bgfx/bgfx.h>

#if defined(BGFX_SWAP_CHAIN_MSAA_MASK)
#define UARO_BGFX_SWAPCHAIN_API 1
#else
#define UARO_BGFX_SWAPCHAIN_API 0
#endif

namespace uaro::bgfxc {

// Triple buffering (S. 20.12: 94 % of the small hitches' time was waiting in present): with vsync a frame that misses
// the refresh no longer holds the next one up for a whole extra refresh. 0 = the driver's minimum (usually 2).
constexpr uint8_t kBackBuffers = 3;
// Frames the CPU may queue ahead of the GPU (S. 21.12: 30-85 ms waits in present): 0 = bgfx's default; a settings knob
// (game.cfg `latency`) for A/B on his card. Only the swap-chain API takes it on a reset.
inline uint8_t g_maxFrameLatency = 0;

// `flags` as the old API took them: BGFX_RESET_* with the MSAA bits. nwh: a new native window, or null.
inline void reset(uint32_t width, uint32_t height, uint32_t flags, void* nwh = nullptr) {
#if UARO_BGFX_SWAPCHAIN_API
    bgfx::SwapChain sc;
    sc.nwh = nwh;
    sc.width = width;
    sc.height = height;
    sc.flags = flags & BGFX_RESET_MSAA_MASK;  // the same bits as BGFX_SWAP_CHAIN_MSAA_*
    sc.numBackBuffers = kBackBuffers;
    sc.maxFrameLatency = g_maxFrameLatency;
    bgfx::reset(flags & ~BGFX_RESET_MSAA_MASK, &sc);
#else
    (void)nwh;
    bgfx::reset(width, height, flags);
#endif
}

inline void initWindow(bgfx::Init& init, void* nwh, void* ndt, uint32_t width, uint32_t height, uint32_t flags) {
#if UARO_BGFX_SWAPCHAIN_API
    init.swapChain.nwh = nwh;
    init.swapChain.ndt = ndt;
    init.swapChain.width = width;
    init.swapChain.height = height;
    init.swapChain.flags = flags & BGFX_RESET_MSAA_MASK;
    init.swapChain.numBackBuffers = kBackBuffers;
    init.swapChain.maxFrameLatency = g_maxFrameLatency;
    init.reset = flags & ~BGFX_RESET_MSAA_MASK;
#else
    init.resolution.width = width;
    init.resolution.height = height;
    init.resolution.reset = flags;
    init.resolution.numBackBuffers = kBackBuffers;
    init.platformData.nwh = nwh;
    init.platformData.ndt = ndt;
#endif
}

inline bool hasInstancing(const bgfx::Caps* caps) {
#ifdef BGFX_CAPS_INSTANCING
    return caps && (caps->supported & BGFX_CAPS_INSTANCING) != 0;
#else
    return caps != nullptr;
#endif
}

inline bool hasTextureBlit(const bgfx::Caps* caps) {
#ifdef BGFX_CAPS_TEXTURE_BLIT
    return caps && (caps->supported & BGFX_CAPS_TEXTURE_BLIT) != 0;
#else
    return caps != nullptr;
#endif
}

inline bool hasOcclusionQuery(const bgfx::Caps* caps) {
#ifdef BGFX_CAPS_OCCLUSION_QUERY
    return caps && (caps->supported & BGFX_CAPS_OCCLUSION_QUERY) != 0;
#else
    return caps != nullptr;
#endif
}

// A whole 2D texture copied into another of the same size.
inline void blitWhole(bgfx::ViewId view, bgfx::TextureHandle dst, bgfx::TextureHandle src) {
#if UARO_BGFX_SWAPCHAIN_API
    bgfx::TextureRegion d, s;
    d.init(dst);
    s.init(src);
    bgfx::blit(view, d, s);
#else
    bgfx::blit(view, dst, 0, 0, src);
#endif
}

// Memory our textures / render targets hold, in bytes (<= 0: not known). bgfx 1.178 dropped
// Stats::textureMemoryUsed / rtMemoryUsed for gpuMemoryUsedByType[MemoryType::*]: the same estimate on
// D3D/GL, the renderer's own allocations on Vulkan (freed blocks move to MemoryType::Internal, so it
// still comes down when maps are freed).
inline int64_t textureMemory(const bgfx::Stats& st) {
#if BGFX_API_VERSION >= 178
    return st.gpuMemoryUsedByType[bgfx::MemoryType::Texture];
#else
    return st.textureMemoryUsed;
#endif
}

inline int64_t renderTargetMemory(const bgfx::Stats& st) {
#if BGFX_API_VERSION >= 178
    return st.gpuMemoryUsedByType[bgfx::MemoryType::RenderTarget];
#else
    return st.rtMemoryUsed;
#endif
}

}  // namespace uaro::bgfxc
