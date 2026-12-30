#pragma once
#include <bgfx/bgfx.h>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/Types.hpp"
#include "core/math/Math.hpp"
#include "world/EffectLights.hpp"
#include "world/PointLights.hpp"
#include "formats/Act.hpp"
#include "formats/Image.hpp"
#include "formats/Imf.hpp"
#include "formats/Spr.hpp"
#include "render/Texture.hpp"
#include "world/SpriteComposer.hpp"

namespace uaro {

class Vfs;
class SpriteBatch;
struct FrameSrc;  // CharacterActor.cpp

// Per-frame context for drawing actors as world-space, camera-facing billboards
// in the 3D pass, so the map depth-buffer occludes them. right/up are the camera
// axes in world space; the program is the alpha-cutout model shader.
struct WorldSpritePass {
    bgfx::ViewId view = 0;
    bgfx::ProgramHandle program = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle sampler = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle bias = BGFX_INVALID_HANDLE;  // vec4.x = per-layer clip-space depth bias
    bgfx::UniformHandle fade = BGFX_INVALID_HANDLE;  // vec4.x = sprite alpha (corpse dissolve)
    float biasScale = 1.0f;  // scales the clip-space bias down as the camera zooms out
    const bgfx::VertexLayout* layout = nullptr;
    Vec3 right{1, 0, 0};
    Vec3 up{0, 1, 0};
    Vec3 toCamera{0, 0, 1};  // unit dir actor->camera; nudges the billboard forward
    // Lit-sprite path (S.: sprite normal maps): when litProgram is valid, non-additive quads
    // draw with vs_sprite3d + fs_spritelit, binding a per-frame luminance-derived normal map
    // on slot 1 and the sun dir (billboard/tangent space, w = strength) as a uniform.
    bgfx::ProgramHandle litProgram = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle nrmSampler = BGFX_INVALID_HANDLE;   // s_nrm
    bgfx::UniformHandle lightUniform = BGFX_INVALID_HANDLE; // u_spriteLight
    float lightTS[4] = {0, 0, 1, 0};  // xyz = sun dir in billboard space, w = strength (0 = off)
    const std::vector<PointLight>* points = nullptr;         // the lamps and torches near the camera, or none
    bgfx::UniformHandle pointUniform = BGFX_INVALID_HANDLE;  // u_spritePoint[3]
    bgfx::UniformHandle rimUniform = BGFX_INVALID_HANDLE;    // u_spriteRim
    bool rim = false;  // under the sky
    bgfx::ProgramHandle shadowProgram = BGFX_INVALID_HANDLE;  // into the sun's shadow map (g_look), or none
    EffectLights* glow = nullptr;  // what is drawn glowing gives its light here; none = it does not shine
};

// Which motion group of the .act to play. The RO action index is motion*8 + dir;
// idle/walk are motion 0/1 for every actor, but attack/hurt/dead differ by actor
// type (PC bodies: attack=5, hurt=6, sit=2, dead=8; monster sprites: attack=2,
// hurt=3, dead=4), so the mapping lives in renderWorld where the type is known.
// Effect = a single-action looping sprite (e.g. the warp-portal swirl): motion 0,
// played as a continuous loop rather than the static idle frame.
// Frozen: a frozen unit (opt1 FREEZE) -- a PC holds frame 0 of action 9 (rbl ACTION.FREEZE2), a monster its idle.
enum class Anim { Idle, Walk, Attack, Hurt, Sit, Dead, Effect, Cast, Ready, Frozen };

// Register a GRF-driven fallback for player body-sprite folder names: called once by Application
// after the GRF's job-name lua tables load. Classes absent from CharacterActor's hardcoded table
// (3rd/4th jobs etc.) then resolve their sprite from the GRF instead of collapsing to novice.
void setJobSpriteResolver(std::function<std::string(u16)> resolver);

// Clothes-dye palette names exactly as uaRO.exe picks them: data/reality_tab.txt parsed with
// parseExeNameTable (resource/ExeNameTable.hpp). Set by Application after the content mounts and again
// after a patcher remount. An empty table keeps the old naming (palette named after the body sprite).
void setBodyPaletteTable(std::vector<std::string> table);

// Body sprite names exactly as uaRO.exe picks them: data/class_tab.txt parsed with parseExeNameTable. Set
// with the palette table. An empty table keeps CharacterActor's own naming (jobSpriteName/ridingBodyName).
void setBodySpriteTable(std::vector<std::string> table);

// A composed player character sprite: the job body + the hairstyle head, loaded
// from the GRF (data/sprite/<인간족>/...), assembled via SpriteComposer and drawn
// through SpriteBatch. First pass: idle action, facing south, embedded palettes
// (clothes/hair dye, headgear and other directions come later). Used by the
// char-select slots now and the in-world player later.
class CharacterActor {
public:
    CharacterActor() = default;
    // Move-only: owns bgfx texture handles. The destructor frees them (idempotent
    // destroy()), so actors can live in containers and be erased safely. A default
    // move leaves the source's caches empty, so its destructor is a no-op.
    ~CharacterActor() { destroy(); }
    CharacterActor(const CharacterActor&) = delete;
    CharacterActor& operator=(const CharacterActor&) = delete;
    CharacterActor(CharacterActor&&) = default;
    CharacterActor& operator=(CharacterActor&&) = default;

    // class id + account sex (1=male,0=female) + hairstyle id, plus the three
    // headgear view ids (bottom/mid/top, 0 = none). Returns false if the body
    // sprite could not be loaded (head and headgear are optional).
    bool load(const Vfs& vfs, u16 classId, u8 sex, u16 hair, u16 headBottom = 0, u16 headMid = 0,
              u16 headTop = 0, bool riding = false, u16 weapon = 0, u16 shield = 0,
              u16 hairColor = 0, u16 clothColor = 0);
    // The shared-cache identity load() gives a PC look (appearanceKey_), and whether that look is composed already
    // (a load of it is then instant). lookCached is false when a background load holds the caches.
    static std::string lookKey(u16 classId, u8 sex, u16 hair, u16 headBottom, u16 headMid, u16 headTop, bool riding,
                               u16 weapon, u16 shield, u16 hairColor, u16 clothColor);
    static bool lookCached(const std::string& key);
    // Every load()/loadActor()/cache clear holds this: a PC look may be loaded on a worker (S. 16.12: «сделай загрузку
    // спрайтов мягче» -- 600-700 ms players' loads on the game thread). The game thread's budgeted loads try_lock it.
    static std::recursive_mutex& cacheMutex();

    // Load a single NPC/monster sprite (no head) by base name, trying the npc/ and
    // monster/ sprite folders. For non-player actors. Returns false if not found.
    // Load a single (non-composed) sprite by name. classId selects the sprite FOLDER the
    // way roBrowser's DB.getBodyPath does: a monster (1000-3999) comes from the 몬스터
    // folder, an NPC (46-999) from npc/. npc/ holds wrong placeholder copies for some
    // monsters (e.g. npc/drainliar is a blue familiar), so monsters must NOT read npc/
    // first. classId < 0 keeps the legacy order (cursor / portal / map effects).
    // actName lets a caller load a sprite whose .act has a different base name than its
    // .spr (the falcon ships as ht_falcon.spr + h_falcon.act). Empty => act shares name.
    bool loadActor(const Vfs& vfs, const std::string& name, int classId = -1,
                   const std::string& actName = "");
    // Diagnostic for a loadActor() that failed: per sprite folder, what of <name> actually exists
    // (.spr, .act, .png.d indexed frame 0, .png.d truecolor frame t0) -- so a log line says whether
    // the content pack lacks the file or the client can't use it. Cheap (a few VFS lookups).
    static std::string probeSpriteFiles(const Vfs& vfs, const std::string& name);
    // Set the .spr-less WebP pack's authoring scale from the global sprite-quality config ("1k"/"2k"/
    // "4k"/"" -> 1/2/4/1). A pack loaded at 2k/4k renders back to the 1k base; default "" = 1k.
    static void setContentSpriteScale(const std::string& spriteQuality);
    // The 1k sprite pack kept beside a 2k/4k one (patcher kDyeGuideDest): the palette indices of the WebP
    // bodies/heads come from its .spr, so hair/clothes dyes show on 2k (formats/SprDye.hpp). "" = none.
    static void setDyeGuide(const std::string& path);
    void destroy();
    // Free the process-wide shared frame-texture cache. MUST be called once during shutdown while
    // bgfx is still alive (before bgfx::shutdown), else the static maps destroy handles post-shutdown.
    static void clearSharedCache();
    // Drop ONLY the mob/NPC shared cache (parsed .spr/.act + frame/normal textures + meta, all keyed
    // "M:..."), keeping the player-appearance ("P...") entries. Called on a map change so each location
    // caches its own mobs/NPCs and frees the previous map's (S. 2026-07-16). bgfx must be up.
    static void clearActorCache();
    // Once per in-game frame: advances the shared texture cache's clock and, while the cache holds more
    // than g_spriteTexBudget frame textures (frames + relief maps), releases the ones not drawn for a few
    // seconds, least recently drawn first. Their sprites stay parsed, so a frame that comes back is just
    // re-uploaded. Before this, player looks were never released and a long town session could run the
    // whole client into bgfx's 4096-texture limit.
    static void beginFrame();
    static usize framesWaiting();  // sprite frames wanted on screen now and not uploaded yet
    static u64 cacheBytes();  // GPU bytes of the shared frame + relief texture cache (perf log)
    // Warm cache (S. 17.12): frames not drawn for ~3 s are free. Their idle time and size (for the one line of free
    // textures by age, with the free map textures), their sum, and freeing the ones idle at least `idleSec`. Game thread.
    struct IdleTex {
        double idleSec;
        u64 bytes;
    };
    static void idleTextures(std::vector<IdleTex>& out);
    static u64 idleBytes();
    static u64 evictIdleOlderThan(double idleSec, usize* count = nullptr);
    // Every player body (all jobs x both sexes) + hairstyle head .spr/.act vpath, for warming the
    // VFS byte cache on map entry so WoE crowds compose without a GRF-inflate hitch (S.).
    static std::vector<std::string> playerPartPaths();
    bool ready() const {
        if (pending_) const_cast<CharacterActor*>(this)->pollAsync();  // a background load done: taken in here
        return spr_[0] && act_[0];
    }
    // loadActor without a file read on the calling (game) thread (S. 17.12 «давай все загрузки вынесем из главного
    // потока в дополнительные треды»): loaded at once when the sprite is in the shared cache, else read and parsed by
    // a background loader and taken in by ready() when it is done (not ready meanwhile). false only when it is known
    // not to load (an earlier attempt failed since the last cache clear); true = loaded, or on its way.
    bool loadActorAsync(const Vfs& vfs, const std::string& name, int classId = -1, const std::string& actName = {});
    bool loading() const { return pending_ != nullptr; }
    struct AsyncReq;  // what loadActorAsync asked for (the background loader's job)
    // Effect sprites stepped by the caller (the client's EffectSprite: a frame every animSpeed ticks): the frames of
    // `action` (0 when not loaded), and the clock to pass renderWorld(Anim::Effect) for a non-player actor so it
    // draws `frame` of that action (renderWorld spreads a facing's frames over its motion's direction-0 period).
    int actionFrames(int action) const;
    // A pet's trick (S. 22.12, rbl Pet.js): Anim::Attack of a non-player plays this motion (6-8, 5 special) instead
    // of 2; -1 = the attack again. motionSecs: one play of a motion facing 0 (frames x its delay).
    void setPerformMotion(int motion) { perfMotion_ = motion; }
    double motionSecs(int motion) const { return actionFrames(motion * 8) * actionDelayMs(motion * 8) / 1000.0; }
    // The attack's speed factor (the client's SetModifyFactorOfMotionSpeed: attackMT / 432, capped at 1 but for a bow):
    // the attack motion's frames run that much faster. Set before each swing.
    // The body ACT's frame sounds (CRenderObject::PlayFrameSounds, rbl EntitySound.playRange): with this on, each
    // render notes the sound events of the body frames passed since the last one ("atk" included: the attacker's
    // weapon sound); takeFrameSounds hands them over and clears them.
    void setFrameSounds(bool on) { frameSounds_ = on; }
    // Afterimages (rbl renderSecondBody's trail): the ground walked so far, and a draw of an old snapshot that
    // takes its walk frame from `d` without touching the actor's own walk count (< 0: back to normal).
    double walkDist() const { return walkDist_; }
    void setGhostWalkDist(double d) { ghostWalkDist_ = d; }
    std::vector<std::string> takeFrameSounds() {
        std::vector<std::string> out;
        out.swap(pendingSounds_);
        return out;
    }
    // ms a frame of `action` (its ACT delay x 25; 150 when absent)
    double actionDelayMs(int action) const;
    void setAttackSpeedScale(float s) { attackScale_ = s > 0.0f ? s : 1.0f; }
    // Seconds from the start of a swing to its hit, as the client's ProcessHitMessage: the hit frame (a PC's
    // attack motion `pcFrame`, clamped to the action; a monster's frame with the "atk" sound, else its next to
    // last) times the attack action's frame time (with the speed factor).
    double attackHitSecs(float pcFrame) const;
    // The whole attack motion at the current attack speed (its frames x its delay x the aspd scale); 0 unknown
    double attackMotionSecs() const;
    double effectFrameTime(int action, int frame) const;
    // Like ready(), but also requires the body sprite to actually have renderable frames. The mouse
    // cursor uses this: a broken/empty 'cursors' texture (e.g. an undecodable quality-pack override on
    // the 1k content set) can leave spr_/act_ set -> ready()==true -> we hide the OS cursor -> but the
    // sprite draws NOTHING -> no cursor at all. Gating the OS-cursor hide on renderable frames keeps the
    // system cursor as a fallback instead of leaving the user cursorless. (S. "на 1к текстурах пропадает")
    bool hasRenderableBody() const;

    // Draw the idle frame facing `dir` (0..7, RO direction) with the actor's FEET
    // at (x,y). `pxPerWorldUnit` is the on-screen pixel length of one world cell at
    // the actor's depth (projected by the caller): the sprite is sized to a fixed
    // world height from it, so the character stays correctly proportioned to the
    // map at any zoom/resolution. Use renderScaled() (plain scale, faces south) for
    // the 2D char-select slots.
    void render(SpriteBatch& sb, float x, float y, float pxPerWorldUnit, u8 dir, double time);
    void renderScaled(SpriteBatch& sb, float x, float y, float scale, double time);
    // The idle south frame fitted (centred, aspect kept) into the box x,y,w,h, never above maxScale.
    // false = nothing drawn (not loaded / empty frame).
    bool renderFit(SpriteBatch& sb, float x, float y, float w, float h, float maxScale);

    // Draw a chosen (action, frame) of a single-sprite actor in 2D at (x,y), scaled, for
    // UI sprites like the mouse cursor where the caller drives the action and frame (the
    // frame is wrapped to that action's length). Only the body part (0) is composed.
    // async: frames not prepared yet come from the workers (nothing, or an earlier frame, is drawn meanwhile).
    void renderActionFrame(SpriteBatch& sb, float x, float y, int action, int frame, float scale, bool async = false);
    static float worldPerPx();  // world units per sprite pixel (the scale every world sprite is drawn at)

    // 3D path: draw the actor as a depth-tested billboard with its feet at
    // `feetWorld`, facing `dir`. Frame timing comes from the ACT per-action delay:
    // Idle/Sit hold a static frame, Walk loops on a continuous clock, and
    // Attack/Hurt/Dead play ONCE from `animStart` (the wall-clock time the pose began)
    // and clamp to the last frame — so a swing runs front-to-back in step with the body
    // and a corpse freezes on its final death frame. `time` is the current clock.
    // Sized to a fixed world height, so perspective scales it and buildings occlude it.
    // `depthBias` pulls the whole sprite toward the camera in clip space: 0 = honest
    // depth (buildings occlude it — the default for NPCs/mobs/other players, so they
    // no longer show through walls); a small positive value keeps the OWN player drawn
    // in front of a building between it and the camera (so it is never hidden).
    // `alpha` (< 1) fades the whole sprite via the billboard's fade shader + alpha
    // blending — used to dissolve a dying actor's corpse out over its linger.
    // `sizeScale` enlarges the billboard about its feet/centre (1 = natural size);
    // used to draw the warp-portal effect bigger than a character, like roBrowser's
    // /effect warp.
    // originAnchor: place the sprite's ACT origin at `feetWorld` (the map-author's point)
    // instead of recentring on the visible pixels and standing it on its feet. Used for
    // RSW effect sprites (torch flames) so they sit exactly where they were authored —
    // in the brazier bowl — with their designed lean, the way roBrowser draws effects.
    // additive: blend the sprite additively (BGFX_STATE_BLEND_ADD) so it glows like an RO
    // flame/light effect — used for the torch/brazier fire (S.: "спрайт огня неправильный").
    // onTop: the caller's feet-visibility test found nothing between the camera and this actor's
    // feet, so draw the WHOLE sprite over the world (DEPTH_TEST_ALWAYS) — the fix for camera-
    // facing heads clipping into a wall the actor stands in front of (#36). When false the sprite
    // is depth-tested normally (LEQUAL) so a wall it stands behind still hides it.
    // roll rotates the billboard within its plane (radians, CCW on screen). 0 = upright.
    // Used for the flying arrow, whose single sprite frame must point along its flight
    // (the .act encodes direction only as a per-layer rotation the quad path doesn't apply).
    void renderWorld(const WorldSpritePass& pass, const Vec3& feetWorld, u8 dir, Anim anim,
                     double time, double animStart = 0.0, float depthBias = 0.0f,
                     float alpha = 1.0f, float sizeScale = 1.0f, bool originAnchor = false,
                     bool additive = false, bool onTop = false, bool flat = false,
                     float roll = 0.0f,
                     // Environment light (0..1 rgb) of the ground cell the actor stands on; the ACT tint
                     // is multiplied by it so a sprite in a building's shadow is dimmed (#118). Default
                     // white = no dimming (effects/warps pass this).
                     const Vec3& envLight = Vec3{1.0f, 1.0f, 1.0f},
                     // Frame interpolation (S.): when true, the drawn frame's layer transforms are
                     // blended toward the next frame by the sub-frame progress (smooth motion; the
                     // bitmap still switches at the boundary). Off = the classic snap. Actors pass
                     // app.animInterp(), effect sprites pass app.fxInterp().
                     bool interpolate = false);

    // World-space extent of the last drawn frame's BODY sprite, measured from feetWorld
    // along the camera up (Y) / right (half-width). RO sprites grow UPWARD from the feet
    // and a floating mob (drainliar) sits ABOVE its cell via the .act offset, so a click
    // box pinned to the ground cell lands below the image. renderWorld records the real
    // drawn extent here each frame (like roBrowser's per-frame boundingRect) so pickActor
    // can size the hit box to the sprite. Defaults: a ~1.4u grounded body until first drawn.
    float pickLoY() const { return pickLoY_; }   // sprite bottom above feet (0 grounded, >0 floating)
    float pickHiY() const { return pickHiY_; }   // sprite top above feet
    float pickHalfW() const { return pickHalfW_; }

    // Frame interpolation for this sprite (S.): the caller sets it from app.animInterp() (actors) or
    // app.fxInterp() (effects) each frame; renderWorld interpolates when it (or its `interpolate` arg)
    // is set. Default false = classic snap.
    void setFrameInterp(bool on) { frameInterp_ = on; }
    // Companion sprites like the merchant PUSHCART must be STATIC when the owner stands still (RO spins
    // the wheels only while walking). By default a non-player sprite loops its idle in place (poring
    // bounce / falcon flap); set this so its Idle holds frame 0 instead. Walk still animates. (S.)
    void setHoldIdle(bool on) { holdIdle_ = on; }
    // The element mark's colour times its strength over the whole picture (ElementDye.hpp), black = none; it stays
    // until set again.
    void setDye(const Vec3& dye) { dye_ = dye; }
    // This one takes the place of `old` on screen (a new look): `old` is drawn until this one's frames are ready
    void takesPlaceOf(CharacterActor&& old) {
        old.prev_.reset();
        attackScale_ = old.attackScale_;  // a swing under way keeps its speed
        prev_ = std::make_unique<CharacterActor>(std::move(old));
    }
    // A mounted body's ground lines, measured on the loading thread (else on the first draw, frame by frame)
    void warmGround();

private:
    Texture& frameTex(int part, int idx, bool indexed);
    // The textures of these quads (with their normal maps when `lit`) are there; the missing ones are asked from the
    // frame workers, `ahead` = wanted soon, not now
    bool framesReady(const std::vector<ComposedQuad>& quads, bool lit, bool ahead);
    // Per-frame normal map generated from the frame's own luminance (bump-from-diffuse); used
    // by the lit-sprite path. Cached like frameTex; returns failedTex_ (invalid) on failure.
    Texture& frameNrmTex(int part, int idx, bool indexed);
    void buildQuads(int action, int frameSeed, std::vector<ComposedQuad>& out,
                    int frameSeedNext = -1, float t = 0.0f);
    FrameSrc frameSrc(int part, int idx, bool indexed) const;
    void drawQuads(SpriteBatch& sb, const std::vector<ComposedQuad>& quads, float x, float y,
                   float scale);
    // Compose one optional part (head / headgear) anchored to the body anchor `ba`.
    void composePart(int part, int action, int frameSeed, const std::array<i32, 2>& ba,
                     std::vector<ComposedQuad>& out, int frameSeedNext = -1, float t = 0.0f,
                     bool bodyAnchorPresent = true);
    bool loadHeadgear(const Vfs& vfs, int part, u16 viewId, const std::string& sx);
    // PNG frame override (#109 level 1): probe "<base>.png.d/<i>.png" for every INDEXED frame of
    // spr_[part] and stash the decoded images; frameTex prefers them over the palette expansion.
    // The PNG may be an integer multiple of the frame size (hi-res) — the quad keeps the .spr
    // logical size, only the texture gets denser. Overridden frames ignore .pal dyes (truecolor).
    void loadPngOverrides(const Vfs& vfs, int part, const std::string& base);
    // Lowest OPAQUE pixel of the composed body (part 0) for a given action/frame, in composed-sprite
    // space (q.y + content-bottom row). Used only for the peco mount: its bbox bottom (q.y+q.h) drifts
    // frame-to-frame because the peco frames pad transparent space below the feet differently
    // front/back/mid-step, so grounding by bbox made the mounted char "jump" while walking (S.). Cached
    // per (action,frame) in contentBottomCache_; magenta (truecolor peco key) counts as transparent.
    float bodyContentBottomPx(int action, int frame);
    // Steady ground line for the riding body: the LOWEST content-bottom across all frames of the
    // dir-0 walk action, so the peco stands on one fixed line and never bobs/floats. Cached per action.
    float ridingGroundPx(int refAction, int nframes);
    std::unordered_map<int, float> contentBottomCache_;  // action*10000+frame -> content-bottom px

    // Sprite parts, by composition order: 0 body, 1 head, 2/3/4 headgear
    // bottom/mid/top, 5 weapon (the equipped right-hand sprite), 6 shield (the
    // equipped left-hand sprite — drawn BEHIND the body for back-facing octants,
    // in FRONT for front-facing ones, like roBrowser). All animated in sync with
    // the body. Frame textures live in a PROCESS-WIDE shared cache keyed by appearanceKey_ (below),
    // so N identical actors (esp. same-class mobs in a crowd) reference ONE texture set instead of
    // uploading N copies -- this is what keeps the bgfx texture pool from exhausting on a large view
    // radius (S.: area_size 100 flooded the client). See CharacterActor.cpp's s_frameTex/s_nrmTex.
    // 0 body, 1 head, 2 headgear-bottom, 3 headgear-mid, 4 headgear-top, 5 weapon, 6 shield,
    // 7 weapon-trail (검광 gleam overlay, shown only during the swing — its non-attack frames are empty).
    static constexpr int kParts = 8;
    // Parsed .spr/.act held via shared_ptr so identical actors reference ONE parsed copy instead of N
    // (frame TEXTURES were already shared; this shares the parsed .spr pixels + .act too). Mobs/NPCs
    // (loadActor, no per-instance mutation) fetch from a process-wide cache keyed by asset path; player
    // parts get their own copy (they are dyed/mutated in-place -> sharing would leak one PC's palette
    // onto others). (S.: optimise RAM for crowds)
    std::shared_ptr<Sprite> spr_[kParts];
    std::shared_ptr<Action> act_[kParts];
    std::shared_ptr<Imf> imf_;   // optional data/imf/<job>_<sex>.imf: per-frame body layer/attach adj
    // The pose drawn last: it stays while the workers prepare the frames of the next one
    struct HeldPose {
        std::vector<ComposedQuad> quads;
        float feetPx = 0.0f;
        int action = -1;
    } held_;
    int aheadAction_ = -1, aheadFrame_ = -1;  // the pose whose following frames were asked for already
    std::unique_ptr<CharacterActor> prev_;    // the look this one replaces, until its own frames are ready
    std::string appearanceKey_;                   // identity string (all pixel-affecting load params) -> shared-cache prefix
    std::shared_ptr<AsyncReq> pending_;  // a loadActorAsync on the background loader (see ready())
    void pollAsync();
    // part*100000 + indexed idx -> the override's raw PNG/WebP bytes (#109). Decoded on the frame's first
    // draw, not at load: decoding every frame of a WebP pack up front cost ~80 ms per new look (hitch log).
    std::unordered_map<int, std::shared_ptr<const std::vector<u8>>> pngOverride_;
    Texture failedTex_;  // invalid placeholder returned UNCACHED when a frame upload fails, so the
                         // next frame retries instead of caching a dead handle that hides the unit (#95)
    bool frameInterp_ = false;  // smooth frame interpolation for this sprite (S., set per frame by caller)
    bool holdIdle_ = false;     // non-player companion (cart) holds idle frame 0 instead of looping (S.)
    bool isPlayer_ = false;  // composed PC body vs single mob/NPC (attack motion 2)
    bool effectFolderSprite_ = false;  // loaded from 이펙트/: key out magenta bg even on indexed frames
    // Walk frames by distance (rbl EntityRender calcAnimation, the client's CGameActor::ProcessMotionWithDist):
    // the ground walked since this walk began, in GAT cells, and where the feet were last drawn.
    double walkDist_ = 0.0;
    // The clock of the frame being built (renderWorld), for the headgears' synced frames.
    double syncNow_ = 0.0, syncStart_ = 0.0;
    float lastFeetX_ = 0.0f, lastFeetZ_ = 0.0f;
    bool walking_ = false;
    bool riding_ = false;    // body is a peco mount -> its walk plays 2x faster (S.)
    // An armed PC stands in the READYFIGHT pose and attacks with a weapon-specific
    // variant (ATTACK1/2/3 = motion 5/10/11), where the equipped-weapon sprite actually
    // has frames — its idle/attack1 motions are empty. Detected from the weapon sprite in
    // load() (data-driven equivalent of roBrowser's getWeaponAction + READYFIGHT idle).
    bool armed_ = false;     // a weapon sprite is loaded for part 5
    int idleMotion_ = 0;     // resting pose: 4 (ready, weapon shown) when armed, else 0
    int perfMotion_ = -1;    // >= 0: a non-player plays this motion for Anim::Attack (pet tricks, 0x1a4 type 4)
    int attackMotion_ = 5;   // the attack motion whose frames actually carry the weapon
    float attackScale_ = 1.0f;  // setAttackSpeedScale
    Vec3 dye_{0.0f, 0.0f, 0.0f};  // setDye
    bool frameSounds_ = false;
    double ghostWalkDist_ = -1.0;
    int soundAction_ = -1, soundFrame_ = -1;
    double soundStart_ = -1.0;
    std::vector<std::string> pendingSounds_;
    float pickLoY_ = 0.0f, pickHiY_ = 1.4f, pickHalfW_ = 0.5f;  // see pickLoY()/pickHiY()/pickHalfW()
};

} // namespace uaro
