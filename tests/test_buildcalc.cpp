#include "microtest.hpp"
#include "resource/CraftCalc.hpp"

using namespace uaro;

namespace {
// Builds as the calculator saves them, with what uAthena itself did with each: its status and 2000 hits (2027-01-01).
struct Case {
    const char* build;
    int hp, sp, amotion, hit, flee;
    int min, max, critMin, critMax;  // 0 = no such hits
};
const Case kCases[] = {
    {"build 1\n"
     "job 7 99 30 0 1\n"
     "stats 68 93 61 40 96 55\n"
     "worn 1 2838 0 0 0 0 0 0 0\n"
     "worn 2 2415 18 8163 0 0 0 0 0\n"
     "worn 3 2568 0 0 0 0 0 0 0\n"
     "worn 4 5113 0 0 0 0 0 0 0\n"
     "worn 5 5397 0 0 0 0 0 0 0\n"
     "worn 6 5331 0 0 0 0 0 0 0\n"
     "worn 7 15008 7 0 0 0 0 0 0\n"
     "worn 8 2108 4 4439 0 0 0 0 0\n"
     "worn 9 1418 17 4026 4472 0 0 0 0\n"
     "worn 10 18008 0 0 0 0 0 0 0\n"
     "skill 2 5\n"
     "skill 3 9\n"
     "skill 55 2\n"
     "skill 64 1\n"
     "buff crit 30\n"
     "buff provoke 6\n"
     "buff madness 1\n"
     "buff mindbreaker 4\n"
     "hit 57 6\n"
     "mob 1796\n",
     14041, 439, 373, 227, 196, 1345, 1695, 0, 0},
    {"build 1\n"
     "job 4012 99 27 1 0\n"
     "stats 79 51 84 19 73 68\n"
     "worn 0 2827 0 0 0 0 0 0 0\n"
     "worn 1 2637 0 0 0 0 0 0 0\n"
     "worn 2 2409 20 0 0 0 0 0 0\n"
     "worn 4 5797 0 0 0 0 0 0 0\n"
     "worn 6 5205 9 0 0 0 0 0 0\n"
     "worn 7 2383 0 0 0 0 0 0 0\n"
     "skill 128 4\n"
     "hit 129 3\n"
     "mob 3240\n",
     12997, 1113, 277, 180, 156, 426, 426, 0, 0},
    {"build 1\n"
     "job 4043 99 10 0 0\n"
     "stats 96 36 93 78 33 83\n"
     "worn 0 2777 0 8132 0 0 0 0 0\n"
     "worn 1 2607 0 27107 0 0 0 0 0\n"
     "worn 2 2455 9 0 0 0 0 0 0\n"
     "worn 3 2589 8 8036 0 0 0 0 0\n"
     "worn 4 5594 0 0 0 0 0 0 0\n"
     "worn 6 5409 20 8166 0 0 0 0 0\n"
     "worn 7 2331 16 4753 0 0 0 0 0\n"
     "worn 8 2127 0 0 0 0 0 0 0\n"
     "worn 9 13018 8 8192 0 0 0 0 0\n"
     "worn 10 1763 0 0 0 0 0 0 0\n"
     "skill 43 2\n"
     "skill 44 2\n"
     "skill 323 9\n"
     "buff str 6\n"
     "buff agi 1\n"
     "buff int 7\n"
     "buff bragi 7\n"
     "hit 0 1\n"
     "mob 2243\n",
     5565, 859, 436, 140, 139, 366, 499, 532, 597},
    {"build 1\n"
     "job 4005 32 41 0 0\n"
     "stats 26 78 74 73 89 64\n"
     "worn 0 2694 0 0 0 0 0 0 0\n"
     "worn 1 2602 0 0 0 0 0 0 0\n"
     "worn 2 2459 4 8115 0 0 0 0 0\n"
     "worn 3 2553 2 8014 0 0 0 0 0\n"
     "worn 5 2278 0 0 0 0 0 0 0\n"
     "worn 6 5801 18 0 0 0 0 0 0\n"
     "worn 7 2304 15 8007 0 0 0 0 0\n"
     "worn 10 13222 0 0 0 0 0 0 0\n"
     "skill 23 5\n"
     "buff aspd 2\n"
     "buff element 8\n"
     "buff fury 5\n"
     "buff increasing 1\n"
     "buff soullink 1\n"
     "buff memorize 1\n"
     "buff asscross 6\n"
     "hit 24 1\n"
     "mob 1311\n",
     902, 385, 127, 149, 121, 213, 379, 0, 0},
    {"build 1\n"
     "job 4001 99 7 0 0\n"
     "stats 91 95 72 94 74 22\n"
     "worn 0 2778 0 0 0 0 0 0 0\n"
     "worn 1 2609 0 0 0 0 0 0 0\n"
     "worn 2 2458 0 0 0 0 0 0 0\n"
     "worn 3 2523 19 8102 0 0 0 0 0\n"
     "worn 5 5250 0 0 0 0 0 0 0\n"
     "worn 6 5108 0 8044 0 0 0 0 0\n"
     "worn 7 2384 0 0 0 0 0 0 0\n"
     "worn 8 2101 9 0 0 0 0 0 0\n"
     "worn 9 2034 6 0 0 0 0 0 0\n"
     "worn 10 13294 0 0 0 0 0 0 0\n"
     "buff dex 1\n"
     "hit 0 1\n"
     "mob 1341\n",
     1938, 266, 347, 174, 194, 303, 328, 304, 329},
    {"build 1\n"
     "job 2 99 37 1 0\n"
     "stats 94 81 48 96 64 69\n"
     "worn 1 2778 0 0 0 0 0 0 0\n"
     "worn 2 2464 0 0 0 0 0 0 0\n"
     "worn 3 2536 18 8186 0 0 0 0 0\n"
     "worn 4 5521 0 0 0 0 0 0 0\n"
     "worn 5 5788 0 0 0 0 0 0 0\n"
     "worn 6 2287 13 0 0 0 0 0 0\n"
     "worn 7 2347 15 8011 0 0 0 0 0\n"
     "worn 9 1289 3 0 0 0 0 0 0\n"
     "worn 10 13221 0 0 0 0 0 0 0\n"
     "hit 19 9\n"
     "mob 3440\n",
     3230, 1226, 1200, 167, 192, 1971, 3474, 0, 0},
    {"build 1\n"
     "job 4031 72 26 0 0\n"
     "stats 71 83 28 83 83 34\n"
     "worn 1 2706 0 0 0 0 0 0 0\n"
     "worn 3 2523 16 8207 0 0 0 0 0\n"
     "worn 4 2270 0 0 0 0 0 0 0\n"
     "worn 7 15024 13 0 0 0 0 0 0\n"
     "worn 10 13221 0 0 0 0 0 0 0\n"
     "skill 23 7\n"
     "skill 65 8\n"
     "buff improve 9\n"
     "buff drum 5\n"
     "buff chaos 1\n"
     "buff sleep 1\n"
     "hit 0 1\n"
     "mob 1028\n",
     2161, 763, 214, 167, 165, 261, 310, 341, 341},
    {"build 1\n"
     "job 4038 25 2 1 0\n"
     "stats 24 99 61 13 86 69\n"
     "worn 0 2714 0 8132 0 0 0 0 0\n"
     "worn 3 2508 11 0 0 0 0 0 0\n"
     "worn 4 5204 0 0 0 0 0 0 0\n"
     "worn 5 2202 0 4122 0 0 0 0 0\n"
     "worn 7 15022 18 0 0 0 0 0 0\n"
     "worn 8 2145 6 0 0 0 0 0 0\n"
     "worn 9 1801 18 4121 4320 4163 0 0 0\n"
     "worn 10 13221 0 0 0 0 0 0 0\n"
     "skill 263 5\n"
     "skill 265 9\n"
     "buff dex 1\n"
     "buff hit 14\n"
     "buff impositio 1\n"
     "buff fury 4\n"
     "buff orders 1\n"
     "buff mindbreaker 5\n"
     "hit 271 2\n"
     "mob 2279\n",
     553, 108, 244, 231, 139, 2678, 2982, 0, 0},
    {"build 1\n"
     "job 4007 99 24 1 0\n"
     "stats 97 99 96 33 66 75\n"
     "worn 0 2731 0 27116 0 0 0 0 0\n"
     "worn 2 2439 0 0 0 0 0 0 0\n"
     "worn 3 2571 1 0 0 0 0 0 0\n"
     "worn 5 5786 0 0 0 0 0 0 0\n"
     "worn 6 5174 1 8106 0 0 0 0 0\n"
     "worn 7 15007 16 0 0 0 0 0 0\n"
     "worn 8 2172 11 8120 0 0 0 0 0\n"
     "worn 9 13436 7 4072 4165 4004 0 0 0\n"
     "worn 10 1755 0 0 0 0 0 0 0\n"
     "skill 48 9\n"
     "buff dex 9\n"
     "buff element 9\n"
     "buff blessing 1\n"
     "buff windwalk 1\n"
     "buff edp 3\n"
     "buff suffragium 2\n"
     "buff fortune 10\n"
     "buff bragi 8\n"
     "buff sleep 1\n"
     "hit 52 1\n"
     "mob 2059\n",
     8725, 442, 339, 181, 212, 633, 705, 0, 0},
    {"build 1\n"
     "job 4041 99 5 0 0\n"
     "stats 97 91 85 81 72 4\n"
     "worn 0 2764 0 0 0 0 0 0 0\n"
     "worn 1 2695 0 0 0 0 0 0 0\n"
     "worn 2 2419 16 0 0 0 0 0 0\n"
     "worn 4 2269 0 0 0 0 0 0 0\n"
     "worn 5 2243 0 0 0 0 0 0 0\n"
     "worn 6 5232 2 0 0 0 0 0 0\n"
     "worn 7 2370 0 0 0 0 0 0 0\n"
     "worn 9 1520 11 4063 8020 8211 0 0 0\n"
     "skill 226 8\n"
     "buff agi 7\n"
     "buff int 8\n"
     "buff crit 30\n"
     "buff idun 1\n"
     "hit 153 1\n"
     "mob 2352\n",
     9015, 597, 345, 173, 198, 627, 706, 0, 0},
};
}  // namespace

TEST_CASE(buildcalc_as_the_server) {
    for (const Case& c : kCases) {
        calc::Build b;
        CHECK(calc::load(c.build, b));
        CHECK(calc::save(b) == c.build);
        const calc::Result r = calc::compute(b);
        CHECK_EQ(r.stats.maxHp, c.hp);
        CHECK_EQ(r.stats.maxSp, c.sp);
        CHECK_EQ(r.stats.amotion, c.amotion);
        CHECK_EQ(r.stats.hit, c.hit);
        CHECK_EQ(r.stats.flee, c.flee);
        CHECK_EQ(static_cast<int>(r.min), c.min);
        CHECK_EQ(static_cast<int>(r.max), c.max);
        CHECK_EQ(static_cast<int>(r.critMin), c.critMin);
        CHECK_EQ(static_cast<int>(r.critMax), c.critMax);
    }
}

TEST_CASE(buildcalc_rejects_other_text) {
    calc::Build b;
    b.job = 7;
    CHECK(!calc::load("", b));
    CHECK(!calc::load("not a build", b));
    CHECK_EQ(b.job, 7);
}

TEST_CASE(buildcalc_chances_as_the_server) {
    calc::RefineWay w;
    w.weaponLv = 1;
    w.dex = 168;
    w.luk = 86;
    w.jobLevel = 7;
    CHECK_EQ(calc::refineStep(w, 10), 6906);
    w = {};
    w.weaponLv = 2;
    w.dex = 89;
    w.luk = 5;
    w.bySkill = true;
    w.jobLevel = 50;
    CHECK_EQ(calc::refineStep(w, 10), 5489);

    const calc::RecipeRow* sword = nullptr;
    for (const calc::RecipeRow* r : calc::recipes(calc::CraftKind::Forge))
        if (r->item == 1101) sword = r;
    CHECK(sword != nullptr);
    if (!sword) return;
    calc::CraftWay c;
    c.dex = 132;
    c.luk = 42;
    c.int_ = 38;
    c.jobLevel = 22;
    c.element = 3;
    c.stars = 1;
    c.anvil = 2;
    c.skills = {{u16{99}, 3}, {u16{107}, 10}};
    CHECK_EQ(calc::craftChance(*sword, c), 6680);
}

TEST_CASE(buildcalc_offers_by_class) {
    calc::Build b;
    b.job = 4008;  // Lord Knight
    b.level = 99;
    const calc::ItemRow* const pike = calc::item(1408);  // Pike [4]
    const calc::ItemRow* const plate = calc::item(2317);  // Full Plate [1]
    CHECK(pike && plate);
    if (!pike || !plate) return;
    CHECK(calc::offered(b, *calc::item(4035), *pike, calc::kHandR, 0));   // Hydra
    CHECK(!calc::offered(b, *calc::item(4394), *pike, calc::kHandR, 0));  // Solace: priests only
    CHECK(!calc::offered(b, *calc::item(4388), *pike, calc::kHandR, 0));  // Deathword: a mage's skills
    CHECK(!calc::offered(b, *calc::item(4700), *plate, calc::kArmor, 0));  // the stone STR+1: not into the card's slot
    CHECK(calc::offered(b, *calc::item(4700), *plate, calc::kArmor, 1));
    CHECK(!calc::offered(b, *calc::item(4105), *plate, calc::kArmor, 1));  // Marc: not into the stone's place
    CHECK(calc::recipes(calc::CraftKind::Forge, 4008).empty());
    CHECK(calc::recipes(calc::CraftKind::Brew, 4008).empty());
    CHECK(!calc::recipes(calc::CraftKind::Cook, 4008).empty());
    CHECK(!calc::recipes(calc::CraftKind::Forge, 4011).empty());
    CHECK(!calc::recipes(calc::CraftKind::Brew, 4019).empty());
    b.worn[calc::kHandR].id = 1408;
    b.worn[calc::kShoes].id = 2405;
    b.worn[calc::kShoes].cards[3] = 8000;
    b.job = 4010;  // High Wizard
    calc::dropForeign(b);
    CHECK_EQ(static_cast<int>(b.worn[calc::kHandR].id), 0);
    b.job = 4008;
    CHECK(calc::hasSkill(4014, 57) == calc::hasSkill(4008, 57));
    // Baphomet's card, a Pike [4], stones, Full Plate [1]; then a sword and a card nobody drops
    for (const int id : {4147, 1408, 8000, 8215, 4700, 2317}) CHECK(calc::item(static_cast<u32>(id))->found);
    for (const int id : {1103, 4243, 1174}) CHECK(!calc::item(static_cast<u32>(id))->found);
    CHECK(!calc::item(1599) && !calc::item(2199));  // the GMs' gear is not offered
}

TEST_CASE(buildcalc_skill_plan) {
    calc::Build b;
    b.job = 4008, b.jobLevel = 70;  // Lord Knight
    calc::ownSkills(b);
    CHECK_EQ(b.skills.at(1), 9);  // Basic Skill
    CHECK_EQ(calc::skillPointsAll(b), 9 + 49 + 69);
    b.firstLv = 40;
    CHECK_EQ(calc::skillPointsAll(b), 9 + 39 + 69);
    calc::setSkill(b, 7, 3);  // Magnum Break needs Bash 5
    CHECK_EQ(b.skills.at(5), 5);
    CHECK_EQ(calc::skillPointsUsed(b), 9 + 3 + 5);
    calc::setSkill(b, 145, 1);  // Fatal Blow: a quest skill costs nothing
    CHECK_EQ(calc::skillPointsUsed(b), 9 + 3 + 5);
    calc::setSkill(b, 5, 4);  // too low for Magnum Break now
    CHECK(!b.skills.count(7));
    CHECK_EQ(b.skills.at(5), 4);
    calc::setSkill(b, 1, 0);  // a 2nd class cannot be without it
    CHECK_EQ(b.skills.at(1), 9);
    calc::Build again;
    CHECK(calc::load(calc::save(b), again));
    CHECK(again.skills == b.skills && again.firstLv == 40);
    b.job = 4010;  // another class keeps only what it has too
    calc::ownSkills(b);
    CHECK(!b.skills.count(5));
}
