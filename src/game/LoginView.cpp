#include "game/LoginView.hpp"

#include <algorithm>

#include "render/SpriteBatch.hpp"
#include "ui/Font.hpp"
#include "ui/UiStyle.hpp"

namespace uaro::loginview {
namespace {
namespace col = ui::color;

float fitted(const Font& font, const std::string& s, float scale, float w) {
    const float tw = font.width(s, scale);
    return tw > w ? scale * w / tw : scale;
}

void buttons(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, const std::string& ok,
             const std::string& back) {
    const float cx = x + kWinW * 0.5f, by = y + kBtnY;
    ui::button(sb, font, in, cx - kBtnGap * 0.5f - kBtnW, by, kBtnW, kBtnH, ok, fitted(font, ok, 0.8f, kBtnW - 10.0f));
    ui::button(sb, font, in, cx + kBtnGap * 0.5f, by, kBtnW, kBtnH, back, fitted(font, back, 0.8f, kBtnW - 10.0f));
}
}  // namespace

void service(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y,
             const std::vector<std::string>& names, usize active, const std::string& title, const std::string& ok,
             const std::string& back) {
    ui::frameTitled(sb, font, x, y, kWinW, kWinH, kTitleH, title);
    const float lx = x + kListX, ly = y + kListY, lw = kWinW - 2.0f * kListX, lh = kBtnY - kListY - 5.0f;
    ui::style::roundedFill(sb, lx, ly, lw, lh, 3.0f, col::kWinField);
    for (usize i = 0; i < names.size(); ++i) {
        const float ry = ly + static_cast<float>(i) * kRowH;
        if (i == active) sb.draw(lx + 1.0f, ry + 1.0f, lw - 2.0f, kRowH - 1.0f, col::kWinSelect);
        else if (in.hit(lx, ry, lw, kRowH)) sb.draw(lx + 1.0f, ry + 1.0f, lw - 2.0f, kRowH - 1.0f, col::kWinRowHover);
        font.draw(sb, lx + 5.0f, ry + 4.0f, fitted(font, names[i], 0.9f, lw - 10.0f), col::kWinText, names[i]);
    }
    if (names.empty()) font.draw(sb, lx + 5.0f, ly + 4.0f, 0.9f, col::kError, "no server in sclientinfo.xml");
    ui::style::roundedRing(sb, lx, ly, lw, lh, 3.0f, 1.0f, col::kWinBorder);
    buttons(sb, font, in, x, y, ok, back);
}

void login(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, const ui::TextField& user,
           const ui::TextField& pass, int focus, double time, const std::string& title, const std::string& userLabel,
           const std::string& passLabel, const std::string& ok, const std::string& back) {
    ui::frameTitled(sb, font, x, y, kWinW, kWinH, kTitleH, title);
    auto label = [&](float fy, const std::string& s) {  // right-aligned to its field
        const float sc = fitted(font, s, 0.95f, kFieldX - 18.0f);
        font.draw(sb, x + kFieldX - 8.0f - font.width(s, sc), y + fy + (kFieldH - 8.0f * sc) * 0.5f, sc, col::kWinText, s);
    };
    label(kIdY, userLabel);
    label(kPassY, passLabel);
    user.draw(sb, font, x + kFieldX, y + kIdY, kFieldW, kFieldH, focus == 0, time);
    pass.draw(sb, font, x + kFieldX, y + kPassY, kFieldW, kFieldH, focus == 1, time);
    buttons(sb, font, in, x, y, ok, back);
}

}  // namespace uaro::loginview
