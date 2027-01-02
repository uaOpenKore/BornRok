// The build calculator: a tab of the Reference window (S. 2027-01-01). Blocks that fold on the left (stats, skills, items,
// buffs, monster, attack, refining, forging, brewing, cooking), the result and the lists to pick from on the right.
// The numbers themselves: resource/BuildCalc.cpp and CraftCalc.cpp.
#include "app/Application.hpp"
#include "core/Lang.hpp"
#include "core/TextFold.hpp"
#include "game/GameScene.hpp"
#include "game/RenderFrame.hpp"
#include "game/SkillTreeLayout.hpp"
#include "net/JobNames.hpp"
#include "net/SkillNames.hpp"
#include "platform/FileSystem.hpp"
#include "resource/BuildCalc.hpp"
#include "resource/CalcSkillIds.hpp"
#include "resource/CraftCalc.hpp"
#include "resource/EmbeddedReference.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace uaro {

namespace {
using calc::Buff;
const u32 kHead = ui::rgba(0, 110, 70, 255);   // emerald, as the rest of the Reference
const u32 kLink = ui::rgba(30, 95, 215, 255);
const u32 kBad = ui::rgba(200, 40, 40, 255);
const u32 kGood = ui::rgba(0, 135, 60, 255);
const u32 kInk = ui::color::kWinText, kDim = ui::color::kWinTextDim;
constexpr float kRow = 20.0f, kHeadH = 22.0f;

std::string C(const char* k) { return tr(std::string("calc.") + k); }
std::string num(i64 v) {  // 12 345
    std::string s = std::to_string(v < 0 ? -v : v);
    for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) s.insert(static_cast<usize>(i), " ");
    return v < 0 ? "-" + s : s;
}
std::string dec(double v, int digits = 1) {
    char t[48];
    std::snprintf(t, sizeof(t), "%.*f", digits, v);
    return t;
}
std::string pct(double v, int digits = 1) { return dec(v, digits) + "%"; }
std::string gainText(double v) { return (v >= 0 ? "+" : "") + pct(v); }
const char* const kStatName[6] = {"STR", "AGI", "VIT", "INT", "DEX", "LUK"};
// the places from the head down, as a player looks at them
constexpr int kShow[calc::kPlaces] = {calc::kHeadTop, calc::kHeadMid, calc::kHeadLow, calc::kArmor, calc::kHandR, calc::kHandL,
                                      calc::kGarment, calc::kShoes, calc::kAccR, calc::kAccL, calc::kAmmo};
const char* placeKey(int p) {  // as the bot's settings name them
    switch (p) {
        case calc::kHeadTop: return "bot.Head_top";
        case calc::kHeadMid: return "bot.Head_middle";
        case calc::kHeadLow: return "bot.Head_bottom";
        case calc::kArmor: return "bot.Armor";
        case calc::kHandR: return "bot.Right_hand";
        case calc::kHandL: return "bot.Left_hand";
        case calc::kGarment: return "bot.Garment";
        case calc::kShoes: return "bot.Shoes";
        case calc::kAccR: return "bot.Right_accessory";
        case calc::kAccL: return "bot.Left_accessory";
        default: return "ref.type10";
    }
}
enum Block : u32 { kBStats, kBSkills, kBItems, kBBuffs, kBMob, kBHit, kBRefine, kBForge, kBBrew, kBCook, kBResult, kBSheet, kBParts, kBLeft };
enum class Pick : u8 { None, Job, Item, Card, Monster, Skill, Recipe, Builds };
constexpr int kJobs[] = {0, 1, 2, 3, 4, 5, 6, 7, 14, 8, 15, 9, 16, 10, 18, 11, 19, 20, 12, 17, 23, 24, 25, 4046, 4047, 4049,
                         4001, 4002, 4003, 4004, 4005, 4006, 4007, 4008, 4015, 4009, 4016, 4010, 4017, 4011, 4019, 4012, 4020, 4021, 4013, 4018,
                         4023, 4024, 4025, 4026, 4027, 4028, 4029, 4030, 4037, 4031, 4038, 4032, 4039, 4033, 4041, 4034, 4042, 4043, 4035, 4040, 4045};
std::string buffLabel(Buff id, const char* key) {  // one without a skill or an item of its own
    switch (id) {
        case Buff::AspdPotion: return "ASPD";
        case Buff::FoodStr: return "STR +";
        case Buff::FoodAgi: return "AGI +";
        case Buff::FoodVit: return "VIT +";
        case Buff::FoodInt: return "INT +";
        case Buff::FoodDex: return "DEX +";
        case Buff::FoodLuk: return "LUK +";
        case Buff::AllStats: return "STR - LUK +";
        case Buff::AtkPotion: return "ATK +";
        case Buff::MatkPotion: return "MATK +";
        case Buff::HitFood: return "HIT +";
        case Buff::FleeFood: return "FLEE +";
        case Buff::BattleOrders: return "Battle Orders";
        default: return tr(std::string("calc.buff_") + key);
    }
}
}  // namespace

struct GameScene::CalcUi {
    calc::Build b;
    calc::Result r;
    std::string key;  // the build r was made for
    struct Part { int place, slot; double pct; };
    std::vector<Part> parts;
    u32 open = 1u << kBStats | 1u << kBSkills | 1u << kBItems | 1u << kBMob | 1u << kBHit | 1u << kBResult | 1u << kBSheet | 1u << kBParts;
    int scroll = 0, scrollR = 0;
    // the numbers: - value +, held buttons repeat, a click on the value opens all values to pick from (S. 2027-01-01)
    int hold = 0;  // the number whose button is held, negative = its minus
    double holdAt = 0.0;
    struct { int id = 0, lo = 0, hi = 0, now = 0; float x = 0, y = 0; } list;  // the open list of values, id 0 = none
    int picked = 0, pickedValue = 0;  // what was picked in it
    std::vector<std::string> names;  // the values of the open list by name, empty = the numbers themselves
    float cellW = 27.0f;
    static constexpr float kCellH = 19.0f;
    int listCols() const { return names.empty() ? std::min(10, list.hi - list.lo + 1) : 1; }
    void listRect(float x0, float y0, float w0, float h0, float& x, float& y, float& w, float& h) const {
        w = static_cast<float>(listCols()) * cellW + 6.0f;
        h = static_cast<float>((list.hi - list.lo) / listCols() + 1) * kCellH + 6.0f;
        x = std::clamp(list.x, x0, std::max(x0, x0 + w0 - w));
        y = list.y + h > y0 + h0 ? std::max(y0, list.y - h - kRow) : list.y;
    }
    std::vector<std::pair<std::string, u32>> tip;  // the skill under the pointer
    SkillTreeLayout tree;
    int treeJob = -1;

    Pick pick = Pick::None;
    int pickPlace = 0, pickSlot = 0, pickScroll = 0;
    bool best = false;  // the list by what it gives
    struct Row { u32 id = 0; std::string label, low; double gain = 0; bool known = false, dim = false; };
    std::vector<Row> rows;
    std::vector<u32> shown;  // the rows the search leaves, in the order of the list; kHeading = the line over the last part
    static constexpr u32 kHeading = ~0u;
    std::string rowsFor, shownFor;
    usize gainAt = 0;

    calc::RefineWay way;
    int refFrom = 0, refTo = 10;
    calc::CraftWay craft[3];
    const calc::RecipeRow* recipe[3] = {};
    std::vector<std::pair<std::string, std::string>> saved;
    bool savedRead = false;
    std::string note;  // what the last button did
};

// The same keys of a Latin layout for a text typed with a Cyrillic one («зщкштп» -> "poring"), "" = it has none.
std::string GameScene::latinKeys(const std::string& v) {
    static const std::pair<const char*, char> kKeys[] = {
    {"й", 'q'}, {"ц", 'w'}, {"у", 'e'}, {"к", 'r'}, {"е", 't'}, {"н", 'y'}, {"г", 'u'}, {"ш", 'i'},
    {"щ", 'o'}, {"з", 'p'}, {"х", '['}, {"ъ", ']'}, {"ї", ']'}, {"ф", 'a'}, {"ы", 's'}, {"і", 's'},
    {"в", 'd'}, {"а", 'f'}, {"п", 'g'}, {"р", 'h'}, {"о", 'j'}, {"л", 'k'}, {"д", 'l'}, {"ж", ';'},
    {"э", '\''}, {"є", '\''}, {"я", 'z'}, {"ч", 'x'}, {"с", 'c'}, {"м", 'v'}, {"и", 'b'}, {"т", 'n'},
    {"ь", 'm'}, {"б", ','}, {"ю", '.'}, {"ё", '`'}, {"ґ", '`'},
    {"Й", 'q'}, {"Ц", 'w'}, {"У", 'e'}, {"К", 'r'}, {"Е", 't'}, {"Н", 'y'}, {"Г", 'u'}, {"Ш", 'i'},
    {"Щ", 'o'}, {"З", 'p'}, {"Х", '['}, {"Ъ", ']'}, {"Ї", ']'}, {"Ф", 'a'}, {"Ы", 's'}, {"І", 's'},
    {"В", 'd'}, {"А", 'f'}, {"П", 'g'}, {"Р", 'h'}, {"О", 'j'}, {"Л", 'k'}, {"Д", 'l'}, {"Ж", ';'},
    {"Э", '\''}, {"Є", '\''}, {"Я", 'z'}, {"Ч", 'x'}, {"С", 'c'}, {"М", 'v'}, {"И", 'b'}, {"Т", 'n'},
    {"Ь", 'm'}, {"Б", ','}, {"Ю", '.'}, {"Ё", '`'}, {"Ґ", '`'}};
    std::string out;
    bool any = false;
    for (std::size_t i = 0; i < v.size();) {
        bool hit = false;
        for (const auto& k : kKeys) {
            const std::size_t n = std::strlen(k.first);
            if (v.compare(i, n, k.first) == 0) { out += k.second; i += n; hit = any = true; break; }
        }
        if (!hit) out += v[i++];
    }
    return any ? out : std::string();
}

void GameScene::calcMine(Application& app) {  // the player's own character, as it stands now
    calc::Build& b = calc_->b;
    const int keepMob = b.mob;
    const auto keepBuffs = b.buff;
    b = calc::Build{};
    b.mob = keepMob, b.buff = keepBuffs;
    const auto& s = app.session();
    b.job = s.charClass;
    if (!calc::job(b.job)) b.job = 0;
    b.male = s.sex != 0, b.riding = playerRiding_;
    b.level = std::clamp<int>(baseLevel_, 1, 99), b.jobLevel = std::clamp<int>(jobLevel_, 1, calc::maxJobLevel(b.job));
    const int base[6] = {cstat_.str, cstat_.agi, cstat_.vit, cstat_.int_, cstat_.dex, cstat_.luk};
    for (usize i = 0; i < 6; ++i) b.stats[i] = std::clamp(base[i], 1, 99);
    for (const auto& e : inventory_) {
        const net::InvItem& it = e.second;
        if (!it.equipPos) continue;
        static constexpr int kFirst[] = {calc::kHandR, calc::kHeadTop, calc::kHeadMid, calc::kHeadLow, calc::kArmor, calc::kHandL,
                                         calc::kGarment, calc::kShoes, calc::kAccL, calc::kAccR, calc::kAmmo};
        const calc::ItemRow* row = calc::item(it.nameid);
        if (!row) continue;
        for (const int p : kFirst) {
            if (!(it.equipPos & calc::placeMask(p))) continue;
            calc::Worn& w = b.worn[static_cast<usize>(p)];
            w.id = it.nameid, w.refine = static_cast<u8>(std::min<int>(it.refine, 20));
            if (it.cards[0] == 0x00FF) {  // forged: [1] = star crumbs * 5 << 8 | element
                w.forgeEle = static_cast<u8>(std::min(it.cards[1] & 0x0F, 4));
                w.stars = static_cast<u8>(std::min((it.cards[1] >> 8) / 5, 3));
            } else if (it.cards[0] != 0x00FE && it.cards[0] != 0xFF00) {
                for (usize c = 0; c < 4; ++c)
                    if (const calc::ItemRow* card = calc::item(it.cards[c]); card && card->type == 6) w.cards[c] = card->id;
            }
            break;
        }
    }
    for (const net::SkillInfo& k : skills_)
        if (k.level) b.skills[k.id] = k.level;
    calc::ownSkills(b);
    // the job level at the change, from the points spent and left
    b.firstLv = std::clamp(calc::skillPointsUsed(b) + skillPoint_ - 9 - (b.jobLevel - 1) + 1, 40, 50);
}

namespace {
std::filesystem::path buildsPath() {
    const std::string p = fs::data_dir() + "/builds.txt";
    return std::filesystem::path(std::u8string(p.begin(), p.end()));
}
std::vector<std::pair<std::string, std::string>> readBuilds() {  // "== name", then the build's own lines
    std::vector<std::pair<std::string, std::string>> out;
    std::ifstream f(buildsPath(), std::ios::binary);
    for (std::string line; std::getline(f, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("== ", 0) == 0) out.push_back({line.substr(3), {}});
        else if (!out.empty()) out.back().second += line + "\n";
    }
    return out;
}
bool writeBuilds(const std::vector<std::pair<std::string, std::string>>& all) {
    std::ofstream f(buildsPath(), std::ios::binary | std::ios::trunc);
    for (const auto& b : all) f << "== " << b.first << "\n" << b.second;
    f.flush();
    return static_cast<bool>(f);
}
}  // namespace

// Can I put this thing of the bag on that empty place now? The server tells where it goes, the item tables whose it is.
bool GameScene::eqFits(Application& app, const net::InvItem& it, u16 bit) {
    if (it.equipPos != 0 || it.identified == 0 || !(it.equipMask & bit) || (it.type != 4 && it.type != 5)) return false;
    const calc::ItemRow* const row = calc::item(it.nameid);
    if (!row) return true;
    calc::Build b;
    b.job = app.session().charClass;
    if (!calc::job(b.job)) return true;
    b.male = app.session().sex != 0;
    b.level = std::clamp<int>(baseLevel_, 1, 99);
    return calc::canWear(b, *row);
}

void GameScene::calcBody(Application& app, const RenderFrame& rf, float x0, float y0, float w0, float h0) {
    SpriteBatch& sb = rf.sb;
    Font& font = rf.font;
    InputState& uin = rf.uin;
    if (!calc_) {
        calc_ = std::make_shared<CalcUi>();
        calcMine(app);
    }
    CalcUi& c = *calc_;
    calc::Build& b = c.b;
    c.tip.clear();
    const auto itemName = [&](u32 id) -> std::string {
        if (id < 65536)
            if (const std::string n = app.itemDb().name(id); !n.empty() && n[0] != '#') return n;
        static std::size_t n = 0;
        static const ref::Item* const t = ref::items(n);
        const ref::Item* it = std::lower_bound(t, t + n, id, [](const ref::Item& m, u32 v) { return m.id < v; });
        return it != t + n && it->id == id ? std::string(it->name) : "#" + std::to_string(id);
    };
    const auto skillName = [](int id) -> std::string {
        const calc::SkillRow* s = calc::skill(id);
        if (!s) return "#" + std::to_string(id);
        const std::string n = net::skillName(s->name);
        return n == s->name && s->title[0] ? std::string(s->title) : n;
    };
    const auto mobName = [](int id) -> std::string {
        static std::size_t n = 0;
        static const ref::Mob* const t = ref::mobs(n);
        const ref::Mob* m = std::lower_bound(t, t + n, static_cast<u32>(id), [](const ref::Mob& a, u32 v) { return a.id < v; });
        return m != t + n && m->id == static_cast<u32>(id) ? std::string(m->name) : std::string("-");
    };
    const auto eleName = [](int e) { return tr("ref.ele" + std::to_string(e)); };
    const auto wornName = [&](const calc::Worn& w) {
        std::string n = itemName(w.id);
        if (w.stars) n = std::string(w.stars, '*') + " " + n;
        if (w.forgeEle) n = eleName(w.forgeEle) + "  " + n;
        return w.refine ? "+" + std::to_string(w.refine) + " " + n : n;
    };
    // the text no wider than `room`
    const auto text = [&](float x, float y, float room, u32 col, const std::string& s, float scale = 0.95f) {
        if (s.empty() || room < 6.0f) return;
        font.draw(sb, x, y + 2.0f, std::min(scale, scale * room / std::max(1.0f, font.width(s, scale))), col, s);
    };
    const auto textR = [&](float right, float y, u32 col, const std::string& s, float scale = 0.95f) {
        font.draw(sb, right - font.width(s, scale), y + 2.0f, scale, col, s);
    };

    if (uin.mousePressed) descItemId_ = cardDescId_ = 0;  // a press here leaves the item's description
    // the right button on an item: its description (S. 2027-01-01), over this window
    const auto info = [&](float x, float y, float w, float h, u32 id, const calc::Worn* worn = nullptr) {
        if (!uin.rightDown || !id || id == descItemId_ || !uin.hit(x, y, w, h)) return;
        descItemId_ = id, cardDescId_ = 0;
        descRefine_ = -1, descBagIndex_ = 0;
        for (usize k = 0; k < 4; ++k) descCards_[k] = worn ? static_cast<u16>(worn->cards[k]) : static_cast<u16>(0);
        layerZ_[100 + POPUP_ITEM_DESC] = ++layerTop_;
    };

    // ---- the result, made again when the build changed
    b.jobLevel = std::min(b.jobLevel, calc::maxJobLevel(b.job));
    if (const std::string key = calc::save(b); key != c.key) {
        c.key = key;
        c.r = calc::compute(b);
        c.parts.clear();
        for (const int p : kShow) {
            const calc::Worn& w = b.worn[static_cast<usize>(p)];
            if (!w.id) continue;
            c.parts.push_back({p, -1, calc::sharePct(b, c.r, p, -1)});
            for (int s = 0; s < 4; ++s)
                if (w.cards[static_cast<usize>(s)]) c.parts.push_back({p, s, calc::sharePct(b, c.r, p, s)});
        }
        c.shownFor.clear(), c.gainAt = 0;
        for (CalcUi::Row& row : c.rows) row.known = false;
    }
    const calc::Result& r = c.r;

    const float rightW = std::clamp(w0 * 0.42f, 270.0f, 480.0f);
    const float leftW = w0 - rightW - 8.0f, rx = x0 + leftW + 8.0f;
    const bool searching = c.pick != Pick::None;
    if (!searching) refSearchFocused_ = false;
    const auto openPick = [&](Pick p, int place = 0, int slot = 0) {
        c.pick = p, c.pickPlace = place, c.pickSlot = slot, c.pickScroll = 0;
        c.rowsFor.clear(), c.shownFor.clear();
        refSearch_.value.clear(), refSearch_.caret = 0;
        refSearchFocused_ = !app.touchMode();
        ui::markButtonClicked();
    };

    // ---- small widgets
    if (c.list.id) {  // it is over everything here: its clicks go to nothing else
        float lx, ly, lw, lh;
        c.listRect(x0, y0, w0, h0, lx, ly, lw, lh);
        if (uin.mousePressed) {
            if (uin.hit(lx, ly, lw, lh)) {
                const int col = static_cast<int>((static_cast<float>(uin.mouseX) - lx - 3.0f) / c.cellW), row = static_cast<int>((static_cast<float>(uin.mouseY) - ly - 3.0f) / CalcUi::kCellH);
                const int v = c.list.lo + row * c.listCols() + std::clamp(col, 0, c.listCols() - 1);
                if (v <= c.list.hi) c.picked = c.list.id, c.pickedValue = v, ui::markButtonClicked();
                uin.mousePressed = false;
            }
            c.list.id = 0;
        } else if (uin.wheel != 0.0f) {
            c.list.id = 0;
        }
    }
    if (!uin.mouseDown) c.hold = 0;
    bool wheelTaken = false;
    // [-] value [+] in `w`, the value between them; up to 21 values (levels, refining) are a list to open alone
    const auto stepper = [&](int id, float x, float y, float w, int v, int lo, int hi, const std::string& shown, u32 col, float size = 15.0f) -> int {
        const auto step = [&](float sx, const char* sign, int by) {
            const int me = by < 0 ? -id : id;
            if (ui::glyphButton(sb, font, uin, sx, y, size, sign)) c.hold = me, c.holdAt = time_ + 0.35, v += uin.shift ? by * 10 : by;
            else if (c.hold == me && uin.hit(sx, y, size, size) && time_ >= c.holdAt) c.holdAt = time_ + 0.05, v += by;
        };
        const bool select = hi - lo <= 20;
        if (!select) step(x, "-", -1), step(x + w - size, "+", 1);
        const float bx = select ? x : x + size + 1.0f, bw = select ? w : w - size * 2.0f - 2.0f;
        const bool hov = uin.hit(bx, y, bw, size);
        ui::panel(sb, bx, y, bw, size, hov ? ui::rgba(232, 240, 255, 255) : ui::color::kWinField);
        ui::border(sb, bx, y, bw, size, hov || c.list.id == id ? ui::color::kAqua : ui::color::kWinBorder, 1.0f);
        const std::string s = shown.empty() ? std::to_string(v) : shown;
        const float arrow = select && bw > 34.0f ? 11.0f : 0.0f, room = bw - 4.0f - arrow;
        const float scale = std::min(0.95f, 0.95f * room / std::max(1.0f, font.width(s, 0.95f)));
        font.draw(sb, bx + 2.0f + (room - font.width(s, scale)) * 0.5f, y + (size - 8.0f) * 0.5f, scale, col, s);
        if (arrow > 0.0f)
            for (int i = 0; i < 4; ++i) sb.draw(bx + bw - 11.0f + static_cast<float>(i), y + size * 0.5f - 2.0f + static_cast<float>(i), 7.0f - 2.0f * static_cast<float>(i), 1.0f, kDim);
        if (hov && uin.mousePressed) {
            c.list.id = id, c.list.lo = lo, c.list.hi = hi, c.list.now = v, c.list.x = bx, c.list.y = y + size + 1.0f;
            c.names.clear(), c.cellW = 27.0f;
            ui::markButtonClicked();
        }
        if (hov && uin.wheel != 0.0f && !select) v += uin.wheel > 0.0f ? 1 : -1, wheelTaken = true;
        if (c.picked == id) v = c.pickedValue, c.picked = 0;
        return std::clamp(v, lo, hi);
    };
    // the same list with names for the values, 0 .. names - 1
    const auto choice = [&](int id, float x, float y, float w, int v, const std::vector<std::string>& names, u32 col) -> int {
        const int was = c.list.id;
        v = stepper(id, x, y, w, v, 0, static_cast<int>(names.size()) - 1, names[static_cast<usize>(v)], col, 17.0f);
        if (c.list.id == id && was != id) {
            c.names = names, c.cellW = w - 6.0f;
            for (const std::string& s : names) c.cellW = std::max(c.cellW, font.width(s, 0.95f) + 10.0f);
        }
        return v;
    };
    const auto number = [&](int id, float x, float y, float w, const std::string& label, int v, int lo, int hi, const std::string& shown,
                            float labelW, u32 col = kInk) -> int {
        text(x, y + 3.0f, labelW - 4.0f, col, label);
        return stepper(id, x + labelW, y + 1.0f, std::clamp(w - labelW, 66.0f, 92.0f), v, lo, hi, shown, col, 17.0f);
    };
    const auto check = [&](float x, float y, float w, const std::string& label, bool on, u32 col = kInk) -> bool {
        const bool hov = uin.hit(x, y, w, kRow - 1.0f);
        ui::panel(sb, x, y + 3.0f, 13.0f, 13.0f, ui::color::kWinField);
        ui::border(sb, x, y + 3.0f, 13.0f, 13.0f, hov ? ui::color::kAqua : ui::color::kWinBorder, 1.0f);
        if (on) ui::panel(sb, x + 3.0f, y + 6.0f, 7.0f, 7.0f, kHead);
        text(x + 18.0f, y + 3.0f, w - 20.0f, col, label);
        if (hov && uin.mousePressed) { ui::markButtonClicked(); return !on; }
        return on;
    };
    // a field that opens a list
    const auto field = [&](float x, float y, float w, const std::string& s, bool active, u32 col = kInk) -> bool {
        const bool hov = uin.hit(x, y, w, kRow - 2.0f);
        ui::panel(sb, x, y, w, kRow - 2.0f, active ? ui::color::kWinSelect : hov ? ui::rgba(232, 240, 255, 255) : ui::color::kWinField);
        ui::border(sb, x, y, w, kRow - 2.0f, hov || active ? ui::color::kAqua : ui::color::kWinBorder, 1.0f);
        text(x + 5.0f, y + 3.0f, w - 10.0f, col, s);
        return hov && uin.mousePressed;
    };
    const auto bar = [&](float x, float y, float h, float content, int& scroll) {  // a column's scrollbar
        const int most = std::max(0, static_cast<int>(content - h));
        if (most > 0) {
            const float th = std::max(20.0f, h * h / content);
            const auto thumb = [&] { return y + (h - th) * static_cast<float>(scroll) / static_cast<float>(most); };
            scrollbarInput(uin, uin.hit(x, y, 8.0f, h), y, h, thumb(), th, scroll, most);
            scroll = std::clamp(scroll, 0, most);
            ui::panel(sb, x, y, 7.0f, h, ui::rgba(0, 0, 0, 30));
            ui::panel(sb, x, thumb(), 7.0f, th, ui::rgba(0x82, 0x94, 0xC8, 220));
        }
        scroll = std::clamp(scroll, 0, most);
    };
    const auto head = [&](float x, float& y, float w, Block id, const std::string& title, const std::string& sum) -> bool {
        const bool on = c.open & 1u << id, hov = uin.hit(x, y, w, kHeadH - 2.0f);
        ui::panel(sb, x, y, w, kHeadH - 2.0f, hov ? ui::color::kWinButtonHi : ui::color::kWinTitle);
        text(x + 6.0f, y + 3.0f, 12.0f, kInk, on ? "-" : "+", 1.0f);
        const float tw = std::min(w * 0.5f, font.width(title, 1.0f));
        text(x + 20.0f, y + 3.0f, tw, kInk, title, 1.0f);
        if (!sum.empty()) {
            const float room = w - tw - 40.0f, sw = std::min(room, font.width(sum, 0.9f));
            text(x + w - 6.0f - sw, y + 4.0f, room, kDim, sum, 0.9f);
        }
        if (hov && uin.mousePressed) { c.open ^= 1u << id; ui::markButtonClicked(); }
        y += kHeadH;
        return on;
    };

    // ---- the buttons over both columns
    {
        float bx = x0;
        const auto btn = [&](const std::string& s, bool on = false) {
            const float w = std::clamp(font.width(s, 0.95f) + 18.0f, 60.0f, 210.0f);
            const bool hit = ui::button(sb, font, uin, bx, y0, w, 22.0f, s, 0.95f, true);
            if (on) sb.draw(bx, y0 + 21.0f, w, 2.0f, kHead);
            bx += w + 5.0f;
            return hit;
        };
        if (btn(C("mine"))) calcMine(app), c.note.clear();
        if (btn(C("max_level"))) b.level = 99, b.jobLevel = calc::maxJobLevel(b.job);
        if (btn(C("builds"), c.pick == Pick::Builds)) c.pick == Pick::Builds ? void(c.pick = Pick::None) : openPick(Pick::Builds);
        if (btn(C("empty"))) { const int job = b.job, mob = b.mob; b = calc::Build{}; b.job = job, b.mob = mob; }
        text(bx + 4.0f, y0 + 5.0f, x0 + w0 - bx - 6.0f, kHead, c.note);
    }
    const float top = y0 + 28.0f, h = y0 + h0 - top;

    // ================================================= the left column =================================================
    float leftEnd = 0.0f;
    {
        const bool over = uin.hit(x0, top, leftW, h);
        c.scroll = std::max(0, c.scroll);
        ui::ClipBody clip(sb, uin, x0, top, leftW, h);
        const float w = leftW - 12.0f, in = x0 + 8.0f, iw = w - 14.0f;
        float y = top - static_cast<float>(c.scroll);
        const int cols = iw > 620.0f ? 3 : iw > 400.0f ? 2 : 1;
        const float cw = iw / static_cast<float>(cols);

        // -- the character
        const int used = calc::pointsUsed(b), all = calc::pointsAll(b);
        if (head(x0, y, w, kBStats, C("b_stats"), net::jobName(static_cast<u16>(b.job)) + "  " + std::to_string(b.level) + " / " + std::to_string(b.jobLevel))) {
            const float half = iw * 0.5f;
            text(in, y + 2.0f, 70.0f, kInk, C("class"));
            if (field(in + 74.0f, y, half - 80.0f, net::jobName(static_cast<u16>(b.job)), c.pick == Pick::Job)) openPick(Pick::Job);
            b.male = !check(in + half + 4.0f, y, half * 0.5f - 6.0f, C("female"), !b.male);
            b.riding = check(in + half * 1.5f, y, half * 0.5f, C("riding"), b.riding);
            y += kRow + 2.0f;
            b.level = number(1, in, y, half - 6.0f, tr("ref.level"), b.level, 1, 99, {}, 74.0f);
            b.jobLevel = number(2, in + half, y, half, C("job_level"), b.jobLevel, 1, calc::maxJobLevel(b.job), {}, 74.0f);
            y += kRow + 2.0f;
            const int freePoints = all - used;
            text(in, y + 3.0f, iw, freePoints < 0 ? kBad : kHead, C("points_free") + ": " + std::to_string(freePoints) + " / " + std::to_string(all) + (freePoints < 0 ? "  - " + C("points_over") : std::string()), 1.05f);
            y += kRow + 2.0f;
            const int per = std::clamp(static_cast<int>(iw / 155.0f), 1, 3);
            const float sw = iw / static_cast<float>(per);
            for (int i = 0; i < 6; ++i) {
                int& v = b.stats[static_cast<usize>(i)];
                const int plus = r.stats.all[static_cast<usize>(i)] - v;
                const float sx = in + sw * static_cast<float>(i % per);
                v = number(10 + i, sx, y, 120.0f, kStatName[i], v, 1, 99,
                           std::to_string(v) + (plus ? (plus > 0 ? "+" : "") + std::to_string(plus) : std::string()), 34.0f);
                if (v < 99) {  // what the next one costs
                    const int cost = calc::pointsFor(v);
                    text(sx + 124.0f, y + 3.0f, sw - 126.0f, cost <= freePoints ? kGood : kBad, "+1: " + std::to_string(cost), 0.9f);
                }
                if (i % per == per - 1) y += kRow;
            }
            y += 4.0f;
        }

        // -- the skill tree: what is learnt is what the character has, the rest is the plan
        calc::ownSkills(b);
        const int skUsed = calc::skillPointsUsed(b), skAll = calc::skillPointsAll(b), skFree = skAll - skUsed;
        if (head(x0, y, w, kBSkills, tr("merc.skills"), C("skills_free") + ": " + std::to_string(skFree) + " / " + std::to_string(skAll))) {
            if (calc::hasFirstClass(b.job)) {
                const float lw = std::min(iw - 96.0f, font.width(C("first_job"), 0.95f) + 8.0f);
                b.firstLv = number(6, in, y, lw + 92.0f, C("first_job"), b.firstLv, 40, 50, {}, lw);
                y += kRow + 2.0f;
            }
            text(in, y + 3.0f, iw - 96.0f, skFree < 0 ? kBad : kHead, C("skills_free") + ": " + std::to_string(skFree) + " / " + std::to_string(skAll) + (skFree < 0 ? "  - " + C("points_over") : std::string()), 1.05f);
            if (ui::button(sb, font, uin, in + iw - 90.0f, y, 90.0f, 19.0f, C("all_zero"), 0.9f)) b.skills.clear(), calc::ownSkills(b);
            y += kRow + 4.0f;
            const int treeJob = calc::treeJob(b.job);
            if (c.treeJob != treeJob) c.treeJob = treeJob, c.tree = skillTreeLayout(static_cast<u16>(treeJob), app.grfData(), {});
            const bool mine = calc::treeJob(app.session().charClass) == treeJob;
            const auto planned = [&](u16 id) { const auto it = b.skills.find(id); return it == b.skills.end() ? 0 : it->second; };
            const auto learnt = [&](u16 id) {
                for (const net::SkillInfo& k : skills_)
                    if (k.id == id) return static_cast<int>(k.level);
                return 0;
            };
            const float cs = std::min(62.0f, iw / static_cast<float>(c.tree.cols)), ch = 54.0f, gap = 8.0f;
            const float gx = in + (iw - cs * static_cast<float>(c.tree.cols)) * 0.5f, gy = y;
            const auto rowY = [&](int row) {
                int gaps = 0;
                for (usize k = 1; k < c.tree.secStart.size(); ++k) gaps += row >= c.tree.secStart[k] ? 1 : 0;
                return gy + static_cast<float>(row) * ch + static_cast<float>(gaps) * gap;
            };
            const auto cellOf = [&](u16 id) -> const SkillTreeCell* {
                for (const SkillTreeCell& q : c.tree.cells)
                    if (q.id == id) return &q;
                return nullptr;
            };
            const auto link = [&](const SkillTreeCell& from, const SkillTreeCell& to, float th, u32 col) {
                const float ax = gx + (static_cast<float>(from.col) + 0.5f) * cs, ay = rowY(from.row) + 18.0f;
                const float dx = gx + (static_cast<float>(to.col) + 0.5f) * cs - ax, dy = rowY(to.row) + 18.0f - ay;
                const float len = std::sqrt(dx * dx + dy * dy);
                if (len >= 1.0f) sb.drawRotated(ax + dx * 0.5f, ay + dy * 0.5f, len, th, std::atan2(dy, dx), col, sb.whiteTexture());
            };
            for (usize k = 1; k < c.tree.secStart.size(); ++k) sb.draw(in, rowY(c.tree.secStart[k]) - gap * 0.5f - 1.0f, iw, 1.0f, ui::rgba(0x82, 0x94, 0xC8, 160));
            const SkillTreeCell* hovered = nullptr;
            for (const SkillTreeCell& q : c.tree.cells)
                if (uin.hit(gx + static_cast<float>(q.col) * cs, rowY(q.row), cs, ch)) hovered = &q;
            for (const SkillTreeCell& q : c.tree.cells)
                for (const skilltree::Need& nd : q.need)
                    if (const SkillTreeCell* from = nd.id ? cellOf(nd.id) : nullptr)
                        link(*from, q, 1.5f, planned(nd.id) >= nd.lv ? ui::rgba(40, 165, 75, 150) : ui::rgba(120, 130, 155, 120));
            std::vector<std::pair<u16, bool>> needs;  // of the one under the pointer, with theirs; true = met
            if (hovered) {
                std::vector<const SkillTreeCell*> todo{hovered};
                while (!todo.empty()) {
                    const SkillTreeCell* const q = todo.back();
                    todo.pop_back();
                    for (const skilltree::Need& nd : q->need) {
                        const SkillTreeCell* const from = nd.id ? cellOf(nd.id) : nullptr;
                        if (!from) continue;
                        const bool met = planned(nd.id) >= nd.lv;
                        link(*from, *q, 3.0f, met ? ui::rgba(40, 165, 75, 255) : ui::rgba(230, 80, 150, 255));
                        const auto seen = std::find_if(needs.begin(), needs.end(), [&](const auto& e) { return e.first == nd.id; });
                        if (seen != needs.end()) { seen->second = seen->second && met; continue; }
                        needs.push_back({nd.id, met});
                        todo.push_back(from);
                    }
                }
            }
            for (const SkillTreeCell& q : c.tree.cells) {
                const float qx = gx + static_cast<float>(q.col) * cs, qy = rowY(q.row), ix = qx + (cs - 30.0f) * 0.5f, iy = qy + 3.0f;
                if (qy > top + h || qy + ch < top) continue;
                const int v0 = planned(q.id), has = mine ? learnt(q.id) : 0;
                if (&q == hovered) ui::panel(sb, qx + 1.0f, qy, cs - 2.0f, ch - 1.0f, ui::rgba(0, 0, 0, 22));
                for (const auto& nd : needs)
                    if (nd.first == q.id) ui::border(sb, ix - 3.0f, iy - 3.0f, 36.0f, 36.0f, nd.second ? ui::rgba(40, 165, 75, 255) : ui::rgba(230, 80, 150, 255), 2.0f);
                if (const ui::UiImage* icon = skillIcon(app, q.name)) ui::imageScaled(sb, *icon, ix, iy, 30.0f, 30.0f, v0 ? ui::color::kWhite : ui::rgba(255, 255, 255, 95));
                else ui::panel(sb, ix, iy, 30.0f, 30.0f, ui::rgba(0, 0, 0, 28));
                int v = v0;
                if (uin.hit(ix, iy, 30.0f, 30.0f)) {
                    if (uin.mousePressed && v < q.maxLv) ++v, ui::markButtonClicked();
                    if (uin.rightDown) skillDescName_ = q.name, skillDescScroll_ = 0, layerZ_[100 + POPUP_SKILL_DESC] = ++layerTop_;
                }
                // green: more than the character has now, red: less
                const u32 col = !mine || v0 == has ? (v0 ? kInk : kDim) : v0 > has ? kGood : kBad;
                v = stepper(1000 + q.id, qx + 2.0f, qy + 36.0f, cs - 4.0f, v, 0, q.maxLv, cs >= 40.0f ? std::to_string(v) + "/" + std::to_string(q.maxLv) : std::string(), col, 15.0f);
                if (v != v0) {
                    calc::setSkill(b, q.id, v);
                    if (b.skill == q.id && planned(q.id)) b.skillLv = planned(q.id);
                }
            }
            if (hovered && uin.hit(x0, top, leftW, h)) {
                c.tip.emplace_back(skillName(hovered->id), kInk);
                c.tip.emplace_back("Lv " + std::to_string(planned(hovered->id)) + "/" + std::to_string(hovered->maxLv) +
                                     (mine ? "   " + C("now") + ": " + std::to_string(learnt(hovered->id)) : std::string()), kDim);
                bool any = false;
                for (const skilltree::Need& nd : hovered->need) {
                    if (!nd.id) continue;
                    if (!any) c.tip.emplace_back(tr("skill.requires") + ":", kDim), any = true;
                    c.tip.emplace_back("  " + skillName(nd.id) + " " + std::to_string(nd.lv) + "  (" + std::to_string(planned(nd.id)) + ")", planned(nd.id) >= nd.lv ? kGood : kBad);
                }
            }
            y = rowY(c.tree.rows) + 6.0f;
        }

        // -- the items
        int worn = 0;
        for (const calc::Worn& e : b.worn) worn += e.id ? 1 : 0;
        if (head(x0, y, w, kBItems, tr("win.equip"), std::to_string(worn))) {
            for (const int p : kShow) {
                calc::Worn& e = b.worn[static_cast<usize>(p)];
                const calc::ItemRow* it = calc::item(e.id);
                int by = 0;
                const bool covered = !it && calc::taken(b, p, &by);
                text(in, y + 2.0f, 76.0f, kInk, tr(placeKey(p)));
                const float fx = in + 80.0f, fw = iw - 80.0f - 24.0f;
                if (it)
                    if (const ui::UiImage* icon = itemIcon(app, e.id); icon && icon->valid()) ui::imageScaled(sb, *icon, fx, y, 18.0f, 18.0f);
                const calc::Worn& seen = covered ? b.worn[static_cast<usize>(by)] : e;
                info(fx, y, fw, kRow - 2.0f, seen.id, &seen);
                const float refineW = it && it->refineable ? 52.0f : 0.0f;  // the refining next to the name
                if (refineW > 0.0f) e.refine = static_cast<u8>(stepper(200 + p, fx + fw - refineW + 4.0f, y, refineW - 4.0f, e.refine, 0, 20, "+" + std::to_string(e.refine), kInk, 18.0f));
                const u32 col = !it ? kDim : calc::canWear(b, *it) ? kInk : kBad;
                if (field(fx + 21.0f, y, fw - 21.0f - refineW, covered ? "(" + itemName(b.worn[static_cast<usize>(by)].id) + ")" : it ? wornName(e) : "-",
                          c.pick == Pick::Item && c.pickPlace == p, col)) openPick(Pick::Item, p);
                if (it && ui::glyphButton(sb, font, uin, fx + fw + 4.0f, y + 1.0f, 15.0f, "x")) { e = calc::Worn{}; it = nullptr; }
                y += kRow;
                if (!it || it->type == 10) continue;
                // a weapon a smith can forge: its element and star crumbs instead of the cards
                bool forgeable = false;
                if (it->type == 4)
                    for (const calc::RecipeRow* q : calc::recipes(calc::CraftKind::Forge)) forgeable |= q->item == e.id;
                if (forgeable) {
                    const float third = fw / 3.0f;
                    text(fx, y + 2.0f, third - 6.0f, kInk, C("forged"));
                    const int ele = choice(220 + p, fx + third, y, third - 6.0f, e.forgeEle, {tr("ref.element") + ": " + tr("ref.none"), eleName(1), eleName(2), eleName(3), eleName(4)}, kInk);
                    const int stars = choice(240 + p, fx + third * 2.0f, y, third, e.stars, {C("stars") + ": 0", C("stars") + ": 1", C("stars") + ": 2", C("stars") + ": 3"}, kInk);
                    if (ele != e.forgeEle || stars != e.stars) e.forgeEle = static_cast<u8>(ele), e.stars = static_cast<u8>(stars), e.cards = {};
                    y += kRow;
                }
                if (!e.forgeEle && !e.stars) {
                    const int per = fw > 420.0f ? 4 : 2;  // the four places in a row when there is room
                    const float part = fw / static_cast<float>(per);
                    for (int s = 0; s < 4; ++s) {
                        const float sx = fx + static_cast<float>(s % per) * part, sw = part - 4.0f;
                        u32& card = e.cards[static_cast<usize>(s)];
                        const bool slot = s < it->slots;
                        if (card)
                            if (const ui::UiImage* icon = itemIcon(app, card); icon && icon->valid()) ui::imageScaled(sb, *icon, sx, y, 18.0f, 18.0f);
                        const float pic = card ? 20.0f : 0.0f;
                        info(sx, y, sw, kRow - 2.0f, card);
                        if (field(sx + pic, y, sw - pic - (card ? 18.0f : 0.0f), card ? itemName(card) : slot ? tr("ref.type6") : C("enchant_slot"),
                                  c.pick == Pick::Card && c.pickPlace == p && c.pickSlot == s, card ? kInk : kDim)) openPick(Pick::Card, p, s);
                        if (card && ui::glyphButton(sb, font, uin, sx + sw - 15.0f, y + 1.0f, 15.0f, "x")) card = 0;
                        if (s % per == per - 1) y += kRow;
                    }
                }
                y += 4.0f;
            }
        }

        // -- potions and buffs
        int onN = 0;
        for (const calc::BuffInfo& i : calc::buffs()) onN += b.on(i.id) ? 1 : 0;
        if (head(x0, y, w, kBBuffs, C("b_buffs"), std::to_string(onN))) {
            if (ui::button(sb, font, uin, in, y, 90.0f, 19.0f, C("all_zero"), 0.9f)) b.buff = {};
            y += 22.0f;
            static const char* const kGroup[5] = {"calc.g_food", "merc.skills", "calc.g_songs", "calc.g_mob", "calc.g_server"};
            const int n2 = iw > 400.0f ? 2 : 1;
            const float bw = iw / static_cast<float>(n2);
            for (int g = 0; g < 5; ++g) {
                text(in, y + 3.0f, iw, kHead, tr(kGroup[g]), 1.0f);
                y += kRow;
                int at = 0;
                for (const calc::BuffInfo& i : calc::buffs()) {
                    if (i.group != g) continue;
                    const int v0 = b.on(i.id);
                    const bool works = calc::buffWorks(b, i.id);
                    const u32 col = works ? kInk : kDim;
                    const std::string name = i.skill ? skillName(i.skill) : i.item ? itemName(i.item) : buffLabel(i.id, i.key);
                    const float bx = in + bw * static_cast<float>(at % n2);
                    int v = v0;
                    if (i.id == Buff::AspdPotion || i.id == Buff::WeaponElement) {
                        static constexpr u32 kAspd[4] = {0, 645, 656, 657};
                        text(bx, y + 2.0f, bw * 0.42f - 4.0f, col, name);
                        std::vector<std::string> names;
                        for (int k = 0; k <= i.max; ++k) names.push_back(!k ? tr("ref.none") : i.id == Buff::AspdPotion ? itemName(kAspd[k & 3]) : eleName(k));
                        if (i.id == Buff::AspdPotion) info(bx, y, bw - 8.0f, kRow - 1.0f, kAspd[v & 3]);
                        v = choice(300 + static_cast<int>(i.id), bx + bw * 0.42f, y, bw * 0.58f - 8.0f, v, names, col);
                    } else if (i.max == 1) {
                        v = check(bx, y, bw - 8.0f, name, v != 0, col) ? 1 : 0;
                    } else {
                        const std::string val = i.id == Buff::Onslaught ? "+" + std::to_string(v * 15) + "%" : std::to_string(v);
                        v = number(300 + static_cast<int>(i.id), bx, y, bw - 8.0f, name, v, 0, i.max, val, bw * 0.42f, col);
                    }
                    info(bx, y, bw - 8.0f, kRow - 1.0f, i.item);
                    if (v != v0) b.set(i.id, v);
                    if (++at % n2 == 0) y += kRow;
                }
                if (at % n2) y += kRow;
                y += 2.0f;
            }
            y += 4.0f;
        }

        // -- the monster
        if (head(x0, y, w, kBMob, tr("ref.monster"), r.mob.id ? mobName(b.mob) + "  Lv." + std::to_string(r.mob.lv) : std::string())) {
            const float pic = 84.0f;
            if (r.mob.id) {
                wantRefActor(app, static_cast<u32>(b.mob));
                sb.draw(in, y, pic, pic, ui::rgba(0, 0, 0, 30));
                if (refMobActor_ && refMobActor_->ready()) refMobActor_->renderFit(sb, in + 3.0f, y + 3.0f, pic - 6.0f, pic - 6.0f, 2.0f);
            }
            const float tx = in + pic + 8.0f, tw = iw - pic - 8.0f;
            if (field(tx, y, tw, mobName(b.mob), c.pick == Pick::Monster)) openPick(Pick::Monster);
            if (const calc::Mob& m = r.mob; m.id) {
                text(tx, y + 23.0f, tw, kInk, "Lv." + std::to_string(m.lv) + "   HP " + num(m.hp) + (m.boss ? "   [Boss]" : ""));
                text(tx, y + 41.0f, tw, kInk, tr("ref.race") + " " + tr("ref.race" + std::to_string(m.race)) + "   " + tr("ref.size") + " " + tr("ref.size" + std::to_string(m.size)) +
                                                  "   " + tr("ref.element") + " " + eleName(m.ele) + " " + std::to_string(m.eleLv));
                text(tx, y + 59.0f, tw, kInk, "DEF " + std::to_string(m.def) + " + " + std::to_string(m.vit) + "   MDEF " + std::to_string(m.mdef) + "   AGI " + std::to_string(m.agi) +
                                                  "   LUK " + std::to_string(m.luk));
            }
            y += pic + 6.0f;
        }

        // -- what hits
        const calc::SkillRow* const hit = calc::skill(b.skill);
        const std::string hitName = hit ? skillName(b.skill) : C("normal");
        if (head(x0, y, w, kBHit, C("b_hit"), hitName + (hit ? " " + std::to_string(b.skillLv) : std::string()))) {
            if (hit)
                if (const ui::UiImage* icon = skillIcon(app, hit->name); icon && icon->valid()) ui::imageScaled(sb, *icon, in, y, 18.0f, 18.0f);
            if (field(in + 22.0f, y, iw * 0.5f - 28.0f, hitName, c.pick == Pick::Skill)) openPick(Pick::Skill);
            if (hit) {
                b.skillLv = std::clamp<int>(b.skillLv, 1, hit->max);
                b.skillLv = number(3, in + iw * 0.5f, y, iw * 0.5f, tr("ref.level"), b.skillLv, 1, hit->max, {}, 60.0f);
            }
            y += kRow + 4.0f;
        }

        // -- refining
        calc::RefineWay& rw = c.way;
        rw.dex = r.stats.all[4], rw.luk = r.stats.all[5], rw.jobLevel = b.jobLevel;
        if (head(x0, y, w, kBRefine, C("b_refine"), "+" + std::to_string(c.refFrom) + " > +" + std::to_string(c.refTo))) {
            const float third = iw / 3.0f;
            std::vector<std::string> what{tr("ref.type5")};
            for (int k = 1; k <= 4; ++k) what.push_back(C("weapon_lv") + " " + std::to_string(k));
            rw.weaponLv = choice(7, in, y, third - 5.0f, rw.weaponLv, what, kInk);
            if (!calc::hasSkill(b.job, calc::sk::WS_WEAPONREFINE)) rw.bySkill = false;  // a Whitesmith's only
            else rw.bySkill = check(in + third, y, third - 5.0f, C("by_skill"), rw.bySkill, rw.weaponLv ? kInk : kDim) && rw.weaponLv;
            rw.protection = check(in + third * 2.0f, y, third, C("hd"), rw.protection, rw.bySkill ? kDim : kInk);
            y += kRow + 2.0f;
            c.refFrom = number(4, in, y, iw * 0.5f - 6.0f, C("from"), c.refFrom, 0, 19, "+" + std::to_string(c.refFrom), 50.0f);
            c.refTo = number(5, in + iw * 0.5f, y, iw * 0.5f, C("to"), c.refTo, 1, 20, "+" + std::to_string(c.refTo), 50.0f);
            c.refTo = std::max(c.refTo, c.refFrom + 1);
            y += kRow + 2.0f;
            const calc::RefineCost q = calc::refineCost(rw, c.refFrom, c.refTo);
            const int per = std::max(3, static_cast<int>(iw / 92.0f));
            for (int n = c.refFrom, at = 0; n < c.refTo; ++n, ++at) {
                const double p = calc::refineStep(rw, n) / 100.0;
                text(in + static_cast<float>(at % per) * iw / static_cast<float>(per), y + 2.0f, 88.0f, p >= 100.0 ? kGood : p < 30.0 ? kBad : kInk, "+" + std::to_string(n + 1) + "  " + pct(p));
                if (at % per == per - 1 || n + 1 == c.refTo) y += 17.0f;
            }
            const auto line = [&](const std::string& k, const std::string& v) {
                text(in, y + 2.0f, iw * 0.6f, kInk, k);
                textR(in + iw - 4.0f, y + 2.0f, kInk, v);
                y += 17.0f;
            };
            const auto big = [&](double v) { return v >= 1e12 ? std::string("> 10^12") : v >= 100 ? num(static_cast<i64>(v + 0.5)) : dec(v); };
            line(C("straight"), pct(q.straight, q.straight < 1 ? 4 : 2));
            text(in, y + 4.0f, iw, kHead, C("average"));
            y += 19.0f;
            line(C("tries"), big(q.tries));
            line(C("items_used"), big(q.items));
            const auto ore = [&](u32 id, double n) {
                if (n <= 0) return;
                info(in, y, iw, 17.0f, id);
                line(itemName(id), big(n));
            };
            ore(q.oreId, q.ore), ore(q.extraId, q.extra), ore(q.hdOreId, q.hdOre), ore(q.hdExtraId, q.hdExtra);
            if (q.zeny > 0) line(C("fee"), big(q.zeny) + " z");
            y += 4.0f;
        }

        // -- forging, brewing, cooking
        static const char* const kCraft[3] = {"b_forge", "b_brew", "b_cook"};
        for (int k = 0; k < 3; ++k) {
            const auto kind = static_cast<calc::CraftKind>(k);
            const calc::RecipeRow*& q = c.recipe[k];
            if (const auto list = calc::recipes(kind, b.job); list.empty()) continue;  // not this class's craft
            else if (std::find(list.begin(), list.end(), q) == list.end()) q = list.front();
            calc::CraftWay& cw2 = c.craft[k];
            cw2.dex = r.stats.all[4], cw2.luk = r.stats.all[5], cw2.int_ = r.stats.all[3];
            cw2.jobLevel = b.jobLevel, cw2.baby = calc::jobKind(b.job).baby;
            const double chance = calc::craftChance(*q, cw2) / 100.0;
            if (!head(x0, y, w, static_cast<Block>(kBForge + k), C(kCraft[k]), itemName(q->item) + "  " + pct(chance))) continue;
            if (const ui::UiImage* icon = itemIcon(app, q->item); icon && icon->valid()) ui::imageScaled(sb, *icon, in, y, 18.0f, 18.0f);
            info(in, y, iw - 4.0f, kRow - 2.0f, q->item);
            if (field(in + 22.0f, y, iw - 26.0f, itemName(q->item), c.pick == Pick::Recipe && c.pickPlace == k)) openPick(Pick::Recipe, k);
            y += kRow + 2.0f;
            if (k == 0) {
                const float third = iw / 3.0f;
                static constexpr u32 kAnvil[4] = {986, 987, 988, 989};
                cw2.element = choice(8, in, y, third - 5.0f, cw2.element, {tr("ref.element") + ": " + tr("ref.none"), eleName(1), eleName(2), eleName(3), eleName(4)}, kInk);
                if (cw2.element) cw2.stars = std::min(cw2.stars, 2);  // three places for the stone and the crumbs
                std::vector<std::string> crumbs;
                for (int n = 0; n <= (cw2.element ? 2 : 3); ++n) crumbs.push_back(C("stars") + ": " + std::to_string(n));
                cw2.stars = choice(9, in + third, y, third - 5.0f, cw2.stars, crumbs, kInk);
                info(in + third * 2.0f, y, third, 19.0f, kAnvil[cw2.anvil & 3]);
                cw2.anvil = choice(30, in + third * 2.0f, y, third, cw2.anvil & 3, {itemName(kAnvil[0]), itemName(kAnvil[1]), itemName(kAnvil[2]), itemName(kAnvil[3])}, kInk);
                y += 23.0f;
            } else if (k == 2) {
                info(in, y, iw * 0.6f, 19.0f, 12124u + static_cast<u32>(cw2.kit));
                std::vector<std::string> kits;
                for (u32 n = 1; n <= 5; ++n) kits.push_back(itemName(12124u + n));
                cw2.kit = choice(31, in, y, iw * 0.6f, std::clamp(cw2.kit, 1, 5) - 1, kits, kInk) + 1;
                y += 23.0f;
            }
            int at = 0;
            for (const u16 id : calc::craftSkills(*q)) {
                const int most = calc::skill(id) ? calc::skill(id)->max : 10;
                cw2.skills[id] = number(400 + k * 20 + at++, in, y, iw, skillName(id), std::min(cw2.skills[id], most), 0, most, {}, iw * 0.42f);
                y += kRow;
            }
            text(in, y + 3.0f, iw, kHead, C("chance") + ": " + pct(chance), 1.05f);
            y += kRow;
            for (const calc::Material& m : calc::materials(*q)) {
                if (const ui::UiImage* icon = itemIcon(app, m.item); icon && icon->valid()) ui::imageScaled(sb, *icon, in, y, 16.0f, 16.0f);
                info(in, y, iw, 18.0f, m.item);
                text(in + 20.0f, y + 2.0f, iw - 24.0f, kInk, itemName(m.item) + (m.amount ? "  x" + std::to_string(m.amount) : "  (" + C("kept") + ")"));
                y += 18.0f;
            }
            if (k == 0 && cw2.element) {
                const u32 stone = cw2.element == 3 ? 994 : cw2.element == 1 ? 995 : cw2.element == 4 ? 996 : 997;
                info(in, y, iw, 18.0f, stone);
                text(in + 20.0f, y + 2.0f, iw - 24.0f, kInk, itemName(stone) + "  x1"), y += 18.0f;
            }
            if (k == 0 && cw2.stars) info(in, y, iw, 18.0f, 1000), text(in + 20.0f, y + 2.0f, iw - 24.0f, kInk, itemName(1000) + "  x" + std::to_string(cw2.stars)), y += 18.0f;
            y += 4.0f;
        }
        (void)cw;
        leftEnd = y + static_cast<float>(c.scroll) - top + 6.0f;
        if (over && uin.wheel != 0.0f && !wheelTaken) c.scroll -= static_cast<int>(uin.wheel * 40.0f);  // not over a number
    }
    bar(x0 + leftW - 9.0f, top, h, leftEnd, c.scroll);

    // ================================================= the right column ================================================
    // always there: what comes out
    const float sumH = 66.0f;
    ui::panel(sb, rx, top, rightW, sumH, ui::color::kWinContent);
    ui::border(sb, rx, top, rightW, sumH, ui::color::kWinBorder, 1.0f);
    const bool onlyCrit = r.crit >= 100.0;
    {
        const float half = rightW * 0.5f;
        const auto cell = [&](float x, float y, const std::string& k, const std::string& v, u32 col) {
            text(x, y, half - 12.0f, kDim, k, 0.85f);
            text(x, y + 13.0f, half - 12.0f, col, v, 1.15f);
        };
        const std::string dmg = r.immune ? C("immune") : onlyCrit ? num(r.critAvg) : num(r.avg);
        cell(rx + 8.0f, top + 4.0f, C("avg_hit"), dmg, r.immune ? kBad : kInk);
        cell(rx + half, top + 4.0f, C("dps"), num(static_cast<i64>(r.dps + 0.5)), kHead);
        const double secs = r.dps > 0 ? r.hitsToKill * r.useMs / 1000.0 : 0;
        cell(rx + 8.0f, top + 34.0f, C("kill_hits"), r.hitsToKill > 0 ? num(static_cast<i64>(r.hitsToKill)) : "-", kInk);
        cell(rx + half, top + 34.0f, C("kill_time"), secs > 0 ? dec(secs, 2) + " " + C("sec") : "-", kInk);
    }
    const float ry = top + sumH + 6.0f, rh = h - sumH - 6.0f;

    if (!searching) {
        float end = 0.0f;
        {
            if (uin.hit(rx, ry, rightW, rh) && uin.wheel != 0.0f) c.scrollR = std::max(0, c.scrollR - static_cast<int>(uin.wheel * 40.0f));
            ui::ClipBody clip(sb, uin, rx, ry, rightW, rh);
            const float w = rightW - 12.0f;
            float y = ry - static_cast<float>(c.scrollR);
            const auto line = [&](const std::string& k, const std::string& v, u32 col = kInk) {
                const float vw = font.width(v, 0.95f);
                text(rx + 8.0f, y + 2.0f, w - vw - 18.0f, kInk, k);
                textR(rx + w - 4.0f, y + 2.0f, col, v);
                y += 17.0f;
            };
            static const char* const kTrouble[6] = {"t_no_ammo", "t_wrong_ammo", "t_wrong_weapon", "t_no_shield", "t_not_wearable", "t_no_spheres"};
            for (const calc::Trouble t : r.troubles) text(rx + 8.0f, y + 2.0f, w - 12.0f, kBad, "! " + C(kTrouble[static_cast<usize>(t)])), y += 17.0f;
            if (head(rx, y, w, kBResult, C("b_result"), {})) {
                if (!onlyCrit) line(tr("set.damage"), num(r.min) + " - " + num(r.max));
                if (r.crit > 0) line(C("crit_damage"), num(r.critMin) + " - " + num(r.critMax));
                if (r.strikes > 1) line(C("strikes"), std::to_string(r.strikes));
                line(C("hit"), pct(r.hit));
                if (r.crit > 0) line(C("crit"), pct(r.crit));
                if (r.twice > 0) line(C("twice"), pct(r.twice));
                line(C("per_use"), dec(r.perUse));
                if (r.castMs > 0) line(C("cast"), dec(r.castMs / 1000.0, 2) + " " + C("sec"));
                line(C("per_sec"), r.useMs > 0 ? dec(1000.0 / r.useMs, 2) : "-");
                line(tr("ref.element") + ": " + eleName(r.element) + " > " + eleName(r.mob.ele) + " " + std::to_string(r.mob.eleLv), std::to_string(r.elementRate) + "%",
                     r.elementRate > 100 ? kGood : r.elementRate < 100 ? kBad : kInk);
                line(C("cards"), pct(r.cardRate / 10.0), r.cardRate > 1000 ? kGood : r.cardRate < 1000 ? kBad : kInk);
                y += 4.0f;
            }
            if (head(rx, y, w, kBSheet, tr("win.stats"), {})) {
                const calc::Stats& s = r.stats;
                const auto two = [&](const std::string& a, const std::string& av, const std::string& d, const std::string& dv) {
                    const float half = (w - 8.0f) * 0.5f;
                    text(rx + 8.0f, y + 2.0f, 46.0f, kDim, a), text(rx + 56.0f, y + 2.0f, half - 52.0f, kInk, av);
                    text(rx + 8.0f + half, y + 2.0f, 46.0f, kDim, d), text(rx + 56.0f + half, y + 2.0f, half - 52.0f, kInk, dv);
                    y += 17.0f;
                };
                two("HP", num(s.maxHp), "SP", num(s.maxSp));
                two("ATK", std::to_string(s.atk) + " + " + std::to_string(s.atkRefine), "MATK", std::to_string(s.matkMin) + " - " + std::to_string(s.matkMax));
                two("DEF", std::to_string(s.def) + " + " + std::to_string(s.def2), "MDEF", std::to_string(s.mdef) + " + " + std::to_string(s.mdef2));
                two("HIT", std::to_string(s.hit), "FLEE", std::to_string(s.flee) + " + " + std::to_string(s.flee2 / 10));
                two("CRIT", dec(s.cri / 10.0), "ASPD", dec(s.aspd()));
                y += 4.0f;
            }
            if (!c.parts.empty() && head(rx, y, w, kBParts, C("b_parts"), {})) {
                for (const CalcUi::Part& p : c.parts) {
                    const calc::Worn& e = b.worn[static_cast<usize>(p.place)];
                    if (!e.id) continue;
                    const std::string v = p.pct > -0.05 && p.pct < 0.05 ? "0%" : gainText(p.pct);
                    const u32 id = p.slot < 0 ? e.id : e.cards[static_cast<usize>(p.slot)];
                    const float ix = rx + (p.slot < 0 ? 6.0f : 22.0f), vw = font.width(v, 0.95f);
                    if (const ui::UiImage* icon = itemIcon(app, id); icon && icon->valid()) ui::imageScaled(sb, *icon, ix, y, 16.0f, 16.0f);
                    info(rx, y, w, 18.0f, id, p.slot < 0 ? &e : nullptr);
                    text(ix + 20.0f, y + 2.0f, rx + w - vw - 14.0f - ix - 20.0f, kInk, p.slot < 0 ? wornName(e) : itemName(id));
                    textR(rx + w - 4.0f, y + 2.0f, p.pct >= 0.05 ? kGood : p.pct <= -0.05 ? kBad : kDim, v);
                    y += 18.0f;
                }
                y += 4.0f;
            }
            if (!r.ignored.empty() && head(rx, y, w, kBLeft, C("b_left"), std::to_string(r.ignored.size()))) {
                for (const calc::Ignored& g : r.ignored) info(rx, y, w, 16.0f, static_cast<u32>(g.item)), text(rx + 8.0f, y + 2.0f, w - 14.0f, kDim, itemName(g.item) + ": " + g.what, 0.85f), y += 16.0f;
                y += 4.0f;
            }
            end = y + static_cast<float>(c.scrollR) - ry + 6.0f;
        }
        bar(rx + rightW - 9.0f, ry, rh, end, c.scrollR);
        return;
    }

    // ---- a list to pick from
    const float fieldW = rightW - 24.0f;
    if (uin.mousePressed && uin.hit(rx, ry, rightW, rh)) refSearchFocused_ = uin.hit(rx, ry, fieldW, 22.0f);
    refSearch_.maxLen = 30;
    refSearch_.draw(sb, font, rx, ry, fieldW, 22.0f, refSearchFocused_, time_, refSearchFocused_ ? std::string() : c.pick == Pick::Builds ? C("build_name") : tr("ref.search"));
    if (ui::glyphButton(sb, font, uin, rx + rightW - 18.0f, ry + 3.0f, 15.0f, "x")) { c.pick = Pick::None; refSearchFocused_ = false; return; }
    float ly = ry + 26.0f;

    if (c.pick == Pick::Builds) {
        if (!c.savedRead) c.saved = readBuilds(), c.savedRead = true;
        std::string name = refSearch_.value;
        while (!name.empty() && name.back() == ' ') name.pop_back();
        if (ui::button(sb, font, uin, rx, ly, rightW, 20.0f, name.empty() ? C("build_name") : tr("common.save") + ": " + name, 0.95f, !name.empty())) {
            const auto at = std::find_if(c.saved.begin(), c.saved.end(), [&](const auto& s) { return s.first == name; });
            if (at != c.saved.end()) at->second = c.key;
            else c.saved.push_back({name, c.key});
            c.note = writeBuilds(c.saved) ? C("saved") + ": " + name : C("save_failed");
        }
        ly += 26.0f;
        const float room = ry + rh - ly;
        {
            if (uin.hit(rx, ly, rightW, room) && uin.wheel != 0.0f) c.pickScroll -= static_cast<int>(uin.wheel * 54.0f);
            c.pickScroll = std::max(0, c.pickScroll);
            ui::ClipBody clip(sb, uin, rx, ly, rightW, room);
            float y = ly - static_cast<float>(c.pickScroll);
            for (usize i = 0; i < c.saved.size(); ++i, y += kRow) {
                const float w = rightW - 90.0f;
                if (field(rx, y, w, c.saved[i].first, false) && calc::load(c.saved[i].second, b)) c.note = C("loaded") + ": " + c.saved[i].first;
                if (ui::button(sb, font, uin, rx + w + 5.0f, y, 72.0f, 18.0f, tr("common.delete"), 0.85f)) {
                    c.saved.erase(c.saved.begin() + static_cast<std::ptrdiff_t>(i));
                    if (!writeBuilds(c.saved)) c.note = C("save_failed");
                    break;
                }
            }
            if (c.saved.empty()) text(rx + 4.0f, ly + 4.0f, rightW - 10.0f, kDim, C("no_builds"));
        }
        bar(rx + rightW - 9.0f, ly, room, static_cast<float>(c.saved.size()) * kRow, c.pickScroll);
        return;
    }

    // what the list holds
    const bool gains = c.pick == Pick::Item || c.pick == Pick::Card || c.pick == Pick::Skill;
    const std::string rowsKey = std::to_string(static_cast<int>(c.pick)) + "/" + std::to_string(c.pickPlace) + "/" + std::to_string(c.pickSlot) + "/" + std::to_string(b.job) + "/" +
                                std::to_string(b.male) + "/" + std::to_string(b.level) + "/" +
                                (c.pick == Pick::Card ? std::to_string(b.worn[static_cast<usize>(c.pickPlace)].id) : std::string()) + "/" + tr("ref.title");
    if (rowsKey != c.rowsFor) {
        c.rowsFor = rowsKey, c.shownFor.clear(), c.gainAt = 0;
        c.rows.clear();
        const auto add = [&](u32 id, const std::string& label, const std::string& more, bool dim = false) {
            c.rows.push_back({id, label, foldCase(label + "\n" + more + "\n" + std::to_string(id)), 0.0, false, dim});
        };
        const auto enName = [](u32 id) -> std::string {  // the server's own name: found whatever the client's language is
            static std::size_t n = 0;
            static const ref::Item* const t = ref::items(n);
            const ref::Item* it = std::lower_bound(t, t + n, id, [](const ref::Item& m, u32 v) { return m.id < v; });
            return it != t + n && it->id == id ? std::string(it->name) : std::string();
        };
        std::size_t n = 0;
        switch (c.pick) {
            case Pick::Job:
                for (const int j : kJobs)
                    if (calc::job(j)) add(static_cast<u32>(j), net::jobName(static_cast<u16>(j)), {});
                break;
            case Pick::Item: {
                const calc::ItemRow* const t = calc::itemRows(n);
                for (std::size_t i = 0; i < n; ++i)
                    if (calc::fits(b, t[i], c.pickPlace) && calc::canWear(b, t[i]))
                        add(t[i].id, itemName(t[i].id) + (t[i].slots ? " [" + std::to_string(t[i].slots) + "]" : ""), enName(t[i].id), !t[i].found);
                break;
            }
            case Pick::Card: {
                const calc::Worn& e = b.worn[static_cast<usize>(c.pickPlace)];
                const calc::ItemRow* const into = calc::item(e.id);
                const calc::ItemRow* const t = calc::itemRows(n);
                if (into)
                    for (std::size_t i = 0; i < n; ++i)
                        if (calc::offered(b, t[i], *into, c.pickPlace, c.pickSlot)) add(t[i].id, itemName(t[i].id), enName(t[i].id), !t[i].found);
                break;
            }
            case Pick::Monster: {
                const ref::Mob* const t = ref::mobs(n);
                for (std::size_t i = 0; i < n; ++i)
                    if (calc::mobOf(static_cast<int>(t[i].id)).id) add(t[i].id, "Lv." + std::to_string(t[i].lv) + "  " + t[i].name, {}, t[i].spawnN == 0);
                std::stable_sort(c.rows.begin(), c.rows.end(), [](const CalcUi::Row& p, const CalcUi::Row& q) {  // those of the world, by level
                    return std::make_pair(p.dim, std::atoi(p.label.c_str() + 3)) < std::make_pair(q.dim, std::atoi(q.label.c_str() + 3));
                });
                break;
            }
            case Pick::Skill:
                add(0, C("normal"), {});
                for (const u16 id : calc::jobHits(b.job)) add(id, skillName(id), calc::skill(id) ? calc::skill(id)->title : "");
                break;
            case Pick::Recipe: {
                const auto list = calc::recipes(static_cast<calc::CraftKind>(c.pickPlace), b.job);
                for (usize i = 0; i < list.size(); ++i) {  // the id here is the recipe's number: an item may have two
                    add(static_cast<u32>(i), itemName(list[i]->item) + (list[i]->kind > 10 && list[i]->kind <= 20 ? "  Lv." + std::to_string(list[i]->kind - 10) : std::string()), enName(list[i]->item));
                }
                break;
            }
            default: break;
        }
        if (c.pick == Pick::Item || c.pick == Pick::Card)
            std::stable_sort(c.rows.begin(), c.rows.end(), [](const CalcUi::Row& p, const CalcUi::Row& q) { return p.low < q.low; });
    }
    // what each of them gives to the damage, a few milliseconds of a frame
    const auto with = [&](u32 id) {
        calc::Build t = b;
        if (c.pick == Pick::Skill) {
            t.skill = static_cast<int>(id);
            if (const calc::SkillRow* s = calc::skill(t.skill)) t.skillLv = s->max;
        } else if (c.pick == Pick::Item) {
            const calc::ItemRow* it = calc::item(id);
            calcPut(t, c.pickPlace, *it);
        } else {
            calc::Worn& e = t.worn[static_cast<usize>(c.pickPlace)];
            e.cards[static_cast<usize>(c.pickSlot)] = id, e.forgeEle = e.stars = 0;
        }
        return t;
    };
    if (gains) {
        const auto t0 = std::chrono::steady_clock::now();
        for (; c.gainAt < c.rows.size(); ++c.gainAt) {
            CalcUi::Row& row = c.rows[c.gainAt];
            const double d = calc::compute(with(row.id)).dps;
            row.gain = c.pick == Pick::Skill ? d : r.dps > 0 ? (d / r.dps - 1.0) * 100.0 : d > 0 ? 100.0 : 0.0;
            row.known = true;
            if (std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(4)) { ++c.gainAt; break; }
        }
        const bool done = c.gainAt >= c.rows.size();
        if (ui::button(sb, font, uin, rx, ly, rightW, 20.0f,
                       c.best ? done ? C("by_name") : C("counting") + " " + std::to_string(c.gainAt * 100 / std::max<usize>(1, c.rows.size())) + "%" : C("by_damage"), 0.9f))
            c.best = !c.best, c.shownFor.clear(), c.pickScroll = 0;
        ly += 24.0f;
        if (done && c.shownFor.find("\x01" "done") == std::string::npos) c.shownFor.clear();
    }
    const std::string shownKey = refSearch_.value + (c.best ? "\x01" "best" : "") + (!gains || c.gainAt >= c.rows.size() ? "\x01" "done" : "");
    if (shownKey != c.shownFor || c.shown.size() > c.rows.size() + 1) {
        if (c.shownFor.substr(0, c.shownFor.find('\x01')) != refSearch_.value) c.pickScroll = 0;
        c.shownFor = shownKey;
        const std::string q = foldCase(refSearch_.value), q2 = foldCase(latinKeys(refSearch_.value));
        c.shown.clear();
        for (usize i = 0; i < c.rows.size(); ++i)
            if (q.empty() || c.rows[i].low.find(q) != std::string::npos || (!q2.empty() && c.rows[i].low.find(q2) != std::string::npos)) c.shown.push_back(static_cast<u32>(i));
        if (gains && c.best && c.gainAt >= c.rows.size())
            std::stable_sort(c.shown.begin(), c.shown.end(), [&](u32 p, u32 q3) { return c.rows[p].gain > c.rows[q3].gain; });
        if (c.pick == Pick::Item || c.pick == Pick::Card) {  // what no player can get goes last, under a line of its own (S. 2027-01-01)
            const auto last = std::stable_partition(c.shown.begin(), c.shown.end(), [&](u32 p) { return !c.rows[p].dim; });
            if (last != c.shown.end()) c.shown.insert(last, CalcUi::kHeading);
        }
    }
    const float room = ry + rh - ly;
    ui::panel(sb, rx, ly, rightW, room, ui::rgba(0, 0, 0, 18));
    if (uin.hit(rx, ly, rightW, room) && uin.wheel != 0.0f) c.pickScroll -= static_cast<int>(uin.wheel * 60.0f);
    c.pickScroll = std::clamp(c.pickScroll, 0, std::max(0, static_cast<int>(static_cast<float>(c.shown.size()) * kRow - room)));
    i64 chosen = -1;
    {
        ui::ClipBody clip(sb, uin, rx, ly, rightW, room);
        for (usize i = static_cast<usize>(static_cast<float>(c.pickScroll) / kRow); i < c.shown.size(); ++i) {
            const float y = ly + static_cast<float>(i) * kRow - static_cast<float>(c.pickScroll);
            if (y > ly + room) break;
            if (c.shown[i] == CalcUi::kHeading) {
                ui::panel(sb, rx, y, rightW - 10.0f, kRow, ui::rgba(0, 0, 0, 25));
                text(rx + 5.0f, y + 3.0f, rightW - 20.0f, kHead, C("no_source"));
                continue;
            }
            const CalcUi::Row& row = c.rows[c.shown[i]];
            const bool hov = uin.hit(rx, y, rightW - 10.0f, kRow);
            if (hov) ui::panel(sb, rx, y, rightW - 10.0f, kRow, ui::color::kWinSelect);
            float tx = rx + 5.0f;
            const ui::UiImage* icon = nullptr;
            if (c.pick == Pick::Item || c.pick == Pick::Card || c.pick == Pick::Recipe) {
                const u32 item = c.pick == Pick::Recipe ? calc::recipes(static_cast<calc::CraftKind>(c.pickPlace), b.job)[row.id]->item : row.id;
                icon = itemIcon(app, item);
                info(rx, y, rightW - 10.0f, kRow, item);
            }
            else if (c.pick == Pick::Skill)
                if (const calc::SkillRow* s = calc::skill(static_cast<int>(row.id))) icon = skillIcon(app, s->name);
            if (c.pick != Pick::Job && c.pick != Pick::Monster) {
                if (icon && icon->valid()) ui::imageScaled(sb, *icon, tx - 2.0f, y + 1.0f, 18.0f, 18.0f);
                tx += 20.0f;
            }
            float right = rx + rightW - 14.0f;
            if (gains && row.known) {
                const bool none = c.pick != Pick::Skill && row.gain > -0.05 && row.gain < 0.05;
                const std::string v = c.pick == Pick::Skill ? num(static_cast<i64>(row.gain + 0.5)) : none ? "0%" : gainText(row.gain);
                textR(right, y + 3.0f, c.pick == Pick::Skill ? kInk : none ? kDim : row.gain > 0 ? kGood : kBad, v, 0.9f);
                right -= font.width(v, 0.9f) + 8.0f;
            }
            text(tx, y + 3.0f, right - tx, row.dim ? kDim : kInk, row.label);
            if (hov && uin.mousePressed) chosen = row.id;
        }
        if (c.shown.empty()) text(rx + 6.0f, ly + 6.0f, rightW - 12.0f, kDim, tr("ref.nothing_found"));
    }
    bar(rx + rightW - 9.0f, ly, room, static_cast<float>(c.shown.size()) * kRow, c.pickScroll);
    if (chosen < 0) return;
    ui::markButtonClicked();
    const u32 id = static_cast<u32>(chosen);
    bool close = true;
    switch (c.pick) {
        case Pick::Job: {
            b.job = static_cast<int>(id);
            b.jobLevel = calc::maxJobLevel(b.job);
            calc::dropForeign(b);
            const std::vector<u16> can = calc::jobHits(b.job);
            if (std::find(can.begin(), can.end(), static_cast<u16>(b.skill)) == can.end()) b.skill = 0;
            break;
        }
        case Pick::Item: case Pick::Card: b = with(id), close = false; break;  // the next one can be tried at once
        case Pick::Skill: b = with(id); break;
        case Pick::Monster: b.mob = static_cast<int>(id); break;
        case Pick::Recipe: c.recipe[c.pickPlace] = calc::recipes(static_cast<calc::CraftKind>(c.pickPlace), b.job)[id]; break;
        default: break;
    }
    if (close) c.pick = Pick::None, refSearchFocused_ = false;
}

void GameScene::renderCalculator(Application& app, const RenderFrame& rf, float x0, float y0, float w0, float h0) {
    calcBody(app, rf, x0, y0, w0, h0);
    // over both columns: the open list of values, or the skill under the pointer
    SpriteBatch& sb = rf.sb;
    const CalcUi& c = *calc_;
    if (c.list.id) {
        float x, y, w, h;
        c.listRect(x0, y0, w0, h0, x, y, w, h);
        ui::frame(sb, x, y, w, h);
        for (int v = c.list.lo; v <= c.list.hi; ++v) {
            const float cx = x + 3.0f + static_cast<float>((v - c.list.lo) % c.listCols()) * c.cellW, cy = y + 3.0f + static_cast<float>((v - c.list.lo) / c.listCols()) * CalcUi::kCellH;
            const bool hov = rf.uin.hit(cx, cy, c.cellW, CalcUi::kCellH);
            if (hov || v == c.list.now) ui::panel(sb, cx, cy, c.cellW, CalcUi::kCellH, hov ? ui::color::kWinSelect : ui::color::kWinTitle);
            const std::string s = c.names.empty() ? std::to_string(v) : c.names[static_cast<usize>(v)];
            rf.font.draw(sb, c.names.empty() ? cx + (c.cellW - rf.font.width(s, 0.95f)) * 0.5f : cx + 4.0f, cy + 5.0f, 0.95f, kInk, s);
        }
    } else if (!c.tip.empty()) {
        float w = 0.0f;
        for (const auto& line : c.tip) w = std::max(w, rf.font.width(line.first, 0.9f));
        const float h = 14.0f * static_cast<float>(c.tip.size()) + 8.0f;
        const float x = std::min(static_cast<float>(rf.uin.mouseX) + 16.0f, x0 + w0 - w - 12.0f), y = std::min(static_cast<float>(rf.uin.mouseY) + 14.0f, y0 + h0 - h);
        ui::frame(sb, x, y, w + 12.0f, h);
        for (usize i = 0; i < c.tip.size(); ++i) rf.font.draw(sb, x + 6.0f, y + 5.0f + 14.0f * static_cast<float>(i), 0.9f, c.tip[i].second, c.tip[i].first);
    }
}

// Puts a thing into its place: what stood in the places it takes goes away; the refine level and the cards that fit stay.
void GameScene::calcPut(calc::Build& b, int place, const calc::ItemRow& it) {
    const int at = calc::placeFor(it, place);
    const calc::Worn old = b.worn[static_cast<usize>(at)];
    calc::Worn w;
    w.id = it.id;
    w.refine = it.refineable ? old.refine : static_cast<u8>(0);
    for (usize s = 0; s < 4; ++s)
        if (const calc::ItemRow* card = calc::item(old.cards[s]); card && calc::offered(b, *card, it, at, static_cast<int>(s))) w.cards[s] = card->id;
    const auto spots = [&](const calc::ItemRow& q, int p) {  // the places a worn thing takes
        if (q.type == 4) return (q.loc & 0x22) == 0x22 ? 0x22 : calc::placeMask(p);
        return q.loc & 0x301 ? static_cast<int>(q.loc) : calc::placeMask(p);
    };
    const int mine = spots(it, at);
    for (int p = 0; p < calc::kPlaces; ++p)
        if (const calc::ItemRow* q = calc::item(b.worn[static_cast<usize>(p)].id); q && p != at && spots(*q, p) & mine) b.worn[static_cast<usize>(p)] = calc::Worn{};
    b.worn[static_cast<usize>(at)] = w;
}

}  // namespace uaro
