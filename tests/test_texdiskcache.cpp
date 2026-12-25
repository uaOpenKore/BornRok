#include "resource/TexDiskCache.hpp"

#include <filesystem>
#include <fstream>

#include "microtest.hpp"

using namespace uaro;

namespace {
std::string freshDir(const char* name) {
    const auto d = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(d);
    return d.string();
}
texcache::Entry sample(u8 seed, usize chainBytes) {
    texcache::Entry e;
    e.w = 64;
    e.h = 32;
    e.fmt = 2;
    e.keyed = 7;
    for (int i = 0; i < 4; ++i) e.avg[i] = static_cast<u8>(seed + i);
    e.chain.resize(chainBytes);
    for (usize i = 0; i < chainBytes; ++i) e.chain[i] = static_cast<u8>(seed * 31 + i);
    e.rgba = {1, 2, 3, seed};
    return e;
}
}  // namespace

// What was put comes back as it was; another key or another variant of the same bytes is a miss.
TEST_CASE(texcache_roundtrip_and_keys) {
    texcache::Store st;
    st.open(freshDir("uaro_texcache_rt"), 1ull << 30, /*scanAsync=*/false);
    const std::vector<u8> src = {9, 8, 7, 6, 5};
    const u64 k = texcache::keyOf('g', src.data(), src.size(), 1);
    CHECK(k != texcache::keyOf('g', src.data(), src.size(), 2));  // other settings
    CHECK(k != texcache::keyOf('m', src.data(), src.size(), 1));  // other kind
    CHECK(!st.get(k));
    st.put(k, sample(5, 1000));
    auto e = st.get(k);
    CHECK(e.has_value());
    if (e) {
        const auto want = sample(5, 1000);
        CHECK(e->w == 64 && e->h == 32 && e->fmt == 2 && e->keyed == 7);
        CHECK(e->avg[3] == want.avg[3]);
        CHECK(e->chain == want.chain);
        CHECK(e->rgba == want.rgba);
    }
    CHECK(st.files() == 1);
    CHECK(st.bytes() > 1000);
}

// A damaged file is a miss (and goes), never wrong pixels.
TEST_CASE(texcache_damaged_file_is_a_miss) {
    const std::string dir = freshDir("uaro_texcache_bad");
    texcache::Store st;
    st.open(dir, 1ull << 30, false);
    const u64 k = 0x1234567890abcdefull;
    st.put(k, sample(3, 500));
    const std::string path = st.pathOf(k);
    {
        std::fstream f(path, std::ios::in | std::ios::out | std::ios::binary);
        f.seekp(-10, std::ios::end);
        f.put('\x55');
    }
    CHECK(!st.get(k));
    CHECK(!std::filesystem::exists(path));
}

// With less than the reserve free on the disk nothing new is kept.
TEST_CASE(texcache_leaves_the_reserve_free) {
    texcache::Store st;
    st.open(freshDir("uaro_texcache_reserve"), 1ull << 30, false);
    st.setReserve(1ull << 60);  // more than any disk has
    CHECK(!st.put(1, sample(1, 500)));
    CHECK(!st.get(1).has_value());
    st.setReserve(0);
    CHECK(st.put(1, sample(1, 500)));
    st.setReserve(1);
    CHECK(st.put(2, sample(2, 500)));
}

// Over the limit the least recently used files go first; a reopened store knows the files already there.
TEST_CASE(texcache_evicts_oldest_over_limit) {
    const std::string dir = freshDir("uaro_texcache_lru");
    texcache::Store st;
    st.open(dir, 10000, false);  // ~ 4 entries of 2 KB
    for (u64 k = 1; k <= 4; ++k) st.put(k, sample(static_cast<u8>(k), 2000));
    CHECK(st.get(1).has_value());  // 1 used again: 2 is now the oldest
    st.put(5, sample(5, 2000));
    st.put(6, sample(6, 2000));
    CHECK(st.bytes() <= 10000);
    CHECK(!st.get(2).has_value());
    CHECK(st.get(1).has_value());
    CHECK(st.get(6).has_value());
    texcache::Store again;
    again.open(dir, 10000, false);
    CHECK(again.files() == st.files());
    CHECK(again.bytes() == st.bytes());
}

// The upscale cache (S. 20.12): never ages out -- over the cap nothing is evicted, new entries are refused.
TEST_CASE(texcache_keep_all_refuses_at_cap) {
    texcache::Store st;
    st.setKeepAll(true);
    st.open(freshDir("uaro_texcache_keep"), 10000, false);
    for (u64 k = 1; k <= 4; ++k) CHECK(st.put(k, sample(static_cast<u8>(k), 2000)));
    CHECK(!st.put(5, sample(5, 2000)));  // would pass the cap
    CHECK(st.full() || st.bytes() > 8000);
    for (u64 k = 1; k <= 4; ++k) CHECK(st.get(k).has_value());  // nothing went
    CHECK(!st.get(5).has_value());
    st.setLimit(20000);
    CHECK(st.put(5, sample(5, 2000)));
}

// The link to the upscaled image (S. 20.12) survives a write and a read; an entry without one reads as 0.
TEST_CASE(texcache_entry_links_its_upscale) {
    texcache::Store st;
    st.open(freshDir("uaro_texcache_up"), 1ull << 30, false);
    st.put(7, sample(7, 300));
    CHECK(st.get(7)->upKey == 0u);
    CHECK(st.linkUp(7, 0xfeedface12345678ull));
    auto e = st.get(7);
    CHECK(e.has_value());
    if (e) {
        CHECK(e->upKey == 0xfeedface12345678ull);
        CHECK(e->chain == sample(7, 300).chain);
        CHECK(e->rgba == sample(7, 300).rgba);
    }
    CHECK(!st.linkUp(8, 1));  // no entry: nothing to link
}

// remove: the file is gone and its bytes no longer count (the lazy upscale's expiry, S. 20.12).
TEST_CASE(texcache_remove_drops_file_and_bytes) {
    texcache::Store st;
    st.setKeepAll(true);
    st.open(freshDir("uaro_texcache_rm"), 1ull << 30, /*scanAsync=*/false);
    st.put(1, sample(1, 500));
    st.put(2, sample(2, 700));
    const u64 both = st.bytes();
    CHECK(std::filesystem::exists(st.pathOf(1)));
    st.remove(1);
    CHECK(!st.get(1));
    CHECK(!std::filesystem::exists(st.pathOf(1)));
    CHECK(st.bytes() < both);
    CHECK(st.get(2).has_value());
    st.remove(99);  // unknown: nothing happens
    CHECK(st.get(2).has_value());
}

// S. 26.12: a read marks the file as used once a day, not each time.
TEST_CASE(texcache_read_touches_an_old_file_only) {
    namespace fsys = std::filesystem;
    const fsys::path dir = fsys::temp_directory_path() / "uaro_texcache_touch";
    fsys::remove_all(dir);
    {
        texcache::Entry e;
        e.w = e.h = 4;
        e.chain.assign(64, 7);
        texcache::Store st;
        st.open(dir.string(), 1u << 20, false);
        CHECK(st.put(1, e));
        CHECK(st.put(2, e));
        const auto now = fsys::file_time_type::clock::now();
        fsys::last_write_time(st.pathOf(1), now - std::chrono::hours(1));
        fsys::last_write_time(st.pathOf(2), now - std::chrono::hours(48));
    }
    texcache::Store st;
    st.open(dir.string(), 1u << 20, false);
    const auto t1 = fsys::last_write_time(st.pathOf(1)), t2 = fsys::last_write_time(st.pathOf(2));
    CHECK(st.get(1).has_value());
    CHECK(st.get(2).has_value());
    CHECK(fsys::last_write_time(st.pathOf(1)) == t1);
    CHECK(fsys::last_write_time(st.pathOf(2)) > t2);
    fsys::remove_all(dir);
}
