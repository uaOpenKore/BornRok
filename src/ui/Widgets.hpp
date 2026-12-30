#pragma once
#include <string>
#include <vector>

#include "core/Types.hpp"
#include "platform/Input.hpp"
#include "render/SpriteBatch.hpp"  // ClipBody
#include "ui/UiSkin.hpp"

namespace uaro {

class Font;

namespace ui {

// Pack RGBA into the ABGR word SpriteBatch/Font expect (low byte = red).
constexpr u32 rgba(u8 r, u8 g, u8 b, u8 a = 255) {
    return (static_cast<u32>(a) << 24) | (static_cast<u32>(b) << 16) |
           (static_cast<u32>(g) << 8) | static_cast<u32>(r);
}

// Shared palette for the login / char-select screens.
namespace color {
constexpr u32 kPanel = rgba(28, 30, 40, 235);
constexpr u32 kPanelHi = rgba(46, 50, 66, 245);
constexpr u32 kField = rgba(16, 17, 23, 255);
constexpr u32 kBorder = rgba(70, 76, 96, 255);
constexpr u32 kBorderFocus = rgba(120, 170, 235, 255);
constexpr u32 kText = rgba(225, 228, 235, 255);
constexpr u32 kTextDim = rgba(120, 126, 140, 255);
constexpr u32 kButton = rgba(54, 86, 140, 255);
constexpr u32 kButtonHi = rgba(72, 116, 184, 255);
constexpr u32 kError = rgba(232, 96, 96, 255);
constexpr u32 kOk = rgba(120, 210, 130, 255);
constexpr u32 kSelect = rgba(58, 96, 150, 255);
constexpr u32 kFieldText = rgba(0, 0, 0, 255);  // text typed into the white fields: pure black (S. 2026-12-30)
constexpr u32 kSkinText = rgba(0, 0, 0, 255);   // labels/values over the light login / char-select bitmap skins
constexpr u32 kSkinFieldText = rgba(0, 0, 0, 255);  // typed text in the login skin's light fields
constexpr u32 kWhite = rgba(255, 255, 255, 255);

// Window theme = classic RO in HD (S. 18.12: light windows like the original client, cleaner and sharper;
// then "всё в ро-шные цвета, а не маковские"): white bodies with rounded corners and a soft shadow, the RO
// blue title-bar ramp, light-grey buttons, the RO dialog-button blue for pressed / primary, light-blue
// selection. Colours sampled from the classic skin (basic_interface titlebar_mid / mesbtn / sys_close /
// dialog_btn); ui::frame / titleBar / button draw the shapes (UiStyle nine-slice + gradient ramps).
constexpr u32 kWinBody = rgba(250, 250, 252, 252);         // window body (near-white)
constexpr u32 kWinTitle = rgba(0xB8, 0xCA, 0xEE, 255);     // RO title bar (the middle of its ramp)
constexpr u32 kWinBorder = rgba(193, 198, 194, 255);       // #c1c6c2 inner dividers / slot + list outlines
constexpr u32 kWinRing = rgba(0x82, 0x94, 0xC8, 255);      // the window outline (RO title-bar edge #8294c8)
constexpr u32 kWinText = rgba(0, 0, 0, 255);            // body text: pure black (S. 2026-12-30)
constexpr u32 kWinTextDim = rgba(120, 126, 138, 255);      // dim body text
constexpr u32 kWinContent = rgba(239, 244, 240, 255);      // #eff4f0 content panel
constexpr u32 kWinField = rgba(255, 255, 255, 255);        // text fields and list wells (white)
constexpr u32 kWinRowHover = rgba(0x67, 0x8B, 0xD4, 28);   // hovered list row (faint RO blue)
constexpr u32 kWinSelect = rgba(205, 224, 255, 255);       // #cde0ff menu selection
constexpr u32 kWinSelectStrong = rgba(115, 156, 238, 255); // #739cee list selection
constexpr u32 kWinAccent = rgba(88, 112, 158, 255);        // #58709e titles/values accent
constexpr u32 kWinOk = rgba(40, 150, 60, 255);             // "yes" / online on a light window
constexpr u32 kZeny = rgba(36, 88, 214, 255);              // vivid blue for zeny amounts (S.: броский)
constexpr u32 kWinButton = rgba(0xEC, 0xEC, 0xEC, 255);    // button face (RO mesbtn light grey)
constexpr u32 kWinButtonHi = rgba(0xD3, 0xEB, 0xF8, 255);  // hovered button face (RO sys_close_on light blue)
constexpr u32 kAqua = rgba(0x67, 0x8B, 0xD4, 255);         // RO dialog-button blue: pressed / primary / set
constexpr u32 kAquaClose = rgba(0x09, 0x23, 0x5A, 255);    // the RO close x (dark navy)
} // namespace color

// A whole window frame (soft shadow + white rounded body + the RO blue-grey outline).
void frame(SpriteBatch& sb, float x, float y, float w, float h);
// A title bar `th` tall at the top of a window whose height is not known yet: the RO blue ramp (top corners
// rounded) + dark title + the RO close box. Returns true when it is clicked. Pair it with frameBody()
// once the height is known. closeX = false draws no close button.
bool titleBar(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, float w, float th,
              const std::string& title, bool closeX = true);
void frameBody(SpriteBatch& sb, float x, float y, float w, float h, float th);
// A whole window with its title bar (frame + gel title + title text), no close button. Returns the content top.
float frameTitled(SpriteBatch& sb, const Font& font, float x, float y, float w, float h, float th,
                  const std::string& title);
// The RO close box (light-blue ramp, dark x; lighter on hover). Returns true on click.
bool closeButton(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, float size);
// The close box of a window: the one place that says how big it is and where it sits -- at the right end of a title bar
// `th` tall, centred over its height (S. 25.12: every window had its own). x, y, w: the window. True on click.
constexpr float kCloseSize = 15.0f;    // its click area (the box drawn is 11)
constexpr float kCloseMargin = 4.0f;   // from the window's right edge
bool windowClose(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, float w, float th);
// The same RO title-bar box with another glyph (e.g. "\xE2\x80\x93" collapse, "+" expand).
bool glyphButton(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, float size,
                 const char* glyph);

// An RO button face at (x,y,w,h): kind 0 normal (light grey), 1 hovered (light blue), 2 pressed / primary
// (the RO dialog-button blue -- draw white text on it), 3 disabled.
void bevel(SpriteBatch& sb, float x, float y, float w, float h, int kind);

// Filled rectangle.
void panel(SpriteBatch& sb, float x, float y, float w, float h, u32 abgr);
// 1px (thickness) outline rectangle.
void border(SpriteBatch& sb, float x, float y, float w, float h, u32 abgr, float thickness = 2.0f);

// A standard modal window: panel + a title bar (accent strip + title) + border, so
// every in-game window (dialog, shop, death, menu) shares one frame. Returns the y
// at which the content area begins, just under the title bar. `accent` colours the
// title underline (e.g. kError for the death window).
float window(SpriteBatch& sb, const Font& font, float x, float y, float w, float h,
             const std::string& title, u32 accent = color::kBorderFocus);
// Height of window()'s title bar (so callers can size the panel to fit their content).
constexpr float kTitleBarH = 26.0f;

// The scrolled body of a window while it lives: rows are cut at the body's edges, and a pointer outside of it touches none
// of the rows hidden there (S. 30.12: the settings' rows went over the title bar and past the window).
class ClipBody {
public:
    ClipBody(SpriteBatch& sb, InputState& in, float x, float y, float w, float h)
        : sb_(sb), in_(in), mx_(in.mouseX), my_(in.mouseY), away_(!in.hit(x, y, w, h)) {
        sb_.setClip(x, y, w, h);
        if (away_) in_.mouseX = in_.mouseY = -100000;
    }
    ~ClipBody() {
        sb_.clearClip();
        if (away_) in_.mouseX = mx_, in_.mouseY = my_;
    }
    ClipBody(const ClipBody&) = delete;
    ClipBody& operator=(const ClipBody&) = delete;

private:
    SpriteBatch& sb_;
    InputState& in_;
    int mx_, my_;
    bool away_;
};

// A clickable button. Returns true on the frame it is clicked. Centres `label`.
bool button(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, float w,
            float h, const std::string& label, float textScale = 2.0f, bool enabled = true);

// Gamepad focus navigation (#102/#115). While enabled, every ui::button registers its rect this frame
// and the one under the focus point (fx,fy) gets a magenta ring (4px gap, per S.); a `confirm` pulse
// makes that button return true (activate). The scene clears `widgets` before drawing UI, drives the
// focus point from the pad, calls navMove() AFTER the UI is drawn to hop to the nearest widget in a
// direction, and reads focusRect() to move a window / anchor a context menu.
struct Nav {
    bool enabled = false;
    float fx = -1.0f, fy = -1.0f;  // focus point in screen px; <0 = unset
    bool confirm = false;          // activate the focused widget this frame
    struct R { float x, y, w, h; };
    std::vector<R> widgets;        // rects registered this frame (cleared by the scene each frame)
    bool contains(const R& r) const {
        return fx >= r.x && fx < r.x + r.w && fy >= r.y && fy < r.y + r.h;
    }
};
Nav& nav();  // process-wide focus-nav state

// UI click sound (S. sound audit): ui::button / ui::imageButton flag a click here; the app polls
// takeButtonClicked() once per frame (which self-clears) and plays a click wav. markButtonClicked()
// is exposed so other bespoke clickable widgets can opt in.
void markButtonClicked();
bool takeButtonClicked();
void navMove(int dir);  // 1=up 2=down 3=left 4=right: hop focus to the nearest registered widget
bool navFocusRect(Nav::R& out);  // the widget under the focus point, if any (for window move / context)

// Register an arbitrary cell rect for gamepad focus-nav — for list rows (inventory/skill/…) that the
// immediate-mode ui::button/imageButton don't cover, so the pad can focus them and A activates. Draws
// the magenta focus ring when focused. Returns true while focused; sets *confirmed if the confirm
// pulse (A) fired on it this frame. No-op (returns false) when nav is disabled, so mouse/keyboard use
// is completely unaffected. (#102/#115)
bool navCell(SpriteBatch& sb, float x, float y, float w, float h, bool* confirmed = nullptr);

// On-screen keyboard (#102/#115): a pad-navigable QWERTY shown when a text field is focused in gamepad
// mode. It injects synthetic keystrokes into the InputState (appends typed chars to in.text, raises
// keyBackspace / keyEnter) so the existing TextField::update consumes them unchanged. The scene sets
// enabled while a field has focus and calls oskDrive() once per frame; while active it also owns the
// pad, so the scene should suppress its own d-pad / face handling (check osk().active).
struct Osk {
    bool enabled = false;    // a text field is focused in gamepad mode this frame
    bool active = false;     // the keyboard is shown and owns the pad
    int fr = 0, fc = 0;      // highlighted key (row, col)
    bool shift = false;      // next letter uppercase
    bool symbols = false;    // symbol / number page
    bool done = false;       // Enter was pressed on the OSK this frame (scene may submit + hide)
};
Osk& osk();  // process-wide on-screen-keyboard state
// Step the highlight from in.pad and inject the pressed key into `in` (call in update(), before the
// TextField updates that consume it). Renders nothing.
void oskInput(InputState& in);
// Draw the keyboard bottom-centre using the current highlight (call in render(), where a batch exists).
void oskRender(SpriteBatch& sb, const Font& font, float screenW, float screenH);

// Draw a skin image at its native size (or scaled), tinted by `tint`.
void image(SpriteBatch& sb, const UiImage& img, float x, float y, u32 tint = color::kWhite);
void imageScaled(SpriteBatch& sb, const UiImage& img, float x, float y, float w, float h,
                 u32 tint = color::kWhite);

// A button drawn from skin textures (normal/hover/pressed). Hit area = normal's
// size. Returns true on click. Any of hover/press may be null (falls back).
bool imageButton(SpriteBatch& sb, const InputState& in, float x, float y, const UiImage* normal,
                 const UiImage* hover, const UiImage* press);

// Like imageButton but drawn (and hit-tested) at an explicit w×h instead of the skin's native size —
// for the shrunk login / char-select windows (S.: подложку и кнопки в 2 раза). Same hover/press/nav.
bool imageButtonScaled(SpriteBatch& sb, const InputState& in, float x, float y, float w, float h,
                       const UiImage* normal, const UiImage* hover, const UiImage* press);

// Drops the last letter of a UTF-8 text, all its bytes.
inline void popUtf8(std::string& s) {
    while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
    if (!s.empty()) s.pop_back();
}

// Single-line editable text field with a caret and optional password masking.
struct TextField {
    std::string value;
    bool password = false;
    usize caret = 0;
    // The whole text selected (a quantity box opens so): typing / Backspace / Delete replace it, a caret move or a
    // click drops the selection (S. 19.12).
    bool allSelected = false;
    usize maxLen = 23;  // RO account/password fields are capped at 23 chars
    bool asciiOnly = false;  // reject non-ASCII (Cyrillic/other scripts): login + char-name fields (S.)
    bool alnumOnly = false;  // reject anything but [A-Za-z0-9]: character name = English letters/digits ONLY (S.)
    float fontScale = 2.0f;  // text size in draw() (8px * scale); chat fields set this smaller

    // Apply this frame's input when focused. Returns true if Enter was pressed.
    bool update(const InputState& in, bool focused);

    void draw(SpriteBatch& sb, const Font& font, float x, float y, float w, float h, bool focused,
              double time, const std::string& placeholder = "") const;

    // Draw only the text + caret (no box) inside a field box the caller drew. Light text for the dark
    // style-A fields; the login skin's light bitmap fields pass color::kSkinFieldText.
    void drawInField(SpriteBatch& sb, const Font& font, float x, float y, float h, bool focused,
                     double time, u32 textColor = color::kFieldText) const;

    // Where the text was last drawn (set by draw / drawInField): a left click there moves the caret to the
    // nearest letter in the next update() (S. 15.12).
    mutable const Font* hitFont = nullptr;
    mutable float hitX = 0, hitY = 0, hitW = 0, hitH = 0, hitScale = 1.0f;
    mutable float hitSkip = 0;  // how far the text is scrolled to the left (px)
};

// Filled by the focused TextField each frame, read and reset by Application at the end of the frame: the OS's
// on-screen keyboard is raised for it (Window::setTextInput). (#102 native-keyboard refinement.)
struct TextInputWanted {
    bool wanted = false;                   // a field is being edited
    bool tapped = false;                   // ... and was clicked / touched in this frame
    float x = 0, y = 0, w = 0, h = 0;      // where it is, in UI units: must stay above the keyboard
};
TextInputWanted& text_input_wanted();
// The height the gamepad's own keyboard takes at the bottom of the screen (oskRender).
float oskHeight();

} // namespace ui
} // namespace uaro
