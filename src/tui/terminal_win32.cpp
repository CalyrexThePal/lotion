#if defined(_WIN32)

#include "terminal.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstring>

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
#ifndef DISABLE_NEWLINE_AUTO_RETURN
#define DISABLE_NEWLINE_AUTO_RETURN 0x0008
#endif
#ifndef MOUSE_HWHEELED
#define MOUSE_HWHEELED 0x0008
#endif

namespace lotion::tui {

namespace {

constexpr std::string_view kEnterSeq = "\x1b[?1049h\x1b[?25l";
constexpr std::string_view kLeaveSeq = "\x1b[0m\x1b[?25h\x1b[0 q\x1b[?1049l";

std::string wide_to_utf8(const wchar_t* w, int len) {
    if (len <= 0) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, len, nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, len, out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

Key vk_to_key(WORD vk) {
    switch (vk) {
        case VK_UP: return Key::Up;
        case VK_DOWN: return Key::Down;
        case VK_LEFT: return Key::Left;
        case VK_RIGHT: return Key::Right;
        case VK_HOME: return Key::Home;
        case VK_END: return Key::End;
        case VK_PRIOR: return Key::PageUp;
        case VK_NEXT: return Key::PageDown;
        case VK_INSERT: return Key::Insert;
        case VK_DELETE: return Key::Delete;
        case VK_RETURN: return Key::Enter;
        case VK_TAB: return Key::Tab;
        case VK_BACK: return Key::Backspace;
        case VK_ESCAPE: return Key::Escape;
        default: break;
    }
    if (vk >= VK_F1 && vk <= VK_F12) {
        return static_cast<Key>(static_cast<int>(Key::F1) + (vk - VK_F1));
    }
    return Key::None;
}

class Win32Terminal;
Win32Terminal* g_active = nullptr;

class Win32Terminal final : public Terminal {
public:
    ~Win32Terminal() override { stop(); }

    bool start() override {
        in_ = GetStdHandle(STD_INPUT_HANDLE);
        out_ = GetStdHandle(STD_OUTPUT_HANDLE);
        if (in_ == INVALID_HANDLE_VALUE || out_ == INVALID_HANDLE_VALUE) return false;
        if (!GetConsoleMode(in_, &saved_in_mode_) || !GetConsoleMode(out_, &saved_out_mode_)) {
            return false; // not a console (redirected)
        }
        saved_in_cp_ = GetConsoleCP();
        saved_out_cp_ = GetConsoleOutputCP();
        SetConsoleCP(CP_UTF8);
        SetConsoleOutputCP(CP_UTF8);

        // No ENABLE_PROCESSED_INPUT: Ctrl+C arrives as a key. No quick edit:
        // clicks and drags reach the editor instead of selecting console text.
        const DWORD in_mode = ENABLE_WINDOW_INPUT | ENABLE_MOUSE_INPUT | ENABLE_EXTENDED_FLAGS;
        if (!SetConsoleMode(in_, in_mode)) return false;
        const DWORD out_mode = ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING |
                               DISABLE_NEWLINE_AUTO_RETURN;
        if (!SetConsoleMode(out_, out_mode)) {
            SetConsoleMode(in_, saved_in_mode_);
            return false; // console without VT support (pre-Windows 10)
        }
        started_ = true;
        g_active = this;
        SetConsoleCtrlHandler(on_ctrl, TRUE);
        write(kEnterSeq);
        return true;
    }

    void stop() override {
        if (!started_) return;
        started_ = false;
        write(kLeaveSeq);
        SetConsoleMode(in_, saved_in_mode_);
        SetConsoleMode(out_, saved_out_mode_);
        SetConsoleCP(saved_in_cp_);
        SetConsoleOutputCP(saved_out_cp_);
        SetConsoleCtrlHandler(on_ctrl, FALSE);
        if (g_active == this) g_active = nullptr;
    }

    TermSize size() override {
        CONSOLE_SCREEN_BUFFER_INFO info{};
        if (GetConsoleScreenBufferInfo(out_, &info)) {
            window_top_ = info.srWindow.Top;
            window_left_ = info.srWindow.Left;
            return TermSize{info.srWindow.Right - info.srWindow.Left + 1,
                            info.srWindow.Bottom - info.srWindow.Top + 1};
        }
        return TermSize{80, 24};
    }

    void poll_events(int timeout_ms, std::vector<Event>& out) override {
        const DWORD wait = timeout_ms < 0 ? INFINITE : static_cast<DWORD>(timeout_ms);
        if (WaitForSingleObject(in_, wait) != WAIT_OBJECT_0) return;

        INPUT_RECORD recs[256];
        DWORD count = 0;
        if (!ReadConsoleInputW(in_, recs, 256, &count) || count == 0) return;

        std::vector<Event> batch;
        size_t text_like = 0;
        bool non_text = false;
        for (DWORD i = 0; i < count; ++i) {
            const INPUT_RECORD& r = recs[i];
            if (r.EventType == KEY_EVENT) {
                handle_key(r.Event.KeyEvent, batch, text_like, non_text);
            } else if (r.EventType == MOUSE_EVENT) {
                handle_mouse(r.Event.MouseEvent, batch);
                non_text = true;
            } else if (r.EventType == WINDOW_BUFFER_SIZE_EVENT) {
                const TermSize sz = size();
                batch.push_back(Event::make_resize(sz.width, sz.height));
                non_text = true;
            }
        }

        // Windows consoles deliver a paste as a burst of key events in one
        // read. Typing never produces that, so fold it into a single paste
        // (one undo step, no auto-indent or bracket auto-close per line).
        if (!non_text && text_like >= 3) {
            std::string text;
            for (const Event& e : batch) {
                if (e.key.key == Key::Enter) text.push_back('\n');
                else if (e.key.key == Key::Tab) text.push_back('\t');
                else append_utf8(text, e.key.ch);
            }
            out.push_back(Event::make_paste(std::move(text)));
            return;
        }
        for (Event& e : batch) out.push_back(std::move(e));
    }

    void write(std::string_view bytes) override {
        while (!bytes.empty()) {
            DWORD written = 0;
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(bytes.size(), 1u << 20));
            if (!WriteFile(out_, bytes.data(), chunk, &written, nullptr) || written == 0) return;
            bytes.remove_prefix(written);
        }
    }

    bool truecolor() const override { return true; }

    bool set_clipboard(const std::string& utf8) override {
        const std::wstring w = utf8_to_wide(utf8);
        if (!OpenClipboard(nullptr)) return false;
        EmptyClipboard();
        const size_t bytes = (w.size() + 1) * sizeof(wchar_t);
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        bool ok = false;
        if (mem) {
            if (void* p = GlobalLock(mem)) {
                std::memcpy(p, w.c_str(), bytes);
                GlobalUnlock(mem);
                ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
            }
            if (!ok) GlobalFree(mem);
        }
        CloseClipboard();
        return ok;
    }

    std::optional<std::string> get_clipboard() override {
        if (!OpenClipboard(nullptr)) return std::nullopt;
        std::optional<std::string> result;
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
            if (const auto* p = static_cast<const wchar_t*>(GlobalLock(h))) {
                result = wide_to_utf8(p, static_cast<int>(wcslen(p)));
                GlobalUnlock(h);
            }
        }
        CloseClipboard();
        return result;
    }

private:
    static BOOL WINAPI on_ctrl(DWORD type) {
        if (type == CTRL_CLOSE_EVENT || type == CTRL_LOGOFF_EVENT || type == CTRL_SHUTDOWN_EVENT) {
            if (g_active) g_active->stop();
        }
        return FALSE;
    }

    void handle_key(const KEY_EVENT_RECORD& k, std::vector<Event>& out, size_t& text_like, bool& non_text) {
        if (!k.bKeyDown) return;
        const DWORD st = k.dwControlKeyState;
        Mods m;
        m.shift = (st & SHIFT_PRESSED) != 0;
        m.alt = (st & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) != 0;
        m.ctrl = (st & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
        const wchar_t wc = k.uChar.UnicodeChar;
        // AltGr is reported as Right Alt + Left Ctrl; it types characters.
        const bool altgr = (st & RIGHT_ALT_PRESSED) && (st & LEFT_CTRL_PRESSED) && wc >= 0x20;
        if (altgr) {
            m.alt = false;
            m.ctrl = false;
        }
        const WORD vk = k.wVirtualKeyCode;
        const int repeat = k.wRepeatCount > 0 ? k.wRepeatCount : 1;

        auto emit = [&](Event e, bool is_text) {
            for (int i = 0; i < repeat; ++i) out.push_back(e);
            if (is_text) text_like += static_cast<size_t>(repeat);
            else non_text = true;
        };

        const Key special = vk_to_key(vk);
        if (special != Key::None) {
            const bool texty = (special == Key::Enter || special == Key::Tab) && !m.ctrl && !m.alt;
            emit(Event::make_key(special, m), texty);
            return;
        }

        if (m.ctrl) {
            char32_t c = 0;
            if (vk >= 'A' && vk <= 'Z') c = static_cast<char32_t>(U'a' + (vk - 'A'));
            else if (vk >= '0' && vk <= '9') c = static_cast<char32_t>(vk);
            else if (vk == VK_SPACE) c = U' ';
            else if (vk == VK_OEM_2) c = U'/';
            else if (vk == VK_OEM_MINUS) c = U'-';
            else if (vk == VK_OEM_PLUS) c = U'=';
            else if (vk == VK_OEM_4) c = U'[';
            else if (vk == VK_OEM_6) c = U']';
            else if (vk == VK_OEM_5) c = U'\\';
            else if (wc >= 0x20) c = wc;
            if (c) emit(Event::make_char(c, m), false);
            return;
        }

        if (wc == 0) return; // bare modifier keys, dead keys
        if (wc >= 0xD800 && wc <= 0xDBFF) {
            high_surrogate_ = wc;
            return;
        }
        char32_t cp = wc;
        if (wc >= 0xDC00 && wc <= 0xDFFF) {
            if (!high_surrogate_) return;
            cp = 0x10000 + ((static_cast<char32_t>(high_surrogate_) - 0xD800) << 10) + (wc - 0xDC00);
            high_surrogate_ = 0;
        }
        if (cp < 0x20) return;
        m.shift = false; // already reflected in the character
        emit(Event::make_char(cp, m), !m.alt);
    }

    void handle_mouse(const MOUSE_EVENT_RECORD& me, std::vector<Event>& out) {
        const DWORD st = me.dwControlKeyState;
        Mods m;
        m.shift = (st & SHIFT_PRESSED) != 0;
        m.alt = (st & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) != 0;
        m.ctrl = (st & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
        const int x = me.dwMousePosition.X - window_left_;
        const int y = me.dwMousePosition.Y - window_top_;

        if (me.dwEventFlags & MOUSE_WHEELED) {
            const short delta = static_cast<short>(HIWORD(me.dwButtonState));
            MouseButton b = delta > 0 ? MouseButton::WheelUp : MouseButton::WheelDown;
            if (m.shift) b = delta > 0 ? MouseButton::WheelLeft : MouseButton::WheelRight;
            out.push_back(Event::make_mouse(b, MouseAction::Press, x, y, m));
            return;
        }
        if (me.dwEventFlags & MOUSE_HWHEELED) {
            const short delta = static_cast<short>(HIWORD(me.dwButtonState));
            out.push_back(Event::make_mouse(delta > 0 ? MouseButton::WheelRight : MouseButton::WheelLeft,
                                            MouseAction::Press, x, y, m));
            return;
        }

        struct Map {
            DWORD bit;
            MouseButton btn;
        };
        static constexpr Map kButtons[] = {
            {FROM_LEFT_1ST_BUTTON_PRESSED, MouseButton::Left},
            {RIGHTMOST_BUTTON_PRESSED, MouseButton::Right},
            {FROM_LEFT_2ND_BUTTON_PRESSED, MouseButton::Middle},
        };
        const DWORD now = me.dwButtonState & 0x7;
        const DWORD changed = now ^ buttons_;
        bool emitted = false;
        for (const Map& b : kButtons) {
            if (changed & b.bit) {
                out.push_back(Event::make_mouse(b.btn, (now & b.bit) ? MouseAction::Press : MouseAction::Release,
                                                x, y, m));
                emitted = true;
            }
        }
        buttons_ = now;
        if (!emitted && (me.dwEventFlags & MOUSE_MOVED)) {
            if (now & FROM_LEFT_1ST_BUTTON_PRESSED) {
                if (x != last_x_ || y != last_y_) {
                    out.push_back(Event::make_mouse(MouseButton::Left, MouseAction::Drag, x, y, m));
                }
            } else if (now & FROM_LEFT_2ND_BUTTON_PRESSED) {
                out.push_back(Event::make_mouse(MouseButton::Middle, MouseAction::Drag, x, y, m));
            }
        }
        last_x_ = x;
        last_y_ = y;
    }

    HANDLE in_ = INVALID_HANDLE_VALUE;
    HANDLE out_ = INVALID_HANDLE_VALUE;
    DWORD saved_in_mode_ = 0;
    DWORD saved_out_mode_ = 0;
    UINT saved_in_cp_ = 0;
    UINT saved_out_cp_ = 0;
    bool started_ = false;
    DWORD buttons_ = 0;
    int last_x_ = -1;
    int last_y_ = -1;
    int window_top_ = 0;
    int window_left_ = 0;
    wchar_t high_surrogate_ = 0;
};

} // namespace

std::unique_ptr<Terminal> create_system_terminal() {
    return std::make_unique<Win32Terminal>();
}

} // namespace lotion::tui

#endif // _WIN32
