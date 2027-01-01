#pragma once
// The build calculator's tables (S. 2027-01-01): generated from the server's db/ by tools/gen_calc_db.py. Every table is
// sorted by id.
#include <cstddef>
#include <cstdint>

namespace uaro::calc {

struct ItemRow {
    std::uint32_t id;
    std::uint8_t type;  // 4 weapon, 5 armor, 6 card or enchant stone, 10 ammo
    std::uint16_t atk, def, weight;
    std::uint8_t slots, elv, wlv, refineable;
    std::uint32_t jobs;  // item_db's job mask; of a card: the classes it gives anything to
    std::uint8_t upper;  // 1 normal, 2 reborn, 4 baby
    std::uint8_t sex;    // 0 female, 1 male, 2 both
    std::uint16_t loc;   // EQP_*: where it is worn (a card: what it goes into, 0 = an enchant stone)
    std::uint16_t view;  // weapon type W_*, ammo type A_*; of a card 1 = an enchant stone
    std::uint8_t range;
    bool found;  // a player can get it on our server (tools/item_sources.py)
    const char* script;  // the bonus script, the names of constants and skills already numbers
};
struct MobRow { std::uint16_t id, str, agi, vit, int_, dex, luk; std::uint32_t mode; std::uint8_t race2; };
struct JobRow {
    std::uint16_t id;
    std::uint16_t hp, hpMul, sp;  // job_db1: HPFactor, HPMultiplicator, SPFactor
    std::uint16_t aspd[23];       // by weapon type
    const char* bonus;            // one digit per job level: 1 STR .. 6 LUK, 0 nothing
};
struct SkillRow {
    std::uint16_t id;
    const char* name;  // SM_BASH
    const char* title; // "Bash"
    std::uint8_t max;
    std::uint8_t kind;  // 0 none, 1 weapon, 2 magic, 3 misc
    std::uint8_t inf;   // 0 passive, 1 enemy, 2 ground, 4 self, 16 friend, 32 trap
    std::uint16_t nk;   // 1 no damage, 4 split, 8 no % cards, 16 no element, 32 ignores DEF, 64 ignores FLEE
    std::uint8_t hit;
    std::uint8_t ammo;  // ammo type mask it uses, 0 none
    std::uint8_t castNoDex, delayNoDex, shield;
    std::uint32_t weapons;  // bit per weapon type it needs, 0 = any
    const char *range, *ele, *num, *cast, *delay, *sp;  // per level "1:2:3", one number = the same at every level
};
struct RecipeRow {  // db/produce_db.txt; an item may have several
    std::uint16_t item;
    std::uint8_t kind;     // 1..3 a forged weapon of that level, 11..20 a dish, 21 metals, 22 potions, 23 converters
    std::uint16_t skill;   // 0 = a cooking kit
    std::uint8_t skillLv;
    const char* mats;      // "998:2,909:10"; an amount of 0 = the guide book, it stays
};
struct RefineBonus { std::uint8_t per, over, safe; };

const ItemRow* itemRows(std::size_t& n);
const MobRow* mobRows(std::size_t& n);
const JobRow* jobRows(std::size_t& n);
const SkillRow* skillRows(std::size_t& n);
int sizeFix(int size, int weapon);   // % of the weapon's attack against a small / medium / large target
int statPointsAt(int level);         // all stat points of a character of that level (reborn: +52)
const RecipeRow* recipeRows(std::size_t& n);
int refineChance(int wlv, int refine);  // the table's % from +refine to the next (refine 0..9; wlv 0 = armor)
const RefineBonus* refineBonus();    // 0 armor, 1..4 weapon level

}  // namespace uaro::calc
