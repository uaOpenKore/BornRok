#include "game/BasicInfoView.hpp"

#include <algorithm>

#include "render/SpriteBatch.hpp"
#include "ui/Font.hpp"
#include "ui/UiStyle.hpp"

namespace uaro::basicinfo {
namespace {
namespace col = ui::color;

float fitted(const Font& font, const std::string& s, float scale, float w) {
    return std::min(scale, w / std::max(1.0f, font.width(s, 1.0f)));
}

// A bar in its groove; `part` = how much of it is filled, 0..1.
void bar(SpriteBatch& sb, float x, float y, float w, float h, double part, u32 c) {
    ui::style::roundedFill(sb, x, y, w, h, 3.0f, ui::rgba(0, 0, 0, 45));
    const float fr = static_cast<float>(std::clamp(part, 0.0, 1.0));
    if (fr > 0.0f) ui::style::roundedFill(sb, x, y, std::max(6.0f, w * fr), h, 3.0f, c);
}
double ratio(double cur, double mx) { return mx > 0.0 ? cur / mx : 0.0; }
}  // namespace

bool panel(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, const Info& v) {
    ui::frame(sb, x, y, kW, kH);
    ui::style::roundedFill(sb, x, y, kW, kTitleH + 1.0f, 4.0f, col::kWinTitle);
    ui::panel(sb, x + 1.0f, y + kTitleH, kW - 2.0f, 1.0f, ui::rgba(0x82, 0x94, 0xC8, 200));
    font.draw(sb, x + 8.0f, y + 3.0f, 1.0f, col::kWinText, v.title);
    // collapse by mouse (S. 18.12), the same as Alt+V
    const bool collapse = ui::glyphButton(sb, font, in, x + kW - 18.0f, y + 1.0f, 16.0f, "\xE2\x80\x93");

    ui::panel(sb, x + kSideX, y + kTitleH + 1.0f, 1.0f, kH - kTitleH - 2.0f, col::kWinBorder);
    ui::panel(sb, x + 1.0f, y + 99.0f, kSideX - 1.0f, 1.0f, col::kWinBorder);
    ui::style::roundedFill(sb, x + 6.0f, y + 72.0f, 191.0f, 25.0f, 4.0f, col::kWinContent);

    font.draw(sb, x + 14.0f, y + 22.0f, fitted(font, v.name, 1.1f, 74.0f), col::kWinText, v.name);
    // the job under the HP / SP bars (S.)
    font.draw(sb, x + 14.0f, y + 56.0f, 1.0f, col::kWinAccent, v.job);
    auto points = [&](float by, const char* label, i32 cur, i32 mx, u32 c) {
        font.draw(sb, x + 92.0f, y + by + 1.0f, 0.9f, col::kWinText, label);
        bar(sb, x + 110.0f, y + by, 84.0f, 11.0f, ratio(cur, mx), c);
        const std::string s = std::to_string(cur) + " / " + std::to_string(mx);
        const float vs = fitted(font, s, 0.8f, 78.0f);  // inside its bar both ways (S. 18.12)
        font.draw(sb, x + 110.0f + (84.0f - font.width(s, vs)) * 0.5f, y + by + (11.0f - 8.0f * vs) * 0.5f, vs,
                  col::kWinText, s);
    };
    const bool low = v.maxHp > 0 && static_cast<double>(v.hp) < 0.4 * v.maxHp;  // < 40% -> red (S.)
    points(21.0f, "HP", v.hp, v.maxHp, low ? ui::rgba(220, 70, 70, 220) : ui::rgba(110, 200, 110, 220));
    points(40.0f, "SP", v.sp, v.maxSp, ui::rgba(95, 155, 230, 220));

    // Base / Job level and experience; hovering shows the percentage "XX.YY%" (S.)
    auto exp = [&](float ty, const std::string& label, i32 level, u32 cur, u32 next, u32 c) {
        const std::string t = label + " " + std::to_string(level);
        font.draw(sb, x + 14.0f, y + ty, fitted(font, t, 0.8f, 74.0f), col::kWinText, t);
        bar(sb, x + 92.0f, y + ty, 102.0f, 8.0f, ratio(cur, next), c);
        if (!in.hit(x + 92.0f, y + ty, 102.0f, 8.0f)) return;
        const int bp = next > 0 ? static_cast<int>(10000.0 * static_cast<double>(cur) / next) : 0;
        const std::string s =
            std::to_string(bp / 100) + "." + (bp % 100 < 10 ? "0" : "") + std::to_string(bp % 100) + "%";
        font.draw(sb, x + 92.0f + (102.0f - font.width(s, 0.8f)) * 0.5f, y + ty + 1.0f, 0.8f, col::kWinText, s);
    };
    exp(75.0f, v.baseLabel, v.baseLevel, v.baseExp, v.nextBaseExp, ui::rgba(120, 200, 90, 235));
    exp(87.0f, v.jobLabel, v.jobLevel, v.jobExp, v.nextJobExp, ui::rgba(230, 180, 70, 235));

    // Weight and zeny, the zeny 6 spaces off the weight (S. 18.12) and in blue (S.); a long line shrinks to fit
    const std::string w = v.weightLabel + ": " + std::to_string(v.weight) + "/" + std::to_string(v.maxWeight);
    const std::string z = "Z:" + std::to_string(v.zeny);
    const float full = font.width(w, 1.0f) + 6.0f * font.advance(1.0f) + font.width(z, 1.0f);
    const float ws = std::min(0.8f, (kSideX - 20.0f) / std::max(1.0f, full));
    font.draw(sb, x + 14.0f, y + 104.0f, ws, col::kWinTextDim, w);
    font.draw(sb, x + 14.0f + font.width(w, ws) + 6.0f * font.advance(ws), y + 104.0f, ws, col::kZeny, z);
    return collapse;
}

int buttons(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y) {
    static const char* const kWord[8] = {"Status", "Option", "Items", "Equip", "Skill", "Map", "Chat", "Friend"};
    int hit = -1;
    for (int i = 0; i < 8; ++i)
        if (ui::button(sb, font, in, x + btnX(i % 2), y + btnY(i / 2), kBtnW, kBtnH, kWord[i],
                       fitted(font, kWord[i], 0.8f, kBtnW - 5.0f)))
            hit = i;
    return hit;
}

}  // namespace uaro::basicinfo
