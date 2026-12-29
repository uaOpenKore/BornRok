#include "ui/Widgets.hpp"

#include "core/TextCaret.hpp"

#include <algorithm>
#include <cmath>

#include "core/text/Bidi.hpp"
#include "render/SpriteBatch.hpp"
#include "ui/Font.hpp"
#include "ui/UiStyle.hpp"

namespace uaro::ui {

// S. 18.12 ("рамки квадратные ... всё скруглить"): every box from 10 px up is drawn with rounded corners --
// panels, outlines, tabs, slots, rows. Thin lines and bars (either side under 10 px) stay square, so dividers,
// HP/SP/cast bars and underlines are unchanged.
static float boxRadius(float w, float h) {
    if (w < 10.0f || h < 10.0f) return 0.0f;
    return std::min(4.0f, std::min(w, h) * 0.25f);
}

void panel(SpriteBatch& sb, float x, float y, float w, float h, u32 abgr) {
    const float r = boxRadius(w, h);
    if (r > 0.0f) style::roundedFill(sb, x, y, w, h, r, abgr);
    else sb.draw(x, y, w, h, abgr);
}

void border(SpriteBatch& sb, float x, float y, float w, float h, u32 abgr, float t) {
    const float r = boxRadius(w, h);
    if (r > 0.0f) { style::roundedRing(sb, x, y, w, h, r, t, abgr); return; }
    sb.draw(x, y, w, t, abgr);              // top
    sb.draw(x, y + h - t, w, t, abgr);      // bottom
    sb.draw(x, y, t, h, abgr);              // left
    sb.draw(x + w - t, y, t, h, abgr);      // right
}

namespace {
constexpr float kAquaRadius = 7.0f;                       // window corner radius
constexpr u32 kTitleLine = rgba(0x82, 0x94, 0xC8, 200);  // the line under a title bar
// Ramps sampled from the classic skin (top -> bottom).
constexpr u32 kRoTitle[] = {rgba(0xB3, 0xC1, 0xDD), rgba(0xAB, 0xBC, 0xE0), rgba(0xB8, 0xCA, 0xF1),
                            rgba(0xC8, 0xDD, 0xF8), rgba(0xD2, 0xEA, 0xFC)};                          // titlebar_mid
constexpr u32 kRoBtn[] = {rgba(0xFF, 0xFF, 0xFF), rgba(0xF2, 0xF2, 0xF2), rgba(0xE4, 0xE4, 0xE6),
                          rgba(0xD8, 0xD8, 0xDC)};                                                    // mesbtn
constexpr u32 kRoBtnHi[] = {rgba(0xFF, 0xFF, 0xFF), rgba(0xE6, 0xF3, 0xFC), rgba(0xD3, 0xEB, 0xF8),
                            rgba(0xC0, 0xDC, 0xF6)};                                                  // sys_close_on
constexpr u32 kRoBtnBlue[] = {rgba(0x9C, 0xB3, 0xE3), rgba(0x82, 0x9F, 0xDC), rgba(0x67, 0x8B, 0xD4),
                              rgba(0x53, 0x75, 0xC0)};                                                // dialog_btn0
constexpr u32 kRoClose[] = {rgba(0xDF, 0xE7, 0xF6), rgba(0xC3, 0xCF, 0xE8), rgba(0xB7, 0xC8, 0xEB)}; // sys_close_off
}  // namespace

void frame(SpriteBatch& sb, float x, float y, float w, float h) {
    style::shadow(sb, x, y, w, h, kAquaRadius);
    style::roundedFill(sb, x, y, w, h, kAquaRadius, color::kWinBody);
    style::roundedRing(sb, x, y, w, h, kAquaRadius, 1.0f, color::kWinRing);
}

void frameBody(SpriteBatch& sb, float x, float y, float w, float h, float th) {
    style::windowBody(sb, x, y, w, h, th, kAquaRadius, color::kWinBody, 1.0f, color::kWinRing, kTitleLine);
}

static void roTitle(SpriteBatch& sb, const Font& font, float x, float y, float w, float th, const std::string& title) {
    style::gradient(sb, x, y, w, th, kAquaRadius, kRoTitle, 5, /*topOnly=*/true);
    if (!title.empty()) {
        const float sc = th >= 22.0f ? 1.1f : 1.0f;
        font.draw(sb, x + 10.0f, y + (th - 8.0f * sc) * 0.5f - 1.0f, sc, color::kWinText, title);
    }
}

float frameTitled(SpriteBatch& sb, const Font& font, float x, float y, float w, float h, float th,
                  const std::string& title) {
    roTitle(sb, font, x, y, w, th, title);
    frameBody(sb, x, y, w, h, th);
    return y + th + 6.0f;
}

bool closeButton(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, float size) {
    return glyphButton(sb, font, in, x, y, size, "\xC3\x97");  // U+00D7 multiplication sign
}

bool windowClose(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, float w, float th) {
    return closeButton(sb, font, in, x + w - kCloseSize - kCloseMargin, y + (th - kCloseSize) * 0.5f, kCloseSize);
}

bool glyphButton(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, float size,
                 const char* glyph) {
    const bool hov = in.hit(x, y, size, size);
    const float d = std::max(9.0f, size - 4.0f);  // the RO close box, centred in the hit box
    const float bx = x + (size - d) * 0.5f, by = y + (size - d) * 0.5f;
    if (hov) style::gradient(sb, bx, by, d, d, 2.5f, kRoBtnHi, 4);
    else style::gradient(sb, bx, by, d, d, 2.5f, kRoClose, 3);
    style::roundedRing(sb, bx, by, d, d, 2.5f, 1.0f, rgba(0x29, 0x43, 0x79, 230));
    // x / - / + are drawn as bars, exactly centred in the box (S. 18.12: «крестик не по центру кнопки» -- the
    // font's multiplication sign sits on its own baseline, not on the box centre)
    const std::string g = glyph ? glyph : "";
    const float cx = bx + d * 0.5f, cy = by + d * 0.5f, len = d * 0.62f, th = std::max(1.5f, d * 0.14f);
    if (g == "\xC3\x97") {
        sb.drawRotated(cx, cy, len, th, 0.785398f, color::kAquaClose, sb.whiteTexture());
        sb.drawRotated(cx, cy, len, th, -0.785398f, color::kAquaClose, sb.whiteTexture());
    } else if (g == "\xE2\x80\x93" || g == "-" || g == "+") {
        const float l = d * 0.56f;
        sb.draw(cx - l * 0.5f, cy - th * 0.5f, l, th, color::kAquaClose);
        if (g == "+") sb.draw(cx - th * 0.5f, cy - l * 0.5f, th, l, color::kAquaClose);
    } else {
        const float sc = d / 13.0f;
        font.draw(sb, bx + (d - font.width(g, sc)) * 0.5f, by + (d - 8.0f * sc) * 0.5f - 1.0f, sc, color::kAquaClose, g);
    }
    bool clicked = hov && in.mousePressed;
    if (nav().enabled) {
        Nav& n = nav();
        n.widgets.push_back({x, y, size, size});
        if (n.fx >= 0.0f && n.contains({x, y, size, size})) {
            border(sb, x - 4.0f, y - 4.0f, size + 8.0f, size + 8.0f, rgba(255, 0, 255, 255));
            if (n.confirm) clicked = true;
        }
    }
    if (clicked) markButtonClicked();
    return clicked;
}

bool titleBar(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, float w, float th,
              const std::string& title, bool closeX) {
    roTitle(sb, font, x, y, w, th, title);
    if (!closeX) return false;
    return windowClose(sb, font, in, x, y, w, th);
}

float window(SpriteBatch& sb, const Font& font, float x, float y, float w, float h,
             const std::string& title, u32 accent) {
    (void)accent;  // one chrome for every window (the death window keeps its red text)
    frameTitled(sb, font, x, y, w, h, kTitleBarH, title);
    return y + kTitleBarH + 8.0f;  // where the content area begins
}

void bevel(SpriteBatch& sb, float x, float y, float w, float h, int kind) {
    const float r = std::min(h * 0.5f, 5.0f);
    if (kind == 2) style::gradient(sb, x, y, w, h, r, kRoBtnBlue, 4);
    else if (kind == 1) style::gradient(sb, x, y, w, h, r, kRoBtnHi, 4);
    else if (kind == 3) style::gradient(sb, x, y, w, h, r, kRoBtn, 4, false, rgba(0xF4, 0xF4, 0xF6, 255));
    else style::gradient(sb, x, y, w, h, r, kRoBtn, 4);
    style::roundedRing(sb, x, y, w, h, r, 1.0f,
                       kind == 2 ? rgba(0x2E, 0x4B, 0x9B, 230) : kind == 1 ? rgba(0x7F, 0x9F, 0xD8, 230)
                       : kind == 3 ? rgba(0xA9, 0xAD, 0xB8, 110) : rgba(0xA9, 0xAD, 0xB8, 230));
}

bool button(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, float w,
            float h, const std::string& label, float textScale, bool enabled) {
    const bool hovered = enabled && in.hit(x, y, w, h);
    const bool down = hovered && in.mouseDown;
    // a label never taller than ~60% of the button (S. 18.12: big 2.0 labels in small buttons)
    textScale = std::min(textScale, h * 0.6f / (16.0f * Font::kSizeFactor));
    // The face hugs its label (S. 18.12: "большие пустоты -- поля большие от текста до краёв"): at most the
    // text height + 5 px above and below, centred in the laid-out box; the click area stays the full box.
    const float textPx = 16.0f * Font::kSizeFactor * textScale;
    const float fh = std::min(h, std::max(14.0f, textPx + 10.0f));
    bevel(sb, x, y + (h - fh) * 0.5f, w, fh, !enabled ? 3 : down ? 2 : hovered ? 1 : 0);
    const float tw = font.width(label, textScale);
    const float th = 8.0f * textScale;
    font.draw(sb, x + (w - tw) * 0.5f, y + (h - th) * 0.5f, textScale,
              !enabled ? color::kWinTextDim : down ? color::kWhite : color::kWinText, label);

    // Gamepad focus navigation (#102/#115): register this button and, if the focus point is on it,
    // draw a magenta ring (4px gap) and let a confirm pulse activate it.
    if (nav().enabled && enabled) {
        Nav& n = nav();
        n.widgets.push_back({x, y, w, h});
        if (n.fx >= 0.0f && n.contains({x, y, w, h})) {
            border(sb, x - 4.0f, y - 4.0f, w + 8.0f, h + 8.0f, rgba(255, 0, 255, 255));
            if (n.confirm) { markButtonClicked(); return true; }
        }
    }
    const bool clicked = enabled && hovered && in.mousePressed;
    if (clicked) markButtonClicked();
    return clicked;
}

bool imageButtonScaled(SpriteBatch& sb, const InputState& in, float x, float y, float w, float h,
                       const UiImage* normal, const UiImage* hover, const UiImage* press) {
    if (!normal || !normal->valid()) return false;
    const bool hovered = in.hit(x, y, w, h);
    const UiImage* show = normal;
    if (hovered && in.mouseDown && press && press->valid()) show = press;
    else if (hovered && hover && hover->valid()) show = hover;
    imageScaled(sb, *show, x, y, w, h);
    if (nav().enabled) {
        Nav& n = nav();
        n.widgets.push_back({x, y, w, h});
        if (n.fx >= 0.0f && n.contains({x, y, w, h})) {
            border(sb, x - 4.0f, y - 4.0f, w + 8.0f, h + 8.0f, rgba(255, 0, 255, 255));
            if (n.confirm) { markButtonClicked(); return true; }
        }
    }
    const bool clicked = hovered && in.mousePressed;
    if (clicked) markButtonClicked();
    return clicked;
}

// Process-wide "a ui button was clicked this frame" flag, so the app can play one click sound
// per activation without every button widget needing an Audio handle. (S. sound audit)
static bool g_btnClicked = false;
void markButtonClicked() { g_btnClicked = true; }
bool takeButtonClicked() { const bool c = g_btnClicked; g_btnClicked = false; return c; }

Nav& nav() {
    static Nav g;
    return g;
}

bool navFocusRect(Nav::R& out) {
    Nav& n = nav();
    if (n.fx < 0.0f) return false;
    for (const Nav::R& r : n.widgets)
        if (n.fx >= r.x && n.fx < r.x + r.w && n.fy >= r.y && n.fy < r.y + r.h) { out = r; return true; }
    return false;
}

bool navCell(SpriteBatch& sb, float x, float y, float w, float h, bool* confirmed) {
    if (confirmed) *confirmed = false;
    if (!nav().enabled) return false;
    Nav& n = nav();
    n.widgets.push_back({x, y, w, h});
    if (n.fx >= 0.0f && n.contains({x, y, w, h})) {
        border(sb, x - 4.0f, y - 4.0f, w + 8.0f, h + 8.0f, rgba(255, 0, 255, 255));  // magenta ring
        if (n.confirm && confirmed) { *confirmed = true; markButtonClicked(); }
        return true;
    }
    return false;
}

void navMove(int dir) {
    Nav& n = nav();
    if (n.widgets.empty()) return;
    if (n.fx < 0.0f) {  // no focus yet -> take the first registered widget
        const Nav::R& r = n.widgets[0];
        n.fx = r.x + r.w * 0.5f;
        n.fy = r.y + r.h * 0.5f;
        return;
    }
    float best = 1e30f;
    int bi = -1;
    for (usize i = 0; i < n.widgets.size(); ++i) {
        const Nav::R& r = n.widgets[i];
        const float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
        const float dx = cx - n.fx, dy = cy - n.fy;
        bool ok = false;
        if (dir == 1) ok = dy < -2.0f;
        else if (dir == 2) ok = dy > 2.0f;
        else if (dir == 3) ok = dx < -2.0f;
        else if (dir == 4) ok = dx > 2.0f;
        if (!ok) continue;
        const float prim = (dir <= 2) ? (dy < 0 ? -dy : dy) : (dx < 0 ? -dx : dx);
        const float perp = (dir <= 2) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
        const float cost = prim + perp * 2.0f;  // nearest along the axis, penalise sideways drift
        if (cost < best) { best = cost; bi = static_cast<int>(i); }
    }
    if (bi >= 0) {
        const Nav::R& r = n.widgets[bi];
        n.fx = r.x + r.w * 0.5f;
        n.fy = r.y + r.h * 0.5f;
    }
}

Osk& osk() {
    static Osk g;
    return g;
}

namespace {
// Ragged key grid. Letter and symbol pages share the bottom control row. Control keys are tagged with a
// leading '\x01' so a single glyph char ("a") is a plain key and multi-char tokens are controls.
const char* kOskLetters[4][11] = {
    {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", nullptr},
    {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p", nullptr},
    {"a", "s", "d", "f", "g", "h", "j", "k", "l", nullptr, nullptr},
    {"z", "x", "c", "v", "b", "n", "m", nullptr, nullptr, nullptr, nullptr},
};
const char* kOskSymbols[4][11] = {
    {"!", "@", "#", "$", "%", "^", "&", "*", "(", ")", nullptr},
    {"-", "_", "=", "+", "[", "]", "{", "}", "\\", "|", nullptr},
    {";", ":", "'", "\"", ",", ".", "<", ">", "/", "?", nullptr},
    {"~", "`", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr},
};
// Bottom control row (row index 4): labels are what we render; behaviour is by column.
const char* kOskCtl[5] = {"Shift", "123", "Space", "Del", "OK"};
int oskRowLen(int r, bool symbols) {
    if (r == 4) return 5;
    int n = 0;
    for (int c = 0; c < 11; ++c) if ((symbols ? kOskSymbols : kOskLetters)[r][c]) ++n;
    return n;
}
} // namespace

void oskInput(InputState& in) {
    Osk& k = osk();
    k.done = false;
    const InputState::Gamepad& p = in.pad;

    // Move the highlight (d-pad edges). Clamp the column into the destination row's length.
    if (p.dpadUp) k.fr = (k.fr + 4) % 5;
    if (p.dpadDown) k.fr = (k.fr + 1) % 5;
    if (p.dpadLeft) k.fc -= 1;
    if (p.dpadRight) k.fc += 1;
    int rl = oskRowLen(k.fr, k.symbols);
    if (rl < 1) rl = 1;
    if (k.fc < 0) k.fc = rl - 1;
    if (k.fc >= rl) k.fc = 0;

    // North = backspace, East = space (quick keys that skip the grid). West = shift toggle.
    if (p.north) in.keyBackspace = true;
    if (p.east) in.text.push_back(' ');
    if (p.west) k.shift = !k.shift;

    // South = press the highlighted key.
    if (p.south) {
        if (k.fr == 4) {
            switch (k.fc) {
                case 0: k.shift = !k.shift; break;                 // Shift
                case 1: k.symbols = !k.symbols; k.fc = 0; break;   // 123 / abc
                case 2: in.text.push_back(' '); break;             // Space
                case 3: in.keyBackspace = true; break;             // Del
                case 4: in.keyEnter = true; k.done = true; break;  // OK
            }
        } else {
            const char* g = (k.symbols ? kOskSymbols : kOskLetters)[k.fr][k.fc];
            if (g && g[0]) {
                char ch = g[0];
                if (k.shift && ch >= 'a' && ch <= 'z') { ch = static_cast<char>(ch - 'a' + 'A'); k.shift = false; }
                in.text.push_back(ch);
            }
        }
    }
}

namespace {
constexpr float kOskKeyH = 30.0f, kOskGap = 4.0f, kOskPad = 8.0f, kOskMargin = 12.0f;
constexpr float kOskBoardH = 5 * kOskKeyH + 4 * kOskGap + kOskPad * 2.0f + 18.0f;  // +header strip
}  // namespace

float oskHeight() { return kOskBoardH + kOskMargin; }

void oskRender(SpriteBatch& sb, const Font& font, float screenW, float screenH) {
    Osk& k = osk();
    // Render bottom-centre. Fixed metrics so the layout is stable across resolutions.
    const float kw = 34.0f, kh = kOskKeyH, gap = kOskGap, pad = kOskPad;
    const float gridW = 11 * kw + 10 * gap;
    const float boardW = gridW + pad * 2.0f;
    const float boardH = kOskBoardH;
    const float bx = (screenW - boardW) * 0.5f;
    const float by = screenH - oskHeight();
    panel(sb, bx, by, boardW, boardH, rgba(18, 20, 28, 240));
    border(sb, bx, by, boardW, boardH, rgba(120, 128, 150, 220));
    font.draw(sb, bx + pad, by + 4.0f, 1.0f, rgba(180, 186, 205, 255),
              k.shift ? "SHIFT ON   D-pad move   A key   X shift   B space   Y del   OK enter"
                      : "D-pad move   A key   X shift   B space   Y del   OK enter");
    const float gy = by + 22.0f;
    for (int r = 0; r < 5; ++r) {
        const int n = oskRowLen(r, k.symbols);
        const float ry = gy + r * (kh + gap);
        // Control row keys are wider; letter rows left-align.
        for (int c = 0; c < n; ++c) {
            float cw = kw;
            const char* label = nullptr;
            if (r == 4) { cw = (c == 2) ? kw * 3.0f + gap * 2.0f : kw * (c == 0 ? 2.0f : 1.5f) + gap; label = kOskCtl[c]; }
            else label = (k.symbols ? kOskSymbols : kOskLetters)[r][c];
            // Lay control keys out sequentially; letter keys on the fixed column grid.
            float cx;
            if (r == 4) {
                cx = bx + pad;
                for (int i = 0; i < c; ++i) {
                    const float pw = (i == 2) ? kw * 3.0f + gap * 2.0f : kw * (i == 0 ? 2.0f : 1.5f) + gap;
                    cx += pw + gap;
                }
            } else {
                cx = bx + pad + c * (kw + gap);
            }
            const bool foc = (r == k.fr && c == k.fc);
            panel(sb, cx, ry, cw, kh, foc ? rgba(60, 90, 150, 255) : rgba(40, 44, 58, 255));
            border(sb, cx, ry, cw, kh, foc ? rgba(255, 0, 255, 255) : rgba(70, 76, 96, 220));
            if (label) {
                std::string s = label;
                if (r != 4 && k.shift && s.size() == 1 && s[0] >= 'a' && s[0] <= 'z')
                    s[0] = static_cast<char>(s[0] - 'a' + 'A');
                if (r == 4 && c == 1) s = k.symbols ? "abc" : "123";
                const float tw = font.width(s, 1.0f);
                font.draw(sb, cx + (cw - tw) * 0.5f, ry + (kh - 8.0f) * 0.5f, 1.0f, rgba(230, 234, 245, 255), s);
            }
        }
    }
}

void image(SpriteBatch& sb, const UiImage& img, float x, float y, u32 tint) {
    if (img.valid()) sb.draw(x, y, static_cast<float>(img.w), static_cast<float>(img.h), tint, img.tex);
}

void imageScaled(SpriteBatch& sb, const UiImage& img, float x, float y, float w, float h, u32 tint) {
    if (img.valid()) sb.draw(x, y, w, h, tint, img.tex);
}

bool imageButton(SpriteBatch& sb, const InputState& in, float x, float y, const UiImage* normal,
                 const UiImage* hover, const UiImage* press) {
    if (!normal || !normal->valid()) return false;
    const float w = static_cast<float>(normal->w), h = static_cast<float>(normal->h);
    const bool hovered = in.hit(x, y, w, h);
    const UiImage* show = normal;
    if (hovered && in.mouseDown && press && press->valid()) show = press;
    else if (hovered && hover && hover->valid()) show = hover;
    image(sb, *show, x, y);
    // Gamepad focus navigation (#102/#115): image buttons (the BasicInfo main-menu column) join the same
    // focus set as text buttons, so the pad can reach Status/Item/Equip/Skill etc.
    if (nav().enabled) {
        Nav& n = nav();
        n.widgets.push_back({x, y, w, h});
        if (n.fx >= 0.0f && n.contains({x, y, w, h})) {
            border(sb, x - 4.0f, y - 4.0f, w + 8.0f, h + 8.0f, rgba(255, 0, 255, 255));
            if (n.confirm) { markButtonClicked(); return true; }
        }
    }
    const bool clicked = hovered && in.mousePressed;
    if (clicked) markButtonClicked();
    return clicked;
}

TextInputWanted& text_input_wanted() {
    static TextInputWanted v;
    return v;
}

namespace {
void placeTextInput(float x, float y, float w, float h) {
    TextInputWanted& t = text_input_wanted();
    t.x = x; t.y = y; t.w = w; t.h = h;
}

// x of the caret at byte offset c of the shown text, from its left end: bidi-aware for right-to-left text.
float caretOffsetX(const Font& font, const std::string& shown, usize c, float scale) {
    if (!bidi::hasRtl(shown)) return font.width(shown.substr(0, c), scale);
    return bidi::caretX(shown, c, [&](const std::string& t) { return font.width(t, scale); });
}
}  // namespace

bool TextField::update(const InputState& in, bool focused) {
    if (!focused) return false;
    text_input_wanted().wanted = true;  // a field is being edited -> raise the OS keyboard on touch devices
    if (caret > value.size()) caret = value.size();
    if (allSelected) {
        const bool typed = std::any_of(in.text.begin(), in.text.end(),
                                       [](char ch) { return static_cast<unsigned char>(ch) >= 0x20 && ch != 0x7F; });
        if (typed || in.keyBackspace || in.keyDelete) {
            value.clear();
            caret = 0;
            allSelected = false;
            if (!typed) return in.keyEnter;  // Backspace / Delete only cleared the selection
        } else if (in.keyLeft || in.keyRight || in.keyHome || in.keyEnd) {
            allSelected = false;
        }
    }
    // A left click on the text puts the caret at the nearest letter (S. 15.12), from the last drawn layout.
    if (in.mousePressed && hitFont && hitW > 0.0f) {
        const float mx = static_cast<float>(in.mouseX), my = static_cast<float>(in.mouseY);
        if (mx >= hitX - 6.0f && mx < hitX + hitW && my >= hitY && my < hitY + hitH) {
            allSelected = false;  // a click on the text places the caret
            text_input_wanted().tapped = true;
            const std::string shown = password ? std::string(value.size(), '*') : value;
            caret = caretNearestX(shown, mx - hitX + hitSkip,
                                  [&](usize i) { return caretOffsetX(*hitFont, shown, i, hitScale); });
        }
    }

    // Insert typed text. SDL hands us UTF-8 (in.text); keep printable ASCII AND any multi-byte
    // sequence (bytes >= 0x80) so Cyrillic and other non-Latin input survives (S.: "кириллица в
    // чате не работает"). Only control bytes and DEL are dropped. caret and maxLen count BYTES;
    // the edit/caret ops below step over whole UTF-8 codepoints so a letter never splits.
    for (char ch : in.text) {
        const unsigned char uc = static_cast<unsigned char>(ch);
        if (uc < 0x20 || uc == 0x7F) continue;  // drop control chars + DEL, keep ASCII + UTF-8
        if (asciiOnly && uc >= 0x80) continue;   // login + char-name: English only, no Cyrillic/other (S.)
        // Character name: permit ONLY English letters + digits — no Cyrillic/hieroglyphs/other scripts,
        // no punctuation/space (S.: "запретить любые буквы и иероглифы кроме английских"). Rejects the
        // multi-byte UTF-8 too since every continuation byte is >= 0x80.
        if (alnumOnly && !((uc >= 'A' && uc <= 'Z') || (uc >= 'a' && uc <= 'z') || (uc >= '0' && uc <= '9')))
            continue;
        // A letter goes in whole or not at all: half of a 2-byte one at the limit showed as garbage (S. 28.12).
        const usize need = uc >= 0xF0 ? 4 : uc >= 0xE0 ? 3 : uc >= 0xC0 ? 2 : 1;
        if (value.size() + need > maxLen) break;
        value.insert(value.begin() + caret, ch);
        ++caret;
    }

    // A UTF-8 continuation byte is 10xxxxxx (0x80..0xBF); a codepoint = one lead byte + its
    // continuation bytes. Backspace/Delete/arrows move by a whole codepoint so a 2-byte Cyrillic
    // letter never leaves a dangling half-byte in the buffer.
    auto isCont = [&](usize i) { return (static_cast<unsigned char>(value[i]) & 0xC0) == 0x80; };
    if (in.keyBackspace && caret > 0) {
        usize start = caret - 1;
        while (start > 0 && isCont(start)) --start;
        value.erase(value.begin() + start, value.begin() + caret);
        caret = start;
    }
    if (in.keyDelete && caret < value.size()) {
        usize end = caret + 1;
        while (end < value.size() && isCont(end)) ++end;
        value.erase(value.begin() + caret, value.begin() + end);
    }
    // In a right-to-left line (Arabic / Hebrew) the arrows move the caret the way they point on screen: Left
    // goes on to the next character, Right back to the previous one.
    const bool rtl = bidi::paragraphRtl(value);
    const bool back = rtl ? in.keyRight : in.keyLeft, fwd = rtl ? in.keyLeft : in.keyRight;
    if (back && caret > 0) {
        --caret;
        while (caret > 0 && isCont(caret)) --caret;
    }
    if (fwd && caret < value.size()) {
        ++caret;
        while (caret < value.size() && isCont(caret)) ++caret;
    }
    if (in.keyHome) caret = 0;
    if (in.keyEnd) caret = value.size();

    return in.keyEnter;
}

void TextField::draw(SpriteBatch& sb, const Font& font, float x, float y, float w, float h,
                     bool focused, double time, const std::string& placeholder) const {
    // text field: white well, a faint inner shadow along the top, RO-blue outline when focused. The well hugs
    // the text (S. 18.12: smaller gaps from the text to the edges): text height + 4 px above and below.
    {
        const float sc = std::min(fontScale, h * 0.7f / (16.0f * Font::kSizeFactor));
        const float fh = std::min(h, std::max(14.0f, 16.0f * Font::kSizeFactor * sc + 8.0f));
        y += (h - fh) * 0.5f;
        h = fh;
    }
    style::roundedFill(sb, x, y, w, h, 3.0f, color::kWinField);
    sb.draw(x + 2.0f, y + 1.0f, w - 4.0f, 1.0f, rgba(0, 0, 0, 30));
    style::roundedRing(sb, x, y, w, h, 3.0f, focused ? 1.5f : 1.0f,
                       focused ? rgba(0x67, 0x8B, 0xD4, 255) : rgba(0xA9, 0xAD, 0xB8, 230));

    // per-field size (default 2.0; chat fields smaller, S.), but never taller than the box allows (S. 18.12:
    // "в некоторых полях ввода шрифт крупный остался") -- about 70% of the field height in pixels
    const float scale = std::min(fontScale, h * 0.7f / (16.0f * Font::kSizeFactor));  // text <= 70% of h
    const float pad = 4.0f;  // text inset (S. 18.12: smaller gaps)
    const float ty = y + (h - 8.0f * scale) * 0.5f;

    std::string shown = password ? std::string(value.size(), '*') : value;
    // A text wider than the field slides left so that the caret stays in sight.
    usize from = 0, to = shown.size();
    float skip = 0.0f;
    const float room = w - pad * 2.0f;
    const auto nextLetter = [&](usize i) {
        ++i;
        while (i < shown.size() && (static_cast<unsigned char>(shown[i]) & 0xC0) == 0x80) ++i;
        return i;
    };
    if (room > 0.0f && !bidi::hasRtl(shown) && font.width(shown, scale) > room) {
        const usize at = focused ? std::min(caret, shown.size()) : 0;
        const float cw = caretOffsetX(font, shown, at, scale);
        while (from < at && cw - skip > room - 2.0f) {
            from = nextLetter(from);
            skip = caretOffsetX(font, shown, from, scale);
        }
        to = from;
        while (to < shown.size()) {
            const usize e = nextLetter(to);
            if (caretOffsetX(font, shown, e, scale) - skip > room) break;
            to = e;
        }
    }
    const std::string seen = shown.substr(from, to - from);
    hitFont = &font; hitX = x + pad; hitSkip = skip; hitY = y; hitW = w - pad; hitH = h; hitScale = scale;
    if (focused) placeTextInput(x, y, w, h);
    if (value.empty() && !placeholder.empty()) {
        font.draw(sb, x + pad, ty, scale, color::kWinTextDim, placeholder);
    } else {
        if (focused && allSelected && !shown.empty())  // selection highlight behind the text
            sb.draw(x + pad - 1.0f, ty - 2.0f, font.width(seen, scale) + 2.0f, 8.0f * scale + 4.0f,
                    rgba(0x67, 0x8B, 0xD4, 110));
        font.draw(sb, x + pad, ty, scale, color::kFieldText, seen);
    }

    if (focused && std::fmod(time, 1.0) < 0.5) {  // blinking caret
        const usize c = caret < shown.size() ? caret : shown.size();
        const float cx = x + pad - skip + caretOffsetX(font, shown, c, scale);
        sb.draw(cx, ty, 2.0f, 8.0f * scale, color::kFieldText);
    }
}

void TextField::drawInField(SpriteBatch& sb, const Font& font, float x, float y, float h,
                            bool focused, double time, u32 textColor) const {
    // Smaller (was 1.5) and nudged up: the wider/taller mono font overflowed the input box and
    // sat low (S.: login fields "уменьшить и приподнять на 4 пх").
    const float scale = 1.25f;
    const float ty = y + (h - 8.0f * scale) * 0.5f - 4.0f;
    const std::string shown = password ? std::string(value.size(), '*') : value;
    // The box is drawn by the caller, its width unknown here: the text plus a margin takes clicks.
    hitFont = &font; hitX = x; hitSkip = 0; hitY = y; hitW = font.width(shown, scale) + 40.0f; hitH = h; hitScale = scale;
    if (focused) placeTextInput(x, y, hitW, h);
    if (focused && allSelected && !shown.empty())  // selection highlight behind the text
        sb.draw(x - 1.0f, ty - 2.0f, font.width(shown, scale) + 2.0f, 8.0f * scale + 4.0f, rgba(0x67, 0x8B, 0xD4, 110));
    font.draw(sb, x, ty, scale, textColor, shown);
    if (focused && std::fmod(time, 1.0) < 0.5) {
        const usize c = caret < shown.size() ? caret : shown.size();
        const float cx = x + caretOffsetX(font, shown, c, scale);
        sb.draw(cx, ty - 1, 2.0f, 8.0f * scale + 2, textColor);
    }
}

} // namespace uaro::ui
