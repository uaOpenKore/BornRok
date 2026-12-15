#include "core/TextCaret.hpp"

#include "microtest.hpp"

using namespace uaro;

// 10 px per byte: a fake monospaced font.
TEST_CASE(textcaret_click_picks_nearest_boundary) {
    const std::string s = "hello";
    auto off = [&](std::size_t i) { return 10.0f * static_cast<float>(i); };
    CHECK_EQ(caretNearestX(s, -5.0f, off), 0u);   // left of the text -> start
    CHECK_EQ(caretNearestX(s, 14.0f, off), 1u);   // nearer 10 than 20
    CHECK_EQ(caretNearestX(s, 16.0f, off), 2u);
    CHECK_EQ(caretNearestX(s, 500.0f, off), 5u);  // past the end -> end
}

TEST_CASE(textcaret_never_splits_a_utf8_letter) {
    const std::string s = "\xd0\xb0\xd0\xb1";  // "аб": 2 bytes each
    auto off = [&](std::size_t i) { return 10.0f * static_cast<float>(i); };
    const std::size_t c = caretNearestX(s, 11.0f, off);  // nearest raw byte would be 1 (mid-letter)
    CHECK(c == 0u || c == 2u);
    CHECK_EQ(caretNearestX(s, 19.0f, off), 2u);
}
