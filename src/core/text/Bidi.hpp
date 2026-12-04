#pragma once
// Right-to-left text (Arabic, Hebrew) in one line of UTF-8: which parts run which way and in what order they are drawn.
// A compact form of the Unicode Bidirectional Algorithm (UAX #9) without explicit embeddings / isolates (the game's
// text has none): character types, the weak (W1-W7) and neutral (N1-N2) rules, implicit levels (I1-I2), trailing
// whitespace (L1) and reordering (L2). S. 2026-12-04: Arabic / Hebrew NPC dialogs and UI hold Latin item names and
// numbers, which must stay left-to-right inside the right-to-left line.
#include <functional>
#include <string>
#include <vector>

#include "core/Types.hpp"

namespace uaro::bidi {

// A run: the logical bytes [begin, end) of the line, all drawn in one direction. visualRuns lists them left to right;
// an RTL run's characters are drawn last-to-first (a shaper given the run and RTL does that itself).
struct Run {
    usize begin = 0, end = 0;
    bool rtl = false;
};

// Whether s holds any right-to-left letter (Hebrew, Arabic, ...). Text without one needs none of the rest.
bool hasRtl(const std::string& s);

// The direction of a paragraph: that of its first strong (letter) character; none -> left-to-right.
bool paragraphRtl(const std::string& s);

// The line's runs in visual order (left to right). Empty for an empty line. A line holds no '\n'. para: the
// paragraph direction (1 RTL, 0 LTR, -1 the line's own -- a wrapped line of a paragraph passes the paragraph's).
std::vector<Run> visualRuns(const std::string& line, int para = -1);

// The text of an RTL run in drawing order for a renderer that does not shape: codepoints reversed, mirrored brackets.
std::string reverseRtl(const std::string& run);

// The x of a caret at logical byte offset (a codepoint boundary) in the line drawn from x 0 as its visualRuns, each
// run as wide as width(its text): right after the character before the offset (before the first one at offset 0).
float caretX(const std::string& line, usize offset, const std::function<float(const std::string&)>& width);

}  // namespace uaro::bidi
