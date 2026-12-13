// Tests for lotion-tui: the input parser, the screen diff and the editor
// itself, driven through a fake terminal with scripted key and mouse events.

#include "input_parser.hpp"
#include "screen.hpp"
#include "terminal.hpp"
#include "tui_app.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace lotion;
using namespace lotion::tui;
namespace fs = std::filesystem;

namespace {

int g_tests_run = 0;
int g_tests_failed = 0;

#define CHECK(expr)                                                                              \
    do {                                                                                         \
        if (!(expr)) {                                                                           \
            std::cerr << "  [FAIL] " << __FILE__ << ":" << __LINE__ << " -> " << #expr << "\n"; \
            ++g_tests_failed;                                                                    \
            return;                                                                              \
        }                                                                                        \
    } while (0)

#define CHECK_EQ(a, b)                                                                                    \
    do {                                                                                                  \
        const auto _va = (a);                                                                             \
        const auto _vb = (b);                                                                             \
        if (!(_va == _vb)) {                                                                              \
            std::cerr << "  [FAIL] " << __FILE__ << ":" << __LINE__ << " -> " << #a << " == " << #b      \
                      << "\n";                                                                            \
            ++g_tests_failed;                                                                             \
            return;                                                                                       \
        }                                                                                                 \
    } while (0)

void run_test(const char* name, void (*fn)()) {
    const int prev_fail = g_tests_failed;
    ++g_tests_run;
    fn();
    std::cout << (g_tests_failed == prev_fail ? "[PASS] " : "[FAIL] ") << name << "\n";
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

class FakeTerminal final : public Terminal {
public:
    bool start() override { return true; }
    void stop() override {}
    TermSize size() override { return TermSize{80, 24}; }
    void poll_events(int, std::vector<Event>&) override {}
    void write(std::string_view bytes) override { written.append(bytes); }
    bool truecolor() const override { return true; }
    bool set_clipboard(const std::string& s) override {
        clip = s;
        return true;
    }
    std::optional<std::string> get_clipboard() override { return clip; }

    std::string written;
    std::optional<std::string> clip;
};

struct TempDir {
    fs::path path;
    TempDir() {
        path = fs::temp_directory_path() /
               ("lotion_tui_tests_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string file(const std::string& name, const std::string& content) const {
        const fs::path p = path / name;
        std::ofstream(p, std::ios::binary) << content;
        return p.string();
    }
};

std::string read_file(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

Event key(Key k, Mods m = {}) { return Event::make_key(k, m); }
Event ch(char32_t c) { return Event::make_char(c); }
Event ctrl(char32_t c) {
    Mods m;
    m.ctrl = true;
    return Event::make_char(c, m);
}
Event alt(char32_t c) {
    Mods m;
    m.alt = true;
    return Event::make_char(c, m);
}
Event press(int x, int y, Mods m = {}, MouseButton b = MouseButton::Left) {
    return Event::make_mouse(b, MouseAction::Press, x, y, m);
}
Event release(int x, int y) { return Event::make_mouse(MouseButton::Left, MouseAction::Release, x, y); }
Event drag(int x, int y) { return Event::make_mouse(MouseButton::Left, MouseAction::Drag, x, y); }
Event wheel(bool down, int x = 10, int y = 5) {
    return Event::make_mouse(down ? MouseButton::WheelDown : MouseButton::WheelUp, MouseAction::Press, x, y);
}

void type(TuiApp& app, const std::string& s) {
    for (char c : s) app.handle_event(ch(static_cast<char32_t>(static_cast<unsigned char>(c))));
}

// Sends an event and redraws, as the real loop does (clickable regions are
// rebuilt on every frame).
void send(TuiApp& app, const Event& e) {
    app.handle_event(e);
    app.draw();
}

// Column where `needle` starts on screen row y, or -1.
int find_on_row(const Screen& s, int y, const std::string& needle) {
    std::u32string row;
    std::vector<int> cols;
    for (int x = 0; x < s.width(); ++x) {
        const char32_t c = s.cell(x, y).ch;
        if (c == 0) continue;
        row.push_back(c);
        cols.push_back(x);
    }
    std::u32string n;
    for (unsigned char c : needle) n.push_back(c); // ASCII needles only
    const size_t pos = row.find(n);
    return pos == std::u32string::npos ? -1 : cols[pos];
}

std::unique_ptr<TuiApp> make_app(FakeTerminal& term, std::vector<std::string> files, const std::string& wd = {}) {
    TuiOptions opts;
    opts.files = std::move(files);
    opts.working_dir = wd;
    auto app = std::make_unique<TuiApp>(term, opts);
    app->init(80, 24);
    app->draw();
    return app;
}

std::string doc_text(TuiApp& app) { return app.active().doc.buffer().text(); }

// ---------------------------------------------------------------------------
// Input parser
// ---------------------------------------------------------------------------

void test_parser_keys() {
    InputParser p;
    std::vector<Event> ev;
    p.feed("\x1b[A\x1b[1;5C\x1b[1;2D\x13\x1bx\x1b[3~\x1b[5;5~\x1bOP\x1b[Z\x7f\r\x1f", ev);
    CHECK_EQ(ev.size(), size_t(12));
    CHECK(ev[0].key.key == Key::Up && ev[0].key.mods.none());
    CHECK(ev[1].key.key == Key::Right && ev[1].key.mods.ctrl && !ev[1].key.mods.shift);
    CHECK(ev[2].key.key == Key::Left && ev[2].key.mods.shift);
    CHECK(ev[3].key.key == Key::Char && ev[3].key.ch == U's' && ev[3].key.mods.ctrl);
    CHECK(ev[4].key.key == Key::Char && ev[4].key.ch == U'x' && ev[4].key.mods.alt);
    CHECK(ev[5].key.key == Key::Delete);
    CHECK(ev[6].key.key == Key::PageUp && ev[6].key.mods.ctrl);
    CHECK(ev[7].key.key == Key::F1);
    CHECK(ev[8].key.key == Key::Tab && ev[8].key.mods.shift);
    CHECK(ev[9].key.key == Key::Backspace);
    CHECK(ev[10].key.key == Key::Enter);
    CHECK(ev[11].key.ch == U'/' && ev[11].key.mods.ctrl);

    // A lone Esc is held until input goes quiet.
    ev.clear();
    p.feed("\x1b", ev);
    CHECK(ev.empty());
    CHECK(p.has_pending());
    p.flush(ev);
    CHECK_EQ(ev.size(), size_t(1));
    CHECK(ev[0].key.key == Key::Escape);

    // A sequence split across reads still parses as one key.
    ev.clear();
    p.feed("\x1b[1;", ev);
    CHECK(ev.empty());
    p.feed("3B", ev);
    CHECK_EQ(ev.size(), size_t(1));
    CHECK(ev[0].key.key == Key::Down && ev[0].key.mods.alt);

    // UTF-8 split in the middle of a character.
    ev.clear();
    const std::string zh = "\xe4\xb8\xad"; // 中
    p.feed(zh.substr(0, 2), ev);
    CHECK(ev.empty());
    p.feed(zh.substr(2) + "\xc3\xa9", ev); // é
    CHECK_EQ(ev.size(), size_t(2));
    CHECK(ev[0].key.ch == U'中');
    CHECK(ev[1].key.ch == U'é');
}

void test_parser_mouse() {
    InputParser p;
    std::vector<Event> ev;
    p.feed("\x1b[<0;10;5M\x1b[<32;11;5M\x1b[<0;11;5m\x1b[<64;1;1M\x1b[<65;1;1M\x1b[<4;2;3M\x1b[<1;7;7M", ev);
    CHECK_EQ(ev.size(), size_t(7));
    CHECK(ev[0].mouse.button == MouseButton::Left && ev[0].mouse.action == MouseAction::Press);
    CHECK_EQ(ev[0].mouse.x, 9);
    CHECK_EQ(ev[0].mouse.y, 4);
    CHECK(ev[1].mouse.action == MouseAction::Drag && ev[1].mouse.x == 10);
    CHECK(ev[2].mouse.action == MouseAction::Release);
    CHECK(ev[3].mouse.button == MouseButton::WheelUp);
    CHECK(ev[4].mouse.button == MouseButton::WheelDown);
    CHECK(ev[5].mouse.mods.shift && ev[5].mouse.x == 1 && ev[5].mouse.y == 2);
    CHECK(ev[6].mouse.button == MouseButton::Middle);
}

void test_parser_paste() {
    InputParser p;
    std::vector<Event> ev;
    p.feed("\x1b[200~hello\n", ev);
    CHECK(ev.empty());
    p.feed("wor\x1b[20", ev); // terminator split across reads
    CHECK(ev.empty());
    p.feed("1~ld", ev);
    // "ld" after the paste is typed text.
    CHECK_EQ(ev.size(), size_t(3));
    CHECK(ev[0].type == Event::Type::Paste);
    CHECK_EQ(ev[0].paste, std::string("hello\nwor"));
    CHECK(ev[1].key.ch == U'l');
}

// ---------------------------------------------------------------------------
// Screen
// ---------------------------------------------------------------------------

void test_screen_wide_and_diff() {
    Screen s;
    s.resize(10, 2);
    const Style st{0xffffff, 0x000000};
    s.clear(st);
    const int end = s.text(0, 0, "a\xe4\xb8\xad" "b", st); // a中b
    CHECK_EQ(end, 4);
    CHECK(s.cell(1, 0).ch == U'中');
    CHECK(s.cell(2, 0).ch == 0);
    CHECK(s.cell(3, 0).ch == U'b');
    // A wide character that does not fit at the clip edge becomes a space.
    CHECK_EQ(s.put(9, 1, U'中', st), 1);
    CHECK(s.cell(9, 1).ch == U' ');

    const std::string first = s.flush(true);
    CHECK(first.find("\xe4\xb8\xad") != std::string::npos);
    CHECK(first.find("38;2;255;255;255") != std::string::npos);
    // Nothing changed: no cell is redrawn.
    const std::string second = s.flush(true);
    CHECK(second.find('a') == std::string::npos);
    // One cell changed: only it is redrawn, with 256-color fallback.
    s.put(5, 1, U'Z', Style{0xff0000, 0x000000});
    const std::string third = s.flush(false);
    CHECK(third.find('Z') != std::string::npos);
    CHECK(third.find("38;5;196") != std::string::npos);
    CHECK(third.find('b') == std::string::npos);
}

// ---------------------------------------------------------------------------
// Editor
// ---------------------------------------------------------------------------

void test_type_and_save_new_file() {
    TempDir tmp;
    FakeTerminal term;
    const std::string path = (tmp.path / "new.txt").string();
    auto app = make_app(term, {path});
    CHECK(!fs::exists(path));
    type(*app, "hello");
    app->handle_event(key(Key::Enter));
    type(*app, "world");
    send(*app, ctrl(U's'));
    CHECK_EQ(read_file(path), std::string("hello\nworld"));
    CHECK(!app->active().doc.is_dirty());
}

void test_click_places_caret_with_tabs_and_cjk() {
    TempDir tmp;
    FakeTerminal term;
    const std::string f = tmp.file("a.txt", "a\tb\xe4\xb8\xad" "c\nsecond line\n");
    auto app = make_app(term, {f});
    // 3 lines -> gutter " NNN " is 5 cells wide; text starts at x=5, row 1.
    // Visual columns: a=0, tab=1..3, b=4, 中=5..6, c=7
    send(*app, press(5 + 5, 1));
    send(*app, release(5 + 5, 1));
    CHECK_EQ(app->active().doc.primary_position().col, size_t(3)); // before 中
    send(*app, press(5 + 7, 1));
    send(*app, release(5 + 7, 1));
    CHECK_EQ(app->active().doc.primary_position().col, size_t(6)); // before c
    // Click past the end of a line lands at its end.
    send(*app, press(60, 2));
    send(*app, release(60, 2));
    CHECK_EQ(app->active().doc.primary_position().line, size_t(1));
    CHECK_EQ(app->active().doc.primary_position().col, size_t(11));
    // The CJK character occupies two cells on screen.
    CHECK(app->screen().cell(5 + 5, 1).ch == U'中');
    CHECK(app->screen().cell(5 + 6, 1).ch == 0);
}

void test_drag_double_and_triple_click() {
    TempDir tmp;
    FakeTerminal term;
    const std::string f = tmp.file("a.txt", "first line\nsecond line\nthird\n");
    auto app = make_app(term, {f});
    Document& d = app->active().doc;

    // Drag from the start of line 2 over "second".
    send(*app, press(5, 2));
    send(*app, drag(8, 2));
    send(*app, drag(11, 2));
    send(*app, release(11, 2));
    CHECK_EQ(d.selected_text(), std::string("second"));

    // Double-click a word.
    send(*app, press(7, 1));
    send(*app, release(7, 1));
    send(*app, press(7, 1));
    send(*app, release(7, 1));
    CHECK_EQ(d.selected_text(), std::string("first"));
    // Triple-click: the whole line including its newline.
    send(*app, press(7, 1));
    send(*app, release(7, 1));
    CHECK_EQ(d.selected_text(), std::string("first line\n"));

    // Shift+click extends from the anchor.
    send(*app, press(30, 9)); // empty area below the text: end of file
    send(*app, release(30, 9));
    Mods sh;
    sh.shift = true;
    send(*app, press(5, 3, sh));
    send(*app, release(5, 3));
    CHECK_EQ(d.selected_text(), std::string("third\n"));

    // Gutter click selects a line; Alt+click adds a cursor.
    send(*app, press(1, 2));
    send(*app, release(1, 2));
    CHECK_EQ(d.selected_text(), std::string("second line\n"));
    send(*app, press(6, 1));
    send(*app, release(6, 1));
    Mods a;
    a.alt = true;
    send(*app, press(6, 3, a));
    CHECK_EQ(d.cursors().size(), size_t(2));
    type(*app, "X");
    CHECK_EQ(doc_text(*app), std::string("fXirst line\nsecond line\ntXhird\n"));
}

void test_wheel_scroll_and_scrollbar() {
    TempDir tmp;
    FakeTerminal term;
    std::string big;
    for (int i = 1; i <= 200; ++i) big += "line " + std::to_string(i) + "\n";
    const std::string f = tmp.file("big.txt", big);
    auto app = make_app(term, {f});
    send(*app, wheel(true));
    CHECK_EQ(app->active().top_line, size_t(3));
    send(*app, wheel(true));
    send(*app, wheel(false));
    CHECK_EQ(app->active().top_line, size_t(3));
    // The caret did not move.
    CHECK_EQ(app->active().doc.primary_position().line, size_t(0));
    // Clicking the bottom of the scrollbar jumps to the end.
    send(*app, press(79, 21));
    send(*app, release(79, 21));
    CHECK_EQ(app->active().top_line, size_t(201 - 21));
    // Row 1 now shows line 181.
    CHECK(app->screen().row_text(1).find("181") != std::string::npos);
}

void test_tabs_click_and_close() {
    TempDir tmp;
    FakeTerminal term;
    const std::string a = tmp.file("alpha.txt", "A");
    const std::string b = tmp.file("beta.txt", "B");
    auto app = make_app(term, {a, b});
    CHECK_EQ(app->buffer_count(), size_t(2));
    CHECK_EQ(app->active_index(), size_t(0));
    const int bx = find_on_row(app->screen(), 0, "beta.txt");
    CHECK(bx > 0);
    send(*app, press(bx + 1, 0));
    send(*app, release(bx + 1, 0));
    CHECK_EQ(app->active_index(), size_t(1));
    CHECK_EQ(doc_text(*app), std::string("B"));
    // Middle-click the first tab closes it.
    const int ax = find_on_row(app->screen(), 0, "alpha.txt");
    send(*app, press(ax, 0, {}, MouseButton::Middle));
    CHECK_EQ(app->buffer_count(), size_t(1));
    CHECK_EQ(doc_text(*app), std::string("B"));
    // The + button opens a new buffer.
    const int plus = find_on_row(app->screen(), 0, "+");
    CHECK(plus > 0);
    send(*app, press(plus, 0));
    CHECK_EQ(app->buffer_count(), size_t(2));
}

void test_find_replace_undo() {
    FakeTerminal term;
    auto app = make_app(term, {});
    type(*app, "foo bar foo");
    send(*app, ctrl(U'f'));
    CHECK(app->overlay_open());
    type(*app, "bar");
    app->draw();
    CHECK_EQ(app->active().doc.selected_text(), std::string("bar"));
    // Match counter shows on the prompt line.
    CHECK(app->screen().row_text(23).find("1 of 1") != std::string::npos);
    send(*app, key(Key::Escape));
    CHECK(!app->overlay_open());

    send(*app, ctrl(U'h'));
    // Replace the find query with "foo".
    send(*app, ctrl(U'u'));
    type(*app, "foo");
    send(*app, key(Key::Tab));
    type(*app, "baz");
    send(*app, alt(U'a'));
    CHECK_EQ(doc_text(*app), std::string("baz bar baz"));
    send(*app, ctrl(U'z'));
    CHECK_EQ(doc_text(*app), std::string("foo bar foo"));
    send(*app, ctrl(U'y'));
    CHECK_EQ(doc_text(*app), std::string("baz bar baz"));
}

void test_quit_prompts_for_unsaved() {
    FakeTerminal term;
    auto app = make_app(term, {});
    send(*app, ctrl(U'q'));
    CHECK(app->quit_requested()); // nothing unsaved: quits at once

    auto app2 = make_app(term, {});
    type(*app2, "draft");
    send(*app2, ctrl(U'q'));
    CHECK(!app2->quit_requested());
    CHECK(app2->screen().row_text(23).find("Save changes") != std::string::npos);
    send(*app2, ch(U'c'));
    CHECK(!app2->quit_requested());
    CHECK_EQ(doc_text(*app2), std::string("draft"));
    send(*app2, ctrl(U'q'));
    // Click the Discard button.
    const int nx = find_on_row(app2->screen(), 23, "N Discard");
    CHECK(nx > 0);
    send(*app2, press(nx + 2, 23));
    CHECK(app2->quit_requested());
}

void test_status_bar_and_palette() {
    FakeTerminal term;
    auto app = make_app(term, {});
    // Click the language segment on the status bar.
    const int lx = find_on_row(app->screen(), 22, "Plain Text");
    CHECK(lx > 0);
    send(*app, press(lx + 1, 22));
    CHECK(app->overlay_open());
    type(*app, "python");
    send(*app, key(Key::Enter));
    CHECK(!app->overlay_open());
    CHECK(app->active().doc.language() == LanguageId::Python);

    // Command palette: toggle comment on the current line.
    type(*app, "x = 1");
    send(*app, ctrl(U'p'));
    type(*app, "toggle comment");
    send(*app, key(Key::Enter));
    CHECK_EQ(doc_text(*app), std::string("# x = 1"));

    // Click a palette row.
    send(*app, ctrl(U'p'));
    type(*app, "select all");
    app->draw();
    const int row_y = 2; // first item row under the query line
    const int ix = find_on_row(app->screen(), row_y, "Select All");
    CHECK(ix > 0);
    send(*app, press(ix, row_y));
    CHECK(!app->overlay_open());
    CHECK_EQ(app->active().doc.selected_text(), std::string("# x = 1"));
}

void test_clipboard_and_lines() {
    FakeTerminal term;
    auto app = make_app(term, {});
    type(*app, "one");
    send(*app, key(Key::Enter));
    type(*app, "two");
    // Copy with no selection copies the line.
    send(*app, ctrl(U'c'));
    CHECK_EQ(term.clip.value_or(""), std::string("two\n"));
    send(*app, ctrl(U'k'));
    CHECK_EQ(doc_text(*app), std::string("one\n"));
    send(*app, alt(U'd'));
    // Alt+Up moves a line; paste inserts text.
    send(*app, key(Key::Home, Mods{false, false, true}));
    send(*app, key(Key::End));
    send(*app, ctrl(U'v'));
    CHECK(doc_text(*app).find("onetwo") != std::string::npos);
    // Bracketed paste goes in as one undo step.
    send(*app, Event::make_paste("A\nB"));
    const std::string after = doc_text(*app);
    CHECK(after.find("A\nB") != std::string::npos);
    send(*app, ctrl(U'z'));
    CHECK(doc_text(*app).find("A\nB") == std::string::npos);
}

void test_goto_line_and_resize() {
    TempDir tmp;
    FakeTerminal term;
    std::string big;
    for (int i = 1; i <= 100; ++i) big += "row " + std::to_string(i) + "\n";
    const std::string f = tmp.file("rows.txt", big);
    auto app = make_app(term, {f});
    send(*app, ctrl(U'g'));
    type(*app, "50:3");
    send(*app, key(Key::Enter));
    CHECK_EQ(app->active().doc.primary_position().line, size_t(49));
    CHECK_EQ(app->active().doc.primary_position().col, size_t(2));
    // Resize to something tiny and back: nothing crashes, caret stays visible.
    send(*app, Event::make_resize(20, 5));
    CHECK_EQ(app->screen().width(), 20);
    const Buffer& b = app->active();
    CHECK(b.top_line <= 49 && 49 < b.top_line + 2);
    send(*app, Event::make_resize(120, 40));
    CHECK_EQ(app->screen().height(), 40);
}

void test_open_file_picker() {
    TempDir tmp;
    FakeTerminal term;
    tmp.file("readme.md", "# hi");
    fs::create_directories(tmp.path / "src");
    tmp.file("src/main.cpp", "int main() {}");
    auto app = make_app(term, {}, tmp.path.string());
    send(*app, ctrl(U'o'));
    type(*app, "maincpp");
    send(*app, key(Key::Enter));
    CHECK_EQ(app->active().doc.display_name(), std::string("main.cpp"));
    CHECK(app->active().doc.language() == LanguageId::Cpp);
    // A name that matches nothing creates a new file buffer at that path.
    send(*app, ctrl(U'o'));
    type(*app, "zzz_new.txt");
    send(*app, key(Key::Enter));
    CHECK_EQ(app->active().doc.display_name(), std::string("zzz_new.txt"));
    type(*app, "ok");
    send(*app, ctrl(U's'));
    CHECK_EQ(read_file((tmp.path / "zzz_new.txt").string()), std::string("ok"));
}

void test_tiny_terminal_and_bounds() {
    // Review finding: on a 1-row terminal the editor row lies below the
    // screen, and the scrollbar marks read past the cell array.
    TempDir tmp;
    FakeTerminal term;
    std::string big;
    for (int i = 0; i < 300; ++i) big += "needle line " + std::to_string(i) + "\n";
    const std::string f = tmp.file("big.txt", big);
    auto app = make_app(term, {f});
    send(*app, ctrl(U'f'));
    type(*app, "needle");
    send(*app, key(Key::Escape));
    // Several cursors on the visible line, so secondary carets are drawn.
    send(*app, ctrl(U'd'));
    send(*app, ctrl(U'd'));
    for (int h = 1; h <= 4; ++h) {
        for (int w : {1, 2, 10, 80}) {
            send(*app, Event::make_resize(w, h));
            CHECK_EQ(app->screen().height(), h);
            CHECK_EQ(app->screen().width(), w);
            send(*app, wheel(true, 0, 0));
            send(*app, press(w - 1, h - 1));
            send(*app, release(w - 1, h - 1));
        }
    }
    const Cell& outside = app->screen().cell(500, 500);
    CHECK(outside.ch == U' ');
    CHECK(app->screen().cell(-1, -1).ch == U' ');

    // Review finding: digit runs in escape sequences overflowed an int.
    InputParser p;
    std::vector<Event> ev;
    p.feed("\x1b[99999999999999999999u\x1b[<99999999999999;99999999999;9999999999M\x1b[A", ev);
    CHECK(!ev.empty());
    CHECK(ev.back().key.key == Key::Up);
}

} // namespace

int main() {
    std::cout << "=== Lotion TUI Tests ===\n";
    run_test("Input parser: keys, modifiers, Esc, split sequences, UTF-8", test_parser_keys);
    run_test("Input parser: SGR mouse", test_parser_mouse);
    run_test("Input parser: bracketed paste", test_parser_paste);
    run_test("Screen: wide characters and minimal diffs", test_screen_wide_and_diff);
    run_test("Editor: type and save a new file", test_type_and_save_new_file);
    run_test("Mouse: click places caret (tabs, CJK, past end)", test_click_places_caret_with_tabs_and_cjk);
    run_test("Mouse: drag, double/triple click, shift/alt click, gutter", test_drag_double_and_triple_click);
    run_test("Mouse: wheel scroll and scrollbar", test_wheel_scroll_and_scrollbar);
    run_test("Mouse: tab bar switch, middle-click close, new", test_tabs_click_and_close);
    run_test("Find, replace all, undo/redo", test_find_replace_undo);
    run_test("Quit asks about unsaved changes", test_quit_prompts_for_unsaved);
    run_test("Status bar click and command palette", test_status_bar_and_palette);
    run_test("Clipboard, line operations, bracketed paste", test_clipboard_and_lines);
    run_test("Go to line and resize", test_goto_line_and_resize);
    run_test("Open file picker and new files", test_open_file_picker);
    run_test("Tiny terminals, screen bounds, huge escape numbers", test_tiny_terminal_and_bounds);
    std::cout << "=== Summary: " << (g_tests_run - g_tests_failed) << "/" << g_tests_run << " passed ===\n";
    return g_tests_failed == 0 ? 0 : 1;
}
