#include "render/RenderDevice.hpp"

#include <bgfx/bgfx.h>
#include "render/BgfxCompat.hpp"
#if !UARO_BGFX_SWAPCHAIN_API
#include <bgfx/platform.h>  // bgfx::setPlatformData (surface re-acquire on Android resume)
#endif

#if defined(__ANDROID__)
#include <android/native_window.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include "core/ClientFacts.hpp"
#include "core/Log.hpp"
#include "render/BgfxSteps.hpp"
#include "render/SceneLook.hpp"
#include "render/Shader.hpp"
#include "render/VulkanProbe.hpp"

namespace uaro {

// A depth format that is drawn to and read in a shader both (the shadow map, the far look).
static bgfx::TextureFormat::Enum readableDepthFormat() {
    const bgfx::Caps* caps = bgfx::getCaps();
    constexpr u32 kBoth = BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER | BGFX_CAPS_FORMAT_TEXTURE_2D;
    for (const auto f : {bgfx::TextureFormat::D24S8, bgfx::TextureFormat::D32F, bgfx::TextureFormat::D24, bgfx::TextureFormat::D16})
        if (caps && (caps->formats[f] & kBoth) == kBoth) return f;
    return bgfx::TextureFormat::Count;
}

namespace {

// MSAA backbuffer flag for the Settings -> Video -> MSAA choice (samples 0/2/4/8). Always OFF on
// Android: budget GLES drivers (e.g. ZTE 8050) crash with a null deref inside
// bgfx::gl::RendererContextGL::submit on the MSAA resolve/blit after the world renders (S. log), and
// MSAA is barely visible on a phone screen anyway.
// The settings' "OpenGL" choice (code 4): GLES on Android (bgfx has no desktop GL there), so Vulkan / OpenGL ES can
// be picked on a phone (S. 19.12 «давай добавим вулкан для андроида»)
#if defined(__ANDROID__)
constexpr bgfx::RendererType::Enum kGlType = bgfx::RendererType::OpenGLES;
#else
constexpr bgfx::RendererType::Enum kGlType = bgfx::RendererType::OpenGL;
#endif

u32 msaaResetFlag(int samples) {
#if defined(__ANDROID__)
    (void)samples;
    return 0u;
#else
    return samples >= 8 ? BGFX_RESET_MSAA_X8 : samples >= 4 ? BGFX_RESET_MSAA_X4
         : samples >= 2 ? BGFX_RESET_MSAA_X2 : 0u;
#endif
}

// Forward bgfx's own diagnostics (renderer pick, GPU, caps, and -- crucially -- shader/format/
// framebuffer errors) into OUR console log. Without this, bgfx writes them only to the platform
// debugger (OutputDebugString on Windows), so a tester just sees a broken window with nothing in the
// log (S.: "неполноценные окна входа на hd6000/rtx3060 -- нужна отладочная инфа по рендеру в консоль").
struct BgfxLogCallback : public bgfx::CallbackI {
    void fatal(const char* path, uint16_t line, bgfx::Fatal::Enum code, const char* str) override {
        log::error("bgfx FATAL (code {}) {}:{}: {}", static_cast<int>(code), path ? path : "?", line,
                   str ? str : "");
        if (code == bgfx::Fatal::DeviceLost) lost_ = true;
    }
    std::atomic<bool> lost_{false};  // set on bgfx's render thread
    void traceVargs(const char* /*path*/, uint16_t /*line*/, const char* fmt, va_list ap) override {
        char buf[2048];
        std::vsnprintf(buf, sizeof(buf), fmt, ap);
        usize n = std::strlen(buf);
        while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = '\0';
        if (n > 0) log::info("bgfx: {}", buf);
    }
    void profilerBegin(const char* name, uint32_t, const char*, uint16_t) override { steps.begin(name, false); }
    void profilerBeginLiteral(const char* name, uint32_t, const char*, uint16_t) override { steps.begin(name, true); }
    void profilerEnd() override { steps.end(); }
    BgfxSteps steps;  // nothing comes in without BGFX_CONFIG_PROFILER (phones, consoles)
    // Shader program / pipeline cache (GL program binaries, the Vulkan pipeline cache, D3D12 PSOs):
    // bgfx hands us opaque blobs keyed by a hash; we keep them as files so the next session skips the
    // driver compile (the first-use hitches every session). Runs on bgfx's render thread; cacheDir_ is
    // set before bgfx::init and never changes after. Empty dir = no cache (consoles).
    uint32_t cacheReadSize(uint64_t id) override {
        if (cacheDir_.empty()) return 0;
        std::error_code ec;
        const auto n = std::filesystem::file_size(cachePath(id), ec);
        const uint32_t sz = (ec || n == 0 || n > kMaxCacheBlob) ? 0 : static_cast<uint32_t>(n);
        // Hit / miss per blob (S. 2026-11-30: the first frame after a map load stalls ~1 s on Vulkan vs 0.3 s on
        // D3D11 -- pipeline creation; this shows whether the on-disk cache is used). Runs on bgfx's thread.
        log::debug("bgfx cache: {} {:016x}{}", sz ? "hit" : "miss", static_cast<unsigned long long>(id),
                  sz ? " (" + std::to_string(sz) + " bytes)" : std::string());
        return sz;
    }
    bool cacheRead(uint64_t id, void* data, uint32_t size) override {
        if (cacheDir_.empty()) return false;
        std::ifstream in(cachePath(id), std::ios::binary);
        return in && in.read(static_cast<char*>(data), size) && in.gcount() == static_cast<std::streamsize>(size);
    }
    void cacheWrite(uint64_t id, const void* data, uint32_t size) override {
        if (cacheDir_.empty() || size == 0 || size > kMaxCacheBlob) return;
        std::error_code ec;
        std::filesystem::create_directories(cacheDir_, ec);
        const std::string path = cachePath(id), tmp = path + ".tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out || !out.write(static_cast<const char*>(data), size)) {
                out.close();
                std::filesystem::remove(tmp, ec);
                return;
            }
        }
        std::filesystem::rename(tmp, path, ec);  // whole file or nothing, even if we die mid-write
        if (ec) std::filesystem::remove(tmp, ec);
        log::debug("bgfx cache: write {:016x} ({} bytes){}", static_cast<unsigned long long>(id), size,
                  ec ? " FAILED" : "");
    }
#if UARO_BGFX_SWAPCHAIN_API
    void screenShot(const char*, uint32_t, uint32_t, uint32_t, bgfx::TextureFormat::Enum, const void*, uint32_t,
                    bool) override {}
#else
    void screenShot(const char*, uint32_t, uint32_t, uint32_t, const void*, uint32_t, bool) override {}
#endif
    void captureBegin(uint32_t, uint32_t, uint32_t, bgfx::TextureFormat::Enum, bool) override {}
    void captureEnd() override {}
    void captureFrame(const void*, uint32_t) override {}

    std::string cacheDir_;

private:
    static constexpr uintmax_t kMaxCacheBlob = 64u << 20;  // sanity cap per blob
    std::string cachePath(uint64_t id) const {
        char name[32];
        std::snprintf(name, sizeof(name), "%016llx.bin", static_cast<unsigned long long>(id));
        return cacheDir_ + "/" + name;
    }
};
BgfxLogCallback g_bgfxCallback;

const char* vendorName(uint16_t id) {
    switch (id) {
        case 0x1002: return "AMD";
        case 0x10de: return "NVIDIA";
        case 0x8086: return "Intel";
        case 0x5143: return "Qualcomm";
        case 0x0000: return "software/none";
        default:     return "unknown";
    }
}

// Log the picked backend, GPU, limits, and whether the texture formats the UI relies on are usable,
// so a broken-render report shows immediately WHICH backend/GPU and WHAT is unsupported.
void logRenderCaps() {
    const bgfx::Caps* caps = bgfx::getCaps();
    if (!caps) return;
    log::info("render: backend={} GPU={} (vendor 0x{:04x} {}, device 0x{:04x})",
              bgfx::getRendererName(caps->rendererType), vendorName(caps->vendorId), caps->vendorId,
              vendorName(caps->vendorId), caps->deviceId);
    facts::renderer = bgfx::getRendererName(caps->rendererType);
    if (facts::gpu.empty()) {  // no name from the OS / Vulkan (Android GLES, Apple Metal): the maker at least
        char id[48];
        std::snprintf(id, sizeof(id), "%s 0x%04x:0x%04x", vendorName(caps->vendorId), caps->vendorId, caps->deviceId);
        facts::gpu = id;
    }
    log::info("render: maxTextureSize={} maxFBAttachments={} numGPUs={}", caps->limits.maxTextureSize,
              caps->limits.maxFBAttachments, caps->numGPUs);
#if BGFX_API_VERSION >= 147
    // bgfx #3793 (API 147): the Vulkan descriptor pools grow on demand (S. 2026-11-29, the big-town crash)
    log::info("render: bgfx API {}, Vulkan descriptor pools grow on demand", BGFX_API_VERSION);
#elif defined(BGFX_UARO_VK_DESCRIPTOR_SETS_PER_FRAME)
    // vcpkg-ports/bgfx: the Vulkan descriptor pool that ran dry in big towns (S. 2026-11-29)
    log::info("render: bgfx API {} patched, Vulkan descriptor sets {} per frame", BGFX_API_VERSION,
              BGFX_UARO_VK_DESCRIPTOR_SETS_PER_FRAME);
#else
    log::info("render: stock bgfx API {}, Vulkan descriptor sets 1024 per frame (vcpkg-ports/bgfx not used)",
              BGFX_API_VERSION);
#endif
    auto fmt2d = [&](bgfx::TextureFormat::Enum f) {
        return (caps->formats[f] & BGFX_CAPS_FORMAT_TEXTURE_2D) != 0;
    };
    log::info("render: tex2d BGRA8={} RGBA8={} A8={} ; instancing={} compute={}",
              fmt2d(bgfx::TextureFormat::BGRA8), fmt2d(bgfx::TextureFormat::RGBA8),
              fmt2d(bgfx::TextureFormat::A8), bgfxc::hasInstancing(caps),
              (caps->supported & BGFX_CAPS_COMPUTE) != 0);
}

}  // namespace

RenderDevice::~RenderDevice() { shutdown(); }

void RenderDevice::setClearColor(u32 rgba) {
    clearColor_ = rgba;
    if (inited_) bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, rgba, 1.0f, 0);
}

bool RenderDevice::init(const NativeWindow& nw, const RenderConfig& cfg) {
    width_ = cfg.width;
    height_ = cfg.height;
    sceneW_ = cfg.width;
    sceneH_ = cfg.height;
    vsync_ = cfg.vsync;
    msaa_ = cfg.msaa;
    g_bgfxCallback.cacheDir_ = cfg.cacheDir;

    // NOTE: bgfx manages its own render thread on desktop. Single-threaded mode
    // (calling bgfx::renderFrame() before init) is needed for Metal on macOS/iOS
    // and is wired up with the mobile backends in v6.
    bgfx::Init init;
#if defined(CLIENT_UWP)
    // UWP/Xbox: bgfx binds a SwapChainForCoreWindow, which its Direct3D12 backend drives from the
    // CoreWindow IUnknown* handed in as nwh. Force it (auto-select can't probe a desktop adapter here).
    init.type = bgfx::RendererType::Direct3D12;
#elif defined(CLIENT_NX)
    // Nintendo Switch: force the NVN backend (the vendor's bgfx console renderer, NDA). nwh = the
    // nn::vi native window from NxPlatform.
    init.type = bgfx::RendererType::Nvn;
#elif defined(CLIENT_PROSPERO)
    // PlayStation 5: force the AGC backend (NDA). nwh = the sceVideoOut surface from PsPlatform.
    init.type = bgfx::RendererType::Agc;
#elif defined(CLIENT_ORBIS)
    // PlayStation 4: force the GNM backend (NDA). Same PsPlatform, PS4 SDK.
    init.type = bgfx::RendererType::Gnm;
#else
    init.type = bgfx::RendererType::Count;  // auto-select best backend
    if (cfg.renderer > 0 && rendererAvailable(cfg.renderer)) {  // the player's choice (Settings > Graphics)
        static const bgfx::RendererType::Enum kTypes[6] = {
            bgfx::RendererType::Count, bgfx::RendererType::Direct3D11, bgfx::RendererType::Direct3D12,
            bgfx::RendererType::Vulkan, kGlType, bgfx::RendererType::Metal};
        init.type = kTypes[cfg.renderer];
    }
#if defined(_WIN32)
    // Windows "Auto" = Vulkan (S. 17.12: "Vulkan по умолчанию на Windows -- ДА"); a machine where it does not
    // start falls back to bgfx's own pick (DX11) just below.
    else if (cfg.renderer == 0 && rendererAvailable(3))
        init.type = bgfx::RendererType::Vulkan;
#endif
#endif
    glNoMsaa_ = init.type == bgfx::RendererType::OpenGL;
    holdWindow(nw.nwh);
    bgfxc::initWindow(init, nw.nwh, nw.ndt, static_cast<u32>(width_), static_cast<u32>(height_), resetFlags());
    init.callback = &g_bgfxCallback;  // route bgfx's own trace/fatal into our console log

    log::info("render: bgfx::init requested type={} {}x{} reset=MSAAx{}{}{}",
              init.type == bgfx::RendererType::Count ? "auto" : bgfx::getRendererName(init.type), width_, height_,
              msaaResetFlag(msaa_) ? msaa_ : 0, vsync_ ? "|vsync" : "",
              cfg.cacheDir.empty() ? "" : " (shader cache on)");
    if (!bgfx::init(init)) {
        if (init.type == bgfx::RendererType::Count) {
            log::error("render: bgfx::init FAILED -- no usable graphics backend (driver/GPU?)");
            return false;
        }
        // the chosen backend does not start on this machine: fall back to bgfx's own pick
        log::warn("render: the chosen backend {} failed to start -- trying auto", bgfx::getRendererName(init.type));
        bool ok = false;
#if defined(_WIN32) && !defined(CLIENT_UWP)
        // Windows: D3D11 next, not bgfx's own pick (D3D12 there, broken on NVIDIA -- S. 19.12)
        if (init.type != bgfx::RendererType::Direct3D11 && rendererAvailable(1)) {
            init.type = bgfx::RendererType::Direct3D11;
            ok = bgfx::init(init);
        }
#endif
        if (!ok) init.type = bgfx::RendererType::Count;
        if (!ok && !bgfx::init(init)) {
            log::error("render: bgfx::init FAILED -- no usable graphics backend (driver/GPU?)");
            return false;
        }
    }
    inited_ = true;
    // OpenGL: no MSAA back buffer (S. 2026-11-24, the picture too bright on GL from the very login screen; his
    // screenshots: GL = DX11 through the sRGB curve, 173 -> 215, 216 -> 237, 235 -> 246). With MSAA bgfx draws the
    // frame into its own multisampled FBO, turns GL_FRAMEBUFFER_SRGB on for FBOs and blits it to the window, and the
    // AMD driver's sRGB-capable window encodes it a second time. Without MSAA nothing is converted.
    if (bgfx::getRendererType() == bgfx::RendererType::OpenGL && !glNoMsaa_) {
        glNoMsaa_ = true;
        if (msaaResetFlag(msaa_)) bgfxc::reset(static_cast<u32>(width_), static_cast<u32>(height_), resetFlags());
    }
    if (glNoMsaa_ && msaaResetFlag(msaa_)) log::info("render: MSAA off on OpenGL (its MSAA back buffer brightens the picture)");

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, clearColor_, 1.0f, 0);
    bgfx::setViewRect(0, 0, 0, static_cast<u16>(width_), static_cast<u16>(height_));

    g_look.sShadow = bgfx::createUniform("s_shadow", bgfx::UniformType::Sampler);
    g_look.uSun = bgfx::createUniform("u_sunShadow", bgfx::UniformType::Vec4, 4);
    g_look.uLampCount = bgfx::createUniform("u_lampCount", bgfx::UniformType::Vec4);
    g_look.uLamps = bgfx::createUniform("u_lamps", bgfx::UniformType::Vec4, static_cast<u16>(SceneLook::kLamps * 2));
    static constexpr u32 kWhite = 0xffffffffu;
    g_look.none = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, SceneLook::kPoint, bgfx::copy(&kWhite, 4));

    logRenderCaps();  // backend / GPU / limits / format support -- the render diagnostics (S.)
    if (bgfx::getRendererType() == bgfx::RendererType::Vulkan) vkprobe::logDrivers();  // driver version (S. 19.12)
    return true;
}

bool RenderDevice::deviceLost() const { return g_bgfxCallback.lost_; }

void RenderDevice::shutdown() {
    if (inited_) {
        destroyHdrTarget();
        destroyFsrTargets();
        destroyGradeTarget();
        destroyGodrayTarget();
        for (int i = 0; i < kPonds; ++i) destroyPondTarget(i);
        destroyReflectTarget();
        destroyComposeTargets();
        auto kill = [](bgfx::ProgramHandle& p) { if (bgfx::isValid(p)) bgfx::destroy(p); p = BGFX_INVALID_HANDLE; };
        kill(tonemapProg_);
        kill(easuProg_);
        kill(rcasProg_);
        kill(gradeProg_);
        kill(godrayProg_);
        kill(vollightProg_);
        kill(bloomBrightProg_);
        kill(bloomBlurProg_);
        kill(bloomCombineProg_);
        kill(aoProg_);
        kill(farProg_);
        for (bgfx::FrameBufferHandle* f : {&shadowFb_, &farFb_}) {
            if (bgfx::isValid(*f)) bgfx::destroy(*f);
            *f = BGFX_INVALID_HANDLE;
        }
        for (bgfx::UniformHandle* u : {&uFarHaze_, &uFarPlace_, &uFarBlur_, &g_look.sShadow, &g_look.uSun, &g_look.uLampCount, &g_look.uLamps}) {
            if (bgfx::isValid(*u)) bgfx::destroy(*u);
            *u = BGFX_INVALID_HANDLE;
        }
        if (bgfx::isValid(g_look.none)) bgfx::destroy(g_look.none);
        g_look.none = BGFX_INVALID_HANDLE;
        g_look.on = false;
        if (bgfx::isValid(sTex_)) bgfx::destroy(sTex_);
        if (bgfx::isValid(uTonemap_)) bgfx::destroy(uTonemap_);
        if (bgfx::isValid(uFsr_)) bgfx::destroy(uFsr_);
        if (bgfx::isValid(uGrade_)) bgfx::destroy(uGrade_);
        if (bgfx::isValid(uGodray_)) bgfx::destroy(uGodray_);
        if (bgfx::isValid(uGodray2_)) bgfx::destroy(uGodray2_);
        if (bgfx::isValid(uVolParams_)) bgfx::destroy(uVolParams_);
        if (bgfx::isValid(uLightScr_)) bgfx::destroy(uLightScr_);
        if (bgfx::isValid(uLightCol_)) bgfx::destroy(uLightCol_);
        if (bgfx::isValid(uBloom_)) bgfx::destroy(uBloom_);
        if (bgfx::isValid(sBloom_)) bgfx::destroy(sBloom_);
        if (bgfx::isValid(uAo_)) bgfx::destroy(uAo_);
        if (bgfx::isValid(uAoParams_)) bgfx::destroy(uAoParams_);
        if (bgfx::isValid(sDepth_)) bgfx::destroy(sDepth_);
        if (bgfx::isValid(fsTri_)) bgfx::destroy(fsTri_);
        sTex_ = uTonemap_ = uFsr_ = uGrade_ = BGFX_INVALID_HANDLE;
        uGodray_ = uGodray2_ = uVolParams_ = uLightScr_ = uLightCol_ = BGFX_INVALID_HANDLE;
        uBloom_ = sBloom_ = BGFX_INVALID_HANDLE;
        uAo_ = uAoParams_ = sDepth_ = BGFX_INVALID_HANDLE;
        fsTri_ = BGFX_INVALID_HANDLE;
        postReady_ = false;
        bgfx::shutdown();
        inited_ = false;
    }
}

void RenderDevice::recomputeRenderSize() {
    sceneW_ = std::max(1, static_cast<int>(std::lround(width_ * fsrScale_)));
    sceneH_ = std::max(1, static_cast<int>(std::lround(height_ * fsrScale_)));
}

void RenderDevice::holdWindow(void* nwh) {
#if defined(__ANDROID__)
    if (nwh == heldWindow_[0]) return;
    if (nwh) ANativeWindow_acquire(static_cast<ANativeWindow*>(nwh));
    // bgfx's render thread may still use the last one: it goes at the next change
    if (heldWindow_[1]) ANativeWindow_release(static_cast<ANativeWindow*>(heldWindow_[1]));
    heldWindow_[1] = heldWindow_[0];
    heldWindow_[0] = nwh;
#else
    (void)nwh;
#endif
}

void RenderDevice::reacquire(const NativeWindow& nw) {
#if defined(__ANDROID__)
    if (!nw.nwh) return;  // gone again already: the next resume brings one
    holdWindow(nw.nwh);
    // Android returns from background with a NEW ANativeWindow; the one bgfx's EGL context was bound to
    // was destroyed while backgrounded. Re-point bgfx at the fresh handle and reset -- this rebuilds the
    // swap chain (and the offscreen HDR/FSR/grade targets), fixing the permanent black screen after
    // minimise -> restore (S. 2026-08-06). Mirrors resize()'s reset + target rebuild.
#if UARO_BGFX_SWAPCHAIN_API
    bgfxc::reset(static_cast<u32>(width_), static_cast<u32>(height_), resetFlags(), nw.nwh);  // a new nwh moves it
#else
    bgfx::PlatformData pd{};
    pd.ndt = nw.ndt;
    pd.nwh = nw.nwh;
    bgfx::setPlatformData(pd);
    bgfxc::reset(static_cast<u32>(width_), static_cast<u32>(height_), resetFlags());
#endif
    bgfx::setViewRect(0, 0, 0, static_cast<u16>(width_), static_cast<u16>(height_));
    if (hdrActive()) createHdrTarget();
    if (fsrActive()) createFsrTargets();
    if (bgfx::isValid(gradeFb_)) createGradeTarget();
#else
    (void)nw;
#endif
}

void RenderDevice::reapplyReset(bool nudge) {
    if (width_ <= 1 || height_ <= 1) return;
    bgfxc::reset(static_cast<u32>(width_), static_cast<u32>(height_ - (nudge ? 1 : 0)), resetFlags());
    bgfx::setViewRect(0, 0, 0, static_cast<u16>(width_), static_cast<u16>(height_));
}

void RenderDevice::resize(int width, int height) {
    if (width <= 0 || height <= 0) return;
    if (width == width_ && height == height_) return;
    width_ = width;
    height_ = height;
    recomputeRenderSize();
    bgfxc::reset(static_cast<u32>(width_), static_cast<u32>(height_), resetFlags());
    bgfx::setViewRect(0, 0, 0, static_cast<u16>(width_), static_cast<u16>(height_));
    if (hdrActive()) createHdrTarget();  // resize the offscreen targets to match
    if (fsrActive()) createFsrTargets();
    if (bgfx::isValid(gradeFb_)) createGradeTarget();
    if (bgfx::isValid(reflectFb_)) createReflectTarget();  // mirror the water-reflection target too (#water)
    if (bgfx::isValid(composeFb_)) createComposeTargets();  // resize the composable scene/ping/blur targets
}

// ---- HDR post-processing (#111) ------------------------------------------------------------
namespace {
// HDR/grade resolve view. These paths route ALL scene views (0,1,2) into the offscreen and blit once
// to the backbuffer, so a high id past the scene views with the default ascending order is correct
// (no reordering needed). The FSR/SSAA path is different: it keeps the UI native and must reorder, so
// it uses low contiguous ids 2/3 for its resolve passes instead (see beginFrame).
constexpr bgfx::ViewId kTonemapView = 200;
// Bloom intermediate pass views (#bloom): above the scene (0..2) and reflect (4) so they run after the
// scene in the default ascending order, and below the UI (250). Combine (204) is last -> it presents.
constexpr bgfx::ViewId kBloomBright = 201, kBloomBlurH = 202, kBloomBlurV = 203, kBloomCombine = 204;
// SSAO view (#ao): past the scene (0..2) and reflect (4) but BEFORE the bloom passes (201+) so, in the
// composable chain, AO writes its result before bloom reads it (views run in ascending order).
constexpr bgfx::ViewId kAoView = 199;
constexpr bgfx::ViewId kFarView = 9;  // the far look: right after the scene (viewOrder)
struct FsVert { float x, y, z, u, v; };  // z is required: the layout declares Position = 3 floats
bgfx::VertexLayout fsLayout() {
    bgfx::VertexLayout l;
    l.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .end();
    return l;
}
}  // namespace

void RenderDevice::initPostProcess(const std::string& assetDir) {
    if (!inited_ || postReady_) return;
    tonemapProg_ = load_program(assetDir, "vs_fullscreen", "fs_tonemap");
    if (!bgfx::isValid(tonemapProg_)) {
        log::warn("render: tonemap shader unavailable -> HDR disabled");
        return;
    }
    sTex_ = bgfx::createUniform("s_tex", bgfx::UniformType::Sampler);
    uTonemap_ = bgfx::createUniform("u_tonemap", bgfx::UniformType::Vec4);
    uFsr_ = bgfx::createUniform("u_fsr", bgfx::UniformType::Vec4);
    uGrade_ = bgfx::createUniform("u_grade", bgfx::UniformType::Vec4);
    uGodray_ = bgfx::createUniform("u_godray", bgfx::UniformType::Vec4);
    uGodray2_ = bgfx::createUniform("u_godray2", bgfx::UniformType::Vec4);
    uVolParams_ = bgfx::createUniform("u_volParams", bgfx::UniformType::Vec4);
    uLightScr_ = bgfx::createUniform("u_lightScr", bgfx::UniformType::Vec4, kMaxVolLights);
    uLightCol_ = bgfx::createUniform("u_lightCol", bgfx::UniformType::Vec4, kMaxVolLights);
    easuProg_ = load_program(assetDir, "vs_fullscreen", "fs_fsr_easu");  // may be invalid -> FSR off
    rcasProg_ = load_program(assetDir, "vs_fullscreen", "fs_fsr_rcas");
    gradeProg_ = load_program(assetDir, "vs_fullscreen", "fs_grade");    // may be invalid -> grade off
    godrayProg_ = load_program(assetDir, "vs_fullscreen", "fs_godray");  // Glow: sun shafts
    vollightProg_ = load_program(assetDir, "vs_fullscreen", "fs_vollight");  // Rays: sun + local shafts
    bloomBrightProg_ = load_program(assetDir, "vs_fullscreen", "fs_bloom_bright");   // #bloom (may be invalid)
    bloomBlurProg_ = load_program(assetDir, "vs_fullscreen", "fs_bloom_blur");
    bloomCombineProg_ = load_program(assetDir, "vs_fullscreen", "fs_bloom_combine");
    uBloom_ = bgfx::createUniform("u_bloom", bgfx::UniformType::Vec4);
    sBloom_ = bgfx::createUniform("s_bloom", bgfx::UniformType::Sampler);
    aoProg_ = load_program(assetDir, "vs_fullscreen", "fs_ao");  // #ao (may be invalid -> AO off)
    uAo_ = bgfx::createUniform("u_ao", bgfx::UniformType::Vec4);
    uAoParams_ = bgfx::createUniform("u_aoParams", bgfx::UniformType::Vec4);
    sDepth_ = bgfx::createUniform("s_depth", bgfx::UniformType::Sampler);
    farProg_ = load_program(assetDir, "vs_fullscreen", "fs_far");  // may be invalid -> no far look
    uFarHaze_ = bgfx::createUniform("u_farHaze", bgfx::UniformType::Vec4);
    uFarPlace_ = bgfx::createUniform("u_farPlace", bgfx::UniformType::Vec4);
    uFarBlur_ = bgfx::createUniform("u_farBlur", bgfx::UniformType::Vec4);
    farDepth_ = readableDepthFormat() != bgfx::TextureFormat::Count;
    // Oversized fullscreen triangle in clip space; v flipped on top-left-origin backends so the
    // offscreen texture blits upright regardless of backend.
    const bool flip = !bgfx::getCaps()->originBottomLeft;
    const float vb = flip ? 1.0f : 0.0f, vt = flip ? -1.0f : 2.0f;
    static const bgfx::VertexLayout layout = fsLayout();
    FsVert tri[3] = {{-1.0f, -1.0f, 0.0f, 0.0f, vb},
                     {3.0f, -1.0f, 0.0f, 2.0f, vb},
                     {-1.0f, 3.0f, 0.0f, 0.0f, vt}};
    fsTri_ = bgfx::createVertexBuffer(bgfx::copy(tri, sizeof(tri)), layout);
    postReady_ = true;
    log::info("render: HDR post-process ready");
}

// The depth format for a write-only render-target depth: D24S8 where the backend can render to it, else the
// first one it can (AMD's Vulkan driver has no D24_UNORM_S8_UINT; S. 2026-11-23 Vulkan crash on the water
// reflection target). Logged once per run.
static bgfx::TextureFormat::Enum rtDepthFormat() {
    static const bgfx::TextureFormat::Enum kTry[] = {bgfx::TextureFormat::D24S8,
                                                     bgfx::TextureFormat::D32F, bgfx::TextureFormat::D24,
                                                     bgfx::TextureFormat::D16};
    static bgfx::TextureFormat::Enum chosen = bgfx::TextureFormat::Count;
    if (chosen != bgfx::TextureFormat::Count) return chosen;
    const bgfx::Caps* caps = bgfx::getCaps();
    chosen = bgfx::TextureFormat::D24S8;
    if (caps)
        for (auto f : kTry)
            if (caps->formats[f] & BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER) { chosen = f; break; }
    log::info("render: render-target depth format {} (D24S8 framebuffer support: {})", static_cast<int>(chosen),
              caps && (caps->formats[bgfx::TextureFormat::D24S8] & BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER) ? "yes" : "no");
    return chosen;
}

bgfx::TextureHandle RenderDevice::sceneDepthTexture(int w, int h) const {
    const u64 readable = BGFX_TEXTURE_RT | BGFX_SAMPLER_POINT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    return bgfx::createTexture2D(static_cast<u16>(w), static_cast<u16>(h), false, 1, farOn() ? readableDepthFormat() : rtDepthFormat(),
                                 farOn() ? readable : BGFX_TEXTURE_RT_WRITE_ONLY);
}

void RenderDevice::bindShadowTarget() {
    g_look.on = false;  // the scene says so once the sun's view is set
    const bool want = shadowOn_ && worldScene_;
    if (!shadowOn_ && bgfx::isValid(shadowFb_)) {
        bgfx::setViewFrameBuffer(kShadowView, BGFX_INVALID_HANDLE);
        bgfx::destroy(shadowFb_);
        shadowFb_ = BGFX_INVALID_HANDLE;
        log::info("render: sun shadows off");
    }
    if (!want) return;
    if (!bgfx::isValid(shadowFb_)) {
        const bgfx::TextureFormat::Enum f = readableDepthFormat();
        if (f == bgfx::TextureFormat::Count) return;
        const bgfx::TextureHandle t = bgfx::createTexture2D(kShadowSize, kShadowSize, false, 1, f, BGFX_TEXTURE_RT | SceneLook::kPoint);
        shadowFb_ = bgfx::createFrameBuffer(1, &t, true);
        if (!bgfx::isValid(shadowFb_)) return;
        log::info("render: sun shadows on, {}x{}, depth format {}", kShadowSize, kShadowSize, static_cast<int>(f));
    }
    bgfx::setViewFrameBuffer(kShadowView, shadowFb_);
    bgfx::setViewRect(kShadowView, 0, 0, kShadowSize, kShadowSize);
    bgfx::setViewClear(kShadowView, BGFX_CLEAR_DEPTH, 0, 1.0f, 0);
    bgfx::touch(kShadowView);
    g_look.view = kShadowView;
    g_look.map = bgfx::getTexture(shadowFb_, 0);
}

// The order of the low views: the sun's shadow map before the scene; with a render scale the passes that bring the scene to
// the screen (the far look, resolve, sharpen) before view 1. Always a whole permutation of 0..9: a view left out of it would
// keep its own place and push another out.
void RenderDevice::viewOrder(bool resolveLow) {
    static constexpr bgfx::ViewId kScaled[10] = {kShadowView, 0, kFarView, 2, 3, 1, 4, 5, 6, 7};
    static constexpr bgfx::ViewId kPlain[10] = {kShadowView, 0, 1, 2, 3, 4, 5, 6, 7, kFarView};
    bgfx::setViewOrder(0, 10, resolveLow ? kScaled : kPlain);
}

void RenderDevice::submitFar(bgfx::ViewId view, bgfx::FrameBufferHandle target, bgfx::FrameBufferHandle scene, int sw, int sh,
                             int tw, int th, bool last) {
    const float r = static_cast<float>(clearColor_ >> 24) / 255.0f, g = static_cast<float>((clearColor_ >> 16) & 255) / 255.0f,
                b = static_cast<float>((clearColor_ >> 8) & 255) / 255.0f;
    const bool open = 0.3f * r + 0.59f * g + 0.11f * b > 0.35f;  // a cave has no air to look through
    const float size[4] = {1.0f / static_cast<float>(sw), 1.0f / static_cast<float>(sh), aoNear_, aoFar_};
    const float haze[4] = {r, g, b, farHaze_ && open ? 0.375f : 0.0f};  // half of the first try (S. 30.12)
    const float place[4] = {farFocus_ * 1.1f, 140.0f, farFocus_ * 1.15f, farFocus_ * 2.0f};
    const float blur[4] = {farBlur_ ? 0.006f : 0.0f, static_cast<float>(sw) / static_cast<float>(sh),
                           bgfx::getCaps()->homogeneousDepth ? 1.0f : 0.0f, last ? 1.0f : 0.0f};
    const float grade[4] = {gradeB_, gradeC_, 0.0f, 0.0f};
    bgfx::setViewFrameBuffer(view, target);
    bgfx::setViewRect(view, 0, 0, static_cast<u16>(tw), static_cast<u16>(th));
    bgfx::setViewClear(view, BGFX_CLEAR_NONE, 0, 1.0f, 0);
    bgfx::setTexture(0, sTex_, bgfx::getTexture(scene, 0));
    bgfx::setTexture(1, sDepth_, bgfx::getTexture(scene, 1), SceneLook::kPoint);
    bgfx::setUniform(uAoParams_, size);
    bgfx::setUniform(uFarHaze_, haze);
    bgfx::setUniform(uFarPlace_, place);
    bgfx::setUniform(uFarBlur_, blur);
    bgfx::setUniform(uGrade_, grade);
    bgfx::setVertexBuffer(0, fsTri_);
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
    bgfx::submit(view, farProg_);
}

bgfx::TextureHandle RenderDevice::farPass(bgfx::FrameBufferHandle scene, int w, int h, bool hdr) {
    if (!farWanted() || !farBuilt_) return bgfx::getTexture(scene, 0);
    if (!bgfx::isValid(farFb_) || farW_ != w || farH_ != h || farHdr_ != hdr) {
        if (bgfx::isValid(farFb_)) bgfx::destroy(farFb_);
        farFb_ = bgfx::createFrameBuffer(static_cast<u16>(w), static_cast<u16>(h),
                                         hdr ? bgfx::TextureFormat::RGBA16F : bgfx::TextureFormat::RGBA8,
                                         BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
        farW_ = w, farH_ = h, farHdr_ = hdr;
        if (!bgfx::isValid(farFb_)) return bgfx::getTexture(scene, 0);
    }
    submitFar(kFarView, farFb_, scene, w, h, w, h, false);
    return bgfx::getTexture(farFb_, 0);
}

void RenderDevice::createHdrTarget() {
    destroyHdrTarget();
    const u16 w = static_cast<u16>(width_), h = static_cast<u16>(height_);
    const u64 rtFlags = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    bgfx::TextureHandle color =
        bgfx::createTexture2D(w, h, false, 1, bgfx::TextureFormat::RGBA16F, rtFlags);
    bgfx::TextureHandle depth = sceneDepthTexture(width_, height_);
    bgfx::TextureHandle att[2] = {color, depth};
    hdrFb_ = bgfx::createFrameBuffer(2, att, true /* destroy textures with the fb */);
    fbW_ = width_;
    fbH_ = height_;
}

void RenderDevice::destroyHdrTarget() {
    if (bgfx::isValid(hdrFb_)) bgfx::destroy(hdrFb_);
    hdrFb_ = BGFX_INVALID_HANDLE;
    fbW_ = fbH_ = 0;
}

bool RenderDevice::hdrSupported() const {
    if (!inited_) return false;
    const bgfx::Caps* caps = bgfx::getCaps();
    if (!caps) return false;
    // The offscreen needs RGBA16F usable AS a framebuffer attachment. Many laptop iGPUs report the
    // texture but not the render-target capability, and rendering to it then hangs (S.: HDR froze).
    return (caps->formats[bgfx::TextureFormat::RGBA16F] & BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER) != 0;
}

void RenderDevice::setHdr(bool on) {
#if defined(__ANDROID__)
    (void)on; return;  // post-processing off on Android: mobile GLES FBs (RGBA16F/D24S8) are crash-prone
#endif
    if (on == hdrOn_) return;
    if (on && (!postReady_ || !hdrSupported())) {
        log::warn("render: HDR requested but unavailable ({}), staying off",
                  !postReady_ ? "tonemap shader missing" : "GPU can't render to RGBA16F");
        hdrOn_ = false;
        return;
    }
    hdrOn_ = on;
    if (on) {
        createHdrTarget();
        if (!bgfx::isValid(hdrFb_)) {  // creation failed despite caps -> bail out safely
            log::error("render: HDR framebuffer creation failed, staying off");
            hdrOn_ = false;
            return;
        }
    } else {
        destroyHdrTarget();
        // Detach the scene views so they target the backbuffer again.
        for (bgfx::ViewId v = 0; v <= 2; ++v) bgfx::setViewFrameBuffer(v, BGFX_INVALID_HANDLE);
    }
    log::info("render: HDR {}", on ? "ON" : "OFF");
}

void RenderDevice::createFsrTargets() {
    destroyFsrTargets();
    // Bilinear sampling (no POINT flag) so the SSAA downsample averages neighbouring texels and the
    // EASU upscale reads a smooth source.
    const u64 rt = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    // Off-screen 3D scene target at the scaled size (below native = FSR, above native = SSAA), + depth.
    bgfx::TextureHandle c0 =
        bgfx::createTexture2D(static_cast<u16>(sceneW_), static_cast<u16>(sceneH_), false, 1,
                              bgfx::TextureFormat::RGBA8, rt);
    bgfx::TextureHandle d0 = sceneDepthTexture(sceneW_, sceneH_);
    bgfx::TextureHandle a0[2] = {c0, d0};
    if (kPlainUpscale) {  // a phone: ask first, and its GPU needs no EASU target
        bgfx::Attachment at[2];
        at[0].init(c0);
        // no flags: init's default (mips on resolve) makes bgfx refuse any depth attachment, and the scale stayed off
        at[1].init(d0, bgfx::Access::Write, 0, 1, 0, 0);
        if (!bgfx::isFrameBufferValid(2, at)) {
            log::warn("render: the GPU takes no {}x{} scene target -> render scale off", sceneW_, sceneH_);
            bgfx::destroy(c0);
            bgfx::destroy(d0);
            fsrScale_ = 1.0f;
            recomputeRenderSize();
            return;
        }
        fsrFb_ = bgfx::createFrameBuffer(2, a0, true);
        fsrW_ = sceneW_;
        fsrH_ = sceneH_;
        return;
    }
    fsrFb_ = bgfx::createFrameBuffer(2, a0, true);
    // Native intermediate (EASU output for the upscale path; unused by the SSAA path). No depth.
    bgfx::TextureHandle c1 =
        bgfx::createTexture2D(static_cast<u16>(width_), static_cast<u16>(height_), false, 1,
                              bgfx::TextureFormat::RGBA8, rt);
    easuFb_ = bgfx::createFrameBuffer(1, &c1, true);
    fsrW_ = sceneW_;
    fsrH_ = sceneH_;
}

void RenderDevice::destroyFsrTargets() {
    if (bgfx::isValid(fsrFb_)) bgfx::destroy(fsrFb_);
    if (bgfx::isValid(easuFb_)) bgfx::destroy(easuFb_);
    fsrFb_ = easuFb_ = BGFX_INVALID_HANDLE;
    fsrW_ = fsrH_ = 0;
}

void RenderDevice::setFsr(float scale, bool keepTarget) {
    // A phone: below native only, over a plain RGBA8 + depth target (the other post passes stay off there)
    scale = std::clamp(scale, 0.5f, kPlainUpscale ? 1.0f : 2.0f);
    const bool native = keepTarget && !kPlainUpscale && std::fabs(scale - 1.0f) <= 0.001f;
    if (scale == fsrScale_ && native == nativeScene_) return;
    const bool wasActive = fsrActive();
    fsrScale_ = scale;
    nativeScene_ = native;
    recomputeRenderSize();
    const bool wantScale = upscaling() || supersampling();
    if (wantScale) {
        // The upscale path needs EASU+RCAS; the SSAA (supersample) path only needs the grade shader
        // as a bilinear resolve blit. Require whatever the chosen direction uses.
        const bool haveShaders = plainResolve()
                                     ? bgfx::isValid(gradeProg_)
                                     : (bgfx::isValid(easuProg_) && bgfx::isValid(rcasProg_));
        if (!postReady_ || !haveShaders) {
            log::warn("render: render-scale requested but its shaders are unavailable, staying off");
            fsrScale_ = 1.0f;
            nativeScene_ = false;
            recomputeRenderSize();
            return;
        }
        createFsrTargets();
        if (!bgfx::isValid(fsrFb_)) return;  // said there
    } else {
        destroyFsrTargets();
        for (bgfx::ViewId v = 0; v <= 2; ++v) bgfx::setViewFrameBuffer(v, BGFX_INVALID_HANDLE);
        bgfx::setViewOrder(0, UINT16_MAX, nullptr);  // back to default ascending order
    }
    if (wasActive != fsrActive() || !wantScale)
        log::info("render: render-scale {} ({}x -> {}x{} scene {}x{})",
                  !wantScale ? "OFF" : (supersampling() ? "SSAA" : kPlainUpscale ? "bilinear" : "FSR"), fsrScale_, width_, height_,
                  sceneW_, sceneH_);
}

void RenderDevice::createGradeTarget() {
    destroyGradeTarget();
    const u64 rt = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    bgfx::TextureHandle c =
        bgfx::createTexture2D(static_cast<u16>(width_), static_cast<u16>(height_), false, 1,
                              bgfx::TextureFormat::RGBA8, rt);
    bgfx::TextureHandle d =
        bgfx::createTexture2D(static_cast<u16>(width_), static_cast<u16>(height_), false, 1,
                              rtDepthFormat(), BGFX_TEXTURE_RT_WRITE_ONLY);
    bgfx::TextureHandle a[2] = {c, d};
    gradeFb_ = bgfx::createFrameBuffer(2, a, true);
    fbW_ = width_;
    fbH_ = height_;
}

void RenderDevice::destroyGradeTarget() {
    if (bgfx::isValid(gradeFb_)) bgfx::destroy(gradeFb_);
    gradeFb_ = BGFX_INVALID_HANDLE;
}

void RenderDevice::setGrade(float brightness, float contrast) {
#if defined(__ANDROID__)
    (void)brightness; (void)contrast; return;  // colour-grade offscreen RT off on Android
#endif
    gradeB_ = brightness;
    gradeC_ = contrast;
    // Only need the dedicated grade offscreen when grading is active AND nothing else already routes
    // the scene through a post pass (HDR tonemap / FSR RCAS / SSAA resolve all fold the grade in).
    const bool want = gradeNonNeutral() && postReady_ && bgfx::isValid(gradeProg_) && !hdrOn_ &&
                      !upscaling() && !supersampling();
    if (want && !bgfx::isValid(gradeFb_)) {
        createGradeTarget();
    } else if (!want && bgfx::isValid(gradeFb_)) {
        destroyGradeTarget();
        for (bgfx::ViewId v = 0; v <= 2; ++v) bgfx::setViewFrameBuffer(v, BGFX_INVALID_HANDLE);
    }
}

void RenderDevice::createGodrayTarget() {
    destroyGodrayTarget();
    const u64 rt = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;  // clamp: no wrap on the radial taps
    bgfx::TextureHandle c =
        bgfx::createTexture2D(static_cast<u16>(width_), static_cast<u16>(height_), false, 1,
                              bgfx::TextureFormat::RGBA8, rt);
    bgfx::TextureHandle d = sceneDepthTexture(width_, height_);
    bgfx::TextureHandle a[2] = {c, d};
    godrayFb_ = bgfx::createFrameBuffer(2, a, true);
    fbW_ = width_;
    fbH_ = height_;
}

void RenderDevice::destroyGodrayTarget() {
    if (bgfx::isValid(godrayFb_)) bgfx::destroy(godrayFb_);
    godrayFb_ = BGFX_INVALID_HANDLE;
}

namespace {
constexpr float kReflectScale = 0.5f;  // the water mirror's size per side (SSR and Planar)
}  // namespace

void RenderDevice::destroyPondTarget(int i) {
    PondTarget& P = pond_[i];
    if (bgfx::isValid(P.fb)) bgfx::destroy(P.fb);
    P.fb = BGFX_INVALID_HANDLE;
    if (bgfx::isValid(P.copy)) bgfx::destroy(P.copy);
    P.copy = BGFX_INVALID_HANDLE;
    P.w = P.h = P.frames = 0;
}

void RenderDevice::bindPondTarget(int i) {
    PondTarget& P = pond_[i];
    const bgfx::ViewId view = static_cast<bgfx::ViewId>(kPondView + i);
    const bool on = waterReflect_ >= 2 && worldScene_ && P.want;
    if (!on) {
        if (P.on) bgfx::setViewFrameBuffer(view, BGFX_INVALID_HANDLE);
        P.on = false;
        P.frames = 0;  // asked for again: nothing of the last time is shown
        if (waterReflect_ < 2 && bgfx::isValid(P.fb)) destroyPondTarget(i);
        return;
    }
    const int w = std::max(1, static_cast<int>(width_ * kReflectScale)), h = std::max(1, static_cast<int>(height_ * kReflectScale));
    if (!bgfx::isValid(P.fb) || P.w != w || P.h != h) {
        destroyPondTarget(i);
        const u16 tw = static_cast<u16>(w), th = static_cast<u16>(h);
        const bgfx::TextureHandle a[2] = {
            bgfx::createTexture2D(tw, th, false, 1, bgfx::TextureFormat::RGBA8,
                                  BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP),
            bgfx::createTexture2D(tw, th, false, 1, rtDepthFormat(), BGFX_TEXTURE_RT_WRITE_ONLY)};
        P.fb = bgfx::createFrameBuffer(2, a, true);
        if (bgfxc::hasTextureBlit(bgfx::getCaps()))
            P.copy = bgfx::createTexture2D(tw, th, false, 1, bgfx::TextureFormat::RGBA8,
                                              BGFX_TEXTURE_BLIT_DST | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
        P.w = w, P.h = h;
        if (!bgfx::isValid(P.fb)) log::error("render: fountain mirror framebuffer failed");
    }
    P.on = bgfx::isValid(P.fb);
    if (!P.on) return;
    bgfx::setViewFrameBuffer(view, P.fb);
    bgfx::setViewRect(view, 0, 0, static_cast<u16>(w), static_cast<u16>(h));
    bgfx::setViewClear(view, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, clearColor_, 1.0f, 0);
    bgfx::touch(view);
    if (bgfx::isValid(P.copy) && P.frames >= 1) bgfxc::blitWhole(0, P.copy, bgfx::getTexture(P.fb, 0));
}

bgfx::TextureHandle RenderDevice::pondTexture(int i) const {
    const PondTarget& P = pond_[i];
    if (!bgfx::isValid(P.fb)) return BGFX_INVALID_HANDLE;
    if (bgfx::isValid(P.copy)) return P.copy;
    return bgfx::getTexture(P.fb, 0);
}

void RenderDevice::createReflectTarget() {
    destroyReflectTarget();
    // Half size per side for SSR and Planar alike (a quarter of the pixels; S. 17.12: «снизить качество до 25%»,
    // the ripples blur it anyway). Clamp to >=1 so a tiny window can't make a 0-sized target.
    const float s = kReflectScale;
    reflectW_ = std::max(1, static_cast<int>(width_ * s));
    reflectH_ = std::max(1, static_cast<int>(height_ * s));
    const u64 rt = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;  // clamp: no wrap at the edges
    bgfx::TextureHandle c = bgfx::createTexture2D(static_cast<u16>(reflectW_), static_cast<u16>(reflectH_),
                                                  false, 1, bgfx::TextureFormat::RGBA8, rt);
    bgfx::TextureHandle d = bgfx::createTexture2D(static_cast<u16>(reflectW_), static_cast<u16>(reflectH_),
                                                  false, 1, rtDepthFormat(),
                                                  BGFX_TEXTURE_RT_WRITE_ONLY);
    bgfx::TextureHandle a[2] = {c, d};
    reflectFb_ = bgfx::createFrameBuffer(2, a, true);
    reflectFrames_ = 0;  // not sampleable until the mirror pass has drawn into it (reflectSampleable)
    const bgfx::Caps* caps = bgfx::getCaps();
    if (bgfxc::hasTextureBlit(caps))
        reflectCopy_ = bgfx::createTexture2D(static_cast<u16>(reflectW_), static_cast<u16>(reflectH_), false, 1,
                                             bgfx::TextureFormat::RGBA8,
                                             BGFX_TEXTURE_BLIT_DST | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
    if (!bgfx::isValid(reflectFb_)) log::error("render: water reflection framebuffer failed");
}

void RenderDevice::destroyReflectTarget() {
    if (bgfx::isValid(reflectFb_)) bgfx::destroy(reflectFb_);
    reflectFb_ = BGFX_INVALID_HANDLE;
    if (bgfx::isValid(reflectCopy_)) bgfx::destroy(reflectCopy_);
    reflectCopy_ = BGFX_INVALID_HANDLE;
    reflectW_ = reflectH_ = 0;
}

void RenderDevice::setWaterReflect(int mode) {
    mode = mode < 0 ? 0 : (mode > 3 ? 3 : mode);
    if (mode == waterReflect_) return;
    const bool wasPlanar = waterReflect_ >= 2;
    waterReflect_ = mode;
    // Planar/SSR need the offscreen; Off/Light don't. Drop it when leaving the heavy modes so we
    // aren't holding a full-screen RT for nothing; (re)create lazily in beginFrame otherwise (also
    // handles the SSR<->Planar resolution change).
    if (waterReflect_ < 2 && wasPlanar) {
        destroyReflectTarget();
        bgfx::setViewFrameBuffer(kReflectView, BGFX_INVALID_HANDLE);
    } else if (waterReflect_ >= 2) {
        destroyReflectTarget();  // force a resize-aware recreate (SSR half vs Planar full)
    }
    log::info("render: water reflections mode {} ({})", mode,
              mode == 0 ? "off" : mode == 1 ? "light" : mode == 2 ? "ssr" : "planar");
}

bgfx::TextureHandle RenderDevice::reflectTexture() const {
    if (!bgfx::isValid(reflectFb_)) return BGFX_INVALID_HANDLE;  // (brace-init macro can't be a ?: operand)
    if (bgfx::isValid(reflectCopy_)) return reflectCopy_;      // the copy is what the water samples
    return bgfx::getTexture(reflectFb_, 0);
}

bool RenderDevice::reflectFlipY() const {
    // No flip on any backend (S. 2026-11-24: on OpenGL the reflection was upside down). fs_water samples the mirror
    // target at gl_FragCoord / viewRect, and both run the same way on each backend: on GL gl_FragCoord and texture
    // v both start at the bottom, on D3D / Vulkan / Metal both at the top -- so the earlier GL-only flip turned it over.
    return false;
}

bool RenderDevice::reflectActive() const {
    return waterReflect_ >= 2 && worldScene_ && bgfx::isValid(reflectFb_);
}

bool RenderDevice::isSoftwareRenderer() const {
    const bgfx::Caps* caps = bgfx::getCaps();
    return caps && caps->vendorId == BGFX_PCI_ID_MICROSOFT;  // WARP / software rasterizer
}

// A depth target is sampleable for the AO pass only if the backend advertises the depth format as a
// 2D texture (D24S8 first, D32F fallback). Software/GLES backends that lack it keep AO disabled so
// toggling it on can never black-screen them.
static bgfx::TextureFormat::Enum aoDepthFormat() {
    const bgfx::Caps* caps = bgfx::getCaps();
    if (caps->formats[bgfx::TextureFormat::D24S8] & BGFX_CAPS_FORMAT_TEXTURE_2D)
        return bgfx::TextureFormat::D24S8;
    if (caps->formats[bgfx::TextureFormat::D32F] & BGFX_CAPS_FORMAT_TEXTURE_2D)
        return bgfx::TextureFormat::D32F;
    return bgfx::TextureFormat::Count;  // no sampleable depth -> AO unsupported
}

bool RenderDevice::aoSupported() const {
    return inited_ && aoDepthFormat() != bgfx::TextureFormat::Count;
}

void RenderDevice::createComposeTargets() {
    destroyComposeTargets();
    const u64 rt = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    bloomW_ = width_;
    bloomH_ = height_;
    // Native scene target (RGBA8 + depth). The depth is created SAMPLEABLE when AO is supported so the AO
    // pass can read it; otherwise it stays write-only (Bloom/grade do not read depth). This is the only
    // offscreen whose depth is a readable texture.
    bgfx::TextureHandle sc = bgfx::createTexture2D(static_cast<u16>(bloomW_), static_cast<u16>(bloomH_),
                                                   false, 1, bgfx::TextureFormat::RGBA8, rt);
    const bool depthReadable = aoSupported() || farDepth_;
    const bgfx::TextureFormat::Enum df = farDepth_ ? readableDepthFormat() : depthReadable ? aoDepthFormat() : rtDepthFormat();
    const u64 df_flags = depthReadable ? rt : BGFX_TEXTURE_RT_WRITE_ONLY;
    bgfx::TextureHandle sd = bgfx::createTexture2D(static_cast<u16>(bloomW_), static_cast<u16>(bloomH_),
                                                   false, 1, df, df_flags);
    bgfx::TextureHandle sa[2] = {sc, sd};
    composeFb_ = bgfx::createFrameBuffer(2, sa, true);
    // Full-res ping buffer (AO -> Bloom handoff), colour only.
    composePing_ = bgfx::createFrameBuffer(static_cast<u16>(bloomW_), static_cast<u16>(bloomH_),
                                           bgfx::TextureFormat::RGBA8, rt);
    // Half-res ping/pong for the bloom bright-pass + separable blur (bilinear sampling, clamped).
    bloomDW_ = std::max(1, bloomW_ / 2);
    bloomDH_ = std::max(1, bloomH_ / 2);
    bloomDownA_ = bgfx::createFrameBuffer(static_cast<u16>(bloomDW_), static_cast<u16>(bloomDH_),
                                          bgfx::TextureFormat::RGBA8, rt);
    bloomDownB_ = bgfx::createFrameBuffer(static_cast<u16>(bloomDW_), static_cast<u16>(bloomDH_),
                                          bgfx::TextureFormat::RGBA8, rt);
    if (!bgfx::isValid(composeFb_) || !bgfx::isValid(composePing_) || !bgfx::isValid(bloomDownA_) ||
        !bgfx::isValid(bloomDownB_))
        log::error("render: compose framebuffers failed");
}

void RenderDevice::destroyComposeTargets() {
    if (bgfx::isValid(composeFb_)) bgfx::destroy(composeFb_);
    if (bgfx::isValid(composePing_)) bgfx::destroy(composePing_);
    if (bgfx::isValid(bloomDownA_)) bgfx::destroy(bloomDownA_);
    if (bgfx::isValid(bloomDownB_)) bgfx::destroy(bloomDownB_);
    composeFb_ = composePing_ = bloomDownA_ = bloomDownB_ = BGFX_INVALID_HANDLE;
    bloomW_ = bloomH_ = bloomDW_ = bloomDH_ = 0;
}

void RenderDevice::setAo(bool on) {
#if defined(__ANDROID__)
    (void)on; return;  // post-processing off on Android (mobile GLES FBs are crash-prone, as HDR/bloom)
#endif
    if (on == aoOn_) return;
    if (on && !postReady_) { log::warn("render: AO requested but post-process unavailable"); return; }
    if (on && !aoSupported()) { log::warn("render: AO unsupported (no sampleable depth) -> staying off"); return; }
    if (on && !bgfx::isValid(aoProg_)) { log::warn("render: fs_ao shader missing -> AO off"); return; }
    aoOn_ = on;
    // Targets are shared with Bloom/grade and created lazily in beginFrame; if the compose offscreen
    // already exists with a WRITE-ONLY depth (AO was off at creation), rebuild it so AO can sample depth.
    if (on && bgfx::isValid(composeFb_)) createComposeTargets();
    log::info("render: AO {}", on ? "on" : "off");
}

void RenderDevice::setBloom(bool on) {
#if defined(__ANDROID__)
    (void)on; return;  // post-processing off on Android (mobile GLES FBs are crash-prone, as HDR)
#endif
    if (on == bloomOn_) return;
    if (on && !postReady_) { log::warn("render: bloom requested but post-process unavailable"); return; }
    bloomOn_ = on;
    // The compose offscreen is shared with AO/grade and created lazily in beginFrame; no per-toggle
    // (re)allocation needed here.
    log::info("render: bloom {}", on ? "on" : "off");
}

void RenderDevice::setGodrayMode(int mode) {
#if defined(__ANDROID__)
    (void)mode; return;  // god-ray/volumetric-light offscreen RT off on Android
#endif
    mode = mode < 0 ? 0 : (mode > 2 ? 2 : mode);
    if (mode == godrayMode_) return;
    godrayMode_ = mode;
    // Glow (mode 1) = soft light halos drawn as world-space additive billboards in the SCENE pass
    // (GameScene::render -> LightGlowRenderer), straight to the backbuffer. It needs NO offscreen
    // and NO fullscreen shader, so it must NOT route the scene through godrayFb_ (doing so made the
    // whole scene depend on the shaft composite — a fragile extra layer for nothing). Only Rays
    // (mode 2 = halos + fullscreen light shafts) needs the offscreen; set it up only then.
    if (mode >= 2 && postReady_ && bgfx::isValid(vollightProg_)) {
        createGodrayTarget();
        if (!bgfx::isValid(godrayFb_))
            log::error("render: god-ray framebuffer failed -> glow halos only (no shafts)");
    } else {
        destroyGodrayTarget();
        for (bgfx::ViewId v = 0; v <= 2; ++v) bgfx::setViewFrameBuffer(v, BGFX_INVALID_HANDLE);
        if (mode >= 2 && !postReady_)
            log::info("render: light shafts need the post pipeline; showing glow halos only");
    }
    log::info("render: volumetric light mode {} ({})", mode,
              mode == 0 ? "off" : mode == 1 ? "glow" : "rays");
}

void RenderDevice::setAnisotropy(bool on) {
    if (on == aniso_) return;
    aniso_ = on;
    if (!inited_) return;
    bgfxc::reset(static_cast<u32>(width_), static_cast<u32>(height_), resetFlags());
    bgfx::setViewRect(0, 0, 0, static_cast<u16>(width_), static_cast<u16>(height_));
}

void RenderDevice::setVsync(bool on) {
    if (!inited_ || on == vsync_) return;
    vsync_ = on;
    bgfxc::reset(static_cast<u32>(width_), static_cast<u32>(height_), resetFlags());
    bgfx::setViewRect(0, 0, 0, static_cast<u16>(width_), static_cast<u16>(height_));
}

void RenderDevice::setFrameLatency(int frames) {
    const uint8_t v = static_cast<uint8_t>(std::clamp(frames, 0, 3));
    if (v == bgfxc::g_maxFrameLatency) return;
    bgfxc::g_maxFrameLatency = v;
    log::info("render: max frame latency {}", v == 0 ? std::string("default") : std::to_string(v));
    if (!inited_) return;
    bgfxc::reset(static_cast<u32>(width_), static_cast<u32>(height_), resetFlags());
    bgfx::setViewRect(0, 0, 0, static_cast<u16>(width_), static_cast<u16>(height_));
}

u32 RenderDevice::resetFlags() const {
    return (glNoMsaa_ ? 0u : msaaResetFlag(msaa_)) | (vsync_ ? BGFX_RESET_VSYNC : 0u) |
           (aniso_ ? BGFX_RESET_MAXANISOTROPY : 0u);
}

void RenderDevice::setMsaa(int samples) {
    samples = samples >= 8 ? 8 : samples >= 4 ? 4 : samples >= 2 ? 2 : 0;
    if (samples == msaa_) return;
    msaa_ = samples;
    if (!inited_) return;
    bgfxc::reset(static_cast<u32>(width_), static_cast<u32>(height_), resetFlags());
    bgfx::setViewRect(0, 0, 0, static_cast<u16>(width_), static_cast<u16>(height_));
    log::info("render: MSAA x{}", msaaResetFlag(msaa_) ? msaa_ : 0);
}

void RenderDevice::gpuStats(double& gpuMs, double& vramMb) const {
    gpuMs = -1.0;
    vramMb = -1.0;
    if (!inited_) return;
    const bgfx::Stats* st = bgfx::getStats();
    if (!st) return;
    if (st->gpuTimerFreq > 0 && st->gpuTimeEnd > st->gpuTimeBegin)
        gpuMs = static_cast<double>(st->gpuTimeEnd - st->gpuTimeBegin) * 1000.0 / static_cast<double>(st->gpuTimerFreq);
    const i64 texB = bgfxc::textureMemory(*st), rtB = bgfxc::renderTargetMemory(*st);
    const double tex = texB > 0 ? static_cast<double>(texB) : 0.0;
    const double rt = rtB > 0 ? static_cast<double>(rtB) : 0.0;
    // S. 26.12 log: 5.2 GB of textures and targets while the driver held 9.8
    const double held = std::max(tex + rt, static_cast<double>(st->gpuMemoryUsed));
    if (held > 0.0) vramMb = held / 1048576.0;
}

std::string RenderDevice::presentLine(double frameMs) const {
    if (!inited_) return {};
    const bgfx::Stats* st = bgfx::getStats();
    if (!st || st->cpuTimerFreq <= 0) return {};
    const auto toMs = [st](i64 t) { return static_cast<double>(t) * 1000.0 / static_cast<double>(st->cpuTimerFreq); };
    char buf[160];
    std::snprintf(buf, sizeof(buf), "render thread %.1f ms, wait render %.1f, wait submit %.1f, gpu mem %.0f MB, textures %d",
                  toMs(st->cpuTimeEnd - st->cpuTimeBegin), toMs(st->waitRender), toMs(st->waitSubmit),
                  static_cast<double>(st->gpuMemoryUsed) / 1048576.0, static_cast<int>(st->numTextures));
    const std::string steps = g_bgfxCallback.steps.longest(frameMs + 5.0);
    return (steps.empty() ? std::string() : "held by: " + steps + " | ") + buf;
}

std::string RenderDevice::gpuFrameLine() const {
    if (!inited_) return {};
    const bgfx::Stats* st = bgfx::getStats();
    if (!st || st->gpuTimerFreq <= 0 || st->gpuTimeEnd <= st->gpuTimeBegin) return {};
    const auto toMs = [st](i64 t) { return static_cast<double>(t) * 1000.0 / static_cast<double>(st->gpuTimerFreq); };
    char buf[64];
    std::snprintf(buf, sizeof(buf), "gpu %.1f ms", toMs(st->gpuTimeEnd - st->gpuTimeBegin));
    std::string line = buf;
    double gms[256] = {};
#if BGFX_API_VERSION >= 176
    const u16 nViews = st->numViewStats;
#else
    const u16 nViews = st->numViews;
#endif
    for (u16 i = 0; i < nViews; ++i) {
        const bgfx::ViewStats& vs = st->viewStats[i];
        if (vs.gpuTimeEnd > vs.gpuTimeBegin) gms[vs.view & 0xff] += toMs(vs.gpuTimeEnd - vs.gpuTimeBegin);
    }
    int top[3] = {-1, -1, -1};
    for (int v = 0; v < 256; ++v) {
        if (gms[v] < 0.05) continue;
        for (int k = 0; k < 3; ++k)
            if (top[k] < 0 || gms[v] > gms[top[k]]) {
                for (int m = 2; m > k; --m) top[m] = top[m - 1];
                top[k] = v;
                break;
            }
    }
    if (top[0] >= 0) {
        line += " (";
        for (int k = 0; k < 3 && top[k] >= 0; ++k) {
            std::snprintf(buf, sizeof(buf), "%s%d:%.1f", k ? " " : "", top[k], gms[top[k]]);
            line += buf;
        }
        line += ")";
    }
    return line;
}

std::string RenderDevice::statsLine() const {
    if (!inited_) return {};
    const bgfx::Stats* st = bgfx::getStats();
    if (!st) return {};
    auto ms = [](i64 ticks, i64 freq) { return freq > 0 ? static_cast<double>(ticks) * 1000.0 / static_cast<double>(freq) : 0.0; };
    u32 tris = 0;
    for (int t = 0; t < bgfx::Topology::Count; ++t)
        if (t == bgfx::Topology::TriList || t == bgfx::Topology::TriStrip) tris += st->numPrims[t];
    char buf[320];
    std::snprintf(buf, sizeof(buf),
                  "draws %u, tris %uk, textures %u (%.0f MB), targets %.0f MB, cpu submit %.1f ms, "
                  "wait render %.1f ms, wait submit %.1f ms, gpu %.1f ms",
                  st->numDraw, tris / 1000u, st->numTextures,
                  bgfxc::textureMemory(*st) > 0 ? static_cast<double>(bgfxc::textureMemory(*st)) / 1048576.0 : -1.0,
                  bgfxc::renderTargetMemory(*st) > 0 ? static_cast<double>(bgfxc::renderTargetMemory(*st)) / 1048576.0
                                                     : -1.0,
                  ms(st->cpuTimeEnd - st->cpuTimeBegin, st->cpuTimerFreq), ms(st->waitRender, st->cpuTimerFreq),
                  ms(st->waitSubmit, st->cpuTimerFreq), ms(st->gpuTimeEnd - st->gpuTimeBegin, st->gpuTimerFreq));
    std::string line = buf;
    // GPU memory the driver reports (S. 16.12: bgfx 1.176 + statistics): used / available to the app, if known
    if (st->gpuMemoryUsed > 0) {
        std::snprintf(buf, sizeof(buf), ", gpu mem %.0f / %.0f MB", static_cast<double>(st->gpuMemoryUsed) / 1048576.0,
                      st->gpuMemoryMax > 0 ? static_cast<double>(st->gpuMemoryMax) / 1048576.0 : -1.0);
        line += buf;
    }
    // GPU time per view (S. 17.12: 16-25 ms a frame, which pass?): the four costliest, with BGFX_DEBUG_PROFILER on
    // (Application turns it on with the perf log). 0 scene, 4 water mirror, 5.. post-process / shadows, 250 UI.
    {
        double gms[256] = {};
#if BGFX_API_VERSION >= 176
        const u16 nViews = st->numViewStats;
#else
        const u16 nViews = st->numViews;
#endif
        for (u16 i = 0; i < nViews; ++i) {
            const bgfx::ViewStats& vs = st->viewStats[i];
            if (vs.gpuTimeEnd > vs.gpuTimeBegin) gms[vs.view & 0xff] += ms(vs.gpuTimeEnd - vs.gpuTimeBegin, st->gpuTimerFreq);
        }
        int top[4] = {-1, -1, -1, -1};
        for (int v = 0; v < 256; ++v) {
            if (gms[v] < 0.05) continue;
            for (int k = 0; k < 4; ++k)
                if (top[k] < 0 || gms[v] > gms[top[k]]) {
                    for (int m = 3; m > k; --m) top[m] = top[m - 1];
                    top[k] = v;
                    break;
                }
        }
        if (top[0] >= 0) line += ", gpu by view";
        for (int k = 0; k < 4; ++k)
            if (top[k] >= 0) {
                std::snprintf(buf, sizeof(buf), " %d:%.1f", top[k], gms[top[k]]);
                line += buf;
            }
    }
#if BGFX_API_VERSION >= 176
    // calls per view (bgfx 1.176 ViewStats::numCalls; one entry per view and kind of work): the three busiest
    {
        u32 calls[256] = {};
        for (u16 i = 0; i < st->numViewStats; ++i) calls[st->viewStats[i].view & 0xff] += st->viewStats[i].numCalls;
        int top[3] = {-1, -1, -1};
        for (int v = 0; v < 256; ++v) {
            if (!calls[v]) continue;
            for (int k = 0; k < 3; ++k)
                if (top[k] < 0 || calls[v] > calls[top[k]]) {
                    for (int m = 2; m > k; --m) top[m] = top[m - 1];
                    top[k] = v;
                    break;
                }
        }
        if (top[0] >= 0) line += ", calls by view";
        for (int k = 0; k < 3; ++k)
            if (top[k] >= 0) {
                std::snprintf(buf, sizeof(buf), " %d:%u", top[k], calls[top[k]]);
                line += buf;
            }
    }
#endif
    return line;
}

bool RenderDevice::prepareWorldTarget() {
    if (!inited_ || width_ <= 0 || height_ <= 0) return false;
    // as beginFrame makes them
    if ((upscaling() || supersampling()) && postReady_ && bgfx::isValid(fsrFb_) && (fsrW_ != sceneW_ || fsrH_ != sceneH_)) {
        createFsrTargets();
        return bgfx::isValid(fsrFb_);
    }
    if (waterReflect_ >= 2) {
        const int w = std::max(1, static_cast<int>(width_ * kReflectScale)), h = std::max(1, static_cast<int>(height_ * kReflectScale));
        if (!bgfx::isValid(reflectFb_) || reflectW_ != w || reflectH_ != h) {
            createReflectTarget();
            return bgfx::isValid(reflectFb_);
        }
    }
    return false;
}

void RenderDevice::beginFrame() {
    if (farBuilt_ != farOn()) {  // the scene's depth must be readable, or need not any more: its targets anew (below)
        farBuilt_ = farOn();
        fsrW_ = fsrH_ = fbW_ = fbH_ = 0;
        if (!farBuilt_ && bgfx::isValid(farFb_)) {
            bgfx::setViewFrameBuffer(kFarView, BGFX_INVALID_HANDLE);
            bgfx::destroy(farFb_);
            farFb_ = BGFX_INVALID_HANDLE;
        }
    }
    bindShadowTarget();
    if (fsrActive()) {
        // 3D-only render-scale: view 0 (3D) draws into the off-screen scene target at the scaled
        // size; the UI (view 1) stays native and draws straight to the backbuffer, ON TOP of the
        // resolve pass. Views run in the explicit order {3D, resolve, sharpen, UI} so the UI is
        // composited last -- otherwise the ascending default would draw the UI before the resolve
        // overwrote the backbuffer.
        if (fsrW_ != sceneW_ || fsrH_ != sceneH_) createFsrTargets();
        bgfx::setViewFrameBuffer(0, fsrFb_);
        bgfx::setViewRect(0, 0, 0, static_cast<u16>(sceneW_), static_cast<u16>(sceneH_));
        bgfx::setViewFrameBuffer(1, BGFX_INVALID_HANDLE);
        bgfx::setViewRect(1, 0, 0, static_cast<u16>(width_), static_cast<u16>(height_));
        bgfx::setViewFrameBuffer(2, BGFX_INVALID_HANDLE);
        bgfx::setViewFrameBuffer(3, BGFX_INVALID_HANDLE);
        // Execute: 3D(0) -> resolve(2) -> sharpen(3) -> UI(1). The remapped views MUST stay in a
        // contiguous low range: bgfx builds an inverse remap over ALL view ids, so a high resolve id
        // (e.g. 200) would keep its identity slot and clobber the UI's position, running the UI
        // before the resolve. The low ids avoid that collision.
        viewOrder(true);
    } else if (hdrActive()) {
        if (fbW_ != width_ || fbH_ != height_) createHdrTarget();  // keep the target at window size
        // Route the scene views (0=3D, 1=UI, 2=grade) into the HDR offscreen target.
        for (bgfx::ViewId v = 0; v <= 2; ++v) {
            bgfx::setViewFrameBuffer(v, hdrFb_);
            bgfx::setViewRect(v, 0, 0, static_cast<u16>(width_), static_cast<u16>(height_));
        }
        viewOrder(false);
    } else if (godrayActive()) {
        if (fbW_ != width_ || fbH_ != height_) createGodrayTarget();
        for (bgfx::ViewId v = 0; v <= 2; ++v) {
            bgfx::setViewFrameBuffer(v, godrayFb_);
            bgfx::setViewRect(v, 0, 0, static_cast<u16>(width_), static_cast<u16>(height_));
        }
        viewOrder(false);
    } else if (composeWanted()) {
        // Composable path (#ao B): route the scene into the single compose offscreen; AO/Bloom/grade then
        // chain off it in endFrame. Created lazily / resized here.
        if (!bgfx::isValid(composeFb_) || bloomW_ != width_ || bloomH_ != height_) createComposeTargets();
        for (bgfx::ViewId v = 0; v <= 2; ++v) {
            bgfx::setViewFrameBuffer(v, composeFb_);
            bgfx::setViewRect(v, 0, 0, static_cast<u16>(width_), static_cast<u16>(height_));
        }
        viewOrder(false);
    } else {
        for (bgfx::ViewId v = 0; v <= 2; ++v) bgfx::setViewFrameBuffer(v, BGFX_INVALID_HANDLE);
        bgfx::setViewRect(0, 0, 0, static_cast<u16>(width_), static_cast<u16>(height_));
        viewOrder(false);
    }
    // AO, Bloom and the grade all off (or the offscreen owned by HDR/FSR/God-Rays): the shared compose targets
    // (two full-screen RTs + the ping and bloom chain) are freed instead of staying in video memory until a
    // resize -- recreated lazily above when one of them is turned on again.
    if (!composeWanted() && bgfx::isValid(composeFb_)) destroyComposeTargets();
    // Planar water reflection pass (#water): bind kReflectView to its own offscreen so the mirror
    // re-render of the terrain lands there (MapRenderer submits it), independent of whichever
    // offscreen the main scene is routed through above. Created lazily / resized here. The view runs
    // after view 0 in ascending order -> the water samples last frame's reflection (1-frame latency).
    if (waterReflect_ >= 2 && worldScene_) {
        const float s = kReflectScale;
        const int wantW = std::max(1, static_cast<int>(width_ * s));
        const int wantH = std::max(1, static_cast<int>(height_ * s));
        if (!bgfx::isValid(reflectFb_) || reflectW_ != wantW || reflectH_ != wantH) createReflectTarget();
        if (bgfx::isValid(reflectFb_)) {
            bgfx::setViewFrameBuffer(kReflectView, reflectFb_);
            bgfx::setViewRect(kReflectView, 0, 0, static_cast<u16>(reflectW_), static_cast<u16>(reflectH_));
            // Clear to the map's sky colour so water areas with no reflected geometry mirror the sky.
            bgfx::setViewClear(kReflectView, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, clearColor_, 1.0f, 0);
            bgfx::touch(kReflectView);
            // last frame's reflection -> the copy the water samples; blits run before view 0's draws, outside its
            // render pass (the first frame of a new target has nothing to copy yet)
            if (bgfx::isValid(reflectCopy_) && reflectFrames_ >= 1)
                bgfxc::blitWhole(0, reflectCopy_, bgfx::getTexture(reflectFb_, 0));
        }
    } else {
        bgfx::setViewFrameBuffer(kReflectView, BGFX_INVALID_HANDLE);
    }
    for (int i = 0; i < kPonds; ++i) bindPondTarget(i);
    bgfx::touch(0);  // ensure view 0 is cleared even with no draw calls
}

void RenderDevice::endFrame() {
    for (PondTarget& p : pond_)
        if (p.on && p.frames < 1000) ++p.frames;
    if (bgfx::isValid(reflectFb_) && reflectFrames_ < 1000) ++reflectFrames_;
    auto blit = [&](bgfx::ViewId view, bgfx::FrameBufferHandle target, bgfx::TextureHandle src,
                    int w, int h, bgfx::ProgramHandle prog, bgfx::UniformHandle u, const float p[4]) {
        bgfx::setViewFrameBuffer(view, target);
        bgfx::setViewRect(view, 0, 0, static_cast<u16>(w), static_cast<u16>(h));
        bgfx::setViewClear(view, BGFX_CLEAR_NONE, 0, 1.0f, 0);
        bgfx::setTexture(0, sTex_, src);
        bgfx::setUniform(u, p);
        bgfx::setVertexBuffer(0, fsTri_);
        bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
        bgfx::submit(view, prog);
    };
    const float grade[4] = {gradeB_, gradeC_, 0.0f, 0.0f};
    if (fsrActive() && plainResolve()) {
        // SSAA "top quality": the scene was rendered ABOVE native into fsrFb; a single bilinear
        // resolve blit averages it down onto the backbuffer at native (and applies the grade). No
        // EASU/RCAS -- those are for upscaling, and would soften a supersampled image. A phone enlarges the same way.
        if (farWanted() && farBuilt_)
            submitFar(2, BGFX_INVALID_HANDLE, fsrFb_, sceneW_, sceneH_, width_, height_, true);
        else
            blit(2, BGFX_INVALID_HANDLE, bgfx::getTexture(fsrFb_, 0), width_, height_, gradeProg_, uGrade_, grade);
    } else if (fsrActive()) {
        // FSR1 upscale: EASU upscales the below-native scene into the native intermediate FB (rect =
        // native output, while u_fsr carries the INPUT scene texel size for the kernel). RCAS then
        // sharpens it to the backbuffer and applies the grade.
        const float easu[4] = {1.0f / sceneW_, 1.0f / sceneH_, static_cast<float>(sceneW_),
                               static_cast<float>(sceneH_)};
        const bgfx::TextureHandle scene = farPass(fsrFb_, sceneW_, sceneH_, false);
        bgfx::setUniform(uGrade_, grade);
        blit(2, easuFb_, scene, width_, height_, easuProg_, uFsr_, easu);
        const float rcas[4] = {1.0f / width_, 1.0f / height_, 0.25f, 0.0f};  // z = sharpness
        bgfx::setUniform(uGrade_, grade);
        blit(3, BGFX_INVALID_HANDLE, bgfx::getTexture(easuFb_, 0), width_, height_, rcasProg_,
             uFsr_, rcas);
    } else if (hdrActive()) {
        const float tone[4] = {1.0f, 0.0f, 0.0f, 0.0f};  // exposure
        const bgfx::TextureHandle scene = farPass(hdrFb_, width_, height_, true);
        bgfx::setUniform(uGrade_, grade);
        blit(kTonemapView, BGFX_INVALID_HANDLE, scene, width_, height_,
             tonemapProg_, uTonemap_, tone);
    } else if (godrayActive()) {
        // Volumetric composite: radial-blur the bright scene toward the sun (+ toward each local light
        // in Rays mode) and add, then grade. Extra uniforms are set before the blit (bgfx accumulates
        // them onto the same submit). Sun shafts fade out when the sun is off-screen.
        const bgfx::TextureHandle scene = farPass(godrayFb_, width_, height_, false);
        const float sunI = godraySunVisible_ ? 0.15f : 0.0f;  // S.: at 0.06 no shafts show outdoors even
                                                              // facing the sun; 0.30 blinded. 0.15 = middle
        const float g1[4] = {godraySunU_, godraySunV_, sunI, 0.96f /*decay/step*/};
        const float g2[4] = {1.0f /*density*/, 0.06f /*per-sample weight*/, 0.55f /*bright cut*/, 0.0f};
        bgfx::setUniform(uGodray_, g1);
        bgfx::setUniform(uGodray2_, g2);
        bgfx::ProgramHandle comp = godrayProg_;
        if (godrayMode_ >= 2 && bgfx::isValid(vollightProg_)) {  // Rays: also shaft each local light
            comp = vollightProg_;
            const float vp[4] = {static_cast<float>(volLightCount_), 0.0825f /*intensity; -25%
                                 more (S.: "лучи от факелов очень яркие")*/, 1.0f /*density*/,
                                 0.94f /*decay*/};
            bgfx::setUniform(uVolParams_, vp);
            bgfx::setUniform(uLightScr_, volScr_, kMaxVolLights);
            bgfx::setUniform(uLightCol_, volCol_, kMaxVolLights);
        }
        blit(kTonemapView, BGFX_INVALID_HANDLE, scene, width_, height_,
             comp, uGrade_, grade);
    } else if (composeActive()) {
        // Composable post chain (#ao B): AO -> Bloom -> grade in one frame (no longer mutually exclusive).
        // Each stage runs only if wanted; the LAST active stage applies the real grade and writes to the
        // backbuffer, earlier stages pass a neutral (identity) grade so it is applied exactly once.
        const bool ao = aoWanted();
        const bool bl = bloomWanted();
        bgfx::TextureHandle sceneTex = farPass(composeFb_, width_, height_, false);
        // Stage 1 - SSAO: read scene colour + sampleable depth, darken contact/crevice pixels. If Bloom
        // follows, write to the ping buffer with neutral grade; else it is final -> backbuffer + grade.
        if (ao) {
            const float homog = bgfx::getCaps()->homogeneousDepth ? 1.0f : 0.0f;
            const float aoP[4] = {0.9f /*intensity*/, 0.010f /*radius UV*/, 60.0f /*range (eye-z)*/, homog};
            const float aoParams[4] = {1.0f / width_, 1.0f / height_, aoNear_, aoFar_};
            const bool aoFinal = !bl;
            const float neutral[4] = {0.5f, 0.5f, 0.0f, 0.0f};  // identity grade when Bloom grades later
            // BGFX_INVALID_HANDLE is a brace-init macro and can't sit in a ternary; pick the target first.
            bgfx::FrameBufferHandle aoTgt = composePing_;
            if (aoFinal) aoTgt = BGFX_INVALID_HANDLE;
            bgfx::setViewFrameBuffer(kAoView, aoTgt);
            bgfx::setViewRect(kAoView, 0, 0, static_cast<u16>(width_), static_cast<u16>(height_));
            bgfx::setViewClear(kAoView, BGFX_CLEAR_NONE, 0, 1.0f, 0);
            bgfx::setTexture(0, sTex_, sceneTex);
            bgfx::setTexture(1, sDepth_, bgfx::getTexture(composeFb_, 1));
            bgfx::setUniform(uAo_, aoP);
            bgfx::setUniform(uAoParams_, aoParams);
            bgfx::setUniform(uGrade_, aoFinal ? grade : &neutral[0]);
            bgfx::setVertexBuffer(0, fsTri_);
            bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
            bgfx::submit(kAoView, aoProg_);
            sceneTex = bgfx::getTexture(composePing_, 0);  // Bloom reads AO's result (views run in order)
        }
        // Stage 2 - Bloom: bright-pass -> blur H/V (half-res) -> combine scene + glow, final -> backbuffer.
        if (bl) {
            const float threshold = 0.70f, intensity = 0.5f;
            const float bright[4] = {threshold, intensity, 1.0f / bloomW_, 1.0f / bloomH_};
            blit(kBloomBright, bloomDownA_, sceneTex, bloomDW_, bloomDH_, bloomBrightProg_, uBloom_, bright);
            const float blurH[4] = {threshold, intensity, 1.0f / bloomDW_, 0.0f};
            blit(kBloomBlurH, bloomDownB_, bgfx::getTexture(bloomDownA_, 0), bloomDW_, bloomDH_,
                 bloomBlurProg_, uBloom_, blurH);
            const float blurV[4] = {threshold, intensity, 0.0f, 1.0f / bloomDH_};
            blit(kBloomBlurV, bloomDownA_, bgfx::getTexture(bloomDownB_, 0), bloomDW_, bloomDH_,
                 bloomBlurProg_, uBloom_, blurV);
            const float comb[4] = {threshold, intensity, 0.0f, 0.0f};
            bgfx::setViewFrameBuffer(kBloomCombine, BGFX_INVALID_HANDLE);
            bgfx::setViewRect(kBloomCombine, 0, 0, static_cast<u16>(width_), static_cast<u16>(height_));
            bgfx::setViewClear(kBloomCombine, BGFX_CLEAR_NONE, 0, 1.0f, 0);
            bgfx::setTexture(0, sTex_, sceneTex);
            bgfx::setTexture(1, sBloom_, bgfx::getTexture(bloomDownA_, 0));
            bgfx::setUniform(uBloom_, comb);
            bgfx::setUniform(uGrade_, grade);
            bgfx::setVertexBuffer(0, fsTri_);
            bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
            bgfx::submit(kBloomCombine, bloomCombineProg_);
        } else if (!ao) {
            // Only the grade is non-neutral: a single grade blit (compose scene -> backbuffer).
            blit(kTonemapView, BGFX_INVALID_HANDLE, sceneTex, width_, height_, gradeProg_, uGrade_, grade);
        }
    }
    bgfx::frame();
}

const char* RenderDevice::rendererName() const {
    return bgfx::getRendererName(bgfx::getRendererType());
}

bool RenderDevice::rendererAvailable(int code) {
    static const bgfx::RendererType::Enum kTypes[6] = {
        bgfx::RendererType::Count, bgfx::RendererType::Direct3D11, bgfx::RendererType::Direct3D12,
        bgfx::RendererType::Vulkan, kGlType, bgfx::RendererType::Metal};
    if (code == 0) return true;
    if (code < 0 || code > 5) return false;
    bgfx::RendererType::Enum list[bgfx::RendererType::Count];
    const u8 n = bgfx::getSupportedRenderers(bgfx::RendererType::Count, list);
    for (u8 i = 0; i < n; ++i)
        if (list[i] == kTypes[code]) return true;
    return false;
}

const char* RenderDevice::rendererLabel(int code) {
#if defined(__ANDROID__)
    static const char* const kNames[6] = {"Auto", "D3D11", "D3D12", "Vulkan", "OpenGL ES", "Metal"};
#else
    static const char* const kNames[6] = {"Auto", "D3D11", "D3D12", "Vulkan", "OpenGL", "Metal"};
#endif
    return (code >= 0 && code <= 5) ? kNames[code] : "Auto";
}

} // namespace uaro
