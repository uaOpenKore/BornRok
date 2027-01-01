#pragma once
// What every window of GameScene draws with in one frame.
#include "game/GameScene.hpp"

namespace uaro {

// What the parts of render() share: the 2D batch and fonts, the UI size, the world's camera.
struct GameScene::RenderFrame {
    SpriteBatch& sb;
    Font& font;
    InputState& uin;  // the mouse already in logical pixels
    int uiW, uiH;     // the screen in logical pixels
    const Mat4& vp;   // the world's camera; only with haveVp
    bool haveVp;
    const Vec4& markerClip;  // the player in clip space
};

}  // namespace uaro
