#pragma once
// The in-game Reference data (S. 2026-11-23): generated from the server by tools/gen_reference_db.py.
#include <cstddef>
#include <cstdint>

namespace uaro::ref {

struct Drop { std::uint32_t item; std::uint16_t rate; std::uint8_t kind; };  // rate per 10000; kind 0 drop, 1 card, 2 MVP
struct Spawn { const char* map; std::uint16_t count; std::uint32_t delayMs; };
struct Mob {
    std::uint16_t id;
    const char* name;
    std::uint32_t lv;
    std::uint32_t hp, exp, jexp;
    std::uint32_t atk1, atk2, def, mdef;
    std::uint8_t size, race, ele;  // ele: element + 20 * level (mob_db)
    std::uint8_t mvp;
    std::uint32_t drop0;  std::uint8_t dropN;   // kDrops[drop0 .. drop0 + dropN)
    std::uint32_t spawn0; std::uint16_t spawnN; // kSpawns[spawn0 .. spawn0 + spawnN)
    std::uint8_t aggressive;                    // mob_db Mode & 0x04: attacks first
    std::uint8_t boss;                          // mob_db Mode & 0x20 and no MVP exp: a boss (not an MVP)
};
struct Item {
    std::uint32_t id;
    const char* name;
    std::uint8_t type;
    std::uint32_t buy, sell;
    std::uint32_t weight, atk, def;
    std::uint8_t slots;
    std::uint8_t elv;
    const char* effect;  // the use / equip script in words ("Restores 325 HP", "STR +2"), "" = none
    std::uint8_t wlv;    // weapon level (item_db wLV)
    std::uint8_t refineable;
};
// db/refine_db.txt rows: 0 armor, 1..4 weapon level -> safe level, chance % of +1 .. +10
struct RefineRow { std::uint8_t safe; std::uint8_t pct[10]; };
const RefineRow* refineTable();  // 5 rows
// db/pet_db.txt: tameable monster -> its lure item and capture rate per 10000 (sorted by mob)
struct Pet { std::uint16_t mob; std::uint32_t lure; std::uint16_t capture; std::uint32_t egg; };
const Pet* pets(std::size_t& n);
// db/produce_db.txt: craftable item -> the skill that makes it (228 = Pharmacy), sorted by item
struct Produce { std::uint32_t item; std::uint16_t skill; };
const Produce* produce(std::size_t& n);

// What opens and gives items (boxes, albums, scrolls, quivers), from the item scripts and db/item_group_db.txt, sorted by box
struct Content { std::uint32_t item; std::uint16_t amount; float pct; };  // pct: the chance that one opening gives it
struct Box { std::uint32_t item; std::uint32_t first; std::uint16_t n; bool found; };  // contents()[first .. first + n), likeliest first; found: a player can get the box
const Box* boxes(std::size_t& n);
const Content* contents();

struct Npc { const char* map; const char* name; std::uint16_t x, y; std::uint8_t kind; std::uint16_t cls; std::uint8_t part; std::uint16_t sell0, sellN; };  // kind 1 = shop; cls = sprite (view) id; sell0, sellN: its goods in sales()
struct Sale { std::uint32_t item; std::int32_t price; };  // what an NPC sells, in zeny before a discount
const Sale* sales();
struct MapSize { const char* map; std::int16_t xs, ys; };  // in cells, of every map with an NPC; sorted by map
const MapSize* mapSizes(std::size_t& n);
// part, toPart: which walkable part of the map the cell is in (1 = the largest, 0 = not known): the rooms of a house map
// have no way between them. talk: an NPC takes there, not a portal. Sorted by map.
struct Warp { const char* map; std::uint16_t x, y; const char* to; std::uint16_t tx, ty; std::uint8_t part, toPart, talk; };
struct ShopItem { std::uint32_t item; const char* where; };  // every item an NPC shop sells, the first seller
const ShopItem* shopItems(std::size_t& n);
// The world map made of the maps' own minimaps (EmbeddedWorldSheet.cpp, the site's worldmap.json): each map's box
// on a w x h px sheet.
// xs, ys: the map's size in cells (server map cache; 0 = unknown), to place a warp cell inside the box.
struct WorldTile { const char* map; std::int16_t l, t, w, h; std::int16_t xs, ys; };
const WorldTile* worldSheet(std::size_t& n, int& w, int& h);
// The world map's sheets (tools/gen_world_atlas.py): 0 = Midgard (the minimap sheet above, no boxes here), then the
// game's other sheets (Another Dimension, Overseas I/II) with each map's box in the 1280x1024 sheet image's pixels
struct AtlasBox { const char* map; std::int16_t l, t, r, b; };
struct AtlasSheet { const char* title; const char* image; const AtlasBox* boxes; std::uint16_t nBoxes; };
const AtlasSheet* atlasSheets(std::size_t& n);
// The dungeon list: a dungeon's floors, the sheet it is on and its entrance there (-1: Midgard, from the warps)
struct AtlasFloor { const char* map; const char* name; };
struct DungeonGroup { const char* name; std::int8_t sheet; std::int16_t ex, ey; const AtlasFloor* floors; std::uint8_t nFloors; };
const DungeonGroup* dungeonGroups(std::size_t& n);
const Npc* npcs(std::size_t& n);
const Warp* warps(std::size_t& n);
// attr_fix: damage % of an attack element on a defense element of level 1..4 (elements 0..9)
int attrFix(int level, int atk, int def);
const Mob* mobs(std::size_t& n);
const Item* items(std::size_t& n);
const Drop* drops();
const Spawn* spawns();

}  // namespace uaro::ref
