#include "tui_app.hpp"

#include "lotion/piece_table.hpp"
#include "lotion/syntax.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <system_error>

namespace lotion::tui {

namespace fs = std::filesystem;

namespace {

fs::path u8_path(const std::string& s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

std::string path_u8(const fs::path& p) {
    const std::u8string u = p.u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

std::string generic_u8(const fs::path& p) {
    const std::u8string u = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

uint32_t rgb(Color c) {
    return (static_cast<uint32_t>(c.r) << 16) | (static_cast<uint32_t>(c.g) << 8) | c.b;
}

// Flattens a translucent theme color onto `base` (terminals have no alpha).
uint32_t over(Color c, uint32_t base) {
    if (c.a == 255) return rgb(c);
    const float t = static_cast<float>(c.a) / 255.0f;
    auto ch = [&](int shift, uint8_t v) {
        const float b = static_cast<float>((base >> shift) & 0xFF);
        return static_cast<uint32_t>(b + (static_cast<float>(v) - b) * t + 0.5f) << shift;
    };
    return ch(16, c.r) | ch(8, c.g) | ch(0, c.b);
}

bool is_ignored_dir(std::string_view name) {
    return name == ".git" || name == "build" || name == "out" || name == "node_modules" || name == ".vs" ||
           name == ".cache" || name == "__pycache__" || name == "target" || name == ".hg" || name == ".svn";
}

std::string expand_home(const std::string& p) {
    if (p.size() >= 1 && p[0] == '~' && (p.size() == 1 || p[1] == '/' || p[1] == '\\')) {
        const char* home = std::getenv("HOME");
#if defined(_WIN32)
        if (!home) home = std::getenv("USERPROFILE");
#endif
        if (home) return std::string(home) + p.substr(1);
    }
    return p;
}

int digits(size_t n) {
    int d = 1;
    while (n >= 10) {
        n /= 10;
        ++d;
    }
    return d;
}

std::string trim(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    return s.substr(i);
}

size_t word_left(const std::string& s, size_t pos) {
    while (pos > 0 && std::isspace(static_cast<unsigned char>(s[pos - 1]))) --pos;
    while (pos > 0 && !std::isspace(static_cast<unsigned char>(s[pos - 1]))) pos = utf8_prev_char(s, pos);
    return pos;
}

size_t word_right(const std::string& s, size_t pos) {
    while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos]))) ++pos;
    while (pos < s.size() && !std::isspace(static_cast<unsigned char>(s[pos]))) pos = utf8_next_char(s, pos);
    return pos;
}

std::string first_line(const std::string& s) {
    const size_t nl = s.find_first_of("\r\n");
    return nl == std::string::npos ? s : s.substr(0, nl);
}

std::string_view theme_short(ThemeVariant v) {
    switch (v) {
        case ThemeVariant::TokyoNightStorm: return "Storm";
        case ThemeVariant::TokyoNightMoon: return "Moon";
        default: return "Night";
    }
}

constexpr const char* kHelpLines[] = {
    "LOTION TERMINAL MODE",
    "",
    "Files",
    "  Ctrl+S          Save               Alt+S           Save as",
    "  Ctrl+O          Open (fuzzy)       Ctrl+N          New buffer",
    "  Ctrl+W          Close buffer       Ctrl+Q          Quit",
    "  Alt+Left/Right  Previous/next buffer (also Ctrl+PgUp/PgDn, Alt+1..9)",
    "",
    "Editing",
    "  Ctrl+Z / Ctrl+Y Undo / redo        Ctrl+C/X/V      Copy / cut / paste",
    "  Ctrl+A          Select all         Ctrl+L          Select line (repeat to extend)",
    "  Ctrl+D          Select next occurrence (adds a cursor)",
    "  Alt+Shift+Up/Dn Add cursor above / below",
    "  Ctrl+K          Delete line        Alt+D           Duplicate line",
    "  Alt+Up/Down     Move line(s)       Ctrl+/          Toggle comment",
    "  Tab / Shift+Tab Indent / unindent  Ctrl+B          Jump to matching bracket",
    "  Shift+arrows    Select             Ctrl+Left/Right Move by word",
    "  Ctrl+Up/Down    Scroll view        Esc             Single cursor, clear highlights",
    "",
    "Search",
    "  Ctrl+F          Find (incremental) Ctrl+H / Ctrl+R Replace",
    "  Enter / Down    Next match         Shift+Enter, Up Previous match",
    "  F3 / Shift+F3   Next / previous match from the editor",
    "  Alt+C Alt+W Alt+R   Toggle case / whole word / regex   Alt+A  Replace all",
    "  Ctrl+G          Go to line[:column]",
    "",
    "Other",
    "  Ctrl+P          Command palette (language, theme, encoding, line endings...)",
    "  F1              This help",
    "",
    "Mouse",
    "  Click to place the caret, drag to select, double-click for a word,",
    "  triple-click for a line, Shift+click to extend, Alt+click or Ctrl+click",
    "  to add a cursor. Click or drag line numbers to select whole lines.",
    "  Wheel scrolls (Shift+wheel: sideways). Click tabs to switch, x or",
    "  middle-click to close, + for a new buffer. Drag the scrollbar.",
    "  Click status bar items (Ln/Col, indent, line endings, encoding,",
    "  language, theme) and the key hints at the bottom.",
    "",
    "Press Esc or click to close.",
};

} // namespace

// ===========================================================================
// Construction & main loop
// ===========================================================================

TuiApp::TuiApp(Terminal& term, TuiOptions options) : term_(term), options_(std::move(options)) {
    theme_variant_ = options_.theme;
    if (options_.working_dir.empty()) {
        std::error_code ec;
        options_.working_dir = path_u8(fs::current_path(ec));
    }
    register_commands();
}

void TuiApp::init(int width, int height) {
    width_ = width;
    height_ = height;
    screen_.resize(width, height);
    for (const std::string& f : options_.files) {
        open_path(f, false);
    }
    if (buffers_.empty()) new_buffer();
    if (buffers_.size() > 1) switch_to(0);
    if (options_.goto_line > 0) {
        active().doc.goto_line(options_.goto_line);
    }
    layout();
    ensure_caret_visible();
    if (message_.empty()) {
        set_message("Welcome to Lotion. Ctrl+P for commands, F1 for help.");
    }
}

int TuiApp::run() {
    if (!term_.start()) return 2;
    const TermSize sz = term_.size();
    init(sz.width, sz.height);
    std::vector<Event> events;
    while (!quit_) {
        draw();
        term_.write(screen_.flush(term_.truecolor(), needs_full_redraw_));
        needs_full_redraw_ = false;
        events.clear();
        term_.poll_events(wants_tick_ms(), events);
        if (events.empty()) {
            tick();
            continue;
        }
        for (const Event& e : events) {
            handle_event(e);
            if (quit_) break;
        }
    }
    term_.stop();
    return 0;
}

int TuiApp::wants_tick_ms() const {
    if (drag_ == Drag::Text && (last_mouse_y_ < edit_top_ || last_mouse_y_ >= edit_top_ + edit_h_)) return 50;
    if (!message_.empty()) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                              message_until_ - std::chrono::steady_clock::now())
                              .count();
        return static_cast<int>(std::clamp<long long>(left, 0, 60000));
    }
    return -1;
}

void TuiApp::tick() {
    if (drag_ == Drag::Text && (last_mouse_y_ < edit_top_ || last_mouse_y_ >= edit_top_ + edit_h_)) {
        drag_to(last_mouse_x_, last_mouse_y_);
    }
    if (!message_.empty() && std::chrono::steady_clock::now() >= message_until_) {
        message_.clear();
    }
}

bool TuiApp::overlay_open() const noexcept {
    return prompt_ != PromptKind::None || list_ != ListKind::None || confirm_ != ConfirmKind::None || help_open_;
}

void TuiApp::set_message(std::string msg, bool error) {
    message_ = std::move(msg);
    message_error_ = error;
    message_until_ = std::chrono::steady_clock::now() + std::chrono::seconds(error ? 6 : 4);
}

void TuiApp::handle_event(const Event& ev) {
    layout();
    switch (ev.type) {
        case Event::Type::Key: handle_key(ev.key); break;
        case Event::Type::Mouse: handle_mouse(ev.mouse); break;
        case Event::Type::Paste: handle_paste(ev.paste); break;
        case Event::Type::Resize:
            width_ = std::max(1, ev.width);
            height_ = std::max(1, ev.height);
            screen_.resize(width_, height_);
            needs_full_redraw_ = true;
            layout();
            ensure_caret_visible();
            break;
        default: break;
    }
}

// ===========================================================================
// Buffers & files
// ===========================================================================

void TuiApp::new_buffer() {
    auto b = std::make_unique<Buffer>();
    b->doc.set_text("", "untitled-" + std::to_string(++untitled_counter_), LanguageId::PlainText);
    buffers_.push_back(std::move(b));
    active_ = buffers_.size() - 1;
}

bool TuiApp::open_path(const std::string& raw_path, bool report) {
    const std::string path = expand_home(trim(raw_path));
    if (path.empty()) return false;
    std::error_code ec;
    const fs::path p = u8_path(path);

    for (size_t i = 0; i < buffers_.size(); ++i) {
        const Document& d = buffers_[i]->doc;
        const std::string& existing = d.file_path().empty() ? buffers_[i]->pending_path : d.file_path();
        if (!existing.empty() && fs::equivalent(u8_path(existing), p, ec)) {
            switch_to(i);
            return true;
        }
        if (!existing.empty() && existing == path) {
            switch_to(i);
            return true;
        }
    }

    if (fs::is_directory(p, ec)) {
        options_.working_dir = path;
        files_collected_ = false;
        if (report) open_list(ListKind::Files);
        else set_message(path + " is a folder: Ctrl+O lists its files");
        return false;
    }

    auto b = std::make_unique<Buffer>();
    if (fs::exists(p, ec)) {
        std::string err;
        const auto enc = report ? std::nullopt : options_.encoding;
        if (!b->doc.load_from_file(path, &err, enc)) {
            set_message("Cannot open " + path + ": " + err, true);
            return false;
        }
        std::string msg = "Opened " + b->doc.display_name() + " (" + std::to_string(b->doc.line_count()) + " lines";
        if (b->doc.encoding_id() != TextEncoding::UTF8) msg += ", " + std::string(b->doc.encoding());
        msg += ")";
        set_message(msg);
    } else {
        const std::string name = path_u8(p.filename());
        b->doc.set_text("", name.empty() ? path : name, detect_language(path));
        b->pending_path = path;
        set_message("New file: " + path + " (created when you save)");
    }

    // Replace a lone untouched scratch buffer, like most editors do.
    if (buffers_.size() == 1 && buffers_[0]->doc.file_path().empty() && buffers_[0]->pending_path.empty() &&
        !buffers_[0]->doc.is_dirty() && buffers_[0]->doc.size() == 0) {
        buffers_[0] = std::move(b);
        active_ = 0;
    } else {
        buffers_.push_back(std::move(b));
        active_ = buffers_.size() - 1;
    }
    return true;
}

std::string TuiApp::buffer_title(const Buffer& b) const {
    return b.doc.display_name();
}

bool TuiApp::save_buffer(size_t index, const std::string& path_override) {
    Buffer& b = *buffers_[index];
    std::string target = path_override;
    if (target.empty()) target = b.doc.file_path();
    if (target.empty()) target = b.pending_path;
    if (target.empty()) return false;
    target = expand_home(target);
    std::string err;
    if (!b.doc.save_to_file(target, &err)) {
        set_message("Save failed: " + err, true);
        return false;
    }
    b.pending_path.clear();
    set_message("Saved " + b.doc.display_name() + " (" + std::to_string(b.doc.line_count()) + " lines, " +
                std::string(b.doc.encoding()) + ")");
    return true;
}

void TuiApp::request_save(bool save_as) {
    Buffer& b = active();
    const bool has_target = !b.doc.file_path().empty() || !b.pending_path.empty();
    if (!save_as && has_target) {
        save_buffer(active_);
        return;
    }
    open_prompt(PromptKind::SaveAs);
}

void TuiApp::request_close(size_t index) {
    if (index >= buffers_.size()) return;
    if (buffers_[index]->doc.is_dirty()) {
        switch_to(index);
        open_confirm(ConfirmKind::CloseBuffer, index);
        return;
    }
    close_buffer_now(index);
}

void TuiApp::close_buffer_now(size_t index) {
    if (index >= buffers_.size()) return;
    buffers_.erase(buffers_.begin() + static_cast<std::ptrdiff_t>(index));
    if (buffers_.empty()) {
        new_buffer();
        return;
    }
    if (active_ > index || active_ >= buffers_.size()) {
        active_ = active_ > 0 ? active_ - 1 : 0;
    }
}

void TuiApp::request_quit() {
    quitting_ = true;
    continue_quit();
}

void TuiApp::continue_quit() {
    if (!quitting_) return;
    for (size_t i = 0; i < buffers_.size(); ++i) {
        if (buffers_[i]->doc.is_dirty()) {
            switch_to(i);
            open_confirm(ConfirmKind::Quit, i);
            return;
        }
    }
    quit_ = true;
}

void TuiApp::switch_to(size_t index) {
    if (index >= buffers_.size()) return;
    active_ = index;
    layout();
    ensure_caret_visible();
}

// ===========================================================================
// Confirm
// ===========================================================================

void TuiApp::open_confirm(ConfirmKind kind, size_t buffer_index) {
    close_prompt();
    close_list();
    confirm_ = kind;
    confirm_buffer_ = buffer_index;
}

void TuiApp::confirm_answer(char answer) {
    const ConfirmKind kind = confirm_;
    const size_t idx = confirm_buffer_;
    confirm_ = ConfirmKind::None;
    if (idx >= buffers_.size()) return;

    if (answer == 'c') {
        quitting_ = false;
        set_message("Cancelled");
        return;
    }
    if (answer == 'n') {
        close_buffer_now(idx);
        if (kind == ConfirmKind::Quit) continue_quit();
        return;
    }
    // 'y': save first
    Buffer& b = *buffers_[idx];
    const bool has_target = !b.doc.file_path().empty() || !b.pending_path.empty();
    if (!has_target) {
        switch_to(idx);
        close_after_save_as_ = (kind == ConfirmKind::CloseBuffer);
        open_prompt(PromptKind::SaveAs);
        return;
    }
    if (!save_buffer(idx)) {
        quitting_ = false;
        return;
    }
    if (kind == ConfirmKind::CloseBuffer) close_buffer_now(idx);
    else continue_quit();
}

// ===========================================================================
// Keyboard
// ===========================================================================

void TuiApp::handle_key(const KeyEvent& k) {
    if (help_open_) {
        switch (k.key) {
            case Key::Up: help_scroll_ = std::max(0, help_scroll_ - 1); break;
            case Key::Down: ++help_scroll_; break;
            case Key::PageUp: help_scroll_ = std::max(0, help_scroll_ - 10); break;
            case Key::PageDown: help_scroll_ += 10; break;
            default: help_open_ = false; break;
        }
        return;
    }
    if (confirm_ != ConfirmKind::None) {
        if (k.key == Key::Escape) {
            confirm_answer('c');
        } else if (k.key == Key::Char) {
            const char32_t c = k.ch;
            if (k.mods.ctrl && (c == U'c' || c == U'q')) confirm_answer('c');
            else if (c == U'y' || c == U'Y' || c == U's' || c == U'S') confirm_answer('y');
            else if (c == U'n' || c == U'N' || c == U'd' || c == U'D') confirm_answer('n');
            else if (c == U'c' || c == U'C') confirm_answer('c');
        }
        return;
    }
    if (list_ != ListKind::None) {
        handle_list_key(k);
        return;
    }
    if (prompt_ != PromptKind::None) {
        handle_prompt_key(k);
        return;
    }
    handle_editor_key(k);
}

void TuiApp::after_edit() {
    layout();
    ensure_caret_visible();
}

void TuiApp::after_move() {
    ensure_caret_visible();
}

void TuiApp::handle_editor_key(const KeyEvent& k) {
    Buffer& b = active();
    Document& d = b.doc;
    const Mods m = k.mods;

    if (k.key == Key::Char) {
        if (m.ctrl && !m.alt) {
            switch (k.ch) {
                case U's': request_save(false); return;
                case U'q': request_quit(); return;
                case U'o': open_list(ListKind::Files); return;
                case U'n': new_buffer(); after_move(); return;
                case U'w': request_close(active_); return;
                case U'f': open_prompt(PromptKind::Find); return;
                case U'h':
                case U'r': open_prompt(PromptKind::Replace); return;
                case U'g': open_prompt(PromptKind::GotoLine); return;
                case U'p': open_list(ListKind::Commands); return;
                case U'z':
                    if (!d.undo()) set_message("Nothing to undo");
                    after_edit();
                    return;
                case U'y':
                    if (!d.redo()) set_message("Nothing to redo");
                    after_edit();
                    return;
                case U'c': copy(); return;
                case U'x': cut(); return;
                case U'v': paste(); return;
                case U'a': d.select_all(); return;
                case U'l': select_line(); after_move(); return;
                case U'd':
                    if (!d.select_next_occurrence()) set_message("No more occurrences");
                    after_move();
                    return;
                case U'k': d.delete_line(); after_edit(); return;
                case U'/':
                case U'_':
                case U'7': // some terminals send Ctrl+7 for Ctrl+/
                    d.toggle_line_comment();
                    after_edit();
                    return;
                case U'b': jump_to_bracket(); return;
                default: return;
            }
        }
        if (m.alt && !m.ctrl) {
            switch (k.ch) {
                case U's': request_save(true); return;
                case U'd': d.duplicate_line(); after_edit(); return;
                case U'b': d.move_word_left(false); after_move(); return;  // macOS Option+Left
                case U'f': d.move_word_right(false); after_move(); return; // macOS Option+Right
                case U'c': search_options_.case_sensitive = !search_options_.case_sensitive; break;
                case U'w': search_options_.whole_word = !search_options_.whole_word; break;
                case U'r': search_options_.use_regex = !search_options_.use_regex; break;
                case U'n': find_step(false); return;
                case U'p': find_step(true); return;
                default:
                    if (k.ch >= U'1' && k.ch <= U'9') switch_to(static_cast<size_t>(k.ch - U'1'));
                    return;
            }
            set_message(std::string("Search: ") + (search_options_.case_sensitive ? "case-sensitive" : "ignore case") +
                        ", " + (search_options_.whole_word ? "whole word" : "substring") + ", " +
                        (search_options_.use_regex ? "regex" : "literal"));
            refresh_matches(b, true);
            return;
        }
        if (k.ch >= 0x20 && k.ch != 0x7F) {
            std::string s;
            append_utf8(s, k.ch);
            d.insert_text(s, true);
            after_edit();
        }
        return;
    }

    const bool sh = m.shift;
    switch (k.key) {
        case Key::Enter: d.insert_newline(true); after_edit(); return;
        case Key::Tab: d.insert_tab(sh); after_edit(); return;
        case Key::Backspace: d.backspace(m.ctrl || m.alt); after_edit(); return;
        case Key::Delete: d.delete_forward(m.ctrl); after_edit(); return;
        case Key::Left:
            if (m.alt && !sh) switch_to(active_ == 0 ? buffers_.size() - 1 : active_ - 1);
            else if (m.ctrl || m.alt) d.move_word_left(sh), after_move();
            else d.move_left(sh), after_move();
            return;
        case Key::Right:
            if (m.alt && !sh) switch_to((active_ + 1) % buffers_.size());
            else if (m.ctrl || m.alt) d.move_word_right(sh), after_move();
            else d.move_right(sh), after_move();
            return;
        case Key::Up:
            if (m.alt && sh) d.add_cursor_above(), after_move();
            else if (m.alt) d.move_lines_up(), after_edit();
            else if (m.ctrl) scroll_by(-1);
            else d.move_up(sh), after_move();
            return;
        case Key::Down:
            if (m.alt && sh) d.add_cursor_below(), after_move();
            else if (m.alt) d.move_lines_down(), after_edit();
            else if (m.ctrl) scroll_by(1);
            else d.move_down(sh), after_move();
            return;
        case Key::Home:
            if (m.ctrl) d.move_doc_start(sh);
            else d.move_line_start(sh, true);
            after_move();
            return;
        case Key::End:
            if (m.ctrl) d.move_doc_end(sh);
            else d.move_line_end(sh);
            after_move();
            return;
        case Key::PageUp:
            if (m.ctrl || m.alt) {
                switch_to(active_ == 0 ? buffers_.size() - 1 : active_ - 1);
                return;
            }
            d.move_page_up(static_cast<size_t>(std::max(1, edit_h_ - 1)), sh);
            scroll_by(-(edit_h_ - 1));
            after_move();
            return;
        case Key::PageDown:
            if (m.ctrl || m.alt) {
                switch_to((active_ + 1) % buffers_.size());
                return;
            }
            d.move_page_down(static_cast<size_t>(std::max(1, edit_h_ - 1)), sh);
            scroll_by(edit_h_ - 1);
            after_move();
            return;
        case Key::Escape:
            if (d.cursors().size() > 1) d.clear_secondary_cursors();
            else if (d.has_selection()) d.set_cursor(d.primary_cursor().head);
            search_highlight_ = false;
            refresh_matches(b, true);
            return;
        case Key::F1: help_open_ = true; help_scroll_ = 0; return;
        case Key::F3: find_step(sh); return;
        default: return;
    }
}

void TuiApp::handle_paste(const std::string& text) {
    if (confirm_ != ConfirmKind::None || help_open_) return;
    if (list_ != ListKind::None) {
        const std::string line = first_line(text);
        list_query_.text.insert(list_query_.cursor, line);
        list_query_.cursor += line.size();
        rebuild_list();
        return;
    }
    if (prompt_ != PromptKind::None) {
        TextField& f = (prompt_ == PromptKind::Find || prompt_ == PromptKind::Replace)
                           ? (replace_focus_ ? replace_field_ : find_field_)
                           : input_field_;
        const std::string line = first_line(text);
        f.text.insert(f.cursor, line);
        f.cursor += line.size();
        if ((prompt_ == PromptKind::Find || prompt_ == PromptKind::Replace) && !replace_focus_) find_incremental();
        return;
    }
    active().doc.paste_text(text);
    after_edit();
}

void TuiApp::copy() {
    Document& d = active().doc;
    const std::string text = d.copy_text();
    if (text.empty()) return;
    clipboard_ = text;
    term_.set_clipboard(text);
    set_message(d.has_selection() ? "Copied selection" : "Copied line");
}

void TuiApp::cut() {
    Document& d = active().doc;
    const bool had_selection = d.has_selection();
    const std::string text = d.cut_text();
    if (text.empty()) return;
    clipboard_ = text;
    term_.set_clipboard(text);
    set_message(had_selection ? "Cut selection" : "Cut line");
    after_edit();
}

void TuiApp::paste() {
    std::string text = clipboard_;
    if (auto sys = term_.get_clipboard(); sys && !sys->empty()) text = *sys;
    if (text.empty()) {
        set_message("Clipboard is empty. Your terminal's own paste (e.g. Ctrl+Shift+V) also works.");
        return;
    }
    active().doc.paste_text(text);
    after_edit();
}

void TuiApp::select_line() {
    Document& d = active().doc;
    const PieceTable& buf = d.buffer();
    const Selection p = d.primary_cursor();
    const bool whole_lines = !p.empty() && buf.offset_to_position(p.start()).col == 0 &&
                             buf.offset_to_position(p.end()).col == 0;
    if (whole_lines) {
        const size_t end_line = buf.offset_to_line(p.end());
        d.set_selection(p.start(), buf.line_end_offset(end_line, true));
    } else {
        d.select_line_at(p.head);
    }
}

void TuiApp::jump_to_bracket() {
    Document& d = active().doc;
    const BracketMatch bm = d.find_matching_bracket();
    if (!bm.found) {
        set_message("No matching bracket here");
        return;
    }
    const size_t head = d.primary_cursor().head;
    d.set_cursor((head == bm.open_offset || head == bm.open_offset + 1) ? bm.close_offset : bm.open_offset);
    after_move();
}

void TuiApp::ensure_caret_visible() {
    Buffer& b = active();
    const Document& d = b.doc;
    const TextPosition pos = d.primary_position();
    if (pos.line < b.top_line) b.top_line = pos.line;
    if (edit_h_ > 0 && pos.line >= b.top_line + static_cast<size_t>(edit_h_)) {
        b.top_line = pos.line - static_cast<size_t>(edit_h_) + 1;
    }
    const std::string text = d.get_line(pos.line);
    const size_t vc = utf8_byte_to_visual_col(text, pos.col, d.tab_size());
    const size_t margin = static_cast<size_t>(std::min(8, std::max(0, text_w_ / 4)));
    if (vc < b.left_col) {
        b.left_col = vc > margin ? vc - margin : 0;
    } else if (text_w_ > 0 && vc >= b.left_col + static_cast<size_t>(text_w_)) {
        b.left_col = vc - static_cast<size_t>(text_w_) + 1 + margin;
    }
}

void TuiApp::scroll_by(int64_t lines) {
    Buffer& b = active();
    const size_t lc = b.doc.line_count();
    const size_t max_top = lc > static_cast<size_t>(edit_h_) ? lc - static_cast<size_t>(edit_h_) : 0;
    const int64_t next = static_cast<int64_t>(b.top_line) + lines;
    b.top_line = static_cast<size_t>(std::clamp<int64_t>(next, 0, static_cast<int64_t>(max_top)));
}

void TuiApp::hscroll_by(int64_t cols) {
    Buffer& b = active();
    const int64_t next = static_cast<int64_t>(b.left_col) + cols;
    b.left_col = static_cast<size_t>(std::max<int64_t>(0, next));
}

// ===========================================================================
// Text fields
// ===========================================================================

bool TuiApp::edit_field(TextField& f, const KeyEvent& k) {
    const Mods m = k.mods;
    switch (k.key) {
        case Key::Char:
            if (m.ctrl && !m.alt) {
                if (k.ch == U'u') {
                    f.text.erase(0, f.cursor);
                    f.cursor = 0;
                    return true;
                }
                if (k.ch == U'a') f.cursor = 0;
                else if (k.ch == U'e') f.cursor = f.text.size();
                else if (k.ch == U'v') {
                    std::string t = clipboard_;
                    if (auto sys = term_.get_clipboard(); sys && !sys->empty()) t = *sys;
                    t = first_line(t);
                    f.text.insert(f.cursor, t);
                    f.cursor += t.size();
                    return !t.empty();
                }
                return false;
            }
            if (m.alt || k.ch < 0x20) return false;
            {
                std::string s;
                append_utf8(s, k.ch);
                f.text.insert(f.cursor, s);
                f.cursor += s.size();
            }
            return true;
        case Key::Backspace:
            if (f.cursor == 0) return false;
            {
                const size_t from = (m.ctrl || m.alt) ? word_left(f.text, f.cursor) : utf8_prev_char(f.text, f.cursor);
                f.text.erase(from, f.cursor - from);
                f.cursor = from;
            }
            return true;
        case Key::Delete:
            if (f.cursor >= f.text.size()) return false;
            {
                const size_t to = m.ctrl ? word_right(f.text, f.cursor) : utf8_next_char(f.text, f.cursor);
                f.text.erase(f.cursor, to - f.cursor);
            }
            return true;
        case Key::Left:
            if (f.cursor > 0) f.cursor = (m.ctrl || m.alt) ? word_left(f.text, f.cursor) : utf8_prev_char(f.text, f.cursor);
            return false;
        case Key::Right:
            if (f.cursor < f.text.size()) {
                f.cursor = (m.ctrl || m.alt) ? word_right(f.text, f.cursor) : utf8_next_char(f.text, f.cursor);
            }
            return false;
        case Key::Home: f.cursor = 0; return false;
        case Key::End: f.cursor = f.text.size(); return false;
        default: return false;
    }
}

// ===========================================================================
// Prompts: find, replace, go to line, save as, open path
// ===========================================================================

void TuiApp::open_prompt(PromptKind kind) {
    close_list();
    Document& d = active().doc;
    prompt_ = kind;
    prompt_field_scroll_ = 0;
    search_error_.clear();
    switch (kind) {
        case PromptKind::Find:
        case PromptKind::Replace: {
            replace_focus_ = false;
            const Selection& p = d.primary_cursor();
            if (!p.empty() && p.length() < 500) {
                const std::string sel = d.selected_text();
                if (sel.find('\n') == std::string::npos) find_field_.set(sel);
            }
            find_field_.cursor = find_field_.text.size();
            find_origin_ = p.start();
            search_highlight_ = true;
            if (!find_field_.text.empty()) refresh_matches(active(), true);
            break;
        }
        case PromptKind::GotoLine: input_field_.set(""); break;
        case PromptKind::SaveAs: {
            const Buffer& b = active();
            std::string current = b.doc.file_path().empty() ? b.pending_path : b.doc.file_path();
            if (current.empty()) current = b.doc.display_name();
            input_field_.set(current);
            break;
        }
        case PromptKind::OpenPath: {
            std::string dir = options_.working_dir;
            if (!dir.empty() && dir.back() != '/' && dir.back() != '\\') dir += '/';
            input_field_.set(dir);
            break;
        }
        default: break;
    }
}

void TuiApp::close_prompt() {
    if (prompt_ == PromptKind::SaveAs) {
        // Cancelling a save-as that a quit or close started cancels that too.
        if (quitting_ || close_after_save_as_) {
            quitting_ = false;
            close_after_save_as_ = false;
        }
    }
    prompt_ = PromptKind::None;
}

bool TuiApp::has_search_query() const {
    return search_highlight_ && !find_field_.text.empty();
}

void TuiApp::refresh_matches(Buffer& b, bool force) {
    if (!has_search_query()) {
        b.matches.clear();
        b.matches_query.clear();
        b.matches_revision = static_cast<uint64_t>(-1);
        return;
    }
    const bool same_opts = b.matches_options.case_sensitive == search_options_.case_sensitive &&
                           b.matches_options.whole_word == search_options_.whole_word &&
                           b.matches_options.use_regex == search_options_.use_regex;
    if (!force && b.matches_revision == b.doc.revision() && b.matches_query == find_field_.text && same_opts) {
        return;
    }
    std::string err;
    b.matches = SearchEngine::find_all(b.doc.buffer(), find_field_.text, search_options_, &err, 20000);
    search_error_ = err;
    b.matches_revision = b.doc.revision();
    b.matches_query = find_field_.text;
    b.matches_options = search_options_;
}

void TuiApp::find_incremental() {
    Buffer& b = active();
    Document& d = b.doc;
    search_highlight_ = true;
    if (find_field_.text.empty()) {
        d.set_cursor(find_origin_);
        refresh_matches(b, true);
        after_move();
        return;
    }
    std::string err;
    const auto match = SearchEngine::find_next(d.buffer(), find_field_.text, find_origin_, search_options_, true, &err);
    search_error_ = err;
    if (match) {
        d.set_selection(match->start_offset, match->end_offset);
        after_move();
    }
    refresh_matches(b, true);
}

void TuiApp::find_step(bool backwards) {
    Buffer& b = active();
    Document& d = b.doc;
    if (find_field_.text.empty()) {
        open_prompt(PromptKind::Find);
        return;
    }
    search_highlight_ = true;
    const Selection p = d.primary_cursor();
    std::string err;
    const auto match = backwards
                           ? SearchEngine::find_prev(d.buffer(), find_field_.text, p.start(), search_options_, true, &err)
                           : SearchEngine::find_next(d.buffer(), find_field_.text, p.empty() ? p.head : p.end(),
                                                     search_options_, true, &err);
    search_error_ = err;
    refresh_matches(b);
    if (!match) {
        if (prompt_ == PromptKind::None) set_message(err.empty() ? "No matches for \"" + find_field_.text + "\"" : err, true);
        return;
    }
    // A zero-length regex match at the caret would never advance.
    if (!backwards && match->start_offset == p.start() && match->end_offset == p.end() && p.empty()) {
        const auto again = SearchEngine::find_next(d.buffer(), find_field_.text, p.head + 1, search_options_, true);
        if (again) d.set_selection(again->start_offset, again->end_offset);
    } else {
        d.set_selection(match->start_offset, match->end_offset);
    }
    find_origin_ = d.primary_cursor().start();
    after_move();
}

void TuiApp::replace_one() {
    Buffer& b = active();
    Document& d = b.doc;
    refresh_matches(b, true);
    const Selection p = d.primary_cursor();
    for (const SearchMatch& m : b.matches) {
        if (m.start_offset == p.start() && m.end_offset == p.end()) {
            SearchEngine::replace_one(d, m, replace_field_.text, search_options_, find_field_.text);
            refresh_matches(b, true);
            find_step(false);
            after_edit();
            return;
        }
    }
    find_step(false);
}

void TuiApp::replace_all() {
    Buffer& b = active();
    std::string err;
    const size_t n = SearchEngine::replace_all(b.doc, find_field_.text, replace_field_.text, search_options_, &err);
    if (!err.empty()) {
        search_error_ = err;
        return;
    }
    refresh_matches(b, true);
    after_edit();
    set_message("Replaced " + std::to_string(n) + " occurrence" + (n == 1 ? "" : "s"));
    close_prompt();
}

void TuiApp::complete_path(TextField& field) {
    const std::string typed = expand_home(field.text);
    const size_t sep = typed.find_last_of("/\\");
    const std::string dir = sep == std::string::npos ? std::string() : typed.substr(0, sep + 1);
    const std::string prefix = sep == std::string::npos ? typed : typed.substr(sep + 1);
    std::error_code ec;
    const fs::path base = dir.empty() ? u8_path(options_.working_dir) : u8_path(dir);
    std::vector<std::pair<std::string, bool>> hits;
    for (const auto& e : fs::directory_iterator(base, fs::directory_options::skip_permission_denied, ec)) {
        const std::string name = path_u8(e.path().filename());
#if defined(_WIN32)
        auto lower = [](std::string s) {
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        };
        const bool ok = lower(name).rfind(lower(prefix), 0) == 0;
#else
        const bool ok = name.rfind(prefix, 0) == 0;
#endif
        if (ok) hits.emplace_back(name, e.is_directory(ec));
        if (hits.size() > 500) break;
    }
    if (hits.empty()) {
        set_message("No completions");
        return;
    }
    std::sort(hits.begin(), hits.end());
    std::string common = hits[0].first;
    for (const auto& h : hits) {
        size_t i = 0;
        while (i < common.size() && i < h.first.size() && common[i] == h.first[i]) ++i;
        common.resize(i);
    }
    std::string completed = dir + (common.size() >= prefix.size() ? common : prefix);
    if (hits.size() == 1 && hits[0].second) completed += '/';
    field.set(completed);
    if (hits.size() > 1) {
        std::string list;
        for (size_t i = 0; i < hits.size() && i < 12; ++i) {
            list += hits[i].first + (hits[i].second ? "/" : "") + "  ";
        }
        if (hits.size() > 12) list += "...";
        set_message(list);
    }
}

void TuiApp::handle_prompt_key(const KeyEvent& k) {
    const Mods m = k.mods;
    if (k.key == Key::Escape || (k.key == Key::Char && m.ctrl && (k.ch == U'c' || k.ch == U'q'))) {
        close_prompt();
        return;
    }
    if (k.key == Key::F1) {
        help_open_ = true;
        return;
    }
    const bool searching = prompt_ == PromptKind::Find || prompt_ == PromptKind::Replace;
    if (searching) {
        if (k.key == Key::Enter) {
            prompt_submit(m.shift);
            return;
        }
        if (k.key == Key::Up || (k.key == Key::F3 && m.shift)) {
            find_step(true);
            return;
        }
        if (k.key == Key::Down || k.key == Key::F3) {
            find_step(false);
            return;
        }
        if (k.key == Key::Tab && prompt_ == PromptKind::Replace) {
            replace_focus_ = !replace_focus_;
            return;
        }
        if (k.key == Key::Char && m.ctrl && !m.alt) {
            if (k.ch == U'f' || k.ch == U'g') {
                find_step(false);
                return;
            }
            if (k.ch == U'h' || k.ch == U'r') {
                prompt_ = PromptKind::Replace;
                replace_focus_ = true;
                return;
            }
        }
        if (k.key == Key::Char && m.alt && !m.ctrl) {
            switch (k.ch) {
                case U'c': search_options_.case_sensitive = !search_options_.case_sensitive; find_incremental(); return;
                case U'w': search_options_.whole_word = !search_options_.whole_word; find_incremental(); return;
                case U'r': search_options_.use_regex = !search_options_.use_regex; find_incremental(); return;
                case U'a':
                    if (prompt_ == PromptKind::Replace) replace_all();
                    return;
                default: return;
            }
        }
        TextField& f = replace_focus_ ? replace_field_ : find_field_;
        if (edit_field(f, k) && !replace_focus_) find_incremental();
        return;
    }

    if (k.key == Key::Enter) {
        prompt_submit(m.shift);
        return;
    }
    if (k.key == Key::Tab && (prompt_ == PromptKind::SaveAs || prompt_ == PromptKind::OpenPath)) {
        complete_path(input_field_);
        return;
    }
    edit_field(input_field_, k);
}

void TuiApp::prompt_submit(bool shift) {
    switch (prompt_) {
        case PromptKind::Find:
            find_step(shift);
            return;
        case PromptKind::Replace:
            if (replace_focus_) replace_one();
            else find_step(shift);
            return;
        case PromptKind::GotoLine: {
            const std::string t = trim(input_field_.text);
            prompt_ = PromptKind::None;
            if (t.empty()) return;
            size_t line = 0, col = 0;
            const size_t colon = t.find(':');
            line = std::strtoull(t.substr(0, colon).c_str(), nullptr, 10);
            if (colon != std::string::npos) col = std::strtoull(t.substr(colon + 1).c_str(), nullptr, 10);
            Document& d = active().doc;
            if (line == 0) line = 1;
            d.goto_line(line);
            if (col > 1) {
                const TextPosition pos = d.primary_position();
                const std::string text = d.get_line(pos.line);
                d.set_cursor(TextPosition{pos.line, utf8_visual_col_to_byte(text, col - 1, d.tab_size())});
            }
            // Centre the target line.
            Buffer& b = active();
            const size_t target = d.primary_position().line;
            b.top_line = target > static_cast<size_t>(edit_h_ / 2) ? target - static_cast<size_t>(edit_h_ / 2) : 0;
            scroll_by(0);
            after_move();
            return;
        }
        case PromptKind::SaveAs: {
            const std::string path = trim(input_field_.text);
            if (path.empty()) return;
            prompt_ = PromptKind::None;
            const bool close_after = close_after_save_as_;
            close_after_save_as_ = false;
            if (!save_buffer(active_, path)) {
                quitting_ = false;
                return;
            }
            if (close_after) close_buffer_now(active_);
            continue_quit();
            return;
        }
        case PromptKind::OpenPath: {
            const std::string path = trim(input_field_.text);
            prompt_ = PromptKind::None;
            if (!path.empty() && open_path(path)) after_move();
            return;
        }
        default: return;
    }
}

// ===========================================================================
// Lists: command palette and pickers
// ===========================================================================

void TuiApp::register_commands() {
    auto add = [this](std::string title, std::string keys, std::function<void()> fn) {
        commands_.push_back(Command{std::move(title), std::move(keys), std::move(fn)});
    };
    auto doc = [this]() -> Document& { return active().doc; };

    add("File: New Buffer", "Ctrl+N", [this] { new_buffer(); });
    add("File: Open File...", "Ctrl+O", [this] { open_list(ListKind::Files); });
    add("File: Open File by Path...", "", [this] { open_prompt(PromptKind::OpenPath); });
    add("File: Save", "Ctrl+S", [this] { request_save(false); });
    add("File: Save As...", "Alt+S", [this] { request_save(true); });
    add("File: Close Buffer", "Ctrl+W", [this] { request_close(active_); });
    add("File: Quit", "Ctrl+Q", [this] { request_quit(); });
    add("Buffer: Switch Buffer...", "", [this] { open_list(ListKind::Buffers); });
    add("Buffer: Next", "Alt+Right", [this] { switch_to((active_ + 1) % buffers_.size()); });
    add("Buffer: Previous", "Alt+Left", [this] { switch_to(active_ == 0 ? buffers_.size() - 1 : active_ - 1); });

    add("Edit: Undo", "Ctrl+Z", [this, doc] { doc().undo(); after_edit(); });
    add("Edit: Redo", "Ctrl+Y", [this, doc] { doc().redo(); after_edit(); });
    add("Edit: Cut", "Ctrl+X", [this] { cut(); });
    add("Edit: Copy", "Ctrl+C", [this] { copy(); });
    add("Edit: Paste", "Ctrl+V", [this] { paste(); });
    add("Selection: Select All", "Ctrl+A", [doc] { doc().select_all(); });
    add("Selection: Select Line", "Ctrl+L", [this] { select_line(); });
    add("Selection: Select Next Occurrence", "Ctrl+D", [this, doc] { doc().select_next_occurrence(); after_move(); });
    add("Selection: Add Cursor Above", "Alt+Shift+Up", [this, doc] { doc().add_cursor_above(); after_move(); });
    add("Selection: Add Cursor Below", "Alt+Shift+Down", [this, doc] { doc().add_cursor_below(); after_move(); });
    add("Selection: Single Cursor", "Esc", [doc] { doc().clear_secondary_cursors(); });
    add("Line: Delete Line", "Ctrl+K", [this, doc] { doc().delete_line(); after_edit(); });
    add("Line: Duplicate Line", "Alt+D", [this, doc] { doc().duplicate_line(); after_edit(); });
    add("Line: Move Up", "Alt+Up", [this, doc] { doc().move_lines_up(); after_edit(); });
    add("Line: Move Down", "Alt+Down", [this, doc] { doc().move_lines_down(); after_edit(); });
    add("Line: Toggle Comment", "Ctrl+/", [this, doc] { doc().toggle_line_comment(); after_edit(); });
    add("Line: Indent", "Tab", [this, doc] { doc().insert_tab(false); after_edit(); });
    add("Line: Unindent", "Shift+Tab", [this, doc] { doc().insert_tab(true); after_edit(); });
    add("Go: Jump to Matching Bracket", "Ctrl+B", [this] { jump_to_bracket(); });
    add("Go: Go to Line...", "Ctrl+G", [this] { open_prompt(PromptKind::GotoLine); });
    add("Go: Start of File", "Ctrl+Home", [this, doc] { doc().move_doc_start(false); after_move(); });
    add("Go: End of File", "Ctrl+End", [this, doc] { doc().move_doc_end(false); after_move(); });

    add("Find: Find...", "Ctrl+F", [this] { open_prompt(PromptKind::Find); });
    add("Find: Replace...", "Ctrl+H", [this] { open_prompt(PromptKind::Replace); });
    add("Find: Next Match", "F3", [this] { find_step(false); });
    add("Find: Previous Match", "Shift+F3", [this] { find_step(true); });
    add("Find: Toggle Case Sensitive", "Alt+C", [this] { search_options_.case_sensitive = !search_options_.case_sensitive; });
    add("Find: Toggle Whole Word", "Alt+W", [this] { search_options_.whole_word = !search_options_.whole_word; });
    add("Find: Toggle Regex", "Alt+R", [this] { search_options_.use_regex = !search_options_.use_regex; });

    add("View: Toggle Line Numbers", "", [this] { line_numbers_ = !line_numbers_; layout(); });
    add("View: Set Syntax / Language...", "", [this] { open_list(ListKind::Language); });
    add("View: Theme...", "", [this] { open_list(ListKind::Theme); });
    add("View: Next Theme", "", [this] {
        theme_variant_ = next_theme_variant(theme_variant_);
        set_message("Theme: " + std::string(theme().name));
    });
    add("View: Help", "F1", [this] { help_open_ = true; help_scroll_ = 0; });

    add("Document: Encoding (Reopen / Save With)...", "", [this] { open_list(ListKind::Encoding); });
    add("Document: Line Endings...", "", [this] { open_list(ListKind::LineEnding); });
    add("Document: Indentation...", "", [this] { open_list(ListKind::Indent); });
}

void TuiApp::collect_files() {
    if (files_collected_) return;
    files_collected_ = true;
    file_list_.clear();
    std::error_code ec;
    const fs::path root = u8_path(options_.working_dir);
    auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
    for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (it->is_directory(ec)) {
            if (is_ignored_dir(path_u8(it->path().filename()))) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec)) continue;
        file_list_.push_back(generic_u8(it->path().lexically_relative(root)));
        if (file_list_.size() >= 20000) break;
    }
    std::sort(file_list_.begin(), file_list_.end());
}

void TuiApp::open_list(ListKind kind) {
    close_prompt();
    list_ = kind;
    list_query_.set("");
    list_all_.clear();
    const Document& d = active().doc;

    switch (kind) {
        case ListKind::Commands:
            for (size_t i = 0; i < commands_.size(); ++i) {
                list_all_.push_back(ListItem{commands_[i].title, commands_[i].keys, {}, 0, i, false});
            }
            break;
        case ListKind::Files:
            collect_files();
            for (size_t i = 0; i < file_list_.size(); ++i) {
                list_all_.push_back(ListItem{file_list_[i], {}, {}, 0, i, false});
            }
            break;
        case ListKind::Language:
            for (const LanguageId lang : all_languages()) {
                list_all_.push_back(ListItem{std::string(language_name(lang)), std::string(language_extensions(lang)),
                                             {}, 0, static_cast<size_t>(lang), lang == d.language()});
            }
            break;
        case ListKind::Encoding: {
            size_t i = 0;
            for (const TextEncoding enc : kAllEncodings) {
                list_all_.push_back(ListItem{"Reopen with " + std::string(encoding_name(enc)), "re-read the file",
                                             {}, 0, i, enc == d.encoding_id()});
                ++i;
            }
            i = 0;
            for (const TextEncoding enc : kAllEncodings) {
                list_all_.push_back(ListItem{"Save with " + std::string(encoding_name(enc)), "convert and save",
                                             {}, 0, 100 + i, false});
                ++i;
            }
            break;
        }
        case ListKind::Theme:
            for (const ThemeVariant v : {ThemeVariant::TokyoNight, ThemeVariant::TokyoNightStorm,
                                         ThemeVariant::TokyoNightMoon}) {
                list_all_.push_back(ListItem{std::string(get_theme(v).name), {}, {}, 0, static_cast<size_t>(v),
                                             v == theme_variant_});
            }
            break;
        case ListKind::Indent:
            list_all_.push_back(ListItem{"Indent Using Spaces", "", {}, 0, 100, d.insert_spaces()});
            list_all_.push_back(ListItem{"Indent Using Tabs", "", {}, 0, 101, !d.insert_spaces()});
            for (size_t n = 1; n <= 8; ++n) {
                list_all_.push_back(ListItem{"Tab Width: " + std::to_string(n), "", {}, 0, n,
                                             static_cast<int>(n) == d.tab_size()});
            }
            break;
        case ListKind::LineEnding:
            list_all_.push_back(ListItem{"LF (Unix, macOS)", "\\n", {}, 0, 0, d.line_ending() == LineEnding::LF});
            list_all_.push_back(ListItem{"CRLF (Windows)", "\\r\\n", {}, 0, 1, d.line_ending() == LineEnding::CRLF});
            break;
        case ListKind::Buffers:
            for (size_t i = 0; i < buffers_.size(); ++i) {
                const Buffer& b = *buffers_[i];
                const std::string& path = b.doc.file_path().empty() ? b.pending_path : b.doc.file_path();
                list_all_.push_back(ListItem{buffer_title(b) + (b.doc.is_dirty() ? " *" : ""), path, {}, 0, i,
                                             i == active_});
            }
            break;
        default: break;
    }
    rebuild_list();
    for (size_t i = 0; i < list_items_.size(); ++i) {
        if (list_items_[i].current) {
            list_selected_ = static_cast<int>(i);
            break;
        }
    }
}

void TuiApp::close_list() {
    list_ = ListKind::None;
    list_items_.clear();
    list_all_.clear();
}

void TuiApp::rebuild_list() {
    list_selected_ = 0;
    list_scroll_ = 0;
    if (list_query_.text.empty()) {
        list_items_ = list_all_;
        for (ListItem& it : list_items_) it.matched.clear();
        return;
    }
    list_items_.clear();
    for (const ListItem& it : list_all_) {
        FuzzyMatchResult r = SearchEngine::fuzzy_match(list_query_.text, it.label);
        if (!r.matched) continue;
        ListItem copy = it;
        copy.score = r.score;
        copy.matched = std::move(r.matched_indices);
        list_items_.push_back(std::move(copy));
    }
    std::stable_sort(list_items_.begin(), list_items_.end(),
                     [](const ListItem& a, const ListItem& b) { return a.score > b.score; });
}

void TuiApp::handle_list_key(const KeyEvent& k) {
    const int n = static_cast<int>(list_items_.size());
    const int page = std::max(1, list_rows_ - 1);
    switch (k.key) {
        case Key::Escape: close_list(); return;
        case Key::Enter: list_accept(); return;
        case Key::Up: list_selected_ = n ? (list_selected_ + n - 1) % n : 0; return;
        case Key::Down: list_selected_ = n ? (list_selected_ + 1) % n : 0; return;
        case Key::PageUp: list_selected_ = std::max(0, list_selected_ - page); return;
        case Key::PageDown: list_selected_ = std::max(0, std::min(n - 1, list_selected_ + page)); return;
        case Key::Tab:
            if (list_ == ListKind::Files) {
                // Switch to typing a path, with completion.
                std::string typed = list_query_.text;
                close_list();
                open_prompt(PromptKind::OpenPath);
                if (!typed.empty()) input_field_.set(typed);
                complete_path(input_field_);
            }
            return;
        case Key::F1: help_open_ = true; return;
        default: break;
    }
    if (k.key == Key::Char && k.mods.ctrl && (k.ch == U'c' || k.ch == U'q' || k.ch == U'p' || k.ch == U'o')) {
        close_list();
        return;
    }
    if (k.key == Key::Char && k.mods.ctrl && (k.ch == U'n' || k.ch == U'j')) {
        list_selected_ = n ? (list_selected_ + 1) % n : 0;
        return;
    }
    if (k.key == Key::Char && k.mods.ctrl && k.ch == U'k') {
        list_selected_ = n ? (list_selected_ + n - 1) % n : 0;
        return;
    }
    if (edit_field(list_query_, k)) rebuild_list();
}

void TuiApp::list_accept() {
    const ListKind kind = list_;
    const bool have = list_selected_ >= 0 && list_selected_ < static_cast<int>(list_items_.size());
    const size_t payload = have ? list_items_[static_cast<size_t>(list_selected_)].payload : 0;
    const std::string query = list_query_.text;
    close_list();
    Document& d = active().doc;

    if (!have) {
        if (kind == ListKind::Files && !query.empty()) {
            const fs::path p = u8_path(expand_home(query));
            const std::string full = p.is_absolute() ? path_u8(p) : path_u8(u8_path(options_.working_dir) / p);
            if (open_path(full)) after_move();
        }
        return;
    }
    switch (kind) {
        case ListKind::Commands:
            if (payload < commands_.size()) {
                commands_[payload].action();
            }
            return;
        case ListKind::Files: {
            const std::string full = path_u8(u8_path(options_.working_dir) / u8_path(file_list_[payload]));
            if (open_path(full)) after_move();
            return;
        }
        case ListKind::Language:
            d.set_language(static_cast<LanguageId>(payload));
            set_message("Syntax: " + std::string(language_name(d.language())));
            return;
        case ListKind::Encoding: {
            const bool save = payload >= 100;
            const TextEncoding enc = kAllEncodings[save ? payload - 100 : payload];
            if (!save) {
                if (d.file_path().empty()) {
                    set_message("This buffer has no file to reopen", true);
                } else if (d.is_dirty()) {
                    set_message("Save or undo your changes before reopening with another encoding", true);
                } else {
                    std::string err;
                    if (d.reload_with_encoding(enc, &err)) set_message("Reopened as " + std::string(encoding_name(enc)));
                    else set_message("Reopen failed: " + err, true);
                    after_move();
                }
                return;
            }
            const TextEncoding prev = d.encoding_id();
            const bool prev_bom = d.utf16_bom();
            d.set_encoding(enc);
            if (d.file_path().empty() && active().pending_path.empty()) {
                open_prompt(PromptKind::SaveAs);
                return;
            }
            if (!save_buffer(active_)) d.set_encoding(prev, prev_bom);
            return;
        }
        case ListKind::Theme:
            theme_variant_ = static_cast<ThemeVariant>(payload);
            set_message("Theme: " + std::string(theme().name));
            return;
        case ListKind::Indent:
            if (payload == 100) d.set_insert_spaces(true);
            else if (payload == 101) d.set_insert_spaces(false);
            else d.set_tab_size(static_cast<int>(payload));
            after_move();
            return;
        case ListKind::LineEnding: {
            const LineEnding le = payload == 0 ? LineEnding::LF : LineEnding::CRLF;
            if (d.line_ending() != le) {
                d.convert_line_endings(le);
                set_message(std::string("Line endings: ") + (le == LineEnding::LF ? "LF" : "CRLF") + " (save to keep)");
            }
            return;
        }
        case ListKind::Buffers: switch_to(payload); return;
        default: return;
    }
}

// ===========================================================================
// Mouse
// ===========================================================================

bool TuiApp::editor_hit(int x, int y, size_t& offset_out) const {
    if (y < edit_top_ || y >= edit_top_ + edit_h_) return false;
    const Buffer& b = *buffers_[active_];
    const Document& d = b.doc;
    const size_t line = b.top_line + static_cast<size_t>(y - edit_top_);
    if (line >= d.line_count()) {
        offset_out = d.size();
        return true;
    }
    const std::string text = d.get_line(line);
    const size_t vc = b.left_col + static_cast<size_t>(std::max(0, x - text_x_));
    offset_out = d.buffer().line_to_offset(line) + utf8_visual_col_to_byte(text, vc, d.tab_size());
    return true;
}

void TuiApp::click_scrollbar(int y) {
    Buffer& b = active();
    const size_t lc = b.doc.line_count();
    if (lc <= static_cast<size_t>(edit_h_) || edit_h_ <= 1) return;
    const size_t max_top = lc - static_cast<size_t>(edit_h_);
    const int rel = std::clamp(y - edit_top_, 0, edit_h_ - 1);
    b.top_line = static_cast<size_t>(static_cast<double>(rel) / (edit_h_ - 1) * static_cast<double>(max_top) + 0.5);
}

void TuiApp::drag_to(int x, int y) {
    Buffer& b = active();
    Document& d = b.doc;
    if (drag_ == Drag::Scrollbar) {
        click_scrollbar(y);
        return;
    }
    if (drag_ != Drag::Text) return;

    if (y < edit_top_) scroll_by(-1);
    else if (y >= edit_top_ + edit_h_) scroll_by(1);
    if (x < text_x_ && b.left_col > 0 && drag_unit_ == 1) hscroll_by(-1);
    else if (x >= text_x_ + text_w_) hscroll_by(1);

    const int cy = std::clamp(y, edit_top_, edit_top_ + edit_h_ - 1);
    const int cx = std::clamp(x, text_x_, text_x_ + std::max(0, text_w_ - 1));
    size_t off = 0;
    if (!editor_hit(cx, cy, off)) return;

    const PieceTable& buf = d.buffer();
    size_t s = off, e = off;
    if (drag_unit_ == 2) {
        d.select_word_at(off);
        s = d.primary_cursor().start();
        e = d.primary_cursor().end();
    } else if (drag_unit_ == 3) {
        const size_t line = buf.offset_to_line(off);
        s = buf.line_to_offset(line);
        e = buf.line_end_offset(line, true);
    }
    if (s < drag_anchor_start_) d.set_selection(drag_anchor_end_, s);
    else d.set_selection(drag_anchor_start_, std::max(e, drag_anchor_end_));
}

void TuiApp::handle_mouse(const MouseEvent& m) {
    last_mouse_x_ = m.x;
    last_mouse_y_ = m.y;
    const bool wheel = m.button == MouseButton::WheelUp || m.button == MouseButton::WheelDown ||
                       m.button == MouseButton::WheelLeft || m.button == MouseButton::WheelRight;

    if (help_open_) {
        if (m.button == MouseButton::WheelUp) help_scroll_ = std::max(0, help_scroll_ - 3);
        else if (m.button == MouseButton::WheelDown) help_scroll_ += 3;
        else if (m.action == MouseAction::Press) help_open_ = false;
        return;
    }

    if (m.action == MouseAction::Release) {
        drag_ = Drag::None;
        return;
    }
    if (m.action == MouseAction::Move) return;
    if (m.action == MouseAction::Drag) {
        drag_to(m.x, m.y);
        return;
    }

    // ---- wheel ----
    if (wheel) {
        if (list_ != ListKind::None) {
            const int n = static_cast<int>(list_items_.size());
            if (m.button == MouseButton::WheelUp) list_scroll_ = std::max(0, list_scroll_ - 3);
            else if (m.button == MouseButton::WheelDown) list_scroll_ = std::max(0, std::min(n - list_rows_, list_scroll_ + 3));
            return;
        }
        if (m.y == 0 && buffers_.size() > 1) {
            if (m.button == MouseButton::WheelUp) switch_to(active_ == 0 ? buffers_.size() - 1 : active_ - 1);
            else if (m.button == MouseButton::WheelDown) switch_to((active_ + 1) % buffers_.size());
            return;
        }
        const bool sideways = m.button == MouseButton::WheelLeft || m.button == MouseButton::WheelRight || m.mods.shift;
        const int dir = (m.button == MouseButton::WheelUp || m.button == MouseButton::WheelLeft) ? -1 : 1;
        if (sideways) hscroll_by(dir * 6);
        else scroll_by(dir * 3);
        return;
    }

    // ---- presses ----
    if (m.button == MouseButton::Middle) {
        // Middle-click on a tab closes it.
        for (const Hit& h : hits_) {
            if (h.y == m.y && m.x >= h.x0 && m.x < h.x1 && h.tab >= 0) {
                request_close(static_cast<size_t>(h.tab));
                return;
            }
        }
        return;
    }
    if (m.button != MouseButton::Left) return;

    const auto now = std::chrono::steady_clock::now();
    if (m.x == last_click_x_ && m.y == last_click_y_ && now - last_click_time_ < std::chrono::milliseconds(450)) {
        click_count_ = click_count_ % 3 + 1;
    } else {
        click_count_ = 1;
    }
    last_click_x_ = m.x;
    last_click_y_ = m.y;
    last_click_time_ = now;

    // Chrome first: tabs, status bar, prompt line buttons, hints, confirm buttons.
    for (const Hit& h : hits_) {
        if (m.y == h.y && m.x >= h.x0 && m.x < h.x1 && h.action) {
            auto action = h.action; // may rebuild hits_
            action();
            return;
        }
    }
    if (confirm_ != ConfirmKind::None) return;

    if (list_ != ListKind::None) {
        const bool inside_x = m.x >= list_x_ && m.x < list_x_ + list_w_;
        if (inside_x && m.y >= list_y_ && m.y < list_y_ + list_rows_) {
            const int idx = list_scroll_ + (m.y - list_y_);
            if (idx < static_cast<int>(list_items_.size())) {
                list_selected_ = idx;
                list_accept();
            }
            return;
        }
        if (inside_x && m.y >= list_y_ - 1 && m.y <= list_y_ + list_rows_) return; // query / footer rows
        close_list();
        return;
    }

    if (prompt_ != PromptKind::None && m.y == message_y_) {
        // A click in a field focuses it and moves its cursor there.
        if (prompt_ == PromptKind::Find || prompt_ == PromptKind::Replace) {
            const bool in_replace = replace_field_x_ >= 0 && m.x >= replace_field_x_ &&
                                    m.x < replace_field_x_ + replace_field_w_;
            const bool in_find = m.x >= find_field_x_ && m.x < find_field_x_ + find_field_w_;
            if (!in_replace && !in_find) return;
            if (in_replace != replace_focus_) {
                replace_focus_ = in_replace;
                prompt_field_scroll_ = 0;
                prompt_field_x_ = in_replace ? replace_field_x_ : find_field_x_;
            }
        }
        TextField& f = (prompt_ == PromptKind::Find || prompt_ == PromptKind::Replace)
                           ? (replace_focus_ ? replace_field_ : find_field_)
                           : input_field_;
        if (m.x >= prompt_field_x_) {
            const int target = m.x - prompt_field_x_ + prompt_field_scroll_;
            size_t i = 0;
            int w = 0;
            while (i < f.text.size()) {
                size_t len = 1;
                const int cw = cell_width(utf8_decode_at(f.text, i, &len));
                if (w + cw > target) break;
                w += cw;
                i += len;
            }
            f.cursor = i;
        }
        return;
    }

    if (m.y < edit_top_ || m.y >= edit_top_ + edit_h_) return;
    Buffer& b = active();
    Document& d = b.doc;
    const PieceTable& buf = d.buffer();

    if (m.x == scrollbar_x_) {
        drag_ = Drag::Scrollbar;
        click_scrollbar(m.y);
        return;
    }

    size_t off = 0;
    if (!editor_hit(m.x, m.y, off)) return;

    if (m.x < text_x_) {
        // Gutter: select whole lines, drag to extend.
        const size_t line = b.top_line + static_cast<size_t>(m.y - edit_top_);
        if (line >= d.line_count()) return;
        const size_t s = buf.line_to_offset(line);
        const size_t e = buf.line_end_offset(line, true);
        if (m.mods.shift) {
            const size_t anchor = d.primary_cursor().anchor;
            d.set_selection(anchor, e > anchor ? e : s);
        } else {
            d.set_selection(s, e);
        }
        drag_ = Drag::Text;
        drag_unit_ = 3;
        drag_anchor_start_ = s;
        drag_anchor_end_ = e;
        return;
    }

    if (m.mods.alt || m.mods.ctrl) {
        d.add_cursor(off);
        drag_ = Drag::None;
        return;
    }
    if (m.mods.shift) {
        const size_t anchor = d.primary_cursor().anchor;
        d.set_selection(anchor, off);
        drag_ = Drag::Text;
        drag_unit_ = 1;
        drag_anchor_start_ = drag_anchor_end_ = anchor;
        return;
    }

    drag_unit_ = click_count_;
    if (click_count_ == 1) {
        d.set_cursor(off);
        drag_anchor_start_ = drag_anchor_end_ = off;
    } else if (click_count_ == 2) {
        d.select_word_at(off);
        drag_anchor_start_ = d.primary_cursor().start();
        drag_anchor_end_ = d.primary_cursor().end();
    } else {
        d.select_line_at(off);
        drag_anchor_start_ = d.primary_cursor().start();
        drag_anchor_end_ = d.primary_cursor().end();
    }
    drag_ = Drag::Text;
}

// ===========================================================================
// Drawing
// ===========================================================================

int TuiApp::gutter_width() const {
    if (!line_numbers_) return 1;
    const size_t lc = buffers_.empty() ? 1 : buffers_[active_]->doc.line_count();
    return std::max(3, digits(lc)) + 2;
}

void TuiApp::layout() {
    edit_top_ = 1;
    status_y_ = std::max(0, height_ - 2);
    message_y_ = std::max(0, height_ - 1);
    edit_h_ = std::max(1, height_ - 3);
    const int gw = buffers_.empty() ? 5 : gutter_width();
    text_x_ = std::min(gw, std::max(0, width_ - 2));
    scrollbar_x_ = width_ - 1;
    text_w_ = std::max(1, width_ - text_x_ - 1);
}

void TuiApp::draw() {
    layout();
    hits_.clear();
    screen_.hide_cursor();
    const auto& ui = theme().ui;
    screen_.clear(Style{rgb(ui.fg_primary), rgb(ui.editor_bg)});
    draw_editor();
    draw_tabs();
    draw_status();
    draw_message_line();
    if (list_ != ListKind::None) draw_list();
    if (help_open_) draw_help();
}

void TuiApp::draw_tabs() {
    const auto& ui = theme().ui;
    const uint32_t bar_bg = rgb(ui.tab_bar_bg);
    screen_.fill(0, 0, width_, 1, Style{rgb(ui.fg_muted), bar_bg});

    struct TabInfo {
        std::string label;
        int width;
    };
    std::vector<TabInfo> tabs;
    for (const auto& b : buffers_) {
        std::string label = " " + buffer_title(*b) + " ";
        tabs.push_back(TabInfo{label, text_width(label) + 2}); // + dot/× + space
    }
    if (active_ < tab_scroll_) tab_scroll_ = active_;
    auto span = [&](size_t from, size_t to) {
        int w = 0;
        for (size_t i = from; i <= to && i < tabs.size(); ++i) w += tabs[i].width + 1;
        return w;
    };
    const int avail = width_ - 4;
    while (tab_scroll_ < active_ && span(tab_scroll_, active_) > avail) ++tab_scroll_;
    if (tab_scroll_ >= tabs.size()) tab_scroll_ = 0;

    int x = 0;
    if (tab_scroll_ > 0) {
        screen_.text(x, 0, "‹", Style{rgb(ui.accent_blue), bar_bg, kAttrBold});
        hits_.push_back(Hit{x, x + 1, 0, [this] { if (tab_scroll_ > 0) --tab_scroll_; }});
        x += 1;
    }
    for (size_t i = tab_scroll_; i < tabs.size(); ++i) {
        if (x + tabs[i].width > width_ - 2) {
            screen_.text(width_ - 2, 0, "›", Style{rgb(ui.accent_blue), bar_bg, kAttrBold});
            hits_.push_back(Hit{width_ - 2, width_ - 1, 0, [this] { ++tab_scroll_; }});
            break;
        }
        const bool act = (i == active_);
        const Buffer& b = *buffers_[i];
        const uint32_t tbg = act ? rgb(ui.tab_active_bg) : rgb(ui.tab_inactive_bg);
        const Style s{act ? rgb(ui.tab_active_fg) : rgb(ui.tab_inactive_fg), tbg,
                      static_cast<uint8_t>(act ? kAttrBold : kAttrNone)};
        const int x0 = x;
        if (act) screen_.put(x, 0, U'▎', Style{rgb(ui.tab_indicator), tbg});
        else screen_.put(x, 0, U' ', s);
        x = screen_.text(x + 1, 0, tabs[i].label.substr(1), s);
        const int close_x = x;
        if (b.doc.is_dirty()) screen_.put(x, 0, U'●', Style{rgb(ui.tab_modified_dot), tbg});
        else screen_.put(x, 0, U'×', Style{rgb(ui.fg_muted), tbg});
        screen_.put(x + 1, 0, U' ', s);
        x += 2;
        // Close button first so it wins over the tab body.
        hits_.push_back(Hit{close_x, close_x + 1, 0, [this, i] { request_close(i); }, static_cast<int>(i)});
        hits_.push_back(Hit{x0, x, 0, [this, i] { switch_to(i); }, static_cast<int>(i)});
        x += 1;
    }
    if (x + 3 <= width_) {
        screen_.text(x, 0, " + ", Style{rgb(ui.fg_secondary), bar_bg});
        hits_.push_back(Hit{x, x + 3, 0, [this] { new_buffer(); after_move(); }});
    }
}

void TuiApp::draw_editor() {
    const Theme& T = theme();
    const auto& ui = T.ui;
    Buffer& b = active();
    Document& d = b.doc;
    const PieceTable& buf = d.buffer();
    const uint32_t bg = rgb(ui.editor_bg);
    const uint32_t active_bg = rgb(ui.active_line_bg);
    const uint32_t sel_bg = over(ui.selection_bg, bg);
    const uint32_t match_bg = over(ui.search_match_bg, bg);
    const uint32_t cur_match_bg = over(ui.search_current_bg, bg);
    const uint32_t bracket_bg = over(ui.bracket_match_bg, bg);
    const size_t lc = d.line_count();
    const int tab = d.tab_size();
    const TextPosition caret = d.primary_position();
    const auto& cursors = d.cursors();
    const Selection primary = d.primary_cursor();

    if (b.top_line >= lc) b.top_line = lc > 0 ? lc - 1 : 0;
    refresh_matches(b);
    const BracketMatch bm = d.has_selection() ? BracketMatch{} : d.find_matching_bracket();
    const size_t vend = b.left_col + static_cast<size_t>(text_w_);
    const int clip = text_x_ + text_w_;

    for (int r = 0; r < edit_h_; ++r) {
        const int y = edit_top_ + r;
        // On a terminal under 4 rows the layout keeps one editor row that
        // falls below the screen; draw nothing there.
        if (y >= screen_.height()) break;
        const size_t line = b.top_line + static_cast<size_t>(r);
        const bool is_caret_line = line == caret.line;
        const uint32_t line_bg = is_caret_line ? active_bg : bg;
        screen_.fill(0, y, width_, 1, Style{rgb(ui.fg_primary), line_bg});
        if (line >= lc) {
            screen_.fill(0, y, width_, 1, Style{rgb(ui.fg_primary), bg});
            continue;
        }
        if (line_numbers_) {
            char num[24];
            std::snprintf(num, sizeof num, "%*zu ", text_x_ - 1, line + 1);
            screen_.text(0, y, num,
                         Style{is_caret_line ? rgb(ui.gutter_active_fg) : rgb(ui.gutter_fg), line_bg}, text_x_);
        }

        const std::string text = d.get_line(line);
        const std::vector<Token>& toks = d.get_line_tokens(line);
        const size_t line_start = buf.line_to_offset(line);
        const size_t line_end = line_start + text.size();

        std::vector<std::pair<size_t, size_t>> sels;
        for (const Selection& c : cursors) {
            if (!c.empty() && c.start() <= line_end && c.end() > line_start) sels.emplace_back(c.start(), c.end());
        }
        std::vector<std::pair<size_t, size_t>> line_matches;
        std::pair<size_t, size_t> current_match{static_cast<size_t>(-1), 0};
        if (!b.matches.empty()) {
            auto it = std::lower_bound(b.matches.begin(), b.matches.end(), line_start,
                                       [](const SearchMatch& mm, size_t off) { return mm.end_offset <= off; });
            for (; it != b.matches.end() && it->start_offset <= line_end; ++it) {
                line_matches.emplace_back(it->start_offset, it->end_offset);
                if (it->start_offset == primary.start() && it->end_offset == primary.end()) {
                    current_match = {it->start_offset, it->end_offset};
                }
            }
        }

        size_t i = 0, vc = 0, ti = 0;
        while (i < text.size() && vc < vend) {
            size_t len = 1;
            char32_t cp = U' ';
            int w = 1;
            bool ctrl_pic = false;
            if (text[i] == '\t') {
                w = tab - static_cast<int>(vc % static_cast<size_t>(tab));
            } else {
                cp = utf8_decode_at(text, i, &len);
                w = cell_width(cp);
                if (cp < 0x20 || cp == 0x7F) {
                    cp = cp == 0x7F ? U'␡' : static_cast<char32_t>(0x2400 + cp);
                    w = 1;
                    ctrl_pic = true;
                }
            }
            while (ti < toks.size() && toks[ti].start + toks[ti].length <= i) ++ti;
            const TokenKind kind = (ti < toks.size() && toks[ti].start <= i) ? toks[ti].kind : TokenKind::Plain;
            Style s{rgb(syntax_color(T, kind)), line_bg, kAttrNone};
            const FontStyle fstyle = syntax_font_style(kind);
            if (fstyle == FontStyle::Italic || fstyle == FontStyle::BoldItalic) s.attrs |= kAttrItalic;
            if (fstyle == FontStyle::Bold || fstyle == FontStyle::BoldItalic) s.attrs |= kAttrBold;
            if (ctrl_pic) s.fg = rgb(ui.fg_muted);

            const size_t off = line_start + i;
            for (const auto& [ms, me] : line_matches) {
                if (off >= ms && off < me) {
                    s.bg = (ms == current_match.first && me == current_match.second) ? cur_match_bg : match_bg;
                    break;
                }
            }
            for (const auto& [ss, se] : sels) {
                if (off >= ss && off < se) {
                    s.bg = sel_bg;
                    break;
                }
            }
            if (bm.found && (off == bm.open_offset || off == bm.close_offset)) {
                s.bg = bracket_bg;
                s.attrs |= kAttrBold | kAttrUnderline;
            }

            if (w == 2 && text[i] != '\t') {
                if (vc >= b.left_col && vc + 1 < vend) {
                    screen_.put(text_x_ + static_cast<int>(vc - b.left_col), y, cp, s, clip);
                } else {
                    for (int k2 = 0; k2 < 2; ++k2) {
                        const size_t col = vc + static_cast<size_t>(k2);
                        if (col >= b.left_col && col < vend) {
                            screen_.put(text_x_ + static_cast<int>(col - b.left_col), y, U' ', s, clip);
                        }
                    }
                }
            } else {
                for (int k2 = 0; k2 < w; ++k2) {
                    const size_t col = vc + static_cast<size_t>(k2);
                    if (col < b.left_col || col >= vend) continue;
                    screen_.put(text_x_ + static_cast<int>(col - b.left_col), y, k2 == 0 ? cp : U' ', s, clip);
                }
            }
            vc += static_cast<size_t>(w);
            i += len;
        }
        // Selection that continues past the end of the line covers its newline.
        if (line + 1 < lc) {
            for (const auto& [ss, se] : sels) {
                if (ss <= line_end && se > line_end) {
                    const size_t endvc = utf8_byte_to_visual_col(text, text.size(), tab);
                    if (endvc >= b.left_col && endvc < vend) {
                        screen_.set_bg(text_x_ + static_cast<int>(endvc - b.left_col), y, sel_bg);
                    }
                    break;
                }
            }
        }
        // Secondary carets are drawn as inverted cells.
        for (const Selection& c : cursors) {
            if (c.head == primary.head && c.anchor == primary.anchor) continue;
            if (c.head < line_start || c.head > line_end) continue;
            const size_t cvc = utf8_byte_to_visual_col(text, c.head - line_start, tab);
            if (cvc < b.left_col || cvc >= vend) continue;
            const int cx = text_x_ + static_cast<int>(cvc - b.left_col);
            Style cs = screen_.cell(cx, y).style;
            cs.bg = rgb(ui.caret_secondary);
            cs.fg = bg;
            screen_.set_style(cx, y, cs);
        }
    }

    // Primary caret: the terminal's own cursor.
    if (!overlay_open() || prompt_ == PromptKind::None) {
        if (caret.line >= b.top_line && caret.line < b.top_line + static_cast<size_t>(edit_h_)) {
            const std::string text = d.get_line(caret.line);
            const size_t cvc = utf8_byte_to_visual_col(text, caret.col, tab);
            if (cvc >= b.left_col && cvc < vend) {
                screen_.set_cursor(text_x_ + static_cast<int>(cvc - b.left_col),
                                   edit_top_ + static_cast<int>(caret.line - b.top_line));
            }
        }
    }

    // Scrollbar
    const uint32_t track = over(ui.scrollbar_track, bg);
    const uint32_t thumb = over(ui.scrollbar_thumb.with_alpha(230), bg);
    screen_.fill(scrollbar_x_, edit_top_, 1, edit_h_, Style{rgb(ui.fg_muted), track});
    if (lc > static_cast<size_t>(edit_h_)) {
        const size_t max_top = lc - static_cast<size_t>(edit_h_);
        const int thumb_h = std::max(1, static_cast<int>(static_cast<double>(edit_h_) * edit_h_ / static_cast<double>(lc)));
        const int thumb_y = static_cast<int>(static_cast<double>(b.top_line) / static_cast<double>(max_top) *
                                             (edit_h_ - thumb_h) + 0.5);
        screen_.fill(scrollbar_x_, edit_top_ + thumb_y, 1, thumb_h, Style{rgb(ui.fg_muted), thumb});
        // Search matches as ticks in the scrollbar.
        if (!b.matches.empty()) {
            int last_row = -1;
            for (const SearchMatch& mm : b.matches) {
                const int row = static_cast<int>(static_cast<double>(mm.line) / static_cast<double>(lc) * edit_h_);
                if (row == last_row) continue;
                last_row = row;
                const int sy = edit_top_ + std::min(row, edit_h_ - 1);
                if (sy >= screen_.height()) continue;
                const Style ts = screen_.cell(scrollbar_x_, sy).style;
                screen_.put(scrollbar_x_, sy, U'▬', Style{rgb(ui.accent_orange), ts.bg});
            }
        }
    }
}

void TuiApp::draw_status() {
    if (status_y_ <= 0) return;
    const auto& ui = theme().ui;
    const uint32_t sbg = rgb(ui.status_bg);
    const Style base{rgb(ui.status_fg), sbg};
    const Style muted{rgb(ui.status_muted_fg), sbg};
    screen_.fill(0, status_y_, width_, 1, base);
    const Buffer& b = active();
    const Document& d = b.doc;
    const int y = status_y_;

    int x = screen_.text(0, y, " LOTION ", Style{rgb(ui.status_mode_fg), rgb(ui.status_mode_bg), kAttrBold});
    x += 1;
    {
        const int x0 = x;
        x = screen_.text(x, y, buffer_title(b), Style{rgb(ui.fg_primary), sbg, kAttrBold});
        if (d.is_dirty()) x = screen_.text(x, y, " ●", Style{rgb(ui.tab_modified_dot), sbg});
        hits_.push_back(Hit{x0, x, y, [this] { open_list(ListKind::Buffers); }});
    }
    x += 2;
    {
        const TextPosition pos = d.primary_position();
        const std::string text = d.get_line(pos.line);
        const size_t vcol = utf8_byte_to_visual_col(text, pos.col, d.tab_size());
        std::string lc = "Ln " + std::to_string(pos.line + 1) + ", Col " + std::to_string(vcol + 1);
        const int x0 = x;
        x = screen_.text(x, y, lc, base);
        hits_.push_back(Hit{x0, x, y, [this] { open_prompt(PromptKind::GotoLine); }});
        if (d.cursors().size() > 1) {
            x = screen_.text(x + 2, y, std::to_string(d.cursors().size()) + " cursors", Style{rgb(ui.accent_magenta), sbg});
        } else if (d.has_selection()) {
            const size_t bytes = d.total_selected_bytes();
            const Selection p = d.primary_cursor();
            const size_t lines = d.buffer().offset_to_line(p.end()) - d.buffer().offset_to_line(p.start()) + 1;
            std::string sel = "(" + std::to_string(bytes) + " selected";
            if (lines > 1) sel += ", " + std::to_string(lines) + " lines";
            sel += ")";
            x = screen_.text(x + 2, y, sel, muted);
        }
    }

    // Right-aligned clickable segments.
    struct Seg {
        std::string text;
        std::function<void()> action;
    };
    std::vector<Seg> segs;
    segs.push_back({(d.insert_spaces() ? "Spaces: " : "Tab Size: ") + std::to_string(d.tab_size()),
                    [this] { open_list(ListKind::Indent); }});
    segs.push_back({d.line_ending() == LineEnding::CRLF ? "CRLF" : "LF", [this] { open_list(ListKind::LineEnding); }});
    segs.push_back({std::string(d.encoding()), [this] { open_list(ListKind::Encoding); }});
    segs.push_back({std::string(language_name(d.language())), [this] { open_list(ListKind::Language); }});
    segs.push_back({std::string(theme_short(theme_variant_)), [this] { open_list(ListKind::Theme); }});
    int total = 0;
    for (const Seg& s : segs) total += text_width(s.text) + 3;
    int rx = width_ - total;
    if (rx <= x + 1) return; // not enough room
    for (const Seg& s : segs) {
        screen_.text(rx, y, " ", base);
        const int x0 = rx + 1;
        const bool lang = &s == &segs[3];
        const int x1 = screen_.text(x0, y, s.text, lang ? Style{rgb(language_accent_color(theme(), d.language())), sbg, kAttrBold} : base);
        hits_.push_back(Hit{x0 - 1, x1 + 1, y, s.action});
        screen_.text(x1, y, " ", base);
        screen_.put(x1 + 1, y, U'│', Style{rgb(ui.border), sbg});
        rx = x1 + 2;
    }
}

void TuiApp::draw_field(const TextField& f, int x, int w, const Style& style, bool focused) {
    if (w <= 0) return;
    screen_.fill(x, message_y_, w, 1, style);
    // Scroll so the cursor stays visible.
    const int cursor_w = text_width(std::string_view(f.text).substr(0, f.cursor));
    int scroll = focused ? prompt_field_scroll_ : 0;
    if (cursor_w - scroll >= w) scroll = cursor_w - w + 1;
    if (cursor_w < scroll) scroll = cursor_w;
    // Skip `scroll` cells of text.
    size_t i = 0;
    int skipped = 0;
    while (i < f.text.size() && skipped < scroll) {
        size_t len = 1;
        skipped += cell_width(utf8_decode_at(f.text, i, &len));
        i += len;
    }
    screen_.text(x, message_y_, std::string_view(f.text).substr(i), style, x + w);
    if (focused) {
        prompt_field_scroll_ = scroll;
        prompt_field_x_ = x;
        screen_.set_cursor(x + cursor_w - scroll, message_y_);
    }
}

void TuiApp::draw_message_line() {
    const auto& ui = theme().ui;
    const int y = message_y_;
    const uint32_t mbg = rgb(ui.chrome_bg);
    const Style base{rgb(ui.fg_secondary), mbg};
    const Style label{rgb(ui.accent_blue), mbg, kAttrBold};
    const Style field{rgb(ui.fg_primary), rgb(ui.find_input_bg)};
    screen_.fill(0, y, width_, 1, base);

    auto button = [&](int x, const std::string& text, bool active, std::function<void()> action) {
        const Style s = active ? Style{rgb(ui.status_pill_fg), rgb(ui.accent_blue), kAttrBold}
                               : Style{rgb(ui.fg_primary), rgb(ui.find_pill_bg)};
        const int x1 = screen_.text(x, y, " " + text + " ", s);
        hits_.push_back(Hit{x, x1, y, std::move(action)});
        return x1 + 1;
    };

    if (confirm_ != ConfirmKind::None) {
        const std::string name = confirm_buffer_ < buffers_.size() ? buffer_title(*buffers_[confirm_buffer_]) : "";
        int x = screen_.text(1, y, "Save changes to " + name + "?", Style{rgb(ui.accent_yellow), mbg, kAttrBold});
        x += 2;
        x = button(x, "Y Save", true, [this] { confirm_answer('y'); });
        x = button(x, "N Discard", false, [this] { confirm_answer('n'); });
        button(x, "C Cancel", false, [this] { confirm_answer('c'); });
        screen_.hide_cursor();
        return;
    }

    if (prompt_ == PromptKind::Find || prompt_ == PromptKind::Replace) {
        Buffer& b = active();
        // Right part: toggles, counter, buttons.
        std::string counter;
        if (!search_error_.empty()) {
            counter = "regex error";
        } else if (!find_field_.text.empty()) {
            const Selection p = b.doc.primary_cursor();
            size_t idx = 0;
            for (size_t i = 0; i < b.matches.size(); ++i) {
                if (b.matches[i].start_offset == p.start() && b.matches[i].end_offset == p.end()) {
                    idx = i + 1;
                    break;
                }
            }
            counter = b.matches.empty() ? "no results"
                                        : (idx ? std::to_string(idx) + " of " : "") + std::to_string(b.matches.size()) +
                                              (b.matches.size() >= 20000 ? "+" : "");
        }
        const bool repl = prompt_ == PromptKind::Replace;
        // Buttons " Aa " " W " " .* " " ↑ " " ↓ " (+1 gap each), the counter,
        // and " Replace " " All " in replace mode.
        const int right_w = 22 + 14 + (repl ? 10 + 6 : 0);
        const int avail = std::max(10, width_ - right_w);
        int x = 1;
        int find_w, repl_w = 0;
        if (repl) {
            find_w = (avail - 6 - 9) / 2;
            repl_w = avail - 6 - 9 - find_w;
        } else {
            find_w = avail - 7;
        }
        x = screen_.text(x, y, "Find ", label);
        find_field_x_ = x;
        find_field_w_ = find_w;
        draw_field(find_field_, x, find_w, field, !replace_focus_);
        x += find_w + 1;
        replace_field_x_ = -1;
        if (repl) {
            x = screen_.text(x, y, " Replace ", label);
            replace_field_x_ = x;
            replace_field_w_ = repl_w;
            draw_field(replace_field_, x, repl_w, field, replace_focus_);
            x += repl_w + 1;
        }
        x = button(x, "Aa", search_options_.case_sensitive, [this] {
            search_options_.case_sensitive = !search_options_.case_sensitive;
            find_incremental();
        });
        x = button(x, "W", search_options_.whole_word, [this] {
            search_options_.whole_word = !search_options_.whole_word;
            find_incremental();
        });
        x = button(x, ".*", search_options_.use_regex, [this] {
            search_options_.use_regex = !search_options_.use_regex;
            find_incremental();
        });
        x = button(x, "↑", false, [this] { find_step(true); });
        x = button(x, "↓", false, [this] { find_step(false); });
        if (repl) {
            x = button(x, "Replace", false, [this] { replace_one(); });
            x = button(x, "All", false, [this] { replace_all(); });
        }
        if (!counter.empty() && x < width_) {
            const bool bad = !search_error_.empty() || b.matches.empty();
            screen_.text(x, y, counter, Style{bad ? rgb(ui.find_no_match_fg) : rgb(ui.fg_muted), mbg});
        }
        return;
    }

    if (prompt_ != PromptKind::None) {
        const char* text = prompt_ == PromptKind::GotoLine ? "Go to line[:col] "
                           : prompt_ == PromptKind::SaveAs ? "Save as "
                                                           : "Open path ";
        const int x = screen_.text(1, y, text, label);
        const char* hint = (prompt_ == PromptKind::GotoLine) ? "  Enter go · Esc cancel" : "  Tab complete · Enter ok · Esc cancel";
        const int hint_w = text_width(hint);
        const int fw = std::max(5, width_ - x - hint_w - 1);
        draw_field(input_field_, x, fw, field, true);
        screen_.text(x + fw, y, hint, Style{rgb(ui.fg_muted), mbg});
        return;
    }

    if (!message_.empty()) {
        screen_.text(1, y, message_, Style{message_error_ ? rgb(ui.accent_red) : rgb(ui.fg_secondary), mbg,
                                           static_cast<uint8_t>(message_error_ ? kAttrBold : kAttrNone)});
        return;
    }

    // Idle: clickable key hints.
    struct HintDef {
        const char* key;
        const char* label;
        std::function<void()> action;
    };
    const HintDef hints[] = {
        {"^S", "Save", [this] { request_save(false); }},
        {"^O", "Open", [this] { open_list(ListKind::Files); }},
        {"^F", "Find", [this] { open_prompt(PromptKind::Find); }},
        {"^H", "Replace", [this] { open_prompt(PromptKind::Replace); }},
        {"^G", "Go to", [this] { open_prompt(PromptKind::GotoLine); }},
        {"^P", "Commands", [this] { open_list(ListKind::Commands); }},
        {"F1", "Help", [this] { help_open_ = true; help_scroll_ = 0; }},
        {"^Q", "Quit", [this] { request_quit(); }},
    };
    int x = 1;
    for (const HintDef& h : hints) {
        const int need = text_width(h.key) + text_width(h.label) + 3;
        if (x + need > width_) break;
        const int x0 = x;
        x = screen_.text(x, y, h.key, Style{rgb(ui.status_pill_fg), rgb(ui.accent_blue), kAttrBold});
        x = screen_.text(x + 1, y, h.label, base);
        hits_.push_back(Hit{x0, x, y, h.action});
        x += 2;
    }
}

void TuiApp::draw_list() {
    const auto& ui = theme().ui;
    const uint32_t pbg = rgb(ui.palette_bg);
    const int w = std::min(width_ - 2, std::max(30, std::min(90, width_ * 2 / 3)));
    const int x = std::max(0, (width_ - w) / 2);
    const int max_rows = std::max(1, std::min(16, edit_h_ - 3));
    const int n = static_cast<int>(list_items_.size());
    const int rows = std::max(1, std::min(max_rows, n));
    const int top = edit_top_;

    list_x_ = x;
    list_w_ = w;
    list_y_ = top + 1;
    list_rows_ = rows;
    if (list_selected_ >= n) list_selected_ = std::max(0, n - 1);
    if (list_selected_ < list_scroll_) list_scroll_ = list_selected_;
    if (list_selected_ >= list_scroll_ + rows) list_scroll_ = list_selected_ - rows + 1;
    list_scroll_ = std::max(0, std::min(list_scroll_, std::max(0, n - rows)));

    const char* title = "";
    switch (list_) {
        case ListKind::Commands: title = "Commands"; break;
        case ListKind::Files: title = "Open File"; break;
        case ListKind::Language: title = "Syntax"; break;
        case ListKind::Encoding: title = "Encoding"; break;
        case ListKind::Theme: title = "Theme"; break;
        case ListKind::Indent: title = "Indentation"; break;
        case ListKind::LineEnding: title = "Line Endings"; break;
        case ListKind::Buffers: title = "Buffers"; break;
        default: break;
    }

    // Query row
    const uint32_t ibg = rgb(ui.palette_input_bg);
    screen_.fill(x, top, w, 1, Style{rgb(ui.fg_primary), ibg});
    screen_.text(x + 1, top, "›", Style{rgb(ui.accent_blue), ibg, kAttrBold});
    const int title_w = text_width(title);
    const int qx = x + 3;
    const int qw = std::max(1, w - 3 - title_w - 2);
    // Reuse the prompt field renderer on this row.
    {
        const int cursor_w = text_width(std::string_view(list_query_.text).substr(0, list_query_.cursor));
        const int scroll = std::max(0, cursor_w - qw + 1);
        size_t i = 0;
        int skipped = 0;
        while (i < list_query_.text.size() && skipped < scroll) {
            size_t len = 1;
            skipped += cell_width(utf8_decode_at(list_query_.text, i, &len));
            i += len;
        }
        if (list_query_.text.empty()) {
            const char* ph = list_ == ListKind::Files ? "type to filter files, Tab for a path" : "type to filter";
            screen_.text(qx, top, ph, Style{rgb(ui.fg_muted), ibg, kAttrItalic}, qx + qw);
        } else {
            screen_.text(qx, top, std::string_view(list_query_.text).substr(i), Style{rgb(ui.fg_primary), ibg}, qx + qw);
        }
        screen_.set_cursor(qx + cursor_w - scroll, top);
    }
    screen_.text(x + w - title_w - 1, top, title, Style{rgb(ui.fg_muted), ibg});

    // Items
    for (int r = 0; r < rows; ++r) {
        const int yy = list_y_ + r;
        const int idx = list_scroll_ + r;
        const bool sel = idx == list_selected_;
        const uint32_t rbg = sel ? rgb(ui.palette_selected_bg) : pbg;
        screen_.fill(x, yy, w, 1, Style{rgb(ui.fg_primary), rbg});
        if (idx >= n) {
            if (n == 0) {
                const char* empty = (list_ == ListKind::Files && !list_query_.text.empty())
                                        ? "No match. Enter opens or creates this path."
                                        : "No matches";
                screen_.text(x + 3, yy, empty, Style{rgb(ui.fg_muted), pbg, kAttrItalic});
            }
            continue;
        }
        const ListItem& it = list_items_[static_cast<size_t>(idx)];
        if (sel) screen_.put(x, yy, U'▌', Style{rgb(ui.accent_blue), rbg});
        if (it.current) screen_.put(x + 1, yy, U'●', Style{rgb(ui.accent_green), rbg});
        const int detail_w = it.detail.empty() ? 0 : std::min(text_width(it.detail) + 1, w / 3);
        const int label_clip = x + w - detail_w - 1;
        int cx = x + 3;
        size_t bi = 0;
        size_t mi = 0;
        while (bi < it.label.size() && cx < label_clip) {
            size_t len = 1;
            const char32_t cp = utf8_decode_at(it.label, bi, &len);
            while (mi < it.matched.size() && it.matched[mi] < bi) ++mi;
            const bool hit = mi < it.matched.size() && it.matched[mi] == bi;
            const Style s = hit ? Style{rgb(ui.palette_match_fg), rbg, kAttrBold}
                                : Style{sel ? rgb(ui.fg_primary) : rgb(ui.fg_secondary), rbg};
            const int cw = screen_.put(cx, yy, cp, s, label_clip);
            if (cw == 0) break;
            cx += cw;
            bi += len;
        }
        if (detail_w > 0) {
            screen_.text(x + w - detail_w, yy, it.detail, Style{rgb(ui.fg_muted), rbg}, x + w - 1);
        }
    }
    // Footer
    const int fy = list_y_ + rows;
    if (fy < height_) {
        screen_.fill(x, fy, w, 1, Style{rgb(ui.fg_muted), pbg});
        std::string footer = "↑↓ move · Enter pick · Esc close";
        if (n > rows) footer += " · " + std::to_string(list_selected_ + 1) + "/" + std::to_string(n);
        screen_.text(x + 1, fy, footer, Style{rgb(ui.fg_muted), pbg}, x + w - 1);
    }
}

void TuiApp::draw_help() {
    const auto& ui = theme().ui;
    const uint32_t pbg = rgb(ui.palette_bg);
    const int n = static_cast<int>(std::size(kHelpLines));
    const int w = std::min(width_ - 2, 84);
    const int h = std::min(height_ - 2, n + 2);
    const int x = std::max(0, (width_ - w) / 2);
    const int y = std::max(0, (height_ - h) / 2);
    help_scroll_ = std::max(0, std::min(help_scroll_, n - (h - 2)));
    screen_.fill(x, y, w, h, Style{rgb(ui.fg_primary), pbg});
    for (int r = 0; r < h - 2; ++r) {
        const int idx = help_scroll_ + r;
        if (idx >= n) break;
        const std::string_view line = kHelpLines[idx];
        const bool heading = !line.empty() && line[0] != ' ';
        screen_.text(x + 2, y + 1 + r, line,
                     heading ? Style{rgb(ui.accent_blue), pbg, kAttrBold} : Style{rgb(ui.fg_secondary), pbg}, x + w - 1);
    }
    screen_.hide_cursor();
}

} // namespace lotion::tui
