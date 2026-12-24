#pragma once
// The two windows of the login screen (service list, account + password), drawn as every other window of the
// client: no pictures from the GRF (S. 24.12). Apart from LoginScene, so that tools can draw them.
#include <string>
#include <vector>

#include "ui/Widgets.hpp"

namespace uaro::loginview {

constexpr float kWinW = 280.0f, kWinH = 120.0f;  // the size of the classic windows
constexpr float kTitleH = 26.0f;
constexpr float kBtnW = 88.0f, kBtnH = 20.0f, kBtnY = 94.0f, kBtnGap = 8.0f;  // room for "Bejelentkezés"
constexpr float kFieldX = 92.0f, kFieldW = 158.0f, kFieldH = 20.0f, kIdY = 36.0f, kPassY = 64.0f;
constexpr float kListX = 10.0f, kListY = 32.0f, kRowH = 15.0f;

// (x, y) = the window's top left corner. `ok` = the left button's word, `back` = the right one's.
void service(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y,
             const std::vector<std::string>& names, usize active, const std::string& title, const std::string& ok,
             const std::string& back);
void login(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, const ui::TextField& user,
           const ui::TextField& pass, int focus, double time, const std::string& title, const std::string& userLabel,
           const std::string& passLabel, const std::string& ok, const std::string& back);

}  // namespace uaro::loginview
