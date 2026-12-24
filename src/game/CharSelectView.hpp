#pragma once
// The character selection window, drawn as every other window of the client: no pictures from the GRF (S. 24.12).
// Apart from CharSelectScene, so that tools can draw it. (x, y) = the window's top left corner everywhere.
#include <string>

#include "net/Protocol.hpp"
#include "ui/Widgets.hpp"

namespace uaro::charselectview {

constexpr float kWinW = 576.0f, kWinH = 342.0f;  // the size of the classic window
constexpr float kTitleH = 26.0f;
constexpr float kSlotX[3] = {62.0f, 225.0f, 388.0f}, kSlotY = 40.0f, kSlotW = 120.0f, kSlotH = 135.0f;
constexpr float kArrowW = 42.0f, kArrowH = 20.0f, kLeftArrowX = 12.0f, kRightArrowX = kWinW - 54.0f;
constexpr float kArrowY = kSlotY + (kSlotH - kArrowH) * 0.5f;
constexpr float kStatX = 16.0f, kStatY = 196.0f, kStatW = 260.0f, kStatH = 98.0f, kRowH = 15.0f;
constexpr float kBtnW = 88.0f, kBtnH = 20.0f, kBtnGap = 8.0f, kBtnY = 308.0f;  // Back, New, OK, Delete
constexpr float btnX(int i) { return 16.0f + static_cast<float>(i) * (kBtnW + kBtnGap); }

// A button whose word shrinks to fit: translated words are longer.
void fitButton(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, float w, float h,
               const std::string& label, float scale, bool enabled = true);

void window(SpriteBatch& sb, const Font& font, float x, float y, const std::string& title);
// The card of visible slot v; its character sprite goes on top of it, then slotText().
void slot(SpriteBatch& sb, const InputState& in, float x, float y, int v, bool selected);
void slotText(SpriteBatch& sb, const Font& font, float x, float y, int v, const net::CharInfo& c);
// `c` = the highlighted character, null for an empty slot. `job` = the name of its class.
void stats(SpriteBatch& sb, const Font& font, float x, float y, const net::CharInfo* c,
           const std::string& job);
struct Words {
    std::string back, make, ok, del;
};
void buttons(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, const Words& w, bool hasPrev,
             bool hasNext, bool hasChar, bool canMake);

}  // namespace uaro::charselectview
