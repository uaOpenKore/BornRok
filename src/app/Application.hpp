#pragma once
#include <algorithm>
#if defined(__APPLE__)
#include <TargetConditionals.h>  // TARGET_OS_IOS (kWarpPrefetchPlatform)
#endif
#include <string>

#include "bot/BotCore.hpp"
#include "net/BProxy.hpp"
#include "app/SceneStack.hpp"
#include "audio/Audio.hpp"
#include "net/ClientInfo.hpp"
#include "net/Session.hpp"
#include "platform/ConsoleServices.hpp"
#include "platform/Platform.hpp"
#include "render/RenderDevice.hpp"
#include "render/SpriteBatch.hpp"
#include "resource/GrfData.hpp"
#include "resource/ItemDb.hpp"
#include "resource/Vfs.hpp"
#include "ui/Font.hpp"
#include "ui/UiSkin.hpp"

namespace uaro {

struct AppConfig {
    std::string title = "UaRO";
    int width = 1280;
    int height = 720;
    bool vsync = true;
    // --no-patch: skip the patcher and go straight to login. For the content maker testing their
    // own GRF files without the patcher overwriting them (S.).
    bool noPatch = false;
    // argv[0]: the running executable's path, so the patcher can self-update it (rename aside +
    // drop the new one) and ask for a manual relaunch.
    std::string selfExePath;
};

// Top-level engine object: owns platform/render/services, runs the main loop,
// and drives the scene stack. Scenes reach services through the accessors.
class Application {
public:
    int run(const AppConfig& cfg);

    RenderDevice& render() { return render_; }
    Platform& platform() { return platform_; }
    // This frame was a live loading screen (S. 18.12): its long update is the map load, logged by the loader itself,
    // not a freeze -- the hitch log leaves it out.
    void markLiveLoading() { liveLoading_ = true; }
    SpriteBatch& sprites() { return sprites_; }
    Font& font() { return font_; }
    ui::UiSkin& uiSkin() { return uiSkin_; }
    ItemDb& itemDb() { return itemDb_; }
    GrfData& grfData() { return grfData_; }  // data-from-GRF lub tables (status text, sprite names)
    SceneStack& scenes() { return scenes_; }
    Vfs& vfs() { return vfs_; }
    AssetRegistry& warmCache() { return warm_; }
    Audio& audio() { return audio_; }
    const InputState& input() const { return input_; }
    InputState& inputMutable() { return input_; }  // UI input-consumption (gate clicks on covered windows)
    const std::string& assetDir() const { return assetDir_; }
    const std::string& selfExePath() const { return selfExePath_; }
    net::Session& session() { return session_; }
    const net::ClientInfo& clientInfo() const { return clientInfo_; }
    // Re-read data/sclientinfo.xml through the VFS (after the patcher may have fetched it).
    // Returns true if at least one server connection is now present.
    bool reloadClientInfo();
    // Remount the whole VFS from disk and reload the startup-cached tables (clientinfo, UI skin,
    // item db). Call after the patcher writes new external files so they take effect live.
    void reloadExternalData();

    // Ask the main loop to exit to desktop (the in-game menu "Exit" item). Scenes
    // can't write the read-only InputState, so this is the explicit app-quit path.
    void requestQuit() { quitRequested_ = true; }

    // Global game config (settings/game.cfg): sound volumes 0..1 (#104). Read by the Sound setup
    // panel; setVolumes() applies them to the audio engine and remembers them, saveConfig() persists.
    float masterVol() const { return masterVol_; }
    float bgmVol() const { return bgmVol_; }
    float sfxVol() const { return sfxVol_; }
    void setVolumes(float master, float bgm, float sfx);
    void saveConfig() const;

    // Video config (#104). fpsLimit 0 = unlimited; worldFilter/objFilter: 0=off,1=bilinear,2=trilinear.
    bool fullscreen() const { return fullscreen_; }
    bool vsyncOn() const { return vsyncOn_; }
    int fpsLimit() const { return fpsLimit_; }
    // Full screen's refresh rate (Hz; 0 = the desktop's, borderless): S. 21.12 «для системы 60, а для игры 144»
    int refreshHz() const { return refreshHz_; }
    void setRefreshHz(int hz);
    int frameLatency() const { return frameLatency_; }
    void setFrameLatency(int frames);
    std::vector<int> refreshRates();
    int worldFilter() const { return worldFilter_; }
    int objFilter() const { return objFilter_; }
    void setVideo(bool fullscreen, bool vsync, int fpsLimit, int worldFilter, int objFilter);
    // Brightness / contrast video grade, 0..1 with 0.5 = neutral (#video sliders, S.). Applied as a
    // final fullscreen overlay each frame; persisted in game.cfg.
    float brightness() const { return brightness_; }
    float contrast() const { return contrast_; }
    void setVideoGrade(float brightness, float contrast);
    // HDR rendering toggle (#111): scene -> RGBA16F offscreen -> ACES tonemap. Persisted in game.cfg.
    bool hdr() const { return hdr_; }
    void setHdr(bool on);
    // Volumetric light (#117): 0 = off, 1 = Glow (soft light halos), 2 = Rays (Glow + light shafts from
    // the sun and each local light). Persisted in game.cfg (key `godray`, back-compat with the old bool).
    int godrayMode() const { return godrayMode_; }
    void setGodrayMode(int mode);
    // Bloom (Settings -> Video -> Bloom, #bloom): soft glow. Default on (off on Android/unavailable GPU).
    bool bloom() const { return bloom_ != 0; }
    void setBloom(bool on);
    // Ambient occlusion (Settings -> Video -> AO, #ao): depth-only SSAO contact shadows. Default OFF
    // (new; depth-as-texture support varies by backend, and it is mutually exclusive with Bloom).
    bool ao() const { return ao_ != 0; }
    void setAo(bool on);
    // Water reflections (Settings -> Video, #water): 0 = off, 1 = light, 2 = ssr, 3 = planar.
    // -1 = auto (resolve Planar on desktop GPU / Off on WARP+mobile at first run). Persisted.
    int waterReflect() const { return waterReflect_; }
    void setWaterReflect(int mode);
    // Ground grass (Settings -> Video -> Grass, #grass): on/off. Height is driven by the Normals level
    // (x1 = 20%, x1.5 = 30%, x2 = 40% of char height). -1 = auto (on for GPU, off for WARP/mobile).
    bool grassEnabled() const { return grassEnabled_ != 0; }
    void setGrassEnabled(bool on);
    // Grass wind sway (Settings -> Video -> Grass Wind, #grasswind): sways the blade tips. Default on.
    bool grassWind() const { return grassWind_ != 0; }
    void setGrassWind(bool on);
    // Grass flowers (Settings -> Video -> Grass Flowers, #grassflowers): scatters bright flower heads
    // through the grass. Default on.
    bool grassFlowers() const { return grassFlowers_ != 0; }
    void setGrassFlowers(bool on);
    // Ambient / weather particle families (Settings -> Video): each on/off, default on.
    bool fxWeather() const { return fxWeather_ != 0; }
    void setFxWeather(bool on);
    bool fxFireflies() const { return fxFireflies_ != 0; }
    void setFxFireflies(bool on);
    bool fxSmoke() const { return fxSmoke_ != 0; }
    void setFxSmoke(bool on);
    bool fxSparkle() const { return fxSparkle_ != 0; }
    void setFxSparkle(bool on);
    // Atmospheric life (Settings -> Video, #fxlife): wandering butterflies and floating dust motes on
    // open-air maps. Both default on.
    bool fxButterflies() const { return fxButterflies_ != 0; }
    void setFxButterflies(bool on);
    bool fxMotes() const { return fxMotes_ != 0; }
    void setFxMotes(bool on);
    // Animated water surface ripple (Settings -> Video -> Water Ripples, #waterripples). Default on.
    bool waterRipples() const { return waterRipples_ != 0; }
    void setWaterRipples(bool on);
    // Water wake trails (Settings -> Video -> Water Trails, #watertrail). Ripple rings under moving
    // units on water cells. Default on; self-gating (no water cells -> nothing spawns).
    bool fxWaterTrail() const { return fxWaterTrail_ != 0; }
    void setFxWaterTrail(bool on);
    // xBR 4x texture upscale (Settings -> Video -> xBR Textures, #xbr). Default OFF (heavy: ~16x texture
    // memory/decode). Applies as caches refill (map / appearance re-load).
    bool xbrUpscale() const { return xbr_ != 0; }
    bool charDye() const { return charDye_ != 0; }   // hair/clothes dyes on PCs (off on Android/Switch by default)
    void setCharDye(bool on);
    // The numbers of the last second, for the counter and the statistics window (Ctrl+S, S. 26.12). -1 = unknown.
    struct PerfNow {
        u32 seq = 0;  // a new one each second
        double fps = 0.0;
        int late = 0;                          // frames over 25 ms
        double workMs = 0.0, workMaxMs = 0.0;  // the game thread's frame, without waiting for the screen
        double cpu = -1.0, cpuAll = -1.0;      // share of all the threads: the game's, the whole computer's
        unsigned cores = 1;
        double cpuTemp = -1.0, gpuTemp = -1.0;
        double gpuFrameMs = -1.0;              // the game's GPU time a frame
        double gpuGame = -1.0, gpuUpscale = 0.0;  // shares of the second
        double vramMb = -1.0;
        i64 ram = -1, ramResident = -1;
        double netDown = -1.0, netUp = -1.0;   // KB/s
        u64 netRx = 0, netTx = 0;              // this session
        double tiles = 0.0;                    // upscale tiles a second
    };
    const PerfNow& perfNow() const { return perfNow_; }
    bool showPerf() const { return showPerf_ != 0; }   // the FPS / CPU / RAM / GPU counter in the top-left corner
    void setShowPerf(bool on) { showPerf_ = on ? 1 : 0; saveConfig(); }
    int renderer() const { return renderer_; }
    int rendererStarted() const { return rendererStarted_; }
    void setRenderer(int code);
    void setXbrUpscale(bool on);
    // Lazy neural x2 upscale (S. 20.12, src/upscale, Settings -> Video): PC builds only (with ncnn), on by default there.
    // Not for 1k content (S.: «для тех кто играет на 1к ... не нужно»): sprites / textures each only above 1k.
    bool lazyUpscale() const;
    // The machine qualifies (S. 20.12 «апскейл нужен для видеокарт где 4+ГБ, и для пк с больше 8 гб»): a build with
    // the upscale, 4 GB+ video memory and more than 8 GB RAM. Else the setting is hidden and the upscale stays off.
    bool upscaleEligible() const;
    void setLazyUpscale(bool on);
    int upscaleCacheGb() const { return upscaleCacheGb_; }  // 90 / 180 / 300 / 600 (upscale/CacheGrow.hpp)
    void setUpscaleCacheGb(int gb);
    // x2 / x4 (S. 20.12: x4 for strong PCs). Until chosen in Settings: x4 on a 4K or larger display, else x2.
    // the default: x8 on a 4K or larger display (S. 23.12), x4 on the others (S. 22.12), x2 on a video card
    // under 11 GB or with less than 12 GB of RAM (S. 26.12)
    int upscaleScale() const { return upscaleScale_ ? upscaleScale_ : upscaleAuto_; }
    bool display4k() const;
    void setUpscaleScale(int s);
    // 0 Auto, 1 ncnn Vulkan, 2 DirectML (Windows; upscale::g_backend, applied at the next start -- S. 21.12)
    int upscaleEngine() const { return upscaleEngine_; }
    void setUpscaleEngine(int e);
    bool upscaleSprites() const;   // lazy upscale on and sprites above 1k
    bool upscaleTextures() const;  // lazy upscale on and textures above 1k
    // Object LOD (Settings -> Video -> LOD, #lod): 0 = off (draw all), else the world-unit radius
    // around the player within which RSM objects draw (+ rear-180° cull). -1 = auto (60 on Android,
    // Off on desktop). For Switch/Android perf.
    int lod() const { return lod_; }
    void setLod(int radius);
    // Backbuffer MSAA samples 0/2/4 (Settings -> Video -> MSAA). Applied live; Off on the Switch profile.
    int msaa() const { return msaa_; }
    void setMsaa(int samples);
    // Texture size cap in pixels, 0 = full size (Settings -> Video -> Texture Size). Applies from the
    // next map load; 512 on the Switch profile. See g_texMaxDim.
    int texMaxDim() const { return texMaxDim_; }
    void setTexMaxDim(int px);
    // FSR1 upscale factor (#111): 1.0 = off; <1 renders lower-res + EASU/RCAS upscales. Persisted.
    float fsr() const { return fsr_; }
    // The 3D view smaller by itself on a card that can't hold the frame rate (S. 30.12, from uaRO-HD). PC / Mac.
    bool autoScale() const { return autoScale_; }
    void setAutoScale(bool on);
    float scaleNow() const { return render_.fsr(); }  // what is drawn, `fsr()` or less
    void setFsr(float scale);
    // Per-category content source (Settings -> General -> Use content): where SFX/BGM/effects/
    // statuses/skills/mobs/NPC/chars load from — GRO.grf / UaRO archives, with the
    // ROM -> UARO -> GRO fallback cascade. Applied to the VFS live; persisted in game.cfg.
    // Normals toggle (Settings -> Video): 0 = off, 1 / 1.5 / 2 = relief scale. -1 = auto
    // (x1.5 on real GPUs, Off on a software rasterizer); resolved once at startup.
    float normalsMode() const { return normalsMode_; }
    void setSurface(bool depth, bool gloss);  // surface depth (parallax) and gloss of the ground and the models
    void setRockyCliffs(bool on);
    void setCarvedWalls(bool on);
    void setAnisotropic(bool on);
    int sunShadows() const { return sunShadows_; }  // -1 auto / 0 / 1
    void setSunShadows(int mode);
    void setWallLamps(bool on);
    void setNightWindows(bool on);
    void setSunRim(bool on);
    void setFarLook(bool haze, bool blur);
#if defined(__ANDROID__)
    static constexpr bool kSceneLook = false;  // its shaders have none of it
#else
    static constexpr bool kSceneLook = true;
#endif
    void setNormalsMode(float m);
    // UI scale (S.): 1.0 / 1.25 / 1.5 / 2.0 — enlarges all in-game UI (windows, panels,
    // buttons, fonts, minimap) by drawing the UI in a logical resolution = physical/scale.
    // Persisted in game.cfg.
    // In-game UI magnification (#134). "Auto" (default) derives it from the screen height so 4K/1440p
    // panels aren't tiny (S.): >1500px -> x2, >999px -> x1.5, else x1. A manual pick overrides Auto.
    float uiScale() const {
        if (uiScaleAuto_) {
#if defined(__ANDROID__)
            return 2.0f;  // phones: default the UI to x2 (a manual pick in Settings still overrides). (S.)
#else
            const int h = render_.height();
            return h > 1500 ? 2.0f : (h > 999 ? 1.5f : 1.0f);
#endif
        }
        return uiScale_;
    }
    bool uiScaleAuto() const { return uiScaleAuto_; }
    void setUiScale(float s) { uiScale_ = s; uiScaleAuto_ = false; saveConfig(); }  // manual pick disables Auto
    void setUiScaleAuto(bool a) { uiScaleAuto_ = a; saveConfig(); }

    // Gamepad control mode (#102/#115): true = pad-driven controls + glyphs are active. Auto-on at
    // startup when a pad is present, offered via a prompt on a mid-session connect, turned off manually
    // (General) or automatically when the last pad disconnects. Session state (not persisted).
    bool gamepadMode() const { return gamepadMode_; }
    // Entering gamepad mode defaults the follow-cam ON (S.: "камера лок должна включаться с режимом
    // геймпад"), but only on the off->on EDGE so the per-frame re-assert doesn't override a Back-button
    // toggle mid-session. cameraLockActive() no longer force-includes gamepadMode_ for the same reason.
    // Entering pad mode turns the follow-cam on -- unless the player set the camera lock by hand (S. 19.12:
    // «если вручную ставишь, то они сбиваться не должны»).
    void setGamepadMode(bool on) { if (on && !gamepadMode_ && !cameraLockUser_) cameraLock_ = true; gamepadMode_ = on; }
    // The Keyboard/Gamepad choice made in Settings: kept in game.cfg, a pad at startup no longer overrides it.
    void setControlModeUser(bool pad) { controlUser_ = pad ? 1 : 0; setGamepadMode(pad); saveConfig(); }
    int controlModeUser() const { return controlUser_; }  // -1 never chosen (auto), 0 keyboard, 1 gamepad

    // Gamepad stick-axis inversion (GamePad Setup, #102/#115): some pads (notably in DirectInput mode)
    // report a stick axis flipped (S.: Vader 5 Pro left-stick X reversed). Applied to the pad axes each
    // frame at the source, so movement / camera / cursor / menu-nav all read corrected values.
    // Persisted in game.cfg.
    bool padInvertLX() const { return padInvertLX_; }
    bool padInvertLY() const { return padInvertLY_; }
    bool padInvertRX() const { return padInvertRX_; }
    bool padInvertRY() const { return padInvertRY_; }
    void setPadInvert(bool lx, bool ly, bool rx, bool ry);

    // Mouse-look (RMB-drag camera orbit) options (ESC > General, S.). InvertX/Y flip the drag axes;
    // LockY freezes the pitch and only lets a drag change the azimuth while Ctrl/Shift is held.
    // Persisted in game.cfg.
    bool mouseInvertX() const { return mouseInvertX_; }
    bool mouseSmooth() const { return mouseSmooth_; }  // RMB orbit eased over ~9 ms (uaRO-HD), ESC>General
    void setMouseSmooth(bool on) { mouseSmooth_ = on; saveConfig(); }
    // Quick Spell (official /quickspell, /q1 /q2 /q3; S. 21.12: an option, off by default): a right click without a drag
    // casts the F9 slot; the mouse wheel casts F8 (up) / F7 (down) instead of zooming.
    bool quickSpell() const { return quickSpell_; }
    void setQuickSpell(bool on) { quickSpell_ = on; saveConfig(); }
    bool quickSpell2() const { return quickSpell2_; }
    void setQuickSpell2(bool on) { quickSpell2_ = on; saveConfig(); }
    // bProxy (S. 23.12): a bot (uOK210) attaches to the character in the game. The listener outlives a scene, so a
    // relogin keeps the bot; the settings stay in game.cfg, but it is off at every start.
    net::BProxy& bproxy() { return bproxy_; }
    // The built-in bot: a program of its own that plays over bproxy(), started from the bot window.
    bot::BotCore& botCore() { return botCore_; }
    struct BProxySettings {
        std::string ip = "127.0.0.1", login = "bLogin", password = "bPassword";
        int port = 6900;
    };
    const BProxySettings& bproxySettings() const { return bproxySettings_; }
    void setBProxySettings(BProxySettings s) { bproxySettings_ = std::move(s); saveConfig(); }
    bool noviceCard() const { return noviceCard_; }  // the novice's "What next?" card (uaRO-HD)
    void setNoviceCard(bool on) { noviceCard_ = on; saveConfig(); }
    bool redCell() const { return redCell_; }  // red square under the mouse on a cell you can't walk to (uaRO-HD)
    void setRedCell(bool on) { redCell_ = on; saveConfig(); }
    // Damage numbers: 0 = as in the game, 1 = black outline, 2 = gold (uaRO-HD 3.0.25, S. 2026-12-13)
    int dmgStyle() const { return dmgStyle_; }
    // Buff icons next to party members in the Party list (uaRO-HD 3.0.25 "Бафы на панели группы"; on = All)
    bool partyBuffs() const { return partyBuffs_; }
    // A skill key casts at once on the monster / player / cell under the mouse, no aiming click (uaRO-HD 3.0.25)
    bool skillOnCursor() const { return skillOnCursor_; }
    // Map change without the loading screen (uaRO-HD 3.0.25): the old map stays on screen while the next one loads.
    // Costs memory: both maps' textures live at once for the load (see GameScene::changeMap).
    bool seamlessWarp() const { return seamlessWarp_; }
    // Seamless warps (S. 2026-12-15): the map behind a portal the player walks up to is prepared in the
    // background and the one left behind is kept, so a walk through a portal shows no loading screen. PC only
    // (S.: "это для пк, а для консолей и андроида не нужно"); game.cfg "warpprefetch 0" turns it off.
    bool warpPrefetch() const { return kWarpPrefetchPlatform && warpPrefetch_; }
    void setSeamlessWarp(bool on) { seamlessWarp_ = on; saveConfig(); }
    // The neighbour maps' loading can be turned off in Settings (S. 16.12: for weak PCs); only where it runs at all.
    bool warpPrefetchAvailable() const { return kWarpPrefetchPlatform; }
    bool warpPrefetchOn() const { return warpPrefetch_; }
    void setWarpPrefetch(bool on) { warpPrefetch_ = on, warpPrefetchUser_ = true; saveConfig(); }
    // Until the player sets it himself: off on a PC under 1.5 GB of video memory or 4 GB of RAM (S. 17.12). Once the
    // driver has reported its memory (a few frames in); no-op after the first call.
    void applyLowSpecPrefetchDefault();
    // First run on a PC/Mac with a screen under Full HD or a video card under 1 GB: textures and sprites 1k (S. 21.12).
    // Only while the player's settings/game.cfg names no quality; called by the patcher (before it fetches the packs)
    // and again in the game (video memory is reported after the first frames).
    void applyLowSpecQualityDefault();
    // Footprints on sand behind walking units (uaRO-HD 3.0.25).
    bool footprints() const { return footprints_; }
    void setFootprints(bool on) { footprints_ = on; saveConfig(); }
    void setSkillOnCursor(bool on) { skillOnCursor_ = on; saveConfig(); }
    void setPartyBuffs(bool on) { partyBuffs_ = on; saveConfig(); }
    void setDmgStyle(int s) { dmgStyle_ = std::clamp(s, 0, 2); saveConfig(); }
    // uaRO-HD "Цифры урона": 12K for 10000+, hide MISS (the game's /miss), opacity 30-100 %, motion
    // (0 as in game, 1 straight up, 2 sideways, 3 scattered round the target)
    // uaRO-HD Tab rules (walk-mode Tab / Space auto-target)
    bool tabNotOthers() const { return tabNotOthers_; }
    void setTabNotOthers(bool on) { tabNotOthers_ = on; saveConfig(); }
    bool tabSkipPlants() const { return tabSkipPlants_; }
    void setTabSkipPlants(bool on) { tabSkipPlants_ = on; saveConfig(); }
    // Memory limits (S. 17.12): the share of the PC's physical RAM / the GPU's memory the client may use: 95 (Max),
    // 65 or 35 %. Over it the client trims its caches and the maps held beside the current one.
    // BC1/BC3 compression of map textures at load (S. 17.12); on by default, off = RGBA8 as before
    bool texCompress() const { return texCompress_; }
    void setTexCompress(bool on) { texCompress_ = on; applyTexCompress(); saveConfig(); }
    void applyTexCompress();
    int maxRamPct() const { return maxRamPct_; }
    int maxVramPct() const { return maxVramPct_; }
    void setMaxRamPct(int p) { maxRamPct_ = p; saveConfig(); }
    void setMaxVramPct(int p) { maxVramPct_ = p; saveConfig(); }
    bool tabSkipPassive() const { return tabSkipPassive_; }
    bool healLowest() const { return healLowest_; }
    u8 allNames() const { return allNames_; }  // uaRO-HD names over everyone: 1 mobs 2 NPCs 4 players 8 companions
    u8 overheadBars() const { return overBars_; }  // uaRO-HD: 1 ours, 2 party, 4 numbers, 8 10 % ticks, 16 hide at full
    u8 cardExtras() const { return cardExtras_; }  // uaRO-HD target card: 1 whom it hits, 2 boss frame
    bool partyFrames() const { return partyFrames_; }  // uaRO-HD: RMB on a party member pulls out its frame
    bool equipCompare() const { return equipCmp_; }  // uaRO-HD: a bag equip's card shows its bonuses vs the worn one
    bool expNumbers() const { return expNumbers_; }  // the experience gained, over the killed monster
    void setExpNumbers(bool on) { expNumbers_ = on; saveConfig(); }
    void setEquipCompare(bool on) { equipCmp_ = on; saveConfig(); }
    void setPartyFrames(bool on) { partyFrames_ = on; saveConfig(); }
    void setCardExtras(u8 m) { cardExtras_ = m; saveConfig(); }
    void setOverheadBars(u8 m) { overBars_ = m; saveConfig(); }
    void setAllNames(u8 m) { allNames_ = m; saveConfig(); }
    void setHealLowest(bool on) { healLowest_ = on; saveConfig(); }
    void setTabSkipPassive(bool on) { tabSkipPassive_ = on; saveConfig(); }
    bool nextAfterKill() const { return nextAfterKill_; }
    void setNextAfterKill(bool on) { nextAfterKill_ = on; saveConfig(); }
    bool tabMvpFirst() const { return tabMvpFirst_; }
    void setTabMvpFirst(bool on) { tabMvpFirst_ = on; saveConfig(); }
    bool partyMarks() const { return partyMarks_; }  // uaRO-HD: middle button marks for the party
    void setPartyMarks(bool on) { partyMarks_ = on; saveConfig(); }
    bool smoothCamera() const { return smoothCam_; }  // uaRO-HD: turn, tilt and zoom ease to where they're led
    void setSmoothCamera(bool on) { smoothCam_ = on; saveConfig(); }
    bool cameraFade() const;  // models in front of the camera fade (S. 20.12: can be off)
    void setCameraFade(bool on);
    bool serverPosRing() const { return srvRing_; }  // uaRO-HD: ring where the server sees us when a cell off
    void setServerPosRing(bool on) { srvRing_ = on; saveConfig(); }
    bool mobCastNames() const { return mobCasts_; }  // uaRO-HD: skill, name and seconds over casting monsters
    void setMobCastNames(bool on) { mobCasts_ = on; saveConfig(); }
    bool clockUnderMinimap() const { return clock_; }
    void setClockUnderMinimap(bool on) { clock_ = on; saveConfig(); }
    bool dmgShort() const { return dmgShort_; }
    void setDmgShort(bool on) { dmgShort_ = on; saveConfig(); }
    bool dmgNoMiss() const { return dmgNoMiss_; }
    void setDmgNoMiss(bool on) { dmgNoMiss_ = on; saveConfig(); }
    int dmgAlpha() const { return dmgAlpha_; }
    void setDmgAlpha(int a) { dmgAlpha_ = std::clamp(a, 30, 100); saveConfig(); }
    int dmgMotion() const { return dmgMotion_; }
    void setDmgMotion(int m) { dmgMotion_ = std::clamp(m, 0, 3); saveConfig(); }
    bool mouseInvertY() const { return mouseInvertY_; }
    bool mouseLockY()   const { return mouseLockY_; }
    void setMouseLook(bool ix, bool iy, bool lockY);

    // Swap strafe/turn between the sticks (S.): default = left stick moves (fwd/back + strafe), right
    // stick X turns. When on, TURN moves to the left stick X and STRAFE to the right stick X (tank
    // controls: left stick fwd/back + turn, right stick strafe). Persisted in game.cfg.
    bool padSwapTurnStrafe() const { return padSwapTurnStrafe_; }
    void setPadSwapTurnStrafe(bool on) { padSwapTurnStrafe_ = on; saveConfig(); }

    // Gamepad turn sensitivity (S.): 1..10, default 10 = the current turn cadence; lower = the 45-deg
    // turn steps come slower, so a stick touch rotates the char by fewer degrees. Persisted in game.cfg.
    int padRotateSens() const { return padRotateSens_; }
    void setPadRotateSens(int s) { padRotateSens_ = s < 1 ? 1 : (s > 10 ? 10 : s); saveConfig(); }

    // Sprite-animation frame interpolation (S.): smoothly tween each .act layer's transform
    // (pos/scale/alpha) between the current and next frame instead of snapping. Two independent
    // toggles -- characters/mobs vs effects -- both OFF by default (identical to the old look).
    // Persisted in game.cfg. The bitmap still switches at the frame boundary (no ghosting).
    bool animInterp() const { return animInterp_; }
    bool fxInterp() const { return fxInterp_; }
    void setAnimInterp(bool on) { animInterp_ = on; saveConfig(); }
    void setFxInterp(bool on) { fxInterp_ = on; saveConfig(); }

    // Gamepad haptics (#102/#115, S.): each event has its own on/off toggle in GamePad Setup, all
    // default ON. Persisted in game.cfg (keys rumbdmg/rumbkill/rumblvl/rumbmenu/rumbdeath/rumbcrit).
    bool rumbleDamage() const { return rumbleDamage_; }   // taking damage -> short buzz
    bool rumbleKill() const { return rumbleKill_; }       // killing a mob/player -> normal buzz
    bool rumbleLevel() const { return rumbleLevel_; }     // base/job level-up -> long buzz
    bool rumbleMenu() const { return rumbleMenu_; }       // menu confirm -> light tick
    bool rumbleDeath() const { return rumbleDeath_; }     // own death -> double tick
    bool rumbleCrit() const { return rumbleCrit_; }       // own critical hit -> single tick
    void setRumbleDamage(bool on) { rumbleDamage_ = on; saveConfig(); }
    void setRumbleKill(bool on) { rumbleKill_ = on; saveConfig(); }
    void setRumbleLevel(bool on) { rumbleLevel_ = on; saveConfig(); }
    void setRumbleMenu(bool on) { rumbleMenu_ = on; saveConfig(); }
    void setRumbleDeath(bool on) { rumbleDeath_ = on; saveConfig(); }
    void setRumbleCrit(bool on) { rumbleCrit_ = on; saveConfig(); }
    // Fire the gamepad motors now (used by GameScene's rumble scheduler).
    void padRumble(unsigned short lo, unsigned short hi, unsigned int ms) { platform_.rumble(lo, hi, ms); }

    ContentSource contentMode(ContentCategory c) const {
        return contentModes_[static_cast<usize>(c)];
    }
    void setContentMode(ContentCategory c, ContentSource s);

    // Last account name typed at the login screen, remembered across runs so it doesn't have to be
    // retyped every time (S.). Only the account name is stored -- never the password. Persisted in
    // settings/game.cfg.
    const std::string& lastLogin() const { return lastLogin_; }
    void setLastLogin(const std::string& login);
    // Auto-reconnect after a network drop (S. 2026-11-23, from uaRO HD): the char to enter again once the login
    // and char-select scenes are back (0 = none) and how many tries in a row (reset after a while in game).
    u32 autoRelogChar = 0;
    int autoRelogTries = 0;

    // Content quality (#71 rework): "1k" | "4k" | "" (= platform default). Read by the patcher to pick
    // <q>/texture.zip and <q>/sprite.zip; a change applies on the NEXT client start (re-download +
    // remount). Set from the ESC "Quality content" toggles.
    const std::string& textureQuality() const { return textureQuality_; }
    const std::string& spriteQuality() const { return spriteQuality_; }
    void setTextureQuality(const std::string& q) { textureQuality_ = q; saveConfig(); applyUpscale(); }
    void setSpriteQuality(const std::string& q) { spriteQuality_ = q; saveConfig(); applyDyeGuide(false); applyUpscale(); }

    // General settings (#104). gameMode: 0 = Kbd+Mouse, 1 = TouchScreen, 2 = GamePad (UI layout).
    const std::string& language() const { return language_; }
    // The start-up question (S. 29.12): the system's language when the client has it but shows another one, else "".
    std::string languageOffer() const;
    void answerLanguageOffer(const std::string& code, bool never);  // "" = no change; never = do not ask any more
    static std::string languageText(const std::string& code);  // texts/<code>.cfg as a whole, disk before embedded
    int gameMode() const { return gameMode_; }
    bool touchMode() const { return gameMode_ == 1; }  // touchscreen control scheme (#102/#114)
    bool cameraLock() const { return cameraLock_; }
    void setCameraLock(bool on) { cameraLock_ = on; cameraLockUser_ = true; saveConfig(); }  // Back-button toggle (gamepad) + persist
    // Camera Lock is on whenever explicitly enabled, OR the game mode is GamePad (UI layout), OR the
    // gamepad CONTROL mode is active (S.: Camera Lock must turn on together with gamepad mode). Drives
    // the close, low, behind-the-character follow-cam.
    bool cameraLockActive() const { return cameraLock_ || gameMode_ == 2; }
    void setGeneral(const std::string& language, int gameMode, bool cameraLock);

    // Show/hide the OS cursor (the game scene hides it to draw the RO cursor sprite).
    void setCursorVisible(bool v) { platform_.setCursorVisible(v); }

private:
    Platform platform_;
    RenderDevice render_;
    SpriteBatch sprites_;
    Font font_;
    ui::UiSkin uiSkin_;
    ItemDb itemDb_;
    bool itemDbRead_ = false;  // read once at start, after the language is known
    GrfData grfData_;
    SceneStack scenes_;
    AssetRegistry warm_;  // the warm cache (cache/warm/): the VFS path records
    Vfs vfs_;
    Audio audio_;
    InputState input_;
    std::string assetDir_;
    std::string dataDir_;  // resolved data.ini/GRF root; kept so the patcher can remount the VFS
    std::string selfExePath_;  // argv[0] (patcher self-update)
    net::Session session_;
    net::ClientInfo clientInfo_;
    bool quitRequested_ = false;  // set by requestQuit(); breaks the main loop
    // Console lifecycle (suspend/resume). Desktop never leaves Running (DesktopConsoleServices
    // is a no-op), so the pause branch below is dead weight there -- it exists so a console
    // backend can halt the frame + audio when the OS sleeps the title. (console-port-prep)
    AppLifecycle lifecycle_ = AppLifecycle::Running;

    float masterVol_ = kPcMacDefaults ? 0.2f : 1.0f, bgmVol_ = kPcMacDefaults ? 0.3f : 1.0f,
          sfxVol_ = kPcMacDefaults ? 0.3f : 1.0f;  // sound config (PC/Mac 20/30/30%, else 100%) (#104)
    double resizedAt_ = -1.0;  // seconds (frame clock) of the last window resize: the reset is applied again after it
    int resizeAgain_ = 0;      // the re-reset steps still to come (4: nudge, restore at 0.3 s; nudge, restore at 1 s)
    int frameLatency_ = 0;  // frames queued ahead of the GPU, 0 = default (game.cfg `latency`)
    int refreshHz_ = 0;  // full screen's refresh rate, 0 = the desktop's (game.cfg `refresh`)
    bool fullscreen_ = kPcMacDefaults, vsyncOn_ = true;  // video config: full screen on PC/Mac, else windowed; vsync on (#104)
    // Windows and Linux desktops: the sprite / effect frame interpolation on by default (S. 2026-11-23; the 60 fps
    // default of then is back to 30, S. 2026-11-24); elsewhere no interpolation, as before.
#if (defined(_WIN32) && !defined(CLIENT_UWP)) || (defined(__linux__) && !defined(__ANDROID__) && !defined(CLIENT_CONSOLE))
    static constexpr bool kDesktopDefaults = true;
#else
    static constexpr bool kDesktopDefaults = false;
#endif
    // PC (Windows, x64 Linux) and Mac: S.'s own game.cfg as the defaults of a first run (S. 2026-12-17: «хочу что бы
    // эти настройки были в дефолте для пк и мак») -- quieter sound, full screen, rays, AO, x2 render scale, relief
    // x2, xBR, MSAA x2, full-size textures, 4k textures / 2k sprites. Saved choices still win.
#if (defined(_WIN32) && !defined(CLIENT_UWP)) || (defined(__linux__) && defined(__x86_64__) && !defined(__ANDROID__) && \
     !defined(CLIENT_CONSOLE)) || (defined(__APPLE__) && !(TARGET_OS_IOS || TARGET_OS_SIMULATOR))
    static constexpr bool kPcMacDefaults = true;
#else
    static constexpr bool kPcMacDefaults = false;
#endif
#if defined(__APPLE__) && !(TARGET_OS_IOS || TARGET_OS_SIMULATOR)
    static constexpr bool kWarpPrefetchPlatform = true;   // macOS
#else
    static constexpr bool kWarpPrefetchPlatform = kDesktopDefaults;  // Windows (not UWP/Xbox), Linux (not Android)
#endif
    // fps cap: 60 on PC / Mac (S. 20.12), 30 elsewhere (S. 2026-11-24); world trilinear, objects bilinear
    int fpsLimit_ = kPcMacDefaults ? 60 : 30, worldFilter_ = 2, objFilter_ = kPcMacDefaults ? 2 : 1;
    std::string language_ = "en";  // UI language ISO code; loads texts/<code>.cfg (#104 i18n)
    bool langAsk_ = true;          // the start-up question about the language (its box "do not ask again" = false)
    int gameMode_ = 0;                   // 0 = Kbd+Mouse, 1 = TouchScreen, 2 = GamePad
    bool cameraLock_ = false;            // behind-the-character follow-cam (Settings) (#104)
    bool cameraLockUser_ = false;        // set by hand: pad mode no longer forces it on (S. 19.12)
    int controlUser_ = -1;               // Keyboard/Gamepad chosen in Settings (-1 = auto by the pad)
    float brightness_ = 0.5f, contrast_ = 0.5f;  // video grade, 0.5 = neutral (S.)
    bool hdr_ = false;                           // HDR offscreen + ACES tonemap (#111)
    int godrayMode_ = kPcMacDefaults ? 2 : 0;                         // volumetric light: 0 off, 1 glow, 2 rays (#117)
    int bloom_ = 1;                              // bloom soft glow: 0 off / 1 on; default on (#bloom)
    int ao_ = kPcMacDefaults ? 1 : 0;                                 // ambient occlusion: 0 off / 1 on; default OFF (#ao)
    float fsr_ = kPcMacDefaults ? 2.0f : 1.0f;                           // FSR1 upscale factor, 1 = off (#111)
    float normalsMode_ = -1.0f;                  // Normals toggle; -1 = auto default
    int surfDepth_ = -1, surfGloss_ = -1;        // surface depth / gloss: 0 / 1, -1 = auto (on for a PC with a real GPU)
    int carvedWalls_ = -1;                       // Carved Walls: 0 / 1, -1 = auto (as surface depth)
    bool autoScale_ = kPcMacDefaults;
    int sunShadows_ = -1;                        // the sun's live shadows: 0 / 1, -1 = auto (on until the GPU is busy)
    int nightWindows_ = -1;                      // the towns' windows lit at night: 0 / 1, -1 = auto (as the lamps)
    int wallLamps_ = -1, sunRim_ = -1;           // lamps on the houses, the figures' bright edge: 0 / 1, -1 = auto (as surface depth)
    int farHaze_ = 0, farBlur_ = 0;              // the haze and the soft background far off
    int aniso_ = -1;                             // Anisotropic Filtering: 0 / 1, -1 = auto (as surface depth)
    int rockyCliffs_ = -1;                       // Rocky Cliffs: 0 / 1, -1 = auto (as surface depth)
    int waterReflect_ = -1;                      // water reflections: 0 off/1 light/2 ssr/3 planar; -1 = auto (#water)
    int grassEnabled_ = -1;                      // ground grass: 0 off / 1 on; -1 = auto (#grass)
    int grassWind_ = 1;                          // grass wind sway: 0 off / 1 on; default on (#grasswind)
    int grassFlowers_ = 1;                       // grass flowers: 0 off / 1 on; default on (#grassflowers)
    int fxWeather_ = 1;                          // ambient weather fall on/off; default on
    int fxFireflies_ = 1;                        // ambient fireflies on/off; default on
    int fxSmoke_ = 1;                            // ambient chimney smoke on/off; default on
    int fxSparkle_ = 1;                          // ambient sparkle on/off; default on
    int fxButterflies_ = 1;                      // atmospheric butterflies on/off; default on (#fxlife)
    int fxMotes_ = 1;                            // atmospheric dust motes on/off; default on (#fxlife)
    int waterRipples_ = 1;                       // animated water ripple on/off; default on (#waterripples)
    int fxWaterTrail_ = 1;                        // water wake trails on/off; default on (#watertrail)
    mutable int upscaleHw_ = -1;  // upscaleEligible's hardware check, once known (-1 = not measured yet)
    mutable double upscaleRamGb_ = 0.0, upscaleVramGb_ = 0.0;  // the PC's RAM, what the video driver granted then
    int lazyUpscale_ = -1;    // -1 = the default: on where the build has the upscale (S. 20.12)
    int upscaleEngine_ = 0;    // game.cfg `upscaleengine`
    int upscaleScale_ = 0;     // the lazy upscale's factor: 2 / 4 / 8 as chosen, 0 = the default (upscaleAuto_)
    int upscaleAuto_ = 4;  // the default factor for the display (applyUpscale)
    int upscaleCacheGb_ = 180;
    [[noreturn]] void videoLost();
    void growUpscaleCache();       // once a minute: 95 % full -> the next step if the disk has room (S. 20.12)
    bool upscaleGrowLogged_ = false;  // "no room to grow" said once  // the upscale cache on disk, GB (S. 20.12: 30/60/100/200, default 60)
    void applyUpscale();
    int xbr_ = kPcMacDefaults ? 1 : 0;                                // xBR 4x texture upscale: 0 off / 1 on; default OFF (#xbr)
    int charDye_ = -1;  // -1 = unsaved: on for desktop, off for Android/Switch
    int lod_ = -1;                               // object LOD radius: 0 off/25/40/60/80; -1 = auto (#lod)
    int msaa_ = kPcMacDefaults ? 2 : 4;                               // backbuffer MSAA samples 0/2/4 (0 on the Switch profile)
    int texMaxDim_ = kPcMacDefaults ? 0 : 2048;  // texture size cap, 0 = full; 2048 by default (S. 2026-11-24: 4k packs scaled down in the game), 512 on the Switch profile
    bool liveLoading_ = false;                   // markLiveLoading() this frame
    int hitchMs_ = 20;                           // log frames whose work took >= this many ms, 0 = off ("hitchms"; 0.0.135 wrote "hitchlog" 40, now ignored)
    int perfLogSec_ = 10;                        // perf log line period in seconds, 0 = off ("perflog")
    // On-screen perf counter in the top-left corner: fps, the process's RAM and its CPU load (S. 2026-11-23).
    // Refreshed once a second; "showperf 0" in settings/game.cfg hides it.
    int showPerf_ = 1;
    // Graphics backend (S. 2026-11-23): RenderConfig::renderer codes, "renderer N" in settings/game.cfg. Read
    // before the device starts (readEarlyConfig); a change applies on the next start.
    int renderer_ = 0;
    int rendererStarted_ = 0;  // the code the device was started with
    int rendererAsked_ = -1;   // picked in the start-up box (S. 19.12), -1 = not asked
    void readEarlyConfig();
    // "Auto" renderer (S. 2026-11-23): Vulkan first, then the next best; a backend whose run did not end cleanly
    // (crash) is marked in autobad and skipped from then on. Returns the RenderConfig::renderer code to start.
    int pickAutoRenderer();
    bool bgMarkerGone_ = false;  // Android: the Auto renderer marker removed on the first backgrounding
    int autoBad_ = 0;  // bit per renderer code: crashed under Auto
    // the sprite quality of the pack on disk (detect) + the 1k dye guide for 2k/4k sprites (or none)
    void applyDyeGuide(bool detect = true);
    std::vector<std::string> contentDirs_;  // the content folders of the last mount
    std::string dyeGuideApplied_;
    std::string origTexturesApplied_;  // the pack of original textures opened (patcher kOrigTexturesDest)
    bool dyeGuideDone_ = false;
    bool configLoaded_ = false;
    std::string perfOverlayText_;
    PerfNow perfNow_;
    void drawPerfOverlay();
    float uiScale_ = 1.0f;                       // in-game UI magnification (#134)
    bool uiScaleAuto_ = true;                     // derive uiScale from screen height (S.: default Auto)
    bool gamepadMode_ = false;                   // pad-driven control mode active (#102/#115)
    bool keyboardTapped_ = false;                // the focused field was tapped: the OS keyboard is up in gamepad mode too
    bool padInvertLX_ = false, padInvertLY_ = false;  // stick-axis inversion (GamePad Setup, #102/#115)
    bool padInvertRX_ = false, padInvertRY_ = false;
    bool mouseInvertX_ = false, mouseInvertY_ = false, mouseLockY_ = false;
    bool noviceCard_ = true;
    bool redCell_ = false;     // off by default, like uaRO-HD (S. 2026-12-10)
    int dmgStyle_ = 0;         // 0 game / 1 outline / 2 gold
    bool dmgShort_ = false, dmgNoMiss_ = false, clock_ = false, mobCasts_ = false, srvRing_ = false, smoothCam_ = false, partyMarks_ = false;
    bool tabNotOthers_ = false, tabSkipPlants_ = false, tabMvpFirst_ = false;
    bool tabSkipPassive_ = false, nextAfterKill_ = false;
    bool healLowest_ = false;
    u8 allNames_ = 0, overBars_ = 0, cardExtras_ = 0;
    bool expNumbers_ = true;
    bool partyFrames_ = false, equipCmp_ = false;  // uaRO-HD: Heal / Potion Pitcher keys go to the lowest-HP party member
    int maxRamPct_ = 95, maxVramPct_ = 95;
    bool texCompress_ = true;  // uaRO-HD: Tab skips passive monsters / next target on a kill
    int dmgAlpha_ = 100, dmgMotion_ = 0;
    bool partyBuffs_ = true;   // party list buff icons, on by default like uaRO-HD
    bool skillOnCursor_ = false;  // off by default, like uaRO-HD
    bool seamlessWarp_ = false;   // off by default, like uaRO-HD
    bool warpPrefetch_ = true;    // see warpPrefetch()
    bool warpPrefetchUser_ = false;  // set in Settings (game.cfg "warpprefetchuser 1"): no low-spec default over it
    bool lowSpecChecked_ = false;
    bool qualityPinned_ = false;     // settings/game.cfg had texquality / sprquality at start
    bool lowSpecQualityDone_ = false;  // lowered to 1k this session
    bool footprints_ = true;
    bool mouseSmooth_ = true;  // RMB camera-orbit options (ESC>General)
    net::BProxy bproxy_;
    bot::BotCore botCore_;
    BProxySettings bproxySettings_;
    bool quickSpell_ = false, quickSpell2_ = false;  // /quickspell: RMB -> F9, wheel -> F7/F8 (off by default)
    bool animInterp_ = kDesktopDefaults, fxInterp_ = kDesktopDefaults;  // sprite frame interpolation toggles (S.)
    bool padSwapTurnStrafe_ = true;                   // swap turn/strafe between the sticks (S.: default on)
    int padRotateSens_ = 5;                           // gamepad turn sensitivity 1..10 (S.: default 5)
    // Gamepad rumble per-event toggles (S.), all default ON:
    bool rumbleDamage_ = true, rumbleKill_ = true, rumbleLevel_ = true;
    bool rumbleMenu_ = true, rumbleDeath_ = true, rumbleCrit_ = true;
    std::array<ContentSource, kContentCategories> contentModes_{
        ContentSource::Uaro, ContentSource::Uaro, ContentSource::Uaro,
        ContentSource::Uaro, ContentSource::Uaro, ContentSource::Uaro,
        ContentSource::Uaro, ContentSource::Uaro, ContentSource::Uaro};  // Use content (per category)
    std::string lastLogin_;                      // remembered account name for the login field (S.)
    std::string textureQuality_ = kPcMacDefaults ? "4k" : "";                 // "1k"/"4k"/"" content quality (#71); "" = platform default
    std::string spriteQuality_ = kPcMacDefaults ? "2k" : "";
    void loadConfig();      // read settings/game.cfg at startup and apply to audio_ + video
    void mountGameData();   // mount data/ + data.ini GRFs into vfs_ (call after vfs_.clear() to remount)
    void applyVolumes();    // push the three volumes into audio_
    void applyVideo();      // push fullscreen + vsync to the window/render device
    void loadLanguage();    // load texts/<language_>.cfg into the i18n table
};

} // namespace uaro
