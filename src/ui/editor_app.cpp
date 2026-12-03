#include "lotion/editor_app.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <utility>

namespace lotion {

namespace {

// All paths in Lotion are UTF-8 strings. Convert through char8_t so that on
// Windows file and folder names with Chinese (or any non-ANSI) characters are
// not mangled by the active code page.
std::filesystem::path u8_path(const std::string& utf8) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string path_u8(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

std::string generic_path_u8(const std::filesystem::path& p) {
    const std::u8string s = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

// Byte offset of the caret position nearest to fractional visual column
// `col`: a click on the left half of a character (one cell, two for CJK, or a
// tab's span) lands before it, on the right half after it.
size_t hit_test_byte_col(std::string_view line, float col, int tab_size) {
    const size_t ts = static_cast<size_t>(std::max(1, tab_size));
    size_t visual = 0;
    for (size_t i = 0; i < line.size();) {
        size_t next = i + 1;
        size_t cells = 1;
        if (line[i] == '\t') {
            cells = ts - (visual % ts);
        } else {
            next = utf8_next_char(line, i);
            size_t len = 0;
            const char32_t cp = utf8_decode_at(line, i, &len);
            if (i + len == next) {
                cells = static_cast<size_t>(codepoint_display_width(cp));
            }
        }
        if (col < static_cast<float>(visual) + static_cast<float>(cells) * 0.5f) {
            return i;
        }
        visual += cells;
        i = next;
    }
    return line.size();
}

constexpr float kCodeLeftPad = 14.0f;
constexpr float kCodeTopPad = 8.0f;
constexpr double kCaretBlinkSeconds = 0.53;
constexpr double kScreenshotSettleSeconds = 1.0;

constexpr std::string_view kWelcomeCpp = R"LOTION(// Welcome to Lotion — Ultrafast Multi-Language Editor (51 Syntaxes • Tokyo Night)
#include <cstdint>
#include <iostream>
#include <string_view>
#include <vector>

namespace lotion {

struct EditorMetrics {
    uint64_t languages_supported = 51;
    double   load_time_ms = 0.08;
    bool     hardware_accelerated = true;
};

/*
 * Crafted for zero-latency editing across 51 programming & markup languages
 * (Python, Go, Rust, TypeScript, C/C++, SQL, YAML, Ruby, Diff, and more),
 * crisp HiDPI text, and an authentic Tokyo Night visual experience.
 */
class FastWorkspace {
public:
    explicit FastWorkspace(std::string_view theme_name)
        : theme_(theme_name) {}

    void highlight_shortcuts() const {
        const std::vector<std::string_view> shortcuts = {
            "Ctrl+Shift+L  -> Syntax / Language Selector (51 languages)",
            "Ctrl+Shift+P  -> Command Palette (switch themes, commands)",
            "Ctrl+P        -> Quick Open file in workspace",
            "Ctrl+F / H    -> Floating Find & Replace (Case / Word / Regex)",
            "Ctrl+D        -> Select next occurrence (Sublime multi-cursor)",
            "Ctrl+B        -> Toggle Explorer sidebar",
            "Ctrl+G        -> Go to line number",
            "Ctrl+/        -> Toggle line comment (language-aware)"
        };

        for (size_t i = 0; i < shortcuts.size(); ++i) {
            if (i < 4) {
                std::cout << "  [*] " << shortcuts[i] << "\n";
            } else {
                std::cout << "  [+] " << shortcuts[i] << "\n";
            }
        }
    }

    constexpr double fps_budget_ms(int refresh_hz = 144) const noexcept {
        return 1000.0 / static_cast<double>(refresh_hz);
    }

private:
    std::string_view theme_;
    EditorMetrics metrics_{};
};

} // namespace lotion

int main() {
    lotion::FastWorkspace editor("Tokyo Night");
    editor.highlight_shortcuts();
    return 0;
}
)LOTION";

constexpr std::string_view kWelcomeConfigJson = R"LOTION({
  "editor": "lotion",
  "version": "1.0.0",
  "syntax": {
    "languages_supported": 51,
    "selector_shortcut": "Ctrl+Shift+L",
    "examples": ["Python", "Go", "Rust", "TypeScript", "C++", "SQL", "YAML", "Diff"]
  },
  "theme": {
    "active": "Tokyo Night",
    "variants": [
      "Tokyo Night",
      "Tokyo Night Storm",
      "Tokyo Night Moon"
    ],
    "palette": {
      "background": "#1a1b26",
      "chrome": "#16161e",
      "accent_blue": "#7aa2f7",
      "accent_magenta": "#bb9af7",
      "accent_cyan": "#7dcfff",
      "accent_green": "#9ece6a",
      "accent_orange": "#ff9e64"
    }
  },
  "typography": {
    "font_family": "JetBrains Mono",
    "fallback": ["Cascadia Code", "Consolas"],
    "tab_size": 4,
    "insert_spaces": true
  },
  "features": {
    "piece_table": true,
    "multi_cursor": true,
    "minimap": true,
    "smooth_scroll": true,
    "zero_idle_cpu": true
  }
}
)LOTION";

bool is_ignored_dir_name(std::string_view name) {
    return name == ".git" || name == "build" || name == "out" ||
           name == "node_modules" || name == ".vs" || name == ".cache" ||
           name == "__pycache__" || name == "target";
}

bool is_printable_input(const KeyEvent& ev) {
    if (ev.text.empty()) {
        return false;
    }
    if ((ev.mods.ctrl && !ev.mods.alt) || ev.mods.super_key) {
        return false;
    }
    const unsigned char c0 = static_cast<unsigned char>(ev.text[0]);
    return c0 >= 0x20 && c0 != 0x7F;
}

void pop_utf8_char(std::string& s) {
    if (s.empty()) {
        return;
    }
    const size_t prev = utf8_prev_char(s, s.size());
    s.erase(prev);
}

} // namespace

EditorApp::EditorApp(PlatformWindow& window, AppLaunchOptions options)
    : window_(window),
      options_(std::move(options)),
      theme_variant_(options_.theme),
      show_sidebar_(options_.show_sidebar),
      show_minimap_(options_.show_minimap),
      word_wrap_(options_.word_wrap) {}

bool EditorApp::start() {
    register_commands();

    const Theme& t = theme();
    WindowConfig cfg{};
    cfg.title = "Lotion";
    cfg.width = options_.width;
    cfg.height = options_.height;
    cfg.dark_titlebar = true;
    cfg.titlebar_color = t.ui.chrome_bg;
    cfg.titlebar_text_color = t.ui.fg_primary;

    WindowCallbacks cbs{};
    cbs.on_paint = [this](Renderer& r) { render(r); };
    cbs.on_key = [this](const KeyEvent& ev) { on_key(ev); };
    cbs.on_mouse = [this](const MouseEvent& ev) { on_mouse(ev); };
    cbs.on_resize = [this](const ResizeEvent& ev) { on_resize(ev); };
    cbs.on_file_drop = [this](const FileDropEvent& ev) { on_file_drop(ev); };
    cbs.on_close_request = [this]() { return on_close_request(); };
    cbs.on_tick = [this](double now) { on_tick(now); };
    cbs.on_focus = [this](bool focused) { on_focus(focused); };

    if (!window_.create(cfg, std::move(cbs))) {
        return false;
    }

    window_.set_dark_titlebar(true, t.ui.chrome_bg);

    if (!options_.folder.empty()) {
        open_folder(options_.folder);
    }

    for (const auto& path : options_.files) {
        open_file(path, options_.encoding);
    }

    if (tabs_.empty()) {
        load_welcome_tabs();
    }

    if (options_.open_find) {
        open_find(false);
        if (!options_.initial_find_query.empty()) {
            find_.query = options_.initial_find_query;
            if (EditorTab* tab = active_tab()) {
                refresh_search_matches(*tab, true);
            }
        }
    }

    if (options_.open_palette) {
        open_palette(PaletteMode::Commands);
    }

    if (options_.language_picker) {
        open_palette(PaletteMode::LanguageSelector);
    }

    if (!options_.screenshot_path.empty()) {
        screenshot_frames_remaining_ = 2;
        screenshot_not_before_ = window_.monotonic_seconds() + kScreenshotSettleSeconds;
    }

    last_caret_reset_ = window_.monotonic_seconds();
    last_tick_time_ = last_caret_reset_;
    update_window_title();
    window_.request_redraw();
    return true;
}

int EditorApp::run() {
    return window_.run();
}

void EditorApp::register_commands() {
    commands_.clear();
    auto add = [&](std::string id, std::string cat, std::string title, std::string shortcut, std::function<void()> fn) {
        commands_.push_back(CommandEntry{std::move(id), std::move(cat), std::move(title), std::move(shortcut), std::move(fn)});
    };

    add("file.new", "File", "New File", "Ctrl+N", [this]() { new_tab(); });
    add("file.open", "File", "Open File...", "Ctrl+O", [this]() {
        if (auto p = window_.open_file_dialog("Open File")) {
            open_file(*p);
        }
    });
    add("file.open_folder", "File", "Open Folder...", "Ctrl+K", [this]() {
        if (auto p = window_.open_folder_dialog("Open Folder")) {
            open_folder(*p);
        }
    });
    add("file.save", "File", "Save", "Ctrl+S", [this]() { save_active_tab(false); });
    add("file.save_as", "File", "Save As...", "Ctrl+Shift+S", [this]() { save_active_tab(true); });
    add("file.close", "File", "Close Tab", "Ctrl+W", [this]() { close_tab(active_tab_); });

    add("view.sidebar", "View", "Toggle Sidebar", "Ctrl+B", [this]() {
        show_sidebar_ = !show_sidebar_;
        show_toast(show_sidebar_ ? "Sidebar shown" : "Sidebar hidden");
        request_redraw();
    });
    add("view.minimap", "View", "Toggle Minimap", "Ctrl+M", [this]() {
        show_minimap_ = !show_minimap_;
        show_toast(show_minimap_ ? "Minimap shown" : "Minimap hidden");
        request_redraw();
    });
    add("view.wrap", "View", "Toggle Word Wrap", "Alt+Z", [this]() {
        word_wrap_ = !word_wrap_;
        show_toast(word_wrap_ ? "Word Wrap: On" : "Word Wrap: Off");
        request_redraw();
    });

    add("theme.night", "Theme", "Tokyo Night", "", [this]() { set_theme(ThemeVariant::TokyoNight); });
    add("theme.storm", "Theme", "Tokyo Night Storm", "", [this]() { set_theme(ThemeVariant::TokyoNightStorm); });
    add("theme.moon", "Theme", "Tokyo Night Moon", "", [this]() { set_theme(ThemeVariant::TokyoNightMoon); });

    add("view.zoom_in", "View", "Zoom In", "Ctrl+=", [this]() {
        font_zoom_ = std::min(2.2f, font_zoom_ + 0.1f);
        if (Renderer* r = window_.renderer()) r->set_font_zoom(font_zoom_);
        show_toast("Zoom: " + std::to_string(static_cast<int>(std::round(font_zoom_ * 100.0f))) + "%");
        request_redraw();
    });
    add("view.zoom_out", "View", "Zoom Out", "Ctrl+-", [this]() {
        font_zoom_ = std::max(0.6f, font_zoom_ - 0.1f);
        if (Renderer* r = window_.renderer()) r->set_font_zoom(font_zoom_);
        show_toast("Zoom: " + std::to_string(static_cast<int>(std::round(font_zoom_ * 100.0f))) + "%");
        request_redraw();
    });
    add("view.zoom_reset", "View", "Reset Zoom", "Ctrl+0", [this]() {
        font_zoom_ = 1.0f;
        if (Renderer* r = window_.renderer()) r->set_font_zoom(font_zoom_);
        show_toast("Zoom: 100%");
        request_redraw();
    });

    add("nav.goto_line", "Navigate", "Go to Line...", "Ctrl+G", [this]() { open_palette(PaletteMode::GotoLine); });
    add("nav.quick_open", "Navigate", "Quick Open File...", "Ctrl+P", [this]() { open_palette(PaletteMode::QuickOpen); });
    add("syntax.set_language", "Syntax", "Set Language...", "Ctrl+Shift+L", [this]() { open_palette(PaletteMode::LanguageSelector); });

    add("edit.find", "Edit", "Find", "Ctrl+F", [this]() { open_find(false); });
    add("edit.replace", "Edit", "Find and Replace", "Ctrl+H", [this]() { open_find(true); });
    add("edit.comment", "Edit", "Toggle Line Comment", "Ctrl+/", [this]() {
        if (EditorTab* tab = active_tab()) {
            tab->doc.toggle_line_comment();
            request_redraw();
        }
    });
    add("edit.duplicate", "Edit", "Duplicate Line", "Ctrl+Shift+D", [this]() {
        if (EditorTab* tab = active_tab()) {
            tab->doc.duplicate_line();
            ensure_primary_cursor_visible();
            request_redraw();
        }
    });
    add("edit.select_next", "Edit", "Select Next Occurrence", "Ctrl+D", [this]() {
        if (EditorTab* tab = active_tab()) {
            tab->doc.select_next_occurrence();
            ensure_primary_cursor_visible();
            request_redraw();
        }
    });
    add("edit.move_up", "Edit", "Move Line Up", "Alt+Up", [this]() {
        if (EditorTab* tab = active_tab()) {
            tab->doc.move_lines_up();
            ensure_primary_cursor_visible();
            request_redraw();
        }
    });
    add("edit.move_down", "Edit", "Move Line Down", "Alt+Down", [this]() {
        if (EditorTab* tab = active_tab()) {
            tab->doc.move_lines_down();
            ensure_primary_cursor_visible();
            request_redraw();
        }
    });
    add("edit.toggle_spaces", "Edit", "Toggle Spaces / Tabs Indentation", "", [this]() {
        if (EditorTab* tab = active_tab()) {
            tab->doc.set_insert_spaces(!tab->doc.insert_spaces());
            show_toast(tab->doc.insert_spaces() ? "Indent: Spaces" : "Indent: Tabs");
            request_redraw();
        }
    });
    for (const TextEncoding enc : kAllEncodings) {
        const std::string name(encoding_name(enc));
        std::string id_suffix;
        for (char c : name) {
            if (c != ' ' && c != '-') id_suffix.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
        add("file.reopen_encoding." + id_suffix, "File", "Reopen with Encoding: " + name, "",
            [this, enc]() { reopen_active_tab_with_encoding(enc); });
        add("file.save_encoding." + id_suffix, "File", "Save with Encoding: " + name, "",
            [this, enc]() { save_active_tab_with_encoding(enc); });
    }
    add("edit.toggle_eol", "Edit", "Convert Line Endings (LF / CRLF)", "", [this]() {
        if (EditorTab* tab = active_tab()) {
            const LineEnding next = (tab->doc.line_ending() == LineEnding::LF) ? LineEnding::CRLF : LineEnding::LF;
            tab->doc.convert_line_endings(next);
            show_toast(next == LineEnding::CRLF ? "Converted to CRLF" : "Converted to LF");
            request_redraw();
        }
    });
}

void EditorApp::load_welcome_tabs() {
    tabs_.clear();

    EditorTab tab1{};
    tab1.doc.set_text(std::string(kWelcomeCpp), "welcome.cpp", LanguageId::Cpp);
    // Place primary caret right on the '{' of highlight_shortcuts() so active line + matching bracket highlight shine
    if (const size_t pos = kWelcomeCpp.find("highlight_shortcuts() const {"); pos != std::string_view::npos) {
        tab1.doc.set_cursor(pos + std::string_view("highlight_shortcuts() const ").size());
    } else {
        tab1.doc.set_cursor(TextPosition{18, 4});
    }
    tabs_.push_back(std::move(tab1));

    EditorTab tab2{};
    tab2.doc.set_text(std::string(kWelcomeConfigJson), "config.json", LanguageId::Json);
    tab2.doc.set_cursor(TextPosition{4, 4});
    tabs_.push_back(std::move(tab2));

    active_tab_ = 0;
}

void EditorApp::update_window_title() {
    std::string title = "Lotion";
    if (const EditorTab* tab = active_tab()) {
        title = tab->doc.display_name();
        if (tab->doc.is_dirty()) {
            title += " *";
        }
        title += " — Lotion";
    }
    window_.set_title(title);
}

void EditorApp::set_theme(ThemeVariant variant) {
    theme_variant_ = variant;
    const Theme& t = theme();
    window_.set_dark_titlebar(true, t.ui.chrome_bg);
    show_toast(std::string("Theme: ") + std::string(t.name));
    request_redraw();
}

void EditorApp::new_tab() {
    EditorTab tab{};
    tab.doc.set_text("", "Untitled-" + std::to_string(tabs_.size() + 1), LanguageId::PlainText);
    tabs_.push_back(std::move(tab));
    active_tab_ = tabs_.size() - 1;
    update_window_title();
    reset_caret_blink();
    request_redraw();
}

bool EditorApp::open_file(const std::string& path, std::optional<TextEncoding> encoding) {
    if (path.empty()) {
        return false;
    }
    // Focus existing tab if already open
    for (size_t i = 0; i < tabs_.size(); ++i) {
        if (!tabs_[i].doc.file_path().empty() && tabs_[i].doc.file_path() == path) {
            switch_tab(i);
            if (encoding && tabs_[i].doc.encoding_id() != *encoding) {
                reopen_active_tab_with_encoding(*encoding);
            }
            return true;
        }
    }

    EditorTab tab{};
    std::string err;
    if (!tab.doc.load_from_file(path, &err, encoding)) {
        show_toast("Open failed: " + err, 4.0);
        return false;
    }

    tabs_.push_back(std::move(tab));
    active_tab_ = tabs_.size() - 1;
    update_window_title();
    const Document& doc = tabs_[active_tab_].doc;
    std::string msg = "Opened " + doc.display_name();
    if (doc.encoding_id() != TextEncoding::UTF8) {
        msg += " (" + std::string(doc.encoding()) + ")";
    }
    show_toast(msg);
    reset_caret_blink();
    request_redraw();
    return true;
}

bool EditorApp::open_folder(const std::string& path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (path.empty() || !fs::exists(u8_path(path), ec) || !fs::is_directory(u8_path(path), ec)) {
        return false;
    }
    workspace_folder_ = path_u8(u8_path(path).lexically_normal());
    workspace_name_ = path_u8(u8_path(workspace_folder_).filename());
    if (workspace_name_.empty()) {
        workspace_name_ = workspace_folder_;
    }
    for (char& c : workspace_name_) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    sidebar_scroll_y_ = 0.0f;
    show_sidebar_ = true;
    rebuild_file_tree();
    collect_quick_open_files();
    show_toast("Folder: " + path_u8(u8_path(workspace_folder_).filename()));
    request_redraw();
    return true;
}

void EditorApp::rebuild_file_tree() {
    file_tree_.clear();
    if (workspace_folder_.empty()) {
        return;
    }
    size_t budget = 600;
    scan_directory(workspace_folder_, 0, 1, budget);
}

void EditorApp::scan_directory(const std::string& dir_path, int depth, int max_depth, size_t& node_budget) {
    namespace fs = std::filesystem;
    if (node_budget == 0) {
        return;
    }

    std::error_code ec;
    std::vector<fs::directory_entry> dirs;
    std::vector<fs::directory_entry> files;

    for (const auto& entry : fs::directory_iterator(u8_path(dir_path), ec)) {
        if (ec) break;
        const std::string name = path_u8(entry.path().filename());
        if (name.empty()) continue;
        if (entry.is_directory(ec)) {
            if (!is_ignored_dir_name(name)) {
                dirs.push_back(entry);
            }
        } else if (entry.is_regular_file(ec)) {
            files.push_back(entry);
        }
    }

    auto by_name = [](const fs::directory_entry& a, const fs::directory_entry& b) {
        return a.path().filename().u8string() < b.path().filename().u8string();
    };
    std::sort(dirs.begin(), dirs.end(), by_name);
    std::sort(files.begin(), files.end(), by_name);

    for (const auto& d : dirs) {
        if (node_budget == 0) return;
        --node_budget;
        const bool expand = (depth < max_depth && dirs.size() <= 8);
        file_tree_.push_back(FileTreeNode{
            path_u8(d.path().filename()),
            path_u8(d.path()),
            true,
            expand,
            depth
        });
        if (expand) {
            scan_directory(path_u8(d.path()), depth + 1, max_depth, node_budget);
        }
    }
    for (const auto& f : files) {
        if (node_budget == 0) return;
        --node_budget;
        file_tree_.push_back(FileTreeNode{
            path_u8(f.path().filename()),
            path_u8(f.path()),
            false,
            false,
            depth
        });
    }
}

void EditorApp::collect_quick_open_files() {
    namespace fs = std::filesystem;
    quick_open_files_.clear();
    if (workspace_folder_.empty()) {
        return;
    }
    std::error_code ec;
    auto it = fs::recursive_directory_iterator(
        u8_path(workspace_folder_), fs::directory_options::skip_permission_denied, ec);
    for (; it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) {
            ec.clear();
            continue;
        }
        if (it->is_directory(ec)) {
            if (is_ignored_dir_name(path_u8(it->path().filename()))) {
                it.disable_recursion_pending();
            }
        } else if (it->is_regular_file(ec)) {
            quick_open_files_.push_back(path_u8(it->path()));
            if (quick_open_files_.size() >= 3000) {
                break;
            }
        }
    }
}

bool EditorApp::reopen_active_tab_with_encoding(TextEncoding encoding) {
    EditorTab* tab = active_tab();
    if (!tab) {
        return false;
    }
    if (tab->doc.is_dirty()) {
        // Reopening re-reads the file and would silently drop these edits.
        show_toast("Save or undo your changes before reopening with another encoding", 4.0);
        return false;
    }
    std::string err;
    if (!tab->doc.reload_with_encoding(encoding, &err)) {
        show_toast("Reopen failed: " + err, 4.0);
        return false;
    }
    tab->search_revision = static_cast<uint64_t>(-1);
    update_window_title();
    show_toast("Reopened as " + std::string(encoding_name(encoding)));
    reset_caret_blink();
    request_redraw();
    return true;
}

bool EditorApp::save_active_tab_with_encoding(TextEncoding encoding) {
    EditorTab* tab = active_tab();
    if (!tab) {
        return false;
    }
    const TextEncoding previous = tab->doc.encoding_id();
    const bool previous_bom = tab->doc.utf16_bom();
    tab->doc.set_encoding(encoding);
    if (!save_active_tab(false)) {
        tab->doc.set_encoding(previous, previous_bom);
        request_redraw();
        return false;
    }
    show_toast("Saved " + tab->doc.display_name() + " as " + std::string(encoding_name(encoding)));
    return true;
}

bool EditorApp::save_active_tab(bool save_as) {
    EditorTab* tab = active_tab();
    if (!tab) {
        return false;
    }
    std::string target = tab->doc.file_path();
    if (save_as || target.empty()) {
        auto chosen = window_.save_file_dialog("Save File", tab->doc.display_name());
        if (!chosen) {
            return false;
        }
        target = *chosen;
    }

    std::string err;
    if (!tab->doc.save_to_file(target, &err)) {
        show_toast("Save failed: " + err, 4.0);
        return false;
    }
    update_window_title();
    show_toast("Saved " + tab->doc.display_name());
    request_redraw();
    return true;
}

void EditorApp::close_tab(size_t index) {
    if (tabs_.empty() || index >= tabs_.size()) {
        return;
    }
    tabs_.erase(tabs_.begin() + static_cast<std::ptrdiff_t>(index));
    if (tabs_.empty()) {
        new_tab();
        return;
    }
    if (active_tab_ >= tabs_.size()) {
        active_tab_ = tabs_.size() - 1;
    }
    update_window_title();
    request_redraw();
}

void EditorApp::switch_tab(size_t index) {
    if (index >= tabs_.size()) {
        return;
    }
    active_tab_ = index;
    if (find_.visible && !find_.query.empty()) {
        refresh_search_matches(tabs_[active_tab_], true);
    }
    update_window_title();
    reset_caret_blink();
    request_redraw();
}

void EditorApp::open_palette(PaletteMode mode) {
    palette_mode_ = mode;
    palette_query_.clear();
    palette_selected_ = 0;
    palette_scroll_ = 0;
    rebuild_palette_items();
    reset_caret_blink();
    request_redraw();
}

void EditorApp::close_palette() {
    palette_mode_ = PaletteMode::None;
    palette_query_.clear();
    palette_items_.clear();
    reset_caret_blink();
    request_redraw();
}

void EditorApp::open_find(bool with_replace) {
    find_.visible = true;
    find_.show_replace = with_replace;
    find_.focus_replace = false;
    if (EditorTab* tab = active_tab()) {
        if (tab->doc.has_selection()) {
            const std::string sel = tab->doc.selected_text();
            if (!sel.empty() && sel.find('\n') == std::string::npos && sel.size() <= 128) {
                find_.query = sel;
            }
        }
        refresh_search_matches(*tab, true);
    }
    reset_caret_blink();
    request_redraw();
}

void EditorApp::close_find() {
    find_.visible = false;
    find_.regex_error.clear();
    reset_caret_blink();
    request_redraw();
}

void EditorApp::show_toast(std::string message, double duration_seconds) {
    toast_message_ = std::move(message);
    toast_expire_time_ = window_.monotonic_seconds() + duration_seconds;
    request_redraw();
}

EditorTab* EditorApp::active_tab() noexcept {
    if (tabs_.empty() || active_tab_ >= tabs_.size()) {
        return nullptr;
    }
    return &tabs_[active_tab_];
}

const EditorTab* EditorApp::active_tab() const noexcept {
    if (tabs_.empty() || active_tab_ >= tabs_.size()) {
        return nullptr;
    }
    return &tabs_[active_tab_];
}

float EditorApp::visual_col_to_x(size_t visual_col, const EditorTab& tab, const FontMetrics& fm) const {
    return layout_.code_viewport.x + kCodeLeftPad + static_cast<float>(visual_col) * fm.char_advance - tab.scroll_x;
}

float EditorApp::max_scroll_y(const EditorTab& tab, const FontMetrics& fm) const {
    const float content_h = kCodeTopPad * 2.0f + static_cast<float>(tab.doc.line_count()) * fm.line_height;
    return std::max(0.0f, content_h - layout_.code_viewport.height * 0.65f);
}

float EditorApp::max_scroll_x(const EditorTab& tab, const FontMetrics& fm) const {
    // Estimate max width from visible window + reasonable margin (keeps O(1) on huge files)
    const size_t total = tab.doc.line_count();
    const size_t first = static_cast<size_t>(std::max(0.0f, std::floor(tab.scroll_y / std::max(12.0f, fm.line_height))));
    const size_t end = std::min(total, first + 120);
    size_t max_cols = 0;
    for (size_t i = first; i < end; ++i) {
        const std::string line = tab.doc.get_line(i);
        const size_t cols = utf8_byte_to_visual_col(line, line.size(), tab.doc.tab_size());
        if (cols > max_cols) {
            max_cols = cols;
        }
    }
    const float needed = kCodeLeftPad * 2.0f + static_cast<float>(max_cols + 8) * fm.char_advance;
    return std::max(0.0f, needed - layout_.code_viewport.width);
}

void EditorApp::clamp_scroll(EditorTab& tab, const FontMetrics& fm) {
    const float max_sy = max_scroll_y(tab, fm);
    const float max_sx = max_scroll_x(tab, fm);
    tab.target_scroll_y = std::clamp(tab.target_scroll_y, 0.0f, max_sy);
    tab.scroll_y = std::clamp(tab.scroll_y, 0.0f, max_sy);
    tab.target_scroll_x = std::clamp(tab.target_scroll_x, 0.0f, max_sx);
    tab.scroll_x = std::clamp(tab.scroll_x, 0.0f, max_sx);
}

void EditorApp::ensure_primary_cursor_visible(bool immediate) {
    EditorTab* tab = active_tab();
    if (!tab || layout_.code_viewport.empty()) {
        return;
    }
    const FontMetrics& fm = last_code_metrics_;
    const float line_h = std::max(12.0f, fm.line_height);
    const TextPosition pos = tab->doc.primary_position();
    const float caret_top = kCodeTopPad + static_cast<float>(pos.line) * line_h;
    const float caret_bot = caret_top + line_h;

    const float margin_y = line_h * 1.5f;
    if (caret_top < tab->target_scroll_y + margin_y) {
        tab->target_scroll_y = std::max(0.0f, caret_top - margin_y);
    } else if (caret_bot > tab->target_scroll_y + layout_.code_viewport.height - margin_y) {
        tab->target_scroll_y = std::max(0.0f, caret_bot - layout_.code_viewport.height + margin_y);
    }

    const std::string line_str = tab->doc.get_line(pos.line);
    const size_t vcol = utf8_byte_to_visual_col(line_str, pos.col, tab->doc.tab_size());
    const float caret_x = kCodeLeftPad + static_cast<float>(vcol) * fm.char_advance;
    const float margin_x = fm.char_advance * 4.0f;
    if (caret_x < tab->target_scroll_x + margin_x) {
        tab->target_scroll_x = std::max(0.0f, caret_x - margin_x);
    } else if (caret_x > tab->target_scroll_x + layout_.code_viewport.width - margin_x) {
        tab->target_scroll_x = std::max(0.0f, caret_x - layout_.code_viewport.width + margin_x);
    }

    if (immediate) {
        tab->scroll_y = tab->target_scroll_y;
        tab->scroll_x = tab->target_scroll_x;
    } else {
        animating_scroll_ = true;
        window_.set_animation_active(true);
    }
    clamp_scroll(*tab, fm);
}

TextPosition EditorApp::screen_to_text_position(const EditorTab& tab, float x, float y, const FontMetrics& fm) const {
    const float line_h = std::max(12.0f, fm.line_height);
    const float char_w = std::max(4.0f, fm.char_advance);

    const float rel_y = (y - layout_.code_viewport.y - kCodeTopPad) + tab.scroll_y;
    const size_t max_line = tab.doc.line_count() > 0 ? tab.doc.line_count() - 1 : 0;
    const size_t line = static_cast<size_t>(std::clamp(std::floor(rel_y / line_h), 0.0f, static_cast<float>(max_line)));

    const float rel_x = (x - layout_.code_viewport.x - kCodeLeftPad) + tab.scroll_x;
    const std::string line_str = tab.doc.get_line(line);
    const size_t byte_col = hit_test_byte_col(line_str, std::max(0.0f, rel_x / char_w), tab.doc.tab_size());
    return TextPosition{line, byte_col};
}

void EditorApp::refresh_search_matches(EditorTab& tab, bool force) {
    if (!force &&
        tab.search_revision == tab.doc.revision() &&
        tab.last_search_query == find_.query &&
        tab.last_search_options.case_sensitive == find_.options.case_sensitive &&
        tab.last_search_options.whole_word == find_.options.whole_word &&
        tab.last_search_options.use_regex == find_.options.use_regex) {
        return;
    }

    find_.regex_error.clear();
    tab.search_revision = tab.doc.revision();
    tab.last_search_query = find_.query;
    tab.last_search_options = find_.options;

    if (find_.query.empty()) {
        tab.search_matches.clear();
        tab.current_match_index = -1;
        return;
    }

    tab.search_matches = SearchEngine::find_all(tab.doc.buffer(), find_.query, find_.options, &find_.regex_error);
    if (tab.search_matches.empty()) {
        tab.current_match_index = -1;
    } else {
        const size_t caret = tab.doc.primary_cursor().start();
        tab.current_match_index = 0;
        for (size_t i = 0; i < tab.search_matches.size(); ++i) {
            if (tab.search_matches[i].start_offset >= caret) {
                tab.current_match_index = static_cast<int>(i);
                break;
            }
        }
    }
}

void EditorApp::find_next_match(bool backwards) {
    EditorTab* tab = active_tab();
    if (!tab || find_.query.empty()) {
        return;
    }
    refresh_search_matches(*tab, false);
    if (tab->search_matches.empty()) {
        return;
    }

    const int n = static_cast<int>(tab->search_matches.size());
    if (tab->current_match_index < 0) {
        tab->current_match_index = backwards ? (n - 1) : 0;
    } else {
        tab->current_match_index = (tab->current_match_index + (backwards ? -1 : 1) + n) % n;
    }

    const auto& m = tab->search_matches[static_cast<size_t>(tab->current_match_index)];
    tab->doc.set_selection(m.start_offset, m.end_offset);
    ensure_primary_cursor_visible();
    request_redraw();
}

void EditorApp::replace_current_match() {
    EditorTab* tab = active_tab();
    if (!tab || find_.query.empty()) {
        return;
    }
    refresh_search_matches(*tab, false);
    if (tab->search_matches.empty()) {
        return;
    }
    if (tab->current_match_index < 0 || tab->current_match_index >= static_cast<int>(tab->search_matches.size())) {
        tab->current_match_index = 0;
    }
    const auto match = tab->search_matches[static_cast<size_t>(tab->current_match_index)];
    if (SearchEngine::replace_one(tab->doc, match, find_.replacement, find_.options, find_.query)) {
        refresh_search_matches(*tab, true);
        if (!tab->search_matches.empty()) {
            tab->current_match_index = std::min<int>(tab->current_match_index, static_cast<int>(tab->search_matches.size()) - 1);
            const auto& next = tab->search_matches[static_cast<size_t>(tab->current_match_index)];
            tab->doc.set_selection(next.start_offset, next.end_offset);
        }
        update_window_title();
        ensure_primary_cursor_visible();
        request_redraw();
    }
}

void EditorApp::replace_all_matches() {
    EditorTab* tab = active_tab();
    if (!tab || find_.query.empty()) {
        return;
    }
    const size_t count = SearchEngine::replace_all(tab->doc, find_.query, find_.replacement, find_.options, &find_.regex_error);
    refresh_search_matches(*tab, true);
    update_window_title();
    show_toast("Replaced " + std::to_string(count) + " occurrence" + (count == 1 ? "" : "s"));
    request_redraw();
}

int EditorApp::palette_max_visible_rows() const noexcept {
    if (palette_mode_ == PaletteMode::LanguageSelector) {
        if (layout_.full.height > 200.0f) {
            const float avail = layout_.full.height - layout_.tab_bar.height - layout_.status_bar.height - 110.0f;
            const int fit = static_cast<int>(avail / layout_.palette_row_height);
            return std::clamp(fit, 5, 13);
        }
        return 12;
    }
    return 9;
}

void EditorApp::rebuild_palette_items() {
    palette_items_.clear();
    palette_selected_ = 0;
    palette_scroll_ = 0;

    if (palette_mode_ == PaletteMode::Commands) {
        for (size_t i = 0; i < commands_.size(); ++i) {
            const auto& cmd = commands_[i];
            const std::string label = cmd.category + ": " + cmd.title;
            if (palette_query_.empty()) {
                palette_items_.push_back(PaletteItem{label, "", cmd.shortcut, {}, 0, static_cast<int>(i), "", LanguageId::PlainText, false});
            } else {
                const FuzzyMatchResult fm = SearchEngine::fuzzy_match(palette_query_, label);
                if (fm.matched) {
                    palette_items_.push_back(PaletteItem{label, "", cmd.shortcut, fm.matched_indices, fm.score, static_cast<int>(i), "", LanguageId::PlainText, false});
                }
            }
        }
        if (!palette_query_.empty()) {
            std::stable_sort(palette_items_.begin(), palette_items_.end(), [](const PaletteItem& a, const PaletteItem& b) {
                return a.score > b.score;
            });
        }
    } else if (palette_mode_ == PaletteMode::QuickOpen) {
        namespace fs = std::filesystem;
        // Include open tabs first + workspace files
        std::vector<std::pair<std::string, std::string>> candidates;
        for (const auto& t : tabs_) {
            candidates.emplace_back(t.doc.display_name(), t.doc.file_path());
        }
        for (const auto& fp : quick_open_files_) {
            std::error_code ec;
            const std::string rel = generic_path_u8(fs::relative(u8_path(fp), u8_path(workspace_folder_), ec));
            candidates.emplace_back(rel.empty() ? path_u8(u8_path(fp).filename()) : rel, fp);
        }

        for (size_t i = 0; i < candidates.size(); ++i) {
            const auto& [label, full_path] = candidates[i];
            const std::string detail = full_path.empty() ? "open tab" : path_u8(u8_path(full_path).parent_path().filename());
            if (palette_query_.empty()) {
                palette_items_.push_back(PaletteItem{label, detail, "", {}, 0, full_path.empty() ? static_cast<int>(i) : -1, full_path, LanguageId::PlainText, false});
            } else {
                const FuzzyMatchResult fm = SearchEngine::fuzzy_match(palette_query_, label);
                if (fm.matched) {
                    palette_items_.push_back(PaletteItem{label, detail, "", fm.matched_indices, fm.score, full_path.empty() ? static_cast<int>(i) : -1, full_path, LanguageId::PlainText, false});
                }
            }
            if (palette_items_.size() >= 100 && palette_query_.empty()) {
                break;
            }
        }
        if (!palette_query_.empty()) {
            std::stable_sort(palette_items_.begin(), palette_items_.end(), [](const PaletteItem& a, const PaletteItem& b) {
                return a.score > b.score;
            });
        }
    } else if (palette_mode_ == PaletteMode::LanguageSelector) {
        const LanguageId active_lang = active_tab() ? active_tab()->doc.language() : LanguageId::PlainText;
        int active_row = -1;

        for (LanguageId lang : all_languages()) {
            const std::string label(language_name(lang));
            const std::string exts(language_extensions(lang));
            const bool is_active = (lang == active_lang);

            if (palette_query_.empty()) {
                if (is_active) {
                    active_row = static_cast<int>(palette_items_.size());
                }
                palette_items_.push_back(PaletteItem{label, exts, "", {}, 0, -1, "", lang, is_active});
            } else {
                const FuzzyMatchResult fm_name = SearchEngine::fuzzy_match(palette_query_, label);
                if (fm_name.matched) {
                    palette_items_.push_back(PaletteItem{label, exts, "", fm_name.matched_indices, fm_name.score + 50, -1, "", lang, is_active});
                } else if (!exts.empty()) {
                    const FuzzyMatchResult fm_ext = SearchEngine::fuzzy_match(palette_query_, exts);
                    if (fm_ext.matched) {
                        palette_items_.push_back(PaletteItem{label, exts, "", {}, fm_ext.score, -1, "", lang, is_active});
                    }
                }
            }
        }

        if (!palette_query_.empty()) {
            std::stable_sort(palette_items_.begin(), palette_items_.end(), [](const PaletteItem& a, const PaletteItem& b) {
                return a.score > b.score;
            });
        } else if (active_row >= 0) {
            palette_selected_ = active_row;
            const int max_vis = palette_max_visible_rows();
            const int max_scroll = std::max(0, static_cast<int>(palette_items_.size()) - max_vis);
            if (palette_selected_ >= max_vis) {
                palette_scroll_ = std::clamp(palette_selected_ - max_vis / 2, 0, max_scroll);
            }
        }
    }
}

void EditorApp::execute_palette_selection() {
    if (palette_mode_ == PaletteMode::GotoLine) {
        if (EditorTab* tab = active_tab()) {
            size_t line_num = 0;
            for (char c : palette_query_) {
                if (std::isdigit(static_cast<unsigned char>(c))) {
                    line_num = line_num * 10 + static_cast<size_t>(c - '0');
                }
            }
            if (line_num > 0) {
                tab->doc.goto_line(line_num);
                ensure_primary_cursor_visible();
            }
        }
        close_palette();
        return;
    }

    if (palette_items_.empty() || palette_selected_ < 0 || palette_selected_ >= static_cast<int>(palette_items_.size())) {
        close_palette();
        return;
    }

    const PaletteItem chosen = palette_items_[static_cast<size_t>(palette_selected_)];
    const PaletteMode mode = palette_mode_;
    close_palette();

    if (mode == PaletteMode::Commands) {
        if (chosen.command_index >= 0 && chosen.command_index < static_cast<int>(commands_.size())) {
            commands_[static_cast<size_t>(chosen.command_index)].action();
        }
    } else if (mode == PaletteMode::QuickOpen) {
        if (!chosen.file_path.empty()) {
            open_file(chosen.file_path);
        } else if (chosen.command_index >= 0 && chosen.command_index < static_cast<int>(tabs_.size())) {
            switch_tab(static_cast<size_t>(chosen.command_index));
        }
    } else if (mode == PaletteMode::LanguageSelector) {
        if (EditorTab* tab = active_tab()) {
            tab->doc.set_language(chosen.language);
            show_toast(std::string("Syntax: ") + std::string(language_name(chosen.language)));
            request_redraw();
        }
    }
}

void EditorApp::on_key(const KeyEvent& ev) {
    if (!ev.pressed) {
        return;
    }

    // Global shortcuts that work regardless of active overlay
    if (!ev.is_text_input && ev.mods.primary()) {
        if (ev.mods.shift && ev.key == KeyCode::P) {
            if (palette_mode_ == PaletteMode::Commands) close_palette();
            else open_palette(PaletteMode::Commands);
            return;
        }
        if (ev.mods.shift && ev.key == KeyCode::L) {
            if (palette_mode_ == PaletteMode::LanguageSelector) close_palette();
            else open_palette(PaletteMode::LanguageSelector);
            return;
        }
        if (!ev.mods.shift && ev.key == KeyCode::P) {
            if (palette_mode_ == PaletteMode::QuickOpen) close_palette();
            else open_palette(PaletteMode::QuickOpen);
            return;
        }
        if (!ev.mods.shift && ev.key == KeyCode::G) {
            if (palette_mode_ == PaletteMode::GotoLine) close_palette();
            else open_palette(PaletteMode::GotoLine);
            return;
        }
        if (!ev.mods.shift && ev.key == KeyCode::B) {
            show_sidebar_ = !show_sidebar_;
            request_redraw();
            return;
        }
    }

    if (palette_mode_ != PaletteMode::None) {
        handle_palette_key(ev);
        return;
    }
    if (find_.visible) {
        // Let Escape / Find inputs route to find overlay; allow global Ctrl+S / Ctrl+F / Ctrl+H
        if (!ev.is_text_input && ev.mods.primary() && ev.key == KeyCode::F) {
            find_.focus_replace = false;
            reset_caret_blink();
            request_redraw();
            return;
        }
        if (!ev.is_text_input && ev.mods.primary() && ev.key == KeyCode::H) {
            find_.show_replace = true;
            find_.focus_replace = true;
            reset_caret_blink();
            request_redraw();
            return;
        }
        handle_find_key(ev);
        return;
    }

    handle_editor_key(ev);
}

void EditorApp::handle_palette_key(const KeyEvent& ev) {
    if (ev.is_text_input) {
        if (is_printable_input(ev)) {
            if (palette_mode_ == PaletteMode::GotoLine) {
                for (char c : ev.text) {
                    if (std::isdigit(static_cast<unsigned char>(c))) {
                        palette_query_.push_back(c);
                    }
                }
            } else {
                palette_query_ += ev.text;
            }
            rebuild_palette_items();
            reset_caret_blink();
            request_redraw();
        }
        return;
    }

    const int max_vis = palette_max_visible_rows();
    auto ensure_sel_visible = [&]() {
        const int total = static_cast<int>(palette_items_.size());
        const int max_scroll = std::max(0, total - max_vis);
        if (palette_selected_ < palette_scroll_) palette_scroll_ = palette_selected_;
        if (palette_selected_ >= palette_scroll_ + max_vis) palette_scroll_ = palette_selected_ - max_vis + 1;
        palette_scroll_ = std::clamp(palette_scroll_, 0, max_scroll);
    };

    switch (ev.key) {
        case KeyCode::Escape:
            close_palette();
            break;
        case KeyCode::Enter:
            execute_palette_selection();
            break;
        case KeyCode::Backspace:
            pop_utf8_char(palette_query_);
            rebuild_palette_items();
            reset_caret_blink();
            request_redraw();
            break;
        case KeyCode::Down:
            if (!palette_items_.empty()) {
                palette_selected_ = (palette_selected_ + 1) % static_cast<int>(palette_items_.size());
                ensure_sel_visible();
                request_redraw();
            }
            break;
        case KeyCode::Up:
            if (!palette_items_.empty()) {
                const int n = static_cast<int>(palette_items_.size());
                palette_selected_ = (palette_selected_ - 1 + n) % n;
                ensure_sel_visible();
                request_redraw();
            }
            break;
        case KeyCode::PageDown:
            if (!palette_items_.empty()) {
                const int last = static_cast<int>(palette_items_.size()) - 1;
                palette_selected_ = std::min(last, palette_selected_ + max_vis);
                ensure_sel_visible();
                request_redraw();
            }
            break;
        case KeyCode::PageUp:
            if (!palette_items_.empty()) {
                palette_selected_ = std::max(0, palette_selected_ - max_vis);
                ensure_sel_visible();
                request_redraw();
            }
            break;
        case KeyCode::Home:
            if (!palette_items_.empty()) {
                palette_selected_ = 0;
                ensure_sel_visible();
                request_redraw();
            }
            break;
        case KeyCode::End:
            if (!palette_items_.empty()) {
                palette_selected_ = static_cast<int>(palette_items_.size()) - 1;
                ensure_sel_visible();
                request_redraw();
            }
            break;
        default:
            break;
    }
}

void EditorApp::handle_find_key(const KeyEvent& ev) {
    std::string& field = find_.focus_replace ? find_.replacement : find_.query;

    if (ev.is_text_input) {
        if (is_printable_input(ev)) {
            field += ev.text;
            if (!find_.focus_replace) {
                if (EditorTab* tab = active_tab()) {
                    refresh_search_matches(*tab, true);
                    if (!tab->search_matches.empty() && tab->current_match_index >= 0) {
                        const auto& m = tab->search_matches[static_cast<size_t>(tab->current_match_index)];
                        tab->doc.set_selection(m.start_offset, m.end_offset);
                        ensure_primary_cursor_visible();
                    }
                }
            }
            reset_caret_blink();
            request_redraw();
        }
        return;
    }

    if (ev.mods.primary() && ev.key == KeyCode::V) {
        const std::string clip = window_.get_clipboard_utf8();
        if (!clip.empty()) {
            field += clip;
            if (!find_.focus_replace) {
                if (EditorTab* tab = active_tab()) refresh_search_matches(*tab, true);
            }
            reset_caret_blink();
            request_redraw();
        }
        return;
    }

    switch (ev.key) {
        case KeyCode::Escape:
            close_find();
            break;
        case KeyCode::Tab:
            if (find_.show_replace) {
                find_.focus_replace = !find_.focus_replace;
                reset_caret_blink();
                request_redraw();
            }
            break;
        case KeyCode::Enter:
            if (find_.focus_replace) {
                replace_current_match();
            } else {
                find_next_match(ev.mods.shift);
            }
            break;
        case KeyCode::F3:
            find_next_match(ev.mods.shift);
            break;
        case KeyCode::Backspace:
            pop_utf8_char(field);
            if (!find_.focus_replace) {
                if (EditorTab* tab = active_tab()) refresh_search_matches(*tab, true);
            }
            reset_caret_blink();
            request_redraw();
            break;
        default:
            break;
    }
}

void EditorApp::handle_editor_key(const KeyEvent& ev) {
    EditorTab* tab = active_tab();
    if (!tab) {
        return;
    }
    Document& doc = tab->doc;

    if (ev.is_text_input) {
        if (is_printable_input(ev)) {
            doc.insert_text(ev.text, true);
            update_window_title();
            ensure_primary_cursor_visible();
            reset_caret_blink();
            request_redraw();
        }
        return;
    }

    const bool primary = ev.mods.primary();
    const bool shift = ev.mods.shift;
    const bool alt = ev.mods.alt;

    // Primary modifier shortcuts
    if (primary) {
        switch (ev.key) {
            case KeyCode::N: new_tab(); return;
            case KeyCode::O:
                if (auto p = window_.open_file_dialog("Open File")) open_file(*p);
                return;
            case KeyCode::K:
                if (auto p = window_.open_folder_dialog("Open Folder")) open_folder(*p);
                return;
            case KeyCode::S: save_active_tab(shift); return;
            case KeyCode::W: close_tab(active_tab_); return;
            case KeyCode::F: open_find(false); return;
            case KeyCode::H: open_find(true); return;
            case KeyCode::M:
                show_minimap_ = !show_minimap_;
                request_redraw();
                return;
            case KeyCode::A:
                doc.select_all();
                request_redraw();
                return;
            case KeyCode::C:
                window_.set_clipboard_utf8(doc.copy_text());
                return;
            case KeyCode::X:
                window_.set_clipboard_utf8(doc.cut_text());
                update_window_title();
                ensure_primary_cursor_visible();
                request_redraw();
                return;
            case KeyCode::V:
                doc.paste_text(window_.get_clipboard_utf8());
                update_window_title();
                ensure_primary_cursor_visible();
                reset_caret_blink();
                request_redraw();
                return;
            case KeyCode::Z:
                if (shift) doc.redo();
                else doc.undo();
                update_window_title();
                ensure_primary_cursor_visible();
                reset_caret_blink();
                request_redraw();
                return;
            case KeyCode::Y:
                doc.redo();
                update_window_title();
                ensure_primary_cursor_visible();
                reset_caret_blink();
                request_redraw();
                return;
            case KeyCode::D:
                if (shift) {
                    doc.duplicate_line();
                    update_window_title();
                } else {
                    doc.select_next_occurrence();
                }
                ensure_primary_cursor_visible();
                reset_caret_blink();
                request_redraw();
                return;
            case KeyCode::Slash:
                doc.toggle_line_comment();
                update_window_title();
                reset_caret_blink();
                request_redraw();
                return;
            case KeyCode::Plus:
            case KeyCode::Equal:
                font_zoom_ = std::min(2.2f, font_zoom_ + 0.1f);
                if (Renderer* r = window_.renderer()) r->set_font_zoom(font_zoom_);
                request_redraw();
                return;
            case KeyCode::Minus:
                font_zoom_ = std::max(0.6f, font_zoom_ - 0.1f);
                if (Renderer* r = window_.renderer()) r->set_font_zoom(font_zoom_);
                request_redraw();
                return;
            case KeyCode::Digit0:
                font_zoom_ = 1.0f;
                if (Renderer* r = window_.renderer()) r->set_font_zoom(font_zoom_);
                request_redraw();
                return;
            case KeyCode::Tab:
                if (tabs_.size() > 1) {
                    const size_t next = shift
                        ? (active_tab_ + tabs_.size() - 1) % tabs_.size()
                        : (active_tab_ + 1) % tabs_.size();
                    switch_tab(next);
                }
                return;
            case KeyCode::Left:
                doc.move_word_left(shift);
                ensure_primary_cursor_visible();
                reset_caret_blink();
                request_redraw();
                return;
            case KeyCode::Right:
                doc.move_word_right(shift);
                ensure_primary_cursor_visible();
                reset_caret_blink();
                request_redraw();
                return;
            case KeyCode::Home:
                doc.move_doc_start(shift);
                ensure_primary_cursor_visible();
                reset_caret_blink();
                request_redraw();
                return;
            case KeyCode::End:
                doc.move_doc_end(shift);
                ensure_primary_cursor_visible();
                reset_caret_blink();
                request_redraw();
                return;
            case KeyCode::Backspace:
                doc.backspace(true);
                update_window_title();
                ensure_primary_cursor_visible();
                reset_caret_blink();
                request_redraw();
                return;
            case KeyCode::Delete:
                doc.delete_forward(true);
                update_window_title();
                ensure_primary_cursor_visible();
                reset_caret_blink();
                request_redraw();
                return;
            case KeyCode::Up:
                if (alt) {
                    doc.add_cursor_above();
                    ensure_primary_cursor_visible();
                    reset_caret_blink();
                    request_redraw();
                }
                return;
            case KeyCode::Down:
                if (alt) {
                    doc.add_cursor_below();
                    ensure_primary_cursor_visible();
                    reset_caret_blink();
                    request_redraw();
                }
                return;
            default:
                return;
        }
    }

    // Alt shortcuts
    if (alt && !primary) {
        if (ev.key == KeyCode::Up) {
            doc.move_lines_up();
            update_window_title();
            ensure_primary_cursor_visible();
            reset_caret_blink();
            request_redraw();
            return;
        }
        if (ev.key == KeyCode::Down) {
            doc.move_lines_down();
            update_window_title();
            ensure_primary_cursor_visible();
            reset_caret_blink();
            request_redraw();
            return;
        }
        if (ev.key == KeyCode::Z) {
            word_wrap_ = !word_wrap_;
            show_toast(word_wrap_ ? "Word Wrap: On" : "Word Wrap: Off");
            request_redraw();
            return;
        }
    }

    // Navigation & editing keys
    const size_t page_lines = static_cast<size_t>(std::max(1.0f, layout_.code_viewport.height / std::max(12.0f, last_code_metrics_.line_height)));
    switch (ev.key) {
        case KeyCode::Escape:
            doc.clear_secondary_cursors();
            reset_caret_blink();
            request_redraw();
            break;
        case KeyCode::Left:
            doc.move_left(shift);
            ensure_primary_cursor_visible();
            reset_caret_blink();
            request_redraw();
            break;
        case KeyCode::Right:
            doc.move_right(shift);
            ensure_primary_cursor_visible();
            reset_caret_blink();
            request_redraw();
            break;
        case KeyCode::Up:
            doc.move_up(shift);
            ensure_primary_cursor_visible();
            reset_caret_blink();
            request_redraw();
            break;
        case KeyCode::Down:
            doc.move_down(shift);
            ensure_primary_cursor_visible();
            reset_caret_blink();
            request_redraw();
            break;
        case KeyCode::Home:
            doc.move_line_start(shift, true);
            ensure_primary_cursor_visible();
            reset_caret_blink();
            request_redraw();
            break;
        case KeyCode::End:
            doc.move_line_end(shift);
            ensure_primary_cursor_visible();
            reset_caret_blink();
            request_redraw();
            break;
        case KeyCode::PageUp:
            doc.move_page_up(page_lines, shift);
            ensure_primary_cursor_visible();
            reset_caret_blink();
            request_redraw();
            break;
        case KeyCode::PageDown:
            doc.move_page_down(page_lines, shift);
            ensure_primary_cursor_visible();
            reset_caret_blink();
            request_redraw();
            break;
        case KeyCode::Enter:
            doc.insert_newline(true);
            update_window_title();
            ensure_primary_cursor_visible();
            reset_caret_blink();
            request_redraw();
            break;
        case KeyCode::Tab:
            doc.insert_tab(shift);
            update_window_title();
            ensure_primary_cursor_visible();
            reset_caret_blink();
            request_redraw();
            break;
        case KeyCode::Backspace:
            doc.backspace(false);
            update_window_title();
            ensure_primary_cursor_visible();
            reset_caret_blink();
            request_redraw();
            break;
        case KeyCode::Delete:
            doc.delete_forward(false);
            update_window_title();
            ensure_primary_cursor_visible();
            reset_caret_blink();
            request_redraw();
            break;
        case KeyCode::F3:
            if (!find_.query.empty()) {
                find_next_match(shift);
            }
            break;
        default:
            break;
    }
}

void EditorApp::on_mouse(const MouseEvent& ev) {
    mouse_pos_ = Point{ev.x, ev.y};
    switch (ev.type) {
        case MouseEventType::Down:
            handle_mouse_down(ev);
            break;
        case MouseEventType::Move:
            handle_mouse_move(ev);
            break;
        case MouseEventType::Up:
            handle_mouse_up(ev);
            break;
        case MouseEventType::Wheel:
            handle_mouse_wheel(ev);
            break;
        case MouseEventType::Leave:
            mouse_pos_ = Point{-1000.0f, -1000.0f};
            request_redraw();
            break;
    }
}

void EditorApp::handle_mouse_down(const MouseEvent& ev) {
    const Point p{ev.x, ev.y};

    // 1. Command Palette modal interception
    if (palette_mode_ != PaletteMode::None) {
        if (!layout_.palette_card.contains(p)) {
            close_palette();
            return;
        }
        if (layout_.palette_list_rect.contains(p) && !palette_items_.empty()) {
            const int row = static_cast<int>((p.y - layout_.palette_list_rect.y) / layout_.palette_row_height);
            const int idx = palette_scroll_ + row;
            if (idx >= 0 && idx < static_cast<int>(palette_items_.size())) {
                palette_selected_ = idx;
                execute_palette_selection();
            }
        }
        return;
    }

    // 2. Find & Replace floating overlay clicks
    if (find_.visible && layout_.find_card.contains(p)) {
        if (layout_.find_toggle_replace_btn.contains(p)) {
            find_.show_replace = !find_.show_replace;
            request_redraw();
            return;
        }
        if (layout_.find_input_rect.contains(p)) {
            find_.focus_replace = false;
            reset_caret_blink();
            request_redraw();
            return;
        }
        if (find_.show_replace && layout_.replace_input_rect.contains(p)) {
            find_.focus_replace = true;
            reset_caret_blink();
            request_redraw();
            return;
        }
        if (layout_.find_case_btn.contains(p)) {
            find_.options.case_sensitive = !find_.options.case_sensitive;
            if (EditorTab* tab = active_tab()) refresh_search_matches(*tab, true);
            request_redraw();
            return;
        }
        if (layout_.find_word_btn.contains(p)) {
            find_.options.whole_word = !find_.options.whole_word;
            if (EditorTab* tab = active_tab()) refresh_search_matches(*tab, true);
            request_redraw();
            return;
        }
        if (layout_.find_regex_btn.contains(p)) {
            find_.options.use_regex = !find_.options.use_regex;
            if (EditorTab* tab = active_tab()) refresh_search_matches(*tab, true);
            request_redraw();
            return;
        }
        if (layout_.find_prev_btn.contains(p)) {
            find_next_match(true);
            return;
        }
        if (layout_.find_next_btn.contains(p)) {
            find_next_match(false);
            return;
        }
        if (layout_.find_close_btn.contains(p)) {
            close_find();
            return;
        }
        if (find_.show_replace && layout_.replace_one_btn.contains(p)) {
            replace_current_match();
            return;
        }
        if (find_.show_replace && layout_.replace_all_btn.contains(p)) {
            replace_all_matches();
            return;
        }
        return;
    }

    // 3. Tab bar clicks
    if (layout_.tab_bar.contains(p)) {
        if (layout_.toolbar_sidebar_btn.contains(p)) {
            show_sidebar_ = !show_sidebar_;
            request_redraw();
            return;
        }
        if (layout_.toolbar_minimap_btn.contains(p)) {
            show_minimap_ = !show_minimap_;
            request_redraw();
            return;
        }
        if (layout_.toolbar_palette_btn.contains(p)) {
            open_palette(PaletteMode::Commands);
            return;
        }
        if (layout_.new_tab_btn.contains(p)) {
            new_tab();
            return;
        }
        for (size_t i = 0; i < layout_.tab_rects.size(); ++i) {
            const auto& tr = layout_.tab_rects[i];
            if (tr.bounds.contains(p)) {
                if (ev.button == MouseButton::Middle || tr.close_btn.contains(p)) {
                    close_tab(i);
                } else {
                    switch_tab(i);
                }
                return;
            }
        }
        return;
    }

    // 4. Status bar clicks
    if (layout_.status_bar.contains(p)) {
        if (layout_.status_theme_btn.contains(p)) {
            set_theme(next_theme_variant(theme_variant_));
            return;
        }
        if (layout_.status_cursor_btn.contains(p)) {
            open_palette(PaletteMode::GotoLine);
            return;
        }
        if (layout_.status_indent_btn.contains(p)) {
            if (EditorTab* tab = active_tab()) {
                tab->doc.set_insert_spaces(!tab->doc.insert_spaces());
                request_redraw();
            }
            return;
        }
        if (layout_.status_eol_btn.contains(p)) {
            if (EditorTab* tab = active_tab()) {
                const LineEnding next = (tab->doc.line_ending() == LineEnding::LF) ? LineEnding::CRLF : LineEnding::LF;
                tab->doc.convert_line_endings(next);
                show_toast(next == LineEnding::CRLF ? "Line endings: CRLF" : "Line endings: LF");
                request_redraw();
            }
            return;
        }
        if (layout_.status_language_btn.contains(p)) {
            if (palette_mode_ == PaletteMode::LanguageSelector) {
                close_palette();
            } else {
                open_palette(PaletteMode::LanguageSelector);
            }
            return;
        }
        return;
    }

    // 5. Sidebar splitter drag
    if (show_sidebar_ && layout_.sidebar_splitter.contains(p)) {
        drag_mode_ = DragMode::SidebarSplitter;
        return;
    }

    // 6. Sidebar clicks
    if (show_sidebar_ && layout_.sidebar.contains(p)) {
        if (layout_.sidebar_open_folder_btn.contains(p)) {
            if (auto folder = window_.open_folder_dialog("Open Folder")) {
                open_folder(*folder);
            }
            return;
        }

        // Open editors rows
        const float oe_top = layout_.sidebar_open_editors_top;
        const float row_pitch = layout_.sidebar_row_height + 1.0f;
        if (p.y >= oe_top && p.y < oe_top + static_cast<float>(tabs_.size()) * row_pitch) {
            const size_t idx = static_cast<size_t>((p.y - oe_top) / row_pitch);
            if (idx < tabs_.size()) {
                switch_tab(idx);
                return;
            }
        }

        // Workspace tree rows
        if (!workspace_folder_.empty() && p.y >= layout_.sidebar_tree_top) {
            const size_t idx = static_cast<size_t>((p.y - layout_.sidebar_tree_top + sidebar_scroll_y_) / layout_.sidebar_row_height);
            if (idx < file_tree_.size()) {
                auto& node = file_tree_[idx];
                if (node.is_dir) {
                    const std::string dir_path = node.full_path;
                    const int depth = node.depth;
                    if (node.expanded) {
                        node.expanded = false;
                        // Remove children
                        size_t erase_end = idx + 1;
                        while (erase_end < file_tree_.size() && file_tree_[erase_end].depth > depth) {
                            ++erase_end;
                        }
                        file_tree_.erase(file_tree_.begin() + static_cast<std::ptrdiff_t>(idx + 1),
                                         file_tree_.begin() + static_cast<std::ptrdiff_t>(erase_end));
                    } else {
                        node.expanded = true;
                        std::vector<FileTreeNode> saved = std::move(file_tree_);
                        file_tree_.clear();
                        size_t budget = 250;
                        scan_directory(dir_path, depth + 1, depth + 1, budget);
                        std::vector<FileTreeNode> children = std::move(file_tree_);
                        file_tree_ = std::move(saved);
                        file_tree_.insert(file_tree_.begin() + static_cast<std::ptrdiff_t>(idx + 1),
                                          children.begin(), children.end());
                    }
                    request_redraw();
                } else {
                    open_file(node.full_path);
                }
            }
        }
        return;
    }

    // 7. Minimap click/drag
    if (!layout_.minimap.empty() && layout_.minimap.contains(p)) {
        drag_mode_ = DragMode::Minimap;
        scroll_minimap_to_y(p.y);
        return;
    }

    // 8. Scrollbars
    if (layout_.v_scrollbar.contains(p)) {
        drag_mode_ = DragMode::VerticalScrollbar;
        scroll_vbar_to_y(p.y);
        return;
    }
    if (layout_.h_scrollbar.contains(p)) {
        drag_mode_ = DragMode::HorizontalScrollbar;
        scroll_hbar_to_x(p.x);
        return;
    }

    // 9. Editor code viewport & gutter click
    if (layout_.code_viewport.contains(p) || layout_.gutter.contains(p)) {
        EditorTab* tab = active_tab();
        if (!tab) return;

        const TextPosition pos = screen_to_text_position(*tab, p.x, p.y, last_code_metrics_);
        const size_t offset = tab->doc.buffer().position_to_offset(pos);

        if (ev.button == MouseButton::Left) {
            if (layout_.gutter.contains(p)) {
                tab->doc.select_line_at(offset);
            } else if (ev.click_count >= 3) {
                tab->doc.select_line_at(offset);
            } else if (ev.click_count == 2) {
                tab->doc.select_word_at(offset);
            } else if (ev.mods.alt || ev.mods.primary()) {
                tab->doc.add_cursor(offset);
            } else {
                tab->doc.set_cursor(offset, ev.mods.shift);
                drag_mode_ = DragMode::TextSelection;
            }
            reset_caret_blink();
            request_redraw();
        }
    }
}

void EditorApp::handle_mouse_move(const MouseEvent& ev) {
    if (drag_mode_ == DragMode::SidebarSplitter) {
        sidebar_width_ = std::clamp(ev.x, 160.0f, std::max(160.0f, layout_.full.width * 0.45f));
        request_redraw();
        return;
    }
    if (drag_mode_ == DragMode::Minimap) {
        scroll_minimap_to_y(ev.y);
        return;
    }
    if (drag_mode_ == DragMode::VerticalScrollbar) {
        scroll_vbar_to_y(ev.y);
        return;
    }
    if (drag_mode_ == DragMode::HorizontalScrollbar) {
        scroll_hbar_to_x(ev.x);
        return;
    }
    if (drag_mode_ == DragMode::TextSelection) {
        if (EditorTab* tab = active_tab()) {
            const TextPosition pos = screen_to_text_position(*tab, ev.x, ev.y, last_code_metrics_);
            tab->doc.set_cursor(pos, true);
            ensure_primary_cursor_visible(true);
            request_redraw();
        }
        return;
    }

    update_cursor_shape(ev.x, ev.y);
    request_redraw();
}

void EditorApp::handle_mouse_up(const MouseEvent&) {
    drag_mode_ = DragMode::None;
    update_cursor_shape(mouse_pos_.x, mouse_pos_.y);
}

void EditorApp::handle_mouse_wheel(const MouseEvent& ev) {
    const Point p{ev.x, ev.y};

    if (show_sidebar_ && layout_.sidebar.contains(p)) {
        const float max_sb = std::max(0.0f, static_cast<float>(file_tree_.size()) * layout_.sidebar_row_height -
                                                std::max(0.0f, layout_.sidebar.bottom() - layout_.sidebar_tree_top));
        sidebar_scroll_y_ = std::clamp(sidebar_scroll_y_ - ev.wheel_dy * 36.0f, 0.0f, max_sb);
        request_redraw();
        return;
    }

    if (palette_mode_ != PaletteMode::None && layout_.palette_list_rect.contains(p)) {
        const int max_vis = palette_max_visible_rows();
        const int max_s = std::max(0, static_cast<int>(palette_items_.size()) - max_vis);
        const int step = (palette_mode_ == PaletteMode::LanguageSelector) ? 3 : 1;
        palette_scroll_ = std::clamp(palette_scroll_ - (ev.wheel_dy > 0 ? step : -step), 0, max_s);
        request_redraw();
        return;
    }

    EditorTab* tab = active_tab();
    if (!tab) return;

    if (ev.mods.primary()) {
        // Ctrl + Wheel zooms font smoothly
        font_zoom_ = std::clamp(font_zoom_ + (ev.wheel_dy > 0 ? 0.08f : -0.08f), 0.6f, 2.2f);
        if (Renderer* r = window_.renderer()) {
            r->set_font_zoom(font_zoom_);
        }
        request_redraw();
        return;
    }

    const float step_y = last_code_metrics_.line_height * 3.0f;
    if (ev.mods.shift) {
        tab->target_scroll_x -= ev.wheel_dy * last_code_metrics_.char_advance * 6.0f;
    } else {
        tab->target_scroll_y -= ev.wheel_dy * step_y;
        tab->target_scroll_x += ev.wheel_dx * last_code_metrics_.char_advance * 4.0f;
    }
    clamp_scroll(*tab, last_code_metrics_);
    animating_scroll_ = true;
    window_.set_animation_active(true);
    request_redraw();
}

void EditorApp::scroll_minimap_to_y(float mouse_y) {
    EditorTab* tab = active_tab();
    if (!tab || layout_.minimap.height <= 1.0f) return;

    const float content_span = std::min(layout_.minimap.height,
                                        std::max(1.0f, static_cast<float>(tab->doc.line_count()) * 3.0f));
    const float ratio = std::clamp((mouse_y - layout_.minimap.y - 4.0f) / content_span, 0.0f, 1.0f);
    const float max_sy = max_scroll_y(*tab, last_code_metrics_);
    tab->target_scroll_y = ratio * max_sy;
    tab->scroll_y = tab->target_scroll_y;
    request_redraw();
}

void EditorApp::scroll_vbar_to_y(float mouse_y) {
    EditorTab* tab = active_tab();
    if (!tab || layout_.v_scrollbar.height <= 1.0f) return;

    const float ratio = std::clamp((mouse_y - layout_.v_scrollbar.y) / layout_.v_scrollbar.height, 0.0f, 1.0f);
    const float max_sy = max_scroll_y(*tab, last_code_metrics_);
    tab->target_scroll_y = ratio * max_sy;
    tab->scroll_y = tab->target_scroll_y;
    request_redraw();
}

void EditorApp::scroll_hbar_to_x(float mouse_x) {
    EditorTab* tab = active_tab();
    if (!tab || layout_.h_scrollbar.width <= 1.0f) return;

    const float ratio = std::clamp((mouse_x - layout_.h_scrollbar.x) / layout_.h_scrollbar.width, 0.0f, 1.0f);
    const float max_sx = max_scroll_x(*tab, last_code_metrics_);
    tab->target_scroll_x = ratio * max_sx;
    tab->scroll_x = tab->target_scroll_x;
    request_redraw();
}

void EditorApp::update_cursor_shape(float x, float y) {
    const Point p{x, y};
    if (palette_mode_ != PaletteMode::None) {
        if (layout_.palette_input_rect.contains(p)) {
            window_.set_cursor(CursorShape::IBeam);
        } else if (layout_.palette_list_rect.contains(p)) {
            window_.set_cursor(CursorShape::Hand);
        } else {
            window_.set_cursor(CursorShape::Arrow);
        }
        return;
    }
    if (find_.visible && layout_.find_card.contains(p)) {
        if (layout_.find_input_rect.contains(p) || (find_.show_replace && layout_.replace_input_rect.contains(p))) {
            window_.set_cursor(CursorShape::IBeam);
        } else {
            window_.set_cursor(CursorShape::Hand);
        }
        return;
    }
    if (show_sidebar_ && layout_.sidebar_splitter.contains(p)) {
        window_.set_cursor(CursorShape::ResizeWE);
        return;
    }
    if (layout_.tab_bar.contains(p) || layout_.status_bar.contains(p) ||
        (show_sidebar_ && layout_.sidebar.contains(p)) ||
        (!layout_.minimap.empty() && layout_.minimap.contains(p))) {
        window_.set_cursor(CursorShape::Hand);
        return;
    }
    if (layout_.code_viewport.contains(p) && !layout_.v_scrollbar.contains(p) && !layout_.h_scrollbar.contains(p)) {
        window_.set_cursor(CursorShape::IBeam);
        return;
    }
    window_.set_cursor(CursorShape::Arrow);
}

void EditorApp::on_resize(const ResizeEvent&) {
    request_redraw();
}

void EditorApp::on_file_drop(const FileDropEvent& ev) {
    for (const auto& path : ev.paths) {
        open_file(path);
    }
}

bool EditorApp::on_close_request() {
    return true;
}

void EditorApp::on_tick(double now_seconds) {
    // Capture only once the window has finished appearing and scrolling has settled.
    if (screenshot_ready_ && now_seconds >= screenshot_not_before_ && !animating_scroll_) {
        screenshot_ready_ = false;
        window_.set_animation_active(false);
        window_.capture_screenshot(options_.screenshot_path);
        window_.request_close();
        return;
    }

    const double dt = std::clamp(now_seconds - last_tick_time_, 0.001, 0.05);
    last_tick_time_ = now_seconds;
    bool need_redraw = false;

    // Smooth scroll interpolation (only active while scrolling, ~0% idle CPU when settled)
    if (animating_scroll_) {
        if (EditorTab* tab = active_tab()) {
            const float factor = 1.0f - std::exp(static_cast<float>(-dt * 20.0));
            const float dy = tab->target_scroll_y - tab->scroll_y;
            const float dx = tab->target_scroll_x - tab->scroll_x;
            if (std::abs(dy) < 0.4f && std::abs(dx) < 0.4f) {
                tab->scroll_y = tab->target_scroll_y;
                tab->scroll_x = tab->target_scroll_x;
                animating_scroll_ = false;
                window_.set_animation_active(false);
            } else {
                tab->scroll_y += dy * factor;
                tab->scroll_x += dx * factor;
            }
            need_redraw = true;
        } else {
            animating_scroll_ = false;
            window_.set_animation_active(false);
        }
    }

    // Caret blink (held steady while an automated screenshot is pending)
    if (window_focused_ && options_.screenshot_path.empty()) {
        const double elapsed = now_seconds - last_caret_reset_;
        const bool should_be_visible = (static_cast<int>(elapsed / kCaretBlinkSeconds) % 2) == 0;
        if (should_be_visible != caret_visible_) {
            caret_visible_ = should_be_visible;
            need_redraw = true;
        }
    }

    // Expire status toast
    if (!toast_message_.empty() && now_seconds >= toast_expire_time_) {
        toast_message_.clear();
        need_redraw = true;
    }

    if (need_redraw) {
        request_redraw();
    }
}

void EditorApp::on_focus(bool focused) {
    window_focused_ = focused;
    if (focused) {
        reset_caret_blink();
    }
    request_redraw();
}

void EditorApp::reset_caret_blink() {
    caret_visible_ = true;
    last_caret_reset_ = window_.monotonic_seconds();
}

void EditorApp::request_redraw() {
    window_.request_redraw();
}

} // namespace lotion
