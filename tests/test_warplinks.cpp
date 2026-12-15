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
