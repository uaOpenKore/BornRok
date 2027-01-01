#pragma once
// The build calculator (S. 2027-01-01): a character's stats and the damage of its hits on a monster, by the server's own
// formulas (uAthena src/map/status.c, battle.c, pc.c) in the server's order and integer arithmetic. No drawing here.
#include "core/Types.hpp"
#include "resource/CalcData.hpp"

#include <array>
#include <map>
#include <string>
#include <vector>

namespace uaro::calc {

// Where a thing is worn, in the server's order (EQI_*): its bonuses are read in this order.
enum Place { kAccL, kAccR, kShoes, kGarment, kHeadLow, kHeadMid, kHeadTop, kArmor, kHandL, kHandR, kAmmo, kPlaces };
int placeMask(int place);  // EQP_*

enum class Buff : u8 {
    // potions and food
    AspdPotion,  // 1 Concentration, 2 Awakening, 3 Berserk
    FoodStr, FoodAgi, FoodVit, FoodInt, FoodDex, FoodLuk, AllStats, AtkPotion, MatkPotion, HitFood, FleeFood, CritItem,
    // the weapon's element: 1 water .. 9 undead (Ele_*), from a converter, an endow or a scroll
    WeaponElement,
    // skills on the character
    Blessing, IncreaseAgi, Impositio, Gloria, Angelus, CrazyUproar, ImproveConcentration, TrueSight, WindWalk, Adrenaline,
    TwoHandQuicken, SpearQuicken, WeaponPerfection, PowerThrust, MaxPowerThrust, MaximizePower, AuraBlade, Concentration, Berserk,
    SelfProvoke, EnchantDeadlyPoison, MagnumFire, SpiritSpheres, Fury, GatlingFever, Adjustment, MadnessCanceler, IncreasingAccuracy,
    Nen, SoulLink, BattleOrders, MysticalAmplification, Suffragium, Memorize,
    // songs of a bard / dancer with 100 in the stat and the lesson at 10
    AssassinCross, Humming, FortunesKiss, DrumBattlefield, Nibelungen, Bragi, Whistle, AppleIdun,
    // on the monster
    MobProvoke, SignumCrucis, EternalChaos, LexAeterna, Frozen, Sleep, MobQuagmire, MindBreaker,
    // the server's own rules
    Onslaught,    // steps of the streak on one monster
    ElementMark,  // the monster carries the mark of a weak element
    Count
};
struct BuffInfo {
    Buff id;
    const char* key;    // in a saved build
    u16 skill, item;    // whose name to show; both 0 = the text calc.buff_<key>
    u8 max;
    u8 group;           // 0 potions and food, 1 skills, 2 songs, 3 on the monster, 4 the server's rules
};
const std::vector<BuffInfo>& buffs();

struct Worn {
    u32 id = 0;
    u8 refine = 0;
    std::array<u32, 4> cards{};
    u8 forgeEle = 0, stars = 0;  // a forged weapon's element and star crumbs (0..3); then no cards
};
struct Build {
    int job = 0, level = 1, jobLevel = 1;
    bool male = true, riding = false;
    std::array<int, 6> stats{1, 1, 1, 1, 1, 1};  // STR AGI VIT INT DEX LUK
    std::array<Worn, kPlaces> worn{};            // a thing of several places is in its highest one (see placeFor)
    std::map<u16, int> skills;                   // the planned skills of the tree; the ones left out are 0
    int firstLv = 50;                            // the first class's job level when the second was taken (its skill points)
    std::array<u8, static_cast<usize>(Buff::Count)> buff{};
    int skill = 0, skillLv = 1;                  // what hits: 0 = the normal attack
    int mob = 1002;

    int on(Buff b) const { return buff[static_cast<usize>(b)]; }
    void set(Buff b, int lv) { buff[static_cast<usize>(b)] = static_cast<u8>(lv); }
};

struct Mob {  // the target, from ref::Mob and MobRow
    int id = 0, lv = 1, hp = 1, def = 0, mdef = 0, size = 0, race = 0, ele = 0, eleLv = 1, race2 = 0;
    int str = 0, agi = 0, vit = 0, int_ = 0, dex = 0, luk = 0;
    bool boss = false, plant = false;
};
Mob mobOf(int id);  // id 0 = no such monster

struct Stats {  // as the game's status window shows them
    std::array<int, 6> base{}, all{};
    int atk = 0, atkRefine = 0, matkMin = 0, matkMax = 0, hit = 0, flee = 0, flee2 = 0, cri = 0;  // flee2, cri in tenths
    int def = 0, def2 = 0, mdef = 0, mdef2 = 0, maxHp = 0, maxSp = 0;
    int amotion = 2000;  // ms; ASPD = 200 - amotion / 10
    double aspd() const { return 200.0 - amotion / 10.0; }
};
struct Ignored { u32 item; std::string what; };  // a bonus with a chance or a condition the calculation leaves out
enum class Trouble : u8 { NoAmmo, WrongAmmo, WrongWeapon, NoShield, NotWearable, NoSpheres };
struct Result {
    Stats stats;
    Mob mob;
    i64 min = 0, avg = 0, max = 0;              // a hit that lands, all its strikes together
    i64 critMin = 0, critAvg = 0, critMax = 0;
    double hit = 0, crit = 0, twice = 0;        // chances, % (twice: Double Attack / Chain Action, of the plain hits)
    int strikes = 1;                            // of one hit
    int element = 0, elementRate = 100;         // the hit's element and its % on the monster
    int cardRate = 1000;                        // the cards' product, per mille
    double perUse = 0;                          // the expected damage of one attack, misses and criticals counted
    double useMs = 0, castMs = 0;               // from one attack to the next, and the cast in it
    double dps = 0;
    double hitsToKill = 0;
    bool immune = false;
    std::vector<Ignored> ignored;
    std::vector<Trouble> troubles;
};

const ItemRow* item(u32 id);
const SkillRow* skill(int id);
const JobRow* job(int id);
int levelValue(const char* perLevel, int lv);  // "1:2:3" at lv

struct JobKind { int base = 0, second = 0; int branch = 0; bool reborn = false, baby = false; };
JobKind jobKind(int job);               // base: the first job's id, second: the normal 2nd job's id; branch 0 first, 1 2-1, 2 2-2
int maxJobLevel(int job);
bool canWear(const Build& b, const ItemRow& it, bool byLevel = true);
bool fits(const Build& b, const ItemRow& it, int place);      // that thing can be put into that place
int placeFor(const ItemRow& it, int place);                   // where it is kept: a hat of two places in the higher one
bool taken(const Build& b, int place, int* by = nullptr);     // a thing kept elsewhere covers this place too
bool cardFits(const ItemRow& card, const ItemRow& into, int place);
bool isStone(const ItemRow& card);                            // an enchant stone, not a card
// to choose from for that slot: cards for the item's own slots, stones for the others, nothing that is useless to the class
bool offered(const Build& b, const ItemRow& card, const ItemRow& into, int place, int slot);
void dropForeign(Build& b);                                   // takes off what the class cannot wear or use (the class changed)
bool hasSkill(int job, int id);                               // in the class's skill tree
bool buffWorks(const Build& b, Buff k);                       // false: needs another weapon, or another buff ends it
int weaponType(const Build& b);                               // W_* in the right hand
int pointsUsed(const Build& b);
int pointsAll(const Build& b);
int treeJob(int job);                                         // the class whose skill tree it has
int pointsFor(int stat);                                      // stat points the next +1 costs
int skillPointsUsed(const Build& b);
int skillPointsAll(const Build& b);                           // by the job levels, as the server gives them
bool hasFirstClass(int job);                                  // firstLv counts for it
// Sets a skill's level as a player can: raising it raises what it needs, lowering it drops what needs more of it.
void setSkill(Build& b, int id, int lv);
void ownSkills(Build& b);                                     // another class: only its own skills, Basic Skill learnt
std::vector<u16> jobHits(int job);                            // the skills of its tree that hit

// what the whole build does; `from` = every sampled value of a random roll comes from it
Result compute(const Build& b);
// how much of the expected damage one source gives, %: a card (slot 0..3) or the thing itself (slot -1)
double sharePct(const Build& b, const Result& whole, int place, int slot);

std::string save(const Build& b);
bool load(const std::string& text, Build& out);

}  // namespace uaro::calc
