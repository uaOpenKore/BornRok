#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "app/Application.hpp"
#include <bgfx/bgfx.h>
#include "core/SysMem.hpp"  // readMemInfo: the RAM limit row shows GB
#include "core/Lang.hpp"
#include "core/Languages.hpp"
#include "core/TextFold.hpp"  // the search: case-insensitive in every script
#include "patcher/ContentQuality.hpp"  // contentPlatformId / resolveQuality / isBakedTokenPlatform (#71)
#include "platform/FileSystem.hpp"     // fs::is_packaged_install() -> hide quality UI on MSIX/Flatpak
#include "platform/Input.hpp"
#include "render/SpriteBatch.hpp"
#include "ui/Font.hpp"
#include "ui/Widgets.hpp"
#include "upscale/Upscaler.hpp"  // the lazy x2 upscale rows (S. 20.12)
#include "render/SamplerFilter.hpp"
#include "world/GroundMesh.hpp"

namespace uaro {
// the lazy upscale's rows in Video: on/off, size, cache (+ the engine on Windows, S. 21.12)
#if defined(_WIN32)
inline constexpr int kUpscaleRows = 4;
#else
inline constexpr int kUpscaleRows = 3;
#endif
// the baked-in UI text tables (app/EmbeddedTexts.cpp): the search reads the English one
extern const char* embedded_text(const std::string& code, std::size_t& size);


// Help-page content, at file scope so the window can measure the widest line and size itself to the
// text (S.: "сделай ширину окна по ширине текста") before it is drawn.
namespace smhelp {
struct HLine { int kind; const char* text; };  // kind 1 = body, 2 = sub-header
inline const HLine kVideo[] = {
    {1, "help.v1"},
    {1, "help.v2"},
    {1, "help.v3"},
    {2, "help.v4"},
    {1, "help.v5"},
};
inline const HLine kKeyboard[] = {
    {1, "help.k1"},       {1, "help.k2"},
    {1, "help.k3"},       {1, "help.k4"},
    {1, "help.k5"},   {1, "help.k6"},
    {1, "help.k7"}, {1, "help.k8"},
    {1, "help.k9"},         {1, "help.k10"},
    {1, "help.k11"},           {1, "help.k12"},
    {1, "help.k13"},       {1, "help.k14"},
    {1, "help.k15"},
    {1, "help.k16"},
    {1, "help.k17"},
    {1, "help.k18"},
    {1, "help.k19"},
    {1, "help.k20"},
};
inline const HLine kGamepad[] = {
    {1, "help.g1"},
    {1, "help.g2"},
    {1, "help.g3"},
    {1, "help.g4"},
    {1, "help.g5"},
    {1, "help.g6"},
    {1, "help.g7"},
    {1, "help.g8"},
    {1, "help.g9"},
    {1, "help.g10"},
    {1, "help.g11"},
    {1, "help.g12"},
    {1, "help.g13"},
    {1, "help.g14"},
    {1, "help.g15"},
    {1, "help.g16"},
    {1, "help.g17"},
    {1, "help.g18"},
    {1, "help.g19"},
    {1, "help.g20"},
    {1, "help.g21"},
    {1, "help.g22"},
    {2, "help.g23"},
    {1, "help.g24"},
    {2, "help.g25"},
    {1, "help.g26"},
    {1, "help.g27"},
    {2, "help.g28"},
    {1, "help.g29"},
};
inline const HLine kTouch[] = {
    {1, "help.t1"},
    {2, "help.t2"},   // Gestures
    {1, "help.t3"},
    {1, "help.t4"},
    {1, "help.t5"},
    {1, "help.t6"},
    {2, "help.t7"},   // Modes (bottom bar)
    {1, "help.t8"},
    {1, "help.t9"},
    {1, "help.t10"},
    {2, "help.t11"},  // CamLock
    {1, "help.t12"},
    {1, "help.t13"},
    {2, "help.t14"},  // Text
    {1, "help.t15"},
};
inline const char* const kTopics[4] = {"set.video", "set.keyboard", "set.gamepad", "set.touch"};  // keys: tr() where drawn
inline int count(int topic) {
    return topic == 0 ? static_cast<int>(sizeof(kVideo) / sizeof(kVideo[0]))
           : topic == 1 ? static_cast<int>(sizeof(kKeyboard) / sizeof(kKeyboard[0]))
           : topic == 2 ? static_cast<int>(sizeof(kGamepad) / sizeof(kGamepad[0]))
                        : static_cast<int>(sizeof(kTouch) / sizeof(kTouch[0]));
}
inline const HLine* lines(int topic) {
    return topic == 0 ? kVideo : topic == 1 ? kKeyboard : topic == 2 ? kGamepad : kTouch;
}
inline constexpr int kTopicCount = 4;
}  // namespace smhelp

// The single, shared settings/ESC menu (Sound / Video / General), used identically by the login
// screen and the in-game ESC menu (S.: "нужно чтобы было одно и то же меню"). Holds its own
// open/panel/dropdown state and reads+writes the global config through Application. The caller adds
// context buttons to the root panel via topItems (above the Setup entries, e.g. Resume/Log out) and
// bottomItems (below, e.g. Exit). Call draw() every frame while shown; returns false once closed.
class SettingsMenu {
public:
    bool open = false;

    // Extra root-panel buttons the host screen supplies (login vs in-game differ only in these).
    struct Item {
        std::string label;
        std::function<void()> fn;
    };
    std::vector<Item> topItems;     // rendered above Setup Sound/Video/General
    std::vector<Item> bottomItems;  // rendered below (e.g. Exit)

    // Returns open (false once closed). W/H are the framebuffer size.
    bool draw(Application& app, SpriteBatch& sb, Font& font, InputState& uin, float W, float H) {
        if (!open) { panel_ = 0; selOpen_ = -1; selSwallow_ = false; return false; }  // always reopen at the root panel
        sb.draw(0, 0, W, H, ui::rgba(0, 0, 0, 150));  // modal backdrop
        if (!uin.mouseDown) selSwallow_ = false;  // release ends the swallow (panel-switch / dropdown-pick)
        clock_ += 1.0 / 60.0;  // the flash only needs a rough clock
        // root panel + search: the matches replace the buttons while the field has text
        std::vector<Entry> found;
        if (panel_ == 0 && !search_.value.empty()) {
            const std::string q = lowerA(search_.value);
            for (const Entry& e : searchIndex(app))
                if (lowerA(e.label).find(q) != std::string::npos || lowerA(e.en).find(q) != std::string::npos)
                    found.push_back(e);
        }

        // Help pages size themselves to the widest line (S.: "ширину окна по ширине текста"); every
        // other panel keeps the standard width.
        // 3x the old 300 (S. 17.12: «шире в 3 раза - надписи не влазят»), never wider than the screen
        float ww = std::min(900.0f, static_cast<float>(W) - 24.0f);
        if (panel_ == 4 && helpTopic_ >= 0) {
            const smhelp::HLine* hl = smhelp::lines(helpTopic_);
            const int hn = smhelp::count(helpTopic_);
            float maxw = 0.0f;
            for (int i = 0; i < hn; ++i)
                maxw = std::max(maxw, font.width(tr(hl[i].text), hl[i].kind == 2 ? 1.15f : 1.0f));
            ww = std::clamp(maxw + 28.0f, ww, std::max(ww, static_cast<float>(W) - 24.0f));
        }
        const float rowH = 36.0f;
        // +Sound/Video/General/Help, and +GamePad Setup while in gamepad mode.
        const int rootCount =
            static_cast<int>(topItems.size() + bottomItems.size()) + 4 + (app.gamepadMode() ? 1 : 0);
        // Content-quality section (#71 rework) is hidden wherever the quality selector is inert: every
        // baked, no-patcher distribution — consoles + iOS + Steam Deck via the token, MSIX/Flatpak via
        // the packaged probe. (S. 2026-07-29 removed the patcher on all of these, so there's nothing to
        // fetch.) qualityHidden gates both the General panel height and its render below.
        const std::string qcpid = contentPlatformId();
        const bool qualityHidden = isBakedTokenPlatform(qcpid) || fs::is_packaged_install();
        const float generalQualityH = qualityHidden ? 0.0f : (26.0f + 2 * 30.0f);  // header + Texture/Sprite
        // Window height depends on the panel (Video adds brightness/contrast sliders + HDR, Render
        // Scale and God Rays toggles below its dropdowns).
        const float bodyH = panel_ == 0   ? static_cast<float>(search_.value.empty() ? rootCount : static_cast<int>(found.size()) + 1) * 40.0f + 34.0f
                            : panel_ == 1 ? 3 * 46.0f + 44.0f
                            : panel_ == 2 ? 5 * rowH + 2 * 46.0f + 32 * 34.0f + 84.0f +
                                                (app.upscaleEligible() ? kUpscaleRows * 34.0f : 0.0f)  // + Lazy Upscale + Upscale Size + Upscale Cache (PC, S. 20.12)
                                                // + Refresh rate + Frame latency (S. 21.12) + Bloom + AO + Normals + Surface Depth + Surface Gloss + Rocky Cliffs + 2 interp + Water Reflect + Grass + Grass Wind + Grass Flowers + LOD + 4 ambient FX + Butterflies + Dust Motes + Water Ripples + Water Trails + xBR + MSAA + Texture Size + Character Dye. Back-button clearance padded (84 not 44) so the last rows always clear the pinned Back on short screens (S.: "не хватает скролла")
                            : panel_ == 4 ? (helpTopic_ < 0
                                                 ? smhelp::kTopicCount * 42.0f + 44.0f  // Help topic menu
                                                 // Per-topic page: size to the ACTUAL line count (+header
                                                 // +Back) so a too-tall page reports maxScroll>0 and the
                                                 // wheel/stick actually scrolls (S.: "окно помощи не скролится").
                                                 : static_cast<float>(smhelp::count(helpTopic_)) * 22.0f + 60.0f)

                            : panel_ == 5 ? 2 * 24.0f + 5 * 30.0f + 28.0f + 44.0f + 44.0f
                                                + 24.0f + 6 * 30.0f + 6.0f                 // + Vibration header + 6 toggles
                                          : 3.0f * rowH + 40.0f + 30.0f + generalQualityH + 24.0f + 45 * 30.0f + 44.0f;  // 3 sels + Scale UI + Control + Quality content (2 rows, hidden on bundled) + Camera header + rows (5 toggles + damage numbers (+ 12K, no MISS, opacity, motion) + party buffs + skill on cursor + seamless warp + neighbour maps + footprints)
        // Scroll (S.): when the panel is taller than the screen, cap the window and wheel-scroll
        // the content. The wheel is consumed over the window so the camera doesn't zoom.
        // The rows' own height, measured as they were drawn the last time: the sum above forgets a new row (S. 30.12).
        const float rows = panel_ >= 1 && panel_ <= 5 ? rowsH_[panel_] : 0.0f;
        const float whFull = panel_ != 4 && rows > 0.0f ? ui::kTitleBarH + 6.0f + rows + 50.0f : 28.0f + bodyH + 14.0f;
        const float wh = std::min(whFull, H - 24.0f);
        const float maxScroll = std::max(0.0f, whFull - wh);
        const float wx = (W - ww) * 0.5f, wy = (H - wh) * 0.5f;
        // Draggable vertical scrollbar thumb (S.: "сам ползунок для вертикального скроллинга"). The
        // thumb geometry matches the indicator drawn below; grabbing it maps the cursor 1:1 to the
        // scroll range, and clicking the empty track jumps the thumb to the cursor. Handled before the
        // body-drag/wheel so it takes priority and swallows the click (controls under the bar can't fire).
        float sbTrackY = 0.0f, sbTrackH = 0.0f, sbThumbY = 0.0f, sbThumbH = 0.0f;
        const float sbW = 8.0f;  // interactive grab width (the drawn bar is thinner)
        const float sbX = wx + ww - sbW - 2.0f;
        if (maxScroll > 0.0f) {
            sbTrackY = wy + ui::kTitleBarH + 2.0f;
            sbTrackH = wh - ui::kTitleBarH - 6.0f;
            sbThumbH = std::max(20.0f, sbTrackH * wh / whFull);
            sbThumbY = sbTrackY + (sbTrackH - sbThumbH) * (scroll_ / maxScroll);
            if (uin.mousePressed && uin.hit(sbX, sbTrackY, sbW + 6.0f, sbTrackH)) {
                if (uin.mouseY >= sbThumbY && uin.mouseY <= sbThumbY + sbThumbH)
                    scrollbarGrab_ = static_cast<float>(uin.mouseY) - sbThumbY;  // grab where clicked
                else
                    scrollbarGrab_ = sbThumbH * 0.5f;  // clicked the track -> centre the thumb on the cursor
                scrollbarDrag_ = true;
                uin.mousePressed = false;
                selSwallow_ = true;
            }
            if (scrollbarDrag_ && uin.mouseDown) {
                const float denom = std::max(1.0f, sbTrackH - sbThumbH);
                const float t = std::clamp(
                    (static_cast<float>(uin.mouseY) - sbTrackY - scrollbarGrab_) / denom, 0.0f, 1.0f);
                scroll_ = t * maxScroll;
                sbThumbY = sbTrackY + (sbTrackH - sbThumbH) * t;
                uin.mousePressed = false;
                uin.mouseDown = false;  // swallow so a control beneath the bar doesn't also react
            }
            if (!uin.mouseDown) scrollbarDrag_ = false;
        } else {
            scrollbarDrag_ = false;
        }
        if (maxScroll > 0.0f && uin.wheel != 0.0f && uin.hit(wx, wy, ww, wh)) {
            scroll_ = std::clamp(scroll_ - uin.wheel * 40.0f, 0.0f, maxScroll);
            uin.wheel = 0.0f;
        }
        // Re-arm the right-stick horizontal step once it returns near centre (see focusCtrl).
        if (std::abs(uin.pad.rx) < 0.3f) padAxisArmed_ = true;
        // Gamepad: the LEFT STICK (up/down) or the d-pad scrolls a too-tall panel (e.g. the Help
        // reference). Left stick is the discoverable one (S.: "как в меню скролить окно?").
        if (maxScroll > 0.0f && uin.pad.connected) {
            const bool down = uin.pad.dpadDown || uin.pad.dpadDownHeld || uin.pad.ly < -0.5f;
            const bool up = uin.pad.dpadUp || uin.pad.dpadUpHeld || uin.pad.ly > 0.5f;
            if (down) scroll_ = std::min(maxScroll, scroll_ + 12.0f);
            if (up) scroll_ = std::max(0.0f, scroll_ - 12.0f);
        }
        // Touch/drag scroll (S.: on touch there is no wheel/stick -- the Video/General/Help panels were
        // unscrollable and overflowed the screen). Dragging inside the body scrolls it; a drag past a few
        // px swallows the click so buttons under the finger don't fire.
        if (maxScroll > 0.0f) {
            const float bodyTop = wy + ui::kTitleBarH;
            if (uin.mousePressed && uin.hit(wx, bodyTop, ww, wh - ui::kTitleBarH)) {
                scrollDragging_ = true;
                scrollDragLastY_ = uin.mouseY;
                scrollDragMoved_ = 0.0f;
            }
            if (scrollDragging_ && uin.mouseDown) {
                const float dy = static_cast<float>(uin.mouseY - scrollDragLastY_);
                scrollDragLastY_ = uin.mouseY;
                scroll_ = std::clamp(scroll_ - dy, 0.0f, maxScroll);  // natural: drag up -> content up
                scrollDragMoved_ += std::abs(dy);
                if (scrollDragMoved_ > 6.0f) { uin.mousePressed = false; uin.mouseDown = false; selSwallow_ = true; }
            }
            if (!uin.mouseDown) scrollDragging_ = false;
        } else {
            scrollDragging_ = false;
        }
        if (maxScroll <= 0.0f) scroll_ = 0.0f;
        maxScroll_ = maxScroll;
        viewTop_ = wy + ui::kTitleBarH + 6.0f;
        const std::string title = panel_ == 0   ? tr("menu.settings")
                                  : panel_ == 1 ? tr("panel.sound")
                                  : panel_ == 2 ? tr("panel.video")
                                  : panel_ == 4 ? tr("menu.help")
                                  : panel_ == 5 ? tr("menu.gamepad_setup")
                                                : tr("menu.general");
        ui::window(sb, font, wx, wy, ww, wh, title);
        // Scrollbar indicator on the right edge when the panel is taller than the window (S.: "без
        // скроллбара"). Thumb size/position track the visible fraction + scroll offset.
        if (maxScroll > 0.0f) {
            // Reuse the geometry computed above (sbTrackY/sbThumbY already reflect a live drag). Draw the
            // track faint and the thumb wider than before (grabbable), brighter while dragged.
            const float barX = wx + ww - sbW;
            sb.draw(barX, sbTrackY, sbW - 2.0f, sbTrackH, ui::rgba(255, 255, 255, 40));
            sb.draw(barX, sbThumbY, sbW - 2.0f, sbThumbH,
                    scrollbarDrag_ ? ui::rgba(255, 255, 255, 235) : ui::rgba(255, 255, 255, 180));
        }
        const float cx = wx + 14.0f, cw = ww - 28.0f;
        const float cy = wy + ui::kTitleBarH + 6.0f - scroll_;

        // only what is inside the window's body shows and takes clicks; the Back button stands under it
        const float bodyTop0 = wy + ui::kTitleBarH + 1.0f, bodyBot0 = panel_ == 0 ? wy + wh - 3.0f : wy + wh - 44.0f;
        std::optional<ui::ClipBody> clip;
        clip.emplace(sb, uin, wx + 2.0f, bodyTop0, ww - 4.0f - (maxScroll > 0.0f ? sbW : 0.0f), bodyBot0 - bodyTop0);
        rowEnd_ = 0.0f;
        const auto endRows = [&] {
            clip.reset();
            if (panel_ >= 1 && panel_ <= 5) rowsH_[panel_] = rowEnd_ > 0.0f ? rowEnd_ - cy : 0.0f;
        };

        if (panel_ == 0) {
            float ry = cy;
            search_.maxLen = 24;
            search_.update(uin, true);  // typing on the root panel goes to the search
            search_.draw(sb, font, cx, ry, cw, 26.0f, true, clock_, "Search settings...");
            ry += 34.0f;
            if (!search_.value.empty()) {
                static const char* const kPanel[6] = {"", "panel.sound", "panel.video", "menu.general", "", "menu.gamepad_setup"};
                for (const Entry& e : found) {
                    const std::string lbl = e.label + "   (" + tr(kPanel[e.panel]) + ")";
                    if (ui::button(sb, font, uin, cx, ry, cw, 32.0f, lbl.c_str(), 1.1f)) {
                        panel_ = e.panel; selOpen_ = -1; selSwallow_ = true; scroll_ = 0.0f;
                        findLabel_ = e.label;
                        search_.value.clear();
                        search_.caret = 0;
                    }
                    ry += 40.0f;
                }
                if (found.empty()) font.draw(sb, cx, ry + 6.0f, 1.0f, ui::color::kWinTextDim, "Nothing found");
                return open;
            }
            for (const Item& it : topItems) {  // e.g. Resume / Log out (in-game)
                if (ui::button(sb, font, uin, cx, ry, cw, 32.0f, it.label.c_str(), 1.4f) && it.fn) it.fn();
                ry += 40.0f;
            }
            // Entering a sub-panel: swallow the still-held click so it can't fall through onto a
            // slider that happens to sit where the "Setup ..." button was (S.: клик проскакивает в
            // подменю). Cleared globally on mouse-up at the top of draw().
            if (ui::button(sb, font, uin, cx, ry, cw, 32.0f, tr("menu.setup_sound"), 1.4f)) { panel_ = 1; selOpen_ = -1; selSwallow_ = true; }
            ry += 40.0f;
            if (ui::button(sb, font, uin, cx, ry, cw, 32.0f, tr("menu.setup_video"), 1.4f)) { panel_ = 2; selOpen_ = -1; selSwallow_ = true; }
            ry += 40.0f;
            if (ui::button(sb, font, uin, cx, ry, cw, 32.0f, tr("menu.general"), 1.4f)) { panel_ = 3; selOpen_ = -1; selSwallow_ = true; }
            ry += 40.0f;
            if (ui::button(sb, font, uin, cx, ry, cw, 32.0f, tr("menu.help"), 1.4f)) { panel_ = 4; selOpen_ = -1; selSwallow_ = true; }
            ry += 40.0f;
            // GamePad Setup (#102/#115): only offered while in gamepad mode (stick-axis inversion).
            if (app.gamepadMode()) {
                if (ui::button(sb, font, uin, cx, ry, cw, 32.0f, tr("menu.gamepad_setup"), 1.4f)) { panel_ = 5; selOpen_ = -1; selSwallow_ = true; }
                ry += 40.0f;
            }
            if (bottomItems.empty()) {  // no host actions -> a plain Close
                if (ui::button(sb, font, uin, cx, ry, cw, 32.0f, tr("win.close"), 1.4f)) open = false;
            } else {
                for (const Item& it : bottomItems) {  // e.g. Exit
                    if (ui::button(sb, font, uin, cx, ry, cw, 32.0f, it.label.c_str(), 1.4f) && it.fn) it.fn();
                    ry += 40.0f;
                }
            }
            return open;
        }

        if (panel_ == 4) {  // Help: a topic MENU -> a per-topic page (S.: "по кнопкам, как в подменю").
            using smhelp::HLine;
            const char* const* kTopics = smhelp::kTopics;  // content lives at file scope (see smhelp)
            if (helpTopic_ < 0) {  // topic menu
                float ry = cy;
                for (int i = 0; i < smhelp::kTopicCount; ++i) {
                    if (ui::button(sb, font, uin, cx, ry, cw, 34.0f, tr(kTopics[i]), 1.4f)) {
                        helpTopic_ = i; scroll_ = 0.0f; selSwallow_ = true;
                    }
                    ry += 42.0f;
                }
                endRows();
                backButton(app, sb, font, uin, cx, wy + wh - 40.0f, cw);
                return open;
            }
            const HLine* lines = smhelp::lines(helpTopic_);
            const int nLines = smhelp::count(helpTopic_);
            // Fixed topic header (not scrolled), then the clipped/scrolled body below it.
            clip.reset();
            font.draw(sb, cx, wy + ui::kTitleBarH + 4.0f, 1.4f, ui::color::kWinAccent, tr(kTopics[helpTopic_]));
            const float bandTop = wy + ui::kTitleBarH + 28.0f;
            const float bandBot = wy + wh - 46.0f;  // clear of the Back button
            clip.emplace(sb, uin, wx + 2.0f, bandTop, ww - 4.0f, bandBot - bandTop);
            float ry = cy + 28.0f;
            for (int i = 0; i < nLines; ++i) {
                const HLine& h = lines[i];
                float lead = 0.0f, adv = 20.0f, tsc = 1.0f, tx = cx + 6.0f;
                u32 col = ui::color::kWinTextDim;
                if (h.kind == 2) { lead = 4.0f; adv = 22.0f; tsc = 1.15f; tx = cx + 4.0f; col = ui::color::kWinText; }
                ry += lead;
                if (ry + 24.0f >= bandTop && ry <= bandBot) font.draw(sb, tx, ry, tsc, col, tr(h.text));
                ry += adv;
            }
            clip.reset();
            // Back returns to the topic menu (not the root settings).
            if (ui::button(sb, font, uin, cx, wy + wh - 40.0f, cw, 30.0f, tr("menu.back"), 1.4f)) {
                helpTopic_ = -1; scroll_ = 0.0f; selSwallow_ = true;
            }
            return open;
        }

        if (panel_ == 5) {  // GamePad Setup (#102/#115): per-axis stick inversion (S.: DirectInput pads
            // sometimes report an axis flipped -- Vader 5 Pro left-stick X reversed).
            bool lx = app.padInvertLX(), ly = app.padInvertLY(), rx = app.padInvertRX(), ry_ = app.padInvertRY();
            auto toggle = [&](float y, const std::string& label, bool& v) {
                rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, label);
                if (ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, v ? tr("set.on") : tr("set.off"), 1.1f)) {
                    v = !v;
                    app.setPadInvert(lx, ly, rx, ry_);  // persists to game.cfg immediately
                }
            };
            float y = cy;
            rowLabel(font, sb, cx, y, 1.2f, ui::color::kWinText, tr("set.left_stick"));
            y += 24.0f;
            toggle(y, tr("set.invert_x"), lx); y += 30.0f;
            toggle(y, tr("set.invert_y"), ly); y += 30.0f;
            y += 8.0f;
            rowLabel(font, sb, cx, y, 1.2f, ui::color::kWinText, tr("set.right_stick"));
            y += 24.0f;
            toggle(y, tr("set.invert_x"), rx); y += 30.0f;
            toggle(y, tr("set.invert_y"), ry_); y += 30.0f;
            y += 8.0f;
            // Swap strafe/turn between the sticks (S.): turn -> left stick, strafe -> right stick.
            rowLabel(font, sb, cx, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.swap_strafe_turn"));
            if (ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f,
                           app.padSwapTurnStrafe() ? tr("set.on") : tr("set.off"), 1.1f))
                app.setPadSwapTurnStrafe(!app.padSwapTurnStrafe());
            y += 34.0f;
            // Rotate sensitivity slider (S.): 1..10, 10 = current turn speed; lower = slower/finer turns.
            const int sens = app.padRotateSens();
            rowLabel(font, sb, cx, y, 1.1f, ui::color::kWinText, (tr("set.rotate_sens") + " ") + std::to_string(sens));
            const float trackY = y + 18.0f, trackH = 12.0f;
            const float frac = static_cast<float>(sens - 1) / 9.0f;
            ui::panel(sb, cx, trackY, cw, trackH, ui::rgba(0, 0, 0, 70));
            ui::panel(sb, cx, trackY, cw * frac, trackH, ui::rgba(70, 120, 230, 255));
            ui::panel(sb, cx + cw * frac - 3.0f, trackY - 2.0f, 6.0f, trackH + 4.0f, ui::rgba(40, 90, 210, 255));
            if (uin.mouseDown && uin.hit(cx, trackY - 6.0f, cw, trackH + 12.0f)) {
                const float f = std::clamp((static_cast<float>(uin.mouseX) - cx) / cw, 0.0f, 1.0f);
                const int ns = static_cast<int>(std::round(f * 9.0f)) + 1;
                if (ns != sens) app.setPadRotateSens(ns);
            }
            { bool cf; int st; if (focusCtrl(sb, uin, cx, trackY - 4.0f, cw, trackH + 8.0f, cf, st) && st) app.setPadRotateSens(sens + st); }
            y += 34.0f;
            // Vibration (S.): per-event rumble toggles, all default On. ui::button auto-registers with the
            // gamepad nav focus, so no focusCtrl needed here.
            y += 6.0f;
            rowLabel(font, sb, cx, y, 1.2f, ui::color::kWinText, tr("set.vibration"));
            y += 24.0f;
            auto rtoggle = [&](const std::string& label, bool cur, void (Application::*set)(bool)) {
                rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, label);
                if (ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, cur ? tr("set.on") : tr("set.off"), 1.1f))
                    (app.*set)(!cur);
                y += 30.0f;
            };
            rtoggle(tr("set.damage"), app.rumbleDamage(), &Application::setRumbleDamage);
            rtoggle(tr("set.kill"), app.rumbleKill(), &Application::setRumbleKill);
            rtoggle(tr("set.level_up"), app.rumbleLevel(), &Application::setRumbleLevel);
            rtoggle(tr("set.menu_tick"), app.rumbleMenu(), &Application::setRumbleMenu);
            rtoggle(tr("set.death"), app.rumbleDeath(), &Application::setRumbleDeath);
            rtoggle(tr("set.crit_hit"), app.rumbleCrit(), &Application::setRumbleCrit);
            endRows();
            backButton(app, sb, font, uin, cx, wy + wh - 40.0f, cw);
            return open;
        }

        if (panel_ == 1) {  // Sound: Master / BGM / SFX sliders (blue, 5% steps)
            float vals[3] = {app.masterVol(), app.bgmVol(), app.sfxVol()};
            static const char* const lbl[3] = {"set.master", "BGM", "SFX"};
            bool changed = false;
            for (int i = 0; i < 3; ++i) {
                const float ry = cy + static_cast<float>(i) * 46.0f;
                const float trackY = ry + 20.0f, trackH = 12.0f;
                rowLabel(font, sb, cx, ry, 1.1f, ui::color::kWinText,
                          tr(lbl[i]) + ": " +
                              std::to_string(static_cast<int>(std::lround(vals[i] * 100.0f))) + "%");
                ui::panel(sb, cx, trackY, cw, trackH, ui::rgba(0, 0, 0, 70));
                ui::panel(sb, cx, trackY, cw * vals[i], trackH, ui::rgba(70, 120, 230, 255));
                ui::panel(sb, cx + cw * vals[i] - 3.0f, trackY - 2.0f, 6.0f, trackH + 4.0f,
                          ui::rgba(40, 90, 210, 255));
                if (uin.mouseDown && !selSwallow_ && uin.hit(cx, trackY - 6.0f, cw, trackH + 12.0f)) {
                    const float frac = std::clamp((static_cast<float>(uin.mouseX) - cx) / cw, 0.0f, 1.0f);
                    const float snapped = std::round(frac * 20.0f) / 20.0f;
                    if (snapped != vals[i]) { vals[i] = snapped; changed = true; }
                }
                bool cf; int st;
                if (focusCtrl(sb, uin, cx, trackY - 4.0f, cw, trackH + 8.0f, cf, st) && st) {
                    vals[i] = std::clamp(vals[i] + st * 0.05f, 0.0f, 1.0f);
                    changed = true;
                }
            }
            if (changed) { app.setVolumes(vals[0], vals[1], vals[2]); dirty_ = true; }
            if (dirty_ && !uin.mouseDown) { app.saveConfig(); dirty_ = false; }
            endRows();
            backButton(app, sb, font, uin, cx, wy + wh - 40.0f, cw);
            return open;
        }

        // Panels 2 (Video) + 3 (General): dropdown selects.
        static const int kFps[11] = {24, 25, 30, 45, 50, 60, 75, 90, 120, 144, 0};  // 120/144: S. 21.12 (144 Hz)
        int fpsIdx = 2;
        for (int i = 0; i < 11; ++i) if (kFps[i] == app.fpsLimit()) fpsIdx = i;
        static const char* const kMode[2] = {"set.windowed", "set.fullscreen"};
        static const char* const kVs[2] = {"set.enabled", "set.disabled"};
        static const char* const kFpsL[11] = {"24", "25", "30", "45", "50", "60", "75", "90", "120", "144", "set.no_limit"};
        static const char* const kFilt[3] = {"set.disabled", "set.bilinear", "set.trilinear"};
        // Language: the names of core/Languages.hpp; its code goes to game.cfg.
        static const auto kLangName = [] {
            std::array<const char*, kUiLanguageCount> n{};
            for (int li = 0; li < kUiLanguageCount; ++li) n[static_cast<usize>(li)] = kUiLanguages[li].name;
            return n;
        }();
        static const char* const kGm[3] = {"set.kbd_mouse", "set.touchscreen", "set.gamepad"};
        static const char* const kOnOff[2] = {"set.disabled", "set.enabled"};
        struct Sel { const char* label; const char* const* opts; int n; int cur; };
        Sel sels[5];
        int nSel = 0;
        if (panel_ == 2) {
            sels[0] = {"set.video_mode", kMode, 2, app.fullscreen() ? 1 : 0};
            sels[1] = {"set.v_sync", kVs, 2, app.vsyncOn() ? 0 : 1};
            sels[2] = {"FPS-lock", kFpsL, 11, fpsIdx};
            sels[3] = {"set.world_filter", kFilt, 3, app.worldFilter()};
            sels[4] = {"set.objects_filter", kFilt, 3, app.objFilter()};
            nSel = 5;
        } else {
            int langIdx = 0;
            for (int li = 0; li < kUiLanguageCount; ++li)
                if (app.language() == kUiLanguages[li].code) { langIdx = li; break; }
            sels[0] = {"set.language", kLangName.data(), kUiLanguageCount, langIdx};
            sels[1] = {"set.game_mode", kGm, 3, std::clamp(app.gameMode(), 0, 2)};
            sels[2] = {"set.camera_lock", kOnOff, 2, app.cameraLock() ? 1 : 0};
            nSel = 3;
        }
        int newSel[5];
        for (int i = 0; i < nSel; ++i) newSel[i] = sels[i].cur;
        bool changed = false;
        const float boxX = wx + ww * 0.5f - 6.0f, boxW = ww * 0.5f - 8.0f, boxH = 24.0f;
        for (int i = 0; i < nSel; ++i) {
            const float ry = cy + static_cast<float>(i) * rowH;
            rowLabel(font, sb, cx, ry + 6.0f, 1.0f, ui::color::kWinText, tr(sels[i].label));
            ui::panel(sb, boxX, ry + 2.0f, boxW, boxH, ui::color::kWinButton);
            ui::border(sb, boxX, ry + 2.0f, boxW, boxH, ui::rgba(90, 90, 100, 255));
            font.draw(sb, boxX + 6.0f, ry + 6.0f, 1.0f, ui::color::kWinText, tr(sels[i].opts[sels[i].cur]));
            font.draw(sb, boxX + boxW - 12.0f, ry + 6.0f, 1.0f, ui::color::kWinTextDim, "v");
            if (uin.mousePressed && uin.hit(boxX, ry + 2.0f, boxW, boxH)) {
                if (selOpen_ < 0) {
                    selOpen_ = i;
                    // Scroll a long list so the current choice is roughly centred on open.
                    selListScroll_ = std::max(0.0f, static_cast<float>(sels[i].cur - 5) * 22.0f);
                } else if (selOpen_ == i) {
                    selOpen_ = -1;
                }
            }
            // Gamepad: focus the select box; A or d-pad right = next option, d-pad left = previous.
            bool cf; int st;
            if (focusCtrl(sb, uin, boxX, ry + 2.0f, boxW, boxH, cf, st)) {
                const int d = cf ? 1 : st;
                if (d) { newSel[i] = (sels[i].cur + d + sels[i].n) % sels[i].n; changed = true; }
            }
        }
        // Video: brightness/contrast sliders + HDR toggle below the dropdowns (parity with the old
        // in-game menu). selSwallow_ eats the held click after a dropdown pick so it can't drag a
        // slider under the just-closed list (S.: "клик проходит под селектом").
        if (panel_ == 2) {
            if (!uin.mouseDown) selSwallow_ = false;
            const float gy0 = cy + 5.0f * rowH + 6.0f;
            float gv[2] = {app.brightness(), app.contrast()};
            static const char* const kGl[2] = {"set.brightness", "set.contrast"};
            bool gch = false;
            for (int i = 0; i < 2; ++i) {
                const float rowY = gy0 + static_cast<float>(i) * 46.0f;
                const float trackY = rowY + 20.0f, trackH = 12.0f;
                rowLabel(font, sb, cx, rowY, 1.1f, ui::color::kWinText,
                          tr(kGl[i]) + ": " +
                              std::to_string(static_cast<int>(std::lround(gv[i] * 100.0f))) + "%");
                ui::panel(sb, cx, trackY, cw, trackH, ui::rgba(0, 0, 0, 70));
                ui::panel(sb, cx, trackY, cw * gv[i], trackH, ui::rgba(70, 120, 230, 255));
                ui::panel(sb, cx + cw * gv[i] - 3.0f, trackY - 2.0f, 6.0f, trackH + 4.0f,
                          ui::rgba(40, 90, 210, 255));
                if (uin.mouseDown && selOpen_ < 0 && !selSwallow_ &&
                    uin.hit(cx, trackY - 6.0f, cw, trackH + 12.0f)) {
                    const float frac = std::clamp((static_cast<float>(uin.mouseX) - cx) / cw, 0.0f, 1.0f);
                    const float snapped = std::round(frac * 20.0f) / 20.0f;
                    if (snapped != gv[i]) { gv[i] = snapped; gch = true; }
                }
                bool cf; int st;
                if (focusCtrl(sb, uin, cx, trackY - 4.0f, cw, trackH + 8.0f, cf, st) && st) {
                    gv[i] = std::clamp(gv[i] + st * 0.05f, 0.0f, 1.0f);
                    gch = true;
                }
            }
            if (gch) { app.setVideoGrade(gv[0], gv[1]); dirty_ = true; }
            if (dirty_ && !uin.mouseDown) { app.saveConfig(); dirty_ = false; }
            // HDR toggle (#111): render the scene in RGBA16F + ACES tonemap. setHdr persists + stays
            // off if the GPU can't do RGBA16F.
            const float hy = gy0 + 2.0f * 46.0f;
            rowLabel(font, sb, cx, hy, 1.1f, ui::color::kWinText, "HDR");
            if (selOpen_ < 0 &&
                ui::button(sb, font, uin, cx + cw - 90.0f, hy - 4.0f, 90.0f, 26.0f,
                           app.hdr() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setHdr(!app.hdr());
            // Full screen's refresh rate (S. 21.12 «для системы 60, а для игры 144»): the desktop's (borderless) or
            // one the display offers, exclusive; cycles on click
            const float rry = hy + 34.0f;
            {
                const std::vector<int> rates = app.refreshRates();
                const int cur = app.refreshHz();
                rowLabel(font, sb, cx, rry, 1.1f, ui::color::kWinText, tr("set.refresh_rate"));
                const std::string rl = cur > 0 ? std::to_string(cur) + " Hz" : tr("set.refresh_desktop");
                if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 130.0f, rry - 4.0f, 130.0f, 26.0f, rl, 1.2f) &&
                    !rates.empty()) {
                    int next = 0;  // the desktop's after the highest
                    for (int r : rates)
                        if (r > cur) { next = r; break; }
                    app.setRefreshHz(next);
                }
            }
            // 3D render-scale (#111): one control for both directions -- FSR1 upscales below native
            // (performance), SSAA supersamples above native then downsamples (top quality). Cycles
            // Off -> Quality -> Balanced -> Performance -> SSAA 1.5x -> SSAA 2x. setFsr persists.
            // Frames queued ahead of the GPU (S. 21.12 «делай всё»: the present waits): default / 1 / 2 / 3, cycles
            const float fly = rry + 34.0f;
            {
                const int cur = app.frameLatency();
                rowLabel(font, sb, cx, fly, 1.1f, ui::color::kWinText, tr("set.frame_latency"));
                const std::string ll = cur > 0 ? std::to_string(cur) : tr("set.auto");
                if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 130.0f, fly - 4.0f, 130.0f, 26.0f, ll, 1.2f))
                    app.setFrameLatency((cur + 1) % 4);
            }
            const float fy = fly + 34.0f;
            const float f = app.fsr();
            const std::string fl = f >= 1.9f ? "SSAA 2x" : f >= 1.4f ? "SSAA 1.5x"
                             : f >= 0.999f ? tr("set.off") : f >= 0.72f ? tr("set.quality")
                             : f >= 0.58f ? tr("set.balanced") : tr("set.performance");
            rowLabel(font, sb, cx, fy, 1.1f, ui::color::kWinText, tr("set.render_scale"));
            if (selOpen_ < 0 &&
                ui::button(sb, font, uin, cx + cw - 130.0f, fy - 4.0f, 130.0f, 26.0f, fl, 1.2f)) {
                const float nf = f >= 1.9f ? 1.0f : f >= 1.4f ? 2.0f
                                 : f >= 0.999f ? 0.77f : f >= 0.72f ? 0.67f
                                 : f >= 0.58f ? 0.5f : 1.5f;
                app.setFsr(nf);
            }
            // Volumetric light (#117): Off / Glow (soft light halos) / Rays (halos + light shafts from
            // the sun and each local light). Shafts are post-only (best with HDR/render-scale off);
            // Glow's halos work in any mode. Cycles on click. setGodrayMode persists.
            float scaleEnd = fy;
            if (Application::kSceneLook) {  // smaller by itself when the card can't keep up (S. 30.12): on = what is drawn now
                const float asy = fy + 34.0f;
                rowLabel(font, sb, cx, asy, 1.1f, ui::color::kWinText, tr("set.auto_scale"));
                std::string al = tr("set.off");
                if (app.autoScale())
                    al = app.scaleNow() < f - 0.01f ? std::to_string(static_cast<int>(app.scaleNow() * 100.0f + 0.5f)) + "%" : tr("set.on");
                if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, asy - 4.0f, 90.0f, 26.0f, al, 1.2f))
                    app.setAutoScale(!app.autoScale());
                scaleEnd = asy;
            }
            const float gry = scaleEnd + 34.0f;
            const int gm = app.godrayMode();
            const std::string gml = gm == 2 ? tr("set.rays") : gm == 1 ? tr("set.glow") : tr("set.off");
            rowLabel(font, sb, cx, gry, 1.1f, ui::color::kWinText, tr("set.volum_light"));
            if (selOpen_ < 0 &&
                ui::button(sb, font, uin, cx + cw - 90.0f, gry - 4.0f, 90.0f, 26.0f, gml, 1.2f))
                app.setGodrayMode((gm + 1) % 3);
            // Bloom (#bloom): soft glow out of bright areas. On/off, default on. Best with HDR/Render
            // Scale/Volum. Light off (bloom owns the offscreen only when those don't).
            const float bly = gry + 34.0f;
            rowLabel(font, sb, cx, bly, 1.1f, ui::color::kWinText, tr("set.bloom"));
            if (selOpen_ < 0 &&
                ui::button(sb, font, uin, cx + cw - 90.0f, bly - 4.0f, 90.0f, 26.0f,
                           app.bloom() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setBloom(!app.bloom());
            // Ambient occlusion (#ao): depth-only SSAO contact shadows. On/off, default OFF (new;
            // mutually exclusive with Bloom — AO wins when both on; needs sampleable depth).
            const float aoy = bly + 34.0f;
            rowLabel(font, sb, cx, aoy, 1.1f, ui::color::kWinText, tr("set.ambient_occlusion"));
            if (selOpen_ < 0 &&
                ui::button(sb, font, uin, cx + cw - 90.0f, aoy - 4.0f, 90.0f, 26.0f,
                           app.ao() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setAo(!app.ao());
            // Normals (S.): relief from luminance normal maps — Off / x1 / x1.5 / x2, player's
            // choice. Applied live (shader strength), persisted; default x1.5 on real GPUs.
            const float nyy = aoy + 34.0f;
            const float nmv = app.normalsMode();
            const std::string nml = nmv < 0.5f ? tr("set.off") : nmv < 1.25f ? "x1" : nmv < 1.75f ? "x1.5" : "x2";
            rowLabel(font, sb, cx, nyy, 1.1f, ui::color::kWinText, tr("set.normals"));
            if (selOpen_ < 0 &&
                ui::button(sb, font, uin, cx + cw - 90.0f, nyy - 4.0f, 90.0f, 26.0f, nml, 1.2f))
                app.setNormalsMode(nmv < 0.5f ? 1.0f : nmv < 1.25f ? 1.5f : nmv < 1.75f ? 2.0f : 0.0f);
            // Sprite frame interpolation (S.): smoothly tween .act layer transforms between frames.
            // Two independent toggles -- characters/mobs vs effects. Both OFF = the classic snap look.
            // Surface depth and gloss of the ground and the models (S. 25.12); they work on top of Normals
            const float afy = nyy + 34.0f;  // Anisotropic Filtering (S. 30.12)
            rowLabel(font, sb, cx, afy, 1.1f, ui::color::kWinText, tr("set.anisotropic"));
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, afy - 4.0f, 90.0f, 26.0f,
                                           g_anisotropic ? tr("set.on") : tr("set.off"), 1.2f))
                app.setAnisotropic(!g_anisotropic);
            const float sdy = afy + 34.0f;
            rowLabel(font, sb, cx, sdy, 1.1f, ui::color::kWinText, tr("set.surface_depth"));
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, sdy - 4.0f, 90.0f, 26.0f,
                                           g_surfaceDepth ? tr("set.on") : tr("set.off"), 1.2f))
                app.setSurface(!g_surfaceDepth, g_surfaceGloss);
            const float sgy = sdy + 34.0f;
            rowLabel(font, sb, cx, sgy, 1.1f, ui::color::kWinText, tr("set.surface_gloss"));
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, sgy - 4.0f, 90.0f, 26.0f,
                                           g_surfaceGloss ? tr("set.on") : tr("set.off"), 1.2f))
                app.setSurface(g_surfaceDepth, !g_surfaceGloss);
            const float rcy = sgy + 34.0f;
            rowLabel(font, sb, cx, rcy, 1.1f, ui::color::kWinText, tr("set.rocky_cliffs"));
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, rcy - 4.0f, 90.0f, 26.0f,
                                           g_rockyCliffs ? tr("set.on") : tr("set.off"), 1.2f))
                app.setRockyCliffs(!g_rockyCliffs);
            const float cwy = rcy + 34.0f;  // Carved Walls (S. 25.12): real relief within 30 cells
            rowLabel(font, sb, cx, cwy, 1.1f, ui::color::kWinText, tr("set.carved_walls"));
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, cwy - 4.0f, 90.0f, 26.0f,
                                           g_carvedWalls ? tr("set.on") : tr("set.off"), 1.2f))
                app.setCarvedWalls(!g_carvedWalls);
            float lookEnd = cwy;
            if (Application::kSceneLook) {  // S. 30.12
                const int ss = app.sunShadows();
                const float ssy = cwy + 34.0f;
                rowLabel(font, sb, cx, ssy, 1.1f, ui::color::kWinText, tr("set.sun_shadows"));
                if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, ssy - 4.0f, 90.0f, 26.0f, ss < 0 ? tr("set.auto") : ss ? tr("set.on") : tr("set.off"), 1.2f))
                    app.setSunShadows(ss < 0 ? 1 : ss ? 0 : -1);
                const float wly = ssy + 34.0f;
                rowLabel(font, sb, cx, wly, 1.1f, ui::color::kWinText, tr("set.wall_lamps"));
                if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, wly - 4.0f, 90.0f, 26.0f, g_wallLamps ? tr("set.on") : tr("set.off"), 1.2f))
                    app.setWallLamps(!g_wallLamps);
                const float nwy = wly + 34.0f;  // S. 2027-01-01
                rowLabel(font, sb, cx, nwy, 1.1f, ui::color::kWinText, tr("set.night_windows"));
                if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, nwy - 4.0f, 90.0f, 26.0f, g_nightWindows ? tr("set.on") : tr("set.off"), 1.2f))
                    app.setNightWindows(!g_nightWindows);
                const float sry = nwy + 34.0f;
                rowLabel(font, sb, cx, sry, 1.1f, ui::color::kWinText, tr("set.sun_edge"));
                if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, sry - 4.0f, 90.0f, 26.0f, g_sunRim ? tr("set.on") : tr("set.off"), 1.2f))
                    app.setSunRim(!g_sunRim);
                const float fhy = sry + 34.0f;
                rowLabel(font, sb, cx, fhy, 1.1f, ui::color::kWinText, tr("set.far_haze"));
                if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, fhy - 4.0f, 90.0f, 26.0f, g_farHaze ? tr("set.on") : tr("set.off"), 1.2f))
                    app.setFarLook(!g_farHaze, g_farBlur);
                const float fby = fhy + 34.0f;
                rowLabel(font, sb, cx, fby, 1.1f, ui::color::kWinText, tr("set.far_blur"));
                if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, fby - 4.0f, 90.0f, 26.0f, g_farBlur ? tr("set.on") : tr("set.off"), 1.2f))
                    app.setFarLook(g_farHaze, !g_farBlur);
                lookEnd = fby;
            }
            const float ay = lookEnd + 34.0f;
            rowLabel(font, sb, cx, ay, 1.1f, ui::color::kWinText, tr("set.interp_anim"));
            if (selOpen_ < 0 &&
                ui::button(sb, font, uin, cx + cw - 90.0f, ay - 4.0f, 90.0f, 26.0f,
                           app.animInterp() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setAnimInterp(!app.animInterp());
            const float ey = ay + 34.0f;
            rowLabel(font, sb, cx, ey, 1.1f, ui::color::kWinText, tr("set.interp_fx"));
            if (selOpen_ < 0 &&
                ui::button(sb, font, uin, cx + cw - 90.0f, ey - 4.0f, 90.0f, 26.0f,
                           app.fxInterp() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setFxInterp(!app.fxInterp());
            // Water reflections (#water): Off / Light (sky tint) / SSR (half-res planar) / Planar
            // (full-res mirror). Heavier modes default off on mobile/console/WARP. Cycles on click.
            const float wry = ey + 34.0f;
            const int wr = app.waterReflect();
            const std::string wrl = wr == 3 ? tr("set.planar") : wr == 2 ? "SSR" : wr == 1 ? tr("set.light") : tr("set.off");
            rowLabel(font, sb, cx, wry, 1.1f, ui::color::kWinText, tr("set.water_reflect"));
            if (selOpen_ < 0 &&
                ui::button(sb, font, uin, cx + cw - 90.0f, wry - 4.0f, 90.0f, 26.0f, wrl, 1.2f))
                app.setWaterReflect((wr + 1) % 4);
            // Grass (#grass): on/off. Height comes from the Normals level above (x1/x1.5/x2 -> 20/30/40%).
            const float gsy = wry + 34.0f;
            rowLabel(font, sb, cx, gsy, 1.1f, ui::color::kWinText, tr("set.grass"));
            if (selOpen_ < 0 &&
                ui::button(sb, font, uin, cx + cw - 90.0f, gsy - 4.0f, 90.0f, 26.0f,
                           app.grassEnabled() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setGrassEnabled(!app.grassEnabled());
            // Grass Wind (#grasswind): sways the grass blade tips. Default on.
            const float gwy = gsy + 34.0f;
            rowLabel(font, sb, cx, gwy, 1.1f, ui::color::kWinText, tr("set.grass_wind"));
            if (selOpen_ < 0 &&
                ui::button(sb, font, uin, cx + cw - 90.0f, gwy - 4.0f, 90.0f, 26.0f,
                           app.grassWind() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setGrassWind(!app.grassWind());
            // Grass Flowers (#grassflowers): scattered bright flower heads. Default on.
            const float gfy = gwy + 34.0f;
            rowLabel(font, sb, cx, gfy, 1.1f, ui::color::kWinText, tr("set.grass_flowers"));
            if (selOpen_ < 0 &&
                ui::button(sb, font, uin, cx + cw - 90.0f, gfy - 4.0f, 90.0f, 26.0f,
                           app.grassFlowers() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setGrassFlowers(!app.grassFlowers());
            // LOD (#lod, Switch/Android perf): Off / 25 / 40 / 60 / 80 draw radius. Cycles on click.
            const float ly = gfy + 34.0f;
            const int lv = app.lod();
            const std::string ll = lv == 80 ? "80" : lv == 60 ? "60" : lv == 40 ? "40" : lv == 25 ? "25" : tr("set.off");
            rowLabel(font, sb, cx, ly, 1.1f, ui::color::kWinText, "LOD");
            if (selOpen_ < 0 &&
                ui::button(sb, font, uin, cx + cw - 90.0f, ly - 4.0f, 90.0f, 26.0f, ll, 1.2f)) {
                const int nl = lv == 0 ? 25 : lv == 25 ? 40 : lv == 40 ? 60 : lv == 60 ? 80 : 0;
                app.setLod(nl);
            }
            // Ambient / weather particle families (each on/off, default on).
            const float fxWy = ly + 34.0f;
            rowLabel(font, sb, cx, fxWy, 1.1f, ui::color::kWinText, tr("set.weather_fx"));
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, fxWy - 4.0f, 90.0f, 26.0f,
                                           app.fxWeather() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setFxWeather(!app.fxWeather());
            const float fxFy = fxWy + 34.0f;
            rowLabel(font, sb, cx, fxFy, 1.1f, ui::color::kWinText, tr("set.fireflies"));
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, fxFy - 4.0f, 90.0f, 26.0f,
                                           app.fxFireflies() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setFxFireflies(!app.fxFireflies());
            const float fxSy = fxFy + 34.0f;
            rowLabel(font, sb, cx, fxSy, 1.1f, ui::color::kWinText, tr("set.smoke"));
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, fxSy - 4.0f, 90.0f, 26.0f,
                                           app.fxSmoke() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setFxSmoke(!app.fxSmoke());
            const float fxKy = fxSy + 34.0f;
            rowLabel(font, sb, cx, fxKy, 1.1f, ui::color::kWinText, tr("set.sparkle"));
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, fxKy - 4.0f, 90.0f, 26.0f,
                                           app.fxSparkle() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setFxSparkle(!app.fxSparkle());
            // Atmospheric life (#fxlife): wandering butterflies + floating dust motes (open-air maps).
            const float fxBy = fxKy + 34.0f;
            rowLabel(font, sb, cx, fxBy, 1.1f, ui::color::kWinText, tr("set.butterflies"));
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, fxBy - 4.0f, 90.0f, 26.0f,
                                           app.fxButterflies() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setFxButterflies(!app.fxButterflies());
            const float fxMy = fxBy + 34.0f;
            rowLabel(font, sb, cx, fxMy, 1.1f, ui::color::kWinText, tr("set.dust_motes"));
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, fxMy - 4.0f, 90.0f, 26.0f,
                                           app.fxMotes() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setFxMotes(!app.fxMotes());
            // Animated water surface ripple (#waterripples).
            const float wry2 = fxMy + 34.0f;
            rowLabel(font, sb, cx, wry2, 1.1f, ui::color::kWinText, tr("set.water_ripples"));
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, wry2 - 4.0f, 90.0f, 26.0f,
                                           app.waterRipples() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setWaterRipples(!app.waterRipples());
            // Water wake trails (#watertrail): ripple rings under units moving on water. Default on.
            const float wty = wry2 + 34.0f;
            rowLabel(font, sb, cx, wty, 1.1f, ui::color::kWinText, tr("set.water_trails"));
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, wty - 4.0f, 90.0f, 26.0f,
                                           app.fxWaterTrail() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setFxWaterTrail(!app.fxWaterTrail());
            // xBR 4x texture upscale (#xbr): sharper sprites/ground. Default OFF (heavy ~16x memory).
            const float xby = wty + 34.0f;
            rowLabel(font, sb, cx, xby, 1.1f, ui::color::kWinText, "xBR Textures");
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, xby - 4.0f, 90.0f, 26.0f,
                                           app.xbrUpscale() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setXbrUpscale(!app.xbrUpscale());
            // Lazy neural x2 upscale (S. 20.12): PC builds only. While it works an image shows its xBR, then the
            // x2 replaces it; the cache on disk never ages out, its size 90 / 180 / 300 / 600 GB (default 180).
            float upEnd = xby;
            if (app.upscaleEligible()) {
                const float luy = xby + 34.0f;
                rowLabel(font, sb, cx, luy, 1.1f, ui::color::kWinText, tr("set.lazy_upscale"));
                if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, luy - 4.0f, 90.0f, 26.0f,
                                               app.lazyUpscale() ? tr("set.on") : tr("set.off"), 1.2f))
                    app.setLazyUpscale(!app.lazyUpscale());
                // x2 / x4 / x8 (S. 20.12, x8 + x4 default S. 22.12): x4 = the x2 net run twice, x8 three times
                const float usy = luy + 34.0f;
                rowLabel(font, sb, cx, usy, 1.1f, ui::color::kWinText, tr("set.upscale_size"));
                if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, usy - 4.0f, 90.0f, 26.0f,
                                               app.upscaleScale() == 8 ? "x8" : app.upscaleScale() == 4 ? "x4" : "x2", 1.2f))
                    app.setUpscaleScale(app.upscaleScale() == 2 ? 4 : app.upscaleScale() == 4 ? 8 : 2);  // x8: S. 22.12
                const float ucy = usy + 34.0f;
                const int gb = app.upscaleCacheGb();
                rowLabel(font, sb, cx, ucy, 1.1f, ui::color::kWinText, tr("set.upscale_cache"));
                const std::string gbLabel = std::to_string(gb) + " GB";
                if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, ucy - 4.0f, 90.0f, 26.0f, gbLabel.c_str(), 1.2f))
                    app.setUpscaleCacheGb(gb >= 600 ? 90 : gb >= 300 ? 600 : gb >= 180 ? 300 : 180);
                upEnd = ucy;
#if defined(_WIN32)
                // the engine (S. 21.12): Auto / ncnn Vulkan / DirectML; the running one changes after a restart
                const float uey = ucy + 34.0f;
                const int ue = app.upscaleEngine();
                const std::string running = upscale::Service::get().device();
                const bool onDml = running.rfind("DirectML", 0) == 0;
                const bool pending = !running.empty() && ((ue == 2 && !onDml) || (ue == 1 && onDml));
                rowLabel(font, sb, cx, uey, 1.1f, ui::color::kWinText, tr("set.upscale_engine"));
                std::string ul = ue == 2 ? "DirectML" : ue == 1 ? "Vulkan" : tr("set.auto");
                if (ue == 0 && !running.empty()) ul += onDml ? " (DirectML)" : " (Vulkan)";
                if (pending) ul += " *";
                if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 170.0f, uey - 4.0f, 170.0f, 26.0f, ul, 1.1f))
                    app.setUpscaleEngine((ue + 1) % 3);
                if (pending) rowLabel(font, sb, cx, uey + 14.0f, 0.8f, ui::color::kWinText, tr("set.after_restart"));
                upEnd = uey;
#endif
            }
            // MSAA (backbuffer anti-aliasing): Off / x2 / x4, applied live. With Bloom/AO the scene renders
            // into a single-sample offscreen, so MSAA only smooths the UI there (Off on the Switch profile).
            const float msy = upEnd + 34.0f;
            const int ms = app.msaa();
            rowLabel(font, sb, cx, msy, 1.1f, ui::color::kWinText, "MSAA");
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, msy - 4.0f, 90.0f, 26.0f,
                                           ms >= 4 ? "x4" : ms >= 2 ? "x2" : tr("set.off"), 1.2f))
                app.setMsaa(ms >= 4 ? 0 : ms >= 2 ? 4 : 2);
            // Texture Size cap: Full / 2048 / 1024 / 512 / 256 for ground, model and water textures. Cuts
            // texture memory 4x per step down; applies from the next map load (512 on the Switch profile).
            const float tsy = msy + 34.0f;
            const int td = app.texMaxDim();
            rowLabel(font, sb, cx, tsy, 1.1f, ui::color::kWinText, tr("set.texture_size"));
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, tsy - 4.0f, 90.0f, 26.0f,
                                           td == 0 ? tr("set.full") : td >= 2048 ? "2048" : td >= 1024 ? "1024"
                                           : td >= 512 ? "512" : "256", 1.2f))
                app.setTexMaxDim(td == 0 ? 2048 : td >= 2048 ? 1024 : td >= 1024 ? 512 : td >= 512 ? 256 : 0);
            // Character Dye (S. 2026-11-21): hair/clothes dye colours on PCs; off = sprites' own colours (lighter).
            const float cdy = tsy + 34.0f;
            rowLabel(font, sb, cx, cdy, 1.1f, ui::color::kWinText, tr("set.character_dye"));
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, cdy - 4.0f, 90.0f, 26.0f,
                                           app.charDye() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setCharDye(!app.charDye());
            // Renderer (S. 2026-11-23): the graphics backend -- Auto / D3D11 / D3D12 / Vulkan / OpenGL / Metal,
            // only the ones this build and OS offer. Applies on the next start ("restart" shows until then).
            const float rdy = cdy + 34.0f;
            const int rc = app.renderer();
            rowLabel(font, sb, cx, rdy, 1.1f, ui::color::kWinText,
                      rc != app.rendererStarted() ? "Renderer (restart)" : "Renderer");
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, rdy - 4.0f, 90.0f, 26.0f,
                                           RenderDevice::rendererLabel(rc), 1.2f)) {
                int nx = rc;
                for (int i = 0; i < 6; ++i) {
                    nx = (nx + 1) % 6;
                    if (RenderDevice::rendererAvailable(nx)) break;
                }
                app.setRenderer(nx);
            }
            // The info counter (FPS / CPU / RAM / GPU) in the top-left corner (S. 2026-11-23: "можно выключить").
            const float pfy = rdy + 34.0f;
            rowLabel(font, sb, cx, pfy, 1.1f, ui::color::kWinText, "Info counter");
            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 90.0f, pfy - 4.0f, 90.0f, 26.0f,
                                           app.showPerf() ? tr("set.on") : tr("set.off"), 1.2f))
                app.setShowPerf(!app.showPerf());
        }
        if (panel_ == 3) {
            // Scale UI selector (S.): x1 / x1.25 / x1.5 / x2 — enlarges the whole in-game UI.
            {
                const float ry = cy + static_cast<float>(nSel) * rowH + 4.0f;  // BELOW the 3 sels
                rowLabel(font, sb, cx + 8.0f, ry + 4.0f, 1.1f, ui::color::kWinText, tr("set.scale_ui"));  // (Lang/Mode/Cam)
                // Auto (default, S.): derive from screen height (>1500 -> x2, >999 -> x1.5, else x1).
                static const char* const kScaleL[5] = {"set.auto", "x1", "x1.25", "x1.5", "x2"};
                static const float kScaleV[5] = {1.0f, 1.0f, 1.25f, 1.5f, 2.0f};  // [0] unused (Auto)
                int cur = 0;  // 0 = Auto
                if (!app.uiScaleAuto())
                    for (int i = 1; i < 5; ++i)
                        if (std::abs(app.uiScale() - kScaleV[i]) < 0.01f) cur = i;
                if (selOpen_ < 0 &&
                    ui::button(sb, font, uin, cx + cw - 90.0f, ry, 90.0f, 24.0f, tr(kScaleL[cur]), 1.1f)) {
                    const int nx = (cur + 1) % 5;
                    if (nx == 0) app.setUiScaleAuto(true);
                    else app.setUiScale(kScaleV[nx]);  // disables Auto
                }
            }
            // Control mode (#102/#115): manual Keyboard/Gamepad switch. Gamepad auto-enables when a pad
            // connects (or via the prompt) and auto-disables when all pads leave; this forces it either way.
            {
                const float ry = cy + static_cast<float>(nSel) * rowH + 34.0f;  // below Scale UI
                rowLabel(font, sb, cx + 8.0f, ry + 4.0f, 1.1f, ui::color::kWinText, tr("set.control"));
                if (selOpen_ < 0 &&
                    ui::button(sb, font, uin, cx + cw - 110.0f, ry, 110.0f, 24.0f,
                               app.gamepadMode() ? tr("set.gamepad") : tr("set.keyboard"), 1.1f))
                    app.setControlModeUser(!app.gamepadMode());  // kept in game.cfg (S. 19.12)
            }
            // "Quality content" (#71 rework): Texture + Sprite each toggle 1k/4k. Replaces the old
            // "Use content" source switcher. A change applies on the NEXT client start
            // (the patcher re-downloads + remounts). The button shows the EFFECTIVE quality (config value
            // or the platform default); clicking sets an explicit opposite value. Hidden on bundled
            // consoles (base content baked, quality can't change).
            if (!qualityHidden) {
                const float uy0 = cy + static_cast<float>(nSel) * rowH + 70.0f;  // under Scale UI + Control
                rowLabel(font, sb, cx, uy0, 1.2f, ui::color::kWinText, tr("set.quality_content"));
                const std::string cpid = contentPlatformId();
                auto qualityRow = [&](int i, const std::string& label, const std::string& cfgVal, bool isSprite,
                                      void (Application::*setter)(const std::string&)) {
                    const float rowY = uy0 + 26.0f + static_cast<float>(i) * 30.0f;
                    rowLabel(font, sb, cx + 8.0f, rowY + 2.0f, 1.0f, ui::color::kWinText, label);
                    const std::string eff = resolveQuality(cfgVal, cpid, isSprite);  // "1k"/"2k"/"4k" (sprites default 1k)
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 90.0f, rowY - 2.0f, 90.0f, 24.0f,
                                   eff.c_str(), 1.1f))
                        // persisted; textures 1k <-> 4k, sprites 1k <-> 2k: 1k is the original content, sprites
                        // above it only as the 2k WebP pack, textures only as the 4k one (S. 2026-12-16: "уберём
                        // загрузку 2к текстур"; 2026-11-23: "убери из спрайтов 4к вариант")
                        (app.*setter)(eff != "1k" ? "1k" : isSprite ? "2k" : "4k");
                };
                qualityRow(0, tr("set.texture"), app.textureQuality(), /*isSprite=*/false, &Application::setTextureQuality);
                qualityRow(1, tr("set.sprite"), app.spriteQuality(), /*isSprite=*/true, &Application::setSpriteQuality);
            }
            // Camera control (S.: "настройка камеры"): RMB-drag orbit options. Invert X/Y flip the drag
            // axes; "Lock Y" freezes the pitch and only turns the camera (azimuth) while Ctrl/Shift is held.
            {
                const float baseY = cy + static_cast<float>(nSel) * rowH + (qualityHidden ? 64.0f : 160.0f);
                rowLabel(font, sb, cx, baseY, 1.2f, ui::color::kWinText, tr("set.camera"));
                bool ix = app.mouseInvertX(), iy = app.mouseInvertY(), lky = app.mouseLockY();
                auto ctoggle = [&](float y, const std::string& label, bool& v) {
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, label);
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, v ? tr("set.on") : tr("set.off"), 1.1f)) {
                        v = !v;
                        app.setMouseLook(ix, iy, lky);  // persists to game.cfg immediately
                    }
                };
                float y = baseY + 24.0f;
                ctoggle(y, tr("set.invert_x"), ix); y += 30.0f;
                ctoggle(y, tr("set.invert_y"), iy); y += 30.0f;
                ctoggle(y, tr("set.lock_y_ctrl_shift"), lky); y += 30.0f;
                {
                    bool sm = app.mouseSmooth();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.mouse_smooth"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, sm ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setMouseSmooth(!sm);
                    y += 30.0f;
                }
                {
                    const bool scm = app.smoothCamera();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.smooth_camera"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, scm ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setSmoothCamera(!scm);
                    y += 30.0f;
                }
                {   // models between the camera and the player fade (S. 20.12: a player asked to turn it off)
                    const bool cf = app.cameraFade();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.camera_fade"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, cf ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setCameraFade(!cf);
                    y += 30.0f;
                }
                {   // Quick Spell (/q1 /q2; S. 21.12: options, off by default)
                    const bool q1 = app.quickSpell();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.quickspell"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, q1 ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setQuickSpell(!q1);
                    y += 30.0f;
                    const bool q2 = app.quickSpell2();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.quickspell2"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, q2 ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setQuickSpell2(!q2);
                    y += 30.0f;
                }
                {
                    const bool nc = app.noviceCard();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.novice_card"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, nc ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setNoviceCard(!nc);
                    y += 30.0f;
                }
                {
                    bool rc = app.redCell();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.red_cell"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, rc ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setRedCell(!rc);
                    y += 30.0f;
                }
                {
                    static const char* kDmgStyle[3] = {"set.dmg_style_game", "set.dmg_style_outline", "set.dmg_style_gold"};
                    const int ds = app.dmgStyle();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.dmg_style"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 110.0f, y, 110.0f, 24.0f, tr(kDmgStyle[ds]), 1.1f))
                        app.setDmgStyle((ds + 1) % 3);  // click cycles Game -> Outline -> Gold
                    y += 30.0f;
                }
                {  // uaRO-HD damage numbers: 12K, no MISS, opacity, motion
                    const bool sh = app.dmgShort();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.dmg_short"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, sh ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setDmgShort(!sh);
                    y += 30.0f;
                    const bool nm = app.dmgNoMiss();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.dmg_nomiss"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, nm ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setDmgNoMiss(!nm);
                    y += 30.0f;
                    const int al = app.dmgAlpha();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.dmg_alpha"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, std::to_string(al) + "%", 1.1f))
                        app.setDmgAlpha(al >= 100 ? 30 : al + 10);  // click cycles 30 -> 40 ... -> 100 -> 30
                    y += 30.0f;
                    static const char* kMotion[4] = {"set.dmg_style_game", "set.dmg_motion_up", "set.dmg_motion_side",
                                                      "set.dmg_motion_scatter"};
                    const int mo = app.dmgMotion();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.dmg_motion"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 110.0f, y, 110.0f, 24.0f, tr(kMotion[mo]), 1.1f))
                        app.setDmgMotion((mo + 1) % 4);
                    y += 30.0f;
                }
                {  // uaRO-HD Tab rules (walk mode)
                    const bool t1 = app.tabNotOthers(), t2 = app.tabSkipPlants(), t3 = app.tabMvpFirst();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.tab_not_others"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, t1 ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setTabNotOthers(!t1);
                    y += 30.0f;
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.tab_skip_plants"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, t2 ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setTabSkipPlants(!t2);
                    y += 30.0f;
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.tab_mvp_first"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, t3 ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setTabMvpFirst(!t3);
                    y += 30.0f;
                    const bool t4 = app.tabSkipPassive(), t5 = app.nextAfterKill();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.tab_skip_passive"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, t4 ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setTabSkipPassive(!t4);
                    y += 30.0f;
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.next_after_kill"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, t5 ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setNextAfterKill(!t5);
                    y += 30.0f;
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.heal_lowest"));
                    if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f,
                                                   app.healLowest() ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setHealLowest(!app.healLowest());
                    y += 30.0f;
                    {  // uaRO-HD names over everyone, a switch each kind
                        static const char* kKeys[4] = {"set.names_mobs", "set.names_npcs", "set.names_players",
                                                       "set.names_companions"};
                        for (int b = 0; b < 4; ++b) {
                            const u8 bit = static_cast<u8>(1u << b);
                            const bool on = (app.allNames() & bit) != 0;
                            rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr(kKeys[b]));
                            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f,
                                                           on ? tr("set.on") : tr("set.off"), 1.1f))
                                app.setAllNames(static_cast<u8>(app.allNames() ^ bit));
                            y += 30.0f;
                        }
                    }
                    {  // uaRO-HD bars over the heads, a switch each part
                        static const char* kKeys[5] = {"set.bars_mine", "set.bars_party", "set.bars_numbers",
                                                       "set.bars_ticks", "set.bars_hide_full"};
                        for (int b = 0; b < 5; ++b) {
                            const u8 bit = static_cast<u8>(1u << b);
                            const bool on = (app.overheadBars() & bit) != 0;
                            rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr(kKeys[b]));
                            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f,
                                                           on ? tr("set.on") : tr("set.off"), 1.1f))
                                app.setOverheadBars(static_cast<u8>(app.overheadBars() ^ bit));
                            y += 30.0f;
                        }
                    }
                    {  // uaRO-HD target card extras
                        static const char* kKeys[2] = {"set.card_hits", "set.card_boss"};
                        for (int b = 0; b < 2; ++b) {
                            const u8 bit = static_cast<u8>(1u << b);
                            const bool on = (app.cardExtras() & bit) != 0;
                            rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr(kKeys[b]));
                            if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f,
                                                           on ? tr("set.on") : tr("set.off"), 1.1f))
                                app.setCardExtras(static_cast<u8>(app.cardExtras() ^ bit));
                            y += 30.0f;
                        }
                    }
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.party_frames"));
                    if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f,
                                                   app.partyFrames() ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setPartyFrames(!app.partyFrames());
                    y += 30.0f;
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.equip_compare"));
                    if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f,
                                                   app.equipCompare() ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setEquipCompare(!app.equipCompare());
                    y += 30.0f;
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.exp_numbers"));
                    if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f,
                                                   app.expNumbers() ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setExpNumbers(!app.expNumbers());
                    y += 30.0f;
                }
                {  // memory limits (S. 17.12): Max = 95 % of the PC's RAM / the GPU's memory, or 65 / 35 / 20 %
                    auto pctText = [&](int pct, double totalBytes) {
                        char b[64];
                        const std::string head = pct >= 95 ? tr("set.mem_max") + " (95%)" : std::to_string(pct) + "%";
                        if (totalBytes > 0)
                            std::snprintf(b, sizeof(b), "%s  %.1f GB", head.c_str(), totalBytes * pct / 100.0 / 1073741824.0);
                        else
                            std::snprintf(b, sizeof(b), "%s", head.c_str());
                        return std::string(b);
                    };
                    auto nextPct = [](int p) { return p >= 95 ? 65 : p >= 65 ? 35 : p >= 35 ? 20 : 95; };
                    const MemInfo mi = readMemInfo();
                    const bgfx::Stats* st = bgfx::getStats();
                    const double ramTotal = mi.totalKb > 0 ? static_cast<double>(mi.totalKb) * 1024.0 : 0.0;
                    const double vramTotal = st && st->gpuMemoryMax > 0 ? static_cast<double>(st->gpuMemoryMax) : 0.0;
                    // BC1/BC3 map textures (S. 17.12): from the next map load
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.tex_compress"));
                    if (selOpen_ < 0 && ui::button(sb, font, uin, cx + cw - 170.0f, y, 170.0f, 24.0f,
                                                   app.texCompress() ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setTexCompress(!app.texCompress());
                    y += 30.0f;
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.max_ram"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 170.0f, y, 170.0f, 24.0f, pctText(app.maxRamPct(), ramTotal), 1.1f))
                        app.setMaxRamPct(nextPct(app.maxRamPct()));
                    y += 30.0f;
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.max_vram"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 170.0f, y, 170.0f, 24.0f, pctText(app.maxVramPct(), vramTotal), 1.1f))
                        app.setMaxVramPct(nextPct(app.maxVramPct()));
                    y += 30.0f;
                }
                {
                    const bool pmk = app.partyMarks();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.party_marks"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, pmk ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setPartyMarks(!pmk);
                    y += 30.0f;
                }
                {
                    const bool sr = app.serverPosRing();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.server_ring"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, sr ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setServerPosRing(!sr);
                    y += 30.0f;
                }
                {
                    const bool mc = app.mobCastNames();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.mob_casts"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, mc ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setMobCastNames(!mc);
                    y += 30.0f;
                }
                {
                    const bool ck = app.clockUnderMinimap();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.clock"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, ck ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setClockUnderMinimap(!ck);
                    y += 30.0f;
                }
                {
                    const bool pb = app.partyBuffs();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.party_buffs"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, pb ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setPartyBuffs(!pb);
                    y += 30.0f;
                }
                {
                    const bool sc = app.skillOnCursor();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.skill_cursor"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, sc ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setSkillOnCursor(!sc);
                    y += 30.0f;
                }
                {
                    const bool sw = app.seamlessWarp();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.seamless_warp"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, sw ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setSeamlessWarp(!sw);
                    y += 30.0f;
                }
                if (app.warpPrefetchAvailable()) {  // neighbour maps beside this one (S. 16.12: off for weak PCs)
                    const bool np = app.warpPrefetchOn();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.neighbour_maps"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, np ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setWarpPrefetch(!np);
                    y += 30.0f;
                }
                {
                    const bool fp = app.footprints();
                    rowLabel(font, sb, cx + 16.0f, y + 4.0f, 1.1f, ui::color::kWinText, tr("set.footprints"));
                    if (selOpen_ < 0 &&
                        ui::button(sb, font, uin, cx + cw - 70.0f, y, 70.0f, 24.0f, fp ? tr("set.on") : tr("set.off"), 1.1f))
                        app.setFootprints(!fp);
                    y += 30.0f;
                }
            }
        }
        endRows();
        backButton(app, sb, font, uin, cx, wy + wh - 40.0f, cw);
        if (selOpen_ >= 0 && selOpen_ < nSel) {
            const int i = selOpen_;
            const float ry = cy + static_cast<float>(i) * rowH;
            const float listY = ry + 2.0f + boxH;
            const int n = sels[i].n;
            const float rowHt = 22.0f;
            // Long lists (e.g. the 31-language selector) scroll inside a fixed viewport so they never
            // run off the screen; short lists render whole. Wheel over the list drives the offset.
            const int kMaxVis = 12;
            const bool scrollable = n > kMaxVis;
            const int vis = scrollable ? kMaxVis : n;
            if (scrollable) {
                const float maxOff = static_cast<float>(n - vis) * rowHt;
                if (uin.wheel != 0.0f && uin.hit(boxX, listY, boxW, static_cast<float>(vis) * rowHt)) {
                    selListScroll_ = std::clamp(selListScroll_ - uin.wheel * rowHt * 2.0f, 0.0f, maxOff);
                    uin.wheel = 0.0f;  // don't let it zoom the camera / scroll the panel
                }
                selListScroll_ = std::clamp(selListScroll_, 0.0f, maxOff);
            } else {
                selListScroll_ = 0.0f;
            }
            const int first = static_cast<int>(selListScroll_ / rowHt);
            for (int v = 0; v < vis; ++v) {
                const int j = first + v;
                if (j >= n) break;
                const float oy = listY + static_cast<float>(v) * rowHt;
                const bool ov = uin.hit(boxX, oy, boxW, rowHt);
                ui::panel(sb, boxX, oy, boxW, rowHt, ov ? ui::color::kWinButtonHi : ui::color::kWinButton);
                ui::border(sb, boxX, oy, boxW, rowHt, ui::rgba(90, 90, 100, 160));
                if (j == sels[i].cur)  // mark the current choice
                    ui::border(sb, boxX, oy, boxW, rowHt, ui::rgba(120, 200, 120, 220));
                font.draw(sb, boxX + 6.0f, oy + 4.0f, 1.0f, ui::color::kWinText, tr(sels[i].opts[j]));
                if (uin.mousePressed && ov) {
                    newSel[i] = j;
                    selOpen_ = -1;
                    changed = true;
                    selSwallow_ = true;  // swallow the held click so it can't drag the slider under it
                }
            }
        }
        if (changed) {
            if (panel_ == 2)
                app.setVideo(newSel[0] == 1, newSel[1] == 0, kFps[std::clamp(newSel[2], 0, 10)], newSel[3],
                             newSel[4]);
            else
                app.setGeneral(kUiLanguages[newSel[0]].code, newSel[1], newSel[2] == 1);
            app.saveConfig();
        }
        return open;
    }

private:
    // Search (S. 2026-11-23, from uaRO HD): a field on the root panel; a result opens its panel scrolled to the
    // row, which flashes. Rows are found by their label as drawn (rowLabel), so the search follows the layout.
    ui::TextField search_;
    std::string findLabel_;     // the row to scroll to once its panel draws
    std::string flashLabel_;    // the row that flashes
    double flashUntil_ = 0.0;
    double clock_ = 0.0;
    float maxScroll_ = 0.0f, viewTop_ = 0.0f;
    float rowEnd_ = 0.0f;    // the lowest row's end this frame
    float rowsH_[6] = {};    // each panel's rows, their full height
    struct Entry {
        int panel;
        std::string label;  // as drawn (the UI language)
        std::string en;     // its English name: found from any language (S. 20.12)
    };
    // Case-insensitive in every script (S. 20.12 «нечувствительно к регистру»).
    static std::string lowerA(const std::string& v) { return foldCase(v); }
    // The English text of a UI key, whatever the UI language (the embedded en table, read once).
    static std::string enText(const char* key) {
        static const Lang en = [] {
            Lang l;
            std::size_t sz = 0;
            if (const char* t = embedded_text("en", sz)) l.load(std::string(t, sz));
            return l;
        }();
        return en.tr(key);
    }
    std::vector<Entry> searchIndex(Application& app) const {
        std::vector<Entry> e;
        for (const char* k : {"set.master"}) e.push_back({1, tr(k), enText(k)});
        e.push_back({1, "BGM"});
        e.push_back({1, "SFX"});
        for (const char* k : {"set.video_mode", "set.v_sync"}) e.push_back({2, tr(k), enText(k)});
        e.push_back({2, "FPS-lock"});
        for (const char* k : {"set.world_filter", "set.objects_filter", "set.brightness", "set.contrast"}) e.push_back({2, tr(k), enText(k)});
        e.push_back({2, "HDR"});
        for (const char* k : {"set.render_scale", "set.volum_light", "set.bloom", "set.ambient_occlusion", "set.normals",
                              "set.anisotropic", "set.surface_depth", "set.surface_gloss", "set.rocky_cliffs", "set.carved_walls",
                              "set.interp_anim", "set.interp_fx", "set.water_reflect", "set.grass", "set.grass_wind",
                              "set.grass_flowers"})
            e.push_back({2, tr(k), enText(k)});
        if (Application::kSceneLook)
            for (const char* k : {"set.auto_scale", "set.sun_shadows", "set.wall_lamps", "set.night_windows", "set.sun_edge", "set.far_haze", "set.far_blur"})
                e.push_back({2, tr(k), enText(k)});
        e.push_back({2, "LOD"});
        for (const char* k : {"set.weather_fx", "set.fireflies", "set.smoke", "set.sparkle", "set.butterflies",
                              "set.dust_motes", "set.water_ripples", "set.water_trails"})
            e.push_back({2, tr(k), enText(k)});
        e.push_back({2, "xBR Textures"});
        if (app.upscaleEligible())  // findable by search too (S. 20.12 could not find it)
            for (const char* k : {"set.lazy_upscale", "set.upscale_size", "set.upscale_cache"}) e.push_back({2, tr(k), enText(k)});
        e.push_back({2, "MSAA"});
        for (const char* k : {"set.texture_size", "set.character_dye"}) e.push_back({2, tr(k), enText(k)});
        e.push_back({2, "Renderer"});
        e.push_back({2, "Info counter"});
        for (const char* k : {"set.language", "set.game_mode", "set.camera_lock", "set.scale_ui", "set.control",
                              "set.quality_content", "set.camera", "set.mouse_smooth", "set.smooth_camera", "set.camera_fade", "set.novice_card", "set.red_cell",
                              "set.dmg_style", "set.dmg_short", "set.dmg_nomiss", "set.dmg_alpha", "set.dmg_motion",
                              "set.tab_not_others", "set.tab_skip_plants", "set.tab_mvp_first", "set.tab_skip_passive", "set.next_after_kill", "set.heal_lowest", "set.names_mobs", "set.names_npcs", "set.names_players", "set.names_companions", "set.bars_mine", "set.bars_party", "set.bars_numbers", "set.bars_ticks", "set.bars_hide_full", "set.card_hits", "set.card_boss", "set.party_frames", "set.equip_compare", "set.exp_numbers", "set.tex_compress", "set.max_ram", "set.max_vram", "set.party_marks", "set.server_ring", "set.mob_casts", "set.clock", "set.party_buffs", "set.skill_cursor", "set.seamless_warp", "set.neighbour_maps", "set.footprints"})
            e.push_back({3, tr(k), enText(k)});
        if (app.gamepadMode())
            for (const char* k : {"set.left_stick", "set.right_stick", "set.swap_strafe_turn", "set.rotate_sens", "set.vibration"})
                e.push_back({5, tr(k), enText(k)});
        return e;
    }
    // A settings row's label: drawn, found by the search, flashed.
    void rowLabel(Font& font, SpriteBatch& sb, float x, float y, float sc, u32 col, const std::string& text) {
        const std::string lt = lowerA(text);
        if (!findLabel_.empty() && lt.rfind(lowerA(findLabel_), 0) == 0) {
            scroll_ = std::clamp(scroll_ + (y - viewTop_) - 40.0f, 0.0f, maxScroll_);
            flashLabel_ = findLabel_;
            flashUntil_ = clock_ + 2.0;
            findLabel_.clear();
        }
        if (!flashLabel_.empty() && clock_ < flashUntil_ && lt.rfind(lowerA(flashLabel_), 0) == 0) {
            const float a = static_cast<float>(flashUntil_ - clock_) / 2.0f;
            ui::panel(sb, x - 6.0f, y - 4.0f, font.width(text, sc) + 12.0f, font.lineHeight(sc) + 8.0f,
                      ui::rgba(243, 198, 83, static_cast<u8>(90.0f * a)));
        }
        font.draw(sb, x, y, sc, col, text);
        rowEnd_ = std::max(rowEnd_, y + 40.0f);  // with what hangs under a label: a slider
    }
    int panel_ = 0;     // 0 root, 1 sound, 2 video, 3 general, 4 help, 5 gamepad setup
    int helpTopic_ = -1;  // Help sub-page: -1 = topic list, 0 Video, 1 Keyboard, 2 Gamepad (S.)
    float scroll_ = 0.0f;  // wheel-scroll offset when a panel is taller than the screen (S.)
    bool scrollDragging_ = false;   // a touch/mouse drag inside a too-tall panel is scrolling it
    int scrollDragLastY_ = 0;       // last mouse Y during a scroll-drag
    float scrollDragMoved_ = 0.0f;  // accumulated drag distance (to tell a scroll from a tap)
    bool scrollbarDrag_ = false;    // the vertical scrollbar THUMB is being dragged (S.: "сам ползунок")
    float scrollbarGrab_ = 0.0f;    // cursor offset within the thumb at grab time, so it doesn't jump
    int selOpen_ = -1;  // open dropdown index in the video/general panel
    float selListScroll_ = 0.0f;  // wheel-scroll offset for a long open dropdown (language list)
    bool selSwallow_ = false;  // eat the held click after a dropdown pick (slider-under-list guard)
    bool dirty_ = false;

    void backButton(Application&, SpriteBatch& sb, Font& font, InputState& uin, float x, float y, float w) {
        if (ui::button(sb, font, uin, x, y, w, 30.0f, tr("menu.back"), 1.4f) && selOpen_ < 0) {
            panel_ = 0;
            selOpen_ = -1;
        }
    }

    // Gamepad focus for a non-button control (slider / dropdown): register the rect, draw the magenta
    // ring when focused, and report focus + confirm (A) + a d-pad left/right step. Makes the ESC-menu
    // sliders and selects reachable by the pad (S.: "фокус на ползунки/селекты не наводятся").
    bool padAxisArmed_ = true;  // right-stick horizontal re-armed (returned near centre) for a fresh step

    bool focusCtrl(SpriteBatch& sb, InputState& uin, float x, float y, float w, float h,
                   bool& confirm, int& step) {
        confirm = false;
        step = 0;
        if (!ui::nav().enabled) return false;
        const ui::Nav::R r{x, y, w, h};
        ui::nav().widgets.push_back(r);
        if (ui::nav().fx < 0.0f || !ui::nav().contains(r)) return false;
        ui::border(sb, x - 4.0f, y - 4.0f, w + 8.0f, h + 8.0f, ui::rgba(255, 0, 255, 255));
        confirm = ui::nav().confirm;
        // Adjust the focused control with the RIGHT STICK left/right (settings list is vertical, so the
        // stick's vertical moves focus and its horizontal tunes), the d-pad L/R, OR the left/right FACE
        // buttons X/B (S.: "продублируем на лицевые кнопки левую и правую"). West = -, East = +. The
        // stick is analog -> one step per flick via padAxisArmed_ (re-armed near centre in draw()).
        if (uin.pad.west) step = -1;
        else if (uin.pad.east) step = 1;
        else if (uin.pad.dpadLeft) step = -1;
        else if (uin.pad.dpadRight) step = 1;
        else if (padAxisArmed_ && uin.pad.rx > 0.6f) { step = 1; padAxisArmed_ = false; }
        else if (padAxisArmed_ && uin.pad.rx < -0.6f) { step = -1; padAxisArmed_ = false; }
        return true;
    }
};

}  // namespace uaro
