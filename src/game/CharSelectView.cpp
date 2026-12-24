#include "game/CharSelectView.hpp"

#include <algorithm>

#include "render/SpriteBatch.hpp"
#include "ui/Font.hpp"
#include "ui/UiStyle.hpp"

namespace uaro::charselectview {
namespace {
namespace col = ui::color;

float fitted(const Font& font, const std::string& s, float scale, float w) {
    const float tw = font.width(s, scale);
    return tw > w ? scale * w / tw : scale;
}
}  // namespace

void fitButton(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, float w, float h,
               const std::string& label, float scale, bool enabled) {
    ui::button(sb, font, in, x, y, w, h, label, fitted(font, label, scale, w - 10.0f), enabled);
}

void window(SpriteBatch& sb, const Font& font, float x, float y, const std::string& title) {
    ui::frameTitled(sb, font, x, y, kWinW, kWinH, kTitleH, title);
}

void slot(SpriteBatch& sb, const InputState& in, float x, float y, int v, bool selected) {
    const float sx = x + kSlotX[v], sy = y + kSlotY;
    ui::style::roundedFill(sb, sx, sy, kSlotW, kSlotH, 5.0f, selected ? col::kWinSelect : col::kWinContent);
    if (!selected && in.hit(sx, sy, kSlotW, kSlotH))
        ui::style::roundedFill(sb, sx, sy, kSlotW, kSlotH, 5.0f, col::kWinRowHover);
    ui::style::roundedRing(sb, sx, sy, kSlotW, kSlotH, 5.0f, selected ? 2.0f : 1.0f,
                           selected ? col::kAqua : col::kWinBorder);
}

void slotText(SpriteBatch& sb, const Font& font, float x, float y, int v, const net::CharInfo& c) {
    const float sx = x + kSlotX[v], sy = y + kSlotY;
    const std::string nm = c.name.empty() ? "(unnamed)" : c.name;
    const float ns = fitted(font, nm, 1.0f, kSlotW - 8.0f);
    font.draw(sb, sx + (kSlotW - font.width(nm, ns)) * 0.5f, sy + kSlotH - 28.0f, ns, col::kWinText, nm);
    const std::string lv = "Lv " + std::to_string(c.baseLevel);
    font.draw(sb, sx + (kSlotW - font.width(lv, 0.9f)) * 0.5f, sy + kSlotH - 15.0f, 0.9f, col::kWinAccent, lv);
}

void stats(SpriteBatch& sb, const Font& font, float x, float y, const net::CharInfo* c,
           const std::string& job) {
    const float px = x + kStatX, py = y + kStatY;
    ui::style::roundedFill(sb, px, py, kStatW, kStatH, 4.0f, col::kWinField);
    ui::style::roundedRing(sb, px, py, kStatW, kStatH, 4.0f, 1.0f, col::kWinBorder);
    const float split = 188.0f;
    sb.draw(px + split, py + 6.0f, 1.0f, kStatH - 12.0f, col::kWinBorder);
    const std::string left[6] = {"Name", "Job", "Lv", "Exp", "HP", "SP"};
    static const char* const right[6] = {"STR", "AGI", "VIT", "INT", "DEX", "LUK"};
    std::string lv[6], rv[6];
    if (c) {
        lv[0] = c->name;
        lv[1] = job;
        lv[2] = std::to_string(c->baseLevel);
        lv[3] = std::to_string(c->baseExp);
        lv[4] = std::to_string(c->hp) + " / " + std::to_string(c->maxHp);
        lv[5] = std::to_string(c->sp) + " / " + std::to_string(c->maxSp);
        const u8 st[6] = {c->str, c->agi, c->vit, c->int_, c->dex, c->luk};
        for (int r = 0; r < 6; ++r) rv[r] = std::to_string(st[r]);
    }
    for (int r = 0; r < 6; ++r) {
        const float ry = py + 7.0f + static_cast<float>(r) * kRowH;
        font.draw(sb, px + 8.0f, ry, fitted(font, left[r], 0.9f, 48.0f), col::kWinAccent, left[r]);
        font.draw(sb, px + 60.0f, ry, fitted(font, lv[r], 0.95f, split - 66.0f), col::kWinText, lv[r]);
        font.draw(sb, px + split + 10.0f, ry, 0.9f, col::kWinAccent, right[r]);
        font.draw(sb, px + kStatW - 10.0f - font.width(rv[r], 0.95f), ry, 0.95f, col::kWinText, rv[r]);
    }
}

void buttons(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, const Words& w, bool hasPrev,
             bool hasNext, bool hasChar, bool canMake) {
    fitButton(sb, font, in, x + kLeftArrowX, y + kArrowY, kArrowW, kArrowH, "<", 1.0f, hasPrev);
    fitButton(sb, font, in, x + kRightArrowX, y + kArrowY, kArrowW, kArrowH, ">", 1.0f, hasNext);
    fitButton(sb, font, in, x + btnX(0), y + kBtnY, kBtnW, kBtnH, w.back, 0.8f);
    fitButton(sb, font, in, x + btnX(1), y + kBtnY, kBtnW, kBtnH, w.make, 0.8f, canMake);
    fitButton(sb, font, in, x + btnX(2), y + kBtnY, kBtnW, kBtnH, w.ok, 0.8f, hasChar);
    fitButton(sb, font, in, x + btnX(3), y + kBtnY, kBtnW, kBtnH, w.del, 0.8f, hasChar);
}

}  // namespace uaro::charselectview
