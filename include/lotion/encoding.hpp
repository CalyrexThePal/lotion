#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace lotion {

// On-disk text encodings Lotion can open and save. The editor buffer is always
// UTF-8; files are decoded on load and re-encoded on save, so a Chinese GBK or
// Big5 file round-trips byte-for-byte unless it is edited.
enum class TextEncoding {
    UTF8,
    UTF8_BOM,
    UTF16LE, // always written with a BOM (as Windows Notepad does)
    UTF16BE, // always written with a BOM
    GB18030, // superset of GBK / CP936 and GB2312 (Simplified Chinese)
    Big5,    // Big5 / CP950 (Traditional Chinese)
};

// Display name, e.g. "UTF-8", "UTF-16 LE", "GB18030", "Big5".
std::string_view encoding_name(TextEncoding enc) noexcept;

// Parses a user-facing name or common alias, case-insensitively:
// utf8, utf-8, utf8bom, utf-16le, utf16, gbk, gb2312, cp936, gb18030, big5, cp950 ...
std::optional<TextEncoding> parse_encoding_name(std::string_view name) noexcept;

// Every encoding, in menu order.
inline constexpr TextEncoding kAllEncodings[] = {
    TextEncoding::UTF8,    TextEncoding::UTF8_BOM, TextEncoding::UTF16LE,
    TextEncoding::UTF16BE, TextEncoding::GB18030,  TextEncoding::Big5,
};

bool is_valid_utf8(std::string_view bytes) noexcept;

// Guesses the encoding of raw file bytes: BOMs first, then strict UTF-8, then
// BOM-less UTF-16, then GB18030 vs Big5 by which one yields more plausible
// Chinese text. Falls back to UTF8 when nothing decodes cleanly.
TextEncoding detect_encoding(std::string_view bytes) noexcept;

// Decodes raw bytes (BOM included, if any) to UTF-8. Strict: returns false and
// fills *error_out on any byte sequence that is invalid in `enc`.
bool decode_to_utf8(std::string_view bytes, TextEncoding enc, std::string& out,
                    std::string* error_out = nullptr);

// Encodes UTF-8 text to `enc` (adding a BOM for UTF8_BOM / UTF-16). Returns
// false and fills *error_out if the text holds a character `enc` cannot
// represent (possible with Big5) or is not valid UTF-8.
bool encode_from_utf8(std::string_view utf8, TextEncoding enc, std::string& out,
                      std::string* error_out = nullptr);

// Number of monospace cells a code point occupies: 2 for East Asian Wide and
// Fullwidth characters (CJK ideographs, kana, Hangul, fullwidth forms, CJK
// punctuation, most emoji), otherwise 1.
int codepoint_display_width(char32_t cp) noexcept;

// Decodes the UTF-8 sequence starting at text[pos]. Invalid bytes decode to
// U+FFFD and consume one byte. Returns the code point; *len gets the byte count.
char32_t utf8_decode_at(std::string_view text, size_t pos, size_t* len) noexcept;

} // namespace lotion
