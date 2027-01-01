// The build calculator: see BuildCalc.hpp. The names in the comments are the server's functions.
#include "resource/BuildCalc.hpp"

#include "resource/CalcSkillIds.hpp"
#include "resource/EmbeddedReference.hpp"
#include "resource/EmbeddedSkillTree.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace uaro::calc {

namespace {
enum { RC_FORMLESS, RC_UNDEAD, RC_BRUTE, RC_PLANT, RC_INSECT, RC_FISH, RC_DEMON, RC_DEMIHUMAN, RC_ANGEL, RC_DRAGON, RC_BOSS, RC_NONBOSS, RC_N };
enum { E_NEUTRAL, E_WATER, E_EARTH, E_FIRE, E_WIND, E_POISON, E_HOLY, E_DARK, E_GHOST, E_UNDEAD, E_N };
enum { W_FIST, W_DAGGER, W_1HSWORD, W_2HSWORD, W_1HSPEAR, W_2HSPEAR, W_1HAXE, W_2HAXE, W_MACE, W_UNKNOWN, W_STAFF, W_BOW,
       W_KNUCKLE, W_MUSICAL, W_WHIP, W_BOOK, W_KATAR, W_REVOLVER, W_RIFLE, W_SHOTGUN, W_GATLING, W_GRENADE, W_HUUMA, W_N };
constexpr int kMasks[kPlaces] = {0x8, 0x80, 0x40, 0x4, 0x1, 0x200, 0x100, 0x10, 0x20, 0x2, 0x8000};
constexpr int kHeads = 0x301;
int typeOf(const ItemRow* w) {  // W_*; the two-handed staffs have the look 23, the server counts them as staffs
    return !w || w->type != 4 ? static_cast<int>(W_FIST) : w->view == W_N ? static_cast<int>(W_STAFF) : std::min<int>(w->view, W_HUUMA);
}
constexpr int kMaxDef = 99, kMinAmotion = 100, kCastDex = 150;  // conf/battle: max_def, max_aspd 190, castrate_dex_scale
constexpr int kStreakStep = 15, kStreakMax = 200;

template <class Row>
const Row* byId(const Row* rows, std::size_t n, u32 id) {
    const Row* it = std::lower_bound(rows, rows + n, id, [](const Row& r, u32 v) { return r.id < v; });
    return it != rows + n && it->id == id ? it : nullptr;
}
bool isGun(int w) { return w >= W_REVOLVER && w <= W_GRENADE; }
bool shoots(int w) { return w == W_BOW || isGun(w); }
int cap(i64 v, i64 lo, i64 hi) { return static_cast<int>(std::clamp(v, lo, hi)); }

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

// ---- what the equipment adds (struct map_session_data) --------------------------------------------------------------
struct Hand {
    int atk = 0, refine = 0, over = 0, ele = 0, star = 0;
    int addRace[RC_N] = {}, addEle[E_N] = {}, addSize[3] = {}, addRace2[16] = {};
    u32 ignoreRace = 0, ignoreEle = 0, ratioRace = 0, ratioEle = 0;
    std::map<int, int> addClass;
};
struct Sum {
    Hand right, left;
    int paramItems[6] = {}, paramCards[6] = {};
    int batk = 0, def = 0, def2 = 0, mdef = 0, mdef2 = 0, hit = 0, flee = 0, flee2 = 0, cri = 0, maxHp = 0, maxSp = 0;
    int hpRate = 100, spRate = 100, castRate = 100, delayRate = 100, atkRate = 100, matkRate = 100, matkAdd = 0;
    int criRate = 100, hitRate = 100, fleeRate = 100, flee2Rate = 100, defRate = 100, def2Rate = 100, mdefRate = 100, mdef2Rate = 100;
    int aspdAdd = 0, aspdRate = 1000;
    int arrowAtk = 0, arrowEle = 0, arrowCri = 0, arrowHit = 0, arrowRace[RC_N] = {}, arrowEleAdd[E_N] = {}, arrowSize[3] = {};
    int magicRace[RC_N] = {}, magicEle[E_N] = {}, magicSize[3] = {}, magicAtkEle[E_N] = {};
    std::map<int, int> magicClass, skillAtk, skillCast;
    int critRace[RC_N] = {};
    int ignoreDef[RC_N] = {}, ignoreMdef[RC_N] = {};
    u32 ignoreMdefRace = 0, ignoreMdefEle = 0;
    int doubleRate = 0, doubleAdd = 0, perfectHit = 0, perfectHitAdd = 0, longRate = 0, critAtk = 0, randomAdd = 0, randomPer = 0;
    int weaponAtk[W_N] = {}, weaponAtkRate[W_N] = {}, immuneBreak[E_N] = {};
    bool noSizeFix = false;
};

struct Run {  // one reading of everything worn
    const Build& b;
    Sum s;
    std::map<u16, int> skills;  // the character's and the ones its things give
    std::vector<Ignored> ignored;
    u64 usedCards = 0;          // cards a set has counted already (setitem_hash)
    // the thing whose script runs
    int refine = 0;
    int hand = 0;  // lr_flag: 0 right hand and the rest, 1 the left hand, 2 ammo
    bool card = false;
    u32 source = 0;
    JobKind kind;

    explicit Run(const Build& build) : b(build), skills(build.skills), kind(jobKind(build.job)) {}
    int skill(int id) const {
        const auto it = skills.find(static_cast<u16>(id));
        return it == skills.end() ? 0 : it->second;
    }
};

// where a thing worn at `place` is, as EQP_* bits
int spots(const Build& b, int place) {
    const ItemRow* it = item(b.worn[static_cast<usize>(place)].id);
    if (!it) return 0;
    if (place == kHandR) return it->loc & 0x22 ? (it->loc & 0x22) == 0x22 ? 0x22 : 0x2 : 0x2;
    if (place == kHeadLow || place == kHeadMid || place == kHeadTop) return it->loc & kHeads;
    return kMasks[place];
}
// The places in the order the server reads them: a thing of several places at its first one, once
std::vector<int> order(const Build& b) {
    std::vector<int> out;
    for (int i = 0; i < kAmmo; ++i)
        for (int p = 0; p < kAmmo; ++p)
            if (b.worn[static_cast<usize>(p)].id && spots(b, p) & kMasks[i] && std::find(out.begin(), out.end(), p) == out.end()) out.push_back(p);
    return out;
}

void bonus(Run& r, const std::string& n, const std::vector<i64>& a) {
    Sum& s = r.s;
    const int h = r.hand;
    const auto at = [&](usize i) { return i < a.size() ? static_cast<int>(a[i]) : 0; };
    const int v = at(0), k = at(0), x = at(1);
    Hand* const w = h == 0 ? &s.right : h == 1 ? &s.left : nullptr;
    const bool body = h != 2;  // not from ammo
    if (a.size() <= 1) {
        static const char* const kParam[6] = {"bstr", "bagi", "bvit", "bint", "bdex", "bluk"};
        for (int i = 0; i < 6; ++i)
            if (n == kParam[i]) {
                if (body) (r.card ? s.paramCards : s.paramItems)[i] += v;
                return;
            }
        const auto params = [&](std::initializer_list<int> which) {
            if (body)
                for (int i : which) (r.card ? s.paramCards : s.paramItems)[i] += v;
        };
        const auto add = [&](int& to, int by) { if (body) to += by; };
        if (n == "ballstats") params({0, 1, 2, 3, 4, 5});
        else if (n == "bagivit") params({1, 2});
        else if (n == "bagidexstr") params({1, 4, 0});
        else if (n == "batk") { if (w) w->atk = cap(w->atk + v, 0, 65535); }
        else if (n == "batk2") { if (w) w->refine = cap(w->refine + v, 0, 65535); }
        else if (n == "bbaseatk") { if (body) s.batk = cap(s.batk + v, 0, 65535); }
        else if (n == "bdef") add(s.def, v);
        else if (n == "bdef2") add(s.def2, v);
        else if (n == "bmdef") add(s.mdef, v);
        else if (n == "bmdef2") add(s.mdef2, v);
        else if (n == "bhit") (body ? s.hit : s.arrowHit) += v;
        else if (n == "bflee") add(s.flee, v);
        else if (n == "bflee2") add(s.flee2, v * 10);
        else if (n == "bcritical") (body ? s.cri : s.arrowCri) += v * 10;
        else if (n == "batkele") {
            if (v < 0 || v >= E_N) return;
            if (h == 2) { if (shoots(weaponType(r.b))) s.right.ele = v; else s.arrowEle = v; }
            else w->ele = v;
        }
        else if (n == "bmaxhp" || n == "bmaxsp") {
            int& m = n == "bmaxhp" ? s.maxHp : s.maxSp;
            if (body) m = v < 0 && m <= -v ? 1 : m + v;  // as the server: never below 1, so the order of the things matters
        }
        else if (n == "bmaxhprate") add(s.hpRate, v);
        else if (n == "bmaxsprate") add(s.spRate, v);
        else if (n == "bcastrate") add(s.castRate, v);
        else if (n == "bdelayrate") add(s.delayRate, v);
        else if (n == "baspd") add(s.aspdAdd, -10 * v);
        else if (n == "baspdrate") add(s.aspdRate, -10 * v);
        else if (n == "bdoublerate") { if (h == 0) s.doubleRate = std::max(s.doubleRate, v); }
        else if (n == "bdoubleaddrate") { if (h == 0) s.doubleAdd += v; }
        else if (n == "bmatkrate") add(s.matkRate, v);
        else if (n == "bmatk") add(s.matkAdd, v);
        else if (n == "batkrate") add(s.atkRate, v);
        else if (n == "bignoredefele") { if (w) w->ignoreEle |= 1u << (v & 31); }
        else if (n == "bignoredefrace") { if (w) w->ignoreRace |= 1u << (v & 31); }
        else if (n == "bdefratioatkele") { if (w) w->ratioEle |= 1u << (v & 31); }
        else if (n == "bdefratioatkrace") { if (w) w->ratioRace |= 1u << (v & 31); }
        else if (n == "bignoremdefele") { if (body) s.ignoreMdefEle |= 1u << (v & 31); }
        else if (n == "bignoremdefrace") { if (body) s.ignoreMdefRace |= 1u << (v & 31); }
        else if (n == "bignoredefrate") { add(s.ignoreDef[RC_BOSS], v); add(s.ignoreDef[RC_NONBOSS], v); }
        else if (n == "bignoremdefrate") { add(s.ignoreMdef[RC_BOSS], v); add(s.ignoreMdef[RC_NONBOSS], v); }
        else if (n == "bperfecthitrate") { if (body) s.perfectHit = std::max(s.perfectHit, v); }
        else if (n == "bperfecthitaddrate") add(s.perfectHitAdd, v);
        else if (n == "bcriticalrate") add(s.criRate, v);
        else if (n == "bhitrate") add(s.hitRate, v);
        else if (n == "bfleerate") add(s.fleeRate, v);
        else if (n == "bflee2rate") add(s.flee2Rate, v);
        else if (n == "bdefrate") add(s.defRate, v);
        else if (n == "bdef2rate") add(s.def2Rate, v);
        else if (n == "bmdefrate") add(s.mdefRate, v);
        else if (n == "bmdef2rate") add(s.mdef2Rate, v);
        else if (n == "bnosizefix") { if (body) s.noSizeFix = true; }
        else if (n == "blongatkrate") add(s.longRate, v);
        else if (n == "bcritatkrate") add(s.critAtk, v);
        // the rest is about defense, regeneration, drops: not the damage dealt
        return;
    }
    if (a.size() == 2) {
        const auto add = [&](int* to, int size, int* arrow) {
            if (k < 0 || k >= size) return;
            if (h == 2) { if (arrow) arrow[k] += x; }
            else to[k] += x;
        };
        if (n == "baddrace") add(w ? w->addRace : s.right.addRace, RC_N, s.arrowRace);
        else if (n == "baddele") add(w ? w->addEle : s.right.addEle, E_N, s.arrowEleAdd);
        else if (n == "baddsize") add(w ? w->addSize : s.right.addSize, 3, s.arrowSize);
        else if (n == "baddrace2") add(w ? w->addRace2 : s.right.addRace2, 16, nullptr);
        else if (n == "badddamageclass") { if (w) w->addClass[k] += x; }
        else if (n == "baddmagicdamageclass") { if (body) s.magicClass[k] += x; }
        else if (n == "bmagicaddrace") add(s.magicRace, RC_N, nullptr);
        else if (n == "bmagicaddele") add(s.magicEle, E_N, nullptr);
        else if (n == "bmagicaddsize") add(s.magicSize, 3, nullptr);
        else if (n == "bmagicatkele") add(s.magicAtkEle, E_N, nullptr);
        else if (n == "bignoredefrate") add(s.ignoreDef, RC_N, nullptr);
        else if (n == "bignoremdefrate") add(s.ignoreMdef, RC_N, nullptr);
        else if (n == "bcriticaladdrace") { if (body && k >= 0 && k < RC_N) s.critRace[k] += x * 10; }
        else if (n == "bskillatk") { if (body) s.skillAtk[k] += x; }
        else if (n == "bcastrate") { if (body) s.skillCast[k] += x; }
        else if (n == "bweaponatk") add(s.weaponAtk, W_N, nullptr);
        else if (n == "bweaponatkrate" || n == "bweapondamagerate") add(s.weaponAtkRate, W_N, nullptr);
        else if (n == "brandomattackincrease") { if (body) { s.randomAdd = k; s.randomPer += x; } }
        else if (n == "bbreakeleimmune") { if (body && k >= 0 && k < E_N) s.immuneBreak[k] = std::max(s.immuneBreak[k], x); }
        else if (n == "bweaponcomarace" || n == "bweaponcomaele") r.ignored.push_back({r.source, "coma"});
        return;
    }
    if (n.rfind("bautospell", 0) == 0) r.ignored.push_back({r.source, "autospell"});
}

// ---- the bonus scripts (script.c): statements, expressions and the few functions the items use ------------------------
struct Script {
    Run& r;
    const char* p;
    std::map<std::string, i64> vars;
    int depth = 0;
    bool ended = false;

    void ws() { while (*p == ' ' || *p == '\t') ++p; }
    bool eat(char c) {
        ws();
        if (*p != c) return false;
        ++p;
        return true;
    }
    std::string word() {
        ws();
        const char* b = p;
        while (std::isalnum(static_cast<unsigned char>(*p)) || *p == '_' || *p == '.' || *p == '@' || *p == '$' || *p == '#') ++p;
        return std::string(b, p);
    }
    void skipText() {  // at a "
        for (++p; *p && *p != '"'; ++p)
            if (*p == '\\' && p[1]) ++p;
        if (*p) ++p;
    }
    void toEnd() {  // behind the ; of this statement
        for (int d = 0; *p; ++p) {
            if (*p == '"') { skipText(); --p; continue; }
            if (*p == '(') ++d;
            else if (*p == ')') --d;
            else if (*p == '}' && d <= 0) return;
            else if (*p == ';' && d <= 0) { ++p; return; }
        }
    }
    std::vector<i64> args(char close) {  // after the name; the list ends at `close`
        std::vector<i64> v;
        ws();
        if (*p == close) return v;
        do v.push_back(expr()); while (eat(','));
        return v;
    }
    static const Worn* at(const Build& b, int eqi) {  // the thing that covers that place
        for (int q = 0; q < kPlaces; ++q)
            if (b.worn[static_cast<usize>(q)].id && spots(b, q) & kMasks[eqi]) return &b.worn[static_cast<usize>(q)];
        return nullptr;
    }
    static const Worn* atScript(const Build& b, i64 n) {  // EQI_* of const.txt
        static constexpr int kEqi[11] = {-1, kHeadTop, kArmor, kHandL, kHandR, kGarment, kShoes, kAccL, kAccR, kHeadMid, kHeadLow};
        return n >= 1 && n <= 10 ? at(b, kEqi[n]) : nullptr;
    }
    i64 equipped(const std::vector<i64>& ids) {  // isequipped: every id of the list; a card counts for one set only
        const u64 before = r.usedCards;
        bool all = !ids.empty();
        const std::vector<int> places = order(r.b);
        for (i64 id : ids) {
            if (id <= 0) continue;
            const ItemRow* want = item(static_cast<u32>(id));
            bool found = false;
            for (int q : places) {
                const Worn& w = r.b.worn[static_cast<usize>(q)];
                if (!want || want->type != 6) {
                    if (w.id == static_cast<u32>(id)) { found = true; break; }
                    continue;
                }
                const ItemRow* in = item(w.id);
                if (!in || w.forgeEle || w.stars) continue;
                for (int c = 0; c < in->slots && c < 4 && !found; ++c) {
                    const u64 bit = u64{1} << (q * 4 + c);
                    if (w.cards[static_cast<usize>(c)] != static_cast<u32>(id) || r.usedCards & bit) continue;
                    r.usedCards |= bit;
                    found = true;
                }
                if (found) break;
            }
            if (!found && r.b.worn[kAmmo].id == static_cast<u32>(id)) found = true;
            if (!found) { all = false; break; }
        }
        if (!all) r.usedCards = before;
        return all ? 1 : 0;
    }
    i64 call(const std::string& f, const std::vector<i64>& a) {
        const i64 v = a.empty() ? 0 : a[0];
        if (f == "getrefine") return r.refine;
        if (f == "isequipped") return equipped(a);
        if (f == "getskilllv") return r.skill(static_cast<int>(v));
        if (f == "getequiprefinerycnt") { const Worn* w = atScript(r.b, v); return w ? w->refine : 0; }
        if (f == "getequipid") { const Worn* w = atScript(r.b, v); return w ? w->id : 0; }
        if (f == "getiteminfo") {
            const ItemRow* it = item(static_cast<u32>(v));
            if (!it) return -1;
            switch (a.size() > 1 ? a[1] : 0) {
                case 2: return it->type;
                case 5: return it->loc;
                case 7: return it->atk;
                case 8: return it->def;
                case 9: return it->range;
                case 10: return it->slots;
                case 11: return it->view;
                case 12: return it->elv;
                case 13: return it->wlv;
                default: return 0;
            }
        }
        return 0;
    }
    i64 name(const std::string& raw) {
        const std::string n = lower(raw);
        if (n.empty()) { if (*p) ++p; return 0; }
        if (std::isdigit(static_cast<unsigned char>(n[0]))) return std::strtoll(n.c_str(), nullptr, 0);
        ws();
        if (*p == '(') {
            ++p;
            if (n == "readparam") {
                const std::string which = lower(word());
                while (*p && *p != ')') ++p;
                eat(')');
                static const char* const kParam[6] = {"bstr", "bagi", "bvit", "bint", "bdex", "bluk"};
                for (int i = 0; i < 6; ++i)
                    if (which == kParam[i]) return r.b.stats[static_cast<usize>(i)];  // the stat itself, without bonuses
                return 0;
            }
            const std::vector<i64> a = args(')');
            eat(')');
            return call(n, a);
        }
        if (n == "baselevel") return r.b.level;
        if (n == "joblevel") return r.b.jobLevel;
        if (n == "class") return r.b.job;
        if (n == "basejob") return r.kind.second;
        if (n == "baseclass") return r.kind.base;
        if (n == "upper") return r.kind.reborn ? 1 : r.kind.baby ? 2 : 0;
        if (n == "sex") return r.b.male ? 1 : 0;
        const auto it = vars.find(n);
        return it == vars.end() ? 0 : it->second;
    }
    i64 unary() {
        ws();
        if (*p == '!' && p[1] != '=') { ++p; return !unary(); }
        if (*p == '-') { ++p; return -unary(); }
        if (*p == '~') { ++p; return ~unary(); }
        if (*p == '(') {
            ++p;
            const i64 v = expr();
            eat(')');
            return v;
        }
        if (*p == '"') { skipText(); return 0; }
        return name(word());
    }
    // the operator at p and how strongly it binds
    int op(std::string& o) {
        ws();
        static const struct { const char* s; int bind; } kOps[] = {
            {"||", 1}, {"&&", 2}, {"==", 6}, {"!=", 6}, {"<=", 7}, {">=", 7}, {"<<", 8}, {">>", 8}, {"|", 3}, {"^", 4},
            {"&", 5}, {"<", 7}, {">", 7}, {"+", 9}, {"-", 9}, {"*", 10}, {"/", 10}, {"%", 10}};
        for (const auto& k : kOps)
            if (std::strncmp(p, k.s, std::strlen(k.s)) == 0) { o = k.s; return k.bind; }
        return 0;
    }
    i64 binary(int least) {
        i64 a = unary();
        for (;;) {
            std::string o;
            const int bind = op(o);
            if (bind == 0 || bind < least) return a;
            p += o.size();
            const i64 b = binary(bind + 1);
            if (o == "||") a = a || b;
            else if (o == "&&") a = a && b;
            else if (o == "==") a = a == b;
            else if (o == "!=") a = a != b;
            else if (o == "<=") a = a <= b;
            else if (o == ">=") a = a >= b;
            else if (o == "<<") a = b >= 0 && b < 32 ? a * (i64{1} << b) : 0;
            else if (o == ">>") a = b >= 0 && b < 32 ? a >> b : 0;
            else if (o == "|") a |= b;
            else if (o == "^") a ^= b;
            else if (o == "&") a &= b;
            else if (o == "<") a = a < b;
            else if (o == ">") a = a > b;
            else if (o == "+") a += b;
            else if (o == "-") a -= b;
            else if (o == "*") a *= b;
            else if (o == "/") a = b ? a / b : 0;
            else a = b ? a % b : 0;
        }
    }
    i64 expr() {
        if (++depth > 64) { --depth; return 0; }
        i64 v = binary(1);
        if (eat('?')) {
            const i64 a = expr();
            eat(':');
            const i64 b = expr();
            v = v ? a : b;
        }
        --depth;
        return v;
    }
    void skip() {  // one statement, not run
        ws();
        if (*p == '{') {
            ++p;
            while (ws(), *p && *p != '}') skip();
            eat('}');
            return;
        }
        const char* b = p;
        const std::string w = lower(word());
        if (w == "if") {
            ws();
            if (*p == '(') {
                int d = 0;
                do {
                    if (*p == '"') { skipText(); continue; }
                    if (*p == '(') ++d;
                    if (*p == ')') --d;
                    ++p;
                } while (*p && d > 0);
            }
            skip();
            otherwise(false, false);
            return;
        }
        p = b;
        toEnd();
        if (p == b && *p) ++p;
    }
    void otherwise(bool run, bool can) {  // the else of an if, when there is one
        const char* b = p;
        ws();
        while (*p == ';') { ++p; ws(); }
        if (lower(word()) != "else") { p = b; return; }
        if (run && can) statement(); else skip();
    }
    void statement() {
        ws();
        if (!*p || ended) return;
        if (*p == ';') { ++p; return; }
        if (*p == '{') {
            ++p;
            while (ws(), *p && *p != '}' && !ended) statement();
            eat('}');
            return;
        }
        const char* b = p;
        const std::string w = lower(word());
        if (w == "if") {
            eat('(');
            const bool yes = expr() != 0;
            eat(')');
            if (yes) statement(); else skip();
            if (!ended) otherwise(true, !yes);
            return;
        }
        if (w == "end") { ended = true; return; }
        if (w == "set") {
            const std::string v = lower(word());
            eat(',');
            vars[v] = expr();
        } else if (w == "bonus" || w == "bonus2" || w == "bonus3" || w == "bonus4" || w == "bonus5") {
            const std::string n = lower(word());
            std::vector<i64> a;
            if (eat(',')) a = args(';');
            bonus(r, n, a);
        } else if (w == "skill") {
            const std::vector<i64> a = args(';');
            if (a.size() >= 2) {
                int& have = r.skills[static_cast<u16>(a[0])];
                have = std::max(have, static_cast<int>(a[1]));
            }
        } else if (w.rfind("autobonus", 0) == 0) {
            r.ignored.push_back({r.source, "autobonus"});
        }
        toEnd();
        if (p == b && *p) ++p;
    }
    void all() { while (ws(), *p && !ended) statement(); }
};

void runScript(Run& r, const ItemRow& it, int refine, int hand, bool card) {
    if (!it.script || !*it.script) return;
    r.refine = refine;
    r.hand = hand;
    r.card = card;
    r.source = it.id;
    Script s{r, it.script, {}, 0, false};
    s.all();
}

// ---- the character (status_calc_pc) -----------------------------------------------------------------------------------
struct Self {
    Sum s;
    std::map<u16, int> skills;
    int p[6] = {};            // the six stats with everything
    int batk = 0, atkR = 0, atkL = 0, eleR = 0, eleL = 0;
    int matkMin = 0, matkMax = 0, hit = 0, cri = 0, maxHp = 1, maxSp = 1, amotion = 2000;
    int type1 = 0, type2 = 0;  // the weapon in each hand
    bool dual = false;
    int weapon = 0;            // sd->status.weapon; two weapons: none of W_*
    int skill(int id) const {
        const auto it = skills.find(static_cast<u16>(id));
        return it == skills.end() ? 0 : it->second;
    }
};

int refineBonusAt(int per, int r) { return r <= 10 ? per * r : 10 * per + (r - 10) * (per * 50 / 100); }

void equipment(Run& r, int& over) {  // calc_pc_equipment, calc_pc_cards
    const RefineBonus* const rb = refineBonus();
    int eqDef = 0, refDef = 0;
    const std::vector<int> places = order(r.b);
    for (int q : places) {
        const Worn& w = r.b.worn[static_cast<usize>(q)];
        const ItemRow& it = *item(w.id);
        eqDef += it.def;
        if (it.type == 4) {
            Hand& h = q == kHandL ? r.s.left : r.s.right;
            const RefineBonus& b = rb[std::min<int>(it.wlv, 4)];
            h.atk += it.atk;
            h.refine = refineBonusAt(b.per, w.refine);
            if (w.refine > b.safe)
                h.over = w.refine <= 10 ? (w.refine - b.safe) * b.over : (10 - b.safe) * b.over + (w.refine - 10) * (b.over * 50 / 100);
            runScript(r, it, w.refine, q == kHandL ? 1 : 0, false);
            if (w.forgeEle || w.stars) {
                h.star += w.stars >= 3 ? 40 : 5 * w.stars;
                if (!h.ele) h.ele = w.forgeEle;
            }
        } else if (it.type == 5) {
            refDef += refineBonusAt(rb[0].per, w.refine);
            runScript(r, it, w.refine, 0, false);
        }
    }
    if (const ItemRow* am = item(r.b.worn[kAmmo].id)) {
        r.s.arrowAtk += am->atk;
        runScript(r, *am, 0, 2, false);
    }
    const int def = r.s.def + eqDef + (refDef + 50) / 100;
    over = std::max(0, def - 127);
    r.s.def = std::min(def, 127);
    for (int q : places) {
        const Worn& w = r.b.worn[static_cast<usize>(q)];
        if (w.forgeEle || w.stars) continue;  // a forged weapon carries its maker's name there
        for (u32 c : w.cards)
            if (const ItemRow* card = item(c)) runScript(r, *card, w.refine, q == kHandL ? 1 : 0, true);
    }
}

int songStat() { return 100; }
constexpr int kLesson = 10;

// status_calc_str .. luk
void buffParams(const Build& b, const Sum& s, int* p) {
    const auto on = [&](Buff k) { return b.on(k); };
    int &str = p[0], &agi = p[1], &vit = p[2], &int_ = p[3], &dex = p[4], &luk = p[5];
    if (const int lv = on(Buff::ImproveConcentration)) {
        agi += (agi - s.paramCards[1]) * (2 + lv) / 100;
        dex += (dex - s.paramCards[4]) * (2 + lv) / 100;
    }
    for (int i = 0; i < 6; ++i) p[i] += on(Buff::AllStats);
    str += on(Buff::FoodStr), agi += on(Buff::FoodAgi), vit += on(Buff::FoodVit);
    int_ += on(Buff::FoodInt), dex += on(Buff::FoodDex), luk += on(Buff::FoodLuk);
    if (on(Buff::BattleOrders)) str += 5, int_ += 5, dex += 5;
    if (on(Buff::CrazyUproar)) str += 4;
    if (on(Buff::TrueSight))
        for (int i = 0; i < 6; ++i) p[i] += 5;
    if (const int lv = on(Buff::Nen)) str += lv, int_ += lv;
    if (const int lv = on(Buff::Blessing)) str += lv, int_ += lv, dex += lv;
    if (const int lv = on(Buff::IncreaseAgi)) agi += 2 + lv;
    if (on(Buff::IncreasingAccuracy)) agi += 4, dex += 4;
    if (on(Buff::Gloria)) luk += 30;
    for (int i = 0; i < 6; ++i) p[i] = cap(p[i], 0, 65535);
}

int baseAtk(int weapon, const int* p) {  // status_base_atk
    const bool byDex = weapon == W_BOW || weapon == W_MUSICAL || weapon == W_WHIP || isGun(weapon);
    const int str = byDex ? p[4] : p[0], dex = byDex ? p[0] : p[4];
    return str + (str / 10) * (str / 10) + dex / 5 + p[5] / 5;
}

int watkBuffs(const Build& b, int atk, int wlv) {  // status_calc_watk
    if (const int lv = b.on(Buff::Impositio)) atk += 5 * lv;
    if (const int lv = b.on(Buff::DrumBattlefield)) atk += (lv + 1) * 25;
    if (const int lv = b.on(Buff::SelfProvoke)) atk += atk * (2 + 3 * lv) / 100;
    if (const int lv = b.on(Buff::Concentration)) atk += atk * 5 * lv / 100;
    if (const int lv = b.on(Buff::Nibelungen); lv && wlv == 4) atk += (lv + 2) * 25;
    return cap(atk, 0, 65535);
}

int weaponMastery(const Self& c, bool riding, int weapon) {  // battle_weapon_mastery
    switch (weapon) {
        case W_DAGGER: case W_1HSWORD: return 4 * c.skill(sk::SM_SWORD);
        case W_2HSWORD: return 4 * c.skill(sk::SM_TWOHAND);
        case W_1HSPEAR: case W_2HSPEAR: return (riding ? 5 : 4) * c.skill(sk::KN_SPEARMASTERY);
        case W_1HAXE: case W_2HAXE: return 3 * c.skill(sk::AM_AXEMASTERY);
        case W_MACE: return 3 * c.skill(sk::PR_MACEMASTERY);
        case W_FIST: return 10 * c.skill(sk::TK_RUN) + 3 * c.skill(sk::MO_IRONHAND);
        case W_KNUCKLE: return 3 * c.skill(sk::MO_IRONHAND);
        case W_MUSICAL: return 3 * c.skill(sk::BA_MUSICALLESSON);
        case W_WHIP: return 3 * c.skill(sk::DC_DANCINGLESSON);
        case W_BOOK: return 3 * c.skill(sk::SA_ADVANCEDBOOK);
        case W_KATAR: return 3 * c.skill(sk::AS_KATAR);
        default: return 0;
    }
}

Self character(const Build& b, Stats& out, std::vector<Ignored>& ignored) {
    Run r(b);
    int over = 0;
    equipment(r, over);
    Self c;
    c.s = std::move(r.s);
    c.skills = std::move(r.skills);
    ignored = std::move(r.ignored);
    Sum& s = c.s;
    const JobKind kind = jobKind(b.job);
    const JobRow* const jr = job(b.job);
    const ItemRow* const right = item(b.worn[kHandR].id);
    const ItemRow* const left = item(b.worn[kHandL].id);
    c.type1 = typeOf(right);
    c.type2 = typeOf(left);
    // pc_calcweapontype: two of a dagger, a sword and an axe are a pair; else the one in the right hand counts
    const auto pairs = [](int w) { return w == W_DAGGER || w == W_1HSWORD || w == W_1HAXE; };
    c.dual = pairs(c.type1) && pairs(c.type2);
    c.weapon = c.dual ? W_N : c.type1 ? c.type1 : c.type2;

    // calc_pc_weapon
    s.doubleRate += s.doubleAdd;
    s.perfectHit += s.perfectHitAdd;
    // calc_pc_params
    int p[6];
    for (int i = 0; i < 6; ++i) p[i] = b.stats[static_cast<usize>(i)] + s.paramItems[i] + s.paramCards[i];
    if (jr)
        for (int i = 0; jr->bonus[i] && i < b.jobLevel; ++i)
            if (jr->bonus[i] >= '1' && jr->bonus[i] <= '6') ++p[jr->bonus[i] - '1'];
    if (kind.second == 23 && b.jobLevel >= 70)
        for (int& v : p) v += 10;  // one that has never died
    if (c.skill(sk::BS_HILTBINDING) > 0) ++p[0];
    p[3] += (c.skill(sk::SA_DRAGONOLOGY) + 1) / 2;
    p[4] += c.skill(sk::AC_OWL);
    for (int& v : p) v = cap(v, 0, 65535);
    for (int i = 0; i < 6; ++i) out.base[static_cast<usize>(i)] = b.stats[static_cast<usize>(i)];
    // calc_pc_base_attack
    if (!c.dual) s.batk += s.weaponAtk[c.weapon];
    if (c.skill(sk::BS_HILTBINDING) > 0) s.batk += 4;
    const int drag = 4 * c.skill(sk::SA_DRAGONOLOGY);
    s.right.addRace[RC_DRAGON] += drag, s.left.addRace[RC_DRAGON] += drag, s.magicRace[RC_DRAGON] += drag;
    // what follows from the stats is made of the ones with the buffs (status_calc_bl); the additions stay
    buffParams(b, s, p);
    std::copy(p, p + 6, c.p);
    std::copy(p, p + 6, out.all.begin());

    // HP and SP
    if (jr) {
        i64 hp = 35 + b.level * jr->hpMul / 100;
        for (int j = 2; j <= b.level; ++j) hp += (jr->hp * j + 50) / 100;
        const auto byKind = [&](i64 v) { return kind.reborn ? v + v * 25 / 100 : kind.baby ? v - v * 30 / 100 : v; };
        const auto maxHp = [&](int vit) {
            i64 v = hp + hp * vit / 100;
            v = byKind(v);
            if (kind.base == 24 || kind.base == 25) v += 100;
            if (kind.second == 23 && b.level >= 99) v += 2000;
            return v;
        };
        const auto maxSp = [&](int i) {
            i64 v = 10 + b.level * jr->sp / 100;
            v += v * i / 100;
            return byKind(v);
        };
        // the equipment's share is of the HP without the buffs' VIT; the buffs' part comes on top as it is
        int plain[6];
        Build bare = b;
        for (usize i = 0; i < bare.buff.size(); ++i) bare.buff[i] = 0;
        for (int i = 0; i < 6; ++i) plain[i] = b.stats[static_cast<usize>(i)] + s.paramItems[i] + s.paramCards[i];
        for (int i = 0; jr->bonus[i] && i < b.jobLevel; ++i)
            if (jr->bonus[i] >= '1' && jr->bonus[i] <= '6') ++plain[jr->bonus[i] - '1'];
        if (kind.second == 23 && b.jobLevel >= 70)
            for (int& v : plain) v += 10;
        plain[3] += (c.skill(sk::SA_DRAGONOLOGY) + 1) / 2;
        for (int& v : plain) v = cap(v, 0, 65535);
        i64 v = maxHp(plain[2]) + s.maxHp + 200 * c.skill(sk::CR_TRUST);
        v = std::max<i64>(1, v * std::max(0, s.hpRate) / 100);
        v += maxHp(p[2]) - maxHp(plain[2]);
        if (const int lv = b.on(Buff::AppleIdun)) v += v * (5 + 2 * lv + songStat() / 10 + kLesson) / 100;
        if (b.on(Buff::Berserk)) v += v * 2;
        c.maxHp = cap(v, 1, 2000000000);
        v = maxSp(plain[3]) + s.maxSp + 30 * c.skill(sk::SL_KAINA);
        v += v * c.skill(sk::HP_MEDITATIO) / 100;
        v += v * 2 * c.skill(sk::HW_SOULDRAIN) / 100;
        v = std::max<i64>(1, v * std::max(0, s.spRate) / 100);
        v += maxSp(p[3]) - maxSp(plain[3]);
        c.maxSp = cap(v, 1, 2000000000);
    }

    // ATK
    const auto on = [&](Buff k) { return b.on(k); };
    i64 batk = s.batk + baseAtk(c.weapon, p);
    batk += on(Buff::AtkPotion);
    if (const int lv = on(Buff::SelfProvoke)) batk += batk * (2 + 3 * lv) / 100;
    if (const int lv = on(Buff::Concentration)) batk += batk * 5 * lv / 100;
    if (const int lv = on(Buff::GatlingFever)) batk += 20 + 10 * lv;
    if (on(Buff::MadnessCanceler)) batk += 100;
    c.batk = cap(batk, 0, 65535);
    c.atkR = watkBuffs(b, s.right.atk, right ? right->wlv : 0);
    c.atkL = s.left.atk ? watkBuffs(b, s.left.atk, left ? left->wlv : 0) : 0;
    c.eleR = s.right.ele, c.eleL = s.left.ele;
    if (const int e = on(Buff::WeaponElement)) c.eleR = c.eleL = e;
    // MATK
    const auto matk = [&](int div) {
        i64 v = p[3] + (p[3] / div) * (p[3] / div);
        v = v * std::max(0, s.matkRate) / 100;
        v = std::max<i64>(0, v + s.matkAdd);
        v += on(Buff::MatkPotion);
        if (const int lv = on(Buff::MysticalAmplification)) v += v * 5 * lv / 100;
        return cap(v, 0, 65535);
    };
    c.matkMin = matk(7), c.matkMax = matk(5);
    // HIT, FLEE, critical: % of the equipment on the values without the buffs' stats, so the difference comes after
    const auto rated = [](i64 plain, int rate, i64 more) { return (rate == 100 ? plain : plain * std::max(0, rate) / 100) + more; };
    int q[6];
    for (int i = 0; i < 6; ++i) q[i] = p[i];
    {
        Build bare = b;
        bare.buff.fill(0);
        for (int i = 0; i < 6; ++i) q[i] = b.stats[static_cast<usize>(i)] + s.paramItems[i] + s.paramCards[i];
        if (jr)
            for (int i = 0; jr->bonus[i] && i < b.jobLevel; ++i)
                if (jr->bonus[i] >= '1' && jr->bonus[i] <= '6') ++q[jr->bonus[i] - '1'];
        if (kind.second == 23 && b.jobLevel >= 70)
            for (int& v : q) v += 10;
        q[3] += (c.skill(sk::SA_DRAGONOLOGY) + 1) / 2;
        q[4] += c.skill(sk::AC_OWL);
    }
    i64 hit = rated(s.hit + b.level + q[4], s.hitRate, 0);
    hit += 2 * c.skill(sk::BS_WEAPONRESEARCH) + c.skill(sk::AC_VULTURE);
    if (isGun(c.weapon)) hit += 2 * c.skill(sk::GS_SINGLEACTION) + c.skill(sk::GS_SNAKEEYE);
    hit += p[4] - q[4];
    hit += on(Buff::HitFood) + 3 * on(Buff::TrueSight) + 10 * on(Buff::Concentration);
    if (const int lv = on(Buff::Humming)) hit += 2 * lv + songStat() / 10 + 2 * kLesson;
    if (on(Buff::Adjustment)) hit -= 30;
    if (on(Buff::IncreasingAccuracy)) hit += 20;
    c.hit = cap(hit, 1, 32767);
    i64 flee = rated(s.flee + b.level + q[1], s.fleeRate, 0);
    flee += c.skill(sk::TF_MISS) * (kind.branch && kind.base == 6 ? 4 : 3) + ((c.skill(sk::MO_DODGE) * 3) >> 1) + p[1] - q[1];
    flee += on(Buff::FleeFood) + (on(Buff::WindWalk) + 1) / 2;
    if (const int lv = on(Buff::Whistle)) flee += lv + songStat() / 10 + kLesson;
    if (on(Buff::Berserk)) flee -= flee * 50 / 100;
    if (on(Buff::Adjustment)) flee += 30;
    flee -= 5 * on(Buff::GatlingFever);
    out.flee = cap(flee, 1, 32767);
    i64 flee2 = rated(s.flee2 + q[5] + 10, s.flee2Rate, p[5] - q[5]);
    if (const int lv = on(Buff::Whistle)) flee2 += 10 * ((lv + 1) / 2 + songStat() / 10 + kLesson);
    out.flee2 = cap(flee2, 10, 32767);
    i64 cri = rated(s.cri + q[5] * 3 + 10, s.criRate, 3 * (p[5] - q[5]));
    if (const int lv = on(Buff::Fury)) cri += 75 + 25 * lv;
    if (const int lv = on(Buff::FortunesKiss)) cri += 10 * (10 + lv + songStat() / 10 + kLesson);
    cri += 10 * on(Buff::TrueSight) + 10 * on(Buff::CritItem);
    c.cri = cap(cri, 10, 32767);
    // DEF, MDEF
    {
        int def = cap(s.def, -128, 127);
        if (s.defRate != 100) def = cap(def * std::max(0, s.defRate) / 100, -128, 127);
        i64 def2 = rated(s.def2 + q[2], s.def2Rate, 0);
        if (def + over > kMaxDef) def2 += def + over - kMaxDef, def = kMaxDef;
        def2 += p[2] - q[2];
        if (const int lv = on(Buff::DrumBattlefield)) def += 2 * (lv + 1);
        if (const int lv = on(Buff::Angelus)) def2 += def2 * 5 * lv / 100;
        if (const int lv = on(Buff::Concentration)) def -= def * 5 * lv / 100, def2 -= def2 * 5 * lv / 100;
        if (const int lv = on(Buff::SelfProvoke)) def2 -= def2 * (5 + 5 * lv) / 100;
        int mdef = cap(s.mdef, -128, 127);
        if (s.mdefRate != 100) mdef = cap(mdef * std::max(0, s.mdefRate) / 100, -128, 127);
        i64 mdef2 = rated(s.mdef2 + q[3] + (q[2] >> 1), s.mdef2Rate, 0);
        if (mdef > kMaxDef) mdef2 += mdef - kMaxDef, mdef = kMaxDef;
        mdef2 += p[3] - q[3] + ((p[2] - q[2]) >> 1);
        const bool none = on(Buff::Berserk) != 0;
        out.def = none ? 0 : cap(def, 0, 127), out.def2 = none ? 0 : cap(def2, 1, 32767);
        out.mdef = none ? 0 : cap(mdef, 0, 127), out.mdef2 = none ? 0 : cap(mdef2, 1, 32767);
    }
    // attack speed
    if (jr) {
        int am = c.dual ? (jr->aspd[c.type1] + jr->aspd[c.type2]) * 7 / 10 : jr->aspd[c.weapon];
        am -= am * (4 * p[1] + p[4]) / 1000;
        am += s.aspdAdd;
        int rate = s.aspdRate;
        if (c.weapon == W_BOOK) rate -= 5 * c.skill(sk::SA_ADVANCEDBOOK);
        if (b.jobLevel >= maxJobLevel(b.job)) rate -= 30 * c.skill(sk::SG_DEVIL);
        if (isGun(c.weapon)) rate -= (c.skill(sk::GS_SINGLEACTION) + 1) / 2 * 10;
        if (b.riding) rate += 500 - 100 * c.skill(sk::KN_CAVALIERMASTERY);
        int best = 0;
        const auto at = [&](int v) { best = std::max(best, v); };
        if (on(Buff::TwoHandQuicken)) at(300);
        if (const int lv = on(Buff::Adrenaline)) at(lv == 2 ? 300 : 200);
        if (const int lv = on(Buff::SpearQuicken)) at(200 + 10 * lv);
        if (const int lv = on(Buff::GatlingFever)) at(20 * lv);
        if (const int lv = on(Buff::AssassinCross); lv && !shoots(c.weapon)) at(100 + 10 * lv + songStat() + kLesson);
        rate -= best;
        if (on(Buff::Berserk)) rate -= 300;
        else if (on(Buff::MadnessCanceler)) rate -= 200;
        if (const int lv = on(Buff::AspdPotion)) rate -= 50 * (1 + lv);
        rate = std::max(0, rate);
        if (rate != 1000) am = am * rate / 1000;
        c.amotion = cap(am, kMinAmotion, 2000);
    }
    out.atk = c.batk + c.atkR + c.atkL;
    out.atkRefine = s.right.refine + s.left.refine;
    out.matkMin = c.matkMin, out.matkMax = c.matkMax;
    out.hit = c.hit, out.cri = c.cri, out.maxHp = c.maxHp, out.maxSp = c.maxSp, out.amotion = c.amotion;
    return c;
}

// ---- the monster with what is cast on it -----------------------------------------------------------------------------
struct Target { Mob m; int def = 0, def2 = 0, mdef = 0, mdef2 = 0, flee = 0; bool sure = false; bool undead = false; };
Target target(const Build& b, const Mob& m) {
    Target t;
    t.m = m;
    int agi = m.agi;
    t.undead = m.race == RC_UNDEAD || m.ele == E_UNDEAD;  // undead_detect_type 2
    if (const int lv = b.on(Buff::MobQuagmire)) agi = std::max(0, agi - 10 * lv);
    t.def = m.def, t.def2 = m.vit, t.mdef = m.mdef, t.mdef2 = m.int_ + (m.vit >> 1);
    t.flee = m.lv + agi;
    if (b.on(Buff::Frozen) && !m.boss && !t.undead) {
        t.def >>= 1, t.mdef += 25 * t.mdef / 100;
        t.m.ele = E_WATER, t.m.eleLv = 1;
        t.sure = true;
    }
    if (const int lv = b.on(Buff::SignumCrucis); lv && !m.boss && (m.race == RC_DEMON || t.undead)) t.def -= t.def * (10 + 4 * lv) / 100;
    if (const int lv = b.on(Buff::MobProvoke); lv && !m.boss && !t.undead) {
        t.def -= t.def * (5 + 5 * lv) / 100;
        t.def2 -= t.def2 * (5 + 5 * lv) / 100;
    }
    t.def2 = std::max(1, t.def2), t.mdef2 = std::max(1, t.mdef2);
    if (b.on(Buff::EternalChaos)) t.def2 = 0;
    if (const int lv = b.on(Buff::MindBreaker)) t.mdef2 = std::max(1, t.mdef2 - t.mdef2 * 12 * lv / 100);
    if (b.on(Buff::Sleep) && !m.boss) t.sure = true;
    return t;
}

// ---- one hit (battle_calc_weapon_attack and its parts) ---------------------------------------------------------------
struct Rolls {  // rnd() % n of each place where the server rolls
    double atk = 0, atk2 = 0, arrow = 0, arrow2 = 0, over = 0, over2 = 0, vit = 0, extra = 0, magic = 0, element = 0;
    static int of(double u, int n) { return n > 0 ? std::min(n - 1, static_cast<int>(u * n)) : 0; }
};
struct Hit { i64 right = 0, left = 0; int div = 1; i64 total() const { return right + left; } };

struct Fight {
    const Build& b;
    const Self& c;
    const Target& t;
    const SkillRow* sk;  // null = the normal attack
    int lv;
    // what the whole attack shares
    bool arrowState = false;  // sd->state.arrow_atk: bows and guns, skills that use ammo
    int element = 0;
    int ratio = 100;          // of that element on the monster
    int cards = 1000;
    int wlvR = 0, wlvL = 0;

    int attr(int e) const {  // battle_attr_fix_ratio
        int r = ref::attrFix(t.m.eleLv, e, t.m.ele);
        if (r <= 0 && c.s.immuneBreak[e] > 0) r = c.s.immuneBreak[e];
        if (b.on(Buff::ElementMark) && r > 100) r *= 2;
        return r;
    }
    static int fix(i64 dmg, int r) { return static_cast<int>(dmg * r / 100); }

    i64 base(bool leftHand, int flag, const Rolls& u) const {  // battle_calc_base_damage
        int atkMax = leftHand ? c.atkL : c.atkR, atkMin = 0;
        const ItemRow* w = item(b.worn[leftHand ? kHandL : kHandR].id);
        if (!(flag & 1) || flag & 2) {
            atkMin = c.p[4];
            if (w) atkMin = atkMin * (80 + w->wlv * 20) / 100;
            atkMin = std::min(atkMin, atkMax);
            if (flag & 2 && !(flag & 16)) {
                atkMin = atkMin * atkMax / 100;
                if (atkMin > atkMax) atkMax = atkMin;
            }
        }
        if (b.on(Buff::MaximizePower)) atkMin = atkMax;
        i64 d = flag & 1 ? atkMax : atkMin + Rolls::of(leftHand ? u.atk2 : u.atk, atkMax - atkMin);
        if (flag & 2 && c.s.arrowAtk) d += flag & 1 ? c.s.arrowAtk : Rolls::of(leftHand ? u.arrow2 : u.arrow, c.s.arrowAtk);
        const int type = leftHand ? c.type2 : c.type1;
        if (!c.s.noSizeFix && !(flag & 8)) {
            int size = t.m.size;
            if (b.riding && (c.weapon == W_1HSPEAR || c.weapon == W_2HSPEAR) && size == 1) size = 2;
            d = d * sizeFix(size, type) / 100;
        }
        d += flag & 4 ? c.matkMin : c.batk;
        const Hand& h = leftHand ? c.s.left : c.s.right;
        if (h.over) d += Rolls::of(leftHand ? u.over2 : u.over, h.over) + 1;
        d += d * c.s.weaponAtkRate[type] / 100;
        return d;
    }

    int skillRatio() const {  // weapon_attack_skill_ratio
        int r = 100;
        const int id = sk ? sk->id : 0;
        if (id != sk::PA_SACRIFICE) r += 5 * b.on(Buff::PowerThrust) + 20 * b.on(Buff::MaxPowerThrust) + (b.on(Buff::Berserk) ? 100 : 0);
        const int str = c.p[0];
        switch (id) {
            case sk::SM_BASH: r += 30 * lv; break;
            case sk::SM_MAGNUM: r += 20 * lv; break;
            case sk::MC_MAMMONITE: r += 50 * lv; break;
            case sk::HT_POWER: r += -50 + 8 * str; break;
            case sk::AC_DOUBLE: r += 10 * (lv - 1); break;
            case sk::AC_SHOWER: r += 5 * lv - 25; break;
            case sk::AC_CHARGEARROW: r += 50; break;
            case sk::HT_FREEZINGTRAP: r += -50 + 10 * lv; break;
            case sk::KN_PIERCE: r += 10 * lv; break;
            case sk::KN_SPEARSTAB: r += 15 * lv; break;
            case sk::KN_SPEARBOOMERANG: r += 50 * lv; break;
            case sk::KN_BRANDISHSPEAR: {  // the nearest cells
                const int k = 100 + 20 * lv;
                r += k - 100 + (lv > 3 ? k / 2 : 0) + (lv > 6 ? k / 4 : 0) + (lv > 9 ? k / 8 : 0);
                break;
            }
            case sk::KN_BOWLINGBASH: r += 40 * lv; break;
            case sk::AS_GRIMTOOTH: r += 20 * lv; break;
            case sk::AS_SONICBLOW: r += -50 + 5 * lv; break;
            case sk::TF_SPRINKLESAND: r += 30; break;
            case sk::MC_CARTREVOLUTION: r += 50 + 100; break;  // a full cart
            case sk::RG_BACKSTAP: r += c.weapon == W_BOW ? (200 + 40 * lv) / 2 : 200 + 40 * lv; break;
            case sk::RG_RAID: r += 40 * lv; break;
            case sk::RG_INTIMIDATE: r += 30 * lv; break;
            case sk::CR_SHIELDCHARGE: r += 20 * lv; break;
            case sk::CR_SHIELDBOOMERANG: r += 30 * lv; break;
            case sk::CR_HOLYCROSS: r += 35 * lv; break;
            case sk::AM_DEMONSTRATION: r += 20 * lv; break;
            case sk::AM_ACIDTERROR: r += 40 * lv; break;
            case sk::MO_FINGEROFFENSIVE: r += 50 * lv; break;
            case sk::MO_INVESTIGATE: r += 75 * lv; break;
            case sk::MO_EXTREMITYFIST: r = std::min(60000, r + 100 * (8 + c.maxSp / 10)); break;
            case sk::MO_TRIPLEATTACK: r += 20 * lv; break;
            case sk::MO_CHAINCOMBO: r += 50 + 50 * lv; break;
            case sk::MO_COMBOFINISH: r += 140 + 60 * lv; break;
            case sk::BA_MUSICALSTRIKE: case sk::DC_THROWARROW: r += 25 + 25 * lv; break;
            case sk::CH_TIGERFIST: r += 100 * lv - 60; break;
            case sk::CH_CHAINCRUSH: r += 300 + 100 * lv; break;
            case sk::CH_PALMSTRIKE: r += 100 + 100 * lv; break;
            case sk::LK_HEADCRUSH: r += 40 * lv; break;
            case sk::LK_JOINTBEAT: r += 10 * lv - 50; break;
            case sk::ASC_METEORASSAULT: r += 40 * lv - 60; break;
            case sk::SN_SHARPSHOOTING: r += 50 * lv; break;
            case sk::CG_ARROWVULCAN: r += 100 + 100 * lv; break;
            case sk::AS_SPLASHER: r += 400 + 50 * lv; break;
            case sk::ASC_BREAKER: r += 100 * lv - 100; break;
            case sk::PA_SACRIFICE: r += 10 * lv - 10; break;
            case sk::PA_SHIELDCHAIN: r += 30 * lv; break;
            case sk::WS_CARTTERMINATION: r += 80000 / std::max(1, 10 * (16 - lv)) - 100; break;  // a full cart
            case sk::TK_DOWNKICK: case sk::TK_STORMKICK: r += 60 + 20 * lv; break;
            case sk::TK_TURNKICK: case sk::TK_COUNTER: r += 90 + 30 * lv; break;
            case sk::TK_JUMPKICK: r += -70 + 10 * lv; break;
            case sk::GS_TRIPLEACTION: r += 50 * lv; break;
            case sk::GS_BULLSEYE: if ((t.m.race == RC_BRUTE || t.m.race == RC_DEMIHUMAN) && !t.m.boss) r += 400; break;
            case sk::GS_TRACKING: r += 100 * (lv + 1); break;
            case sk::GS_PIERCINGSHOT: r += 20 * lv; break;
            case sk::GS_RAPIDSHOWER: r += 10 * lv; break;
            case sk::GS_DESPERADO: r += 50 * (lv - 1); break;
            case sk::GS_DUST: r += 50 * lv; break;
            case sk::GS_FULLBUSTER: r += 100 * (lv + 2); break;
            case sk::GS_SPREADATTACK: r += 20 * (lv - 1); break;
            case sk::NJ_HUUMA: r += 50 + 150 * lv; break;
            case sk::NJ_TATAMIGAESHI: case sk::NJ_KASUMIKIRI: r += 10 * lv; break;
            case sk::NJ_KIRIKAGE: r += 100 * (lv - 1); break;
            case sk::HT_PHANTASMIC: r += 50; break;
            case sk::MO_BALKYOUNG: r += 200; break;
            default: break;
        }
        return r;
    }

    bool longRange() const {  // battle_range_type
        if (!sk) return arrowState;
        int range = std::abs(levelValue(sk->range, lv));
        if (sk->weapons == 1u << W_BOW) range += c.skill(sk::AC_VULTURE);
        return range >= 5;
    }

    Hit weapon(bool crit, const Rolls& u) const {
        const int id = sk ? sk->id : 0;
        const int nk = sk ? sk->nk : 0;
        const Sum& s = c.s;
        const bool arrow = arrowState || id == sk::HT_PHANTASMIC;
        bool rh = true, lh = false;
        if (!sk) {
            if (c.type1 == 0 && c.type2 > 0) rh = false, lh = true;
            if (c.atkL) lh = true;
        }
        Hit h;
        h.div = sk ? levelValue(sk->num, lv) : 1;
        if (id == sk::KN_PIERCE) h.div = h.div > 0 ? t.m.size + 1 : -(t.m.size + 1);
        if (id == sk::MO_FINGEROFFENSIVE) h.div = std::clamp(b.on(Buff::SpiritSpheres), 1, lv);
        i64 &d = h.right, &d2 = h.left;
        const auto rate = [&](i64 v) { d = d * v / 100; if (lh) d2 = d2 * v / 100; };
        const auto addRate = [&](i64 v) { d += d * v / 100; if (lh) d2 += d2 * v / 100; };
        const auto add = [&](i64 v) { d += v; if (lh) d2 += v; };
        bool idef = nk & 0x20, idef2 = idef;
        if (crit) idef = idef2 = true;
        int pdef = 0, pdef2 = 0;
        const int undead = t.undead;
        if (!t.m.plant) {
            // weapon_attack_base_damage
            switch (id) {
                case sk::NJ_ISSEN: d = 40 * c.p[0] + lv * (c.maxHp / 10 + 35); break;
                case sk::PA_SACRIFICE: d = static_cast<i64>(c.maxHp) * 9 / 100; break;
                case sk::LK_SPIRALPIERCE: {
                    const ItemRow* w = item(b.worn[kHandR].id);
                    d = w && w->type == 4 ? w->weight * 8 / 100 : 0;
                    addRate(50 * lv);
                    add((c.p[0] / 10) * (c.p[0] / 10));
                    if (t.m.size == 0) rate(125);
                    else if (t.m.size == 2) rate(75);
                    break;
                }
                case sk::CR_SHIELDBOOMERANG: case sk::PA_SHIELDCHAIN: {
                    const ItemRow* w = item(b.worn[kHandL].id);
                    d = c.batk + (w && w->type == 5 ? w->weight / 10 : 0);
                    break;
                }
                default: {
                    int f = (crit ? 1 : 0) | (arrow ? 2 : 0) | (id == sk::HW_MAGICCRASHER ? 4 : 0) | (id == sk::MO_EXTREMITYFIST ? 8 : 0) |
                            (b.on(Buff::WeaponPerfection) ? 8 : 0);
                    if (arrow && !(c.weapon == W_BOW || c.weapon == W_REVOLVER || c.weapon == W_SHOTGUN || c.weapon == W_GATLING || c.weapon == W_GRENADE)) f |= 16;
                    d = base(false, f, u);
                    if (lh) d2 = base(true, f, u);
                    if (s.atkRate != 100) rate(s.atkRate);
                    if (crit && s.critAtk) addRate(s.critAtk);
                    break;
                }
            }
            if (const int st = b.on(Buff::Onslaught)) rate(std::min(kStreakMax, 100 + kStreakStep * st));
            rate(skillRatio());
            switch (id) {
                case sk::MO_EXTREMITYFIST: add(250 + 150 * lv); break;
                case sk::TK_DOWNKICK: case sk::TK_STORMKICK: case sk::TK_TURNKICK: case sk::TK_COUNTER: case sk::TK_JUMPKICK:
                    if (c.type1 == W_FIST && c.type2 == W_FIST) add(10 * c.skill(sk::TK_RUN));
                    break;
                case sk::GS_MAGICALBULLET: add(c.matkMin + Rolls::of(u.magic, c.matkMax - c.matkMin)); break;
                case sk::NJ_SYURIKEN: add(4 * lv); break;
                default: break;
            }
            if (h.div > 1) d *= h.div;
            else if (h.div < 0) h.div = -h.div;
            // weapon_attack_rate_bonus
            addRate(2 * b.on(Buff::TrueSight));
            if (const int edp = b.on(Buff::EnchantDeadlyPoison);
                edp && id != sk::ASC_BREAKER && id != sk::ASC_METEORASSAULT && id != sk::AS_SPLASHER && id != sk::AS_VENOMKNIFE)
                addRate(50 * (edp + 1));
            const int second = jobKind(b.job).second;
            if (id == sk::AS_SONICBLOW) {
                if (b.on(Buff::SoulLink) && second == 12) addRate(100);
                if (c.skill(sk::AS_SONICACCEL)) addRate(10);
            }
            if (id == sk::CR_SHIELDBOOMERANG && b.on(Buff::SoulLink) && second == 14) addRate(100);
            // weapon_attack_player_bonus
            if (sk)
                if (const auto it = s.skillAtk.find(id); it != s.skillAtk.end()) addRate(it->second);
            const int bossRace = t.m.boss ? RC_BOSS : RC_NONBOSS;
            const auto has = [&](u32 race, u32 ele) { return ele & 1u << t.m.ele || race & 1u << t.m.race || race & 1u << bossRace; };
            if (id == sk::MO_INVESTIGATE) pdef = pdef2 = 2;
            else if (id != sk::PA_SACRIFICE && id != sk::CR_GRANDCROSS && id != sk::PA_SHIELDCHAIN && !crit) {
                if (has(s.right.ratioRace, s.right.ratioEle)) pdef = 1;
                if (has(s.left.ratioRace, s.left.ratioEle)) (rh ? pdef : pdef2) = 1;
            }
            if (id != sk::CR_GRANDCROSS) {
                if (has(s.right.ignoreRace, s.right.ignoreEle)) idef = true;
                if (has(s.left.ignoreRace, s.left.ignoreEle)) (rh ? idef : idef2) = true;
            }
            // weapon_attack_defense
            if (!idef || !idef2) {
                int def1 = std::max(0, t.def), def2 = t.def2;
                if (int ig = s.ignoreDef[bossRace] + s.ignoreDef[t.m.race]) {
                    ig = std::min(ig, 100);
                    def1 -= def1 * ig / 100, def2 -= def2 * ig / 100;
                }
                const int vit = def2 + Rolls::of(u.vit, (def2 / 20) * (def2 / 20));
                def1 = std::min(def1, 100);
                d = d * (idef ? 100 : pdef ? pdef * (def1 + vit) : 100 - def1) / 100;
                if (lh) d2 = d2 * (idef2 ? 100 : pdef2 ? pdef2 * (def1 + vit) : 100 - def1) / 100;
                if (!idef && !pdef) d -= vit;
                if (lh && !idef2 && !pdef2) d2 -= vit;
            }
            // weapon_attack_mastery
            if (id != sk::LK_SPIRALPIERCE) add(20 * b.on(Buff::AuraBlade));
            const bool weaponHit = id != sk::CR_SHIELDBOOMERANG && id != sk::PA_SHIELDCHAIN;
            if (weaponHit && id != sk::MO_INVESTIGATE && id != sk::MO_EXTREMITYFIST) {
                const int k = id == sk::MO_FINGEROFFENSIVE ? h.div : 1;
                d += k * s.right.refine;
                if (lh) d2 += k * s.left.refine;
            }
            if (rh && d < 1) d = 1;
            if (lh && d2 < 1) d2 = 1;
            if (weaponHit && id != sk::MO_INVESTIGATE && id != sk::MO_EXTREMITYFIST && id != sk::CR_GRANDCROSS) {
                if (const int k = c.skill(sk::ASC_KATAR); k && id != sk::ASC_BREAKER && c.weapon == W_KATAR) addRate(10 + 2 * k);
                i64 m = 0;
                if (undead || t.m.race == RC_DEMON) m += c.skill(sk::AL_DEMONBANE) * static_cast<int>(3 + (b.level + 1) * 0.05);
                if (const int k = c.skill(sk::HT_BEASTBANE); k && (t.m.race == RC_BRUTE || t.m.race == RC_INSECT))
                    m += 4 * k + (b.on(Buff::SoulLink) && second == 11 ? b.stats[0] : 0);
                d += m + weaponMastery(c, b.riding, c.type1);
                if (lh) d2 += m + weaponMastery(c, b.riding, c.type2);
                if (id == sk::NJ_SYURIKEN) add(3 * c.skill(sk::NJ_TOBIDOUGU));
                if (id == sk::NJ_KUNAI) add(60);
            }
        } else if (h.div < 0) {
            h.div = -h.div;
        }
        if (id == sk::CR_GRANDCROSS) return h;
        add(2 * c.skill(sk::BS_WEAPONRESEARCH));
        if (id == sk::TF_POISON) add(15 * lv);
        // weapon_attack_attr_fix
        if (!(nk & 0x10)) {
            if (d > 0) {
                d = fix(d, ratio);
                if (id == sk::MC_CARTREVOLUTION) d = fix(d, attr(E_NEUTRAL));
                if (id == sk::GS_GROUNDDRIFT) d += fix(50 * lv, attr(E_NEUTRAL));
            }
            if (lh && d2 > 0) d2 = fix(d2, attr(sk ? element : c.eleL));
            if (b.on(Buff::MagnumFire)) {  // 20% of a normal attack in fire
                Rolls v = u;
                v.atk = u.element;
                add(fix(base(false, arrow ? 2 : 0, v) * 20 / 100, attr(E_FIRE)));
            }
        }
        // weapon_attack_attacker_cards
        if (id != sk::CR_SHIELDBOOMERANG) {
            d += h.div * s.right.star;
            if (lh) d2 += h.div * s.left.star;
        }
        add(static_cast<i64>(h.div) * (id == sk::MO_FINGEROFFENSIVE ? h.div : b.on(Buff::SpiritSpheres)) * 3);
        if ((d || d2) && !(nk & 0x8)) {
            d = d * (cards / 10) / 100;
            if (lh)
                if (const auto it = s.left.addClass.find(t.m.id); it != s.left.addClass.end()) d2 = d2 * (100 + it->second) / 100;
        }
        if (id == sk::CR_SHIELDBOOMERANG || id == sk::PA_SHIELDCHAIN) add(10 * b.worn[kHandL].refine);
        if (t.m.plant) {
            d = rh ? 1 : 0, d2 = lh ? 1 : 0;
            h.div = 1;
            return h;
        }
        return h;
    }
    // weapon_attack_double_attack, weapon_attack_hands, weapon_attack_final_damage
    Hit hands(Hit h, int times) const {
        if (t.m.plant) return h;
        h.right *= times;
        bool rh = true, lh = false;
        if (!sk) {
            if (c.type1 == 0 && c.type2 > 0) rh = false, lh = true;
            if (c.atkL) lh = true;
        }
        if (!rh && lh) h.right = h.left, h.left = 0;
        else if (rh && lh) {
            if (h.right) h.right = std::max<i64>(1, h.right * (50 + 10 * c.skill(sk::AS_RIGHT)) / 100);
            if (h.left) h.left = std::max<i64>(1, h.left * (30 + 10 * c.skill(sk::AS_LEFT)) / 100);
        } else if (c.weapon == W_KATAR && !sk) {
            h.left = h.right * (1 + 2 * c.skill(sk::TF_DOUBLE)) / 100;
            if (h.right && !h.left) h.left = 1;
        }
        h.right = std::max<i64>(0, h.right), h.left = std::max<i64>(0, h.left);
        if (b.on(Buff::LexAeterna)) h.right *= 2, h.left *= 2;
        return h;
    }

    int weaponCards() const {  // the product of weapon_attack_attacker_cards, per mille
        const Sum& s = c.s;
        const int boss = t.m.boss ? RC_BOSS : RC_NONBOSS;
        const bool noEle = sk && sk->nk & 0x10;
        const bool left = !arrowState;  // left_cardfix_to_right: only hits without ammo
        const auto of = [&](int right, int l, int arrow) { return 100 + right + (left ? l : arrow); };
        int k = 1000;
        k = k * of(s.right.addRace[t.m.race], s.left.addRace[t.m.race], s.arrowRace[t.m.race]) / 100;
        if (left || !noEle) k = k * of(s.right.addEle[t.m.ele], s.left.addEle[t.m.ele], s.arrowEleAdd[t.m.ele]) / 100;
        k = k * of(s.right.addSize[t.m.size], s.left.addSize[t.m.size], s.arrowSize[t.m.size]) / 100;
        k = k * of(s.right.addRace2[t.m.race2], s.left.addRace2[t.m.race2], 0) / 100;
        k = k * of(s.right.addRace[boss], s.left.addRace[boss], s.arrowRace[boss]) / 100;
        if (const auto it = s.right.addClass.find(t.m.id); it != s.right.addClass.end()) k = k * (100 + it->second) / 100;
        if (longRange()) k = k * (100 + s.longRate) / 100;
        return k;
    }
    int magicCards() const {
        const Sum& s = c.s;
        int k = 1000;
        k = k * (100 + s.magicRace[t.m.race]) / 100;
        if (!(sk->nk & 0x10)) k = k * (100 + s.magicEle[t.m.ele]) / 100;
        k = k * (100 + s.magicSize[t.m.size]) / 100;
        k = k * (100 + s.magicRace[t.m.boss ? RC_BOSS : RC_NONBOSS]) / 100;
        k = k * (100 + s.magicAtkEle[element]) / 100;
        if (const auto it = s.magicClass.find(t.m.id); it != s.magicClass.end()) k = k * (100 + it->second) / 100;
        return k;
    }

    int magicRatio() const {
        switch (sk->id) {
            case sk::MG_NAPALMBEAT: case sk::MG_FIREBALL: return 100 + lv * 10 - 30;
            case sk::MG_SOULSTRIKE: return 100 + (t.undead ? 5 * lv : 0);
            case sk::MG_FIREWALL: case sk::NJ_KAENSIN: return 50;
            case sk::MG_THUNDERSTORM: return 80;
            case sk::MG_FROSTDIVER: return 100 + 10 * lv;
            case sk::AL_HOLYLIGHT: return 125 * (b.on(Buff::SoulLink) && jobKind(b.job).second == 8 ? 5 : 1);
            case sk::AL_RUWACH: return 145;
            case sk::WZ_FROSTNOVA: return 100 + (100 + lv * 10) * 2 / 3 - 100;
            case sk::WZ_FIREPILLAR: return 20;
            case sk::WZ_SIGHTRASHER: return 100 + 20 * lv;
            case sk::WZ_VERMILION: return 80 + 20 * lv;
            case sk::WZ_WATERBALL: return 100 + 30 * lv;
            case sk::WZ_STORMGUST: return 100 + 40 * lv;
            case sk::HW_NAPALMVULCAN: return 70 + 10 * lv;
            case sk::SL_STIN: return t.m.size ? 1 : 100 + 10 * lv;
            case sk::SL_STUN: return t.m.size != 2 ? 100 + 5 * lv : 1;
            case sk::SL_SMA: return 40 + b.level;
            case sk::NJ_KOUENKA: return 90;
            case sk::NJ_BAKUENRYU: return 100 + 50 * (lv - 1);
            case sk::NJ_HYOUSYOURAKU: return 100 + 50 * lv;
            case sk::NJ_RAIGEKISAI: return 160 + 40 * lv;
            case sk::NJ_KAMAITACHI: return 100 + 100 * lv;
            default: return 100;
        }
    }
    Hit magic(const Rolls& u) const {  // battle_calc_magic_attack
        const Sum& s = c.s;
        Hit h;
        h.div = levelValue(sk->num, lv);
        i64& d = h.right;
        d = 1;
        if (t.m.plant) {
            h.right = h.div = std::abs(h.div);
            return h;
        }
        if (sk->id == sk::HW_GRAVITATION) d = 200 + 200 * lv;
        else {
            d += c.matkMin + (c.matkMax > c.matkMin ? Rolls::of(u.magic, 1 + c.matkMax - c.matkMin) : 0);
            d = d * magicRatio() / 100;
            if (sk->id == sk::WZ_FIREPILLAR) d += 50;
        }
        if (const auto it = s.skillAtk.find(sk->id); it != s.skillAtk.end()) d += d * it->second / 100;
        const int boss = t.m.boss ? RC_BOSS : RC_NONBOSS;
        bool im = sk->nk & 0x20;
        if (s.ignoreMdefEle & 1u << t.m.ele || s.ignoreMdefRace & 1u << t.m.race || s.ignoreMdefRace & 1u << boss) im = true;
        if (!im) {
            int m = t.mdef, m2 = t.mdef2;
            if (int ig = s.ignoreMdef[boss] + s.ignoreMdef[t.m.race]) {
                ig = std::min(ig, 100);
                m -= m * ig / 100, m2 -= m2 * ig / 100;
            }
            d = d * (100 - m) / 100 - m2;
        }
        if (sk->id == sk::CR_GRANDCROSS) d = (weapon(false, u).right + d) * (100 + 40 * lv) / 100;
        d = std::max<i64>(1, d);
        if (!(sk->nk & 0x10)) d = fix(d, ratio);
        if (!(sk->nk & 0x8) && cards != 1000) d = d * (cards / 10) / 100;
        if (h.div > 1) d *= h.div;
        else if (h.div < 0) h.div = -h.div;
        d = std::max<i64>(0, d);
        if (d && d < h.div) d = h.div;
        if (b.on(Buff::LexAeterna)) d *= 2;
        return h;
    }
    Hit misc(const Rolls& u) const {  // battle_calc_misc_attack
        Hit h;
        h.div = levelValue(sk->num, lv);
        i64& d = h.right;
        const int dex = c.p[4], in = c.p[3];
        int nk = sk->nk;
        switch (sk->id) {
            case sk::HT_LANDMINE: d = static_cast<i64>(lv) * (dex + 75) * (100 + in) / 100; break;
            case sk::HT_BLASTMINE: d = static_cast<i64>(lv) * (dex / 2 + 50) * (100 + in) / 100; break;
            case sk::HT_CLAYMORETRAP: d = static_cast<i64>(lv) * (dex / 2 + 75) * (100 + in) / 100; break;
            case sk::HT_BLITZBEAT: case sk::SN_FALCONASSAULT:
                d = (dex / 10 + in / 2 + c.skill(sk::HT_STEELCROW) * 3 + 40) * 2;
                if (sk->id == sk::SN_FALCONASSAULT) d = d * 5 * (150 + 70 * lv) / 100;
                break;
            case sk::TF_THROWSTONE: d = 50; break;
            case sk::BA_DISSONANCE: d = 30 + lv * 10 + 3 * c.skill(sk::BA_MUSICALLESSON); break;
            case sk::PA_PRESSURE: d = 500 + 300 * lv; break;
            case sk::CR_ACIDDEMONSTRATION: d = static_cast<i64>(7) * t.m.vit * in * in / std::max(1, 10 * (t.m.vit + in)); break;
            case sk::GS_FLING: d = b.jobLevel; break;
            case sk::ASC_BREAKER: d = 500 + Rolls::of(u.extra, 500) + 5 * lv * in; nk |= 0x10; break;
            default: break;
        }
        if (h.div > 1) d *= h.div;
        else if (h.div < 0) h.div = -h.div;
        if (const auto it = c.s.skillAtk.find(sk->id); it != c.s.skillAtk.end()) d += d * it->second / 100;
        d = std::max<i64>(0, d);
        if (d && t.m.plant) d = 1;
        if (!(nk & 0x10)) d = fix(d, attr(element));
        d = std::max<i64>(0, d);
        if (d && d < h.div) d = h.div;
        if (b.on(Buff::LexAeterna)) d *= 2;
        return h;
    }
    Hit one(bool crit, int times, const Rolls& u) const {
        if (sk && sk->kind == 2) return magic(u);
        if (sk && sk->kind == 3) return misc(u);
        Hit h = hands(weapon(crit, u), times);
        if (sk && sk->id == sk::ASC_BREAKER && !t.m.plant) h.right += misc(u).right;
        return h;
    }
};

double halton(int i, int base) {
    double f = 1, r = 0;
    for (int k = i; k > 0; k /= base) f /= base, r += f * (k % base);
    return r;
}
constexpr int kSamples = 128;
const std::vector<Rolls>& samples() {
    static const std::vector<Rolls> v = [] {
        std::vector<Rolls> out;
        for (int i = 1; i <= kSamples; ++i) {
            Rolls u;
            u.atk = halton(i, 2), u.arrow = halton(i, 3), u.vit = halton(i, 5), u.over = halton(i, 7), u.magic = halton(i, 2);
            u.atk2 = halton(i, 11), u.arrow2 = halton(i, 13), u.over2 = halton(i, 17), u.extra = halton(i, 3), u.element = halton(i, 19);
            out.push_back(u);
        }
        return out;
    }();
    return v;
}
struct Spread { i64 min = 0, max = 0; double avg = 0; };
Spread spread(const Fight& f, bool crit, int times) {
    constexpr double kTop = 0.999999999;
    Rolls lo, hi;
    hi.atk = hi.atk2 = hi.arrow = hi.arrow2 = hi.over = hi.over2 = hi.extra = hi.magic = hi.element = kTop;
    lo.vit = kTop;  // the most of the monster's VIT takes the most
    const bool pierce = (f.sk && f.sk->id == sk::MO_INVESTIGATE) || f.c.s.right.ratioRace || f.c.s.right.ratioEle || f.c.s.left.ratioRace || f.c.s.left.ratioEle;
    Spread s;
    s.min = f.one(crit, times, lo).total(), s.max = f.one(crit, times, hi).total();
    if (pierce) {  // there the defense adds to the damage
        lo.vit = 0, hi.vit = kTop;
        s.min = std::min(s.min, f.one(crit, times, lo).total()), s.max = std::max(s.max, f.one(crit, times, hi).total());
    }
    for (const Rolls& u : samples()) s.avg += static_cast<double>(f.one(crit, times, u).total());
    s.avg /= kSamples;
    return s;
}

Result hitOf(const Build& b, const Self& c, const Target& t, const SkillRow* skr, int lv) {
    Result r;
    const Sum& s = c.s;
    Fight f{b, c, t, skr, lv, false, 0, 100, 1000, 0, 0};
    const int kind = skr ? skr->kind : 1;
    const int id = skr ? skr->id : 0;
    f.arrowState = kind == 1 && (skr ? skr->ammo != 0 : shoots(c.weapon));
    int e = skr ? levelValue(skr->ele, lv) : -1;
    if (kind == 1) {
        if (e == -1) {
            e = c.eleR;
            if (f.arrowState && s.arrowEle) e = s.arrowEle;
        } else if (e == -2) {
            e = b.on(Buff::WeaponElement);
        }
    } else if (kind == 2) {
        e = e == -1 ? c.eleR : e == -2 ? b.on(Buff::WeaponElement) : e;
    }
    f.element = e < 0 || e >= E_N ? 0 : e;
    f.ratio = f.attr(f.element);
    f.cards = kind == 1 ? f.weaponCards() : kind == 2 ? f.magicCards() : 1000;
    r.element = f.element;
    r.elementRate = skr && skr->nk & 0x10 ? 100 : f.ratio;
    r.cardRate = skr && skr->nk & 0x8 ? 1000 : f.cards;
    r.immune = r.elementRate <= 0;

    // critical, sure hits, the hit roll
    double crit = 0;
    if (kind == 1 && (!skr || id == sk::KN_AUTOCOUNTER || id == sk::SN_SHARPSHOOTING || id == sk::NJ_KIRIKAGE)) {
        int cri = c.cri + s.critRace[t.m.race];
        if (f.arrowState) cri += s.arrowCri;
        if (c.weapon == W_KATAR) cri <<= 1;
        cri -= t.m.luk * 2;
        if (b.on(Buff::Sleep) && !t.m.boss) cri <<= 1;
        if (id == sk::KN_AUTOCOUNTER) cri <<= 1;
        if (id == sk::SN_SHARPSHOOTING) cri += 200;
        if (id == sk::NJ_KIRIKAGE) cri += 250 + 50 * lv;
        crit = id == sk::KN_AUTOCOUNTER ? 1.0 : std::clamp(cri, 0, 1000) / 1000.0;  // auto_counter_type: always
    }
    double hit = 1;
    if (kind != 2 && !(skr && skr->nk & 0x40) && !t.sure) {
        int rate = 80 + c.hit - t.flee;
        if (kind == 1) {
            if (f.arrowState || id == sk::HT_PHANTASMIC) rate += s.arrowHit;
            switch (id) {
                case sk::SM_BASH: case sk::KN_PIERCE: rate += rate * 5 * lv / 100; break;
                case sk::SM_MAGNUM: rate += rate * 10 * lv / 100; break;
                case sk::KN_AUTOCOUNTER: case sk::PA_SHIELDCHAIN: rate += rate * 20 / 100; break;
                case sk::AS_SONICBLOW: if (c.skill(sk::AS_SONICACCEL)) rate += rate * 50 / 100; break;
                default: break;
            }
            rate += rate * 2 * c.skill(sk::BS_WEAPONRESEARCH) / 100;
            const double sure = std::clamp(s.perfectHit, 0, 100) / 100.0;
            hit = sure + (1 - sure) * std::clamp(rate, 5, 100) / 100.0;
            if (id == sk::AS_SPLASHER || (id == sk::CR_SHIELDBOOMERANG && b.on(Buff::SoulLink) && jobKind(b.job).second == 14)) hit = 1;
        } else {
            hit = std::clamp(rate, 5, 100) / 100.0;
        }
    }
    double twice = 0;
    if (!skr) {
        const int da = c.skill(sk::TF_DOUBLE);
        if ((da > 0 && c.type1 == W_DAGGER) || s.doubleRate > 0) twice = std::clamp(std::max(5 * da, s.doubleRate), 0, 100) / 100.0;
        else if (c.type1 == W_REVOLVER) twice = std::clamp(5 * c.skill(sk::GS_CHAINACTION), 0, 100) / 100.0;
    }
    r.hit = 100 * hit, r.crit = 100 * crit, r.twice = 100 * twice;
    const Spread n = spread(f, false, 1);
    r.min = n.min, r.max = n.max;
    r.avg = static_cast<i64>(n.avg + 0.5);
    Rolls mid;
    r.strikes = f.one(false, 1, mid).div;
    double each = n.avg;
    if (twice > 0) each = (1 - twice) * n.avg + twice * spread(f, false, 2).avg;
    if (!skr && s.randomPer > 0) each += n.avg * s.randomAdd / 100.0 * std::min(s.randomPer, 100) / 100.0;
    r.perUse = (1 - crit) * hit * each;
    if (crit > 0) {
        const Spread k = spread(f, true, 1);
        r.critMin = k.min, r.critMax = k.max;
        r.critAvg = static_cast<i64>(k.avg + 0.5);
        r.perUse += crit * k.avg;
    }
    return r;
}
}  // namespace

// ---- tables ---------------------------------------------------------------------------------------------------------
int placeMask(int place) { return place >= 0 && place < kPlaces ? kMasks[place] : 0; }
const ItemRow* item(u32 id) {
    static std::size_t n = 0;
    static const ItemRow* const t = itemRows(n);
    return id ? byId(t, n, id) : nullptr;
}
const SkillRow* skill(int id) {
    static std::size_t n = 0;
    static const SkillRow* const t = skillRows(n);
    return id > 0 ? byId(t, n, static_cast<u32>(id)) : nullptr;
}
const JobRow* job(int id) {
    static std::size_t n = 0;
    static const JobRow* const t = jobRows(n);
    return id >= 0 ? byId(t, n, static_cast<u32>(id)) : nullptr;
}
int levelValue(const char* s, int lv) {
    for (int i = 1; i < lv; ++i) {
        const char* next = std::strchr(s, ':');
        if (!next) break;
        s = next + 1;
    }
    return std::atoi(s);
}
Mob mobOf(int id) {
    std::size_t n = 0, nr = 0;
    const ref::Mob* const mobs = ref::mobs(n);
    const MobRow* const rows = mobRows(nr);
    const ref::Mob* const m = byId(mobs, n, static_cast<u32>(id));
    const MobRow* const x = byId(rows, nr, static_cast<u32>(id));
    Mob o;
    if (!m || !x) return o;
    o.id = id;
    o.lv = static_cast<int>(m->lv), o.hp = static_cast<int>(m->hp);
    // one byte with a sign at the server: 301 in the table is 45 in a fight
    o.def = static_cast<signed char>(m->def & 0xFF), o.mdef = static_cast<signed char>(m->mdef & 0xFF);
    o.size = std::min<int>(m->size, 2), o.race = std::min<int>(m->race, RC_DRAGON);
    o.ele = m->ele % 10, o.eleLv = std::clamp(m->ele / 20, 1, 4);
    o.race2 = x->race2 & 15;
    const auto least = [](int v) { return std::max(1, v); };  // mob.c
    o.str = least(x->str), o.agi = least(x->agi), o.vit = least(x->vit), o.int_ = least(x->int_), o.dex = least(x->dex), o.luk = least(x->luk);
    o.boss = x->mode & 0x20, o.plant = x->mode & 0x40;
    return o;
}

const std::vector<BuffInfo>& buffs() {
    static const std::vector<BuffInfo> v = {
        {Buff::AspdPotion, "aspd", 0, 0, 3, 0},
        {Buff::FoodStr, "str", 0, 0, 10, 0}, {Buff::FoodAgi, "agi", 0, 0, 10, 0}, {Buff::FoodVit, "vit", 0, 0, 10, 0},
        {Buff::FoodInt, "int", 0, 0, 10, 0}, {Buff::FoodDex, "dex", 0, 0, 10, 0}, {Buff::FoodLuk, "luk", 0, 0, 10, 0},
        {Buff::AllStats, "all", 0, 0, 10, 0}, {Buff::AtkPotion, "atk", 0, 0, 30, 0}, {Buff::MatkPotion, "matk", 0, 0, 30, 0},
        {Buff::HitFood, "hit", 0, 0, 30, 0}, {Buff::FleeFood, "flee", 0, 0, 30, 0}, {Buff::CritItem, "crit", 0, 14536, 30, 0},
        {Buff::WeaponElement, "element", 0, 0, 9, 0},
        {Buff::Blessing, "blessing", sk::AL_BLESSING, 0, 10, 1}, {Buff::IncreaseAgi, "incagi", sk::AL_INCAGI, 0, 10, 1},
        {Buff::Impositio, "impositio", sk::PR_IMPOSITIO, 0, 5, 1}, {Buff::Gloria, "gloria", sk::PR_GLORIA, 0, 1, 1},
        {Buff::Angelus, "angelus", sk::AL_ANGELUS, 0, 10, 1}, {Buff::CrazyUproar, "loud", sk::MC_LOUD, 0, 1, 1},
        {Buff::ImproveConcentration, "improve", sk::AC_CONCENTRATION, 0, 10, 1}, {Buff::TrueSight, "truesight", sk::SN_SIGHT, 0, 10, 1},
        {Buff::WindWalk, "windwalk", sk::SN_WINDWALK, 0, 10, 1}, {Buff::Adrenaline, "adrenaline", sk::BS_ADRENALINE, 0, 2, 1},
        {Buff::TwoHandQuicken, "quicken", sk::KN_TWOHANDQUICKEN, 0, 1, 1}, {Buff::SpearQuicken, "spearquicken", sk::CR_SPEARQUICKEN, 0, 10, 1},
        {Buff::WeaponPerfection, "perfection", sk::BS_WEAPONPERFECT, 0, 1, 1}, {Buff::PowerThrust, "overthrust", sk::BS_OVERTHRUST, 0, 5, 1},
        {Buff::MaxPowerThrust, "maxoverthrust", sk::WS_OVERTHRUSTMAX, 0, 5, 1}, {Buff::MaximizePower, "maximize", sk::BS_MAXIMIZE, 0, 1, 1},
        {Buff::AuraBlade, "aurablade", sk::LK_AURABLADE, 0, 5, 1}, {Buff::Concentration, "concentration", sk::LK_CONCENTRATION, 0, 5, 1},
        {Buff::Berserk, "berserk", sk::LK_BERSERK, 0, 1, 1}, {Buff::SelfProvoke, "provoke", sk::SM_PROVOKE, 0, 10, 1},
        {Buff::EnchantDeadlyPoison, "edp", sk::ASC_EDP, 0, 5, 1}, {Buff::MagnumFire, "magnum", sk::SM_MAGNUM, 0, 1, 1},
        {Buff::SpiritSpheres, "spheres", sk::MO_CALLSPIRITS, 0, 15, 1}, {Buff::Fury, "fury", sk::MO_EXPLOSIONSPIRITS, 0, 5, 1},
        {Buff::GatlingFever, "gatling", sk::GS_GATLINGFEVER, 0, 10, 1}, {Buff::Adjustment, "adjustment", sk::GS_ADJUSTMENT, 0, 1, 1},
        {Buff::MadnessCanceler, "madness", sk::GS_MADNESSCANCEL, 0, 1, 1}, {Buff::IncreasingAccuracy, "increasing", sk::GS_INCREASING, 0, 1, 1},
        {Buff::Nen, "nen", sk::NJ_NEN, 0, 5, 1}, {Buff::SoulLink, "soullink", 0, 0, 1, 1}, {Buff::BattleOrders, "orders", 0, 0, 1, 1},
        {Buff::MysticalAmplification, "amplify", sk::HW_MAGICPOWER, 0, 10, 1}, {Buff::Suffragium, "suffragium", sk::PR_SUFFRAGIUM, 0, 3, 1},
        {Buff::Memorize, "memorize", sk::PF_MEMORIZE, 0, 1, 1},
        {Buff::AssassinCross, "asscross", sk::BA_ASSASSINCROSS, 0, 10, 2}, {Buff::Humming, "humming", sk::DC_HUMMING, 0, 10, 2},
        {Buff::FortunesKiss, "fortune", sk::DC_FORTUNEKISS, 0, 10, 2}, {Buff::DrumBattlefield, "drum", sk::BD_DRUMBATTLEFIELD, 0, 5, 2},
        {Buff::Nibelungen, "nibelungen", sk::BD_RINGNIBELUNGEN, 0, 5, 2}, {Buff::Bragi, "bragi", sk::BA_POEMBRAGI, 0, 10, 2},
        {Buff::Whistle, "whistle", sk::BA_WHISTLE, 0, 10, 2}, {Buff::AppleIdun, "idun", sk::BA_APPLEIDUN, 0, 10, 2},
        {Buff::MobProvoke, "mobprovoke", sk::SM_PROVOKE, 0, 10, 3}, {Buff::SignumCrucis, "signum", sk::AL_CRUCIS, 0, 10, 3},
        {Buff::EternalChaos, "chaos", sk::BD_ETERNALCHAOS, 0, 1, 3}, {Buff::LexAeterna, "aeterna", sk::PR_LEXAETERNA, 0, 1, 3},
        {Buff::Frozen, "frozen", 0, 0, 1, 3}, {Buff::Sleep, "sleep", 0, 0, 1, 3}, {Buff::MobQuagmire, "quagmire", sk::WZ_QUAGMIRE, 0, 5, 3},
        {Buff::MindBreaker, "mindbreaker", sk::PF_MINDBREAKER, 0, 5, 3},
        {Buff::Onslaught, "onslaught", 0, 0, 7, 4}, {Buff::ElementMark, "mark", 0, 0, 1, 4},
    };
    return v;
}

JobKind jobKind(int j) {
    JobKind k;
    if (j >= 4023 && j <= 4045) k.baby = true, j = j == 4045 ? 23 : j - 4023;
    else if (j >= 4001 && j <= 4022) k.reborn = true, j -= 4001;
    static constexpr int kBase[22] = {0, 1, 2, 3, 4, 5, 6, 1, 4, 2, 5, 3, 6, 1, 1, 4, 2, 6, 5, 3, 3, 1};
    if (j >= 0 && j < 22) {
        k.base = kBase[j];
        k.second = j == 13 ? 7 : j == 21 ? 14 : j;
        k.branch = j < 7 ? 0 : j <= 13 ? 1 : 2;
    } else if (j == 23) k.base = 0, k.second = 23, k.branch = 1;
    else if (j == 24 || j == 25) k.base = k.second = j;
    else if (j == 4046) k.base = k.second = 4046;
    else if (j == 4047 || j == 4048) k.base = 4046, k.second = 4047, k.branch = 1;
    else if (j == 4049) k.base = 4046, k.second = 4049, k.branch = 2;
    return k;
}
int maxJobLevel(int j) {  // the server's exp.txt
    const JobKind k = jobKind(j);
    if (k.second == 23) return 99;
    if (k.second == 0) return 10;
    if (k.second == 24 || k.second == 25) return 70;
    return k.reborn && k.branch ? 70 : 50;
}
int treeJob(int j) {  // the class whose skill tree it has: the mounted looks have none of their own
    if (j == 13 || j == 21) return j == 13 ? 7 : 14;
    if (j == 4014 || j == 4022) return j == 4014 ? 4008 : 4015;
    return j == 4048 ? 4047 : j;
}
static bool ofClass(const Build& b, const ItemRow& it) {
    int bit = jobKind(b.job).second;
    switch (bit) {
        case 20: bit = 19; break;  // the dancer shares the bard's
        case 23: bit = 0; break;
        case 4046: bit = 21; break;
        case 4047: bit = 22; break;
        case 4049: bit = 23; break;
        default: break;
    }
    return (it.jobs & 1u << bit) != 0;
}
bool canWear(const Build& b, const ItemRow& it, bool byLevel) {  // pc_isequip
    if (it.type == 6) return true;
    const JobKind k = jobKind(b.job);
    if (!ofClass(b, it)) return false;
    if (!(it.upper & 1 << (k.reborn ? 1 : k.baby ? 2 : 0))) return false;
    if (it.sex != 2 && it.sex != (b.male ? 1 : 0)) return false;
    return !byLevel || b.level >= std::min<int>(it.elv, 99);
}
bool fits(const Build& b, const ItemRow& it, int place) {
    if (place == kAmmo) return it.type == 10;
    if (it.type != 4 && it.type != 5) return false;
    if (place == kHandL && it.type == 4) return it.loc == 0x2 && jobKind(b.job).second == 12 && it.view != W_KATAR;  // two weapons: assassins
    if (place == kHandR) return it.type == 4;
    return it.loc & kMasks[place];
}
int placeFor(const ItemRow& it, int place) {
    if (it.type == 4 && (it.loc & 0x22) == 0x22) return kHandR;
    if (it.loc & kHeads && place >= kHeadLow && place <= kHeadTop)
        return it.loc & 0x100 ? kHeadTop : it.loc & 0x200 ? kHeadMid : kHeadLow;
    return place;
}
bool taken(const Build& b, int place, int* by) {
    for (int q = 0; q < kPlaces; ++q)
        if (q != place && spots(b, q) & kMasks[place]) {
            if (by) *by = q;
            return true;
        }
    return false;
}
bool isStone(const ItemRow& card) { return card.type == 6 && card.view == 1; }
bool cardFits(const ItemRow& card, const ItemRow& into, int place) {
    if (card.type != 6) return false;
    if (card.loc == 0) return true;  // an enchant stone for anything
    if (into.type == 4) return card.loc & 0x2;
    return card.loc & into.loc & (place == kHandL ? 0x20 : 0xFFFF);
}
bool offered(const Build& b, const ItemRow& card, const ItemRow& into, int place, int slot) {
    return cardFits(card, into, place) && isStone(card) == (slot >= into.slots) && ofClass(b, card);
}
void dropForeign(Build& b) {
    for (Worn& w : b.worn) {
        const ItemRow* const it = item(w.id);
        if (!it) continue;
        if (!canWear(b, *it, false)) { w = Worn{}; continue; }
        for (u32& c : w.cards)
            if (const ItemRow* const card = item(c); card && card->type == 6 && !ofClass(b, *card)) c = 0;
    }
    for (int p = 0; p < kPlaces; ++p)  // a second weapon: assassins only
        if (const ItemRow* const it = item(b.worn[static_cast<usize>(p)].id); it && !fits(b, *it, p)) b.worn[static_cast<usize>(p)] = Worn{};
}
bool hasSkill(int j, int id) {
    std::size_t n = 0;
    const skilltree::Row* const rows = skilltree::rows(n);
    j = treeJob(j);
    return std::any_of(rows, rows + n, [&](const skilltree::Row& r) { return r.job == j && r.id == id; });
}
bool buffWorks(const Build& b, Buff k) {  // status.c sc_start_immune, sc_start_cancel_others
    const ItemRow* const l = item(b.worn[kHandL].id);
    const int w = l && l->type == 4 ? -1 : weaponType(b);
    switch (k) {
        case Buff::Adrenaline: return w == W_1HAXE || w == W_2HAXE || w == W_MACE;
        case Buff::TwoHandQuicken: return (w == W_2HSWORD || w == W_1HSWORD);  // a one-hand sword: the linked skill
        case Buff::SpearQuicken: return w == W_1HSPEAR || w == W_2HSPEAR;
        case Buff::GatlingFever: return w == W_GATLING;
        case Buff::PowerThrust: return !b.on(Buff::MaxPowerThrust);
        case Buff::Adjustment: return !b.on(Buff::MadnessCanceler);
        case Buff::AspdPotion: return !(w == W_1HSWORD && b.on(Buff::TwoHandQuicken));
        case Buff::Frozen: return !b.on(Buff::Sleep);
        default: return true;
    }
}
int weaponType(const Build& b) {
    return typeOf(item(b.worn[kHandR].id));
}
int pointsFor(int stat) { return (stat + 9) / 10 + 1; }  // pc_need_status_point
int pointsUsed(const Build& b) {
    int n = 0;
    for (int s : b.stats)
        for (int v = 1; v < s; ++v) n += pointsFor(v);
    return n;
}
int pointsAll(const Build& b) { return statPointsAt(b.level) + (jobKind(b.job).reborn ? 52 : 0); }

static const skilltree::Row* treeRow(int j, int id) {
    std::size_t n = 0;
    const skilltree::Row* const rows = skilltree::rows(n);
    const skilltree::Row* const r = std::find_if(rows, rows + n, [&](const skilltree::Row& x) { return x.job == j && x.id == id; });
    return r == rows + n ? nullptr : r;
}
bool hasFirstClass(int j) {
    const JobKind k = jobKind(j);
    return k.branch > 0 && k.second != 23;  // a super novice was a novice only
}
int skillPointsAll(const Build& b) {
    if (jobKind(b.job).second == 0) return b.jobLevel - 1;
    return 9 + (hasFirstClass(b.job) ? b.firstLv - 1 : 0) + b.jobLevel - 1;  // the novice's 9 first
}
int skillPointsUsed(const Build& b) {  // pc_calc_skillpoint
    int n = 0;
    const int j = treeJob(b.job);
    for (const auto& s : b.skills)
        if (const skilltree::Row* const r = treeRow(j, s.first); r && !r->free) n += s.second;
    return n;
}
void setSkill(Build& b, int id, int lv) {
    const int j = treeJob(b.job);
    const skilltree::Row* const r = treeRow(j, id);
    if (!r) return;
    lv = std::clamp(lv, id == sk::NV_BASIC && jobKind(b.job).second != 0 ? 9 : 0, static_cast<int>(r->maxLv));
    const auto levelOf = [&](int i) { const auto it = b.skills.find(static_cast<u16>(i)); return it == b.skills.end() ? 0 : it->second; };
    const int was = levelOf(id);
    if (lv) b.skills[static_cast<u16>(id)] = lv; else b.skills.erase(static_cast<u16>(id));
    if (lv > 0)
        for (const skilltree::Need& nd : r->need)
            if (nd.id && nd.id != id && levelOf(nd.id) < nd.lv) setSkill(b, nd.id, nd.lv);
    if (lv >= was) return;
    std::size_t n = 0;
    const skilltree::Row* const rows = skilltree::rows(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (rows[i].job != j || rows[i].id == id || !levelOf(rows[i].id)) continue;
        for (const skilltree::Need& nd : rows[i].need)
            if (nd.id == id && nd.lv > lv) { setSkill(b, rows[i].id, 0); break; }
    }
}
void ownSkills(Build& b) {
    const int j = treeJob(b.job);
    for (auto it = b.skills.begin(); it != b.skills.end();) it = treeRow(j, it->first) ? std::next(it) : b.skills.erase(it);
    if (jobKind(b.job).second != 0) b.skills[static_cast<u16>(sk::NV_BASIC)] = 9;
}

std::vector<u16> jobHits(int j) {
    static const int kHits[] = {
        sk::SM_BASH, sk::SM_MAGNUM, sk::MC_MAMMONITE, sk::HT_POWER, sk::AC_DOUBLE, sk::AC_SHOWER, sk::AC_CHARGEARROW, sk::TF_POISON,
        sk::TF_SPRINKLESAND, sk::TF_THROWSTONE, sk::KN_PIERCE, sk::KN_SPEARSTAB, sk::KN_SPEARBOOMERANG, sk::KN_BRANDISHSPEAR,
        sk::KN_BOWLINGBASH, sk::KN_AUTOCOUNTER, sk::KN_CHARGEATK, sk::AS_SONICBLOW, sk::AS_GRIMTOOTH, sk::AS_SPLASHER, sk::AS_VENOMKNIFE,
        sk::MC_CARTREVOLUTION, sk::RG_BACKSTAP, sk::RG_RAID, sk::RG_INTIMIDATE, sk::CR_SHIELDCHARGE, sk::CR_SHIELDBOOMERANG,
        sk::CR_HOLYCROSS, sk::CR_GRANDCROSS, sk::AM_DEMONSTRATION, sk::AM_ACIDTERROR, sk::CR_ACIDDEMONSTRATION, sk::MO_TRIPLEATTACK,
        sk::MO_CHAINCOMBO, sk::MO_COMBOFINISH, sk::MO_FINGEROFFENSIVE, sk::MO_INVESTIGATE, sk::MO_EXTREMITYFIST, sk::MO_BALKYOUNG,
        sk::CH_PALMSTRIKE, sk::CH_TIGERFIST, sk::CH_CHAINCRUSH, sk::BA_MUSICALSTRIKE, sk::DC_THROWARROW, sk::CG_ARROWVULCAN,
        sk::LK_SPIRALPIERCE, sk::LK_HEADCRUSH, sk::LK_JOINTBEAT, sk::PA_PRESSURE, sk::PA_SACRIFICE, sk::PA_SHIELDCHAIN,
        sk::ASC_METEORASSAULT, sk::ASC_BREAKER, sk::SN_SHARPSHOOTING, sk::SN_FALCONASSAULT, sk::HT_BLITZBEAT, sk::HT_PHANTASMIC,
        sk::HT_LANDMINE, sk::HT_BLASTMINE, sk::HT_CLAYMORETRAP, sk::HT_FREEZINGTRAP, sk::WS_CARTTERMINATION, sk::HW_MAGICCRASHER,
        sk::TK_STORMKICK, sk::TK_DOWNKICK, sk::TK_TURNKICK, sk::TK_COUNTER, sk::TK_JUMPKICK, sk::GS_TRIPLEACTION, sk::GS_BULLSEYE,
        sk::GS_MAGICALBULLET, sk::GS_TRACKING, sk::GS_PIERCINGSHOT, sk::GS_RAPIDSHOWER, sk::GS_DESPERADO, sk::GS_DUST, sk::GS_FULLBUSTER,
        sk::GS_SPREADATTACK, sk::GS_FLING, sk::NJ_SYURIKEN, sk::NJ_KUNAI, sk::NJ_HUUMA, sk::NJ_TATAMIGAESHI, sk::NJ_KASUMIKIRI,
        sk::NJ_KIRIKAGE, sk::NJ_ISSEN, sk::MG_NAPALMBEAT, sk::MG_SOULSTRIKE, sk::MG_COLDBOLT, sk::MG_FROSTDIVER, sk::MG_FIREBALL,
        sk::MG_FIREWALL, sk::MG_FIREBOLT, sk::MG_LIGHTNINGBOLT, sk::MG_THUNDERSTORM, sk::AL_HOLYLIGHT, sk::AL_RUWACH, sk::WZ_FIREPILLAR,
        sk::WZ_SIGHTRASHER, sk::WZ_METEOR, sk::WZ_JUPITEL, sk::WZ_VERMILION, sk::WZ_WATERBALL, sk::WZ_FROSTNOVA, sk::WZ_STORMGUST,
        sk::WZ_EARTHSPIKE, sk::WZ_HEAVENDRIVE, sk::HW_NAPALMVULCAN, sk::HW_GRAVITATION, sk::PR_MAGNUS, sk::SL_STIN, sk::SL_STUN, sk::SL_SMA,
        sk::NJ_KOUENKA, sk::NJ_KAENSIN, sk::NJ_BAKUENRYU, sk::NJ_HYOUSENSOU, sk::NJ_HYOUSYOURAKU, sk::NJ_HUUJIN, sk::NJ_RAIGEKISAI,
        sk::NJ_KAMAITACHI};
    std::vector<u16> out;
    std::size_t n = 0;
    const skilltree::Row* const rows = skilltree::rows(n);
    j = treeJob(j);
    const auto in = [](const auto& list, int id) { return std::find(std::begin(list), std::end(list), id) != std::end(list); };
    for (std::size_t i = 0; i < n; ++i)
        if (rows[i].job == j && in(kHits, rows[i].id) &&
            std::find(out.begin(), out.end(), rows[i].id) == out.end())
            out.push_back(rows[i].id);
    return out;
}

Result compute(const Build& given) {
    Build b = given;
    for (const BuffInfo& i : buffs())
        if (given.on(i.id) && !buffWorks(given, i.id)) b.set(i.id, 0);
    Stats st;
    std::vector<Ignored> ignored;
    const Self c = character(b, st, ignored);
    const Mob m = mobOf(b.mob);
    const Target t = target(b, m);
    const SkillRow* const s = skill(b.skill);
    const int lv = s ? std::clamp<int>(b.skillLv, 1, s->max) : 1;
    Result r = hitOf(b, c, t, s, lv);
    const int adelay = 2 * c.amotion;
    if (!s) {
        r.useMs = adelay;
        // Raging Trifecta Blow comes instead of a part of the normal attacks
        if (const int tl = c.skill(sk::MO_TRIPLEATTACK); tl > 0) {
            const double share = (30 - tl) / 100.0;
            r.perUse = (1 - share) * r.perUse + share * hitOf(b, c, t, skill(sk::MO_TRIPLEATTACK), tl).perUse;
        }
    } else {  // skill_castfix, skill_castfix_sc, skill_delayfix
        i64 cast = levelValue(s->cast, lv);
        if (!(s->castNoDex & 1)) cast = cast * std::max(0, kCastDex - c.p[4]) / kCastDex;
        if (!(s->castNoDex & 4)) {
            cast = cast * std::max(0, c.s.castRate) / 100;
            if (const auto it = c.s.skillCast.find(s->id); it != c.s.skillCast.end()) cast += cast * it->second / 100;
        }
        if (!(s->castNoDex & 2)) {
            cast -= cast * 15 * b.on(Buff::Suffragium) / 100;
            if (b.on(Buff::Memorize)) cast >>= 1;
            if (const int lvB = b.on(Buff::Bragi)) cast -= cast * (3 * lvB + songStat() / 10 + kLesson) / 100;
        }
        cast = std::max<i64>(0, cast);
        i64 delay = levelValue(s->delay, lv);
        if (delay == 0) delay = s->kind == 2 || s->nk & 1 ? 300 : adelay;  // default_skill_delay
        else if (delay < 0) delay = -delay + c.amotion;
        else if (s->id == sk::MO_TRIPLEATTACK || s->id == sk::MO_CHAINCOMBO || s->id == sk::MO_COMBOFINISH || s->id == sk::CH_TIGERFIST || s->id == sk::CH_CHAINCRUSH)
            delay -= 4 * c.p[1] - 2 * c.p[4];
        else if (!(s->delayNoDex & 1)) delay = delay * std::max(0, kCastDex - c.p[4]) / kCastDex;
        if (!(s->delayNoDex & 2)) {
            if (const int lvB = b.on(Buff::Bragi)) delay -= delay * ((lvB < 10 ? 3 * lvB : 50) + songStat() / 10 + kLesson) / 100;
            if (b.on(Buff::SoulLink) && ((s->id == sk::AS_SONICBLOW && jobKind(b.job).second == 12) || (s->id == sk::CR_SHIELDBOOMERANG && jobKind(b.job).second == 14)))
                delay /= 2;
        }
        if (!(s->delayNoDex & 4)) delay = delay * std::max(0, c.s.delayRate) / 100;
        delay = std::max<i64>(10, delay);
        r.castMs = static_cast<double>(cast);
        r.useMs = static_cast<double>(cast + delay);
    }
    r.stats = st;
    r.mob = m;
    r.ignored = std::move(ignored);
    // Lex Aeterna doubles the next hit only and ends: it is in the damage of one attack, not in all of them
    const double plain = b.on(Buff::LexAeterna) ? r.perUse / 2 : r.perUse;
    r.dps = r.useMs > 0 ? plain * 1000.0 / r.useMs : 0;
    r.hitsToKill = plain > 0 ? std::ceil(std::max(1.0, (m.hp - r.perUse) / plain + 1.0)) : 0;
    // what would stop it in the game
    const auto trouble = [&](Trouble k) { r.troubles.push_back(k); };
    const ItemRow* const am = item(b.worn[kAmmo].id);
    const bool needs = s ? s->ammo != 0 : shoots(c.weapon);
    if (needs && !am) trouble(Trouble::NoAmmo);
    else if (needs) {
        const int want = s && s->ammo > 1 && !shoots(c.weapon) ? s->ammo : c.weapon == W_BOW || c.weapon == W_MUSICAL || c.weapon == W_WHIP ? 1 : c.weapon == W_GRENADE ? 5 : isGun(c.weapon) ? 3 : 0;
        if (want && am->view != want) trouble(Trouble::WrongAmmo);
    }
    if (s && s->weapons && !(s->weapons & 1u << (c.dual ? c.type1 : c.weapon))) trouble(Trouble::WrongWeapon);
    if (s && (s->shield || s->id == sk::CR_SHIELDBOOMERANG || s->id == sk::PA_SHIELDCHAIN)) {
        const ItemRow* sh = item(b.worn[kHandL].id);
        if (!sh || sh->type != 5) trouble(Trouble::NoShield);
    }
    if (s && s->id == sk::MO_FINGEROFFENSIVE && !b.on(Buff::SpiritSpheres)) trouble(Trouble::NoSpheres);
    for (const Worn& w : b.worn)
        if (const ItemRow* it = item(w.id); it && !canWear(b, *it)) { trouble(Trouble::NotWearable); break; }
    return r;
}

double sharePct(const Build& b, const Result& whole, int place, int slot) {
    Build o = b;
    Worn& w = o.worn[static_cast<usize>(place)];
    if (slot >= 0) w.cards[static_cast<usize>(slot)] = 0;
    else w = Worn{};
    const Result r = compute(o);
    return r.dps > 0 ? (whole.dps / r.dps - 1.0) * 100.0 : 0.0;
}

// ---- a build in a file: "key value ..." lines --------------------------------------------------------------------------
std::string save(const Build& b) {
    std::string o = "build 1\n";
    const auto line = [&](const std::string& k, std::initializer_list<i64> v) {
        o += k;
        for (i64 x : v) o += " " + std::to_string(x);
        o += "\n";
    };
    line("job", {b.job, b.level, b.jobLevel, b.male, b.riding});
    line("stats", {b.stats[0], b.stats[1], b.stats[2], b.stats[3], b.stats[4], b.stats[5]});
    for (int i = 0; i < kPlaces; ++i) {
        const Worn& w = b.worn[static_cast<usize>(i)];
        if (w.id) line("worn", {i, w.id, w.refine, w.cards[0], w.cards[1], w.cards[2], w.cards[3], w.forgeEle, w.stars});
    }
    for (const auto& s : b.skills)
        if (s.second > 0) line("skill", {s.first, s.second});
    if (b.firstLv != 50) line("first", {b.firstLv});
    for (const BuffInfo& i : buffs())
        if (b.on(i.id)) line(std::string("buff ") + i.key, {b.on(i.id)});
    line("hit", {b.skill, b.skillLv});
    line("mob", {b.mob});
    return o;
}
bool load(const std::string& text, Build& out) {
    Build b;
    bool head = false;
    for (usize at = 0; at < text.size();) {
        const usize nl = std::min(text.find('\n', at), text.size());
        std::vector<std::string> f;
        for (usize i = at; i < nl;) {
            while (i < nl && (text[i] == ' ' || text[i] == '\r' || text[i] == '\t')) ++i;
            const usize s = i;
            while (i < nl && text[i] != ' ' && text[i] != '\r' && text[i] != '\t') ++i;
            if (i > s) f.push_back(text.substr(s, i - s));
        }
        at = nl + 1;
        if (f.empty()) continue;
        const auto num = [&](usize i, int lo, int hi) { return i < f.size() ? static_cast<int>(std::clamp<long long>(std::atoll(f[i].c_str()), lo, hi)) : lo; };
        if (f[0] == "build") head = num(1, 0, 1000) == 1;
        else if (f[0] == "job") {
            b.job = num(1, 0, 5000);
            b.level = num(2, 1, 99), b.jobLevel = num(3, 1, 99);
            b.male = num(4, 0, 1), b.riding = num(5, 0, 1);
        } else if (f[0] == "stats") {
            for (usize i = 0; i < 6; ++i) b.stats[i] = num(i + 1, 1, 99);
        } else if (f[0] == "worn") {
            const int p = num(1, 0, kPlaces - 1);
            Worn& w = b.worn[static_cast<usize>(p)];
            const ItemRow* it = item(static_cast<u32>(num(2, 0, 65535)));
            if (!it || !fits(b, *it, p)) continue;
            w.id = it->id;
            w.refine = static_cast<u8>(num(3, 0, 20));
            for (usize c = 0; c < 4; ++c) {
                const ItemRow* card = item(static_cast<u32>(num(4 + c, 0, 65535)));
                w.cards[c] = card && card->type == 6 ? card->id : 0;
            }
            w.forgeEle = static_cast<u8>(num(8, 0, 4)), w.stars = static_cast<u8>(num(9, 0, 3));
        } else if (f[0] == "first") b.firstLv = num(1, 40, 50);
        else if (f[0] == "skill") {
            const int id = num(1, 0, 65535);
            if (const SkillRow* s = skill(id)) b.skills[static_cast<u16>(id)] = num(2, 0, s->max);
        } else if (f[0] == "buff" && f.size() > 2) {
            for (const BuffInfo& i : buffs())
                if (f[1] == i.key) b.set(i.id, num(2, 0, i.max));
        } else if (f[0] == "hit") {
            b.skill = num(1, 0, 65535), b.skillLv = num(2, 1, 10);
        } else if (f[0] == "mob") {
            b.mob = num(1, 0, 65535);
        }
    }
    if (!head || !job(b.job)) return false;
    out = b;
    return true;
}

}  // namespace uaro::calc
