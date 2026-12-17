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
