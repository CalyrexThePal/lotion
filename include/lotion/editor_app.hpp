#pragma once

#include "lotion/document.hpp"
#include "lotion/platform.hpp"
#include "lotion/renderer.hpp"
#include "lotion/search.hpp"
#include "lotion/theme.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lotion {

struct AppLaunchOptions {
    std::vector<std::string> files;
    std::string folder;
    ThemeVariant theme = ThemeVariant::TokyoNight;
    bool show_sidebar = true;
    bool show_minimap = true;
    bool word_wrap = false;
    bool open_palette = false;
    bool open_find = false;
    bool language_picker = false;
    std::string initial_find_query;
    std::string screenshot_path;
    // Decode files given on the command line with this encoding instead of
    // auto-detecting it (e.g. --encoding gbk).
    std::optional<TextEncoding> encoding;
    uint32_t width = 1280;
    uint32_t height = 800;
};

struct EditorTab {
    Document doc;
    float scroll_x = 0.0f;
    float scroll_y = 0.0f;
    float target_scroll_x = 0.0f;
    float target_scroll_y = 0.0f;

    std::vector<SearchMatch> search_matches;
    int current_match_index = -1;
    uint64_t search_revision = static_cast<uint64_t>(-1);
    std::string last_search_query;
    SearchOptions last_search_options{};
};

struct FileTreeNode {
    std::string name;
    std::string full_path;
    bool is_dir = false;
    bool expanded = false;
    int depth = 0;
};

enum class PaletteMode : uint8_t {
    None = 0,
    Commands,
    QuickOpen,
    GotoLine,
    LanguageSelector,
};

struct CommandEntry {
    std::string id;
    std::string category;
    std::string title;
    std::string shortcut;
    std::function<void()> action;
};

struct PaletteItem {
    std::string label;
    std::string detail;
    std::string shortcut;
    std::vector<size_t> matched_indices;
    int score = 0;
    int command_index = -1;
    std::string file_path;
    LanguageId language = LanguageId::PlainText;
    bool is_active_item = false;
};

struct FindState {
    bool visible = false;
    bool show_replace = false;
    bool focus_replace = false;
    std::string query;
    std::string replacement;
    SearchOptions options{};
    std::string regex_error;
};

struct LayoutMetrics {
    Rect full{};
    Rect tab_bar{};
    Rect sidebar{};
    Rect sidebar_splitter{};
    Rect editor_area{};
    Rect gutter{};
    Rect code_viewport{};
    Rect minimap{};
    Rect v_scrollbar{};
    Rect h_scrollbar{};
    Rect status_bar{};

    // Interactive chrome buttons computed during layout/render
    struct TabRect {
        Rect bounds{};
        Rect close_btn{};
    };
    std::vector<TabRect> tab_rects;
    Rect new_tab_btn{};
    Rect toolbar_sidebar_btn{};
    Rect toolbar_minimap_btn{};
    Rect toolbar_palette_btn{};

    // Sidebar interactive rects
    Rect sidebar_open_folder_btn{};
    float sidebar_open_editors_top = 0.0f;
    float sidebar_tree_top = 0.0f;
    float sidebar_row_height = 24.0f;

    // Find overlay interactive rects
    Rect find_card{};
    Rect find_toggle_replace_btn{};
    Rect find_input_rect{};
    Rect find_case_btn{};
    Rect find_word_btn{};
    Rect find_regex_btn{};
    Rect find_prev_btn{};
    Rect find_next_btn{};
    Rect find_close_btn{};
    Rect replace_input_rect{};
    Rect replace_one_btn{};
    Rect replace_all_btn{};

    // Palette interactive rects
    Rect palette_card{};
    Rect palette_input_rect{};
    Rect palette_list_rect{};
    float palette_row_height = 34.0f;

    // Status bar interactive rects
    Rect status_theme_btn{};
    Rect status_cursor_btn{};
    Rect status_indent_btn{};
    Rect status_eol_btn{};
    Rect status_language_btn{};
};

class EditorApp {
public:
    explicit EditorApp(PlatformWindow& window, AppLaunchOptions options = {});
    ~EditorApp() = default;

    EditorApp(const EditorApp&) = delete;
    EditorApp& operator=(const EditorApp&) = delete;

    // Creates the OS window, binds callbacks, loads initial files/welcome tabs, and prepares UI.
    bool start();

    // Runs the platform event loop until closed.
    int run();

    // Core callbacks (also invoked by PlatformWindow)
    void render(Renderer& renderer);
    void on_key(const KeyEvent& ev);
    void on_mouse(const MouseEvent& ev);
    void on_resize(const ResizeEvent& ev);
    void on_file_drop(const FileDropEvent& ev);
    bool on_close_request();
    void on_tick(double now_seconds);
    void on_focus(bool focused);

    // Public editor actions
    void set_theme(ThemeVariant variant);
    const Theme& theme() const noexcept { return get_theme(theme_variant_); }

    void new_tab();
    bool open_file(const std::string& path, std::optional<TextEncoding> encoding = std::nullopt);
    bool reopen_active_tab_with_encoding(TextEncoding encoding);
    bool save_active_tab_with_encoding(TextEncoding encoding);
    bool open_folder(const std::string& path);
    bool save_active_tab(bool save_as = false);
    void close_tab(size_t index);
    void switch_tab(size_t index);

    void open_palette(PaletteMode mode);
    void close_palette();
    void open_find(bool with_replace);
    void close_find();

    void show_toast(std::string message, double duration_seconds = 3.0);

    size_t tab_count() const noexcept { return tabs_.size(); }
    size_t active_tab_index() const noexcept { return active_tab_; }

private:
    // Initialization & commands
    void register_commands();
    void load_welcome_tabs();
    void update_window_title();
    void rebuild_file_tree();
    void scan_directory(const std::string& dir_path, int depth, int max_depth, size_t& node_budget);
    void collect_quick_open_files();

    // Active tab access
    EditorTab* active_tab() noexcept;
    const EditorTab* active_tab() const noexcept;

    // Layout & rendering (implemented in src/ui/components.cpp)
    void compute_layout(Renderer& r);
    void render_tab_bar(Renderer& r);
    void render_sidebar(Renderer& r);
    void render_editor_viewport(Renderer& r);
    void render_minimap(Renderer& r);
    void render_scrollbars(Renderer& r);
    void render_find_overlay(Renderer& r);
    void render_palette_overlay(Renderer& r);
    void render_status_bar(Renderer& r);

    // Editor viewport coordinate & scroll helpers
    void clamp_scroll(EditorTab& tab, const FontMetrics& fm);
    void ensure_primary_cursor_visible(bool immediate = false);
    TextPosition screen_to_text_position(const EditorTab& tab, float x, float y, const FontMetrics& fm) const;
    float visual_col_to_x(size_t visual_col, const EditorTab& tab, const FontMetrics& fm) const;
    float max_scroll_y(const EditorTab& tab, const FontMetrics& fm) const;
    float max_scroll_x(const EditorTab& tab, const FontMetrics& fm) const;
    void scroll_minimap_to_y(float mouse_y);
    void scroll_vbar_to_y(float mouse_y);
    void scroll_hbar_to_x(float mouse_x);

    // Search & palette helpers
    void refresh_search_matches(EditorTab& tab, bool force = false);
    void find_next_match(bool backwards);
    void replace_current_match();
    void replace_all_matches();
    void rebuild_palette_items();
    void execute_palette_selection();
    int palette_max_visible_rows() const noexcept;

    // Input routing
    void handle_palette_key(const KeyEvent& ev);
    void handle_find_key(const KeyEvent& ev);
    void handle_editor_key(const KeyEvent& ev);
    void handle_mouse_down(const MouseEvent& ev);
    void handle_mouse_move(const MouseEvent& ev);
    void handle_mouse_up(const MouseEvent& ev);
    void handle_mouse_wheel(const MouseEvent& ev);
    void update_cursor_shape(float x, float y);
    void reset_caret_blink();
    void request_redraw();

    // UI drag mode
    enum class DragMode : uint8_t {
        None = 0,
        TextSelection,
        Minimap,
        VerticalScrollbar,
        HorizontalScrollbar,
        SidebarSplitter,
    };

    PlatformWindow& window_;
    AppLaunchOptions options_;
    ThemeVariant theme_variant_ = ThemeVariant::TokyoNight;

    // Tabs & documents
    std::vector<EditorTab> tabs_;
    size_t active_tab_ = 0;

    // Sidebar state
    bool show_sidebar_ = true;
    float sidebar_width_ = 228.0f;
    float sidebar_scroll_y_ = 0.0f;
    std::string workspace_folder_;
    std::string workspace_name_;
    std::vector<FileTreeNode> file_tree_;
    std::vector<std::string> quick_open_files_;

    // Editor view options
    bool show_minimap_ = true;
    bool word_wrap_ = false;
    float font_zoom_ = 1.0f;

    // Overlays
    FindState find_{};
    PaletteMode palette_mode_ = PaletteMode::None;
    std::string palette_query_;
    std::vector<CommandEntry> commands_;
    std::vector<PaletteItem> palette_items_;
    int palette_selected_ = 0;
    int palette_scroll_ = 0;

    // Interaction & animation state
    LayoutMetrics layout_{};
    FontMetrics last_code_metrics_{};
    FontMetrics last_ui_metrics_{};
    Point mouse_pos_{-1000.0f, -1000.0f};
    DragMode drag_mode_ = DragMode::None;
    float drag_grab_offset_ = 0.0f;
    bool window_focused_ = true;
    bool caret_visible_ = true;
    double last_caret_reset_ = 0.0;
    double last_tick_time_ = 0.0;
    bool animating_scroll_ = false;

    // Transient status toast
    std::string toast_message_;
    double toast_expire_time_ = 0.0;

    // Automated screenshot countdown (when --screenshot is provided)
    int screenshot_frames_remaining_ = 0;
    bool screenshot_ready_ = false;
    double screenshot_not_before_ = 0.0; // lets the OS window-open animation finish
};

} // namespace lotion
