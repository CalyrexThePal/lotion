#include "lotion/document.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <set>

namespace lotion {

namespace {

// Paths are UTF-8 throughout Lotion. Build std::filesystem::path from char8_t
// so that on Windows a Chinese (or any non-ANSI) file name is not mangled by
// the active code page, as a plain std::string path would be.
std::filesystem::path path_from_utf8(const std::string& utf8) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

bool read_all_bytes(const std::string& path, std::string& out, std::string* error_out) {
    std::ifstream file(path_from_utf8(path), std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        if (error_out) *error_out = "Failed to open file: " + path;
        return false;
    }
    const std::streamsize size = file.tellg();
    if (size < 0) {
        if (error_out) *error_out = "Failed to determine file size: " + path;
        return false;
    }
    out.assign(static_cast<size_t>(size), '\0');
    file.seekg(0, std::ios::beg);
    if (size > 0 && !file.read(out.data(), size)) {
        if (error_out) *error_out = "Failed to read file: " + path;
        return false;
    }
    return true;
}

std::string basename_of(const std::string& path) {
    if (path.empty()) return "Untitled";
    const size_t sep = path.find_last_of("/\\");
    if (sep == std::string::npos) return path;
    if (sep + 1 >= path.size()) return path;
    return path.substr(sep + 1);
}

enum class CharClass : uint8_t {
    Space = 0,
    Word = 1,
    Punct = 2,
};

CharClass classify_char(char c) noexcept {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (uc == ' ' || uc == '\t' || uc == '\r' || uc == '\n') return CharClass::Space;
    if (std::isalnum(uc) != 0 || uc == '_' || uc >= 0x80u) return CharClass::Word;
    return CharClass::Punct;
}

char matching_close_char(char open) noexcept {
    switch (open) {
        case '(': return ')';
        case '[': return ']';
        case '{': return '}';
        case '"': return '"';
        case '\'': return '\'';
        case '`': return '`';
        default: return '\0';
    }
}

bool is_closing_auto_char(char c) noexcept {
    return c == ')' || c == ']' || c == '}' || c == '"' || c == '\'' || c == '`';
}

bool is_auto_close_after_ok(char next_c) noexcept {
    return next_c == '\0' || next_c == ' ' || next_c == '\t' || next_c == '\r' ||
           next_c == '\n' || next_c == ')' || next_c == ']' || next_c == '}' ||
           next_c == ',' || next_c == ';' || next_c == '.';
}

bool is_open_bracket(char c) noexcept {
    return c == '(' || c == '[' || c == '{';
}

bool is_close_bracket(char c) noexcept {
    return c == ')' || c == ']' || c == '}';
}

char bracket_pair(char c) noexcept {
    switch (c) {
        case '(': return ')';
        case ')': return '(';
        case '[': return ']';
        case ']': return '[';
        case '{': return '}';
        case '}': return '{';
        default: return '\0';
    }
}

} // namespace

Document::Document() {
    cursors_.push_back(Selection{0, 0});
    saved_state_id_ = buffer_.content_state_id();
}

Document::Document(std::string text, std::string display_name, LanguageId lang) {
    set_text(std::move(text), std::move(display_name), lang);
}

uint64_t Document::now_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void Document::set_text(std::string text, std::string display_name, LanguageId lang) {
    file_path_.clear();
    display_name_ = display_name.empty() ? "Untitled" : std::move(display_name);
    encoding_ = TextEncoding::UTF8;
    utf16_bom_ = true;
    load_time_ms_ = 0.0;

    buffer_.reset(std::move(text));
    if (lang == LanguageId::PlainText && display_name_ != "Untitled") {
        lang = detect_language(display_name_);
    }
    language_ = lang;
    highlighter_.set_language(language_);
    highlighter_.invalidate_all();

    cursors_.assign(1, Selection{0, 0});
    primary_index_ = 0;
    saved_state_id_ = buffer_.content_state_id();
}

bool Document::load_from_file(const std::string& path, std::string* error_out,
                              std::optional<TextEncoding> forced_encoding) {
    const auto t0 = std::chrono::steady_clock::now();

    std::string raw;
    if (!read_all_bytes(path, raw, error_out)) {
        return false;
    }

    TextEncoding enc = forced_encoding ? *forced_encoding : detect_encoding(raw);
    if (enc == TextEncoding::UTF8 && raw.starts_with("\xEF\xBB\xBF")) {
        enc = TextEncoding::UTF8_BOM; // keep the BOM on save
    }
    const bool has_utf16_bom = raw.starts_with("\xFF\xFE") || raw.starts_with("\xFE\xFF");
    std::string content;
    std::string decode_error;
    const bool decoded = decode_to_utf8(raw, enc, content, &decode_error);
    if (!decoded && !forced_encoding) {
        // Unknown / binary-ish data (or a damaged UTF-16 file): open the bytes
        // untouched, as UTF-8, so that saving an unedited file never changes it.
        enc = TextEncoding::UTF8;
        content = std::move(raw);
    } else if (!decoded) {
        if (error_out) {
            *error_out = "Cannot read " + basename_of(path) + " as " + std::string(encoding_name(enc)) +
                         ": " + decode_error;
        }
        return false;
    }

    encoding_ = enc;
    // A BOM-less UTF-16 file stays BOM-less when saved.
    utf16_bom_ = !(enc == TextEncoding::UTF16LE || enc == TextEncoding::UTF16BE) || has_utf16_bom;
    file_path_ = path;
    display_name_ = basename_of(path);
    buffer_.reset(std::move(content));

    language_ = detect_language(path);
    highlighter_.set_language(language_);
    highlighter_.invalidate_all();

    cursors_.assign(1, Selection{0, 0});
    primary_index_ = 0;
    saved_state_id_ = buffer_.content_state_id();

    const auto t1 = std::chrono::steady_clock::now();
    load_time_ms_ = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return true;
}

bool Document::reload_with_encoding(TextEncoding enc, std::string* error_out) {
    if (file_path_.empty()) {
        if (error_out) *error_out = "Document has not been saved to a file";
        return false;
    }
    const LanguageId lang = language_;
    const TextPosition caret = primary_position();
    if (!load_from_file(file_path_, error_out, enc)) {
        return false;
    }
    set_language(lang); // keep a manually chosen syntax
    set_cursor(TextPosition{std::min(caret.line, line_count() - 1), 0});
    return true;
}

bool Document::save_to_file(const std::string& path, std::string* error_out) {
    const std::string target = path.empty() ? file_path_ : path;
    if (target.empty()) {
        if (error_out) *error_out = "No file path specified";
        return false;
    }

    // Encode before touching the file, so an unrepresentable character (e.g.
    // a simplified-only hanzi in a Big5 file) never truncates the original.
    std::string bytes;
    if (!encode_from_utf8(buffer_.text(), encoding_, bytes, error_out)) {
        return false;
    }
    if (!utf16_bom_ && (encoding_ == TextEncoding::UTF16LE || encoding_ == TextEncoding::UTF16BE)) {
        bytes.erase(0, 2);
    }

    std::ofstream file(path_from_utf8(target), std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        if (error_out) *error_out = "Failed to open file for writing: " + target;
        return false;
    }
    if (!bytes.empty()) {
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    if (!file.good()) {
        if (error_out) *error_out = "Failed while writing file: " + target;
        return false;
    }

    if (target != file_path_) {
        file_path_ = target;
        display_name_ = basename_of(target);
        const LanguageId detected = detect_language(target);
        if (detected != LanguageId::PlainText || language_ == LanguageId::PlainText) {
            set_language(detected);
        }
    }
    saved_state_id_ = buffer_.content_state_id();
    return true;
}

const std::vector<Token>& Document::get_line_tokens(size_t line) {
    return highlighter_.get_line_tokens(buffer_, line);
}

void Document::set_language(LanguageId lang) {
    language_ = lang;
    highlighter_.set_language(lang);
}

void Document::convert_line_endings(LineEnding target) {
    const size_t old_lines = buffer_.line_count();
    buffer_.convert_line_endings(target);
    for (auto& c : cursors_) {
        c.anchor = clamp_offset(c.anchor);
        c.head = clamp_offset(c.head);
    }
    normalize_cursors();
    notify_buffer_edited(0, old_lines, buffer_.line_count());
}

void Document::set_tab_size(int size) noexcept {
    if (size >= 1 && size <= 16) {
        tab_size_ = size;
    }
}

size_t Document::total_selected_bytes() const noexcept {
    size_t sum = 0;
    for (const auto& c : cursors_) {
        sum += c.length();
    }
    return sum;
}

bool Document::has_selection() const noexcept {
    for (const auto& c : cursors_) {
        if (!c.empty()) return true;
    }
    return false;
}

size_t Document::clamp_offset(size_t offset) const noexcept {
    return std::min(offset, buffer_.size());
}

std::string Document::indent_unit() const {
    if (insert_spaces_) {
        return std::string(static_cast<size_t>(tab_size_), ' ');
    }
    return "\t";
}

void Document::notify_buffer_edited(size_t start_line,
                                    size_t old_line_count,
                                    size_t new_line_count) {
    highlighter_.on_lines_changed(start_line, old_line_count, new_line_count);
}

std::vector<CursorState> Document::snapshot_cursors() const {
    std::vector<CursorState> out;
    out.reserve(cursors_.size());
    for (const auto& c : cursors_) {
        out.push_back(CursorState{c.anchor, c.head});
    }
    return out;
}

void Document::restore_cursors(const std::vector<CursorState>& states) {
    cursors_.clear();
    if (states.empty()) {
        cursors_.push_back(Selection{0, 0});
    } else {
        for (const auto& st : states) {
            cursors_.push_back(Selection{clamp_offset(st.anchor), clamp_offset(st.head)});
        }
    }
    primary_index_ = 0;
    normalize_cursors();
}

void Document::normalize_cursors() {
    if (cursors_.empty()) {
        cursors_.push_back(Selection{0, 0});
        primary_index_ = 0;
        return;
    }
    if (primary_index_ >= cursors_.size()) {
        primary_index_ = cursors_.size() - 1;
    }

    struct TaggedSel {
        Selection sel;
        bool is_primary = false;
    };

    std::vector<TaggedSel> tagged;
    tagged.reserve(cursors_.size());
    for (size_t i = 0; i < cursors_.size(); ++i) {
        Selection s = cursors_[i];
        s.anchor = clamp_offset(s.anchor);
        s.head = clamp_offset(s.head);
        tagged.push_back(TaggedSel{s, i == primary_index_});
    }

    std::sort(tagged.begin(), tagged.end(), [](const TaggedSel& a, const TaggedSel& b) {
        if (a.sel.start() != b.sel.start()) return a.sel.start() < b.sel.start();
        return a.sel.end() < b.sel.end();
    });

    std::vector<TaggedSel> merged;
    merged.reserve(tagged.size());
    for (const auto& item : tagged) {
        if (merged.empty()) {
            merged.push_back(item);
            continue;
        }
        auto& back = merged.back();
        const bool overlaps =
            (item.sel.start() < back.sel.end()) ||
            (item.sel.start() == back.sel.end() && (item.sel.empty() || back.sel.empty()));
        if (overlaps) {
            const size_t new_start = std::min(back.sel.start(), item.sel.start());
            const size_t new_end = std::max(back.sel.end(), item.sel.end());
            const bool rev = back.sel.is_reversed();
            back.sel.anchor = rev ? new_end : new_start;
            back.sel.head = rev ? new_start : new_end;
            back.is_primary = back.is_primary || item.is_primary;
        } else {
            merged.push_back(item);
        }
    }

    cursors_.clear();
    cursors_.reserve(merged.size());
    primary_index_ = 0;
    for (size_t i = 0; i < merged.size(); ++i) {
        cursors_.push_back(merged[i].sel);
        if (merged[i].is_primary) {
            primary_index_ = i;
        }
    }
}

// ---------------------------------------------------------------------------
// Cursor placement & multi-cursor selection
// ---------------------------------------------------------------------------

void Document::set_cursor(size_t offset, bool extend_selection) {
    offset = clamp_offset(offset);
    if (extend_selection && !cursors_.empty()) {
        Selection primary = cursors_[primary_index_];
        primary.head = offset;
        primary.desired_col = static_cast<size_t>(-1);
        cursors_.assign(1, primary);
    } else {
        cursors_.assign(1, Selection{offset, offset});
    }
    primary_index_ = 0;
    buffer_.break_undo_coalescing();
}

void Document::set_cursor(TextPosition pos, bool extend_selection) {
    set_cursor(buffer_.position_to_offset(pos), extend_selection);
}

void Document::set_selection(size_t anchor, size_t head) {
    cursors_.assign(1, Selection{clamp_offset(anchor), clamp_offset(head)});
    primary_index_ = 0;
    buffer_.break_undo_coalescing();
}

void Document::add_cursor(size_t offset) {
    offset = clamp_offset(offset);
    cursors_.push_back(Selection{offset, offset});
    primary_index_ = cursors_.size() - 1;
    normalize_cursors();
    buffer_.break_undo_coalescing();
}

void Document::add_cursor(TextPosition pos) {
    add_cursor(buffer_.position_to_offset(pos));
}

void Document::add_selection(size_t anchor, size_t head) {
    cursors_.push_back(Selection{clamp_offset(anchor), clamp_offset(head)});
    primary_index_ = cursors_.size() - 1;
    normalize_cursors();
    buffer_.break_undo_coalescing();
}

void Document::clear_secondary_cursors() {
    Selection primary = primary_cursor();
    cursors_.assign(1, primary);
    primary_index_ = 0;
    buffer_.break_undo_coalescing();
}

void Document::select_all() {
    cursors_.assign(1, Selection{0, buffer_.size()});
    primary_index_ = 0;
    buffer_.break_undo_coalescing();
}

std::pair<size_t, size_t> Document::word_range_at(size_t offset) const {
    offset = clamp_offset(offset);
    const size_t line = buffer_.offset_to_line(offset);
    const size_t line_start = buffer_.line_to_offset(line);
    const std::string text = buffer_.get_line(line);
    if (text.empty()) return {offset, offset};

    size_t col = std::min(offset - line_start, text.size());
    if (col == text.size() && col > 0) --col;
    if (classify_char(text[col]) != CharClass::Word && col > 0 &&
        classify_char(text[col - 1]) == CharClass::Word) {
        --col;
    }

    const CharClass cls = classify_char(text[col]);
    size_t left = col;
    while (left > 0 && classify_char(text[left - 1]) == cls) --left;
    size_t right = col + 1;
    while (right < text.size() && classify_char(text[right]) == cls) ++right;

    return {line_start + left, line_start + right};
}

void Document::select_word_at(size_t offset) {
    const auto [s, e] = word_range_at(offset);
    set_selection(s, e);
}

void Document::select_line_at(size_t offset) {
    offset = clamp_offset(offset);
    const size_t line = buffer_.offset_to_line(offset);
    const size_t start = buffer_.line_to_offset(line);
    const size_t end = buffer_.line_end_offset(line, true);
    set_selection(start, end);
}

bool Document::select_next_occurrence() {
    const Selection& primary = primary_cursor();
    if (primary.empty()) {
        const auto [s, e] = word_range_at(primary.head);
        if (s == e) return false;
        const std::string word = buffer_.substr(s, e - s);
        if (word.empty() || classify_char(word[0]) == CharClass::Space) {
            return false;
        }
        cursors_[primary_index_] = Selection{s, e};
        normalize_cursors();
        return true;
    }

    const std::string needle = buffer_.substr(primary.start(), primary.length());
    if (needle.empty()) return false;

    const std::string full = buffer_.text();
    const std::string_view hay(full);
    const size_t search_from = cursors_.back().end();

    auto overlaps_existing = [this](size_t s, size_t e) {
        for (const auto& c : cursors_) {
            if (s < c.end() && e > c.start()) return true;
        }
        return false;
    };

    // Search forward from last cursor, then wrap around from 0
    for (int pass = 0; pass < 2; ++pass) {
        size_t pos = (pass == 0) ? search_from : 0;
        const size_t limit = (pass == 0) ? hay.size() : search_from;
        while (pos < limit) {
            const size_t found = hay.find(needle, pos);
            if (found == std::string_view::npos || found >= limit) break;
            const size_t found_end = found + needle.size();
            if (!overlaps_existing(found, found_end)) {
                add_selection(found, found_end);
                return true;
            }
            pos = found + 1;
        }
    }
    return false;
}

void Document::add_cursor_above() {
    const Selection& first = cursors_.front();
    const TextPosition pos = buffer_.offset_to_position(first.head);
    if (pos.line == 0) return;
    const std::string cur_line = buffer_.get_line(pos.line);
    const size_t visual = (first.desired_col != static_cast<size_t>(-1))
                              ? first.desired_col
                              : utf8_byte_to_visual_col(cur_line, pos.col, tab_size_);
    const std::string target_line = buffer_.get_line(pos.line - 1);
    const size_t target_col = utf8_visual_col_to_byte(target_line, visual, tab_size_);
    const size_t target_off = buffer_.line_to_offset(pos.line - 1) + target_col;

    Selection added{target_off, target_off, visual};
    cursors_.push_back(added);
    primary_index_ = cursors_.size() - 1;
    normalize_cursors();
    buffer_.break_undo_coalescing();
}

void Document::add_cursor_below() {
    const Selection& last = cursors_.back();
    const TextPosition pos = buffer_.offset_to_position(last.head);
    if (pos.line + 1 >= buffer_.line_count()) return;
    const std::string cur_line = buffer_.get_line(pos.line);
    const size_t visual = (last.desired_col != static_cast<size_t>(-1))
                              ? last.desired_col
                              : utf8_byte_to_visual_col(cur_line, pos.col, tab_size_);
    const std::string target_line = buffer_.get_line(pos.line + 1);
    const size_t target_col = utf8_visual_col_to_byte(target_line, visual, tab_size_);
    const size_t target_off = buffer_.line_to_offset(pos.line + 1) + target_col;

    Selection added{target_off, target_off, visual};
    cursors_.push_back(added);
    primary_index_ = cursors_.size() - 1;
    normalize_cursors();
    buffer_.break_undo_coalescing();
}

// ---------------------------------------------------------------------------
// Navigation
// ---------------------------------------------------------------------------

void Document::move_left(bool extend_selection) {
    for (auto& c : cursors_) {
        c.desired_col = static_cast<size_t>(-1);
        if (!extend_selection && !c.empty()) {
            c.head = c.anchor = c.start();
            continue;
        }
        if (c.head == 0) {
            if (!extend_selection) c.anchor = c.head;
            continue;
        }
        const TextPosition pos = buffer_.offset_to_position(c.head);
        if (pos.col > 0) {
            const std::string line = buffer_.get_line(pos.line);
            const size_t prev_col = utf8_prev_char(line, pos.col);
            c.head = buffer_.line_to_offset(pos.line) + prev_col;
        } else if (pos.line > 0) {
            c.head = buffer_.line_end_offset(pos.line - 1, false);
        }
        if (!extend_selection) c.anchor = c.head;
    }
    normalize_cursors();
    buffer_.break_undo_coalescing();
}

void Document::move_right(bool extend_selection) {
    for (auto& c : cursors_) {
        c.desired_col = static_cast<size_t>(-1);
        if (!extend_selection && !c.empty()) {
            c.head = c.anchor = c.end();
            continue;
        }
        if (c.head >= buffer_.size()) {
            if (!extend_selection) c.anchor = c.head;
            continue;
        }
        const TextPosition pos = buffer_.offset_to_position(c.head);
        const std::string line = buffer_.get_line(pos.line);
        if (pos.col < line.size()) {
            const size_t next_col = utf8_next_char(line, pos.col);
            c.head = buffer_.line_to_offset(pos.line) + next_col;
        } else if (pos.line + 1 < buffer_.line_count()) {
            c.head = buffer_.line_to_offset(pos.line + 1);
        }
        if (!extend_selection) c.anchor = c.head;
    }
    normalize_cursors();
    buffer_.break_undo_coalescing();
}

size_t Document::find_word_boundary_left(size_t offset) const {
    offset = clamp_offset(offset);
    if (offset == 0) return 0;

    const TextPosition pos = buffer_.offset_to_position(offset);
    if (pos.col == 0) {
        return buffer_.line_end_offset(pos.line - 1, false);
    }

    const std::string line = buffer_.get_line(pos.line);
    const size_t line_start = buffer_.line_to_offset(pos.line);
    size_t col = std::min(pos.col, line.size());

    // Skip spaces to the left
    while (col > 0 && classify_char(line[col - 1]) == CharClass::Space) {
        col = utf8_prev_char(line, col);
    }
    if (col == 0) return line_start;

    const CharClass target_cls = classify_char(line[col - 1]);
    while (col > 0 && classify_char(line[col - 1]) == target_cls) {
        col = utf8_prev_char(line, col);
    }
    return line_start + col;
}

size_t Document::find_word_boundary_right(size_t offset) const {
    offset = clamp_offset(offset);
    if (offset >= buffer_.size()) return buffer_.size();

    const TextPosition pos = buffer_.offset_to_position(offset);
    const std::string line = buffer_.get_line(pos.line);
    const size_t line_start = buffer_.line_to_offset(pos.line);
    if (pos.col >= line.size()) {
        return (pos.line + 1 < buffer_.line_count()) ? buffer_.line_to_offset(pos.line + 1)
                                                     : buffer_.size();
    }

    size_t col = pos.col;
    const CharClass first_cls = classify_char(line[col]);
    while (col < line.size() && classify_char(line[col]) == first_cls) {
        col = utf8_next_char(line, col);
    }
    if (first_cls == CharClass::Space) {
        return line_start + col;
    }
    return line_start + col;
}

void Document::move_word_left(bool extend_selection) {
    for (auto& c : cursors_) {
        c.desired_col = static_cast<size_t>(-1);
        c.head = find_word_boundary_left(c.head);
        if (!extend_selection) c.anchor = c.head;
    }
    normalize_cursors();
    buffer_.break_undo_coalescing();
}

void Document::move_word_right(bool extend_selection) {
    for (auto& c : cursors_) {
        c.desired_col = static_cast<size_t>(-1);
        c.head = find_word_boundary_right(c.head);
        if (!extend_selection) c.anchor = c.head;
    }
    normalize_cursors();
    buffer_.break_undo_coalescing();
}

void Document::move_vertical(int64_t delta_lines, bool extend_selection) {
    const size_t max_line = buffer_.line_count() - 1;
    for (auto& c : cursors_) {
        const TextPosition pos = buffer_.offset_to_position(c.head);
        const std::string cur_line = buffer_.get_line(pos.line);
        if (c.desired_col == static_cast<size_t>(-1)) {
            c.desired_col = utf8_byte_to_visual_col(cur_line, pos.col, tab_size_);
        }

        int64_t next_line = static_cast<int64_t>(pos.line) + delta_lines;
        if (next_line < 0) {
            c.head = 0;
        } else if (static_cast<size_t>(next_line) > max_line) {
            c.head = buffer_.size();
        } else {
            const size_t nl = static_cast<size_t>(next_line);
            const std::string target_line = buffer_.get_line(nl);
            const size_t target_col = utf8_visual_col_to_byte(target_line, c.desired_col, tab_size_);
            c.head = buffer_.line_to_offset(nl) + target_col;
        }
        if (!extend_selection) c.anchor = c.head;
    }
    normalize_cursors();
    buffer_.break_undo_coalescing();
}

void Document::move_up(bool extend_selection) { move_vertical(-1, extend_selection); }
void Document::move_down(bool extend_selection) { move_vertical(1, extend_selection); }

void Document::move_page_up(size_t page_lines, bool extend_selection) {
    move_vertical(-static_cast<int64_t>(std::max<size_t>(1, page_lines)), extend_selection);
}

void Document::move_page_down(size_t page_lines, bool extend_selection) {
    move_vertical(static_cast<int64_t>(std::max<size_t>(1, page_lines)), extend_selection);
}

void Document::move_line_start(bool extend_selection, bool smart_home) {
    for (auto& c : cursors_) {
        c.desired_col = static_cast<size_t>(-1);
        const TextPosition pos = buffer_.offset_to_position(c.head);
        const size_t line_start = buffer_.line_to_offset(pos.line);
        size_t target = line_start;
        if (smart_home) {
            const std::string line = buffer_.get_line(pos.line);
            size_t first_non_ws = 0;
            while (first_non_ws < line.size() &&
                   (line[first_non_ws] == ' ' || line[first_non_ws] == '\t')) {
                ++first_non_ws;
            }
            if (pos.col != first_non_ws) {
                target = line_start + first_non_ws;
            }
        }
        c.head = target;
        if (!extend_selection) c.anchor = c.head;
    }
    normalize_cursors();
    buffer_.break_undo_coalescing();
}

void Document::move_line_end(bool extend_selection) {
    for (auto& c : cursors_) {
        c.desired_col = static_cast<size_t>(-1);
        const size_t line = buffer_.offset_to_line(c.head);
        c.head = buffer_.line_end_offset(line, false);
        if (!extend_selection) c.anchor = c.head;
    }
    normalize_cursors();
    buffer_.break_undo_coalescing();
}

void Document::move_doc_start(bool extend_selection) {
    set_cursor(0, extend_selection);
}

void Document::move_doc_end(bool extend_selection) {
    set_cursor(buffer_.size(), extend_selection);
}

void Document::goto_line(size_t one_based_line) {
    const size_t idx = (one_based_line == 0) ? 0 : std::min(one_based_line - 1, buffer_.line_count() - 1);
    set_cursor(buffer_.line_to_offset(idx), false);
}

// ---------------------------------------------------------------------------
// Editing operations
// ---------------------------------------------------------------------------

void Document::insert_text(std::string_view text, bool auto_close) {
    if (text.empty()) return;

    // Handle single-char skip-over for closing brackets/quotes
    if (auto_close && text.size() == 1 && is_closing_auto_char(text[0])) {
        const char ch = text[0];
        bool all_can_skip = true;
        for (const auto& c : cursors_) {
            if (!c.empty() || c.head >= buffer_.size() || buffer_.char_at(c.head) != ch) {
                all_can_skip = false;
                break;
            }
        }
        if (all_can_skip) {
            for (auto& c : cursors_) {
                c.head += 1;
                c.anchor = c.head;
                c.desired_col = static_cast<size_t>(-1);
            }
            normalize_cursors();
            return;
        }
    }

    const size_t old_lines = buffer_.line_count();
    const size_t first_line = buffer_.offset_to_line(cursors_.front().start());
    const auto before = snapshot_cursors();

    const bool allow_coalesce =
        (cursors_.size() == 1 && cursors_[0].empty() && text.size() <= 4 &&
         text.find('\n') == std::string_view::npos && !auto_close);

    buffer_.begin_undo_group(before, allow_coalesce, now_ms());

    int64_t delta = 0;
    for (auto& c : cursors_) {
        const size_t s = static_cast<size_t>(static_cast<int64_t>(c.start()) + delta);
        const size_t e = static_cast<size_t>(static_cast<int64_t>(c.end()) + delta);
        const size_t sel_len = e - s;

        char close_ch = '\0';
        if (auto_close && text.size() == 1) {
            close_ch = matching_close_char(text[0]);
            if (close_ch != '\0' && sel_len == 0) {
                const char next_c = (e < buffer_.size()) ? buffer_.char_at(e) : '\0';
                const char prev_c = (s > 0) ? buffer_.char_at(s - 1) : '\0';
                const bool is_quote = (text[0] == '"' || text[0] == '\'' || text[0] == '`');
                if (!is_auto_close_after_ok(next_c)) {
                    close_ch = '\0';
                } else if (is_quote && (classify_char(prev_c) == CharClass::Word || prev_c == '\\')) {
                    close_ch = '\0';
                }
            }
        }

        if (close_ch != '\0' && sel_len > 0) {
            // Wrap existing selection (Sublime Text style!)
            const std::string inner = buffer_.substr(s, sel_len);
            std::string wrapped;
            wrapped.reserve(inner.size() + 2);
            wrapped.push_back(text[0]);
            wrapped.append(inner);
            wrapped.push_back(close_ch);

            buffer_.replace(s, sel_len, wrapped);
            c.anchor = s + 1;
            c.head = s + 1 + inner.size();
            c.desired_col = static_cast<size_t>(-1);
            delta += 2;
        } else if (close_ch != '\0') {
            char pair[2] = {text[0], close_ch};
            buffer_.replace(s, sel_len, std::string_view(pair, 2));
            c.anchor = c.head = s + 1;
            c.desired_col = static_cast<size_t>(-1);
            delta += 2 - static_cast<int64_t>(sel_len);
        } else {
            buffer_.replace(s, sel_len, text);
            c.anchor = c.head = s + text.size();
            c.desired_col = static_cast<size_t>(-1);
            delta += static_cast<int64_t>(text.size()) - static_cast<int64_t>(sel_len);
        }
    }

    normalize_cursors();
    buffer_.end_undo_group(snapshot_cursors());
    notify_buffer_edited(first_line, old_lines, buffer_.line_count());
}

void Document::insert_newline(bool auto_indent) {
    const size_t old_lines = buffer_.line_count();
    const size_t first_line = buffer_.offset_to_line(cursors_.front().start());
    const auto before = snapshot_cursors();
    const std::string nl(buffer_.line_ending_str());

    buffer_.begin_undo_group(before, false, now_ms());

    int64_t delta = 0;
    for (auto& c : cursors_) {
        const size_t s = static_cast<size_t>(static_cast<int64_t>(c.start()) + delta);
        const size_t e = static_cast<size_t>(static_cast<int64_t>(c.end()) + delta);
        const size_t sel_len = e - s;

        std::string indent;
        bool expand_braces = false;
        std::string extra_indent;

        if (auto_indent) {
            const TextPosition pos = buffer_.offset_to_position(s);
            const std::string line = buffer_.get_line(pos.line);
            size_t ws_end = 0;
            while (ws_end < line.size() && ws_end < pos.col &&
                   (line[ws_end] == ' ' || line[ws_end] == '\t')) {
                ++ws_end;
            }
            indent = line.substr(0, ws_end);

            // Find last non-whitespace char before cursor on this line
            size_t prev = std::min(pos.col, line.size());
            while (prev > 0 && (line[prev - 1] == ' ' || line[prev - 1] == '\t')) --prev;
            const char prev_ch = (prev > 0) ? line[prev - 1] : '\0';
            const char next_ch = (e < buffer_.size()) ? buffer_.char_at(e) : '\0';

            if (prev_ch == '{' || prev_ch == '(' || prev_ch == '[' || prev_ch == ':') {
                extra_indent = indent_unit();
            }
            if ((prev_ch == '{' && next_ch == '}') ||
                (prev_ch == '[' && next_ch == ']') ||
                (prev_ch == '(' && next_ch == ')')) {
                expand_braces = true;
            }
        }

        std::string insertion = nl + indent + extra_indent;
        const size_t caret_offset_in_ins = insertion.size();
        if (expand_braces) {
            insertion += nl + indent;
        }

        buffer_.replace(s, sel_len, insertion);
        c.anchor = c.head = s + caret_offset_in_ins;
        c.desired_col = static_cast<size_t>(-1);
        delta += static_cast<int64_t>(insertion.size()) - static_cast<int64_t>(sel_len);
    }

    normalize_cursors();
    buffer_.end_undo_group(snapshot_cursors());
    notify_buffer_edited(first_line, old_lines, buffer_.line_count());
}

void Document::insert_tab(bool unindent) {
    bool multiline_or_unindent = unindent;
    if (!multiline_or_unindent) {
        for (const auto& c : cursors_) {
            if (!c.empty() && buffer_.offset_to_line(c.start()) != buffer_.offset_to_line(c.end())) {
                multiline_or_unindent = true;
                break;
            }
        }
    }

    if (!multiline_or_unindent) {
        insert_text(indent_unit(), false);
        return;
    }

    // Collect unique lines touched by all cursors
    std::set<size_t> target_lines;
    for (const auto& c : cursors_) {
        const size_t l0 = buffer_.offset_to_line(c.start());
        size_t l1 = buffer_.offset_to_line(c.end());
        if (!c.empty() && l1 > l0 && c.end() == buffer_.line_to_offset(l1)) {
            --l1;
        }
        for (size_t l = l0; l <= l1; ++l) {
            target_lines.insert(l);
        }
    }
    if (target_lines.empty()) return;

    const size_t old_lines = buffer_.line_count();
    const size_t first_line = *target_lines.begin();
    const auto before = snapshot_cursors();
    const std::string unit = indent_unit();

    buffer_.begin_undo_group(before, false, now_ms());

    // Process lines from bottom to top and track per-cursor adjustments
    std::vector<std::pair<size_t, int64_t>> line_deltas; // (line_start_before, byte_delta)
    for (auto it = target_lines.rbegin(); it != target_lines.rend(); ++it) {
        const size_t line = *it;
        const size_t ls = buffer_.line_to_offset(line);
        if (!unindent) {
            buffer_.insert(ls, unit);
            line_deltas.push_back({ls, static_cast<int64_t>(unit.size())});
        } else {
            const std::string text = buffer_.get_line(line);
            size_t remove_n = 0;
            if (!text.empty() && text[0] == '\t') {
                remove_n = 1;
            } else {
                while (remove_n < text.size() && remove_n < static_cast<size_t>(tab_size_) &&
                       text[remove_n] == ' ') {
                    ++remove_n;
                }
            }
            if (remove_n > 0) {
                buffer_.erase(ls, remove_n);
                line_deltas.push_back({ls, -static_cast<int64_t>(remove_n)});
            }
        }
    }

    // Adjust cursors in ascending order of edits
    std::reverse(line_deltas.begin(), line_deltas.end());
    for (auto& c : cursors_) {
        int64_t a_shift = 0;
        int64_t h_shift = 0;
        for (const auto& [ls, d] : line_deltas) {
            if (c.anchor >= ls) a_shift += d;
            if (c.head >= ls) h_shift += d;
        }
        c.anchor = clamp_offset(static_cast<size_t>(std::max<int64_t>(0, static_cast<int64_t>(c.anchor) + a_shift)));
        c.head = clamp_offset(static_cast<size_t>(std::max<int64_t>(0, static_cast<int64_t>(c.head) + h_shift)));
        c.desired_col = static_cast<size_t>(-1);
    }

    normalize_cursors();
    buffer_.end_undo_group(snapshot_cursors());
    notify_buffer_edited(first_line, old_lines, buffer_.line_count());
}

void Document::backspace(bool whole_word) {
    const size_t old_lines = buffer_.line_count();
    const size_t first_line =
        buffer_.offset_to_line(cursors_.front().start() > 0 ? cursors_.front().start() - 1 : 0);
    const auto before = snapshot_cursors();

    const bool allow_coalesce =
        (!whole_word && cursors_.size() == 1 && cursors_[0].empty() && cursors_[0].head > 0 &&
         buffer_.char_at(cursors_[0].head - 1) != '\n');

    buffer_.begin_undo_group(before, allow_coalesce, now_ms());

    int64_t delta = 0;
    for (auto& c : cursors_) {
        const size_t s = static_cast<size_t>(static_cast<int64_t>(c.start()) + delta);
        const size_t e = static_cast<size_t>(static_cast<int64_t>(c.end()) + delta);
        size_t del_start = s;
        size_t del_end = e;

        if (del_start == del_end) {
            if (del_start == 0) continue;
            if (whole_word) {
                del_start = find_word_boundary_left(del_start);
            } else {
                const char prev = buffer_.char_at(del_start - 1);
                const char next = (del_start < buffer_.size()) ? buffer_.char_at(del_start) : '\0';
                // Delete matching empty pair () [] {} "" '' ``
                if (matching_close_char(prev) != '\0' && matching_close_char(prev) == next) {
                    del_start -= 1;
                    del_end += 1;
                } else if (prev == '\n' && del_start >= 2 && buffer_.char_at(del_start - 2) == '\r') {
                    del_start -= 2;
                } else {
                    const TextPosition pos = buffer_.offset_to_position(del_start);
                    if (pos.col > 0) {
                        const std::string line = buffer_.get_line(pos.line);
                        const size_t prev_col = utf8_prev_char(line, pos.col);
                        del_start = buffer_.line_to_offset(pos.line) + prev_col;
                    } else {
                        del_start -= 1;
                    }
                }
            }
        }

        const size_t len = del_end - del_start;
        if (len > 0) {
            buffer_.erase(del_start, len);
            c.anchor = c.head = del_start;
            c.desired_col = static_cast<size_t>(-1);
            delta -= static_cast<int64_t>(len);
        }
    }

    normalize_cursors();
    buffer_.end_undo_group(snapshot_cursors());
    notify_buffer_edited(first_line, old_lines, buffer_.line_count());
}

void Document::delete_forward(bool whole_word) {
    const size_t old_lines = buffer_.line_count();
    const size_t first_line = buffer_.offset_to_line(cursors_.front().start());
    const auto before = snapshot_cursors();

    buffer_.begin_undo_group(before, false, now_ms());

    int64_t delta = 0;
    for (auto& c : cursors_) {
        const size_t s = static_cast<size_t>(static_cast<int64_t>(c.start()) + delta);
        const size_t e = static_cast<size_t>(static_cast<int64_t>(c.end()) + delta);
        size_t del_start = s;
        size_t del_end = e;

        if (del_start == del_end) {
            if (del_end >= buffer_.size()) continue;
            if (whole_word) {
                del_end = find_word_boundary_right(del_end);
            } else {
                const char cur = buffer_.char_at(del_end);
                if (cur == '\r' && del_end + 1 < buffer_.size() &&
                    buffer_.char_at(del_end + 1) == '\n') {
                    del_end += 2;
                } else if (cur == '\n') {
                    del_end += 1;
                } else {
                    const TextPosition pos = buffer_.offset_to_position(del_end);
                    const std::string line = buffer_.get_line(pos.line);
                    const size_t next_col = utf8_next_char(line, pos.col);
                    del_end = buffer_.line_to_offset(pos.line) + next_col;
                }
            }
        }

        const size_t len = del_end - del_start;
        if (len > 0) {
            buffer_.erase(del_start, len);
            c.anchor = c.head = del_start;
            c.desired_col = static_cast<size_t>(-1);
            delta -= static_cast<int64_t>(len);
        }
    }

    normalize_cursors();
    buffer_.end_undo_group(snapshot_cursors());
    notify_buffer_edited(first_line, old_lines, buffer_.line_count());
}

void Document::duplicate_line() {
    const size_t old_lines = buffer_.line_count();
    const size_t first_line = buffer_.offset_to_line(cursors_.front().start());
    const auto before = snapshot_cursors();
    const std::string nl(buffer_.line_ending_str());

    buffer_.begin_undo_group(before, false, now_ms());

    int64_t delta = 0;
    for (auto& c : cursors_) {
        const size_t s = static_cast<size_t>(static_cast<int64_t>(c.start()) + delta);
        const size_t e = static_cast<size_t>(static_cast<int64_t>(c.end()) + delta);

        if (s != e) {
            const std::string sel = buffer_.substr(s, e - s);
            buffer_.insert(e, sel);
            c.anchor = e;
            c.head = e + sel.size();
            c.desired_col = static_cast<size_t>(-1);
            delta += static_cast<int64_t>(sel.size());
        } else {
            const size_t line = buffer_.offset_to_line(s);
            const size_t line_start = buffer_.line_to_offset(line);
            const size_t line_end = buffer_.line_end_offset(line, false);
            const size_t col = s - line_start;
            const std::string content = buffer_.get_line(line);
            const std::string ins = nl + content;
            buffer_.insert(line_end, ins);
            c.anchor = c.head = line_end + nl.size() + col;
            c.desired_col = static_cast<size_t>(-1);
            delta += static_cast<int64_t>(ins.size());
        }
    }

    normalize_cursors();
    buffer_.end_undo_group(snapshot_cursors());
    notify_buffer_edited(first_line, old_lines, buffer_.line_count());
}

void Document::delete_line() {
    std::set<size_t> lines;
    for (const auto& c : cursors_) {
        const size_t l0 = buffer_.offset_to_line(c.start());
        const size_t l1 = buffer_.offset_to_line(c.end());
        for (size_t l = l0; l <= l1; ++l) lines.insert(l);
    }
    if (lines.empty()) return;

    const size_t old_lines = buffer_.line_count();
    const size_t first_line = *lines.begin();
    const auto before = snapshot_cursors();

    buffer_.begin_undo_group(before, false, now_ms());

    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
        const size_t line = *it;
        const size_t start = buffer_.line_to_offset(line);
        const size_t end = buffer_.line_end_offset(line, true);
        if (end > start) {
            buffer_.erase(start, end - start);
        } else if (line > 0) {
            // Empty last line: remove preceding newline
            const size_t prev_end = buffer_.line_end_offset(line - 1, false);
            buffer_.erase(prev_end, start - prev_end);
        }
    }

    const size_t target_line = std::min(first_line, buffer_.line_count() - 1);
    cursors_.assign(1, Selection{buffer_.line_to_offset(target_line),
                                 buffer_.line_to_offset(target_line)});
    primary_index_ = 0;

    buffer_.end_undo_group(snapshot_cursors());
    notify_buffer_edited(first_line > 0 ? first_line - 1 : 0, old_lines, buffer_.line_count());
}

void Document::move_lines_up() {
    const Selection& p = primary_cursor();
    const size_t l0 = buffer_.offset_to_line(p.start());
    size_t l1 = buffer_.offset_to_line(p.end());
    if (!p.empty() && l1 > l0 && p.end() == buffer_.line_to_offset(l1)) --l1;
    if (l0 == 0) return;

    const size_t old_lines = buffer_.line_count();
    const auto before = snapshot_cursors();
    const std::string nl(buffer_.line_ending_str());

    const size_t above_line = l0 - 1;
    const size_t region_start = buffer_.line_to_offset(above_line);
    const size_t region_end = buffer_.line_end_offset(l1, false);

    const std::string above_text = buffer_.get_line(above_line);
    std::string block_text;
    for (size_t l = l0; l <= l1; ++l) {
        if (l > l0) block_text += nl;
        block_text += buffer_.get_line(l);
    }

    const std::string replacement = block_text + nl + above_text;
    const size_t shift_back = above_text.size() + nl.size();

    buffer_.begin_undo_group(before, false, now_ms());
    buffer_.replace(region_start, region_end - region_start, replacement);

    const size_t new_anchor = (p.anchor >= shift_back) ? (p.anchor - shift_back) : region_start;
    const size_t new_head = (p.head >= shift_back) ? (p.head - shift_back) : region_start;
    cursors_.assign(1, Selection{clamp_offset(new_anchor), clamp_offset(new_head)});
    primary_index_ = 0;

    buffer_.end_undo_group(snapshot_cursors());
    notify_buffer_edited(above_line, old_lines, buffer_.line_count());
}

void Document::move_lines_down() {
    const Selection& p = primary_cursor();
    const size_t l0 = buffer_.offset_to_line(p.start());
    size_t l1 = buffer_.offset_to_line(p.end());
    if (!p.empty() && l1 > l0 && p.end() == buffer_.line_to_offset(l1)) --l1;
    if (l1 + 1 >= buffer_.line_count()) return;

    const size_t old_lines = buffer_.line_count();
    const auto before = snapshot_cursors();
    const std::string nl(buffer_.line_ending_str());

    const size_t below_line = l1 + 1;
    const size_t region_start = buffer_.line_to_offset(l0);
    const size_t region_end = buffer_.line_end_offset(below_line, false);

    const std::string below_text = buffer_.get_line(below_line);
    std::string block_text;
    for (size_t l = l0; l <= l1; ++l) {
        if (l > l0) block_text += nl;
        block_text += buffer_.get_line(l);
    }

    const std::string replacement = below_text + nl + block_text;
    const size_t shift_fwd = below_text.size() + nl.size();

    buffer_.begin_undo_group(before, false, now_ms());
    buffer_.replace(region_start, region_end - region_start, replacement);

    cursors_.assign(1, Selection{clamp_offset(p.anchor + shift_fwd),
                                 clamp_offset(p.head + shift_fwd)});
    primary_index_ = 0;

    buffer_.end_undo_group(snapshot_cursors());
    notify_buffer_edited(l0, old_lines, buffer_.line_count());
}

void Document::toggle_line_comment() {
    std::string_view prefix = language_line_comment(language_);
    if (prefix.empty()) prefix = "//";

    const bool is_block_wrap = (prefix == "<!--" || prefix == "/*" || prefix == "(*");
    const std::string_view suffix =
        (prefix == "<!--") ? " -->" : (prefix == "/*" ? " */" : (prefix == "(*" ? " *)" : ""));

    std::set<size_t> lines;
    for (const auto& c : cursors_) {
        const size_t l0 = buffer_.offset_to_line(c.start());
        size_t l1 = buffer_.offset_to_line(c.end());
        if (!c.empty() && l1 > l0 && c.end() == buffer_.line_to_offset(l1)) --l1;
        for (size_t l = l0; l <= l1; ++l) lines.insert(l);
    }
    if (lines.empty()) return;

    // Determine whether all non-empty target lines are already commented
    bool all_commented = true;
    size_t min_indent = std::string::npos;
    for (size_t l : lines) {
        const std::string text = buffer_.get_line(l);
        size_t ws = 0;
        while (ws < text.size() && (text[ws] == ' ' || text[ws] == '\t')) ++ws;
        if (ws == text.size()) continue;
        min_indent = std::min(min_indent, ws);
        if (std::string_view(text).substr(ws, prefix.size()) != prefix) {
            all_commented = false;
        }
    }
    if (min_indent == std::string::npos) min_indent = 0;

    const size_t old_lines = buffer_.line_count();
    const size_t first_line = *lines.begin();
    const auto before = snapshot_cursors();
    buffer_.begin_undo_group(before, false, now_ms());

    std::vector<std::pair<size_t, int64_t>> edits;
    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
        const size_t l = *it;
        const size_t ls = buffer_.line_to_offset(l);
        const std::string text = buffer_.get_line(l);
        size_t ws = 0;
        while (ws < text.size() && (text[ws] == ' ' || text[ws] == '\t')) ++ws;

        if (all_commented) {
            if (ws < text.size() && std::string_view(text).substr(ws, prefix.size()) == prefix) {
                size_t rm = prefix.size();
                if (ws + rm < text.size() && text[ws + rm] == ' ') ++rm;
                if (is_block_wrap && !suffix.empty() && text.size() >= ws + rm + suffix.size() &&
                    std::string_view(text).substr(text.size() - suffix.size()) == suffix) {
                    buffer_.erase(ls + text.size() - suffix.size(), suffix.size());
                }
                buffer_.erase(ls + ws, rm);
                edits.push_back({ls + ws, -static_cast<int64_t>(rm)});
            }
        } else {
            const size_t ins_col = std::min(min_indent, text.size());
            if (is_block_wrap && !suffix.empty()) {
                buffer_.insert(ls + text.size(), suffix);
            }
            const std::string ins = std::string(prefix) + " ";
            buffer_.insert(ls + ins_col, ins);
            edits.push_back({ls + ins_col, static_cast<int64_t>(ins.size())});
        }
    }

    std::reverse(edits.begin(), edits.end());
    for (auto& c : cursors_) {
        int64_t as = 0, hs = 0;
        for (const auto& [off, d] : edits) {
            if (c.anchor >= off) as += d;
            if (c.head >= off) hs += d;
        }
        c.anchor = clamp_offset(static_cast<size_t>(std::max<int64_t>(0, static_cast<int64_t>(c.anchor) + as)));
        c.head = clamp_offset(static_cast<size_t>(std::max<int64_t>(0, static_cast<int64_t>(c.head) + hs)));
    }

    normalize_cursors();
    buffer_.end_undo_group(snapshot_cursors());
    notify_buffer_edited(first_line, old_lines, buffer_.line_count());
}

// ---------------------------------------------------------------------------
// Clipboard helpers
// ---------------------------------------------------------------------------

std::string Document::selected_text() const {
    std::string out;
    for (size_t i = 0; i < cursors_.size(); ++i) {
        if (i > 0) out.push_back('\n');
        const auto& c = cursors_[i];
        if (!c.empty()) {
            out.append(buffer_.substr(c.start(), c.length()));
        }
    }
    return out;
}

std::string Document::copy_text() const {
    if (has_selection()) return selected_text();
    // Sublime style: copy full current line(s) when nothing is selected
    std::string out;
    std::set<size_t> seen;
    for (const auto& c : cursors_) {
        const size_t line = buffer_.offset_to_line(c.head);
        if (seen.insert(line).second) {
            out.append(buffer_.get_line(line));
            out.append(buffer_.line_ending_str());
        }
    }
    return out;
}

std::string Document::cut_text() {
    if (has_selection()) {
        std::string text = selected_text();
        backspace(false);
        return text;
    }
    std::string text = copy_text();
    delete_line();
    return text;
}

void Document::paste_text(std::string_view text) {
    if (text.empty()) return;

    // Normalize line endings in pasted text to match document's line ending
    std::string normalized;
    normalized.reserve(text.size() + 16);
    const std::string_view target_nl = buffer_.line_ending_str();
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') {
            normalized.append(target_nl);
            ++i;
        } else if (text[i] == '\n' || text[i] == '\r') {
            normalized.append(target_nl);
        } else {
            normalized.push_back(text[i]);
        }
    }

    // Sublime-style multi-cursor line distribution when line count matches cursor count
    if (cursors_.size() > 1) {
        std::vector<std::string_view> parts;
        size_t start = 0;
        while (start <= normalized.size()) {
            const size_t nl_pos = normalized.find(target_nl, start);
            if (nl_pos == std::string::npos) {
                parts.push_back(std::string_view(normalized).substr(start));
                break;
            }
            parts.push_back(std::string_view(normalized).substr(start, nl_pos - start));
            start = nl_pos + target_nl.size();
        }
        if (parts.size() == cursors_.size()) {
            const size_t old_lines = buffer_.line_count();
            const size_t first_line = buffer_.offset_to_line(cursors_.front().start());
            buffer_.begin_undo_group(snapshot_cursors(), false, now_ms());
            int64_t delta = 0;
            for (size_t i = 0; i < cursors_.size(); ++i) {
                auto& c = cursors_[i];
                const size_t s = static_cast<size_t>(static_cast<int64_t>(c.start()) + delta);
                const size_t e = static_cast<size_t>(static_cast<int64_t>(c.end()) + delta);
                buffer_.replace(s, e - s, parts[i]);
                c.anchor = c.head = s + parts[i].size();
                c.desired_col = static_cast<size_t>(-1);
                delta += static_cast<int64_t>(parts[i].size()) - static_cast<int64_t>(e - s);
            }
            normalize_cursors();
            buffer_.end_undo_group(snapshot_cursors());
            notify_buffer_edited(first_line, old_lines, buffer_.line_count());
            return;
        }
    }

    insert_text(normalized, false);
}

// ---------------------------------------------------------------------------
// Undo / Redo
// ---------------------------------------------------------------------------

bool Document::undo() {
    std::vector<CursorState> restored;
    if (!buffer_.undo(&restored)) return false;
    restore_cursors(restored);
    highlighter_.invalidate_all();
    return true;
}

bool Document::redo() {
    std::vector<CursorState> restored;
    if (!buffer_.redo(&restored)) return false;
    restore_cursors(restored);
    highlighter_.invalidate_all();
    return true;
}

// ---------------------------------------------------------------------------
// Matching bracket finder
// ---------------------------------------------------------------------------

BracketMatch Document::find_matching_bracket() const {
    return find_matching_bracket_at(primary_cursor().head);
}

BracketMatch Document::find_matching_bracket_at(size_t offset) const {
    BracketMatch result;
    if (buffer_.empty()) return result;

    size_t pos = offset;
    char ch = (pos < buffer_.size()) ? buffer_.char_at(pos) : '\0';
    if (!is_open_bracket(ch) && !is_close_bracket(ch)) {
        if (pos == 0) return result;
        --pos;
        ch = buffer_.char_at(pos);
        if (!is_open_bracket(ch) && !is_close_bracket(ch)) {
            return result;
        }
    }

    constexpr size_t kMaxScan = 262144; // 256 KB bounded scan window
    const char target = bracket_pair(ch);

    if (is_open_bracket(ch)) {
        const size_t scan_end = std::min(buffer_.size(), pos + kMaxScan);
        const std::string window = buffer_.substr(pos, scan_end - pos);
        int depth = 0;
        for (size_t i = 0; i < window.size(); ++i) {
            if (window[i] == ch) {
                ++depth;
            } else if (window[i] == target) {
                --depth;
                if (depth == 0) {
                    result.found = true;
                    result.open_offset = pos;
                    result.close_offset = pos + i;
                    result.open_pos = buffer_.offset_to_position(result.open_offset);
                    result.close_pos = buffer_.offset_to_position(result.close_offset);
                    return result;
                }
            }
        }
    } else {
        const size_t scan_start = (pos > kMaxScan) ? (pos - kMaxScan) : 0;
        const std::string window = buffer_.substr(scan_start, pos - scan_start + 1);
        int depth = 0;
        for (size_t i = window.size(); i-- > 0;) {
            if (window[i] == ch) {
                ++depth;
            } else if (window[i] == target) {
                --depth;
                if (depth == 0) {
                    result.found = true;
                    result.open_offset = scan_start + i;
                    result.close_offset = pos;
                    result.open_pos = buffer_.offset_to_position(result.open_offset);
                    result.close_pos = buffer_.offset_to_position(result.close_offset);
                    return result;
                }
            }
        }
    }

    return result;
}

} // namespace lotion
