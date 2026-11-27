#pragma once

#include "lotion/renderer.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lotion {

enum class KeyCode : uint16_t {
    Unknown = 0,
    Escape,
    Enter,
    Tab,
    Backspace,
    Delete,
    Insert,
    Left,
    Right,
    Up,
    Down,
    Home,
    End,
    PageUp,
    PageDown,
    Space,

    // Punctuation & symbols
    Plus,
    Minus,
    Equal,
    Comma,
    Period,
    Slash,
    Backslash,
    Semicolon,
    Quote,
    LeftBracket,
    RightBracket,
    Grave,

    // Digits
    Digit0, Digit1, Digit2, Digit3, Digit4,
    Digit5, Digit6, Digit7, Digit8, Digit9,

    // Letters
    A, B, C, D, E, F, G, H, I, J, K, L, M,
    N, O, P, Q, R, S, T, U, V, W, X, Y, Z,

    // Function keys
    F1, F2, F3, F4, F5, F6,
    F7, F8, F9, F10, F11, F12
};

struct Modifiers {
    bool ctrl = false;
    bool shift = false;
    bool alt = false;
    bool super_key = false;

    constexpr bool primary() const noexcept {
#if defined(__APPLE__)
        return super_key || ctrl;
#else
        return ctrl;
#endif
    }

    constexpr bool none() const noexcept {
        return !ctrl && !shift && !alt && !super_key;
    }

    constexpr bool operator==(const Modifiers&) const noexcept = default;
};

struct KeyEvent {
    KeyCode key = KeyCode::Unknown;
    Modifiers mods{};
    bool pressed = true;
    bool repeat = false;
    // When is_text_input is true, `text` holds UTF-8 character input (e.g. WM_CHAR / IME).
    // When false, `key` + `mods` represent a physical/virtual key press for shortcuts & navigation.
    bool is_text_input = false;
    std::string text;
};

enum class MouseButton : uint8_t {
    None = 0,
    Left,
    Right,
    Middle
};

enum class MouseEventType : uint8_t {
    Move = 0,
    Down,
    Up,
    Wheel,
    Leave
};

struct MouseEvent {
    MouseEventType type = MouseEventType::Move;
    MouseButton button = MouseButton::None;
    float x = 0.0f;         // Logical DIP coordinates relative to client area
    float y = 0.0f;
    float wheel_dx = 0.0f;  // Horizontal wheel delta (positive = right)
    float wheel_dy = 0.0f;  // Vertical wheel delta (positive = scroll up)
    int click_count = 1;    // 1 = single, 2 = double, 3 = triple click
    Modifiers mods{};
};

struct ResizeEvent {
    uint32_t width = 0;           // Logical DIP width
    uint32_t height = 0;          // Logical DIP height
    uint32_t physical_width = 0;  // Backing framebuffer width in pixels
    uint32_t physical_height = 0; // Backing framebuffer height in pixels
    float dpi_scale = 1.0f;
};

struct FileDropEvent {
    std::vector<std::string> paths; // UTF-8 absolute file paths
};

enum class CursorShape : uint8_t {
    Arrow = 0,
    IBeam,
    Hand,
    ResizeWE,
    ResizeNS
};

struct WindowConfig {
    std::string title = "Lotion";
    uint32_t width = 1280;
    uint32_t height = 800;
    bool dark_titlebar = true;
    Color titlebar_color = Color::from_hex(0x16161e);
    Color titlebar_text_color = Color::from_hex(0xc0caf5);
};

struct WindowCallbacks {
    std::function<void(Renderer&)> on_paint;
    std::function<void(const KeyEvent&)> on_key;
    std::function<void(const MouseEvent&)> on_mouse;
    std::function<void(const ResizeEvent&)> on_resize;
    std::function<void(const FileDropEvent&)> on_file_drop;
    std::function<bool()> on_close_request; // Return true to allow close
    std::function<void(double now_seconds)> on_tick;
    std::function<void(bool focused)> on_focus;
};

inline double monotonic_now_seconds() noexcept {
    using clock = std::chrono::steady_clock;
    static const auto start = clock::now();
    const auto elapsed = clock::now() - start;
    return std::chrono::duration<double>(elapsed).count();
}

class PlatformWindow {
public:
    virtual ~PlatformWindow() = default;

    virtual bool create(const WindowConfig& config, WindowCallbacks callbacks) = 0;
    virtual int run() = 0;
    virtual void request_redraw() = 0;
    virtual void request_close() = 0;

    virtual void set_title(std::string_view utf8_title) = 0;
    virtual void set_dark_titlebar(bool enabled,
                                   Color caption_color = Color::from_hex(0x16161e)) = 0;
    virtual void set_cursor(CursorShape shape) = 0;

    // Hint to the event loop: true -> high-frequency animation timer (~60Hz),
    // false -> low-power caret blink timer (~500ms) for ~0% idle CPU.
    virtual void set_animation_active(bool active) = 0;

    virtual Size client_size() const = 0;
    virtual float dpi_scale() const = 0;
    virtual Renderer* renderer() = 0;

    // UTF-8 clipboard
    virtual std::string get_clipboard_utf8() const = 0;
    virtual bool set_clipboard_utf8(std::string_view utf8) = 0;

    // Native OS dialogs (returns std::nullopt if cancelled)
    virtual std::optional<std::string> open_file_dialog(std::string_view title = "Open File") = 0;
    virtual std::optional<std::string> save_file_dialog(std::string_view title = "Save File",
                                                        std::string_view default_name = "") = 0;
    virtual std::optional<std::string> open_folder_dialog(std::string_view title = "Open Folder") = 0;

    // Monotonic high-resolution timer in seconds
    virtual double monotonic_seconds() const { return monotonic_now_seconds(); }

    // Optional automated screenshot export (PNG or BMP) for QA/testing.
    virtual bool capture_screenshot(const std::string& utf8_path) {
        (void)utf8_path;
        return false;
    }
};

// Implemented by the active platform backend (Windows, Linux, or macOS).
std::unique_ptr<PlatformWindow> create_platform_window();

} // namespace lotion
