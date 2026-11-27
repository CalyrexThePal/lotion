#include "lotion/platform.hpp"
#include "win32_renderer.hpp"

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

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

// DWM attributes for Windows 10/11 dark mode & custom titlebar color (safe across SDK/MinGW versions)
constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;
constexpr DWORD kDwmwaUseImmersiveDarkModeBefore20H1 = 19;
constexpr DWORD kDwmwaBorderColor = 34;
constexpr DWORD kDwmwaCaptionColor = 35;
constexpr DWORD kDwmwaTextColor = 36;

constexpr UINT_PTR kTickTimerId = 1;
constexpr UINT kAnimTimerMs = 16;   // ~60 Hz while animating
constexpr UINT kIdleTimerMs = 500;  // Caret blink rate (~0% idle CPU)
constexpr UINT kAppIconResourceId = 101; // Matches IDI_APPICON in lotion.rc

const wchar_t* kWindowClassName = L"LotionEditorWindowClass";

std::wstring utf8_to_wide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int len = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), len);
    return out;
}

std::string wide_to_utf8(std::wstring_view wide) {
    if (wide.empty()) {
        return {};
    }
    const int len = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), len, nullptr, nullptr);
    return out;
}

std::string codepoint_to_utf8(uint32_t cp) {
    std::string out;
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    return out;
}

void enable_per_monitor_v2_dpi_awareness() {
    static bool done = false;
    if (done) {
        return;
    }
    done = true;

    using SetProcessDpiAwarenessContextFn = BOOL(WINAPI*)(HANDLE);
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        auto fn = reinterpret_cast<SetProcessDpiAwarenessContextFn>(
            reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")));
        if (fn) {
            // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = (DPI_AWARENESS_CONTEXT)-4
            if (fn(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-4)))) {
                return;
            }
            // Fallback: DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE = -3
            if (fn(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-3)))) {
                return;
            }
        }
    }

    using SetProcessDPIAwareFn = BOOL(WINAPI*)();
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        auto fn = reinterpret_cast<SetProcessDPIAwareFn>(
            reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDPIAware")));
        if (fn) {
            fn();
        }
    }
}

float query_window_dpi_scale(HWND hwnd) {
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        auto fn = reinterpret_cast<GetDpiForWindowFn>(
            reinterpret_cast<void*>(GetProcAddress(user32, "GetDpiForWindow")));
        if (fn && hwnd) {
            const UINT dpi = fn(hwnd);
            if (dpi >= 48 && dpi <= 960) {
                return static_cast<float>(dpi) / 96.0f;
            }
        }
    }
    HDC hdc = GetDC(hwnd);
    int dpi_x = 96;
    if (hdc) {
        dpi_x = GetDeviceCaps(hdc, LOGPIXELSX);
        ReleaseDC(hwnd, hdc);
    }
    return (dpi_x >= 48) ? (static_cast<float>(dpi_x) / 96.0f) : 1.0f;
}

Modifiers query_modifiers() {
    Modifiers m{};
    m.ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    m.shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    m.alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    m.super_key = ((GetKeyState(VK_LWIN) & 0x8000) != 0) ||
                  ((GetKeyState(VK_RWIN) & 0x8000) != 0);
    return m;
}

KeyCode vk_to_keycode(WPARAM vk) {
    if (vk >= 'A' && vk <= 'Z') {
        return static_cast<KeyCode>(static_cast<uint16_t>(KeyCode::A) + (vk - 'A'));
    }
    if (vk >= '0' && vk <= '9') {
        return static_cast<KeyCode>(static_cast<uint16_t>(KeyCode::Digit0) + (vk - '0'));
    }
    if (vk >= VK_F1 && vk <= VK_F12) {
        return static_cast<KeyCode>(static_cast<uint16_t>(KeyCode::F1) + (vk - VK_F1));
    }
    switch (vk) {
        case VK_ESCAPE:     return KeyCode::Escape;
        case VK_RETURN:     return KeyCode::Enter;
        case VK_TAB:        return KeyCode::Tab;
        case VK_BACK:       return KeyCode::Backspace;
        case VK_DELETE:     return KeyCode::Delete;
        case VK_INSERT:     return KeyCode::Insert;
        case VK_LEFT:       return KeyCode::Left;
        case VK_RIGHT:      return KeyCode::Right;
        case VK_UP:         return KeyCode::Up;
        case VK_DOWN:       return KeyCode::Down;
        case VK_HOME:       return KeyCode::Home;
        case VK_END:        return KeyCode::End;
        case VK_PRIOR:      return KeyCode::PageUp;
        case VK_NEXT:       return KeyCode::PageDown;
        case VK_SPACE:      return KeyCode::Space;
        case VK_ADD:        return KeyCode::Plus;
        case VK_SUBTRACT:   return KeyCode::Minus;
        case VK_OEM_PLUS:   return KeyCode::Equal;
        case VK_OEM_MINUS:  return KeyCode::Minus;
        case VK_OEM_COMMA:  return KeyCode::Comma;
        case VK_OEM_PERIOD: return KeyCode::Period;
        case VK_OEM_2:      return KeyCode::Slash;
        case VK_OEM_5:      return KeyCode::Backslash;
        case VK_OEM_1:      return KeyCode::Semicolon;
        case VK_OEM_7:      return KeyCode::Quote;
        case VK_OEM_4:      return KeyCode::LeftBracket;
        case VK_OEM_6:      return KeyCode::RightBracket;
        case VK_OEM_3:      return KeyCode::Grave;
        default:            return KeyCode::Unknown;
    }
}

class Win32Window final : public PlatformWindow {
public:
    Win32Window() = default;
    ~Win32Window() override {
        destroy();
    }

    bool create(const WindowConfig& config, WindowCallbacks callbacks) override {
        callbacks_ = std::move(callbacks);
        enable_per_monitor_v2_dpi_awareness();

        const HRESULT co_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        com_initialized_ = SUCCEEDED(co_hr);

        hinstance_ = GetModuleHandleW(nullptr);
        register_window_class();
        load_cursors();

        // Determine initial monitor DPI for accurate logical -> physical sizing
        POINT cursor_pt{0, 0};
        GetCursorPos(&cursor_pt);
        HMONITOR mon = MonitorFromPoint(cursor_pt, MONITOR_DEFAULTTOPRIMARY);
        UINT mon_dpi = 96;
        using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
        if (HMODULE shcore = LoadLibraryW(L"shcore.dll")) {
            auto fn = reinterpret_cast<GetDpiForMonitorFn>(
                reinterpret_cast<void*>(GetProcAddress(shcore, "GetDpiForMonitor")));
            if (fn && mon) {
                UINT dx = 96, dy = 96;
                if (SUCCEEDED(fn(mon, 0 /* MDT_EFFECTIVE_DPI */, &dx, &dy)) && dx >= 48) {
                    mon_dpi = dx;
                }
            }
            FreeLibrary(shcore);
        }
        dpi_scale_ = static_cast<float>(mon_dpi) / 96.0f;

        const DWORD style = WS_OVERLAPPEDWINDOW;
        const DWORD ex_style = WS_EX_APPWINDOW | WS_EX_ACCEPTFILES;

        RECT rect{
            0,
            0,
            static_cast<LONG>(std::lround(static_cast<float>(config.width) * dpi_scale_)),
            static_cast<LONG>(std::lround(static_cast<float>(config.height) * dpi_scale_))
        };
        AdjustWindowRectEx(&rect, style, FALSE, ex_style);

        const int win_w = rect.right - rect.left;
        const int win_h = rect.bottom - rect.top;

        // Center nicely on primary work area
        RECT work_area{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work_area, 0);
        const int pos_x = work_area.left + std::max<int>(0, ((work_area.right - work_area.left) - win_w) / 2);
        const int pos_y = work_area.top + std::max<int>(0, ((work_area.bottom - work_area.top) - win_h) / 2);

        const std::wstring wtitle = utf8_to_wide(config.title);
        hwnd_ = CreateWindowExW(
            ex_style,
            kWindowClassName,
            wtitle.c_str(),
            style,
            pos_x,
            pos_y,
            win_w,
            win_h,
            nullptr,
            nullptr,
            hinstance_,
            this);

        if (!hwnd_) {
            return false;
        }

        dpi_scale_ = query_window_dpi_scale(hwnd_);
        if (icon_large_) {
            SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon_large_));
        }
        if (icon_small_) {
            SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon_small_));
        }
        titlebar_text_color_ = config.titlebar_text_color;
        set_dark_titlebar(config.dark_titlebar, config.titlebar_color);

        RECT client_rc{};
        GetClientRect(hwnd_, &client_rc);
        physical_width_ = std::max<uint32_t>(1, static_cast<uint32_t>(client_rc.right - client_rc.left));
        physical_height_ = std::max<uint32_t>(1, static_cast<uint32_t>(client_rc.bottom - client_rc.top));

        if (!renderer_.initialize(hwnd_, physical_width_, physical_height_, dpi_scale_)) {
            destroy();
            return false;
        }

        DragAcceptFiles(hwnd_, TRUE);
        update_timer_interval();

        ShowWindow(hwnd_, SW_SHOW);
        UpdateWindow(hwnd_);

        if (callbacks_.on_resize) {
            callbacks_.on_resize(make_resize_event());
        }
        return true;
    }

    int run() override {
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return static_cast<int>(msg.wParam);
    }

    void request_redraw() override {
        if (hwnd_) {
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    void request_close() override {
        if (hwnd_) {
            PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        }
    }

    void set_title(std::string_view utf8_title) override {
        if (!hwnd_) {
            return;
        }
        const std::wstring wtitle = utf8_to_wide(utf8_title);
        SetWindowTextW(hwnd_, wtitle.c_str());
    }

    void set_dark_titlebar(bool enabled, Color caption_color) override {
        if (!hwnd_) {
            return;
        }
        BOOL dark = enabled ? TRUE : FALSE;
        if (FAILED(DwmSetWindowAttribute(hwnd_, kDwmwaUseImmersiveDarkMode, &dark, sizeof(dark)))) {
            DwmSetWindowAttribute(hwnd_, kDwmwaUseImmersiveDarkModeBefore20H1, &dark, sizeof(dark));
        }

        // Windows 11 custom caption, text, and subtle border colors (COLORREF = 0x00BBGGRR)
        const COLORREF cap_ref = RGB(caption_color.r, caption_color.g, caption_color.b);
        DwmSetWindowAttribute(hwnd_, kDwmwaCaptionColor, &cap_ref, sizeof(cap_ref));

        const COLORREF text_ref = RGB(titlebar_text_color_.r, titlebar_text_color_.g, titlebar_text_color_.b);
        DwmSetWindowAttribute(hwnd_, kDwmwaTextColor, &text_ref, sizeof(text_ref));

        const COLORREF border_ref = enabled ? RGB(0x29, 0x2e, 0x42) : RGB(0xd0, 0xd4, 0xdc);
        DwmSetWindowAttribute(hwnd_, kDwmwaBorderColor, &border_ref, sizeof(border_ref));
    }

    void set_cursor(CursorShape shape) override {
        cursor_shape_ = shape;
        if (hwnd_) {
            HCURSOR hc = cursor_for_shape(shape);
            if (hc) {
                SetCursor(hc);
            }
        }
    }

    void set_animation_active(bool active) override {
        if (animation_active_ == active) {
            return;
        }
        animation_active_ = active;
        update_timer_interval();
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
        if (!OpenClipboard(hwnd_)) {
            return {};
        }
        std::string result;
        if (HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
            if (const auto* wptr = static_cast<const wchar_t*>(GlobalLock(data))) {
                result = wide_to_utf8(wptr);
                GlobalUnlock(data);
            }
        }
        CloseClipboard();
        return result;
    }

    bool set_clipboard_utf8(std::string_view utf8) override {
        if (!OpenClipboard(hwnd_)) {
            return false;
        }
        EmptyClipboard();
        const std::wstring wide = utf8_to_wide(utf8);
        const size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (!mem) {
            CloseClipboard();
            return false;
        }
        void* dst = GlobalLock(mem);
        if (!dst) {
            GlobalFree(mem);
            CloseClipboard();
            return false;
        }
        std::memcpy(dst, wide.c_str(), bytes);
        GlobalUnlock(mem);

        if (!SetClipboardData(CF_UNICODETEXT, mem)) {
            GlobalFree(mem);
            CloseClipboard();
            return false;
        }
        CloseClipboard();
        return true;
    }

    std::optional<std::string> open_file_dialog(std::string_view title) override {
        wchar_t path_buf[4096] = {};
        const std::wstring wtitle = utf8_to_wide(title);
        static const wchar_t kFilters[] =
            L"All Files (*.*)\0*.*\0"
            L"Source Code (*.cpp;*.hpp;*.h;*.c;*.py;*.js;*.ts;*.rs;*.json;*.md)\0"
            L"*.cpp;*.hpp;*.h;*.c;*.py;*.js;*.ts;*.rs;*.json;*.md\0"
            L"Text Files (*.txt)\0*.txt\0";

        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd_;
        ofn.lpstrFilter = kFilters;
        ofn.nFilterIndex = 1;
        ofn.lpstrFile = path_buf;
        ofn.nMaxFile = static_cast<DWORD>(std::size(path_buf));
        ofn.lpstrTitle = wtitle.empty() ? L"Open File" : wtitle.c_str();
        ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;

        if (GetOpenFileNameW(&ofn)) {
            return wide_to_utf8(path_buf);
        }
        return std::nullopt;
    }

    std::optional<std::string> save_file_dialog(std::string_view title,
                                                std::string_view default_name) override {
        wchar_t path_buf[4096] = {};
        if (!default_name.empty()) {
            const std::wstring wdef = utf8_to_wide(default_name);
            wcsncpy(path_buf, wdef.c_str(), std::size(path_buf) - 1);
            path_buf[std::size(path_buf) - 1] = L'\0';
        }
        const std::wstring wtitle = utf8_to_wide(title);
        static const wchar_t kFilters[] =
            L"All Files (*.*)\0*.*\0"
            L"Text Files (*.txt)\0*.txt\0";

        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd_;
        ofn.lpstrFilter = kFilters;
        ofn.nFilterIndex = 1;
        ofn.lpstrFile = path_buf;
        ofn.nMaxFile = static_cast<DWORD>(std::size(path_buf));
        ofn.lpstrTitle = wtitle.empty() ? L"Save File" : wtitle.c_str();
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR | OFN_EXPLORER;

        if (GetSaveFileNameW(&ofn)) {
            return wide_to_utf8(path_buf);
        }
        return std::nullopt;
    }

    std::optional<std::string> open_folder_dialog(std::string_view title) override {
        const std::wstring wtitle = utf8_to_wide(title);

        // Prefer modern Vista+ IFileOpenDialog with FOS_PICKFOLDERS
        IFileOpenDialog* dialog = nullptr;
        HRESULT hr = CoCreateInstance(
            CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
            IID_IFileOpenDialog, reinterpret_cast<void**>(&dialog));
        if (SUCCEEDED(hr) && dialog) {
            DWORD opts = 0;
            if (SUCCEEDED(dialog->GetOptions(&opts))) {
                dialog->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
            }
            if (!wtitle.empty()) {
                dialog->SetTitle(wtitle.c_str());
            }
            std::optional<std::string> result;
            if (SUCCEEDED(dialog->Show(hwnd_))) {
                IShellItem* item = nullptr;
                if (SUCCEEDED(dialog->GetResult(&item)) && item) {
                    PWSTR folder_path = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &folder_path)) && folder_path) {
                        result = wide_to_utf8(folder_path);
                        CoTaskMemFree(folder_path);
                    }
                    item->Release();
                }
            }
            dialog->Release();
            return result;
        }

        // Fallback to classic SHBrowseForFolderW
        BROWSEINFOW bi{};
        bi.hwndOwner = hwnd_;
        bi.lpszTitle = wtitle.empty() ? L"Open Folder" : wtitle.c_str();
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
        if (pidl) {
            wchar_t path_buf[MAX_PATH] = {};
            const BOOL ok = SHGetPathFromIDListW(pidl, path_buf);
            CoTaskMemFree(pidl);
            if (ok) {
                return wide_to_utf8(path_buf);
            }
        }
        return std::nullopt;
    }

    bool capture_screenshot(const std::string& utf8_path) override {
        if (!callbacks_.on_paint) {
            return false;
        }
        return renderer_.capture_screenshot(utf8_path, callbacks_.on_paint);
    }

private:
    void destroy() {
        if (hwnd_) {
            KillTimer(hwnd_, kTickTimerId);
            renderer_.shutdown();
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        } else {
            renderer_.shutdown();
        }
        if (com_initialized_) {
            CoUninitialize();
            com_initialized_ = false;
        }
    }

    void register_window_class() {
        icon_large_ = static_cast<HICON>(LoadImageW(
            hinstance_,
            MAKEINTRESOURCEW(kAppIconResourceId),
            IMAGE_ICON,
            GetSystemMetrics(SM_CXICON),
            GetSystemMetrics(SM_CYICON),
            LR_DEFAULTCOLOR | LR_SHARED));
        if (!icon_large_) {
            icon_large_ = LoadIconW(nullptr, IDI_APPLICATION);
        }
        icon_small_ = static_cast<HICON>(LoadImageW(
            hinstance_,
            MAKEINTRESOURCEW(kAppIconResourceId),
            IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON),
            GetSystemMetrics(SM_CYSMICON),
            LR_DEFAULTCOLOR | LR_SHARED));
        if (!icon_small_) {
            icon_small_ = icon_large_;
        }

        static bool registered = false;
        if (registered) {
            return;
        }
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW; // Intentionally omit CS_DBLCLKS for clean 1/2/3-click tracking
        wc.lpfnWndProc = &Win32Window::wnd_proc;
        wc.hInstance = hinstance_;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = icon_large_;
        wc.hIconSm = icon_small_;
        wc.hbrBackground = nullptr;
        wc.lpszClassName = kWindowClassName;
        if (RegisterClassExW(&wc)) {
            registered = true;
        }
    }

    void load_cursors() {
        cursors_[static_cast<size_t>(CursorShape::Arrow)] = LoadCursorW(nullptr, IDC_ARROW);
        cursors_[static_cast<size_t>(CursorShape::IBeam)] = LoadCursorW(nullptr, IDC_IBEAM);
        cursors_[static_cast<size_t>(CursorShape::Hand)] = LoadCursorW(nullptr, IDC_HAND);
        cursors_[static_cast<size_t>(CursorShape::ResizeWE)] = LoadCursorW(nullptr, IDC_SIZEWE);
        cursors_[static_cast<size_t>(CursorShape::ResizeNS)] = LoadCursorW(nullptr, IDC_SIZENS);
    }

    HCURSOR cursor_for_shape(CursorShape shape) const {
        const size_t idx = static_cast<size_t>(shape);
        return (idx < std::size(cursors_)) ? cursors_[idx] : cursors_[0];
    }

    void update_timer_interval() {
        if (!hwnd_) {
            return;
        }
        const UINT ms = animation_active_ ? kAnimTimerMs : kIdleTimerMs;
        SetTimer(hwnd_, kTickTimerId, ms, nullptr);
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

    int compute_click_count(MouseButton btn, int px, int py) {
        const DWORD now = GetMessageTime();
        const DWORD dbl_ms = GetDoubleClickTime();
        const int max_dx = GetSystemMetrics(SM_CXDOUBLECLK);
        const int max_dy = GetSystemMetrics(SM_CYDOUBLECLK);

        if (btn == last_click_button_ &&
            (now - last_click_time_) <= dbl_ms &&
            std::abs(px - last_click_x_) <= max_dx &&
            std::abs(py - last_click_y_) <= max_dy) {
            click_count_ = (click_count_ % 3) + 1;
        } else {
            click_count_ = 1;
        }
        last_click_button_ = btn;
        last_click_time_ = now;
        last_click_x_ = px;
        last_click_y_ = py;
        return click_count_;
    }

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
        Win32Window* self = nullptr;
        if (msg == WM_NCCREATE) {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
            self = static_cast<Win32Window*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->hwnd_ = hwnd;
        } else {
            self = reinterpret_cast<Win32Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }

        if (self) {
            return self->handle_message(hwnd, msg, wparam, lparam);
        }
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    LRESULT handle_message(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
        switch (msg) {
            case WM_ERASEBKGND:
                return 1; // Direct2D paints the entire client area

            case WM_PAINT: {
                PAINTSTRUCT ps{};
                BeginPaint(hwnd, &ps);
                if (callbacks_.on_paint) {
                    callbacks_.on_paint(renderer_);
                }
                EndPaint(hwnd, &ps);
                return 0;
            }

            case WM_PRINTCLIENT: {
                HDC hdc = reinterpret_cast<HDC>(wparam);
                if (hdc && callbacks_.on_paint) {
                    renderer_.render_to_dc(hdc, physical_width_, physical_height_, callbacks_.on_paint);
                }
                return 0;
            }

            case WM_SIZE: {
                if (wparam != SIZE_MINIMIZED) {
                    const uint32_t w = std::max<uint32_t>(1, LOWORD(lparam));
                    const uint32_t h = std::max<uint32_t>(1, HIWORD(lparam));
                    physical_width_ = w;
                    physical_height_ = h;
                    renderer_.resize(w, h, dpi_scale_);
                    if (callbacks_.on_resize) {
                        callbacks_.on_resize(make_resize_event());
                    }
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }

            case WM_DPICHANGED: {
                const UINT new_dpi = HIWORD(wparam);
                dpi_scale_ = std::max(0.5f, static_cast<float>(new_dpi) / 96.0f);
                if (const auto* suggested = reinterpret_cast<const RECT*>(lparam)) {
                    SetWindowPos(
                        hwnd,
                        nullptr,
                        suggested->left,
                        suggested->top,
                        suggested->right - suggested->left,
                        suggested->bottom - suggested->top,
                        SWP_NOZORDER | SWP_NOACTIVATE);
                }
                RECT crc{};
                GetClientRect(hwnd, &crc);
                physical_width_ = std::max<uint32_t>(1, static_cast<uint32_t>(crc.right - crc.left));
                physical_height_ = std::max<uint32_t>(1, static_cast<uint32_t>(crc.bottom - crc.top));
                renderer_.resize(physical_width_, physical_height_, dpi_scale_);
                if (callbacks_.on_resize) {
                    callbacks_.on_resize(make_resize_event());
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }

            case WM_TIMER: {
                if (wparam == kTickTimerId && callbacks_.on_tick) {
                    callbacks_.on_tick(monotonic_seconds());
                }
                return 0;
            }

            case WM_SETFOCUS:
                if (callbacks_.on_focus) {
                    callbacks_.on_focus(true);
                }
                return 0;

            case WM_KILLFOCUS:
                pending_high_surrogate_ = 0;
                if (callbacks_.on_focus) {
                    callbacks_.on_focus(false);
                }
                return 0;

            case WM_SETCURSOR:
                if (LOWORD(lparam) == HTCLIENT) {
                    if (HCURSOR hc = cursor_for_shape(cursor_shape_)) {
                        SetCursor(hc);
                        return TRUE;
                    }
                }
                break;

            case WM_KEYDOWN:
            case WM_SYSKEYDOWN: {
                // Allow Alt+F4 to reach DefWindowProc
                if (msg == WM_SYSKEYDOWN && wparam == VK_F4) {
                    break;
                }
                if (callbacks_.on_key) {
                    KeyEvent ev{};
                    ev.key = vk_to_keycode(wparam);
                    ev.mods = query_modifiers();
                    ev.pressed = true;
                    ev.repeat = ((lparam & (1 << 30)) != 0);
                    ev.is_text_input = false;
                    callbacks_.on_key(ev);
                }
                return 0;
            }

            case WM_KEYUP:
            case WM_SYSKEYUP: {
                if (callbacks_.on_key) {
                    KeyEvent ev{};
                    ev.key = vk_to_keycode(wparam);
                    ev.mods = query_modifiers();
                    ev.pressed = false;
                    ev.repeat = false;
                    ev.is_text_input = false;
                    callbacks_.on_key(ev);
                }
                return 0;
            }

            case WM_CHAR: {
                const wchar_t ch = static_cast<wchar_t>(wparam);
                const Modifiers mods = query_modifiers();
                // Ignore Ctrl+<key> control codes (except AltGr which sets both Ctrl+Alt)
                if (mods.ctrl && !mods.alt) {
                    return 0;
                }
                // Handle UTF-16 surrogate pairs cleanly
                uint32_t cp = 0;
                if (ch >= 0xD800 && ch <= 0xDBFF) {
                    pending_high_surrogate_ = ch;
                    return 0;
                } else if (ch >= 0xDC00 && ch <= 0xDFFF) {
                    if (pending_high_surrogate_ != 0) {
                        cp = 0x10000u +
                             ((static_cast<uint32_t>(pending_high_surrogate_ - 0xD800u) << 10) |
                              static_cast<uint32_t>(ch - 0xDC00u));
                        pending_high_surrogate_ = 0;
                    } else {
                        return 0;
                    }
                } else {
                    pending_high_surrogate_ = 0;
                    cp = static_cast<uint32_t>(ch);
                }

                // Filter control characters (Enter/Tab/Backspace/Esc are dispatched via WM_KEYDOWN)
                if (cp < 0x20u || cp == 0x7Fu) {
                    return 0;
                }

                if (callbacks_.on_key) {
                    KeyEvent ev{};
                    ev.key = KeyCode::Unknown;
                    ev.mods = mods;
                    ev.pressed = true;
                    ev.repeat = ((lparam & (1 << 30)) != 0);
                    ev.is_text_input = true;
                    ev.text = codepoint_to_utf8(cp);
                    callbacks_.on_key(ev);
                }
                return 0;
            }

            case WM_MOUSEMOVE: {
                if (!tracking_mouse_leave_) {
                    TRACKMOUSEEVENT tme{};
                    tme.cbSize = sizeof(tme);
                    tme.dwFlags = TME_LEAVE;
                    tme.hwndTrack = hwnd;
                    if (TrackMouseEvent(&tme)) {
                        tracking_mouse_leave_ = true;
                    }
                }
                if (callbacks_.on_mouse) {
                    MouseEvent ev{};
                    ev.type = MouseEventType::Move;
                    ev.x = static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_;
                    ev.y = static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_;
                    ev.mods = query_modifiers();
                    callbacks_.on_mouse(ev);
                }
                return 0;
            }

            case WM_MOUSELEAVE: {
                tracking_mouse_leave_ = false;
                if (callbacks_.on_mouse) {
                    MouseEvent ev{};
                    ev.type = MouseEventType::Leave;
                    ev.mods = query_modifiers();
                    callbacks_.on_mouse(ev);
                }
                return 0;
            }

            case WM_LBUTTONDOWN:
            case WM_RBUTTONDOWN:
            case WM_MBUTTONDOWN: {
                const MouseButton btn = (msg == WM_LBUTTONDOWN) ? MouseButton::Left
                                      : (msg == WM_RBUTTONDOWN) ? MouseButton::Right
                                                                : MouseButton::Middle;
                const int px = GET_X_LPARAM(lparam);
                const int py = GET_Y_LPARAM(lparam);
                if (btn == MouseButton::Left) {
                    SetCapture(hwnd);
                }
                if (callbacks_.on_mouse) {
                    MouseEvent ev{};
                    ev.type = MouseEventType::Down;
                    ev.button = btn;
                    ev.x = static_cast<float>(px) / dpi_scale_;
                    ev.y = static_cast<float>(py) / dpi_scale_;
                    ev.click_count = compute_click_count(btn, px, py);
                    ev.mods = query_modifiers();
                    callbacks_.on_mouse(ev);
                }
                return 0;
            }

            case WM_LBUTTONUP:
            case WM_RBUTTONUP:
            case WM_MBUTTONUP: {
                const MouseButton btn = (msg == WM_LBUTTONUP) ? MouseButton::Left
                                      : (msg == WM_RBUTTONUP) ? MouseButton::Right
                                                              : MouseButton::Middle;
                if (btn == MouseButton::Left && GetCapture() == hwnd) {
                    ReleaseCapture();
                }
                if (callbacks_.on_mouse) {
                    MouseEvent ev{};
                    ev.type = MouseEventType::Up;
                    ev.button = btn;
                    ev.x = static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_;
                    ev.y = static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_;
                    ev.mods = query_modifiers();
                    callbacks_.on_mouse(ev);
                }
                return 0;
            }

            case WM_MOUSEWHEEL:
            case WM_MOUSEHWHEEL: {
                POINT pt{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
                ScreenToClient(hwnd, &pt);
                const float delta = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wparam)) /
                                    static_cast<float>(WHEEL_DELTA);
                if (callbacks_.on_mouse) {
                    MouseEvent ev{};
                    ev.type = MouseEventType::Wheel;
                    ev.x = static_cast<float>(pt.x) / dpi_scale_;
                    ev.y = static_cast<float>(pt.y) / dpi_scale_;
                    if (msg == WM_MOUSEWHEEL) {
                        ev.wheel_dy = delta;
                    } else {
                        ev.wheel_dx = delta;
                    }
                    ev.mods = query_modifiers();
                    callbacks_.on_mouse(ev);
                }
                return 0;
            }

            case WM_DROPFILES: {
                HDROP hdrop = reinterpret_cast<HDROP>(wparam);
                const UINT count = DragQueryFileW(hdrop, 0xFFFFFFFFu, nullptr, 0);
                FileDropEvent ev{};
                ev.paths.reserve(count);
                for (UINT i = 0; i < count; ++i) {
                    const UINT chars = DragQueryFileW(hdrop, i, nullptr, 0);
                    if (chars > 0) {
                        std::wstring wpath(chars + 1, L'\0');
                        DragQueryFileW(hdrop, i, wpath.data(), chars + 1);
                        wpath.resize(chars);
                        ev.paths.push_back(wide_to_utf8(wpath));
                    }
                }
                DragFinish(hdrop);
                if (!ev.paths.empty() && callbacks_.on_file_drop) {
                    callbacks_.on_file_drop(ev);
                }
                return 0;
            }

            case WM_CLOSE: {
                bool allow = true;
                if (callbacks_.on_close_request) {
                    allow = callbacks_.on_close_request();
                }
                if (allow) {
                    DestroyWindow(hwnd);
                }
                return 0;
            }

            case WM_DESTROY: {
                KillTimer(hwnd, kTickTimerId);
                renderer_.shutdown();
                hwnd_ = nullptr;
                PostQuitMessage(0);
                return 0;
            }

            default:
                break;
        }
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    HINSTANCE hinstance_ = nullptr;
    HWND hwnd_ = nullptr;
    HICON icon_large_ = nullptr;
    HICON icon_small_ = nullptr;
    bool com_initialized_ = false;
    bool animation_active_ = false;
    bool tracking_mouse_leave_ = false;

    uint32_t physical_width_ = 1280;
    uint32_t physical_height_ = 800;
    float dpi_scale_ = 1.0f;
    Color titlebar_text_color_ = Color::from_hex(0xc0caf5);

    CursorShape cursor_shape_ = CursorShape::Arrow;
    HCURSOR cursors_[5] = {};

    wchar_t pending_high_surrogate_ = 0;

    MouseButton last_click_button_ = MouseButton::None;
    DWORD last_click_time_ = 0;
    int last_click_x_ = 0;
    int last_click_y_ = 0;
    int click_count_ = 1;

    WindowCallbacks callbacks_{};
    Win32Renderer renderer_{};
};

} // namespace

std::unique_ptr<PlatformWindow> create_platform_window() {
    return std::make_unique<Win32Window>();
}

} // namespace lotion
