#pragma once
#include <atomic>
#include <string>

#include "core/Types.hpp"

namespace uaro {

// What the picture's parts cost the GPU here (/gputest, S. 26.12): Application leaves them out one after another, a few
// seconds each, and logs the time saved.
struct GpuTest {
    enum Part { Grass = 1, InnerLeaves = 2, Leaves = 4, Cuts = 8, Depth = 16, Models = 32, Gloss = 64, NearFirst = 128, Solid = 256, SolidGround = 512, Aniso = 1024,
                Shadows = 2048, Lamps = 4096, Rim = 8192, Far = 16384 };
    int off = 0;         // the parts left out now
    bool ask = false;    // the command was given
    bool on = false;     // under way
    std::string report;  // for the chat, when done
    bool without(int part) const { return (off & part) != 0; }
};
inline GpuTest g_gpuTest;

// Texture-filter modes chosen in Setup Video (#104), read by the ground (world) and actor-sprite
// (objects) draw paths to override their bgfx sampler at draw time. 0 = disabled (nearest/point,
// crisp pixels), 1 = bilinear, 2 = trilinear. Without mipmaps (RO sprites/ground have none) 1 and 2
// are visually the same linear filter; the distinction is kept for the UI and future mipmapped art.
// Defaults match the Setup Video defaults: world = trilinear, objects = bilinear.
inline int g_worldFilterMode = 2;
inline int g_objectFilterMode = 1;
// Anisotropic filtering of the ground and the models (S. 30.12, Settings -> Video): textures at a slant stay sharp. bgfx
// has one level for all, 1 or the card's most (RenderDevice::setAnisotropy); the default is Application's.
inline bool g_anisotropic = false;

// Normals toggle (Settings -> Video -> Normals: Off/x1/x1.5/x2). The luminance normal maps
// are GENERATED at the x2 base; this factor scales the bump in-shader (u_nrmParams.y /
// u_spriteLight.w), so switching is instant with no texture regeneration. 0 = off,
// 0.5 = x1, 0.75 = x1.5 (default on real GPUs), 1.0 = x2.
inline float g_normalsFactor = 0.75f;

// Surface depth (parallax occlusion mapping) and gloss of the ground and the models (S. 25.12, Settings -> Video), both
// read out of the colour texture in the shader (relief.sh); they need Normals on. u_nrmParams.z = the relief from its
// lowest to its highest point in world units (a cell is 1), .w = the highlight's strength.
inline bool g_surfaceDepth = false;
// The walls and roofs near the player really cut (world/ReliefCut, S. 25.12); needs Normals too. The default is Application's.
inline bool g_carvedWalls = false;
inline bool g_surfaceGloss = false;
// S. 30.12 «более 3д», Settings -> Video; the defaults are Application's. The sun's live shadows (Application turns them on
// and off itself on "auto"), the lamps' light on the houses, the bright edge of the figures towards the sun, the haze and
// the soft background far off.
inline bool g_sunShadows = false;
inline bool g_wallLamps = false;
inline bool g_nightWindows = false;  // the towns' windows lit at night (S. 2027-01-01)
inline bool g_sunRim = false;
inline bool g_farHaze = false;
inline bool g_farBlur = false;
inline float surfaceDepth(bool model) { return !g_surfaceDepth || g_gpuTest.without(GpuTest::Depth) ? 0.0f : model ? 0.07f : 0.12f; }
// The ground's weaker (S. 26.12: the glint on the paving «ярковат ... чуток послабить»).
inline float surfaceGloss(bool model) { return !g_surfaceGloss || g_gpuTest.without(GpuTest::Gloss) ? 0.0f : model ? 1.0f : 0.65f; }

// Grass (#grass, Settings -> Video). g_grassEnabled toggles the ground-grass billboards; the Normals
// level drives their HEIGHT as a fraction of character height (S.: x1 = 20%, x1.5 = 30%, x2 = 40%).
// Read by GrassRenderer each frame; a height change triggers a cheap mesh rebuild.
inline bool g_grassEnabled = true;
inline float g_grassHeightFrac = 0.20f;  // 0.20 / 0.30 / 0.40

// Grass wind sway (#grasswind, Settings -> Video). Sways the grass blade tips with one slow world wind
// (vs_grass). Default on; off holds the blades still (amplitude 0) with no other cost. Read by
// GrassRenderer each frame.
inline bool g_grassWind = true;

// Grass flowers (#grassflowers, Settings -> Video). Scatters bright flower heads through the grass (a
// subset of tufts get a coloured tip). Default on; a change triggers a cheap grass-mesh rebuild.
inline bool g_grassFlowers = true;

// Ambient / weather particle toggles (Settings -> Video). Each gates one family of coded ambient
// particles in GameScene::updateAmbientFx; all default on. Off simply stops that family emitting (the
// already-live particles finish their life), so toggling is instant and costs nothing when off.
inline bool g_fxWeather = true;    // server weather fall: rain / snow / sakura / leaves
inline bool g_fxFireflies = true;  // wandering warm fireflies (map emitter id 45)
inline bool g_fxSmoke = true;      // chimney smoke puffs (map emitter id 44)
inline bool g_fxSparkle = true;    // white sparkle glints (map emitter id 165)
inline bool g_fxButterflies = true;// wandering coloured butterflies drifting around the player (outdoor)
inline bool g_fxMotes = true;      // soft floating dust/pollen motes catching the light (outdoor)

// Animated water surface ripple (#waterripples, Settings -> Video). A tiny time-driven UV wobble so the
// water shimmers; applies in all reflection modes. Default on; off is byte-identical to the classic look.
inline bool g_waterRipples = true;

// Water wake trails (#watertrail, Settings -> Video). Flat expanding ripple rings spawned at the feet of
// moving units that stand on a water cell (coded particles in GameScene::updateAmbientFx). Self-gating:
// maps with no underwater cells spawn nothing. Default on.
inline bool g_fxWaterTrail = true;

// xBR 4x texture upscale (#xbr, Settings -> Video). Sharpens sprite frames and ground tiles with the xBR
// pixel-art scaler at load. Default OFF (unlike the other effects): it multiplies texture memory and
// decode cost ~16x, which can stutter or exhaust VRAM on weaker GPUs, so it is opt-in. Read where a
// just-decoded frame/tile is uploaded; a change applies as caches refill (on map / appearance re-load).
inline bool g_xbrUpscale = false;
// Lazy neural x2 upscale of sprite frames (S. 20.12, src/upscale): set by Application (setting on, PC build with
// ncnn, sprites above 1k). A frame drawn gets queued; its x2 replaces the plain / xBR texture when ready.
inline bool g_upscaleSprites = false;
// The same for the current map's ground textures (textures above 1k).
inline bool g_upscaleTextures = false;
// Character dye (S. 2026-11-21): hair/clothes dye colours on PCs. Off = every PC in its sprite's own colours, no
// palette read and no 2k recolour (lighter; default off on Android and the Switch).
inline bool g_charDye = true;

// LOD (#lod, Settings -> Video, for Switch/Android perf). 0 = off (draw every RSM object); else the
// world-unit RADIUS around the player within which objects are drawn. With LOD on, objects in the rear
// 180° (behind the player relative to the camera's view direction) are also skipped. Read by
// ModelRenderer each frame.
// Models between the camera and the player fade to see-through (Settings -> General -> Camera; on by default).
// Off (S. 20.12, a player found it distracting): they stay opaque. Camera Lock's x-ray is separate.
inline bool g_cameraFade = true;
inline float g_lodRadius = 0.0f;  // 0 off / 25 / 40 / 60 / 80
// Neighbour maps' detail, 0.25..1 (S. 21.12 «да»: on a 780M the main pass took 20-60 ms with the neighbours drawn).
// Set each frame by Application from the game's own GPU time: it sinks while a frame's GPU work runs past the vsync
// budget and climbs back while there is room. It shortens the distances past which a neighbour draws only its bigger
// models and its grass; the current map is never touched. 1 = as before.
inline float g_neighborDetail = 1.0f;
// The same for the fine detail round the player: how far the relief, the gloss, the thick crowns and the full grass tufts
// reach, 1 = all of it, 0 = none (S. 26.12). Both set by Application through render/DetailGovernor.
inline float g_nearDetail = 1.0f;
// u_nrmParams.x of a surface with a normal map: the relief's and the gloss's reach from the player, world units
// (25 = 50 cells); never under 1, for 0 means no normal map.
inline float reliefReach() { return g_nearDetail > 0.04f ? 25.0f * g_nearDetail : 1.0f; }
// What of the neighbour maps is drawn (was the measuring switch /nbdbg, removed for the release; S. 21.12: 4 portal neighbours took GPU frames
// to 40-85 ms with their models and grass already cut): 1 ground, 2 models, 4 grass, 8 water. Not saved.
inline int g_neighborDrawMask = 15;
// A neighbour map's models drawn only this near the player (world units; 450 = 900 map cells), narrowed down to 150 (300
// cells) while the GPU is overloaded (S. 21.12 «делай порог моделей соседа»; GameScene::drawNeighbours).
inline float g_neighborModelFar = 450.0f;
// What the neighbours' models cost, by the distance from the player (map cells: <100, <300, <600, more): placements and
// triangles drawn, summed over frames until GameScene logs and clears them (S. 21.12: their models were ~10 ms of GPU).
inline u64 g_nbModelPlaced[4] = {0, 0, 0, 0};
inline u64 g_nbModelTris[4] = {0, 0, 0, 0};

// Texture size cap (Settings -> Video -> Texture Size). Ground, model and water textures (and the
// normal maps made from them) are shrunk at load until neither side exceeds this, like dropping the
// top mip levels: 512 turns a 1024^2 RGBA8 texture (5.3 MB with mips) into 1.3 MB. 0 = full size
// (desktop default); 512 on the Switch/L4T profile, where the whole 4 GB is shared by the OS, the GPU
// and the co-hosted server. Read at load, so a change applies from the next map load.
inline int g_texMaxDim = 0;

// Sprite frame textures kept in CharacterActor's shared cache (frame + relief maps together). Above
// this, frames not drawn for a while are released, oldest first, and re-uploaded if they come back.
// bgfx itself stops at 4096 textures for EVERYTHING (map, models, UI, fonts, sprites).
inline int g_spriteTexBudget = 2048;
// ...and by GPU bytes (S. 17.12: «влезать в 4 ГБ видео»): HD sprite tiers and xBR 4x frames make a frame
// texture up to tens of times bigger than the original, so the count alone did not bound the memory.
inline int g_spriteTexBudgetMB = 768;
// Map ground + model textures compressed to BC1/BC3 on the fly at load (S. 17.12: 1/8 or 1/4 of RGBA8 in RAM
// while they wait for the upload and in video memory after). The setting AND the GPU taking BC1+BC3; read
// by the map prepare on its worker threads, so a change applies from the next map load.
inline std::atomic<bool> g_texCompress{false};
// ...and BC7 for the cut-outs (foliage, flags; S. 21.12 «я же тебе говорил, что бы у нас все картинки были в бц7»):
// g_texCompress and the GPU taking BC7.
inline std::atomic<bool> g_texBc7{false};

}  // namespace uaro
