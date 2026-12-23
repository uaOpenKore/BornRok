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
    const char *key, *en, *ru;
    const char *optsEn = "", *optsRu = "";
    const char *unitEn = "", *unitRu = "";
};

constexpr OptionDef kOptions[] = {
    // 0 Fight: attack
    {0, 0, 'h', "", "Whom to attack", "Кого атаковать"},
    {0, 0, 'c', "attackAuto", "Attack monsters", "Атаковать монстров",
     "-1=never, not even in answer|0=no|1=only answer|2=attack on sight", "-1=никогда, даже в ответ|0=нет|1=только отвечать|2=атаковать самому"},
    {0, 0, 'b', "attackAuto_inLockOnly", "Only on the chosen map", "Только на выбранной карте"},
    {0, 0, 'b', "attackAuto_notInTown", "Not in towns", "Не атаковать в городах"},
    {0, 0, 'b', "attackAuto_onlyWhenSafe", "Only when no players are near", "Только если рядом нет игроков"},
    {0, 0, 'c', "attackAuto_party", "Help the party", "Помогать группе", "0=no|1=yes|2=only the monsters that attack it", "0=нет|1=да|2=только против атакующих группу"},
    {0, 0, 'b', "attackAuto_followTarget", "Attack what the leader attacks", "Атаковать цель того, за кем иду"},
    {0, 0, 'b', "attackLooters", "Attack monsters that take the loot", "Атаковать тех, кто подбирает добычу"},
    {0, 0, 'b', "aggressiveAntiKS", "Fight for my monster if a player hits it", "Не уступать своего монстра другим"},
    {0, 0, 'h', "", "How to attack", "Как атаковать"},
    {0, 0, 'b', "attackUseWeapon", "Hit with the weapon", "Бить оружием"},
    {0, 0, 'b', "attackDistanceAuto", "Distance by the weapon", "Расстояние по оружию"},
    {0, 0, 'n', "attackDistance", "Come up to", "Подходить на", "", "", "cells", "клеток"},
    {0, 0, 'n', "attackMaxDistance", "Attack from no farther than", "Бить не дальше чем с", "", "", "cells", "клеток"},
    {0, 0, 'n', "attackMaxRouteTime", "Longest way to a monster", "Самый долгий путь к монстру", "", "", "seconds", "секунд"},
    {0, 0, 'n', "attackMinPlayerDistance", "Not closer to other players than", "Не ближе к другим игрокам, чем", "", "", "cells", "клеток"},
    {0, 0, 'n', "attackMinPortalDistance", "Not closer to a portal than", "Не ближе к порталу, чем", "", "", "cells", "клеток"},
    {0, 0, 'b', "attackCanSnipe", "Shoot over cliffs", "Стрелять через обрывы"},
    {0, 0, 'b', "attackChangeTarget", "Switch to the one that attacks me on the way", "Переключаться на того, кто атакует по пути"},
    {0, 0, 'b', "attackNoGiveup", "Never give up on a monster", "Не бросать недоступного монстра"},
    {0, 0, 'b', "runFromTarget", "Keep away while attacking", "Держать дистанцию в бою"},
    {0, 0, 'n', "runFromTarget_dist", "Keep this distance", "Держаться на расстоянии", "", "", "cells", "клеток"},
    {0, 0, 'b', "autoMakeArrows", "Make arrows from the loot", "Делать стрелы из добычи"},
    // 0 Fight: equipment
    {0, 1, 'h', "", "What to wear in a fight (empty = as it is)", "Что надевать в бой (пусто = не менять)"},
    {0, 1, 't', "attackEquip_rightHand", "Right hand", "Правая рука"},
    {0, 1, 't', "attackEquip_leftHand", "Left hand", "Левая рука"},
    {0, 1, 't', "attackEquip_topHead", "Head, top", "Голова, верх"},
    {0, 1, 't', "attackEquip_midHead", "Head, middle", "Голова, середина"},
    {0, 1, 't', "attackEquip_lowHead", "Head, bottom", "Голова, низ"},
    {0, 1, 't', "attackEquip_armor", "Armor", "Броня"},
    {0, 1, 't', "attackEquip_robe", "Garment", "Накидка"},
    {0, 1, 't', "attackEquip_shoes", "Shoes", "Обувь"},
    {0, 1, 't', "attackEquip_leftAccessory", "Left accessory", "Левый аксессуар"},
    {0, 1, 't', "attackEquip_rightAccessory", "Right accessory", "Правый аксессуар"},
    {0, 1, 't', "attackEquip_arrow", "Arrows", "Стрелы"},
    // 0 Fight: following
    {0, 2, 'b', "follow", "Follow a player", "Следовать за игроком"},
    {0, 2, 't', "followTarget", "Name of the player", "Имя игрока"},
    {0, 2, 'n', "followDistanceMax", "Go after them from", "Догонять, если дальше", "", "", "cells", "клеток"},
    {0, 2, 'n', "followDistanceMin", "Come up to", "Подходить на", "", "", "cells", "клеток"},
    {0, 2, 'b', "followSitAuto", "Sit down together", "Садиться вместе"},
    {0, 2, 'b', "followFaceDirection", "Look the same way", "Смотреть в ту же сторону"},
    {0, 2, 'h', "", "Protecting (tank)", "Защита (танк)"},
    {0, 2, 'b', "tankMode", "Take the monsters off a player", "Снимать монстров с игрока"},
    {0, 2, 't', "tankModeTarget", "Name of the player", "Имя игрока"},
    // 3 Healing
    {3, 0, 'h', "", "Rest", "Отдых"},
    {3, 0, 'n', "sitAuto_hp_lower", "Sit down when HP is below", "Садиться, если HP ниже", "", "", "%", "%"},
    {3, 0, 'n', "sitAuto_hp_upper", "Stand up when HP is above", "Вставать, если HP выше", "", "", "%", "%"},
    {3, 0, 'n', "sitAuto_sp_lower", "Sit down when SP is below", "Садиться, если SP ниже", "", "", "%", "%"},
    {3, 0, 'n', "sitAuto_sp_upper", "Stand up when SP is above", "Вставать, если SP выше", "", "", "%", "%"},
    {3, 0, 'b', "sitAuto_over_50", "Rest even with 50% weight and more", "Отдыхать и при весе от 50%"},
    {3, 0, 'b', "sitAuto_idle", "Sit when there is nothing to do", "Сидеть, когда нечего делать"},
    {3, 0, 'b', "useSelf_skill_smartHeal", "Pick the Heal level by the lost HP", "Подбирать уровень Heal по потере HP"},
    // 4 Items
    {4, 0, 'h', "", "Picking up", "Подбор"},
    {4, 0, 'c', "itemsTakeAuto", "Pick up the loot", "Поднимать добычу", "0=no|1=yes|2=before anything else", "0=нет|1=да|2=в первую очередь"},
    {4, 0, 'c', "itemsGatherAuto", "Pick up what lies around", "Поднимать лежащее вокруг", "0=no|1=when nobody attacks|2=always", "0=нет|1=если никто не атакует|2=всегда"},
    {4, 0, 'b', "itemsTakeAuto_party", "Pick up after the party", "Поднимать добычу группы"},
    {4, 0, 'h', "", "Weight", "Вес"},
    {4, 0, 'n', "itemsMaxWeight", "Stop picking up at", "Не поднимать при весе от", "", "", "%", "%"},
    {4, 0, 'n', "itemsMaxWeight_sellOrStore", "Go to the storage / shop at", "Идти на склад или продавать при весе от", "", "", "%", "%"},
    {4, 0, 'n', "itemsMaxNum_sellOrStore", "Go there with this many kinds of items", "Идти туда, если видов предметов", "", "", "", ""},
    {4, 0, 'n', "cartMaxWeight", "Most weight in the cart", "Наибольший вес в тележке"},
    // 5 Map
    {5, 0, 'h', "", "Where to play", "Где играть"},
    {5, 0, 't', "lockMap", "Map (for example prt_fild08)", "Карта (например prt_fild08)"},
    {5, 0, 'n', "lockMap_x", "Point on the map: X", "Точка на карте: X"},
    {5, 0, 'n', "lockMap_y", "Point on the map: Y", "Точка на карте: Y"},
    {5, 0, 'n', "lockMap_randX", "Spread around it: X", "Разброс вокруг неё: X", "", "", "cells", "клеток"},
    {5, 0, 'n', "lockMap_randY", "Spread around it: Y", "Разброс вокруг неё: Y", "", "", "cells", "клеток"},
    {5, 0, 't', "allowedMaps", "Leave the game on any map but these", "Допустимые карты (на других прекращать игру)"},
    {5, 0, 'h', "", "Walking", "Ходьба"},
    {5, 0, 'c', "route_randomWalk", "Walk around looking for monsters", "Гулять в поисках монстров", "0=no|1=yes|2=yes, without leaving the map", "0=нет|1=да|2=да, не выходя с карты"},
    {5, 0, 'b', "route_randomWalk_inTown", "Also in towns", "И в городах тоже"},
    {5, 0, 'n', "route_randomWalk_maxRouteTime", "Longest walk", "Самая долгая прогулка", "", "", "seconds", "секунд"},
    {5, 0, 'b', "route_avoidWalls", "Keep away from walls", "Держаться подальше от стен"},
    {5, 0, 'n', "route_maxWarpFee", "Pay for a warp no more than", "Платить за телепорт не больше", "", "", "zeny", "zeny"},
    {5, 0, 'b', "route_teleport", "Teleport instead of a long walk", "Телепорт вместо долгой дороги"},
    {5, 0, 'n', "route_teleport_minDistance", "Teleport if the way is longer than", "Телепорт, если путь длиннее", "", "", "cells", "клеток"},
    {5, 0, 'h', "", "Save point", "Точка сохранения"},
    {5, 0, 't', "saveMap", "Map of my save point", "Карта, где я сохранён"},
    {5, 0, 'b', "saveMap_warpToBuyOrSell", "Return there to sell and buy", "Возвращаться туда для покупок и продажи"},
    {5, 0, 'h', "", "After death", "После смерти"},
    {5, 0, 'b', "autoMoveOnDeath", "Go to a place", "Идти в точку"},
    {5, 0, 't', "autoMoveOnDeath_map", "Map", "Карта"},
    {5, 0, 'n', "autoMoveOnDeath_x", "X", "X"},
    {5, 0, 'n', "autoMoveOnDeath_y", "Y", "Y"},
    // 6 Safety: teleport
    {6, 0, 'h', "", "Teleport away", "Телепортироваться"},
    {6, 0, 'n', "teleportAuto_hp", "HP below", "Если HP ниже", "", "", "%", "%"},
    {6, 0, 'n', "teleportAuto_sp", "SP below", "Если SP ниже", "", "", "%", "%"},
    {6, 0, 'n', "teleportAuto_minAggressives", "Attacked by this many monsters", "Если атакуют монстров", "", "", "and more (0 = never)", "и больше (0 = нет)"},
    {6, 0, 'n', "teleportAuto_minAggressivesInLock", "The same on the chosen map", "То же на выбранной карте", "", "", "and more (0 = never)", "и больше (0 = нет)"},
    {6, 0, 'n', "teleportAuto_maxDmg", "One hit took this much HP", "Если один удар снял HP", "", "", "and more (0 = never)", "и больше (0 = нет)"},
    {6, 0, 'n', "teleportAuto_maxDmgInLock", "The same on the chosen map", "То же на выбранной карте", "", "", "and more (0 = never)", "и больше (0 = нет)"},
    {6, 0, 'b', "teleportAuto_deadly", "The next hit can kill", "Если следующий удар может убить"},
    {6, 0, 'n', "teleportAuto_atkMiss", "Missed in a row", "Если промахов подряд", "", "", "(0 = never)", "(0 = нет)"},
    {6, 0, 'b', "teleportAuto_unstuck", "Stuck on the way", "Если застрял"},
    {6, 0, 'b', "teleportAuto_lostTarget", "Lost the monster", "Если потерял монстра"},
    {6, 0, 'b', "teleportAuto_attackedWhenSitting", "Attacked while resting", "Если атаковали во время отдыха"},
    {6, 0, 'b', "teleportAuto_portal", "Appeared next to a portal", "Если появился у портала"},
    {6, 0, 'b', "teleportAuto_idle", "Nothing to do for some time", "Если долго нечего делать"},
    {6, 0, 'b', "teleportAuto_search", "No monsters around: look elsewhere", "Искать монстров телепортом"},
    {6, 0, 'h', "", "How", "Чем"},
    {6, 0, 'c', "teleportAuto_useSkill", "Teleport by", "Телепорт через", "0=Fly Wing|1=the Teleport skill|2=the skill, if no players are near|3=the skill without its menu", "0=Fly Wing|1=умение Teleport|2=умение, если рядом нет игроков|3=умение без меню"},
    {6, 0, 'b', "teleportAuto_onlyWhenSafe", "Only when no players are near", "Только если рядом нет игроков"},
    // 6 Safety: leaving
    {6, 1, 'h', "", "Leave the game", "Выйти из игры"},
    {6, 1, 'b', "dcOnDeath", "The character died", "Если персонаж погиб"},
    {6, 1, 'b', "dcOnStorageFull", "The storage is full", "Если склад полон"},
    {6, 1, 'b', "dcOnEmptyArrow", "Out of arrows", "Если кончились стрелы"},
    {6, 1, 'n', "dcOnZeny", "Zeny at or below", "Если zeny осталось", "", "", "or less (0 = never)", "или меньше (0 = нет)"},
    {6, 1, 'b', "dcOnPM", "A private message came", "Если пришло личное сообщение"},
    {6, 1, 'b', "dcOnMute", "The chat was muted", "Если заблокировали чат"},
    // 6 Safety: other players
    {6, 2, 'h', "", "Requests", "Запросы"},
    {6, 2, 'c', "dealAuto", "Trade requests", "Предложения обмена", "0=leave to me|1=refuse|2=accept|3=accept after the other side", "0=оставить мне|1=отказать|2=принять|3=принять после другой стороны"},
    {6, 2, 'c', "partyAuto", "Party invitations", "Приглашения в группу", "0=leave to me|1=refuse|2=accept", "0=оставить мне|1=отказать|2=принять"},
    {6, 2, 'b', "guildAutoDeny", "Refuse guild invitations", "Отказывать в приглашении в гильдию"},
    {6, 2, 'h', "", "Players near", "Игроки рядом"},
    {6, 2, 'c', "teleportAuto_allPlayers", "Teleport away from any player", "Телепорт от любого игрока", "0=no|1=yes|2=yes, and respawn", "0=нет|1=да|2=да, на точку сохранения"},
    // 7 Town
    {7, 0, 'h', "", "Storage", "Склад"},
    {7, 0, 'b', "storageAuto", "Put items into the storage", "Складывать предметы на склад"},
    {7, 0, 'c', "storageAuto_useChatCommand", "Open the storage", "Как открывать склад", "=go to a Kafra|@storage=on the spot: @storage|@gstorage=guild storage: @gstorage", "=идти к Kafra|@storage=на месте: @storage|@gstorage=склад гильдии: @gstorage"},
    {7, 0, 'n', "itemsMaxWeight_sellOrStore", "When the weight is over", "Когда вес больше", "", "", "%", "%"},
    {7, 0, 't', "storageAuto_npc", "Kafra: map x y", "Kafra: карта x y"},
    {7, 0, 'n', "storageAuto_distance", "Come up to", "Подходить на", "", "", "cells", "клеток"},
    {7, 0, 'c', "storageAuto_npc_type", "Talk with the Kafra", "Разговор с Kafra", "1=usual|2=with one more page|3=by the steps below", "1=обычный|2=на страницу длиннее|3=по шагам ниже"},
    {7, 0, 't', "storageAuto_npc_steps", "Talk steps", "Шаги разговора"},
    {7, 0, 'n', "minStorageZeny", "Go only with this much zeny", "Идти, только если есть zeny"},
    {7, 0, 'b', "relogAfterStorage", "Log in again afterwards", "Перезайти после склада"},
    {7, 0, 'h', "", "Selling", "Продажа"},
    {7, 0, 'b', "sellAuto", "Sell items to a shop", "Продавать предметы в магазин"},
    {7, 0, 't', "sellAuto_npc", "Shop: map x y", "Магазин: карта x y"},
    {7, 0, 'n', "sellAuto_distance", "Come up to", "Подходить на", "", "", "cells", "клеток"},
    {7, 0, 'h', "", "My shop", "Своя лавка"},
    {7, 0, 'b', "shopAuto_open", "Open my shop (Vending)", "Открывать лавку (Vending)"},
    {7, 0, 'b', "shop_random", "Items in random order", "Товары в случайном порядке"},
};
constexpr int kOptionN = static_cast<int>(sizeof(kOptions) / sizeof(kOptions[0]));

struct Condition { const char *key, *en, *ru, *hint; };
constexpr Condition kConditions[] = {
    {"lvl", "Skill level", "Уровень умения", "10"},
    {"dist", "Distance, cells", "Расстояние, клеток", "1.5"},
    {"maxDist", "Farthest distance, cells", "Наибольшее расстояние, клеток", ""},
    {"maxCastTime", "Longest cast, seconds", "Каст не дольше, секунд", ""},
    {"minCastTime", "Shortest cast, seconds", "Каст не короче, секунд", ""},
    {"hp", "My HP", "Моё HP", "< 50%"},
    {"sp", "My SP", "Моё SP", "> 20%"},
    {"weight", "My weight", "Мой вес", "< 50%"},
    {"zeny", "My zeny", "Мои zeny", "> 1000"},
    {"homunculus_hp", "Homunculus HP", "HP гомункула", "< 50%"},
    {"homunculus_sp", "Homunculus SP", "SP гомункула", "< 50%"},
    {"homunculus_dead", "The homunculus is dead", "Гомункул мёртв", "1"},
    {"onAction", "While the bot is doing", "Пока бот занят", "attack, route, sitAuto"},
    {"whenStatusActive", "With this effect on me", "На мне есть эффект", "Blessing"},
    {"whenStatusInactive", "Without this effect on me", "На мне нет эффекта", "Blessing"},
    {"whenFollowing", "While following", "Когда следую за игроком", "1"},
    {"whenIdle", "When there is nothing to do", "Когда нечего делать", "1"},
    {"spirit", "Spirit spheres", "Сферы духа", ">= 5"},
    {"amuletType", "Amulet", "Амулет", ""},
    {"aggressives", "How many attack me", "Сколько атакуют меня", ">= 3"},
    {"partyAggressives", "How many attack the party", "Сколько атакуют группу", ">= 3"},
    {"previousDamage", "Damage of the last hit", "Урон прошлого удара", ""},
    {"stopWhenHit", "Not while I am being hit", "Не под ударами", "1"},
    {"inLockOnly", "Only on the chosen map", "Только на выбранной карте", "1"},
    {"notWhileSitting", "Not while sitting", "Не сидя", "1"},
    {"notInTown", "Not in towns", "Не в городах", "1"},
    {"inMap", "Only on these maps", "Только на этих картах", "prt_fild08"},
    {"notInMap", "Not on these maps", "Кроме этих карт", ""},
    {"timeout", "Not more often than, seconds", "Не чаще чем раз в, секунд", "10"},
    {"monsters", "Only against these monsters", "Только против этих монстров", "Poring, Drops"},
    {"notMonsters", "Not against these monsters", "Кроме этих монстров", ""},
    {"monstersCount", "How many monsters are near", "Сколько монстров рядом", ">= 3"},
    {"maxAttempts", "Most tries on one monster", "Попыток на монстра", ""},
    {"maxUses", "Most uses on one monster", "Раз на монстра", "1"},
    {"target_hp", "HP of the target", "HP цели", "< 80%"},
    {"target_deltaHp", "HP the target lost", "Потеря HP у цели", ""},
    {"target_dead", "The target is dead", "Цель мертва", "1"},
    {"target_whenStatusActive", "The target has this effect", "На цели есть эффект", ""},
    {"target_whenStatusInactive", "The target does not have this effect", "На цели нет эффекта", "Blessing"},
    {"target", "Names of the party members", "Имена членов группы", ""},
    {"target_isJob", "Only these jobs", "Только эти профессии", "Knight, Priest"},
    {"target_isNotJob", "Not these jobs", "Кроме этих профессий", ""},
    {"target_aggressives", "How many attack the target", "Сколько атакуют цель", ">= 1"},
    {"target_monsters", "The target is attacked by", "Цель атакуют монстры", ""},
    {"target_timeout", "On one player not more often than, seconds", "На одного игрока раз в, секунд", ""},
    {"inInventory", "With this in the bag", "Есть в сумке", "Blue Gemstone > 5"},
    {"inCart", "With this in the cart", "Есть в тележке", ""},
    {"fromItem", "Use this item for the skill", "Чем применить (предмет)", "Level 5 Cold Bolt"},
    {"isSelfSkill", "The skill is cast on myself", "Умение применяется на себя", "1"},
    {"manualAI", "Also under manual control", "И при ручном управлении", "1"},
    {"afterSkill", "After the skill", "После умения", "Triple Attack"},
    {"waitBeforeUse", "Wait before use, seconds", "Подождать, секунд", ""},
    {"equip_topHead", "Put on: head, top", "Надеть: голова, верх", ""},
    {"equip_midHead", "Put on: head, middle", "Надеть: голова, середина", ""},
    {"equip_lowHead", "Put on: head, bottom", "Надеть: голова, низ", ""},
    {"equip_leftHand", "Put on: left hand", "Надеть: левая рука", ""},
    {"equip_rightHand", "Put on: right hand", "Надеть: правая рука", ""},
    {"equip_leftAccessory", "Put on: left accessory", "Надеть: левый аксессуар", ""},
    {"equip_rightAccessory", "Put on: right accessory", "Надеть: правый аксессуар", ""},
    {"equip_robe", "Put on: garment", "Надеть: накидка", ""},
    {"equip_armor", "Put on: armor", "Надеть: броня", ""},
    {"equip_shoes", "Put on: shoes", "Надеть: обувь", ""},
    {"equip_arrow", "Put on: arrows", "Надеть: стрелы", ""},
    {"topHead", "Head, top", "Голова, верх", ""},
    {"midHead", "Head, middle", "Голова, середина", ""},
    {"lowHead", "Head, bottom", "Голова, низ", ""},
    {"leftHand", "Left hand", "Левая рука", ""},
    {"rightHand", "Right hand", "Правая рука", ""},
    {"leftAccessory", "Left accessory", "Левый аксессуар", ""},
    {"rightAccessory", "Right accessory", "Правый аксессуар", ""},
    {"robe", "Garment", "Накидка", ""},
    {"armor", "Armor", "Броня", ""},
    {"shoes", "Shoes", "Обувь", ""},
    {"arrow", "Arrows", "Стрелы", ""},
    {"whileSitting", "Also while sitting", "И сидя тоже", "1"},
    {"npc", "Shop: map x y", "Магазин: карта x y", "prt_in 126 76"},
    {"standpoint", "Stand at: map x y", "Встать в точку: карта x y", ""},
    {"distance", "Come up to, cells", "Подходить на, клеток", "5"},
    {"price", "Price no more than", "Цена не больше", ""},
    {"minAmount", "When fewer than", "Когда меньше", "2"},
    {"maxAmount", "Fill up to", "Пополнить до", "100"},
    {"passive", "Only when at the storage anyway", "Только попутно", "1"},
    {"dcOnEmpty", "Leave the game when it is over", "Выйти из игры, если кончилось", "1"},
};

inline const Condition* conditionOf(const std::string& k) {
    for (const Condition& c : kConditions)
        if (k == c.key) return &c;
    return nullptr;
}
inline const char* conditionEn(const std::string& k) { const Condition* c = conditionOf(k); return c ? c->en : k.c_str(); }
inline const char* conditionRu(const std::string& k) { const Condition* c = conditionOf(k); return c ? c->ru : k.c_str(); }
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
        add({"previousDamage", "maxAttempts", "maxUses", "target_hp", "target_deltaHp", "target_whenStatusActive",
             "target_whenStatusInactive", "isSelfSkill"});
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
             "monsters", "notMonsters", "monstersCount"});
    } else if (name == "equipAuto") {
        add(wear), add({"whileSitting"}), add(self);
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
