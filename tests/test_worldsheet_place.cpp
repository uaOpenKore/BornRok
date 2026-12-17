// The embedded world sheet + the server's warps, placed as GameScene::placeNeighbors places them: a map whose sheet box
// is the site's 32 px marker stood ~1.8x too far from its neighbours and its warps were thrown out as aside (S. 16.12:
// «проблема с определением соседей у pay_gld ... с западной картой»).
#include <cmath>
#include <set>
#include <string>
#include <vector>

#include "microtest.hpp"
#include "resource/EmbeddedReference.hpp"
#include "world/WarpLinks.hpp"
#include "world/WorldPlace.hpp"

using namespace uaro;

namespace {
std::vector<worldplace::Map> placeRound(const std::string& cur, const std::vector<std::string>& around) {
    std::size_t n = 0;
    int sw = 0, sh = 0;
    const ref::WorldTile* tiles = ref::worldSheet(n, sw, sh);
    const auto mk = [&](const std::string& m) {
        worldplace::Map r;
        for (std::size_t i = 0; i < n; ++i)
            if (m == tiles[i].map) r.map = m, r.w = tiles[i].xs, r.h = tiles[i].ys, r.l = tiles[i].l, r.t = tiles[i].t,
                                   r.sw = tiles[i].w, r.sh = tiles[i].h;
        return r;
    };
    const worldplace::Map ours = mk(cur);
    std::vector<worldplace::Map> theirs;
    std::set<std::string> names{cur};
    for (const std::string& a : around) {  // the sheet's guess, as placeNeighbors makes it
        worldplace::Map m = mk(a);
        m.dx = ((m.l + m.sw * 0.5f) - (ours.l + ours.sw * 0.5f)) * (static_cast<float>(ours.w) / ours.sw);
        m.dz = -((m.t + m.sh * 0.5f) - (ours.t + ours.sh * 0.5f)) * (static_cast<float>(ours.h) / ours.sh);
        theirs.push_back(m);
        names.insert(a);
    }
    std::vector<worldplace::Link> links;
    for (const std::string& nm : names)
        for (const WarpLink* l : warp_links_from(nm))
            if (names.count(l->to) && nm != l->to) links.push_back({nm, l->x, l->y, l->to, l->tx, l->ty});
    worldplace::place(ours, theirs, links);
    return theirs;
}
}  // namespace

TEST_CASE(worldsheet_pay_gld_west_neighbour_by_its_warp) {
    const auto t = placeRound("pay_gld", {"moc_fild02", "payon"});
    CHECK_EQ(t[0].via, 2);                           // moc_fild02 by the warp, not the sheet
    CHECK(std::fabs(t[0].dx + 400.0f) < 1e-3f);      // (400 + 400) / 2: its east edge on our west edge
    CHECK(std::fabs(t[0].dz) < 40.0f);               // along the edge: the warp's cell beside its landing
    CHECK_EQ(t[1].via, 2);                           // Payon east, by its warp, as before
    CHECK(std::fabs(t[1].dx - 350.0f) < 1e-3f);
}

// S. 17.12 «из пайона пай_глд не подгружается»: from Payon, the guild field west (by its warp) is drawn with Payon's
// other neighbours around.
TEST_CASE(worldsheet_payon_draws_pay_gld_west) {
    const std::vector<std::string> around = {"pay_gld", "pay_arche", "pay_fild01", "pay_fild08", "pay_fild07",
                                             "pay_fild04", "pay_fild09"};
    const auto t = placeRound("payon", around);
    CHECK(t[0].keep);
    CHECK_EQ(t[0].via, 2);
    CHECK(std::fabs(t[0].dx + 350.0f) < 1e-3f);  // (300 + 400) / 2: its east edge on our west edge
}

// From pay_gld: its south neighbours (pay_fild01, moc_fild03, laid over its rim on the sheet) are placed too.
TEST_CASE(worldsheet_pay_gld_south_neighbours_kept) {
    const std::vector<std::string> around = {"moc_fild02", "payon", "pay_fild04", "pay_fild01", "moc_fild03"};
    const auto t = placeRound("pay_gld", around);
    CHECK(t[3].keep);
    CHECK(t[4].keep);
}

// S. 17.12 «проверь порталы с ве_филд05 на 03»: ve_fild03's portal is 42 cells off its south edge, ve_fild05's 69 off
// its north edge. From 03 the pair placed 05 by the warp; from 05 it was not taken (69 > kExitReach) and 03 stood by the
// sheet 18 cells aside. A pair of warps places the two maps the same from either side.
TEST_CASE(worldsheet_ve_fild05_03_same_from_both_sides) {
    const auto from03 = placeRound("ve_fild03", {"ve_fild05"});
    const auto from05 = placeRound("ve_fild05", {"ve_fild03"});
    CHECK_EQ(from03[0].via, 2);
    CHECK_EQ(from05[0].via, 2);
    CHECK(std::fabs(from03[0].dx + from05[0].dx) < 1e-3f);  // one offset, mirrored
    CHECK(std::fabs(from03[0].dz + from05[0].dz) < 1e-3f);
}
