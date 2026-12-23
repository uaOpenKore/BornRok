// The bot's settings files: read by the bot's own rules, and whatever was not edited goes back byte for byte.
#include <string>

#include "bot/KoreFiles.hpp"
#include "microtest.hpp"

using namespace uaro::bot;

namespace {
const char* kCfg =
    "# head\r\nattackAuto 2\r\nlockMap\r\n  indented  spaced value  \r\n!include more.txt\r\n"
    "/* old\r\nattackAuto 9\r\n*/\r\n"
    "attackSkillSlot Bash {\r\n\tlvl 10\r\n\tsp > 10\r\n\t# mine\r\n}\r\n\r\n"
    "useSelf_item Red Potion, Orange Potion {\r\n\thp < 50%\r\n}\r\n"
    "attackSkillSlot Magnum Break {\r\n\tlvl 3\r\n}\r\nattackAuto 1\r\n";
}

TEST_CASE(kore_config_roundtrip_and_values) {
    KoreConfig c;
    c.parse(kCfg);
    CHECK_EQ(c.str(), std::string(kCfg));
    CHECK_EQ(c.get("attackAuto"), std::string("1"));  // the last one counts, the commented one does not
    CHECK(c.has("lockMap"));
    CHECK_EQ(c.get("lockMap"), std::string());
    CHECK_EQ(c.get("indented"), std::string("spaced value"));
    CHECK(!c.has("lvl"));
    CHECK(!c.has("!include"));
    const auto b = c.blocks("attackSkillSlot");
    CHECK_EQ(b.size(), 2u);
    CHECK_EQ(b[1].value, std::string("Magnum Break"));
    CHECK_EQ(c.blockGet(b[0], "sp"), std::string("> 10"));
    CHECK_EQ(c.blocks().size(), 3u);
    CHECK_EQ(c.blocks("useSelf_item")[0].value, std::string("Red Potion, Orange Potion"));
}

TEST_CASE(kore_config_edits_touch_only_their_line) {
    KoreConfig c;
    c.parse(kCfg);
    c.set("lockMap", "prt_fild08\nx");  // no second line out of a value
    c.set("newKey", "5");
    std::string want = kCfg;
    want.replace(want.find("lockMap\r\n"), 9, "lockMap prt_fild08 x\r\n");
    CHECK_EQ(c.str(), want + "newKey 5\r\n");

    c.parse(kCfg);
    c.blockSet(c.blocks("attackSkillSlot")[0].open, "lvl", "5");
    c.blockSet(c.blocks("attackSkillSlot")[0].open, "monsters", "Poring");
    const auto b = c.blocks("attackSkillSlot")[0];
    CHECK_EQ(c.blockGet(b, "lvl"), std::string("5"));
    CHECK_EQ(c.blockGet(b, "monsters"), std::string("Poring"));
    CHECK_EQ(c.get("monsters"), std::string());
    CHECK(c.str().find("\t# mine\r\n\tmonsters Poring\r\n}\r\n") != std::string::npos);
}

TEST_CASE(kore_config_blocks_add_move_remove) {
    KoreConfig c;
    c.parse(kCfg);
    const int at = c.blockAdd("attackSkillSlot", "Pierce");
    CHECK_EQ(c.blocks("attackSkillSlot")[2].open, at);
    c.blockRemove(at);
    CHECK_EQ(c.str(), std::string(kCfg));  // adding and removing leaves no trace
    const int moved = c.blockMove(c.blocks("attackSkillSlot")[1].open, -1);
    CHECK_EQ(c.blocks("attackSkillSlot")[0].open, moved);
    CHECK_EQ(c.blocks("attackSkillSlot")[0].value, std::string("Magnum Break"));
    CHECK_EQ(c.blockGet(c.blocks("attackSkillSlot")[1], "sp"), std::string("> 10"));
    const int back = c.blockMove(moved, 1);
    CHECK_EQ(c.blocks("attackSkillSlot")[1].open, back);
    CHECK_EQ(c.str(), std::string(kCfg));
}

TEST_CASE(kore_tables) {
    KoreTable m(KoreTable::Kind::Monsters);
    m.parse("# doc\nPoring 1 0 0\nHunter Fly\t0 1 0\nall 1 0 1\n");
    CHECK_EQ(m.rows().size(), 3u);
    CHECK_EQ(m.find("hunter fly")->args[1], std::string("1"));
    m.set("HUNTER FLY", {"-1", "0"});
    m.set("Drops", {"1"});
    CHECK_EQ(m.str(), std::string("# doc\nPoring 1 0 0\nHunter Fly\t-1 0\nall 1 0 1\nDrops 1\n"));
    CHECK_EQ(m.find("Hunter Fly")->args[0], std::string("-1"));

    KoreTable it(KoreTable::Kind::Items);
    it.parse("Red Potion 25 0 0 0 1\n\"Card 2\" 1 1 0\n");
    CHECK_EQ(it.find("card 2")->args.size(), 3u);
    it.set("Level 5 Cookbook", {"0", "1", "0"});
    CHECK_EQ(it.find("Level 5 Cookbook")->args[1], std::string("1"));  // quoted, or the name would end at 5
    it.remove("red potion");
    CHECK_EQ(it.str(), std::string("\"Card 2\" 1 1 0\n\"Level 5 Cookbook\" 0 1 0\n"));

    KoreTable p(KoreTable::Kind::Pickup);
    p.parse("all 1\nLevel 5 Cookbook -1");
    CHECK_EQ(p.find("level 5 cookbook")->args[0], std::string("-1"));
    CHECK_EQ(p.str(), std::string("all 1\nLevel 5 Cookbook -1"));

    KoreTable pr(KoreTable::Kind::Priority);
    pr.parse("#x\nHydra\n#y\nObeaune\n");
    pr.move("obeaune", -1);
    CHECK_EQ(pr.str(), std::string("#x\nObeaune\n#y\nHydra\n"));
}
