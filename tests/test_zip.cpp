#include "resource/Zip.hpp"

#include <filesystem>
#include <string>

#include "grf_builder.hpp"  // testgrf::build_grf + write_file (for the mixed-mount test)
#include "microtest.hpp"
#include "resource/Vfs.hpp"
#include "zip_builder.hpp"

#include <atomic>
#include <map>
#include <string_view>
#include <thread>
#include <tuple>
#include <vector>

using namespace uaro;
namespace stdfs = std::filesystem;

namespace {
std::string to_str(const std::vector<u8>& v) { return std::string(v.begin(), v.end()); }
}  // namespace

TEST_CASE(zip_reads_stored_and_deflated) {
    // A stored entry, a deflated entry, and a subdir path with backslash-free names.
    auto bytes = testzip::build_zip({
        {"data/a.txt", "stored-content", false},
        {"data/sub/b.txt", std::string(500, 'x') + "deflate-me", true},
    });
    stdfs::path tmp = stdfs::temp_directory_path() / "uaro_zip_basic";
    stdfs::remove_all(tmp);
    stdfs::create_directories(tmp);
    const std::string zp = (tmp / "a.zip").string();
    testgrf::write_file(zp, bytes);

    ZipArchive z;
    CHECK(z.open(zp));
    CHECK_EQ(z.entries().size(), 2u);

    auto a = z.read("data/a.txt");
    CHECK(a.has_value());
    if (a) CHECK(to_str(*a) == "stored-content");

    auto b = z.read("data/sub/b.txt");
    CHECK(b.has_value());
    if (b) CHECK(to_str(*b) == std::string(500, 'x') + "deflate-me");  // inflated correctly

    // Case-insensitive lookup (paths are normalized to lowercase like GRF vpaths).
    CHECK(z.read("DATA/A.TXT").has_value());
    CHECK(!z.read("data/missing").has_value());

    stdfs::remove_all(tmp);
}

TEST_CASE(vfs_zip_overrides_grf_but_loose_wins) {
    // GRF has a+b; zip overrides a and adds c; loose dir overrides a again.
    auto grf = testgrf::build_grf({{"data\\a", "from_grf"}, {"data\\b", "grf_b"}});
    auto zip = testzip::build_zip({{"data/a", "from_zip", true}, {"data/c", "zip_c", false}});
    stdfs::path tmp = stdfs::temp_directory_path() / "uaro_vfs_zip";
    stdfs::remove_all(tmp);
    stdfs::create_directories(tmp);
    testgrf::write_file((tmp / "g.grf").string(), grf);
    testgrf::write_file((tmp / "p.zip").string(), zip);

    Vfs vfs;
    CHECK(vfs.mountGrf((tmp / "g.grf").string()));
    CHECK(vfs.mountZip((tmp / "p.zip").string()));
    CHECK_EQ(vfs.zipCount(), 1u);

    auto a = vfs.read("data/a");
    CHECK(a.has_value());
    if (a) CHECK(to_str(*a) == "from_zip");  // zip shadows the GRF
    auto b = vfs.read("data/b");
    CHECK(b.has_value());
    if (b) CHECK(to_str(*b) == "grf_b");     // GRF-only survives
    auto c = vfs.read("data/c");
    CHECK(c.has_value());
    if (c) CHECK(to_str(*c) == "zip_c");     // zip-only visible

    // Loose dir still outranks the zip.
    stdfs::create_directories(tmp / "loose" / "data");
    testgrf::write_file((tmp / "loose" / "data" / "a").string(),
                        {'l', 'o', 'o', 's', 'e'});
    vfs.mountDir((tmp / "loose").string());
    auto a2 = vfs.read("data/a");
    CHECK(a2.has_value());
    if (a2) CHECK(to_str(*a2) == "loose");

    stdfs::remove_all(tmp);
}

TEST_CASE(zip_reads_zip64_structures) {
    // Zip64 EOCD + locator + per-entry Zip64 extra field (the >4 GiB / >65535-entry format
    // the multi-GB RoM pack needs). Built small but with the Zip64 records forced on.
    auto bytes = testzip::build_zip64({
        {"data/z64a.txt", "zip64-entry-a"},
        {"data/deep/z64b.txt", "zip64-entry-b-content"},
    });
    stdfs::path tmp = stdfs::temp_directory_path() / "uaro_zip64";
    stdfs::remove_all(tmp);
    stdfs::create_directories(tmp);
    const std::string zp = (tmp / "z64.zip").string();
    testgrf::write_file(zp, bytes);

    ZipArchive z;
    CHECK(z.open(zp));  // must follow the EOCD64 chain, not choke on the sentinels
    CHECK_EQ(z.entries().size(), 2u);
    auto a = z.read("data/z64a.txt");
    CHECK(a.has_value());
    if (a) CHECK(to_str(*a) == "zip64-entry-a");  // resolved the 64-bit local offset from extra
    auto b = z.read("data/deep/z64b.txt");
    CHECK(b.has_value());
    if (b) CHECK(to_str(*b) == "zip64-entry-b-content");

    stdfs::remove_all(tmp);
}

TEST_CASE(zip_rejects_non_zip) {
    stdfs::path tmp = stdfs::temp_directory_path() / "uaro_zip_bad";
    stdfs::remove_all(tmp);
    stdfs::create_directories(tmp);
    const std::string bp = (tmp / "bad.zip").string();
    testgrf::write_file(bp, {'n', 'o', 't', 'a', 'z', 'i', 'p'});
    ZipArchive z;
    CHECK(!z.open(bp));  // no EOCD -> open fails, no crash
    stdfs::remove_all(tmp);
}

// Seamless warps prepare the next map on a background thread while the game reads sprites: one GRF/ZIP
// stream read by many threads at once must hand every one of them its own file whole (a seek + read pair of
// one thread interleaved with another's returned the wrong bytes or a short read).
TEST_CASE(vfs_archives_read_from_many_threads) {
    constexpr int kFiles = 24;
    auto body = [](int i, char tag) { return std::string(4000 + i * 37, static_cast<char>('a' + i % 26)) + tag + std::to_string(i); };
    std::vector<std::pair<std::string, std::string>> ge;
    std::vector<std::tuple<std::string, std::string, bool>> ze;
    for (int i = 0; i < kFiles; ++i) {
        ge.push_back({"data\\g" + std::to_string(i) + ".bin", body(i, 'G')});
        ze.push_back({"data/z" + std::to_string(i) + ".bin", body(i, 'Z'), i % 2 == 0});
    }
    stdfs::path tmp = stdfs::temp_directory_path() / "uaro_vfs_threads";
    stdfs::remove_all(tmp);
    stdfs::create_directories(tmp);
    testgrf::write_file((tmp / "g.grf").string(), testgrf::build_grf(ge));
    testgrf::write_file((tmp / "p.zip").string(), testzip::build_zip(ze));
    Vfs vfs;
    CHECK(vfs.mountGrf((tmp / "g.grf").string()));
    CHECK(vfs.mountZip((tmp / "p.zip").string()));

    std::atomic<int> bad{0};
    std::vector<std::thread> pool;
    for (int t = 0; t < 8; ++t)
        pool.emplace_back([&, t] {
            for (int round = 0; round < 40; ++round)
                for (int k = 0; k < kFiles; ++k) {
                    const int i = (k + t * 5 + round) % kFiles;
                    const bool zip = (i + t + round) % 2 == 0;
                    auto r = vfs.readQuiet(std::string("data/") + (zip ? "z" : "g") + std::to_string(i) + ".bin");
                    if (!r || std::string(r->begin(), r->end()) != body(i, zip ? 'Z' : 'G')) ++bad;
                }
        });
    for (auto& th : pool) th.join();
    CHECK_EQ(bad.load(), 0);
    stdfs::remove_all(tmp);
}

// addons.zip with the language folders at its root (S. 23.12 "без подпапки"): english/x is data/english/x. Any
// folder name works there; other archives keep such a folder as it is.
TEST_CASE(zip_addons_languages_at_root) {
    auto z = testzip::build_zip({{"english/n.txt", "en", true},
                                 {"klingon/book/1.txt", "kl", true},
                                 {"addons/german/n.txt", "de", true},
                                 {"data/french/n.txt", "fr", true}});
    stdfs::path tmp = stdfs::temp_directory_path() / "uaro_zip_addons_root";
    stdfs::create_directories(tmp);
    testgrf::write_file((tmp / "addons.zip").string(), z);
    testgrf::write_file((tmp / "other.zip").string(), z);
    ZipArchive a;
    CHECK(a.open((tmp / "addons.zip").string()));
    CHECK(a.contains("data/english/n.txt"));
    CHECK(a.contains("data/klingon/book/1.txt"));
    CHECK(a.contains("data/german/n.txt"));
    CHECK(a.contains("data/french/n.txt"));
    ZipArchive b;
    CHECK(b.open((tmp / "other.zip").string()));
    CHECK(!b.contains("data/english/n.txt"));
    stdfs::remove_all(tmp);
}

// addons.zip (S. 23.12): addons/<language>/x is read as data/<language>/x and wins over the packs of data.ini, whether
// data.ini lists it or not.
TEST_CASE(vfs_addons_zip_first_and_once) {
    auto pack = testzip::build_zip({{"data/german/n.txt", "old", true}});
    auto add = testzip::build_zip({{"addons/german/n.txt", "new", true}});
    stdfs::path tmp = stdfs::temp_directory_path() / "uaro_vfs_addons";
    stdfs::remove_all(tmp);
    stdfs::create_directories(tmp);
    testgrf::write_file((tmp / "data.zip").string(), pack);
    testgrf::write_file((tmp / "addons.zip").string(), add);
    Vfs vfs;
    CHECK(vfs.mountZip((tmp / "addons.zip").string()));
    CHECK_EQ(vfs.mountDataIni("[Data]\n0=data.zip\n1=addons.zip\n", tmp.string()), 1);
    CHECK_EQ(vfs.zipCount(), 2u);
    auto a = vfs.read("data/german/n.txt");
    CHECK(a.has_value());
    if (a) CHECK(to_str(*a) == "new");
    stdfs::remove_all(tmp);
}

// An index of more than 20000 entries is worked out in parts on several threads and merged: the order, the lookups and
// the rule for doubled names (the last one in the archive stays) are those of one pass.
TEST_CASE(zip_big_index_in_parts) {
    std::vector<std::tuple<std::string, std::string, bool>> in;
    for (int i = 0; i < 30000; ++i)
        in.push_back({"data/d" + std::to_string(i % 7) + "/f" + std::to_string(i % 25000), std::to_string(i), false});
    stdfs::path tmp = stdfs::temp_directory_path() / "uaro_zip_parts";
    stdfs::remove_all(tmp);
    stdfs::create_directories(tmp);
    const std::string zp = (tmp / "a.zip").string();
    testgrf::write_file(zp, testzip::build_zip(in));

    ZipArchive z;
    CHECK(z.open(zp));
    std::map<std::string, std::string> want;
    for (const auto& [n, d, deflated] : in) want[n] = d;
    CHECK_EQ(z.entries().size(), want.size());
    auto it = want.begin();
    usize wrong = 0;
    z.entries().forPrefix("", [&](std::string_view n) {
        if (it == want.end() || it->first != n) ++wrong;
        else ++it;
    });
    CHECK_EQ(wrong, 0u);
    for (const auto& [n, d] : want) {
        const auto got = z.read(n);
        if (!got || to_str(*got) != d) ++wrong;
    }
    CHECK_EQ(wrong, 0u);
    stdfs::remove_all(tmp);
}
