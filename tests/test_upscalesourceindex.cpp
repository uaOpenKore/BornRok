// The lazy upscale's expiry (S. 20.12): an asset's result is replaced when the asset or the factor changes.
#include <filesystem>

#include "microtest.hpp"
#include "upscale/SourceIndex.hpp"

using namespace uaro;

TEST_CASE(upscale_index_new_source_expires_nothing) {
    upscale::SourceIndex ix;
    CHECK_EQ(ix.replace(10, 100), 0ull);
    CHECK_EQ(ix.replace(10, 100), 0ull);  // the same result again
}

TEST_CASE(upscale_index_changed_asset_or_factor_expires_old_result) {
    upscale::SourceIndex ix;
    ix.replace(10, 100);
    CHECK_EQ(ix.replace(10, 200), 100ull);  // the asset changed (or x2 -> x4): 100 goes
    CHECK_EQ(ix.replace(10, 100), 200ull);  // and back
}

TEST_CASE(upscale_index_keeps_result_shared_by_another_source) {
    upscale::SourceIndex ix;
    ix.replace(10, 100);
    ix.replace(11, 100);                  // the same pixels under another name
    CHECK_EQ(ix.replace(10, 200), 0ull);  // 11 still uses 100: kept
    CHECK_EQ(ix.replace(11, 300), 100ull);  // its last user moved on: now it goes
}

TEST_CASE(upscale_index_survives_save_and_load) {
    const auto p = (std::filesystem::temp_directory_path() / "uaro_upidx.bin").string();
    {
        upscale::SourceIndex ix;
        ix.replace(10, 100);
        ix.replace(11, 100);
        ix.replace(12, 300);
        CHECK(ix.save(p));
    }
    upscale::SourceIndex ix;
    CHECK(ix.load(p));
    CHECK_EQ(ix.replace(12, 301), 300ull);
    CHECK_EQ(ix.replace(10, 200), 0ull);  // 11 -> 100 came back too
    CHECK_EQ(ix.replace(11, 200), 100ull);
}
