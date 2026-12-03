#pragma once

#include "lotion/encoding.hpp"
#include "lotion/piece_table.hpp"
#include "lotion/syntax.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lotion {

struct Selection {
    size_t anchor = 0;
    size_t head = 0;
    size_t desired_col = static_cast<size_t>(-1); // remembered visual col for vertical moves

    size_t start() const noexcept { return anchor < head ? anchor : head; }
    size_t end() const noexcept { return anchor < head ? head : anchor; }
    size_t length() const noexcept { return end() - start(); }
    bool empty() const noexcept { return anchor == head; }
    bool is_reversed() const noexcept { return head < anchor; }
};

struct BracketMatch {
    bool found = false;
    size_t open_offset = 0;
    size_t close_offset = 0;
    TextPosition open_pos{};
    TextPosition close_pos{};
};

// High-level text document combining PieceTable, SyntaxHighlighter, file metadata,
// and Sublime-style multi-cursor editing operations.
class Document {
public:
    Document();
    explicit Document(std::string text,
                      std::string display_name = "Untitled",
                      LanguageId lang = LanguageId::PlainText);

    // File I/O. Paths are UTF-8. The on-disk encoding (UTF-8, UTF-16, GB18030/GBK,
    // Big5) is auto-detected unless forced, and preserved on save.
    bool load_from_file(const std::string& path, std::string* error_out = nullptr,
                        std::optional<TextEncoding> forced_encoding = std::nullopt);
    bool save_to_file(const std::string& path = "", std::string* error_out = nullptr);
    // Re-reads file_path() decoding it as `enc` (Sublime's "Reopen with Encoding").
    // Discards unsaved edits and undo history.
    bool reload_with_encoding(TextEncoding enc, std::string* error_out = nullptr);
    void set_text(std::string text,
                  std::string display_name = "Untitled",
                  LanguageId lang = LanguageId::PlainText);

    // Core accessors
    const PieceTable& buffer() const noexcept { return buffer_; }
    PieceTable& buffer() noexcept { return buffer_; }
    SyntaxHighlighter& highlighter() noexcept { return highlighter_; }
    const SyntaxHighlighter& highlighter() const noexcept { return highlighter_; }

    const std::vector<Token>& get_line_tokens(size_t line);
    size_t line_count() const noexcept { return buffer_.line_count(); }
    size_t size() const noexcept { return buffer_.size(); }
    std::string get_line(size_t line) const { return buffer_.get_line(line); }
    uint64_t revision() const noexcept { return buffer_.revision(); }

    // Metadata
    const std::string& file_path() const noexcept { return file_path_; }
    const std::string& display_name() const noexcept { return display_name_; }
    void set_display_name(std::string name) { display_name_ = std::move(name); }
    bool is_dirty() const noexcept { return buffer_.content_state_id() != saved_state_id_; }
    void mark_saved() noexcept { saved_state_id_ = buffer_.content_state_id(); }

    LanguageId language() const noexcept { return language_; }
    void set_language(LanguageId lang);

    std::string_view encoding() const noexcept { return encoding_name(encoding_); }
    TextEncoding encoding_id() const noexcept { return encoding_; }
    // Encoding used by the next save_to_file() ("Save with Encoding").
    // utf16_bom: whether a UTF-16 save writes a BOM (an explicit conversion
    // does; pass utf16_bom() back to restore a BOM-less file's state).
    void set_encoding(TextEncoding enc, bool utf16_bom = true) noexcept {
        encoding_ = enc;
        utf16_bom_ = utf16_bom;
    }
    bool utf16_bom() const noexcept { return utf16_bom_; }
    LineEnding line_ending() const noexcept { return buffer_.line_ending(); }
    void set_line_ending(LineEnding le) noexcept { buffer_.set_line_ending(le); }
    void convert_line_endings(LineEnding target);

    int tab_size() const noexcept { return tab_size_; }
    void set_tab_size(int size) noexcept;
    bool insert_spaces() const noexcept { return insert_spaces_; }
    void set_insert_spaces(bool spaces) noexcept { insert_spaces_ = spaces; }

    double load_time_ms() const noexcept { return load_time_ms_; }

    // Multi-cursor & selection queries
    const std::vector<Selection>& cursors() const noexcept { return cursors_; }
    const Selection& primary_cursor() const noexcept { return cursors_[primary_index_]; }
    TextPosition primary_position() const { return buffer_.offset_to_position(primary_cursor().head); }
    size_t total_selected_bytes() const noexcept;
    bool has_selection() const noexcept;

    // Cursor & selection placement
    void set_cursor(size_t offset, bool extend_selection = false);
    void set_cursor(TextPosition pos, bool extend_selection = false);
    void set_selection(size_t anchor, size_t head);
    void add_cursor(size_t offset);
    void add_cursor(TextPosition pos);
    void add_selection(size_t anchor, size_t head);
    void clear_secondary_cursors();
    void select_all();
    void select_word_at(size_t offset);
    void select_line_at(size_t offset);
    bool select_next_occurrence(); // Sublime Ctrl+D
    void add_cursor_above();
    void add_cursor_below();

    // Navigation (applied across all cursors)
    void move_left(bool extend_selection = false);
    void move_right(bool extend_selection = false);
    void move_word_left(bool extend_selection = false);
    void move_word_right(bool extend_selection = false);
    void move_up(bool extend_selection = false);
    void move_down(bool extend_selection = false);
    void move_line_start(bool extend_selection = false, bool smart_home = true);
    void move_line_end(bool extend_selection = false);
    void move_doc_start(bool extend_selection = false);
    void move_doc_end(bool extend_selection = false);
    void move_page_up(size_t page_lines, bool extend_selection = false);
    void move_page_down(size_t page_lines, bool extend_selection = false);
    void goto_line(size_t one_based_line);

    // Editing (atomic multi-cursor undoable operations)
    void insert_text(std::string_view text, bool auto_close = false);
    void insert_newline(bool auto_indent = true);
    void insert_tab(bool unindent = false);
    void backspace(bool whole_word = false);
    void delete_forward(bool whole_word = false);
    void duplicate_line();
    void delete_line();
    void move_lines_up();
    void move_lines_down();
    void toggle_line_comment();

    // Clipboard helpers
    std::string selected_text() const;
    std::string copy_text() const; // returns selected_text(), or current line(s) if no selection
    std::string cut_text();
    void paste_text(std::string_view text);

    // Undo / Redo (restores cursors and updates syntax cache)
    bool undo();
    bool redo();

    // Matching bracket finder (around primary caret or arbitrary offset)
    BracketMatch find_matching_bracket() const;
    BracketMatch find_matching_bracket_at(size_t offset) const;

    // Helpers for external callers (e.g. SearchEngine)
    void notify_buffer_edited(size_t start_line, size_t old_line_count, size_t new_line_count);
    std::vector<CursorState> snapshot_cursors() const;
    void restore_cursors(const std::vector<CursorState>& states);

private:
    void normalize_cursors();
    void move_vertical(int64_t delta_lines, bool extend_selection);
    size_t clamp_offset(size_t offset) const noexcept;
    size_t find_word_boundary_left(size_t offset) const;
    size_t find_word_boundary_right(size_t offset) const;
    std::pair<size_t, size_t> word_range_at(size_t offset) const;
    std::string indent_unit() const;
    static uint64_t now_ms();

    PieceTable buffer_;
    SyntaxHighlighter highlighter_;

    std::string file_path_;
    std::string display_name_ = "Untitled";
    TextEncoding encoding_ = TextEncoding::UTF8;
    bool utf16_bom_ = true; // false: file was BOM-less UTF-16; keep it that way
    LanguageId language_ = LanguageId::PlainText;

    int tab_size_ = 4;
    bool insert_spaces_ = true;
    uint64_t saved_state_id_ = 0;
    double load_time_ms_ = 0.0;

    std::vector<Selection> cursors_;
    size_t primary_index_ = 0;
};

} // namespace lotion
