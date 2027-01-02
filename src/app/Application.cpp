#include "app/Application.hpp"
#include "resource/TexDiskCache.hpp"
#include "upscale/Upscaler.hpp"
#include "upscale/Feeds.hpp"
#include "upscale/CacheGrow.hpp"
#include "game/UpscaleTex.hpp"
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#include <algorithm>
#include <cstdio>
#include <chrono>
#include <format>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "core/Lang.hpp"
#include "core/Languages.hpp"
#include "core/FrameProf.hpp"
#include <bgfx/bgfx.h>

#include "core/Log.hpp"
#include "core/SysMem.hpp"
#include "formats/Webp.hpp"
#include "core/time/Clock.hpp"
#include "core/time/FramePacer.hpp"
#include "game/CharacterActor.hpp"
#include "game/LoginScene.hpp"
#include "game/PatcherScene.hpp"
#include "net/Socket.hpp"
#include "patcher/PatchManifest.hpp"  // kDyeGuideDest, kOrigTexturesDest
#include "game/OrigTextures.hpp"
#include "patcher/ContentQuality.hpp"  // contentPlatformId / isBakedTokenPlatform (no-patcher decision)
#include "platform/FileSystem.hpp"
#include "render/DetailGovernor.hpp"
#include "render/SamplerFilter.hpp"
#include "render/SharedTextures.hpp"
#include "resource/ExeNameTable.hpp"  // uaRO.exe name tables (class_tab / reality_tab: body + dye palette)
#include "ui/Widgets.hpp"  // ui::text_input_wanted() -> drive the OS keyboard on touch (#102)
#if !defined(CLIENT_CONSOLE)
#include "platform/sdl/SysInfo.hpp"  // the display the window is on: the upscale's default factor
#endif
#include "world/GroundMesh.hpp"

namespace uaro {

namespace {
// ARM64 Linux (Switch under L4T, Jetson, other boards) gets the light video profile (see loadConfig).
// A constant rather than an #if around the code, so the block is compiled - and checked - everywhere.
#if defined(__linux__) && defined(__aarch64__) && !defined(__ANDROID__)
constexpr bool kArmLinuxProfile = true;
#else
constexpr bool kArmLinuxProfile = false;
#endif

// A "baked" distribution ships ALL content inside the package -> the patcher must NOT run at all (S.
// 2026-07-29). The content-platform TOKEN classifies the closed consoles + iOS + Steam Deck; MSIX
// (Windows) and Flatpak (Linux) share the desktop token, so they're caught by fs::is_packaged_install()
// (itself gated to desktop, so Android — still a patching platform — is never mistaken for a package).
// A Steam depot (fs::has_userdata_marker, S. 2026-11-21) ships only the program: the patcher downloads the data
// into the per-user dir, on Windows and on the Steam Deck alike -- it is baked only when the depot really carries
// the packs (<install>/content/*.zip|*.grf, scripts/build-steam.sh with STEAM_DATA_DIR).
bool isBakedContentDistribution() {
    if (fs::has_userdata_marker()) {
        std::error_code ec;
        const std::filesystem::path content = std::filesystem::path(fs::base_dir()) / "content";
        for (std::filesystem::directory_iterator it(content, ec), end; !ec && it != end; it.increment(ec)) {
            const std::string ext = it->path().extension().string();
            if (ext == ".zip" || ext == ".grf") return true;
        }
        return false;
    }
    return isBakedTokenPlatform(contentPlatformId()) || fs::is_packaged_install();
}

// uaRO.exe's class tables (data.zip): data/reality_tab.txt maps the class id to the clothes-dye palette
// family (Crusader -> 기사, Assassin Cross -> 어세신, ...), data/class_tab.txt to the body sprite. Without
// them CharacterActor keeps its own naming. Read again after a patcher remount, like the other tables.
void loadExeClassTables(const Vfs& vfs) {
    const auto load = [&vfs](const char* vpath) {
        std::vector<std::string> table;
        if (auto bytes = vfs.readQuiet(vpath)) table = parseExeNameTable(*bytes);
        if (table.empty())
            log::warn("chars: {} not found -> CharacterActor's own names are used", vpath);
        else
            log::info("chars: {} ({} rows)", vpath, table.size());
        return table;
    };
    setBodyPaletteTable(load("data/reality_tab.txt"));
    setBodySpriteTable(load("data/class_tab.txt"));
}

// /gputest: the frame's GPU time with everything, then with one part of the picture left out, 2.5 s each (the first
// second not counted: the timers run behind and the card changes its clock), then with everything again. No fps cap and no
// vsync meanwhile (the loop below): under a cap an integrated card slows its clock until the frame takes two thirds of the
// cap's time, 11.2 ms for nearly every scene in S.'s log of 26.12, and the parts seemed to cost nothing.
void gpuTestStep(double gpuMs, bool alone) {
    struct Phase { const char* name; int off; };
    static constexpr Phase kPhases[] = {{"all", 0}, {"grass", GpuTest::Grass}, {"inner leaves", GpuTest::InnerLeaves},
                                        {"all leaves", GpuTest::Leaves}, {"carved walls", GpuTest::Cuts},
                                        {"depth", GpuTest::Depth}, {"gloss", GpuTest::Gloss},
                                        {"depth and gloss", GpuTest::Depth | GpuTest::Gloss}, {"models", GpuTest::Models}, {"nearest first", GpuTest::NearFirst},
                                        {"solid shader", GpuTest::Solid}, {"solid ground", GpuTest::SolidGround},
                                        {"anisotropic", GpuTest::Aniso}, {"sun shadows", GpuTest::Shadows},
                                        {"lamps on walls", GpuTest::Lamps}, {"sun edge", GpuTest::Rim}, {"haze and blur", GpuTest::Far}, {"all again", 0}};
    constexpr int kCount = static_cast<int>(std::size(kPhases));
    static int phase = 0, n = 0;
    static double sum = 0.0, mean[kCount] = {}, fps[kCount] = {};
    static int frames = 0;
    static std::chrono::steady_clock::time_point since;
    const auto now = std::chrono::steady_clock::now();
    if (g_gpuTest.ask && !g_gpuTest.on) {
        g_gpuTest.on = true;
        phase = n = frames = 0;
        sum = 0.0;
        since = now;
    }
    g_gpuTest.ask = false;
    if (!g_gpuTest.on) return;
    const double t = std::chrono::duration<double>(now - since).count();
    if (t > 1.0) ++frames;
    if (t > 1.0 && alone && gpuMs >= 0.0) sum += gpuMs, ++n;
    if (t < 2.5 || (n < 20 && t < 8.0)) return;  // longer while the x2 shares the card
    mean[phase] = n ? sum / n : -1.0;
    fps[phase] = frames / (t - 1.0);
    n = frames = 0;
    sum = 0.0;
    since = now;
    if (++phase < kCount) {
        g_gpuTest.off = kPhases[phase].off;
        return;
    }
    g_gpuTest.on = false;
    g_gpuTest.off = 0;
    std::string line = std::format("GPU test: a frame {:.1f} / {:.1f} ms at {:.0f} / {:.0f} fps; of it", mean[0], mean[kCount - 1], fps[0],
                                   fps[kCount - 1]);
    for (int i = 1; i + 1 < kCount; ++i)
        line += std::format("{} {} {:.1f}", i > 1 ? "," : "", kPhases[i].name, (mean[0] + mean[kCount - 1]) * 0.5 - mean[i]);
    log::info("{}", line);
    g_gpuTest.report = line;
}
}  // namespace

namespace {
std::filesystem::path gameCfgPath();  // settings/game.cfg (defined below)
}  // namespace

int Application::run(const AppConfig& cfg) {
    if (!platform_.init()) return 1;

    WindowConfig wc;
    wc.title = cfg.title;
    wc.width = cfg.width;
    wc.height = cfg.height;
    if (!platform_.createWindow(wc)) {
        platform_.shutdown();
        return 2;
    }

    int pw = cfg.width, ph = cfg.height;
    platform_.window().pixelSize(pw, ph);

    readEarlyConfig();
#if !defined(CLIENT_CONSOLE) && !defined(CLIENT_UWP) && !(defined(__APPLE__) && TARGET_OS_IPHONE)
    // Android too: Vulkan / OpenGL ES (S. 19.12; SDL shows it as an Android dialog).
    // S. 19.12: every start asks which renderer to run with (the ones this build/OS has + Auto); Enter/Esc = the
    // saved choice. Kept in game.cfg after loadConfig (it would read the old value back).
    {
        std::vector<int> codes{0};
        for (int c : {3, 1, 2, 4, 5})
            if (RenderDevice::rendererAvailable(c)) codes.push_back(c);
        if (codes.size() > 2) {
            std::vector<std::string> labels;
            int def = 0;
            for (size_t i = 0; i < codes.size(); ++i) {
                labels.emplace_back(RenderDevice::rendererLabel(codes[i]));
                if (codes[i] == renderer_) def = static_cast<int>(i);
            }
            const int hit = platform_.window().askChoice(
                "BornRok", "Choose the graphics renderer.\nAuto picks the best one for this PC.", labels, def);
            if (hit >= 0 && hit < static_cast<int>(codes.size())) {
                renderer_ = codes[static_cast<size_t>(hit)];
                rendererAsked_ = renderer_;
                log::info("render: chosen at start: {}", RenderDevice::rendererLabel(renderer_));
            }
        }
    }
#endif
    // where the start goes, up to the first frame (one log line; the renderer question above is not counted)
    std::string startSteps;
    const auto startT0 = std::chrono::steady_clock::now();
    auto startLast = startT0;
    const auto startStep = [&startSteps, &startLast](const char* what) {
        const auto now = std::chrono::steady_clock::now();
        startSteps += std::string(startSteps.empty() ? "" : ", ") + what + " " +
                      std::to_string(static_cast<int>(std::chrono::duration<double, std::milli>(now - startLast).count()));
        startLast = now;
    };
    RenderConfig rc;
    rendererStarted_ = renderer_;
    rc.renderer = renderer_ == 0 ? pickAutoRenderer() : renderer_;
    rc.width = pw;
    rc.height = ph;
    rc.vsync = cfg.vsync;
    rc.msaa = msaa_;  // the saved choice is applied by applyVideo() once settings/game.cfg is read
#if !defined(CLIENT_CONSOLE)
    // bgfx's shader/pipeline cache (Vulkan pipeline cache, GL program binaries, D3D12 PSOs) in the
    // writable data dir, so a session doesn't recompile every pipeline on first use.
    rc.cacheDir = (std::filesystem::path(fs::data_dir()) / "cache" / "bgfx").string();
#endif
    if (!render_.init(platform_.window().native(), rc)) {
        platform_.shutdown();
        return 3;
    }
    startStep("renderer");

    assetDir_ = fs::base_dir();
    selfExePath_ = cfg.selfExePath;
    sprites_.init(assetDir_);  // non-fatal if shaders are missing (clear-only)
    font_.init(assetDir_);
    render_.initPostProcess(assetDir_);  // HDR tonemap pipeline (#111); no-op if its shader is absent
    net::Socket::globalInit();
    startStep("shaders and font");

    // Resolve where data.ini + GRFs live (cwd, else the executable dir), then
    // build the VFS. Kept in dataDir_ so the patcher can trigger a remount at runtime.
#if defined(__ANDROID__)
    // Android has no cwd/exe dir: GRFs + data.ini live in the app's writable storage (the patcher
    // downloads them there). The UI (fonts/texts/shaders/clientinfo) is embedded in the binary, so
    // the client boots and connects with an empty data dir on first run.
    if (dataDir_.empty()) {
        dataDir_ = fs::data_dir();
        if (!dataDir_.empty() && (dataDir_.back() == '/' || dataDir_.back() == '\\'))
            dataDir_.pop_back();
    }
#else
    if (dataDir_.empty()) {
        if (fs::read_file("data.ini")) {
            dataDir_ = ".";
        } else {
            // Writable data root: the exe dir on a portable/loose-exe build, else a per-user dir
            // (identical to assetDir_ when the exe dir is writable). Under a read-only MSIX install
            // this diverges to the package's writable LocalCache so the patcher can download here and
            // the VFS mounts what it downloaded (S. 2026-07-24 — MSIX patcher downloaded nothing).
            dataDir_ = fs::data_dir();
            if (!dataDir_.empty() && (dataDir_.back() == '/' || dataDir_.back() == '\\'))
                dataDir_.pop_back();
        }
    }
#endif
#if !defined(CLIENT_CONSOLE)
    // The warm cache (S. 17.12): where each asset path was found last time, kept in cache/warm/ (beside the
    // shader cache in cache/bgfx). Consoles: their save-data quota decides later.
    warm_.setDir((std::filesystem::path(fs::data_dir()) / "cache" / "warm").string());
    vfs_.setWarmCache(&warm_);
    // converted map / model textures (S. 17.12 «предел бы я дал в 10 гигов»): read back instead of converted again
    // (a phone / tablet: 12 GB of its storage); 10 / 2 GB doubled (S. 17.12), then three times that (S. 26.12). Both
    // caches stop writing while the disk has less than kDiskReserve free.
#if defined(__ANDROID__) || (defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
    constexpr u64 kTexCacheLimit = 12ull << 30;
    constexpr u64 kDiskReserve = 4ull << 30;
#else
    constexpr u64 kTexCacheLimit = 60ull << 30;
    constexpr u64 kDiskReserve = 10ull << 30;
#endif
    texcache::global().setReserve(kDiskReserve);
    texcache::global().open((std::filesystem::path(fs::data_dir()) / "cache" / "warm" / "tex").string(), kTexCacheLimit);
    // the lazy x2 upscale's own cache (S. 20.12): never ages out, its size in Settings
    upscale::g_runtimeDir = fs::data_dir();  // cache/ml/: the DirectML runtime the exe carries is written out there
    if (upscale::available()) {
        upscale::Service::get().store().setReserve(kDiskReserve);
        upscale::Service::get().open((std::filesystem::path(fs::data_dir()) / "cache" / "upscale").string(),
                                     static_cast<u64>(upscaleCacheGb_) << 30);
    }
#endif
    mountGameData();
    startStep("content");
    if (vfs_.warmCache()) {
        warm_.loadAsync();       // in the background: until it is read, paths are searched as before
        warm_.startAutosave();   // every 5 min, so a crash loses at most that
    }

    // Load the server list the original client uses (data\sclientinfo.xml; the
    // login screen connects to it).
    reloadClientInfo();

    // Load the original client's login UI skin (falls back to flat panels if absent).
    uiSkin_.init(vfs_);
    startStep("server list and skin");
    // The item names + icons are read in loadConfig() below, once the language is known (they were read twice).
    // Data-from-GRF lub tables (status-effect text, sprite names): run the client's compiled .lub
    // scripts in an embedded Lua VM so the client is driven off the GRF like the original instead of
    // hardcoded C++ tables. Best-effort -- callers fall back to their hardcoded paths if a lub is absent.
    grfData_.load([this](const std::string& vpath) { return vfs_.read(vpath); });
    // Let CharacterActor resolve any player job class NOT in its hardcoded table (3rd/4th jobs:
    // Rune Knight, Arch Bishop, Royal Guard, Genetic, Shadow Chaser, Hyper Novice, ...) from the GRF's
    // jobname lua instead of collapsing to novice (S. 2026-07-26 Korean body-name list).
    setJobSpriteResolver([this](u16 classId) { return grfData_.jobSpriteName(classId); });
    loadExeClassTables(vfs_);  // body sprites + clothes-dye palettes named exactly like uaRO.exe
    startStep("game tables");
    audio_.init();  // open the audio device (#103); silent no-op if built without audio
    startStep("audio");
    loadConfig();   // apply saved sound volumes (settings/game.cfg) before any scene plays BGM (#104)
    startStep("settings, language and items");
    applyUpscale();  // the lazy x2 upscale per the saved settings (S. 20.12)
    // Per-view GPU / CPU timings for the perf line (gpu by view, calls by view); off when the perf log is off.
    if (perfLogSec_ > 0) bgfx::setDebug(BGFX_DEBUG_PROFILER);
#if defined(__ANDROID__) || defined(CLIENT_NX)
    // Post-processing (HDR/FSR/grade/god-rays/volumetric light) is FORCED OFF on Android AND Nintendo
    // Switch: budget mobile GLES drivers (Mali/Adreno) are fragile on the offscreen RGBA16F/D24S8 render
    // targets these passes create -> broken render or a null-deref crash in bgfx GL submit; the Switch
    // backend is likewise light. The plain backbuffer path is used; the settings rows are hidden too.
    // (S.: mobile-GPU render-glitch audit; LOD for Switch/Android)
    hdr_ = false;
#if defined(__ANDROID__)
    render_.setFsr(fsr_);  // the one pass that pays there: the scene at a part of the size (S. 29.12)
    fsr_ = render_.fsr();
#else
    fsr_ = 1.0f;
#endif
    godrayMode_ = 0;
    bloom_ = 0;  // bloom off on Android (post-process disabled there)
    ao_ = 0;     // AO off on Android (post-process disabled there)
    if (waterReflect_ < 0) waterReflect_ = 0;  // mobile/Switch default: reflections off (S.)
    if (grassEnabled_ < 0) grassEnabled_ = 0;  // mobile/Switch default: grass off (S.)
    if (charDye_ < 0) charDye_ = 0;            // mobile/Switch default: no character dyes (S. 2026-11-21)
    if (lod_ < 0) lod_ = 25;  // mobile/Switch default: LOD radius 25 (S.: 25 not 60)
#else
    render_.setHdr(hdr_);      // apply the saved HDR toggle (#111)
    hdr_ = render_.hdr();      // reconcile: a saved "on" is dropped if the GPU can't render RGBA16F
    if (render_.isSoftwareRenderer() && fsr_ > 1.0f) fsr_ = 1.0f;  // no x2 render scale on a software rasterizer (WARP)
    render_.setFsr(fsr_);      // apply the saved FSR upscale factor (#111)
    fsr_ = render_.fsr();
    render_.setGrade(brightness_, contrast_);  // apply the saved brightness/contrast grade (#111)
    render_.setGodrayMode(godrayMode_);   // apply the saved volumetric-light mode (#117)
    godrayMode_ = render_.godrayMode();   // reconcile: dropped if the shader is missing
    render_.setBloom(bloom_ != 0);        // apply the saved bloom toggle (#bloom)
    bloom_ = render_.bloom() ? 1 : 0;     // reconcile: dropped if the post-process is unavailable
    render_.setAo(ao_ != 0);              // apply the saved AO toggle (#ao); default off
    ao_ = render_.ao() ? 1 : 0;           // reconcile: dropped if post-process / sampleable depth is unavailable
#endif
    // Normals toggle (S.): resolve the auto default once — x1.5 on a real GPU, Off on a
    // software rasterizer (WARP) where the extra shading would crawl. A saved value wins.
    if (normalsMode_ < 0.0f) normalsMode_ = render_.isSoftwareRenderer() ? 0.0f : kPcMacDefaults ? 2.0f : 1.5f;
    g_normalsFactor = normalsMode_ * 0.5f;
    // Surface depth and gloss (S. 25.12): on for a PC with a real GPU, off elsewhere; a weak one turns them off below
    const bool surfAuto = kPcMacDefaults && !render_.isSoftwareRenderer();
    g_surfaceDepth = surfDepth_ < 0 ? surfAuto : surfDepth_ != 0;
    g_surfaceGloss = surfGloss_ < 0 ? surfAuto : surfGloss_ != 0;
    g_carvedWalls = carvedWalls_ < 0 ? surfAuto : carvedWalls_ != 0;  // on by default (S. 25.12)
    g_wallLamps = wallLamps_ < 0 ? surfAuto : wallLamps_ != 0;  // S. 30.12: on, the edge too
    g_nightWindows = kSceneLook && (nightWindows_ < 0 ? surfAuto : nightWindows_ != 0);
    g_sunRim = sunRim_ < 0 ? surfAuto : sunRim_ != 0;
    g_farHaze = farHaze_ != 0;
    g_farBlur = farBlur_ != 0;
    g_anisotropic = aniso_ < 0 ? surfAuto : aniso_ != 0;
    g_rockyCliffs = rockyCliffs_ < 0 ? surfAuto : rockyCliffs_ != 0;  // on by default (S. 25.12)
    // Water reflections (#water): resolve the auto default once — Planar on a real desktop GPU, Off on a
    // software rasterizer (WARP). Android/console are forced Off above. A saved value always wins. Then
    // apply it to the render device (clamped to what it supports).
    if (waterReflect_ < 0) waterReflect_ = render_.isSoftwareRenderer() ? 0 : 3;
    render_.setWaterReflect(waterReflect_);
    waterReflect_ = render_.waterReflect();
    // Grass (#grass): default on for a real GPU, off on WARP; Android forced off above. Height comes
    // from the Normals level (x1 -> 20%, x1.5 -> 30%, x2 -> 40% of char height).
    if (grassEnabled_ < 0) grassEnabled_ = render_.isSoftwareRenderer() ? 0 : 1;
    g_grassEnabled = grassEnabled_ != 0;
    if (charDye_ < 0) charDye_ = 1;
    g_charDye = charDye_ != 0;
    g_grassHeightFrac = (normalsMode_ < 1.0f ? 1.0f : normalsMode_) * 0.20f;
    g_grassWind = grassWind_ != 0;  // grass wind sway (#grasswind): default on, cheap enough for mobile too
    g_grassFlowers = grassFlowers_ != 0;  // grass flowers (#grassflowers): default on
    g_fxWeather = fxWeather_ != 0;        // ambient particle families: all default on
    g_fxFireflies = fxFireflies_ != 0;
    g_fxSmoke = fxSmoke_ != 0;
    g_fxSparkle = fxSparkle_ != 0;
    g_fxButterflies = fxButterflies_ != 0;  // atmospheric life (#fxlife): default on
    g_fxMotes = fxMotes_ != 0;
    g_waterRipples = waterRipples_ != 0;  // animated water ripple (#waterripples): default on
    g_fxWaterTrail = fxWaterTrail_ != 0;  // water wake trails (#watertrail): default on
    g_xbrUpscale = xbr_ != 0;             // xBR 4x texture upscale (#xbr): default off (heavy)
    // LOD (#lod): default Off on desktop (draw everything); a saved value wins. Apply the radius.
    if (lod_ < 0) lod_ = 0;
    g_lodRadius = static_cast<float>(lod_);

    // Pick the starting scene:
    //  - --no-patch, or a baked distribution -> the login screen;
    //  - else the patcher, which goes on to the login screen itself.
    if (cfg.noPatch) {
        // --no-patch: straight to login, no patcher (content maker testing their own GRFs so the
        // patcher doesn't overwrite them). clientinfo was already loaded above.
        log::info("--no-patch: skipping the patcher, going straight to login");
        scenes_.push(*this, std::make_unique<LoginScene>());
    } else if (isBakedContentDistribution()) {
        // Baked distribution (closed console / iOS / packaged MSIX / Flatpak): ALL content ships inside
        // the package, so there is no patcher at all — straight to login on the baked content. (S.
        // 2026-07-29: "уберём патчер ... для консолей, мсих, флетпака, ios".) Loose desktop, Steam Deck
        // and Android still fall through to the patcher below.
        log::info("baked content distribution -> skipping the patcher, going straight to login");
        scenes_.push(*this, std::make_unique<LoginScene>());
    } else {
        // Normal launch: always run the patcher first. It fetches any missing files (including
        // the server list), reloads clientinfo, then pushes LoginScene itself.
        scenes_.push(*this, std::make_unique<PatcherScene>());
    }

    // Console lifecycle: a console backend drives suspend/resume through ConsoleServices;
    // on desktop this callback never fires (DesktopConsoleServices no-op). (console-port-prep)
    consoleServices().onLifecycle([this](AppLifecycle s) { lifecycle_ = s; });

    startStep("render settings and scene");
    log::info("start: {} ms to the first frame ({})",
              static_cast<int>(std::chrono::duration<double, std::milli>(startLast - startT0).count()), startSteps);
    log::info("entering main loop");
    Clock clock;
    // Perf log line (#perf, every perfLogSec_ seconds): fps, frame work time, bgfx stats and memory, so
    // a slow device (Switch under L4T next to a game server) reports where the time and the RAM go.
    auto perfT0 = std::chrono::steady_clock::now();
    int perfFrames = 0;
    double perfWorkMs = 0.0, perfMaxMs = 0.0;
    // the on-screen counter keeps its own one-second window (the log line's period is configurable)
    auto ovT0 = perfT0;
    int ovFrames = 0;
    // Smoothness (S. 21.12 «счетчик фпс не соответствует реальным ощущениям»): the average fps hides frames that missed
    // the vsync step. Frame-to-frame intervals: how many ran past 25 ms (a 60 Hz frame shown twice or more) and the
    // 1 % low, on the counter (each second) and in the perf line.
    auto ivPrev = perfT0;
    int ovLate = 0;
    std::vector<float> perfIv;
    perfIv.reserve(4096);
    CpuUse ovCpu0 = readProcessCpuUse();
    double ovGpuMs = 0.0, ovGpuTileMs = 0.0;  // the GPU times of this second's frames: alone / sharing the card with a tile
    int ovGpuN = 0, ovGpuTileN = 0;
    u64 ovTilesUs = 0;
    double perfCpuSec0 = readProcessCpuSeconds();
    SysCpuTimes ovSys0 = readSystemCpuTimes();
    double ovWorkMs = 0.0, ovWorkMax = 0.0;
    u64 ovRx0 = ~0ull, ovTx0 = 0;  // network byte totals at the last counter sample
    u64 ovTiles = 0;  // upscale tiles done by the last second
    const unsigned ovCores = std::max(1u, std::thread::hardware_concurrency());
    // Hitch log (S. 2026-11-30 "фрапает, будто что-то догружает"): every frame whose work ran longer than
    // hitchMs_ gets one line with its phases and the asset loads that happened inside it (FrameProf).
    // Each line shows the frame's time next to the running average frame, so a freeze reads at a glance.
    // At most 20 lines per second; the rest are counted and reported with the next line.
    auto hitchWin = std::chrono::steady_clock::now();
    int hitchLines = 0, hitchDropped = 0;
    double hitchAvgMs = 0.0;  // running average frame work time (EMA), the baseline a freeze is compared with
    prof::take();  // drop the boot-time counts
    // Stall watchdog (S. 20.12 logs: 1.6 s / 3.5 s "update" freezes with no asset loads): a frame past a second gets
    // a line naming the game thread's last mark (prof::where), again each further second it stays stuck.
    std::atomic<bool> stallStop{false};
    std::thread stallWatch([&stallStop] {
        int64_t seenStart = 0;
        int logged = 0;
        while (!stallStop.load(std::memory_order_relaxed)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            const int64_t st = prof::g_frameStartUs.load(std::memory_order_relaxed);
            if (st == 0 || st != seenStart) {
                seenStart = st;
                logged = 0;
                continue;
            }
            const double sec = static_cast<double>(prof::nowUs() - st) / 1e6;
            if (sec >= 1.0 + logged && logged < 30) {
                ++logged;
                log::info("stall: the game thread has been in one frame for {:.1f} s, at '{}'", sec,
                          prof::g_where.load(std::memory_order_relaxed));
            }
        }
    });
    struct StallJoin {
        std::atomic<bool>& stop;
        std::thread& t;
        ~StallJoin() {
            stop.store(true);
            if (t.joinable()) t.join();
        }
    } stallJoin{stallStop, stallWatch};
    FramePacer pacer;  // the fps cap
    while (platform_.pump(input_)) {
        const auto frameStart = std::chrono::steady_clock::now();
        prof::g_frameStartUs.store(prof::nowUs(), std::memory_order_relaxed);
        const ThreadCost cost0 = readThreadCost();
        prof::sectionsReset();
        prof::where("frame start");

        // While the OS has the title suspended (console sleep) OR the Android app is backgrounded
        // (its EGL surface is gone), skip the frame + audio and idle cheaply; keep pumping so we
        // notice Resumed/Quit. Rendering to the destroyed surface is what caused the permanent black
        // screen after minimise -> restore on Android (S. 2026-08-06). Never taken on desktop.
        if (lifecycle_ == AppLifecycle::Suspended || input_.appSuspended) {
            if (quitRequested_ || lifecycle_ == AppLifecycle::QuitRequested) break;
#if defined(__ANDROID__)
            // Android kills a backgrounded app without a clean exit (swiped away): that is no renderer crash, so
            // the Auto renderer's run marker goes as soon as the app is in the background
            if (!bgMarkerGone_) {
                bgMarkerGone_ = true;
                std::error_code ec;
                std::filesystem::remove(gameCfgPath().parent_path() / "render_session.txt", ec);
            }
#endif
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        if (lifecycle_ == AppLifecycle::QuitRequested) break;

        // Android returned from background: re-point bgfx at the fresh native window BEFORE rendering,
        // else the first frame draws to the stale (destroyed) surface and stays black. (no-op elsewhere)
        if (input_.appResumed) render_.reacquire(platform_.window().native());

        if (input_.resized) {
            render_.resize(input_.width, input_.height);
            resizedAt_ = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
            resizeAgain_ = 4;
        }
        // Again 0.3 s and 1 s after the last resize, each a one-pixel nudge then the size back on the next frame (S.
        // 20.12: leaving full screen on Vulkan the picture stayed in a corner of the old full-screen swapchain)
        if (resizeAgain_ > 0) {
            const bool nudge = resizeAgain_ == 4 || resizeAgain_ == 2;
            const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
            if (!nudge || now - resizedAt_ >= (resizeAgain_ == 4 ? 0.3 : 1.0)) {
                render_.reapplyReset(nudge);
                if (!nudge) log::info("render: swapchain rebuilt at {}x{} after the resize", input_.width, input_.height);
                --resizeAgain_;
            }
        }

        if (input_.altEnter) {  // Alt+Enter: windowed <-> fullscreen, kept in game.cfg like the Settings toggle
            fullscreen_ = !fullscreen_;
            platform_.window().setFullscreen(fullscreen_, refreshHz_);
            saveConfig();
        }

        // Apply the saved per-axis stick inversion (GamePad Setup) at the source, before any scene reads
        // the pad, so movement / camera / cursor / menu-nav all see the corrected axes (#102/#115).
        if (padInvertLX_) input_.pad.lx = -input_.pad.lx;
        if (padInvertLY_) input_.pad.ly = -input_.pad.ly;
        if (padInvertRX_) input_.pad.rx = -input_.pad.rx;
        if (padInvertRY_) input_.pad.ry = -input_.pad.ry;

        // Render-scale (FSR/SSAA) affects only the off-screen 3D view; the UI and the mouse stay at
        // native window resolution, so no mouse-coordinate scaling is needed here anymore (#111).

        const double dt = clock.restart();
        const auto tUpd = std::chrono::steady_clock::now();
        prof::where("audio update");
        audio_.update();  // keep BGM looping in every scene (login/char-select/in-game) (#103)
        prof::where("scene update");
        // Default to a non-world frame; only the in-game 3D scene opts back into render-scale (below,
        // in GameScene::update) so FSR/SSAA never reroutes the UI-only login/char-select/patcher views
        // through the scaled off-screen (#111).
        render_.setWorldScene(false);
        bproxy_.update(std::chrono::duration<double>(tUpd.time_since_epoch()).count());
        scenes_.update(*this, dt);
        prof::where("scene switch");
        scenes_.applyPending(*this);  // process deferred scene pops
        prof::where("render");

        const auto tRender = std::chrono::steady_clock::now();
        render_.beginFrame();
        upscaletex::pump();  // finished x2 of effects / icons / UI art (S. 20.12)
        scenes_.render(*this);
        if (showPerf_) drawPerfOverlay();
        // UI click sound (S. sound audit): any ui::button / ui::imageButton activated this frame
        // flagged it; play the RO button chime once, non-positional. Works across all scenes.
        if (ui::takeButtonClicked())
            audio_.playSfx(vfs_, "\xB9\xF6\xC6\xB0\xBC\xD2\xB8\xAE.wav", 0.6f);
        // Brightness/contrast is now a shader grade in the post pass (RenderDevice::endFrame), so it
        // can raise contrast too -- the old fullscreen overlay (darken/lighten only) is gone.
        const auto tPresent = std::chrono::steady_clock::now();
        prof::where("present");
        render_.endFrame();
        if (render_.deviceLost()) videoLost();
        {   // the lazy x2 paces itself by the fps (60 when uncapped), averaged over ~10 frames: it may cost up to
            // 10 % of the cap (S. 20.12 «увеличить скорость апскейла … что бы фпс мог падать до 10%»)
            static auto prevEnd = std::chrono::steady_clock::now();
            static double avg = 0.0;
            const auto now = std::chrono::steady_clock::now();
            const double cap = fpsLimit_ > 0 ? fpsLimit_ : 60;
            const double frameDt = std::min(0.5, std::chrono::duration<double>(now - prevEnd).count());
            avg = avg <= 0.0 ? frameDt : avg * 0.9 + frameDt * 0.1;
            // The frame the game itself makes: the cap's period, or the vsync step its own GPU work lands on (Prontera
            // with its neighbours on a 780M: 18-23 ms of GPU -> 33 ms frames, S. 20.12 log). The GPU time free in it goes
            // to the x2's tiles (S. 20.12 «апскейл в окне считает запас по видеокарте, а не по FPS»); the frames running
            // over 10 % past that step (the tiles' doing) make it back off. The step comes from the game's GPU time, not
            // from the frame interval, so frames the tiles slowed never widen it.
            static double gpuAvg = -1.0;
            double gpuMs = -1.0, vramMb = -1.0;
            render_.gpuStats(gpuMs, vramMb);
            // (the frames a tile shared the GPU with are left out: the bgfx timers are a frame behind, so 2 frames)
            const u64 fr = upscale::load().frames.load(std::memory_order_relaxed);
            if (gpuMs >= 0.0) {
                const bool alone = fr > upscale::load().tileFrame.load(std::memory_order_relaxed) + 2;
                (alone ? ovGpuMs : ovGpuTileMs) += gpuMs;
                ++(alone ? ovGpuN : ovGpuTileN);
            }
            // Minimized (10 fps) the card clocks down and the same scene takes 30-47 ms instead of 17-20 (S. 26.12 log): not
            // the game's cost, and the neighbours went for it. Nor in the first second after.
            static auto fullClock = now;
            if (input_.minimized) fullClock = now + std::chrono::seconds(1);
            if (gpuMs >= 0.0 && now >= fullClock && (gpuAvg < 0.0 || fr > upscale::load().tileFrame.load(std::memory_order_relaxed) + 2))
                gpuAvg = gpuAvg < 0.0 ? gpuMs : gpuAvg * 0.8 + gpuMs * 0.2;
            gpuTestStep(gpuMs, fr > upscale::load().tileFrame.load(std::memory_order_relaxed) + 2 && now >= fullClock);
            {   // the sun's shadows, by hand or by the load (S. 30.12)
                static ShadowGovernor gov{kPcMacDefaults && !render_.isSoftwareRenderer()};  // on from the start (S. 30.12)
                static std::string govMap;
                if (govMap != session_.mapName) {
                    govMap = session_.mapName;
                    gov.mapChanged();
                }
                if (sunShadows_ < 0 && kPcMacDefaults && !render_.isSoftwareRenderer() && gpuAvg >= 0.0 && !input_.minimized && !g_gpuTest.on) {
                    const bool was = gov.on;
                    gov.step(static_cast<float>(gpuAvg / std::max(1000.0 / cap, 1000.0 / 60.0)), static_cast<float>(frameDt));
                    if (gov.on != was) log::info("render: sun shadows {} by themselves (GPU {:.1f} ms a frame)", gov.on ? "on" : "off", gpuAvg);
                }
                g_sunShadows = sunShadows_ < 0 ? gov.on : sunShadows_ != 0;
            }
            if (kPcMacDefaults && !render_.isSoftwareRenderer() && !g_gpuTest.on) {  // the render scale by the load
                static ScaleGovernor gov;
                static std::string govMap;
                static bool wasOn = false;
                if (gov.chosen() != fsr_ || wasOn != autoScale_) gov.start(fsr_);
                wasOn = autoScale_;
                if (govMap != session_.mapName) {
                    govMap = session_.mapName;
                    gov.mapChanged();
                }
                if (autoScale_ && gpuAvg >= 0.0 && !input_.minimized && !session_.mapName.empty()) {
                    const bool gone = g_nearDetail <= 0.0f && (!g_sunShadows || sunShadows_ >= 0);
                    gov.step(static_cast<float>(gpuAvg / std::max(1000.0 / cap, 1000.0 / 60.0)), static_cast<float>(frameDt), gone,
                             g_nearDetail >= 1.0f && g_neighborDetail >= 1.0f);
                }
                if (std::fabs(render_.fsr() - gov.scale) > 0.001f) {
                    log::info("render: scale {} -> {} by the load (GPU {:.1f} ms a frame, chosen {})", render_.fsr(), gov.scale, gpuAvg, fsr_);
                    render_.setFsr(gov.scale, fsr_ > 1.001f);
                    gpuAvg = -1.0;  // the old size's
                }
            }
            render_.setSunShadows(g_sunShadows && !g_gpuTest.without(GpuTest::Shadows));
            render_.setFarLook(g_farHaze && !g_gpuTest.without(GpuTest::Far), g_farBlur && !g_gpuTest.without(GpuTest::Far));
            render_.setAnisotropy(g_anisotropic && !g_gpuTest.without(GpuTest::Aniso));
            static bool uncapped = false;
            if (uncapped != g_gpuTest.on) {
                uncapped = g_gpuTest.on;
                render_.setVsync(!uncapped && vsyncOn_);
            }
            const double period = 1000.0 / cap;
            // The detail follows the game's own GPU time (S. 21.12 «да»: 276 of 442 freezes on a 780M were the main pass over
            // the frame with the neighbours drawn; S. 26.12 the relief's reach round the player too).
            if (gpuAvg >= 0.0 && !input_.minimized && !g_gpuTest.on) {
                static DetailGovernor gov;
                static std::string govMap;
                if (govMap != session_.mapName) {
                    govMap = session_.mapName;
                    gov.mapChanged();
                }
                const double budget = std::max(period, 1000.0 / 60.0);
                gov.step(static_cast<float>(gpuAvg / budget), static_cast<float>(frameDt));
                g_neighborDetail = gov.beyond;
                g_nearDetail = gov.nearby;
                static float loggedNear = 1.0f, loggedFar = 1.0f;
                if (std::fabs(gov.nearby - loggedNear) >= 0.25f || std::fabs(gov.beyond - loggedFar) >= 0.25f ||
                    (gov.nearby >= 1.0f && gov.beyond >= 1.0f && (loggedNear < 1.0f || loggedFar < 1.0f))) {
                    loggedNear = gov.nearby;
                    loggedFar = gov.beyond;
                    log::info("render: detail round the player {:.0f}% (relief to {:.0f} cells), neighbour maps' {:.0f}% (GPU {:.1f} ms a frame)",
                              gov.nearby * 100.0f, 50.0f * gov.nearby, gov.beyond * 100.0f, gpuAvg);
                }
            }
            const double steps = gpuAvg < 0.0 ? 1.0 : std::max(1.0, std::ceil(gpuAvg / (0.95 * period)));
            const double frameMs = steps * period;
            upscale::load().frameMs.store(static_cast<float>(frameMs), std::memory_order_relaxed);
            upscale::load().late.store(avg * 1000.0 > frameMs / 0.90, std::memory_order_relaxed);
            upscale::load().headroom.store(avg * 1000.0 < frameMs / 0.95, std::memory_order_relaxed);
            upscale::load().gpuFreeMs.store(gpuAvg < 0.0 ? -1.0f : static_cast<float>(frameMs - gpuAvg),
                                            std::memory_order_relaxed);
            upscale::load().gameGpuMs.store(static_cast<float>(gpuAvg), std::memory_order_relaxed);
            prevEnd = now;
        }
        upscale::load().frames.fetch_add(1, std::memory_order_relaxed);  // the lazy x2: one tile per frame
        upscale::load().minimized.store(input_.minimized, std::memory_order_relaxed);  // ... unless minimized
        const auto tDone = std::chrono::steady_clock::now();

        // The OS's on-screen keyboard (#102): up while a text field is focused (a focused TextField's update / draw
        // filled this in during the frame). On a phone, a tablet and the Steam Deck in any game mode, elsewhere only
        // in touch mode: a desktop keeps its text input always on. The gamepad's own keyboard types by itself, the
        // OS one joins it only when the player touches the field.
        {
            ui::TextInputWanted& t = ui::text_input_wanted();
            keyboardTapped_ = t.wanted && (t.tapped || keyboardTapped_);
            const bool want = t.wanted && (!ui::osk().active || keyboardTapped_);
            const float k = uiScale();
            const Window::TextArea area{static_cast<int>(t.x * k), static_cast<int>(t.y * k), static_cast<int>(t.w * k),
                                        static_cast<int>(t.h * k)};
            Window& w = platform_.window();
            if (w.screenKeyboard() || gameMode_ == 1) w.setTextInput(want, area, t.tapped);
            t = {};
        }

        if (scenes_.empty() || quitRequested_) break;

        const auto workEnd = std::chrono::steady_clock::now();
        prof::g_frameStartUs.store(0, std::memory_order_relaxed);
        const double workMs = std::chrono::duration<double, std::milli>(workEnd - frameStart).count();
        {
            const prof::Snapshot ps = prof::take();
            const double avgBefore = hitchAvgMs;
            const bool liveLoading = liveLoading_;  // a live loading screen: not a freeze, and not a usual frame either
            liveLoading_ = false;
            if (!liveLoading) hitchAvgMs = hitchAvgMs <= 0.0 ? workMs : hitchAvgMs * 0.95 + workMs * 0.05;
            // A freeze = over the threshold AND well above the usual frame: a steady 33 ms frame (a 30 fps cap / vsync
            // in present) is not one (S. 2026-11-30 log: dozens of 'freeze 33 ms (usual 33 ms)' lines).
            if (!liveLoading && hitchMs_ > 0 && workMs >= hitchMs_ && (avgBefore <= 0.0 || workMs >= avgBefore * 1.5)) {
                if (std::chrono::duration<double>(workEnd - hitchWin).count() >= 1.0) {
                    hitchWin = workEnd;
                    hitchLines = 0;
                }
                if (hitchLines < 20) {
                    ++hitchLines;
                    auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
                    std::string loads;
                    for (int c = 0; c < prof::kCount; ++c) {
                        if (ps.n[c] == 0) continue;
                        char b[96];
                        if (ps.bytes[c] > 0)
                            std::snprintf(b, sizeof(b), " %s %ux %.1fms %.1fMB", prof::name(static_cast<prof::Cat>(c)),
                                          ps.n[c], ps.us[c] / 1000.0, ps.bytes[c] / 1048576.0);
                        else
                            std::snprintf(b, sizeof(b), " %s %ux %.1fms", prof::name(static_cast<prof::Cat>(c)), ps.n[c],
                                          ps.us[c] / 1000.0);
                        loads += b;
                    }
                    // what the GPU did meanwhile (S. 21.12: the present freezes -- the game's own work or an x2 tile?):
                    // the last measured frame's GPU time by view (bgfx's timers lag a frame or two), and the last tile
                    std::string gpu = render_.gpuFrameLine();
                    {
                        const u64 fr = upscale::load().frames.load(std::memory_order_relaxed);
                        const u64 tf = upscale::load().tileFrame.load(std::memory_order_relaxed);
                        if (tf > 0 && fr >= tf && fr - tf <= 3) {
                            char b[80];
                            std::snprintf(b, sizeof(b), "%sx2 tile %d frame(s) ago, %.0f ms", gpu.empty() ? "" : ", ",
                                          static_cast<int>(fr - tf), upscale::load().lastTileMs.load());
                            gpu += b;
                        } else {
                            gpu += gpu.empty() ? "no x2 tile" : ", no x2 tile";
                        }
                    }
                    // a long present (S. 25.12 log: 40-90 ms while the first maps come in): whose time, and the memory
                    if (ms(tPresent, tDone) >= 10.0) {
                        char b[64];
                        std::snprintf(b, sizeof(b), ", RAM %.0f MB", static_cast<double>(readProcessPrivateBytes()) / 1048576.0);
                        gpu += " | " + render_.presentLine(ms(tPresent, tDone)) + b;
                    }
                    // the longest parts between the marks (the sections of the update and the render), when either was long
                    if (std::max(ms(tUpd, tRender), ms(tRender, tPresent)) >= 10.0) {
                        int idx[prof::kSecMax];
                        const int n = prof::g_secN;
                        for (int i = 0; i < n; ++i) idx[i] = i;
                        std::sort(idx, idx + n, [](int a, int b) { return prof::g_secUs[a] > prof::g_secUs[b]; });
                        std::string parts;
                        for (int k = 0; k < n && k < 4 && prof::g_secUs[idx[k]] >= 2000; ++k) {
                            char b[96];
                            std::snprintf(b, sizeof(b), "%s%s %.1f", parts.empty() ? "" : ", ", prof::g_secName[idx[k]],
                                          prof::g_secUs[idx[k]] / 1000.0);
                            parts += b;
                        }
                        if (!parts.empty()) gpu += " | longest: " + parts;
                    }
                    // did the game thread compute or wait? (S. 25.12: 15-30 ms in places with nothing to do)
                    if (const ThreadCost c = readThreadCost(); c.passed > cost0.passed) {
                        char b[96];
                        std::snprintf(b, sizeof(b), " | the game thread ran %.0f%% of it, %u page faults",
                                      100.0 * static_cast<double>(c.ran - cost0.ran) / static_cast<double>(c.passed - cost0.passed),
                                      static_cast<unsigned>(c.faults - cost0.faults));
                        gpu += b;
                    }
                    log::info("hitch: freeze {:.1f} ms (usual frame {:.1f} ms; pre {:.1f}, update {:.1f}, render {:.1f}, "
                              "present {:.1f}) | {} |{}{}",
                              workMs, avgBefore, ms(frameStart, tUpd), ms(tUpd, tRender), ms(tRender, tPresent), ms(tPresent, tDone),
                              gpu, loads.empty() ? std::string(" no asset loads") : loads,
                              hitchDropped > 0 ? " | +" + std::to_string(hitchDropped) + " more hitches not logged" : "");
                    hitchDropped = 0;
                } else {
                    ++hitchDropped;
                }
            }
        }
        ++perfFrames;
        ++ovFrames;
        ovWorkMs += workMs;
        ovWorkMax = std::max(ovWorkMax, workMs);
        {
            const float iv = static_cast<float>(std::chrono::duration<double, std::milli>(workEnd - ivPrev).count());
            ivPrev = workEnd;
            if (!input_.minimized) {
                if (iv > 25.0f) ++ovLate;
                if (perfIv.size() < 100000) perfIv.push_back(iv);
            }
        }
        if (const double ovSec = std::chrono::duration<double>(workEnd - ovT0).count(); ovSec >= 1.0) {
            const CpuUse cpu = readProcessCpuUse();
            const double cpuShare = cpuUseShare(ovCpu0, cpu, ovCores);
            const i64 ram = readProcessTakenBytes();
            // FPS / CPU (% of all cores, like Task Manager) + temperature / RAM / GPU load (its time per frame x fps)
            // + temperature / the game's video memory (S. 2026-11-23); unknown parts are left out.
            const double fps = ovFrames / ovSec;
            double gpuMs = -1.0, vramMb = -1.0;
            render_.gpuStats(gpuMs, vramMb);
            // the lazy upscale works only while the GPU has room (S. 20.12: under 50 %); unknown -> treated as busy
            upscale::load().gpuBusy = gpuMs >= 0.0 ? static_cast<float>(gpuMs * fps / 1000.0) : 1.0f;
            upscale::load().paused = false;  // minimized too (S. 20.12 «окно может быть свёрнуто»)
            if (upscaleHw_ < 0 && upscale::available()) applyUpscale();  // video memory known after the first frames
            if (static int sec = 0; ++sec % 60 == 0) growUpscaleCache();
            const double cpuT = readCpuTempC(), gpuT = readGpuTempC();
            std::string t;
            char b[48];
            auto add = [&](const char* fmt, double v) { std::snprintf(b, sizeof(b), fmt, v); t += b; };
            // the backend first, short: Vulkan / DX11 / DX12 / OpenGL / Metal (S. 2026-11-23)
            {
                std::string be = render_.rendererName();
                if (be.rfind("Direct3D ", 0) == 0) be = "DX" + be.substr(9);
                t += be + "    ";  // wider gaps (S. 18.12)
            }
            add("FPS %.0f", fps);
            PerfNow& now = perfNow_;  // the same for the statistics window
            ++now.seq;
            now.fps = fps, now.late = ovLate;
            now.workMs = ovWorkMs / std::max(1, ovFrames), now.workMaxMs = ovWorkMax;
            ovWorkMs = ovWorkMax = 0.0;
            now.cpu = cpuShare, now.cores = ovCores;
            {
                const SysCpuTimes sys = readSystemCpuTimes();
                now.cpuAll = cpuBusyShare(ovSys0, sys);
                ovSys0 = sys;
            }
            now.cpuTemp = cpuT, now.gpuTemp = gpuT;
            now.ram = ram, now.ramResident = readProcessRssBytes();
            now.vramMb = vramMb;
            add(" (late %.0f)", static_cast<double>(ovLate));  // frames over 25 ms this second: the felt stutter
            ovLate = 0;
            if (cpuShare >= 0.0) add("    CPU %.0f%%", cpuShare * 100.0);
            if (cpuT >= 0.0) add(" %.0f\xC2\xB0" "C", cpuT);
            if (ram >= 0) add("    RAM %.1f GB", static_cast<double>(ram) / 1073741824.0);
            // The GPU: the average frame of this second (not its last one) x fps, plus the upscale's tiles, which bgfx's
            // timers know nothing of (S. 26.12). A frame beside a tile is stretched by it: used only without others.
            {
                const double frameMs = ovGpuN > 0 ? ovGpuMs / ovGpuN : ovGpuTileN > 0 ? ovGpuTileMs / ovGpuTileN : -1.0;
                const u64 tilesUs = upscale::load().tilesUs.load(std::memory_order_relaxed);
                const double tilesMs = static_cast<double>(tilesUs - ovTilesUs) / 1000.0 / ovSec;  // a second
                ovTilesUs = tilesUs;
                if (frameMs >= 0.0) add("    GPU %.0f%%", std::min(100.0, (frameMs * fps + tilesMs) / 10.0));
                now.gpuFrameMs = frameMs;
                now.gpuGame = frameMs >= 0.0 ? std::min(1.0, frameMs * fps / 1000.0) : -1.0;
                now.gpuUpscale = std::min(1.0, tilesMs / 1000.0);
                ovGpuMs = ovGpuTileMs = 0.0;
                ovGpuN = ovGpuTileN = 0;
            }
            if (gpuT >= 0.0) add(" %.0f\xC2\xB0" "C", gpuT);
            if (vramMb >= 0.0) add("    VRAM %.1f GB", vramMb / 1024.0);
            // the lazy upscale: off / its factor and what it does now (S. 23.12)
            if (upscale::available()) {
                const auto& up = upscale::Service::get();
                t += "    UPSCALE ";
                if (up.broken()) t += "error";
                else if (!up.enabled()) t += "off";
                else {
                    const u64 tiles = up.stats().tiles;
                    const usize left = up.pending(), old = up.historyPending();
                    add("x%.0f ", upscaleScale());
                    if (!up.ready()) t += "starting";
                    else if (left + old == 0) t += "idle";
                    else t += (tiles != ovTiles ? "working, "
                               : upscale::load().originals.load() ? "waiting for the originals, "
                               : upscale::load().vramShare.load() >= upscale::kVramMax ? "waiting for video memory, "
                                                                                       : "waiting, ") +
                              std::to_string(left) + " left";
                    // a warp moves the last map's textures here: without it the count looked wiped (S. 25.12)
                    if (up.ready() && old) t += " + " + std::to_string(old) + " from past maps";
                    now.tiles = tiles >= ovTiles ? static_cast<double>(tiles - ovTiles) / ovSec : 0.0;
                    ovTiles = tiles;
                }
            }
            {   // network: map-server round trip + traffic down/up (S. 2026-11-23)
                const u64 rx = net::g_netBytesRecv.load(), tx = net::g_netBytesSent.load();
                if (ovRx0 != ~0ull) {
                    const int ping = net::g_netPingMs.load();
                    if (ping >= 0) add("    PING %.0f ms", ping);
                    add("    NET %.1f", (rx - ovRx0) / 1024.0 / ovSec);
                    add("/%.1f KB/s", (tx - ovTx0) / 1024.0 / ovSec);
                }
                if (ovRx0 != ~0ull) now.netDown = (rx - ovRx0) / 1024.0 / ovSec, now.netUp = (tx - ovTx0) / 1024.0 / ovSec;
                now.netRx = rx, now.netTx = tx;
                ovRx0 = rx;
                ovTx0 = tx;
            }
            perfOverlayText_ = t;
            ovT0 = workEnd;
            ovFrames = 0;
            ovCpu0 = cpu;
        }
        perfWorkMs += workMs;
        perfMaxMs = std::max(perfMaxMs, workMs);
        if (perfLogSec_ > 0) {
            const double perfSec = std::chrono::duration<double>(workEnd - perfT0).count();
            if (perfSec >= perfLogSec_) {
                const MemInfo mem = readMemInfo();
                const i64 rss = readProcessRssBytes();
                auto gb = [](double bytes) { return bytes < 0 ? -1.0 : bytes / 1073741824.0; };
                const i64 priv = readProcessPrivateBytes();
                log::info("perf: {:.1f} fps, frame work {:.1f} ms avg / {:.1f} max | {} | sprite cache {} MB, "
                          "ui/fx/sprite textures {} MB | rss {:.2f} GB, private {:.2f} GB, "
                          "mem avail {:.2f} GB, swap used {:.2f} GB",
                          perfFrames / perfSec, perfWorkMs / std::max(1, perfFrames), perfMaxMs,
                          render_.statsLine(), CharacterActor::cacheBytes() / 1048576,
                          g_textureClassBytes.load() / 1048576, gb(static_cast<double>(rss)), gb(static_cast<double>(priv)),
                          gb(mem.availKb < 0 ? -1.0 : static_cast<double>(mem.availKb) * 1024.0),
                          gb(mem.swapUsedKb < 0 ? -1.0 : static_cast<double>(mem.swapUsedKb) * 1024.0));
                // what the on-screen counter says, to hold against the lines above and the Task Manager; the CPU by the
                // system's timer ticks (the figure it had before 0.0.973) beside it
                const double cpuSec = readProcessCpuSeconds();
                log::info("counter: {} | cpu by timer ticks {:.1f}% over {:.0f} s", perfOverlayText_,
                          cpuSec >= 0.0 && perfCpuSec0 >= 0.0 ? (cpuSec - perfCpuSec0) / (perfSec * ovCores) * 100.0 : -1.0,
                          perfSec);
                perfCpuSec0 = cpuSec;
                if (!perfIv.empty()) {
                    std::vector<float> sorted = perfIv;
                    std::sort(sorted.begin(), sorted.end());
                    const usize n = sorted.size();
                    const usize late = static_cast<usize>(sorted.end() - std::upper_bound(sorted.begin(), sorted.end(), 25.0f));
                    const usize late50 = static_cast<usize>(sorted.end() - std::upper_bound(sorted.begin(), sorted.end(), 50.0f));
                    const float p99 = sorted[std::min(n - 1, n * 99 / 100)];
                    log::info("smooth: {} frames, {} over 25 ms ({:.1f}%), {} over 50 ms; 1% low {:.0f} fps (99th frame {:.1f} ms), "
                              "median {:.1f} ms",
                              n, late, 100.0 * static_cast<double>(late) / static_cast<double>(n), late50,
                              p99 > 0.0f ? 1000.0 / p99 : 0.0, p99, sorted[n / 2]);
                    perfIv.clear();
                }
                if (upscale::available() && (upscale::Service::get().enabled() || upscale::Service::get().broken()))
                    log::info("{}", upscale::Service::get().statusLine());
                perfT0 = workEnd;
                perfFrames = 0;
                perfWorkMs = perfMaxMs = 0.0;
            }
        }

        // FPS-lock (#104): with vsync off (or a strict cap), sleep to hold the target frame time. A
        // minimized window is held at 10 fps (game logic and the network keep running) so it stops
        // taking a core from whatever the player switched to - or from the game server on the same box.
        const int fpsCap = input_.minimized ? (fpsLimit_ > 0 ? std::min(fpsLimit_, 10) : 10) : g_gpuTest.on ? 0 : fpsLimit_;
        const i64 pause = pacer.wait(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                         std::chrono::steady_clock::now().time_since_epoch()).count(),
                                     fpsCap > 0 ? 1000000000ll / fpsCap : 0);
        if (pause > 0) Platform::sleepNs(pause);
    }
    log::info("exiting");

#if !defined(CLIENT_CONSOLE)
    {   // the main loop ended normally (menu Exit / window close / OS quit): the Auto renderer of this run did
        // not crash. Removed before the teardown, so a driver hiccup while shutting down is not held against it.
        std::error_code ec;
        std::filesystem::remove(gameCfgPath().parent_path() / "render_session.txt", ec);
    }
#endif
    // Deterministic teardown: scenes (textures) -> sprites/font -> device -> platform.
    scenes_.clear(*this);
    upscaletex::setEnabled(false);  // a result still going up holds a texture
    upscale::waitFeeds();  // the freed maps' texture readers: none outlives the archives
    upscale::Service::get().shutdown();  // the lazy x2's thread and its Vulkan device, while ncnn is alive
    if (vfs_.warmCache()) warm_.stop();  // the last write of cache/warm/
    shared_tex::evictAllFree();          // unused map textures kept by the warm cache, while bgfx is alive
    CharacterActor::clearSharedCache();  // free the shared sprite-frame textures while bgfx is alive
    sprites_.shutdown();
    font_.shutdown();
    uiSkin_.destroy();
    render_.shutdown();
    // Audio before SDL_Quit: SDL_Quit frees every audio stream, and ~Audio (after run() returns) then destroyed
    // the BGM / ambient streams again -> null deref in SDL_DestroyAudioQueue on exit (S.'s Alt+F4 dump 17.12).
    audio_.shutdown();
    platform_.shutdown();
    net::Socket::globalShutdown();
    return 0;
}

// ---- Global game config (settings/game.cfg): sound volumes (#104) --------------------------
namespace {
std::filesystem::path gameCfgPath() {
#if defined(__ANDROID__)
    // base_dir() is "./" on Android (cwd "/" is read-only), so every config write failed silently and
    // NOTHING persisted (sound volumes, video, language, ...). Store config in the app's writable
    // storage -- the same pref_dir the patcher downloads GRFs into. (S.: "настройки звука не
    // сохраняются, наверное это относится ко всем кфг файлам".)
    std::string root = fs::data_dir();
    if (!root.empty() && (root.back() == '/' || root.back() == '\\')) root.pop_back();
    return std::filesystem::path(root) / "settings" / "game.cfg";
#else
    // data_dir() == base_dir() on a writable/loose-exe build (unchanged), but a per-user writable dir
    // under a read-only MSIX install, so settings actually persist there (S. 2026-07-24).
    return std::filesystem::path(fs::data_dir()) / "settings" / "game.cfg";
#endif
}
}  // namespace

void Application::applyVolumes() {
    audio_.setMasterVolume(masterVol_);
    audio_.setBgmVolume(bgmVol_);
    audio_.setSfxVolume(sfxVol_);
}

void Application::mountGameData() {
    // Build the VFS like the original client: the loose data/ folder has top priority, then the
    // GRFs listed in data.ini (in order). Safe to call again after clear() to remount.
    vfs_.mountDir(dataDir_ + "/data");  // loose overrides win
    vfs_.mountDir(dataDir_);  // client root: loose BGM/ (mp3), System/, etc. live beside data/ (#103)
    // ALL game content lives in ONE content/ folder now (S. 2026-07-28: "весь загружаемый контент
    // патчером в папку content для всех платформ"). The patcher writes EVERY pack (root/ + quality +
    // event packs) AND data.ini there as flat files; a bundled platform bakes the same folder next to
    // the binary. Mount each content dir: data.ini gives the pack LOAD ORDER (index 0 = highest priority;
    // the VFS is first-mounted-wins), then any OTHER .zip/.grf in the folder (a drop-in pack not listed
    // in data.ini, sorted), then a loose data/ override. GRO.grf keeps its content-source tag
    // for the source switcher; everything else is OUR (Uaro) content. contentCacheDir() (the patcher's
    // writable target — desktop <pref>/content, console the SDK cache) is mounted first (higher priority),
    // then base_dir()/content (read-only baked content next to the binary on bundled Steam/Switch/PS/Xbox).
    namespace stdfs = std::filesystem;
    std::error_code ec;
    std::vector<std::string> contentDirs;
    if (const std::string cc = consoleServices().contentCacheDir(); !cc.empty())
        contentDirs.push_back(cc);
    if (const std::string bd = fs::base_dir(); !bd.empty()) {
        const std::string bc = bd + "/content";
        // Same FOLDER test, not a string compare: on S.'s Windows client the cache dir "C:\RO_GRF\content"
        // and base_dir()+"/content" = "C:\RO_GRF\/content" are one folder, which a std::find on the strings
        // missed -> the whole content folder was mounted twice (2026-11-17 log).
        if (std::none_of(contentDirs.begin(), contentDirs.end(),
                         [&](const std::string& d) { return Vfs::sameFile(d, bc); }))
            contentDirs.push_back(bc);
    }
    auto contentTag = [](const std::string& path) {
        const auto slash = path.find_last_of("/\\");
        const std::string base = slash == std::string::npos ? path : path.substr(slash + 1);
        if (base == "GRO.grf") return ContentSource::Gro;   // official content-source (switcher tag)
        return ContentSource::Uaro;                          // our content
    };
    for (const std::string& cd : contentDirs) {
        if (!stdfs::exists(cd, ec)) continue;
        int mounted = 0;
        // addons.zip = our language texts (english/, german/, ...; S. 23.12): over every other pack,
        // listed in data.ini or not, else data.grf's own data/english/ would win.
        if (stdfs::exists(cd + "/addons.zip", ec) && vfs_.mountZip(cd + "/addons.zip", ContentSource::Uaro)) ++mounted;
        // data.ini = the pack LOAD ORDER (priority); its listed packs mount first, from THIS content dir.
        if (auto ini = fs::read_file(cd + "/data.ini"))
            mounted += vfs_.mountDataIni(std::string(ini->begin(), ini->end()), cd);
        // Any other .zip/.grf in the folder (a drop-in event pack not in data.ini). A pack data.ini already
        // mounted with the same source tag is skipped: remounting it changed nothing (the VFS is first-wins)
        // but rebuilt its whole index -- sprite.zip's 1.47M entries, 4x with the doubled folder above (S.'s
        // log: 44 mounts of 11 packs). data.ini mounts with the UaRO tag, so a listed GRO.grf
        // still mounts again here under its own tag for the content-source switcher, as before.
        std::vector<std::string> packs;  // deterministic order (a.zip before b.zip)
        for (auto it = stdfs::directory_iterator(cd, ec); !ec && it != stdfs::directory_iterator();
             it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            const std::string ext = it->path().extension().string();
            if (ext == ".zip" || ext == ".grf") packs.push_back(it->path().string());
        }
        std::sort(packs.begin(), packs.end());
        for (const std::string& p : packs) {
            if (vfs_.isMounted(p, contentTag(p))) continue;
            const bool grf = p.size() >= 4 && p.compare(p.size() - 4, 4, ".grf") == 0;
            if (grf ? vfs_.mountGrf(p, contentTag(p)) : vfs_.mountZip(p, contentTag(p))) ++mounted;
        }
        if (stdfs::exists(cd + "/data", ec)) { vfs_.mountDir(cd + "/data"); ++mounted; }  // loose override
        if (mounted) log::info("data: {} content pack(s) mounted from '{}'", mounted, cd);
    }
    contentDirs_ = contentDirs;
    if (configLoaded_) applyDyeGuide();  // the first mount runs before loadConfig(), which applies it then
    {
        // the pack of original textures (patcher kOrigTexturesDest): alpha for the packs' opaque effect .webp
        std::string orig;
        for (const std::string& cd : contentDirs_)
            if (stdfs::exists(cd + "/" + kOrigTexturesDest, ec)) { orig = cd + "/" + kOrigTexturesDest; break; }
        if (orig != origTexturesApplied_) {
            origTexturesApplied_ = orig;
            setOriginalTextures(orig);
        }
    }
    for (usize c = 0; c < kContentCategories; ++c)
        vfs_.setContentMode(static_cast<ContentCategory>(c), contentModes_[c]);
    if (vfs_.warmCache()) warm_.bind(vfs_.mountIds());  // other packs than the hints were made with -> they go
    // Say plainly whether .webp overrides can be decoded at all -- a content maker's .webp only loads
    // when libwebp is compiled in; otherwise readPreferPng skips .webp and falls back to bmp/png (S.:
    // "почему webp не грузится из data?"). This one line in the runtime log answers it definitively.
    log::info("image: webp decoder {} (.webp overrides {})",
              Webp::supported() ? "COMPILED" : "ABSENT",
              Webp::supported() ? "honoured" : "IGNORED -> falls back to .png/.bmp");
}

void Application::reloadExternalData() {
    // After the patcher fetches fresh files (a new GRF, an updated data.ini, loose overrides), the
    // already-mounted VFS still indexes the old archives. Drop every mount and rebuild from disk,
    // then reload the cached tables that were read at startup so the login screen and in-game UI
    // see the new content without a restart (S.: "перезагрузка всех внешних файлов").
    upscale::waitFeeds();  // none reads the archives closed now
    vfs_.clear();
    // the patcher may have replaced texture.orig / the dye guide under the same name: open them again
    origTexturesApplied_.clear();
    dyeGuideDone_ = false;
    mountGameData();
    reloadClientInfo();
    uiSkin_.init(vfs_);
    itemDb_.load(vfs_, language_);
    grfData_.load([this](const std::string& vpath) { return vfs_.read(vpath); });
    loadExeClassTables(vfs_);
    log::info("patcher: remounted VFS ({} GRF, {} ZIP, {} dir) + reloaded clientinfo/skin/itemdb",
              vfs_.grfCount(), vfs_.zipCount(), vfs_.dirCount());
}

extern const std::string& embedded_clientinfo();  // baked-in default (EmbeddedClientInfo.cpp)

bool Application::reloadClientInfo() {
    if (auto xml = vfs_.read("data/sclientinfo.xml")) {
        clientInfo_ = net::parseClientInfo(std::string(xml->begin(), xml->end()));
    } else if (auto xml2 = vfs_.read("sclientinfo.xml")) {
        clientInfo_ = net::parseClientInfo(std::string(xml2->begin(), xml2->end()));
    } else {
        // No external file (bare exe): use the server list baked into the binary (S.).
        clientInfo_ = net::parseClientInfo(embedded_clientinfo());
    }
    if (!clientInfo_.connections.empty())
        log::info("clientinfo: {} server connection(s) loaded", clientInfo_.connections.size());
    return !clientInfo_.connections.empty();
}

// 2k/4k sprites are WebP (no palette indices): the patcher keeps the 1k pack beside them as the dye guide
// (kDyeGuideDest, not a .zip so the content mount never mounts it); hair/clothes dyes read the indices from
// its .spr. 1k sprites dye through their own .spr -> no guide. Called on every content mount AND after the
// config is read: the first mount runs before settings/game.cfg is parsed, so sprquality was still empty
// there and a 2k client never got its guide (S. 2026-11-23: no stylist colour changed anything on 2k).
void Application::applyDyeGuide(bool detect) {
    namespace stdfs = std::filesystem;
    std::error_code ec;
    std::string guideFile;
    for (const std::string& cd : contentDirs_)
        if (stdfs::exists(cd + "/" + kDyeGuideDest, ec)) { guideFile = cd + "/" + kDyeGuideDest; break; }
    // The client sets the sprite quality itself from the pack it actually has (S. 2026-11-23: "пусть клиент сам
    // ставит нужные параметры"): the novice body is a .spr in a 1k pack, WebP frames in the 2k one (there is no
    // 4k sprite pack).
    // Not when the player has just picked a quality in the settings: that choice is what the patcher fetches.
    // Only while the player never picked one: a hand-set quality stays (S. 19.12 «если вручную ставишь, то они
    // сбиваться не должны» -- the 1k pack on disk turned a chosen 2k back into 1k on every start).
    if (detect && spriteQuality_.empty()) {
        const std::string nov = "data/sprite/\xc0\xce\xb0\xa3\xc1\xb7/\xb8\xf6\xc5\xeb/\xb3\xb2/"
                                "\xc3\xca\xba\xb8\xc0\xda_\xb3\xb2";  // 인간족/몸통/남/초보자_남
        std::string onDisk;
        // WebP first: a mounted GRO.grf also has the classic .spr, which would read as a 1k pack
        if (vfs_.readQuiet(nov + ".png.d/0.webp")) {
            onDisk = "2k";  // the HD (WebP) pack; there is no 4k sprite pack (S. 2026-11-23)
        } else if (vfs_.readQuiet(nov + ".spr")) {
            onDisk = "1k";
        }
        if (!onDisk.empty() && onDisk != spriteQuality_) {
            log::info("content: the sprite pack on disk is {} (the setting said '{}') -> sprite quality {}", onDisk,
                      spriteQuality_, onDisk);
            spriteQuality_ = onDisk;
            saveConfig();
        }
    }
    std::string guide;
    if (spriteQuality_ == "2k" || spriteQuality_ == "4k") guide = guideFile;
    if (guide == dyeGuideApplied_ && dyeGuideDone_) return;
    dyeGuideApplied_ = guide;
    dyeGuideDone_ = true;
    if (guide.empty())
        log::info("dye: sprite quality '{}'{}", spriteQuality_,
                  (spriteQuality_ == "2k" || spriteQuality_ == "4k")
                      ? std::string(" but no dye guide (content/") + kDyeGuideDest + ") -- hair/clothes dyes cannot show"
                      : std::string(" -> dyes from the sprites' own .spr palettes"));
    CharacterActor::setDyeGuide(guide);
}

void Application::applyLowSpecQualityDefault() {
    if (!kPcMacDefaults || qualityPinned_ || lowSpecQualityDone_) return;
    int w = 0, h = 0;
#if !defined(CLIENT_CONSOLE)
    sysinfo::windowDisplayPixels(platform_.window().sdlWindow(), w, h);
#endif
    const bgfx::Stats* st = bgfx::getStats();
    const double vramMb = st && st->gpuMemoryMax > 0 ? static_cast<double>(st->gpuMemoryMax) / 1048576.0 : 0.0;
    const bool smallScreen = w > 0 && h > 0 && (std::max(w, h) < 1920 || std::min(w, h) < 1080);
    const bool smallGpu = vramMb > 0.0 && vramMb < 1024.0;
    if (!smallScreen && !smallGpu) return;
    lowSpecQualityDone_ = true;
    log::info("content: screen {}x{}, video memory {} MB{} -> textures and sprites 1k (under Full HD or 1 GB)", w, h,
              static_cast<int>(vramMb), vramMb > 0.0 ? "" : " (not reported)");
    if (textureQuality_ == "1k" && spriteQuality_ == "1k") return;
    textureQuality_ = "1k";
    spriteQuality_ = "1k";
    saveConfig();
    applyDyeGuide(false);
    applyUpscale();
}

void Application::applyLowSpecPrefetchDefault() {
    applyLowSpecQualityDefault();  // the video memory is known by now (S. 21.12)
    if (lowSpecChecked_) return;
    lowSpecChecked_ = true;
    const MemInfo mi = readMemInfo();
    const bgfx::Stats* st = bgfx::getStats();
    const double ramMb = mi.totalKb > 0 ? static_cast<double>(mi.totalKb) / 1024.0 : 0.0;
    const double vramMb = st && st->gpuMemoryMax > 0 ? static_cast<double>(st->gpuMemoryMax) / 1048576.0 : 0.0;
    const bool weak = (ramMb > 0.0 && ramMb < 4096.0) || (vramMb > 0.0 && vramMb < 1536.0);
    if (weak) {  // the auto surface depth / gloss: off there
        if (surfDepth_ < 0) g_surfaceDepth = false;
        if (surfGloss_ < 0) g_surfaceGloss = false;
        if (rockyCliffs_ < 0) g_rockyCliffs = false;
        if (carvedWalls_ < 0) g_carvedWalls = false;
        if (aniso_ < 0) g_anisotropic = false;
        if (wallLamps_ < 0) g_wallLamps = false;
        if (nightWindows_ < 0) g_nightWindows = false;
        if (sunRim_ < 0) g_sunRim = false;
    }
    log::info("settings: surface depth {}, gloss {}, rocky cliffs {}, carved walls {}, anisotropic {}", g_surfaceDepth ? "on" : "off",
              g_surfaceGloss ? "on" : "off", g_rockyCliffs ? "on" : "off", g_carvedWalls ? "on" : "off",
              g_anisotropic ? "on" : "off");
    log::info("settings: sun shadows {}, lamps on walls {}, windows at night {}, sun edge {}, haze {}, blur far off {}",
              sunShadows_ < 0 ? "auto" : sunShadows_ ? "on" : "off", g_wallLamps ? "on" : "off", g_nightWindows ? "on" : "off",
              g_sunRim ? "on" : "off", g_farHaze ? "on" : "off", g_farBlur ? "on" : "off");
    if (!kWarpPrefetchPlatform || warpPrefetchUser_) return;
    // only ever turned off here: a player who switched it off before Settings marked his choice keeps it off
    const bool was = warpPrefetch_;
    if (weak) warpPrefetch_ = false;
    log::info("settings: neighbour maps' loading {}{} (RAM {} MB, video memory {} MB{}; off by default under 4096 / 1536)",
              warpPrefetch_ ? "on" : "off", weak ? " -- a weak PC" : "", static_cast<int>(ramMb),
              static_cast<int>(vramMb), vramMb > 0.0 ? "" : " -- not reported");
    if (was != warpPrefetch_) saveConfig();
}

void Application::loadConfig() {
    bool langInCfg = false;      // did the file pin a language? if not, auto-detect from the OS locale
    bool gamemodeInCfg = false;  // did the file pin a control mode? if not, auto-pick (touch on Android)
    [[maybe_unused]] int mobilePerfSeen = 0;  // saved since Android's defaults are 25 fps and Performance
    [[maybe_unused]] bool mobileFxSeen = false;  // saved since the phones' relief and effects went off by default
    bool fpslimitInCfg = false;  // did the file pin an fps cap? if not, a lower default on Android
    // Конфиг собирается СЛИЯНИЕМ, по-ключу (S. 2026-09-10: "брать из контента, если НЕТ определения
    // в settings/game.cfg"). БАЗА — game.cfg, упакованный в контент (VFS data/game.cfg: внутри пака-zip
    // или loose content/data/); он задаёт дефолты (в т.ч. sprquality). ПОВЕРХ накладывается
    // пользовательский settings/game.cfg: его ключи перетирают контентные (парсится ПОСЛЕДНИМ, а в
    // разборе ниже последнее значение ключа выигрывает). Так ключ, которого нет в settings (sprquality),
    // всё равно берётся из контента — а не игнорируется, если settings существует, но ключа в нём нет.
    std::string contentCfg;
    if (auto blob = vfs_.readQuiet("data/game.cfg"); blob && !blob->empty())
        contentCfg.assign(blob->begin(), blob->end());

    std::string userCfg;
#if defined(CLIENT_CONSOLE)
    // Consoles keep user data in the OS save container, not loose files -- read the blob
    // through the ConsoleServices API and parse it the same way. (console-port-prep)
    std::vector<u8> cfgBlob;
    if (consoleServices().saveRead("settings/game.cfg", cfgBlob))
        userCfg.assign(cfgBlob.begin(), cfgBlob.end());
#else
    if (std::ifstream f(gameCfgPath()); f) {
        std::stringstream ss;
        ss << f.rdbuf();
        userCfg = ss.str();
    }
#endif

    qualityPinned_ = userCfg.find("texquality") != std::string::npos || userCfg.find("sprquality") != std::string::npos;
    std::string cfgText = contentCfg;
    if (!userCfg.empty()) {           // пользовательские ключи идут ПОСЛЕ контентных -> перетирают их
        cfgText += '\n';
        cfgText += userCfg;
    }
    std::istringstream in(cfgText);
    if (in) {
        std::string key;
        while (in >> key) {
            // language / login carry a (single-token) string value; everything else is numeric.
            if (key == "language") {
                std::string val;
                if (in >> val && !val.empty()) {
                    // Migrate the old name-based values to ISO codes (texts/<code>.cfg).
                    if (val == "English") val = "en";
                    else if (val == "Russian") val = "ru";
                    language_ = val;
                    langInCfg = true;
                }
                continue;
            }
            if (key == "bproxyip" || key == "bproxylogin" || key == "bproxypass") {
                std::string val;
                if (in >> val && !val.empty())
                    (key == "bproxyip" ? bproxySettings_.ip : key == "bproxylogin" ? bproxySettings_.login
                                                                                   : bproxySettings_.password) = val;
                continue;
            }
            if (key == "login") {
                std::string val;
                if (in >> val && !val.empty()) lastLogin_ = val;
                continue;
            }
            if (key == "texquality" || key == "sprquality") {  // "1k"/"2k"/"4k" content quality (#71)
                std::string val;
                if (in >> val) {
                    // Must include 2k -- the quality button cycles 1k->2k->4k, so dropping 2k here made a
                    // 2k choice silently revert to the 1k default on the next launch (S. 2026-08-06:
                    // "меняю качество - выхожу - захожу и всё равно 1k").
                    if (val != "1k" && val != "2k" && val != "4k") val.clear();  // legacy/garbage -> platform default
                    if (key == "sprquality" && val == "4k") val = "2k";  // no 4k sprite pack (S. 2026-11-23)
                    if (key == "texquality" && val == "2k") val = "1k";  // no 2k texture pack (S. 2026-12-16)
                    (key == "texquality" ? textureQuality_ : spriteQuality_) = val;
                }
                continue;
            }
            float v = 0.0f;
            if (!(in >> v)) break;
            if (key == "master") masterVol_ = std::clamp(v, 0.0f, 1.0f);
            else if (key == "langask") langAsk_ = (v != 0.0f);
            else if (key == "bgm") bgmVol_ = std::clamp(v, 0.0f, 1.0f);
            else if (key == "sfx") sfxVol_ = std::clamp(v, 0.0f, 1.0f);
            else if (key == "fullscreen") fullscreen_ = (v != 0.0f);
            else if (key == "vsync") vsyncOn_ = (v != 0.0f);
            else if (key == "refresh") refreshHz_ = std::clamp(static_cast<int>(v), 0, 1000);
            else if (key == "latency") {
                frameLatency_ = std::clamp(static_cast<int>(v), 0, 3);
                render_.setFrameLatency(frameLatency_);
            }
            else if (key == "fpslimit") { fpsLimit_ = std::clamp(static_cast<int>(v), 0, 240); fpslimitInCfg = true; }
            else if (key == "mobileperf") mobilePerfSeen = static_cast<int>(v);
            else if (key == "mobilefx") mobileFxSeen = true;
            else if (key == "worldfilter") worldFilter_ = std::clamp(static_cast<int>(v), 0, 2);
            else if (key == "objfilter") objFilter_ = std::clamp(static_cast<int>(v), 0, 2);
            else if (key == "gamemode") { gameMode_ = std::clamp(static_cast<int>(v), 0, 2); gamemodeInCfg = true; }
            else if (key == "cameralock") cameraLock_ = (v != 0.0f);
            else if (key == "cameralockuser") cameraLockUser_ = (v != 0.0f);
            else if (key == "controlmode") controlUser_ = std::clamp(static_cast<int>(std::lround(v)), -1, 1);
            else if (key == "brightness") brightness_ = std::clamp(v, 0.0f, 1.0f);
            else if (key == "contrast") contrast_ = std::clamp(v, 0.0f, 1.0f);
            else if (key == "hdr") hdr_ = (v != 0.0f);
            else if (key == "godray")  // volumetric light mode 0/1/2 (back-compat: old bool 1 -> glow) (#117)
                godrayMode_ = v < 0.5f ? 0 : (v > 2.5f ? 2 : static_cast<int>(v + 0.5f));
            else if (key == "fsr") { fsr_ = std::clamp(v, 0.5f, 2.0f); }  // <1 upscale, >1 SSAA (#111)
            else if (key == "bloom") bloom_ = (v != 0.0f) ? 1 : 0;  // soft glow (#bloom)
            else if (key == "ao") ao_ = (v != 0.0f) ? 1 : 0;        // ambient occlusion (#ao)
            else if (key == "carvedwalls") carvedWalls_ = (v != 0.0f) ? 1 : 0;
            else if (key == "autoscale") autoScale_ = v != 0.0f;
            else if (key == "sunshadows") sunShadows_ = v < 0.0f ? -1 : (v != 0.0f) ? 1 : 0;
            else if (key == "walllamps") wallLamps_ = (v != 0.0f) ? 1 : 0;
            else if (key == "nightwindows") nightWindows_ = (v != 0.0f) ? 1 : 0;
            else if (key == "sunrim") sunRim_ = (v != 0.0f) ? 1 : 0;
            else if (key == "farhaze") farHaze_ = (v != 0.0f) ? 1 : 0;
            else if (key == "farblur") farBlur_ = (v != 0.0f) ? 1 : 0;
            else if (key == "anisotropic") aniso_ = (v != 0.0f) ? 1 : 0;
            else if (key == "rockycliffs") rockyCliffs_ = (v != 0.0f) ? 1 : 0;
            else if (key == "surfdepth") surfDepth_ = (v != 0.0f) ? 1 : 0;
            else if (key == "surfgloss") surfGloss_ = (v != 0.0f) ? 1 : 0;
            else if (key == "normals")  // Normals toggle: 0 off, 1/1.5/2 relief scale (#107+)
                normalsMode_ = v < 0.5f ? 0.0f : (v < 1.25f ? 1.0f : (v < 1.75f ? 1.5f : 2.0f));
            // a new chain: MSVC allows 128 nested blocks (C1061), and each "else if" is one; keys do not repeat
            if (key == "waterreflect")  // water reflections: 0 off / 1 light / 2 ssr / 3 planar (#water)
                waterReflect_ = std::clamp(static_cast<int>(v + 0.5f), 0, 3);
            else if (key == "grass") grassEnabled_ = (v != 0.0f) ? 1 : 0;  // ground grass on/off (#grass)
            else if (key == "chardye") charDye_ = (v != 0.0f) ? 1 : 0;  // character dyes on/off
            else if (key == "grasswind") grassWind_ = (v != 0.0f) ? 1 : 0;  // grass wind sway on/off (#grasswind)
            else if (key == "grassflowers") grassFlowers_ = (v != 0.0f) ? 1 : 0;  // grass flowers on/off (#grassflowers)
            else if (key == "fxweather") fxWeather_ = (v != 0.0f) ? 1 : 0;      // ambient: weather fall
            else if (key == "fxfireflies") fxFireflies_ = (v != 0.0f) ? 1 : 0;  // ambient: fireflies
            else if (key == "fxsmoke") fxSmoke_ = (v != 0.0f) ? 1 : 0;          // ambient: chimney smoke
            else if (key == "fxsparkle") fxSparkle_ = (v != 0.0f) ? 1 : 0;      // ambient: sparkle glints
            else if (key == "fxbutterflies") fxButterflies_ = (v != 0.0f) ? 1 : 0;  // atmospheric life: butterflies
            else if (key == "fxmotes") fxMotes_ = (v != 0.0f) ? 1 : 0;          // atmospheric life: dust motes
            else if (key == "waterripples") waterRipples_ = (v != 0.0f) ? 1 : 0;  // animated water ripple (#waterripples)
            else if (key == "watertrail") fxWaterTrail_ = (v != 0.0f) ? 1 : 0;    // water wake trails (#watertrail)
            else if (key == "xbrupscale") xbr_ = (v != 0.0f) ? 1 : 0;
            else if (key == "lazyupscale") lazyUpscale_ = (v != 0.0f) ? 1 : 0;  // lazy x2 upscale (S. 20.12)
            else if (key == "upscalescale") upscaleScale_ = v >= 8.0f ? 8 : v >= 4.0f ? 4 : 2;  // S. 20.12 / 22.12
            else if (key == "upscaleengine") {  // S. 21.12: read when the engine starts
                upscaleEngine_ = std::clamp(static_cast<int>(v), 0, 2);
                upscale::g_backend.store(upscaleEngine_);
            }
            else if (key == "upscalecachegb") {
                upscaleCacheGb_ = upscale::cacheGbFromConfig(static_cast<int>(v));
            }  // xBR 4x texture upscale (#xbr), default off
            else if (key == "lod") {  // object draw-radius LOD: 0 off / 25 / 40 / 60 / 80 (#lod)
                const int lv = static_cast<int>(v + 0.5f);
                lod_ = (lv >= 70) ? 80 : (lv >= 50) ? 60 : (lv >= 32) ? 40 : (lv >= 12) ? 25 : 0;
            }
            else if (key == "msaa") msaa_ = v >= 3.0f ? 4 : (v >= 1.5f ? 2 : 0);  // backbuffer MSAA samples
            else if (key == "texmaxdim") {  // texture size cap: 0 = full, else 256..4096 (power of two)
                const int px = static_cast<int>(v + 0.5f);
                texMaxDim_ = px <= 0 ? 0 : px <= 256 ? 256 : px <= 512 ? 512 : px <= 1024 ? 1024
                           : px <= 2048 ? 2048 : 4096;
            }
            else if (key == "renderer") renderer_ = std::clamp(static_cast<int>(v + 0.5f), 0, 5);  // graphics backend (next start)
            else if (key == "autobad") autoBad_ = static_cast<int>(v + 0.5f) & 0x3f;  // backends Auto skips (crashed)
            else if (key == "showperf") showPerf_ = (v != 0.0f) ? 1 : 0;  // on-screen fps / RAM / CPU
            else if (key == "hitchms") hitchMs_ = std::clamp(static_cast<int>(v + 0.5f), 0, 10000);  // 0 = off
            else if (key == "perflog") perfLogSec_ = std::clamp(static_cast<int>(v + 0.5f), 0, 600);  // 0 = off
            else if (key == "uiscale") uiScale_ = std::clamp(v, 1.0f, 2.0f);
            else if (key == "uiscaleauto") uiScaleAuto_ = (v != 0.0f);
            else if (key == "padinvlx") padInvertLX_ = (v != 0.0f);  // stick-axis inversion (#102/#115)
            else if (key == "padinvly") padInvertLY_ = (v != 0.0f);
            else if (key == "padinvrx") padInvertRX_ = (v != 0.0f);
            else if (key == "padinvry") padInvertRY_ = (v != 0.0f);
            // a new chain: MSVC allows 128 nested blocks (C1061), and each "else if" is one; keys do not repeat
            if (key == "mouseinvx") mouseInvertX_ = (v != 0.0f);
            else if (key == "mousesmooth") mouseSmooth_ = (v != 0.0f);  // RMB camera-orbit options (ESC>General)
            else if (key == "quickspell") quickSpell_ = (v != 0.0f);    // RMB casts F9 (/q1)
            else if (key == "quickspell2") quickSpell2_ = (v != 0.0f);  // wheel casts F7/F8 (/q2)
            else if (key == "bproxyport") bproxySettings_.port = std::clamp(static_cast<int>(v + 0.5f), 1, 65535);
            else if (key == "novicecard") noviceCard_ = (v != 0.0f);
            else if (key == "redcell") redCell_ = (v != 0.0f);  // red non-walkable cell under the mouse
            else if (key == "partybuffs") partyBuffs_ = (v != 0.0f);  // buff icons in the party list
            else if (key == "skillcursor") skillOnCursor_ = (v != 0.0f);  // skill key casts at the cursor
            else if (key == "footprints") footprints_ = (v != 0.0f);  // footprints on sand
            else if (key == "seamlesswarp") seamlessWarp_ = (v != 0.0f);  // map change w/o loading screen
            else if (key == "warpprefetch") warpPrefetch_ = (v != 0.0f);  // prepare the map behind a near portal
            else if (key == "warpprefetchuser") warpPrefetchUser_ = (v != 0.0f);
            else if (key == "dmgshort") dmgShort_ = (v != 0.0f);
            else if (key == "clock") clock_ = (v != 0.0f);
            else if (key == "mobcasts") mobCasts_ = (v != 0.0f);
            else if (key == "srvring") srvRing_ = (v != 0.0f);
            else if (key == "smoothcam") smoothCam_ = (v != 0.0f);
            else if (key == "camerafade") g_cameraFade = (v != 0.0f);  // models in front of the camera fade
            else if (key == "partymarks") partyMarks_ = (v != 0.0f);
            else if (key == "tabnotothers") tabNotOthers_ = (v != 0.0f);
            else if (key == "tabskipplants") tabSkipPlants_ = (v != 0.0f);
            else if (key == "tabskippassive") tabSkipPassive_ = (v != 0.0f);
            else if (key == "heallowest") healLowest_ = (v != 0.0f);
            else if (key == "allnames") allNames_ = static_cast<u8>(std::clamp(static_cast<int>(v + 0.5f), 0, 15));
            else if (key == "overbars") overBars_ = static_cast<u8>(std::clamp(static_cast<int>(v + 0.5f), 0, 31));
            else if (key == "cardextras") cardExtras_ = static_cast<u8>(std::clamp(static_cast<int>(v + 0.5f), 0, 3));
            else if (key == "partyframes") partyFrames_ = (v != 0.0f);
            else if (key == "equipcmp") equipCmp_ = (v != 0.0f);
            else if (key == "expnumbers") expNumbers_ = (v != 0.0f);
            else if (key == "texcompress") texCompress_ = (v != 0.0f);
            else if (key == "maxram") maxRamPct_ = v <= 27.0f ? 20 : v <= 40.0f ? 35 : v <= 70.0f ? 65 : 95;
            else if (key == "maxvram") maxVramPct_ = v <= 27.0f ? 20 : v <= 40.0f ? 35 : v <= 70.0f ? 65 : 95;
            else if (key == "nextafterkill") nextAfterKill_ = (v != 0.0f);
            else if (key == "tabmvpfirst") tabMvpFirst_ = (v != 0.0f);
            // a new chain: MSVC allows 128 nested blocks (C1061), and each "else if" is one; keys do not repeat
            if (key == "dmgnomiss") dmgNoMiss_ = (v != 0.0f);
            else if (key == "dmgalpha") dmgAlpha_ = std::clamp(static_cast<int>(v + 0.5f), 30, 100);
            else if (key == "dmgmotion") dmgMotion_ = std::clamp(static_cast<int>(v + 0.5f), 0, 3);
            else if (key == "dmgstyle") dmgStyle_ = std::clamp(static_cast<int>(v + 0.5f), 0, 2);  // damage numbers
            else if (key == "mouseinvy") mouseInvertY_ = (v != 0.0f);
            else if (key == "mouselocky") mouseLockY_ = (v != 0.0f);
            else if (key == "animinterp") animInterp_ = (v != 0.0f);  // sprite frame interpolation (S.)
            else if (key == "fxinterp") fxInterp_ = (v != 0.0f);
            else if (key == "padswapts") padSwapTurnStrafe_ = (v != 0.0f);  // swap turn/strafe (S.)
            else if (key == "padrotsens") padRotateSens_ = std::clamp(static_cast<int>(v + 0.5f), 1, 10);
            else if (key == "rumbdmg") rumbleDamage_ = (v != 0.0f);   // gamepad haptics per-event (S.)
            else if (key == "rumbkill") rumbleKill_ = (v != 0.0f);
            else if (key == "rumblvl") rumbleLevel_ = (v != 0.0f);
            else if (key == "rumbmenu") rumbleMenu_ = (v != 0.0f);
            else if (key == "rumbdeath") rumbleDeath_ = (v != 0.0f);
            else if (key == "rumbcrit") rumbleCrit_ = (v != 0.0f);
            else if (key.rfind("content_", 0) == 0) {
                // Per-category content source: content_<name> 0/1 = GRO/UaRO (a 2 = the removed
                // ROeM source reads as UaRO). Unknown names are ignored (forward compat).
                for (usize c = 0; c < kContentCategories; ++c)
                    if (key.compare(8, std::string::npos,
                                    contentCategoryName(static_cast<ContentCategory>(c))) == 0)
                        contentModes_[c] = static_cast<ContentSource>(
                            std::clamp(static_cast<int>(v), 0, 1));
            }
        }
    }
    // First run (no language pinned in settings/game.cfg): auto-pick from the OS UI language, so a
    // Russian Windows starts in Russian without the user touching Settings (S.). The chosen code is
    // persisted on the next saveConfig, so this only runs once; the Settings menu still overrides it.
    if (!langInCfg) {
        const std::string loc = fs::system_locale(), sys = uiLanguageFor(loc);  // "" = no translation: English stays
        if (!sys.empty()) language_ = sys;
        log::info("i18n: no saved language, OS locale '{}' -> '{}'", loc, language_);
    }
#if defined(__ANDROID__)
    // First run (no gamemode saved): default to Touch on Android -- it's always a touchscreen, so the
    // on-screen controls + soft keyboard come up without visiting Settings. Deterministic (don't wait
    // for SDL's lazy touch-device registration). Persisted on next saveConfig; Settings still overrides.
    // (S.: "на андроиде должен включаться режим тачскрина автоматом, а оно не определило тачскрин".)
    if (!gamemodeInCfg) {
        gameMode_ = 1;
        log::info("input: first run on Android -> defaulting to Touch mode");
    }
    // Android: 25 fps and the 3D scene at the "Performance" render scale (S. 29.12: a Mi A2 Lite waited for its GPU
    // ~40 ms a frame at 2025x979); the UI stays at the screen's size. An older file has the old defaults, 30 fps and a
    // scale that was not applied: both go over once, another fps cap picked by the player stays, and so does whatever
    // is picked from now on (the file then has the mobileperf key).
    // 1 = saved by 0.0.1018-1019, where the scale always fell back to Off: once more, the scale only.
    if (mobilePerfSeen < 2) {
        fsr_ = 0.5f;
        if (!fpslimitInCfg || (mobilePerfSeen == 0 && fpsLimit_ == 30)) fpsLimit_ = 25;
        log::info("video: Android defaults -> render scale {}, fps cap {}", fsr_, fpsLimit_);
    }
#endif
#if defined(__ANDROID__) || (defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
    // The relief and every ambient effect off on a phone (S. 29.12: «на андроиде нормали и все спецэффекты нужно
    // выключить», iOS the same). An older file has them saved as on, by default and not by choice: off once there
    // too; switched on again in Settings they stay on (the file then has the mobilefx key).
    if (!mobileFxSeen) {
        normalsMode_ = 0.0f;
        surfDepth_ = surfGloss_ = carvedWalls_ = rockyCliffs_ = 0;
        hdr_ = false;
        bloom_ = ao_ = godrayMode_ = 0;
        waterReflect_ = waterRipples_ = fxWaterTrail_ = 0;
        grassEnabled_ = 0;
        fxWeather_ = fxFireflies_ = fxSmoke_ = fxSparkle_ = fxButterflies_ = fxMotes_ = 0;
        footprints_ = false;
        log::info("video: a phone / tablet -> normals, glow, water effects, grass, ambient effects and footprints off");
    }
#endif
    // Switch under L4T and other ARM64 Linux boards (S. 2026-11-19): 4 slow cores and ~4 GB of memory
    // shared by the OS, the GPU and often a co-hosted game server, but the build is plain desktop Linux,
    // so it used to get the desktop defaults (no LOD, planar water, grass, relief, bloom, every ambient
    // effect, MSAA x4, full-size textures). Fill in the light profile for every key the PLAYER hasn't
    // saved in settings/game.cfg; saved choices are never touched (delete game.cfg to get the profile).
    if constexpr (kArmLinuxProfile) {
        std::unordered_set<std::string> userKeys;
        std::istringstream us(userCfg);
        for (std::string line; std::getline(us, line);) {
            std::istringstream ls(line);
            std::string k;
            if (ls >> k) userKeys.insert(k);
        }
        auto unset = [&userKeys](const char* k) { return userKeys.count(k) == 0; };
        if (unset("lod")) lod_ = 25;
        if (unset("waterreflect")) waterReflect_ = 0;
        if (unset("grass")) grassEnabled_ = 0;
        if (unset("chardye")) charDye_ = 0;
        if (unset("normals")) normalsMode_ = 0.0f;
        if (unset("bloom")) bloom_ = 0;
        if (unset("fxsmoke")) fxSmoke_ = 0;
        if (unset("fxmotes")) fxMotes_ = 0;
        if (unset("fxbutterflies")) fxButterflies_ = 0;
        if (unset("fxweather")) fxWeather_ = 0;
        if (unset("msaa")) msaa_ = 0;
        if (unset("texmaxdim")) texMaxDim_ = 512;
        g_spriteTexBudget = 1024;
        log::info("video: ARM64 Linux (Switch/L4T) profile for unsaved keys -> lod {}, water reflect {}, grass {}, "
                  "normals {}, bloom {}, smoke/motes/butterflies/weather {}/{}/{}/{}, MSAA {}, textures <= {}",
                  lod_, waterReflect_, grassEnabled_, normalsMode_, bloom_, fxSmoke_, fxMotes_, fxButterflies_,
                  fxWeather_, msaa_, texMaxDim_);
    }
    applyVolumes();
    applyVideo();
    loadLanguage();
    configLoaded_ = true;
    if (rendererAsked_ >= 0 && renderer_ != rendererAsked_) {  // the start-up choice, over game.cfg's old one
        renderer_ = rendererAsked_;
        saveConfig();
    }
    applyDyeGuide();  // sprquality is known only now (the first content mount ran before this)
}

// All UI text tables are baked into the exe (EmbeddedTexts.cpp) so every language works from a bare
// binary; an on-disk texts/<code>.cfg still overrides it (lets a server tweak strings without a rebuild).
extern const char* embedded_text(const std::string& code, std::size_t& size);

void Application::loadLanguage() {
    // the item names / descriptions of the content's own language folder (S. 22.12): reload when it changes
    if (!itemDbRead_ || ItemDb::langFolder(language_) != itemDb_.folder()) {
        const auto t0 = std::chrono::steady_clock::now();
        itemDb_.load(vfs_, language_);
        log::info("ItemDb: read in {:.0f} ms",
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }
    itemDbRead_ = true;
    std::ifstream in(std::filesystem::path(fs::data_dir()) / "texts" / (language_ + ".cfg"));
    if (in) {  // on-disk override wins
        std::stringstream ss;
        ss << in.rdbuf();
        Lang::instance().load(ss.str());
        log::info("i18n: loaded {} strings from texts/{}.cfg (disk)", Lang::instance().count(), language_);
        return;
    }
    std::size_t sz = 0;
    if (const char* emb = embedded_text(language_, sz)) {  // baked-in table
        Lang::instance().load(std::string(emb, sz));
        log::info("i18n: loaded {} strings for '{}' (embedded)", Lang::instance().count(), language_);
        return;
    }
    log::warn("i18n: no table for '{}' on disk or embedded (UI falls back to keys)", language_);
}

std::string Application::languageOffer() const {
    if (!langAsk_) return {};
    const std::string loc = fs::system_locale(), sys = languageToOffer(loc, language_);
    if (!sys.empty()) log::info("i18n: the client is in '{}', the OS locale is '{}' -> asking", language_, loc);
    return sys;
}

std::string Application::languageText(const std::string& code) {
    std::ifstream in(std::filesystem::path(fs::data_dir()) / "texts" / (code + ".cfg"));
    if (in) {
        std::stringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }
    std::size_t sz = 0;
    const char* emb = embedded_text(code, sz);
    return emb ? std::string(emb, sz) : std::string();
}

void Application::answerLanguageOffer(const std::string& code, bool never) {
    if (!code.empty() && code != language_) {
        language_ = code;
        loadLanguage();
    }
    if (never) langAsk_ = false;
    log::info("i18n: answered, the client is in '{}'{}", language_, never ? ", not to be asked again" : "");
    saveConfig();
}

void Application::setGeneral(const std::string& language, int gameMode, bool cameraLock) {
    gameMode_ = std::clamp(gameMode, 0, 2);
    if (cameraLock != cameraLock_) cameraLockUser_ = true;  // a hand-made choice (S. 19.12)
    cameraLock_ = cameraLock;
    if (!language.empty() && language != language_) {
        language_ = language;
        loadLanguage();
    }
}

void Application::setVolumes(float master, float bgm, float sfx) {
    masterVol_ = std::clamp(master, 0.0f, 1.0f);
    bgmVol_ = std::clamp(bgm, 0.0f, 1.0f);
    sfxVol_ = std::clamp(sfx, 0.0f, 1.0f);
    applyVolumes();
}

void Application::setVideo(bool fullscreen, bool vsync, int fpsLimit, int worldFilter, int objFilter) {
    fullscreen_ = fullscreen;
    vsyncOn_ = vsync;
    fpsLimit_ = std::clamp(fpsLimit, 0, 240);
    worldFilter_ = std::clamp(worldFilter, 0, 2);
    objFilter_ = std::clamp(objFilter, 0, 2);
    applyVideo();
    saveConfig();  // persist fullscreen/vsync/fps/filters (S.: "настройки фильтра не сохраняются")
}

void Application::setFrameLatency(int frames) {
    frameLatency_ = std::clamp(frames, 0, 3);
    render_.setFrameLatency(frameLatency_);
    saveConfig();
}

void Application::setRefreshHz(int hz) {
    refreshHz_ = std::clamp(hz, 0, 1000);
    platform_.window().setFullscreen(fullscreen_, refreshHz_);
    saveConfig();
}

std::vector<int> Application::refreshRates() { return platform_.window().refreshRates(); }

void Application::applyTexCompress() {
    const bgfx::Caps* caps = bgfx::getCaps();
    auto has = [&](bgfx::TextureFormat::Enum f) {
        return caps && (caps->formats[f] & BGFX_CAPS_FORMAT_TEXTURE_2D) != 0;
    };
    const bool gpu = has(bgfx::TextureFormat::BC1) && has(bgfx::TextureFormat::BC3);
    g_texCompress = texCompress_ && gpu;
    g_texBc7 = g_texCompress && has(bgfx::TextureFormat::BC7);
    log::info("textures: BC compression {} (setting {}, GPU {}); cut-outs {}", g_texCompress ? "on" : "off",
              texCompress_ ? "on" : "off", gpu ? "takes BC1/BC3" : "has no BC1/BC3", g_texBc7 ? "BC7" : "RGBA8");
}

void Application::applyVideo() {
    applyTexCompress();
    platform_.window().setFullscreen(fullscreen_, refreshHz_);
    render_.setVsync(vsyncOn_);
    render_.setMsaa(msaa_);
    g_texMaxDim = texMaxDim_;
    // Texture filtering: the ground (world) + actor-sprite (objects) draw paths read these globals
    // and override their bgfx sampler per draw (#104).
    g_worldFilterMode = worldFilter_;
    g_objectFilterMode = objFilter_;
}

void Application::saveConfig() const {
    // Serialised into a string first: consoles hand it to the OS save container via ConsoleServices (console-port-prep),
    // the rest write game.cfg; and the keys that changed since the last save go to the log (S. 21.12: a settings A/B
    // test on prt_fild06 left only the water reflections in the log).
    std::ostringstream out;
    out << "master " << masterVol_ << "\n"
        << "bgm " << bgmVol_ << "\n"
        << "sfx " << sfxVol_ << "\n"
        << "fullscreen " << (fullscreen_ ? 1 : 0) << "\n"
        << "vsync " << (vsyncOn_ ? 1 : 0) << "\n"
        << "refresh " << refreshHz_ << "\n"
        << "latency " << frameLatency_ << "\n"
        << "fpslimit " << fpsLimit_ << "\n"
#if defined(__ANDROID__)
        << "mobileperf 2\n"
#endif
#if defined(__ANDROID__) || (defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
        << "mobilefx 1\n"
#endif
        << "worldfilter " << worldFilter_ << "\n"
        << "objfilter " << objFilter_ << "\n"
        << "gamemode " << gameMode_ << "\n"
        << "cameralock " << (cameraLock_ ? 1 : 0) << "\n"
        << "cameralockuser " << (cameraLockUser_ ? 1 : 0) << "\n"
        << "controlmode " << controlUser_ << "\n"
        << "brightness " << brightness_ << "\n"
        << "contrast " << contrast_ << "\n"
        << "hdr " << (hdr_ ? 1 : 0) << "\n"
        << "godray " << godrayMode_ << "\n"
        << "bloom " << bloom_ << "\n"
        << "ao " << ao_ << "\n"
        << "fsr " << fsr_ << "\n"
        << "language " << language_ << "\n";
    if (!langAsk_) out << "langask 0\n";
    if (normalsMode_ >= 0.0f) out << "normals " << normalsMode_ << "\n";  // -1 = auto (unsaved)
    if (carvedWalls_ >= 0) out << "carvedwalls " << carvedWalls_ << "\n";
    if (autoScale_ != kPcMacDefaults) out << "autoscale " << (autoScale_ ? 1 : 0) << "\n";
    if (sunShadows_ >= 0) out << "sunshadows " << sunShadows_ << "\n";
    if (wallLamps_ >= 0) out << "walllamps " << wallLamps_ << "\n";
    if (nightWindows_ >= 0) out << "nightwindows " << nightWindows_ << "\n";
    if (sunRim_ >= 0) out << "sunrim " << sunRim_ << "\n";
    out << "farhaze " << farHaze_ << "\n" << "farblur " << farBlur_ << "\n";
    if (aniso_ >= 0) out << "anisotropic " << aniso_ << "\n";
    if (rockyCliffs_ >= 0) out << "rockycliffs " << rockyCliffs_ << "\n";
    if (surfDepth_ >= 0) out << "surfdepth " << surfDepth_ << "\n";
    if (surfGloss_ >= 0) out << "surfgloss " << surfGloss_ << "\n";
    if (waterReflect_ >= 0) out << "waterreflect " << waterReflect_ << "\n";  // -1 = auto (unsaved) (#water)
    if (charDye_ >= 0) out << "chardye " << charDye_ << "\n";                // character dyes (-1 = unsaved)
    if (grassEnabled_ >= 0) out << "grass " << grassEnabled_ << "\n";          // -1 = auto (unsaved) (#grass)
    out << "grasswind " << grassWind_ << "\n";                                 // grass wind sway (#grasswind)
    out << "grassflowers " << grassFlowers_ << "\n";                           // grass flowers (#grassflowers)
    out << "fxweather " << fxWeather_ << "\n";
    out << "fxfireflies " << fxFireflies_ << "\n";
    out << "fxsmoke " << fxSmoke_ << "\n";
    out << "fxsparkle " << fxSparkle_ << "\n";
    out << "fxbutterflies " << fxButterflies_ << "\n";
    out << "fxmotes " << fxMotes_ << "\n";
    out << "waterripples " << waterRipples_ << "\n";
    out << "watertrail " << fxWaterTrail_ << "\n";
    out << "xbrupscale " << xbr_ << "\n";
    if (lazyUpscale_ >= 0) out << "lazyupscale " << lazyUpscale_ << "\n";
    if (upscaleScale_) out << "upscalescale " << upscaleScale_ << "\n";
    out << "upscaleengine " << upscaleEngine_ << "\n";  // only once chosen: else by the display
    out << "upscalecachegb " << upscaleCacheGb_ << "\n";
    if (lod_ >= 0) out << "lod " << lod_ << "\n";                              // -1 = auto (unsaved) (#lod)
    out << "msaa " << msaa_ << "\n";
    out << "texmaxdim " << texMaxDim_ << "\n";
    out << "perflog " << perfLogSec_ << "\n";
    out << "hitchms " << hitchMs_ << "\n";
    out << "showperf " << showPerf_ << "\n";
    out << "renderer " << renderer_ << "\n";
    out << "autobad " << autoBad_ << "\n";
    out << "uiscale " << uiScale_ << "\n";
    out << "uiscaleauto " << (uiScaleAuto_ ? 1 : 0) << "\n";
    out << "padinvlx " << (padInvertLX_ ? 1 : 0) << "\n"
        << "padinvly " << (padInvertLY_ ? 1 : 0) << "\n"
        << "padinvrx " << (padInvertRX_ ? 1 : 0) << "\n"
        << "padinvry " << (padInvertRY_ ? 1 : 0) << "\n"
        << "mouseinvx " << (mouseInvertX_ ? 1 : 0) << "\n"
        << "mousesmooth " << (mouseSmooth_ ? 1 : 0) << "\n"
        << "quickspell " << (quickSpell_ ? 1 : 0) << "\n"
        << "quickspell2 " << (quickSpell2_ ? 1 : 0) << "\n"
        << "bproxyip " << bproxySettings_.ip << "\n"
        << "bproxyport " << bproxySettings_.port << "\n"
        << "bproxylogin " << bproxySettings_.login << "\n"
        << "bproxypass " << bproxySettings_.password << "\n"
        << "novicecard " << (noviceCard_ ? 1 : 0) << "\n"
        << "redcell " << (redCell_ ? 1 : 0) << "\n"
        << "dmgstyle " << dmgStyle_ << "\n"
        << "dmgshort " << (dmgShort_ ? 1 : 0) << "\n"
        << "clock " << (clock_ ? 1 : 0) << "\n"
        << "mobcasts " << (mobCasts_ ? 1 : 0) << "\n"
        << "srvring " << (srvRing_ ? 1 : 0) << "\n"
        << "smoothcam " << (smoothCam_ ? 1 : 0) << "\n"
        << "camerafade " << (g_cameraFade ? 1 : 0) << "\n"
        << "partymarks " << (partyMarks_ ? 1 : 0) << "\n"
        << "tabnotothers " << (tabNotOthers_ ? 1 : 0) << "\n"
        << "tabskipplants " << (tabSkipPlants_ ? 1 : 0) << "\n"
        << "tabskippassive " << (tabSkipPassive_ ? 1 : 0) << "\n"
        << "heallowest " << (healLowest_ ? 1 : 0) << "\n"
        << "allnames " << static_cast<int>(allNames_) << "\n"
        << "overbars " << static_cast<int>(overBars_) << "\n"
        << "cardextras " << static_cast<int>(cardExtras_) << "\n"
        << "partyframes " << (partyFrames_ ? 1 : 0) << "\n"
        << "equipcmp " << (equipCmp_ ? 1 : 0) << "\n"
        << "expnumbers " << (expNumbers_ ? 1 : 0) << "\n"
        << "texcompress " << (texCompress_ ? 1 : 0) << "\n"
        << "maxram " << maxRamPct_ << "\n"
        << "maxvram " << maxVramPct_ << "\n"
        << "nextafterkill " << (nextAfterKill_ ? 1 : 0) << "\n"
        << "tabmvpfirst " << (tabMvpFirst_ ? 1 : 0) << "\n"
        << "dmgnomiss " << (dmgNoMiss_ ? 1 : 0) << "\n"
        << "dmgalpha " << dmgAlpha_ << "\n"
        << "dmgmotion " << dmgMotion_ << "\n"
        << "partybuffs " << (partyBuffs_ ? 1 : 0) << "\n"
        << "skillcursor " << (skillOnCursor_ ? 1 : 0) << "\n"
        << "seamlesswarp " << (seamlessWarp_ ? 1 : 0) << "\n"
        << "warpprefetch " << (warpPrefetch_ ? 1 : 0) << "\n"
        << "warpprefetchuser " << (warpPrefetchUser_ ? 1 : 0) << "\n"
        << "footprints " << (footprints_ ? 1 : 0) << "\n"
        << "mouseinvy " << (mouseInvertY_ ? 1 : 0) << "\n"
        << "mouselocky " << (mouseLockY_ ? 1 : 0) << "\n"
        << "animinterp " << (animInterp_ ? 1 : 0) << "\n"
        << "fxinterp " << (fxInterp_ ? 1 : 0) << "\n"
        << "padswapts " << (padSwapTurnStrafe_ ? 1 : 0) << "\n"
        << "padrotsens " << padRotateSens_ << "\n"
        << "rumbdmg " << (rumbleDamage_ ? 1 : 0) << "\n"
        << "rumbkill " << (rumbleKill_ ? 1 : 0) << "\n"
        << "rumblvl " << (rumbleLevel_ ? 1 : 0) << "\n"
        << "rumbmenu " << (rumbleMenu_ ? 1 : 0) << "\n"
        << "rumbdeath " << (rumbleDeath_ ? 1 : 0) << "\n"
        << "rumbcrit " << (rumbleCrit_ ? 1 : 0) << "\n";
    for (usize c = 0; c < kContentCategories - 1; ++c)  // skip Other (always UaRO chain)
        out << "content_" << contentCategoryName(static_cast<ContentCategory>(c)) << " "
            << static_cast<int>(contentModes_[c]) << "\n";
    // Only when set, so a blank value can't swallow the next key when the file is re-read (S.).
    if (!lastLogin_.empty()) out << "login " << lastLogin_ << "\n";
    if (!textureQuality_.empty()) out << "texquality " << textureQuality_ << "\n";  // #71 content quality
    if (!spriteQuality_.empty()) out << "sprquality " << spriteQuality_ << "\n";
    const std::string blob = out.str();
    {
        static std::string prev;  // the last saved text; before the first save this session: the file as it is
#if !defined(CLIENT_CONSOLE)
        if (prev.empty())
            if (std::ifstream in(gameCfgPath()); in) prev.assign(std::istreambuf_iterator<char>(in), {});
#endif
        if (!prev.empty() && prev != blob) {
            std::map<std::string, std::string> before;
            std::istringstream pin(prev);
            for (std::string line; std::getline(pin, line);)
                if (const auto sp = line.find(' '); sp != std::string::npos) before[line.substr(0, sp)] = line.substr(sp + 1);
            std::string changed;
            std::istringstream nin(blob);
            for (std::string line; std::getline(nin, line);) {
                const auto sp = line.find(' ');
                if (sp == std::string::npos) continue;
                const std::string key = line.substr(0, sp), val = line.substr(sp + 1);
                if (key == "login") continue;  // an account name: not for the log
                const auto it = before.find(key);
                if (it == before.end()) changed += " " + key + " =" + val;
                else if (it->second != val) changed += " " + key + " " + it->second + "->" + val;
            }
            if (!changed.empty()) log::info("settings: changed{}", changed);
        }
        prev = blob;
    }
#if defined(CLIENT_CONSOLE)
    consoleServices().saveWrite("settings/game.cfg", std::vector<u8>(blob.begin(), blob.end()));
#else
    std::error_code ec;
    std::filesystem::create_directories(gameCfgPath().parent_path(), ec);
    std::ofstream file(gameCfgPath(), std::ios::trunc);
    if (!file) return;
    file << blob;
#endif
}

void Application::setPadInvert(bool lx, bool ly, bool rx, bool ry) {
    padInvertLX_ = lx;
    padInvertLY_ = ly;
    padInvertRX_ = rx;
    padInvertRY_ = ry;
    saveConfig();
}

void Application::setMouseLook(bool ix, bool iy, bool lockY) {
    mouseInvertX_ = ix;
    mouseInvertY_ = iy;
    mouseLockY_ = lockY;
    saveConfig();
}

void Application::setVideoGrade(float brightness, float contrast) {
    brightness_ = std::clamp(brightness, 0.0f, 1.0f);
    contrast_ = std::clamp(contrast, 0.0f, 1.0f);
    render_.setGrade(brightness_, contrast_);  // shader grade (can raise contrast, unlike the overlay)
    saveConfig();  // persist brightness/contrast (S.: all configs must save)
}

void Application::setHdr(bool on) {
    render_.setHdr(on);
    hdr_ = render_.hdr();  // may stay off if the GPU can't do RGBA16F -> keep the toggle honest
    saveConfig();
}

void Application::setFsr(float scale) {
    render_.setFsr(scale);
    fsr_ = render_.fsr();  // reconcile (shaders may be missing -> stays 1.0)
    saveConfig();
}

void Application::setAutoScale(bool on) {
    autoScale_ = on;  // the loop does the rest
    saveConfig();
}

void Application::setGodrayMode(int mode) {
    render_.setGodrayMode(mode);
    godrayMode_ = render_.godrayMode();  // may stay off if the shader is missing
    saveConfig();
}

void Application::setAo(bool on) {
    render_.setAo(on);
    ao_ = render_.ao() ? 1 : 0;  // may stay off if post-process / sampleable depth is unavailable
    saveConfig();
}

void Application::setBloom(bool on) {
    render_.setBloom(on);
    bloom_ = render_.bloom() ? 1 : 0;  // may stay off if the post-process is unavailable
    saveConfig();
}

void Application::setWaterReflect(int mode) {
    render_.setWaterReflect(mode);
    waterReflect_ = render_.waterReflect();  // reconcile (clamped)
    saveConfig();
}

void Application::setGrassEnabled(bool on) {
    grassEnabled_ = on ? 1 : 0;
    g_grassEnabled = on;
    saveConfig();
}

void Application::setGrassWind(bool on) {
    grassWind_ = on ? 1 : 0;
    g_grassWind = on;
    saveConfig();
}

void Application::setGrassFlowers(bool on) {
    grassFlowers_ = on ? 1 : 0;
    g_grassFlowers = on;
    saveConfig();
}

void Application::setRenderer(int code) { renderer_ = std::clamp(code, 0, 5); saveConfig(); }

// The keys that must be known before the graphics device starts (only "renderer" now), from the user's
// settings/game.cfg; the full config is read later (loadConfig), when the VFS is up.
void Application::readEarlyConfig() {
#if !defined(CLIENT_CONSOLE)
    std::ifstream f(gameCfgPath());
    std::string key;
    float v = 0.0f;
    while (f >> key) {
        if (key == "renderer" && (f >> v)) renderer_ = std::clamp(static_cast<int>(v + 0.5f), 0, 5);
        else if (key == "autobad" && (f >> v)) autoBad_ = static_cast<int>(v + 0.5f) & 0x3f;
        else f.ignore(4096, '\n');
    }
#endif
}

int Application::pickAutoRenderer() {
#if defined(CLIENT_CONSOLE) || defined(CLIENT_UWP) || \
    (defined(__linux__) && !defined(__x86_64__) && !defined(__ANDROID__))
    return 0;  // consoles / Xbox / ARM Linux (Switch L4T): bgfx's own pick, as before
#else
    namespace stdfs = std::filesystem;
    std::error_code ec;
    const stdfs::path marker = gameCfgPath().parent_path() / "render_session.txt";
    if (std::ifstream m(marker); m) {  // the last Auto run did not reach a clean exit
        int c = 0;
        m >> c;
        m.close();
        if (c > 0 && c <= 5 && !(autoBad_ & (1 << c))) {
            autoBad_ |= 1 << c;
            log::warn("render: the last run on {} did not end cleanly (crash?) -> Auto skips it from now on",
                      RenderDevice::rendererLabel(c));
        }
        stdfs::remove(marker, ec);
    }
#if defined(_WIN32)
    // Vulkan, D3D11, OpenGL, D3D12 last. S. 17.12/18.12: Vulkan is the Windows default (this list still put D3D11
    // first, so RenderDevice's Vulkan-for-Auto never ran); the exploded map triangles on D3D11 and
    // D3D12 (19.12) were our instance semantics, not NVIDIA, fixed 2027-01-01. A crashed backend is still skipped via autobad.
    static const int kOrder[] = {3, 1, 4, 2};
#elif defined(__APPLE__)
    static const int kOrder[] = {5};           // Metal
#elif defined(__ANDROID__)
    // OpenGL ES, then Vulkan (S. 29.12; the other way round before): Adreno 506, prt_fild08, 2025x979: 22-24 fps
    // against 17-18
    static const int kOrder[] = {4, 3};
#else
    // Vulkan, OpenGL
    static const int kOrder[] = {3, 4};
#endif
    int pick = 0;
    for (int c : kOrder)
        if (!(autoBad_ & (1 << c)) && RenderDevice::rendererAvailable(c)) { pick = c; break; }
    log::info("render: Auto picks {} (skipped after a crash: {})", RenderDevice::rendererLabel(pick), autoBad_);
    if (pick > 0) {
        stdfs::create_directories(marker.parent_path(), ec);
        if (std::ofstream m(marker); m) m << pick << "\n";
    }
    return pick;
#endif
}

void Application::setCharDye(bool on) { charDye_ = on ? 1 : 0; g_charDye = on; saveConfig(); }
void Application::setFxWeather(bool on) { fxWeather_ = on ? 1 : 0; g_fxWeather = on; saveConfig(); }
void Application::setFxFireflies(bool on) { fxFireflies_ = on ? 1 : 0; g_fxFireflies = on; saveConfig(); }
void Application::setFxSmoke(bool on) { fxSmoke_ = on ? 1 : 0; g_fxSmoke = on; saveConfig(); }
void Application::setFxSparkle(bool on) { fxSparkle_ = on ? 1 : 0; g_fxSparkle = on; saveConfig(); }
void Application::setFxButterflies(bool on) { fxButterflies_ = on ? 1 : 0; g_fxButterflies = on; saveConfig(); }
void Application::setFxMotes(bool on) { fxMotes_ = on ? 1 : 0; g_fxMotes = on; saveConfig(); }
void Application::setWaterRipples(bool on) { waterRipples_ = on ? 1 : 0; g_waterRipples = on; saveConfig(); }
void Application::setFxWaterTrail(bool on) { fxWaterTrail_ = on ? 1 : 0; g_fxWaterTrail = on; saveConfig(); }
void Application::setXbrUpscale(bool on) {
    // xBR (#xbr): textures are cached post-upscale, so the change shows as caches refill (re-entering a
    // map re-decodes the ground; a new appearance re-uploads sprite frames). Cheap to flip the flag.
    xbr_ = on ? 1 : 0;
    g_xbrUpscale = on;
    saveConfig();
}

bool Application::cameraFade() const { return g_cameraFade; }
void Application::setCameraFade(bool on) {
    g_cameraFade = on;
    saveConfig();
}

bool Application::upscaleEligible() const {
    if (!upscale::available()) return false;
    if (upscaleHw_ < 0) {
        // totals as the OS / driver report them: a "4 GB" card shows ~3.9 GB. RAM strictly over 8 GB (S. 20.12: «если в
        // компе 8 гб, то не нужно»): an 8 GB PC reports up to ~8 GB, the next size (12 / 16 GB) ~11.7 / 15.6
        const MemInfo mi = readMemInfo();
        const bgfx::Stats* st = bgfx::getStats();
        const double ramGb = mi.totalKb > 0 ? static_cast<double>(mi.totalKb) / 1048576.0 : 0.0;
        const double vramGb = st && st->gpuMemoryMax > 0 ? static_cast<double>(st->gpuMemoryMax) / 1073741824.0 : 0.0;
        if (ramGb <= 0.0 || vramGb <= 0.0) return false;  // not known yet (before the first frame): asked again later
        upscaleRamGb_ = ramGb;
        upscaleVramGb_ = vramGb;
        upscaleHw_ = ramGb > 8.5 && vramGb >= 3.75 ? 1 : 0;
        log::info("upscale: RAM {:.1f} GB, video memory {:.1f} GB -> lazy upscale {}", ramGb, vramGb,
                  upscaleHw_ ? "available" : "off (needs more than 8 GB RAM and a 4 GB video card)");
    }
    return upscaleHw_ == 1;
}
bool Application::lazyUpscale() const { return upscaleEligible() && (lazyUpscale_ < 0 || lazyUpscale_ == 1); }
bool Application::upscaleSprites() const {
    return lazyUpscale() && resolveQuality(spriteQuality_, contentPlatformId(), /*isSprite=*/true) != "1k";
}
bool Application::upscaleTextures() const {
    return lazyUpscale() && resolveQuality(textureQuality_, contentPlatformId()) != "1k";
}
void Application::applyUpscale() {
    if (!upscale::available()) return;
    auto& svc = upscale::Service::get();
    svc.setLimit(static_cast<u64>(upscaleCacheGb_) << 30);
    // S. 26.12: x2 on a video card under 11 GB (was 8), whatever the display. The driver tells what it grants, not what
    // the card has: a 12 GB one says 11.1, a Radeon 780M with 32 GB of RAM 10.06. Known once upscaleEligible() is.
    // The same with less than 12 GB of RAM (a 12 GB PC reports ~11.7).
    const bool smallPc = upscaleEligible() && (upscaleVramGb_ < 10.5 || upscaleRamGb_ < 11.5);
    upscaleAuto_ = smallPc ? 2 : display4k() ? 8 : 4;
    upscale::g_scale = upscaleScale();  // read when each image is queued
    if (const bgfx::Caps* caps = bgfx::getCaps())
        upscale::g_upFmt = (caps->formats[bgfx::TextureFormat::BC7] & BGFX_CAPS_FORMAT_TEXTURE_2D) ? u8(7)
                           : (caps->formats[bgfx::TextureFormat::BC3] & BGFX_CAPS_FORMAT_TEXTURE_2D) ? u8(3)
                                                                                                    : u8(0);
    log::info("upscale: sprites / effects / UI kept as {}",
              upscale::g_upFmt == 7 ? "BC7" : upscale::g_upFmt == 3 ? "BC3 (no BC7 on this GPU)" : "RGBA8 (no BC7 / BC3)");
    log::info("upscale: x{} ({})", upscaleScale(), upscaleScale_ ? "chosen in Settings" : upscaleAuto_ == 8 ? "the default of a 4K display"
              : smallPc ? "the default under 11 GB of video memory or 12 GB of RAM" : "the default");
    g_upscaleSprites = upscaleSprites();
    g_upscaleTextures = upscaleTextures();
    // effects / icons / UI art are data/texture files: they go with the texture quality -- never from the 1k originals
    // (S. 21.12: «для 1к ассетов апскейл вообще должен отключаться, это для слабых пк»)
    upscaletex::setEnabled(upscaleTextures());
    svc.setEnabled(upscaleSprites() || upscaleTextures());
}
void Application::setLazyUpscale(bool on) {
    lazyUpscale_ = on ? 1 : 0;
    applyUpscale();
    saveConfig();
}
bool Application::display4k() const {
#if !defined(CLIENT_CONSOLE)
    int w = 0, h = 0;
    if (sysinfo::windowDisplayPixels(const_cast<Platform&>(platform_).window().sdlWindow(), w, h))
        return static_cast<long long>(w) * h >= 3840LL * 2160;  // 4K UHD and up (5K, 8K; not 1440p ultrawides)
#endif
    return false;
}

void Application::setUpscaleScale(int s) {
    // Images queued from now on take the new factor; the ones already shown keep theirs until their map / sprite
    // cache is loaded again (the queue is not rebuilt).
    upscaleScale_ = s >= 8 ? 8 : s >= 4 ? 4 : 2;
    applyUpscale();
    saveConfig();
}
// The driver gave the video card up (VK_ERROR_DEVICE_LOST). bgfx cannot start again in the same process, and the next
// frame wrote into memory the driver had taken back (S. 26.12: access violation). Say so and leave; no shutdown, which
// would talk to the lost device.
void Application::videoLost() {
    const MemInfo mem = readMemInfo();
    log::error("the video device is lost: {} | private {} MB, RAM free {} MB, last x2 tile {} frame(s) ago -- closing",
               render_.statsLine(), readProcessPrivateBytes() / 1048576, mem.availKb / 1024,
               upscale::load().frames.load() - std::min(upscale::load().frames.load(), upscale::load().tileFrame.load()));
    saveConfig();
    log::flush();
    platform_.window().askChoice("BornRok",
                                 "The video driver stopped responding, so the game has to close.\nPlease start it again.",
                                 {"OK"}, 0);
    std::_Exit(1);
}

void Application::growUpscaleCache() {
    auto& svc = upscale::Service::get();
    if (!upscale::available() || !svc.enabled() || upscaleCacheGb_ >= upscale::kCacheGbTop) return;
    const u64 kept = svc.store().bytes();
    if (kept * 100 < (static_cast<u64>(upscaleCacheGb_) << 30) * 95) return;
    std::error_code ec;
    const auto sp = std::filesystem::space(std::filesystem::path(fs::data_dir()) / "cache" / "upscale", ec);
    if (ec) return;
    const int next = upscale::nextCacheGb(upscaleCacheGb_, kept, sp.available);
    if (!next) {
        if (!upscaleGrowLogged_)
            log::info("upscale: cache {:.1f} of {} GB, {:.0f} GB free on its disk: too little to grow (needs twice the step)",
                      kept / 1073741824.0, upscaleCacheGb_, sp.available / 1073741824.0);
        upscaleGrowLogged_ = true;
        return;
    }
    log::info("upscale: cache {:.1f} of {} GB, {:.0f} GB free on its disk -> grown to {} GB", kept / 1073741824.0,
              upscaleCacheGb_, sp.available / 1073741824.0, next);
    upscaleGrowLogged_ = false;
    setUpscaleCacheGb(next);
}

void Application::setUpscaleEngine(int e) {
    upscaleEngine_ = std::clamp(e, 0, 2);
    upscale::g_backend.store(upscaleEngine_);  // the next start (the running engine stays)
    saveConfig();
}

void Application::setUpscaleCacheGb(int gb) {
    upscaleCacheGb_ = upscale::cacheGbFromConfig(gb);
    applyUpscale();
    saveConfig();
}

void Application::setLod(int radius) {
    // Snap to the allowed steps: 0 (off) / 25 / 40 / 60 / 80.
    lod_ = (radius >= 70) ? 80 : (radius >= 50) ? 60 : (radius >= 32) ? 40 : (radius >= 12) ? 25 : 0;
    g_lodRadius = static_cast<float>(lod_);
    saveConfig();
}

void Application::setMsaa(int samples) {
    msaa_ = samples >= 3 ? 4 : (samples >= 1 ? 2 : 0);
    render_.setMsaa(msaa_);
    saveConfig();
}

void Application::setTexMaxDim(int px) {
    texMaxDim_ = px <= 0 ? 0 : px <= 256 ? 256 : px <= 512 ? 512 : px <= 1024 ? 1024 : px <= 2048 ? 2048 : 4096;
    g_texMaxDim = texMaxDim_;  // read at load: takes effect from the next map
    saveConfig();
}

void Application::setSurface(bool depth, bool gloss) {
    if (depth != g_surfaceDepth) surfDepth_ = depth ? 1 : 0;  // only what the player touched is saved
    if (gloss != g_surfaceGloss) surfGloss_ = gloss ? 1 : 0;
    g_surfaceDepth = depth;
    g_surfaceGloss = gloss;
    saveConfig();
}

void Application::setCarvedWalls(bool on) {
    carvedWalls_ = on ? 1 : 0;
    g_carvedWalls = on;  // at once
    saveConfig();
}

void Application::setSunShadows(int mode) {
    sunShadows_ = mode < 0 ? -1 : mode ? 1 : 0;  // the loop does the rest
    saveConfig();
}

void Application::setWallLamps(bool on) {
    wallLamps_ = on ? 1 : 0;
    g_wallLamps = on;
    saveConfig();
}

void Application::setNightWindows(bool on) {
    nightWindows_ = on ? 1 : 0;
    g_nightWindows = on;
    saveConfig();
}

void Application::setSunRim(bool on) {
    sunRim_ = on ? 1 : 0;
    g_sunRim = on;
    saveConfig();
}

void Application::setFarLook(bool haze, bool blur) {
    farHaze_ = haze ? 1 : 0;
    farBlur_ = blur ? 1 : 0;
    g_farHaze = haze;
    g_farBlur = blur;
    saveConfig();
}

void Application::setAnisotropic(bool on) {
    aniso_ = on ? 1 : 0;
    g_anisotropic = on;  // the loop hands it to the render device
    saveConfig();
}

void Application::setRockyCliffs(bool on) {
    rockyCliffs_ = on ? 1 : 0;
    g_rockyCliffs = on;  // read when a map loads: takes effect from the next one
    saveConfig();
}

void Application::setNormalsMode(float m) {
    normalsMode_ = m < 0.5f ? 0.0f : (m < 1.25f ? 1.0f : (m < 1.75f ? 1.5f : 2.0f));
    g_normalsFactor = normalsMode_ * 0.5f;  // maps are baked at the x2 base -> factor = mode/2
    // The Normals level also drives grass height (S.): x1 -> 20%, x1.5 -> 30%, x2 -> 40% of char height.
    g_grassHeightFrac = (normalsMode_ < 1.0f ? 1.0f : normalsMode_) * 0.20f;
    saveConfig();
}

void Application::setContentMode(ContentCategory c, ContentSource s) {
    contentModes_[static_cast<usize>(c)] = s;
    vfs_.setContentMode(c, s);  // applies to the NEXT read; already-cached assets need a re-enter
    saveConfig();
    log::info("content: {} -> {}", contentCategoryName(c), contentSourceLabel(s));
}

void Application::setLastLogin(const std::string& login) {
    if (login == lastLogin_) return;
    lastLogin_ = login;
    saveConfig();
}

// The on-screen perf counter (S. 2026-11-23): one line in the top-left corner over everything, on its own view
// above the UI so no scene's 2D pass can cover it.
void Application::drawPerfOverlay() {
    if (perfOverlayText_.empty() || !sprites_.ready()) return;
    const int W = render_.width(), H = render_.height();
    const float scale = std::max(1.0f, uiScale_) + 2.0f / (16.0f * Font::kSizeFactor);  // 2 px larger (S. 18.12)
    const float w = font_.width(perfOverlayText_, scale) + 8.0f, h = font_.lineHeight(scale) + 4.0f;
    sprites_.begin(W, H, RenderDevice::kUiView + 1, W, H);
    sprites_.draw(2.0f, 2.0f, w, h, ui::rgba(0, 0, 0, 150));
    // caps centred in the strip (S. 18.12: «текст отцентровать по высоте»)
    font_.draw(sprites_, 6.0f, 2.0f + (h - 8.0f * scale) * 0.5f, scale, ui::rgba(120, 255, 120, 255), perfOverlayText_);
    sprites_.end();
}

} // namespace uaro

