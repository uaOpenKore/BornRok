#pragma once
// What the bot's window shows of config.txt: the options by section and the conditions of the blocks, with their words.
// Only BotWindow.cpp includes this. An option that is not here is still in "All settings" under its own name.
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace uaro::bot {

// type: h = heading, b = on/off, c = one of a few (opts "value=words|..."), n = number, t = text
struct OptionDef {
    int section, tab;  // the numbers of BotWindow's sections
    char type;
    const char *key, *en, *opts = "", *unit = "";
};

constexpr OptionDef kOptions[] = {
    // 0 Fight: attack
    {0, 0, 'h', "", "Whom to attack"},
    {0, 0, 'c', "attackAuto", "Attack monsters", "-1=never, not even in answer|0=no|1=only answer|2=attack on sight"},
    {0, 0, 'b', "attackAuto_inLockOnly", "Only on the chosen map"},
    {0, 0, 'b', "attackAuto_notInTown", "Not in towns"},
    {0, 0, 'b', "attackAuto_onlyWhenSafe", "Only when no players are near"},
    {0, 0, 'c', "attackAuto_party", "Help the party", "0=no|1=yes|2=only the monsters that attack it"},
    {0, 0, 'b', "attackAuto_followTarget", "Attack what the leader attacks"},
    {0, 0, 'b', "attackLooters", "Attack monsters that take the loot"},
    {0, 0, 'b', "aggressiveAntiKS", "Fight for my monster if a player hits it"},
    {0, 0, 'h', "", "How to attack"},
    {0, 0, 'b', "attackUseWeapon", "Hit with the weapon"},
    {0, 0, 'b', "attackDistanceAuto", "Distance by the weapon"},
    {0, 0, 'n', "attackDistance", "Come up to", "", "cells"},
    {0, 0, 'n', "attackMaxDistance", "Attack from no farther than", "", "cells"},
    {0, 0, 'n', "attackMaxRouteTime", "Longest way to a monster", "", "seconds"},
    {0, 0, 'n', "attackMinPlayerDistance", "Not closer to other players than", "", "cells"},
    {0, 0, 'n', "attackMinPortalDistance", "Not closer to a portal than", "", "cells"},
    {0, 0, 'b', "attackCanSnipe", "Shoot over cliffs"},
    {0, 0, 'b', "attackChangeTarget", "Switch to the one that attacks me on the way"},
    {0, 0, 'b', "attackNoGiveup", "Never give up on a monster"},
    {0, 0, 'b', "runFromTarget", "Keep away while attacking"},
    {0, 0, 'n', "runFromTarget_dist", "Keep this distance", "", "cells"},
    {0, 0, 'b', "autoMakeArrows", "Make arrows from the loot"},
    // 0 Fight: equipment
    {0, 1, 'h', "", "What to wear in a fight (empty = as it is)"},
    {0, 1, 't', "attackEquip_rightHand", "Right hand"},
    {0, 1, 't', "attackEquip_leftHand", "Left hand"},
    {0, 1, 't', "attackEquip_topHead", "Head, top"},
    {0, 1, 't', "attackEquip_midHead", "Head, middle"},
    {0, 1, 't', "attackEquip_lowHead", "Head, bottom"},
    {0, 1, 't', "attackEquip_armor", "Armor"},
    {0, 1, 't', "attackEquip_robe", "Garment"},
    {0, 1, 't', "attackEquip_shoes", "Shoes"},
    {0, 1, 't', "attackEquip_leftAccessory", "Left accessory"},
    {0, 1, 't', "attackEquip_rightAccessory", "Right accessory"},
    {0, 1, 't', "attackEquip_arrow", "Arrows"},
    // 0 Fight: following
    {0, 2, 'b', "follow", "Follow a player"},
    {0, 2, 't', "followTarget", "Name of the player"},
    {0, 2, 'n', "followDistanceMax", "Go after them from", "", "cells"},
    {0, 2, 'n', "followDistanceMin", "Come up to", "", "cells"},
    {0, 2, 'b', "followSitAuto", "Sit down together"},
    {0, 2, 'b', "followFaceDirection", "Look the same way"},
    {0, 2, 'h', "", "Protecting (tank)"},
    {0, 2, 'b', "tankMode", "Take the monsters off a player"},
    {0, 2, 't', "tankModeTarget", "Name of the player"},
    // 3 Healing
    {3, 0, 'h', "", "Rest"},
    {3, 0, 'n', "sitAuto_hp_lower", "Sit down when HP is below", "", "%"},
    {3, 0, 'n', "sitAuto_hp_upper", "Stand up when HP is above", "", "%"},
    {3, 0, 'n', "sitAuto_sp_lower", "Sit down when SP is below", "", "%"},
    {3, 0, 'n', "sitAuto_sp_upper", "Stand up when SP is above", "", "%"},
    {3, 0, 'b', "sitAuto_over_50", "Rest even with 50% weight and more"},
    {3, 0, 'b', "sitAuto_idle", "Sit when there is nothing to do"},
    {3, 0, 'b', "useSelf_skill_smartHeal", "Pick the Heal level by the lost HP"},
    // 4 Items
    {4, 0, 'h', "", "Picking up"},
    {4, 0, 'c', "itemsTakeAuto", "Pick up the loot", "0=no|1=yes|2=before anything else"},
    {4, 0, 'c', "itemsGatherAuto", "Pick up what lies around", "0=no|1=when nobody attacks|2=always"},
    {4, 0, 'b', "itemsTakeAuto_party", "Pick up after the party"},
    {4, 0, 'h', "", "Weight"},
    {4, 0, 'n', "itemsMaxWeight", "Stop picking up at", "", "%"},
    {4, 0, 'n', "itemsMaxWeight_sellOrStore", "Go to the storage / shop at", "", "%"},
    {4, 0, 'n', "itemsMaxNum_sellOrStore", "Go there with this many kinds of items"},
    {4, 0, 'n', "cartMaxWeight", "Most weight in the cart"},
    // 5 Map
    {5, 0, 'h', "", "Where to play"},
    {5, 0, 't', "lockMap", "Map (for example prt_fild08)"},
    {5, 0, 'n', "lockMap_x", "Point on the map: X"},
    {5, 0, 'n', "lockMap_y", "Point on the map: Y"},
    {5, 0, 'n', "lockMap_randX", "Spread around it: X", "", "cells"},
    {5, 0, 'n', "lockMap_randY", "Spread around it: Y", "", "cells"},
    {5, 0, 't', "allowedMaps", "Leave the game on any map but these"},
    {5, 0, 'h', "", "Walking"},
    {5, 0, 'c', "route_randomWalk", "Walk around looking for monsters", "0=no|1=yes|2=yes, without leaving the map"},
    {5, 0, 'b', "route_randomWalk_inTown", "Also in towns"},
    {5, 0, 'n', "route_randomWalk_maxRouteTime", "Longest walk", "", "seconds"},
    {5, 0, 'b', "route_avoidWalls", "Keep away from walls"},
    {5, 0, 'n', "route_maxWarpFee", "Pay for a warp no more than", "", "zeny"},
    {5, 0, 'b', "route_teleport", "Teleport instead of a long walk"},
    {5, 0, 'n', "route_teleport_minDistance", "Teleport if the way is longer than", "", "cells"},
    {5, 0, 'h', "", "Save point"},
    {5, 0, 't', "saveMap", "Map of my save point"},
    {5, 0, 'b', "saveMap_warpToBuyOrSell", "Return there to sell and buy"},
    {5, 0, 'h', "", "After death"},
    {5, 0, 'b', "autoMoveOnDeath", "Go to a place"},
    {5, 0, 't', "autoMoveOnDeath_map", "Map"},
    {5, 0, 'n', "autoMoveOnDeath_x", "X"},
    {5, 0, 'n', "autoMoveOnDeath_y", "Y"},
    // 6 Safety: teleport
    {6, 0, 'h', "", "Teleport away"},
    {6, 0, 'n', "teleportAuto_hp", "HP below", "", "%"},
    {6, 0, 'n', "teleportAuto_sp", "SP below", "", "%"},
    {6, 0, 'n', "teleportAuto_minAggressives", "Attacked by this many monsters", "", "and more (0 = never)"},
    {6, 0, 'n', "teleportAuto_minAggressivesInLock", "The same on the chosen map", "", "and more (0 = never)"},
    {6, 0, 'n', "teleportAuto_maxDmg", "One hit took this much HP", "", "and more (0 = never)"},
    {6, 0, 'n', "teleportAuto_maxDmgInLock", "The same on the chosen map", "", "and more (0 = never)"},
    {6, 0, 'b', "teleportAuto_deadly", "The next hit can kill"},
    {6, 0, 'n', "teleportAuto_atkMiss", "Missed in a row", "", "(0 = never)"},
    {6, 0, 'b', "teleportAuto_unstuck", "Stuck on the way"},
    {6, 0, 'b', "teleportAuto_lostTarget", "Lost the monster"},
    {6, 0, 'b', "teleportAuto_attackedWhenSitting", "Attacked while resting"},
    {6, 0, 'b', "teleportAuto_portal", "Appeared next to a portal"},
    {6, 0, 'b', "teleportAuto_idle", "Nothing to do for some time"},
    {6, 0, 'b', "teleportAuto_search", "No monsters around: look elsewhere"},
    {6, 0, 'h', "", "How"},
    {6, 0, 'c', "teleportAuto_useSkill", "Teleport by", "0=Fly Wing|1=the Teleport skill|2=the skill, if no players are near|3=the skill without its menu"},
    {6, 0, 'b', "teleportAuto_onlyWhenSafe", "Only when no players are near"},
    // 6 Safety: leaving
    {6, 1, 'h', "", "Leave the game"},
    {6, 1, 'b', "dcOnDeath", "The character died"},
    {6, 1, 'b', "dcOnStorageFull", "The storage is full"},
    {6, 1, 'b', "dcOnEmptyArrow", "Out of arrows"},
    {6, 1, 'n', "dcOnZeny", "Zeny at or below", "", "or less (0 = never)"},
    {6, 1, 'b', "dcOnPM", "A private message came"},
    {6, 1, 'b', "dcOnMute", "The chat was muted"},
    // 6 Safety: other players
    {6, 2, 'h', "", "Requests"},
    {6, 2, 'c', "dealAuto", "Trade requests", "0=leave to me|1=refuse|2=accept|3=accept after the other side"},
    {6, 2, 'c', "partyAuto", "Party invitations", "0=leave to me|1=refuse|2=accept"},
    {6, 2, 'b', "guildAutoDeny", "Refuse guild invitations"},
    {6, 2, 'h', "", "Players near"},
    {6, 2, 'c', "teleportAuto_allPlayers", "Teleport away from any player", "0=no|1=yes|2=yes, and respawn"},
    // 7 Town
    {7, 0, 'h', "", "Storage"},
    {7, 0, 'b', "storageAuto", "Put items into the storage"},
    {7, 0, 'c', "storageAuto_useChatCommand", "Open the storage", "=go to a Kafra|@storage=on the spot: @storage|@gstorage=guild storage: @gstorage"},
    {7, 0, 'n', "itemsMaxWeight_sellOrStore", "When the weight is over", "", "%"},
    {7, 0, 't', "storageAuto_npc", "Kafra: map x y"},
    {7, 0, 'n', "storageAuto_distance", "Come up to", "", "cells"},
    {7, 0, 'c', "storageAuto_npc_type", "Talk with the Kafra", "1=usual|2=with one more page|3=by the steps below"},
    {7, 0, 't', "storageAuto_npc_steps", "Talk steps"},
    {7, 0, 'n', "minStorageZeny", "Go only with this much zeny"},
    {7, 0, 'b', "relogAfterStorage", "Log in again afterwards"},
    {7, 0, 'h', "", "Selling"},
    {7, 0, 'b', "sellAuto", "Sell items to a shop"},
    {7, 0, 't', "sellAuto_npc", "Shop: map x y"},
    {7, 0, 'n', "sellAuto_distance", "Come up to", "", "cells"},
    {7, 0, 'h', "", "My shop"},
    {7, 0, 'b', "shopAuto_open", "Open my shop (Vending)"},
    {7, 0, 'b', "shop_random", "Items in random order"},
};
constexpr int kOptionN = static_cast<int>(sizeof(kOptions) / sizeof(kOptions[0]));

struct Condition { const char *key, *en, *hint; };
constexpr Condition kConditions[] = {
    {"lvl", "Skill level", "10"},
    {"dist", "Distance, cells", "1.5"},
    {"maxDist", "Farthest distance, cells", ""},
    {"maxCastTime", "Longest cast, seconds", ""},
    {"minCastTime", "Shortest cast, seconds", ""},
    {"hp", "My HP", "< 50%"},
    {"sp", "My SP", "> 20%"},
    {"weight", "My weight", "< 50%"},
    {"zeny", "My zeny", "> 1000"},
    {"homunculus_hp", "Homunculus HP", "< 50%"},
    {"homunculus_sp", "Homunculus SP", "< 50%"},
    {"homunculus_dead", "The homunculus is dead", "1"},
    {"onAction", "While the bot is doing", "attack, route, sitAuto"},
    {"whenStatusActive", "With this effect on me", "Blessing"},
    {"whenStatusInactive", "Without this effect on me", "Blessing"},
    {"whenFollowing", "While following", "1"},
    {"whenIdle", "When there is nothing to do", "1"},
    {"spirit", "Spirit spheres", ">= 5"},
    {"amuletType", "Amulet", ""},
    {"aggressives", "How many attack me", ">= 3"},
    {"partyAggressives", "How many attack the party", ">= 3"},
    {"previousDamage", "Damage of the last hit", ""},
    {"stopWhenHit", "Not while I am being hit", "1"},
    {"inLockOnly", "Only on the chosen map", "1"},
    {"notWhileSitting", "Not while sitting", "1"},
    {"notInTown", "Not in towns", "1"},
    {"inMap", "Only on these maps", "prt_fild08"},
    {"notInMap", "Not on these maps", ""},
    {"timeout", "Not more often than, seconds", "10"},
    {"monsters", "Only against these monsters", "Poring, Drops"},
    {"notMonsters", "Not against these monsters", ""},
    {"monstersCount", "How many monsters are near", ">= 3"},
    {"maxAttempts", "Most tries on one monster", ""},
    {"maxUses", "Most uses on one monster", "1"},
    {"target_hp", "HP of the target", "< 80%"},
    {"target_deltaHp", "HP the target lost", ""},
    {"target_dead", "The target is dead", "1"},
    {"target_elementMark", "Element mark: Wind, any, none", "Wind"},
    {"target_whenStatusActive", "The target has this effect", ""},
    {"target_whenStatusInactive", "The target does not have this effect", "Blessing"},
    {"target", "Names of the party members", ""},
    {"target_isJob", "Only these jobs", "Knight, Priest"},
    {"target_isNotJob", "Not these jobs", ""},
    {"target_aggressives", "How many attack the target", ">= 1"},
    {"target_monsters", "The target is attacked by", ""},
    {"target_timeout", "On one player not more often than, seconds", ""},
    {"inInventory", "With this in the bag", "Blue Gemstone > 5"},
    {"inCart", "With this in the cart", ""},
    {"fromItem", "Use this item for the skill", "Level 5 Cold Bolt"},
    {"isSelfSkill", "The skill is cast on myself", "1"},
    {"manualAI", "Also under manual control", "1"},
    {"afterSkill", "After the skill", "Triple Attack"},
    {"waitBeforeUse", "Wait before use, seconds", ""},
    {"equip_topHead", "Put on: head, top", ""},
    {"equip_midHead", "Put on: head, middle", ""},
    {"equip_lowHead", "Put on: head, bottom", ""},
    {"equip_leftHand", "Put on: left hand", ""},
    {"equip_rightHand", "Put on: right hand", ""},
    {"equip_leftAccessory", "Put on: left accessory", ""},
    {"equip_rightAccessory", "Put on: right accessory", ""},
    {"equip_robe", "Put on: garment", ""},
    {"equip_armor", "Put on: armor", ""},
    {"equip_shoes", "Put on: shoes", ""},
    {"equip_arrow", "Put on: arrows", ""},
    {"topHead", "Head, top", ""},
    {"midHead", "Head, middle", ""},
    {"lowHead", "Head, bottom", ""},
    {"leftHand", "Left hand", ""},
    {"rightHand", "Right hand", ""},
    {"leftAccessory", "Left accessory", ""},
    {"rightAccessory", "Right accessory", ""},
    {"robe", "Garment", ""},
    {"armor", "Armor", ""},
    {"shoes", "Shoes", ""},
    {"arrow", "Arrows", ""},
    {"whileSitting", "Also while sitting", "1"},
    {"npc", "Shop: map x y", "prt_in 126 76"},
    {"standpoint", "Stand at: map x y", ""},
    {"distance", "Come up to, cells", "5"},
    {"price", "Price no more than", ""},
    {"minAmount", "When fewer than", "2"},
    {"maxAmount", "Fill up to", "100"},
    {"passive", "Only when at the storage anyway", "1"},
    {"dcOnEmpty", "Leave the game when it is over", "1"},
};

inline const Condition* conditionOf(const std::string& k) {
    for (const Condition& c : kConditions)
        if (k == c.key) return &c;
    return nullptr;
}
inline const char* conditionEn(const std::string& k) { const Condition* c = conditionOf(k); return c ? c->en : k.c_str(); }
inline std::string conditionHint(const std::string& k) { const Condition* c = conditionOf(k); return c ? c->hint : ""; }

// The keys a block may have: the ones of uOK210's config.txt.
inline std::vector<std::string> blockSchema(const std::string& name) {
    using V = std::vector<std::string>;
    static const V self = {"hp", "sp", "weight", "zeny", "homunculus_hp", "homunculus_sp", "homunculus_dead", "onAction",
                           "whenStatusActive", "whenStatusInactive", "whenFollowing", "whenIdle", "spirit", "amuletType",
                           "aggressives", "partyAggressives", "monsters", "notMonsters", "monstersCount", "stopWhenHit",
                           "inLockOnly", "notWhileSitting", "notInTown", "inMap", "notInMap", "timeout", "inInventory",
                           "inCart", "manualAI"};
    static const V cast = {"lvl", "fromItem", "maxCastTime", "minCastTime"};
    static const V wear = {"topHead", "midHead", "lowHead", "leftHand", "rightHand", "leftAccessory", "rightAccessory",
                           "robe", "armor", "shoes", "arrow"};
    V out;
    auto add = [&out](const V& v) { out.insert(out.end(), v.begin(), v.end()); };
    if (name == "attackSkillSlot") {
        add({"lvl", "dist", "fromItem", "maxCastTime", "minCastTime"}), add(self);
        add({"previousDamage", "maxAttempts", "maxUses", "target_hp", "target_deltaHp", "target_elementMark",
             "target_whenStatusActive", "target_whenStatusInactive", "isSelfSkill"});
        for (const std::string& w : wear) out.push_back("equip_" + w);
    } else if (name == "useSelf_skill") {
        add(cast), add(self);
    } else if (name == "useSelf_item") {
        add(self), add({"dcOnEmpty"});
    } else if (name == "partySkill") {
        add({"lvl", "dist", "fromItem", "maxCastTime", "minCastTime", "target", "target_hp", "target_deltaHp", "target_dead",
             "target_isJob", "target_isNotJob", "target_whenStatusActive", "target_whenStatusInactive",
             "target_aggressives", "target_monsters", "target_timeout", "isSelfSkill"});
        add(self);
    } else if (name == "attackComboSlot") {
        add({"afterSkill", "waitBeforeUse", "lvl", "dist", "maxUses", "isSelfSkill", "target_hp", "target_deltaHp",
             "target_elementMark", "monsters", "notMonsters", "monstersCount"});
    } else if (name == "equipAuto") {
        add(wear), add({"whileSitting", "target_elementMark"}), add(self);
    } else if (name == "buyAuto") {
        add({"npc", "standpoint", "distance", "price", "minAmount", "maxAmount"});
    } else if (name == "getAuto") {
        add({"minAmount", "maxAmount", "passive", "dcOnEmpty"});
    } else {
        add(self);
    }
    return out;
}

// The places of the body a key means (EQP_* bits), 0 = not about equipment. Both accessory places take any accessory.
inline int wearBits(const std::string& key) {
    static constexpr struct { const char* part; int bits; } kParts[] = {
        {"topHead", 0x100}, {"midHead", 0x200}, {"lowHead", 0x1}, {"leftHand", 0x20}, {"rightHand", 0x2}, {"leftAccessory", 0x88},
        {"rightAccessory", 0x88}, {"robe", 0x4}, {"armor", 0x10}, {"shoes", 0x40}, {"arrow", 0x8000}};
    const std::string part = key.substr(key.rfind('_') + 1);
    for (const auto& p : kParts)
        if (part == p.part) return p.bits;
    return 0;
}

// What a new block starts with.
inline std::vector<std::pair<std::string, std::string>> blockStart(const std::string& name) {
    if (name == "attackSkillSlot") return {{"lvl", "10"}, {"dist", "1.5"}, {"sp", "> 10%"}};
    if (name == "useSelf_skill") return {{"lvl", "10"}, {"sp", "> 10%"}, {"notInTown", "1"}};
    if (name == "partySkill") return {{"lvl", "10"}, {"dist", "3"}, {"sp", "> 10%"}, {"notInTown", "1"}};
    if (name == "useSelf_item") return {{"hp", "< 50%"}, {"notInTown", "1"}};
    if (name == "attackComboSlot") return {{"dist", "1.5"}, {"isSelfSkill", "1"}};
    if (name == "buyAuto") return {{"distance", "5"}, {"minAmount", "2"}, {"maxAmount", "3"}};
    if (name == "getAuto") return {{"minAmount", "2"}, {"maxAmount", "10"}};
    if (name == "doCommand") return {{"timeout", "60"}};
    return {};
}
// The first value of an added condition: its example, or 1 so that the line stays in the file.
inline std::string blockDefault(const std::string& key) {
    const Condition* c = conditionOf(key);
    return c && *c->hint ? c->hint : "1";
}

}  // namespace uaro::bot
