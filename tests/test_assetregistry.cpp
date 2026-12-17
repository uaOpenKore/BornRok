#include "resource/AssetRegistry.hpp"

#include <filesystem>
#include <fstream>
#include <string>

#include "grf_builder.hpp"
#include "microtest.hpp"
#include "resource/Vfs.hpp"

using namespace uaro;
namespace stdfs = std::filesystem;

namespace {
std::string to_str(const std::vector<u8>& v) { return std::string(v.begin(), v.end()); }
std::vector<ArchiveId> twoIds() {
    return {ArchiveId{"a.zip", 10, 1, 0, true}, ArchiveId{"b.grf", 20, 2, 0, false}};
}
AssetRegistry::PathHint hint(AssetRegistry::Where w, u16 slot, u32 bytes, const std::string& path) {
    AssetRegistry::PathHint h;
    h.where = w;
    h.slot = slot;
    h.bytes = bytes;
    h.path = path;
    return h;
}
}  // namespace

// Records survive the file round trip with their path, size, slot and last-use time.
TEST_CASE(warm_paths_roundtrip) {
    AssetRegistry a;
    a.setClockForTest(1000000);
    a.bind(twoIds());
    a.putPath("0|data/x.bmp", hint(AssetRegistry::Where::Archive, 1, 123, "data/texture/x.bmp"));
    a.putPath("0|data/none.png", hint(AssetRegistry::Where::Miss, 0, 0, ""));
    const auto img = a.encode(1000000);

    AssetRegistry b;
    b.bind(twoIds());
    CHECK(b.decode(img));
    CHECK(b.session() == a.session() + 1);
    auto h = b.findPath("0|data/x.bmp");
    CHECK(h.has_value());
    if (h) {
        CHECK(h->where == AssetRegistry::Where::Archive);
        CHECK(h->slot == 1);
        CHECK(h->bytes == 123);
        CHECK(h->path == "data/texture/x.bmp");
    }
    auto m = b.findPath("0|data/none.png");
    CHECK(m && m->where == AssetRegistry::Where::Miss);
}

// A damaged file is ignored (a cold start), never half-read.
TEST_CASE(warm_paths_crc_rejects_damage) {
    AssetRegistry a;
    a.bind(twoIds());
    a.putPath("0|k", hint(AssetRegistry::Where::Archive, 0, 5, "k"));
    auto img = a.encode(1);
    img[img.size() / 2] ^= 0x5a;
    AssetRegistry b;
    b.bind(twoIds());
    CHECK(!b.decode(img));
    CHECK(b.size() == 0);
}

// Hints made under other packs are not taken; a change of mounts drops the live ones.
TEST_CASE(warm_paths_other_mounts_drop_hints) {
    AssetRegistry a;
    a.bind(twoIds());
    a.putPath("0|k", hint(AssetRegistry::Where::Archive, 0, 5, "k"));
    const auto img = a.encode(1);

    auto other = twoIds();
    other[0].size = 11;  // the patcher replaced a.zip
    AssetRegistry b;
    b.bind(other);
    CHECK(b.decode(img));
    CHECK(b.size() == 0);

    a.bind(other);
    CHECK(a.size() == 0);
}

// A file read before the mounts are bound waits for them.
TEST_CASE(warm_paths_load_before_bind) {
    AssetRegistry a;
    a.bind(twoIds());
    a.putPath("0|k", hint(AssetRegistry::Where::Archive, 0, 5, "k"));
    const auto img = a.encode(1);
    AssetRegistry b;
    CHECK(b.decode(img));
    CHECK(b.size() == 0);
    b.bind(twoIds());
    CHECK(b.size() == 1);
}

// Unused for 180 days AND 200 sessions (S. 17.12) -> dropped when saved; only one of the two -> kept.
TEST_CASE(warm_paths_stale_records_go) {
    const i64 day = 24 * 3600;
    AssetRegistry a;
    a.bind(twoIds());
    a.setClockForTest(1);
    a.putPath("0|old", hint(AssetRegistry::Where::Miss, 0, 0, ""));
    // 210 sessions later, 190 days later
    auto img = a.encode(1);
    for (int s = 0; s < 210; ++s) {
        AssetRegistry b;
        b.setClockForTest(1);
        b.bind(twoIds());
        CHECK(b.decode(img));
        img = b.encode(1);
    }
    {
        AssetRegistry b;
        b.bind(twoIds());
        CHECK(b.decode(img));
        CHECK(b.size() == 1);  // 210 sessions, but the same day: kept
    }
    AssetRegistry c;
    c.bind(twoIds());
    CHECK(c.decode(img));
    {
        AssetRegistry k;
        k.bind(twoIds());
        CHECK(k.decode(c.encode(1 + 40 * day)));
        CHECK(k.size() == 1);  // 210 sessions but 40 days: kept (it was 30 days before)
    }
    const auto img2 = c.encode(1 + 190 * day);
    AssetRegistry d;
    d.bind(twoIds());
    CHECK(d.decode(img2));
    CHECK(d.size() == 0);  // 190 days and 210 sessions: gone
}

// Through the VFS: the second read goes by the hint, a known-absent path is not searched, a loose override still
// wins over a hint, and a remount with other packs drops the hints.
TEST_CASE(warm_paths_vfs_hints) {
    auto grfBytes = testgrf::build_grf({{"data\\a.txt", "from_grf"}, {"texture\\b.txt", "no_data"}});
    stdfs::path tmp = stdfs::temp_directory_path() / "uaro_warm_vfs";
    stdfs::remove_all(tmp);
    stdfs::create_directories(tmp / "loose");
    const std::string grfPath = (tmp / "g.grf").string();
    testgrf::write_file(grfPath, grfBytes);

    AssetRegistry reg;
    Vfs vfs;
    vfs.setWarmCache(&reg);
    CHECK(vfs.mountGrf(grfPath));
    vfs.mountDir((tmp / "loose").string());
    reg.bind(vfs.mountIds());

    auto a1 = vfs.readQuiet("data/a.txt");
    CHECK(a1 && to_str(*a1) == "from_grf");
    CHECK(reg.stats().searches == 1);
    auto a2 = vfs.readQuiet("data/a.txt");
    CHECK(a2 && to_str(*a2) == "from_grf");
    CHECK(reg.stats().hits == 1);

    // found under another spelling (no data/): the record keeps the entry's real name
    auto b1 = vfs.readQuiet("data/texture/b.txt");
    CHECK(b1 && to_str(*b1) == "no_data");
    auto bh = reg.findPath("10|data/texture/b.txt");
    CHECK(bh && bh->path == "texture/b.txt");
    auto b2 = vfs.readQuiet("data/texture/b.txt");
    CHECK(b2 && to_str(*b2) == "no_data");

    CHECK(!vfs.readQuiet("data/none.txt"));
    CHECK(!vfs.readQuiet("data/none.txt"));
    CHECK(reg.stats().knownMiss == 1);

    // a loose override dropped in later wins over both the hint and the known miss
    stdfs::create_directories(tmp / "loose" / "data");
    {
        std::ofstream o(tmp / "loose" / "data" / "none.txt", std::ios::binary);
        o << "loose_now";
    }
    vfs.clear();  // the loose-folder cache is per mount
    CHECK(!reg.bound());
    CHECK(vfs.mountGrf(grfPath));
    vfs.mountDir((tmp / "loose").string());
    reg.bind(vfs.mountIds());  // same packs: the hints stay
    CHECK(reg.size() > 0);
    auto n = vfs.readQuiet("data/none.txt");
    CHECK(n && to_str(*n) == "loose_now");

    // other packs: every hint goes
    auto grf2 = testgrf::build_grf({{"data\\a.txt", "second"}});
    testgrf::write_file((tmp / "h.grf").string(), grf2);
    vfs.clear();
    CHECK(vfs.mountGrf((tmp / "h.grf").string()));
    CHECK(vfs.mountGrf(grfPath));
    reg.bind(vfs.mountIds());
    CHECK(reg.size() == 0);
    auto a3 = vfs.readQuiet("data/a.txt");
    CHECK(a3 && to_str(*a3) == "second");
    stdfs::remove_all(tmp);
}

// The file on disk: written atomically, read back.
TEST_CASE(warm_paths_save_load_file) {
    stdfs::path tmp = stdfs::temp_directory_path() / "uaro_warm_file";
    stdfs::remove_all(tmp);
    {
        AssetRegistry a;
        a.setDir((tmp / "cache" / "warm").string());
        a.bind(twoIds());
        a.putPath("0|k", hint(AssetRegistry::Where::Archive, 1, 7, "k"));
        CHECK(a.saveNow());
    }
    CHECK(stdfs::exists(tmp / "cache" / "warm" / "paths.bin"));
    CHECK(!stdfs::exists(tmp / "cache" / "warm" / "paths.bin.tmp"));
    AssetRegistry b;
    b.setDir((tmp / "cache" / "warm").string());
    b.bind(twoIds());
    CHECK(b.loadNow());
    auto h = b.findPath("0|k");
    CHECK(h && h->slot == 1 && h->bytes == 7);
    stdfs::remove_all(tmp);
}

// Map footprints: kept in maps.bin, independent of the mounts.
TEST_CASE(warm_maps_footprints_roundtrip) {
    stdfs::path tmp = stdfs::temp_directory_path() / "uaro_warm_maps";
    stdfs::remove_all(tmp);
    {
        AssetRegistry a;
        a.setDir(tmp.string());
        a.bind(twoIds());
        a.putMap("prt_fild08|f", 300u << 20, 200u << 20);
        CHECK(a.saveNow());
    }
    AssetRegistry b;
    b.setDir(tmp.string());
    b.bind({ArchiveId{"other.zip", 1, 1, 0, true}});  // other packs: the path hints go, the footprints stay
    b.loadNow();
    auto f = b.findMap("prt_fild08|f");
    CHECK(f.has_value());
    if (f) {
        CHECK(f->ram == (300u << 20));
        CHECK(f->vram == (200u << 20));
    }
    CHECK(!b.findMap("prt_fild08|h"));
    stdfs::remove_all(tmp);
}
