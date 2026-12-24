#pragma once
// The expanded Basic Information panel with the menu buttons, drawn as every other window of the client: no pictures
// from the GRF (S. 24.12). Apart from GameScene, so that tools can draw it. The size and the places are those of the
// classic 280x120 window.
#include <string>

#include "ui/Widgets.hpp"

namespace uaro::basicinfo {

constexpr float kW = 280.0f, kH = 120.0f, kTitleH = 17.0f;
constexpr float kSideX = 200.0f;  // the menu buttons' part starts here
constexpr float kBtnW = 35.0f, kBtnH = 20.0f, kBtnTop = 20.0f, kBtnStepY = 24.0f;
constexpr float btnX(int col) { return kSideX + 3.0f + static_cast<float>(col) * (kBtnW + 3.0f); }
constexpr float btnY(int row) { return kBtnTop + static_cast<float>(row) * kBtnStepY; }

struct Info {
    std::string title, name, job, baseLabel, jobLabel, weightLabel;
    i32 hp = 0, maxHp = 0, sp = 0, maxSp = 0, baseLevel = 0, jobLevel = 0, weight = 0, maxWeight = 0;
    u32 baseExp = 0, nextBaseExp = 0, jobExp = 0, nextJobExp = 0;
    long long zeny = 0;
};
// The panel at (x, y). True when its collapse button was pressed.
bool panel(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, const Info& v);
// The 2x4 menu buttons. The pressed one, row by row (0 status, 1 option, 2 items, 3 equip, 4 skill, 5 map, 6 chat,
// 7 friend), or -1.
int buttons(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y);

}  // namespace uaro::basicinfo
