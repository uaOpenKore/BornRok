#pragma once
// The craft side of the build calculator (S. 2027-01-01): refining at the NPC and with the Whitesmith's skill, forging,
// brewing and cooking -- the chances and what it costs on average, by the server's rules (script.c refine2_classic_chance /
// refine2_do / refine20_skill, npc/merchants/refine.txt, skill.c skill_produce_mix).
#include "resource/BuildCalc.hpp"

namespace uaro::calc {

struct RefineWay {
    int weaponLv = 4;         // 1..4, 0 = armor
    bool bySkill = false;     // the Whitesmith's Upgrade Weapon: weapons only
    bool protection = false;  // the HD pair: a failure costs 3 levels, not the item (the NPC only)
    int dex = 1, luk = 1, jobLevel = 1;
};
int refineStep(const RefineWay& w, int refine);  // the chance from +refine to +refine+1, per 10000 (refine 0..19)
struct RefineCost {  // what it takes on average to bring a thing from `from` to `to`; a broken one is replaced by a +0
    double items = 1, tries = 0, ore = 0, extra = 0, hdOre = 0, hdExtra = 0, zeny = 0;
    double straight = 0;  // % of things that get there at the first go, without one failure
    u32 oreId = 0, extraId = 0, hdOreId = 0, hdExtraId = 0;
};
RefineCost refineCost(const RefineWay& w, int from, int to);

enum class CraftKind : u8 { Forge, Brew, Cook };
struct Material { u32 item; int amount; };  // amount 0 = the guide book, not spent
std::vector<const RecipeRow*> recipes(CraftKind kind);
std::vector<const RecipeRow*> recipes(CraftKind kind, int job);  // the ones that class can make
std::vector<Material> materials(const RecipeRow& r);
std::vector<u16> craftSkills(const RecipeRow& r);  // the skills its chance depends on
struct CraftWay {
    int dex = 1, luk = 1, int_ = 1, jobLevel = 1;
    bool baby = false;
    std::map<u16, int> skills;
    int element = 0, stars = 0;  // forging: a stone of the element, star crumbs 0..3
    int anvil = 0;               // 0 Anvil, 1 Oridecon, 2 Golden, 3 Emperium
    int kit = 1;                 // cooking: 1 Outdoor .. 5 Royal Cooking Kit, as the server numbers them
};
int craftChance(const RecipeRow& r, const CraftWay& w);  // per 10000, 0..10000

}  // namespace uaro::calc
