#include "lotion/document.hpp"
#include "lotion/encoding.hpp"
#include "lotion/piece_table.hpp"
#include "lotion/search.hpp"
#include "lotion/syntax.hpp"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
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

// --- Chinese / multi-encoding text files -----------------------------------
// Byte fixtures were produced with Python's reference codecs (gb18030, cp950,
// utf-16) so these tests check against an independent implementation.

std::string read_file_bytes(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

void write_file_bytes(const std::filesystem::path& p, const std::string& bytes) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

std::string path_utf8(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

// "中文测试，你好！\r\n第二行：GBK 编码。\r\n" in GBK / GB18030
const std::string kGbBytes =
    "\xD6\xD0\xCE\xC4\xB2\xE2\xCA\xD4\xA3\xAC\xC4\xE3\xBA\xC3\xA3\xA1\x0D\x0A"
    "\xB5\xDA\xB6\xFE\xD0\xD0\xA3\xBAGBK \xB1\xE0\xC2\xEB\xA1\xA3\x0D\x0A";
const std::string kGbUtf8 =
    "\xE4\xB8\xAD\xE6\x96\x87\xE6\xB5\x8B\xE8\xAF\x95\xEF\xBC\x8C\xE4\xBD\xA0\xE5\xA5\xBD\xEF\xBC\x81\r\n"
    "\xE7\xAC\xAC\xE4\xBA\x8C\xE8\xA1\x8C\xEF\xBC\x9AGBK \xE7\xBC\x96\xE7\xA0\x81\xE3\x80\x82\r\n";
// "中文測試，你好！\r\n繁體中文的檔案。\r\n" in Big5 / CP950
const std::string kBig5Bytes =
    "\xA4\xA4\xA4\xE5\xB4\xFA\xB8\xD5\xA1" "A\xA7" "A\xA6n\xA1I\x0D\x0A"
    "\xC1" "c\xC5\xE9\xA4\xA4\xA4\xE5\xAA\xBA\xC0\xC9\xAE\xD7\xA1" "C\x0D\x0A";
const std::string kBig5Utf8 =
    "\xE4\xB8\xAD\xE6\x96\x87\xE6\xB8\xAC\xE8\xA9\xA6\xEF\xBC\x8C\xE4\xBD\xA0\xE5\xA5\xBD\xEF\xBC\x81\r\n"
    "\xE7\xB9\x81\xE9\xAB\x94\xE4\xB8\xAD\xE6\x96\x87\xE7\x9A\x84\xE6\xAA\x94\xE6\xA1\x88\xE3\x80\x82\r\n";

void test_encoding_detect_and_decode() {
    CHECK(detect_encoding("plain ascii\n") == TextEncoding::UTF8);
    CHECK(detect_encoding(kGbUtf8) == TextEncoding::UTF8);
    CHECK(detect_encoding("\xEF\xBB\xBF" + kGbUtf8) == TextEncoding::UTF8_BOM);
    CHECK(detect_encoding(kGbBytes) == TextEncoding::GB18030);
    CHECK(detect_encoding(kBig5Bytes) == TextEncoding::Big5);
    // Shortest ambiguous inputs: "中文" in Big5 vs GBK
    CHECK(detect_encoding("\xA4\xA4\xA4\xE5") == TextEncoding::Big5);
    CHECK(detect_encoding("\xD6\xD0\xCE\xC4") == TextEncoding::GB18030);
    // UTF-16 with BOM ("中文测试") and BOM-less ASCII-heavy UTF-16
    CHECK(detect_encoding(std::string("\xFF\xFE-N\x87" "eKm\xD5\x8B", 10)) == TextEncoding::UTF16LE);
    CHECK(detect_encoding(std::string("\xFE\xFFN-e\x87", 6)) == TextEncoding::UTF16BE);
    CHECK(detect_encoding(std::string("h\0i\0!\0\n\0", 8)) == TextEncoding::UTF16LE);
    CHECK(detect_encoding(std::string("\x80\xFF\x00\x01", 4)) == TextEncoding::UTF8); // binary: not UTF-16

    std::string out;
    CHECK(decode_to_utf8(kGbBytes, TextEncoding::GB18030, out));
    CHECK_EQ(out, kGbUtf8);
    CHECK(decode_to_utf8(kBig5Bytes, TextEncoding::Big5, out));
    CHECK_EQ(out, kBig5Utf8);
    CHECK(decode_to_utf8(std::string("\xFF\xFE-N\x87" "eKm\xD5\x8B", 10), TextEncoding::UTF16LE, out));
    CHECK_EQ(out, std::string("\xE4\xB8\xAD\xE6\x96\x87\xE6\xB5\x8B\xE8\xAF\x95"));
    CHECK(decode_to_utf8(std::string("\xFE\xFFN-e\x87", 6), TextEncoding::UTF16BE, out));
    CHECK_EQ(out, std::string("\xE4\xB8\xAD\xE6\x96\x87"));
    // GB18030 four-byte codes: "€😀ḿ" (U+20AC is two-byte A2E3; U+1F600 and U+1E3F are four-byte)
    CHECK(decode_to_utf8("\xA2\xE3\x94" "9\xFC" "6\x81" "5\xF4" "7", TextEncoding::GB18030, out));
    CHECK_EQ(out, std::string("\xE2\x82\xAC\xF0\x9F\x98\x80\xE1\xB8\xBF"));

    // Strictness: truncated / invalid sequences are rejected with a message
    std::string err;
    CHECK(!decode_to_utf8("\xD6", TextEncoding::GB18030, out, &err));
    CHECK(!err.empty());
    CHECK(!decode_to_utf8(std::string("\xFF\xFE\x00\xD8", 4), TextEncoding::UTF16LE, out, &err)); // lone surrogate
    CHECK(!decode_to_utf8("\xC3", TextEncoding::UTF8, out, &err));

    CHECK(parse_encoding_name("GBK") == TextEncoding::GB18030);
    CHECK(parse_encoding_name("gb2312") == TextEncoding::GB18030);
    CHECK(parse_encoding_name("CP950") == TextEncoding::Big5);
    CHECK(parse_encoding_name("utf-16") == TextEncoding::UTF16LE);
    CHECK(parse_encoding_name("UTF-8 BOM") == TextEncoding::UTF8_BOM);
    CHECK(!parse_encoding_name("shift_jis").has_value());
    for (const TextEncoding enc : kAllEncodings) {
        CHECK(parse_encoding_name(encoding_name(enc)) == enc);
    }
}

void test_encoding_encode_round_trips() {
    std::string bytes;
    CHECK(encode_from_utf8(kGbUtf8, TextEncoding::GB18030, bytes));
    CHECK_EQ(bytes, kGbBytes);
    CHECK(encode_from_utf8(kBig5Utf8, TextEncoding::Big5, bytes));
    CHECK_EQ(bytes, kBig5Bytes);
    CHECK(encode_from_utf8("\xE2\x82\xAC\xF0\x9F\x98\x80\xE1\xB8\xBF", TextEncoding::GB18030, bytes));
    CHECK_EQ(bytes, std::string("\xA2\xE3\x94" "9\xFC" "6\x81" "5\xF4" "7"));
    CHECK(encode_from_utf8("\xE4\xB8\xAD\xE6\x96\x87", TextEncoding::UTF16BE, bytes));
    CHECK_EQ(bytes, std::string("\xFE\xFFN-e\x87", 6));

    // Simplified "简体" has no Big5 code: saving must fail with a clear message
    std::string err;
    CHECK(!encode_from_utf8("ok\n\xE7\xAE\x80\xE4\xBD\x93", TextEncoding::Big5, bytes, &err));
    CHECK(err.find("U+7B80") != std::string::npos);
    CHECK(err.find("line 2") != std::string::npos);

    // Every Unicode scalar value survives GB18030 and UTF-16 round trips
    std::string all;
    for (char32_t cp = 1; cp <= 0x10FFFF; ++cp) {
        if (cp >= 0xD800 && cp <= 0xDFFF) continue;
        if (cp < 0x80) { all.push_back(static_cast<char>(cp)); }
        else if (cp < 0x800) { all.push_back(static_cast<char>(0xC0 | (cp >> 6))); all.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
        else if (cp < 0x10000) { all.push_back(static_cast<char>(0xE0 | (cp >> 12))); all.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); all.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
        else { all.push_back(static_cast<char>(0xF0 | (cp >> 18))); all.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F))); all.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); all.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
    }
    for (const TextEncoding enc : {TextEncoding::GB18030, TextEncoding::UTF16LE, TextEncoding::UTF16BE}) {
        std::string encoded;
        std::string decoded;
        CHECK(encode_from_utf8(all, enc, encoded));
        CHECK(decode_to_utf8(encoded, enc, decoded));
        CHECK(decoded == all);
    }

    // Every two-byte Big5 code decodes, and re-encodes to a code with the same character
    for (int lead = 0x81; lead <= 0xFE; ++lead) {
        for (int trail = 0x40; trail <= 0xFE; ++trail) {
            const std::string code{static_cast<char>(lead), static_cast<char>(trail)};
            std::string utf8;
            if (!decode_to_utf8(code, TextEncoding::Big5, utf8)) continue;
            std::string back;
            std::string again;
            CHECK(encode_from_utf8(utf8, TextEncoding::Big5, back));
            CHECK(decode_to_utf8(back, TextEncoding::Big5, again));
            CHECK_EQ(again, utf8);
        }
    }
}

void test_document_chinese_files() {
    namespace fs = std::filesystem;
    // Chinese directory and file names: "测试文件.txt" inside "中文"
    const fs::path dir = fs::temp_directory_path() / fs::path(u8"lotion_中文");
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path gb_path = dir / fs::path(u8"测试文件.txt");
    const fs::path big5_path = dir / fs::path(u8"big5.txt");
    write_file_bytes(gb_path, kGbBytes);
    write_file_bytes(big5_path, kBig5Bytes);

    // GBK file with a Chinese file name: auto-detected, decoded, saved back unchanged
    Document gb;
    std::string err;
    CHECK(gb.load_from_file(path_utf8(gb_path), &err));
    CHECK(gb.encoding_id() == TextEncoding::GB18030);
    CHECK_EQ(std::string(gb.encoding()), std::string("GB18030"));
    CHECK_EQ(gb.display_name(), std::string("\xE6\xB5\x8B\xE8\xAF\x95\xE6\x96\x87\xE4\xBB\xB6.txt"));
    CHECK_EQ(gb.buffer().text(), kGbUtf8);
    CHECK_EQ(gb.line_count(), static_cast<size_t>(3));
    CHECK(gb.line_ending() == LineEnding::CRLF);
    CHECK(gb.save_to_file());
    CHECK_EQ(read_file_bytes(gb_path), kGbBytes);

    // Edits are saved in the file's own encoding
    gb.set_cursor(TextPosition{2, 0});
    gb.insert_text("\xE4\xB8\xAD"); // "中"
    CHECK(gb.save_to_file());
    CHECK_EQ(read_file_bytes(gb_path), kGbBytes + "\xD6\xD0");

    // "Save with Encoding": convert to UTF-8 and the file is re-read as UTF-8
    gb.set_encoding(TextEncoding::UTF8);
    CHECK(gb.save_to_file());
    CHECK_EQ(read_file_bytes(gb_path), kGbUtf8 + "\xE4\xB8\xAD");
    Document reread;
    CHECK(reread.load_from_file(path_utf8(gb_path)));
    CHECK(reread.encoding_id() == TextEncoding::UTF8);

    // Big5: detected; an unrepresentable character fails the save without
    // truncating or changing the original file
    Document b5;
    CHECK(b5.load_from_file(path_utf8(big5_path)));
    CHECK(b5.encoding_id() == TextEncoding::Big5);
    CHECK_EQ(b5.buffer().text(), kBig5Utf8);
    b5.set_cursor(TextPosition{2, 0});
    b5.insert_text("\xE7\xAE\x80"); // simplified "简"
    err.clear();
    CHECK(!b5.save_to_file("", &err));
    CHECK(!err.empty());
    CHECK_EQ(read_file_bytes(big5_path), kBig5Bytes);

    // "Reopen with Encoding": force a decoding, and reject one that does not fit
    Document forced;
    CHECK(forced.load_from_file(path_utf8(big5_path), nullptr, TextEncoding::GB18030));
    CHECK(forced.encoding_id() == TextEncoding::GB18030); // mojibake, but as requested
    CHECK(forced.reload_with_encoding(TextEncoding::Big5));
    CHECK_EQ(forced.buffer().text(), kBig5Utf8);
    CHECK(!forced.reload_with_encoding(TextEncoding::UTF8, &err));
    CHECK(forced.encoding_id() == TextEncoding::Big5); // unchanged on failure

    // Undecodable bytes with no forced encoding still open and round-trip verbatim
    const fs::path bin_path = dir / "binary.dat";
    const std::string junk("\x80\xFF\x00\x01", 4);
    write_file_bytes(bin_path, junk);
    Document bin;
    CHECK(bin.load_from_file(path_utf8(bin_path)));
    CHECK(bin.save_to_file());
    CHECK_EQ(read_file_bytes(bin_path), junk);

    fs::remove_all(dir, ec);
}

// Regressions found in review of the encoding support.
void test_encoding_review_regressions() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "lotion_encoding_regressions";
    std::error_code ec;
    fs::create_directories(dir, ec);
    const auto round_trip = [&](const std::string& name, const std::string& bytes, TextEncoding expected) {
        const fs::path p = dir / name;
        write_file_bytes(p, bytes);
        Document doc;
        if (!doc.load_from_file(path_utf8(p)) || doc.encoding_id() != expected || !doc.save_to_file()) {
            return false;
        }
        return read_file_bytes(p) == bytes;
    };

    // Big5 characters with two codes must keep their standard code:
    // "民國一百年十月十日\n卅年\n" uses 十 = A451 (not A2CC) and 卅 = A4CA (not A2CE).
    const std::string big5_dup = "\xA5\xC1\xB0\xEA\xA4@\xA6\xCA\xA6~\xA4Q\xA4\xEB\xA4Q\xA4\xE9\x0A\xA4\xCA\xA6~\x0A";
    CHECK(round_trip("big5_dup.txt", big5_dup, TextEncoding::Big5));
    std::string bytes;
    CHECK(encode_from_utf8("\xE5\x8D\x81", TextEncoding::Big5, bytes)); // 十
    CHECK_EQ(bytes, std::string("\xA4Q"));

    // BOM-less UTF-16 stays BOM-less ("hi 中文\n")
    const char utf16_raw[] = "h\x00i\x00 \x00-N\x87" "e\x0A\x00";
    CHECK(round_trip("utf16_nobom.txt", std::string(utf16_raw, sizeof(utf16_raw) - 1), TextEncoding::UTF16LE));

    // A damaged file with a UTF-16 BOM still opens (raw) and round-trips
    CHECK(round_trip("bad_bom.txt", std::string("\xFF\xFE\x01\x02\x03", 5), TextEncoding::UTF8));
    CHECK(round_trip("lone_surrogate.txt", std::string("\xFF\xFEh\x00\x00\xD8", 6), TextEncoding::UTF8));

    // UTF-8 with a stray NUL is not mistaken for UTF-16
    CHECK(detect_encoding(std::string("abc\0def\n", 8)) == TextEncoding::UTF8);

    // Latin-1 text is not mistaken for GB18030 (opens raw, as before)
    CHECK(detect_encoding("M\xFCller") == TextEncoding::UTF8);
    CHECK(detect_encoding("\xC5ngstr\xF6m") == TextEncoding::UTF8);
    CHECK(round_trip("latin1.txt", "Gr\xFC\xDF" "e, M\xFCller\n", TextEncoding::UTF8));

    // A failed "Save with Encoding" restores a BOM-less UTF-16 file's state
    {
        const fs::path p = dir / "utf16_restore.txt";
        write_file_bytes(p, std::string(utf16_raw, sizeof(utf16_raw) - 1));
        Document doc;
        CHECK(doc.load_from_file(path_utf8(p)));
        CHECK(!doc.utf16_bom());
        const bool bom = doc.utf16_bom();
        doc.set_encoding(TextEncoding::Big5);
        doc.set_encoding(TextEncoding::UTF16LE, bom); // as EditorApp does after a failed save
        CHECK(doc.save_to_file());
        CHECK_EQ(read_file_bytes(p), std::string(utf16_raw, sizeof(utf16_raw) - 1));
    }

    // ... but GBK Chinese whose trail bytes are ASCII letters is not Latin-1:
    // 說明, 學習, 歡迎光臨！ and code comments with a hanzi glued to identifiers
    CHECK(detect_encoding("\xD5" "f\xC3\xF7") == TextEncoding::GB18030);
    CHECK(detect_encoding("\x8CW\xC1\x95") == TextEncoding::GB18030);
    CHECK(detect_encoding("\x9Ag\xD3\xAD\xB9\xE2\xC5R\xA3\xA1") == TextEncoding::GB18030);
    CHECK(detect_encoding("int n = 0; // user\xB5\xC4name\x0Aint m = 1; // item\x94\xB5" "data\x0A") ==
          TextEncoding::GB18030);

    // Short Big5 phrases: 會議記錄, 電腦軟體開發. (Some, like 備註 = B3C6 B5F9,
    // are common characters in both GB2312 and Big5 and stay a GB18030 tie;
    // "Reopen with Encoding: Big5" covers those.)
    CHECK(detect_encoding("\xB7|\xC4\xB3\xB0O\xBF\xFD") == TextEncoding::Big5);
    CHECK(detect_encoding("\xB9q\xB8\xA3\xB3n\xC5\xE9\xB6}\xB5o") == TextEncoding::Big5);

    fs::remove_all(dir, ec);
}

void test_cjk_visual_columns() {
    const std::string line = "a\xE4\xB8\xAD" "b\tc"; // "a中b\tc"
    CHECK_EQ(utf8_byte_to_visual_col(line, 0, 4), static_cast<size_t>(0));
    CHECK_EQ(utf8_byte_to_visual_col(line, 1, 4), static_cast<size_t>(1));
    CHECK_EQ(utf8_byte_to_visual_col(line, 4, 4), static_cast<size_t>(3)); // "中" is two cells
    CHECK_EQ(utf8_byte_to_visual_col(line, 5, 4), static_cast<size_t>(4)); // tab stop at 4 -> 'b' ends at 4
    CHECK_EQ(utf8_byte_to_visual_col(line, 6, 4), static_cast<size_t>(8));
    CHECK_EQ(utf8_visual_col_to_byte(line, 1, 4), static_cast<size_t>(1));
    CHECK_EQ(utf8_visual_col_to_byte(line, 3, 4), static_cast<size_t>(4));
    CHECK_EQ(utf8_visual_col_to_byte(line, 2, 4), static_cast<size_t>(4)); // middle of "中" snaps to an edge
    CHECK_EQ(utf8_visual_col_to_byte(line, 8, 4), static_cast<size_t>(6));

    CHECK_EQ(codepoint_display_width(U'a'), 1);
    CHECK_EQ(codepoint_display_width(U'é'), 1);
    CHECK_EQ(codepoint_display_width(U'中'), 2);    // 中
    CHECK_EQ(codepoint_display_width(U'，'), 2);    // fullwidth comma
    CHECK_EQ(codepoint_display_width(U'。'), 2);    // ideographic full stop
    CHECK_EQ(codepoint_display_width(U'\U00020000'), 2); // CJK Ext. B
    CHECK_EQ(codepoint_display_width(U'｡'), 1);    // halfwidth katakana punctuation

    // Vertical caret motion keeps the visual column across CJK lines
    Document doc("\xE4\xB8\xAD\xE6\x96\x87\xE6\xB5\x8B\xE8\xAF\x95\nabcdefgh\n", "t.txt", LanguageId::PlainText);
    doc.set_cursor(TextPosition{0, 6}); // after "中文" = visual col 4
    doc.move_down();
    CHECK_EQ(doc.primary_position().col, static_cast<size_t>(4));
    doc.move_up();
    CHECK_EQ(doc.primary_position().col, static_cast<size_t>(6));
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

    // Document::set_language live cache invalidation
    Document switch_doc("SELECT id FROM users WHERE active = TRUE;", "query.txt", LanguageId::PlainText);
    CHECK(has_token(switch_doc.get_line_tokens(0), switch_doc.get_line(0),
                    "SELECT id FROM users WHERE active = TRUE;", TokenKind::Plain));
    switch_doc.set_language(LanguageId::Sql);
    CHECK(has_token(switch_doc.get_line_tokens(0), switch_doc.get_line(0), "SELECT", TokenKind::Keyword));
    CHECK(has_token(switch_doc.get_line_tokens(0), switch_doc.get_line(0), "TRUE", TokenKind::Constant));

    // Comment toggling across diverse languages (--, ;, %, REM, (* *), #)
    {
        Document sql_doc("SELECT 1;", "q.sql", LanguageId::Sql);
        sql_doc.toggle_line_comment();
        CHECK_EQ(sql_doc.get_line(0), std::string("-- SELECT 1;"));
        sql_doc.toggle_line_comment();
        CHECK_EQ(sql_doc.get_line(0), std::string("SELECT 1;"));

        Document clj_doc("(defn f [x] x)", "core.clj", LanguageId::Clojure);
        clj_doc.toggle_line_comment();
        CHECK_EQ(clj_doc.get_line(0), std::string("; (defn f [x] x)"));
        clj_doc.toggle_line_comment();
        CHECK_EQ(clj_doc.get_line(0), std::string("(defn f [x] x)"));

        Document ml_doc("let x = 1", "a.ml", LanguageId::OCaml);
        ml_doc.toggle_line_comment();
        CHECK_EQ(ml_doc.get_line(0), std::string("(* let x = 1 *)"));
        ml_doc.toggle_line_comment();
        CHECK_EQ(ml_doc.get_line(0), std::string("let x = 1"));

        Document bat_doc("echo hi", "build.bat", LanguageId::BatchFile);
        bat_doc.toggle_line_comment();
        CHECK_EQ(bat_doc.get_line(0), std::string("REM echo hi"));
        bat_doc.toggle_line_comment();
        CHECK_EQ(bat_doc.get_line(0), std::string("echo hi"));
    }
}

void test_all_51_languages_registry_and_tokenization() {
    const auto langs = all_languages();
    CHECK_EQ(langs.size(), 51u);

    // Verify strict case-insensitive alphabetical ordering for the UI Language Selector
    auto ci_less = [](std::string_view a, std::string_view b) {
        const size_t n = std::min(a.size(), b.size());
        for (size_t i = 0; i < n; ++i) {
            const char ca = static_cast<char>(std::tolower(static_cast<unsigned char>(a[i])));
            const char cb = static_cast<char>(std::tolower(static_cast<unsigned char>(b[i])));
            if (ca != cb) return ca < cb;
        }
        return a.size() < b.size();
    };
    for (size_t i = 1; i < langs.size(); ++i) {
        CHECK(ci_less(language_name(langs[i - 1]), language_name(langs[i])));
    }

    struct LangCase {
        LanguageId id;
        const char* display_name;
        const char* sample_file;
        const char* snippet;
        TokenKind expect_kind;
    };

    const LangCase cases[] = {
        {LanguageId::ActionScript, "ActionScript 2.0", "clip.as", "class Hero extends MovieClip { var hp:Number = 10; }", TokenKind::Keyword},
        {LanguageId::AppleScript, "AppleScript", "run.applescript", "tell application \"Finder\" -- open", TokenKind::Keyword},
        {LanguageId::Asp, "ASP", "page.aspx", "<div><% Dim x = 42 %></div>", TokenKind::Preprocessor},
        {LanguageId::BatchFile, "Batch File", "build.bat", "@echo off\nset NAME=%USER% :: ok", TokenKind::Variable},
        {LanguageId::C, "C", "main.c", "int main(void) { return 0; }", TokenKind::ControlFlow},
        {LanguageId::CSharp, "C#", "Program.cs", "public sealed record User(string Name);", TokenKind::Keyword},
        {LanguageId::Cpp, "C++", "engine.cpp", "constexpr int kMax = 42;", TokenKind::Keyword},
        {LanguageId::Clojure, "Clojure", "core.clj", "(defn greet [x] :ok) ; hi", TokenKind::Attribute},
        {LanguageId::CMake, "CMake", "CMakeLists.txt", "project(lotion) # build", TokenKind::Function},
        {LanguageId::Css, "CSS", "theme.css", ".btn { color: #7aa2f7; }", TokenKind::Constant},
        {LanguageId::D, "D", "app.d", "import std.stdio; /+ nested +/ int x = 1;", TokenKind::Comment},
        {LanguageId::Diff, "Diff", "fix.patch", "@@ -1,2 +1,2 @@\n+added line\n-removed", TokenKind::Heading},
        {LanguageId::Dtd, "DTD", "schema.dtd", "<!ELEMENT note (to,from)>", TokenKind::Preprocessor},
        {LanguageId::Erlang, "Erlang", "srv.erl", "-module(srv).\nloop(State) -> ok.", TokenKind::Preprocessor},
        {LanguageId::GitFormats, "Git Formats", ".gitignore", "pick a1b2c3d feat: init", TokenKind::Keyword},
        {LanguageId::Go, "Go", "main.go", "package main\nfunc run() { defer close(ch) }", TokenKind::ControlFlow},
        {LanguageId::GraphvizDot, "Graphviz (DOT)", "flow.dot", "digraph G { a -> b [label=\"ok\"]; }", TokenKind::Keyword},
        {LanguageId::Groovy, "Groovy", "build.gradle", "@CompileStatic def run() { return 1 }", TokenKind::Preprocessor},
        {LanguageId::Haskell, "Haskell", "Main.hs", "module Main where -- entry\n{- hi -}", TokenKind::Keyword},
        {LanguageId::Html, "HTML", "index.html", "<section id=\"app\">hi</section>", TokenKind::Tag},
        {LanguageId::Java, "Java", "Main.java", "@Override public class Main {}", TokenKind::Preprocessor},
        {LanguageId::JavaScript, "JavaScript", "app.js", "const fn = (x) => `hi ${x}`;", TokenKind::String},
        {LanguageId::Json, "JSON", "settings.json", "{\"enabled\": true, \"size\": 14}", TokenKind::Attribute},
        {LanguageId::LaTeX, "LaTeX", "paper.tex", "\\section{Intro} $E = mc^2$ % note", TokenKind::Keyword},
        {LanguageId::Lisp, "Lisp", "init.el", "(defun add (a b) (+ a b)) ; sum", TokenKind::Keyword},
        {LanguageId::Lua, "Lua", "init.lua", "local function run() return true end", TokenKind::Keyword},
        {LanguageId::Makefile, "Makefile", "Makefile", ".PHONY: all\nall: $(OBJS)", TokenKind::Variable},
        {LanguageId::Markdown, "Markdown", "README.md", "# Lotion Editor\n**fast** `code`", TokenKind::Heading},
        {LanguageId::Matlab, "MATLAB", "solve.m", "function y = solve(x) % calc\nend", TokenKind::Keyword},
        {LanguageId::ObjectiveC, "Objective-C", "App.mm", "@interface App : NSObject\nNSString *s = @\"hi\";", TokenKind::String},
        {LanguageId::OCaml, "OCaml", "eval.ml", "let rec fact n = match n with 0 -> 1 (* base *)", TokenKind::ControlFlow},
        {LanguageId::Pascal, "Pascal", "prog.pas", "program Demo; begin { ok } end.", TokenKind::Keyword},
        {LanguageId::Perl, "Perl", "parse.pl", "sub run { my $x = 1; my @a = (); }", TokenKind::Variable},
        {LanguageId::Php, "PHP", "index.php", "<?php echo $greeting; ?>", TokenKind::Preprocessor},
        {LanguageId::PlainText, "Plain Text", "notes.txt", "hello plain text", TokenKind::Plain},
        {LanguageId::Python, "Python", "main.py", "@cache\ndef fib(n: int) -> int: return n", TokenKind::Keyword},
        {LanguageId::R, "R", "stats.R", "fn <- function(x) { return(TRUE) }", TokenKind::Constant},
        {LanguageId::Rails, "Rails", "view.erb", "<h1><%= render :header %></h1>", TokenKind::Preprocessor},
        {LanguageId::Regex, "Regular Expression", "email.regex", "^[a-z0-9_]+(?:\\.[a-z]+)*$", TokenKind::String},
        {LanguageId::RestructuredText, "reStructuredText", "docs.rst", ".. note:: ``code`` :ref:`x`", TokenKind::Keyword},
        {LanguageId::Ruby, "Ruby", "app.rb", "def greet; @name = :lotion; end", TokenKind::Attribute},
        {LanguageId::Rust, "Rust", "lib.rs", "#[derive(Debug)] pub fn main() { println!(\"ok\"); }", TokenKind::Preprocessor},
        {LanguageId::Scala, "Scala", "App.scala", "sealed trait Expr; case class Num(v: Int)", TokenKind::Keyword},
        {LanguageId::Shell, "ShellScript", ".bashrc", "export EDITOR=\"$HOME/lotion\"", TokenKind::Variable},
        {LanguageId::Sql, "SQL", "schema.sql", "select id from users where active = true;", TokenKind::Keyword},
        {LanguageId::Tcl, "TCL", "ui.tcl", "proc greet {name} { puts $name }", TokenKind::Variable},
        {LanguageId::Textile, "Textile", "doc.textile", "h1. Title\n*bold* _italic_ @code@", TokenKind::Heading},
        {LanguageId::Toml, "TOML", "Cargo.toml", "[package]\nname = \"lotion\"\nedition = 2021", TokenKind::Heading},
        {LanguageId::TypeScript, "TypeScript", "app.tsx", "interface Tab { id: number; }", TokenKind::Keyword},
        {LanguageId::Xml, "XML", "Info.plist", "<plist version=\"1.0\"><dict/></plist>", TokenKind::Tag},
        {LanguageId::Yaml, "YAML", "ci.yml", "name: lotion\nfast: true # ok", TokenKind::Attribute},
    };

    CHECK_EQ(std::size(cases), 51u);

    for (const auto& c : cases) {
        CHECK_EQ(language_name(c.id), std::string_view(c.display_name));
        CHECK_EQ(detect_language(c.sample_file), c.id);

        Document doc(c.snippet, c.sample_file, c.id);
        bool found_expected = false;
        size_t total_tokens = 0;
        for (size_t ln = 0; ln < doc.line_count(); ++ln) {
            const auto& toks = doc.get_line_tokens(ln);
            total_tokens += toks.size();
            for (const auto& t : toks) {
                if (t.kind == c.expect_kind) found_expected = true;
            }
        }
        CHECK(total_tokens > 0);
        CHECK(found_expected);
    }

    // Extra filename edge-cases from #35
    CHECK_EQ(detect_language("Gemfile"), LanguageId::Rails);
    CHECK_EQ(detect_language("Rakefile"), LanguageId::Rails);
    CHECK_EQ(detect_language("GNUmakefile"), LanguageId::Makefile);
    CHECK_EQ(detect_language("COMMIT_EDITMSG"), LanguageId::GitFormats);
    CHECK_EQ(detect_language("git-rebase-todo"), LanguageId::GitFormats);
    CHECK_EQ(detect_language(".zshrc"), LanguageId::Shell);
    CHECK_EQ(detect_language("icon.svg"), LanguageId::Xml);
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
    run_test("Encoding detection & decoding (GB18030, Big5, UTF-16)", test_encoding_detect_and_decode);
    run_test("Encoding round trips (all of Unicode via GB18030 / UTF-16)", test_encoding_encode_round_trips);
    run_test("Document opens & saves Chinese text files", test_document_chinese_files);
    run_test("Encoding review regressions (Big5 dup codes, BOM-less UTF-16, Latin-1)", test_encoding_review_regressions);
    run_test("CJK double-width visual columns", test_cjk_visual_columns);
    run_test("Document multi-cursor & editing", test_document_multicursor_and_editing);
    run_test("SyntaxHighlighter multi-language & incremental", test_syntax_highlighting);
    run_test("All 51 languages registry, detection & tokenization", test_all_51_languages_registry_and_tokenization);
    run_test("SearchEngine plain/word/regex/replace", test_search_and_replace);
    run_test("SearchEngine Sublime fuzzy matcher", test_fuzzy_matcher);
    run_test("Large-file 5.5MB micro-benchmark", test_large_file_benchmark);

    std::cout << "=== Summary: " << (g_tests_run - g_tests_failed) << "/" << g_tests_run
              << " passed ===\n";
    return g_tests_failed == 0 ? 0 : 1;
}
