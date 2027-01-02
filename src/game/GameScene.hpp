#pragma once
#include <optional>
#include <algorithm>
#include <bgfx/bgfx.h>

#include <string>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <deque>
#include <future>
#include <map>
#include <vector>

#include "app/Scene.hpp"
#include "core/RetryBackoff.hpp"
#include "core/math/Math.hpp"
#include "game/CharacterActor.hpp"
#include "game/DriverMem.hpp"
#include "game/ExpFloat.hpp"
#include "game/MapRenderer.hpp"
#include "game/AsyncUiImages.hpp"
#include "game/StrEffect.hpp"
#include "game/PrimitiveEffect.hpp"
#include "game/ClientFx.hpp"
#include "game/HomunAi.hpp"
#include "game/Particles.hpp"
#include "world/SkyClouds.hpp"
#include "game/Gr2Models.hpp"
#include "game/ShadowRenderer.hpp"
#include "game/LightGlowRenderer.hpp"
#include "game/SettingsMenu.hpp"
#include "bot/BotWindow.hpp"
#include "net/BProxy.hpp"
#include "net/BProxyPriority.hpp"
#include "net/Connection.hpp"
#include "net/Protocol.hpp"
#include "ui/Widgets.hpp"
#include "world/RoutePlan.hpp"

namespace uaro {

namespace calc { struct Build; struct ItemRow; }

struct InputState;

// Glides an actor along a cell path (A* over the GAT), lerping each segment from
// `from` to `to` between `start` and `end` (seconds), then advancing to the next
// waypoint — so the actor rounds obstacles instead of cutting straight through.
struct Mover {
    std::vector<Vec3> waypoints;  // world points to pass through, in order
    usize idx = 0;                // index of the current target waypoint
    Vec3 from{0, 0, 0}, to{0, 0, 0};
    double start = 0, end = 0;
    double secPerCell = 0.15;  // glide time per cell, from the unit's server speed (ms/1000)
    double cellsPerWorld = 2.0;  // GAT cells per world unit (~2): converts world dist -> cell count
    bool active = false;
    u8 endDir = 0;  // RO facing of the final step (so the unit idles facing it)
    bool straight = false;  // a unit beyond a portal (0x7b01): its heights are its own map's, not the current one's
};

// One other on-map unit we track and draw. Players get a composed body+head
// sprite; NPCs/monsters use a single sprite resolved from their view id.
struct MapActor {
    net::ActorEntry info;
    Vec3 pos{0, 0, 0};       // world position (cached on each entry update)
    Mover move;              // active glide, if walking
    CharacterActor sprite;
    std::string spriteName;  // resolved 2D mob/NPC sprite name (for the failed-load retry); "" for PCs
    std::string spriteAct;   // a pet with an accessory: its own .act (PetAccessoryActs.hpp), "" = the sprite's
    double perfUntil = 0;    // a pet's trick plays until then (0x1a4 type 4)
    std::string gr2Path;     // non-empty: draw this Granny 3D model (flags/guardians/emperium) instead of a sprite
    bool spriteTried = false;
    std::string lookPending;  // a PC look being loaded on the worker (its lookKey); the old sprite stays meanwhile
    RetryBackoff spriteRetry;  // failed sprite load: next attempt 0.1 s later, doubling to every 2 s
    double attackUntil = 0;  // play the attack motion while time < this (set on ZC_NOTIFY_ACT)
    double attackStart = 0;  // when the swing began (its duration varies: brief for mobs, 3s for PCs)
    double hurtUntil = 0;    // play the hurt/flinch motion while time < this (on taking damage)
    double hurtStart = 0;    // when the flinch began (duration = dmotion from the 0x8a packet)
    double dyingUntil = 0;   // >0: playing the death motion; erase once time passes it
    bool sitting = false;    // sit/stand posture, reconciled from ZC_NOTIFY_ACT (type 2/3)
    double stoneAt = 0;      // >0: petrified (opt1 STONE) since then -- its animation stands still at that moment
    u8 markElement = 0;      // element mark (0x7b03): the element this monster is weakest to, 0 = none
    double markAt = 0;       // since when, for its colour (ElementDye.hpp)
    double frozenAt = 0;     // >0: frozen (opt1 FREEZE) since then -- the ice block plays once from it
    Vec3 fan{0, 0, 0};       // drawn offset of a monster sharing its cell with others (fanned out, see update)
    Vec3 fanDrawn{0, 0, 0};  // pos as update left it (pos + fan); differs -> a packet re-set pos since
    // A unit seen beyond a portal (0x7b01, S. 2026-12-17): the server map it stands on ("" = on ours), when last
    // seen, and its kind (0 player, 1 NPC, 2 monster, 3 other). Drawn only; a click walks through the portal first.
    std::string beyond;
    double beyondSeen = 0.0;
    u8 beyondType = 0;
};

// A skill ground unit we draw as a sprite (currently only the warp-portal swirl).
// Keyed by the unit's gid so ZC_SKILL_DISAPPEAR can remove it.
struct WarpUnit {
    Vec3 pos{0, 0, 0};
    CharacterActor sprite;
    double lastEmit = 0.0;  // throttle for the rising-particle composite (#137)
    float scale = 1.0f;     // a map fire: its size
    int model = -1;         // and the brazier it burns on
};

// A non-warp skill ground unit (trap / wall / zone: Fire Wall, Sanctuary, Pneuma, Quagmire,
// Ankle Snare, ...). We loop the skill's ground .str at the cell for its lifetime. Keyed by gid
// so ZC_SKILL_DISAPPEAR (0x120) removes it. unitId is the server UNT_* type byte.
struct GroundUnit {
    Vec3 pos{0, 0, 0};
    u8 unitId = 0;
    double born = 0.0;      // scene time the unit appeared (phase the looping effect)
    double lastEmit = 0.0;  // last time this unit emitted coded particles (bard/dancer song throttle)
    u16 skillId = 0;        // resolved skill (disambiguates the shared 0x86 dummy unit: Thunderstorm vs Meteor/...)
    std::optional<cfx::SongMark> song;
    std::optional<cfx::PulseWall> wall;
    std::optional<cfx::RingStack> rings;  // Fire Pillar's waiting cell (EF_FIREPILLARON)
    std::optional<cfx::GroundFlare> flare;  // Volcano / Deluge / Whirlwind cells (EF_BOTTOM_VO / _DE / _VI)
    std::optional<cfx::GroundHalo> halo;    // Magnetic Earth's cells (EF_BOTTOM_LA)
    std::optional<cfx::HermodeBox> box;     // Wand of Hermode's cells (EF_BOTTOM_HERMODE)
    bool bomb = false;                      // Bomb's (Demonstration) cells: 이펙트\데몬스트레이션 (EF_DEMONSTRATION)
    std::optional<cfx::VenomSparks> venom;  // Venom Dust's cells (EF_VENOMDUST2)  // Sanctuary / Magnus cells' breathing walls (EF_BOTTOM_SANC / _MAG)  // a Bard / Dancer song's ground mark on this cell (the client's EF_BOTTOM_*)
};

// The in-game scene: connects to the map-server (address from char-select),
// performs the zone handshake (wanttoconnection -> account id -> ZC_ACCEPT_ENTER
// -> loadendack), renders the spawn map with a player-centred camera and a marker
// at the spawn tile, and keeps the link alive with periodic ticksend packets.
// Actor sprites, movement and the full packet stream land in later increments.
class GameScene : public Scene {
public:
    void onEnter(Application& app) override;
    // The map a character logged out on, from settings/lastmap.txt (empty: not known); and a background prepare of a
    // map started before the game scene exists -- at character select, for the highlighted character (S. 20.12
    // «откуда ты знаешь какую карту готовить?»): the map load at entering takes it if the server sends the same map.
    static std::string lastMapOf(const std::string& login, const std::string& charName);
    static void prepareEarly(Application& app, const std::string& serverMap);
    std::string lastMapSaved_;
    double extrasNextT_ = 0.0;  // the next neighbour's water and grass upload (S. 20.12)  // the server map last written to settings/lastmap.txt
    void onExit(Application& app) override;
    void update(Application& app, double dt) override;
    void render(Application& app) override;

private:
    enum class Phase { Connecting, WaitAuth, InGame, Failed };

    void pumpAuth(Application& app);
    void pumpStream(Application& app);                 // frame + handle post-spawn packets
    void upsertActor(Application& app, const net::ActorEntry& e);
    // Other players' looks (S. 16.12: «сделай загрузку спрайтов мягче»): a composed look loads at once; a new one on
    // a worker, one at a time, swapped in when done (the unit keeps its old sprite, or waits unseen if it had none).
    void loadPcLook(Application& app, u32 gid, MapActor& a, bool riding);
    void petAccessory(Application& app, u32 gid, u32 itemId);  // 0x1a4 type 3: the pet's accessory .act
    void petPerform(u32 gid, u32 kind);                          // 0x1a4 type 4: the pet's trick
    void pumpPcLooks(Application& app);
    // Our own look after a change (equipment, peco, dye): composed on the same worker, first in its queue; the old one
    // is drawn meanwhile (S. 17.12 «все загрузки вынесем из главного потока»)
    void reloadPlayerLook(Application& app);
    std::string playerLookPending_;
    struct PcLookJob {
        u32 gid = 0;
        std::string key;
        u16 cls = 0, hair = 0, hb = 0, hm = 0, ht = 0, weapon = 0, shield = 0, hairColor = 0, clothColor = 0;
        u8 sex = 0;
        bool riding = false;
    };
    struct PcLookDone {
        PcLookJob job;
        CharacterActor actor;
        double ms = 0.0;
    };
    std::deque<PcLookJob> pcLookQueue_;
    std::future<PcLookDone> pcLookFut_;
    // Play the one-shot onset effect + sound when a body/health ailment newly turns on for an
    // actor (roBrowser EntityState: freeze/stun/poison/curse/blind etc.). Compares old vs new
    // opt1/opt2 so it fires only on the transition, not on every state-change packet.
    void fireAilmentOnset(Application& app, const Vec3& at, u16 oldOpt1, u16 oldOpt2,  // gid: follow unit
                          u16 newOpt1, u16 newOpt2, u32 gid = 0);
    void changeMap(Application& app, const net::MapChange& mc);  // warp: reload map / reconnect
    void computePlayerPos();
    Vec3 cellToWorld(u16 cx, u16 cy) const;            // GAT cell -> world (with ground height)
    float surfaceHeight(float wx, float wz) const;     // world XZ -> walkable GAT surface (world Y)
    bool waterSurfaceAt(float wx, float wz, float& outY) const;  // true + surface Y if XZ is over a water cell
    bool screenToCell(int mx, int my, u16& cx, u16& cy) const;  // unproject a click to a GAT cell
    void startMove(Mover& m, const Vec3& from, u16 srcX, u16 srcY, u16 dstX, u16 dstY,
                   bool route = true, u16 speedMs = 150);
    void requestWalk(u16 dstX, u16 dstY);  // start walking to a (possibly far) clicked cell
    void sendNextWalkSegment();            // ask the server for the next reachable hop
    bool worldToCell(const Vec3& w, u16& cx, u16& cy) const;  // world point -> GAT cell
    void faceActor(u32 gid);  // turn the player to face a target actor (attack/skill, #combat facing)
    bool cellWalkable(u16 cx, u16 cy) const;  // can a unit stand on this GAT cell? (server rule)
    void initSpritePass(Application& app);             // load the billboard shader/sampler/layout
    void destroySpritePass();
    // Play a positional SFX (data/wav/<name>) at a world point, attenuated by distance to the
    // player so far-off combat is quieter (#103). No-op when built/running without audio.
    void playWorldSfx(Application& app, const std::string& name, const Vec3& at, float gain = 1.0f);
    void playSkillCastSfx(Application& app, u16 skillId, const Vec3& at);  // #144 per-cast skill sound
    void updateMapBgm(Application& app);  // switch BGM to the current map's track (idempotent) (#103)
    void applySkyColor(Application& app);              // background clear from the map's RSW light
    u32 pickActor(int mx, int my, float mag = 1.0f, bool beyond = false) const;  // gid under the cursor (mag>1 =
                                                                                  // magnet radius; beyond: only the
                                                                                  // units beyond a portal, 0x7b01)
    bool isBeyond(u32 gid) const;  // a unit seen beyond a portal (0x7b01), not on our map
    // Units beyond a nearby portal (0x7b01, S. 2026-12-17): placed on the standby map drawn beside ours
    void onPeek(Application& app, const std::string& map, const std::vector<net::PeekUnit>& units);
    // A click on one: walk into the portal to its map; once it shows up there as a real unit, attack / talk
    void goBeyond(Application& app, u32 gid);
    void tickBeyond(Application& app);
    // 0x7b02 (option B, S. 17.12): a unit beyond a portal walks / stands / goes / swings, between two snapshots
    void onPeekLive(Application& app, u8 type, u8 dir, u32 gid, u16 x, u16 y, u16 tx, u16 ty, u16 speed, u32 aux);
    struct BeyondGo { u32 gid = 0; bool talk = false; double until = 0.0; std::string map; } beyondGo_;
    // A click on a walkable cell of the map beside ours (S. 17.12): walk into the portal to it, then on to that cell
    struct BeyondCell { std::string map; u16 x = 0, y = 0; double until = 0.0; } beyondCell_;
    // the cell of a standby map drawn beside ours under the cursor (only a walkable one), with that map's server name
    bool screenToBeyondCell(int mx, int my, std::string& srvMap, u16& cx, u16& cy, Vec3* world = nullptr) const;
    bool goBeyondCell(Application& app, const std::string& srvMap, u16 cx, u16 cy);
    // the portal from our map to `srvMap` nearest the player, and the walkable cell to step on (false: none)
    bool portalTo(Application& app, const std::string& srvMap, u16& tx, u16& ty) const;
    bool actorScreenPos(u32 gid, float& sx, float& sy) const;  // a unit's mid-body screen pos (cursor magnetism)
    bool selfScreenPos(float& sx, float& sy) const;  // the player's own char screen pos (buff magnetism)
    u32 pickGroundItem(int mx, int my) const;          // id of the floor item under the cursor, or 0
    bool isMobActor(u32 gid) const;                    // is this gid an attackable monster?
    bool isEnemyPlayer(u32 gid) const;                 // an attackable enemy player (PvP/GvG map) (S.)
    int mapPvpType_ = 0;                               // 0 normal, 1 PvP, 2 GvG/WoE (from 0x199)
    bool isNpcActor(u32 gid) const;                    // is this gid a talk-to NPC (RMB dialog)?
    bool isWarpActor(u32 gid) const;                   // is this gid a warp portal (class 45)?
    void initOverlayPass(Application& app);            // load the ground-decal (cursor/path) shader
    void destroyOverlayPass();
    void drawGroundOverlays(const InputState& in);     // hovered-cell cursor + walk-path line
    bool redCellOn_ = false;  // game.cfg redcell: red square on a non-walkable hovered cell (set each frame)
    bool handleChatCommand(Application& app, const std::string& msg);  // /sit etc.; true if handled
    const ui::UiImage* itemIcon(Application& app, u32 nameid);
    std::string unknownItemTitle(Application& app, u32 nameid);  // "Unknown Sword" for an unidentified item  // shop icon (loaded+cached), or null
    const ui::UiImage* itemCollection(Application& app, u32 nameid);  // large collection illustration (desc popup), or null
    const ui::UiImage* skillIcon(Application& app, const std::string& name);  // skill icon, cached
    const ui::UiImage* statusIcon(Application& app, u16 si);  // status-effect .tga icon, cached (or null)
    void drawStatusIcons(Application& app);  // active-status icon row under the minimap
    void requestGuildEmblem(Application& app, u32 guildId, u32 version);  // fetch a guild emblem once
    void setGuildEmblem(const net::GuildEmblem& e);  // decode + cache a received emblem bitmap
    void loadMinimap(Application& app);  // decode the current map's minimap bitmap (once per map)
    void drawMinimap(Application& app);  // top-right minimap overlay + player marker
    void drawBasicInfo(Application& app);  // top-left BasicInfo panel (Alt+V: full/short/collapsed)
    void drawHotbar(Application& app);   // quick-slot / hotkey bar (12 slots x 1..4 rows)
    bool hotbarSlotAt(int mx, int my, int& row, int& col) const;  // slot under the cursor, for drops
    std::string hotbarCfgPath(Application& app) const;
    // MVP timers (S. 2026-11-23, after uaRO HD): the MVPs this client saw die and when each is back -- the server
    // respawns one exactly its spawn's delay after death (table from the server's spawns). Shared by every
    // character, kept in settings/mvp.txt; shown until 30 minutes after it is back.
    struct MvpTimer {
        u16 mob = 0;  // 0 = from the server's announce (it names the MVP, not its id)
        std::string map, name, killer;
        long long died = 0;
        u32 respawnMs = 0;
        bool server = false;  // the server's exact time (its "[MVP] ..." announce) -- wins over a death seen here
    };
    std::vector<MvpTimer> mvpTimers_;
    bool mvpLoaded_ = false;
    bool mvpHidden_ = false;
    std::string mvpPath() const;
    void mvpLoad();
    void mvpSave() const;
    void mvpDied(u16 mob, const std::string& name);
    void mvpAnnounce(const std::string& text);  // "[MVP] <name> was defeated [by <player> ]on <map>. Back in H:MM:SS."
    // The parts of render() (one function of 11,000 lines until 0.0.942).
    struct RenderFrame;
    struct WorldFrame;
    void winPlace(int id, float dx, float dy);
    bool winTitlebar(Application& app, const RenderFrame& rf, int id, float w, const std::string& title);
    void winBlock(float x, float y, float w, float h);
    float popupWindow(Application& app, const RenderFrame& rf, int id, float& x, float& y, float w, float h,
                      const std::string& title, u32 accent = ui::color::kBorderFocus);
    void resizeGrip(const RenderFrame& rf, int id, float wx, float wy, float ww, float wh, float listTop, float rowH);
    void scrollbar(Application& app, const RenderFrame& rf, float trackX, float trackY, float trackH, int& scroll,
                   int maxScroll, int visRows, int totalRows);
    void drawPond();
    void renderWorld(Application& app, int W, int H, Mat4& vp, bool& haveVp, Vec4& markerClip);
    void updateWaterEdges();
    void setSceneLook(Application& app, const Vec3& eye, const Vec3& target, float dist);  // render/SceneLook.hpp, before the map is drawn
    bool openMap() const;  // under the sky, by the map's own light
    void renderWorldSprites(Application& app, const WorldFrame& wf);
    void renderGroundFx(Application& app, const WorldFrame& wf, WorldSpritePass& pass);
    void renderLinksAndMapFx(Application& app, const WorldFrame& wf, WorldSpritePass& pass);
    void renderUnits(Application& app, const WorldFrame& wf, WorldSpritePass& pass);
    void renderArrowsAndAuras(Application& app, const WorldFrame& wf, WorldSpritePass& pass);
    void renderFireballsAndHits(Application& app, const WorldFrame& wf, WorldSpritePass& pass);
    void renderGroundSamplesAndFlashes(Application& app, const WorldFrame& wf, WorldSpritePass& pass);
    void renderBurstsAndRings(Application& app, const WorldFrame& wf, WorldSpritePass& pass);
    void renderHealsAndCastRings(Application& app, const WorldFrame& wf, WorldSpritePass& pass);
    void renderBoltsAndBuffs(Application& app, const WorldFrame& wf, WorldSpritePass& pass);
    void updateCutin(Application& app);
    void beginWindows(Application& app, const RenderFrame& rf);
    void beginLayers(Application& app, const RenderFrame& rf);
    void renderNightWindows(const Mat4& vp, const Vec3& eye, const Vec3& right, const Vec3& up);
    float nightLit() const;
    void gatherTownLamps(const Vec3& around);
    void renderNightVeil(Application& app, const RenderFrame& rf);
    void renderUnitMarkers(Application& app, const RenderFrame& rf);
    void renderCastBarsAndSpeech(Application& app, const RenderFrame& rf);
    void renderSelfMarkerAndBars(Application& app, const RenderFrame& rf);
    void renderNamePlates(Application& app, const RenderFrame& rf);
    void renderAllNames(Application& app, const RenderFrame& rf);
    void renderPlaques(Application& app, const RenderFrame& rf);
    void renderHud(Application& app, const RenderFrame& rf);
    void renderChat(Application& app, const RenderFrame& rf);
    void renderEscMenu(Application& app, const RenderFrame& rf);
    void renderNpcDialog(Application& app, const RenderFrame& rf);
    void renderNpcShop(Application& app, const RenderFrame& rf);
    void renderVending(Application& app, const RenderFrame& rf);
    void renderVendSetup(Application& app, const RenderFrame& rf);
    void renderMyVend(Application& app, const RenderFrame& rf);
    void renderDeathWindow(Application& app, const RenderFrame& rf);
    void renderInventoryWindows(Application& app, const RenderFrame& rf);
    void renderBagWindow(Application& app, const RenderFrame& rf);
    void renderStorageWindow(Application& app, const RenderFrame& rf);
    void renderCartWindow(Application& app, const RenderFrame& rf);
    void renderStatusWindow(Application& app, const RenderFrame& rf);
    void renderEquipWindow(Application& app, const RenderFrame& rf);
    void renderSkillsWindow(Application& app, const RenderFrame& rf);
    void renderSlotAndPadMenu(Application& app, const RenderFrame& rf);
    void renderItemInfo(Application& app, const RenderFrame& rf);
    void renderOtherWindows(Application& app, const RenderFrame& rf);
    void renderSkillInfoAndCharMenu(Application& app, const RenderFrame& rf);
    void renderRequestsAndWarps(Application& app, const RenderFrame& rf);
    void renderCardAndCraft(Application& app, const RenderFrame& rf);
    void renderQuestWindow(Application& app, const RenderFrame& rf);
    void renderReferenceWindow(Application& app, const RenderFrame& rf);
    void wantRefActor(Application& app, u32 cls);
    static std::string latinKeys(const std::string& v);
    // the build calculator (GameSceneCalc.cpp, S. 2027-01-01)
    struct CalcUi;
    std::shared_ptr<CalcUi> calc_;
    void renderCalculator(Application& app, const RenderFrame& rf, float x0, float y0, float w0, float h0);
    void calcBody(Application& app, const RenderFrame& rf, float x0, float y0, float w0, float h0);
    void calcMine(Application& app);
    static void calcPut(calc::Build& b, int place, const calc::ItemRow& it);
    void renderFriendsWindow(Application& app, const RenderFrame& rf);
    void renderChatRooms(Application& app, const RenderFrame& rf);
    void renderGuildInvites(Application& app, const RenderFrame& rf);
    void renderCompanionWindows(Application& app, const RenderFrame& rf);
    void renderGuildWindow(Application& app, const RenderFrame& rf);
    void renderBuyStoreWindow(Application& app, const RenderFrame& rf);
    void renderTradeWindow(Application& app, const RenderFrame& rf);
    void renderIdentifyAndAmount(Application& app, const RenderFrame& rf);
    void renderEmotes(Application& app, const RenderFrame& rf);
    void renderCursor(Application& app, const RenderFrame& rf);
    void renderConnectionLost(Application& app, const RenderFrame& rf);
    void drawMvpTimers(Application& app);
    void drawTargetCard(Application& app);
    void drawPartyFrames(Application& app);  // uaRO-HD detached party member frames
    struct PartyFrame { u32 aid; float x, y; };
    std::vector<PartyFrame> partyFrames_;
    int pfDrag_ = -1;
    float pfGrabX_ = 0.0f, pfGrabY_ = 0.0f;
    bool rmbEdge_ = false, rmbPrev_ = false;
    double onlineMarkT_ = -10.0;
    // Hunt panel (uaRO-HD's "Hunt", S.): /hunt toggles it; damage per second (10 s / 1 min), base exp per hour as
    // % of the level and the time to the next one, zeny per hour (net), what I killed. Counts from opening / reset.
    bool huntOpen_ = false;
    double huntStart_ = 0.0;
    std::deque<std::pair<double, u32>> huntHits_;  // my damage dealt: (time, amount), the last minute
    double huntExp_ = 0.0;                         // base exp gained, across level-ups
    long long huntZeny_ = 0;                       // net zeny change
    std::unordered_set<u32> huntTouched_;          // monsters I hit (their death counts as my kill)
    std::map<std::string, int> huntKills_;
    int huntKillsTotal_ = 0;
    void huntReset() {
        huntStart_ = time_; huntHits_.clear(); huntExp_ = 0.0; huntZeny_ = 0;
        huntTouched_.clear(); huntKills_.clear(); huntKillsTotal_ = 0;
    }
    void huntHit(u32 dst, i64 dmg) {
        if (dmg <= 0) return;
        killTouched_.insert(dst);  // all-time kills count even with the Hunt panel closed
        if (!huntOpen_) return;
        huntHits_.push_back({time_, static_cast<u32>(dmg)});
        huntTouched_.insert(dst);
    }
    void drawHuntPanel(Application& app);
    // Collection (uaRO-HD 3.0.25, Ctrl+L): every card and pet of the server, marked when this account ever had it
    // (seen in the bag, storage, cart or inserted in gear; settings/collection-<login>.txt), and this character's
    // kills of all time (a monster I hit that died; settings/kills-<login>-<char>.txt), also on the target card.
    bool collOpen_ = false;
    int collTab_ = 0, collScroll_ = 0;
    std::unordered_map<u16, u32> killsByMob_;
    std::unordered_set<u32> collHad_;
    std::unordered_set<u32> killTouched_;  // monsters I hit that are still in view
    bool collLoaded_ = false, collDirty_ = false;
    double collSaveAt_ = 0.0, collScanAt_ = 0.0;
    void collTick(Application& app);   // load once, scan the containers every 5 s, save dirty data every 30 s
    void collSave(Application& app);
    void drawCollection(Application& app);
    // Quest tracker (uaRO-HD's "Tracking", S.): quests pinned in the journal (click a title) show their
    // objectives on the screen. settings/questtrack.txt.
    std::set<u32> questTracked_;
    bool questTrackLoaded_ = false;
    void questTrackLoad();
    void questTrackSave() const;
    void drawQuestTracker(Application& app);
    float questBottom_ = 0.0f;  // where the tracker ended this frame, 0 = not drawn
    // "Lead me there" (S. 30.12, uaRO-HD), GameSceneRoute.cpp: the goal lives over the map changes until reached or closed
    std::vector<RouteGoal> routeGoals_;  // the nearest of them; empty = no route
    std::string routeName_;              // what the player asked for
    RoutePlan routePlan_;
    std::string routeMap_;               // the map the plan starts on
    WalkField routeField_;               // walk distances on this map to the next stop
    std::vector<std::pair<u16, u16>> routePath_;  // the cells from the player to the next stop
    u16 routeCx_ = 0, routeCy_ = 0;      // the player's cell the path is from
    double routeNoneSince_ = -1.0, routeRetryAt_ = 0.0;
    void routeStart(const std::string& name, std::vector<RouteGoal> goals);
    void routeStop();
    void routeToMap(const std::string& map);
    void routeToNpc(const char* map, int x, int y);
    void routeToMobs(const std::string& name, const std::vector<u32>& ids);  // the nearest map they live on
    void routeReplan(u16 px, u16 py);
    void routeTick();
    void drawRouteOnMinimap(SpriteBatch& sb, float x, float y, float size);
    void drawRoutePlaque(Application& app);
    void drawNoviceCard(Application& app);  // "What next?" up to the first job
    void questTitlesLoad(Application& app);  // quest id -> title: baked quest_db + data/quest_title.txt  // last settings/online/<login>.txt heartbeat (OnlineMark.hpp)  // the attacked monster at the top centre (uaRO-HD's target card)  // settings/<login>-<charName>.cfg ("" if unknown)
    void loadHotbar(Application& app);   // restore the quick-slot layout from disk on entry
    void saveHotbar(Application& app);   // mark the layout dirty (debounced); write happens in update()
    void writeHotbar(Application& app);  // actually write the layout to disk (the real save)
    void activateSkill(Application& app, u16 id, u16 level);  // self-cast now or enter target mode (by inf)
    void resolveSkillTarget(Application& app);  // a target-mode click: cast on the unit/cell under cursor
    void queueSkill(u32 gid, bool ground, u16 cx, u16 cy);  // cast now if in range, else walk in and fire
    void tickPendingSkill();                                // per-frame: close on the target, fire in range
    void spawnMapEffects(Application& app);  // spawn RSW effect sprites (torch flames) for the map
    // Draw + PRESENT one "Loading, please wait" frame. Map loading (renderer_.load) is synchronous and
    // blocks the whole frame, so a render()-driven overlay can never appear during it; this presents a
    // standalone frame BEFORE the blocking load so the player sees a loading screen on map entry + warps
    // (S. 2026-07-29: "во время загрузки карты ... нужно вешать экран: Загрузка, пожалуйста ожидайте").
    void drawLoadingOverlay(Application& app, double since = -1.0);
    // renderer_ loaded with the map's prepare on a worker while the loading screen stays drawn and the window alive
    bool loadMapResponsive(Application& app, const std::string& name);

    MapRenderer renderer_;
    // Seamless warps (S. 2026-12-15, PC only, Application::warpPrefetch): maps held ready beside the current one
    // -- the one the player just left and the ones prepared behind a portal he walked up to. A walk through a
    // portal swaps one of them in without a loading screen; maps more than one portal away are freed.
    struct StandbyMap {
        std::string name;                   // render map name (as mapBase_)
        std::unique_ptr<MapRenderer> r;
        double usedAt = 0.0;                // time_ it was last current / made (oldest goes first)
        std::string srv;                    // server map name (warp table, world sheet)
        bool beside = false;                // drawn beside the current map (placeNeighbors)
        Mat4 offset = Mat4::identity();     // its world -> the current map's world (a translation: its rect's corner)
        bool rot = false;                   // turned 180° about its middle (standbyXf; S. 17.12 «поворот локаций»)
        std::vector<u8> hidden;             // its models left out: seam copies of the current map's (NeighborGround)
        // S. 17.12 «можно снижать приоритет соседей, если от них отдаляешься»: the gap to the player at the last memory
        // check (world units, -1 = not measured) and whether he walked away from it since
        float gap = -1.0f;
        bool receding = false;
        bool idleUp = false;  // its x2 started because the queue ran empty (S. 21.12): not stopped by distance
        bool idleTried = false;  // ... asked once (a half-size neighbour takes none)
        mutable std::string kindFor;  // drawNeighbours: the current map `kind` is for
        mutable int kind = 2;         // 0 a portal joins them, 1 only corners meet, 2 a side with no portal
    };
    double placeMsLift_ = 0.0, placeMsCopies_ = 0.0, placeMsModels_ = 0.0, placeMsPlace_ = 0.0, placeMsDock_ = 0.0, placeMsWater_ = 0.0, placeMsLog_ = 0.0;  // placeNeighbors' parts (log)
    int standbyUploadTick_ = 0;    // frames since the last standby upload (kStandbyUploadEvery)
    std::string neighborsKey_;              // what placeNeighbors last placed (current + standby maps)
    // The rims rebuilt across the seams (S. 15.12, option 2): made on a worker for the current map and the ones beside
    // it, then put in (MapRenderer::applyGround) by name; a newer placing supersedes an older one (seamGen_).
    struct SeamGround {
        std::string name;
        std::vector<GndCube> cubes;
        std::vector<GndSurface> surfaces;  // with the seams' unlit copies
        GroundMesh mesh;
        bool blended = false;
        usize cells = 0;
        std::vector<u8> cut;  // cut_from_under: a neighbour's models there are left out
        std::shared_ptr<GrassRenderer::Prepared> grass;  // its tufts set on the new ground (null: no grass)
        std::vector<u8> lightmap;  // MapRenderer::lightmapChain of the new tops
        int lmW = 0, lmH = 0;
        std::string sig;  // what it was cut against (placement, sides): same as applied -> not rebuilt
        bool skip = false;
    };
    std::future<std::vector<SeamGround>> seamFut_;
    std::map<std::string, std::string> seamSig_;  // per map: the sig of the ground applied (startSeams skips equal)
    std::vector<SeamGround> seamPending_;         // results applied one map a frame (S. 15.12: present spikes)
    std::string seamWhat_;
    double seamApplyMs_ = 0.0;
    std::vector<std::future<std::vector<SeamGround>>> seamOld_;
    bool seamRestart_ = false;  // startSeams asked for while one ran: started once it is applied
    // Monster/NPC sprites of the map behind a near portal, cached in the background (pumpSpritePreload).
    void pumpSpritePreload(Application& app);
    std::future<int> spritePreFut_;
    std::set<std::string> spritePreloaded_;  // server map names done (cleared with the sprite cache)
    bool emotePreloaded_ = false;            // the emoticon sheet queued with the first sprite preload
    std::string spritePreName_;
    int spritePreCount_ = 0;
    double spritePreStartT_ = 0.0, spritePreCheckT_ = 0.0;
    double seamStartT_ = 0.0;
    void startSeams();
    void pumpSeams();
    void placeNeighbors(Application& app);  // the standby maps next to the current one, placed by the warps
    std::vector<StandbyMap> standby_;
    Vec3 standbyCellToWorld(const StandbyMap& sm, u16 cx, u16 cy) const;
    // Its own world -> ours, the turn included (offset alone for one not turned). For drawing and its models.
    static Mat4 standbyXf(const StandbyMap& sm);
    // A point of ours in its own world (the turn undone)
    static Vec3 standbyLocal(const StandbyMap& sm, const Vec3& p);  // its cell -> our world (0x7b01)
    std::shared_ptr<std::atomic<bool>> prefetchStop_ = std::make_shared<std::atomic<bool>>(false);  // the scene is going away
    int originalsWhy_[4] = {};      // the frames of this wait by cause: a map prepared, ours, the neighbours', sprites
    double originalsSince_ = -1.0;  // when original textures began to be waited for (the lazy x2 stands), -1 = none
    std::shared_ptr<std::atomic<bool>> prefetchHurry_;  // the player is through its portal: cut it short
    std::future<std::unique_ptr<MapPrep>> prefetchFut_;  // the background prepare (one at a time)
    std::string prefetchName_, prefetchSrv_;  // render / server name of the map being prepared
    double prefetchStartT_ = 0.0, prefetchCheckT_ = 0.0;
    std::set<std::string> prefetchFailed_;  // maps whose prepare failed (not retried)
    void updatePrefetch(Application& app);
    std::unique_ptr<MapRenderer> takeStandby(Application& app, const std::string& name);
    // Free the maps not next to `srv`: one portal away, touching it on the world map, or drawn touching it (the old
    // map's neighbours that lie against the new one after a warp: `touching`; else the ones beside now).
    void trimStandby(Application& app, const std::string& srv, const std::set<std::string>* touching = nullptr);
    std::set<std::string> drawnTouching_;  // standby maps drawn against the current one (set by placeNeighbors / a warp)
    void noteDrawnTouching();
    std::unordered_map<std::string, float> liftCache_;                  // "cur|neighbour" -> its level (placeNeighbors)
    std::unordered_map<std::string, std::vector<u8>> copiesCache_;      // "cur|neighbour|x,z" -> its seam copies left out
    double standbyFreeT_ = 0.0;
    // Neighbour parts left out while the GPU is overloaded (S. 21.12 «у соседей при потери фпс поочерёдно отключались
    // трава, вода, модели земля, сначала у дальних в графе, потом у диагональных, потом у дальних по расстоянию»):
    // how many steps (a part of one neighbour each) are shed, when the next step may come, what was logged
    int nbShed_ = 0;
    double nbShedT_ = 0.0;
    std::string nbShedLog_;
    double nbStatT_ = 0.0;   // the neighbour models' cost line (log), every 10 s
    u64 nbStatFrames_ = 0;
    void drawNeighbours(Application& app, const Mat4& view, const Mat4& proj, const Vec3& eye, const Vec3& fadeTarget);
    // Memory limits (S. 17.12, Settings: Max RAM / Max VRAM): over either one the client frees a standby map every
    // check, halves the sprite cache and holds new prefetches until it is back under 90 % of the limit.
    void checkMemLimits(Application& app);
    double memCheckT_ = 0.0;
    bool memPressure_ = false;
    bool texEvicting_ = false;  // freeing unused map textures: from 97 % of a limit down to 93 % (warm cache)
    bool memNear_ = false;  // at 95 % of a limit or over: no new prefetch
    // Neighbours prepared with half-size textures (S. 17.12 «да»: small video memory, or most of the limit used);
    // the current map gets its full ones back when it becomes current (MapRenderer::startTextureUpgrade)
    bool memHalf_ = false;
    i64 prefetchRss0_ = 0;  // process RSS when the running prepare began ([mem] log)
    void logStandbyMem(const std::string& name, const char* when);  // next time pumpStandbyFree may free a map
    void pumpStandbyFree(Application& app);
    void pumpNeighbourUpscale(Application& app);
    double nbUpT_ = 0.0;
    bool freeFarthestStandby(Application& app, const std::string& srv, bool anyOverCap);
    int graphDepth(const std::string& srv, const std::string& to) const;  // steps by portals + world-map edges (9 far)
    usize standbyCap() const;  // maps held: more while memory has room (kDeepRoom)
    double deepNextT_ = 0.0;   // the next deep map (2-3 steps away) no sooner (soft mode)
    int prefetchDeepDepth_ = 0; // the map being prepared is that many steps away (0 = a direct neighbour)
    double memFreeSettleT_ = 0.0;     // no map freed for memory before this (the last one's memory still going)
    double memShare_ = 0.0;           // the last memory check's share of the limit (RAM or VRAM, the higher)
    // Standby maps freed for memory -> the share of the limit they held (measured at the next check; 1 until then):
    // prepared again only with that much room under 90 % (S. 17.12 log: izlude, prt_fild07 freed and loaded again
    // every few seconds)
    std::map<std::string, double> memFreed_;
    std::string memCostOf_;           // freed a moment ago, its cost measured at the next check
    double memCostShare0_ = 0.0;      // the share before that free
    std::string memCostKey_;          // its warm-cache footprint key (name|f or name|h)
    i64 memCostRam0_ = 0;             // private bytes before that free
    double memCostVram0_ = 0.0;       // held video memory before that free
    u64 memEvents_ = 0;               // maps prepared / added / swapped (a footprint measured across one is noise)
    u64 memCostEvents0_ = 0;
    DriverMem driverMem_;  // freeing by the driver's video memory figure
    double memRamLimit_ = 0.0, memVramLimit_ = 0.0;  // the limits, bytes (last check)
    i64 memPriv_ = 0;                 // private bytes (last check)
    double memVramHeld_ = 0.0;        // held video memory, without the free map textures (last check)
    double mapFootShare(Application& app, const std::string& name, bool half) const;
    bool memHalfOf(const std::string& name) const;  // a standby map at half-size textures
    void noteMemFreed(Application& app, const std::string& name);
    // Maps let go while a worker of theirs still ran (S. 17.12 log: a 2.3 s freeze waiting for izlude's relief maps):
    // destroyed when it is done
    std::vector<std::unique_ptr<MapRenderer>> retired_;
    void retireMap(std::unique_ptr<MapRenderer> r);
    void pumpRetired(bool all = false);
    int standbyRank(const std::string& srv, const StandbyMap& sm, bool withRecede = true) const;
    int standbyFreeKey(const std::string& srv, const StandbyMap& sm) const;  // freeing order, 0 = stays
    float standbyGap(const StandbyMap& sm) const;  // player -> its ground, world units (1e9 not beside)
    // the order maps are freed in (S. 17.12 «приоритезировать соседа по расстоянию»): the farther, the sooner
    float standbyFreeScore(const std::string& srv, const StandbyMap& sm) const;  // the farther, the sooner it goes
    float standbyDoorCells(const std::string& srv, const StandbyMap& sm) const;  // cells to our nearest portal to it
    void clearStandby();
    CharacterActor player_;
    bool charDyeSeen_ = true;  // the Character Dye setting (g_charDye) the PC sprites were composed with
    CharacterActor falcon_;        // hunter/sniper falcon (data/sprite/아이템/ht_falcon), drawn when OPTION_FALCON
    bool falconLoaded_ = false;    // lazy-load guard (falcon sprite is map-independent)
    // Blitz Beat (129): the falcon leaves the hunter, dives at the target and pecks, then returns
    // (S.: "должен сокол атаковать цель"). While active the falcon renders along this flight path
    // playing its Attack motion instead of perching on the char. Own-cast only (we only draw our own).
    double lastBlitzAt_ = 0.0;     // dedicated dive debounce (the SHARED lastFxSkill_/lastBurstAt_ is set
                                   // by the element-burst fallback for 129/381 first, which was suppressing
                                   // the dive's own debounce -> falcon never flew)
    double blitzUntil_ = 0.0;      // time_ the dive ends (0 = falcon perches normally)
    double blitzArrive_ = 0.0;     // time_ the falcon reaches the target (flight end = cast end); peck after
    double blitzStart_ = 0.0;      // dive start (Attack animStart)
    Vec3   blitzTarget_{};         // target cell the falcon dives to
    // Merchant pushcarts (data/sprite/이펙트/손수레<N>), drawn behind on OPTION_CART: one sprite PER LEVEL, each
    // loaded once. A single shared sprite was reloaded from the GRF every time the next drawn merchant had another
    // cart level -- with a few autotrade shops of mixed levels on screen that was several loads a frame
    // (S. 2026-11-23: low fps in Prontera; 8,498 'cart: ... sprite loaded' lines in one log).
    std::array<CharacterActor, 6> cartSprites_;
    std::array<u8, 6> cartSpriteState_{};  // per level: 0 = not tried, 1 = loaded, 2 = missing, 3 = loading
    std::array<bool, 6> cartBaseTried_{};  // the plain cart sprite asked for (the level's own one is missing)
    CharacterActor arrow_;         // flying-arrow projectile sprite (data/sprite/npc/skel_archer_arrow)
    bool arrowLoaded_ = false;     // lazy-load guard for the arrow sprite
    CharacterActor boomerang_;     // CR_SHIELDBOOMERANG (251) flying shield (data/sprite/아이템/cr_shieldboomerang)
    bool boomerangLoaded_ = false; // lazy-load guard for the shield-boomerang sprite
    // Level-up .str effects (#64): angel = base level, joblvup = job level. Lazy-loaded once
    // (effect assets are map-independent), then replayed per ZC_NOTIFY_EFFECT at the actor.
    StrEffect levelFxBase_, levelFxJob_;
    bool levelFxBaseLoaded_ = false, levelFxJobLoaded_ = false;
    struct LevelFx {
        bool job;     // false = base (angel), true = job (joblvup)
        Vec3 pos;     // spawn position (fallback if the actor leaves view)
        double born;  // time_ at spawn; pruned when time_-born exceeds the effect duration
        u32 gid = 0;  // the actor that levelled; the effect FOLLOWS its live pos each frame (S.)
    };
    std::vector<LevelFx> levelFx_;
    // Per-skill .str visual effects, played at the target on cast (reuses the level-up renderer).
    struct SkillFx {
        Vec3 pos;            // fallback anchor (ground effects, or the unit's last-known pos if it despawns)
        double born;
        const char* effect;  // .str name (static literal from skillFxDef)
        u32 gid = 0;         // follow this unit (caster/target) if non-zero; 0 = ground-anchored (S. 2026-07-16)
    };
    std::vector<SkillFx> skillFx_;
    // Coded PRIMITIVE effects (geometry, no .str) ported from nostalre. Pilot: EF_WIND (224).
    struct WindFx {
        WindEffect eff;
        u32 gid;   // caster to follow (0 = anchored at `pos`)
        Vec3 pos;  // fallback anchor if the caster despawns
    };
    std::vector<WindFx> windFx_;
    Texture cloud11Tex_;            // cloud11.tga for WindEffect, loaded once
    bool cloud11Loaded_ = false;    // texture ready
    bool cloud11Tried_ = false;     // attempted load (success or miss) -- don't retry every spawn
    void ensureCloud11(Application& app);  // load cloud11.tga once (sets the flags above)
    // EF_TURNUNDEAD (PR_TURNUNDEAD): halo + flash rays + ground ring at the target.
    struct TurnUndeadFx {
        TurnUndeadEffect eff;
        u32 gid;   // the struck target to follow (0 = anchored at pos)
        Vec3 pos;  // fallback anchor
    };
    std::vector<TurnUndeadFx> turnUndeadFx_;
    Texture tuHaloTex_, tuSpikeTex_, tuRingTex_;  // alpha_down / alpha_center / ring_liner
    bool tuTexReady_ = false, tuTexTried_ = false;
    // The level 99 aura (EF_LEVEL99 + its orbs) on every unit at 99, the client's CEffect classes ported from
    // roBrowserLegacy (S. 16.12: «делай»): gid -> its aura; the textures loaded once.
    std::unordered_map<u32, cfx::Level99Aura> auras_;
    std::unordered_map<u32, cfx::CastRings> castRings_;  // gid -> its casting circle (cast aura)
    std::unordered_map<u32, cfx::AsuraCast> asuraCasts_;  // gid -> Asura Strike's cast pictures (EF_BEGINASURA / 11)
    std::unordered_map<u32, cfx::CastRings> levelAuras_;
    // The level 99 aura's sparkle (EF_LEVEL99_2/_6, EF_GREEN99_6, EF_LEVEL99_150; rbl Rag/DoubleRing.js, CRagEffect
    // TexturedDoubleRing): pairs of flat squares 1 above the ground under the unit, for good. Keyed by unit.
    struct SparkleAuraFx { u32 effectId = 0; double born = 0.0; };
    std::unordered_map<u32, SparkleAuraFx> sparkleAuras_;
    struct GravityRingsFx { cfx::CastRings eff; Vec3 pos; };
    std::vector<GravityRingsFx> gravityRings_;  // EF_GI_EXPLOSION, where it went off  // gid -> EF_LEVEL99's rings, for good (not a cast's)
    struct GroundScopeFx { u16 skillId = 0, x = 0, y = 0; double start = 0.0, end = 0.0; };
    std::unordered_map<u32, GroundScopeFx> groundScopes_;  // caster gid -> its ground cast's target square
    struct LockOnFx { u32 dst = 0; double end = 0.0; cfx::LockOn ring; };
    std::unordered_map<u32, LockOnFx> lockOns_;  // caster gid -> the lock-on ring under its cast's target
    struct IceFx { cfx::IceSpikes eff; u32 gid = 0; Vec3 pos; };  // gid: the unit it follows (0: none)
    std::vector<IceFx> iceFx_;
    struct SightRasherFx { cfx::SightRasher eff; Vec3 pos; };
    std::vector<SightRasherFx> sightRashers_;  // Sightrasher's fires and ring (EF_SIGHTRASHER)
    CharacterActor sightSpr_, shadowSpr_;      // 이펙트\Sight, Shadow
    CharacterActor venomSpr_;                  // 이펙트\particle3 (Venom Dust's sparks)
    bool venomSprTried_ = false;
    CharacterActor demoSpr_;                   // 이펙트\데몬스트레이션 (Bomb's cells)
    bool demoSprTried_ = false;
    CharacterActor stopSpr_;                   // 이펙트\스톱 (EF_NPC_STOP)
    bool stopSprTried_ = false;
    std::unordered_map<u32, double> npcStops_;  // gid -> when NPC Stop held it (until SI_STOP goes off)
    bool sightSprTried_ = false;
    u16 lastSightSkill_ = 0;
    double lastSightAt_ = -1.0;
    struct RemoveTrapFx { cfx::RemoveTrap eff; Vec3 pos; };
    std::vector<RemoveTrapFx> removeTraps_;  // Remove Trap's sparkles (EF_REMOVETRAP)
    struct BlitzBeatFx { cfx::BlitzBeat eff; u32 src; Vec3 pos; };
    std::vector<BlitzBeatFx> blitzBeats_;  // Blitz Beat's streaks and rings (EF_BLITZBEAT)
    u16 lastBlitzFxSkill_ = 0;
    double lastBlitzFxAt_ = -1.0;
    struct AuraSheetFx { cfx::AuraSheet eff; Vec3 pos; };
    std::vector<AuraSheetFx> auraSheets_;  // Detecting's ground flash (EF_DETECTING)
    struct ReviveFx { cfx::Revive eff; Vec3 pos; };
    std::vector<ReviveFx> revives_;  // Resurrection's rings (EF_REVIVE)
    struct BandSetFx { cfx::BandSet eff; int kind = 0; Vec3 pos; };
    struct SongFx { cfx::SongMark eff; u32 gid = 0; Vec3 pos; double end = 0.0; };
    std::vector<SongFx> songFx_;  // the songs' marks by id (EF_BOTTOM_DISSONANCE 277 .. EF_BOTTOM_SERVICEFORYOU 294)
    // ground marks by id on a unit: Sage zone flares (EF_BOTTOM_VO/DE/VI), halos (EF_BOTTOM_LA/SPIDER), pulse walls
    // (EF_BOTTOM_MAG/SANC/FOGWALL)
    struct FloorMarkFx {
        std::optional<cfx::GroundFlare> flare; std::optional<cfx::GroundHalo> halo; std::optional<cfx::PulseWall> wall;
        const char* tex = nullptr; u32 gid = 0; Vec3 pos; double end = 0.0; int tint = 0;
    };
    std::vector<FloorMarkFx> floorMarks_;
    struct AuraGlowFx { cfx::AuraGlow eff; const char* tex; u32 gid = 0; Vec3 pos; };
    struct FootprintFx { cfx::Footprint eff; const char* tex; u32 gid = 0; Vec3 pos; };
    std::vector<FootprintFx> footprints_;  // EF_FOOT .. EF_FOOT4
    struct FirstAidFx { cfx::FirstAidSparkle eff; Vec3 pos; };
    std::vector<FirstAidFx> firstAids_;  // EF_FIRSTAID's sparkle by id, where made
    struct BubbleDropFx { cfx::BubbleDrop eff; u32 gid = 0; Vec3 pos; };
    std::vector<BubbleDropFx> bubbleDrops_;  // EF_BUBBLE_DROP on its unit
    // EF_POISON (rbl Rag/PoisonGrid.js, CRagEffect POISON / RenderGrid): a camera-facing grid of 10 by 6 squares of
    // poison_f.bmp, 30 across, 150 to each side and 90 up and down of the unit (9 up), white, blended, brightening 5 a
    // tick to 50; for good (until the unit is gone or the map changes). gid -> born
    std::unordered_map<u32, double> poisonGrids_;
    struct DomeFx { cfx::Dome eff; u32 gid = 0; Vec3 pos; };
    std::vector<DomeFx> domes_;
    // EF_GROUNDSAMPLE (rbl Rag/GroundSample.js, CRagEffect GROUNDSAMPLE / RenderMagicTarget): magic_target.tga laid on
    // the 7 by 7 ground tiles about where it began, turning a degree a tick, each tile showing 1 to 2 of the texture's
    // sevenths as the sine of its turn goes; twice: (153,153,255) at 0xaa, then a touch smaller at 0x55. 3000 ticks.
    struct GroundSampleFx { Vec3 pos; double born = 0.0; };
    std::vector<GroundSampleFx> groundSamples_;
    struct TwilightFx { cfx::TwilightItems eff; int kind = 1; };
    std::vector<TwilightFx> twilights_;
    struct MoonHaloFx { cfx::MoonHalo eff; const char* tex = ""; u32 gid = 0; Vec3 pos; };
    std::vector<MoonHaloFx> moonHalos_;
    struct FloorColumnsFx { cfx::FloorColumns eff; u32 gid = 0; Vec3 pos, startPos; };
    std::vector<FloorColumnsFx> floorColumns_;  // EF_BOTTOM_BASILICA(2) / EF_BOTTOM_BLUE(2) on their unit  // EF_BEGINASURA1..7 over the caster  // EF_TWILIGHT1/2/3 round the player  // EF_HALFSPHERE / EF_ATTACKENERGY's dome on its unit
    std::vector<AuraGlowFx> auraGlows_;  // GlowAura.js kinds by id (EF_HITTEXTURE, TEMP_OK/FAIL, MAPSPHERE, GLOW1/2/11/12)
    std::vector<BandSetFx> bandSets_;  // EF_TELEPORTATION / EF_ENTRY / EF_POTIONPILLAR / EF_FIREPILLARON by id
    struct HitLineFx { cfx::HitLineSparks eff; Vec3 pos; };
    std::vector<HitLineFx> hitLines_;  // Combo Finish's sparks (EF_HITLINE)
    struct HitPlatesFx { cfx::HitPlates eff; Vec3 pos; };
    std::vector<HitPlatesFx> hitPlates_;  // Chain Combo's plates (EF_TEIHIT1)
    struct SteelFx { cfx::SteelBubbles eff; u32 gid; Vec3 pos; };
    std::vector<SteelFx> steelBubbles_;  // Steel Body's bubbles (EF_STEELBODY)
    struct CloudTrailFx { cfx::CloudTrail eff; Vec3 pos; int sounds = 0; };
    std::vector<CloudTrailFx> cloudTrails_;  // Triple Attack's clouds (EF_TRIPLEATTACK)
    struct HasteUpFx { cfx::HasteUp eff; u32 gid; Vec3 pos; };
    struct BashFlashFx { cfx::BashFlash eff; u32 gid; Vec3 pos; bool sounded = false; };
    std::vector<BashFlashFx> bashFlashes_;
    struct DarknessFx { cfx::Darkness eff; u32 gid; Vec3 pos; };
    std::vector<DarknessFx> darkness_;  // EF_BLIND / EF_DEVIL1..10, for the scene's life  // Bash / Flasher / Summon Slave / Turn Undead on the screen
    std::vector<HasteUpFx> hasteUps_;  // Adrenaline Rush (EF_HASTEUP)
    struct ScreenRingFx { cfx::ScreenRing eff; u32 gid; Vec3 pos; };
    std::vector<ScreenRingFx> screenRings_;  // EF_SONICBLOW / EF_OVERTHRUST rings on the screen
    u16 lastRingSkill_ = 0;
    double lastRingAt_ = -1.0;
    u16 lastGrimSkill_ = 0;
    double lastGrimAt_ = -1.0;  // one Grimtooth trail per cast (one 0x1de per victim)
    struct SightFx { double born = 0.0, end = 0.0; };
    std::unordered_map<u32, SightFx> sightFx_;  // caster gid -> its Sight flames (EF_SIGHT)
    CharacterActor sightSprite_, sightShadow_;
    bool sightSpriteTried_ = false;
    std::unordered_map<u32, SightFx> sight2Fx_;  // gid -> Sight Blaster's ring (EF_SIGHT2: alpha 50, no shadow)
    struct HealFx2 { cfx::HealBurst eff; u32 gid = 0; Vec3 pos; };
    std::vector<HealFx2> healBursts_;  // the client's Heal (EF_HEAL + EF_HEAL3) on its targets
    void startHeal(u32 gid, const Vec3& at);
    // An effect id the server sends (0x1f3 clif_specialeffect) that the client draws in code: route it to the
    // ported effect, with its sound (roBrowserLegacy Rag/*.js). False: not one of them.
    bool playClientEffect(Application& app, u32 effectId, u32 gid, const Vec3& at);
    struct AgiStreakFx { cfx::AgiStreaks eff; u32 gid = 0; Vec3 pos; };
    std::vector<AgiStreakFx> agiStreaks_;  // Increase Agility's streaks (EF_INCAGILITY)
    // A body flickering a colour (EF_DANCE1/2, rbl Dance.js): from its 4th tick to its 90th, the colour on even ticks
    // and white on odd ones. gid -> when it began, the colour (0..1).
    // Also a steady colour (EF_REDBODY, Body.js tint: every tick for its 99999) and the see-through cloak
    // (EF_CLOAKING, CharacterOnly.js: alpha 50 every tick of its 250).
    struct BodyFlicker { double born; Vec3 color; int from = 4, to = 90; bool steady = false; float alpha = 1.0f; };
    std::unordered_map<u32, BodyFlicker> bodyFlickers_;
    // The blue / red body marks (rbl Rag/BodyTint.js, flags 0x4000 / 0x40000 with a strength, tintPhase): the game's
    // drawing of them is not in rbl, so APPROXIMATED (S. 16.12 "делай примерно"): the body's light pulled towards
    // blue (0.35,0.35,1) or red (1,0.35,0.35) by strength/50. Kinds by effect id: 542 EF_BLUEBODY (tick/3, ticks
    // 0-150), 548 / 549 EF_RED_HIT / EF_BLUE_HIT (tick*3, ticks 0-16), 625 / 626 EF_MADNESS_BLUE / RED (20 every
    // fourth tick, 60 ticks).
    struct BodyTint { double born; int effectId; };
    std::unordered_map<u32, BodyTint> bodyTints_;
    Vec3 bodyTint(u32 gid, Vec3 light) const {
        auto it = bodyTints_.find(gid);
        if (it == bodyTints_.end()) return light;
        const long tick = static_cast<long>((time_ - it->second.born) / cfx::kTickSec);
        int strength = 0;
        switch (it->second.effectId) {
            case 542: strength = tick <= 150 ? static_cast<int>(tick / 3) : 0; break;
            case 548: case 549: strength = tick <= 16 ? static_cast<int>(tick * 3) : 0; break;
            case 449: strength = tick <= 50 ? static_cast<int>(tick) : 0; break;  // EF_TAE_READY (Body.js), 60 ticks
            case 544: strength = tick <= 200 ? static_cast<int>(tick * 0.125) : 25; break;  // EF_REDLIGHTBODY (BodyTint.js)
            default: strength = tick < 60 && tick % 4 == 0 ? 20 : 0; break;
        }
        if (strength <= 0) return light;
        const float k = std::min(1.0f, static_cast<float>(strength) / 50.0f);
        const bool blue = it->second.effectId == 542 || it->second.effectId == 549 || it->second.effectId == 625 ||
                          it->second.effectId == 449;
        const Vec3 c = blue ? Vec3{0.35f, 0.35f, 1.0f} : Vec3{1.0f, 0.35f, 0.35f};
        return Vec3{light.x * (1.0f + (c.x - 1.0f) * k), light.y * (1.0f + (c.y - 1.0f) * k),
                    light.z * (1.0f + (c.z - 1.0f) * k)};
    }
    Vec3 bodyFlicker(u32 gid, Vec3 light) const {
        light = bodyTint(gid, light);
        auto it = bodyFlickers_.find(gid);
        if (it == bodyFlickers_.end()) return light;
        const long tick = static_cast<long>((time_ - it->second.born) / cfx::kTickSec);
        if (tick < it->second.from || tick > it->second.to || (!it->second.steady && (tick & 1) != 0)) return light;
        return Vec3{light.x * it->second.color.x, light.y * it->second.color.y, light.z * it->second.color.z};
    }
    // A shrunk body (EF_BABYBODY / EF_BABYBODY2: the server's small players and monsters, Body.js render flag 0x10):
    // CRenderObject::ScaleByFadePulse with the shrink phase -- EF_BABYBODY counts it up to 45 a tick, EF_BABYBODY2
    // holds it at 45 (half size). gid -> when it began, animated.
    // A grown body (EF_GIANTBODY / EF_GIANTBODY2, render flag 0x400, phase byte +0xdd) is the mirror, uaRO.exe
    // 0x005482a0: index = phase * 4 + 90; scale = 1.5 - (sin(index deg) + 1) * 0.25, 1.5 from index 270 on --
    // 1.0 -> 1.5 over 45 ticks (EF_GIANTBODY, CEffect 0x005bd3d0 case 0x1a6 copies its tick count) or at once
    // (EF_GIANTBODY2, case 0x1a7: 45). Both flags may stand together: the exe multiplies the two scales.
    struct BodyShrink { double born; bool grows; };
    std::unordered_map<u32, BodyShrink> bodyShrinks_;
    std::unordered_map<u32, BodyShrink> bodyGrowths_;
    float bodyScale(u32 gid) const {
        auto phaseIndex = [&](const BodyShrink& b) {
            const long tick = static_cast<long>((time_ - b.born) / cfx::kTickSec);
            return (b.grows ? std::min<long>(tick, 45) : 45) * 4 + 90;
        };
        float scale = 1.0f;
        if (auto it = bodyShrinks_.find(gid); it != bodyShrinks_.end()) {
            const long index = phaseIndex(it->second);
            scale *= index > 270 ? 0.5f : (std::sin(static_cast<float>(index) * 0.017453292f) + 1.0f) * 0.25f + 0.5f;
        }
        if (auto it = bodyGrowths_.find(gid); it != bodyGrowths_.end()) {
            const long index = phaseIndex(it->second);
            scale *= index > 269 ? 1.5f : 1.5f - (std::sin(static_cast<float>(index) * 0.017453292f) + 1.0f) * 0.25f;
        }
        return scale;
    }
    // A spinning body (rbl Body.js: EF_CASTSPIN / EF_CASTSPIN2 standing, EF_SPINMOVE always): the effect turns
    // render.angle by so many degrees a tick and the unit shows the octant it has turned to (RagEffectRenderer:
    // direction = 8 - angle / 45). gid -> when it began, kind (0 cast spin, 1 spin move).
    struct BodySpin { double born; int kind; };
    std::unordered_map<u32, BodySpin> bodySpins_;
    u8 spinFacing(u32 gid, u8 f, bool standing) const {
        auto it = bodySpins_.find(gid);
        if (it == bodySpins_.end()) return f;
        const long tick = static_cast<long>((time_ - it->second.born) / cfx::kTickSec);
        if (tick > 100 || (it->second.kind == 0 && !standing)) return f;
        float spun = 0.0f;
        for (long t = 0; t <= tick; ++t) {
            if (it->second.kind == 0) spun += t <= 15 ? 12.0f : t <= 30 ? 18.0f : t <= 40 ? 24.0f : 48.0f;
            else {
                static const int kSteps[7][2] = {{7, 12}, {15, 18}, {20, 24}, {25, 48}, {32, 24}, {37, 18}, {45, 12}};
                for (const auto& s : kSteps)
                    if (t <= s[0]) { spun += static_cast<float>(s[1]); break; }
            }
        }
        const int turns = static_cast<int>(std::lround(spun / 45.0f));
        return static_cast<u8>(((static_cast<int>(f) - turns) % 8 + 8) % 8);
    }
    float bodyAlpha(u32 gid) const {
        auto it = bodyFlickers_.find(gid);
        if (it == bodyFlickers_.end()) return 1.0f;
        const long tick = static_cast<long>((time_ - it->second.born) / cfx::kTickSec);
        return tick <= it->second.to ? it->second.alpha : 1.0f;
    }
    struct MeleeHitFx { cfx::MeleeHit eff; u32 gid = 0; Vec3 pos; };
    std::vector<MeleeHitFx> meleeHits_;  // the client's hit (EF_HIT1) on connecting blows
    struct ScreenFlashFx { cfx::ScreenFlash eff; u32 gid = 0; Vec3 pos; };
    std::vector<ScreenFlashFx> screenFlashes_;  // crossed hit flashes (EF_HIT5, EF_HIT6)
    struct CritBurstFx { cfx::ScreenBurst eff; u32 gid = 0; Vec3 pos; };
    std::vector<CritBurstFx> critBursts_;  // critical hits' screen bursts (EF_HIT2)
    struct BlastFx { cfx::Blast eff; Vec3 pos; };
    std::vector<BlastFx> blasts_;  // Magnum Break's blast (EF_MAGNUMBREAK), Cart Revolution's
    u16 lastBlastSkill_ = 0;
    double lastBlastAt_ = -1.0;  // one Cart Revolution blast per cast (one 0x1de per victim)
    struct EndureFx { cfx::EndureSign eff; u32 gid = 0; Vec3 pos; };
    struct FacingSheetsFx { cfx::FacingSheets eff; u32 gid = 0; Vec3 pos; };  // gid 0: stays put
    std::vector<FacingSheetsFx> facingSheets_;
    struct CurseSheetFx { cfx::CurseSheet eff; u32 gid; Vec3 pos; };
    std::vector<CurseSheetFx> curseSheets_;
    struct MagnumRingsFx { cfx::MagnumRings eff; u32 gid; Vec3 pos; };
    std::vector<MagnumRingsFx> magnumRings_;
    struct FlungShieldsFx { cfx::FlungShields eff; Vec3 pos; };
    std::vector<FlungShieldsFx> flungShields_;
    struct HitStreaksFx { cfx::HitStreaks eff; u32 gid; Vec3 pos; };
    std::vector<HitStreaksFx> hitStreaks_;  // EF_HITLINE4-7 (the Taekwon kicks)
    struct ConfettiFx { cfx::Confetti eff; Vec3 pos; };
    struct RainbowFx { cfx::Rainbow eff; Vec3 pos; Vec3 across; bool set = false; };
    struct SpeckPuffsFx { cfx::SpeckPuffs eff; Vec3 pos; };
    std::unordered_map<u32, cfx::SaintWings> saintWings_;
    struct RisingOrbsFx { cfx::RisingOrbs eff; u32 gid = 0; Vec3 pos; bool repair = false; };
    std::vector<RisingOrbsFx> risingOrbs_;  // EF_HPTIME / SPTIME / CLEARTIME / HALLUTIME / REPAIRTIME  // EF_SAINTWING on a unit's back, until the map changes
    std::vector<SpeckPuffsFx> speckPuffs_;  // EF_PEONG, EF_MOVE_COORDINATE, EF_STORMKICK4/5, where made
    std::vector<RainbowFx> rainbows_;  // EF_RAINBOW, where the unit was
    std::vector<ConfettiFx> confetti_;  // EF_COLORPAPER / 2 (the wedding), where it was thrown
    std::vector<cfx::Fireworks> fireworks_;  // EF_POKJUK over the player, until the map changes
    std::vector<double> pokSounds_;          // EF_POKJUK_SOUND: the next time 폭죽.wav is due (every 2002 ticks)  // EF_SHIELDBOOMERANG3 (Shield Chain)  // EF_MAGNUM2 (Spiral Pierce)  // EF_CURSEATTACK's turning card over the unit  // Water Ball's splash, Jupitel Thunder's flashes
    struct PressureFx { cfx::Pressure eff; u32 gid = 0; Vec3 pos; bool sounded = false; double born = 0.0; };
    std::vector<PressureFx> pressures_;  // Gloria Domini's falling cross and ring (EF_PRESSURE)
    struct LevelSlashesFx { cfx::LevelSlashes eff; u32 gid = 0; Vec3 pos; const char* tex = "magic_blue.tga"; };
    std::vector<LevelSlashesFx> levelSlashes_;  // Kaizel's slashes of light (EF_KAIZEL)
    struct RisingBubblesFx { cfx::RisingBubbles eff; u32 gid = 0; Vec3 pos; const char* wave = nullptr; bool sounded = false; };
    std::vector<RisingBubblesFx> risingBubbles_;  // Kaahi's / Kaupe's bubbles (EF_HATED / EF_SMA_READY)
    struct SoulLinkFx { cfx::SoulLink eff; u32 gid = 0; Vec3 pos; int sounds = 0; };
    std::vector<SoulLinkFx> soulLinks_;  // the Spirit skills' Soul Link (EF_SOULLINK)
    struct BlackDevilFx { cfx::BlackDevil eff; Vec3 pos; };
    std::vector<BlackDevilFx> blackDevils_;  // the Devil status's spreading dark rings (EF_BLACKDEVIL)
    struct FlowerCastFx { cfx::FlowerCast eff; u32 gid = 0; Vec3 pos; bool sounded = false; };
    std::vector<FlowerCastFx> flowerCasts_;  // the Comforts' flower cast (EF_FLOWERCAST)
    struct StormRingsFx { cfx::StormRings eff; u32 gid = 0; Vec3 pos; bool sounded = false; double born = 0.0; };
    std::vector<StormRingsFx> stormRings_;  // Tornado Kick's stack of rings (EF_STORMKICK)
    struct StreakTrailsFx { cfx::StreakTrails eff; Vec3 pos; bool sounded = false; };
    std::vector<StreakTrailsFx> streakTrails_;  // Arrow Vulcan's streaks (EF_TRIPLEATTACK3)
    struct SlashSpinFx { cfx::SlashSpin eff; Vec3 pos; };
    std::vector<SlashSpinFx> slashSpins_;  // Estin's spinning square (EF_STIN)
    struct CometFx { cfx::Comet eff; Vec3 pos; };
    std::vector<CometFx> comets_;  // Estun's comet (EF_STIN3)
    struct HomingBladesFx { cfx::HomingBlades eff; Vec3 pos; u32 target = 0; Vec3 lastTarget; };
    std::vector<HomingBladesFx> homingBlades_;  // Esma's blades (EF_STIN2)
    struct SoulWavesFx { cfx::SoulWaves eff; Vec3 pos; bool sounded = true; };
    std::vector<SoulWavesFx> soulWaves_;  // Meteor Assault's slashes (EF_SOULBREAKER2)
    struct FeatherRingsFx { cfx::FeatherRings eff; u32 gid = 0; Vec3 pos; double born = 0.0; };
    std::vector<FeatherRingsFx> featherRings_;  // Sheltering Bliss's rings of ivy (EF_SPHEREWIND2)
    struct AcidWallFx { cfx::AcidWall eff; Vec3 pos; };
    std::vector<AcidWallFx> acidWalls_;  // Acid Demonstration's wall (EF_ACIDDEMON)
    struct CartSparksFx { cfx::CartSparks eff; u32 gid = 0; Vec3 pos; bool sounded = false; };
    std::vector<CartSparksFx> cartSparks_;  // Cart Termination's sparks (EF_CARTTER)
    struct LineLinkFx { cfx::LineLink eff; u32 from = 0, to = 0; Vec3 a, b; };
    std::vector<LineLinkFx> lineLinks_;  // Soul Change's tube of light (EF_LINELINK2)
    struct LineStreaksFx { cfx::LineStreaks eff; u32 gid = 0; Vec3 pos; double soundAt = 0.0; const char* sound = nullptr; const char* tex = "line3y.tga"; };
    std::vector<LineStreaksFx> lineStreaks_;  // Chain Crush's streaks (EF_CHEMICAL2DASH)
    struct WindArcsFx { cfx::WindArcs eff; Vec3 pos; u32 gid = 0; bool unit = false; };
    std::vector<WindArcsFx> windArcs_;  // Ganbantein's wind arcs (EF_WIND)
    struct SplineDrainFx { cfx::SplineDrain eff; u32 gid = 0; Vec3 pos; };
    std::vector<SplineDrainFx> splineDrains_;  // Soul Drain's particles (EF_ENERGYDRAIN)
    struct FanBeamsFx { cfx::FanBeams eff; u32 gid = 0; Vec3 pos; double soundAt = 0; const char* sound = nullptr; };
    std::vector<FanBeamsFx> fanBeams_;  // the bash bursts' beams (EF_BASH3D...)
    // Sounds the client plays some ticks into an effect (e.g. EF_MAGICCRASHER's at tick 25), following a unit
    struct TimedSfx { double at = 0.0; const char* path = nullptr; u32 gid = 0; Vec3 pos; };
    std::vector<TimedSfx> timedSfx_;
    struct ChemRaysFx { cfx::ChemRays eff; u32 gid = 0; Vec3 pos; };
    std::vector<ChemRaysFx> chemRays_;  // Chemical Protection's rays (EF_CHEMICALPROTECTION)
    struct TeiSparksFx { cfx::TeiSparks eff; u32 gid = 0; Vec3 pos; bool sounded = false; };
    std::vector<TeiSparksFx> teiSparks_;  // Back Stab's sparks (EF_BACKSTAP)
    struct SprayFx { cfx::Spray eff; u32 gid = 0; Vec3 pos; };
    std::vector<SprayFx> sprays_;  // Intimidate's squares / Mug's coins (EF_INTIMIDATE / EF_RG_COIN)
    struct SpinCrossFx { cfx::SpinCross eff; u32 gid = 0; u16 skill = 0; Vec3 pos; };
    std::vector<SpinCrossFx> spinCrosses_;  // the Sage zones' cast rings (EF_VOLCANO / DELUGE / VIOLENTGALE / LANDPROTECTOR)
    struct AbsorbRingsFx { cfx::AbsorbRings eff; u32 gid = 0; Vec3 pos; };
    struct PulseBandsFx { cfx::PulseBands eff; u32 gid = 0; Vec3 pos; };
    std::vector<PulseBandsFx> pulseBands_;
    struct PortalCloudFx { cfx::PortalCloud eff; u32 gid = 0; Vec3 pos; bool unit = false; };  // unit: gid is a skill unit (Warp Portal)
    std::vector<PortalCloudFx> portalClouds_;
    double lastSharpStreaksAt_ = -1.0;  // Sharp Shooting's EF_TRIPLEATTACK2 streaks, debounced per cast  // EF_PORTAL2 / EF_PORTAL3 (Portal.js), on their unit  // Heal.js's other columns (EF_HEAL4 / EXIT2 / ENTRY2 / GRADIUS_LASER)
    std::vector<AbsorbRingsFx> absorbRings_;  // Absorb Spirits' rings (EF_ABSORBSPIRITS)
    struct GrandCrossFx { cfx::GrandCross eff; u32 gid = 0; Vec3 wallsAt, crossAt; };
    std::vector<GrandCrossFx> grandCrosses_;  // Grand Cross's walls and cross (EF_GRANDCROSS)
    u16 lastGcSkill_ = 0;
    double lastGcAt_ = -1.0;
    struct QuadRingsFx { cfx::QuadRings eff; u32 gid = 0; u16 skill = 0; Vec3 pos; };
    std::vector<QuadRingsFx> quadRings_;  // Reflect Shield's / Defender's rings
    struct ColdHitFx { cfx::ColdHit eff; u32 gid = 0; Vec3 pos; };
    std::vector<ColdHitFx> coldHits_;  // the cold hit (EF_COLDHIT)
    std::vector<EndureFx> endures_;  // Endure (EF_ENDURE)
    struct PoisonFx { cfx::PoisonPuffs eff; bool detox = false; Vec3 pos; };
    std::vector<PoisonFx> poisonPuffs_;  // poison puffs (EF_PATTACK, EF_DETOXICATION)
    CharacterActor puffSprite_[2];       // 이펙트\particle3 (poison), particle2 (Detoxify)
    bool puffSpritesTried_ = false;
    struct ScatterFx { cfx::Scatter eff; Vec3 pos; };
    std::vector<ScatterFx> scatters_;  // Steal's sparkles (EF_STEAL), Mammonite's coins (EF_COIN)
    CharacterActor scatterSprite_[2];  // 이펙트\particle7, 이펙트\동전
    bool scatterSpritesTried_ = false;
    struct SandFx { cfx::SandSparks eff; Vec3 pos; };
    std::vector<SandFx> sandSparks_;  // Sand Attack's sparks (EF_SPRINKLESAND)
    struct ThrownFx { cfx::ThrownItem eff; Vec3 from; };
    std::vector<ThrownFx> thrown_;  // thrown items (EF_THROWITEM3, Stone Fling)
    Texture auraSparkleTex_, auraRingTex_, auraOrbTex_, auraOrb2Tex_;
    bool auraTexTried_ = false;
    cfx::QuadBatch cfxBatch_;
    void ensureAuraFx(Application& app);
    // effect textures by name (data/texture/effect/<name>), loaded once; null when the content lacks one
    std::unordered_map<std::string, Texture> fxTex_;
    struct BoltFx {
        cfx::BoltRain eff;
        u32 gid = 0;  // the target (followed while in sight)
        Vec3 pos;
    };
    std::vector<BoltFx> boltFx_;  // Cold Bolt as the client plays it (16.12)
    struct SoulFx {
        u32 src = 0;
        Vec3 srcPos;            // the caster's feet (followed while in sight)
        float dirX = 0, dirY = 1, distance = 0;  // to the target, client units on the ground (set at launch)
        int hits = 0;
        double born = 0.0;
    };
    std::vector<SoulFx> soulFx_;  // Soul Strike as the client flies it (16.12)
    std::vector<SoulFx> waterBalls_;  // Water Ball's balls on Soul Strike's path (EF_WATERBALL2), hits = 1
    CharacterActor waterSpr_;         // 이펙트\Waterball
    bool waterSprTried_ = false;
    CharacterActor soulSprite_;   // 이펙트\particle1
    bool soulSpriteTried_ = false;
    CharacterActor sparkSprite_;  // 이펙트\particle4 (Fire Bolt's sparks)
    bool sparkSpriteTried_ = false;
    const Texture* fxTexture(Application& app, const std::string& name);
    void drawAuras(Application& app, const WorldSpritePass& pass, bool ground);  // ground: rings, else orbs
    void ensureTurnUndeadFx(Application& app);  // load the three textures once
    // EF_BLESSING (AL_BLESSING): nostalre-style cyan ground disc + rising 축복 angel sprites + particle6
    // twinkles. Replaces the older coded cherub-orbit Blessing (now unused for skill 34).
    struct BlessingFx {
        BlessingEffect eff;
        u32 gid;   // the buffed unit to follow (0 = anchored at pos)
        Vec3 pos;  // fallback anchor
    };
    std::vector<BlessingFx> blessingFx_;
    Texture blessDiscTex_;                        // alpha_down.tga for the cyan ground disc
    bool blessDiscLoaded_ = false, blessDiscTried_ = false;
    CharacterActor blessAngelSpr_, blessTwinkleSpr_;  // 축복 + particle6 effect .spr, loaded once
    bool blessSprTried_ = false;
    void ensureBlessingFx(Application& app);
    // EF_AGIUP (AL_INCAGI 29): nostalre rising streak fountain (ac_center2.tga). Replaces the coded
    // yellow flower for Increase AGI only; the "AGI UP!" banner stays. Dec AGI (30) keeps its flower.
    struct AgiFx {
        AgiUpEffect eff;
        u32 gid;   // the buffed unit to follow
        Vec3 pos;  // fallback anchor
    };
    std::vector<AgiFx> agiFx_;
    Texture agiTex_;  // ac_center2.tga
    bool agiTexLoaded_ = false, agiTexTried_ = false;
    void ensureAgiFx(Application& app);
    // EF_HEAL (AL_HEAL 28): nostalre green radial rings + rising motes on the target. Replaces the coded
    // caster-circle + target orb-wall Heal.
    struct HealFx {
        HealEffect eff;
        u32 gid;   // the healed unit to follow
        Vec3 pos;  // fallback anchor
    };
    std::vector<HealFx> healFx_;
    Texture healRingTex_, healMoteTex_;  // alpha_down.tga + pok1.tga
    bool healTexReady_ = false, healTexTried_ = false;
    void ensureHealFx(Application& app);
    // EF_NAPALMBEAT (MG_NAPALMBEAT 11): nostalre cluster of additive explosion puffs (폭발1-8.tga) around
    // the target. Replaces the old coded particle blob for skill 11.
    struct NapalmFx {
        NapalmBeatEffect eff;
        u32 gid;   // the struck target to follow (0 = anchored at pos)
        Vec3 pos;  // fallback anchor
    };
    std::vector<NapalmFx> napalmFx_;
    Texture napalmTex_[NapalmBeatEffect::kTexFrames];  // 폭발1..8.tga, loaded once
    bool napalmTexReady_ = false, napalmTexTried_ = false;
    void ensureNapalmFx(Application& app);  // load the 8 explosion textures once
    // EF_EARTHSPIKE (WZ_EARTHSPIKE 90): nostalre stone-blade eruption at the cell (central spring blade +
    // ring of 6 rising blades). Spawned on the 0x117 ground channel; shares the QuadHorn blade primitive.
    struct EarthSpikeFx {
        EarthSpikeEffect eff;
        u32 gid;   // 0 -> ground-anchored at pos (the cell)
        Vec3 pos;  // cell world position
    };
    std::vector<EarthSpikeFx> earthSpikeFx_;
    Texture earthSpikeStoneTex_;  // stone.tga/.bmp
    bool earthSpikeTexReady_ = false, earthSpikeTexTried_ = false;
    void ensureEarthSpikeFx(Application& app);
    // EF_HEAVENSDRIVE (WZ_HEAVENDRIVE 91): nostalre 5x5 stone-blade grid rising at the cell. 0x117 ground
    // channel; reuses the QuadHorn primitive. Own stone texture so its commit reverts independently.
    struct HeavensDriveFx {
        HeavensDriveEffect eff;
        u32 gid;   // 0 -> ground-anchored at pos (the cell)
        Vec3 pos;  // cell world position
    };
    std::vector<HeavensDriveFx> heavensDriveFx_;
    Texture heavensDriveStoneTex_;  // stone.tga/.bmp
    bool heavensDriveTexReady_ = false, heavensDriveTexTried_ = false;
    void ensureHeavensDriveFx(Application& app);
    // EF_FROSTDIVER (MG_FROSTDIVER 15): nostalre burst of ice blades around the frozen target. 0x1de
    // target channel; follows the target. Reuses the QuadHorn primitive.
    struct FrostDiverFx {
        FrostDiverEffect eff;
        u32 gid;   // the frozen target to follow
        Vec3 pos;  // fallback anchor
    };
    std::vector<FrostDiverFx> frostDiverFx_;
    Texture frostDiverIceTex_;  // ice.tga
    bool frostDiverTexReady_ = false, frostDiverTexTried_ = false;
    void ensureFrostDiverFx(Application& app);
    // EF_YUFITEL (WZ_JUPITEL 84): nostalre plasma ball flying from caster to target. 0x1de channel; a
    // fixed world trajectory (no follow).
    struct JupitelFx {
        JupitelEffect eff;
    };
    std::vector<JupitelFx> jupitelFx_;
    Texture jupitelTex_[JupitelEffect::kTexCount];  // thunder_center + thunder_ball_a..f
    bool jupitelTexReady_ = false, jupitelTexTried_ = false;
    void ensureJupitelFx(Application& app);
    // #146 delayed coded bursts (e.g. Magnificat's 2nd flower fires 0.5 cycle after the 1st). Fired by
    // emitSkillBurst when time_ reaches `at`.
    struct PendingBurst { u16 skillId; Vec3 pos; double at; };
    std::vector<PendingBurst> pendingBursts_;
    std::unordered_map<std::string, StrEffect> skillFxCache_;  // .str name -> loaded effect (cached)
    // Warm cache F4 (S. 17.12): when each loaded .str was last asked for (steady seconds; a running effect asks every
    // frame), so the ones unused longest go with the free textures by age. The coded ones (coded_*) never go.
    std::unordered_map<std::string, double> skillFxUsed_;
    void idleWarm(std::vector<std::pair<double, u64>>& out) const;  // icons + effects not asked for 3 s
    u64 idleWarmBytes() const;
    u64 evictWarmOlderThan(double idleSec, usize& icons, usize& effects);
    StrEffect* skillEffect(Application& app, const char* name);  // load+cache a .str by name, or null
    bool skillEffectPending(Application& app, const char* name);  // its background load still running
    // Build the coded skill effects reproduced from the exe (magnum/bash) into skillFxCache_ once, so
    // skillFx_ can play them by name ("coded_magnum"/"coded_bash"). No-op after the first call.
    void ensureCodedFx(Application& app);
    void spawnMagnum(Application& app, const Vec3& at);  // ring of fire billboards + central blast
    bool codedFxBuilt_ = false;
    // Play a multi-file "%d" effect sequence (effectFxSeq id, e.g. 49 FireHit1..3) at `at`: one
    // SkillFx per frame, back-to-back, + the frame-0 .wav. Reused by the 0x1f3 handler and the
    // skill-damage path (element hit of a bolt spell). No-op if the id has no sequence.
    void playEffectSeq(Application& app, u16 effectId, const Vec3& at);
    // Coded skill effects with no .str (Magnum Break fire ring, Grimtooth ground spikes): a particle
    // burst drawn as additive billboards, reusing the world-sprite pass + a generated soft-glow tex.
    ParticleSystem skillParticles_{512};
    bgfx::TextureHandle particleTex_ = BGFX_INVALID_HANDLE;
    bool particleTexReady_ = false;
    double lastBurstAt_ = 0.0;  // debounce a multi-hit coded burst (magnum fires one 0x1de per victim)
    float statusAuraPhase_ = 0.0f;  // throttle timer for the persistent status-aura puffs (#146)
    u16 lastFxSkill_ = 0;       // last skill that spawned a burst effect (debounce key)
    std::unordered_map<u32, u16> castFxFired_;  // gid->skillId whose coded flower already fired at cast-
                                                // begin (0x13e), so the matching 0x11a doesn't re-fire it
                                                // (S.: "аги и эффект цветка должен начинаться с начала каста")
    double lastSkillSfxAt_ = -1e9;  // debounce the per-cast skill sound (one 0x1de per victim otherwise)
    u16 lastSkillSfxId_ = 0;
    // Spawn a coded skill particle burst. part: 0=all, 1=ground cast circle only (fire at the CASTER),
    // 2=effect only, no ground circle (fire at the TARGET). S.: "круг под ногами у кастующего, эффект на цели".
    void emitSkillBurst(Application& app, u16 skillId, const Vec3& at, int part = 0);
    void emitElementBurst(Application& app, u8 element, const Vec3& at, bool flash = true, int sparkMul = 1);  // #144 element-based fallback burst (flash=false: sparks only; sparkMul scales spray)
    void drawSkillParticles(const WorldSpritePass& pass);  // additive billboard pass over live particles
    std::vector<bgfx::TextureHandle> fxTextures_;     // registry; Particle.fxTex indexes this
    std::unordered_map<std::string, int> codedFxTex_;        // data/texture/effect/<name> -> registry index
    enum class FxTexState : u8 { Ready, Loading, Missing, BuiltInGlow };
    std::vector<FxTexState> fxTexState_;              // parallel to fxTextures_
    struct CodedFxLoad {
        std::string name;
        int idx = 0;
        std::future<std::optional<Image>> img;
    };
    std::vector<CodedFxLoad> codedFxLoads_;           // read + decoded on workers
    void pumpCodedFxTextures();
    // Load a plain GRF effect texture (e.g. ring_yellow.tga) into fxTextures_ for Particle.fxTex.
    int codedFxTexId(Application& app, const char* effName, bool flipV = false, bool cornerKey = false);
    // Ambient map effects (#32): RSW effect emitters with a CODED look (no .str) — 44 = chimney
    // smoke, 45 = fireflies, 165 = sparkles. Each placed emitter drips particles into ambientFx_;
    // emitters far from the player are skipped, so dense towns (Prontera has 152 smokes) stay cheap.
    struct AmbientEmitter {
        Vec3 pos;
        int id = 0;        // RSW effect id (44/45/165)
        float period = 0;  // seconds between particle spawns
        float acc = 0;     // accumulated time toward the next spawn (staggered at init)
        int seed = 0;      // per-emitter hash seed so neighbours don't move in lockstep
    };
    std::vector<AmbientEmitter> ambientEmitters_;
    ParticleSystem ambientFx_{4096};  // + footprints that last 10 s (S. 16.12)
    void updateAmbientFx(float dt);  // emit from near emitters + advance the pool
    // Weather (#32): the SERVER drives it — rAthena mapflags (sakura/snow/rain/leaves) make
    // clif_weather_check send ZC_NOTIFY_EFFECT2 (0x1f3) with the weather EF id on map entry.
    // We keep the active set and rain the matching particles around the player.
    std::vector<int> weather_;   // active weather EF ids (161 rain / 162 snow / 163 sakura / 333 leaves)
    float weatherAcc_ = 0;       // fractional particles owed to the emission rate
    int weatherSeed_ = 0;
    // Atmospheric life (#fxlife): player-centred wandering butterflies and floating dust motes,
    // independent of RSW emitters (like weather). Deterministic hash seeds; each gated by its toggle.
    float butterflyAcc_ = 0;
    int butterflySeed_ = 0;
    float moteAcc_ = 0;
    int moteSeed_ = 0;
    // Water wake trails (#watertrail): throttle + seed for ripple rings under moving units on water.
    float waterTrailAcc_ = 0;
    int waterTrailSeed_ = 0;
    bool footprintsOn_ = true;  // Application::footprints(), copied each frame for updateAmbientFx
    struct FootTrack {
        Vec3 last{0, 0, 0};  // where this unit's last print went (its path, not the offset foot)
        bool left = false;   // the next print's foot
        bool seen = false;   // touched this pass (entries of units gone are dropped)
    };
    std::unordered_map<u32, FootTrack> footTracks_;  // per walking unit (0 = me): prints by distance walked
    // The clouds, fog or stars round the player on the maps that have them (world/SkyClouds).
    SkyClouds skyClouds_;
    int skyCloudsNext_ = kNoClouds;  // to start with the next frame: the player is put on the map after its effects
    void updateSkyClouds(double dt);
    void drawSkyClouds(Application& app, const WorldSpritePass& pass);
    void drawMapSmoke(Application& app, const WorldSpritePass& pass);
    // Quick-slot / hotkey bar: 5 rows x 12 slots, drawn as 3 groups of 4. Default mode = 1 row;
    // the expand button cycles 1->2->3->4->5. Row r is bound to F1-F12 / QWERTY top / home / bottom
    // / number row (platform -> in.hotkeyRow/Col). Slots are filled by dragging a skill (skill
    // window) or an item (inventory) onto them.
    struct HotSlot {
        u8 kind = 0;    // 0 = empty, 1 = skill, 2 = item
        u16 id = 0;     // skill id or item nameid
        u16 level = 0;  // skill cast level
    };
    HotSlot hotbar_[5][12];
    int hotbarRows_ = 1;            // visible rows (1..5) -- the 5 modes
    float hotbarX_ = 0, hotbarY_ = 0;  // top-left on screen (draggable)
    bool hotbarPlaced_ = false;        // false until the default position is computed once
    float hotbarLastW_ = 0.0f;         // logical canvas width last frame; re-center on an orientation change
    bool hotbarDirty_ = false;         // a layout change is pending a (debounced) disk write
    double hotbarSaveAt_ = 0.0;        // flush the pending write once time_ passes this (coalesce bursts)
    bool hotbarPressed_ = false;       // a press landed on the panel (may become a drag or a click)
    bool hotbarPressOnSlot_ = false;   // the press started on a slot -> activate it, never drag (S.)
    // Chat binds (Alt+1..0 -> a chat command): an editable Shortcut List (Alt+M) + a 5x2 clickable
    // panel, both saved per char like the hotbar (S.).
    std::array<std::string, 10> binds_;  // slot 0 = Alt+1 .. slot 8 = Alt+9, slot 9 = Alt+0
    bool bindsWindowOpen_ = false;       // the Shortcut List editor window (Alt+M)
    int bindEditIndex_ = -1;             // which bind row is being edited (-1 = none)
    ui::TextField bindEdit_;             // shared edit field for the focused bind row
    bool bindsPanelOpen_ = false;        // the 5x2 binds panel is shown (toggled by the ALT button)
    bool bindsPanelPlaced_ = false;      // false until the default position (below main menu) is set
    float bindsPanelX_ = 0, bindsPanelY_ = 0;  // panel top-left (draggable, saved)
    bool bindsPanelDragging_ = false;
    void fireBind(Application& app, int slot);   // send a bind's command to chat
    void drawBindsWindow(Application& app);      // the Alt+M Shortcut List editor
    void drawBindsPanel(Application& app);       // the 5x2 clickable binds panel
    bool hotbarRightWasDown_ = false;  // RMB edge tracker for clearing a slot (right-click frees it)
    bool hotbarDrag_ = false;          // press moved enough to drag the panel
    float hotbarGrabX_ = 0, hotbarGrabY_ = 0;  // cursor-to-origin offset while dragging
    int hotbarPressX_ = 0, hotbarPressY_ = 0;  // press point, to tell a click from a drag
    // Skill target-selection: a single-target/ground skill (from the skill window or a hotbar slot)
    // waits for the player to click a unit/cell. The cursor shows the TARGET action; Shift casts on
    // any class (a buff onto a mob, a debuff onto a player). Self skills (endure) skip this. (S. spec.)
    bool skillTargeting_ = false;
    u16 skillTargetId_ = 0, skillTargetLevel_ = 0, skillTargetInf_ = 0;
    bool leadSuppressedUntilUp_ = false;  // after a skill cast, hold-to-lead is off until the button lifts
    // Approach-to-range: the server rejects an out-of-range targeted/ground skill (unit.c returns 0,
    // no server walk), so the client walks into range and then fires. (S.: "баш/соник/радиусные --
    // чар не подходит для атаки/каста".)
    bool pendingSkill_ = false, pendingSkillGround_ = false;
    u16 pendingSkillId_ = 0, pendingSkillLevel_ = 0, pendingSkillRange_ = 1;
    // Last ground-skill WE cast (id+level), captured at send time so the matching ZC_NOTIFY_GROUNDSKILL
    // (0x115, which carries no level) can size level-scaled visuals like Arrow Shower's arrow volley.
    u16 lastGroundSkill_ = 0, lastGroundLevel_ = 0;
    u32 pendingSkillGid_ = 0;                          // targeted unit to close on (0 = ground cast)
    u16 pendingSkillX_ = 0, pendingSkillY_ = 0;        // ground target cell
    u16 pendingWalkX_ = 0xFFFF, pendingWalkY_ = 0xFFFF;  // debounce the chase-walk goal
    double pendingSkillExpire_ = 0.0;                  // give up chasing after this
    CharacterActor cursor_;  // RO mouse-cursor sprite (data/sprite/cursors), drawn in 2D
    CharacterActor emote_;   // shared emoticon sprite (data/sprite/이펙트/emotion), drawn 2D over heads
    bool emoteLoaded_ = false;
    struct Emote {
        u32 gid;
        u8 type;
        double born;
    };
    std::vector<Emote> emotes_;  // active emoticons over units (gid, emote index, spawn time)
    // Occlusion of the emoticons (drawn 2D): a probe at kEmoteProbeHeight above the unit, per gid.
    static constexpr float kEmoteProbeHeight = 1.0f;  // world units (~head top; a GAT cell is 0.5)
    std::unordered_map<u32, bgfx::OcclusionQueryHandle> emoteQuery_;
    std::unordered_map<u32, bool> emoteVisible_;  // this frame's verdict (previous frame's query)
    ShadowRenderer shadow_;  // flat ground shadow oval under each actor's feet
    LightGlowRenderer glow_;  // additive glow per RSW point light (dungeon volumetric light, #117 B)
    std::unordered_map<u32, MapActor> actors_;         // other units, keyed by gid
    std::unordered_map<u32, WarpUnit> warps_;          // skill warp-portal swirls, keyed by gid
    std::unordered_map<u32, GroundUnit> groundUnits_;  // trap/wall/zone ground units, keyed by gid
    std::unordered_set<u32> myGroundUnits_;  // cells of my ground skills, kept after they end: the last hit may come later
    std::unordered_map<u32, u16> groundSkillByCaster_;  // caster gid -> last ground skill cast (to resolve the shared 0x86 dummy unit)
    std::set<u32> dynBlocked_;                          // cells the server blocked at runtime (Ice Wall,
                                                        // 0x192), key = (y<<16)|x; makes cellWalkable false
    std::vector<WarpUnit> mapEffects_;                  // RSW effect sprites (torch flames, ...)
    // RSW .str effects (looped in place), #32; phase: where in its loop it starts, a share of its duration (the
    // underwater bubbles each their own, S. 21.12 «все синхронно работают»)
    struct MapStrFx { Vec3 pos; const char* name; float phase = 0.0f; };
    std::vector<MapStrFx> mapStrFx_;
    struct MapTorch { Vec3 pos; float halfSide = 1.0f; const char* name = ""; int model = -1; };  // RSW coloured torches
    std::vector<MapTorch> mapTorches_;
    struct MapGlow { Vec3 pos; float corner = 3.0f, angle = 0.0f; const char* tex = ""; bool teal = false; int model = -1; };  // RSW glows
    std::vector<MapGlow> mapGlows_;
    std::vector<PointLight> mapLights_;     // every lamp, torch and glow of the map, as they light the sprites
    EffectLights fxLights_;                 // the light of the effects drawn (S. 25.12)
    std::vector<PointLight> townLights_;    // the street lamps near by, lit at night (gatherTownLamps)
    std::vector<LightGlowRenderer::Glow> townGlows_;  // and the halos round their glass
    std::vector<PointLight> spriteLights_;  // those near the camera this frame, the flames trembling
    void gatherSpriteLights(const Vec3& around);
    std::unordered_map<u32, std::string> names_;       // gid -> name (from ZC_ACK_REQNAME)
    std::unordered_map<u32, std::string> charNames_;   // char id -> name (0x194): forgers / brewers of items
    std::unordered_set<u32> charNameAsked_;            // char ids already asked for (0x00a2), once each
    std::unordered_map<u32, std::string> guildNames_;  // gid -> guild name (from 0x195 @54)
    std::unordered_map<u32, std::string> vendingNames_;  // gid -> vend shop title (ZC_STORE_ENTRY)
    std::unordered_map<u32, net::ChatRoomInfo> chatRooms_;  // ownerGid -> chat room over that unit (#78)
    std::unordered_map<u32, int> mobHpPct_;            // gid -> mob HP% (parsed from 0x195 info)
    std::unordered_map<u32, double> nameReqAt_;         // gid -> last name-request time (throttle)
    // Active skill casts (ZC_USESKILL_ACK 0x13e): a progress bar under the caster until end/cancel.
    struct CastBar { double start = 0.0, end = 0.0; u16 skillId = 0; double lastCircle = 0.0; };
    std::unordered_map<u32, CastBar> castBars_;        // gid -> in-progress cast
    // Overhead skill-name "shout" (S.: при касте над головой имя скилла на 1.5с) -> gid -> {name, until}.
    struct SkillShout { std::string name; double until = 0.0; };
    std::unordered_map<u32, SkillShout> skillShouts_;
    // What a unit last said in public chat, over its head for a while (S. 20.12: «текста над головой того, что
    // говорит в чат»), keyed by its id (ours: the account id).
    struct ChatBubble { std::string text; double until = 0.0; };
    std::unordered_map<u32, ChatBubble> chatBubbles_;
    void noteSkillShout(u32 gid, u16 skillId);         // record a 1.5s overhead skill-name yell for a caster
    u32 hoveredGid_ = 0;
    u32 plateGid_ = 0;   // name-plate target: hover OR the magnet-snapped mob                                // unit under the cursor this frame
    net::Connection conn_;
    // bProxy (S. 23.12): a bot attached to this character. The proxy itself lives in the Application.
    net::BProxyPriority bproxyPrio_;
    bool bproxyOpen_ = false;    // its settings window
    bool bproxyPaused_ = false;  // Play / Pause under the basic info
    double bproxyLastHit_ = -100.0;
    int bproxyFocus_ = -1;       // text field: 0 port, 1 login, 2 password
    ui::TextField bproxyPort_, bproxyLogin_, bproxyPass_;
    std::vector<net::LocalAddress> bproxyAddrs_;
    std::string bproxyError_;
    void updateBProxy(Application& app);
    void bproxySyncUi(const std::vector<u8>& packet);  // the bot answered a dialog / shop: ours follows
    std::string bproxyWho(Application& app) const;
    void toggleBProxyWindow(Application& app);
    void drawBProxyWindow(Application& app, InputState& uin, float bx, float by, float w, float cy);
    float bproxyWindowH() const;
    void drawBProxyPlayPause(Application& app, float x, float y);
    // The built-in bot's window (S. 23.12): Ctrl+B; its button under bProxy stays hidden until S. says so.
    bot::BotWindow bot_;
    bool botRuns_ = false;  // the built-in bot had been started
    void updateBot(Application& app);
    void startBot(Application& app);
    void stopBot(Application& app);
    void toggleBotWindow(Application& app);
    void drawBotWindow(Application& app, InputState& uin, float x, float y, float w, float h);
    std::string mapBase_;

    // Billboard pass: actors drawn as depth-tested quads in the 3D view (view 0)
    // so the map occludes them. Reuses the alpha-cutout model shader.
    bgfx::ProgramHandle spriteProg_ = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle cfxProg_ = BGFX_INVALID_HANDLE;  // client effects: vs_sprite3d + fs_sprite
    Gr2Models gr2Models_;  // Granny 3D models for flag/guardian/emperium actors (#31/#71)
    bgfx::ProgramHandle spriteLitProg_ = BGFX_INVALID_HANDLE;   // vs_sprite3d + fs_spritelit
    bgfx::UniformHandle spriteNrmSampler_ = BGFX_INVALID_HANDLE;  // s_nrm (slot 1)
    bgfx::UniformHandle spriteLightU_ = BGFX_INVALID_HANDLE;      // u_spriteLight
    bgfx::ProgramHandle spriteShadowProg_ = BGFX_INVALID_HANDLE;  // into the sun's shadow map
    bgfx::UniformHandle spriteRimU_ = BGFX_INVALID_HANDLE;        // u_spriteRim
    bgfx::UniformHandle spritePointU_ = BGFX_INVALID_HANDLE;      // u_spritePoint[3]
    bgfx::UniformHandle spriteSampler_ = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle spriteBias_ = BGFX_INVALID_HANDLE;  // per-layer sprite depth bias
    bgfx::UniformHandle spriteFade_ = BGFX_INVALID_HANDLE;  // sprite alpha (dying-corpse dissolve)
    bgfx::VertexLayout spriteLayout_;
    // Feet-visibility occlusion (#36): one GPU occlusion query per actor (keyed by gid; the
    // player uses its accountId). Each frame a tiny quad at the actor's feet is submitted with
    // its query on view 0 AFTER the map/model depth (view 0 forced Sequential) but before the
    // sprite; the PREVIOUS frame's result decides whether the sprite draws on top (feet
    // visible -> nothing between camera and feet) or is occluded normally. Caps-gated.
    std::unordered_map<u32, bgfx::OcclusionQueryHandle> feetQuery_;
    std::unordered_map<u32, bgfx::OcclusionQueryHandle> plaqueQuery_;  // overhead vending-plaque occlusion
    bool feetOcclusionOk_ = false;  // BGFX_CAPS_OCCLUSION_QUERY present + overlay program valid
    // Submit a tiny depth-tested probe at `world` (view 0, after the map) and return the PREVIOUS frame's
    // result (Visible = nothing was drawn between camera and the point). `queries` keys the per-actor query
    // handle so different probes (feet vs. head plaque) on the same actor don't clash.
    bool occProbe(std::unordered_map<u32, bgfx::OcclusionQueryHandle>& queries, u32 gid, const Vec3& world);
    bool feetTestVisible(u32 gid, const Vec3& feetWorld) { return occProbe(feetQuery_, gid, feetWorld); }
    // The last feet probe of gid says the feet are behind a wall / house (no probe or no result yet -> false).
    bool feetOccluded(u32 gid) const {
        if (!feetOcclusionOk_) return false;
        const auto it = feetQuery_.find(gid);
        return it != feetQuery_.end() && bgfx::isValid(it->second) &&
               bgfx::getResult(it->second, nullptr) == bgfx::OcclusionQueryResult::Invisible;
    }
    bool plaqueTestVisible(u32 gid, const Vec3& world) { return occProbe(plaqueQuery_, gid, world); }

    // Ground-decal pass: flat translucent quads on the terrain (the hovered-cell
    // cursor and the walk-path line). Untextured position+colour.
    bgfx::ProgramHandle overlayProg_ = BGFX_INVALID_HANDLE;
    bgfx::VertexLayout overlayLayout_;

    Phase phase_ = Phase::Connecting;
    bool sentEnter_ = false;
    bool aidConsumed_ = false;
    double connectStartT_ = 0.0;  // when the current map-server handshake began (watchdog timeout)
    double mapEnterT_ = 0.0;      // when we last entered InGame (for the disconnect-cause diagnostic)
    u16    lastRecvCmd_ = 0;      // last packet opcode the server sent us in-game (disconnect-cause diagnostic)
    std::vector<u16> recentRecv_; // ring of the last ~24 server opcodes (disconnect-cause diagnostic, S.)
    int    lastBanCode_ = -1;     // reason code from an in-game SC_NOTIFY_BAN (0x81) if the server sent one before dropping us; -1 = none
    net::MapAuth auth_;
    bool haveAuth_ = false;
    Vec3 playerPos_{0, 0, 0};
    bool seamlessSync_ = false;  // a seamless map change in progress (the server's sync, the run-in): WAIT cursor
    bool runInGlide_ = false;  // the seamless run-in from where he stood (height off the walkable ground: straight)

    // Combat: the monster we're attacking (continuous attack, server-driven) and
    // floating damage numbers shown above the unit that took the hit.
    u32 attackTarget_ = 0;
    int atkRange_ = 1;  // player's weapon attack range from ZC_ATTACK_RANGE (0x13a); melee=1, bow~5 (S. archer)
    double lastAttackAt_ = 0.0;
    double lastAutoTargetScan_ = 0.0;  // throttle the auto-attack path-distance target scan (#76)
    std::unordered_map<u32, double> autoUnreachUntil_;  // mob gid -> time it may be pathed to again
    // Auto-attack (#76): a bottom-right panel of toggles. AutoAttack locks the nearest filtered mob.
    bool autoAttackOn_ = false;
    bool autoHpOpen_ = false, autoSpOpen_ = false, autoFilterOpen_ = false;  // panel sub-windows (WIP)
    std::set<u16> autoMobOff_;  // ACTIVE map's excluded view-classes (mirror of autoMobOffMaps_[mapBase_])
    std::unordered_map<std::string, std::set<u16>> autoMobOffMaps_;  // per-map auto-attack filter (#76)
    std::vector<u16> autoHpItems_, autoSpItems_;  // nameids to auto-use when HP/SP is low (basket)
    int autoHpPct_ = 50, autoSpPct_ = 50;         // use the items below this % (default 50)
    double lastAutoHpUse_ = 0.0, lastAutoSpUse_ = 0.0;  // >=0.5s between auto-uses
    float autoHpRect_[4] = {0, 0, 0, 0}, autoSpRect_[4] = {0, 0, 0, 0};  // basket drag-drop targets
    double lastLeadAt_ = 0.0;   // min-interval floor for click-hold "lead the char toward the cursor" walks
    u16 leadCellX_ = 0xFFFF, leadCellY_ = 0xFFFF;  // last cell we led toward; re-issue when the cursor moves off it
    double playerAttackUntil_ = 0.0;  // play our attack motion while time < this (from ZC_NOTIFY_ACT)
    double playerAttackStart_ = 0.0;  // when our swing began (the attack motion plays from here)
    double playerCastUntil_ = 0.0;    // play the CAST motion (12) while time < this: instant no-damage/buff
                                      // skills (Change Cart etc.) that have no cast bar (S.: "анимация каста, не атаки")
    double playerHurtUntil_ = 0.0;    // play our hurt/flinch motion while time < this (on taking damage)
    double playerHurtStart_ = 0.0;    // when the flinch began (duration = dmotion from the 0x8a packet)
    double moveBlockedUntil_ = 0.0;   // can't start a walk until here after a hit (2x dmotion; S. wanted
                                      // a longer post-hit stagger so you can't outrun a mob crowd)
    enum class DmgKind { Number, Crit, Miss, Lucky, Heal, SpHeal };
    struct DamageText {
        Vec3 pos;
        std::string text;     // digit string (Number/Crit); empty for Miss/Lucky
        double born;
        float drift = 0.0f;   // horizontal scatter (px) the number fans out by
        DmgKind kind = DmgKind::Number;
        bool toSelf = false;    // damage WE take -> red (else dealt -> white)
        bool dbl = false;       // double attack (type 8) -> yellow
        bool fromSelf = false;  // WE are the attacker (src==us) -> a miss WE made shows red
    };
    std::vector<DamageText> dmgTexts_;
    // The experience gained, over the monster that gave it (see ExpFloat.hpp).
    struct ExpText { Vec3 pos; u32 base, job; double born; int row; };
    std::vector<ExpText> expTexts_;
    ExpMatcher expMatch_;
    int baseUps_ = 0, jobUps_ = 0;              // levels gained since the last experience packet
    u32 baseOldNext_ = 0, jobOldNext_ = 0;      // ... and what the level that ended needed
    int dmgSeq_ = 0;  // rotates the per-hit horizontal scatter so stacked hits fan out

    // Flying arrows for the player's own bow shots (S.). Only the player spawns them, so ranged
    // mobs/other players never do (the reason the earlier blanket version was dropped).
    struct Arrow {
        Vec3 from, to;  // chest-height endpoints (world)
        double born;
        double dur;     // flight time (s)
        const char* sprite = nullptr;  // a monster's own bullet (rbl AttackEffectTable PROJECTILE); null = the arrow
    };
    std::vector<Arrow> arrows_;
    // the ACT frame sounds a unit's body passed this frame (CharacterActor::takeFrameSounds), played at `pos`;
    // "atk" is the weapon's swing (a PC's; a monster has none)
    void playFrameSounds(Application& app, CharacterActor& sprite, const Vec3& pos, bool pc, u16 weapon);
    std::vector<Arrow> boomerangs_;  // CR_SHIELDBOOMERANG (251) flying shields (same from/to/born/dur model)

    // Magnum Break (7): the original is a 3D translucent hemisphere DOME + a faint ground ring
    // expanding over ~0.7s (S. reference). Billboards render as squares, so this is real geometry:
    // a generated hemisphere mesh drawn translucent, scaled + faded over its life, at the caster.
    struct MagnumFx { Vec3 center; double born; };
    std::vector<MagnumFx> magnumFx_;
    // #146 Ruwach: a comet (bright head + tail) that ORBITS the char for a fixed time (S.: "должна быть
    // комета и летать вокруг чара"). Persistent: each frame we place the comet on its circle + spawn tail.
    // 24=Ruwach comet, 34=Blessing angels. gid = the unit to FOLLOW (S.: effect sprites must track the
    // char globally); center is the fallback spawn pos when gid is unknown/out of view.
    struct RuwachFx { Vec3 center; double born; u16 skill = 24; u32 gid = 0; double lastEmit = 0; };
    std::vector<RuwachFx> ruwachFx_;
    // #146 Persistent status auras on OTHER units. clif_status_change sends 0x196 to AREA for every
    // player status (server status.c: pcdb_checkid -> clif_status_change), so we ALSO receive allies'
    // SI_ on/off accurately — no duration guessing needed (S.: "длительность статусов можешь брать с
    // сервера" -> use the explicit flag=0). Track only aura-relevant SI_ per non-self gid; dropped on
    // flag-off / vanish (0x80) / map change. Self is driven by activeStatus_.
    std::unordered_map<u32, u8> guardUnits_;  // gid -> Kyrie 1 / Auto Guard 2 / Parrying 4 on (EF_GUARD on a block)
    std::unordered_map<u32, std::set<u16>> unitStatus_;  // gid -> active aura / look SI_ (other units)
    // rbl EntityRender renderSecondBody: Assumptio's halo and the afterimage trail (EF_MAKEBLUR) of the quickens,
    // Overthrust, Explosion Spirits, Berserk (snapshots while walking, 80 ms apart, 5 kept, 400 ms each) and
    // Bunsinjyutsu (white, while attacking, 560 ms apart). gid -> its snapshots.
    struct TrailSnap { Vec3 pos; u8 dir; Anim anim; double clock, animStart, walkDist, at; };
    struct Trail { std::deque<TrailSnap> snaps; double last = 0.0; };
    std::unordered_map<u32, Trail> trails_;
    bool statusOn(u32 gid, bool self, u16 si) const {
        if (self) return activeStatus_.count(si) != 0;
        auto it = unitStatus_.find(gid);
        return it != unitStatus_.end() && it->second.count(si) != 0;
    }
    void drawSecondBody(const WorldSpritePass& pass, CharacterActor& sp, u32 gid, bool self, const Vec3& drawPos,
                        u8 dir, Anim anim, double clock, double animStart, float alpha, float scale, bool onTop,
                        const Vec3& light);
    // gid -> SI_ with an icon, for the Party list. 0x196 is AREA: we only see a member's buffs while they are
    // in view, and the server does not resend them on re-entry, so the set is dropped when they leave view.
    std::unordered_map<u32, std::set<u16>> partyStatus_;
    void drawMagnumDomes(const WorldSpritePass& pass);

    // Bolt-spell projectiles (S. spec, exe-sourced): `div` element balls FALL onto the target, each
    // dealing total/div and showing its own number. Fire Bolt = 이펙트\fireball.spr, Cold Bolt =
    // 이펙트\waterball.spr (verified in uaRO.exe CEffect + data.grf). Same from->to falling-sprite
    // model as arrows_; count/damage come from the server 0x1de (div/damage). `sprite` = effect .spr
    // basename (loaded from data/sprite/이펙트/).
    // faceFlight: ignore `roll` and turn the ball along its on-screen flight every frame (the ball leads, the
    // tail trails back toward where it came from). fireball.spr is drawn ball-UP / tail-down.
    struct Fireball { Vec3 from, to; double born, dur; const char* sprite; float roll = 0.0f; float scale = 1.0f;
                      bool faceFlight = false; float alpha = 1.0f; bool additive = true;
                      u32 towardGid = 0;  // set: a still sprite whose action faces this unit as the camera sees it
                    };
    std::vector<Fireball> fireballs_;
    // Sprites the client plays over a unit (roBrowserLegacy Rag/SpriteEffect.js EffectSprite, CRagEffect
    // TexturedClassChange): data/sprite/이팩트/<sprite>.spr from `start` ticks on, a frame every `animSpeed` ticks,
    // once through (or until `life` ticks from born), `lift` client units up, following `gid`. `facing`: the action
    // by the screen quarter of the way to `toward` (as the Fireball's towardGid; -1 = use `action`).
    struct SpriteFx { const char* sprite = nullptr; u32 gid = 0; Vec3 pos; double born = 0.0; int action = 0;
                      u16 status = 0;     // non-zero: kept while the unit has this SI_ (rbl StatusChangeEffects relaunch)
                      bool hold = false;  // holds its last frame instead of ending (GroundSprite.js held)
                      int animSpeed = 2, start = 0, life = 100; float lift = 0.0f, size = 1.0f;  // animSpeed 0: the ACT's own pace
                      bool loop = false;  // plays its frames over and over for its life
                      float alpha = 1.0f;
                      Vec3 tint{1.0f, 1.0f, 1.0f};  // multiplies the sprite's colours (EF_DARKBREATH: red)
                      std::array<int, 4> facing{-1, -1, -1, -1}; u32 toward = 0;
                      // SuperAngel.js (EF_ANGEL2 / 3): its kind (0 angel, 1 wings, 2 / 3 feathers, 10 hanbok angel,
                      // 11 its wings; -1 not one) and the master's tick it came on; its alpha, rise and frames by age
                      int angel = -1, late = 0; };
    std::vector<SpriteFx> spriteFxs_;
    struct KouenkaFx { cfx::Kouenka eff; Vec3 pos; };
    struct KyrieCageFx { cfx::KyrieCage eff; u32 gid = 0; Vec3 pos; };
    std::vector<KyrieCageFx> kyrieCages_;  // barrier cages (EF_GUARD family)
    struct GlowAuraFx { cfx::GlowAura eff; u32 gid = 0; Vec3 pos; };
    struct EnhanceFx { cfx::Enhance eff; Vec3 pos; };
    std::vector<EnhanceFx> enhances_;  // Enhance's pillar and streaks (EF_ENHANCE)
    struct LightSphereFx { cfx::LightSphere eff; u32 gid = 0; Vec3 pos; };
    std::vector<LightSphereFx> lightSpheres_;  // the ball of light round units (EF_LIGHTSPHERE, EF_LIGHTSPHERE2)
    struct TwinkleFx { cfx::TwinkleRing eff; u32 gid = 0; Vec3 pos; };
    std::vector<TwinkleFx> twinkleRings_;  // Circle Power's twinkles (EF_CIRCLEPOWER*, EF_SU_SOUL_ATTACK)
    struct ChimneyFx { cfx::ChimneyPuffs eff; u32 gid = 0; Vec3 pos; };
    std::vector<ChimneyFx> chimneyPuffs_;  // chimney smoke puffs over units (EF_SMOKE)
    CharacterActor chimneySprite_;  // 굴뚝연기
    bool chimneySpriteTried_ = false;
    struct FrostMotesFx { cfx::FrostMotes eff; u32 gid = 0; Vec3 pos; };
    std::vector<FrostMotesFx> frostMotes_;  // motes rising round units (EF_LEVEL99_3/4, EF_GREEN99_3, EF_MAP_GHOST)
    struct GroundMarkFx { cfx::GroundMark eff; u32 gid = 0; Vec3 pos; };
    std::vector<GroundMarkFx> groundMarks_;  // rank / party rings under actors (EF_TOPRANK, EF_PARTY)
    struct PortalFx { cfx::PortalRings eff; Vec3 pos; int sounded = 0; };
    std::vector<PortalFx> portalFx_;
    struct BowlingFx { cfx::BowlingBash eff; u32 gid; Vec3 pos; };
    std::vector<BowlingFx> bowlingFx_;
    struct SpreadWallsFx { cfx::SpreadWalls eff; Vec3 pos; };
    std::vector<SpreadWallsFx> spreadWalls_;
    struct ChargeFansFx { cfx::ChargeFans eff; u32 gid; Vec3 pos; };
    std::vector<ChargeFansFx> chargeFans_;  // EF_DQ9_CHARGE..4's spokes, following the unit  // EF_REDLINE / EF_BLUELINE's little walls, where the unit was  // Bowling Bash's bursts (EF_BOWLINGBASH, by id), following the unit  // the warp portal's bands and rings (EF_PORTAL, EF_READYPORTAL)
    struct TeleportRingsFx { cfx::TeleportRings eff; Vec3 pos; };
    std::vector<TeleportRingsFx> teleportRings_;  // the teleport's rising rings (EF_TELEPORTATION2)
    struct OrbitFx { cfx::OrbitSparkles eff; u32 gid = 0; Vec3 pos; };
    std::vector<OrbitFx> orbitFx_;  // sparkles circling units + pillars (EF_EXIT, EF_HEALSP, EF_SPHERE, EF_CONE)
    CharacterActor orbitSprites_[2];  // particle1, particle2
    bool orbitSpritesTried_ = false;
    std::vector<GlowAuraFx> glowAuras_;  // pictures facing the camera over units (EF_NPC_SLOWCAST)
    std::vector<KouenkaFx> kouenkas_;  // Kouenka's burning petals (EF_KOUENKA)
    std::unordered_map<std::string, std::unique_ptr<CharacterActor>> spriteFxActors_;
    CharacterActor fireball_;
    std::string fireballSprite_;  // sprite currently loaded into fireball_ ("" = none)

    // RO combat-number sprites (data/sprite/이팩트/): 숫자.spr frames 0-9 = digit glyphs (~10x13px);
    // msg.spr frame 0 = "Miss", 2 = "Critical !!", 3 = the red star burst (the crit "облачко"),
    // 5 = "LUCKY!!". Lazily decoded and drawn as the floating combat feedback instead of the TTF
    // font (S.: "цифры на облачках, криты/мисс/лак как у референса").
    ui::UiImage dmgDigit_[10];
    ui::UiImage dmgMiss_, dmgCritTxt_, dmgBurst_, dmgLucky_;
    bool dmgDigitsTried_ = false;
    // The damage sprites: read + decoded on a worker, uploaded when ready (called every frame until then)
    struct DmgSheet {
        ui::UiImage* out = nullptr;
        Image img;
        int w = 0, h = 0;
        u64 src = 0;
    };
    std::future<std::vector<DmgSheet>> dmgDigitsFut_;
    void loadDmgDigits(Application& app);


    i32 playerHp_ = 0, playerMaxHp_ = 0;  // our HP / max HP (from ZC_PAR_CHANGE) -> red bar
    i32 playerSp_ = 0, playerMaxSp_ = 0;  // our SP / max SP -> blue bar (drawn above the name)
    bool playerRiding_ = false;    // our own peco mount state (from ZC_STATE_CHANGE)
    bool playerFalcon_ = false;    // our own falcon state (from SI_FALCON status-load, sent to self)
    bool playerHasCart_ = false;   // our own pushcart state (from the cart-list / cart-off packets)
    u32 playerOption_ = 0;         // our own option bits (cart/falcon/riding) for the equip remove button
    double playerStoneAt_ = 0, playerFrozenAt_ = 0;  // as MapActor::stoneAt / frozenAt, for us
    u16 playerOpt1_ = 0, playerOpt2_ = 0;  // our own ailment state (opt1 body / opt2 health) for the status row
    bool night_ = false;           // server day/night state (SI_NIGHT via clif_status_load)
    float soulDark_ = 0.0f;        // Soul Link darkening, eased 0..1 (SI_SPIRIT 149 on us)
    bool veilDrawn_ = false;       // this frame's night veil lies in the world already (renderNightWindows)
    float nightLevel_ = 0.0f;      // eased 0..1 dim level toward night_, for a smooth dusk/dawn
    i32 playerSpeed_ = 150;        // our walk speed, ms/cell (ZC_PAR_CHANGE SP_SPEED); mount/buffs
    net::CharStatus cstat_;        // bulk status (6 stats + derived) from ZC_STATUS (0x00bd)
    double statSettleUntil_ = 0.0; // after a map change the server re-sends stats over ~1-2s and the
                                   // early ones can be short the equip/buff bonus (cross-server equip
                                   // settles late); until this time, don't let a 0x141 LOWER a stat
                                   // bonus (keep the pre-warp value) so the window doesn't flicker down.
    u16 skillPoint_ = 0;           // unspent skill points (ZC_PAR_CHANGE SP_SKILLPOINT) (#skills win)
    i32 baseLevel_ = 0, jobLevel_ = 0;  // from ZC_PAR_CHANGE SP_BASELEVEL / SP_JOBLEVEL
    u32 baseExp_ = 0, jobExp_ = 0;        // current base/job EXP (ZC_PAR_CHANGE) -> BasicInfo bars
    u32 nextBaseExp_ = 0, nextJobExp_ = 0;  // EXP needed for the next base/job level
    // A level gained in this session: gold buttons beside the panel until the points are looked at (S. 30.12, uaRO-HD)
    bool lvlStat_ = false, lvlSkill_ = false;
    void drawLevelPoints(Application& app, float px, float py, float winW, float scrW);
    int basicInfoState_ = 2;              // BasicInfo panel: 0 collapsed, 1 short, 2 full (Alt+V)
    i32 weight_ = 0, maxWeight_ = 0;    // current / max carry weight (×10 from the server)
    u32 zeny_ = 0;                       // money
    bool sitting_ = false;         // our own sit/stand posture (Insert or /sit; server-reconciled)
    Mover playerMove_;             // our own glide (from ZC_NOTIFY_PLAYERMOVE)
    u16 walkTargetX_ = 0, walkTargetY_ = 0;  // last clicked cell (for long-walk re-request)
    int critLogged_ = 0;       // the first critical hits logged (S. 17.12: the crit burst gone)
    bool walkReplan_ = false;  // a portal came into view while walking: the next frame plans the route again
    u16 lastDstX_ = 0, lastDstY_ = 0;        // dst the server last walked us to
    u16 predDstX_ = 0, predDstY_ = 0;        // hop cell our client-side prediction is gliding to
    bool predActive_ = false;                // a predicted glide is in flight (skip the 0x0087 restart)
    // Desync guard for client-side prediction: if we keep requesting walks but the server stops
    // confirming them (it is rejecting -- e.g. auto-attack chased onto a server-impassable hill), snap
    // back to its last confirmed cell and briefly suppress prediction so the char can't run away.
    bool awaitingMoveConfirm_ = false;       // sent a walk, still waiting for its 0x0087
    double moveReqAt_ = 0.0;                 // when that walk was sent
    double unackedSince_ = 0.0;              // when the first of the walks not answered yet was sent
    bool srvLeads_ = false;                  // walks went unanswered: no prediction until the server confirms one
    double predSuppressUntil_ = 0.0;         // don't predict until this time (post-recovery cooldown)
    u16 srvConfirmX_ = 0, srvConfirmY_ = 0;  // last cell the server confirmed (0x0087 dst / 0x88 fixpos)
    bool haveSrvConfirm_ = false;
    double lastResyncAt_ = 0.0;              // throttle for the idle position self-resync (S.)
    bool haveWalkTarget_ = false;
    bool fleeQueued_ = false;  // a walk clicked during the post-hit stagger; fires when it clears
    Mat4 lastVp_;                  // last frame's view-proj, for click unprojection
    bool haveLastVp_ = false;
    int lastViewW_ = 0, lastViewH_ = 0;
    Vec3 camUp_{0.0f, 1.0f, 0.0f}; // last frame's camera up (billboard up) — pickActor sizes the
                                   // click box along it so the box matches the drawn sprite

    bool menuOpen_ = false;  // in-game ESC menu shown (drives escMenu_, the shared SettingsMenu)
    SettingsMenu escMenu_;   // the one shared settings/ESC menu (same as the login screen); it owns
                             // all the panel/slider/dropdown state now.

    // Gamepad control modes (#102/#115). The d-pad selects one exclusive base mode; Mouse (L3) and
    // Camera (R3) are independent overlays that stack on top. Skill panels are momentary (held
    // shoulders) so they are not stored here. A bottom-of-screen strip lists the active modes.
    enum class PadMode { Standard, Menu, Mob, Npc, Char };
    PadMode padMode_ = PadMode::Standard;
    // Touchscreen control (#102/#114): Pad (fixed follow-cam + L/R stick zones), Standard (drag walks),
    // Camera (drag orbits). Chosen via the bottom-centre 3-button panel (drawGamepadModeStrip sibling).
    enum class TouchMode { Pad, Standard, Camera };
    TouchMode touchMode_ = TouchMode::Standard;
    bool touchAutoTried_ = false;  // one-shot auto-enable of touch mode on a touch device
    // Touch gesture state (per primary finger), driven by the finger edges in InputState::ScreenTouch.
    bool touchDragging_ = false;   // the primary finger has moved past the tap threshold -> a drag/gesture
    bool touchLongFired_ = false;  // long-press already emitted for the current finger-down
    double touchDownT_ = 0.0;      // scene time the primary finger went down (for long-press = RMB)
    float touchPinchDist_ = -1.0f; // last 2-finger distance (px) for pinch-zoom; <0 = not pinching
    bool touchOnUi_ = false;       // the primary finger went down over a UI rect -> route it as a plain mouse
    bool touchMultiTouched_ = false;  // a 2nd finger touched during this gesture -> not a clean tap (pinch)
    // Visual joystick overlay under the dragging finger (#102 refinement). Logical (UI-scale) coords.
    bool touchStickShow_ = false;  // draw the joystick this frame
    bool touchStickWalk_ = false;  // walk stick (green) vs camera stick (blue)
    float touchStickCx_ = 0, touchStickCy_ = 0;  // base centre (finger-down origin)
    float touchStickKx_ = 0, touchStickKy_ = 0;  // knob (current finger, clamped to radius)
    // Second joystick, for Pad mode's simultaneous two-stick control (2nd finger = 2nd stick).
    bool touchStick2Show_ = false, touchStick2Walk_ = false;
    float touchStick2Cx_ = 0, touchStick2Cy_ = 0, touchStick2Kx_ = 0, touchStick2Ky_ = 0;
    bool padMouseMode_ = false;   // L3: left stick drives the cursor
    bool padCameraMode_ = false;  // R3: right stick orbits/zooms the camera
    bool padCamOrbiting_ = false; // this frame the right stick is actively orbiting under lock (suppress follow-ease)
    bool touchCamOrbiting_ = false; // touch Pad right stick actively orbiting under lock; released -> ease back to FOV
    void updateGamepadModes(Application& app, const InputState& in);  // Phase 1: d-pad/L3/R3 switching
    void drawGamepadModeStrip(Application& app);                      // bottom-screen active-modes line
    void drawTouchModePanel(Application& app);                        // bottom-centre 3-mode touch panel (#102/#114)
    void drawTouchJoystick(Application& app);                         // visual joystick under the dragging finger (#102)
    void updateTouchInput(Application& app);                          // touchscreen gestures (#102/#114)
    void drawGamepadPrompt(Application& app);                         // mid-session "switch to gamepad?" modal
    void updateGamepadTargeting(Application& app, const InputState& in);  // Phase 3: mob/npc/char targeting
    u32 padTarget_ = 0;              // currently selected target in a gamepad targeting mode
    double padStickPickAt_ = 0.0;    // debounce for right-stick directional target picking
    bool padPrevConn_ = false;       // pad connected last frame (edge-detect connect/disconnect)
    bool padPromptOpen_ = false;     // "switch to gamepad mode?" prompt shown (mid-session connect)
    double padNavAt_ = 0.0;          // debounce for right-stick focus navigation in menu mode
    PadMode padPrevMode_ = PadMode::Standard;  // last frame's base mode (edge-detect Menu entry)
    float padStatusCx_ = -1.0f, padStatusCy_ = -1.0f;  // Status button centre (focus target on menu entry)
    double padShoulderAt_ = 0.0;     // debounce for L1/R1/L2/R2 (tabs / window switch) in menu mode
    float padCursorX_ = -1.0f, padCursorY_ = -1.0f;  // virtual cursor (physical px) for mouse mode / touchpad
    bool padHotbar_ = false;         // hotbar drawn as the 2x8 gamepad layout this frame (hit-test must match)
    bool touchHotbar_ = false;       // touch: same compact 2x8 grid, 1.5x, no button glyphs (hit-test must match)
    bool padHideCursor_ = false;     // hide the RO cursor + hovered-cell highlight (gamepad, not mouse mode)
    bool padMouseSeen_ = false;  // the mouse was used after the pad: the cursor shows in gamepad mode too
    u8 camTurnDir_ = 0;              // camera's target octant: turns advance it NOW; the sprite trails (S.)
    bool camTurnInit_ = false;      // camTurnDir_ seeded to auth_.dir
    double spriteTurnAt_ = 0.0;     // when the sprite (auth_.dir) next steps toward camTurnDir_ (0 = idle)
    // Gamepad rumble (#102/#115, S.): a tiny time-scheduled pulse queue so a "double tick" (two pulses
    // with a gap) works without blocking. Each pulse fires via app.padRumble() when time_ >= at.
    enum class RumbleEvent { Damage, Kill, Level, Menu, Death, Crit };
    struct RumblePulse { double at; unsigned short lo, hi; unsigned int ms; };
    std::vector<RumblePulse> rumbleQueue_;
    std::unordered_map<u32, double> selfDamagedAt_;  // gid -> last time self dealt damage (kill attribution)
    void triggerRumble(Application& app, RumbleEvent e);

    // Minimap: the map's overview bitmap (data/texture/<유저인터페이스>/map/<map>.bmp)
    // drawn top-right with a player marker; Tab toggles it. Loaded once per map.
    ui::UiImage minimap_;
    std::string minimapFor_;       // map the minimap_ was decoded for ("" = none/failed)
    // The minimap picture read + decoded on a worker (a hi-res PNG froze the first frame on a new map 100-280 ms,
    // S. log 15.12); superseded decodes wait in minimapOld_ until done so no future's destructor blocks a frame.
    std::future<std::optional<Image>> minimapPending_;
    std::vector<std::future<std::optional<Image>>> minimapOld_;
    ModelRenderer::Pond pond_[RenderDevice::kPonds];  // this frame's fountain near the player by water level, and the mirrors (render)
    ReflectionParams pondRefl_[RenderDevice::kPonds];
    ui::UiImage minimapArrow_;     // map_arrow.bmp — player position/facing marker
    bool minimapArrowTried_ = false;
    std::future<std::optional<Image>> minimapArrowFut_;  // its read and decode, on a worker
    bool minimapOpen_ = true;
    // Last-drawn minimap rect, captured by drawMinimap so update() can do click-to-walk with the
    // full set of UI block rects in hand (a window over the minimap must swallow the click).
    float mmX_ = 0.0f, mmY_ = 0.0f, mmSize_ = 0.0f;
    // uaRO-HD "Где вас видит сервер" (see tickServerRing)
    std::vector<std::pair<u16, u16>> srvPath_;
    double srvPathAt_ = 0.0, srvOffSince_ = -1.0;
    u16 srvCellX_ = 0, srvCellY_ = 0, srvRingX_ = 0, srvRingY_ = 0;
    bool srvKnown_ = false, srvRingShow_ = false, srvRingOn_ = false, srvOffLogged_ = false;
    void noteServerWalk(u16 fx, u16 fy, u16 tx, u16 ty);
    void noteServerCell(u16 x, u16 y);
    void tickServerRing(Application& app);
    bool resyncPending_ = false;  // a resync walk sent, no 0x87/0x88 since (see resyncUnanswered)
    bool resyncUnanswered() const;
    void snapToServerCell(const char* why);
    double lastOffWalkLog_ = -10.0;  // the walk acks logged while out of step with the server, 1 per 2 s
    struct PartyMark { u16 x = 0, y = 0; double until = 0.0; bool target = false; std::string label; };
    std::vector<PartyMark> partyMarks_;  // uaRO-HD party marks on this map (ring + minimap dot, 10 s)
    double lastMarkAt_ = -10.0;
    void sendPartyMark(Application& app, const InputState& in);
    void notePartyMark(const std::string& line);
    float clockH_ = 0.0f;        // the clock plaque's height under the minimap (0: off)
    bool clockServer_ = false;   // the clock shows the server's (Kyiv) time
    void drawClock(Application& app);
    float statusBottom_ = 0.0f;  // the bottom of the status icons under the minimap (this frame)
    bool mmDrawn_ = false;
    bool inventoryOpen_ = false;   // inventory grid window (toggled by the on-screen Items button)
    bool statusOpen_ = false;      // character status (stats) window
    bool equipOpen_ = false;       // equipment window (worn items by slot)
    bool skillsOpen_ = false;      // skill list window
    std::unordered_map<u16, u16> skillSelLevel_;  // skill id -> chosen CAST level (1..learned)
    std::unordered_map<u16, double> skillCooldownUntil_;  // skill id -> time_ when its cooldown ends (#72)
    void startSkillCooldown(u16 id);              // begin a skill's after-cast-delay cooldown (baked, #72)
    // Veil a skill icon at (x,y,w,h) while it's on cooldown + show remaining seconds (#72). No-op otherwise.
    void drawSkillCooldown(SpriteBatch& sb, Font& font, u16 id, float x, float y, float w, float h);
    // Skill window tree view (S. 18.12): the job's whole skill tree with requirement links.
    void drawSkillTree(Application& app, SpriteBatch& sb, Font& font, InputState& uin, float bx, float top, float bw,
                       float bot, float cs);
    bool skillTreeView_ = true;   // skill window: tree (true) or the old list
    int skillTreeScroll_ = 0;     // tree view scroll, in grid rows
    float skillTreeContentH_ = 0.0f;  // tree view: full content height (sizes the window next frame)
    int skillTreeCols_ = 10;          // tree view: columns in use (the window's width follows, next frame)
    bool identifyOpen_ = false;    // Magnifier: item-identify list window (server 0x177)
    std::vector<u16> identifyList_;  // inventory indices awaiting identification (click sends 0x178)
    u16 equippedAmmoIndex_ = 0;    // inv index (slot+2) of the worn arrow/ammo from 0x013c; 0 = none (S.: archer arrow)
    u16 lastAmmoNameId_ = 0;       // item id of the LAST-equipped arrow/ammo, kept even after the stack is
                                   // spent -> re-buying the same arrow auto-re-equips it (S.: client forgot arrows)
    bool storageOpen_ = false;     // Kafra storage window (opened by the server's count packet 0xf2)
    u16 storageCur_ = 0, storageMax_ = 0;  // storage slots used / capacity (ZC_STORE_COUNTINFO)
    int storageScroll_ = 0;        // storage list wheel-scroll offset (rows)
    int storageTab_ = 0;           // storage item-type tab: 0 usable, 1 equip, 2 etc
    ui::TextField storageFilter_;  // name-substring filter box (between titlebar and tabs)
    bool storageFilterFocus_ = false;
    int storageSort_ = 0;          // 0 = Group (clump like items), 1 = Alphabet
    bool cartOpen_ = false;        // pushcart window (Alt+W) — merchant cart, mirrors storage
    int cartScroll_ = 0;           // cart list wheel-scroll offset (rows)
    int cartTab_ = 0;              // cart item-type tab: 0 usable, 1 equip, 2 etc
    u16 cartNum_ = 0, cartMaxNum_ = 0;         // 0x121: item slots used / max (MAX_CART)
    u32 cartWeight_ = 0, cartMaxWeight_ = 0;   // 0x121: cart weight / max (raw, /10 for display)

    // Quest journal (#136, Alt+U). The known quests with objectives + progress, driven by the
    // server's ZC quest packets (0x2b1/0x2b2/0x2b3/0x2b4/0x2b5/0x2b7).
    std::vector<net::QuestInfo> quests_;
    bool questOpen_ = false;       // Alt+U quest journal window
    // Reference (Ctrl+F, S. 2026-11-23 after uaRO HD's «Довідник»): monsters and items from the server's db,
    // drops with chances, where a monster lives, who drops an item (resource/EmbeddedReference.cpp).
    bool refOpen_ = false;
    // Statistics (Ctrl+S, S. 26.12): what the game takes of the computer, gathered once a second while open
    struct StatRow {
        std::string label, value;
        float fill = -1.0f;  // 0..1: a bar under it
        int level = 1;       // 0 a heading, 1 a line, 2 a part of the line above
    };
    bool statsOpen_ = false;
    u32 statsSeq_ = 0;
    std::vector<StatRow> statsRows_;
    void gatherStats(Application& app);  // GameSceneStats.cpp
    void drawStats(Application& app, const RenderFrame& rf);
    int refTab_ = 0;               // 0 monsters, 1 items, 2 locations, 3 elements, 4 world map, 5 NPCs, 6 the build calculator, 7 boxes (refSel_ of 5 = its row in ref::npcs + 1)
    std::string refMap_;           // selected location (tab 2)
    // the card's picture (S. 19.12): the selected monster's sprite, the locations' minimaps
    std::unique_ptr<CharacterActor> refMobActor_;
    u32 refMobActorId_ = 0;
    float refColEnd_ = 0.0f;   // a location card's picture column bottom (card space), for the scroll range
    std::string refNbClick_;   // a neighbour clicked in that column
    int refListSb_ = 0, refCardSb_ = 0;  // the list / card scroll as the scrollbar drag drives it
    AsyncUiImages<std::string> refMapImgs_;
    float orbitPendAz_ = 0.0f, orbitPendPitch_ = 0.0f;  // RMB orbit not yet applied (smooth mouse turn)
    float zoomPend_ = 0.0f;  // smooth camera: zoom still to go
    float orbitMaxPitch_ = 0.5236f;                     // the tilt limit of the last drag (30 deg)
    int refEleLv_ = 1;             // the element table's defense level (tab 3)
    ui::UiImage worldSheetImg_;    // the world made of the maps' minimaps (ref::worldSheet), built on the tab's first draw
    bool worldSheetTried_ = false;
    // the world map's other sheets and the dungeon list (S. 22.12: renewal content, motr layout, uaro list first)
    int worldSheet_ = 0;               // 0 Midgard (the minimap sheet), 1.. ref::atlasSheets()
    ui::UiImage worldAtlasImg_[8];     // the game's sheet images, loaded on first view
    bool worldAtlasTried_[8] = {};
    bool worldDunList_ = false;        // the dungeon list beside the map
    float worldDunScroll_ = 0.0f;
    int worldDunOpen_ = -1;            // the expanded dungeon
    int worldFlash_ = -1;              // the dungeon whose entrance pulses on the map ...
    double worldFlashUntil_ = 0.0;     // ... until then
    struct WorldSheetBuild { int w = 0, h = 0, got = 0; bool cached = false, back = false; std::vector<u8> px; };
    struct SheetTile { std::string map; int l, t, w, h; };  // a map's box on a sheet
    static WorldSheetBuild buildWorldSheet(Vfs* vfs, std::string back, std::vector<SheetTile> tiles);
    std::future<WorldSheetBuild> worldAtlasFut_[8];
    std::future<WorldSheetBuild> worldSheetFuture_;  // the sheet being built on worker threads (S. 05.12: 38 s freeze)
    u32 refSel_ = 0;               // selected mob / item id
    float refScroll_ = 0.0f, refCardScroll_ = 0.0f;
    ui::TextField refSearch_;
    bool refSearchFocused_ = false;
    void refOpenAt(int tab, u32 id) { refOpen_ = true; refTab_ = tab; refSel_ = id; refCardScroll_ = 0.0f; }
    std::unordered_map<u32, std::string> questTitles_;  // quest id -> display title (#136)
    bool questTitlesLoaded_ = false;
    float questScroll_ = 0.0f;     // journal list scroll offset (px)

    // Friend list (#78, Alt+H). The list, window state, and the incoming-request dialog.
    std::vector<net::FriendInfo> friends_;
    bool friendsOpen_ = false;     // Alt+H window
    int friendTab_ = 0;            // 0 = Friend, 1 = Party (party content is a separate slice)
    int friendSel_ = -1;           // selected friend row (-1 = none)
    int friendScroll_ = 0;         // friend/party list wheel-scroll offset (rows)
    // (Background asset preloading removed 2026-07-16, S.: "убрать всю предзагрузку" — assets load lazily
    // and stay cached for the session; caches free on disconnect, location renderer frees on map change.)
    int friendRows_ = 8;           // visible rows in the friend/party list (drag the bottom edge to resize, S.)
    bool friendResizing_ = false;  // dragging the friend/party window's bottom resize edge
    bool friendAddOpen_ = false;   // the "add a friend by name" input box is showing
    ui::TextField friendAddField_; // name typed into the add box
    u32 friendReqAid_ = 0, friendReqCid_ = 0;  // pending incoming request (0 = none)
    std::string friendReqName_;    // requester name shown in the accept/decline dialog

    // Party (#78 part 2). Shown under the Friend window's Party tab.
    std::string partyName_;
    std::vector<net::PartyMember> party_;
    u32 partyInviteAid_ = 0;       // pending incoming party invite (0 = none)
    std::string partyInviteName_;  // inviter / party name in the accept dialog
    bool partyCreateOpen_ = false; // the "create party" name box is showing
    ui::TextField partyCreateField_;
    bool partyInviteOpen_ = false; // the "invite by name" box is showing (0x2c4)
    ui::TextField partyInviteField_;

    // Chat room create window (#78 part 3, Alt+C).
    bool chatRoomOpen_ = false;
    ui::TextField chatRoomTitle_;
    ui::TextField chatRoomLimit_;  // numeric capacity
    ui::TextField chatRoomPass_;
    bool chatRoomPublic_ = true;
    int chatRoomFocus_ = 0;        // which chat-room field has focus: 0 title, 1 limit, 2 password
    // The chat room the player is currently inside (created or joined): its own window.
    bool roomActive_ = false;
    u32 roomId_ = 0;
    std::string roomTitle_, pendingRoomTitle_;
    u16 roomLimit_ = 20;
    std::vector<std::string> roomMembers_;
    ui::TextField roomInput_;
    float roomW_ = 440.0f, roomH_ = 220.0f;  // chat-room window size (resizable, S.)
    bool roomResizing_ = false;

    // Buying store window (Alt+B). A UI wrapper over the server's @buystore/@buymarket/@sellto
    // chat commands (the native PV2010+ buying-store packets are no-ops on this PV7 server, so the
    // feature is driven through chat). Buttons compose the @command; results land in the chat log.
    bool buyStoreOpen_ = false;
    ui::TextField bsItemId_, bsAmount_, bsPrice_, bsTitle_, bsStoreId_;
    int bsFocus_ = 0;              // which buying-store field has focus (0..4)

    // Guild (#78 part 4, Alt+G). Tabbed window: Info / Member / Position / Skill / Expel / Notice.
    u32 guildId_ = 0;              // the player's own guild id (from 0x16c), 0 = none
    bool guildMaster_ = false;     // 0x14e: whether we are our guild's master (enables master menus)
    std::unordered_map<u32, std::array<u16, 2>> guildMemberXY_;  // 0x1eb: guild members' live map cells
    net::GuildInfo guildInfo_;
    std::vector<net::GuildMember> guildMembers_;
    std::vector<net::GuildPosition> guildPositions_;
    std::vector<net::GuildExpel> guildExpels_;
    std::vector<net::SkillInfo> guildSkills_;
    u16 guildSkillPoint_ = 0;
    int guildPosEdit_ = -1;  // position id whose title the master is renaming (-1 = none)
    int guildPosEditWhat_ = 0;       // 0 its title, 1 its tax
    ui::TextField guildPosField_;
    u32 guildPosPickCid_ = 0;        // the member (char id) whose list of positions is open, 0 = none
    float guildPosPickX_ = 0, guildPosPickY_ = 0;
    bool guildPosPickOpened_ = false;  // ... by this frame's click
    bool weLeadGuild(Application& app) const;
    // Typing in the guild window: a position's title or tax, the notice.
    bool guildTyping() const {
        return guildOpen_ && ((guildTab_ == 2 && guildPosEdit_ >= 0) || (guildTab_ == 5 && guildNoticeEdit_) ||
                              (guildTab_ == 1 && guildPosPickCid_ != 0));  // (the open list: Esc closes it alone)
    }
    bool emblemPickerOpen_ = false;       // the "choose an emblem .bmp" dropdown is showing
    std::vector<std::string> emblemFiles_;  // .bmp files found in the game's Emblem/ folder
    std::string guildNoticeSubj_, guildNoticeBody_;
    std::vector<net::GuildAlly> guildAllies_;   // 0x14c: alliances (enemy=false) + antagonists (enemy=true)
    bool guildNoticeEdit_ = false;              // master is editing the notice text
    ui::TextField guildNoticeSubjField_, guildNoticeBodyField_;
    int guildNoticeFocus_ = 0;                  // which notice field has focus: 0 subject, 1 body
    bool guildOpen_ = false;
    bool guildOpenPrev_ = false;  // edge-detect the guild window opening (Guild button) -> refresh info
    // True when any interactive UI window is open -> the gamepad auto-enables its virtual cursor so a
    // controller can operate it, and the RO cursor stays visible (#115).
    bool anyGameWindowOpen() const;
    int guildTab_ = 0;             // 0 Info, 1 Member, 2 Position, 3 Skill, 4 Expel, 5 Notice
    int guildScroll_ = 0;
    u32 guildInviteId_ = 0;        // pending incoming guild invite (0 = none)
    // Guild management in the window (S. 2026-12-15, after uaRO-HD 3.0.27): an alliance offer to answer (0x171 ->
    // 0x172), the member picked on Members (whisper / party / friend when online; expel for the master), the
    // alliance or antagonist picked on Info (break / end, master). Each destructive action asks a second click.
    u32 guildAllyReqAid_ = 0;
    std::string guildAllyReqName_;
    int guildMemberSel_ = -1;
    bool guildExpelConfirm_ = false;
    int guildRelSel_ = -1;         // index into guildAllies_
    bool guildRelConfirm_ = false;
    std::string guildInviteName_;

    // Mercenary status window (#79). 0x29b opens it; 0x2a2 live-updates a single stat.
    net::MercInfo mercInfo_;
    bool mercActive_ = false;  // a mercenary is summoned (0x29b received)
    bool mercOpen_ = false;    // the merc status window is shown
    std::vector<net::HomSkill> mercSkills_;  // last ZC_MER_SKILLINFO_LIST (0x29d); same 37B entry as homun

    // Homunculus + Rental windows (#79). Toggled by the HUD buttons above ALT. Homun is
    // fed by ZC_PROPERTY_HOMUN (0x22e).
    // Pet (#131): status from ZC_PET_INFO (0x1a2) / value updates (0x1a4); the window drives
    // CZ_PET_MENU (feed/performance/return-to-egg). petEggs_ = hatch candidates from 0x1a6.
    struct PetState {
        bool have = false;   // a 0x1a2 arrived (a pet is out)
        std::string name;
        u8 renameFlag = 0;
        u16 level = 0, hungry = 0, intimacy = 0, accessory = 0;
        u32 gid = 0;         // pet unit gid (0x1a4 carries it)
    };
    PetState pet_;
    bool petOpen_ = false;
    std::vector<u16> petEggs_;
    bool petEggOpen_ = false;
    bool petCatching_ = false;   // 0x19e received: the next mob click arms the taming target
    // Pet-taming slot machine (#149). uaRO presents the capture as a spinning-reel minigame
    // (server clif_pet_roulette 0x1a0; assets data/sprite/slotmachine.spr/.act). Flow: 0x19e opens
    // the machine + arms; click a mob to pick the target; press Spin (button/click/Tab/gamepad-A) to
    // send CZ_PET_CATCH 0x19f; 0x1a0 lands the reels on win(egg)/lose.
    bool slotOpen_ = false;          // the slot-machine window is showing
    u32 slotTarget_ = 0;             // the mob gid the player picked to tame
    int slotResult_ = -2;            // -2 idle(no spin), -1 spinning (awaiting 0x1a0), 0 lose, 1 win
    double slotSpinStart_ = 0.0;     // scene time the reels began spinning
    double slotDoneAt_ = 0.0;        // scene time to auto-close after the result lands (0 = not set)
    CharacterActor slotSprite_;      // slotmachine.spr/.act reels
    bool slotSpriteTried_ = false;
    ui::TextField petRename_;
    bool petRenameFocus_ = false;
    bool isPetActor(u32 gid) const;
    bool homunOpen_ = false;
    bool rentOpen_ = false;
    net::HomunInfo homunInfo_;    // last ZC_PROPERTY_HOMUN (0x22e)
    bool homunActive_ = false;    // a (non-vaporized) homunculus is present
    std::vector<net::HomSkill> homunSkills_;  // last ZC_HOSKILLINFO_LIST (0x235)
    // Rental items: nameid -> scene time_ at which it expires (from ZC_CASH_TIME_COUNTER 0x298); the
    // Rental window lists them with a live countdown. Removed on ZC_CASH_ITEM_DELETE (0x299).
    std::vector<std::pair<u16, double>> rentItems_;
    int rentScroll_ = 0;  // first visible row of the rental window (12 rows shown at most)
    bool homunShowSkills_ = false;            // skill-tree sub-panel toggle in the Homun window
    // Homun behavior mode (S.: агрессивный/защита/пассив toggle for console/touch). 2=Aggressive
    // (engage any monster), 1=Defensive (engage only monsters attacking master/homun), 0=Passive
    // (never auto-attack; follow + manual commands only). Steers the AI bridge (listActors + homunType).
    int homunBehavior_ = 2;
    // Manual-command lock (S.: "если указал гомункулу атаковать/бежать, он не должен переключаться").
    // While set, the client AI is suppressed so it can't re-target: homunManualTarget_ = the ordered
    // attack target (held until it dies/leaves view), homunManualUntil_ = a walk window for an ordered
    // move (no target). Set by Ctrl+RMB / the Attack buttons.
    u32 homunManualTarget_ = 0;
    double homunManualUntil_ = 0.0;
    bool homunRenameOpen_ = false;            // rename-homunculus modal (one-time; gated on !renamed)
    bool homunDeleteConfirm_ = false;         // "выгнать" (permanent delete) confirmation modal
    ui::TextField homunRenameField_;          // typed new homunculus name

    // Homunculus AI (#148): the original client runs data/ai/AI.lua in an embedded Lua VM and calls
    // AI(homunId) each tick; all the follow/chase/attack/defend logic lives in the scripts. We host
    // it via HomunAiHost, feeding the scripts our live actor registry and turning their Move/Attack/
    // Skill calls into homun command packets (0x232/0x233/0x234, 0x113/0x116). See HomunAi.hpp.
    struct HomunAiBridge : HomunAiHost {
        GameScene* s = nullptr;
        u32 homunGid() const override;
        u32 ownerGid() const override;
        bool actorCell(u32 gid, int& x, int& y) const override;
        int actorMotion(u32 gid) const override;
        u32 actorTarget(u32 gid) const override;
        bool isMonster(u32 gid) const override;
        void listActors(std::vector<u32>& out) const override;
        int homunType() const override;
        int attackRange() const override;
        int skillRange(int skillId) const override;
        u32 tickMs() const override;
        bool popCommand(std::vector<int>& out) override;
        bool peekReserved(std::vector<int>& out) override;
        void moveTo(int x, int y) override;
        void moveToOwner() override;
        void attack(u32 target) override;
        void skillObject(int level, int skill, u32 target) override;
        void skillGround(int level, int skill, int x, int y) override;
        void trace(const char* msg) override;
    };
    HomunAiBridge homunHost_;
    HomunAi homunAi_;
    bool homunAiInit_ = false;                       // scripts loaded (once, lazily on first homun)
    u32 homunGid_ = 0;                               // cached gid of our homun actor (0 = none)
    u32 homunOwner_ = 0;                             // our own account id (master), cached for the bridge
    double homunAiNext_ = 0.0;                       // next scene time to run an AI tick (throttled)
    std::vector<std::vector<int>> homunCmdQueue_;    // owner commands from the homun window (GetMsg)
    std::vector<int> homunResCmd_;                   // reserved/repeating command (GetResMsg); empty = none
    std::unordered_map<u32, u32> actorTarget_;       // gid -> whom it last attacked (for V_TARGET)
    u32 resolveHomunGid() const;                     // find our homun actor by homun-range view class
    void updateHomunAi(Application& app);            // per-frame driver (init + throttled tick)

    // Drag-and-drop of items (#61): press-and-move on an item starts a drag; the icon follows the
    // cursor; releasing over the equip window equips, over the bag unequips, over the map drops
    // (via the quantity dialog). dragSrc_: 0 none, 1 bag, 2 equip, 3 storage, 4 cart. Rects of the
    // windows are cached each frame so the release can tell what was dropped on.
    int dragSrc_ = 0;
    u16 dragIndex_ = 0, dragNameid_ = 0, dragAmount_ = 0, dragEquipMask_ = 0;
    bool dragActive_ = false;      // moved far enough past the press to count as a drag (not a click)
    int dragStartX_ = 0, dragStartY_ = 0;
    float invRect_[4] = {0, 0, 0, 0}, equipRect_[4] = {0, 0, 0, 0}, storageRect_[4] = {0, 0, 0, 0};  // x,y,w,h
    float cartRect_[4] = {0, 0, 0, 0};  // pushcart window rect, for drag-drop hit-testing
    float tradeRect_[4] = {0, 0, 0, 0};  // trade "my offer" pane rect, for drag-drop into the exchange
    // Drop-quantity dialog: opened when a stack is dragged onto the map; default = the whole stack,
    // Enter/OK confirms (CZ_ITEM_THROW), a click outside cancels (S. spec).
    bool dropDialogOpen_ = false;
    // How many of `amount` (item `nameid`) the free weight of the bag (or the cart) carries; `amount` when the
    // weight or the limit is unknown.
    int fitByWeight(u16 nameid, int amount, bool toCart) const;
    // The maker of a forged (card0 0x00FF) / brewed (0x00FE) item, "" when it has none or the name is not known
    // yet (then it is asked from the server once: 0x00a2 -> 0x194).
    std::string makerName(const u16 cards[4]);
    // An item's list/title name with the card/forge words (the maker is drawn after it, in blue: drawMakerSuffix).
    std::string itemTitle(Application& app, u16 nameid, const u16 cards[4]);
    // " <maker>'s" in blue right after an item name drawn at x (S. 22.11: "предмет Имя's", the name blue with 's).
    void drawMakerSuffix(SpriteBatch& sb, const Font& font, float x, float y, float scale, const u16 cards[4]);
    // A dialog that takes typed input over everything else (quantity, NPC input(), vending add): the
    // inventory/storage filters give up their focus while one is open, so the keys go to one field only.
    // A text field has keyboard focus or a window with fields is up: Tab moves between its fields there and
    // never reaches the world (the minimap toggle / walk-mode targeting), S. 15.12.
    // Typing in the bProxy or the bot window: no key goes to the hotbar, the chat or the character.
    bool botTyping() const { return bot_.typing() || (bproxyOpen_ && bproxyFocus_ >= 0); }
    bool uiTextFocus() const {
        return chatFocused_ || chatWhisperFocused_ || chatSearchFocused_ || refSearchFocused_ || invFilterFocus_ ||
               storageFilterFocus_ || petRenameFocus_ || textDialogOpen() || vendSetupOpen_ || chatRoomOpen_ || botTyping() ||
               buyStoreOpen_ || (guildTyping() && guildPosPickCid_ == 0);
    }
    bool textDialogOpen() const {
        return dropDialogOpen_ || vendAddOpen_ ||
               (dialogOpen_ && (dialogMode_ == DialogMode::Input || dialogMode_ == DialogMode::InputStr));
    }
    u16 dropIndex_ = 0;
    int dropQty_ = 1, dropMax_ = 1;
    int dropAction_ = 0;  // OK: 0 drop, 1 store, 2 retrieve, 3 shop qty, 4 vending qty, 5 to-cart, 6 from-cart,
                          // ..., 11 storage -> cart, 12 cart -> storage
    int dropShopIdx_ = -1;  // shop-list row the qty dialog is editing (dropAction_ == 3)
    ui::TextField dropQtyField_;  // typeable quantity (S.: a real input field, not "1/17")

    // Movable in-game windows. Each window keeps its own top-left so the titlebar drag and
    // update()'s click-blocking agree with where render() draws it; a window snaps to its
    // default spot the first time it opens (placed=false). When the cursor sits inside any
    // open window / the hotbar / the minimap (gathered into uiBlockRects_ as they're drawn),
    // the world click and the ground-cell highlight are suppressed, so clicking a panel no
    // longer also walks the character (S.: "не могу кликнуть по окну — чар бежит").
    enum WinId { WIN_STATUS, WIN_INVENTORY, WIN_EQUIP, WIN_SKILLS, WIN_MENU, WIN_STORAGE, WIN_CART, WIN_FRIENDS, WIN_GUILD, WIN_QUEST, WIN_CRAFT, WIN_REF, WIN_STATS, WIN_BASIC, WIN_COUNT };
    struct WinPos { float x = 0.0f, y = 0.0f; bool placed = false; };
    WinPos winPos_[WIN_COUNT];
    int winRows_[WIN_COUNT] = {};                // user-chosen visible rows (0 = auto-fit); set by the
    int resizingWin_ = -1;                       // resize grip. Window being height-resized, or -1.
    int draggingWin_ = -1;                       // window followed by the cursor, or -1
    float dragGrabX_ = 0.0f, dragGrabY_ = 0.0f;  // cursor offset from the window top-left
    bool pointerOverUi_ = false;                 // cursor over a panel this frame (gates world)
    bool heldOnUi_ = false;                       // the current mouse-hold began over UI -> no hold-walk
    // Z-order click capture: when movable windows overlap, only the TOP-MOST one under the cursor
    // reacts (S.: "клики уходят на нижнее окно"). Each window records its bounds + shown flag every
    // frame; next frame picks clickWin_ = the latest-drawn window under the cursor.
    float winRect_[WIN_COUNT][4] = {};           // last-frame full bounds (x,y,w,h) per window
    bool winShown_[WIN_COUNT] = {};              // was this window drawn last frame
    int clickWin_ = -1;                          // top-most window under the cursor; only it takes clicks
    // [layers] Window stacking (S. 2026-11-23: "a click brings the window to the top; only the top window takes
    // the click"). Every window (the WIN_* ones: key = its id; popups: 100 + POPUP_*; the NPC dialog: 300) has a
    // z; a press on the top window under the cursor raises it. Each window draws on its own bgfx view in z order
    // (kLayerView0 + its rank), so a raised window really covers the others; the HUD draws below them
    // (kLayerBaseView) and the modal dialogs (quantity, price, connection lost, ESC menu) above (kLayerModalView).
    // Pointer events reach only the top window under the cursor (last frame's rects); the HUD only when no
    // window is under it; everything but a modal while one is up.
    static constexpr u16 kLayerOverlayView = 205, kLayerBaseView = 206, kLayerView0 = 207, kLayerViews = 40,
                         kLayerModalView = 247, kLayerTopView = 248;
    static constexpr int kLayerNpcDialog = 300, kLayerModal = 400;
    struct LayerRec { int key; float x, y, w, h; };
    std::unordered_map<int, u32> layerZ_;
    u32 layerTop_ = 0;
    std::vector<LayerRec> layersNow_, layersPrev_;  // popups + the NPC dialog (WIN_* use winRect_/winShown_)
    std::vector<int> layerOpenPrev_;                // every layered window shown last frame
    struct PointerEv { bool p = false, d = false, r = false, rd = false; float wh = 0.0f; };
    PointerEv layerRealEv_;                         // this frame's real pointer events
    bool layerModalUp_ = false;
    u16 layerView_ = kLayerBaseView;
    int layerW_ = 0, layerH_ = 0, layerUiW_ = 0, layerUiH_ = 0;
    struct ScopedLayer {
        GameScene& g; SpriteBatch& sb; InputState& in; PointerEv prev; u16 prevView;
        ScopedLayer(GameScene& gs, SpriteBatch& b, InputState& i, int key, bool modal);
        ~ScopedLayer();
        ScopedLayer(const ScopedLayer&) = delete;
        ScopedLayer& operator=(const ScopedLayer&) = delete;
    };
    void layerSwitchView(SpriteBatch& sb, u16 view);
    // Standalone dialog windows (drawn with ui::window, not the WIN_* skinned system) are ALSO
    // draggable + click-blocking (S.: "все окна должны двигаться за заголовок и не пропускать клик").
    // popupWindow() stores each one's position by id here; the main chat is the deliberate exception.
    enum PopupId {
        POPUP_PARTY, POPUP_CREATE_PARTY, POPUP_ADD_FRIEND, POPUP_FRIEND_REQ, POPUP_CREATE_ROOM,
        POPUP_ROOM, POPUP_BUY_STORE, POPUP_VENDING, POPUP_VEND_SETUP, POPUP_MY_SHOP, POPUP_SHOP,
        POPUP_BUYSELL, POPUP_TRADE, POPUP_EXCHANGE, POPUP_ITEM_DESC, POPUP_SKILL_DESC,
        POPUP_AUTOATTACK, POPUP_SHORTCUT, POPUP_STATUS_ALT, POPUP_EQUIP_ALT, POPUP_DEAD,
        POPUP_GUILD_INVITE, POPUP_POT_HP, POPUP_POT_SP, POPUP_MERC, POPUP_HOMUN, POPUP_RENT,
        POPUP_PET, POPUP_PET_EGG, POPUP_CARD_DESC, POPUP_SENSE, POPUP_AUTOSPELL, POPUP_PARTY_INVITE,
        POPUP_GUILD_ALLY, POPUP_QTY, POPUP_IDENTIFY, POPUP_NPC_DIALOG, POPUP_BPROXY, POPUP_BOT  // new ids at the end: saved by number
    };
    struct PopupPos { float x = 0.0f, y = 0.0f; bool placed = false; };
    std::unordered_map<int, PopupPos> popupPos_;
    std::unordered_map<std::string, std::string> nbPlaceLog_;  // each neighbour's last placing line (logged on change)
    int draggingPopup_ = -1;                      // standalone dialog being dragged, or -1
    float popupGrabX_ = 0.0f, popupGrabY_ = 0.0f; // cursor offset from the dialog top-left
    bool windowsDirty_ = false;                   // a window moved/resized -> persist on mouse-up (S.)
    // Sense / Estimation window (0x18c): a mob's properties (Hunter/Merchant "Sense"). Filled from the
    // packet, shown as a draggable popup until closed.
    bool senseOpen_ = false;
    struct SenseInfo {
        u16 cls = 0, level = 0, size = 0, race = 0, defEle = 0;
        i32 hp = 0;
        i16 def = 0, mdef = 0;
        u8 ele[9] = {};        // damage % taken from Water..Undead (elements 1..9)
        std::string name;
    } sense_;
    // Sage Autospell (0x1cd): the server offers up to 7 castable bolt skills; the player picks one and
    // we reply with ZC-select (0x1ce). Held open until a pick or close.
    bool autospellOpen_ = false;
    std::vector<u16> autospellIds_;
    struct UiBlockRect { float x, y, w, h; bool plaque = false; };  // plaque: a vending / chat-room title over a player
    std::vector<UiBlockRect> uiBlockRects_;      // filled in render(), read by next-frame update()
    // Last frame's block rects without the plaques (= the windows and HUD panels): a plaque is drawn before
    // the windows, so it must not take a click that lands on a window above it (S. 2026-11-23: clicking in
    // the own vending window opened another player's shop under it).
    std::vector<UiBlockRect> winRectsPrev_;
    bool overWindowPrev(int x, int y) const {
        for (const auto& r : winRectsPrev_)
            if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return true;
        return false;
    }
    int invTab_ = 0;                             // inventory tab: 0 usable, 1 equip, 2 etc
    ui::TextField invFilter_;                    // name-substring filter box (between titlebar and tabs)
    bool invFilterFocus_ = false;
    int invSort_ = 0;                            // 0 = Group (clump like items), 1 = Alphabet
    int invScroll_ = 0, skillScroll_ = 0;        // wheel scroll offset (rows) for the inv/skill lists
    // List scrollbar being dragged: the scroll offset its thumb drives (compared only, never read
    // through) + the cursor's offset from the thumb top at grab time. Cleared on mouse-up.
    const int* sbDrag_ = nullptr;
    float sbGrab_ = 0.0f;
    void scrollbarInput(const InputState& uin, bool hitTrack, float trackY, float trackH, float thumbY,
                        float thumbH, int& scroll, int maxScroll);
    u32 descItemId_ = 0;                         // item whose RMB description popup is open (0 = none)
    int descRefine_ = -1;                        // its refine level, -1 = not a concrete item (shop/reference row)
    u16 descBagIndex_ = 0;  // the bag item whose description is open (uaRO-HD 'bonuses vs worn')
    u16 descCards_[4] = {0, 0, 0, 0};            // its inserted cards (vending items only; 0 = none)
    u32 cardDescId_ = 0;                          // a card RMB'd inside the info popup -> its own description window (S.)
    std::unordered_map<std::string, std::string> skillDesc_;  // internalName -> English description (GRF)
    std::vector<std::string> msgTable_;  // msgstringtable.txt lines (0x291 clif_msg id -> text)
    std::string langTextsFolder_ = "?";  // data/<folder>/ the skill / message / quest texts came from ("" = English)
    void loadLangTexts(Application& app);  // (re)load them for the UI language (S. 22.12)
    // Frost Joke's / Scream's lines (data/ba_frostjoke.txt, data/dc_scream.txt), loaded on first use
    std::vector<std::string> jokeLines_, screamLines_;
    bool jokeLinesLoaded_ = false, screamLinesLoaded_ = false;
    std::unordered_map<std::string, std::string> bgmTable_;   // map base -> BGM file (mp3nametable, #103)
    std::string skillDescName_;                  // skill (internal name) whose RMB info window is open ("" = none)
    int skillDescScroll_ = 0;                     // first visible line in the skill-info window (wheel scroll)
    // item-info / its card window: first visible description line once the text outgrows the screen (S. 22.12
    // Geographer/Merman/The Paper cards); reset when another item/card is shown
    int itemDescScroll_ = 0, cardDescScroll_ = 0;
    u32 itemDescScrollId_ = 0, cardDescScrollId_ = 0;
    bool cardDescHover_ = false;  // the card window had the mouse last frame (its wheel is its own)
    u32 charMenuGid_ = 0;                         // player whose RMB context menu is open (0 = none)
    u16 padItemMenu_ = 0;                          // inv index of the usable whose gamepad context menu is open (0=none)
    u16 padItemMenuNameid_ = 0;                    // its nameid (for the Auto HP/SP baskets)
    float charMenuX_ = 0.0f, charMenuY_ = 0.0f;  // its screen anchor (where the right-click landed)
    // Player trade / exchange window (#77). Flow over ZC/CZ 0xe4..0xf0.
    struct TradeOffer { u16 nameid = 0, amount = 0, index = 0; u8 refine = 0; u16 cards[4] = {0, 0, 0, 0}; };  // cards: the bag entry is gone once offered
    bool tradeOpen_ = false;             // the exchange window is up
    std::string tradeWith_;              // partner name (window title)
    std::string tradeRequestFrom_;       // pending incoming request -> accept/decline dialog ("" = none)
    std::vector<TradeOffer> tradeMine_;          // items I offered (optimistic; a 0xea fail pops the last)
    std::vector<net::TradeAddItem> tradeTheirs_; // items the partner offered (from 0xe9)
    u32 tradeMyZeny_ = 0, tradeTheirZeny_ = 0;   // zeny each side offered
    bool tradeMyLock_ = false, tradeTheirLock_ = false;  // each side pressed OK (locked in)
    // Anti-scam (uaRO-HD 3.0.24): when each partner item / the partner's zeny came in, and when I locked, so what
    // the partner put in or changed 5 s before my OK or after it is framed red.
    std::vector<double> tradeTheirsAt_;
    // NPC sell protection (uaRO-HD 3.0.24): an item with a card or refined +5 and up needs a second add within
    // 5 s; sellArmIdx_ is the sell-list row armed by the first one.
    int sellArmIdx_ = -1;
    // Walk-mode combat (uaRO-HD 3.0.24 '3D combat'): when each unit last swung at me, so Space / Tab take the
    // ones hitting me first; the pinned target is padTarget_ (drawn with the pad's frame and nameplate).
    std::unordered_map<u32, double> hitMeAt_;
    std::unordered_map<u32, std::pair<u32, double>> mobLastHit_;  // monster -> its last victim (gid, time)
    std::unordered_set<u32> bossCardHidden_;  // bosses / MVPs whose auto target card the player closed (x)
    std::unordered_map<u32, double> othersFightAt_, myFightAt_;  // Tab rules: last swings at / from a monster
    void noteFight(Application& app, u32 src, u32 dst);
    bool isMvpClass(u16 cls) const;
    bool isAggressiveClass(u16 cls) const;  // mob_db Mode & 0x04 (ref::Mob::aggressive)
    // uaRO-HD walk mode: G / Shift+G pick one of our own (me, the party, players near, none); a support skill
    // from the keys goes to it without a click. Green ring under it.
    u32 friendTarget_ = 0;
    bool friendTargetIsUs_ = false;  // friendTarget_ 0 with this set = me
    bool walkModeRing_ = false;      // walk mode on (drawGroundOverlays has no Application)
    void cycleFriendTarget(Application& app, bool back);
    // uaRO-HD "after a kill: next target": the nearest monster no other player fights (picked, not attacked)
    void pickNextAfterKill(Application& app, u32 dead);
    // New units' sprite loads share a budget per frame (S. 2026-11-30: a crowd of ~45 on map entry loaded in one
    // 250-350 ms frame): over it, a unit waits for retryActorSprites in the next frames, invisible meanwhile.
    double spawnLoadMs_ = 0.0;
    // When the walk-mode keys went down (uaRO-HD 3.0.20: a short tap is one step -- the first request led 3-6
    // cells, so one tap ran the character off).
    double kbHoldStart_ = -1.0;
    static constexpr double kSpawnLoadBudgetMs = 12.0;
    double sellArmUntil_ = 0.0;
    double tradeTheirZenyAt_ = -1.0, tradeMyLockAt_ = -1.0;
    ui::TextField tradeZenyField_;       // my zeny offer (sent on Enter)

    // NPC dialog: a script-driven say/next/close/menu/input exchange opened by RMB on an NPC.
    // Input = a number box (0x142), InputStr = a string box (0x1d4) — used by e.g. the mail NPC
    // to ask for the recipient name (S.: "почта... нету окна ввода имени получателя").
    enum class DialogMode { None, Next, Close, Menu, Input, InputStr };
    bool dialogOpen_ = false;
    u32 dialogNpc_ = 0;                   // the NPC we are talking to
    std::string dialogText_;              // accumulated say text (cleared on next/menu)
    std::string cutinImage_;              // ZC_SHOW_IMAGE 0x1b3: illust .bmp basename ("" = none)
    u8 cutinType_ = 255;                  // 0 bottom-left, 1 bottom-mid, 2 bottom-right, 255 = cleared
    std::set<std::string> cutinMissing_;  // our portraits the content does not have
    bool autoCutin_ = false;              // cutinImage_ is the client's own portrait for the NPC talking (S. 21.12)
    ui::UiImage cutinTex_;                // lazily decoded illust image for cutinImage_
    // its read + decode on a worker (S. 21.12 log: a hi-res portrait's PNG decode froze the frame 130-250 ms)
    struct CutinDecoded {
        std::optional<Image> img;
        int logW = 0, logH = 0;  // the original .bmp's size (0 = none)
    };
    std::future<CutinDecoded> cutinJob_;
    std::string cutinJobName_;  // the cutinImage_ that job is for
    // Spirit spheres (0x1d0/0x1e1) + devotion links (0x1cf): per-unit visual overlays (S. packet audit).
    std::unordered_map<u32, u16> spiritBalls_;  // gid -> orbiting spirit-sphere count (Monk/Gunslinger)
    struct DevotionLink { u32 target[5]{}; bool marionette = false; };
    // the client's tubes of light for them (EF_LINELINK Devotion, EF_LINELINK3 Marionette), by (src << 32 | target)
    std::unordered_map<u64, cfx::LineLink> devotionTubes_;
    std::unordered_map<u32, DevotionLink> devotion_;  // Crusader gid -> up to 5 devoted-target gids
    ui::UiImage orbTex_;                   // lazily-built soft-glow orb texture for the spheres
    struct Viewpoint { u16 x = 0, y = 0; u32 color = 0xFFFF00; };  // ZC_COMPASS 0x144 minimap marker
    std::unordered_map<u8, Viewpoint> viewpoints_;  // NPC-placed markers, keyed by slot id
    // Warp Portal destination picker (ZC_WARPLIST 0x11c): up to 4 map names + the skill id; a click
    // sends CZ_SELECTWARPPOINT 0x11b with the chosen map. (S. packet audit)
    std::vector<std::string> warpDests_;
    u16 warpSkillId_ = 0;
    bool warpOpen_ = false;
    int warpSel_ = 0;  // keyboard/gamepad focus row in the warp/teleport picker (last row = Cancel)
    // Card-insert picker: double-click a card -> 0x17a -> server 0x17b lists the equippable bag items
    // it fits (inventory only, equipped excluded). cardTargets_ holds their InvItem.index values.
    bool cardOpen_ = false;
    // An empty equipment slot was clicked: the things of the bag that go there (0 = closed)
    u16 eqPick_ = 0;
    float eqPickX_ = 0.0f, eqPickY_ = 0.0f;
    int eqPickScroll_ = 0;
    void openEqPick(u16 bit, float x, float y) { eqPick_ = bit; eqPickX_ = x; eqPickY_ = y; eqPickScroll_ = 0; }
    bool eqFits(Application& app, const net::InvItem& it, u16 bit);
    void renderEqPick(Application& app, const RenderFrame& rf);
    u16 cardIdx_ = 0;                  // InvItem.index of the card being inserted (from the double-click)
    std::vector<u16> cardTargets_;     // InvItem.index of each candidate equip; last picker row = Cancel
    int cardSel_ = 0;                  // keyboard/gamepad focus row in the card-insert picker
    // Crafting pick-list window (#1): produce-mix / arrow-craft / repair / refine. The server
    // opens it (0x18d/0x1ad/0x1fc/0x221); a click sends the matching reply and closes it.
    net::CraftList craftList_;
    bool craftOpen_ = false;
    int craftScroll_ = 0;
    // Arrow Crafting result plaque (S.): after the arrow-craft skill produces arrows, a small plaque
    // shows the made arrow's icon + name + quantity for 3s. Set when an Arrow-kind craft row is picked;
    // filled by the next ZC_ITEM_ADD that lands inside the pending window.
    double arrowCraftPending_ = 0.0;   // time_ deadline to catch the crafted-arrow item add (0 = idle)
    double craftToastUntil_ = 0.0;     // time_ the plaque hides (0 = hidden)
    u32    craftToastNameId_ = 0;      // made arrow item id (icon + name)
    u16    craftToastAmount_ = 0;      // how many were made
    // Pickup feed (S.: "клиент должен показывать всё что поднимает - иконку, название и количество"):
    // a fading stack of the items just picked up off the ground, each icon + name + xN.
    struct PickupToast { u32 nameId; u32 amount; double until; };
    std::vector<PickupToast> pickupToasts_;
    DialogMode dialogMode_ = DialogMode::None;
    std::vector<std::string> dialogMenu_;  // menu options (when dialogMode_ == Menu)
    int dialogMenuSel_ = 0;  // highlighted menu row (arrow keys move it, Enter picks it)
    // NPC dialog body scroll (px) once the text + menu outgrow the capped window height; reset when
    // the page changes (dialogSig_). dialogSelSeen_ = last menu row scrolled into view for the keys.
    int dialogScroll_ = 0;
    bool padDialog_ = false;  // an NPC dialog owns the gamepad this frame (world/mode pad handlers stand down)
    int dialogSelSeen_ = -1;
    usize dialogSig_ = 0;
    ui::TextField dialogInput_;  // editable field for Input/InputStr modes (number / recipient name)
    bool rightWasDown_ = false;            // RMB state last frame (click-vs-orbit edge)
    u32 followGid_ = 0;                    // the player we auto-follow (Shift+RMB / context menu), 0 = none
    u16 followLastX_ = 0xFFFF, followLastY_ = 0xFFFF;  // its cell at our last walk request
    double followLastReq_ = 0.0;           // time_ of that request
    void followStart(u32 gid);
    void followStop(const char* why);
    void tickFollow();
    float rightDragDist_ = 0.0f;           // RMB drag accumulated while held (px)
    bool rightPressHadSkill_ = false;      // the RMB press cancelled a skill's targeting: no Quick Spell on its release
    int quickSlotCol_ = -1;                // Quick Spell: the F-row slot to use on the next hotbar pass (-1 none)
    double lastRightClickAt_ = -1.0;       // last RMB click time (double-click -> reset camera)

    bool dead_ = false;  // player is dead: show the respawn window, block world input

    // Chat (bottom-left, in place of the old Disconnect button; exit lives in the ESC
    // menu now). Enter focuses the box and then sends; Esc closes it.
    ui::TextField chatInput_;
    bool chatFocused_ = false;
    std::vector<std::string> chatHistory_;  // sent lines, oldest first (Up/Down recalls them, S.)
    int chatHistoryIdx_ = -1;               // current recall position; -1 = editing a fresh line
    // Chat lines carry a colour: server/system = green, players = blue, whispers = cyan, errors = red.
    struct ChatLine { std::string text; u32 color = 0xffffffffu; };
    std::vector<ChatLine> chatLog_;     // recent lines (newest last), capped for display
    std::vector<ChatLine> chatWrapped_; // chatLog_ word-wrapped to the chat width (rebuilt when it changes)
    u64 chatWrapKey_ = 0;               // hash of chatLog_ + width + scale that chatWrapped_ was built for
    std::vector<ChatLine> roomChat_;    // chat-room messages only (kept separate from the public chatLog_)
    int chatScroll_ = 0;                // lines scrolled back from the newest (0 = bottom)
    bool chatCollapsed_ = true;         // collapsed -> only a small "expand" button; default collapsed (S.)
    // Transient chat pop-ups: while the chat is collapsed, an incoming line ("name: text") briefly
    // floats above the Chat button for a few seconds then fades, so the player still sees chat (S.).
    struct ChatToast { std::string text; u32 color; double born; };
    std::vector<ChatToast> chatToasts_;
    usize lastChatLogSize_ = 0;         // funnel cursor: every NEW chatLog_ line auto-becomes a toast (S.:
                                        // "при свёрнутом чате нету сообщений" -- server/system lines never
                                        // called pushChatToast, so they were invisible when collapsed)
    void pushChatToast(const std::string& text, u32 color);  // records a toast iff chat is collapsed
    // Chat window is movable + resizable (S.). The bar is the bottom input row; the log grows upward
    // from it. Placed once (default bottom-left), then stays where dragged. Width + visible-line count
    // are the resize axes.
    float chatBarX_ = 16.0f, chatBarY_ = 0.0f, chatWidth_ = 567.0f;
    float chatScreenW_ = 0.0f;  // logical UI width, set each frame; chatBarRect clamps the bar to it
    int chatVisLines_ = 31;
    bool chatPlaced_ = false, chatMoving_ = false, chatResizing_ = false;
    float chatGrabX_ = 0.0f, chatGrabY_ = 0.0f;
    void chatBarRect(float H, float& x, float& y, float& w, float& h);  // current bottom-bar rect
    std::vector<std::string> whisperNames_;  // recent PM partners (newest first) for the whisper select
    bool whisperSelectOpen_ = false;    // the whisper-target dropdown is open (S.: кнопка селекта шёпота)
    void startWhisper(const std::string& name);  // the chat bar writes to this player; the keyboard goes to the message
    // "[Item]" into the message being typed; false = it is not one to link (unidentified) or the line is full
    bool chatLinkItem(Application& app, const net::InvItem& it);
    double partyCastAt_ = -10.0;  // a skill went to a party row just now: the click after it is no double click
    void addWhisperName(const std::string& name);  // push a PM partner to the front of the history
    ui::TextField chatWhisperField_;    // bottom-bar whisper target; non-empty -> messages go as PMs
    bool chatWhisperFocused_ = false;   // the whisper-name field has keyboard focus (vs the message)
    // Chat search (S. 2026-11-23, from uaRO HD): a field in the chat's title strip; while it has text only the
    // lines containing it are shown. And "[Item name]" in a line is a link that opens the item's card.
    ui::TextField chatSearch_;
    bool chatSearchFocused_ = false;
    struct ChatLink { float x, y, w, h; u32 id; };
    std::vector<ChatLink> chatLinks_;   // the links drawn last frame (the press is taken in update)

    // NPC merchant shop. ZC_SELECT_DEALTYPE opens the buy/sell chooser; the chosen mode
    // shows the buy or sell list with a per-row quantity. Modal like the NPC dialog.
    enum class ShopMode { None, Choose, Buy, Sell };
    ShopMode shopMode_ = ShopMode::None;
    u32 shopNpc_ = 0;
    std::vector<net::ShopItem> shopBuy_;   // buy list (ZC_PC_PURCHASE_ITEMLIST)
    std::vector<net::SellItem> shopSell_;  // sell list (ZC_PC_SELL_ITEMLIST)
    std::vector<int> shopQty_;             // chosen quantity per row (parallel to the active list)
    bool sellAll_ = true;                  // sell window: whole-stack, skip the qty dialog; ON by default (S.)
    int shopScroll_ = 0;                   // first visible row in the buy/sell showcase list
    int shopCartScroll_ = 0;               // first visible row in the buy/sell CART pane (S.: scrollbar)
    std::string shopMsg_;                  // last buy/sell result text
    double shopMsgUntil_ = 0.0;            // hide shopMsg_ after this time

    // Vending: another player's merchant shop. Clicking the title above a vendor sends
    // CZ_REQ_BUY_FROMMC (0x130); the server replies with the wares (0x133). Same staging
    // window as the NPC buy side, but items are bought via 0x134 keyed by the vendor's AID.
    bool vendingOpen_ = false;
    bool vendConfirmOpen_ = false;  // the vendor's "Confirm Deal" over the window (rbl #1669)
    long vendConfirmTotal_ = 0;
    u32 vendingVendorAid_ = 0;                 // whose shop is open (echoed in the purchase)
    std::vector<net::VendItem> vendingItems_;  // the vendor's wares (ZC_..._FROMMC 0x133)
    std::vector<int> vendingQty_;              // chosen quantity per row (parallel to vendingItems_)
    int vendingScroll_ = 0;                    // first visible row in the vending showcase

    // Opening MY OWN shop (Merchant Vending skill). ZC_OPENSTORE (0x12d) opens this setup window;
    // pick cart items + a qty/price for each, name the shop, OK sends CZ_REQ_OPENSTORE (0x1b2).
    bool vendSetupOpen_ = false;               // the "Vend a Shop" setup window is up
    int vendSetupMax_ = 0;                     // max wares the skill level allows (from 0x12d)
    int vendSetupScroll_ = 0;                  // cart list scroll in the setup window
    ui::TextField vendNameField_;              // the shop name
    std::vector<net::VendSellEntry> vendSell_; // staged wares (cart index + amount + price)
    // The last price each item was put up for in my shop (uaRO-HD 3.0.24): the add modal starts from it.
    // settings/vendprices.txt, "<nameid> <price>" per line; loaded on first use.
    std::unordered_map<u16, u32> vendPrices_;
    bool vendPricesLoaded_ = false;
    void vendPricesLoad();
    void vendPricesSave() const;
    // Favorite items (uaRO-HD 3.0.24): item ids starred in the bag; their own bag tab, never sold to an NPC,
    // kept in the bag by "Store all Etc". settings/favorites.txt.
    std::set<u16> favItems_;
    bool favLoaded_ = false;
    void favLoad();
    void favSave() const;
    // Add-a-ware modal (opened by clicking a cart item in the setup): pick the qty + unit price.
    bool vendAddOpen_ = false;
    u16 vendAddIdx_ = 0;                        // cart wire-index being added
    int vendAddMax_ = 1;                        // owned amount (cap for the qty field)
    bool vendAddPriceFocus_ = false;           // false = qty field focused, true = price field
    ui::TextField vendAddQtyField_, vendAddPriceField_;
    // MY open shop's management panel (ZC_PC_PURCHASE_MYITEMLIST 0x136): the wares + remaining qty;
    // 0x137 decrements as they sell; a Close button takes the shop down (CZ_REQ_CLOSESTORE 0x12e).
    bool myVendOpen_ = false;
    std::vector<net::VendItem> myVend_;
    // uaRO-HD 3.0.24 'my shop': each ware's amount when the shop opened (index -> amount) and my zeny then, so
    // the panel shows 'sold N of M' and what the shop has earned (the zeny change: the server's vending tax included).
    std::unordered_map<u16, u16> myVendStart_;
    u32 myVendZeny0_ = 0;

    // Drag-to-cart inside the buy/sell + vending windows (S.: "за пиктограмку — драг-н-дроп").
    // A self-contained drag (NOT the inventory dragSrc_ system): grab a showcase row, drop it on
    // the cart pane. Only one of those windows is ever open, so a single state serves both.
    int shopDragIdx_ = -1;        // showcase source index being dragged (-1 = none)
    u16 shopDragNameid_ = 0;      // item id, for the cursor-follow icon
    int shopDragX0_ = 0, shopDragY0_ = 0;  // press origin, for the move threshold
    bool shopDragOn_ = false;     // moved past the threshold -> a real drag (show the icon)

    // Inventory index -> item, from ZC_INVENTORY_LIST / ZC_EQUIPMENT_ITEMLIST (sent on
    // map entry). The sell list identifies items only by inventory index, so this lets
    // the sell window resolve each slot to a name and an icon.
    std::unordered_map<u16, net::InvItem> inventory_;
    std::unordered_map<u16, net::InvItem> storage_;  // Kafra storage contents, by storage index (slot+1)
    // True until the first storage list packet of an open arrives: that one starts the list clean, the
    // rest APPEND. The server sends a big storage (guild storage up to 2338) as several 0x1f0/0xa6 chunks
    // of <= 1000 entries (the original client's 20 KB packet buffer), then 0xf2; 0xf2 / 0xf8 re-arm it.
    bool storageListFresh_ = true;
    // Several items at once (S. 2026-11-23, from uaRO HD): Ctrl+click toggles a row, Shift+click selects the range
    // from the last one, in the bag (1), storage (3) or cart (4); dragging a selected row moves them all, whole stacks.
    int multiSrc_ = 0;
    std::vector<u16> multiSel_;
    u16 multiAnchor_ = 0;
    std::vector<u16> multiOrder_[5], multiOrderCur_[5];  // the rows in drawn order (last frame / this frame)
    bool multiClick(int src, u16 index, const InputState& in);  // true: Ctrl/Shift click handled (no drag)
    bool multiHas(int src, u16 index) const {
        return multiSrc_ == src && std::find(multiSel_.begin(), multiSel_.end(), index) != multiSel_.end();
    }
    std::unordered_map<u16, net::InvItem> cart_;     // pushcart contents, by cart index (slot+2)
    std::unordered_map<u32, net::GroundItem> groundItems_;  // items lying on the floor, by object id
    u32 pendingPickup_ = 0;  // floor item we walked toward to pick up; sent once we're adjacent
    std::vector<net::SkillInfo> skills_;  // learned skills (ZC_SKILLINFO_LIST 0x10f)
    // nameid -> decoded inventory-icon texture, lazily loaded for the shop rows and
    // cached (an invalid entry caches a "no icon" result so we don't re-probe the GRF).
    AsyncUiImages<u32> itemIcons_;
    AsyncUiImages<u32> itemCollections_;  // nameid -> large collection art (desc popup), cached
    AsyncUiImages<std::string> skillIcons_;  // skill name -> icon (lazy, cached)
    AsyncUiImages<u16> statusIcons_;  // SI_ index -> decoded .tga icon (lazy, cached)
    std::set<u16> activeStatus_;  // SI_ indices currently active on the player (from 0x196), for the row
    std::unordered_map<u32, ui::UiImage> guildEmblems_;  // guildId -> emblem bitmap (magenta-keyed)
    std::unordered_map<u32, u32> guildEmblemVer_;        // guildId -> emblem version requested/cached

    std::string status_;
    double time_ = 0.0;
    // Screen quake (rbl Camera.setQuake / processQuake, the client's CView shake): shakes waiting for their start, the
    // one running, and the amplitudes whose signs flip each drawn frame (the client's function statics).
    struct Quake { double start, end; };
    std::vector<Quake> quakes_;
    double quakeEnd_ = -1.0;
    float quakeSide_ = 1.0f, quakeDist_ = 0.24f, quakePitch_ = 0.2f;
    u32 quakeRand_ = 12345u;
    void quake(double start, double ms = 650.0) { quakes_.push_back({start, start + ms / 1000.0}); }
    double lastPing_ = 0.0;
    double pingSentAt_ = 0.0;
    std::string dcReason_;      // why the map connection ended (under "Connection lost")
    double autoRelogAt_ = 0.0;  // when the auto-reconnect fires (0 = none)
    double inGameSince_ = 0.0;  // authok time; 2 min in game resets the reconnect tries  // when the pending tick went out (0 = none pending)
    // The hits that killed us (S. 2026-11-23, from uaRO HD): the last ones taken, shown in the death window.
    struct TakenHit { double t = 0.0; u32 src = 0; u16 skill = 0; i32 dmg = 0; std::string who; };
    std::vector<TakenHit> takenHits_, deathHits_;
    // Equipment sets 1 2 3 (S. 2026-11-23, from uaRO HD): Shift+click saves what is worn, a click puts it on. Per char.
    struct EqSetItem { u16 pos = 0, nameid = 0; u8 refine = 0; u16 cards[4] = {0, 0, 0, 0}; };
    std::vector<EqSetItem> eqSets_[3];
    void eqSetSave(Application& app, int n);
    void eqSetWear(Application& app, int n);
    std::unordered_set<u32> namesAskedHit_;  // attackers whose name we asked for (once each)
    void noteTakenHit(u32 src, u16 skill, i32 dmg);
    float zoom_ = 1.0f;     // camera distance multiplier (mouse wheel)
    // HP / SP / cast bars shrink with a far camera (S. 2026-11-23, from uaRO HD): 100 % up to the default distance,
    // down to 60 % at the farthest zoom.
    float hpBarScale() const { return zoom_ <= 1.0f ? 1.0f : std::max(0.6f, 1.0f - (zoom_ - 1.0f) / 3.0f * 0.4f); }
    float azimuth_ = 0.0f;  // camera orbit angle (right-drag, horizontal)
    float pitch_ = 0.0f;    // camera elevation offset (shift+right-drag, vertical)

    // Double-RMB camera reset: glide azimuth/pitch/zoom back to the default view over
    // ~0.5s (smoothstep) instead of snapping. Cancelled if the user orbits/zooms mid-glide.
    bool camAnim_ = false;
    double camAnimStart_ = 0.0;
    float camStartAz_ = 0.0f;   // azimuth at the double-RMB reset start (only direction glides)
    float camTargetAz_ = 0.0f;  // default azimuth on the shortest angular path from the start

    // Camera Lock (Settings / gamepad, #104): a close, low, behind-the-character follow-cam. These
    // hold the eased state (azimuth/zoom/elevation) used by the eye calc while the lock is active;
    // camLockInit_ snaps them to the live view on the frame the lock turns on. Turn rate ~0.15s.
    bool camLockInit_ = false;
    float camLockAz_ = 0.0f, camLockZoom_ = 0.125f, camLockPhi_ = 0.0f;
    float camLockOffset_ = 0.0f;  // azimuth offset (camera angle relative to the char's 'behind') kept while locked
    bool overlayOnTop_ = false;  // draw the cell cursor/path on top (Camera Lock x-ray) (#104)
    // Arrow-key Down = step BACK without turning (moonwalk): hold the facing so the camera doesn't
    // spin. Released by any turn (Left/Right), a forward step (Up), or a mouse walk. (#104)
    bool faceLocked_ = false;
    u8 lockedFace_ = 0;
    bool flatPick_ = false;  // Camera Lock: pick cells off the player's flat floor plane (x-ray) (#104)
    bool playerVisible_ = true;  // last frame's feet-occlusion result; gates the Camera Lock x-ray (#104)
    u8 camHeadingCand_ = 0, camHeadingCommitted_ = 0;  // debounce the lock-cam heading (#104)
    double camHeadingChangedAt_ = 0.0;                 // a heading must persist 0.05s before the cam turns
    double lastNavTurn_ = 0.0;   // throttle held Left/Right turning (one 45 deg step per interval)
    double lastNavReq_ = 0.0;    // throttle re-issuing the continuous forward/back walk
    bool navWalking_ = false;    // an arrow-key walk is in progress (stop it cleanly on release)
};

} // namespace uaro
