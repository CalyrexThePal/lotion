#include "lotion/piece_table.hpp"

#include "lotion/encoding.hpp"

#include <algorithm>
#include <cassert>

namespace lotion {

// ---------------------------------------------------------------------------
// UTF-8 utilities
// ---------------------------------------------------------------------------

size_t utf8_char_len(unsigned char lead_byte) noexcept {
    if ((lead_byte & 0x80u) == 0x00u) return 1;
    if ((lead_byte & 0xE0u) == 0xC0u) return 2;
    if ((lead_byte & 0xF0u) == 0xE0u) return 3;
    if ((lead_byte & 0xF8u) == 0xF0u) return 4;
    return 1; // Invalid continuation byte: step 1 byte safely
}

size_t utf8_next_char(std::string_view text, size_t byte_pos) noexcept {
    if (byte_pos >= text.size()) return text.size();
    const size_t len = utf8_char_len(static_cast<unsigned char>(text[byte_pos]));
    return std::min(text.size(), byte_pos + len);
}

size_t utf8_prev_char(std::string_view text, size_t byte_pos) noexcept {
    if (byte_pos == 0) return 0;
    size_t pos = std::min(byte_pos, text.size()) - 1;
    size_t back = 0;
    while (pos > 0 && back < 3 &&
           (static_cast<unsigned char>(text[pos]) & 0xC0u) == 0x80u) {
        --pos;
        ++back;
    }
    return pos;
}

size_t utf8_codepoint_count(std::string_view text) noexcept {
    size_t count = 0;
    size_t i = 0;
    while (i < text.size()) {
        i = utf8_next_char(text, i);
        ++count;
    }
    return count;
}

// Monospace cells taken by the character starting at line[i] (which ends at
// `next`): 2 for CJK / fullwidth characters, else 1.
static size_t utf8_char_cells(std::string_view line, size_t i, size_t next) noexcept {
    if (static_cast<unsigned char>(line[i]) < 0xE1u) {
        return 1; // ASCII, Latin, Greek, Cyrillic, ... (nothing wide below U+1100)
    }
    size_t len = 0;
    const char32_t cp = utf8_decode_at(line, i, &len);
    return (i + len == next) ? static_cast<size_t>(codepoint_display_width(cp)) : 1;
}

size_t utf8_byte_to_visual_col(std::string_view line, size_t byte_col, int tab_size) noexcept {
    if (tab_size <= 0) tab_size = 4;
    const size_t limit = std::min(byte_col, line.size());
    size_t visual = 0;
    size_t i = 0;
    while (i < limit) {
        if (line[i] == '\t') {
            const size_t ts = static_cast<size_t>(tab_size);
            visual += ts - (visual % ts);
            ++i;
        } else {
            const size_t next = utf8_next_char(line, i);
            visual += utf8_char_cells(line, i, next);
            i = next;
        }
    }
    return visual;
}

size_t utf8_visual_col_to_byte(std::string_view line, size_t visual_col, int tab_size) noexcept {
    if (tab_size <= 0) tab_size = 4;
    const size_t ts = static_cast<size_t>(tab_size);
    size_t visual = 0;
    size_t i = 0;
    while (i < line.size() && visual < visual_col) {
        if (line[i] == '\t') {
            const size_t next_visual = visual + (ts - (visual % ts));
            if (next_visual > visual_col) {
                // Snap to nearest side of tab stop
                if (visual_col - visual < next_visual - visual_col) {
                    return i;
                }
                return i + 1;
            }
            visual = next_visual;
            ++i;
        } else {
            const size_t next = utf8_next_char(line, i);
            const size_t cells = utf8_char_cells(line, i, next);
            if (visual + cells > visual_col) {
                // Target lands inside a wide character: snap to its nearer edge
                return (visual_col - visual) * 2 < cells ? i : next;
            }
            visual += cells;
            i = next;
        }
    }
    return i;
}

// ---------------------------------------------------------------------------
// PieceTable implementation
// ---------------------------------------------------------------------------

namespace {

void scan_newlines(std::string_view text, size_t base_offset, std::vector<size_t>& out) {
    const char* data = text.data();
    const size_t n = text.size();
    for (size_t i = 0; i < n; ++i) {
        if (data[i] == '\n') {
            out.push_back(base_offset + i);
        }
    }
}

} // namespace

PieceTable::PieceTable() = default;

PieceTable::PieceTable(std::string initial_text) {
    reset(std::move(initial_text));
}

void PieceTable::reset(std::string text) {
    original_ = std::move(text);
    add_.clear();
    original_newlines_.clear();
    add_newlines_.clear();
    pieces_.clear();
    piece_byte_prefix_.clear();
    piece_line_prefix_.clear();
    index_dirty_ = true;

    line_ending_ = detect_line_ending(original_);
    original_newlines_.reserve(original_.size() / 32 + 16);
    scan_newlines(original_, 0, original_newlines_);

    total_size_ = original_.size();
    total_newlines_ = original_newlines_.size();

    if (!original_.empty()) {
        Piece p;
        p.buffer = BufferKind::Original;
        p.start = 0;
        p.length = original_.size();
        p.lf_begin = 0;
        p.lf_count = original_newlines_.size();
        pieces_.push_back(p);
    }

    clear_history();
    base_state_id_ = ++next_state_id_;
    ++revision_;
}

uint64_t PieceTable::content_state_id() const noexcept {
    return undo_stack_.empty() ? base_state_id_ : undo_stack_.back().state_id;
}

LineEnding PieceTable::detect_line_ending(std::string_view text) noexcept {
    size_t crlf_count = 0;
    size_t lf_count = 0;
    const size_t limit = std::min<size_t>(text.size(), 65536);
    for (size_t i = 0; i < limit; ++i) {
        if (text[i] == '\n') {
            if (i > 0 && text[i - 1] == '\r') {
                ++crlf_count;
            } else {
                ++lf_count;
            }
        }
    }
    if (crlf_count > lf_count) {
        return LineEnding::CRLF;
    }
    return LineEnding::LF;
}

const std::string& PieceTable::get_buffer(BufferKind kind) const noexcept {
    return kind == BufferKind::Original ? original_ : add_;
}

const std::vector<size_t>& PieceTable::get_newlines(BufferKind kind) const noexcept {
    return kind == BufferKind::Original ? original_newlines_ : add_newlines_;
}

PieceTable::Piece PieceTable::make_piece(BufferKind kind, size_t start, size_t length) const {
    Piece p;
    p.buffer = kind;
    p.start = start;
    p.length = length;
    const auto& nls = get_newlines(kind);
    auto it_begin = std::lower_bound(nls.begin(), nls.end(), start);
    auto it_end = std::lower_bound(it_begin, nls.end(), start + length);
    p.lf_begin = static_cast<size_t>(it_begin - nls.begin());
    p.lf_count = static_cast<size_t>(it_end - it_begin);
    return p;
}

void PieceTable::ensure_index() const {
    if (!index_dirty_) return;
    const size_t count = pieces_.size();
    piece_byte_prefix_.resize(count + 1);
    piece_line_prefix_.resize(count + 1);
    size_t byte_acc = 0;
    size_t line_acc = 0;
    for (size_t i = 0; i < count; ++i) {
        piece_byte_prefix_[i] = byte_acc;
        piece_line_prefix_[i] = line_acc;
        byte_acc += pieces_[i].length;
        line_acc += pieces_[i].lf_count;
    }
    piece_byte_prefix_[count] = byte_acc;
    piece_line_prefix_[count] = line_acc;
    index_dirty_ = false;
}

size_t PieceTable::find_piece_by_offset(size_t offset, size_t& out_piece_start) const {
    ensure_index();
    auto it = std::upper_bound(piece_byte_prefix_.begin(), piece_byte_prefix_.end(), offset);
    size_t idx = static_cast<size_t>(it - piece_byte_prefix_.begin());
    if (idx > 0) --idx;
    if (idx >= pieces_.size()) {
        idx = pieces_.size() - 1;
    }
    out_piece_start = piece_byte_prefix_[idx];
    return idx;
}

size_t PieceTable::find_piece_by_line(size_t target_nl, size_t& out_piece_line_start) const {
    ensure_index();
    auto it = std::upper_bound(piece_line_prefix_.begin(), piece_line_prefix_.end(), target_nl);
    size_t idx = static_cast<size_t>(it - piece_line_prefix_.begin());
    if (idx > 0) --idx;
    if (idx >= pieces_.size()) {
        idx = pieces_.size() - 1;
    }
    out_piece_line_start = piece_line_prefix_[idx];
    return idx;
}

size_t PieceTable::line_to_offset(size_t line) const {
    if (line == 0 || pieces_.empty()) return 0;
    if (line > total_newlines_) return total_size_;

    const size_t target_nl = line - 1;
    size_t piece_nl_start = 0;
    const size_t piece_idx = find_piece_by_line(target_nl, piece_nl_start);
    const Piece& p = pieces_[piece_idx];
    const auto& nls = get_newlines(p.buffer);
    const size_t local_nl_idx = target_nl - piece_nl_start;
    const size_t buf_nl_offset = nls[p.lf_begin + local_nl_idx];
    return piece_byte_prefix_[piece_idx] + (buf_nl_offset - p.start) + 1;
}

size_t PieceTable::line_end_offset(size_t line, bool include_newline) const {
    if (line >= line_count()) return total_size_;
    const size_t next_start = (line + 1 < line_count()) ? line_to_offset(line + 1) : total_size_;
    if (include_newline) return next_start;

    size_t end = next_start;
    const size_t start = line_to_offset(line);
    if (end > start && char_at(end - 1) == '\n') {
        --end;
        if (end > start && char_at(end - 1) == '\r') {
            --end;
        }
    }
    return end;
}

size_t PieceTable::line_length(size_t line, bool include_newline) const {
    if (line >= line_count()) return 0;
    const size_t start = line_to_offset(line);
    const size_t end = line_end_offset(line, include_newline);
    return end >= start ? (end - start) : 0;
}

size_t PieceTable::offset_to_line(size_t offset) const {
    if (offset == 0 || pieces_.empty()) return 0;
    if (offset >= total_size_) return total_newlines_;

    size_t piece_byte_start = 0;
    const size_t piece_idx = find_piece_by_offset(offset, piece_byte_start);
    const Piece& p = pieces_[piece_idx];
    const size_t base_lines = piece_line_prefix_[piece_idx];
    if (p.lf_count == 0) {
        return base_lines;
    }

    const size_t buf_off = p.start + (offset - piece_byte_start);
    const auto& nls = get_newlines(p.buffer);
    auto begin_it = nls.begin() + static_cast<std::ptrdiff_t>(p.lf_begin);
    auto end_it = begin_it + static_cast<std::ptrdiff_t>(p.lf_count);
    auto it = std::lower_bound(begin_it, end_it, buf_off);
    return base_lines + static_cast<size_t>(it - begin_it);
}

TextPosition PieceTable::offset_to_position(size_t offset) const {
    if (offset > total_size_) offset = total_size_;
    const size_t line = offset_to_line(offset);
    const size_t line_start = line_to_offset(line);
    return TextPosition{line, offset - line_start};
}

size_t PieceTable::position_to_offset(TextPosition pos) const {
    if (pos.line >= line_count()) {
        return total_size_;
    }
    const size_t start = line_to_offset(pos.line);
    const size_t end = line_end_offset(pos.line, false);
    return std::min(start + pos.col, end);
}

char PieceTable::char_at(size_t offset) const {
    if (offset >= total_size_ || pieces_.empty()) return '\0';
    size_t piece_byte_start = 0;
    const size_t piece_idx = find_piece_by_offset(offset, piece_byte_start);
    const Piece& p = pieces_[piece_idx];
    return get_buffer(p.buffer)[p.start + (offset - piece_byte_start)];
}

std::string PieceTable::substr(size_t offset, size_t length) const {
    if (offset >= total_size_ || length == 0 || pieces_.empty()) {
        return {};
    }
    length = std::min(length, total_size_ - offset);
    std::string out;
    out.reserve(length);

    size_t piece_byte_start = 0;
    size_t idx = find_piece_by_offset(offset, piece_byte_start);
    size_t local_off = offset - piece_byte_start;
    size_t remaining = length;

    while (remaining > 0 && idx < pieces_.size()) {
        const Piece& p = pieces_[idx];
        const size_t avail = p.length - local_off;
        const size_t take = std::min(avail, remaining);
        const std::string& buf = get_buffer(p.buffer);
        out.append(buf.data() + p.start + local_off, take);
        remaining -= take;
        local_off = 0;
        ++idx;
    }
    return out;
}

std::string PieceTable::get_line_raw(size_t line) const {
    if (line >= line_count()) return {};
    const size_t start = line_to_offset(line);
    const size_t end = (line + 1 < line_count()) ? line_to_offset(line + 1) : total_size_;
    return substr(start, end - start);
}

std::string PieceTable::get_line(size_t line) const {
    std::string raw = get_line_raw(line);
    if (!raw.empty() && raw.back() == '\n') {
        raw.pop_back();
        if (!raw.empty() && raw.back() == '\r') {
            raw.pop_back();
        }
    }
    return raw;
}

std::string PieceTable::text() const {
    if (total_size_ == 0) return {};
    std::string out;
    out.reserve(total_size_);
    for (const Piece& p : pieces_) {
        const std::string& buf = get_buffer(p.buffer);
        out.append(buf.data() + p.start, p.length);
    }
    return out;
}

void PieceTable::apply_insert_raw(size_t offset, std::string_view text) {
    if (text.empty()) return;
    if (offset > total_size_) offset = total_size_;

    const size_t add_start = add_.size();
    const size_t add_nl_begin = add_newlines_.size();
    add_.append(text.data(), text.size());
    scan_newlines(text, add_start, add_newlines_);
    const size_t added_nl_count = add_newlines_.size() - add_nl_begin;

    Piece new_piece;
    new_piece.buffer = BufferKind::Add;
    new_piece.start = add_start;
    new_piece.length = text.size();
    new_piece.lf_begin = add_nl_begin;
    new_piece.lf_count = added_nl_count;

    if (pieces_.empty()) {
        pieces_.push_back(new_piece);
    } else if (offset == total_size_) {
        Piece& last = pieces_.back();
        if (last.buffer == BufferKind::Add && last.start + last.length == add_start) {
            last.length += text.size();
            last.lf_count += added_nl_count;
        } else {
            pieces_.push_back(new_piece);
        }
    } else if (offset == 0) {
        pieces_.insert(pieces_.begin(), new_piece);
    } else {
        size_t piece_start = 0;
        const size_t idx = find_piece_by_offset(offset, piece_start);
        const size_t rel = offset - piece_start;

        if (rel == 0) {
            // Inserting exactly at boundary between pieces_[idx - 1] and pieces_[idx]
            if (idx > 0) {
                Piece& prev = pieces_[idx - 1];
                if (prev.buffer == BufferKind::Add && prev.start + prev.length == add_start) {
                    prev.length += text.size();
                    prev.lf_count += added_nl_count;
                    total_size_ += text.size();
                    total_newlines_ += added_nl_count;
                    index_dirty_ = true;
                    ++revision_;
                    return;
                }
            }
            pieces_.insert(pieces_.begin() + static_cast<std::ptrdiff_t>(idx), new_piece);
        } else {
            // Split pieces_[idx] into left + new_piece + right
            const Piece orig = pieces_[idx];
            const Piece left = make_piece(orig.buffer, orig.start, rel);
            const Piece right = make_piece(orig.buffer, orig.start + rel, orig.length - rel);

            pieces_[idx] = left;
            Piece to_insert[2] = {new_piece, right};
            pieces_.insert(pieces_.begin() + static_cast<std::ptrdiff_t>(idx + 1),
                           std::begin(to_insert), std::end(to_insert));
        }
    }

    total_size_ += text.size();
    total_newlines_ += added_nl_count;
    index_dirty_ = true;
    ++revision_;
}

void PieceTable::apply_erase_raw(size_t offset, size_t length) {
    if (length == 0 || offset >= total_size_ || pieces_.empty()) return;
    length = std::min(length, total_size_ - offset);
    const size_t erase_end = offset + length;

    size_t start_piece_off = 0;
    const size_t start_idx = find_piece_by_offset(offset, start_piece_off);

    size_t end_piece_off = 0;
    const size_t end_idx = find_piece_by_offset(erase_end - 1, end_piece_off);

    const size_t start_rel = offset - start_piece_off;
    const size_t end_rel = erase_end - end_piece_off; // exclusive inside pieces_[end_idx]

    size_t removed_newlines = 0;
    for (size_t i = start_idx; i <= end_idx; ++i) {
        removed_newlines += pieces_[i].lf_count;
    }

    std::vector<Piece> replacement;
    replacement.reserve(2);

    const Piece first = pieces_[start_idx];
    const Piece last = pieces_[end_idx];

    if (start_rel > 0) {
        replacement.push_back(make_piece(first.buffer, first.start, start_rel));
    }
    if (end_rel < last.length) {
        replacement.push_back(make_piece(last.buffer, last.start + end_rel, last.length - end_rel));
    }

    size_t kept_newlines = 0;
    for (const Piece& rp : replacement) {
        kept_newlines += rp.lf_count;
    }

    auto erase_begin_it = pieces_.begin() + static_cast<std::ptrdiff_t>(start_idx);
    auto erase_end_it = pieces_.begin() + static_cast<std::ptrdiff_t>(end_idx + 1);
    pieces_.erase(erase_begin_it, erase_end_it);
    if (!replacement.empty()) {
        pieces_.insert(pieces_.begin() + static_cast<std::ptrdiff_t>(start_idx),
                       replacement.begin(), replacement.end());
    }

    total_size_ -= length;
    total_newlines_ = total_newlines_ - removed_newlines + kept_newlines;
    index_dirty_ = true;
    ++revision_;
}

void PieceTable::insert(size_t offset, std::string_view text) {
    if (text.empty()) return;
    if (offset > total_size_) offset = total_size_;

    EditOp op;
    op.offset = offset;
    op.inserted.assign(text.data(), text.size());

    apply_insert_raw(offset, text);

    if (in_undo_group_) {
        active_group_.ops.push_back(std::move(op));
    } else {
        UndoGroup grp;
        grp.ops.push_back(std::move(op));
        grp.can_coalesce = (text.size() <= 4 && text.find('\n') == std::string_view::npos);
        grp.cursors_before = {CursorState{offset, offset}};
        grp.cursors_after = {CursorState{offset + text.size(), offset + text.size()}};

        redo_stack_.clear();
        if (!try_coalesce_group(grp)) {
            grp.state_id = ++next_state_id_;
            undo_stack_.push_back(std::move(grp));
            if (undo_stack_.size() > kMaxUndoGroups) {
                undo_stack_.erase(undo_stack_.begin());
            }
        }
        coalescing_broken_ = !grp.can_coalesce;
    }
}

void PieceTable::erase(size_t offset, size_t length) {
    if (length == 0 || offset >= total_size_) return;
    length = std::min(length, total_size_ - offset);

    EditOp op;
    op.offset = offset;
    op.removed = substr(offset, length);

    apply_erase_raw(offset, length);

    if (in_undo_group_) {
        active_group_.ops.push_back(std::move(op));
    } else {
        UndoGroup grp;
        grp.ops.push_back(std::move(op));
        grp.can_coalesce = (length <= 4 && grp.ops[0].removed.find('\n') == std::string::npos);
        grp.cursors_before = {CursorState{offset + length, offset + length}};
        grp.cursors_after = {CursorState{offset, offset}};

        redo_stack_.clear();
        if (!try_coalesce_group(grp)) {
            grp.state_id = ++next_state_id_;
            undo_stack_.push_back(std::move(grp));
            if (undo_stack_.size() > kMaxUndoGroups) {
                undo_stack_.erase(undo_stack_.begin());
            }
        }
        coalescing_broken_ = !grp.can_coalesce;
    }
}

void PieceTable::replace(size_t offset, size_t length, std::string_view text) {
    if (offset > total_size_) offset = total_size_;
    length = std::min(length, total_size_ - offset);
    if (length == 0 && text.empty()) return;

    if (in_undo_group_) {
        EditOp op;
        op.offset = offset;
        if (length > 0) {
            op.removed = substr(offset, length);
            apply_erase_raw(offset, length);
        }
        if (!text.empty()) {
            op.inserted.assign(text.data(), text.size());
            apply_insert_raw(offset, text);
        }
        active_group_.ops.push_back(std::move(op));
    } else {
        begin_undo_group({CursorState{offset, offset + length}}, false, 0);
        replace(offset, length, text);
        end_undo_group({CursorState{offset + text.size(), offset + text.size()}});
    }
}

void PieceTable::convert_line_endings(LineEnding target) {
    line_ending_ = target;
    if (empty()) return;

    std::string full = text();
    std::string converted;
    converted.reserve(full.size() + (target == LineEnding::CRLF ? total_newlines_ : 0));

    bool changed = false;
    for (size_t i = 0; i < full.size(); ++i) {
        if (full[i] == '\r' && i + 1 < full.size() && full[i + 1] == '\n') {
            if (target == LineEnding::LF) {
                converted.push_back('\n');
                changed = true;
            } else {
                converted.append("\r\n", 2);
            }
            ++i;
        } else if (full[i] == '\n') {
            if (target == LineEnding::CRLF) {
                converted.append("\r\n", 2);
                changed = true;
            } else {
                converted.push_back('\n');
            }
        } else {
            converted.push_back(full[i]);
        }
    }

    if (changed) {
        replace(0, total_size_, converted);
    }
}

void PieceTable::begin_undo_group(const std::vector<CursorState>& cursors_before,
                                  bool allow_coalesce,
                                  uint64_t timestamp_ms) {
    in_undo_group_ = true;
    active_group_ = UndoGroup{};
    active_group_.cursors_before = cursors_before;
    active_group_.can_coalesce = allow_coalesce;
    active_group_.timestamp_ms = timestamp_ms;
}

void PieceTable::end_undo_group(const std::vector<CursorState>& cursors_after) {
    if (!in_undo_group_) return;
    in_undo_group_ = false;
    if (active_group_.ops.empty()) {
        active_group_ = UndoGroup{};
        return;
    }

    active_group_.cursors_after = cursors_after;
    redo_stack_.clear();

    const bool allow_next = active_group_.can_coalesce;
    if (!try_coalesce_group(active_group_)) {
        active_group_.state_id = ++next_state_id_;
        undo_stack_.push_back(std::move(active_group_));
        if (undo_stack_.size() > kMaxUndoGroups) {
            undo_stack_.erase(undo_stack_.begin());
        }
    }
    coalescing_broken_ = !allow_next;
    active_group_ = UndoGroup{};
}

bool PieceTable::try_coalesce_group(const UndoGroup& next_group) {
    if (coalescing_broken_ || !next_group.can_coalesce || undo_stack_.empty()) {
        return false;
    }
    UndoGroup& prev = undo_stack_.back();
    if (!prev.can_coalesce) return false;
    if (prev.ops.size() != 1 || next_group.ops.size() != 1) return false;

    // Respect time window when timestamps are provided
    if (prev.timestamp_ms != 0 && next_group.timestamp_ms != 0) {
        if (next_group.timestamp_ms < prev.timestamp_ms ||
            next_group.timestamp_ms - prev.timestamp_ms > 600) {
            return false;
        }
    }

    EditOp& prev_op = prev.ops[0];
    const EditOp& next_op = next_group.ops[0];

    // Coalesce contiguous pure typing inserts
    if (prev_op.removed.empty() && next_op.removed.empty() &&
        !prev_op.inserted.empty() && !next_op.inserted.empty() &&
        next_op.offset == prev_op.offset + prev_op.inserted.size()) {
        // Break coalescing on whitespace boundary transitions (e.g. typing a new word)
        const bool prev_space = (prev_op.inserted.back() == ' ' || prev_op.inserted.back() == '\t');
        const bool next_space = (next_op.inserted.front() == ' ' || next_op.inserted.front() == '\t');
        if (prev_space && !next_space) {
            return false;
        }
        prev_op.inserted.append(next_op.inserted);
        prev.cursors_after = next_group.cursors_after;
        prev.timestamp_ms = next_group.timestamp_ms;
        prev.state_id = ++next_state_id_;
        return true;
    }

    // Coalesce contiguous pure backspace erases
    if (prev_op.inserted.empty() && next_op.inserted.empty() &&
        !prev_op.removed.empty() && !next_op.removed.empty() &&
        next_op.offset + next_op.removed.size() == prev_op.offset) {
        prev_op.offset = next_op.offset;
        prev_op.removed.insert(0, next_op.removed);
        prev.cursors_after = next_group.cursors_after;
        prev.timestamp_ms = next_group.timestamp_ms;
        prev.state_id = ++next_state_id_;
        return true;
    }

    return false;
}

bool PieceTable::undo(std::vector<CursorState>* out_cursors) {
    if (undo_stack_.empty()) return false;
    coalescing_broken_ = true;

    UndoGroup grp = std::move(undo_stack_.back());
    undo_stack_.pop_back();

    for (auto it = grp.ops.rbegin(); it != grp.ops.rend(); ++it) {
        if (!it->inserted.empty()) {
            apply_erase_raw(it->offset, it->inserted.size());
        }
        if (!it->removed.empty()) {
            apply_insert_raw(it->offset, it->removed);
        }
    }

    if (out_cursors) {
        *out_cursors = grp.cursors_before;
    }
    redo_stack_.push_back(std::move(grp));
    return true;
}

bool PieceTable::redo(std::vector<CursorState>* out_cursors) {
    if (redo_stack_.empty()) return false;
    coalescing_broken_ = true;

    UndoGroup grp = std::move(redo_stack_.back());
    redo_stack_.pop_back();

    for (const EditOp& op : grp.ops) {
        if (!op.removed.empty()) {
            apply_erase_raw(op.offset, op.removed.size());
        }
        if (!op.inserted.empty()) {
            apply_insert_raw(op.offset, op.inserted);
        }
    }

    if (out_cursors) {
        *out_cursors = grp.cursors_after;
    }
    undo_stack_.push_back(std::move(grp));
    return true;
}

void PieceTable::clear_history() {
    undo_stack_.clear();
    redo_stack_.clear();
    in_undo_group_ = false;
    active_group_ = UndoGroup{};
    coalescing_broken_ = true;
}

} // namespace lotion
