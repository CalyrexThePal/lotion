#include "lotion/platform.hpp"
#include "linux_renderer.hpp"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xresource.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>

// <X11/X.h> defines object-like macros that collide with Lotion identifiers:
// `CursorShape` (the enum in lotion/platform.hpp) and `None` (MouseButton::None).
// Drop them here; X11's "no resource/atom" value is spelled kXNone below.
#ifdef CursorShape
#undef CursorShape
#endif
#ifdef None
#undef None
#endif

#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lotion {

namespace {

// X11's `None` (0L): the null XID/Atom, e.g. "no property" in SelectionNotify.
constexpr XID kXNone = 0L;

constexpr int kAnimTimeoutMs = 16;   // ~60 Hz while animating
constexpr int kIdleTimeoutMs = 500;  // Caret blink rate (~0% idle CPU)
constexpr Time kDoubleClickMs = 400;
constexpr int kDoubleClickDist = 6;

float detect_dpi_scale(Display* display) {
    if (const char* gdk = std::getenv("GDK_SCALE")) {
        const float v = std::strtof(gdk, nullptr);
        if (v >= 0.5f && v <= 4.0f) {
            return v;
        }
    }
    if (const char* qt = std::getenv("QT_SCALE_FACTOR")) {
        const float v = std::strtof(qt, nullptr);
        if (v >= 0.5f && v <= 4.0f) {
            return v;
        }
    }
    if (display) {
        XrmInitialize();
        if (char* rms = XResourceManagerString(display)) {
            if (XrmDatabase db = XrmGetStringDatabase(rms)) {
                XrmValue val{};
                char* type = nullptr;
                if (XrmGetResource(db, "Xft.dpi", "Xft.Dpi", &type, &val) && val.addr) {
                    const float dpi = std::strtof(val.addr, nullptr);
                    if (dpi >= 48.0f && dpi <= 480.0f) {
                        XrmDestroyDatabase(db);
                        return dpi / 96.0f;
                    }
                }
                XrmDestroyDatabase(db);
            }
        }
    }
    return 1.0f;
}

Modifiers xstate_to_modifiers(unsigned int state) {
    Modifiers m{};
    m.shift = (state & ShiftMask) != 0;
    m.ctrl = (state & ControlMask) != 0;
    m.alt = (state & Mod1Mask) != 0;
    m.super_key = (state & Mod4Mask) != 0;
    return m;
}

KeyCode keysym_to_keycode(KeySym sym) {
    if (sym >= XK_a && sym <= XK_z) {
        return static_cast<KeyCode>(static_cast<uint16_t>(KeyCode::A) + (sym - XK_a));
    }
    if (sym >= XK_A && sym <= XK_Z) {
        return static_cast<KeyCode>(static_cast<uint16_t>(KeyCode::A) + (sym - XK_A));
    }
    if (sym >= XK_0 && sym <= XK_9) {
        return static_cast<KeyCode>(static_cast<uint16_t>(KeyCode::Digit0) + (sym - XK_0));
    }
    if (sym >= XK_F1 && sym <= XK_F12) {
        return static_cast<KeyCode>(static_cast<uint16_t>(KeyCode::F1) + (sym - XK_F1));
    }
    switch (sym) {
        case XK_Escape:       return KeyCode::Escape;
        case XK_Return:
        case XK_KP_Enter:     return KeyCode::Enter;
        case XK_Tab:
        case XK_ISO_Left_Tab: return KeyCode::Tab;
        case XK_BackSpace:    return KeyCode::Backspace;
        case XK_Delete:
        case XK_KP_Delete:    return KeyCode::Delete;
        case XK_Insert:       return KeyCode::Insert;
        case XK_Left:         return KeyCode::Left;
        case XK_Right:        return KeyCode::Right;
        case XK_Up:           return KeyCode::Up;
        case XK_Down:         return KeyCode::Down;
        case XK_Home:         return KeyCode::Home;
        case XK_End:          return KeyCode::End;
        case XK_Page_Up:      return KeyCode::PageUp;
        case XK_Page_Down:    return KeyCode::PageDown;
        case XK_space:        return KeyCode::Space;
        case XK_plus:
        case XK_KP_Add:       return KeyCode::Plus;
        case XK_minus:
        case XK_KP_Subtract:  return KeyCode::Minus;
        case XK_equal:        return KeyCode::Equal;
        case XK_comma:        return KeyCode::Comma;
        case XK_period:       return KeyCode::Period;
        case XK_slash:        return KeyCode::Slash;
        case XK_backslash:    return KeyCode::Backslash;
        case XK_semicolon:    return KeyCode::Semicolon;
        case XK_apostrophe:   return KeyCode::Quote;
        case XK_bracketleft:  return KeyCode::LeftBracket;
        case XK_bracketright: return KeyCode::RightBracket;
        case XK_grave:        return KeyCode::Grave;
        default:              return KeyCode::Unknown;
    }
}

std::string percent_decode(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    auto hex_val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size()) {
            const int hi = hex_val(in[i + 1]);
            const int lo = hex_val(in[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(in[i]);
    }
    return out;
}

std::vector<std::string> parse_uri_list(std::string_view data) {
    std::vector<std::string> paths;
    size_t pos = 0;
    while (pos < data.size()) {
        size_t eol = data.find('\n', pos);
        if (eol == std::string_view::npos) {
            eol = data.size();
        }
        std::string_view line = data.substr(pos, eol - pos);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (line.starts_with("file://")) {
            std::string_view rest = line.substr(7);
            // Strip optional localhost prefix: file://localhost/path -> /path
            if (rest.starts_with("localhost/")) {
                rest.remove_prefix(9);
            }
            if (!rest.empty()) {
                paths.push_back(percent_decode(rest));
            }
        }
        pos = (eol < data.size()) ? (eol + 1) : data.size();
    }
    return paths;
}

// Run a native dialog helper (zenity or kdialog) via fork+execvp without invoking a shell.
std::optional<std::string> run_dialog_helper(const std::vector<std::string>& args) {
    if (args.empty()) {
        return std::nullopt;
    }
    int pipefd[2];
    if (pipe(pipefd) != 0) {
        return std::nullopt;
    }

    const pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return std::nullopt;
    }
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);

        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& s : args) {
            argv.push_back(const_cast<char*>(s.c_str()));
        }
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }

    close(pipefd[1]);
    std::string output;
    char buf[1024];
    ssize_t n = 0;
    while ((n = read(pipefd[0], buf, sizeof(buf))) > 0) {
        output.append(buf, static_cast<size_t>(n));
    }
    close(pipefd[0]);

    int status = 0;
    waitpid(pid, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        return std::nullopt;
    }
    while (!output.empty() && (output.back() == '\n' || output.back() == '\r')) {
        output.pop_back();
    }
    if (output.empty()) {
        return std::nullopt;
    }
    return output;
}

class LinuxWindow final : public PlatformWindow {
public:
    LinuxWindow() = default;
    ~LinuxWindow() override {
        destroy();
    }

    bool create(const WindowConfig& config, WindowCallbacks callbacks) override {
        callbacks_ = std::move(callbacks);
        XInitThreads();

        display_ = XOpenDisplay(nullptr);
        if (!display_) {
            return false;
        }
        screen_ = DefaultScreen(display_);
        visual_ = DefaultVisual(display_, screen_);
        dpi_scale_ = detect_dpi_scale(display_);

        physical_width_ = std::max<uint32_t>(
            1, static_cast<uint32_t>(std::lround(static_cast<float>(config.width) * dpi_scale_)));
        physical_height_ = std::max<uint32_t>(
            1, static_cast<uint32_t>(std::lround(static_cast<float>(config.height) * dpi_scale_)));

        XSetWindowAttributes attrs{};
        attrs.background_pixel = BlackPixel(display_, screen_);
        attrs.event_mask = ExposureMask | StructureNotifyMask |
                           KeyPressMask | KeyReleaseMask |
                           ButtonPressMask | ButtonReleaseMask |
                           PointerMotionMask | LeaveWindowMask |
                           FocusChangeMask | PropertyChangeMask;

        window_ = XCreateWindow(
            display_,
            RootWindow(display_, screen_),
            0, 0,
            physical_width_, physical_height_,
            0,
            DefaultDepth(display_, screen_),
            InputOutput,
            visual_,
            CWBackPixel | CWEventMask,
            &attrs);

        if (!window_) {
            destroy();
            return false;
        }

        intern_atoms();
        XSetWMProtocols(display_, window_, &atom_wm_delete_, 1);

        // Set WM_CLASS for desktop launcher matching (StartupWMClass=Lotion)
        XClassHint class_hint{};
        class_hint.res_name = const_cast<char*>("lotion");
        class_hint.res_class = const_cast<char*>("Lotion");
        XSetClassHint(display_, window_, &class_hint);

        // Advertise XDND version 5 support for drag-and-drop files
        Atom xdnd_version = 5;
        XChangeProperty(display_, window_, atom_xdnd_aware_, XA_ATOM, 32,
                        PropModeReplace, reinterpret_cast<unsigned char*>(&xdnd_version), 1);

        set_title(config.title);
        set_dark_titlebar(config.dark_titlebar, config.titlebar_color);
        init_cursors();
        init_xim();

        if (!renderer_.initialize(display_, window_, visual_, physical_width_, physical_height_, dpi_scale_)) {
            destroy();
            return false;
        }

        XMapWindow(display_, window_);
        XFlush(display_);
        needs_redraw_ = true;

        if (callbacks_.on_resize) {
            callbacks_.on_resize(make_resize_event());
        }
        return true;
    }

    int run() override {
        running_ = true;
        double last_tick = monotonic_seconds();

        while (running_) {
            // Drain all pending X11 events
            while (XPending(display_) > 0 && running_) {
                XEvent ev{};
                XNextEvent(display_, &ev);
                if (XFilterEvent(&ev, window_)) {
                    continue;
                }
                handle_xevent(ev);
            }

            if (!running_) {
                break;
            }

            if (needs_redraw_) {
                needs_redraw_ = false;
                if (callbacks_.on_paint) {
                    callbacks_.on_paint(renderer_);
                }
                XFlush(display_);
            }

            // Wait efficiently on the X11 socket with adaptive timeout (~0% idle CPU)
            const int timeout_ms = animation_active_ ? kAnimTimeoutMs : kIdleTimeoutMs;
            struct pollfd pfd{};
            pfd.fd = ConnectionNumber(display_);
            pfd.events = POLLIN;
            poll(&pfd, 1, timeout_ms);

            const double now = monotonic_seconds();
            const double interval = animation_active_ ? 0.015 : 0.45;
            if ((now - last_tick) >= interval) {
                last_tick = now;
                if (callbacks_.on_tick) {
                    callbacks_.on_tick(now);
                }
            }
        }
        return 0;
    }

    void request_redraw() override {
        needs_redraw_ = true;
    }

    void request_close() override {
        bool allow = true;
        if (callbacks_.on_close_request) {
            allow = callbacks_.on_close_request();
        }
        if (allow) {
            running_ = false;
        }
    }

    void set_title(std::string_view utf8_title) override {
        if (!display_ || !window_) {
            return;
        }
        std::string title(utf8_title);
        XStoreName(display_, window_, title.c_str());
        XChangeProperty(display_, window_, atom_net_wm_name_, atom_utf8_string_, 8,
                        PropModeReplace,
                        reinterpret_cast<const unsigned char*>(title.data()),
                        static_cast<int>(title.size()));
        XFlush(display_);
    }

    void set_dark_titlebar(bool enabled, Color /*caption_color*/) override {
        if (!display_ || !window_) {
            return;
        }
        const char* variant = enabled ? "dark" : "light";
        XChangeProperty(display_, window_, atom_gtk_theme_variant_, atom_utf8_string_, 8,
                        PropModeReplace,
                        reinterpret_cast<const unsigned char*>(variant),
                        static_cast<int>(std::strlen(variant)));
        XFlush(display_);
    }

    void set_cursor(CursorShape shape) override {
        if (!display_ || !window_) {
            return;
        }
        const size_t idx = static_cast<size_t>(shape);
        if (idx < std::size(cursors_) && cursors_[idx]) {
            XDefineCursor(display_, window_, cursors_[idx]);
            XFlush(display_);
        }
    }

    void set_animation_active(bool active) override {
        animation_active_ = active;
    }

    Size client_size() const override {
        return Size{
            static_cast<float>(physical_width_) / dpi_scale_,
            static_cast<float>(physical_height_) / dpi_scale_
        };
    }

    float dpi_scale() const override {
        return dpi_scale_;
    }

    Renderer* renderer() override {
        return &renderer_;
    }

    std::string get_clipboard_utf8() const override {
        if (!display_ || !window_) {
            return {};
        }
        if (XGetSelectionOwner(display_, atom_clipboard_) == window_) {
            return clipboard_text_;
        }

        XConvertSelection(display_, atom_clipboard_, atom_utf8_string_,
                          atom_lotion_clip_, window_, CurrentTime);
        XFlush(display_);

        const double deadline = monotonic_now_seconds() + 0.5;
        while (monotonic_now_seconds() < deadline) {
            XEvent ev{};
            if (XCheckTypedWindowEvent(display_, window_, SelectionNotify, &ev)) {
                if (ev.xselection.property == kXNone) {
                    return {};
                }
                Atom actual_type = kXNone;
                int actual_format = 0;
                unsigned long nitems = 0;
                unsigned long bytes_after = 0;
                unsigned char* data = nullptr;
                std::string result;
                if (XGetWindowProperty(display_, window_, atom_lotion_clip_,
                                       0, 1024 * 1024, True, AnyPropertyType,
                                       &actual_type, &actual_format,
                                       &nitems, &bytes_after, &data) == Success && data) {
                    result.assign(reinterpret_cast<const char*>(data), nitems);
                    XFree(data);
                }
                return result;
            }
            struct pollfd pfd{};
            pfd.fd = ConnectionNumber(display_);
            pfd.events = POLLIN;
            poll(&pfd, 1, 20);
        }
        return {};
    }

    bool set_clipboard_utf8(std::string_view utf8) override {
        if (!display_ || !window_) {
            return false;
        }
        clipboard_text_.assign(utf8);
        XSetSelectionOwner(display_, atom_clipboard_, window_, CurrentTime);
        XFlush(display_);
        return XGetSelectionOwner(display_, atom_clipboard_) == window_;
    }

    std::optional<std::string> open_file_dialog(std::string_view title) override {
        const std::string t = title.empty() ? "Open File" : std::string(title);
        if (auto res = run_dialog_helper({"zenity", "--file-selection", "--title=" + t})) {
            return res;
        }
        return run_dialog_helper({"kdialog", "--getopenfilename", ".", "--title", t});
    }

    std::optional<std::string> save_file_dialog(std::string_view title,
                                                std::string_view default_name) override {
        const std::string t = title.empty() ? "Save File" : std::string(title);
        std::vector<std::string> zenity_args = {
            "zenity", "--file-selection", "--save", "--confirm-overwrite", "--title=" + t
        };
        if (!default_name.empty()) {
            zenity_args.push_back("--filename=" + std::string(default_name));
        }
        if (auto res = run_dialog_helper(zenity_args)) {
            return res;
        }
        return run_dialog_helper({"kdialog", "--getsavefilename",
                                  default_name.empty() ? "." : std::string(default_name),
                                  "--title", t});
    }

    std::optional<std::string> open_folder_dialog(std::string_view title) override {
        const std::string t = title.empty() ? "Open Folder" : std::string(title);
        if (auto res = run_dialog_helper({"zenity", "--file-selection", "--directory", "--title=" + t})) {
            return res;
        }
        return run_dialog_helper({"kdialog", "--getexistingdirectory", ".", "--title", t});
    }

    bool capture_screenshot(const std::string& utf8_path) override {
        if (callbacks_.on_paint) {
            callbacks_.on_paint(renderer_);
        }
        return renderer_.save_png(utf8_path);
    }

private:
    void intern_atoms() {
        atom_wm_delete_ = XInternAtom(display_, "WM_DELETE_WINDOW", False);
        atom_net_wm_name_ = XInternAtom(display_, "_NET_WM_NAME", False);
        atom_utf8_string_ = XInternAtom(display_, "UTF8_STRING", False);
        atom_gtk_theme_variant_ = XInternAtom(display_, "_GTK_THEME_VARIANT", False);
        atom_clipboard_ = XInternAtom(display_, "CLIPBOARD", False);
        atom_targets_ = XInternAtom(display_, "TARGETS", False);
        atom_lotion_clip_ = XInternAtom(display_, "LOTION_CLIPBOARD_PROP", False);
        atom_xdnd_aware_ = XInternAtom(display_, "XdndAware", False);
        atom_xdnd_enter_ = XInternAtom(display_, "XdndEnter", False);
        atom_xdnd_position_ = XInternAtom(display_, "XdndPosition", False);
        atom_xdnd_status_ = XInternAtom(display_, "XdndStatus", False);
        atom_xdnd_drop_ = XInternAtom(display_, "XdndDrop", False);
        atom_xdnd_finished_ = XInternAtom(display_, "XdndFinished", False);
        atom_xdnd_selection_ = XInternAtom(display_, "XdndSelection", False);
        atom_xdnd_action_copy_ = XInternAtom(display_, "XdndActionCopy", False);
        atom_uri_list_ = XInternAtom(display_, "text/uri-list", False);
    }

    void init_cursors() {
        cursors_[static_cast<size_t>(CursorShape::Arrow)] = XCreateFontCursor(display_, XC_left_ptr);
        cursors_[static_cast<size_t>(CursorShape::IBeam)] = XCreateFontCursor(display_, XC_xterm);
        cursors_[static_cast<size_t>(CursorShape::Hand)] = XCreateFontCursor(display_, XC_hand2);
        cursors_[static_cast<size_t>(CursorShape::ResizeWE)] = XCreateFontCursor(display_, XC_sb_h_double_arrow);
        cursors_[static_cast<size_t>(CursorShape::ResizeNS)] = XCreateFontCursor(display_, XC_sb_v_double_arrow);
    }

    void init_xim() {
        XSetLocaleModifiers("");
        xim_ = XOpenIM(display_, nullptr, nullptr, nullptr);
        if (xim_) {
            xic_ = XCreateIC(xim_,
                             XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                             XNClientWindow, window_,
                             XNFocusWindow, window_,
                             nullptr);
        }
    }

    void destroy() {
        renderer_.shutdown();
        if (xic_) {
            XDestroyIC(xic_);
            xic_ = nullptr;
        }
        if (xim_) {
            XCloseIM(xim_);
            xim_ = nullptr;
        }
        if (display_) {
            for (Cursor& c : cursors_) {
                if (c) {
                    XFreeCursor(display_, c);
                    c = 0;
                }
            }
            if (window_) {
                XDestroyWindow(display_, window_);
                window_ = 0;
            }
            XCloseDisplay(display_);
            display_ = nullptr;
        }
    }

    ResizeEvent make_resize_event() const {
        ResizeEvent ev{};
        ev.physical_width = physical_width_;
        ev.physical_height = physical_height_;
        ev.dpi_scale = dpi_scale_;
        ev.width = static_cast<uint32_t>(std::lround(static_cast<float>(physical_width_) / dpi_scale_));
        ev.height = static_cast<uint32_t>(std::lround(static_cast<float>(physical_height_) / dpi_scale_));
        return ev;
    }

    int compute_click_count(MouseButton btn, int px, int py, Time ts) {
        if (btn == last_click_button_ &&
            (ts - last_click_time_) <= kDoubleClickMs &&
            std::abs(px - last_click_x_) <= kDoubleClickDist &&
            std::abs(py - last_click_y_) <= kDoubleClickDist) {
            click_count_ = (click_count_ % 3) + 1;
        } else {
            click_count_ = 1;
        }
        last_click_button_ = btn;
        last_click_time_ = ts;
        last_click_x_ = px;
        last_click_y_ = py;
        return click_count_;
    }

    void handle_xevent(XEvent& ev) {
        switch (ev.type) {
            case Expose:
                if (ev.xexpose.count == 0) {
                    needs_redraw_ = true;
                }
                break;

            case ConfigureNotify: {
                const uint32_t w = std::max<uint32_t>(1, static_cast<uint32_t>(ev.xconfigure.width));
                const uint32_t h = std::max<uint32_t>(1, static_cast<uint32_t>(ev.xconfigure.height));
                if (w != physical_width_ || h != physical_height_) {
                    physical_width_ = w;
                    physical_height_ = h;
                    renderer_.resize(w, h, dpi_scale_);
                    if (callbacks_.on_resize) {
                        callbacks_.on_resize(make_resize_event());
                    }
                    needs_redraw_ = true;
                }
                break;
            }

            case FocusIn:
                if (xic_) XSetICFocus(xic_);
                if (callbacks_.on_focus) callbacks_.on_focus(true);
                break;

            case FocusOut:
                if (xic_) XUnsetICFocus(xic_);
                if (callbacks_.on_focus) callbacks_.on_focus(false);
                break;

            case KeyPress: {
                const Modifiers mods = xstate_to_modifiers(ev.xkey.state);
                KeySym sym = XLookupKeysym(&ev.xkey, 0);

                if (callbacks_.on_key) {
                    KeyEvent kev{};
                    kev.key = keysym_to_keycode(sym);
                    kev.mods = mods;
                    kev.pressed = true;
                    kev.is_text_input = false;
                    callbacks_.on_key(kev);
                }

                // Dispatch printable UTF-8 text input via XIM/XIC
                if (!mods.ctrl && !mods.alt && !mods.super_key && callbacks_.on_key) {
                    char buf[64] = {};
                    Status status = 0;
                    KeySym text_sym = NoSymbol;
                    int len = 0;
                    if (xic_) {
                        len = Xutf8LookupString(xic_, &ev.xkey, buf, static_cast<int>(sizeof(buf) - 1),
                                                &text_sym, &status);
                    } else {
                        len = XLookupString(&ev.xkey, buf, static_cast<int>(sizeof(buf) - 1),
                                            &text_sym, nullptr);
                    }
                    if (len > 0) {
                        const unsigned char first = static_cast<unsigned char>(buf[0]);
                        if (first >= 0x20u && first != 0x7Fu) {
                            KeyEvent tev{};
                            tev.key = KeyCode::Unknown;
                            tev.mods = mods;
                            tev.pressed = true;
                            tev.is_text_input = true;
                            tev.text.assign(buf, static_cast<size_t>(len));
                            callbacks_.on_key(tev);
                        }
                    }
                }
                break;
            }

            case KeyRelease: {
                if (callbacks_.on_key) {
                    KeySym sym = XLookupKeysym(&ev.xkey, 0);
                    KeyEvent kev{};
                    kev.key = keysym_to_keycode(sym);
                    kev.mods = xstate_to_modifiers(ev.xkey.state);
                    kev.pressed = false;
                    kev.is_text_input = false;
                    callbacks_.on_key(kev);
                }
                break;
            }

            case MotionNotify: {
                if (callbacks_.on_mouse) {
                    MouseEvent mev{};
                    mev.type = MouseEventType::Move;
                    mev.x = static_cast<float>(ev.xmotion.x) / dpi_scale_;
                    mev.y = static_cast<float>(ev.xmotion.y) / dpi_scale_;
                    mev.mods = xstate_to_modifiers(ev.xmotion.state);
                    callbacks_.on_mouse(mev);
                }
                break;
            }

            case LeaveNotify: {
                if (callbacks_.on_mouse) {
                    MouseEvent mev{};
                    mev.type = MouseEventType::Leave;
                    mev.mods = xstate_to_modifiers(ev.xcrossing.state);
                    callbacks_.on_mouse(mev);
                }
                break;
            }

            case ButtonPress: {
                if (!callbacks_.on_mouse) {
                    break;
                }
                const unsigned int b = ev.xbutton.button;
                const float lx = static_cast<float>(ev.xbutton.x) / dpi_scale_;
                const float ly = static_cast<float>(ev.xbutton.y) / dpi_scale_;
                const Modifiers mods = xstate_to_modifiers(ev.xbutton.state);

                if (b == Button4 || b == Button5 || b == 6 || b == 7) {
                    MouseEvent mev{};
                    mev.type = MouseEventType::Wheel;
                    mev.x = lx;
                    mev.y = ly;
                    mev.mods = mods;
                    if (b == Button4) mev.wheel_dy = 1.0f;
                    if (b == Button5) mev.wheel_dy = -1.0f;
                    if (b == 6) mev.wheel_dx = -1.0f;
                    if (b == 7) mev.wheel_dx = 1.0f;
                    callbacks_.on_mouse(mev);
                } else {
                    MouseButton btn = MouseButton::None;
                    if (b == Button1) btn = MouseButton::Left;
                    else if (b == Button2) btn = MouseButton::Middle;
                    else if (b == Button3) btn = MouseButton::Right;
                    if (btn != MouseButton::None) {
                        MouseEvent mev{};
                        mev.type = MouseEventType::Down;
                        mev.button = btn;
                        mev.x = lx;
                        mev.y = ly;
                        mev.click_count = compute_click_count(btn, ev.xbutton.x, ev.xbutton.y, ev.xbutton.time);
                        mev.mods = mods;
                        callbacks_.on_mouse(mev);
                    }
                }
                break;
            }

            case ButtonRelease: {
                if (!callbacks_.on_mouse) {
                    break;
                }
                const unsigned int b = ev.xbutton.button;
                MouseButton btn = MouseButton::None;
                if (b == Button1) btn = MouseButton::Left;
                else if (b == Button2) btn = MouseButton::Middle;
                else if (b == Button3) btn = MouseButton::Right;
                if (btn != MouseButton::None) {
                    MouseEvent mev{};
                    mev.type = MouseEventType::Up;
                    mev.button = btn;
                    mev.x = static_cast<float>(ev.xbutton.x) / dpi_scale_;
                    mev.y = static_cast<float>(ev.xbutton.y) / dpi_scale_;
                    mev.mods = xstate_to_modifiers(ev.xbutton.state);
                    callbacks_.on_mouse(mev);
                }
                break;
            }

            case SelectionRequest: {
                const XSelectionRequestEvent& req = ev.xselectionrequest;
                XSelectionEvent reply{};
                reply.type = SelectionNotify;
                reply.display = req.display;
                reply.requestor = req.requestor;
                reply.selection = req.selection;
                reply.target = req.target;
                reply.time = req.time;
                reply.property = kXNone;

                if (req.selection == atom_clipboard_) {
                    if (req.target == atom_targets_) {
                        Atom targets[] = {atom_targets_, atom_utf8_string_, XA_STRING};
                        XChangeProperty(display_, req.requestor, req.property, XA_ATOM, 32,
                                        PropModeReplace,
                                        reinterpret_cast<unsigned char*>(targets), 3);
                        reply.property = req.property;
                    } else if (req.target == atom_utf8_string_ || req.target == XA_STRING) {
                        XChangeProperty(display_, req.requestor, req.property, req.target, 8,
                                        PropModeReplace,
                                        reinterpret_cast<const unsigned char*>(clipboard_text_.data()),
                                        static_cast<int>(clipboard_text_.size()));
                        reply.property = req.property;
                    }
                }
                XSendEvent(display_, req.requestor, False, 0, reinterpret_cast<XEvent*>(&reply));
                XFlush(display_);
                break;
            }

            case SelectionNotify: {
                if (ev.xselection.selection == atom_xdnd_selection_ && ev.xselection.property != kXNone) {
                    Atom actual_type = kXNone;
                    int actual_format = 0;
                    unsigned long nitems = 0;
                    unsigned long bytes_after = 0;
                    unsigned char* data = nullptr;
                    if (XGetWindowProperty(display_, window_, ev.xselection.property,
                                           0, 1024 * 1024, True, AnyPropertyType,
                                           &actual_type, &actual_format,
                                           &nitems, &bytes_after, &data) == Success && data) {
                        FileDropEvent dev{};
                        dev.paths = parse_uri_list(std::string_view(reinterpret_cast<const char*>(data), nitems));
                        XFree(data);
                        if (!dev.paths.empty() && callbacks_.on_file_drop) {
                            callbacks_.on_file_drop(dev);
                        }
                    }
                    if (xdnd_source_) {
                        XEvent fin{};
                        fin.xclient.type = ClientMessage;
                        fin.xclient.window = xdnd_source_;
                        fin.xclient.message_type = atom_xdnd_finished_;
                        fin.xclient.format = 32;
                        fin.xclient.data.l[0] = static_cast<long>(window_);
                        fin.xclient.data.l[1] = 1;
                        fin.xclient.data.l[2] = static_cast<long>(atom_xdnd_action_copy_);
                        XSendEvent(display_, xdnd_source_, False, NoEventMask, &fin);
                        XFlush(display_);
                    }
                }
                break;
            }

            case ClientMessage: {
                if (static_cast<Atom>(ev.xclient.data.l[0]) == atom_wm_delete_) {
                    request_close();
                } else if (ev.xclient.message_type == atom_xdnd_enter_) {
                    xdnd_source_ = static_cast<Window>(ev.xclient.data.l[0]);
                } else if (ev.xclient.message_type == atom_xdnd_position_) {
                    xdnd_source_ = static_cast<Window>(ev.xclient.data.l[0]);
                    XEvent status{};
                    status.xclient.type = ClientMessage;
                    status.xclient.window = xdnd_source_;
                    status.xclient.message_type = atom_xdnd_status_;
                    status.xclient.format = 32;
                    status.xclient.data.l[0] = static_cast<long>(window_);
                    status.xclient.data.l[1] = 1; // accept drop
                    status.xclient.data.l[4] = static_cast<long>(atom_xdnd_action_copy_);
                    XSendEvent(display_, xdnd_source_, False, NoEventMask, &status);
                    XFlush(display_);
                } else if (ev.xclient.message_type == atom_xdnd_drop_) {
                    xdnd_source_ = static_cast<Window>(ev.xclient.data.l[0]);
                    XConvertSelection(display_, atom_xdnd_selection_, atom_uri_list_,
                                      atom_lotion_clip_, window_, CurrentTime);
                    XFlush(display_);
                }
                break;
            }

            default:
                break;
        }
    }

    Display* display_ = nullptr;
    int screen_ = 0;
    Visual* visual_ = nullptr;
    Window window_ = 0;
    XIM xim_ = nullptr;
    XIC xic_ = nullptr;

    Atom atom_wm_delete_ = kXNone;
    Atom atom_net_wm_name_ = kXNone;
    Atom atom_utf8_string_ = kXNone;
    Atom atom_gtk_theme_variant_ = kXNone;
    Atom atom_clipboard_ = kXNone;
    Atom atom_targets_ = kXNone;
    Atom atom_lotion_clip_ = kXNone;
    Atom atom_xdnd_aware_ = kXNone;
    Atom atom_xdnd_enter_ = kXNone;
    Atom atom_xdnd_position_ = kXNone;
    Atom atom_xdnd_status_ = kXNone;
    Atom atom_xdnd_drop_ = kXNone;
    Atom atom_xdnd_finished_ = kXNone;
    Atom atom_xdnd_selection_ = kXNone;
    Atom atom_xdnd_action_copy_ = kXNone;
    Atom atom_uri_list_ = kXNone;
    Window xdnd_source_ = 0;

    Cursor cursors_[5] = {};

    bool running_ = false;
    bool needs_redraw_ = true;
    bool animation_active_ = false;

    uint32_t physical_width_ = 1280;
    uint32_t physical_height_ = 800;
    float dpi_scale_ = 1.0f;

    std::string clipboard_text_;

    MouseButton last_click_button_ = MouseButton::None;
    Time last_click_time_ = 0;
    int last_click_x_ = 0;
    int last_click_y_ = 0;
    int click_count_ = 1;

    WindowCallbacks callbacks_{};
    LinuxRenderer renderer_{};
};

} // namespace

std::unique_ptr<PlatformWindow> create_platform_window() {
    return std::make_unique<LinuxWindow>();
}

} // namespace lotion
