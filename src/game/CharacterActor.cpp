#include "game/CharacterActor.hpp"
#include "game/ReliefUp.hpp"

#include "core/FrameProf.hpp"
#include "core/thread/ThreadRole.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>
#include <tuple>
#include <thread>
#include <unordered_map>

#include "core/Log.hpp"
#include "formats/ImageIO.hpp"
#include "formats/PngSprite.hpp"
#include "formats/SprDye.hpp"
#include "game/AccessorySprites.hpp"
#include "render/SamplerFilter.hpp"
#include "render/SceneLook.hpp"
#include "render/SpriteBatch.hpp"
#include "render/Xbr.hpp"
#include "core/BcEncode.hpp"
#include "render/TexCompress.hpp"
#include "upscale/Upscaler.hpp"
#include "resource/BodyPalRemap.hpp"
#include "resource/ExeNameTable.hpp"
#include "resource/Vfs.hpp"
#include "resource/Zip.hpp"
#include "world/SpriteComposer.hpp"

namespace uaro {

namespace {
// optional<T> (from Sprite::parse / Action::parse) -> shared_ptr<T> (null on empty), + the
// process-wide parsed-asset cache for mob/NPC .spr/.act keyed by asset path. Declared HERE, ahead of
// the loaders, so their parse sites (line ~288+) can see them (MSVC needs the decl before use).
template <class T>
std::shared_ptr<T> mk(std::optional<T>&& o) {
    return o ? std::make_shared<T>(std::move(*o)) : nullptr;
}

// The .spr-less WebP content pack is authored at "2k" — 2× the original .spr frame size (S.).
// Content sprite scale K: the loaded WebP pack's authoring resolution vs the 1k render base (1k->1,
// 2k->2, 4k->4). Driven by the GLOBAL config (ESC "Quality content" / game.cfg `sprquality`) via
// CharacterActor::setContentSpriteScale; default 1.0 = 1k (S.: "по дефолту спрайты 1к").
float g_contentSpriteScale = 1.0f;

// Load the Sprite for `base`: the classic <base>.spr, OR — when the content pack ships only HD frames
// (S. 2026-09-10 converted every .spr to WebP, keeping the .act) — synthesize a truecolor Sprite from
// the <base>.png.d/<i>.webp frames so the .act still animates. Frame i maps to the .spr's frame index
// i (contiguous), so SpriteComposer's rgba fallback resolves each .act layer's sprIndex. Returns null
// if neither a .spr nor any .png.d frame exists.
// Every sprite file loadSprOrPngd made, by base path (null = neither a .spr nor any .png.d frame): the next
// look with the same body / head / headgear copies it instead of probing the archives again -- a WebP part
// tried 2 names per frame plus 16 trailing misses for each of its two frame kinds, so one new look cost
// hundreds of archive lookups, ~100-250 ms (S. 2026-11-30 hitch log, 0.0.147). The copy is cheap: a WebP
// frame holds only its encoded bytes (shared) until it is drawn. Cleared with the sprite caches.
std::unordered_map<std::string, std::shared_ptr<const Sprite>> s_sprFileCache;

std::shared_ptr<Sprite> loadSprOrPngdUncached(const Vfs& vfs, const std::string& base);

std::shared_ptr<Sprite> loadSprOrPngd(const Vfs& vfs, const std::string& base) {
    auto it = s_sprFileCache.find(base);
    if (it == s_sprFileCache.end()) {
        std::shared_ptr<const Sprite> made = loadSprOrPngdUncached(vfs, base);
        it = s_sprFileCache.emplace(base, std::move(made)).first;
    }
    return it->second ? std::make_shared<Sprite>(*it->second) : nullptr;  // a copy: parts get dyed in place
}

std::shared_ptr<Sprite> loadSprOrPngdUncached(const Vfs& vfs, const std::string& base) {
    if (auto bs = vfs.readQuiet(base + ".spr")) return mk(Sprite::parse(*bs));
    const std::string dir = base + ".png.d/";
    // Frames of one kind, contiguous from 0: "<prefix><i>.webp" (or .png). Gaps become empty frames so
    // index i stays aligned with the .spr frame index; the trailing miss padding is dropped.
    const auto readFrames = [&](const char* prefix) {
        std::vector<SprFrame> frames;
        int misses = 0;
        for (int i = 0; misses < 16 && i < 20000; ++i) {
            auto bytes = vfs.readQuiet(dir + prefix + std::to_string(i) + ".webp");
            if (!bytes) bytes = vfs.readQuiet(dir + prefix + std::to_string(i) + ".png");
            if (!bytes) { frames.emplace_back(); ++misses; continue; }  // gap -> empty frame keeps i aligned
            misses = 0;
            SprFrame fr;
            u32 w = 0, h = 0;
            if (imageSize(*bytes, w, h)) {  // header only: the pixels are decoded on first use (sprRgba)
                fr.width = static_cast<u16>(w);
                fr.height = static_cast<u16>(h);
                fr.encoded = std::make_shared<const std::vector<u8>>(std::move(*bytes));
            } else if (auto img = decodeImage(*bytes); img && img->valid()) {  // other formats: decode now
                fr.width = static_cast<u16>(img->width);
                fr.height = static_cast<u16>(img->height);
                fr.pixels = std::move(img->rgba);
            }
            frames.push_back(std::move(fr));
        }
        while (!frames.empty() && frames.back().pixels.empty() && !frames.back().encoded)
            frames.pop_back();  // drop trailing miss padding
        return frames;
    };
    // The .spr's INDEXED frames are unpacked as <i>.*, its TRUECOLOR frames as t<i>.* (tools/sprbatch.cpp).
    // Only <i> used to be read, so every sprite whose art is truecolor -- the effect projectiles
    // fireball/waterball/particle1 (Fire Ball/Bolt, Cold Bolt, Soul Strike), and other effect sprites --
    // synthesized to nothing in a WebP pack and never drew (S. 0.0.49.0 log: "load -> ready=0").
    // Truecolor frames go after the indexed ones; the composer offsets sprType-1 layers by that base.
    std::vector<SprFrame> frames = readFrames("");
    const u32 tcBase = static_cast<u32>(frames.size());
    std::vector<SprFrame> tc = readFrames("t");
    for (SprFrame& f : tc) frames.push_back(std::move(f));
    if (frames.empty()) return nullptr;
    // The pack is authored at K× the 1k base (from the global sprite-quality config). Render at 1/K
    // logical size so a 2k/4k pack shrinks back to 1k while the full-res WebP stays the texture (crisp).
    auto made = std::make_shared<Sprite>(
        Sprite::fromRgbaFrames(std::move(frames), 1.0f / std::max(1.0f, g_contentSpriteScale), tcBase));
    made->setSourceBase(base);  // its 1k original: the alpha of an opaque frame (alphaFromGuide)
    return made;
}
std::unordered_map<std::string, std::shared_ptr<Sprite>> s_sprCache;
std::unordered_map<std::string, std::shared_ptr<Action>> s_actCache;
// Player look -> its PNG/WebP frame overrides (raw bytes, shared): lets a look WITH overrides use the
// whole-appearance cache too. It used to be skipped for them, so every player of a WebP-pack look was
// re-read and re-synthesized from scratch, ~90 ms each (S. 2026-11-30 hitch log).
std::unordered_map<std::string, std::unordered_map<int, std::shared_ptr<const std::vector<u8>>>> s_ovrLookCache;
// Player whole-appearance cache: appearanceKey_ -> {armed?, idleMotion} render state; the parts live
// in s_spr/actCache under "<key>#p<idx>". Presence here means the full look was composed before.
// {armed?, idleMotion, attackMotion}. attackMotion MUST be cached too: it is detected per weapon
// (the first of ATTACK1/2/3 whose frames actually carry the weapon) and daggers put their frames in
// a different attack motion than swords/spears. Omitting it made a cache hit fall back to the default
// motion 5 -> a dagger (frames in 10/11) drew nothing on the swing while a sword (frames in 5) still
// worked (S.: "cutter не видно при атаке, сабер и ланце есть").
std::unordered_map<std::string, std::tuple<int, int, int>> s_metaCache;

// GRF path components in EUC-KR (the encoding the archive index stores). The
// archive's normalize() lowercases ASCII only, so these high bytes pass through
// unchanged and match. Verified against the real data.grf.
const std::string kHuman = "\xc0\xce\xb0\xa3\xc1\xb7";       // 인간족
const std::string kBody = "\xb8\xf6\xc5\xeb";               // 몸통
const std::string kHead = "\xb8\xd3\xb8\xae\xc5\xeb";       // 머리통
const std::string kHairPal = "\xb8\xd3\xb8\xae";            // 머리 (hair-dye palette folder/prefix, #86)
const std::string kBodyPal = "\xb8\xf6";                    // 몸 (clothes-dye palette folder, #86)

// Parsed dye-palette cache (#150, S.: "кеш на палитры покрасок ... как текстуры чаров"). Each
// data/palette/....pal is read + parsed to its 256-colour array ONCE and reused, so a composition
// cache-miss doesn't re-parse the palette. Read lazily on first use (no more map-entry preload,
// S. 2026-07-16) and cached session-lifetime like the composed-sprite cache. An absent/unparsable
// path is negative-cached (nullopt) so it isn't retried.
const std::array<SprPalColor, 256>* cachedPal(const Vfs& vfs, const std::string& palPath) {
    static std::unordered_map<std::string, std::optional<std::array<SprPalColor, 256>>> cache;
    auto it = cache.find(palPath);
    if (it == cache.end()) {
        std::optional<std::array<SprPalColor, 256>> parsed;
        if (auto pb = vfs.read(palPath)) parsed = parsePal(*pb);  // bytes are preloaded -> cheap read
        it = cache.emplace(palPath, std::move(parsed)).first;
    }
    return it->second ? &*it->second : nullptr;
}

// A character requested a dye colour but its .pal is missing from the content -> the part shows its
// default colour. Log it ONCE per palette so the content team knows exactly which file to add
// (S.: "вывод ошибки в лог, если не хватает палеттов для покраски"). Deduped so it never spams.
void warnMissingDyePal(const char* kind, int color, const std::string& palPath) {
    static std::unordered_map<std::string, bool> warned;
    if (warned.emplace(palPath, true).second)
        log::warn("dye: {} colour {} has no palette '{}' — part shows default colour (add this .pal)",
                  kind, color, palPath);
}
// The dye guide (CharacterActor::setDyeGuide): the 1k sprite pack, opened apart from the VFS (mounted, its
// 1k .spr would hide the 2k WebP frames) with only the human body/head .spr indexed. Its parsed sprites are
// cached; one mutex for both, actors load on worker threads and a ZipArchive has one read stream.
std::mutex g_dyeGuideMx;
std::unique_ptr<ZipArchive> g_dyeGuide;
std::unordered_map<std::string, std::shared_ptr<Sprite>> g_dyeGuideSpr;

std::shared_ptr<Sprite> dyeGuideSprite(const std::string& base) {
    std::lock_guard<std::mutex> lk(g_dyeGuideMx);
    if (!g_dyeGuide) return nullptr;
    auto it = g_dyeGuideSpr.find(base);
    if (it != g_dyeGuideSpr.end()) return it->second;
    std::shared_ptr<Sprite> spr;
    if (auto bytes = g_dyeGuide->read(base + ".spr"))
        if (auto parsed = Sprite::parse(*bytes); parsed && !parsed->indexedFrames().empty())
            spr = std::make_shared<Sprite>(std::move(*parsed));
    if (!spr) log::warn("dye: no 1k guide sprite for '{}' in {} -- this WebP part shows its default colour", base,
                        g_dyeGuide->path());
    // every sprite can come here now (alphaFromGuide): a bound on the parsed 1k sprites kept, the next ones parse again
    if (g_dyeGuideSpr.size() >= 256) g_dyeGuideSpr.clear();
    g_dyeGuideSpr.emplace(base, spr);
    return spr;
}

// An opaque frame of a WebP (synthetic) sprite -- exported flattened, no alpha -- takes its transparency from the same
// frame of the 1k original, stretched to its size (S. 21.12: «с оригинальных только альфаканалы должны браться»; the
// black-background key ate dark edge pixels). Only when the frame is exactly K times the original's. True if it did.
void keyMagentaRgba(std::vector<u8>& px);  // below
bool alphaFromGuide(const Sprite& sp, int idx, std::vector<u8>& rgba, int w, int h) {
    if (!sp.synthetic() || sp.sourceBase().empty() || idx < 0) return false;
    const int k = static_cast<int>(std::lround(g_contentSpriteScale));
    if (k < 2) return false;
    const auto g = dyeGuideSprite(sp.sourceBase());
    if (!g) return false;
    std::vector<u8> o;
    int ow = 0, oh = 0;
    const u32 tcb = sp.truecolorBase();
    if (static_cast<u32>(idx) < tcb) {
        if (static_cast<usize>(idx) >= g->indexedFrames().size()) return false;
        ow = g->indexedFrames()[idx].width, oh = g->indexedFrames()[idx].height;
        o = g->indexedToRgba(static_cast<usize>(idx));
    } else {
        const usize ti = static_cast<usize>(idx) - tcb;
        if (ti >= g->rgbaFrames().size()) return false;
        ow = g->rgbaFrames()[ti].width, oh = g->rgbaFrames()[ti].height;
        o = g->rgbaFrames()[ti].pixels;
        keyMagentaRgba(o);
    }
    if (ow <= 0 || oh <= 0 || w != ow * k || h != oh * k || o.size() < static_cast<usize>(ow) * oh * 4) return false;
    if (!hasTransparentPixels(o)) return false;  // the original is opaque too: nothing to take
    const float inv = 1.0f / static_cast<float>(k);
    for (int y = 0; y < h; ++y) {
        const float fy = std::clamp((y + 0.5f) * inv - 0.5f, 0.0f, static_cast<float>(oh - 1));
        const int y0 = static_cast<int>(fy), y1 = std::min(y0 + 1, oh - 1);
        const float ty = fy - y0;
        for (int x = 0; x < w; ++x) {
            const float fx = std::clamp((x + 0.5f) * inv - 0.5f, 0.0f, static_cast<float>(ow - 1));
            const int x0 = static_cast<int>(fx), x1 = std::min(x0 + 1, ow - 1);
            const float tx = fx - x0;
            const auto a = [&](int xx, int yy) { return static_cast<float>(o[(static_cast<usize>(yy) * ow + xx) * 4 + 3]); };
            const float v = (a(x0, y0) * (1 - tx) + a(x1, y0) * tx) * (1 - ty) + (a(x0, y1) * (1 - tx) + a(x1, y1) * tx) * ty;
            rgba[(static_cast<usize>(y) * w + x) * 4 + 3] = static_cast<u8>(std::lround(v));
        }
    }
    return true;
}

// Dye a WebP (synthetic) part with the palette `dye` through its 1k guide sprite. `remapBody` = the body's
// sex/name for the sprite.zip index remap (resource/BodyPalRemap.hpp), empty for heads (not re-indexed).
void dyeWebpPart(Sprite& part, const std::string& base, const std::array<SprPalColor, 256>& dye,
                 const std::string& remapBody, bool male) {
    const auto guide = dyeGuideSprite(base);
    if (!guide) return;
    if (!remapBody.empty())
        if (const BodyPalRemap* rm = findBodyPalRemap(remapBody, male, sprPaletteFingerprint(guide->palette()))) {
            dyeTruecolorFromGuide(part, *guide, remapPalette(dye, rm->map));
            return;
        }
    dyeTruecolorFromGuide(part, *guide, dye);
}

const std::string kMale = "\xb3\xb2";                       // 남
const std::string kFemale = "\xbf\xa9";                     // 여
const std::string kShield = "\xb9\xe6\xc6\xd0";             // 방패 (shield sprite folder)

// Sprite -> world sizing. A RO body composes to ~92px tall; map that to a fixed
// world height (2.0 GND cells) so the character is correctly proportioned at any
// zoom. Equipment/headgear added later extends above this body reference.
constexpr float kRefBodyPx = 92.0f;
constexpr float kBodyHeightCells = 1.0f;  // ~one cell / half a prontera column (tunable)
constexpr float kWorldPerPx = kBodyHeightCells / kRefBodyPx;  // world units per sprite pixel

// GRF-driven job->body-folder fallback, set once by Application after the GRF lua tables load. Lets
// classes NOT in the hardcoded switch below (3rd/4th jobs: Rune Knight, Arch Bishop, Royal Guard,
// Genetic, Shadow Chaser, Hyper Novice, ...) resolve their body sprite from data/luafiles.../jobname
// instead of collapsing to novice (S. 2026-07-26 Korean body-name list). Absent/empty -> novice.
namespace { std::function<std::string(u16)> s_jobResolver; }
// setJobSpriteResolver is DEFINED at the end of the file (outside this anonymous namespace) so it has
// EXTERNAL linkage — Application.cpp calls it. It still reaches s_jobResolver (anon members inject into
// the enclosing uaro namespace). Defining it here would give it internal linkage -> LNK2019.

// uaRO.exe's clothes-dye palette names (data/reality_tab.txt, row = exeJobTableIndex(rendered class id)),
// set by Application through setBodyPaletteTable (defined at the end of the file, like the resolver).
// Empty until the content provides the table -> load() names the palette after the body sprite.
namespace { std::vector<std::string> s_bodyPalTable; }
// uaRO.exe's body sprite names (data/class_tab.txt, same rows), set through setBodySpriteTable. Empty ->
// load() keeps jobSpriteName / ridingBodyName.
namespace { std::vector<std::string> s_bodySprTable; }

// class id -> body sprite name (EUC-KR). Every entry was verified present in the
// real data.grf. The rebirth "high" 1st jobs (4001-4007) reuse their normal
// sprites; classes absent here fall back to the GRF jobname table (s_jobResolver),
// then to the novice sprite (logged) if the GRF has no entry either.
std::string jobSpriteName(u16 classId) {
    if (classId >= 4001 && classId <= 4007)  // high novice/swordman/.../thief
        return jobSpriteName(static_cast<u16>(classId - 4001));
    // Baby classes use the SAME body sprite as their base job (S.: "теже спрайты"), just drawn at
    // 0.8x (that scale is applied in GameScene). The baby id order matches the base job order, so
    // 4023..4044 -> base job 0..21, and 4045 (Super Baby) -> Super Novice (23). Without this they
    // fell through to the novice default (every baby looked like a novice). Verified vs roBrowser.
    if (classId >= 4023 && classId <= 4044)
        return jobSpriteName(static_cast<u16>(classId - 4023));
    if (classId == 4045)
        return jobSpriteName(23);
    switch (classId) {
        case 0:    return "\xc3\xca\xba\xb8\xc0\xda";                    // 초보자 novice
        case 1:    return "\xb0\xcb\xbb\xe7";                            // 검사 swordman
        case 2:    return "\xb8\xb6\xb9\xfd\xbb\xe7";                    // 마법사 magician
        case 3:    return "\xb1\xc3\xbc\xf6";                            // 궁수 archer
        case 4:    return "\xbc\xba\xc1\xf7\xc0\xda";                    // 성직자 acolyte
        case 5:    return "\xbb\xf3\xc0\xce";                            // 상인 merchant
        case 6:    return "\xb5\xb5\xb5\xcf";                            // 도둑 thief
        case 7:    return "\xb1\xe2\xbb\xe7";                            // 기사 knight
        case 8:    return "\xc7\xc1\xb8\xae\xbd\xba\xc6\xae";            // 프리스트 priest
        case 9:    return "\xc0\xa7\xc0\xfa\xb5\xe5";                    // 위저드 wizard
        case 10:   return "\xc1\xa6\xc3\xb6\xb0\xf8";                    // 제철공 blacksmith
        case 11:   return "\xc7\xe5\xc5\xcd";                            // 헌터 hunter
        case 12:   return "\xbe\xee\xbc\xbc\xbd\xc5";                    // 어세신 assassin
        case 14:   return "\xc5\xa9\xb7\xe7\xbc\xbc\xc0\xcc\xb4\xf5";    // 크루세이더 crusader
        case 15:   return "\xb8\xf9\xc5\xa9";                            // 몽크 monk
        case 16:   return "\xbc\xbc\xc0\xcc\xc1\xf6";                    // 세이지 sage
        case 17:   return "\xb7\xce\xb1\xd7";                            // 로그 rogue
        case 18:   return "\xbf\xac\xb1\xdd\xbc\xfa\xbb\xe7";            // 연금술사 alchemist
        case 19:   return "\xb9\xd9\xb5\xe5";                            // 바드 bard
        case 20:   return "\xb9\xab\xc8\xf1";                            // 무희 dancer
        case 23:   return "\xbd\xb4\xc6\xdb\xb3\xeb\xba\xf1\xbd\xba";    // 슈퍼노비스 super novice
        case 24:   return "\xb0\xc7\xb3\xca";                            // 건너 gunslinger (showed novice, S.)
        case 25:   return "\xb4\xd1\xc0\xda";                            // 닌자 ninja
        case 22:   return "\xb0\xe1\xc8\xa5";                            // 결혼 wedding (S.: was novice)
        case 26:   return "\xbb\xea\xc5\xb8";                            // 산타 christmas/santa (S.: was novice)
        case 27:   return "\xbf\xa9\xb8\xa7";                            // 여름 summer (S.: was novice)
        case 4046: return "\xc5\xc2\xb1\xc7\xbc\xd2\xb3\xe2";           // 태권소년 taekwon
        case 4047: return "\xb1\xc7\xbc\xba";                           // 권성 star gladiator
        case 4048: return "\xb1\xc7\xbc\xba\xc0\xb6\xc7\xd5";           // 권성융합 star gladiator (union/flying, S.: was novice)
        case 4049: return "\xbc\xd2\xbf\xef\xb8\xb5\xc4\xbf";           // 소울링커 soul linker
        case 4008: return "\xb7\xce\xb5\xe5\xb3\xaa\xc0\xcc\xc6\xae";    // 로드나이트 lord knight
        case 4009: return "\xc7\xcf\xc0\xcc\xc7\xc1\xb8\xae";            // 하이프리 high priest
        case 4010: return "\xc7\xcf\xc0\xcc\xc0\xa7\xc0\xfa\xb5\xe5";    // 하이위저드 high wizard
        case 4011: return "\xc8\xad\xc0\xcc\xc6\xae\xbd\xba\xb9\xcc\xbd\xba";  // 화이트스미스 whitesmith
        case 4012: return "\xbd\xba\xb3\xaa\xc0\xcc\xc6\xdb";            // 스나이퍼 sniper
        case 4013: return "\xbe\xee\xbd\xd8\xbd\xc5\xc5\xa9\xb7\xce\xbd\xba";  // 어쌔신크로스 assassin cross
        case 4015: return "\xc6\xc8\xb6\xf3\xb5\xf2";                    // 팔라딘 paladin
        case 4016: return "\xc3\xa8\xc7\xc7\xbf\xc2";                    // 챔피온 champion
        case 4017: return "\xc7\xc1\xb7\xce\xc6\xe4\xbc\xad";            // 프로페서 professor
        case 4018: return "\xbd\xba\xc5\xe4\xc4\xbf";                    // 스토커 stalker
        case 4019: return "\xc5\xa9\xb8\xae\xbf\xa1\xc0\xcc\xc5\xcd";    // 크리에이터 creator
        case 4020: return "\xc5\xac\xb6\xf3\xbf\xee";                    // 클라운 clown
        case 4021: return "\xc1\xfd\xbd\xc3";                            // 집시 gypsy
        // Peco-mounted job ids (JOB_*2): the body sprite is the SAME as the un-mounted class (the peco
        // body + mounted weapon come from the riding path). load() remaps these before calling, but
        // other callers (asset preload) pass the raw id -- without these they fell to novice. (S. #4014)
        case 13:   return jobSpriteName(7);     // JOB_KNIGHT2      -> Knight
        case 21:   return jobSpriteName(14);    // JOB_CRUSADER2    -> Crusader
        case 4014: return jobSpriteName(4008);  // JOB_LORD_KNIGHT2 -> Lord Knight
        case 4022: return jobSpriteName(4015);  // JOB_PALADIN2     -> Paladin
        default:
            // Not in the hardcoded table -> ask the GRF's jobname lua (covers 3rd/4th jobs etc.).
            if (s_jobResolver) {
                std::string s = s_jobResolver(classId);
                if (!s.empty()) return s;
            }
            log::warn("CharacterActor: no sprite name for class {} (using novice)", classId);
            return "\xc3\xca\xba\xb8\xc0\xda";
    }
}

// Peco-mounted body sprite name for the classes that ride one (OPTION_RIDING),
// or nullptr if the class uses its normal body. Verified present in data.grf.
const char* ridingBodyName(u16 classId) {
    switch (classId) {
        case 7:    return "\xc6\xe4\xc4\xda\xc6\xe4\xc4\xda_\xb1\xe2\xbb\xe7";  // 페코페코_기사 (knight)
        case 14:   return "\xbd\xc5\xc6\xe4\xc4\xda\xc5\xa9\xb7\xe7\xbc\xbc\xc0\xcc\xb4\xf5";  // 신페코크루세이더
        case 4008: return "\xb7\xce\xb5\xe5\xc6\xe4\xc4\xda";                  // 로드페코 (lord knight)
        case 4015: return "\xc6\xe4\xc4\xda\xc6\xc8\xb6\xf3\xb5\xf2";          // 페코팔라딘 (paladin)
        default:   return nullptr;
    }
}

// Weapon-folder name for a riding class. roBrowser builds the mounted weapon path from
// WeaponJobTable[MountTable[job]] — the REGULAR peco class's folder, which for the 2nd jobs
// is NOT the 2nd-job body folder: lord knight's body is 로드페코 (ships no weapons in the GRF)
// but its mounted weapon lives in the knight's 페코페코_기사; paladin's in the crusader's
// 신페코크루세이더. So the weapon folder differs from ridingBodyName for 4008/4015. (S. report.)
const char* weaponRidingName(u16 classId) {
    switch (classId) {
        case 7:
        case 4008: return "\xc6\xe4\xc4\xda\xc6\xe4\xc4\xda_\xb1\xe2\xbb\xe7";  // 페코페코_기사 (knight / lord knight)
        case 14:
        case 4015: return "\xbd\xc5\xc6\xe4\xc4\xda\xc5\xa9\xb7\xe7\xbc\xbc\xc0\xcc\xb4\xf5";  // 신페코크루세이더 (crusader / paladin)
        // Riding babies: their body is the peco one now (data/class_tab.txt), so the weapon must be the
        // mounted one too -- the folders uaRO.exe uses for them (data/reality_dir_tab.txt rows 86 / 94).
        case 4030:
        case 4036: return "\xc6\xe4\xc4\xda\xc6\xe4\xc4\xda_\xb1\xe2\xbb\xe7";  // 페코페코_기사 (baby knight)
        case 4037:
        case 4044: return "\xb1\xb8\xc6\xe4\xc4\xda\xc5\xa9\xb7\xe7\xbc\xbc\xc0\xcc\xb4\xf5";  // 구페코크루세이더 (baby crusader)
        default:   return nullptr;
    }
}

// Transcended 2nd jobs ship a BODY but no WEAPON sprites of their own — they reuse the BASE job's
// weapon folder (e.g. Assassin Cross 어쌔신크로스 has no weapons; its katar is the base Assassin's
// 어세신_남_카타르_카타르, verified absent under the cross folder). Map the transcended class to the
// base job's sprite name, tried as a fallback weapon folder (S.: "у ассасин-кросса катары не рисуются").
std::string weaponBaseJob(u16 classId) {
    switch (classId) {
        case 4008:
        case 4014: return jobSpriteName(7);   // Lord Knight -> Knight
        case 4009: return jobSpriteName(8);   // High Priest -> Priest
        case 4010: return jobSpriteName(9);   // High Wizard -> Wizard
        case 4011: return jobSpriteName(10);  // Whitesmith -> Blacksmith
        case 4012: return jobSpriteName(11);  // Sniper -> Hunter
        case 4013: return jobSpriteName(12);  // Assassin Cross -> Assassin
        case 4015: return jobSpriteName(14);  // Paladin -> Crusader
        case 4016: return jobSpriteName(15);  // Champion -> Monk
        case 4017: return jobSpriteName(16);  // Professor -> Sage
        case 4018: return jobSpriteName(17);  // Stalker -> Rogue
        case 4019: return jobSpriteName(18);  // Creator -> Alchemist (S.: "у креатора не рисуется оружие")
        case 4020: return jobSpriteName(19);  // Clown -> Bard
        case 4021: return jobSpriteName(20);  // Gypsy -> Dancer
        default:   return {};                 // non-transcended -> no base-job fallback
    }
}

// Weapon-look class -> sprite-name suffix (EUC-KR), all verified present in data.grf.
// The server sends the item_db "View" value: a small look class (Knife=1, Sword=2,
// ...) for ordinary weapons, or a custom sprite NUMBER for special ones — so a known
// small look uses the class-name sprite, an unknown (large) value the numbered sprite.
const char* weaponLookName(u16 look) {
    switch (look) {
        case 1:  return "\xb4\xdc\xb0\xcb";                  // 단검 dagger
        case 2:  return "\xb0\xcb";                          // 검 sword (1H)
        case 3:  return "\xbe\xe7\xbc\xd5\xb0\xcb";          // 양손검 two-handed sword
        case 4:  return "\xc3\xa2";                          // 창 spear (1H)
        case 5:  return "\xbe\xe7\xbc\xd5\xc3\xa2";          // 양손창 two-handed spear
        case 6:  return "\xb5\xb5\xb3\xa2";                  // 도끼 axe (1H)
        case 7:  return "\xbe\xe7\xbc\xd5\xb5\xb5\xb3\xa2";  // 양손도끼 two-handed axe
        case 8:  return "\xc5\xac\xb7\xb4";                  // 클럽 mace / club
        case 10: return "\xb7\xd4\xb5\xe5";                  // 롯드 rod / staff
        case 11: return "\xc8\xb0";                          // 활 bow
        case 12: return "\xb3\xca\xc5\xac";                  // 너클 knuckle
        case 13: return "\xbe\xc7\xb1\xe2";                  // 악기 instrument
        case 14: return "\xc3\xa4\xc2\xef";                  // 채찍 whip
        case 15: return "\xc3\xa5";                          // 책 book
        case 16: return "\xc4\xab\xc5\xb8\xb8\xa3_\xc4\xab\xc5\xb8\xb8\xa3";  // 카타르_카타르 katar (S.:
                 // the assassin katar sprite is the class name DOUBLED, e.g.
                 // 어세신_남_카타르_카타르 — a single 카타르 has no sprite, so the katar never drew)
        case 23: return "\xb7\xd4\xb5\xe5";                  // 롯드 two-handed rod (roBrowser TWOHANDROD)
        default: return nullptr;
    }
}

// Fallback suffix for two-handed weapons: the stock GRF ships NO 양손* sprite for most
// jobs — the two-handed sword/spear/axe reuse the ONE-HANDED sprite name (roBrowser
// WeaponTable maps TWOHANDSWORD->검, TWOHANDSPEAR->창, TWOHANDAXE->도끼). So try the 양손
// name first (a job may carry a dedicated 2H art), then this 1H name — else a two-handed
// weapon composed 기사_남_양손검, which doesn't exist, and drew nothing. (S.: двуручные не рисуются)
const char* weaponLookAlt(u16 look) {
    switch (look) {
        case 3: return "\xb0\xcb";          // 양손검 -> 검  (1H sword sprite)
        case 5: return "\xc3\xa2";          // 양손창 -> 창  (1H spear sprite)
        case 7: return "\xb5\xb5\xb3\xa2";  // 양손도끼 -> 도끼 (1H axe sprite)
        default: return nullptr;
    }
}

// Shield-look value -> sprite-name suffix (EUC-KR), mirroring roBrowser's ShieldTable.
// The server's LOOK_SHIELD carries a small shield VIEW id (1..4, the item_db "View"):
// 1 Guard, 2 Buckler, 3 Shield, 4 Mirror. All four sprite names verified present in
// data.grf. Unknown/no-shield -> nullptr (the shield part is then not loaded).
const char* shieldLookName(u16 look) {
    switch (look) {
        case 1: return "\xb0\xa1\xb5\xe5";                  // 가드 Guard
        case 2: return "\xb9\xf6\xc5\xac\xb7\xaf";          // 버클러 Buckler
        case 3: return "\xbd\xaf\xb5\xe5";                  // 쉴드 Shield
        case 4: return "\xb9\xcc\xb7\xaf\xbd\xaf\xb5\xe5";  // 미러쉴드 Mirror Shield
        default: return nullptr;
    }
}

// The server's ZC_SPRITE_CHANGE sends the equipped shield as the ITEM NAMEID (e.g. Guard = 2101),
// NOT the small view id — exactly like the weapon (which weaponViewFromValue maps). Map the shield
// nameid to its item_db "Look" view (1..4); a value already < 5 is a view (e.g. from char-data).
u16 shieldViewFromValue(u16 v) {
    if (v == 0) return 0;     // no shield
    if (v < 5) return v;      // already a view (1 Guard .. 4 Mirror) — e.g. the char-list field
    switch (v) {              // item nameid -> Look (verified in db/item_db.txt)
        case 2101: case 2102: return 1;            // Guard
        case 2103: case 2104: return 2;            // Buckler
        case 2105: case 2106: case 2110: return 3; // Shield / Holy Guard
        case 2107: case 2108: return 4;            // Mirror Shield
        case 2109: return 0;                       // Memory Book — no shield sprite
        default:   return 2;                       // unknown shield -> a generic Buckler sprite
    }
}

// Resolve a weapon "look" value from the server to a small weapon view class
// (1..30, see weaponLookName). eAthena's clif_get_weapon_view sends the equipped
// item's *nameid* whenever the item has no view_id alias — e.g. a Knife arrives as
// 1201 (its item id) rather than view class 1. Mirror roBrowser's DB.getWeaponViewID:
// values below WeaponType.MAX (31) are already a view class; larger values are item
// nameids mapped to a view class by their id range. Unknown/non-weapon ids -> 0.
u16 weaponViewFromValue(u16 v) {
    if (v == 0 || v < 31) return v;  // 0 = unarmed; 1..30 = already a view class
    if (v < 1100) return 0;
    // Gravity's irregular sub-ranges that sit inside other ranges.
    if (v >= 1116 && v <= 1118) return 3;   // two-handed sword
    if (v >= 1314 && v <= 1315) return 7;   // two-handed axe
    if (v >= 1410 && v <= 1412) return 5;   // two-handed spear
    if (v >= 1472 && v <= 1473) return 10;  // rod
    if (v == 1599) return 8;                // mace
    // Regular nameid ranges.
    if (v < 1150) return 2;   // sword (1H)
    if (v < 1200) return 3;   // two-handed sword
    if (v < 1250) return 1;   // dagger / short sword (Knife 1201 -> 1)
    if (v < 1300) return 16;  // katar
    if (v < 1350) return 6;   // axe (1H)
    if (v < 1400) return 7;   // two-handed axe
    if (v < 1450) return 4;   // spear (1H)
    if (v < 1500) return 5;   // two-handed spear
    if (v < 1550) return 8;   // mace
    if (v < 1600) return 15;  // book
    if (v < 1650) return 10;  // rod / staff
    if (v < 1700) return 0;
    if (v < 1750) return 11;  // bow
    if (v < 1800) return 0;
    if (v < 1850) return 12;  // knuckle
    if (v < 1900) return 0;
    if (v < 1950) return 13;  // instrument
    if (v < 2000) return 14;  // whip
    if (v < 2050) return 23;  // two-handed rod
    return 0;                 // guns / shuriken / etc.: no body-weapon suffix yet
}

// Some HD sprite frames were re-exported to WebP as OPAQUE RGB with a solid BLACK background instead
// of a transparent alpha channel (S. 2026-08-04: "все спрайты с чёрным фоном которые загружаются с
// webp"). WebPDecodeRGBA then gives alpha=255 everywhere, so the black box renders solid. Recover the
// transparency by flood-filling near-black pixels REACHABLE FROM THE BORDER to alpha 0: this clears the
// background but leaves the sprite's INTERIOR black (outlines, dark cloth) opaque, since those are
// enclosed by non-black sprite pixels the fill can't cross. No-op when the frame already carries real
// alpha (a border pixel with alpha 0 fails the opaque test) or when no black touches the edge. tol is
// generous vs (0,0,0) because WebP compression jitters the flat background a few levels off pure black.
void keyBlackBackground(std::vector<u8>& px, int w, int h, int tol = 16) {
    if (w <= 0 || h <= 0 || px.size() < static_cast<usize>(w) * h * 4) return;
    // Content moving to .webp-with-alpha: a frame that already has real transparency must not be
    // black-keyed (it would eat the sprite's own dark interior). Only flattened opaque webp/PNG-sprite
    // frames (no alpha==0 anywhere) need this. (S. 2026-08-09.)
    if (hasTransparentPixels(px)) return;
    auto isBg = [&](int x, int y) {
        const u8* p = &px[(static_cast<usize>(y) * w + x) * 4];
        return p[3] > 0 && p[0] <= tol && p[1] <= tol && p[2] <= tol;
    };
    std::vector<u8> seen(static_cast<usize>(w) * h, 0);
    std::vector<int> stack;
    auto push = [&](int x, int y) {
        const usize i = static_cast<usize>(y) * w + x;
        if (!seen[i] && isBg(x, y)) { seen[i] = 1; stack.push_back(static_cast<int>(i)); }
    };
    for (int x = 0; x < w; ++x) { push(x, 0); push(x, h - 1); }
    for (int y = 0; y < h; ++y) { push(0, y); push(w - 1, y); }
    while (!stack.empty()) {
        const int i = stack.back();
        stack.pop_back();
        const int x = i % w, y = i / w;
        px[static_cast<usize>(i) * 4 + 3] = 0;  // background texel -> transparent
        if (x > 0) push(x - 1, y);
        if (x < w - 1) push(x + 1, y);
        if (y > 0) push(x, y - 1);
        if (y < h - 1) push(x, y + 1);
    }
}

// Dilate opaque colour into transparent texels so bilinear filtering near the
// edges interpolates real colours instead of the (0,0,0,0) transparent ones —
// otherwise smoothed sprites get a dark halo. Alpha is left untouched (still the
// hard 0/255 cutout the shader keys on); only the RGB of transparent texels is
// filled from opaque neighbours, propagated a couple of pixels out.
void bleedEdges(std::vector<u8>& px, int w, int h) {
    if (w <= 0 || h <= 0 || px.size() < static_cast<usize>(w) * h * 4) return;
    auto hasColor = [&](const std::vector<u8>& s, int x, int y) {
        const u8* p = &s[(static_cast<usize>(y) * w + x) * 4];
        return p[3] != 0 || p[0] || p[1] || p[2];  // opaque, or already filled
    };
    for (int pass = 0; pass < 2; ++pass) {
        const std::vector<u8> src = px;  // read from a snapshot so a pass doesn't cascade
        bool any = false;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                u8* o = &px[(static_cast<usize>(y) * w + x) * 4];
                if (o[3] != 0 || (o[0] | o[1] | o[2])) continue;  // not an empty transparent texel
                int r = 0, g = 0, b = 0, n = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = x + dx, ny = y + dy;
                        if ((!dx && !dy) || nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                        if (!hasColor(src, nx, ny)) continue;
                        const u8* s = &src[(static_cast<usize>(ny) * w + nx) * 4];
                        r += s[0]; g += s[1]; b += s[2]; ++n;
                    }
                if (n > 0) {
                    o[0] = static_cast<u8>(r / n);
                    o[1] = static_cast<u8>(g / n);
                    o[2] = static_cast<u8>(b / n);  // alpha stays 0
                    any = true;
                }
            }
        }
        if (!any) break;
    }
}

// RO's transparent key for TRUECOLOR (RGBA) sprite frames is magenta (0xFF00FF) -- indexed frames
// use palette index 0, but some peco/mount composites carry raw magenta in truecolor frames that,
// left opaque, render as a PINK silhouette (S.: "розовый пеко магентой"). Zero near-magenta texels
// AND despill the antialiased rim: HD/resampled frames blend the magenta key into the sprite edge,
// leaving semi-magenta texels the hard key misses that read as a lilac-purple outline (S.: "опять
// сиренево-фиолетовое пеко"). Neutralise that magenta excess and fade the rim.
void keyMagentaRgba(std::vector<u8>& px) {
    for (usize p = 0; p + 3 < px.size(); p += 4) {
        const int r = px[p], g = px[p + 1], b = px[p + 2], a = px[p + 3];
        if (a == 0) continue;
        if (r >= 200 && g <= 60 && b >= 200) {         // hard key: solid magenta -> fully transparent
            px[p] = px[p + 1] = px[p + 2] = px[p + 3] = 0;
            continue;
        }
        // Despill: a magenta-TINTED texel has both r and b clearly above g and roughly balanced (a
        // magenta hue, not a legit red r>>b or blue b>>r). Pull r,b down to g (toward neutral) and drop
        // alpha by how magenta it was, so the rim fades instead of glowing purple. Guards keep legit
        // pinks/reds/blues on the sprite intact.
        const int mn = r < b ? r : b;
        const int spill = mn - g;
        const int dRB = r > b ? r - b : b - r;
        if (spill > 40 && dRB < 60) {
            px[p] = static_cast<u8>(r - spill < 0 ? 0 : r - spill);
            px[p + 2] = static_cast<u8>(b - spill < 0 ? 0 : b - spill);
            const int drop = spill > 160 ? 160 : spill;  // cap so semi-transparent pinks aren't nuked
            px[p + 3] = static_cast<u8>(a * (255 - drop) / 255);
        }
    }
}
} // namespace

void CharacterActor::setDyeGuide(const std::string& path) {
    std::lock_guard<std::mutex> lk(g_dyeGuideMx);
    g_dyeGuideSpr.clear();
    g_dyeGuide.reset();
    if (path.empty()) return;
    auto z = std::make_unique<ZipArchive>();
    const std::string human = "data/sprite/" + kHuman + "/";
    const std::string body = human + kBody + "/", head = human + kHead + "/";
    if (!z->open(path, [&](const std::string& n) {
            // every sprite: bodies/heads for the dyes, all of them for the alpha of opaque WebP frames (S. 21.12)
            return n.rfind("data/sprite/", 0) == 0 && n.size() > 4 && n.compare(n.size() - 4, 4, ".spr") == 0;
        })) {
        log::warn("dye: cannot open the 1k dye guide {} -- 2k bodies/heads show their default colours", path);
        return;
    }
    log::info("dye: 1k guide {} ({} sprites) -- dyes and the alpha of opaque frames on WebP sprites", path,
              z->entries().size());
    g_dyeGuide = std::move(z);
}

void CharacterActor::setContentSpriteScale(const std::string& q) {
    // "1k"/"" -> 1 (no downscale), "2k" -> 2, "4k" -> 4. Writes the anon-namespace g_contentSpriteScale
    // above (same TU); loadSprOrPngd renders synthetic WebP sprites at 1/K to hit the 1k base.
    g_contentSpriteScale = (q == "4k") ? 4.0f : (q == "2k") ? 2.0f : 1.0f;
}

std::vector<std::string> CharacterActor::playerPartPaths() {
    std::vector<std::string> out;
    const std::string base = "data/sprite/" + kHuman + "/";
    // Known job class ids (base + first + 2nd + trans); jobSpriteName collapses dupes, deduped below.
    static const u16 kJobs[] = {
        0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 14, 15, 16, 17, 18, 19, 20, 23, 24, 25,
        4008, 4009, 4010, 4011, 4012, 4013, 4014, 4015, 4016, 4017, 4018, 4019, 4020, 4021,
        4046, 4047, 4049};
    constexpr int kMaxDye = 30;  // dye-colour range to warm (missing ones no-op on read) (S.)
    const std::string pal = "data/palette/";
    for (const std::string& sx : {kMale, kFemale}) {
        for (u16 job : kJobs) {
            const std::string jn = jobSpriteName(job);
            const std::string b = base + kBody + "/" + sx + "/" + jn + "_" + sx;
            out.push_back(b + ".spr");
            out.push_back(b + ".act");
            // Clothes-dye palettes: data/palette/몸/<job>_<sex>_<color>.pal (S.: texture покрасок)
            for (int c = 1; c <= kMaxDye; ++c)
                out.push_back(pal + kBodyPal + "/" + jn + "_" + sx + "_" + std::to_string(c) + ".pal");
        }
        for (u16 h = 1; h <= 30; ++h) {  // hairstyle heads 1..30
            const std::string b = base + kHead + "/" + sx + "/" + std::to_string(h) + "_" + sx;
            out.push_back(b + ".spr");
            out.push_back(b + ".act");
            // Hair-dye palettes: data/palette/머리/머리<style>_<sex>_<color>.pal (S.: цвета причёсок)
            for (int c = 1; c <= kMaxDye; ++c)
                out.push_back(pal + kHairPal + "/" + kHairPal + std::to_string(h) + "_" + sx + "_" +
                              std::to_string(c) + ".pal");
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

bool CharacterActor::loadHeadgear(const Vfs& vfs, int part, u16 viewId, const std::string& sx) {
    spr_[part].reset();
    act_[part].reset();
    if (viewId == 0) return false;
    const char* nm = accessoryName(viewId);
    if (!nm) return false;
    const std::string acc = "\xbe\xc7\xbc\xbc\xbb\xe7\xb8\xae";  // 악세사리 (accessory)
    const std::string base = "data/sprite/" + acc + "/" + sx + "/" + sx + nm;
    auto accSpr = loadSprOrPngd(vfs, base);  // .spr, or synth from .png.d WebP frames (S.)
    auto a = vfs.read(base + ".act");
    if (accSpr && a) {
        spr_[part] = std::move(accSpr);
        act_[part] = mk(Action::parse(*a));
        if (spr_[part] && act_[part]) {
            // Every character part attaches to the body's neck anchor via offset = body.anchor -
            // own.anchor (composePart) -- exactly roBrowser (all of head + accessory1/2/3 use the
            // body anchor; only the body updates the reference). A headgear whose ACT frames carry
            // NO anchor point is treated as own.anchor = (0,0), so composePart now places its sprite
            // origin ON the neck anchor (not the feet) -- see composePart. Just note the missing-anchor
            // case (S.: "очки и маски были ниже чаров" / "усы уехали вниз") for diagnostics.
            bool hasAnchor = false;
            for (const auto& ac : act_[part]->actions()) {
                for (const auto& fr : ac.frames)
                    if (!fr.anchors.empty()) { hasAnchor = true; break; }
                if (hasAnchor) break;
            }
            if (!hasAnchor)
                log::info("CharacterActor: headgear '{}' (view {}) has no ACT anchor points -> "
                          "attaching its sprite origin to the body neck anchor (composePart)", base, viewId);
            loadPngOverrides(vfs, part, base);  // #109: loose PNG frame replacements
            return true;
        }
        spr_[part].reset();
        act_[part].reset();
    }
    return false;
}

namespace {
// Names a sprite load that took long enough to show as a hitch (S. 15.12 log: 20-90 ms spr loads with ~120 Vfs
// calls each): which sprite, how many Vfs calls found nothing, and how long the loose-folder probes took.
struct SlowSpriteLog {
    const std::string* label;
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    u32 n0 = prof::g_slots[prof::Vfs].n.load(), m0 = prof::g_slots[prof::VfsMiss].n.load();
    u64 l0 = prof::g_slots[prof::Loose].us.load();
    explicit SlowSpriteLog(const std::string* l) : label(l) {}
    ~SlowSpriteLog() {
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (ms < 20.0 || prof::g_background) return;
        log::info("slow sprite load {:.1f} ms: '{}' (vfs {} calls, {} found nothing, loose-folder probes {:.1f} ms)",
                  ms, *label, prof::g_slots[prof::Vfs].n.load() - n0, prof::g_slots[prof::VfsMiss].n.load() - m0,
                  (prof::g_slots[prof::Loose].us.load() - l0) / 1000.0);
    }
};
}  // namespace

std::recursive_mutex& CharacterActor::cacheMutex() {
    static std::recursive_mutex m;
    return m;
}

std::string CharacterActor::lookKey(u16 classId, u8 sex, u16 hair, u16 headBottom, u16 headMid, u16 headTop,
                                    bool riding, u16 weapon, u16 shield, u16 hairColor, u16 clothColor) {
    if (!g_charDye) hairColor = clothColor = 0;
    return "P" + std::to_string(classId) + "_" + std::to_string(sex) + "_" + std::to_string(hair) + "_" +
           std::to_string(headBottom) + "_" + std::to_string(headMid) + "_" + std::to_string(headTop) + "_" +
           std::to_string(riding ? 1 : 0) + "_" + std::to_string(weapon) + "_" + std::to_string(shield) + "_" +
           std::to_string(hairColor) + "_" + std::to_string(clothColor);
}

bool CharacterActor::lookCached(const std::string& key) {
    std::unique_lock<std::recursive_mutex> l(cacheMutex(), std::try_to_lock);
    return l.owns_lock() && s_metaCache.count(key) != 0;
}

bool CharacterActor::load(const Vfs& vfs, u16 classId, u8 sex, u16 hair, u16 headBottom,
                          u16 headMid, u16 headTop, bool riding, u16 weapon, u16 shield,
                          u16 hairColor, u16 clothColor) {
    std::lock_guard<std::recursive_mutex> cacheLock(cacheMutex());
    prof::Scope ps(prof::Sprite);
    SlowSpriteLog slow(&appearanceKey_);
    destroy();
    // Shared-cache identity: every param that changes a composed pixel (job/sex/hair/headgear/mount/
    // weapon/shield + the two dye colours). Two PCs with an identical look share frame textures.
    appearanceKey_ = lookKey(classId, sex, hair, headBottom, headMid, headTop, riding, weapon, shield, hairColor,
                             clothColor);
    if (!g_charDye) hairColor = clothColor = 0;  // Character Dye off: the sprites' own colours, no palette work
    isPlayer_ = true;  // composed PC body: attack uses motion 5 (ATTACK1)
    // uaRO.exe picks the body sprite (data/class_tab.txt) and the clothes-dye palette (data/reality_tab.txt)
    // by the class it renders: the server's class id, a base class + riding mapped to its peco id
    // (exeRenderClassId). Taken before the peco remap below.
    const u16 exeClassId = exeRenderClassId(classId, riding);
    // This server sends a MOUNTED 2nd/trans job as a SEPARATE peco class id (JOB_*2) instead of the
    // base class + OPTION_RIDING -- jobSpriteName doesn't know those ids, so the rider drew as a
    // NOVICE (S.: other Lord Knight 4014 / Paladin 4022, confirmed in the live log). Normalise the
    // peco class to its base id + force riding so the peco body + mounted-weapon path renders it.
    switch (classId) {
        case 13:   classId = 7;    riding = true; break;  // JOB_KNIGHT2      -> Knight on peco
        case 21:   classId = 14;   riding = true; break;  // JOB_CRUSADER2    -> Crusader on peco
        case 4014: classId = 4008; riding = true; break;  // JOB_LORD_KNIGHT2 -> Lord Knight on peco
        case 4022: classId = 4015; riding = true; break;  // JOB_PALADIN2     -> Paladin on peco
        default:   break;
    }
    riding_ = riding;  // remember the mount so renderWorld can speed up the peco's walk (S.)
    // Whole-appearance cache (S.: players + all headgear too): appearanceKey_ captures every
    // pixel-affecting param, so if this exact look was composed before, reuse its already-parsed AND
    // dyed parts instead of re-reading + re-palettising them. Correct by construction -- the key
    // includes both dye colours, so no palette can leak between different-looking players.
    if (auto mi = s_metaCache.find(appearanceKey_); mi != s_metaCache.end()) {
        for (int i = 0; i < kParts; ++i) {
            spr_[i] = s_sprCache[appearanceKey_ + "#p" + std::to_string(i)];
            act_[i] = s_actCache[appearanceKey_ + "#p" + std::to_string(i)];
        }
        armed_ = std::get<0>(mi->second) != 0;
        idleMotion_ = std::get<1>(mi->second);
        attackMotion_ = std::get<2>(mi->second);  // restore the per-weapon swing motion (dagger != sword)
        if (auto oi = s_ovrLookCache.find(appearanceKey_); oi != s_ovrLookCache.end()) pngOverride_ = oi->second;
        return ready();
    }
    const std::string sx = (sex != 0) ? kMale : kFemale;
    const char* peco = riding ? ridingBodyName(classId) : nullptr;
    // The body sprite uaRO.exe draws for the class (data/class_tab.txt): the same as the names below except
    // Summer -> 초보자, Baby Peco Knight -> 페코페코_기사, Baby Dancer -> 무희바지, Baby Peco Crusader ->
    // 구페코크루세이더. Classes past that table (3rd/4th jobs) or no table keep jobSpriteName/ridingBodyName.
    const std::string exeBody = exeClassRow(s_bodySprTable, exeClassId);
    const std::string job = !exeBody.empty() ? exeBody : peco ? std::string(peco) : jobSpriteName(classId);
    const std::string base = "data/sprite/" + kHuman + "/";
    // The server's hair value is an INDEX into a per-sex lookup table that gives the real head
    // sprite + palette number; only the low styles are remapped, higher ids pass through. Without
    // this the wrong head .spr loaded and the per-colour .pal path was wrong, so hairstyles AND
    // hair colour/dye looked broken (S.: "причёски/цвет волос не работают"; verified vs roBrowser
    // DBManager.getHeadPath/HairIndexTable). Rows: [0]=female (여), [1]=male (남).
    static const u16 kHairIdx[2][13] = {
        {2, 2, 4, 7, 1, 5, 3, 6, 12, 10, 9, 11, 8},
        {2, 2, 1, 7, 5, 4, 3, 6, 8, 9, 10, 12, 11},
    };
    const int hairRow = (sex != 0) ? 1 : 0;
    const u16 rawHair = (hair == 0) ? 1 : hair;
    const u16 h = (rawHair < 13) ? kHairIdx[hairRow][rawHair] : rawHair;  // remapped sprite/palette number
    const std::string bodyBase = base + kBody + "/" + sx + "/" + job + "_" + sx;

    auto bodySpr = loadSprOrPngd(vfs, bodyBase);  // .spr, or synth from .png.d WebP frames (S.)
    auto ba = vfs.read(bodyBase + ".act");
    if (bodySpr && ba) {
        spr_[0] = std::move(bodySpr);
        act_[0] = mk(Action::parse(*ba));
        // Clothes dye (#86): override the body palette with data/palette/몸/<name>_<sex>_<color>.pal.
        // <name> is the palette family uaRO.exe uses for the class (data/reality_tab.txt: Crusader ->
        // 기사, Assassin Cross -> 어세신, every peco rider -> 페코페코_기사, ...); the body sprite name
        // `job` only when the content has no such table. Colour 0 = default.
        if (clothColor != 0 && spr_[0]) {
            std::string palName = bodyPaletteName(s_bodyPalTable, exeClassId);
            if (palName.empty()) palName = job;
            const std::string palPath = bodyPalettePath(palName, sex != 0, clothColor);
            if (const auto* pal = cachedPal(vfs, palPath)) {  // #150 cache
                // The dye palettes were made for the uaRO bodies; sprite.zip's bodies are a re-indexed
                // copy. If this body has a remap (resource/BodyPalRemap.hpp), each index takes the dye
                // colour of the uaRO index it stands for, so the body shows uaRO.exe's colours.
                const u64 fp = sprPaletteFingerprint(spr_[0]->palette());
                if (spr_[0]->synthetic())  // WebP body (2k): the indices come from the 1k guide .spr
                    dyeWebpPart(*spr_[0], bodyBase, *pal, job, sex != 0);
                else if (const BodyPalRemap* rm = findBodyPalRemap(job, sex != 0, fp))
                    spr_[0]->setPalette(remapPalette(*pal, rm->map));
                else
                    spr_[0]->setPalette(*pal);
            } else {
                warnMissingDyePal("clothes", clothColor, palPath);  // log the gap (S.)
            }
        }
        loadPngOverrides(vfs, 0, bodyBase);  // #109: loose PNG frame replacements
        // Optional per-job .imf (data/imf/<job>_<sex>.imf): per-frame body layer priority + attach
        // offset. Parsed + cached here; the draw path reads imf_->at(layer,action,frame). readQuiet
        // because most jobs have no .imf (an absent one isn't a content fault). (S. asked for support.)
        imf_.reset();
        if (auto ib = vfs.readQuiet("data/imf/" + job + "_" + sx + ".imf"))
            if (auto parsed = Imf::parse(*ib))
                imf_ = std::make_shared<Imf>(std::move(*parsed));
    }
    // Head: try the requested hairstyle, falling back to style 1 if it is absent.
    for (u16 hh : {h, static_cast<u16>(1)}) {
        const std::string hb = base + kHead + "/" + sx + "/" + std::to_string(hh) + "_" + sx;
        auto headSpr = loadSprOrPngd(vfs, hb);  // .spr, or synth from .png.d WebP frames (S.)
        auto ha = vfs.read(hb + ".act");
        if (headSpr && ha) {
            spr_[1] = std::move(headSpr);
            act_[1] = mk(Action::parse(*ha));
            if (spr_[1] && act_[1]) {
                // Hair dye (#86): override the head sprite's palette with the per-colour .pal
                // (data/palette/머리/머리<style>_<sex>_<color>.pal) BEFORE any frame is uploaded, so
                // the hair shows the chosen colour. Colour 0 = default (keep the embedded palette).
                if (hairColor != 0) {
                    // CSession::NormalizeHead (rbl ActorResourcePaths.getHeadPalPath): hairstyle 0 takes its dye
                    // palette from the class' default head -- Novice/Super Novice 1, Swordman 2, Magician 3, Archer 4,
                    // Acolyte 5, Merchant 6, Thief 7, anyone else 1 (S. 16.12: yes)
                    u16 palHead = hh;
                    if (hair == 0 && hh == h) {
                        u16 nh = 1;
                        switch (classId) {
                            case 1: nh = 2; break;
                            case 2: nh = 3; break;
                            case 3: nh = 4; break;
                            case 4: nh = 5; break;
                            case 5: nh = 6; break;
                            case 6: nh = 7; break;
                            default: break;
                        }
                        palHead = kHairIdx[hairRow][nh];
                    }
                    const std::string palPath = "data/palette/" + kHairPal + "/" + kHairPal +
                                                std::to_string(palHead) + "_" + sx + "_" +
                                                std::to_string(hairColor) + ".pal";
                    if (const auto* pal = cachedPal(vfs, palPath)) {  // #150
                        if (spr_[1]->synthetic()) dyeWebpPart(*spr_[1], hb, *pal, "", sex != 0);  // WebP head (2k)
                        else spr_[1]->setPalette(*pal);
                    }
                    else warnMissingDyePal("hair", hairColor, palPath);                        // log the gap (S.)
                }
                loadPngOverrides(vfs, 1, hb);  // #109: loose PNG frame replacements
                break;
            }
        }
    }

    if (!ready()) {
        log::warn("CharacterActor: body sprite not found (class {}, sex {}) — slot shows text",
                  classId, sex);
        return false;
    }
    // Headgear: bottom / mid / top accessory slots (parts 2..4).
    loadHeadgear(vfs, 2, headBottom, sx);
    loadHeadgear(vfs, 3, headMid, sx);
    loadHeadgear(vfs, 4, headTop, sx);
    // Weapon (part 5): the equipped right-hand sprite at <wjob>/<wjob>_<sex>_<suffix>.
    // Mirrors roBrowser's getWeaponPath/getWeaponViewID exactly: the look value is
    // resolved to a weapon view class (weaponViewFromValue — the server may send the item
    // nameid, e.g. Knife as 1201, not the view class) and mapped to the class-name suffix
    // (단검/검/창/...). The weapon lives under the PLAIN job folder even when riding a peco
    // (roBrowser uses WeaponJobTable[job], the non-mounted name), so use jobSpriteName(),
    // NOT the peco `job`. Two attempts like roBrowser: the view-class sprite, then the raw
    // value as a numbered sprite (some special weapons ship a custom numbered .spr).
    if (weapon != 0) {
        const std::string wjob = jobSpriteName(classId);
        const u16 view = weaponViewFromValue(weapon);
        const char* cls = weaponLookName(view);
        // Ordered suffix attempts: the view-class sprite, the 1H fallback for two-handed
        // weapons (양손* is absent in the stock GRF), then the raw numeric value (some special
        // weapons ship a custom numbered .spr). First existing .spr/.act wins.
        std::vector<std::string> sufs;
        if (cls) sufs.push_back(cls);
        else     sufs.push_back(std::to_string(view));
        if (const char* alt = weaponLookAlt(view)) sufs.push_back(alt);
        sufs.push_back(std::to_string(weapon));
        // While RIDING, the weapon has its OWN sprite under the peco body's folder (e.g.
        // data/sprite/인간족/페코페코_기사/페코페코_기사_<sex>_창), drawn for the mounted pose. The
        // plain-job weapon is authored for the standing hand and lands in the wrong place on a
        // peco (S.: "нету копья на маунте"). Verified in the live GRF: the knight and crusader
        // peco folders carry the full mounted weapon set. Try the peco folder first when riding,
        // then fall back to the plain job folder — covers the standing case and the riding classes
        // whose GRF ships no dedicated mounted weapon (e.g. lord knight / paladin).
        // The mounted WEAPON folder is WeaponJobTable[mount job] = the REGULAR peco class folder,
        // NOT the 2nd-job body folder (lord knight's body 로드페코 ships no weapons; its spear is in
        // the knight's 페코페코_기사 — verified in the GRF). So resolve the weapon peco folder via
        // weaponRidingName, distinct from the body's ridingBodyName.
        const char* wpeco = riding ? weaponRidingName(classId) : nullptr;
        std::vector<std::string> wpres;
        if (wpeco)
            wpres.push_back(base + std::string(wpeco) + "/" + std::string(wpeco) + "_" + sx + "_");
        wpres.push_back(base + wjob + "/" + wjob + "_" + sx + "_");
        if (std::string wbase = weaponBaseJob(classId); !wbase.empty())  // transcended -> base job's folder
            wpres.push_back(base + wbase + "/" + wbase + "_" + sx + "_");
        std::shared_ptr<Sprite> wSpr;
        std::optional<std::vector<u8>> wa;
        std::string wb;
        for (const std::string& wpre : wpres) {
            for (const std::string& suf : sufs) {
                wb = wpre + suf;
                wa = vfs.read(wb + ".act");
                if (!wa) continue;
                // Reject a weapon sprite that ships ONLY the ~5 basic poses (idle/walk/sit/pickup/ready,
                // 40 actions) and NO attack motion -- some GRF 2H arts are like this (e.g. 양손창, verified
                // wpnActs=40 in S.'s log), so the swing drew nothing. Fall through to the next candidate:
                // the 1H fallback name (창) carries the full 104-action set with the attack frames.
                // (S.: копьё Lance/Javelin не рисуется при атаке.)
                if (auto chk = mk(Action::parse(*wa)); chk && chk->actions().size() <= 40) {
                    wa.reset();
                    continue;
                }
                wSpr = loadSprOrPngd(vfs, wb);  // .spr, or synth from .png.d WebP frames (S.)
                if (!wSpr) { wa.reset(); continue; }
                break;
            }
            if (wSpr && wa) break;
        }
        if (wSpr && wa) {
            spr_[5] = std::move(wSpr);
            act_[5] = mk(Action::parse(*wa));
            if (!(spr_[5] && act_[5])) {
                spr_[5].reset();
                act_[5].reset();
            } else {
                loadPngOverrides(vfs, 5, wb);  // #109: per-frame hi-res PNG override for the weapon (S.)
                // Weapon-trail overlay: RO ships a paired "<weapon>_검광" sprite (검광 = blade gleam) that
                // holds the swing-arc frames the original client draws OVER the weapon during the attack
                // motion — the real "кадры со следом оружия" S. asked for (never an invented particle).
                // Load it into slot 7; it self-gates (idle/walk frames are empty, so it shows only on the
                // swing, between the first and last attack frame). buildQuads composes it after the weapon.
                {
                    static const char* kTrailSuffix = "_\xb0\xcb\xb1\xa4";  // _검광 (cp949)
                    const std::string tb = wb + kTrailSuffix;
                    auto trailSpr = loadSprOrPngd(vfs, tb);  // .spr, or synth from .png.d WebP (S.)
                    auto ta = vfs.read(tb + ".act");
                    if (trailSpr && ta) {
                        spr_[7] = std::move(trailSpr);
                        act_[7] = mk(Action::parse(*ta));
                        if (!(spr_[7] && act_[7])) { spr_[7].reset(); act_[7].reset(); }
                        else loadPngOverrides(vfs, 7, tb);
                    }
                }
                // The equipped-weapon sprite carries frames only in ONE attack variant
                // (motion 5/10/11) and the READYFIGHT pose (motion 4); idle/walk are empty
                // (sprIndex -1). roBrowser drives the weapon by the SAME action as the body,
                // so a standing PC is in the normal IDLE pose (the weapon just isn't drawn at
                // rest on this data) and only the swing shows the weapon — it must NOT stand
                // in the combat-ready stance. So keep idleMotion_ = 0 (idle) and detect only
                // the attack motion: the first of ATTACK1/2/3 whose frames carry the weapon.
                armed_ = true;
                auto motionHasWeapon = [&](int m) {
                    const int a = m * 8;  // direction 0 of that motion
                    if (a >= static_cast<int>(act_[5]->actions().size())) return false;
                    for (const auto& fr : act_[5]->actions()[a].frames)
                        for (const ActLayer& L : fr.layers)
                            if (L.sprIndex >= 0) return true;
                    return false;
                };
                idleMotion_ = 0;  // stand in the normal idle stance, not READYFIGHT
                attackMotion_ = -1;
                for (int m : {5, 10, 11})
                    if (motionHasWeapon(m)) {
                        attackMotion_ = m;
                        break;
                    }
                // Fallback: some weapons (certain dagger arts) carry the swing frames in an attack
                // motion outside the usual {5,10,11}. Scan every action that isn't a known non-attack
                // pose (0 idle,1 walk,2 sit,3 pickup,4 ready,6 hurt,8 dead) for weapon frames so the
                // weapon still draws on the swing instead of vanishing (S.: "cutter не видно при атаке").
                if (attackMotion_ < 0) {
                    const int nMotion = static_cast<int>(act_[5]->actions().size()) / 8;
                    for (int m = 0; m < nMotion; ++m) {
                        if (m == 0 || m == 1 || m == 2 || m == 3 || m == 4 || m == 6 || m == 8) continue;
                        if (motionHasWeapon(m)) { attackMotion_ = m; break; }
                    }
                }
                if (attackMotion_ < 0) attackMotion_ = 5;  // give up -> default swing
                // Diagnostic (S.: sword floats above the hand on a peco during combat). Does the loaded
                // weapon's ATTACK frame carry its own anchor? If yes, the OLD code offset it by ba-pa and
                // lifted it; the fix draws weapon/shield at the origin regardless. Logs which sprite loaded
                // (riding folder vs standing fallback) + anchor presence so we can see the real cause.
                bool atkAnchor = false;
                if (attackMotion_ >= 0) {
                    const int aa = attackMotion_ * 8;  // dir 0 of the attack motion
                    if (aa < static_cast<int>(act_[5]->actions().size()))
                        for (const auto& fr : act_[5]->actions()[aa].frames)
                            if (!fr.anchors.empty()) { atkAnchor = true; break; }
                }
                // Also log the BODY vs WEAPON action counts: if the peco body has FEWER actions than the
                // attack motion needs (attackMotion*8+dir), buildQuads CLAMPS the body to its last action
                // while the weapon (composePart) uses MODULO -> body + weapon play different frames ->
                // sword detaches on the diagonal attack (S.). bodyActs < (attackMotion+1)*8 pins this.
                const int bodyActs = act_[0] ? static_cast<int>(act_[0]->actions().size()) : 0;
                const int wpnActs = static_cast<int>(act_[5]->actions().size());
                log::info("CharacterActor: weapon '{}' attackMotion={} atkFrameAnchor={} riding={} "
                          "bodyActs={} wpnActs={} needAction>={}",
                          wb, attackMotion_, atkAnchor ? 1 : 0, riding_ ? 1 : 0, bodyActs, wpnActs,
                          attackMotion_ * 8);
            }
        }
    }
    // Shield (part 6): the equipped left-hand sprite. roBrowser DB.getShieldPath builds it
    // under the dedicated 방패 (shield) folder — NOT the 인간족 body folder — as
    // data/sprite/방패/<wjob>/<wjob>_<sex>_<shieldname>, where wjob is the SAME job-sprite
    // name the weapon uses (the plain job, jobSpriteName — not the peco/riding name) and
    // sex the same male/female suffix. shieldname comes from ShieldTable keyed by the
    // server's small shield VIEW id (1 Guard..4 Mirror, via shieldLookName). Loaded into
    // part 6 and composed at the body origin like the weapon (is_main), so it rides the
    // body frame; buildQuads draws it behind or in front of the body by facing.
    if (const u16 sview = shieldViewFromValue(shield)) {  // nameid (2101) or view (1) -> view
        if (const char* sname = shieldLookName(sview)) {
            // Like the weapon: a transcended 2nd job ships no shield sprites of its own and reuses
            // the BASE job's folder (S.: "на креаторе guard не виден" — Creator -> Alchemist). Try the
            // job's own 방패 folder first, then weaponBaseJob's.
            std::vector<std::string> sjobs;
            sjobs.push_back(jobSpriteName(classId));
            if (std::string sbase = weaponBaseJob(classId); !sbase.empty()) sjobs.push_back(sbase);
            std::shared_ptr<Sprite> shSpr;
            std::optional<std::vector<u8>> sa;
            std::string shbase;
            for (const std::string& sjob : sjobs) {
                shbase = "data/sprite/" + kShield + "/" + sjob + "/" + sjob + "_" + sx + "_" + sname;
                sa = vfs.read(shbase + ".act");
                if (!sa) continue;
                shSpr = loadSprOrPngd(vfs, shbase);  // .spr, or synth from .png.d WebP frames (S.)
                if (shSpr) break;
                sa.reset();
            }
            if (shSpr && sa) {
                spr_[6] = std::move(shSpr);
                act_[6] = mk(Action::parse(*sa));
                if (!(spr_[6] && act_[6])) {
                    spr_[6].reset();
                    act_[6].reset();
                } else {
                    loadPngOverrides(vfs, 6, shbase);  // #109: per-frame hi-res PNG override for the shield (S.)
                }
            }
        }
    }
    log::debug("CharacterActor: class {} hair {} loaded (head {}, gear {}/{}/{})", classId, hair,
               spr_[1] ? "ok" : "missing", headBottom, headMid, headTop);
    // Cache this composed look so the next identical player reuses the parsed+dyed parts. A look with
    // loose PNG/WebP frame overrides (#109) is cached too: the overrides are shared raw bytes now.
    for (int i = 0; i < kParts; ++i) {
        s_sprCache[appearanceKey_ + "#p" + std::to_string(i)] = spr_[i];
        s_actCache[appearanceKey_ + "#p" + std::to_string(i)] = act_[i];
    }
    s_metaCache[appearanceKey_] = {armed_ ? 1 : 0, idleMotion_, attackMotion_};
    if (!pngOverride_.empty()) s_ovrLookCache[appearanceKey_] = pngOverride_;
    return true;
}

std::string CharacterActor::probeSpriteFiles(const Vfs& vfs, const std::string& name) {
    struct Dir { const char* label; std::string path; };
    const Dir dirs[] = {{"npc", "data/sprite/npc/"},
                        {"monster", "data/sprite/\xb8\xf3\xbd\xba\xc5\xcd/"},  // 몬스터
                        {"item", "data/sprite/\xbe\xc6\xc0\xcc\xc5\xdb/"},     // 아이템
                        {"effect", "data/sprite/\xc0\xcc\xc6\xd1\xc6\xae/"},   // 이팩트
                        {"root", "data/sprite/"}};
    const auto has = [&](const std::string& p) { return vfs.exists(p); };
    std::string out;
    for (const Dir& d : dirs) {
        const std::string b = d.path + name;
        const bool spr = has(b + ".spr"), act = has(b + ".act");
        const bool idx0 = has(b + ".png.d/0.webp") || has(b + ".png.d/0.png");
        const bool tc0 = has(b + ".png.d/t0.webp") || has(b + ".png.d/t0.png");
        if (!spr && !act && !idx0 && !tc0) continue;
        out += std::string(out.empty() ? "" : "; ") + d.label + ": spr=" + (spr ? "yes" : "no") +
               " act=" + (act ? "yes" : "no") + " png.d[0]=" + (idx0 ? "yes" : "no") +
               " png.d[t0]=" + (tc0 ? "yes" : "no");
    }
    return out.empty() ? "no .spr/.act/.png.d in any sprite folder (missing from the content packs)" : out;
}

bool CharacterActor::loadActor(const Vfs& vfs, const std::string& nameIn, int classId,
                               const std::string& actNameIn) {
    std::lock_guard<std::recursive_mutex> cacheLock(cacheMutex());
    prof::Scope ps(prof::Sprite);
    SlowSpriteLog slow(&nameIn);
    destroy();
    // Old mercenaries 6017-6046 are named "<sex>\\<job>" (jobname: "여\\활용병", "남\\창용병"): like a player
    // body they live in data/sprite/인간족/몸통/<sex>/<job>_<sex> (S. 08.12 log: archer mercenary 6017 "failed to
    // load" because "여\\활용병" was searched as one file name in the mob folders).
    std::string name = nameIn;
    bool humanBody = false;
    if (classId >= 6017 && classId <= 6046) {
        const auto bs = nameIn.find('\\');
        if (bs != std::string::npos && bs > 0) {
            const std::string sex = nameIn.substr(0, bs);
            name = sex + "/" + nameIn.substr(bs + 1) + "_" + sex;
            humanBody = true;
        }
    }
    // Shared-cache identity for a single sprite: its name + folder-selecting classId + optional act
    // name fully determine the pixels, so all same-class mobs (a crowd of porings) share one upload.
    appearanceKey_ = "M:" + name + ":" + std::to_string(classId) + ":" + actNameIn;
    isPlayer_ = false;  // single mob/NPC sprite: attack uses motion 2
    // Almost every asset shares one base name for .spr and .act. A few GRF sprites split
    // them: the falcon ships as ht_falcon.spr + h_falcon.act (mismatched prefix in this
    // GRF — verified via grfinfo), so callers may pass a distinct actName. The .spr never
    // loaded before because the loader looked for ht_falcon.act, which does not exist, so
    // the bird never rendered. Empty actName => act shares the spr name (the common case).
    const std::string& actName = actNameIn.empty() ? name : actNameIn;
    // PNG sprite (#109): data/pngsprite/<name>/manifest.cfg beats every .spr/.act — brand-new
    // content authored as loose PNG frames (docs/png-sprites.md). The parser synthesizes the
    // same Sprite+Action objects, so composition/playback below is unchanged.
    {
        const std::string pngDir = "data/pngsprite/" + name + "/";
        if (auto mf = vfs.read(pngDir + "manifest.cfg")) {
            std::string err;
            auto res = parsePngSprite(std::string(mf->begin(), mf->end()),
                                      [&](const std::string& f) { return vfs.read(pngDir + f); },
                                      &err);
            if (res) {
                spr_[0] = std::make_shared<Sprite>(std::move(res->sprite));
                act_[0] = std::make_shared<Action>(std::move(res->action));
                if (ready()) {
                    log::info("CharacterActor: PNG sprite '{}' loaded (scale {})", name, res->scale);
                    return true;
                }
                spr_[0].reset();
                act_[0].reset();
                err = "no drawable frames";
            }
            log::warn("CharacterActor: PNG sprite '{}' rejected: {}", name, err);
        }
    }
    const std::string mon = "\xb8\xf3\xbd\xba\xc5\xcd";   // 몬스터 (monster sprite folder)
    const std::string item = "\xbe\xc6\xc0\xcc\xc5\xdb";  // 아이템 (item/effect folder, e.g. al_warp)
    const std::string eff = "\xc0\xcc\xc6\xd1\xc6\xae";   // 이펙트 (effect sprites, e.g. torch_01)
    const std::string npcD = "data/sprite/npc/";
    const std::string monD = "data/sprite/" + mon + "/";
    const std::string itemD = "data/sprite/" + item + "/";
    const std::string effD = "data/sprite/" + eff + "/";
    const std::string rootD = "data/sprite/";
    const std::string homunD = "data/sprite/homun/";
    // Folder priority per roBrowser DB.getBodyPath: a MONSTER (1000-3999) is the 몬스터
    // folder (npc/ has stale placeholder copies, e.g. npc/drainliar = blue familiar — so
    // it must come LAST for mobs). An NPC (46-999) is npc/. A HOMUNCULUS or MERCENARY
    // (id >= 6000, roBrowser DBManager.js:210) is data/sprite/homun/: both the homunculi
    // (lif/amistr/filir/vanilmirth + their evolved/S forms) AND the mercenaries (mer_eira,
    // mer_bayeri, ...) live in that single folder, which the loader never searched — so
    // every homunculus and mercenary fell through to the novice body. Verified against the
    // live server GRF (21 such sprites present under data/sprite/homun/). Effects/cursor
    // (classId < 0) keep the legacy order.
    std::vector<std::string> dirs;
    if (humanBody)
        dirs = {"data/sprite/\xc0\xce\xb0\xa3\xc1\xb7/\xb8\xf6\xc5\xeb/"};  // 인간족/몸통/
    else if (classId >= 6000)
        dirs = {homunD, monD, npcD, itemD, effD, rootD};  // homunculus / mercenary: homun first
    else if (classId >= 1000 && classId < 4000)
        dirs = {monD, npcD, itemD, effD, rootD};   // monster: 몬스터 first
    else
        dirs = {npcD, monD, itemD, effD, rootD};   // npc / effect / cursor: npc first
    // The portal mutates its Sprite (ARGB R/B swap) so it can NOT be shared; everything else is a plain
    // parsed mob/NPC sprite -> share it across identical actors via the process-wide cache (RAM).
    // (the portal's swap is the same for every portal, so its swapped copy is shared too: the background loader
    // fills the cache and the game thread takes it from there, S. 17.12)
    const bool shareable = true;
    for (const std::string& dir : dirs) {
        const std::string sprKey = dir + name, actKey = dir + actName;
        // 이펙트/ effect sprites (fireball/waterball/particle/sight/soule/torch...) use MAGENTA as their
        // transparent background, sometimes at a non-zero palette index that indexedToRgba leaves opaque
        // -> a pink box under the additive effect (S.: "вижу магенту в фоне на спрайтовых эффектах").
        // Flag effect-folder loads so frameTex keys magenta on their indexed frames too (char bodies,
        // whose legit art may be pink, are NOT flagged and keep the index-0-only transparency).
        effectFolderSprite_ = (dir == effD);
        if (shareable) {  // reuse an already-parsed copy if this exact asset path was loaded before
            auto si = s_sprCache.find(sprKey);
            auto ai = s_actCache.find(actKey);
            if (si != s_sprCache.end() && si->second && ai != s_actCache.end() && ai->second) {
                spr_[0] = si->second;
                act_[0] = ai->second;
                if (humanBody && act_[0]->actions().size() >= 104) isPlayer_ = true;  // see below
                loadPngOverrides(vfs, 0, dir + name);  // per-actor PNG overrides stay private
                return true;
            }
        }
        auto aSpr = loadSprOrPngd(vfs, dir + name);  // .spr, or synth from .png.d WebP frames (S.)
        auto a = vfs.read(dir + actName + ".act");
        if (aSpr && a) {
            spr_[0] = std::move(aSpr);
            // The warp portal (npc/portal) stores its truecolor frames as ARGB, not the usual
            // ABGR, so the standard decode renders the blue ripple RED (S.; proven by rendering the
            // frames both ways). Swap R/B for it only -- the brazier flame (torch_01) IS ABGR and
            // must stay orange, so this can't be a global decode change.
            if (spr_[0] && name == "portal") {
                spr_[0]->swapTruecolorRedBlue();
                spr_[0]->dropIndexedFrames();  // keep only the blue ripple, drop the stone-ring base
            }
            act_[0] = mk(Action::parse(*a));
            // A mercenary body with the player action layout (13 motions x 8 directions) plays the player
            // motions (attack 5, sit 2), not the mob ones, or its attack would show the sit pose.
            if (humanBody && act_[0] && act_[0]->actions().size() >= 104) isPlayer_ = true;
            if (ready()) {
                if (shareable) {  // cache the parsed pair for the next identical actor
                    s_sprCache[sprKey] = spr_[0];
                    s_actCache[actKey] = act_[0];
                }
                loadPngOverrides(vfs, 0, dir + name);  // #109: loose PNG frame replacements
                return true;  // single sprite, no head composition
            }
            spr_[0].reset();
            act_[0].reset();
        }
    }
    return false;
}

void CharacterActor::destroy() {
    // Frame textures live in the process-wide shared cache (s_frameTex/s_nrmTex), NOT per-actor, so an
    // actor's teardown must NOT free them -- other actors with the same appearanceKey_ still use them.
    // They're released once via clearSharedCache() at shutdown (see below).
    pending_.reset();  // a background load on its way is not wanted any more
    pngOverride_.clear();
    contentBottomCache_.clear();  // peco content-bottom depends on part-0 pixels, which reload here
    held_ = {};
    aheadAction_ = aheadFrame_ = -1;
    prev_.reset();
    for (int i = 0; i < kParts; ++i) {
        spr_[i].reset();
        act_[i].reset();
    }
    armed_ = false;
    idleMotion_ = 0;
    attackMotion_ = 5;
}

// Probe "<base>.png.d/<i>.png" for every indexed frame (#109 level 1). A found PNG replaces the
// frame's pixels at TEXTURE level only: the quad keeps the .spr logical size (composeFrame reads
// SprFrame dims), the texture just gets denser — same trick as the hi-res map textures (#108).
namespace {
// Raw override bytes per "<base>.png.d/" dir (frame index -> bytes; a dir without overrides maps to an
// empty set), so the next actor with the same part skips the ~2 archive probes per frame. Cleared with
// the sprite caches.
using OverrideSet = std::unordered_map<int, std::shared_ptr<const std::vector<u8>>>;
std::unordered_map<std::string, std::shared_ptr<const OverrideSet>> s_ovrDirCache;
}  // namespace

void CharacterActor::loadPngOverrides(const Vfs& vfs, int part, const std::string& base) {
    if (part < 0 || part >= kParts || !spr_[part]) return;
    const std::string dir = base + ".png.d/";
    auto it = s_ovrDirCache.find(dir);
    if (it == s_ovrDirCache.end()) {
        auto set = std::make_shared<OverrideSet>();
        const auto& frames = spr_[part]->indexedFrames();
        for (usize i = 0; i < frames.size(); ++i) {
            // Optional #109 override -> quiet. Accept either <i>.png or <i>.webp (S.: converted-to-WebP
            // frames). decodeImage sniffs the actual format by magic bytes, so the extension is only used
            // to LOCATE the file; a .png that in fact holds WebP bytes also decodes.
            auto bytes = vfs.readQuiet(dir + std::to_string(i) + ".png");
            if (!bytes) bytes = vfs.readQuiet(dir + std::to_string(i) + ".webp");
            if (bytes) (*set)[static_cast<int>(i)] = std::make_shared<const std::vector<u8>>(std::move(*bytes));
        }
        if (!set->empty()) log::info("CharacterActor: {} PNG frame override(s) from {}", set->size(), dir);
        it = s_ovrDirCache.emplace(dir, std::move(set)).first;
    }
    for (const auto& [i, bytes] : *it->second) pngOverride_[part * 100000 + i] = bytes;
}

// The decoded override of one frame (#109), or an invalid Image (none / undecodable).
static Image decodeOverride(const std::vector<u8>* bytes, int key) {
    if (!bytes) return {};
    auto img = decodeImage(*bytes);
    if (!img || !img->valid()) {
        log::warn("CharacterActor: bad PNG/WebP frame override (part {}, frame {})", key / 100000, key % 100000);
        return {};
    }
    return std::move(*img);
}

// Process-wide shared frame-texture caches (S.): keyed by appearanceKey_ + local frame key, so N
// identical actors share ONE upload instead of N. Texture has no destructor, so these static maps
// don't free handles at program exit (bgfx::shutdown sweeps them); clearSharedCache() releases them
// cleanly at teardown. unordered_map keeps element references stable across rehash, so returning a
// Texture& into these is safe for the render path.
namespace {
struct CachedTex {
    Texture tex;
    u64 lastUse = 0;  // s_texFrame when it was last drawn (LRU, see beginFrame)
    double lastSec = 0.0;  // s_nowSec then: its age next to the free map textures (warm cache, S. 17.12)
    bool up = false;       // the lazy neural x2 is in (a late xBR result must not replace it)
};
std::unordered_map<std::string, CachedTex> s_frameTex;
std::unordered_map<std::string, CachedTex> s_nrmTex;
u64 s_cacheBytes = 0;  // GPU bytes of both (summed in beginFrame)
// Frame clock of the cache (bumped by beginFrame), and the uploads the GPU refused with the frame of
// their next attempt: the refused frame used to be decoded, keyed and edge-bled again every frame.
u64 s_texFrame = 0;
double s_nowSec = 0.0;  // steady seconds at the last beginFrame
std::unordered_map<std::string, u64> s_texRetryAt;
constexpr u64 kTexRetryFrames = 30;   // ~1 s at the 30 fps cap
constexpr u64 kTexMinIdleFrames = 90; // never release a frame drawn in the last ~3 s
}  // namespace

static void xbrUpscaleFrame(std::vector<u8>& rgba, int& w, int& h);

namespace {
// xBR off the game thread (S. 2026-11-30 hitch log: xBR was ~95% of the in-game freezes, 3-8 ms per
// sprite frame, 30-48 frames when a crowd appears). frameTex uploads the plain frame at once and queues
// the upscale here; beginFrame swaps the finished 4x textures in a few per frame. A result whose cache
// entry is gone by then (evicted / map change) is dropped; clearSharedCache drops everything in flight.
struct XbrTask {
    std::string key;
    std::vector<u8> rgba;
    int w = 0, h = 0;
};
class XbrPool {
public:
    ~XbrPool() {
        {
            std::lock_guard<std::mutex> l(m_);
            stop_ = true;
        }
        cv_.notify_all();
        for (auto& t : threads_)
            if (t.joinable()) t.join();
    }
    void push(XbrTask t) {
        if (threads_.empty()) {  // started on first use, so a session with xBR off never spawns them
            const unsigned n = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u);
            for (unsigned i = 0; i < n; ++i) threads_.emplace_back([this] { run(); });
        }
        {
            std::lock_guard<std::mutex> l(m_);
            jobs_.push_back(std::move(t));
        }
        cv_.notify_one();
    }
    void takeDone(std::deque<XbrTask>& into) {
        std::lock_guard<std::mutex> l(m_);
        for (auto& t : done_) into.push_back(std::move(t));
        done_.clear();
    }
    void clear() {
        std::lock_guard<std::mutex> l(m_);
        jobs_.clear();
        done_.clear();
        ++gen_;
    }

private:
    void run() {
        for (;;) {
            XbrTask t;
            u64 gen = 0;
            {
                std::unique_lock<std::mutex> l(m_);
                cv_.wait(l, [this] { return stop_ || !jobs_.empty(); });
                if (stop_) return;
                t = std::move(jobs_.front());
                jobs_.pop_front();
                gen = gen_;
            }
            xbrUpscaleFrame(t.rgba, t.w, t.h);
            std::lock_guard<std::mutex> l(m_);
            if (!stop_ && gen == gen_) done_.push_back(std::move(t));
        }
    }
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<XbrTask> jobs_;
    std::vector<XbrTask> done_;
    std::vector<std::thread> threads_;
    bool stop_ = false;
    u64 gen_ = 0;
};
XbrPool s_xbrPool;
std::deque<XbrTask> s_xbrReady;  // finished upscales waiting for their upload (game thread only)
constexpr int kXbrUploadsPerFrame = 6;
constexpr usize kUpUploadsPerFrame = 6;  // lazy x2 results swapped in per frame

// Lazy neural x2 (S. 20.12): queue a frame just uploaded. Keyed by its pixels, so a dyed frame is its own image and
// the same frame in another actor's appearance comes back from the upscale cache at once.
// Made on any thread (it hashes and copies the pixels), pushed by the game thread once the plain frame is in the cache.
std::optional<upscale::Job> spriteUpscaleJob(const std::string& skey, const std::vector<u8>& rgba, int w, int h, int prio) {
    if (!g_upscaleSprites || w <= 0 || h <= 0 || !upscale::Service::get().enabled()) return std::nullopt;
    upscale::Job j;
    j.group = upscale::kSprites;
    j.tag = skey;
    const u8 bcf = (w % 2) == 0 && (h % 2) == 0 ? upscale::g_upFmt.load() : u8(0);  // x2 / x4: whole 4x4 blocks
    const bool bc7 = bcf != 0;  // BC7, or BC3 on a GPU without it
    j.key = texcache::keyOf('S', rgba.data(), rgba.size(),
                            (u64(w) << 32) ^ (u64(h) << 16) ^ upscale::modelKey() ^ (u64(bcf) << 60));
    if (bc7)
        j.finish = [bcf](texcache::Entry& e) {  // kept and uploaded as BC7 / BC3 (S. 20.12 «Б»), on the upscale thread
            if (e.rgba.empty() || (e.w % 4) != 0 || (e.h % 4) != 0) return;
            e.chain = bc::encodeChain(e.rgba, e.w, e.h, static_cast<bc::Format>(bcf));
            e.fmt = bcf;
            e.rgba.clear();
        };
    if (g_normalsFactor > 0.001f)  // the volume of the enlarged frame, kept beside it (S. 25.12)
        j.relief = [bcf](const texcache::Entry& e) { return spriteReliefOf(e, bcf); };
    j.rgba = rgba;
    j.w = w;
    j.h = h;
    j.prio = prio;  // whose sprite (upscale::g_spritePrio, GameScene sets it around each actor drawn)
    j.src = upscale::sourceId("spr:" + skey);  // this frame of this appearance: a new sprite file expires the old x2
    return j;
}

}  // namespace

// One sprite frame to prepare. Everything it needs is held here, so any thread does it.
struct FrameSrc {
    std::shared_ptr<const Sprite> spr;
    std::shared_ptr<const std::vector<u8>> ovr;  // the PNG / WebP override of an indexed frame (#109)
    int key = 0;                                 // part * 100000 + frame
    bool indexed = false, effectFolder = false;
};

namespace {
struct FramePixels {
    std::vector<u8> rgba;
    int w = 0, h = 0;
    Image nrm;
};

FramePixels prepareFrame(const FrameSrc& src, bool wantTex, bool wantNrm) {
    FramePixels out;
    Image raw;
    bool override = false;
    // PNG frame override (#109): replaces the palette expansion for this frame. Truecolor, so .pal dyes don't recolour
    // it (documented CM limitation).
    if (src.indexed && src.ovr) raw = decodeOverride(src.ovr.get(), src.key), override = raw.valid();
    const int idx = src.key % 100000;
    if (!override && src.spr) {
        const auto& frames = src.indexed ? src.spr->indexedFrames() : src.spr->rgbaFrames();
        if (idx >= 0 && static_cast<usize>(idx) < frames.size()) {
            const SprFrame& fr = frames[static_cast<usize>(idx)];
            raw.width = fr.width;
            raw.height = fr.height;
            raw.rgba = src.indexed ? src.spr->indexedToRgba(static_cast<usize>(idx)) : sprRgba(fr);
        }
    }
    if (raw.width == 0 || raw.height == 0 || raw.rgba.size() < static_cast<usize>(raw.width) * raw.height * 4) return out;
    const int w = static_cast<int>(raw.width), h = static_cast<int>(raw.height);
    std::vector<u8> rgba = std::move(raw.rgba);
    if (override) {
        keyBlackBackground(rgba, w, h);  // webp exported w/ opaque black bg -> transparent
    } else if (src.indexed) {
        if (src.effectFolder) keyMagentaRgba(rgba);  // effect-folder .spr: magenta bg at a non-zero index -> transparent
    } else {
        keyMagentaRgba(rgba);  // truecolor peco/mount frames: 0xFF00FF -> transparent
        if (!hasTransparentPixels(rgba) && alphaFromGuide(*src.spr, idx, rgba, w, h)) {
            static std::atomic<bool> said{false};
            if (!said.exchange(true)) log::info("sprites: opaque WebP frames take the alpha of their 1k original");
        }
        // PNG-sprite (#109) / webp-synthesized frames may be flattened opaque RGB with a solid BLACK background instead
        // of alpha (S. 2026-08-07: black box around NPCs). Key it out. Safe on magenta sprites: keyMagentaRgba already
        // zeroed their corner, so the alpha==255 guard in keyBlackBackground skips them; only a truly opaque
        // black-cornered frame is cut.
        keyBlackBackground(rgba, w, h);
    }
    if (wantNrm) {  // the figure's volume and folds (S. 25.12), of the frame with its colour key out: the outline counts
        Image keyed;
        keyed.width = raw.width, keyed.height = raw.height;
        keyed.rgba = std::move(rgba);
        out.nrm = spriteRelief(keyed);
        if (!wantTex) return out;
        rgba = std::move(keyed.rgba);
    }
    bleedEdges(rgba, w, h);
    out.rgba = std::move(rgba);
    out.w = w;
    out.h = h;
    return out;
}

// Sprite frames prepared off the game thread (S. 25.12 «разгружай основной поток»): the decode, the colour keys, the edge
// bleed, the normal map and the hash of the lazy x2. The game thread only uploads what is ready (beginFrame).
struct FrameTask {
    std::string skey, nkey;  // the texture's / the normal map's cache key; empty = not wanted
    FrameSrc src;
    int prio = 0;  // upscale::g_spritePrio when it was asked
    FramePixels px;
    std::optional<upscale::Job> up;
};
class FramePool {
public:
    ~FramePool() {
        {
            std::lock_guard<std::mutex> l(m_);
            stop_ = true;
        }
        cv_.notify_all();
        for (auto& t : threads_)
            if (t.joinable()) t.join();
    }
    void push(FrameTask t, bool ahead) {
        if (threads_.empty()) {
            const unsigned n = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u);
            for (unsigned i = 0; i < n; ++i) threads_.emplace_back([this] { run(); });
        }
        {
            std::lock_guard<std::mutex> l(m_);
            (ahead ? ahead_ : now_).push_back(std::move(t));
        }
        cv_.notify_one();
    }
    // Asked ahead and wanted on screen now
    void hurry(const std::string& skey, const std::string& nkey) {
        std::lock_guard<std::mutex> l(m_);
        for (auto it = ahead_.begin(); it != ahead_.end(); ++it)
            if (it->skey == skey && it->nkey == nkey) {
                now_.push_back(std::move(*it));
                ahead_.erase(it);
                return;
            }
    }
    void takeDone(std::deque<FrameTask>& into) {
        std::lock_guard<std::mutex> l(m_);
        for (auto& t : done_) into.push_back(std::move(t));
        done_.clear();
    }
    void clear() {
        std::lock_guard<std::mutex> l(m_);
        now_.clear();
        ahead_.clear();
        done_.clear();
        ++gen_;
    }

private:
    void run() {
        prof::g_background = true;  // not a frame's work
        configureCurrentThread(ThreadRole::Logic, "sprite frames");
        for (;;) {
            FrameTask t;
            u64 gen = 0;
            {
                std::unique_lock<std::mutex> l(m_);
                cv_.wait(l, [this] { return stop_ || !now_.empty() || !ahead_.empty(); });
                if (stop_) return;
                auto& q = now_.empty() ? ahead_ : now_;
                t = std::move(q.front());
                q.pop_front();
                gen = gen_;
            }
            t.px = prepareFrame(t.src, !t.skey.empty(), !t.nkey.empty());
            if (!t.px.rgba.empty()) t.up = spriteUpscaleJob(t.skey, t.px.rgba, t.px.w, t.px.h, t.prio);
            t.src = {};
            std::lock_guard<std::mutex> l(m_);
            if (!stop_ && gen == gen_) done_.push_back(std::move(t));
        }
    }
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<FrameTask> now_, ahead_;
    std::vector<FrameTask> done_;
    std::vector<std::thread> threads_;
    bool stop_ = false;
    u64 gen_ = 0;
};
FramePool s_framePool;
std::deque<FrameTask> s_frameReady;                    // prepared, waiting for their upload (game thread only)
std::unordered_map<std::string, bool> s_framePending;  // cache keys on their way -> asked ahead only (game thread only)
constexpr double kFrameUploadMs = 3.0;                 // uploads per game frame, at least one

// The frame's texture into the cache. An empty frame is cached too (nothing to draw). A real upload the GPU rejected
// (transient out-of-memory / handle pressure during the heavy map-entry burst) must NOT be: the render skips
// invalid-texture quads, so a cached dead handle left a player who spawned during map entry permanently invisible until
// they left and re-entered view (S.). It is tried again ~1 s later (not every frame: each attempt prepares it again).
bool storeFrame(const std::string& skey, FramePixels& px, std::optional<upscale::Job> up) {
    Texture t;
    if (!px.rgba.empty()) {
        t.create(static_cast<u16>(px.w), static_cast<u16>(px.h), px.rgba.data(), /*smooth=*/true);
        if (!t.valid()) {
            s_texRetryAt[skey] = s_texFrame + kTexRetryFrames;
            return false;
        }
        if (up) upscale::Service::get().push(std::move(*up));
        // #xbr: the 4x texture replaces this one when a worker is done (the frame's size stays logical for composeFrame)
        if (g_xbrUpscale) s_xbrPool.push({skey, std::move(px.rgba), px.w, px.h});
    }
    s_frameTex.emplace(skey, CachedTex{t, s_texFrame, s_nowSec});
    return true;
}
bool storeNormal(const std::string& nkey, const Image& nrm) {
    Texture t;
    if (nrm.valid()) {
        t.create(static_cast<u16>(nrm.width), static_cast<u16>(nrm.height), nrm.rgba.data(), /*smooth=*/true);
        if (!t.valid()) {
            s_texRetryAt[nkey] = s_texFrame + kTexRetryFrames;
            return false;
        }
    }
    s_nrmTex.emplace(nkey, CachedTex{t, s_texFrame, s_nowSec});
    return true;
}

// A frame's texture key -> its relief's ("..#i123" -> "..#ni123"), empty for any other key
std::string reliefKeyOf(const std::string& skey) {
    const usize at = skey.rfind('#');
    if (at == std::string::npos || at + 1 >= skey.size() || (skey[at + 1] != 'i' && skey[at + 1] != 'r')) return {};
    return skey.substr(0, at + 1) + "n" + skey.substr(at + 1);
}

// beginFrame ran lately: only then do prepared frames get uploaded (other scenes have no frame clock)
bool frameClockRuns() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() - s_nowSec < 0.5;
}

// The ground line of a mounted look per action (ridingGroundPx), measured on the loading thread when it can be
std::mutex s_groundMx;
std::unordered_map<std::string, float> s_groundPx;
}  // namespace

struct CharacterActor::AsyncReq {
    const Vfs* vfs = nullptr;
    std::string name, act, key;
    int cls = -1;
};

namespace {
// The background loader of loadActorAsync: a sprite's files read and parsed into the shared cache on a worker; the
// game thread then takes it from the cache with no file read (S. 17.12).
class ActorLoadPool {
public:
    enum : int { None = 0, Busy = 1, Done = 2, Failed = 3 };
    ~ActorLoadPool() { stopAll(); }
    int status(const std::string& key) {
        std::lock_guard<std::mutex> l(m_);
        const auto it = state_.find(key);
        return it == state_.end() ? None : it->second;
    }
    void enqueue(const CharacterActor::AsyncReq& r) {
        {
            std::lock_guard<std::mutex> l(m_);
            if (stop_) return;
            int& st = state_[r.key];
            if (st == Busy || st == Done) return;
            st = Busy;
            jobs_.push_back({r, gen_});
            if (threads_.empty())  // started on first use
                for (int i = 0; i < 2; ++i) threads_.emplace_back([this] { run(); });
        }
        cv_.notify_one();
    }
    // A cache clear: nothing is done or wanted any more (a job running now finishes but marks nothing).
    void clear() {
        std::lock_guard<std::mutex> l(m_);
        jobs_.clear();
        state_.clear();
        ++gen_;
    }
    // Before the content / scene goes away: no job left, none running (the workers read the Vfs).
    void drain() {
        std::unique_lock<std::mutex> l(m_);
        jobs_.clear();
        state_.clear();
        ++gen_;
        idle_.wait(l, [this] { return running_ == 0; });
    }

private:
    struct Job {
        CharacterActor::AsyncReq req;
        u64 gen = 0;
    };
    void stopAll() {
        {
            std::lock_guard<std::mutex> l(m_);
            stop_ = true;
            jobs_.clear();
        }
        cv_.notify_all();
        for (auto& t : threads_)
            if (t.joinable()) t.join();
    }
    void run() {
        prof::g_background = true;  // not a frame's work
        configureCurrentThread(ThreadRole::Background, "sprite loader");
        for (;;) {
            Job j;
            {
                std::unique_lock<std::mutex> l(m_);
                cv_.wait(l, [this] { return stop_ || !jobs_.empty(); });
                if (stop_) return;
                j = std::move(jobs_.front());
                jobs_.pop_front();
                ++running_;
            }
            bool ok = false;
            {
                CharacterActor tmp;  // fills the shared .spr/.act cache
                ok = tmp.loadActor(*j.req.vfs, j.req.name, j.req.cls, j.req.act);
            }
            {
                std::lock_guard<std::mutex> l(m_);
                if (j.gen == gen_) state_[j.req.key] = ok ? Done : Failed;
                if (!ok) log::warn("sprite loader: '{}' (class {}) failed to load", j.req.name, j.req.cls);
                --running_;
            }
            idle_.notify_all();
        }
    }
    std::mutex m_;
    std::condition_variable cv_, idle_;
    std::deque<Job> jobs_;
    std::unordered_map<std::string, int> state_;
    std::vector<std::thread> threads_;
    int running_ = 0;
    bool stop_ = false;
    u64 gen_ = 0;
};
ActorLoadPool& actorLoadPool() {
    static ActorLoadPool p;
    return p;
}
}  // namespace

bool CharacterActor::loadActorAsync(const Vfs& vfs, const std::string& name, int classId, const std::string& actName) {
    AsyncReq r;
    r.vfs = &vfs;
    r.name = name;
    r.cls = classId;
    r.act = actName;
    r.key = name + '\x1f' + std::to_string(classId) + '\x1f' + actName;
    if (pending_ && pending_->key == r.key) return true;  // on its way already
    ActorLoadPool& pool = actorLoadPool();
    const int st = pool.status(r.key);
    if (st == ActorLoadPool::Failed) {
        destroy();
        return false;
    }
    if (st == ActorLoadPool::Done) {  // in the cache: taken now, unless a background load holds the caches
        std::unique_lock<std::recursive_mutex> l(cacheMutex(), std::try_to_lock);
        if (l.owns_lock()) return loadActor(vfs, name, classId, actName);
    }
    destroy();  // the old sprite goes, as with loadActor
    pending_ = std::make_shared<AsyncReq>(std::move(r));
    if (st == ActorLoadPool::None) pool.enqueue(*pending_);
    return true;
}

void CharacterActor::pollAsync() {
    const std::shared_ptr<AsyncReq> r = pending_;
    ActorLoadPool& pool = actorLoadPool();
    const int st = pool.status(r->key);
    if (st == ActorLoadPool::None) {  // dropped by a cache clear (map change): asked again
        pool.enqueue(*r);
        return;
    }
    if (st == ActorLoadPool::Busy) return;
    if (st == ActorLoadPool::Failed) {
        pending_.reset();  // stays not ready, as a failed loadActor
        return;
    }
    std::unique_lock<std::recursive_mutex> l(cacheMutex(), std::try_to_lock);
    if (!l.owns_lock()) return;  // a background load holds the caches: next time
    pending_.reset();
    loadActor(*r->vfs, r->name, r->cls, r->act);  // from the cache now: no file read
}

void CharacterActor::clearSharedCache() {
    actorLoadPool().drain();  // before the lock: a running job takes it
    std::lock_guard<std::recursive_mutex> cacheLock(cacheMutex());
    s_framePool.clear();
    s_frameReady.clear();
    s_framePending.clear();
    s_xbrPool.clear();
    s_xbrReady.clear();
    {
        std::lock_guard<std::mutex> l(s_groundMx);
        s_groundPx.clear();
    }
    upscale::Service::get().dropGroup(upscale::kSprites);
    for (auto& [k, e] : s_frameTex) e.tex.destroy();
    s_frameTex.clear();
    for (auto& [k, e] : s_nrmTex) e.tex.destroy();
    s_nrmTex.clear();
    s_texRetryAt.clear();
    s_sprCache.clear();  // drops the cache's ref; actors still holding a shared_ptr free on their dtor
    s_actCache.clear();
    s_metaCache.clear();
    s_ovrDirCache.clear();
    s_ovrLookCache.clear();
    s_sprFileCache.clear();
}

void CharacterActor::clearActorCache() {
    actorLoadPool().clear();  // what the loader marked done is not in the cache any more
    std::lock_guard<std::recursive_mutex> cacheLock(cacheMutex());
    // Erase every mob/NPC entry (key prefix "M:"), keeping player looks ("P..."). loadActor keys its
    // appearanceKey as "M:<name>:<class>:<act>"; frameTex/nrmTex prefix skey with that appearanceKey, so
    // the same "M:" test frees their textures too. Sprites+animations+textures all drop together, so a
    // map's mobs/NPCs cache fresh and the previous map's are released (S.: "кеш анимаций/текстур/спрайтов
    // мобов чистить при смене локации, наполнять теми, что на локации").
    auto isMob = [](const std::string& k) { return k.rfind("M:", 0) == 0; };
    for (auto it = s_frameTex.begin(); it != s_frameTex.end();) {
        if (isMob(it->first)) { it->second.tex.destroy(); it = s_frameTex.erase(it); } else ++it;
    }
    for (auto it = s_nrmTex.begin(); it != s_nrmTex.end();) {
        if (isMob(it->first)) { it->second.tex.destroy(); it = s_nrmTex.erase(it); } else ++it;
    }
    for (auto it = s_texRetryAt.begin(); it != s_texRetryAt.end();) {
        if (isMob(it->first)) it = s_texRetryAt.erase(it); else ++it;
    }
    for (auto it = s_sprCache.begin(); it != s_sprCache.end();) {
        if (isMob(it->first)) it = s_sprCache.erase(it); else ++it;
    }
    for (auto it = s_actCache.begin(); it != s_actCache.end();) {
        if (isMob(it->first)) it = s_actCache.erase(it); else ++it;
    }
    for (auto it = s_metaCache.begin(); it != s_metaCache.end();) {
        if (isMob(it->first)) it = s_metaCache.erase(it); else ++it;
    }
    s_ovrDirCache.clear();  // keyed by asset dir, not by look: just drop it all, it refills on use
    s_sprFileCache.clear();  // the same (by file path): the next map's mobs fill it again
    for (auto it = s_ovrLookCache.begin(); it != s_ovrLookCache.end();) {
        if (isMob(it->first)) it = s_ovrLookCache.erase(it); else ++it;
    }
}

u64 CharacterActor::cacheBytes() { return s_cacheBytes; }

usize CharacterActor::framesWaiting() {
    return s_frameReady.size() + static_cast<usize>(std::count_if(s_framePending.begin(), s_framePending.end(),
                                                                  [](const auto& p) { return !p.second; }));
}

void CharacterActor::idleTextures(std::vector<IdleTex>& out) {
    for (const auto* cache : {&s_frameTex, &s_nrmTex})
        for (const auto& [k, e] : *cache)
            if (e.lastUse + kTexMinIdleFrames < s_texFrame) out.push_back({s_nowSec - e.lastSec, e.tex.bytes()});
}

u64 CharacterActor::idleBytes() {
    u64 b = 0;
    for (const auto* cache : {&s_frameTex, &s_nrmTex})
        for (const auto& [k, e] : *cache)
            if (e.lastUse + kTexMinIdleFrames < s_texFrame) b += e.tex.bytes();
    return b;
}

u64 CharacterActor::evictIdleOlderThan(double idleSec, usize* count) {
    std::unique_lock<std::recursive_mutex> lk(cacheMutex(), std::try_to_lock);  // a background load holds it: later
    if (count) *count = 0;
    if (!lk.owns_lock()) return 0;
    u64 freed = 0;
    usize n = 0;
    for (auto* cache : {&s_frameTex, &s_nrmTex})
        for (auto it = cache->begin(); it != cache->end();) {
            const CachedTex& e = it->second;
            if (e.lastUse + kTexMinIdleFrames < s_texFrame && s_nowSec - e.lastSec >= idleSec) {
                freed += e.tex.bytes();
                ++n;
                it->second.tex.destroy();  // bgfx frees it after the frames already submitted have rendered
                it = cache->erase(it);
            } else {
                ++it;
            }
        }
    s_cacheBytes -= std::min(s_cacheBytes, freed);
    if (count) *count = n;
    return freed;
}

void CharacterActor::beginFrame() {
    ++s_texFrame;
    s_nowSec = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    // The sprite frames the workers prepared
    s_framePool.takeDone(s_frameReady);
    if (!s_frameReady.empty()) {
        prof::Scope ps(prof::FrameTex);
        const double t0 = s_nowSec;
        do {
            FrameTask t = std::move(s_frameReady.front());
            s_frameReady.pop_front();
            if (!t.skey.empty() && s_framePending.erase(t.skey) != 0 && !s_frameTex.count(t.skey))
                storeFrame(t.skey, t.px, std::move(t.up));
            if (!t.nkey.empty() && s_framePending.erase(t.nkey) != 0 && !s_nrmTex.count(t.nkey))
                storeNormal(t.nkey, t.px.nrm);
        } while (!s_frameReady.empty() &&
                 (std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() - t0) * 1000.0 <
                     kFrameUploadMs);
    }
    // Swap in the xBR upscales the workers finished (a few per frame, so a crowd's batch spreads out).
    s_xbrPool.takeDone(s_xbrReady);
    for (int n = 0; n < kXbrUploadsPerFrame && !s_xbrReady.empty(); ++n) {
        XbrTask t = std::move(s_xbrReady.front());
        s_xbrReady.pop_front();
        auto it = s_frameTex.find(t.key);
        if (it == s_frameTex.end() || it->second.up || t.w <= 0 || t.h <= 0 || t.w > 65535 || t.h > 65535) continue;
        Texture up;
        up.create(static_cast<u16>(t.w), static_cast<u16>(t.h), t.rgba.data(), /*smooth=*/true);
        if (!up.valid()) continue;  // GPU refused the 4x one: keep the plain frame
        it->second.tex.destroy();   // bgfx frees it after the frames already submitted have rendered
        it->second.tex = up;
    }
    // Swap in the lazy neural x2 results (S. 20.12): they replace the plain / xBR frame, logical size unchanged.
    if (g_upscaleSprites) {
        static std::vector<upscale::Done> upDone;
        upDone.clear();
        upscale::Service::get().takeDone(upscale::kSprites, upDone, kUpUploadsPerFrame);
        for (auto& d : upDone) {
            if (d.relief.w > 0) {  // its relief: in the plain one's place, or before it is asked for
                const std::string nkey = reliefKeyOf(d.tag);
                const auto ni = s_nrmTex.find(nkey);
                Texture nt;
                if (nkey.empty() || (ni != s_nrmTex.end() && !ni->second.tex.valid())) {
                } else if (!d.relief.chain.empty()) {
                    nt.createCompressed(d.relief.w, d.relief.h, texFormatOf(d.relief.fmt), d.relief.chain);
                } else if (d.relief.rgba.size() == static_cast<usize>(d.relief.w) * d.relief.h * 4) {
                    nt.create(d.relief.w, d.relief.h, d.relief.rgba.data(), /*smooth=*/true);
                }
                if (nt.valid() && ni != s_nrmTex.end()) {
                    ni->second.tex.destroy();
                    ni->second.tex = nt;
                } else if (nt.valid()) {
                    s_nrmTex.emplace(nkey, CachedTex{nt, s_texFrame, s_nowSec});
                }
            }
            auto it = s_frameTex.find(d.tag);
            const usize n = static_cast<usize>(d.e.w) * d.e.h * 4;
            const bool isBc7 = (d.e.fmt == static_cast<u8>(bc::Format::BC7) || d.e.fmt == static_cast<u8>(bc::Format::BC3)) &&
                               d.e.chain.size() == static_cast<usize>(d.e.w / 4) * (d.e.h / 4) * 16;
            if (it == s_frameTex.end() || d.e.w == 0 || d.e.h == 0 || (!isBc7 && d.e.rgba.size() != n)) continue;
            Texture up;
            if (isBc7) up.createCompressed(d.e.w, d.e.h, texFormatOf(d.e.fmt), d.e.chain);
            else up.create(d.e.w, d.e.h, d.e.rgba.data(), /*smooth=*/true);
            if (!up.valid()) continue;  // GPU refused it: keep what is there
            it->second.tex.destroy();
            it->second.tex = up;
            it->second.up = true;
        }
    }
    const usize budget = static_cast<usize>(std::max(256, g_spriteTexBudget));
    const usize total = s_frameTex.size() + s_nrmTex.size();
    const u64 budgetBytes = static_cast<u64>(std::max(128, g_spriteTexBudgetMB)) * 1048576ull;
    u64 bytes = 0;
    if ((s_texFrame & 15) == 0 || total > budget) {  // the byte sum every 16 frames (a few thousand entries)
        for (const auto& [k, e] : s_frameTex) bytes += e.tex.bytes();
        for (const auto& [k, e] : s_nrmTex) bytes += e.tex.bytes();
        s_cacheBytes = bytes;
    }
    // the byte budget only without a video memory limit to measure against (g_spriteTexBudgetMB 0: the warm cache's
    // regulator frees idle frames with the free map textures from 97 % of the limit, GameScene::checkMemLimits)
    const bool byBytes = g_spriteTexBudgetMB > 0;
    if (total <= budget && (!byBytes || s_cacheBytes <= budgetBytes)) return;
    if (total <= budget && (s_texFrame & 15) != 0) return;
    // Over budget: release frames idle for kTexMinIdleFrames, least recently drawn first, down to ~85% of
    // the budget, so one sweep frees a batch instead of running every frame at the limit. Frames drawn
    // recently are never touched (more than the budget on screen at once just stays over it).
    struct Victim {
        u64 lastUse;
        bool nrm;
        std::string key;
    };
    std::vector<Victim> victims;
    for (const auto& [k, e] : s_frameTex)
        if (e.lastUse + kTexMinIdleFrames < s_texFrame) victims.push_back({e.lastUse, false, k});
    for (const auto& [k, e] : s_nrmTex)
        if (e.lastUse + kTexMinIdleFrames < s_texFrame) victims.push_back({e.lastUse, true, k});
    const usize target = budget * 85 / 100;
    const usize need = total - std::min(total, target);
    const u64 targetBytes = budgetBytes * 85 / 100;
    const u64 needBytes = byBytes && s_cacheBytes > targetBytes ? s_cacheBytes - targetBytes : 0;
    if (victims.empty() || (need == 0 && needBytes == 0)) return;
    std::sort(victims.begin(), victims.end(), [](const Victim& a, const Victim& b) { return a.lastUse < b.lastUse; });
    usize freedN = 0;
    u64 freedBytes = 0;
    for (const Victim& v : victims) {
        if (freedN >= need && freedBytes >= needBytes) break;
        auto& cache = v.nrm ? s_nrmTex : s_frameTex;
        if (auto it = cache.find(v.key); it != cache.end()) {
            freedBytes += it->second.tex.bytes();
            ++freedN;
            it->second.tex.destroy();  // bgfx frees it after the frames already submitted have rendered
            cache.erase(it);
        }
    }
    const u64 before = s_cacheBytes;
    s_cacheBytes -= std::min(s_cacheBytes, freedBytes);
    log::info("CharacterActor: sprite texture cache {} -> {} ({} -> {} MB; budget {} / {} MB)", total,
              s_frameTex.size() + s_nrmTex.size(), before / 1048576, s_cacheBytes / 1048576, budget,
              budgetBytes / 1048576);
}

// xBR 4x upscale of a just-decoded RGBA8 frame (#xbr), in place: converts to the 0xAARRGGBB the scaler
// wants, runs it, writes the 4x result back and reports the new pixel size. The caller keeps the frame's
// LOGICAL size (SprFrame.width/height / the override dims) for geometry, so only the texture gets denser
// -- the same trick as the PNG override and the hi-res map textures. No-op when the toggle is off.
static void xbrUpscaleFrame(std::vector<u8>& rgba, int& w, int& h) {
    if (w <= 0 || h <= 0) return;
    if (static_cast<usize>(w) * static_cast<usize>(h) * 4u != rgba.size()) return;  // unexpected: skip
    std::vector<uint32_t> argb(static_cast<usize>(w) * static_cast<usize>(h));
    for (usize i = 0; i < argb.size(); ++i) {
        const u8* p = &rgba[i * 4];
        argb[i] = (uint32_t(p[3]) << 24) | (uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | uint32_t(p[2]);
    }
    std::vector<uint32_t> up = xbr::scale4(argb.data(), w, h);
    if (up.empty()) return;
    w *= 4;
    h *= 4;
    rgba.resize(static_cast<usize>(w) * static_cast<usize>(h) * 4u);
    for (usize i = 0; i < up.size(); ++i) {
        const uint32_t c = up[i];
        u8* p = &rgba[i * 4];
        p[0] = u8((c >> 16) & 255);
        p[1] = u8((c >> 8) & 255);
        p[2] = u8(c & 255);
        p[3] = u8((c >> 24) & 255);
    }
}

bool CharacterActor::framesReady(const std::vector<ComposedQuad>& quads, bool lit, bool ahead) {
    bool all = true;
    for (const ComposedQuad& q : quads) {
        const int key = q.part * 100000 + q.sprIndex;
        const std::string num = std::to_string(key);
        // there, or refused by the GPU a moment ago (then it is skipped, as frameTex does)
        const auto have = [&](const std::unordered_map<std::string, CachedTex>& cache, const std::string& k) {
            if (cache.count(k)) return true;
            const auto r = s_texRetryAt.find(k);
            return r != s_texRetryAt.end() && s_texFrame < r->second;
        };
        std::string skey = appearanceKey_ + (q.indexed ? "#i" : "#r") + num;
        std::string nkey = lit ? appearanceKey_ + (q.indexed ? "#ni" : "#nr") + num : std::string();
        if (have(s_frameTex, skey)) skey.clear();
        if (lit && have(s_nrmTex, nkey)) nkey.clear();
        if (skey.empty() && nkey.empty()) continue;
        all = false;
        const auto wait = [&](std::string& k) {  // on its way already: not asked twice
            if (k.empty()) return;
            const auto it = s_framePending.find(k);
            if (it == s_framePending.end()) return;
            if (it->second && !ahead) {
                it->second = false;
                s_framePool.hurry(skey, nkey);
            }
            k.clear();
        };
        const bool texWaits = !skey.empty() && s_framePending.count(skey) != 0;
        const bool nrmWaits = !nkey.empty() && s_framePending.count(nkey) != 0;
        if (texWaits) wait(skey);
        if (nrmWaits) wait(nkey);
        if (skey.empty() && nkey.empty()) continue;
        FrameTask t;
        if (!skey.empty()) s_texRetryAt.erase(skey), s_framePending[skey] = ahead;
        if (!nkey.empty()) s_texRetryAt.erase(nkey), s_framePending[nkey] = ahead;
        t.skey = std::move(skey);
        t.nkey = std::move(nkey);
        t.src = frameSrc(q.part, q.sprIndex, q.indexed);
        t.prio = upscale::g_spritePrio;
        s_framePool.push(std::move(t), ahead);
    }
    return all;
}

FrameSrc CharacterActor::frameSrc(int part, int idx, bool indexed) const {
    FrameSrc f;
    f.key = part * 100000 + idx;
    f.indexed = indexed;
    f.effectFolder = effectFolderSprite_;
    if (part >= 0 && part < kParts) f.spr = spr_[part];
    if (indexed)
        if (const auto it = pngOverride_.find(f.key); it != pngOverride_.end()) f.ovr = it->second;
    return f;
}

Texture& CharacterActor::frameTex(int part, int idx, bool indexed) {
    const std::string skey = appearanceKey_ + (indexed ? "#i" : "#r") + std::to_string(part * 100000 + idx);
    auto it = s_frameTex.find(skey);
    if (it == s_frameTex.end()) {
        if (auto r = s_texRetryAt.find(skey); r != s_texRetryAt.end()) {  // refused recently: wait
            if (s_texFrame < r->second) return failedTex_;
            s_texRetryAt.erase(r);
        }
        prof::Scope ps(prof::FrameTex);  // hitch log: a frame prepared here, not on the workers (2D windows)
        FramePixels px = prepareFrame(frameSrc(part, idx, indexed), true, false);
        std::optional<upscale::Job> up;
        if (!px.rgba.empty()) up = spriteUpscaleJob(skey, px.rgba, px.w, px.h, upscale::g_spritePrio);
        if (!storeFrame(skey, px, std::move(up))) return failedTex_;
        it = s_frameTex.find(skey);
    }
    it->second.lastUse = s_texFrame;
    it->second.lastSec = s_nowSec;
    return it->second.tex;
}

Texture& CharacterActor::frameNrmTex(int part, int idx, bool indexed) {
    const std::string nkey = appearanceKey_ + (indexed ? "#ni" : "#nr") + std::to_string(part * 100000 + idx);
    auto it = s_nrmTex.find(nkey);
    if (it == s_nrmTex.end()) {
        if (auto r = s_texRetryAt.find(nkey); r != s_texRetryAt.end()) {  // refused recently: wait
            if (s_texFrame < r->second) return failedTex_;
            s_texRetryAt.erase(r);
        }
        if (!storeNormal(nkey, prepareFrame(frameSrc(part, idx, indexed), false, true).nrm)) return failedTex_;
        it = s_nrmTex.find(nkey);
    }
    it->second.lastUse = s_texFrame;
    it->second.lastSec = s_nowSec;
    return it->second.tex;
}

// Align an optional part (head / headgear) so its anchor coincides with the body
// anchor `ba`, then append its layers. Same rule for the head and accessories: the
// artists draw each so it sits correctly when its anchor is at the body's.
void CharacterActor::composePart(int part, int action, int frameSeed,
                                 const std::array<i32, 2>& ba, std::vector<ComposedQuad>& out,
                                 int frameSeedNext, float t, bool bodyAnchorPresent) {
    if (part < 0 || part >= kParts || !spr_[part] || !act_[part] || act_[part]->actions().empty())
        return;
    const int n = static_cast<int>(act_[part]->actions().size());
    // roBrowser (EntityRender renderElement) wraps the action by the PART's own action count
    // with MODULO, not clamp: actions[(motion*8 + dir) % count]. A head/headgear sprite has
    // FEWER motions than the body (no ATTACK2/ATTACK3, motions 10/11, which two-handed weapons
    // use) — modulo by a multiple of 8 maps it back to an equivalent lower motion at the SAME
    // direction (e.g. attack10 -> readyfight4), so the head stays anchored + faces the right way.
    // clamp instead pinned it to the last action (wrong direction + anchor) so the head slid off
    // or vanished on two-handed weapons. (S. #140)
    int ai = ((action % n) + n) % n;
    // The SHIELD sprite carries visible frames only in the READYFIGHT stance (motion 4) — its attack/
    // hurt/walk frames are empty (sprIndex -1), so the shield VANISHED during combat and when the char
    // got hit (S.: "не видно щита ни в атаке, ни когда по чару бъют"). When the requested action has no
    // visible layer, fall back to READYFIGHT (motion 4) at the SAME direction so the shield keeps showing
    // (its guard pose). Weapon(5) is unaffected — its attack frames DO carry the swing.
    if (part == 6) {
        auto hasVis = [&](int a) {
            if (a < 0 || a >= n) return false;
            for (const auto& f : act_[part]->actions()[a].frames)
                for (const ActLayer& L : f.layers)
                    if (L.sprIndex >= 0) return true;
            return false;
        };
        if (!hasVis(ai)) {
            const int rf = 4 * 8 + (((action % 8) + 8) % 8);  // readyfight, same direction
            if (hasVis(rf)) ai = rf;
        }
    }
    const int fn = static_cast<int>(act_[part]->actions()[ai].frames.size());
    int fr = fn > 0 ? (frameSeed % fn + fn) % fn : 0;
    int frN = (frameSeedNext >= 0 && fn > 0) ? (frameSeedNext % fn + fn) % fn : -1;
    // CSession::GetSyncedFrame (rbl EntityRender syncedFrame): a headgear whose action has N times the head's
    // frames (N > 1) shows, for the body's frame f, frame f * N plus the time since the motion began in steps of
    // its own speed (24 ms ticks), modulo N -- an animated hat plays its own loop over each head pose.
    if (part >= 2 && part <= 4 && spr_[1] && act_[1] && !act_[1]->actions().empty() && fn > 0) {
        const auto& ha = act_[1]->actions();
        const int base = static_cast<int>(ha[static_cast<usize>(ai) % ha.size()].frames.size());
        if (base > 0 && base < fn && fn % base == 0) {
            const int ratio = fn / base;
            int speed = static_cast<int>(act_[part]->actions()[ai].delay);
            if (speed == 0) speed = 4;
            const double elapsed = (syncNow_ - syncStart_) * 1000.0 / 24.0;
            const int step = static_cast<int>(std::max(0.0, elapsed) / speed);
            const int bodyFrame = std::max(0, frameSeed);
            fr = std::min(step % ratio + ratio * bodyFrame, fn - 1);
            frN = -1;
        }
    }
    // Alignment mirrors roBrowser renderElement. The BODY and the WEAPON/shield are both is_main,
    // drawn at the SAME origin (0,0) — EntityRender.js:240,262-264,324-329: the weapon's layer.pos
    // already bakes in the hand position (identical for peco/non-peco; mounting only swaps the
    // sprite/act, no anchor branch). HEAD/headgear are non-main and attach to the body's neck:
    // offset = body.anchor - their OWN anchor. So a part WITH an anchor (head/hat) uses ba-pa; a
    // part with none (body/weapon/shield) stays at the origin. (Adding ba to the anchorless weapon
    // flung the dagger above the head — S.: "без маунта нож где-то над головой".)
    // roBrowser aligns a part by (bodyAnchor - partAnchor): the part's own anchor is placed at the body
    // frame's anchor. Head/headgear (parts 1-4) always attach this way. STANDING weapon/shield stay at
    // the origin (their layer.pos bakes the hand, and applying ba flung the dagger over the head — S.).
    // But the MOUNTED (peco) body's ATTACK frame carries a LARGE anchor (measured (8,-79)) while the peco
    // weapon frame has NONE, so drawing the weapon at the origin detaches the sword from the hand on the
    // diagonal attack (S.: "меч во время атаки с диагонали выше руки"; verified: bodyActs=wpnActs=104, no
    // desync -> it's the missing anchor alignment). So for RIDING only, attach the weapon/shield too, with
    // partAnchor = 0 when the frame has none (offset becomes the body anchor). Standing is untouched.
    // Head/headgear (parts 1-4) attach to the body anchor via ba-pa ONLY when the frame carries its own
    // anchor. Weapon(5)/shield(6) draw at the origin — their layer.pos bakes the hand. (Applying the body
    // anchor to the anchorless mounted weapon flung the sword VERY high — S.: "меч улетел очень высоко":
    // the peco body anchor is a red herring, the real mounted sword offset needs the .spr pixels to render
    // and measure the hand-vs-sword delta, which live in sprite.zip — still HD-converting, ~1 week.)
    const bool attaches = (part >= 1 && part <= 4);
    float ox = 0.0f, oy = 0.0f;
    if (attaches && fn > 0) {
        const ActFrame& pf = act_[part]->actions()[ai].frames[fr];
        // roBrowser aligns a non-main part by offset = bodyAnchor - partAnchor. A part WITH an anchor
        // (most hats) uses its own anchor; a headgear whose ACT frame carries NO anchor (some glasses/
        // masks/mustaches) is treated as partAnchor = (0,0) -> offset = bodyAnchor, so its sprite origin
        // lands on the body's NECK. Previously it was left at (0,0) = the body origin, which dropped the
        // accessory down to the FEET (S.: "очки и маски были ниже чаров" / "усы уехали вниз"). Attaching
        // to the neck matches how the anchored hats sit and how roBrowser places an anchorless part.
        float pax = 0.0f, pay = 0.0f;
        // An ANCHORLESS headgear frame is a FACIAL accessory (glasses / mask / mustache — the b003710c
        // case). Those have no rear frames authored to sit right and drop below the char on the
        // back-facing octants (S.: "усы падают под чара сзади в 3х проекциях"). A face accessory isn't
        // visible from behind anyway, so simply don't draw it on the 3 rear directions NW/N/NE
        // (dir 3/4/5 = exactly "в 3х проекциях"). Anchored hats are untouched (they stay visible from
        // behind); front/side views are unchanged.
        // Facial accessories live in the LOWER (part 2: masks / mustache / pipe) and MIDDLE (part 3:
        // glasses / sunglasses) slots. They aren't visible from behind, and their rear ACT frames often
        // carry no (or a degenerate) anchor, so they lose their attach point and slide down to the feet
        // (S.: "лицевые итемы съезжают вниз при ракурсе сзади, теряют точку привязки"). Hide the whole
        // face slot on the 3 rear octants NW/N/NE (dir 3/4/5 = exactly "в 3х положениях"); also keep the
        // old anchorless guard for any other slot. Hats (top slot, part 4) stay visible from behind.
        {
            const int dir = ((action % 8) + 8) % 8;
            if (dir >= 3 && dir <= 5 && (part == 2 || part == 3 || pf.anchors.empty()))
                return;
        }
        // The attach point is the BODY's neck anchor. Some body sprites drop that anchor on the
        // exact-back frame (dir 4), so frameAnchor() defaulted ba to (0,0) and a helm/hat WITH its
        // own anchor got offset down to the feet (S.: "helm рисуется ниже чара, когда спиной ровно к
        // камере — теряется точка привязки; скрывать головняки если теряют точку привязки"). When
        // the body carries no anchor this frame, HIDE the headgear (parts 2-4) instead of drawing it
        // in the wrong place. The head (part 1) and body are left alone.
        if (!bodyAnchorPresent && part >= 2 && part <= 4)
            return;
        if (!pf.anchors.empty()) {
            // Interpolate the part's own attach anchor toward the next frame so the head/hat glides
            // with the body instead of snapping (ba is already the interpolated body anchor).
            pax = static_cast<float>(pf.anchors[0][0]);
            pay = static_cast<float>(pf.anchors[0][1]);
            if (frN >= 0 && frN != fr && t > 0.0f) {
                const ActFrame& pfN = act_[part]->actions()[ai].frames[frN];
                if (!pfN.anchors.empty()) {
                    pax = (1.0f - t) * pax + t * static_cast<float>(pfN.anchors[0][0]);
                    pay = (1.0f - t) * pay + t * static_cast<float>(pfN.anchors[0][1]);
                }
            }
        }
        ox = static_cast<float>(ba[0]) - pax;
        oy = static_cast<float>(ba[1]) - pay;
    }
    composeFrame(*act_[part], *spr_[part], ai, fr, ox, oy, part, out, frN, t);
}

// Compose one frame of `action` (motion*8 + dir): body, then the head and headgear
// anchored to the body. `frameSeed` selects the animation frame (wrapped per part).
void CharacterActor::buildQuads(int action, int frameSeed, std::vector<ComposedQuad>& out,
                                int frameSeedNext, float t) {
    const int ba_n = static_cast<int>(act_[0]->actions().size());
    // Wrap the BODY action by its own count with MODULO, exactly like composePart does for the head/
    // weapon (roBrowser EntityRender). When the requested action is valid (< ba_n) this is a no-op ==
    // clamp; it only differs when the body has FEWER actions than the motion needs — e.g. a peco body
    // with no ATTACK2 (motion 10) while the weapon sprite DOES: clamp pinned the body to its last action
    // (a wrong pose) while the weapon (modulo) played motion 10, so the two desynced and the sword
    // detached above the hand on the diagonal attack (S.: "меч во время атаки с диагонали выше руки").
    // Modulo keeps the body wrapping consistently with the parts. (S. #140 fixed the head the same way.)
    const int ba_i = ba_n > 0 ? ((action % ba_n) + ba_n) % ba_n : 0;
    const int bf_n = static_cast<int>(act_[0]->actions()[ba_i].frames.size());
    const int bframe = bf_n > 0 ? (frameSeed % bf_n + bf_n) % bf_n : 0;
    const int bframeN = (frameSeedNext >= 0 && bf_n > 0) ? (frameSeedNext % bf_n + bf_n) % bf_n : -1;
    // Interpolate the BODY anchor toward the next frame so the parts attached to it (head/hat/weapon)
    // glide with it. Non-interp (bframeN<0) keeps ba exactly = frameAnchor(bframe).
    auto ba = frameAnchor(*act_[0], ba_i, bframe);
    if (bframeN >= 0 && bframeN != bframe && t > 0.0f) {
        const auto baN = frameAnchor(*act_[0], ba_i, bframeN);
        ba[0] = static_cast<i32>((1.0f - t) * ba[0] + t * baN[0] + 0.5f);
        ba[1] = static_cast<i32>((1.0f - t) * ba[1] + t * baN[1] + 0.5f);
    }
    // Shield z-order depends on facing, exactly like roBrowser (Entity.js getEntityDepth /
    // renderElement): the left-hand shield draws BEHIND the body for the back/side-facing
    // octants and IN FRONT for the front-facing ones. dir = action % 8; behind when
    // dir ∈ {2,3,4,5} (roBrowser: direction > 1 && direction < 6). It is composed at the
    // body origin like the weapon (is_main), so it uses the same body anchor `ba`.
    const int dir = ((action % 8) + 8) % 8;
    const bool shieldBehind = (dir >= 2 && dir <= 5);
    // Does the BODY frame carry a neck anchor? If not, frameAnchor() defaulted ba to (0,0) and any
    // headgear WITH its own anchor would be offset down to the feet on the exact-back octant. Pass
    // this so composePart can hide headgear that would lose its attach point (S.).
    const auto& bframes = act_[0]->actions()[ba_i].frames;
    const bool bodyAnchorPresent =
        bframe >= 0 && bframe < static_cast<int>(bframes.size()) && !bframes[bframe].anchors.empty();
    if (shieldBehind) composePart(6, action, frameSeed, ba, out, frameSeedNext, t);  // shield behind
    composeFrame(*act_[0], *spr_[0], ba_i, bframe, 0, 0, 0, out, bframeN, t);
    composePart(5, action, frameSeed, ba, out, frameSeedNext, t);  // weapon (held in the body's hand anchor)
    composePart(7, action, frameSeed, ba, out, frameSeedNext, t);  // weapon trail (검광), over the weapon; empty off-swing
    composePart(1, action, frameSeed, ba, out, frameSeedNext, t);  // head
    composePart(2, action, frameSeed, ba, out, frameSeedNext, t, bodyAnchorPresent);  // headgear bottom
    composePart(3, action, frameSeed, ba, out, frameSeedNext, t, bodyAnchorPresent);  // headgear mid
    composePart(4, action, frameSeed, ba, out, frameSeedNext, t, bodyAnchorPresent);  // headgear top
    if (!shieldBehind) composePart(6, action, frameSeed, ba, out, frameSeedNext, t);  // shield in front
}

float CharacterActor::bodyContentBottomPx(int action, int frame) {
    const int key = action * 10000 + frame;
    if (auto it = contentBottomCache_.find(key); it != contentBottomCache_.end()) return it->second;
    std::vector<ComposedQuad> tmp;
    buildQuads(action, frame, tmp);
    Sprite* sp = spr_[0] ? &*spr_[0] : nullptr;
    float bottom = -1e9f;
    if (sp) {
        for (const ComposedQuad& q : tmp) {
            if (q.part != 0) continue;
            const auto& frames = q.indexed ? sp->indexedFrames() : sp->rgbaFrames();
            if (static_cast<usize>(q.sprIndex) >= frames.size()) continue;
            const SprFrame& fr = frames[q.sprIndex];
            if (fr.width == 0 || fr.height == 0) continue;
            const std::vector<u8> rgba = q.indexed ? sp->indexedToRgba(q.sprIndex) : sprRgba(fr);
            const int W = fr.width, H = fr.height;
            if (static_cast<usize>(W) * H * 4 > rgba.size()) continue;
            int lowest = -1;  // lowest row (from top) that has any visible pixel
            for (int row = H - 1; row >= 0 && lowest < 0; --row) {
                const u8* p = rgba.data() + static_cast<usize>(row) * W * 4;
                for (int col = 0; col < W; ++col, p += 4) {
                    if (p[3] < 8) continue;  // transparent
                    if (p[0] > 160 && p[1] < 64 && p[2] > 160) continue;  // magenta key (truecolor peco)
                    lowest = row;
                    break;
                }
            }
            if (lowest >= 0) {
                const float scale = q.h / static_cast<float>(H);
                bottom = std::max(bottom, q.y + (lowest + 1) * scale);
            } else {
                bottom = std::max(bottom, q.y + q.h);
            }
        }
    }
    if (bottom <= -1e8f) bottom = 0.0f;
    contentBottomCache_[key] = bottom;
    return bottom;
}

float CharacterActor::ridingGroundPx(int refAction, int nframes) {
    const std::string key = appearanceKey_ + "#" + std::to_string(refAction);
    {
        std::lock_guard<std::mutex> l(s_groundMx);
        if (auto it = s_groundPx.find(key); it != s_groundPx.end()) return it->second;
    }
    float g = -1e9f;
    for (int f = 0; f < std::max(1, nframes); ++f) g = std::max(g, bodyContentBottomPx(refAction, f));
    if (g <= -1e8f) g = 0.0f;
    std::lock_guard<std::mutex> l(s_groundMx);
    s_groundPx[key] = g;
    return g;
}

void CharacterActor::warmGround() {
    if (!riding_ || !spr_[0] || !act_[0]) return;
    const auto& acts = act_[0]->actions();
    for (const int motion : {0, 1, 2, 4, attackMotion_, 6, 8, 12}) {
        const usize a = static_cast<usize>(motion) * 8;
        if (a < acts.size()) ridingGroundPx(static_cast<int>(a), static_cast<int>(acts[a].frames.size()));
    }
}

void CharacterActor::drawQuads(SpriteBatch& sb, const std::vector<ComposedQuad>& quads, float x,
                               float y, float scale) {
    for (const ComposedQuad& q : quads) {
        Texture& t = frameTex(q.part, q.sprIndex, q.indexed);
        if (!t.valid()) continue;
        const u32 abgr = (static_cast<u32>(q.a) << 24) | (static_cast<u32>(q.b) << 16) |
                         (static_cast<u32>(q.g) << 8) | q.r;
        const float dx = x + q.x * scale, dy = y + q.y * scale;
        const float dw = q.w * scale, dh = q.h * scale;
        const float u0 = q.mirror ? 1.0f : 0.0f, u1 = q.mirror ? 0.0f : 1.0f;
        sb.draw(dx, dy, dw, dh, u0, 0.0f, u1, 1.0f, abgr, t);
    }
}

// 2D path (char-select slots): origin = the actor anchor at (x,y), plain scale,
// facing south (action 0) so the portrait looks at the player.
void CharacterActor::renderScaled(SpriteBatch& sb, float x, float y, float scale, double time) {
    if (!ready() || act_[0]->actions().empty()) return;
    (void)time;
    std::vector<ComposedQuad> quads;
    buildQuads(0, 0, quads);
    // the character select's own characters: their frames (body, head, headgear) are shared with the game's, and a frame
    // goes to the lazy x2 once, with the priority of its first draw -- the own character's, not the effects' (S. 21.12
    // «головняки должны иметь тот же приоритет что и чары в апскейле»)
    const int prio0 = upscale::g_spritePrio;
    upscale::g_spritePrio = upscale::kPrioOwn;
    drawQuads(sb, quads, x, y, scale);
    upscale::g_spritePrio = prio0;
}

bool CharacterActor::renderFit(SpriteBatch& sb, float x, float y, float w, float h, float maxScale) {
    if (!ready() || act_[0]->actions().empty()) return false;
    std::vector<ComposedQuad> quads;
    buildQuads(0, 0, quads);
    float l = 1e9f, t = 1e9f, r = -1e9f, b = -1e9f;
    for (const ComposedQuad& q : quads) {
        l = std::min(l, q.x); t = std::min(t, q.y);
        r = std::max(r, q.x + q.w); b = std::max(b, q.y + q.h);
    }
    if (r <= l || b <= t) return false;
    if (frameClockRuns() && !framesReady(quads, false, false)) return false;  // the workers prepare them: a moment later
    const float scale = std::min({maxScale, w / (r - l), h / (b - t)});
    drawQuads(sb, quads, x + (w - (r - l) * scale) * 0.5f - l * scale, y + (h - (b - t) * scale) * 0.5f - t * scale, scale);
    return true;
}

bool CharacterActor::hasRenderableBody() const {
    return spr_[0] && act_[0] &&
           (!spr_[0]->indexedFrames().empty() || !spr_[0]->rgbaFrames().empty());
}

float CharacterActor::worldPerPx() { return kWorldPerPx; }

void CharacterActor::renderActionFrame(SpriteBatch& sb, float x, float y, int action, int frame,
                                       float scale, bool async) {
    if (!ready() || act_[0]->actions().empty()) return;
    std::vector<ComposedQuad> quads;
    buildQuads(action, frame, quads);  // buildQuads wraps `frame` to the action's length
    if (async && frameClockRuns() && !framesReady(quads, false, false)) {
        // the workers prepare it: the action's other frames are asked for too, the nearest earlier one is shown
        const int n = actionFrames(action);
        bool found = false;
        std::vector<ComposedQuad> other;
        for (int i = 1; i < n; ++i) {
            const int f = ((frame - i) % n + n) % n;
            other.clear();
            buildQuads(action, f, other);
            if (framesReady(other, false, true) && !found && f < frame % n) {
                quads = other;
                found = true;
            }
        }
        if (!found) return;
    }
    drawQuads(sb, quads, x, y, scale);
}

void CharacterActor::render(SpriteBatch& sb, float x, float y, float pxPerWorldUnit, u8 dir,
                            double time) {
    if (!ready() || act_[0]->actions().empty()) return;
    (void)time;
    std::vector<ComposedQuad> quads;
    buildQuads(dir & 7, 0, quads);  // RO idle motion: action index == direction (0..7)

    // Size the ~92px body to a fixed world height (see kWorldPerPx) so the
    // character is correctly proportioned to the map at any zoom/resolution.
    const float scale = pxPerWorldUnit * kWorldPerPx;

    // Anchor the FEET (body bbox bottom) at (x,y) and centre on the body, so the
    // character stands on the projected ground cell regardless of head/equipment.
    float feet = 0.0f, left = 1e9f, right = -1e9f;
    for (const ComposedQuad& q : quads) {
        if (q.part != 0) continue;  // body only: head/equipment must not move the feet
        feet = std::max(feet, q.y + q.h);
        left = std::min(left, q.x);
        right = std::max(right, q.x + q.w);
    }
    const float cx = (left <= right) ? (left + right) * 0.5f : 0.0f;
    drawQuads(sb, quads, x - cx * scale, y - feet * scale, scale);
}

int CharacterActor::actionFrames(int action) const {
    if (!ready() || action < 0 || action >= static_cast<int>(act_[0]->actions().size())) return 0;
    return static_cast<int>(act_[0]->actions()[action].frames.size());
}

double CharacterActor::actionDelayMs(int action) const {
    if (!ready() || action < 0 || action >= static_cast<int>(act_[0]->actions().size())) return 150.0;
    const float d = act_[0]->actions()[action].delay;
    return d > 0.0f ? d * 25.0 : 150.0;
}

double CharacterActor::attackHitSecs(float pcFrame) const {
    if (!ready() || act_[0]->actions().empty()) return 0.0;
    const int action = (isPlayer_ ? attackMotion_ : 2) * 8;
    if (action >= static_cast<int>(act_[0]->actions().size())) return 0.0;
    const ActAction& aa = act_[0]->actions()[action];
    const int nf = std::max(1, static_cast<int>(aa.frames.size()));
    double frame;
    if (isPlayer_) {
        frame = std::min<double>(pcFrame, std::max(nf - 1, 0));
    } else {
        frame = nf - (nf != 1 ? 2 : 1);
        const auto& events = act_[0]->events();
        for (int i = 0; i < static_cast<int>(aa.frames.size()); ++i) {
            const int e = aa.frames[i].eventId;
            if (e >= 0 && e < static_cast<int>(events.size()) && events[e].name == "atk") { frame = i; break; }
        }
    }
    const double delayMs = (aa.delay > 0.0f ? aa.delay * 25.0 : 150.0) * attackScale_;
    return frame * delayMs / 1000.0;
}

double CharacterActor::attackMotionSecs() const {
    if (!ready() || act_[0]->actions().empty()) return 0.0;
    const int action = (isPlayer_ ? attackMotion_ : 2) * 8;
    if (action >= static_cast<int>(act_[0]->actions().size())) return 0.0;
    const ActAction& aa = act_[0]->actions()[action];
    const int nf = std::max(1, static_cast<int>(aa.frames.size()));
    const double delayMs = (aa.delay > 0.0f ? aa.delay * 25.0 : 150.0) * attackScale_;
    return nf * delayMs / 1000.0;
}

double CharacterActor::effectFrameTime(int action, int frame) const {
    const int nf = actionFrames(action);
    if (nf <= 0) return 0.0;
    const ActAction& group = act_[0]->actions()[(action / 8) * 8];
    const double delayMs = group.delay > 0.0f ? group.delay * 25.0 : 150.0;
    const int nf0 = std::max(1, static_cast<int>(group.frames.size()));
    // renderWorld: frame = floor(fmod(t, nf0 * delay) / (nf0 * delay) * nf); the middle of the wanted frame
    return (static_cast<double>(frame) + 0.5) / nf * nf0 * delayMs / 1000.0;
}

namespace {
// One part of a figure in the sun's shadow map: the same picture on a card that stands upright, square to the sun.
void castShadow(const WorldSpritePass& pass, bgfx::TextureHandle tex, u32 flags, const Vec3& feet, float xL, float xR, float yT,
                float yB, float uL, float uR) {
    if (bgfx::getAvailTransientVertexBuffer(4, *pass.layout) < 4 || bgfx::getAvailTransientIndexBuffer(6) < 6) return;
    struct V {
        f32 x, y, z, u, v;
        u32 abgr;
    };
    const float turn = dot(g_look.across, pass.right) < 0.0f ? -1.0f : 1.0f;  // its left stays on the left
    const auto at = [&](float x, float y, float u, float v) {
        const Vec3 p = feet + g_look.across * (turn * x);
        return V{p.x, p.y + y, p.z, u, v, 0xffffffffu};
    };
    bgfx::TransientVertexBuffer tvb;
    bgfx::TransientIndexBuffer tib;
    bgfx::allocTransientVertexBuffer(&tvb, 4, *pass.layout);
    bgfx::allocTransientIndexBuffer(&tib, 6);
    V* v = reinterpret_cast<V*>(tvb.data);
    v[0] = at(xL, yT, uL, 0.0f), v[1] = at(xR, yT, uR, 0.0f), v[2] = at(xR, yB, uR, 1.0f), v[3] = at(xL, yB, uL, 1.0f);
    static constexpr u16 kQuad[6] = {0, 1, 2, 0, 2, 3};
    std::memcpy(tib.data, kQuad, sizeof(kQuad));
    bgfx::setVertexBuffer(0, &tvb);
    bgfx::setIndexBuffer(&tib);
    bgfx::setTexture(0, pass.sampler, tex, flags);
    const float none[4] = {};
    if (bgfx::isValid(pass.bias)) bgfx::setUniform(pass.bias, none);
    bgfx::setState(BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS);
    bgfx::submit(g_look.view, pass.shadowProgram);
}
}  // namespace

void CharacterActor::renderWorld(const WorldSpritePass& pass, const Vec3& feetWorld, u8 dir,
                                 Anim anim, double time, double animStart, float depthBias,
                                 float alpha, float sizeScale, bool originAnchor, bool additive,
                                 bool onTop, bool flat, float roll, const Vec3& envLight,
                                 bool interpolate) {
    if (!ready() || act_[0]->actions().empty() || !bgfx::isValid(pass.program) || !pass.layout)
        return;
    // RO action index = motion*8 + dir. Walk = motion 1 for every actor. A composed PC
    // body uses idleMotion_ at rest (4/READYFIGHT when armed, so the weapon shows; 0 when
    // bare-handed) and attackMotion_ to swing (the ATTACK1/2/3 variant the weapon draws);
    // a monster/NPC idles at 0 and attacks at motion 2. The head/headgear/weapon use the
    // same action+frame to stay anchored to the body.
    // Player body action indices (S.'s authoritative table for this sprite set): 0 idle, 1 walk, 2 sit,
    // 3 pickup, 4 ready/standby (held up to 5s after an attack), 6 hurt, 8 dead, 10 bare-hand attack,
    // 11 weapon attack, 12 non-attack cast. Monsters/NPCs keep their own (walk 1, attack 2, hurt/dead).
    const int motion = (anim == Anim::Walk)     ? 1
                       // Attack action is PER-WEAPON (roBrowser WeaponAction: index -> [ATTACK1 5, ATTACK2
                       // 10, ATTACK3 11]; unarmed->5, bow/sword->10, spear->11). attackMotion_ detects the
                       // right one from the weapon's ACT; a fixed 11 broke bow anims like Double Strafe (S.).
                       : (anim == Anim::Attack) ? (isPlayer_ ? attackMotion_ : perfMotion_ >= 0 ? perfMotion_ : 2)
                       : (anim == Anim::Cast)   ? (isPlayer_ ? 12 : 2)
                       : (anim == Anim::Ready)  ? (isPlayer_ ? 4 : idleMotion_)
                       : (anim == Anim::Hurt)   ? (isPlayer_ ? 6 : 3)
                       : (anim == Anim::Sit)    ? 2
                       : (anim == Anim::Dead)   ? (isPlayer_ ? 8 : 4)
                       : (anim == Anim::Frozen) ? (isPlayer_ ? 9 : idleMotion_)  // rbl FREEZE2 (PC 9; a mob keeps its idle)
                       : (anim == Anim::Idle)   ? (isPlayer_ ? 0 : idleMotion_)  // player idles relaxed (0)
                                                : 0;
    int action = motion * 8 + (dir & 7);
    const int nActions = static_cast<int>(act_[0]->actions().size());  // >=1 (checked above)
    if (action >= nActions)
        action = (dir & 7) % nActions;  // motion group absent -> idle dir, wrapped into range

    // Frame timing from the ACT per-action delay, mirroring roBrowser: the stored delay
    // float is milliseconds-per-frame / 25, so ms = delay*25 (default 150ms when a file
    // predates per-action delays). Idle and Sit hold frame 0 (RO's idle body is static
    // bar the head's doridori); Walk loops on a continuous clock so it never hitches
    // between move segments; Attack/Hurt/Dead play ONCE from `animStart` and clamp to
    // the last frame — so a swing runs front-to-back in step with the body (the weapon
    // layer rides the very same frame, no longer starting mid-swing on a stray frame)
    // and a corpse freezes on its final death frame.
    const ActAction& aa = act_[0]->actions()[action];  // current facing: frames/nf come from here
    // A looping MONSTER anim (falcon idle/flight, poring bounce, ...) must play at the SAME rate in every
    // facing (S.: "во всех ракурсах должно быть одинаково"). RO ACT stores a per-direction delay, so
    // different facings hitched / ran at different speeds. Take the delay from DIRECTION 0 of this motion
    // (action rounded down to a multiple of 8) for looping non-player anims, so all 8 facings are uniform.
    const bool monLoopAnim = !isPlayer_ && (anim == Anim::Walk || anim == Anim::Idle || anim == Anim::Effect);
    const float refDelay = monLoopAnim ? act_[0]->actions()[(action / 8) * 8].delay : aa.delay;
    float delayMs = (refDelay > 0.0f) ? refDelay * 25.0f : 150.0f;
    if (anim == Anim::Attack) delayMs *= attackScale_;  // the swing runs at the attack's speed (attackMT / 432)
    // Walk frames follow the ground walked, as the client's CGameActor::ProcessMotionWithDist (rbl EntityRender
    // calcAnimation): frame = floor(cells * 5 * 0.37 * 4 / speed) % frames, speed = the action's ACT factor (>= 1),
    // the count restarting with each walk. The feet's XZ moves 0.5 world per GAT cell. Not for the shared cart
    // sprite (holdIdle_), which keeps the clock. A jump of more than 3 cells (a snap / warp) is not walked.
    const bool walkByDist = anim == Anim::Walk && !holdIdle_;
    const bool ghost = ghostWalkDist_ >= 0.0;  // an afterimage: its own walked distance, the actor's left alone
    if (walkByDist && !ghost) {
        if (!walking_) walkDist_ = 0.0;
        else {
            const float dx = feetWorld.x - lastFeetX_, dz = feetWorld.z - lastFeetZ_;
            const double cells = std::sqrt(static_cast<double>(dx) * dx + static_cast<double>(dz) * dz) * 2.0;
            if (cells < 3.0) walkDist_ += cells;
        }
        lastFeetX_ = feetWorld.x, lastFeetZ_ = feetWorld.z;
    }
    if (!ghost) walking_ = walkByDist;
    const int nf = static_cast<int>(aa.frames.size());
    int frame = 0;
    // A PC body and any Sit hold frame 0 (the RO idle body is static bar the head's
    // doridori), but a MONSTER animates its idle in place — poring bounces, a familiar
    // flaps its wings — so a mob's Idle loops like Walk/Effect (roBrowser plays the idle
    // action for non-PC entities). Attack/Hurt/Dead play once from animStart and clamp.
    // holdIdle_ (the merchant cart): a non-player companion that must FREEZE when the owner stands
    // still — RO spins the pushcart wheels only while walking (S.: "телега крутит колёсами стоя").
    const bool holds = anim == Anim::Sit || anim == Anim::Frozen || (anim == Anim::Idle && isPlayer_) ||
                       (anim == Anim::Ready && isPlayer_) ||
                       (anim == Anim::Idle && holdIdle_);   // cart idle = static
    const bool loops = anim == Anim::Walk || anim == Anim::Effect || anim == Anim::Cast ||
                       (anim == Anim::Idle && !isPlayer_ && !holdIdle_);  // mob idle animates; cart doesn't
    // Frame interpolation (S., opt-in): frac is the sub-frame progress toward frameNext; when off it
    // stays 0 (frameNext<0), so buildQuads reproduces the exact snap behaviour.
    const bool doInterp = interpolate || frameInterp_;
    float frac = 0.0f;
    int frameNext = -1;
    if (nf > 0 && !holds) {
        if (walkByDist) {
            const double phase = (ghost ? ghostWalkDist_ : walkDist_) * 7.4 / std::max(1.0, static_cast<double>(aa.delay > 0.0f ? aa.delay : 6.0f));
            frame = static_cast<int>(phase) % nf;
            if (doInterp && nf > 1) { frac = static_cast<float>(phase - std::floor(phase)); frameNext = (frame + 1) % nf; }
        } else if (loops && monLoopAnim) {
            // Uniform loop for a monster: every facing completes its whole cycle in the SAME wall-clock
            // time -- the loop PERIOD is fixed from direction 0 (nf0 frames * dir-0 delay) and the current
            // facing's `nf` frames are spread evenly across it. Fixes facings that have MORE frames looking
            // slower even after the per-frame delay was unified (S.: "на диагональном виде сзади сокол
            // медленно крыльями машет"). Also keeps the loop-boundary wrap (%nf) so no hitch.
            const int nf0 = std::max(1, static_cast<int>(act_[0]->actions()[(action / 8) * 8].frames.size()));
            const double periodMs = std::max(1.0, static_cast<double>(nf0) * delayMs);
            const double loopPos = std::fmod(time * 1000.0, periodMs) / periodMs;  // 0..1 within the period
            const double fpos = loopPos * nf;                                       // 0..nf
            frame = static_cast<int>(fpos) % nf;
            if (doInterp && nf > 1) { frac = static_cast<float>(fpos - std::floor(fpos)); frameNext = (frame + 1) % nf; }
        } else if (loops) {  // continuous loop (players etc.): per-frame-delay clock
            const double phase = delayMs > 0.0f ? time * 1000.0 / delayMs : 0.0;
            frame = static_cast<int>(phase) % nf;
            // Wrap the interp target: after the LAST frame a continuous loop returns to frame 0, not
            // frame nf (out of range). Without the %nf the loop boundary interpolated to an invalid
            // frame every cycle -> a periodic hitch on looping sprites (S.: "анимация у сокола
            // подтормаживает"; also poring idle / torch flames).
            if (doInterp && nf > 1) { frac = static_cast<float>(phase - std::floor(phase)); frameNext = (frame + 1) % nf; }
        } else {
            const double elapsedMs = (time - animStart) * 1000.0;
            const double fp = delayMs > 0.0f ? elapsedMs / delayMs : 0.0;
            const int f = static_cast<int>(fp < 0.0 ? 0.0 : fp);
            frame = std::min(f, nf - 1);  // play once, then hold the last frame
            if (doInterp && frame < nf - 1) { frac = static_cast<float>(fp - std::floor(fp)); frameNext = frame + 1; }
        }
    }
    if (frameSounds_ && nf > 0) {
        // every frame passed since the last render (a frame skipped at a high attack speed still sounds), from the
        // action's first when it changed; a loop's wrap goes round
        const auto& events = act_[0]->events();
        const auto emit = [&](int f) {
            const int e = aa.frames[static_cast<std::size_t>(f)].eventId;
            if (e >= 0 && e < static_cast<int>(events.size()) && !events[static_cast<std::size_t>(e)].name.empty() &&
                pendingSounds_.size() < 8)
                pendingSounds_.push_back(events[static_cast<std::size_t>(e)].name);
        };
        // a once-played pose started again (another swing) counts as a new action; the same pose turned to another
        // facing (action / 8 the same) does not (S. 20.12: a mob's death cry came a second time, a moment later)
        if (soundAction_ < 0 || action / 8 != soundAction_ / 8 || (!loops && animStart != soundStart_)) {
            for (int f = 0; f <= frame && f < nf; ++f) emit(f);
        } else if (frame != soundFrame_ && soundFrame_ >= 0) {
            if (frame > soundFrame_) for (int f = soundFrame_ + 1; f <= frame; ++f) emit(f);
            else if (loops) {
                for (int f = soundFrame_ + 1; f < nf; ++f) emit(f);
                for (int f = 0; f <= frame; ++f) emit(f);
            }
        }
        soundAction_ = action, soundFrame_ = frame, soundStart_ = animStart;
    }
    std::vector<ComposedQuad> quads;
    syncNow_ = time, syncStart_ = animStart;
    buildQuads(action, frame, quads, frameNext, frac);
    // Shield (part 6) is drawn ONLY during an attack swing or a defensive flinch, not while walking or
    // standing (S.: "при ходьбе щит не должен показываться, только во время атаки/защиты").
    if (anim != Anim::Attack && anim != Anim::Hurt)
        quads.erase(std::remove_if(quads.begin(), quads.end(),
                                   [](const ComposedQuad& q) { return q.part == 6; }),
                    quads.end());

    // The frames are prepared on the workers: until they are here the old look, or the pose drawn last, stays on screen.
    // A unit (or an effect's action) not drawn before waits for them.
    const bool clock = frameClockRuns();
    const bool lit = bgfx::isValid(pass.litProgram) && !additive && pass.lightTS[3] > 0.001f;
    bool holding = false;
    if (clock && !framesReady(quads, lit, false)) {
        if (prev_) {
            prev_->dye_ = dye_;
            prev_->renderWorld(pass, feetWorld, dir, anim, time, animStart, depthBias, alpha, sizeScale, originAnchor,
                               additive, onTop, flat, roll, envLight, interpolate);
            pickHiY_ = prev_->pickHiY_, pickLoY_ = prev_->pickLoY_, pickHalfW_ = prev_->pickHalfW_;
            return;
        }
        if (held_.quads.empty() || (anim == Anim::Effect && held_.action != action) || !framesReady(held_.quads, lit, false))
            return;
        holding = true;
        quads = held_.quads;
    } else {
        prev_.reset();
    }

    // Vertical anchor (feetPx) must stay constant as the camera spins the unit through its 8 facing
    // sprites, or a standing unit bobs up and down by the per-direction difference in the body's
    // lowest pixel (S.: "нпц под разными углами отрисованы на разной высоте" — Prontera guards).
    // Measure the feet from the SOUTH-facing (dir 0) body of the SAME motion+frame: the default
    // camera looks south, so feetPx there is unchanged (heights S. already approved stay put) while
    // every rotated facing now grounds to that same height. The walk bounce (frame) is preserved.
    // Death anchors its feet to FRAME 0, not the current frame: a monster's death frames squash the
    // body downward (its lowest pixel drops, so per-frame re-grounding would shove the whole billboard
    // UP to keep that pixel on the ground -> the corpse "climbs" into the air instead of collapsing,
    // S.: "остатки взлетают а потом растворяются"). A fixed frame-0 anchor lets the squash play down.
    const int feetFrame = (anim == Anim::Dead) ? 0 : frame;
    float feetPx = held_.feetPx;
    if (!holding) {
        feetPx = 0.0f;
        int refAction = motion * 8;  // same motion group, direction 0
        if (refAction >= nActions) refAction = 0;
        if (riding_) {
            // Peco mount: ground by the CONTENT bottom (lowest opaque pixel), taken as the LOWEST
            // extent across all dir-0 frames of this motion, so the mounted char stands on ONE steady
            // line and never bobs. Grounding by bbox bottom (q.y+q.h) made it "jump" while walking —
            // the peco frames pad transparent space below the feet differently front/back/mid-step, so
            // the bbox drifted even though the drawn feet did not (S.: "спрайт чара на пеко прыгает").
            const int rfN = (refAction < nActions)
                                ? static_cast<int>(act_[0]->actions()[refAction].frames.size())
                                : 1;
            feetPx = ridingGroundPx(refAction, rfN);
        } else if (refAction == action && feetFrame == frame) {
            for (const ComposedQuad& q : quads)
                if (q.part == 0) feetPx = std::max(feetPx, q.y + q.h);
        } else {
            std::vector<ComposedQuad> ref;
            buildQuads(refAction, feetFrame, ref);
            for (const ComposedQuad& q : ref)
                if (q.part == 0) feetPx = std::max(feetPx, q.y + q.h);
        }
    }
    // Horizontal/vertical SPAN from the actual facing, for the centre and the mouse pick box.
    float left = 1e9f, right = -1e9f;
    float topPx = 1e9f, botPx = -1e9f;  // true (unclamped) vertical span, for the pick box
    for (const ComposedQuad& q : quads) {
        if (q.part != 0) continue;
        left = std::min(left, q.x);
        right = std::max(right, q.x + q.w);
        topPx = std::min(topPx, q.y);
        botPx = std::max(botPx, q.y + q.h);
    }
    // Pin the sprite's horizontal anchor on the ACT origin (0,0), NOT the per-facing body
    // bbox centre. The origin is the actual feet/pivot and is stable across the 8 facing
    // sprites, whereas the bbox centre shifts a few px from one facing to the next; recentring
    // on it made a STATIONARY unit orbit its own cell as spinning the camera cycled the facing
    // sprite (S.: "когда камеру крутишь, нпц крутится по радиусу, точка привязки сбоку"). roBrowser
    // draws each layer at L.x from the anchor with no recentre — this matches it. The vertical
    // still stands the unit on its feet (feetPx) so heights are unchanged.
    float cx = 0.0f;
    // An effect sprite also drops the feet-stand so it lands exactly where the map author placed
    // it (the brazier bowl) with its designed lean — the way roBrowser draws effects.
    if (originAnchor) feetPx = 0.0f;
    // Record the drawn body extent (world units, relative to feetWorld) for mouse picking.
    // Mirrors the draw's vertical map worldY(pixelY) = (feetPx - pixelY) * wpx: the body
    // bottom (botPx) lands at feetWorld for a grounded unit and ABOVE it for a floating mob
    // (drainliar), and the top (topPx) gives the sprite height. pickActor sizes the click box
    // to this so the hittable region equals the image, not a box pinned to the ground cell.
    if (!originAnchor && left <= right) {
        const float wpx = kWorldPerPx * sizeScale;
        pickHiY_ = (feetPx - topPx) * wpx;
        pickLoY_ = (feetPx - botPx) * wpx;
        pickHalfW_ = std::max(std::fabs(left - cx), std::fabs(right - cx)) * wpx;
    }

    struct V {
        f32 x, y, z, u, v;
        u32 abgr;
    };
    // LEQUAL (not LESS) so coplanar parts drawn in back-to-front order (body, head,
    // headgear, weapon) each pass against the equal depth of the one below and layer
    // correctly, and so feet sharing the ground's depth aren't clipped — no base
    // depth bias is needed for that any more. The remaining bias is per-CALL
    // (`depthBias`): 0 makes buildings honestly occlude the sprite, which every unit
    // (NPCs/mobs and the own player alike) now uses so nobody shows through walls.
    // A fading corpse (alpha < 1) alpha-blends and does NOT write depth/alpha, so it
    // dissolves cleanly; a normal sprite stays opaque and depth-writing as before.
    const bool fading = alpha < 0.999f;
    // Pick the blend/depth state. additive: glow blend for flame/light effects (depth-tested so
    // geometry in front still hides it, no Z write). onTop: feet visible from the camera -> draw
    // over the whole world (DEPTH_TEST_ALWAYS, no Z write) so the head never clips into a wall the
    // actor stands in front of and doesn't pollute other actors' feet-occlusion tests. fading: a
    // dying corpse alpha-blends without depth/Z write so it dissolves cleanly. (These cases are
    // mutually exclusive in practice — effects pass additive, actors pass onTop, corpses fade.)
    const u64 state =
        fading     ? (BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LEQUAL | BGFX_STATE_BLEND_ALPHA)
        : additive ? (BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LEQUAL | BGFX_STATE_BLEND_ADD)
        // onTop draws over the world (ALWAYS) so the sprite never clips into a wall it stands in front
        // of -- but it must STILL WRITE_Z at its true depth, or skill particles drawn afterwards have no
        // character depth to test against and bleed THROUGH the char (S.: "эффекты просвечиваются через
        // чаров"). Writing depth here doesn't change the color (ALWAYS still draws over walls).
        : onTop    ? (BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z |
                      BGFX_STATE_DEPTH_TEST_ALWAYS)
                   : (BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z |
                      BGFX_STATE_DEPTH_TEST_LEQUAL);
    // A negligible per-layer tie-breaker kept as a safety net for part order; far too
    // small to lift a sprite in front of a building.
    constexpr float kLayerBias = 0.0008f;
    // flat (a misnomer now): stand the quad UPRIGHT — its "up" is world +Y, its "right" follows the
    // camera horizontally — so a warp portal STANDS vertically and faces you, instead of lying flat
    // on the floor or tilting back with the camera pitch (S.: "повернуть по x/y, чтобы вверх встал, а
    // то плашмя лежит"). Otherwise it's a normal camera billboard (tilts with pass.up).
    Vec3 R = pass.right;
    Vec3 U = flat ? Vec3{0.0f, 1.0f, 0.0f} : pass.up;
    // Roll the billboard within its own plane (the flying arrow points along its flight).
    // Rotation of the camera basis keeps it a right-handed pair, so winding is preserved.
    if (roll != 0.0f) {
        const float cs = std::cos(roll), sn = std::sin(roll);
        const Vec3 R0 = R, U0 = U;
        R = Vec3{R0.x * cs + U0.x * sn, R0.y * cs + U0.y * sn, R0.z * cs + U0.z * sn};
        U = Vec3{U0.x * cs - R0.x * sn, U0.y * cs - R0.y * sn, U0.z * cs - R0.z * sn};
    }
    // Feet sit exactly on the world cell; the vs_sprite3d shader applies a
    // clip-space depth bias so the flat sprite doesn't clip into adjacent models
    // (no world-space nudge needed, so no positional offset or float).
    const Vec3 O = feetWorld;
    auto world = [&](float xi, float yj) -> Vec3 {
        return {O.x + R.x * xi + U.x * yj, O.y + R.y * xi + U.y * yj, O.z + R.z * xi + U.z * yj};
    };

    // The lamps and torches near by, at the figure's middle; weaker in full daylight, where a flame is hardly seen
    LightProbe lamps;
    if (!additive && pass.points && !pass.points->empty()) {
        lamps = probeLights(*pass.points, O + U * (1.2f * sizeScale));
        const float day = std::clamp(0.3f * envLight.x + 0.59f * envLight.y + 0.11f * envLight.z, 0.0f, 1.0f);
        const Vec3 F = cross(R, U);  // to the camera
        for (Vec4& c : lamps.ch) {
            const Vec3 d{c.x, c.y, c.z};
            const float k = 1.2f - 0.7f * day;
            c = Vec4{dot(d, R) * k, dot(d, U) * k, dot(d, F) * k, c.w * k};
        }
    }

    // Its shadow in the sun's map: what stands on the ground and is whole
    const bool casts = g_look.on && bgfx::isValid(pass.shadowProgram) && pass.view == 0 && !additive && !fading && !flat &&
                       !originAnchor && roll == 0.0f && anim != Anim::Effect &&
                       std::hypot(O.x - g_look.centre.x, O.z - g_look.centre.z) < g_look.half * 1.42f + 4.0f;
    // Each composed layer becomes a camera-facing quad on the actor's billboard
    // plane (feet at the world cell), sized in world units so perspective scales
    // it and the map depth-buffer occludes it. fs_sprite3d alpha-cuts + fades the sprite.
    for (usize qi = 0; qi < quads.size(); ++qi) {
        const ComposedQuad& q = quads[qi];
        Texture& t = frameTex(q.part, q.sprIndex, q.indexed);
        if (!t.valid()) continue;
        const float wpx = kWorldPerPx * sizeScale;  // sizeScale enlarges effects (warp portal)
        const float xL = (q.x - cx) * wpx, xR = (q.x + q.w - cx) * wpx;
        const float yT = (feetPx - q.y) * wpx, yB = (feetPx - (q.y + q.h)) * wpx;
        const Vec3 tl = world(xL, yT), tr = world(xR, yT), br = world(xR, yB), bl = world(xL, yB);
        const float uL = q.mirror ? 1.0f : 0.0f, uR = q.mirror ? 0.0f : 1.0f;

        if (bgfx::getAvailTransientVertexBuffer(4, *pass.layout) < 4 ||
            bgfx::getAvailTransientIndexBuffer(6) < 6)
            continue;
        bgfx::TransientVertexBuffer tvb;
        bgfx::TransientIndexBuffer tib;
        bgfx::allocTransientVertexBuffer(&tvb, 4, *pass.layout);
        bgfx::allocTransientIndexBuffer(&tib, 6);
        V* vd = reinterpret_cast<V*>(tvb.data);
        // The ACT layer carries an RGBA tint (q.r/g/b/a) that RO multiplies onto the sprite —
        // e.g. drainliar.act tints the purple sprite RED (250,69,96), type-bug greens, etc. Feed
        // it as the vertex colour so fs_sprite3d multiplies the texel by it. White
        // (255,255,255,255 — the vast majority of layers) is identity, so only genuinely tinted
        // mobs recolour; PCs/effects are unchanged. (S.: "use the act files, the mouse is red".)
        // Dim the sprite by the ground cell's environment light (#118): a char/mob in a building's
        // shadow darkens. Not for additive effects (they're emissive). Default white = identity.
        const bgfx::TextureHandle colour = t.handle();
        const Texture* relief = lit ? &frameNrmTex(q.part, q.sprIndex, q.indexed) : nullptr;
        if (relief && !relief->valid()) relief = nullptr;
        // without the relief the lamps go into the vertex colour, evenly
        const Vec3 env = relief ? envLight
                                : Vec3{envLight.x + lamps.ch[0].w, envLight.y + lamps.ch[1].w, envLight.z + lamps.ch[2].w};
        u8 cr = q.r, cg = q.g, cb = q.b;  // NB: tr/br/tl/bl are the quad corners above — don't shadow them
        if (!additive) {
            cr = static_cast<u8>(std::clamp(static_cast<float>(q.r) * env.x, 0.0f, 255.0f));
            cg = static_cast<u8>(std::clamp(static_cast<float>(q.g) * env.y, 0.0f, 255.0f));
            cb = static_cast<u8>(std::clamp(static_cast<float>(q.b) * env.z, 0.0f, 255.0f));
        }
        const u32 col = (static_cast<u32>(q.a) << 24) | (static_cast<u32>(cb) << 16) |
                        (static_cast<u32>(cg) << 8) | static_cast<u32>(cr);
        vd[0] = {tl.x, tl.y, tl.z, uL, 0.0f, col};
        vd[1] = {tr.x, tr.y, tr.z, uR, 0.0f, col};
        vd[2] = {br.x, br.y, br.z, uR, 1.0f, col};
        vd[3] = {bl.x, bl.y, bl.z, uL, 1.0f, col};
        u16* id = reinterpret_cast<u16*>(tib.data);
        id[0] = 0; id[1] = 1; id[2] = 2; id[3] = 0; id[4] = 2; id[5] = 3;
        // Scale the bias with zoom: a fixed clip-space bias is a fixed NDC shift, which
        // at distance (zoomed out) becomes a large WORLD-depth pull. Shrinking it with
        // zoom keeps the world-depth offset (the own-player "always visible" lift)
        // roughly constant. Part order survives.
        // Bias by the DRAW-ORDER index (qi), NOT the part id: buildQuads already emits the layers
        // back-to-front for THIS facing — including the shield BEFORE the body for the back/side
        // octants (roBrowser `behind`, dir 2..5). Biasing by q.part instead put the shield (part 6)
        // permanently nearest the camera, so with depth-write LEQUAL the body failed the test behind
        // it and the shield drew OVER the char's back — worst at max zoom where the world-depth pull
        // is largest (S.: "щит рисуется поверх чара при виде сзади"). Index bias matches painter order.
        const float biasVec[4] = {
            (depthBias + static_cast<float>(qi) * kLayerBias) * pass.biasScale, 0.0f, 0.0f, 0.0f};
        // Objects (character/NPC/mob sprite) filter from Setup Video (#104): 0=point, else linear.
        const u32 oFlags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP |
                           (g_objectFilterMode == 0 ? BGFX_SAMPLER_POINT : 0u);
        if (casts) castShadow(pass, t.handle(), oFlags, O, xL, xR, yT, yB, uL, uR);
        bgfx::setVertexBuffer(0, &tvb);
        bgfx::setIndexBuffer(&tib);
        bgfx::setTexture(0, pass.sampler, colour, oFlags);
        if (bgfx::isValid(pass.bias)) bgfx::setUniform(pass.bias, biasVec);
        // Always set the fade (the fs_sprite3d shader reads it): 1.0 for a living actor
        // keeps it byte-for-byte opaque, < 1.0 dissolves a dying corpse.
        if (bgfx::isValid(pass.fade)) {
            const float fadeVec[4] = {alpha, dye_.x, dye_.y, dye_.z};
            bgfx::setUniform(pass.fade, fadeVec);
        }
        bgfx::setState(state);
        // Lit-sprite path (S.: sprite relief): non-additive quads with a valid luminance-derived
        // normal map draw through fs_spritelit (normal on slot 1, sun dir as a uniform). Additive
        // quads (effects) are emissive and keep the plain shader; strength 0 also keeps it.
        if (relief) {
            bgfx::setTexture(1, pass.nrmSampler, relief->handle(), oFlags);
            // a mirrored quad shows its relief mirrored: the light turned the same way, or the lit side would jump
            // from one side to the other as the figure turns
            const float turn = q.mirror ? -1.0f : 1.0f;
            const float light[4] = {turn * pass.lightTS[0], pass.lightTS[1], pass.lightTS[2], pass.lightTS[3]};
            if (bgfx::isValid(pass.lightUniform)) bgfx::setUniform(pass.lightUniform, light);
            if (bgfx::isValid(pass.pointUniform)) {
                float points[12];
                for (int c = 0; c < 3; ++c) {
                    const Vec4& l = lamps.ch[c];
                    points[c * 4] = turn * l.x, points[c * 4 + 1] = l.y, points[c * 4 + 2] = l.z, points[c * 4 + 3] = l.w;
                }
                bgfx::setUniform(pass.pointUniform, points, 3);
            }
            if (bgfx::isValid(pass.rimUniform)) {  // the bright edge towards the sun: one of the sprite's pixels that way
                const float rx = pass.lightTS[0], ry = pass.lightTS[1], rl = std::max(std::sqrt(rx * rx + ry * ry), 1e-3f);
                const bool on = pass.rim && g_sunRim && !g_gpuTest.without(GpuTest::Rim) && q.w > 1.0f && q.h > 1.0f;
                const float rim[4] = {on ? 0.45f : 0.0f, turn * rx / rl / std::max(q.w, 1.0f), -ry / rl / std::max(q.h, 1.0f), 0.0f};
                bgfx::setUniform(pass.rimUniform, rim);
            }
            bgfx::submit(pass.view, pass.litProgram);
            continue;
        }
        bgfx::submit(pass.view, pass.program);
    }
    if (!clock || holding || ghost) return;
    held_.quads.swap(quads);
    held_.feetPx = feetPx;
    held_.action = action;
    if (aheadAction_ == action && (aheadFrame_ == frame || anim == Anim::Effect)) return;
    // the frames that come next, asked before they are due: all of an effect's action, else the next two
    const bool fresh = aheadAction_ != action;
    aheadAction_ = action, aheadFrame_ = frame;
    if (nf < 2 || holds) return;
    const int n = anim == Anim::Effect ? nf - 1 : std::min(nf - 1, fresh ? 2 : 1);
    for (int i = 1; i <= n; ++i) {
        if (!loops && frame + i >= nf) break;
        std::vector<ComposedQuad> next;
        buildQuads(action, (frame + i) % nf, next);
        framesReady(next, lit, true);
    }
}

// External-linkage setter (declared in CharacterActor.hpp, called by Application). Defined OUT of the
// file's anonymous namespace so it isn't internal; reaches the anon-namespace s_jobResolver by name.
void setJobSpriteResolver(std::function<std::string(u16)> f) { s_jobResolver = std::move(f); }

// Same pattern for uaRO.exe's clothes-palette and body-sprite name tables (declared in CharacterActor.hpp).
void setBodyPaletteTable(std::vector<std::string> table) { s_bodyPalTable = std::move(table); }
void setBodySpriteTable(std::vector<std::string> table) { s_bodySprTable = std::move(table); }

} // namespace uaro
