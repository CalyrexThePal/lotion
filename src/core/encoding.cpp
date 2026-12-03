#include "lotion/encoding.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>

namespace lotion {

namespace {

#include "cjk_tables.inc"

constexpr size_t kLeadCount = 126;    // lead bytes 0x81..0xFE
constexpr size_t kGb2Trails = 190;    // 0x40..0x7E, 0x80..0xFE
constexpr size_t kBig5Trails = 157;   // 0x40..0x7E, 0xA1..0xFE
constexpr uint32_t kGb4SuppBase = 189000; // linear index of 0x90308130 (U+10000)
constexpr char16_t kUnmapped = 0xFFFD;

// ---------------------------------------------------------------------------
// UTF-8 helpers
// ---------------------------------------------------------------------------

void append_utf8(std::string& out, char32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

// Strict decode of one UTF-8 sequence. Returns false on malformed, overlong,
// surrogate or out-of-range sequences.
bool decode_utf8_strict(std::string_view s, size_t pos, char32_t& cp, size_t& len) noexcept {
    const auto b = [&](size_t i) { return static_cast<unsigned char>(s[pos + i]); };
    const unsigned char b0 = b(0);
    if (b0 < 0x80) {
        cp = b0;
        len = 1;
        return true;
    }
    size_t need = 0;
    char32_t min = 0;
    if ((b0 & 0xE0) == 0xC0) {
        need = 2; cp = b0 & 0x1F; min = 0x80;
    } else if ((b0 & 0xF0) == 0xE0) {
        need = 3; cp = b0 & 0x0F; min = 0x800;
    } else if ((b0 & 0xF8) == 0xF0) {
        need = 4; cp = b0 & 0x07; min = 0x10000;
    } else {
        return false;
    }
    if (pos + need > s.size()) {
        return false;
    }
    for (size_t i = 1; i < need; ++i) {
        if ((b(i) & 0xC0) != 0x80) {
            return false;
        }
        cp = (cp << 6) | (b(i) & 0x3F);
    }
    if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        return false;
    }
    len = need;
    return true;
}

// Expands one generated table (u8 literal per lead byte) into a flat array.
template <size_t Trails>
std::unique_ptr<std::array<char16_t, kLeadCount * Trails>> expand_rows(const char8_t* const* rows) {
    auto table = std::make_unique<std::array<char16_t, kLeadCount * Trails>>();
    table->fill(kUnmapped);
    for (size_t lead = 0; lead < kLeadCount; ++lead) {
        const std::string_view row(reinterpret_cast<const char*>(rows[lead]));
        size_t pos = 0;
        for (size_t cell = 0; cell < Trails && pos < row.size(); ++cell) {
            char32_t cp = 0;
            size_t len = 1;
            if (!decode_utf8_strict(row, pos, cp, len) || cp > 0xFFFF) {
                cp = kUnmapped;
            }
            (*table)[lead * Trails + cell] = static_cast<char16_t>(cp);
            pos += len;
        }
    }
    return table;
}

const std::array<char16_t, kLeadCount * kGb2Trails>& gb2_table() {
    static const auto table = expand_rows<kGb2Trails>(kGb2Rows);
    return *table;
}

const std::array<char16_t, kLeadCount * kBig5Trails>& big5_table() {
    static const auto table = expand_rows<kBig5Trails>(kBig5Rows);
    return *table;
}

// Reverse (Unicode -> code) maps for the BMP, built on first save. 0 = none.
template <size_t Trails>
std::unique_ptr<std::vector<uint16_t>> build_reverse(const std::array<char16_t, kLeadCount * Trails>& fwd,
                                                     int (*trail_byte)(size_t)) {
    auto rev = std::make_unique<std::vector<uint16_t>>(0x10000, 0);
    for (size_t lead = 0; lead < kLeadCount; ++lead) {
        for (size_t cell = 0; cell < Trails; ++cell) {
            const char16_t cp = fwd[lead * Trails + cell];
            if (cp == kUnmapped || (*rev)[cp] != 0) {
                continue; // first (lowest) code wins for duplicate mappings
            }
            (*rev)[cp] = static_cast<uint16_t>(((0x81 + lead) << 8) | static_cast<unsigned>(trail_byte(cell)));
        }
    }
    return rev;
}

int gb2_trail_byte(size_t cell) { return cell < 63 ? static_cast<int>(0x40 + cell) : static_cast<int>(0x80 + (cell - 63)); }
int big5_trail_byte(size_t cell) { return cell < 63 ? static_cast<int>(0x40 + cell) : static_cast<int>(0xA1 + (cell - 63)); }

int gb2_trail_index(unsigned char t) {
    if (t >= 0x40 && t <= 0x7E) return t - 0x40;
    if (t >= 0x80 && t <= 0xFE) return 63 + (t - 0x80);
    return -1;
}

int big5_trail_index(unsigned char t) {
    if (t >= 0x40 && t <= 0x7E) return t - 0x40;
    if (t >= 0xA1 && t <= 0xFE) return 63 + (t - 0xA1);
    return -1;
}

const std::vector<uint16_t>& gb2_reverse() {
    static const auto rev = build_reverse<kGb2Trails>(gb2_table(), gb2_trail_byte);
    return *rev;
}

const std::vector<uint16_t>& big5_reverse() {
    static const auto rev = [] {
        auto r = build_reverse<kBig5Trails>(big5_table(), big5_trail_byte);
        for (const auto& [cp, code] : kBig5Preferred) {
            (*r)[cp] = code; // U+5341 -> A451 (not A2CC); U+00A2 -> A246 (best fit)
        }
        return r;
    }();
    return *rev;
}

constexpr size_t kGb4RangeCount = sizeof(kGb4Ranges) / sizeof(kGb4Ranges[0]);

// GB18030 four-byte linear index (BMP area) -> code point.
char32_t gb4_linear_to_bmp(uint32_t lin) {
    size_t lo = 0;
    size_t hi = kGb4RangeCount;
    while (hi - lo > 1) { // last range whose start <= lin
        const size_t mid = (lo + hi) / 2;
        if (kGb4Ranges[mid][0] <= lin) lo = mid; else hi = mid;
    }
    return static_cast<char32_t>(kGb4Ranges[lo][1] + (lin - kGb4Ranges[lo][0]));
}

// BMP code point without a two-byte code -> GB18030 four-byte linear index.
uint32_t gb4_bmp_to_linear(char32_t cp) {
    size_t lo = 0;
    size_t hi = kGb4RangeCount;
    while (hi - lo > 1) { // last range whose first code point <= cp
        const size_t mid = (lo + hi) / 2;
        if (kGb4Ranges[mid][1] <= cp) lo = mid; else hi = mid;
    }
    return kGb4Ranges[lo][0] + static_cast<uint32_t>(cp - kGb4Ranges[lo][1]);
}

void append_gb4(std::string& out, uint32_t lin) {
    const uint32_t b4 = lin % 10; lin /= 10;
    const uint32_t b3 = lin % 126; lin /= 126;
    const uint32_t b2 = lin % 10; lin /= 10;
    out.push_back(static_cast<char>(0x81 + lin));
    out.push_back(static_cast<char>(0x30 + b2));
    out.push_back(static_cast<char>(0x81 + b3));
    out.push_back(static_cast<char>(0x30 + b4));
}

std::string hex_byte(unsigned char b) {
    static const char* digits = "0123456789ABCDEF";
    return std::string("0x") + digits[b >> 4] + digits[b & 0xF];
}

void set_error(std::string* error_out, std::string msg) {
    if (error_out) *error_out = std::move(msg);
}

// ---------------------------------------------------------------------------
// Decoders
// ---------------------------------------------------------------------------

bool decode_utf16(std::string_view s, bool big_endian, std::string& out, std::string* err) {
    if (s.size() % 2 != 0) {
        set_error(err, "UTF-16 data has an odd number of bytes");
        return false;
    }
    out.clear();
    out.reserve(s.size() + s.size() / 2);
    const auto unit = [&](size_t i) -> char16_t {
        const auto a = static_cast<unsigned char>(s[i]);
        const auto b = static_cast<unsigned char>(s[i + 1]);
        return static_cast<char16_t>(big_endian ? (a << 8) | b : (b << 8) | a);
    };
    for (size_t i = 0; i < s.size(); i += 2) {
        const char16_t u = unit(i);
        if (u >= 0xD800 && u <= 0xDBFF) {
            if (i + 3 < s.size()) {
                const char16_t lo = unit(i + 2);
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    append_utf8(out, 0x10000 + ((static_cast<char32_t>(u) - 0xD800) << 10) + (lo - 0xDC00));
                    i += 2;
                    continue;
                }
            }
            set_error(err, "Unpaired UTF-16 surrogate at byte " + std::to_string(i));
            return false;
        }
        if (u >= 0xDC00 && u <= 0xDFFF) {
            set_error(err, "Unpaired UTF-16 surrogate at byte " + std::to_string(i));
            return false;
        }
        append_utf8(out, u);
    }
    return true;
}

bool decode_gb18030(std::string_view s, std::string& out, std::string* err) {
    const auto& table = gb2_table();
    out.clear();
    out.reserve(s.size() + s.size() / 2);
    const size_t n = s.size();
    for (size_t i = 0; i < n;) {
        const auto b0 = static_cast<unsigned char>(s[i]);
        if (b0 < 0x80) {
            out.push_back(static_cast<char>(b0));
            ++i;
            continue;
        }
        if (b0 == 0x80 || b0 == 0xFF || i + 1 >= n) {
            set_error(err, "Invalid GB18030 byte " + hex_byte(b0) + " at offset " + std::to_string(i));
            return false;
        }
        const auto b1 = static_cast<unsigned char>(s[i + 1]);
        if (b1 >= 0x30 && b1 <= 0x39) {
            if (i + 3 >= n) {
                set_error(err, "Truncated GB18030 sequence at offset " + std::to_string(i));
                return false;
            }
            const auto b2 = static_cast<unsigned char>(s[i + 2]);
            const auto b3 = static_cast<unsigned char>(s[i + 3]);
            if (b2 < 0x81 || b2 > 0xFE || b3 < 0x30 || b3 > 0x39) {
                set_error(err, "Invalid GB18030 four-byte sequence at offset " + std::to_string(i));
                return false;
            }
            const uint32_t lin = (b0 - 0x81u) * 12600u + (b1 - 0x30u) * 1260u + (b2 - 0x81u) * 10u + (b3 - 0x30u);
            if (lin < kGb4BmpCount) {
                append_utf8(out, gb4_linear_to_bmp(lin));
            } else if (lin >= kGb4SuppBase && lin < kGb4SuppBase + 0x100000u) {
                append_utf8(out, 0x10000 + (lin - kGb4SuppBase));
            } else {
                set_error(err, "Unassigned GB18030 four-byte code at offset " + std::to_string(i));
                return false;
            }
            i += 4;
            continue;
        }
        const int t = gb2_trail_index(b1);
        const char16_t cp = t < 0 ? kUnmapped : table[(b0 - 0x81u) * kGb2Trails + static_cast<size_t>(t)];
        if (cp == kUnmapped) {
            set_error(err, "Invalid GB18030 sequence " + hex_byte(b0) + " " + hex_byte(b1) +
                               " at offset " + std::to_string(i));
            return false;
        }
        append_utf8(out, cp);
        i += 2;
    }
    return true;
}

bool decode_big5(std::string_view s, std::string& out, std::string* err) {
    const auto& table = big5_table();
    out.clear();
    out.reserve(s.size() + s.size() / 2);
    const size_t n = s.size();
    for (size_t i = 0; i < n;) {
        const auto b0 = static_cast<unsigned char>(s[i]);
        if (b0 < 0x80) {
            out.push_back(static_cast<char>(b0));
            ++i;
            continue;
        }
        const auto b1 = (i + 1 < n) ? static_cast<unsigned char>(s[i + 1]) : 0;
        const int t = (b0 >= 0x81 && b0 <= 0xFE) ? big5_trail_index(b1) : -1;
        const char16_t cp = t < 0 ? kUnmapped : table[(b0 - 0x81u) * kBig5Trails + static_cast<size_t>(t)];
        if (cp == kUnmapped) {
            set_error(err, "Invalid Big5 sequence at offset " + std::to_string(i));
            return false;
        }
        append_utf8(out, cp);
        i += 2;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Detection heuristics
// ---------------------------------------------------------------------------

bool has_prefix(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

// How much decoded text looks like real Chinese prose: common ideographs and
// CJK punctuation score up; kana, box drawing, Cyrillic/Greek and private-use
// characters (typical when a GBK file is read as Big5 or vice versa) score down.
long plausibility_score(std::string_view utf8) {
    long score = 0;
    for (size_t i = 0; i < utf8.size();) {
        size_t len = 1;
        const char32_t cp = utf8_decode_at(utf8, i, &len);
        i += len;
        if (cp < 0x80) continue;
        if (cp >= 0x4E00 && cp <= 0x9FFF) score += 2;
        else if ((cp >= 0x3000 && cp <= 0x303F) || (cp >= 0xFF00 && cp <= 0xFFEF) ||
                 (cp >= 0x2010 && cp <= 0x206F)) score += 1;
        else if ((cp >= 0x3040 && cp <= 0x30FF) || (cp >= 0x2500 && cp <= 0x257F) ||
                 (cp >= 0x0370 && cp <= 0x04FF) || (cp >= 0x3400 && cp <= 0x4DBF)) score -= 1;
        else if (cp >= 0xE000 && cp <= 0xF8FF) score -= 3;
    }
    return score;
}

// Text-like decoded content: no C0 controls besides whitespace, no noncharacters.
bool looks_like_text(std::string_view utf8) {
    for (size_t i = 0; i < utf8.size();) {
        size_t len = 1;
        const char32_t cp = utf8_decode_at(utf8, i, &len);
        i += len;
        if ((cp < 0x20 && cp != '\t' && cp != '\n' && cp != '\r' && cp != '\f') || cp == 0x7F ||
            cp == 0xFFFE || cp == 0xFFFF) {
            return false;
        }
    }
    return true;
}

// BOM-less UTF-16: NUL bytes on at least half of the code units, nearly all on
// one byte parity (ASCII-heavy UTF-16 text), and the result must read as text,
// so binary files and UTF-8 with a stray NUL are not misdetected.
std::optional<TextEncoding> sniff_utf16(std::string_view s) {
    if (s.size() < 4 || s.size() % 2 != 0) {
        return std::nullopt;
    }
    size_t even_zero = 0;
    size_t odd_zero = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\0') (i % 2 == 0 ? even_zero : odd_zero)++;
    }
    const size_t units = s.size() / 2;
    std::string scratch;
    if (odd_zero * 2 >= units && even_zero * 8 < odd_zero && decode_utf16(s, false, scratch, nullptr) &&
        looks_like_text(scratch)) {
        return TextEncoding::UTF16LE;
    }
    if (even_zero * 2 >= units && odd_zero * 8 < even_zero && decode_utf16(s, true, scratch, nullptr) &&
        looks_like_text(scratch)) {
        return TextEncoding::UTF16BE;
    }
    return std::nullopt;
}

// Byte-level statistics over the double-byte codes of a GB18030 or Big5 reading.
struct DbcsStats {
    size_t pairs = 0;        // two-byte codes
    size_t common = 0;       // ... in the encoding's frequent-character area
};

// GB2312 area: symbols/punctuation rows A1..A3 and level-1 hanzi B0..D7 (the
// 3755 most frequent simplified characters), trail A1..FE.
DbcsStats gb_stats(std::string_view s) {
    DbcsStats st;
    for (size_t i = 0; i < s.size();) {
        const auto b0 = static_cast<unsigned char>(s[i]);
        if (b0 < 0x80 || i + 1 >= s.size()) { ++i; continue; }
        const auto b1 = static_cast<unsigned char>(s[i + 1]);
        if (b1 >= 0x30 && b1 <= 0x39) { i += 4; continue; } // four-byte code
        ++st.pairs;
        if (b1 >= 0xA1 && ((b0 >= 0xA1 && b0 <= 0xA3) || (b0 >= 0xB0 && b0 <= 0xD7))) ++st.common;
        i += 2;
    }
    return st;
}

// Big5 area: punctuation A140..A3BF and the 5401 frequent hanzi A440..C67E.
DbcsStats big5_stats(std::string_view s) {
    DbcsStats st;
    for (size_t i = 0; i < s.size();) {
        const auto b0 = static_cast<unsigned char>(s[i]);
        if (b0 < 0x80 || i + 1 >= s.size()) { ++i; continue; }
        ++st.pairs;
        if (b0 >= 0xA1 && b0 <= 0xC6) ++st.common;
        i += 2;
    }
    return st;
}

// Latin-1 / Windows-1252 text ("M\xFCller", "Gr\xFC\xDF" "e") parses as
// GB18030. The bytes are walked in GB18030 character units, so a Chinese
// character whose trail byte happens to be an ASCII letter ("\xD5" "f" = 說)
// stays part of its run. A run of non-ASCII characters looks Latin when it is a
// single two-byte code that is either
//   - an accented letter (C0..FF) plus an ASCII-letter "trail", next to an
//     ASCII letter (M\xFC|ller, \xC5n|gstr\xF6m|), or
//   - two Latin-1 letters, the first lowercase-range (D8..FF), between ASCII
//     letters (Gr\xFC\xDF|e).
// Chinese text has longer runs, usually next to spaces or punctuation. True if
// most runs look Latin.
bool looks_like_latin1(std::string_view s) {
    const auto byte = [&](size_t i) { return static_cast<unsigned char>(s[i]); };
    const auto is_letter = [&](size_t i) {
        const unsigned char c = byte(i);
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    };
    const auto is_latin1_letter = [](unsigned char c) { return c >= 0xC0 && c != 0xD7 && c != 0xF7; };
    size_t runs = 0;
    size_t latin_runs = 0;
    for (size_t i = 0; i < s.size();) {
        if (byte(i) < 0x80) { ++i; continue; }
        const size_t start = i;
        size_t codes = 0;
        while (i < s.size() && byte(i) >= 0x80) { // one run of non-ASCII characters
            const bool four = i + 3 < s.size() && byte(i + 1) >= 0x30 && byte(i + 1) <= 0x39;
            i = std::min(s.size(), i + (four ? 4 : 2));
            ++codes;
        }
        ++runs;
        if (codes != 1 || i - start != 2) {
            continue;
        }
        const bool letter_before = start > 0 && is_letter(start - 1);
        const bool letter_after = i < s.size() && is_letter(i);
        const bool letter_trail = is_letter(start + 1);
        const unsigned char lead = byte(start);
        // Latin-1 accented letters are C0..FF, which excludes GBK's extension
        // rows 81..BF where most traditional characters live. Mid-word accents
        // are lowercase (DF..FF), which excludes GB2312's 3755 most frequent
        // hanzi (leads B0..D7).
        if ((letter_trail && is_latin1_letter(lead) && (letter_before || letter_after)) ||
            (lead >= 0xD8 && is_latin1_letter(lead) && is_latin1_letter(byte(start + 1)) && letter_before &&
             letter_after)) {
            ++latin_runs;
        }
    }
    return runs > 0 && latin_runs * 2 > runs;
}

char ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

} // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

std::string_view encoding_name(TextEncoding enc) noexcept {
    switch (enc) {
        case TextEncoding::UTF8: return "UTF-8";
        case TextEncoding::UTF8_BOM: return "UTF-8 BOM";
        case TextEncoding::UTF16LE: return "UTF-16 LE";
        case TextEncoding::UTF16BE: return "UTF-16 BE";
        case TextEncoding::GB18030: return "GB18030";
        case TextEncoding::Big5: return "Big5";
    }
    return "UTF-8";
}

std::optional<TextEncoding> parse_encoding_name(std::string_view name) noexcept {
    std::string key;
    for (char c : name) {
        if (c != '-' && c != '_' && c != ' ') key.push_back(ascii_lower(c));
    }
    if (key == "utf8") return TextEncoding::UTF8;
    if (key == "utf8bom" || key == "utf8sig") return TextEncoding::UTF8_BOM;
    if (key == "utf16" || key == "utf16le" || key == "unicode" || key == "ucs2") return TextEncoding::UTF16LE;
    if (key == "utf16be" || key == "unicodebigendian") return TextEncoding::UTF16BE;
    if (key == "gb18030" || key == "gbk" || key == "gb2312" || key == "cp936" || key == "936" ||
        key == "euccn" || key == "chinese" || key == "simplifiedchinese") return TextEncoding::GB18030;
    if (key == "big5" || key == "cp950" || key == "950" || key == "traditionalchinese") return TextEncoding::Big5;
    return std::nullopt;
}

bool is_valid_utf8(std::string_view bytes) noexcept {
    for (size_t i = 0; i < bytes.size();) {
        if (static_cast<unsigned char>(bytes[i]) < 0x80) {
            ++i;
            continue;
        }
        char32_t cp = 0;
        size_t len = 0;
        if (!decode_utf8_strict(bytes, i, cp, len)) {
            return false;
        }
        i += len;
    }
    return true;
}

TextEncoding detect_encoding(std::string_view bytes) noexcept {
    if (has_prefix(bytes, "\xEF\xBB\xBF")) return TextEncoding::UTF8_BOM;
    if (has_prefix(bytes, "\xFF\xFE")) return TextEncoding::UTF16LE;
    if (has_prefix(bytes, "\xFE\xFF")) return TextEncoding::UTF16BE;

    // Pure ASCII and valid UTF-8 (the overwhelmingly common case) without
    // touching the CJK tables.
    const bool valid_utf8 = is_valid_utf8(bytes);
    if (valid_utf8 && bytes.find('\0') == std::string_view::npos) {
        return TextEncoding::UTF8;
    }

    try {
        if (const auto utf16 = sniff_utf16(bytes)) {
            return *utf16;
        }
        if (valid_utf8) {
            return TextEncoding::UTF8; // valid UTF-8 that happens to contain NULs
        }
        std::string gb;
        std::string big5;
        const DbcsStats gs = gb_stats(bytes);
        // Only the GB18030 reading needs the Latin-1 guard: Big5 trail bytes
        // can be ASCII letters, and Big5 has its own frequent-area check below.
        const bool gb_ok = !looks_like_latin1(bytes) && decode_gb18030(bytes, gb, nullptr);
        const bool big5_ok = decode_big5(bytes, big5, nullptr);
        const DbcsStats bs = big5_stats(bytes);
        if (gb_ok && big5_ok) {
            // Prefer the reading with more characters from that standard's
            // frequent-character area, then the more Chinese-looking text.
            // Remaining ties go to GB18030 (Simplified files are more common).
            if (bs.common != gs.common) {
                return bs.common > gs.common ? TextEncoding::Big5 : TextEncoding::GB18030;
            }
            return plausibility_score(big5) > plausibility_score(gb) ? TextEncoding::Big5 : TextEncoding::GB18030;
        }
        if (gb_ok) return TextEncoding::GB18030;
        // Real Big5 prose is overwhelmingly frequent characters (A1..C6 leads);
        // Latin-1 that merely parses as Big5 ("\xC5ngstr\xF6m") is not.
        if (big5_ok && bs.common * 4 >= bs.pairs * 3) return TextEncoding::Big5;
    } catch (...) {
        // Allocation failure: fall through to the raw UTF-8 fallback.
    }
    return TextEncoding::UTF8;
}

bool decode_to_utf8(std::string_view bytes, TextEncoding enc, std::string& out, std::string* error_out) {
    switch (enc) {
        case TextEncoding::UTF8:
        case TextEncoding::UTF8_BOM:
            if (has_prefix(bytes, "\xEF\xBB\xBF")) bytes.remove_prefix(3);
            if (!is_valid_utf8(bytes)) {
                set_error(error_out, "File is not valid UTF-8");
                return false;
            }
            out.assign(bytes);
            return true;
        case TextEncoding::UTF16LE:
            if (has_prefix(bytes, "\xFF\xFE")) bytes.remove_prefix(2);
            return decode_utf16(bytes, false, out, error_out);
        case TextEncoding::UTF16BE:
            if (has_prefix(bytes, "\xFE\xFF")) bytes.remove_prefix(2);
            return decode_utf16(bytes, true, out, error_out);
        case TextEncoding::GB18030:
            return decode_gb18030(bytes, out, error_out);
        case TextEncoding::Big5:
            return decode_big5(bytes, out, error_out);
    }
    return false;
}

bool encode_from_utf8(std::string_view utf8, TextEncoding enc, std::string& out, std::string* error_out) {
    out.clear();
    if (enc == TextEncoding::UTF8 || enc == TextEncoding::UTF8_BOM) {
        if (enc == TextEncoding::UTF8_BOM) out = "\xEF\xBB\xBF";
        out.append(utf8); // written verbatim, exactly as before encodings existed
        return true;
    }

    out.reserve(enc == TextEncoding::UTF16LE || enc == TextEncoding::UTF16BE ? utf8.size() * 2 + 2 : utf8.size());
    if (enc == TextEncoding::UTF16LE) out = "\xFF\xFE";
    if (enc == TextEncoding::UTF16BE) out = "\xFE\xFF";

    const std::vector<uint16_t>* reverse = nullptr;
    if (enc == TextEncoding::GB18030) reverse = &gb2_reverse();
    if (enc == TextEncoding::Big5) reverse = &big5_reverse();

    size_t line = 1;
    for (size_t i = 0; i < utf8.size();) {
        char32_t cp = 0;
        size_t len = 0;
        if (!decode_utf8_strict(utf8, i, cp, len)) {
            set_error(error_out, "Text is not valid UTF-8 (line " + std::to_string(line) + ")");
            return false;
        }
        i += len;
        if (cp == '\n') ++line;

        if (enc == TextEncoding::UTF16LE || enc == TextEncoding::UTF16BE) {
            const auto put = [&](char32_t u) {
                const char hi = static_cast<char>((u >> 8) & 0xFF);
                const char lo = static_cast<char>(u & 0xFF);
                if (enc == TextEncoding::UTF16LE) { out.push_back(lo); out.push_back(hi); }
                else { out.push_back(hi); out.push_back(lo); }
            };
            if (cp >= 0x10000) {
                put(0xD800 + ((cp - 0x10000) >> 10));
                put(0xDC00 + ((cp - 0x10000) & 0x3FF));
            } else {
                put(cp);
            }
            continue;
        }

        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
            continue;
        }
        const uint16_t code = cp <= 0xFFFF ? (*reverse)[cp] : 0;
        if (code != 0) {
            out.push_back(static_cast<char>(code >> 8));
            out.push_back(static_cast<char>(code & 0xFF));
            continue;
        }
        if (enc == TextEncoding::GB18030) {
            // GB18030 covers all of Unicode: everything else is a four-byte code.
            append_gb4(out, cp >= 0x10000 ? kGb4SuppBase + static_cast<uint32_t>(cp - 0x10000)
                                          : gb4_bmp_to_linear(cp));
            continue;
        }
        char buf[16];
        std::snprintf(buf, sizeof(buf), "U+%04X", static_cast<unsigned>(cp));
        std::string ch;
        append_utf8(ch, cp);
        set_error(error_out, "Character '" + ch + "' (" + buf + ") on line " + std::to_string(line) +
                                 " cannot be saved as " + std::string(encoding_name(enc)) +
                                 "; save with UTF-8 or GB18030 instead");
        return false;
    }
    return true;
}

int codepoint_display_width(char32_t cp) noexcept {
    if (cp < 0x1100) return 1;
    struct Range { char32_t lo, hi; };
    static constexpr Range kWide[] = {
        {0x1100, 0x115F},   {0x231A, 0x231B},   {0x2329, 0x232A},   {0x23E9, 0x23EC},
        {0x23F0, 0x23F0},   {0x23F3, 0x23F3},   {0x25FD, 0x25FE},   {0x2614, 0x2615},
        {0x2648, 0x2653},   {0x267F, 0x267F},   {0x2693, 0x2693},   {0x26A1, 0x26A1},
        {0x26AA, 0x26AB},   {0x26BD, 0x26BE},   {0x26C4, 0x26C5},   {0x26CE, 0x26CE},
        {0x26D4, 0x26D4},   {0x26EA, 0x26EA},   {0x26F2, 0x26F3},   {0x26F5, 0x26F5},
        {0x26FA, 0x26FA},   {0x26FD, 0x26FD},   {0x2705, 0x2705},   {0x270A, 0x270B},
        {0x2728, 0x2728},   {0x274C, 0x274C},   {0x274E, 0x274E},   {0x2753, 0x2755},
        {0x2757, 0x2757},   {0x2795, 0x2797},   {0x27B0, 0x27B0},   {0x27BF, 0x27BF},
        {0x2B1B, 0x2B1C},   {0x2B50, 0x2B50},   {0x2B55, 0x2B55},   {0x2E80, 0x303E},
        {0x3041, 0x33FF},   {0x3400, 0x4DBF},   {0x4E00, 0x9FFF},   {0xA000, 0xA4CF},
        {0xA960, 0xA97F},   {0xAC00, 0xD7A3},   {0xF900, 0xFAFF},   {0xFE10, 0xFE19},
        {0xFE30, 0xFE6F},   {0xFF00, 0xFF60},   {0xFFE0, 0xFFE6},   {0x16FE0, 0x16FE4},
        {0x17000, 0x18CFF}, {0x1B000, 0x1B2FF}, {0x1F004, 0x1F004}, {0x1F0CF, 0x1F0CF},
        {0x1F18E, 0x1F18E}, {0x1F191, 0x1F19A}, {0x1F200, 0x1F251}, {0x1F300, 0x1F64F},
        {0x1F680, 0x1F6FF}, {0x1F900, 0x1F9FF}, {0x1FA70, 0x1FAFF}, {0x20000, 0x2FFFD},
        {0x30000, 0x3FFFD},
    };
    const auto* it = std::upper_bound(std::begin(kWide), std::end(kWide), cp,
                                      [](char32_t v, const Range& r) { return v < r.lo; });
    if (it == std::begin(kWide)) return 1;
    --it;
    return cp <= it->hi ? 2 : 1;
}

char32_t utf8_decode_at(std::string_view text, size_t pos, size_t* len) noexcept {
    char32_t cp = 0;
    size_t n = 1;
    if (pos >= text.size()) {
        if (len) *len = 0;
        return 0;
    }
    if (!decode_utf8_strict(text, pos, cp, n)) {
        cp = 0xFFFD;
        n = 1;
    }
    if (len) *len = n;
    return cp;
}

} // namespace lotion
