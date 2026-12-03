#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lotion {

enum class LineEnding : uint8_t {
    LF = 0,
    CRLF = 1,
};

struct TextPosition {
    size_t line = 0; // 0-based line index
    size_t col = 0;  // 0-based UTF-8 byte offset within the line

    bool operator==(const TextPosition& other) const = default;
    auto operator<=>(const TextPosition& other) const = default;
};

struct CursorState {
    size_t anchor = 0;
    size_t head = 0;

    bool operator==(const CursorState& other) const = default;
};

// Lightweight UTF-8 helpers (zero dependencies, safe on malformed input).
size_t utf8_char_len(unsigned char lead_byte) noexcept;
size_t utf8_next_char(std::string_view text, size_t byte_pos) noexcept;
size_t utf8_prev_char(std::string_view text, size_t byte_pos) noexcept;
size_t utf8_codepoint_count(std::string_view text) noexcept;
// Visual columns count tabs to the next tab stop and CJK / fullwidth characters
// as two cells, matching how the editor lays text out on its monospace grid.
size_t utf8_byte_to_visual_col(std::string_view line, size_t byte_col, int tab_size = 4) noexcept;
size_t utf8_visual_col_to_byte(std::string_view line, size_t visual_col, int tab_size = 4) noexcept;

// High-performance Piece Table text buffer with:
// - Immutable original buffer + append-only add buffer
// - Per-buffer newline offset tables + cached piece prefix sums for O(log P) line/offset lookup
// - O(1) amortized line extraction without copying the full buffer
// - Transaction-aware, coalesced Undo/Redo history with cursor state snapshots
class PieceTable {
public:
    PieceTable();
    explicit PieceTable(std::string initial_text);

    // Replaces all contents, clears undo/redo history, and auto-detects line ending.
    void reset(std::string text);

    // Basic queries
    size_t size() const noexcept { return total_size_; }
    bool empty() const noexcept { return total_size_ == 0; }
    size_t line_count() const noexcept { return total_newlines_ + 1; }
    size_t piece_count() const noexcept { return pieces_.size(); }
    uint64_t revision() const noexcept { return revision_; }
    uint64_t content_state_id() const noexcept;

    // Line <-> byte offset conversions (0-based lines, UTF-8 byte offsets)
    size_t line_to_offset(size_t line) const;
    size_t line_end_offset(size_t line, bool include_newline = false) const;
    size_t line_length(size_t line, bool include_newline = false) const;
    size_t offset_to_line(size_t offset) const;
    TextPosition offset_to_position(size_t offset) const;
    size_t position_to_offset(TextPosition pos) const;

    // Fast extraction without copying the whole file
    std::string get_line(size_t line) const;
    std::string get_line_raw(size_t line) const;
    std::string substr(size_t offset, size_t length) const;
    std::string text() const;
    char char_at(size_t offset) const;

    // Buffer mutations (recorded in undo history)
    void insert(size_t offset, std::string_view text);
    void erase(size_t offset, size_t length);
    void replace(size_t offset, size_t length, std::string_view text);

    // Line ending detection and conversion
    LineEnding line_ending() const noexcept { return line_ending_; }
    void set_line_ending(LineEnding ending) noexcept { line_ending_ = ending; }
    void convert_line_endings(LineEnding target);
    static LineEnding detect_line_ending(std::string_view text) noexcept;
    std::string_view line_ending_str() const noexcept {
        return line_ending_ == LineEnding::CRLF ? "\r\n" : "\n";
    }

    // Undo / Redo with cursor snapshots & atomic grouping
    void begin_undo_group(const std::vector<CursorState>& cursors_before,
                          bool allow_coalesce = false,
                          uint64_t timestamp_ms = 0);
    void end_undo_group(const std::vector<CursorState>& cursors_after);
    void break_undo_coalescing() noexcept { coalescing_broken_ = true; }

    bool can_undo() const noexcept { return !undo_stack_.empty(); }
    bool can_redo() const noexcept { return !redo_stack_.empty(); }
    size_t undo_depth() const noexcept { return undo_stack_.size(); }
    size_t redo_depth() const noexcept { return redo_stack_.size(); }

    bool undo(std::vector<CursorState>* out_cursors = nullptr);
    bool redo(std::vector<CursorState>* out_cursors = nullptr);
    void clear_history();

private:
    enum class BufferKind : uint8_t {
        Original = 0,
        Add = 1,
    };

    struct Piece {
        BufferKind buffer = BufferKind::Original;
        size_t start = 0;    // byte start in buffer
        size_t length = 0;   // byte length
        size_t lf_begin = 0; // first index in buffer's newline array >= start
        size_t lf_count = 0; // number of '\n' inside [start, start + length)
    };

    struct EditOp {
        size_t offset = 0;
        std::string removed;
        std::string inserted;
    };

    struct UndoGroup {
        std::vector<EditOp> ops;
        std::vector<CursorState> cursors_before;
        std::vector<CursorState> cursors_after;
        uint64_t timestamp_ms = 0;
        uint64_t state_id = 0;
        bool can_coalesce = false;
    };

    const std::string& get_buffer(BufferKind kind) const noexcept;
    const std::vector<size_t>& get_newlines(BufferKind kind) const noexcept;
    Piece make_piece(BufferKind kind, size_t start, size_t length) const;

    void apply_insert_raw(size_t offset, std::string_view text);
    void apply_erase_raw(size_t offset, size_t length);

    void ensure_index() const;
    size_t find_piece_by_offset(size_t offset, size_t& out_piece_start) const;
    size_t find_piece_by_line(size_t line, size_t& out_piece_line_start) const;
    bool try_coalesce_group(const UndoGroup& next_group);

    std::string original_;
    std::string add_;
    std::vector<size_t> original_newlines_;
    std::vector<size_t> add_newlines_;
    std::vector<Piece> pieces_;

    mutable std::vector<size_t> piece_byte_prefix_;
    mutable std::vector<size_t> piece_line_prefix_;
    mutable bool index_dirty_ = true;

    size_t total_size_ = 0;
    size_t total_newlines_ = 0;
    uint64_t revision_ = 0;
    uint64_t base_state_id_ = 1;
    uint64_t next_state_id_ = 1;
    LineEnding line_ending_ = LineEnding::LF;

    std::vector<UndoGroup> undo_stack_;
    std::vector<UndoGroup> redo_stack_;
    bool in_undo_group_ = false;
    UndoGroup active_group_;
    bool coalescing_broken_ = true;
    static constexpr size_t kMaxUndoGroups = 2000;
};

} // namespace lotion
