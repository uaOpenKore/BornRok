#include "microtest.hpp"
#include "resource/ResNameTable.hpp"

#include <string>

using namespace uaro;

static std::vector<u8> bytesOf(const std::string& s) { return {s.begin(), s.end()}; }

TEST_CASE(resnametable_maps_clone_maps_by_rsw) {
    const std::string txt =
        "// comment\r\n"
        "y_airport.gnd#airport.gnd#\r\n"
        "y_airport.rsw#airport.rsw#\r\n"
        "Airplane_01.RSW#airplane.rsw#\r\n"   // case does not matter, like the classic client
        "job_ko.rsw#job_ko.rsw#\r\n"          // identity entry: nothing to alias
        "\xC0\xAF\\map\\y_airport.bmp#\xC0\xAF\\map\\airport.bmp#\r\n";  // not a map file: ignored
    auto m = parseResNameMaps(bytesOf(txt));
    CHECK_EQ(m.size(), static_cast<usize>(2));
    CHECK(m["y_airport"] == "airport");
    CHECK(m["airplane_01"] == "airplane");
    CHECK(m.count("job_ko") == 0);
}

TEST_CASE(resnametable_own_files_win_over_the_table) {
    std::unordered_map<std::string, std::string> m{{"lhz_airport", "airport"}, {"airplane_01", "airplane"}};
    // The pack ships lhz_airport.rsw itself: keep it. airplane_01 has no files: take the clone.
    CHECK(resolveMapFileBase(m, "lhz_airport", /*ownRswExists=*/true) == "lhz_airport");
    CHECK(resolveMapFileBase(m, "airplane_01", /*ownRswExists=*/false) == "airplane");
    CHECK(resolveMapFileBase(m, "Airplane_01", /*ownRswExists=*/false) == "airplane");
    // Not in the table and no files: the name stays (the loader reports the missing .rsw).
    CHECK(resolveMapFileBase(m, "prontera", /*ownRswExists=*/false) == "prontera");
}
