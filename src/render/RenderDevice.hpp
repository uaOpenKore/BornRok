#pragma once
#include <bgfx/bgfx.h>

#include <string>

#include "core/Types.hpp"
#include "platform/Window.hpp"

namespace uaro {

struct RenderConfig {
    int width = 1280;
    int height = 720;
    bool vsync = true;
    int msaa = 4;          // backbuffer MSAA samples 0/2/4/8 (always 0 on Android)
    std::string cacheDir;  // where bgfx's shader/pipeline cache blobs are kept; "" = no cache
    int renderer = 0;      // the player's choice (S. 2026-11-23): 0 auto, 1 D3D11, 2 D3D12, 3 Vulkan, 4 OpenGL, 5 Metal
};

// Owns the bgfx device bound to a native window. View 0 is the primary screen
// view. Higher layers draw through SpriteBatch / future mesh renderers; this
// type only handles device lifetime, resize, and frame begin/end.
class RenderDevice {
public:
    // The 2D UI overlay must draw on THIS view — strictly ABOVE the post-process composite view
    // (kTonemapView = 200, internal) so the UI is never routed into an offscreen and never gets
    // tonemapped / FSR-upscaled / god-ray-smeared. Scene/world uses views 0..2; UI sits on top.
    static constexpr bgfx::ViewId kUiView = 250;

    // Planar water reflection (#water). The mirror-camera scene re-render draws here, into its own
    // offscreen (reflectFb_), and the water shader samples it. Kept in the contiguous LOW view band
    // (4, just above the 0..3 post-reorder range) so it never collides with the setViewOrder inverse
    // remap. It executes AFTER view 0 in the default ascending order, so the water reads LAST frame's
    // reflection — a single frame of latency, imperceptible for the slow RO orbit camera, and the only
    // way to avoid reshuffling the whole view order (a known bgfx footgun).
    static constexpr bgfx::ViewId kReflectView = 4;
    // A fountain's own mirror: its water is not at the map water's height (S. 25.12). Works as kReflectView does.
    static constexpr bgfx::ViewId kPondView = 5;  // ..7: a view per water level of the fountain
    static constexpr int kPonds = 3;

    RenderDevice() = default;
    ~RenderDevice();
    RenderDevice(const RenderDevice&) = delete;
    RenderDevice& operator=(const RenderDevice&) = delete;

    bool init(const NativeWindow& nw, const RenderConfig& cfg);
    // The renderer choice codes of RenderConfig::renderer: whether this build/OS offers one, and its name.
    static bool rendererAvailable(int code);
    // The last frame's GPU time (ms, -1 unknown) and the game's video memory (MB): what the driver
    // says it holds (buffers, freed blocks it keeps), or our textures + render targets where that is more or all we know.
    void gpuStats(double& gpuMs, double& vramMb) const;
    // The GPU time of the last frame bgfx measured, with its costliest views: "gpu 31.2 ms (0:28.1 4:1.2 2:0.5)";
    // empty when not measured. For the hitch line (S. 21.12: present freezes -- the game's work or an x2 tile?).
    // what the render thread did in the last `frameMs` ms (a long present), and bgfx's numbers of the frame before
    std::string presentLine(double frameMs) const;
    std::string gpuFrameLine() const;
    static const char* rendererLabel(int code);
    void shutdown();

    void resize(int width, int height);
    // The reset again (S. 20.12, Vulkan: leaving full screen, the swapchain kept the display's size -- the surface still
    // reported it when the resize came -- and the frame drew into a corner of it; a reset at the same size does not
    // rebuild a swapchain, so `nudge` asks for one pixel less first and the next call puts the size back).
    void reapplyReset(bool nudge);
    // Re-point bgfx at a fresh native window + reset the swap chain. Android only: after the app returns
    // from background the EGL surface it was bound to was destroyed, so rendering to the stale handle
    // gives a permanent black screen (S. 2026-08-06). No-op off Android.
    void reacquire(const NativeWindow& nw);
    void setFrameLatency(int frames);  // 0 = default, 1..3 frames queued ahead (bgfxc::g_maxFrameLatency)
    // The sun's shadow map (render/SceneLook.hpp): its target and view kShadowView, drawn before the scene. Off = freed.
    static constexpr bgfx::ViewId kShadowView = 8;
    static constexpr int kShadowSize = 2048;
    void setSunShadows(bool on) { shadowOn_ = on; }
    bool shadowReady() const { return shadowOn_ && worldScene_ && bgfx::isValid(shadowFb_); }  // after beginFrame
    // The haze and the soft background far off (fs_far): one pass over the scene, its depth read. `focus` = how far the
    // player is from the eye; `haze` = how much at the most.
    void setFarLook(bool haze, bool blur) { farHaze_ = haze, farBlur_ = blur; }
    void setFarFocus(float focus) { farFocus_ = focus; }
    void setAnisotropy(bool on);  // the samplers that ask for it get the card's most, else none; no-op if unchanged
    void setVsync(bool on);  // toggle V-Sync at runtime (bgfx::reset); no-op if unchanged (#104)
    // Backbuffer MSAA (Settings -> Video -> MSAA): 0/2/4/8 samples, bgfx::reset at runtime. With
    // Bloom/AO/grade on, the 3D scene renders into a single-sample offscreen and only the UI lands in
    // the MSAA backbuffer, so there it costs memory bandwidth for nothing (Off on the Switch profile).
    void setMsaa(int samples);
    int msaa() const { return msaa_; }
    // One line of bgfx frame statistics (draw calls, triangles, texture count/memory, CPU/GPU times) for
    // the periodic perf log; empty before init.
    std::string statsLine() const;
    bool deviceLost() const;  // the driver gave the video card up: nothing can be drawn any more
    void beginFrame();  // set view rect + clear, ensure the view is touched
    void endFrame();    // advance bgfx (present)

    int width() const { return width_; }
    int height() const { return height_; }
    const char* rendererName() const;

    // Background (sky) clear colour, 0xRRGGBBAA. Set per map: roBrowser keys a sky colour off a
    // small weather table (blue for outdoor "sky" maps, black for everything else).
    void setClearColor(u32 rgba);

    // HDR post-processing (#111). Load the tonemap program + fullscreen geometry once (needs the
    // asset dir for the shaders); safe to call when shaders are missing (HDR just stays off).
    void initPostProcess(const std::string& assetDir);
    // Toggle HDR rendering: the scene draws into an RGBA16F offscreen target that is ACES-tonemapped
    // to the backbuffer. OFF (default) renders straight to the backbuffer, byte-identical to before.
    void setHdr(bool on);
    bool hdr() const { return hdrOn_; }
    bool hdrSupported() const;  // false if the GPU can't render to RGBA16F (HDR stays off)

    // 3D render-scale (#111). Only the 3D view (view 0) is rendered off-screen at native*scale and
    // resampled to the backbuffer; the UI (view 1) always stays native and draws on top, so
    // width()/height() (and the mouse/UI) are NEVER scaled -- only the 3D pass changes resolution.
    //   scale == 1.0  -> off (straight to backbuffer)
    //   scale  < 1.0  -> FSR1 upscale: render cheap, EASU+RCAS upscale to native (performance)
    //   scale  > 1.0  -> SSAA supersample: render at e.g. 2x, bilinear-downsample to native ("top
    //                    quality", S.: "рендер в 2 раза выше разрешении и потом ловскейл на нативный")
    void setFsr(float scale, bool keepTarget = false);  // keepTarget: at 1 the scene still goes through its own target
    float fsr() const { return fsrScale_; }
    float renderToOutputScale() const { return 1.0f; }  // 3D-only scale: mouse/UI are never scaled

    // Brightness/contrast grade (0.5 = neutral). Applied in the post pass, so it can INCREASE contrast
    // too (the old fullscreen overlay could only lower it). (#111 / S. contrast.)
    void setGrade(float brightness, float contrast);

    // Volumetric light (#117). Modes: 0 = off, 1 = Glow (soft additive halos at each light; the
    // world-space glow billboards are drawn by the scene), 2 = Rays (Glow + screen-space light shafts
    // radiating from the sun and from each local light, via the composite). Both modes also radial-blur
    // the sun. The shaft composite routes the scene through an offscreen (like grade) and is suppressed
    // while HDR/render-scale own the offscreen — in that case Glow's world halos still show, just no
    // shafts. Persists. OFF (default) = byte-identical.
    void setGodrayMode(int mode);
    // Bloom (#bloom). Soft glow bleeding out of the scene's bright areas: a bright-pass extract, a
    // separable Gaussian blur at half res, added back over the scene. Its own offscreen path (like
    // grade), mutually exclusive with HDR/FSR/God Rays (those own the offscreen in their frame); the
    // bloom composite also applies the brightness/contrast grade so the two coexist. Default on. OFF =
    // byte-identical. Only runs for the in-game 3D scene.
    void setBloom(bool on);
    bool bloom() const { return bloomOn_; }
    // Ambient occlusion (#ao). Depth-only screen-space AO: the scene renders into an offscreen whose
    // depth attachment is SAMPLEABLE, and a fullscreen pass darkens contact/crevice pixels. Its own
    // offscreen path, mutually exclusive with HDR/FSR/God Rays/Bloom (the engine does not stack post
    // passes); AO takes precedence over Bloom when both are on. The AO composite also applies the grade.
    // Default OFF (new; depth-as-texture support varies by backend — opt-in until confirmed). Only the
    // in-game 3D scene. aoSupported() is false where the backend can't sample a depth target.
    void setAo(bool on);
    bool ao() const { return aoOn_; }
    bool aoSupported() const;
    // Water reflections (#water). Quality ladder: 0 = Off (classic translucent water), 1 = Light
    // (sky/ambient tint + sheen, shader-only), 2 = SSR (half-res planar reflection), 3 = Planar
    // (full-res planar reflection). Persists in game.cfg. OFF (default on mobile/console/WARP) keeps
    // the water byte-identical. Modes 2/3 re-render the terrain from the mirror camera into an
    // offscreen (reflectFb_) on kReflectView; the water shader samples it.
    void setWaterReflect(int mode);
    int waterReflect() const { return waterReflect_; }
    // The reflection colour texture (color attachment of reflectFb_) for the water shader to sample,
    // and whether the sampled UV must be Y-flipped (render-target origin). Valid only when a mirror
    // pass actually ran this frame (reflectActive()).
    bgfx::TextureHandle reflectTexture() const;
    // Whether the reflection texture may be SAMPLED yet: it has been rendered into by a completed frame. A fresh
    // target is still in its initial layout, and the water (view 0) samples it before the mirror pass (view 4)
    // first draws it -- bgfx's Vulkan backend then records a layout barrier inside view 0's render pass and the AMD
    // driver crashes in getDescriptorSet (S. 2026-11-23: Vulkan crash on entering a map, gone with Water Reflect off).
    bool reflectSampleable() const { return reflectFrames_ >= 2; }
    bool reflectFlipY() const;
    // The fountain's mirror: asked for each frame one is near (its target is made on the next beginFrame and freed with
    // the reflections off); active = this frame's pass may draw, sampleable as above.
    void wantPondMirror(int i, bool on) { pond_[i].want = on; }  // i: 0 = its water, 1.. = the bowls above
    bool pondActive(int i) const { return pond_[i].on && bgfx::isValid(pond_[i].fb); }
    bool pondSampleable(int i) const { return pond_[i].on && pond_[i].frames >= 2; }
    bgfx::TextureHandle pondTexture(int i) const;
    // True while a planar mirror pass is live this frame (mode >= 2, in the 3D world, FB valid). The
    // scene tells MapRenderer to render the mirror pass + feed the texture to the water only then.
    bool reflectActive() const;

    // True when running on a software rasterizer (WARP: vendor 0x1414 Microsoft — the
    // no-GPU-driver case). Used to default heavy visuals (Normals) to Off.
    bool isSoftwareRenderer() const;
    int godrayMode() const { return godrayMode_; }
    // Per-frame sun position in screen UV (top-left origin) + whether it's on-screen and in front of
    // the camera. Fed by the world scene each frame; the shafts fade out when the sun isn't visible.
    void setGodraySun(float u, float v, bool visible) {
        godraySunU_ = u; godraySunV_ = v; godraySunVisible_ = visible;
    }
    // Per-frame local light screen positions for the Rays mode (#117 B v2). scr = [u,v,visible,0] per
    // light, col = [r,g,b,0] per light, count clamped to kMaxVolLights. Screen-space shafts smear the
    // glow cores toward each light; no depth reconstruction (see the doc). Only consumed in mode 2.
    static constexpr int kMaxVolLights = 16;
    void setVolLights(const float* scr4, const float* col4, int count) {
        volLightCount_ = count < 0 ? 0 : (count > kMaxVolLights ? kMaxVolLights : count);
        for (int i = 0; i < volLightCount_ * 4; ++i) { volScr_[i] = scr4[i]; volCol_[i] = col4[i]; }
    }

    // Render-scale (FSR/SSAA) reroutes view 0 through a non-native off-screen target, which only makes
    // sense for the in-game 3D scene (3D on view 0, UI on view 1). UI-only scenes (login/char-select/
    // patcher) draw their UI on view 0 with a native ortho, and SpriteBatch::begin resets view 0's rect
    // to native -- that fights the scaled off-screen and squashes them into a corner. So scenes flag
    // whether the frame is the 3D world; render-scale is suppressed otherwise. HDR/grade are unaffected
    // (their off-screen is native-sized, so the native UI rect matches). Default false = safe (native).
    void setWorldScene(bool v) { worldScene_ = v; }
    // Makes one of the targets the 3D world will want and does not have yet; false when none is left. Called behind the
    // loading screen, a frame apart: all at once they held the first frame of the world (S. 25.12 log: 50-66 ms).
    bool prepareWorldTarget();

private:
    bool farOn() const { return (farHaze_ || farBlur_) && postReady_ && bgfx::isValid(farProg_) && farDepth_; }
    bool farWanted() const { return farOn() && worldScene_; }
    void bindShadowTarget();  // beginFrame
    void viewOrder(bool resolveLow);
    bgfx::TextureHandle sceneDepthTexture(int w, int h) const;  // a scene target's depth, readable while the far look is on
    // The far look over a scene target: draws it into farFb_ and returns that; without it the scene's own colour.
    bgfx::TextureHandle farPass(bgfx::FrameBufferHandle scene, int w, int h, bool hdr);
    void submitFar(bgfx::ViewId view, bgfx::FrameBufferHandle target, bgfx::FrameBufferHandle scene, int sw, int sh, int tw,
                   int th, bool last);
    void createHdrTarget();   // (re)create the offscreen HDR framebuffer at the current render size
    void destroyHdrTarget();
    void createFsrTargets();  // (re)create the scaled scene FB (sceneW_/H_) + the native resolve FB
    void destroyFsrTargets();
    void createGradeTarget(); // (re)create the RGBA8 grade offscreen (native render size)
    void destroyGradeTarget();
    void createGodrayTarget(); // (re)create the RGBA8 god-ray scene offscreen (native render size)
    void destroyGodrayTarget();
    void createReflectTarget(); // (re)create the RGBA8+depth planar-reflection offscreen (#water)
    void destroyReflectTarget();
    void bindPondTarget(int i);  // beginFrame: the target of view kPondView + i
    void destroyPondTarget(int i);
    // Composable post-process (#ao B): ONE scene offscreen (SAMPLEABLE depth when AO is supported) + two
    // half-res bloom-blur targets + a full-res ping buffer, so AO -> Bloom -> grade stack in one frame.
    void createComposeTargets();
    void destroyComposeTargets();
    void recomputeRenderSize();  // sceneW_/sceneH_ = round(native * fsrScale_) for the 3D view
    u32 resetFlags() const;      // bgfx::reset flags: MSAA + V-Sync
    // Android: keep the native window's memory while bgfx has it. The system drops it as the app goes to the
    // background, and Vulkan, still at the last frame, made a surface of freed memory (crash, S.'s log 29.12); of a
    // dead but held window it gets an error, which bgfx takes.
    void holdWindow(void* nwh);
    bool upscaling() const { return fsrScale_ < 0.999f; }     // FSR1 (render below native)
    bool supersampling() const { return fsrScale_ > 1.001f || nativeScene_; }  // SSAA (render above native)
    // One bilinear blit takes the off-screen scene to the screen: averaging a supersampled one, and enlarging on a
    // phone, whose GPU has no time for EASU + RCAS over the whole screen (S. 29.12, Adreno 506).
#if defined(__ANDROID__)
    static constexpr bool kPlainUpscale = true;
#else
    static constexpr bool kPlainUpscale = false;
#endif
    bool plainResolve() const { return kPlainUpscale || supersampling(); }
    bool hdrActive() const { return hdrOn_ && !fsrActive() && postReady_ && bgfx::isValid(hdrFb_); }
    bool fsrActive() const {
        return worldScene_ && (upscaling() || supersampling()) && postReady_ && bgfx::isValid(fsrFb_) &&
               (kPlainUpscale || bgfx::isValid(easuFb_));
    }
    bool gradeNonNeutral() const { return gradeB_ != 0.5f || gradeC_ != 0.5f; }
    bool godrayActive() const {  // the shaft composite (sun always, local lights in mode 2)
        return godrayMode_ >= 1 && worldScene_ && !hdrActive() && !fsrActive() && postReady_ &&
               bgfx::isValid(godrayFb_) &&
               bgfx::isValid(godrayMode_ >= 2 ? vollightProg_ : godrayProg_);
    }
    // Composable path (#ao B): AO, Bloom and grade run together in one frame, chained through the scene
    // offscreen (+ a ping buffer), so they are no longer mutually exclusive. Still suppressed while
    // HDR/FSR/God Rays own the offscreen (those are folded in a later pass). aoWanted needs a sampleable
    // depth target; bloomWanted needs its three programs.
    bool aoWanted() const {
        return aoOn_ && aoSupported() && postReady_ && bgfx::isValid(aoProg_);
    }
    bool bloomWanted() const {
        return bloomOn_ && postReady_ && bgfx::isValid(bloomBrightProg_) &&
               bgfx::isValid(bloomBlurProg_) && bgfx::isValid(bloomCombineProg_);
    }
    bool composeWanted() const {  // any of AO/Bloom/grade, and no HDR/FSR/God-Ray owning the offscreen
        return worldScene_ && postReady_ && !hdrActive() && !fsrActive() && !godrayActive() &&
               (aoWanted() || bloomWanted() || gradeNonNeutral() || farWanted());
    }
    bool composeActive() const { return composeWanted() && bgfx::isValid(composeFb_); }

    void* heldWindow_[2] = {};  // holdWindow: the present one, the one before
    int width_ = 0;   // native window / backbuffer size (what everything renders + hit-tests at)
    int height_ = 0;
    int sceneW_ = 0, sceneH_ = 0;  // off-screen 3D-view size (= native * fsrScale_); <native = FSR, >native = SSAA
    bool vsync_ = true;
    bool aniso_ = false;
    bool shadowOn_ = false, farHaze_ = false, farBlur_ = false;
    bool farBuilt_ = false;  // the scene targets were made with a readable depth
    bool farDepth_ = false;  // the card can read one
    float farFocus_ = 25.0f;
    bgfx::FrameBufferHandle shadowFb_ = BGFX_INVALID_HANDLE;
    bgfx::FrameBufferHandle farFb_ = BGFX_INVALID_HANDLE;
    int farW_ = 0, farH_ = 0;
    bool farHdr_ = false;
    bgfx::ProgramHandle farProg_ = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uFarHaze_ = BGFX_INVALID_HANDLE, uFarPlace_ = BGFX_INVALID_HANDLE, uFarBlur_ = BGFX_INVALID_HANDLE;
    int msaa_ = 4;  // backbuffer MSAA samples (see setMsaa)
    bool inited_ = false;
    bool worldScene_ = false;  // true only while the in-game 3D scene renders (gates render-scale)
    u32 clearColor_ = 0x202830ffu;  // default until a map sets its sky colour

    // Post-process resources (HDR tonemap + FSR upscale).
    bool postReady_ = false;  // programs + fullscreen geometry loaded
    bool hdrOn_ = false;      // user toggle
    float fsrScale_ = 1.0f;   // 1 = off
    bool nativeScene_ = false;  // at 1: still through the scene target, so that the look stays that of SSAA
    bgfx::FrameBufferHandle hdrFb_ = BGFX_INVALID_HANDLE;
    bgfx::FrameBufferHandle fsrFb_ = BGFX_INVALID_HANDLE;   // low-res scene target (RGBA8 + depth)
    bgfx::FrameBufferHandle easuFb_ = BGFX_INVALID_HANDLE;  // native EASU output (RGBA8)
    bgfx::FrameBufferHandle gradeFb_ = BGFX_INVALID_HANDLE;  // RGBA8 native scene target (grade only)
    bgfx::FrameBufferHandle godrayFb_ = BGFX_INVALID_HANDLE;  // RGBA8 native scene target (god rays, #117)
    bgfx::FrameBufferHandle reflectFb_ = BGFX_INVALID_HANDLE;  // RGBA8+depth planar-reflection target (#water)
    // Composable post-process targets (#ao B). composeFb_ is the single native scene offscreen (color +
    // depth; depth SAMPLEABLE when AO is supported). composePing_ holds AO's output when Bloom follows.
    // The half-res down buffers are the bloom bright/blur ping-pong.
    bgfx::FrameBufferHandle composeFb_ = BGFX_INVALID_HANDLE;    // RGBA8 + depth native scene target
    bgfx::FrameBufferHandle composePing_ = BGFX_INVALID_HANDLE;  // RGBA8 native (AO -> Bloom handoff)
    bgfx::FrameBufferHandle bloomDownA_ = BGFX_INVALID_HANDLE;   // half-res bright/blur ping (#bloom)
    bgfx::FrameBufferHandle bloomDownB_ = BGFX_INVALID_HANDLE;   // half-res blur pong (#bloom)
    int bloomW_ = 0, bloomH_ = 0;    // size composeFb_/composePing_ were created at (native)
    int bloomDW_ = 0, bloomDH_ = 0;  // size the half-res blur targets were created at
    float aoNear_ = 1.0f, aoFar_ = 4000.0f;  // in-game camera near/far (matches GameScene perspective)
    struct PondTarget {  // a fountain's mirror, as reflectFb_ / reflectCopy_
        bgfx::FrameBufferHandle fb = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle copy = BGFX_INVALID_HANDLE;
        int w = 0, h = 0, frames = 0;
        bool want = false, on = false;
    };
    PondTarget pond_[kPonds];
    int waterReflect_ = 0;      // 0 off / 1 light / 2 ssr (half-res) / 3 planar (full-res)
    int reflectW_ = 0, reflectH_ = 0;  // size reflectFb_ was created at (SSR = half native, Planar = native)
    int reflectFrames_ = 0;            // frames completed since reflectFb_ was (re)created
    // The water samples a COPY of the reflection, never the render target itself: the copy is blitted at the
    // start of view 0 (outside any render pass), so no backend ever has to change the target's layout inside
    // the water's render pass (S. 2026-11-23: Vulkan crashed in getDescriptorSet with Water Reflect on, also
    // after 0.0.84's first-frames guard). Invalid when the backend has no texture blit -> the target is sampled.
    bgfx::TextureHandle reflectCopy_ = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle tonemapProg_ = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle easuProg_ = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle rcasProg_ = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle gradeProg_ = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle godrayProg_ = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle vollightProg_ = BGFX_INVALID_HANDLE;  // Rays mode: sun + per-light shafts (#117 B v2)
    bgfx::ProgramHandle bloomBrightProg_ = BGFX_INVALID_HANDLE;   // bright-pass extract (#bloom)
    bgfx::ProgramHandle bloomBlurProg_ = BGFX_INVALID_HANDLE;     // separable Gaussian blur (#bloom)
    bgfx::ProgramHandle bloomCombineProg_ = BGFX_INVALID_HANDLE;  // scene + glow + grade (#bloom)
    bgfx::ProgramHandle aoProg_ = BGFX_INVALID_HANDLE;           // SSAO composite (scene * ao + grade) (#ao)
    bgfx::UniformHandle sTex_ = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uTonemap_ = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uFsr_ = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uGrade_ = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uBloom_ = BGFX_INVALID_HANDLE;  // x=threshold, y=intensity, zw=texel/step (#bloom)
    bgfx::UniformHandle sBloom_ = BGFX_INVALID_HANDLE;  // stage-1 sampler for the combine pass (#bloom)
    bool bloomOn_ = false;  // user toggle (#bloom)
    bgfx::UniformHandle uAo_ = BGFX_INVALID_HANDLE;        // x=intensity, y=radius(UV), z=range, w=homogDepth (#ao)
    bgfx::UniformHandle uAoParams_ = BGFX_INVALID_HANDLE;  // x=1/w, y=1/h, z=zNear, w=zFar (#ao)
    bgfx::UniformHandle sDepth_ = BGFX_INVALID_HANDLE;     // depth sampler for the AO pass (#ao)
    bool aoOn_ = false;  // user toggle (#ao), default off
    bgfx::UniformHandle uGodray_ = BGFX_INVALID_HANDLE;   // xy=sun uv, z=intensity, w=decay (#117)
    bgfx::UniformHandle uGodray2_ = BGFX_INVALID_HANDLE;  // x=density, y=weight, z=bright threshold
    bgfx::UniformHandle uVolParams_ = BGFX_INVALID_HANDLE;  // x=count, y=intensity, z=density, w=decay
    bgfx::UniformHandle uLightScr_ = BGFX_INVALID_HANDLE;   // vec4[kMaxVolLights]: xy=screen uv, z=visible
    bgfx::UniformHandle uLightCol_ = BGFX_INVALID_HANDLE;   // vec4[kMaxVolLights]: rgb
    int godrayMode_ = 0;  // 0 off, 1 glow, 2 rays
    float godraySunU_ = 0.5f, godraySunV_ = 0.5f;
    bool godraySunVisible_ = false;
    float volScr_[kMaxVolLights * 4] = {0};
    float volCol_[kMaxVolLights * 4] = {0};
    int volLightCount_ = 0;
    float gradeB_ = 0.5f, gradeC_ = 0.5f;  // brightness/contrast, 0.5 = neutral
    bgfx::VertexBufferHandle fsTri_ = BGFX_INVALID_HANDLE;  // fullscreen triangle
    int fbW_ = 0, fbH_ = 0;   // size the current hdrFb_ was created at
    int fsrW_ = 0, fsrH_ = 0;  // size the current fsrFb_ was created at
    bool glNoMsaa_ = false;  // OpenGL: never an MSAA back buffer (sRGB double encode, see init)
};

} // namespace uaro
