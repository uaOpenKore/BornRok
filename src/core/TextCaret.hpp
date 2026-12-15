#pragma once

#include <cmath>
#include <string>

namespace uaro {

// The caret position (a byte index on a UTF-8 codepoint boundary) nearest to relX, the click's x from the
// start of the text. offsetOf(i) = the caret's x at byte index i. S. 15.12: a click in a text field moves the
// keyboard caret there.
template <class OffsetFn>
std::size_t caretNearestX(const std::string& s, float relX, OffsetFn offsetOf) {
    std::size_t best = 0;
    float bestD = std::fabs(relX - offsetOf(0));
    for (std::size_t i = 1; i <= s.size(); ++i) {
        if (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) continue;  // inside a codepoint
        const float d = std::fabs(relX - offsetOf(i));
        if (d < bestD) { bestD = d; best = i; }
    }
    return best;
}

}  // namespace uaro
