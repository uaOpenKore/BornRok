#include "world/WarpLinks.hpp"

#include <algorithm>
#include <string>

#include "microtest.hpp"

using namespace uaro;

// The table comes from the server's warp scripts (tools/gen_warp_links.py): spot-check portals every
// version of the server has, and the neighbour list the seamless-warp prefetch walks.
TEST_CASE(warplinks_prontera_portals) {
    CHECK(warp_links_count() > 1000u);
    auto from = warp_links_from("prontera");
    CHECK(!from.empty());
    bool west = false;
    for (const WarpLink* l : from)
        if (std::string(l->to) == "prt_fild05" && l->x == 22 && l->y == 203) west = true;
    CHECK(west);
    auto nb = warp_neighbors("prontera");
    CHECK(std::find(nb.begin(), nb.end(), "prt_fild05") != nb.end());
    CHECK(std::find(nb.begin(), nb.end(), "prontera") == nb.end());     // itself left out
    CHECK(std::count(nb.begin(), nb.end(), std::string("prt_fild05")) == 1);  // each once
}

TEST_CASE(warplinks_unknown_map_is_empty) {
    CHECK(warp_links_from("no_such_map").empty());
    CHECK(warp_neighbors("").empty());
}

// Seamless warps (S. 2026-12-15: "пусть делает вид, что сам перебегает туда"): after a swap without a loading
// screen the char shows up a few cells behind the arrival cell -- toward the map edge it came in from -- and
// runs into it. warp_run_in_start picks that cell.
namespace {
bool open(u16, u16) { return true; }
}

TEST_CASE(warp_run_in_backs_toward_the_nearest_edge) {
    u16 sx = 0, sy = 0;
    CHECK(warp_run_in_start(100, 100, 95, 50, open, sx, sy));  // east edge
    CHECK_EQ(sx, 98u);
    CHECK_EQ(sy, 50u);
    CHECK(warp_run_in_start(100, 100, 50, 97, open, sx, sy));  // north edge: only 2 cells to the border
    CHECK_EQ(sx, 50u);
    CHECK_EQ(sy, 99u);
    CHECK(warp_run_in_start(100, 100, 1, 40, open, sx, sy));   // west edge: 1 cell
    CHECK_EQ(sx, 0u);
    CHECK_EQ(sy, 40u);
}

TEST_CASE(warp_run_in_none_inside_the_map_or_into_a_wall) {
    u16 sx = 0, sy = 0;
    CHECK(!warp_run_in_start(100, 100, 50, 50, open, sx, sy));  // far from every edge (an indoor portal)
    auto wallAt96 = [](u16 x, u16) { return x != 96; };
    CHECK(!warp_run_in_start(100, 100, 95, 50, wallAt96, sx, sy));  // wall right behind
    auto wallAt97 = [](u16 x, u16) { return x != 97; };
    CHECK(warp_run_in_start(100, 100, 95, 50, wallAt97, sx, sy));   // stops before the wall
    CHECK_EQ(sx, 96u);
    CHECK(!warp_run_in_start(100, 100, 120, 50, open, sx, sy));     // arrival off the map
}
