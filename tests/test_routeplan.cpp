#include "microtest.hpp"
#include "resource/EmbeddedReference.hpp"
#include "world/RoutePlan.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

using namespace uaro;

namespace {
int anywhere(int, int, bool) { return 50; }
void show(const char* what, const RoutePlan& p) {
    std::printf("  %s:%s", what, p.found ? "" : " none");
    for (const ref::Warp* w : p.steps) std::printf(" %s(%d,%d)%s>", w->map, w->x, w->y, w->talk ? "*" : "");
    std::printf("\n");
}
bool joined(const RoutePlan& p, const char* from) {
    std::string at = from;
    for (const ref::Warp* w : p.steps) {
        if (at != w->map) return false;
        at = w->to;
    }
    return true;
}
}  // namespace

TEST_CASE(route_the_same_map_needs_no_portal) {
    const RoutePlan p = plan_route("prontera", anywhere, {{"prontera", 150, 180, true, 1}});
    CHECK(p.found);
    CHECK(p.steps.empty());
}

TEST_CASE(route_to_the_room_not_to_the_house) {
    // geffen_in holds a dozen rooms: the way to the Mage guild is the door of that very room
    const RoutePlan p = plan_route("geffen", anywhere, {{"geffen_in", 164, 124, true, 1}});
    show("mage guild", p);
    CHECK(p.found);
    CHECK(p.steps.size() == 1);
    CHECK(!p.steps.empty() && p.steps[0]->x == 61 && p.steps[0]->y == 180);
}

TEST_CASE(route_over_many_maps_is_joined) {
    const RoutePlan p = plan_route("prontera", anywhere, {{"payon_in02", 64, 71, true, 1}});
    show("archer guild", p);
    CHECK(p.found);
    CHECK(joined(p, "prontera"));
    CHECK(!p.steps.empty() && std::strcmp(p.steps.back()->to, "payon_in02") == 0 && p.steps.back()->toPart == 1);
    for (const ref::Warp* w : p.steps) CHECK(!w->talk);  // not by the Monks' quest teleport
    const RoutePlan q = plan_route("new_zone01", anywhere, {{"prontera", 0, 0, false, 0}});
    CHECK(!q.found);  // only by the NPCs of the training ground, who ask first
    const RoutePlan t = plan_route("new_zone01", anywhere, {{"new_zone02", 100, 29, true, 4}});
    CHECK(t.found && t.steps.size() == 1);
    // the first job of each class, from the capital
    const struct { const char* map; int x, y; } jobs[] = {{"izlude_in", 74, 172}, {"geffen_in", 164, 124}, {"payon_in02", 64, 71},
        {"prt_church", 184, 41}, {"alberta_in", 53, 43}, {"moc_prydb1", 39, 129}, {"payon", 157, 141}, {"que_ng", 152, 167}, {"alberta", 30, 65}};
    std::size_t nn = 0;
    const ref::Npc* npc = ref::npcs(nn);
    for (const auto& j : jobs) {
        bool have = false;
        for (std::size_t i = 0; i < nn; ++i) {
            if (std::strcmp(npc[i].map, j.map) != 0 || npc[i].x != j.x || npc[i].y != j.y) continue;
            have = true;
            const RoutePlan r = plan_route("prontera", anywhere, {{j.map, npc[i].x, npc[i].y, true, npc[i].part}});
            show(npc[i].name, r);
            CHECK(r.found && joined(r, "prontera"));
        }
        CHECK(have);
    }
    const struct { const char* from; const char* to; } ways[] = {{"prontera", "alberta_in"}, {"prontera", "moc_prydb1"}, {"izlude", "geffen"},
        {"payon", "aldebaran"}, {"prontera", "yuno"}, {"yuno", "lighthalzen"}, {"prontera", "amatsu"}, {"prontera", "lou_dun03"},
        {"prontera", "gl_knt02"}, {"prontera", "umbala"}, {"prontera", "rachel"}, {"prontera", "ein_dun02"}, 
        {"prontera", "manuk"}, {"prontera", "splendide"}, {"prontera", "iz_dun04"}, {"prontera", "tur_dun04"}};
    for (const auto& w : ways) {
        const RoutePlan r = plan_route(w.from, anywhere, {{w.to, 0, 0, false, 0}});
        show(w.to, r);
        CHECK(r.found && joined(r, w.from));
    }
}

TEST_CASE(route_takes_the_nearest_of_several) {
    const RoutePlan p = plan_route("prontera", anywhere, {{"glast_01", 0, 0, false, 0}, {"prt_fild08", 0, 0, false, 0}});
    CHECK(p.found && p.goal == 1);
    CHECK(p.steps.size() == 1);
}

TEST_CASE(route_none_when_shut_in) {
    CHECK(!plan_route("prontera", [](int, int, bool) { return -1; }, {{"geffen", 0, 0, false, 0}}).found);
    CHECK(!plan_route("prontera", anywhere, {{"no_such_map", 0, 0, false, 0}}).found);
}

TEST_CASE(walk_field_goes_round_walls_and_cuts_no_corners) {
    //  . . .
    //  . # .
    //  # . .
    const char* rows[] = {"#..", ".#.", "..."};
    WalkField f;
    f.build(3, 3, [&](int x, int y) { return rows[y][x] == '.'; }, 0, 1);
    CHECK(f.dist[2 * 3 + 0] == 1);
    CHECK(f.dist[2 * 3 + 1] == 2);
    CHECK(f.dist[0 * 3 + 1] == 6);  // not over the corner between the walls
    u16 x = 0, y = 0;
    CHECK(f.near_cell(1, 1, 1, x, y));
    CHECK(!(x == 1 && y == 1));
    CHECK(!f.near_cell(9, 9, 2, x, y));
    std::vector<std::pair<u16, u16>> way;
    f.way(1, 0, way);
    CHECK(way.size() == 6);
    CHECK(!way.empty() && way.back().first == 0 && way.back().second == 1);
    f.way(0, 1, way);
    CHECK(way.empty());
}

TEST_CASE(reference_npcs_goods_and_map_sizes) {
    std::size_t nn = 0, ns = 0, ni = 0;
    const ref::Npc* npc = ref::npcs(nn);
    const ref::MapSize* ms = ref::mapSizes(ns);
    const ref::Item* it = ref::items(ni);
    int sellers = 0;
    bool quiver = false;
    for (std::size_t i = 0; i < nn; ++i) {
        if (!npc[i].sellN) continue;
        ++sellers;
        quiver = quiver || std::strcmp(npc[i].name, "Quiver Maker") == 0;  // a script's shop, a sprite given by its name
        for (int k = 0; k < npc[i].sellN; ++k) {
            const ref::Sale& g = ref::sales()[npc[i].sell0 + k];
            CHECK(g.price >= 0);
            CHECK(std::any_of(it, it + ni, [&](const ref::Item& x) { return x.id == g.item; }));
        }
        const ref::MapSize* m = std::lower_bound(ms, ms + ns, npc[i].map, [](const ref::MapSize& a, const char* v) { return std::strcmp(a.map, v) < 0; });
        CHECK((m != ms + ns && std::strcmp(m->map, npc[i].map) == 0 && npc[i].x < m->xs && npc[i].y < m->ys));
    }
    CHECK(sellers > 200);
    CHECK(quiver);
}

// The Reference's boxes: sorted, every one with contents we know, the likeliest first
TEST_CASE(reference_boxes) {
    namespace r = uaro::ref;
    std::size_t nBox = 0, nItem = 0;
    const r::Box* b = r::boxes(nBox);
    const r::Item* it = r::items(nItem);
    auto known = [&](std::uint32_t id) { return std::any_of(it, it + nItem, [&](const r::Item& i) { return i.id == id; }); };
    CHECK(nBox > 700);
    for (std::size_t i = 0; i < nBox; ++i) {
        CHECK(known(b[i].item) && b[i].n > 0);
        if (i) CHECK(b[i - 1].item < b[i].item);
        const r::Content* c = r::contents() + b[i].first;
        for (int k = 0; k < b[i].n; ++k) CHECK(c[k].pct > 0.0f && c[k].pct <= 100.0f && (!k || c[k].pct <= c[k - 1].pct));
        if (b[i].item != 616) continue;  // Old Card Album: one card of its list
        float sum = 0.0f;
        for (int k = 0; k < b[i].n; ++k) sum += c[k].pct;
        CHECK(b[i].found && sum > 99.9f && sum < 100.1f);
    }
}
