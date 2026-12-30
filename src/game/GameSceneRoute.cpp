// "Lead me there" (S. 30.12, from uaRO-HD): the way to an NPC, a location or a monster over the portals, a line on the
// minimap and tracks on the ground to the next stop; and the novice's card "What next?" that uses it.
#include "app/Application.hpp"
#include "core/Lang.hpp"
#include "game/GameScene.hpp"
#include "net/JobNames.hpp"
#include "resource/EmbeddedReference.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace uaro {

namespace {
const u32 kSaid = ui::rgba(170, 255, 150, 255);  // the colour of the client's own chat lines
const u32 kGoldText = ui::rgba(255, 225, 60, 255);
const u32 kLight = ui::rgba(230, 232, 238, 255);
const u32 kLinkText = ui::rgba(130, 200, 255, 255);
constexpr int kArrived = 3;  // cells from the goal

std::string put(std::string f, const std::string& v) {  // the next "{}" -> v
    const auto at = f.find("{}");
    return at == std::string::npos ? f + " " + v : f.replace(at, 2, v);
}
const ref::Npc* npc_at(std::string_view map, int x, int y) {
    std::size_t n = 0;
    const ref::Npc* e = ref::npcs(n);
    for (std::size_t i = 0; i < n; ++i)
        if (map == e[i].map && e[i].x == x && e[i].y == y) return &e[i];
    return nullptr;
}
// The text in lines no wider than `room`: at the spaces, or anywhere for a language that has none.
std::vector<std::string> wrapped(const Font& font, const std::string& text, float scale, float room) {
    std::vector<std::string> out;
    std::string cur;
    std::size_t space = std::string::npos;
    for (std::size_t i = 0; i < text.size();) {
        std::size_t n = 1;
        while (i + n < text.size() && (static_cast<unsigned char>(text[i + n]) & 0xC0) == 0x80) ++n;
        const std::string ch = text.substr(i, n);
        i += n;
        if (!cur.empty() && font.width(cur + ch, scale) > room) {
            if (space != std::string::npos && space > 0) {
                const std::string rest = cur.substr(space + 1);
                out.push_back(cur.substr(0, space));
                cur = rest;
            } else {
                out.push_back(cur);
                cur.clear();
            }
            space = std::string::npos;
        }
        if (ch == " ") space = cur.size();
        cur += ch;
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}
}  // namespace

void GameScene::routeStart(const std::string& name, std::vector<RouteGoal> goals) {
    routeStop();
    if (goals.empty()) return;
    routeName_ = name;
    routeGoals_ = std::move(goals);
}

void GameScene::routeStop() {
    routeGoals_.clear();
    routePlan_ = {};
    routeMap_.clear();
    routePath_.clear();
    routeNoneSince_ = -1.0;
}

void GameScene::routeToMap(const std::string& map) { routeStart(map, {RouteGoal{map, 0, 0, false, 0}}); }

void GameScene::routeToNpc(const char* map, int x, int y) {
    const ref::Npc* n = npc_at(map, x, y);
    routeStart(n ? n->name : map, {RouteGoal{map, static_cast<u16>(x), static_cast<u16>(y), true, n ? n->part : u8{0}}});
}

void GameScene::routeToMobs(const std::string& name, const std::vector<u32>& ids) {
    std::vector<RouteGoal> goals;
    std::size_t n = 0;
    const ref::Mob* m = ref::mobs(n);
    for (std::size_t i = 0; i < n; ++i)
        if (std::find(ids.begin(), ids.end(), m[i].id) != ids.end())
            for (int k = 0; k < m[i].spawnN; ++k) {
                const char* map = ref::spawns()[m[i].spawn0 + k].map;
                if (std::strncmp(map, "new_zone", 8) != 0) goals.push_back({map, 0, 0, false, 0});  // no way back in there
            }
    if (goals.empty()) {
        chatLog_.push_back({put(tr("route.none"), name), kSaid});
        return;
    }
    routeStart(name, std::move(goals));
}

// The way anew: from the cell he stands on, over all the maps, and the field that leads him to the next stop.
void GameScene::routeReplan(u16 px, u16 py) {
    const Gat& gat = *renderer_.data().gat;
    const int gw = static_cast<int>(gat.width()), gh = static_cast<int>(gat.height());
    const auto walk = [this](int x, int y) { return cellWalkable(static_cast<u16>(x), static_cast<u16>(y)); };
    WalkField from;
    from.build(gw, gh, walk, px, py);
    const auto stop = [&](int x, int y, bool portal, u16& ox, u16& oy) {
        if (portal && x < gw && y < gh && walk(x, y)) {  // a portal one can stand on: that cell, not one over the wall
            ox = static_cast<u16>(x), oy = static_cast<u16>(y);
            return from.dist[static_cast<usize>(y) * static_cast<usize>(gw) + static_cast<usize>(x)] >= 0;
        }
        return from.near_cell(x, y, portal ? 2 : 5, ox, oy);
    };
    const RouteReach reach = [&](int x, int y, bool portal) -> int {
        u16 ox = 0, oy = 0;
        if (!stop(x, y, portal, ox, oy)) return -1;
        return from.dist[static_cast<usize>(oy) * static_cast<usize>(gw) + ox];
    };
    routePlan_ = plan_route(mapBase_, reach, routeGoals_);
    routeMap_ = mapBase_;
    routePath_.clear();
    routeField_ = {};
    if (!routePlan_.found) return;
    const RouteGoal& goal = routeGoals_[routePlan_.goal];
    const ref::Warp* next = routePlan_.steps.empty() ? nullptr : routePlan_.steps.front();
    if (!next && !goal.cell) return;  // the location itself: we are there
    u16 tx = 0, ty = 0;
    if (stop(next ? next->x : goal.x, next ? next->y : goal.y, next && !next->talk, tx, ty)) routeField_.build(gw, gh, walk, tx, ty);
}

void GameScene::routeTick() {
    if (routeGoals_.empty() || !renderer_.ready() || !renderer_.data().gat) return;
    u16 px = 0, py = 0;
    if (!worldToCell(playerPos_, px, py)) return;
    const int moved = std::max(std::abs(px - routeCx_), std::abs(py - routeCy_));
    const bool elsewhere = routeMap_ != mapBase_ || moved > 12;  // another map, a portal within the map, a Fly Wing
    if (!elsewhere && moved == 0 && routePlan_.found) return;
    if (!elsewhere && !routePlan_.found && time_ < routeRetryAt_) return;
    routeCx_ = px, routeCy_ = py;
    if (elsewhere || !routePlan_.found) {
        routeReplan(px, py);
        routeRetryAt_ = time_ + 0.5;
        if (!routePlan_.found) {  // right after a warp the place may be the old map's still: a few tries first
            if (routeNoneSince_ < 0.0) routeNoneSince_ = time_;
            if (time_ - routeNoneSince_ > 2.0) {
                chatLog_.push_back({put(tr("route.none"), routeName_), kSaid});
                routeStop();
            }
            return;
        }
        routeNoneSince_ = -1.0;
    }
    const RouteGoal& goal = routeGoals_[routePlan_.goal];
    if (!routeField_.dist.empty() && !routeField_.near_cell(px, py, 0, px, py)) {  // off the way (carried over a wall): anew
        routePath_.clear();
        routePlan_.found = false;
        return;
    }
    routeField_.way(px, py, routePath_);
    if (routePlan_.steps.empty() && (!goal.cell || static_cast<int>(routePath_.size()) <= kArrived)) {
        chatLog_.push_back({put(tr("route.done"), goal.cell ? routeName_ : routeName_ == goal.map ? goal.map : routeName_ + " (" + goal.map + ")"),
                            kSaid});
        routeStop();
    }
}

// On the minimap (its corner, its size): the way to the next stop, a square on the stop.
void GameScene::drawRouteOnMinimap(SpriteBatch& sb, float x, float y, float size) {
    if (routeGoals_.empty() || routeMap_ != mapBase_ || routePath_.empty()) return;
    const Gat& gat = *renderer_.data().gat;
    const auto dot = [&](const std::pair<u16, u16>& c, float r, u32 col) {
        const float cx = x + (static_cast<float>(c.first) + 0.5f) / static_cast<float>(gat.width()) * size;
        const float cy = y + (1.0f - (static_cast<float>(c.second) + 0.5f) / static_cast<float>(gat.height())) * size;
        sb.draw(cx - r, cy - r, r * 2.0f, r * 2.0f, col);
    };
    const usize step = std::max<usize>(1, gat.width() / 200);  // a dot a pixel or so
    for (usize i = 0; i < routePath_.size(); i += step) dot(routePath_[i], 1.6f, ui::rgba(0, 0, 0, 150));
    for (usize i = 0; i < routePath_.size(); i += step) dot(routePath_[i], 0.9f, kGoldText);
    dot(routePath_.back(), 4.0f, ui::rgba(0, 0, 0, 220));
    dot(routePath_.back(), 3.0f, kGoldText);
}

// Under the minimap (and its clock): where to, the next step, how many maps are left; the cross ends it.
void GameScene::drawRoutePlaque(Application& app) {
    if (routeGoals_.empty() || routeMap_.empty() || !routePlan_.found) return;
    SpriteBatch& sb = app.sprites();
    Font& font = app.font();
    const float w = 186.0f;
    const float x = static_cast<float>(app.render().width()) / app.uiScale() - w - 9.0f;
    const float y = mmDrawn_ ? mmY_ + mmSize_ + clockH_ + 5.0f : 12.0f;
    std::string next;
    if (routePlan_.steps.empty()) {
        next = put(tr("route.here"), std::to_string(routePath_.size()));
    } else {
        const ref::Warp& s = *routePlan_.steps.front();
        const ref::Npc* n = s.talk ? npc_at(s.map, s.x, s.y) : nullptr;
        next = s.talk ? "NPC " + std::string(n ? n->name : "") + " > " + s.to : put(tr("route.portal"), s.to);
        if (routePlan_.steps.size() > 1) next += "  (+" + std::to_string(routePlan_.steps.size() - 1) + ")";
    }
    const std::vector<std::string> head = wrapped(font, routeName_, 0.95f, w - 32.0f), body = wrapped(font, next, 0.9f, w - 14.0f);
    const float h = 8.0f + 15.0f * static_cast<float>(head.size() + body.size());
    ui::panel(sb, x, y, w, h, ui::rgba(0, 0, 0, 190));
    float ry = y + 4.0f;
    for (const std::string& l : head) font.draw(sb, x + 7.0f, ry, 0.95f, kGoldText, l), ry += 15.0f;
    for (const std::string& l : body) font.draw(sb, x + 7.0f, ry, 0.9f, kLight, l), ry += 15.0f;
    uiBlockRects_.push_back({x, y, w, h});
    if (mmDrawn_) clockH_ += h + 5.0f;  // the status icons and the MVP timers go below it
    if (ui::windowClose(sb, font, app.input(), x, y, w, 20.0f)) routeStop();
}

// "What next?" for a Novice: one step at a time up to the first job, each with the way there. The cross puts it away for
// good (Settings brings it back).
void GameScene::drawNoviceCard(Application& app) {
    const u16 cls = app.session().charClass;
    if (!app.noviceCard() || (cls != 0 && cls != 4023) || dead_ || menuOpen_ || dialogOpen_ || shopMode_ != ShopMode::None) return;
    if (jobLevel_ <= 0) return;  // the server has not told yet
    struct Row { std::string text; std::function<void()> go; };
    std::vector<Row> rows;  // go = a link
    const std::string lead = "> " + tr("route.lead");
    const auto npc = [&](const char* key, const char* map, int x, int y) {
        const ref::Npc* n = npc_at(map, x, y);
        rows.push_back({put(tr(key), n ? n->name : ""), nullptr});
        rows.push_back({lead, [this, map, x, y] { routeToNpc(map, x, y); }});
    };
    int basic = 0;
    for (const net::SkillInfo& s : skills_)
        if (s.id == 1) basic = s.level;
    const auto to_skills = [&] {
        rows.push_back({put(tr("novice.skill"), std::to_string(skillPoint_)), nullptr});
        rows.push_back({"> " + tr("win.skill"), [this] { skillsOpen_ = true; }});
    };
    u16 cx = 0, cy = 0;
    if (!worldToCell(playerPos_, cx, cy)) return;
    if (mapBase_ == "new_zone01" || (mapBase_ == "new_zone02" && cy < 50)) {
        npc("novice.recep", "new_zone02", 100, 29);
    } else if (mapBase_ == "new_zone02") {
        npc("novice.train", "new_zone02", 38, 182);
    } else if (mapBase_ == "new_zone03") {
        npc("novice.field", "new_zone03", 96, 174);
    } else if (mapBase_ == "new_zone04") {
        npc("novice.final", "new_zone04", 100, 29);
    } else if (skillPoint_ > 0 && basic < 9) {
        to_skills();
    } else if (jobLevel_ < 10) {
        rows.push_back({put(tr("novice.hunt"), std::to_string(jobLevel_)), nullptr});
        static const struct { u32 id; const char* name; } kEasy[] = {{1002, "Poring"}, {1007, "Fabre"}, {1063, "Lunatic"}};
        for (const auto& m : kEasy) rows.push_back({std::string("> ") + m.name, [this, &m] { routeToMobs(m.name, {m.id}); }});
    } else {
        rows.push_back({tr("novice.job"), nullptr});
        static const struct { u16 job; const char* map; int x, y; } kJobs[] = {  // npc/jobs/1-1, 1-1e: who takes one in
            {1, "izlude_in", 74, 172}, {2, "geffen_in", 164, 124}, {3, "payon_in02", 64, 71}, {4, "prt_church", 184, 41},
            {5, "alberta_in", 53, 43}, {6, "moc_prydb1", 39, 129}, {4046, "payon", 157, 141}, {24, "que_ng", 152, 167}, {25, "alberta", 30, 65}};
        for (const auto& j : kJobs) rows.push_back({"> " + net::jobName(j.job), [this, &j] { routeToNpc(j.map, j.x, j.y); }});
    }
    if (cstat_.statusPoint > 0) rows.push_back({"> " + put(tr("novice.points"), std::to_string(cstat_.statusPoint)), [this] { statusOpen_ = true; }});

    SpriteBatch& sb = app.sprites();
    Font& font = app.font();
    const InputState& in = app.input();
    constexpr float kRow = 16.0f, w = 260.0f;
    float h = 26.0f;
    std::vector<std::vector<std::string>> text;
    for (const Row& r : rows) {
        text.push_back(wrapped(font, r.text, 0.9f, w - 16.0f));
        h += kRow * static_cast<float>(text.back().size());
    }
    const float x = 8.0f;
    const float y = std::max(questBottom_ + 6.0f, static_cast<float>(lastViewH_) * 0.27f);
    ui::panel(sb, x, y, w, h, ui::rgba(0, 0, 0, 170));
    font.draw(sb, x + 8.0f, y + 4.0f, 1.0f, kGoldText, tr("novice.title"));
    float ry = y + 22.0f;
    const std::function<void()>* clicked = nullptr;
    for (usize i = 0; i < rows.size(); ++i) {
        const float rh = kRow * static_cast<float>(text[i].size());
        const bool over = rows[i].go && in.hit(x, ry, w, rh);
        for (const std::string& l : text[i]) {
            font.draw(sb, x + 8.0f, ry, 0.9f, !rows[i].go ? kLight : over ? kGoldText : kLinkText, l);
            ry += kRow;
        }
        if (over && in.mousePressed) clicked = &rows[i].go;
    }
    uiBlockRects_.push_back({x, y, w, h});
    if (ui::windowClose(sb, font, in, x, y, w, 20.0f)) app.setNoviceCard(false);
    else if (clicked) (*clicked)();
}

}  // namespace uaro
