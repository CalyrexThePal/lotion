#include "lotion/document.hpp"
#include "lotion/piece_table.hpp"
#include "lotion/search.hpp"
#include "lotion/syntax.hpp"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace lotion;

namespace {

int g_tests_run = 0;
int g_tests_failed = 0;

#define CHECK(expr)                                                                               \
    do {                                                                                          \
        if (!(expr)) {                                                                            \
            std::cerr << "  [FAIL] " << __FILE__ << ":" << __LINE__ << " -> " << #expr << "\n";  \
            ++g_tests_failed;                                                                     \
            return;                                                                               \
        }                                                                                         \
    } while (0)

#define CHECK_EQ(a, b)                                                                            \
    do {                                                                                          \
        const auto _va = (a);                                                                     \
        const auto _vb = (b);                                                                     \
        if (!(_va == _vb)) {                                                                      \
            std::cerr << "  [FAIL] " << __FILE__ << ":" << __LINE__ << " -> " << #a << " == "    \
                      << #b << "\n";                                                              \
            ++g_tests_failed;                                                                     \
            return;                                                                               \
        }                                                                                         \
    } while (0)

void run_test(const char* name, void (*fn)()) {
    const int prev_fail = g_tests_failed;
    ++g_tests_run;
    fn();
    if (g_tests_failed == prev_fail) {
        std::cout << "[PASS] " << name << "\n";
    } else {
        std::cout << "[FAIL] " << name << "\n";
    }
}

bool has_token(const std::vector<Token>& tokens,
               std::string_view line,
               std::string_view expected_text,
               TokenKind expected_kind) {
    for (const auto& t : tokens) {
        if (t.kind == expected_kind && t.start + t.length <= line.size() &&
            line.substr(t.start, t.length) == expected_text) {
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// 1. PieceTable Tests
// ---------------------------------------------------------------------------

void test_piece_table_basics() {
    PieceTable pt;
    CHECK(pt.empty());
    CHECK_EQ(pt.size(), 0u);
    CHECK_EQ(pt.line_count(), 1u);
    CHECK_EQ(pt.get_line(0), std::string(""));
    CHECK_EQ(pt.line_to_offset(0), 0u);
    CHECK_EQ(pt.offset_to_line(0), 0u);

    pt.reset("alpha\nbeta\ngamma");
    CHECK_EQ(pt.line_count(), 3u);
    CHECK_EQ(pt.get_line(0), std::string("alpha"));
    CHECK_EQ(pt.get_line(1), std::string("beta"));
    CHECK_EQ(pt.get_line(2), std::string("gamma"));
    CHECK_EQ(pt.line_to_offset(0), 0u);
    CHECK_EQ(pt.line_to_offset(1), 6u);
    CHECK_EQ(pt.line_to_offset(2), 11u);
    CHECK_EQ(pt.offset_to_line(0), 0u);
    CHECK_EQ(pt.offset_to_line(5), 0u); // '\n' stays on line 0
    CHECK_EQ(pt.offset_to_line(6), 1u); // 'b' starts line 1
    CHECK_EQ(pt.offset_to_line(11), 2u);
    CHECK_EQ(pt.offset_to_position(8), (TextPosition{1, 2}));
    CHECK_EQ(pt.position_to_offset(TextPosition{1, 2}), 8u);

    // Insert in middle, beginning, end
    pt.insert(6, "hello ");
    CHECK_EQ(pt.get_line(1), std::string("hello beta"));
    pt.insert(0, "000\n");
    CHECK_EQ(pt.line_count(), 4u);
    CHECK_EQ(pt.get_line(0), std::string("000"));
    CHECK_EQ(pt.get_line(2), std::string("hello beta"));

    // Erase across newline boundary
    pt.erase(3, 7); // removes "\nalpha\n"
    CHECK_EQ(pt.line_count(), 2u);
    CHECK_EQ(pt.get_line(0), std::string("000hello beta"));
    CHECK_EQ(pt.get_line(1), std::string("gamma"));
}

void test_piece_table_utf8_and_crlf() {
    // UTF-8 navigation & visual column helpers
    const std::string utf8 = "a\xC3\xA9\xE4\xB8\xAD\xF0\x9F\x9A\x80"; // "aé中🚀" (1+2+3+4 = 10 bytes)
    CHECK_EQ(utf8.size(), 10u);
    CHECK_EQ(utf8_codepoint_count(utf8), 4u);
    CHECK_EQ(utf8_next_char(utf8, 0), 1u);
    CHECK_EQ(utf8_next_char(utf8, 1), 3u);
    CHECK_EQ(utf8_next_char(utf8, 3), 6u);
    CHECK_EQ(utf8_next_char(utf8, 6), 10u);
    CHECK_EQ(utf8_prev_char(utf8, 10), 6u);
    CHECK_EQ(utf8_prev_char(utf8, 6), 3u);
    CHECK_EQ(utf8_prev_char(utf8, 3), 1u);
    CHECK_EQ(utf8_prev_char(utf8, 1), 0u);

    const std::string tabbed = "\tab";
    CHECK_EQ(utf8_byte_to_visual_col(tabbed, 1, 4), 4u);
    CHECK_EQ(utf8_byte_to_visual_col(tabbed, 3, 4), 6u);
    CHECK_EQ(utf8_visual_col_to_byte(tabbed, 4, 4), 1u);
    CHECK_EQ(utf8_visual_col_to_byte(tabbed, 5, 4), 2u);

    // CRLF detection & conversion
    PieceTable pt("one\r\ntwo\r\nthree");
    CHECK_EQ(pt.line_ending(), LineEnding::CRLF);
    CHECK_EQ(pt.line_count(), 3u);
    CHECK_EQ(pt.get_line(0), std::string("one"));
    CHECK_EQ(pt.get_line(1), std::string("two"));
    CHECK_EQ(pt.get_line(2), std::string("three"));
    CHECK_EQ(pt.get_line_raw(0), std::string("one\r\n"));

    pt.convert_line_endings(LineEnding::LF);
    CHECK_EQ(pt.line_ending(), LineEnding::LF);
    CHECK_EQ(pt.text(), std::string("one\ntwo\nthree"));

    pt.convert_line_endings(LineEnding::CRLF);
    CHECK_EQ(pt.line_ending(), LineEnding::CRLF);
    CHECK_EQ(pt.text(), std::string("one\r\ntwo\r\nthree"));

    CHECK(pt.undo());
    CHECK_EQ(pt.text(), std::string("one\ntwo\nthree"));
}

void test_piece_table_undo_coalescing_and_stress() {
    PieceTable pt("hello");
    // Coalesced typing: " world"
    pt.insert(5, " ");
    pt.insert(6, "w");
    pt.insert(7, "o");
    pt.insert(8, "r");
    pt.insert(9, "l");
    pt.insert(10, "d");
    CHECK_EQ(pt.text(), std::string("hello world"));
    // " " broke coalescing before "world", so we expect 2 undo groups (" " and "world")
    CHECK_EQ(pt.undo_depth(), 2u);

    std::vector<CursorState> cs;
    CHECK(pt.undo(&cs));
    CHECK_EQ(pt.text(), std::string("hello "));
    CHECK(!cs.empty());
    CHECK_EQ(cs[0].head, 6u);

    CHECK(pt.undo(&cs));
    CHECK_EQ(pt.text(), std::string("hello"));
    CHECK(pt.redo(&cs));
    CHECK_EQ(pt.text(), std::string("hello "));
    CHECK(pt.redo(&cs));
    CHECK_EQ(pt.text(), std::string("hello world"));

    // Randomized stress test against std::string oracle
    std::mt19937 rng(42);
    std::string ref = "line0\nline1\nline2\n";
    PieceTable stress(ref);
    std::vector<std::string> history;
    history.push_back(ref);

    for (int step = 0; step < 300; ++step) {
        stress.break_undo_coalescing();
        const int op = static_cast<int>(rng() % 3);
        if (op == 0 || ref.empty()) {
            const size_t pos = rng() % (ref.size() + 1);
            const char* snippets[] = {"abc", "\n", "xyz\n123", "\r\n", "!"};
            const std::string s = snippets[rng() % 5];
            ref.insert(pos, s);
            stress.insert(pos, s);
            history.push_back(ref);
        } else if (op == 1) {
            const size_t pos = rng() % ref.size();
            const size_t len = std::min<size_t>((rng() % 12) + 1, ref.size() - pos);
            ref.erase(pos, len);
            stress.erase(pos, len);
            history.push_back(ref);
        } else {
            const size_t pos = rng() % ref.size();
            const size_t len = std::min<size_t>((rng() % 8) + 1, ref.size() - pos);
            ref.replace(pos, len, "R\nP");
            stress.replace(pos, len, "R\nP");
            history.push_back(ref);
        }

        CHECK_EQ(stress.size(), ref.size());
        if (step % 25 == 0) {
            CHECK_EQ(stress.text(), ref);
            // Verify every line offset & content
            size_t line_idx = 0;
            size_t cur = 0;
            while (cur <= ref.size()) {
                CHECK_EQ(stress.line_to_offset(line_idx), cur);
                size_t nl = ref.find('\n', cur);
                std::string expected_line =
                    (nl == std::string::npos) ? ref.substr(cur) : ref.substr(cur, nl - cur);
                if (!expected_line.empty() && expected_line.back() == '\r') {
                    expected_line.pop_back();
                }
                CHECK_EQ(stress.get_line(line_idx), expected_line);
                if (nl == std::string::npos) break;
                cur = nl + 1;
                ++line_idx;
            }
            CHECK_EQ(stress.line_count(), line_idx + 1);
        }
    }

    // Undo all the way back to initial state
    while (history.size() > 1) {
        CHECK(stress.undo());
        history.pop_back();
        CHECK_EQ(stress.text(), history.back());
    }
    CHECK(!stress.can_undo());
}

// ---------------------------------------------------------------------------
// 2. Document & Multi-cursor Tests
// ---------------------------------------------------------------------------

void test_document_file_io_and_dirty() {
    const auto tmp = std::filesystem::temp_directory_path() / "lotion_core_test_io.cpp";
    const std::string path = tmp.string();

    Document doc("int main() {\n    return 0;\n}\n", "test.cpp", LanguageId::Cpp);
    CHECK(!doc.is_dirty());
    CHECK(doc.save_to_file(path));
    CHECK(!doc.is_dirty());

    Document loaded;
    CHECK(loaded.load_from_file(path));
    CHECK_EQ(loaded.display_name(), std::string("lotion_core_test_io.cpp"));
    CHECK_EQ(loaded.language(), LanguageId::Cpp);
    CHECK(!loaded.is_dirty());
    CHECK(loaded.load_time_ms() >= 0.0);
    CHECK_EQ(loaded.buffer().text(), doc.buffer().text());

    loaded.insert_text("// header\n");
    CHECK(loaded.is_dirty());
    CHECK(loaded.undo());
    CHECK(!loaded.is_dirty()); // Back to saved revision!

    std::error_code ec;
    std::filesystem::remove(tmp, ec);
}

void test_document_multicursor_and_editing() {
    Document doc("foo = 1\nbar = 2\nfoo = 3\nfoo = 4", "demo.py", LanguageId::Python);

    // Sublime Ctrl+D: select word under caret, then next occurrences
    doc.set_cursor(1); // inside first "foo"
    CHECK(doc.select_next_occurrence());
    CHECK_EQ(doc.cursors().size(), 1u);
    CHECK_EQ(doc.selected_text(), std::string("foo"));

    CHECK(doc.select_next_occurrence());
    CHECK_EQ(doc.cursors().size(), 2u);
    CHECK(doc.select_next_occurrence());
    CHECK_EQ(doc.cursors().size(), 3u);
    CHECK(!doc.select_next_occurrence()); // all 3 already selected

    // Rename all 3 occurrences simultaneously!
    doc.insert_text("qux");
    CHECK_EQ(doc.buffer().text(), std::string("qux = 1\nbar = 2\nqux = 3\nqux = 4"));

    // Atomic undo restores all 3 occurrences + cursors
    CHECK(doc.undo());
    CHECK_EQ(doc.buffer().text(), std::string("foo = 1\nbar = 2\nfoo = 3\nfoo = 4"));
    CHECK_EQ(doc.cursors().size(), 3u);

    // Toggle line comment (Python '#')
    doc.set_cursor(0);
    doc.toggle_line_comment();
    CHECK_EQ(doc.get_line(0), std::string("# foo = 1"));
    doc.toggle_line_comment();
    CHECK_EQ(doc.get_line(0), std::string("foo = 1"));

    // Duplicate line
    doc.set_cursor(0);
    doc.duplicate_line();
    CHECK_EQ(doc.line_count(), 5u);
    CHECK_EQ(doc.get_line(0), std::string("foo = 1"));
    CHECK_EQ(doc.get_line(1), std::string("foo = 1"));

    // Move lines down & up
    doc.set_cursor(0);
    doc.move_lines_down();
    CHECK_EQ(doc.get_line(1), std::string("foo = 1"));
    doc.set_cursor(doc.buffer().line_to_offset(2)); // "bar = 2"
    doc.move_lines_up();
    CHECK_EQ(doc.get_line(1), std::string("bar = 2"));
    doc.move_lines_down();
    CHECK_EQ(doc.get_line(2), std::string("bar = 2"));

    // Auto-close brackets, wrap selection, skip-over, auto-indent, pair-backspace
    Document code("", "main.cpp", LanguageId::Cpp);
    code.insert_text("void f", false);
    code.insert_text("(", true); // inserts "()" with caret in middle
    CHECK_EQ(code.buffer().text(), std::string("void f()"));
    CHECK_EQ(code.primary_cursor().head, 7u);
    code.insert_text(")", true); // skips over existing ')'
    CHECK_EQ(code.buffer().text(), std::string("void f()"));
    CHECK_EQ(code.primary_cursor().head, 8u);
    code.insert_text(" ", false);
    code.insert_text("{", true); // inserts "{}"
    CHECK_EQ(code.buffer().text(), std::string("void f() {}"));
    code.insert_newline(true);   // expands braces with auto-indent!
    CHECK_EQ(code.line_count(), 3u);
    CHECK_EQ(code.get_line(0), std::string("void f() {"));
    CHECK_EQ(code.get_line(1), std::string("    "));
    CHECK_EQ(code.get_line(2), std::string("}"));

    // Matching bracket finder
    const BracketMatch bm = code.find_matching_bracket_at(9); // '{' at offset 9
    CHECK(bm.found);
    CHECK_EQ(bm.open_offset, 9u);
    CHECK_EQ(bm.close_pos.line, 2u);

    // Wrap selection with auto_close
    Document wrap("hello", "a.txt", LanguageId::PlainText);
    wrap.select_all();
    wrap.insert_text("(", true);
    CHECK_EQ(wrap.buffer().text(), std::string("(hello)"));

    // Pair backspace
    Document bp("", "a.txt", LanguageId::PlainText);
    bp.insert_text("[", true);
    CHECK_EQ(bp.buffer().text(), std::string("[]"));
    bp.backspace(false);
    CHECK_EQ(bp.buffer().text(), std::string(""));

    // Multi-cursor paste distribution
    Document mc("a\nb\nc", "a.txt", LanguageId::PlainText);
    mc.set_cursor(1);
    mc.add_cursor(3);
    mc.add_cursor(5);
    mc.paste_text("1\n2\n3");
    CHECK_EQ(mc.buffer().text(), std::string("a1\nb2\nc3"));
}

// ---------------------------------------------------------------------------
// 3. SyntaxHighlighter Tests
// ---------------------------------------------------------------------------

void test_syntax_highlighting() {
    // Auto-detection
    CHECK_EQ(detect_language("src/main.cpp"), LanguageId::Cpp);
    CHECK_EQ(detect_language("include/a.h"), LanguageId::C);
    CHECK_EQ(detect_language("script.py"), LanguageId::Python);
    CHECK_EQ(detect_language("app.tsx"), LanguageId::TypeScript);
    CHECK_EQ(detect_language("bundle.js"), LanguageId::JavaScript);
    CHECK_EQ(detect_language("settings.json"), LanguageId::Json);
    CHECK_EQ(detect_language("README.md"), LanguageId::Markdown);
    CHECK_EQ(detect_language("lib.rs"), LanguageId::Rust);
    CHECK_EQ(detect_language("index.html"), LanguageId::Html);
    CHECK_EQ(detect_language("style.css"), LanguageId::Css);
    CHECK_EQ(detect_language("build.sh"), LanguageId::Shell);
    CHECK_EQ(detect_language("CMakeLists.txt"), LanguageId::CMake);

    // C++ including multiline block comment + incremental invalidation
    Document cpp(
        "#include <vector>\n"
        "/* start comment\n"
        "   still comment\n"
        "   end comment */\n"
        "int compute(int x) {\n"
        "    if (x > 42) return true;\n"
        "    return false; // trailing\n"
        "}\n",
        "test.cpp", LanguageId::Cpp);

    {
        const auto& t0 = cpp.get_line_tokens(0);
        CHECK(has_token(t0, cpp.get_line(0), "#include", TokenKind::Preprocessor));
        CHECK(has_token(t0, cpp.get_line(0), "<vector>", TokenKind::String));

        const auto& t2 = cpp.get_line_tokens(2);
        CHECK(has_token(t2, cpp.get_line(2), "   still comment", TokenKind::Comment));

        const auto& t4 = cpp.get_line_tokens(4);
        CHECK(has_token(t4, cpp.get_line(4), "int", TokenKind::Type));
        CHECK(has_token(t4, cpp.get_line(4), "compute", TokenKind::Function));

        const auto& t5 = cpp.get_line_tokens(5);
        CHECK(has_token(t5, cpp.get_line(5), "if", TokenKind::ControlFlow));
        CHECK(has_token(t5, cpp.get_line(5), "42", TokenKind::Number));
        CHECK(has_token(t5, cpp.get_line(5), "true", TokenKind::Constant));
    }

    // Remove closing "*/" on line 3 -> line 4 must incrementally become Comment!
    const size_t close_pos = cpp.buffer().text().find("*/");
    CHECK(close_pos != std::string::npos);
    cpp.set_selection(close_pos, close_pos + 2);
    cpp.backspace(false);
    const auto& t4_commented = cpp.get_line_tokens(4);
    CHECK(has_token(t4_commented, cpp.get_line(4), "int compute(int x) {", TokenKind::Comment));

    // Undo restores closing "*/" -> line 4 returns to code tokens!
    CHECK(cpp.undo());
    const auto& t4_restored = cpp.get_line_tokens(4);
    CHECK(has_token(t4_restored, cpp.get_line(4), "compute", TokenKind::Function));

    // Python multiline triple-quoted string & decorator
    Document py(
        "@dataclass\n"
        "def greet(name: str) -> None:\n"
        "    \"\"\"multiline\n"
        "    docstring\"\"\"\n"
        "    return None\n",
        "app.py", LanguageId::Python);
    CHECK(has_token(py.get_line_tokens(0), py.get_line(0), "@dataclass", TokenKind::Preprocessor));
    CHECK(has_token(py.get_line_tokens(1), py.get_line(1), "def", TokenKind::Keyword));
    CHECK(has_token(py.get_line_tokens(1), py.get_line(1), "greet", TokenKind::Function));
    CHECK(has_token(py.get_line_tokens(3), py.get_line(3), "    docstring\"\"\"", TokenKind::String));
    CHECK(has_token(py.get_line_tokens(4), py.get_line(4), "return", TokenKind::ControlFlow));

    // Rust nested block comments + macro
    Document rs(
        "/* outer /* inner */\n"
        "   still outer */\n"
        "println!(\"hi\");\n",
        "main.rs", LanguageId::Rust);
    CHECK(has_token(rs.get_line_tokens(1), rs.get_line(1), "   still outer */", TokenKind::Comment));
    CHECK(has_token(rs.get_line_tokens(2), rs.get_line(2), "println!", TokenKind::Preprocessor));

    // JSON keys vs strings vs constants
    Document js("{\n  \"theme\": \"tokyo-night\",\n  \"fast\": true,\n  \"size\": 14\n}",
                "config.json", LanguageId::Json);
    CHECK(has_token(js.get_line_tokens(1), js.get_line(1), "\"theme\"", TokenKind::Attribute));
    CHECK(has_token(js.get_line_tokens(1), js.get_line(1), "\"tokyo-night\"", TokenKind::String));
    CHECK(has_token(js.get_line_tokens(2), js.get_line(2), "true", TokenKind::Constant));
    CHECK(has_token(js.get_line_tokens(3), js.get_line(3), "14", TokenKind::Number));

    // Markdown heading & fenced code
    Document md("# Lotion\n```cpp\nint x = 1;\n```\n", "README.md", LanguageId::Markdown);
    CHECK(has_token(md.get_line_tokens(0), md.get_line(0), "# Lotion", TokenKind::Heading));
    CHECK(has_token(md.get_line_tokens(1), md.get_line(1), "```cpp", TokenKind::Preprocessor));
    CHECK(has_token(md.get_line_tokens(2), md.get_line(2), "int x = 1;", TokenKind::String));

    // HTML & CSS & Shell & CMake smoke checks
    Document html("<div class=\"card\"><!-- hi --></div>", "a.html", LanguageId::Html);
    CHECK(has_token(html.get_line_tokens(0), html.get_line(0), "div", TokenKind::Tag));
    CHECK(has_token(html.get_line_tokens(0), html.get_line(0), "class", TokenKind::Attribute));
    CHECK(has_token(html.get_line_tokens(0), html.get_line(0), "<!-- hi -->", TokenKind::Comment));

    Document css("body { color: #7aa2f7; font-size: 14px; }", "a.css", LanguageId::Css);
    CHECK(has_token(css.get_line_tokens(0), css.get_line(0), "color", TokenKind::Attribute));
    CHECK(has_token(css.get_line_tokens(0), css.get_line(0), "#7aa2f7", TokenKind::Constant));
    CHECK(has_token(css.get_line_tokens(0), css.get_line(0), "14px", TokenKind::Number));

    Document sh("#!/bin/bash\nexport PATH=\"$HOME/bin\"\n", "run.sh", LanguageId::Shell);
    CHECK(has_token(sh.get_line_tokens(0), sh.get_line(0), "#!/bin/bash", TokenKind::Preprocessor));
    CHECK(has_token(sh.get_line_tokens(1), sh.get_line(1), "export", TokenKind::Keyword));

    Document cm("add_executable(lotion ${SOURCES})\n", "CMakeLists.txt", LanguageId::CMake);
    CHECK(has_token(cm.get_line_tokens(0), cm.get_line(0), "add_executable", TokenKind::Function));
    CHECK(has_token(cm.get_line_tokens(0), cm.get_line(0), "${SOURCES}", TokenKind::Variable));
}

// ---------------------------------------------------------------------------
// 4. SearchEngine & Fuzzy Matcher Tests
// ---------------------------------------------------------------------------

void test_search_and_replace() {
    Document doc("Foo foo foobar _foo FOO\nval_123 and val_456\n", "a.txt", LanguageId::PlainText);

    // Case-insensitive plain
    auto m1 = SearchEngine::find_all(doc.buffer(), "foo", SearchOptions{false, false, false});
    CHECK_EQ(m1.size(), 5u);

    // Case-sensitive plain
    auto m2 = SearchEngine::find_all(doc.buffer(), "foo", SearchOptions{true, false, false});
    CHECK_EQ(m2.size(), 3u);

    // Whole-word case-insensitive
    auto m3 = SearchEngine::find_all(doc.buffer(), "foo", SearchOptions{false, true, false});
    CHECK_EQ(m3.size(), 3u); // "Foo", "foo", "FOO" (skips "foobar" and "_foo")

    // Regex search + invalid regex handling
    std::string regex_err;
    auto m4 = SearchEngine::find_all(doc.buffer(), R"(val_(\d+))", SearchOptions{true, false, true}, &regex_err);
    CHECK(regex_err.empty());
    CHECK_EQ(m4.size(), 2u);
    CHECK_EQ(m4[0].line, 1u);
    CHECK_EQ(m4[0].col, 0u);

    auto m_bad = SearchEngine::find_all(doc.buffer(), "[unclosed", SearchOptions{true, false, true}, &regex_err);
    CHECK(m_bad.empty());
    CHECK(!regex_err.empty());

    // find_next / find_prev with wrap
    auto nxt = SearchEngine::find_next(doc.buffer(), "foo", 10, SearchOptions{false, true, false}, true);
    CHECK(nxt.has_value());
    CHECK_EQ(nxt->start_offset, 20u); // "FOO"
    auto wrap_nxt = SearchEngine::find_next(doc.buffer(), "foo", 21, SearchOptions{false, true, false}, true);
    CHECK(wrap_nxt.has_value());
    CHECK_EQ(wrap_nxt->start_offset, 0u); // wraps to "Foo"

    auto prv1 = SearchEngine::find_prev(doc.buffer(), "foo", 1, SearchOptions{false, true, false}, true);
    CHECK(prv1.has_value());
    CHECK_EQ(prv1->start_offset, 0u);

    auto prv0 = SearchEngine::find_prev(doc.buffer(), "foo", 0, SearchOptions{false, true, false}, true);
    CHECK(prv0.has_value());
    CHECK_EQ(prv0->start_offset, 20u);

    // Regex replace_all with capture group + single atomic undo
    const size_t replaced =
        SearchEngine::replace_all(doc, R"(val_(\d+))", "id_$1", SearchOptions{true, false, true});
    CHECK_EQ(replaced, 2u);
    CHECK_EQ(doc.get_line(1), std::string("id_123 and id_456"));

    CHECK(doc.undo());
    CHECK_EQ(doc.get_line(1), std::string("val_123 and val_456"));
}

void test_fuzzy_matcher() {
    auto r1 = SearchEngine::fuzzy_match("ptc", "src/core/piece_table.cpp");
    auto r2 = SearchEngine::fuzzy_match("ptc", "src/platform/components.cpp");
    auto r3 = SearchEngine::fuzzy_match("xyz", "src/core/piece_table.cpp");

    CHECK(r1.matched);
    CHECK(r2.matched);
    CHECK(!r3.matched);
    CHECK_EQ(r1.matched_indices.size(), 3u);
    // "piece_table.cpp" hits word boundaries p, t, c -> must outscore "platform/components.cpp"!
    CHECK(r1.score > r2.score);

    // Exact consecutive command match beats scattered match
    auto c1 = SearchEngine::fuzzy_match("theme", "Switch Theme: Tokyo Night");
    auto c2 = SearchEngine::fuzzy_match("theme", "Toggle Hiding Empty Markers Everywhere");
    CHECK(c1.matched && c2.matched);
    CHECK(c1.score > c2.score);

    // Verify matched indices actually match query chars case-insensitively
    const std::string cand = "Switch Theme: Tokyo Night";
    for (size_t i = 0; i < c1.matched_indices.size(); ++i) {
        const char a = static_cast<char>(std::tolower(static_cast<unsigned char>("theme"[i])));
        const char b = static_cast<char>(std::tolower(static_cast<unsigned char>(cand[c1.matched_indices[i]])));
        CHECK_EQ(a, b);
    }
}

// ---------------------------------------------------------------------------
// 5. Large-file (5.5 MB+) Micro-Benchmark
// ---------------------------------------------------------------------------

void test_large_file_benchmark() {
    using clock = std::chrono::steady_clock;
    auto ms_since = [](clock::time_point start) {
        return std::chrono::duration<double, std::milli>(clock::now() - start).count();
    };

    // Build a realistic ~5.5 MB C++ file (~120,000 lines)
    std::string big;
    big.reserve(6 * 1024 * 1024);
    const std::string_view sample_line =
        "    int result_value = compute_fast(index, 0x2A); // Tokyo Night benchmark line\n";
    while (big.size() < 5500000) {
        big.append(sample_line);
    }
    const size_t total_bytes = big.size();

    auto t0 = clock::now();
    Document doc(std::move(big), "huge.cpp", LanguageId::Cpp);
    const double load_ms = ms_since(t0);
    const size_t lines = doc.line_count();
    CHECK(lines > 65000);

    // 10,000 random get_line lookups across 5.5 MB buffer
    auto t1 = clock::now();
    size_t checksum = 0;
    for (size_t i = 0; i < 10000; ++i) {
        const size_t ln = (i * 7919) % lines;
        checksum += doc.get_line(ln).size();
    }
    const double line_lookup_ms = ms_since(t1);
    CHECK(checksum > 0);

    // 5,000 typing edits in the middle of the 5.5 MB file
    const size_t mid = doc.size() / 2;
    doc.set_cursor(mid);
    auto t2 = clock::now();
    for (int i = 0; i < 5000; ++i) {
        doc.buffer().insert(mid + static_cast<size_t>(i), "x");
    }
    const double edit_ms = ms_since(t2);
    CHECK_EQ(doc.size(), total_bytes + 5000);

    // Viewport syntax highlighting (60 visible lines)
    auto t3 = clock::now();
    size_t token_sum = 0;
    for (size_t i = 0; i < 60; ++i) {
        token_sum += doc.get_line_tokens(i).size();
    }
    const double highlight_ms = ms_since(t3);
    CHECK(token_sum > 200);

    // Full-file search across 5.5 MB
    auto t4 = clock::now();
    auto matches = SearchEngine::find_all(doc.buffer(), "Tokyo Night", SearchOptions{true, false, false});
    const double search_ms = ms_since(t4);
    CHECK(matches.size() > 65000);

    std::cout << std::fixed << std::setprecision(2)
              << "  [BENCH] 5.5MB (" << (total_bytes / (1024.0 * 1024.0)) << " MB, "
              << lines << " lines): "
              << "load=" << load_ms << "ms, "
              << "10k get_line=" << line_lookup_ms << "ms, "
              << "5k inserts=" << edit_ms << "ms, "
              << "60-line syntax=" << highlight_ms << "ms, "
              << "find_all(" << matches.size() << ")=" << search_ms << "ms\n";

    // Generous regression guardrails
    CHECK(load_ms < 500.0);
    CHECK(line_lookup_ms < 500.0);
    CHECK(edit_ms < 500.0);
    CHECK(highlight_ms < 200.0);
    CHECK(search_ms < 1000.0);
}

} // namespace

int main() {
    std::cout << "=== Lotion Core Engine Tests & Benchmarks ===\n";
    run_test("PieceTable basics", test_piece_table_basics);
    run_test("PieceTable UTF-8 & CRLF", test_piece_table_utf8_and_crlf);
    run_test("PieceTable undo coalescing & fuzz stress", test_piece_table_undo_coalescing_and_stress);
    run_test("Document file I/O & dirty state", test_document_file_io_and_dirty);
    run_test("Document multi-cursor & editing", test_document_multicursor_and_editing);
    run_test("SyntaxHighlighter multi-language & incremental", test_syntax_highlighting);
    run_test("SearchEngine plain/word/regex/replace", test_search_and_replace);
    run_test("SearchEngine Sublime fuzzy matcher", test_fuzzy_matcher);
    run_test("Large-file 5.5MB micro-benchmark", test_large_file_benchmark);

    std::cout << "=== Summary: " << (g_tests_run - g_tests_failed) << "/" << g_tests_run
              << " passed ===\n";
    return g_tests_failed == 0 ? 0 : 1;
}
