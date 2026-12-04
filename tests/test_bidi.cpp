#include "core/text/Bidi.hpp"

#include <string>
#include <vector>

#include "microtest.hpp"

using namespace uaro;

namespace {

// The runs as "<text>/<L|R>" in visual (left-to-right) order.
std::string runs(const std::string& s) {
    std::string out;
    for (const auto& r : bidi::visualRuns(s)) {
        if (!out.empty()) out += " | ";
        out += s.substr(r.begin, r.end - r.begin) + (r.rtl ? "/R" : "/L");
    }
    return out;
}

const std::string kSalam = "\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85";  // سلام (Arabic)
const std::string kShalom = "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D";  // שלום (Hebrew)

}  // namespace

TEST_CASE(bidi_has_rtl) {
    CHECK(!bidi::hasRtl("Hello"));
    CHECK(!bidi::hasRtl("\xD0\x9F\xD1\x80\xD0\xB8"));  // Cyrillic
    CHECK(bidi::hasRtl("Hi " + kSalam));
    CHECK(bidi::hasRtl(kShalom));
}

TEST_CASE(bidi_paragraph_direction) {
    CHECK(!bidi::paragraphRtl("Hello " + kSalam));  // the first strong letter decides
    CHECK(bidi::paragraphRtl(kSalam + " Hello"));
    CHECK(bidi::paragraphRtl("123 " + kShalom));     // digits are not strong
    CHECK(!bidi::paragraphRtl("123 ..."));
}

TEST_CASE(bidi_runs_ltr_only) {
    CHECK(runs("Hello world") == "Hello world/L");
    CHECK(bidi::visualRuns("").empty());
}

TEST_CASE(bidi_runs_rtl_paragraph_with_latin_and_number) {
    // "سلام Red Potion 10 שלום": RTL paragraph -- the last logical word is drawn leftmost, the Latin item name with
    // its count stays left-to-right inside.
    const std::string s = kSalam + " Red Potion 10 " + kShalom;
    // The runs are logical substrings: the space before שלום goes with it, the one after سلام with it. "10" follows a
    // Latin word, so it joins it (W7), the space between them too.
    CHECK(runs(s) == " " + kShalom + "/R | Red Potion 10/L | " + kSalam + " /R");
    // After an RTL word a number is its own left-to-right run.
    CHECK(runs(kSalam + " 10 " + kShalom) == " " + kShalom + "/R | 10/L | " + kSalam + " /R");
}

TEST_CASE(bidi_runs_paragraph_direction_given) {
    // A wrapped line of an RTL paragraph that starts with a Latin name: still laid out right-to-left.
    const std::string s = "Red Potion " + kSalam;
    CHECK(runs(s) == "Red Potion /L | " + kSalam + "/R");  // its own direction: LTR
    std::string r;
    for (const auto& x : bidi::visualRuns(s, 1)) r += s.substr(x.begin, x.end - x.begin) + (x.rtl ? "/R|" : "/L|");
    CHECK(r == " " + kSalam + "/R|Red Potion/L|");
    std::string l;
    for (const auto& x : bidi::visualRuns("abc", 1)) l += (x.rtl ? "R" : "L");
    CHECK(l == "L");  // Latin alone in an RTL paragraph: one LTR run
}

TEST_CASE(bidi_runs_ltr_paragraph_with_rtl_words) {
    // "Buy سلام שלום now": the two RTL words form one RTL run (the space between them goes with them).
    const std::string s = "Buy " + kSalam + " " + kShalom + " now";
    CHECK(runs(s) == "Buy /L | " + kSalam + " " + kShalom + "/R |  now/L");
}

TEST_CASE(bidi_runs_trailing_punctuation_takes_paragraph_direction) {
    const std::string s = kSalam + "!";
    CHECK(runs(s) == kSalam + "!/R");
    CHECK(runs("Hi " + kSalam + "!") == "Hi /L | " + kSalam + "/R | !/L");
}

TEST_CASE(bidi_runs_cover_every_byte_once) {
    const std::string s = "a " + kSalam + " 12.5% (" + kShalom + ") b";
    usize total = 0;
    for (const auto& r : bidi::visualRuns(s)) {
        CHECK(r.begin < r.end);
        CHECK(r.end <= s.size());
        total += r.end - r.begin;
    }
    CHECK_EQ(total, s.size());
}

TEST_CASE(bidi_reverse_rtl_run) {
    // Drawing an RTL run without shaping: codepoints reversed, brackets mirrored.
    CHECK(bidi::reverseRtl(kSalam) == "\xD9\x85\xD8\xA7\xD9\x84\xD8\xB3");
    CHECK(bidi::reverseRtl("(" + kShalom + ")") == "(" + bidi::reverseRtl(kShalom) + ")");
    CHECK(bidi::reverseRtl("a[b") == "b]a");
}

TEST_CASE(bidi_logical_to_visual_x) {
    // The caret: x of a logical byte offset in a line drawn as runs of given widths (1 px per byte here).
    const std::string s = "ab" + kSalam;  // "ab" LTR, then the Arabic word (8 bytes) RTL
    auto w = [](const std::string& t) { return static_cast<float>(t.size()); };
    CHECK_EQ(bidi::caretX(s, 0, w), 0.0f);
    CHECK_EQ(bidi::caretX(s, 2, w), 2.0f);           // after "b" (the caret follows the character before it)
    CHECK_EQ(bidi::caretX(s, 4, w), 8.0f);           // after the first Arabic letter: 2 + 8 - 2
    CHECK_EQ(bidi::caretX(s, s.size(), w), 2.0f);    // its end is its left edge
}
