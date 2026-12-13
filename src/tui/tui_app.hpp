#pragma once

#include "screen.hpp"
#include "terminal.hpp"

#include "lotion/document.hpp"
#include "lotion/encoding.hpp"
#include "lotion/search.hpp"
#include "lotion/theme.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lotion::tui {

struct TuiOptions {
    std::vector<std::string> files;
    ThemeVariant theme = ThemeVariant::TokyoNight;
    std::optional<TextEncoding> encoding;
    size_t goto_line = 0; // 1-based, from +LINE
    std::string working_dir; // root for the Ctrl+O file picker (default: current dir)
};

struct Buffer {
    Document doc;
    // Set for a buffer opened on a path that does not exist yet: Ctrl+S
    // creates the file there instead of asking for a name.
    std::string pending_path;
    size_t top_line = 0; // first visible line
    size_t left_col = 0; // first visible visual column

    // Search highlighting cache
    std::vector<SearchMatch> matches;
    uint64_t matches_revision = static_cast<uint64_t>(-1);
    std::string matches_query;
    SearchOptions matches_options{};
};

class TuiApp {
public:
    TuiApp(Terminal& term, TuiOptions options);

    // Starts the terminal, runs the event loop, restores the terminal.
    int run();

    // Pieces of run(), public for tests.
    void init(int width, int height);
    void handle_event(const Event& ev);
    void draw();        // redraws into screen()
    void tick();        // timers: drag auto-scroll, message expiry
    bool quit_requested() const noexcept { return quit_; }

    const Screen& screen() const noexcept { return screen_; }
    size_t buffer_count() const noexcept { return buffers_.size(); }
    size_t active_index() const noexcept { return active_; }
    Buffer& active() { return *buffers_[active_]; }
    const std::string& message() const noexcept { return message_; }
    bool overlay_open() const noexcept;
    const std::string& clipboard() const noexcept { return clipboard_; }

private:
    // ---- Overlays -------------------------------------------------------
    enum class PromptKind : uint8_t { None = 0, Find, Replace, GotoLine, SaveAs, OpenPath };
    enum class ListKind : uint8_t { None = 0, Commands, Files, Language, Encoding, Theme,
                                    Indent, LineEnding, Buffers };
    enum class ConfirmKind : uint8_t { None = 0, CloseBuffer, Quit };

    struct TextField {
        std::string text;
        size_t cursor = 0; // byte offset
        void set(std::string t) { text = std::move(t); cursor = text.size(); }
    };

    struct ListItem {
        std::string label;
        std::string detail;
        std::vector<size_t> matched; // byte indices into label
        int score = 0;
        size_t payload = 0;
        bool current = false; // e.g. the active language
    };

    struct Command {
        std::string title;
        std::string keys;
        std::function<void()> action;
    };

    struct Hit {
        int x0 = 0, x1 = 0, y = 0; // [x0, x1)
        std::function<void()> action;
        int tab = -1; // buffer index for tab-bar hits (middle-click closes)
    };

    // ---- Buffers & files ------------------------------------------------
    void new_buffer();
    bool open_path(const std::string& path, bool report = true);
    bool save_buffer(size_t index, const std::string& path_override = {});
    void request_save(bool save_as);
    void request_close(size_t index);
    void close_buffer_now(size_t index);
    void request_quit();
    void continue_quit();
    void switch_to(size_t index);
    std::string buffer_title(const Buffer& b) const;

    // ---- Editing --------------------------------------------------------
    void handle_key(const KeyEvent& k);
    void handle_editor_key(const KeyEvent& k);
    void handle_paste(const std::string& text);
    void copy();
    void cut();
    void paste();
    void select_line();
    void jump_to_bracket();
    void after_edit();   // keep caret visible, refresh search highlights
    void after_move();
    void ensure_caret_visible();
    void scroll_by(int64_t lines);
    void hscroll_by(int64_t cols);

    // ---- Find / replace / goto -----------------------------------------
    void open_prompt(PromptKind kind);
    void close_prompt();
    void handle_prompt_key(const KeyEvent& k);
    void prompt_submit(bool shift);
    void find_incremental();
    void find_step(bool backwards);
    void replace_one();
    void replace_all();
    void refresh_matches(Buffer& b, bool force = false);
    bool has_search_query() const;
    void complete_path(TextField& field);

    // ---- Lists (palette & pickers) --------------------------------------
    void open_list(ListKind kind);
    void close_list();
    void rebuild_list();
    void handle_list_key(const KeyEvent& k);
    void list_accept();
    void collect_files();
    void register_commands();

    // ---- Confirm --------------------------------------------------------
    void open_confirm(ConfirmKind kind, size_t buffer_index);
    void confirm_answer(char answer); // 'y', 'n', 'c'

    // ---- Mouse ----------------------------------------------------------
    void handle_mouse(const MouseEvent& m);
    bool editor_hit(int x, int y, size_t& offset_out) const;
    void drag_to(int x, int y);
    void click_scrollbar(int y);

    // ---- Drawing --------------------------------------------------------
    void layout();
    void draw_tabs();
    void draw_editor();
    void draw_status();
    void draw_message_line();
    void draw_list();
    void draw_help();
    int gutter_width() const;
    void set_message(std::string msg, bool error = false);
    const Theme& theme() const { return get_theme(theme_variant_); }
    bool edit_field(TextField& field, const KeyEvent& k); // true if the text changed
    void draw_field(const TextField& field, int x, int w, const Style& style, bool focused);

    Terminal& term_;
    TuiOptions options_;
    Screen screen_;
    ThemeVariant theme_variant_ = ThemeVariant::TokyoNight;

    std::vector<std::unique_ptr<Buffer>> buffers_;
    size_t active_ = 0;
    size_t untitled_counter_ = 0;
    bool line_numbers_ = true;
    std::string clipboard_;
    bool quit_ = false;
    bool needs_full_redraw_ = true;

    // Layout (computed in layout())
    int width_ = 80, height_ = 24;
    int edit_top_ = 1, edit_h_ = 21;
    int text_x_ = 5, text_w_ = 74;
    int scrollbar_x_ = 79;
    int status_y_ = 22, message_y_ = 23;
    size_t tab_scroll_ = 0;
    std::vector<Hit> hits_; // clickable chrome, rebuilt every frame

    // Prompt state
    PromptKind prompt_ = PromptKind::None;
    TextField find_field_;
    TextField replace_field_;
    TextField input_field_; // goto / save as / open path
    bool replace_focus_ = false;
    SearchOptions search_options_{};
    bool search_highlight_ = false; // keep match highlights after the prompt closes
    size_t find_origin_ = 0; // caret offset when the find prompt opened
    std::string search_error_;
    int prompt_field_x_ = 0;     // screen x where the focused field starts
    int prompt_field_scroll_ = 0;
    int find_field_x_ = 0, find_field_w_ = 0;
    int replace_field_x_ = -1, replace_field_w_ = 0;

    // List state
    ListKind list_ = ListKind::None;
    TextField list_query_;
    std::vector<ListItem> list_items_;
    std::vector<ListItem> list_all_;
    int list_selected_ = 0;
    int list_scroll_ = 0;
    int list_x_ = 0, list_y_ = 0, list_w_ = 0, list_rows_ = 0; // geometry of the list body
    std::vector<Command> commands_;
    std::vector<std::string> file_list_;
    bool files_collected_ = false;

    // Confirm state
    ConfirmKind confirm_ = ConfirmKind::None;
    size_t confirm_buffer_ = 0;
    bool quitting_ = false;
    bool close_after_save_as_ = false;

    // Help overlay
    bool help_open_ = false;
    int help_scroll_ = 0;

    // Messages
    std::string message_;
    bool message_error_ = false;
    std::chrono::steady_clock::time_point message_until_{};

    // Mouse state
    enum class Drag : uint8_t { None = 0, Text, Gutter, Scrollbar };
    Drag drag_ = Drag::None;
    size_t drag_anchor_start_ = 0;
    size_t drag_anchor_end_ = 0;
    int drag_unit_ = 1; // 1 char, 2 word, 3 line
    bool drag_add_cursor_ = false;
    int last_mouse_x_ = 0, last_mouse_y_ = 0;
    int click_count_ = 0;
    int last_click_x_ = -1, last_click_y_ = -1;
    std::chrono::steady_clock::time_point last_click_time_{};

public:
    // Timeout the event loop should wait before calling tick() (-1: none).
    int wants_tick_ms() const;
};

} // namespace lotion::tui
