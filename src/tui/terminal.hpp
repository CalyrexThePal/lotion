#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lotion::tui {

// Keys that do not produce text. Printable input arrives as Key::Char with a
// code point; control combinations arrive as Key::Char + ctrl (e.g. Ctrl+S is
// {Char, 's', ctrl}).
enum class Key : uint8_t {
    None = 0,
    Char,
    Enter,
    Tab,
    Backspace,
    Escape,
    Up,
    Down,
    Left,
    Right,
    Home,
    End,
    PageUp,
    PageDown,
    Insert,
    Delete,
    F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
};

struct Mods {
    bool shift = false;
    bool alt = false;
    bool ctrl = false;

    bool none() const noexcept { return !shift && !alt && !ctrl; }
    bool operator==(const Mods&) const = default;
};

enum class MouseButton : uint8_t { None = 0, Left, Middle, Right, WheelUp, WheelDown, WheelLeft, WheelRight };
enum class MouseAction : uint8_t { Press = 0, Release, Drag, Move };

struct KeyEvent {
    Key key = Key::None;
    char32_t ch = 0; // for Key::Char
    Mods mods{};
};

struct MouseEvent {
    MouseButton button = MouseButton::None;
    MouseAction action = MouseAction::Press;
    int x = 0; // 0-based cell column
    int y = 0; // 0-based cell row
    Mods mods{};
};

struct Event {
    enum class Type : uint8_t { None = 0, Key, Mouse, Resize, Paste } type = Type::None;
    KeyEvent key{};
    MouseEvent mouse{};
    std::string paste; // UTF-8, for Type::Paste
    int width = 0;     // for Type::Resize
    int height = 0;

    static Event make_key(Key k, Mods m = {}, char32_t ch = 0) {
        Event e;
        e.type = Type::Key;
        e.key = KeyEvent{k, ch, m};
        return e;
    }
    static Event make_char(char32_t ch, Mods m = {}) { return make_key(Key::Char, m, ch); }
    static Event make_mouse(MouseButton b, MouseAction a, int x, int y, Mods m = {}) {
        Event e;
        e.type = Type::Mouse;
        e.mouse = MouseEvent{b, a, x, y, m};
        return e;
    }
    static Event make_resize(int w, int h) {
        Event e;
        e.type = Type::Resize;
        e.width = w;
        e.height = h;
        return e;
    }
    static Event make_paste(std::string text) {
        Event e;
        e.type = Type::Paste;
        e.paste = std::move(text);
        return e;
    }
};

struct TermSize {
    int width = 80;
    int height = 24;
};

// Abstract terminal. The real implementations live in terminal_posix.cpp and
// terminal_win32.cpp; tests use an in-memory fake.
class Terminal {
public:
    virtual ~Terminal() = default;

    // Switches to raw mode, alternate screen, mouse and bracketed paste.
    virtual bool start() = 0;
    // Restores the terminal exactly as it was. Safe to call twice.
    virtual void stop() = 0;

    virtual TermSize size() = 0;
    // Waits up to timeout_ms (-1 = forever) and appends any events to `out`.
    virtual void poll_events(int timeout_ms, std::vector<Event>& out) = 0;
    virtual void write(std::string_view bytes) = 0;

    // True-color (24-bit) output is supported.
    virtual bool truecolor() const = 0;

    // System clipboard. Returns false / nullopt when unavailable, in which
    // case the editor falls back to its own clipboard.
    virtual bool set_clipboard(const std::string& utf8) = 0;
    virtual std::optional<std::string> get_clipboard() = 0;
};

std::unique_ptr<Terminal> create_system_terminal();

// Appends the UTF-8 encoding of `cp` to `out`.
void append_utf8(std::string& out, char32_t cp);

} // namespace lotion::tui
