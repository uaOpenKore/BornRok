// Unit tests for ItemDb::parseTable — the pure parser behind the shop's item names
// and icon resnames (idnum2itemdisplaynametable.txt / idnum2itemresnametable.txt).
#include "microtest.hpp"
#include "resource/EmbeddedReference.hpp"

#include <string>
#include <vector>

#include "resource/ItemDb.hpp"

using namespace uaro;

static std::vector<u8> bytes(const std::string& s) { return {s.begin(), s.end()}; }

TEST_CASE(itemdb_parse_basic_crlf_and_underscore) {
    // Real table shape: a '//' header then "id#Name#" rows with CRLF endings; the
    // display parser turns '_' into spaces.
    auto m = ItemDb::parseTable(bytes("//file start\r\n501#Red_Potion#\r\n1201#Knife#\r\n"), true);
    CHECK_EQ(m.size(), 2u);
    CHECK_EQ(m[501], std::string("Red Potion"));
    CHECK_EQ(m[1201], std::string("Knife"));
}

TEST_CASE(itemdb_parse_resnames_preserve_bytes) {
    // Resource names keep their raw bytes (no underscore substitution) so EUC-KR icon
    // paths survive verbatim.
    auto m = ItemDb::parseTable(bytes("501#a_b\xb1\xcd#\n"), false);
    CHECK_EQ(m[501], std::string("a_b\xb1\xcd"));
}

TEST_CASE(itemdb_parse_skips_malformed_and_comments) {
    auto m = ItemDb::parseTable(bytes("// comment\n\nnotanumber#x#\n777#Good#\n888#noclose\n"), true);
    CHECK_EQ(m.size(), 1u);
    CHECK_EQ(m[777], std::string("Good"));
    CHECK(m.find(888) == m.end());  // missing second '#': dropped
    CHECK(m.find(0) == m.end());    // "notanumber" line: dropped
}

TEST_CASE(itemdb_parse_last_line_without_newline) {
    auto m = ItemDb::parseTable(bytes("12#Apple#"), true);
    CHECK_EQ(m.size(), 1u);
    CHECK_EQ(m[12], std::string("Apple"));
}

TEST_CASE(itemdb_parse_empty_value) {
    // An empty name ("id##") is stored as empty; ItemDb::name() then falls back to "#id".
    auto m = ItemDb::parseTable(bytes("5##\n"), true);
    CHECK_EQ(m.size(), 1u);
    CHECK_EQ(m[5], std::string(""));
}

TEST_CASE(itemdb_parse_desc_table) {
    // Multi-line blocks: "<id>#", description lines, then a "#" line. CRLF + a leading
    // comment are tolerated; lines join with '\n' and colour codes are kept verbatim.
    auto m = ItemDb::parseDescTable(
        bytes("//file start\r\n501#\r\nRed Potion\r\n^000088heals 45 HP^000000\r\n#\r\n"
              "502#\r\nOrange Potion\r\n#\r\n"));
    CHECK_EQ(m.size(), 2u);
    CHECK_EQ(m[501], std::string("Red Potion\n^000088heals 45 HP^000000"));
    CHECK_EQ(m[502], std::string("Orange Potion"));
}

#include <filesystem>
#include <fstream>

#include "resource/Vfs.hpp"

// S. 2026-12-06: the Eden Group Mark (22508, a renewal backport the content's itemresnametable lacks) drew as a
// Jellopy. ItemDb takes its icon name from the embedded server-item table when the icon file is in the content.
TEST_CASE(itemdb_embedded_server_item_icon) {
    namespace sfs = std::filesystem;
    const std::string ui = "\xc0\xaf\xc0\xfa\xc0\xce\xc5\xcd\xc6\xe4\xc0\xcc\xbd\xba";
    const std::string mark = "\xbe\xc6\xc8\xa9\xbc\xbc\xb0\xe8\xc0\xc7\xb1\xc7\xc0\xa7";  // 아홉세계의권위
    const sfs::path root = sfs::temp_directory_path() / "itemdb_looks_test";
    sfs::remove_all(root);
    sfs::create_directories(root / "data" / "texture" / ui / "item");
    std::ofstream(root / "data" / "idnum2itemresnametable.txt") << "909#jellopy#\n";
    {
        Vfs vfs;
        vfs.mountDir(root.string());
        ItemDb db;
        db.load(vfs);
        // no icon file in the content -> the type stand-in stays (no broken icon path)
        CHECK(db.iconPath(22508).find(mark) == std::string::npos);
    }
    std::ofstream(root / "data" / "texture" / ui / "item" / (mark + ".bmp")) << "BM";
    {
        Vfs vfs;
        vfs.mountDir(root.string());
        ItemDb db;
        db.load(vfs);
        CHECK_EQ(db.iconPath(22508), "data/texture/" + ui + "/item/" + mark + ".bmp");
    }
    sfs::remove_all(root);
}

// Every item the server has can be linked in chat and is found again by its link, whatever the client's language.
TEST_CASE(itemdb_link_name_found_again) {
    ItemDb db;
    std::size_t n = 0, lost = 0;
    const ref::Item* const t = ref::items(n);
    for (std::size_t i = 0; i < n; ++i) {
        const std::string nm = db.linkName(t[i].id);
        const u32 back = db.idByName(nm);
        auto low = [](std::string x) {
            for (char& c : x) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
            return x;
        };
        if (back == 0 || low(db.linkName(back)) != low(nm) || db.slots(back) != db.slots(t[i].id)) ++lost;
    }
    CHECK(n > 1000);
    CHECK_EQ(lost, 0u);
}
