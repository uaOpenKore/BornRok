#pragma once
#include <string>
#include <vector>

#include "core/Types.hpp"

namespace uaro {

struct WindowConfig {
    std::string title = "RoLegacy";
    int width = 1280;
    int height = 720;
    bool resizable = true;
};

// Native handles the renderer (bgfx) needs to bind a swap chain to this window.
//   nwh = native window handle  (HWND / NSWindow* / X11 Window / wl_surface*)
//   ndt = native display type   (X11 Display* / wl_display*; null on Win/macOS)
struct NativeWindow {
    void* nwh = nullptr;
    void* ndt = nullptr;
};

// Thin RAII wrapper over an SDL_Window. Owns no rendering context — bgfx draws
// straight to the native surface, so the window only provides a handle + size.
class Window {
public:
    Window() = default;
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    bool open(const WindowConfig& cfg);
    void close();

    NativeWindow native() const;
    void pixelSize(int& w, int& h) const;
    // Full screen: borderless at the desktop's mode (#104), or with refreshHz > 0 exclusive at the desktop's size and
    // the nearest refresh rate the display has (S. 21.12: «для системы 60, а для игры 144»).
    void setFullscreen(bool on, int refreshHz = 0);
    // The refresh rates the window's display offers at the desktop's size (Hz, ascending; empty: not settable).
    std::vector<int> refreshRates() const;
    // A native modal box with one button per label (before the renderer starts). Returns the pressed index,
    // -1 when closed / unsupported. defaultIdx answers Enter and Esc.
    int askChoice(const char* title, const char* text, const std::vector<std::string>& labels, int defaultIdx);
    // Raise / hide the OS's on-screen keyboard; called every frame from the focused text field (#102). `area` = the
    // field in framebuffer pixels: Android and iOS slide the picture up until it is above the keyboard. `tapped`: the
    // player touched the field, so the keyboard comes back even if it was closed behind our back (Back on Android,
    // S. 29.12).
    struct TextArea {
        int x = 0, y = 0, w = 0, h = 0;
        bool operator==(const TextArea&) const = default;
    };
    void setTextInput(bool on, const TextArea& area, bool tapped);
    // A device whose keyboard is on the screen (phone, tablet, Steam Deck): text fields raise it in any game mode.
    bool screenKeyboard() const;
    bool valid() const { return handle_ != nullptr; }
    void* sdlWindow() const { return handle_; }

private:
    void* handle_ = nullptr;  // SDL_Window*
    bool textInputOn_ = false;
    TextArea textArea_;  // what the keyboard was last raised for
};

} // namespace uaro
