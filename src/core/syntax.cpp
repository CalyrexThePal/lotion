#include "lotion/syntax.hpp"
#include "lotion/piece_table.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>

namespace lotion {

namespace {

std::string to_lower_copy(std::string_view sv) {
    std::string out(sv.size(), '\0');
    for (size_t i = 0; i < sv.size(); ++i) {
        const char c = sv[i];
        out[i] = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return out;
}

inline bool is_ident_start(char c) noexcept {
    const unsigned char uc = static_cast<unsigned char>(c);
    return std::isalpha(uc) != 0 || uc == '_' || uc >= 0x80u;
}

inline bool is_ident_char(char c) noexcept {
    const unsigned char uc = static_cast<unsigned char>(c);
    return std::isalnum(uc) != 0 || uc == '_' || uc >= 0x80u;
}

inline bool is_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

inline bool is_hex_digit(char c) noexcept {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

inline bool is_all_upper_ident(std::string_view s) noexcept {
    if (s.size() < 2) return false;
    bool has_alpha = false;
    for (char c : s) {
        if (c >= 'a' && c <= 'z') return false;
        if (c >= 'A' && c <= 'Z') has_alpha = true;
    }
    return has_alpha;
}

inline bool is_pascal_case(std::string_view s) noexcept {
    if (s.size() < 2) return false;
    if (!(s[0] >= 'A' && s[0] <= 'Z')) return false;
    for (size_t i = 1; i < s.size(); ++i) {
        if (s[i] >= 'a' && s[i] <= 'z') return true;
    }
    return false;
}

inline void push_token(std::vector<Token>& out, size_t start, size_t len, TokenKind kind) {
    if (len == 0) return;
    if (!out.empty() && out.back().kind == kind &&
        static_cast<size_t>(out.back().start) + out.back().length == start) {
        out.back().length += static_cast<uint32_t>(len);
        return;
    }
    out.push_back(Token{static_cast<uint32_t>(start), static_cast<uint32_t>(len), kind});
}

template <size_t N>
bool in_word_list(std::string_view word, const std::array<std::string_view, N>& list) noexcept {
    for (std::string_view item : list) {
        if (item == word) return true;
    }
    return false;
}

bool next_non_ws_is(std::string_view line, size_t pos, char target) noexcept {
    while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
    return pos < line.size() && line[pos] == target;
}

size_t scan_number(std::string_view line, size_t start, bool allow_apostrophe = false) noexcept {
    size_t i = start;
    const size_t n = line.size();
    if (i + 1 < n && line[i] == '0' && (line[i + 1] == 'x' || line[i + 1] == 'X')) {
        i += 2;
        while (i < n && (is_hex_digit(line[i]) || line[i] == '_' || (allow_apostrophe && line[i] == '\''))) ++i;
    } else if (i + 1 < n && line[i] == '0' && (line[i + 1] == 'b' || line[i + 1] == 'B')) {
        i += 2;
        while (i < n && (line[i] == '0' || line[i] == '1' || line[i] == '_' || (allow_apostrophe && line[i] == '\''))) ++i;
    } else {
        while (i < n && (is_digit(line[i]) || line[i] == '_' || (allow_apostrophe && line[i] == '\''))) ++i;
        if (i < n && line[i] == '.' && i + 1 < n && is_digit(line[i + 1])) {
            ++i;
            while (i < n && (is_digit(line[i]) || line[i] == '_' || (allow_apostrophe && line[i] == '\''))) ++i;
        }
        if (i < n && (line[i] == 'e' || line[i] == 'E')) {
            size_t j = i + 1;
            if (j < n && (line[j] == '+' || line[j] == '-')) ++j;
            if (j < n && is_digit(line[j])) {
                i = j;
                while (i < n && (is_digit(line[i]) || line[i] == '_')) ++i;
            }
        }
    }
    // Optional numeric suffix (u, ul, ull, f, i32, usize, etc.)
    while (i < n && is_ident_char(line[i])) ++i;
    return i;
}

size_t scan_quoted_string(std::string_view line, size_t start, char quote) noexcept {
    size_t i = start + 1;
    const size_t n = line.size();
    while (i < n) {
        if (line[i] == '\\' && i + 1 < n) {
            i += 2;
            continue;
        }
        if (line[i] == quote) {
            return i + 1;
        }
        ++i;
    }
    return n;
}

bool is_operator_char(char c) noexcept {
    switch (c) {
        case '+': case '-': case '*': case '/': case '%':
        case '=': case '!': case '<': case '>': case '&':
        case '|': case '^': case '~': case '?':
            return true;
        default:
            return false;
    }
}

bool is_punct_char(char c) noexcept {
    switch (c) {
        case '(': case ')': case '{': case '}': case '[': case ']':
        case ';': case ',': case '.': case ':':
            return true;
        default:
            return false;
    }
}

// ---------------------------------------------------------------------------
// C / C++ Tokenizer
// ---------------------------------------------------------------------------

constexpr std::array<std::string_view, 54> kCppKeywords = {
    "alignas", "alignof", "and", "asm", "auto", "class", "concept", "const",
    "consteval", "constexpr", "constinit", "const_cast", "decltype", "default",
    "delete", "dynamic_cast", "enum", "explicit", "export", "extern", "final",
    "friend", "inline", "mutable", "namespace", "new", "noexcept", "operator",
    "override", "private", "protected", "public", "register", "reinterpret_cast",
    "requires", "sizeof", "static", "static_assert", "static_cast", "struct",
    "template", "thread_local", "typedef", "typeid", "typename", "union",
    "using", "virtual", "volatile", "module", "import", "co_await", "co_return",
    "co_yield"
};

constexpr std::array<std::string_view, 14> kCppControlFlow = {
    "if", "else", "for", "while", "do", "switch", "case", "break",
    "continue", "return", "goto", "try", "catch", "throw"
};

constexpr std::array<std::string_view, 32> kCppTypes = {
    "void", "bool", "char", "char8_t", "char16_t", "char32_t", "wchar_t",
    "short", "int", "long", "signed", "unsigned", "float", "double",
    "size_t", "ptrdiff_t", "intptr_t", "uintptr_t",
    "int8_t", "int16_t", "int32_t", "int64_t",
    "uint8_t", "uint16_t", "uint32_t", "uint64_t",
    "string", "string_view", "vector", "optional", "unique_ptr", "shared_ptr"
};

constexpr std::array<std::string_view, 5> kCppConstants = {
    "true", "false", "nullptr", "NULL", "this"
};

LineState tokenize_cpp(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t i = 0;

    // Handle continuation of multiline block comment
    if (state.mode == LexMode::BlockComment) {
        const size_t end = line.find("*/");
        if (end == std::string_view::npos) {
            push_token(out, 0, n, TokenKind::Comment);
            return state;
        }
        push_token(out, 0, end + 2, TokenKind::Comment);
        i = end + 2;
        state = LineState{};
    } else if (state.mode == LexMode::RawString) {
        const size_t end = line.find(")\"");
        if (end == std::string_view::npos) {
            push_token(out, 0, n, TokenKind::String);
            return state;
        }
        push_token(out, 0, end + 2, TokenKind::String);
        i = end + 2;
        state = LineState{};
    }

    // Check leading preprocessor directive
    size_t ws = i;
    while (ws < n && (line[ws] == ' ' || line[ws] == '\t')) ++ws;
    if (i == 0 && ws < n && line[ws] == '#') {
        size_t j = ws + 1;
        while (j < n && (line[j] == ' ' || line[j] == '\t')) ++j;
        size_t dir_start = j;
        while (j < n && is_ident_char(line[j])) ++j;
        push_token(out, ws, j - ws, TokenKind::Preprocessor);
        const std::string_view directive = line.substr(dir_start, j - dir_start);
        i = j;

        if (directive == "include") {
            while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
            if (i < n && (line[i] == '<' || line[i] == '"')) {
                const char close = (line[i] == '<') ? '>' : '"';
                size_t k = i + 1;
                while (k < n && line[k] != close) ++k;
                if (k < n) ++k;
                push_token(out, i, k - i, TokenKind::String);
                i = k;
            }
        }
    }

    while (i < n) {
        const char c = line[i];
        if (c == ' ' || c == '\t') {
            ++i;
            continue;
        }
        // Line comment
        if (c == '/' && i + 1 < n && line[i + 1] == '/') {
            push_token(out, i, n - i, TokenKind::Comment);
            return state;
        }
        // Block comment
        if (c == '/' && i + 1 < n && line[i + 1] == '*') {
            const size_t end = line.find("*/", i + 2);
            if (end == std::string_view::npos) {
                push_token(out, i, n - i, TokenKind::Comment);
                state.mode = LexMode::BlockComment;
                return state;
            }
            push_token(out, i, end + 2 - i, TokenKind::Comment);
            i = end + 2;
            continue;
        }
        // Raw string R"(...)"
        if (c == 'R' && i + 2 < n && line[i + 1] == '"' && line[i + 2] == '(') {
            const size_t end = line.find(")\"", i + 3);
            if (end == std::string_view::npos) {
                push_token(out, i, n - i, TokenKind::String);
                state.mode = LexMode::RawString;
                return state;
            }
            push_token(out, i, end + 2 - i, TokenKind::String);
            i = end + 2;
            continue;
        }
        // String / char literal
        if (c == '"' || c == '\'') {
            const size_t end = scan_quoted_string(line, i, c);
            push_token(out, i, end - i, TokenKind::String);
            i = end;
            continue;
        }
        // Number
        if (is_digit(c) || (c == '.' && i + 1 < n && is_digit(line[i + 1]))) {
            const size_t end = scan_number(line, i, true);
            push_token(out, i, end - i, TokenKind::Number);
            i = end;
            continue;
        }
        // Identifier
        if (is_ident_start(c)) {
            size_t j = i + 1;
            while (j < n && is_ident_char(line[j])) ++j;
            const std::string_view word = line.substr(i, j - i);
            TokenKind kind = TokenKind::Plain;
            if (in_word_list(word, kCppControlFlow)) {
                kind = TokenKind::ControlFlow;
            } else if (in_word_list(word, kCppKeywords)) {
                kind = TokenKind::Keyword;
            } else if (in_word_list(word, kCppConstants)) {
                kind = TokenKind::Constant;
            } else if (in_word_list(word, kCppTypes)) {
                kind = TokenKind::Type;
            } else if (word == "std") {
                kind = TokenKind::Type;
            } else if (next_non_ws_is(line, j, '(')) {
                kind = TokenKind::Function;
            } else if (is_all_upper_ident(word)) {
                kind = TokenKind::Constant;
            } else if (is_pascal_case(word)) {
                kind = TokenKind::Type;
            }
            push_token(out, i, j - i, kind);
            i = j;
            continue;
        }
        // Scope / arrow operators
        if ((c == ':' && i + 1 < n && line[i + 1] == ':') ||
            (c == '-' && i + 1 < n && line[i + 1] == '>')) {
            push_token(out, i, 2, TokenKind::Operator);
            i += 2;
            continue;
        }
        if (is_operator_char(c)) {
            push_token(out, i, 1, TokenKind::Operator);
            ++i;
            continue;
        }
        if (is_punct_char(c)) {
            push_token(out, i, 1, TokenKind::Punctuation);
            ++i;
            continue;
        }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

// ---------------------------------------------------------------------------
// Python Tokenizer
// ---------------------------------------------------------------------------

constexpr std::array<std::string_view, 18> kPyKeywords = {
    "def", "class", "lambda", "import", "from", "as", "global", "nonlocal",
    "del", "in", "is", "not", "and", "or", "async", "assert", "type", "match"
};

constexpr std::array<std::string_view, 16> kPyControlFlow = {
    "if", "elif", "else", "for", "while", "break", "continue", "return",
    "yield", "try", "except", "finally", "raise", "with", "pass", "await"
};

constexpr std::array<std::string_view, 18> kPyTypes = {
    "int", "float", "str", "bool", "bytes", "list", "dict", "set", "tuple",
    "object", "Any", "Optional", "Union", "List", "Dict", "Tuple", "Set", "Callable"
};

constexpr std::array<std::string_view, 5> kPyConstants = {
    "True", "False", "None", "self", "cls"
};

LineState tokenize_python(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t i = 0;

    if (state.mode == LexMode::TripleDoubleString || state.mode == LexMode::TripleSingleString) {
        const std::string_view delim = (state.mode == LexMode::TripleDoubleString) ? "\"\"\"" : "'''";
        size_t pos = 0;
        while (pos < n) {
            if (line[pos] == '\\' && pos + 1 < n) {
                pos += 2;
                continue;
            }
            if (pos + 3 <= n && line.substr(pos, 3) == delim) {
                push_token(out, 0, pos + 3, TokenKind::String);
                i = pos + 3;
                state = LineState{};
                break;
            }
            ++pos;
        }
        if (state.mode != LexMode::Normal) {
            push_token(out, 0, n, TokenKind::String);
            return state;
        }
    }

    while (i < n) {
        const char c = line[i];
        if (c == ' ' || c == '\t') {
            ++i;
            continue;
        }
        if (c == '#') {
            push_token(out, i, n - i, TokenKind::Comment);
            return state;
        }
        // Decorator
        if (c == '@' && (i == 0 || line[i - 1] == ' ' || line[i - 1] == '\t')) {
            size_t j = i + 1;
            while (j < n && (is_ident_char(line[j]) || line[j] == '.')) ++j;
            push_token(out, i, j - i, TokenKind::Preprocessor);
            i = j;
            continue;
        }
        // Triple-quoted strings
        if ((c == '"' || c == '\'') && i + 2 < n && line[i + 1] == c && line[i + 2] == c) {
            const std::string_view delim = (c == '"') ? "\"\"\"" : "'''";
            size_t j = i + 3;
            bool closed = false;
            while (j < n) {
                if (line[j] == '\\' && j + 1 < n) {
                    j += 2;
                    continue;
                }
                if (j + 3 <= n && line.substr(j, 3) == delim) {
                    j += 3;
                    closed = true;
                    break;
                }
                ++j;
            }
            push_token(out, i, j - i, TokenKind::String);
            if (!closed) {
                state.mode = (c == '"') ? LexMode::TripleDoubleString : LexMode::TripleSingleString;
                return state;
            }
            i = j;
            continue;
        }
        // Prefix + string (f"", r"", b"", u"")
        if ((c == 'f' || c == 'r' || c == 'b' || c == 'u' || c == 'F' || c == 'R' || c == 'B') &&
            i + 1 < n && (line[i + 1] == '"' || line[i + 1] == '\'')) {
            const char q = line[i + 1];
            if (i + 3 < n && line[i + 2] == q && line[i + 3] == q) {
                const std::string_view delim = (q == '"') ? "\"\"\"" : "'''";
                size_t j = i + 4;
                bool closed = false;
                while (j < n) {
                    if (line[j] == '\\' && j + 1 < n) { j += 2; continue; }
                    if (j + 3 <= n && line.substr(j, 3) == delim) { j += 3; closed = true; break; }
                    ++j;
                }
                push_token(out, i, j - i, TokenKind::String);
                if (!closed) {
                    state.mode = (q == '"') ? LexMode::TripleDoubleString : LexMode::TripleSingleString;
                    return state;
                }
                i = j;
                continue;
            }
            const size_t end = scan_quoted_string(line, i + 1, q);
            push_token(out, i, end - i, TokenKind::String);
            i = end;
            continue;
        }
        if (c == '"' || c == '\'') {
            const size_t end = scan_quoted_string(line, i, c);
            push_token(out, i, end - i, TokenKind::String);
            i = end;
            continue;
        }
        if (is_digit(c)) {
            const size_t end = scan_number(line, i);
            push_token(out, i, end - i, TokenKind::Number);
            i = end;
            continue;
        }
        if (is_ident_start(c)) {
            size_t j = i + 1;
            while (j < n && is_ident_char(line[j])) ++j;
            const std::string_view word = line.substr(i, j - i);
            TokenKind kind = TokenKind::Plain;
            if (in_word_list(word, kPyControlFlow)) {
                kind = TokenKind::ControlFlow;
            } else if (in_word_list(word, kPyKeywords)) {
                kind = TokenKind::Keyword;
            } else if (in_word_list(word, kPyConstants)) {
                kind = TokenKind::Constant;
            } else if (in_word_list(word, kPyTypes)) {
                kind = TokenKind::Type;
            } else if (next_non_ws_is(line, j, '(')) {
                kind = TokenKind::Function;
            } else if (is_all_upper_ident(word)) {
                kind = TokenKind::Constant;
            } else if (is_pascal_case(word)) {
                kind = TokenKind::Type;
            }
            push_token(out, i, j - i, kind);
            i = j;
            continue;
        }
        if (is_operator_char(c)) {
            push_token(out, i, 1, TokenKind::Operator);
            ++i;
            continue;
        }
        if (is_punct_char(c)) {
            push_token(out, i, 1, TokenKind::Punctuation);
            ++i;
            continue;
        }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

// ---------------------------------------------------------------------------
// JavaScript / TypeScript Tokenizer
// ---------------------------------------------------------------------------

constexpr std::array<std::string_view, 34> kJsKeywords = {
    "const", "let", "var", "function", "class", "extends", "implements",
    "interface", "type", "enum", "namespace", "import", "from", "export",
    "default", "new", "delete", "typeof", "instanceof", "in", "of", "as",
    "async", "static", "public", "private", "protected", "readonly",
    "abstract", "declare", "keyof", "infer", "get", "set"
};

constexpr std::array<std::string_view, 16> kJsControlFlow = {
    "if", "else", "for", "while", "do", "switch", "case", "break",
    "continue", "return", "try", "catch", "finally", "throw", "yield", "await"
};

constexpr std::array<std::string_view, 18> kJsTypes = {
    "string", "number", "boolean", "void", "any", "unknown", "never",
    "object", "symbol", "bigint", "Array", "Promise", "Map", "Set",
    "Record", "Partial", "Readonly", "Date"
};

constexpr std::array<std::string_view, 8> kJsConstants = {
    "true", "false", "null", "undefined", "NaN", "Infinity", "this", "super"
};

LineState tokenize_js_ts(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t i = 0;

    if (state.mode == LexMode::BlockComment) {
        const size_t end = line.find("*/");
        if (end == std::string_view::npos) {
            push_token(out, 0, n, TokenKind::Comment);
            return state;
        }
        push_token(out, 0, end + 2, TokenKind::Comment);
        i = end + 2;
        state = LineState{};
    } else if (state.mode == LexMode::TemplateString) {
        size_t j = 0;
        bool closed = false;
        while (j < n) {
            if (line[j] == '\\' && j + 1 < n) { j += 2; continue; }
            if (line[j] == '`') { ++j; closed = true; break; }
            ++j;
        }
        push_token(out, 0, j, TokenKind::String);
        if (!closed) return state;
        i = j;
        state = LineState{};
    }

    while (i < n) {
        const char c = line[i];
        if (c == ' ' || c == '\t') { ++i; continue; }
        if (c == '/' && i + 1 < n && line[i + 1] == '/') {
            push_token(out, i, n - i, TokenKind::Comment);
            return state;
        }
        if (c == '/' && i + 1 < n && line[i + 1] == '*') {
            const size_t end = line.find("*/", i + 2);
            if (end == std::string_view::npos) {
                push_token(out, i, n - i, TokenKind::Comment);
                state.mode = LexMode::BlockComment;
                return state;
            }
            push_token(out, i, end + 2 - i, TokenKind::Comment);
            i = end + 2;
            continue;
        }
        if (c == '`') {
            size_t j = i + 1;
            bool closed = false;
            while (j < n) {
                if (line[j] == '\\' && j + 1 < n) { j += 2; continue; }
                if (line[j] == '`') { ++j; closed = true; break; }
                ++j;
            }
            push_token(out, i, j - i, TokenKind::String);
            if (!closed) {
                state.mode = LexMode::TemplateString;
                return state;
            }
            i = j;
            continue;
        }
        if (c == '"' || c == '\'') {
            const size_t end = scan_quoted_string(line, i, c);
            push_token(out, i, end - i, TokenKind::String);
            i = end;
            continue;
        }
        if (is_digit(c)) {
            const size_t end = scan_number(line, i);
            push_token(out, i, end - i, TokenKind::Number);
            i = end;
            continue;
        }
        if (is_ident_start(c) || c == '$') {
            size_t j = i + 1;
            while (j < n && (is_ident_char(line[j]) || line[j] == '$')) ++j;
            const std::string_view word = line.substr(i, j - i);
            TokenKind kind = TokenKind::Plain;
            if (in_word_list(word, kJsControlFlow)) {
                kind = TokenKind::ControlFlow;
            } else if (in_word_list(word, kJsKeywords)) {
                kind = TokenKind::Keyword;
            } else if (in_word_list(word, kJsConstants)) {
                kind = TokenKind::Constant;
            } else if (in_word_list(word, kJsTypes)) {
                kind = TokenKind::Type;
            } else if (next_non_ws_is(line, j, '(')) {
                kind = TokenKind::Function;
            } else if (is_all_upper_ident(word)) {
                kind = TokenKind::Constant;
            } else if (is_pascal_case(word)) {
                kind = TokenKind::Type;
            }
            push_token(out, i, j - i, kind);
            i = j;
            continue;
        }
        if (c == '=' && i + 1 < n && line[i + 1] == '>') {
            push_token(out, i, 2, TokenKind::Keyword);
            i += 2;
            continue;
        }
        if (is_operator_char(c)) {
            push_token(out, i, 1, TokenKind::Operator);
            ++i;
            continue;
        }
        if (is_punct_char(c)) {
            push_token(out, i, 1, TokenKind::Punctuation);
            ++i;
            continue;
        }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

// ---------------------------------------------------------------------------
// Rust Tokenizer (supports nested /* /* */ */ block comments)
// ---------------------------------------------------------------------------

constexpr std::array<std::string_view, 28> kRustKeywords = {
    "fn", "let", "mut", "const", "static", "struct", "enum", "trait", "impl",
    "type", "pub", "mod", "use", "crate", "super", "as", "where", "unsafe",
    "extern", "async", "move", "ref", "dyn", "in", "union", "macro_rules",
    "box", "abstract"
};

constexpr std::array<std::string_view, 12> kRustControlFlow = {
    "if", "else", "match", "for", "while", "loop", "break", "continue",
    "return", "await", "yield", "try"
};

constexpr std::array<std::string_view, 24> kRustTypes = {
    "bool", "char", "str", "i8", "i16", "i32", "i64", "i128", "isize",
    "u8", "u16", "u32", "u64", "u128", "usize", "f32", "f64",
    "String", "Vec", "Option", "Result", "Box", "Arc", "Rc"
};

constexpr std::array<std::string_view, 8> kRustConstants = {
    "true", "false", "self", "Self", "Some", "None", "Ok", "Err"
};

LineState tokenize_rust(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t i = 0;

    if (state.mode == LexMode::BlockComment) {
        size_t j = 0;
        while (j + 1 < n && state.depth > 0) {
            if (line[j] == '/' && line[j + 1] == '*') {
                ++state.depth;
                j += 2;
            } else if (line[j] == '*' && line[j + 1] == '/') {
                --state.depth;
                j += 2;
            } else {
                ++j;
            }
        }
        if (state.depth > 0) {
            push_token(out, 0, n, TokenKind::Comment);
            return state;
        }
        push_token(out, 0, j, TokenKind::Comment);
        i = j;
        state = LineState{};
    }

    while (i < n) {
        const char c = line[i];
        if (c == ' ' || c == '\t') { ++i; continue; }
        if (c == '/' && i + 1 < n && line[i + 1] == '/') {
            push_token(out, i, n - i, TokenKind::Comment);
            return state;
        }
        if (c == '/' && i + 1 < n && line[i + 1] == '*') {
            size_t j = i + 2;
            uint8_t depth = 1;
            while (j + 1 < n && depth > 0) {
                if (line[j] == '/' && line[j + 1] == '*') { ++depth; j += 2; }
                else if (line[j] == '*' && line[j + 1] == '/') { --depth; j += 2; }
                else { ++j; }
            }
            if (depth > 0) {
                push_token(out, i, n - i, TokenKind::Comment);
                state.mode = LexMode::BlockComment;
                state.depth = depth;
                return state;
            }
            push_token(out, i, j - i, TokenKind::Comment);
            i = j;
            continue;
        }
        // Attribute #[...] or #![...]
        if (c == '#' && ((i + 1 < n && line[i + 1] == '[') ||
                         (i + 2 < n && line[i + 1] == '!' && line[i + 2] == '['))) {
            size_t close = line.find(']', i);
            size_t end = (close == std::string_view::npos) ? n : close + 1;
            push_token(out, i, end - i, TokenKind::Preprocessor);
            i = end;
            continue;
        }
        if (c == '"') {
            const size_t end = scan_quoted_string(line, i, '"');
            push_token(out, i, end - i, TokenKind::String);
            i = end;
            continue;
        }
        // Lifetime 'a vs char literal 'x'
        if (c == '\'') {
            if (i + 2 < n && line[i + 1] == '\\') {
                const size_t end = scan_quoted_string(line, i, '\'');
                push_token(out, i, end - i, TokenKind::String);
                i = end;
                continue;
            }
            if (i + 2 < n && line[i + 2] == '\'') {
                push_token(out, i, 3, TokenKind::String);
                i += 3;
                continue;
            }
            if (i + 1 < n && is_ident_start(line[i + 1])) {
                size_t j = i + 2;
                while (j < n && is_ident_char(line[j])) ++j;
                push_token(out, i, j - i, TokenKind::Attribute);
                i = j;
                continue;
            }
        }
        if (is_digit(c)) {
            const size_t end = scan_number(line, i);
            push_token(out, i, end - i, TokenKind::Number);
            i = end;
            continue;
        }
        if (is_ident_start(c)) {
            size_t j = i + 1;
            while (j < n && is_ident_char(line[j])) ++j;
            const std::string_view word = line.substr(i, j - i);
            if (j < n && line[j] == '!') {
                push_token(out, i, j + 1 - i, TokenKind::Preprocessor);
                i = j + 1;
                continue;
            }
            TokenKind kind = TokenKind::Plain;
            if (in_word_list(word, kRustControlFlow)) kind = TokenKind::ControlFlow;
            else if (in_word_list(word, kRustKeywords)) kind = TokenKind::Keyword;
            else if (in_word_list(word, kRustConstants)) kind = TokenKind::Constant;
            else if (in_word_list(word, kRustTypes)) kind = TokenKind::Type;
            else if (next_non_ws_is(line, j, '(')) kind = TokenKind::Function;
            else if (is_all_upper_ident(word)) kind = TokenKind::Constant;
            else if (is_pascal_case(word)) kind = TokenKind::Type;
            push_token(out, i, j - i, kind);
            i = j;
            continue;
        }
        if (is_operator_char(c)) {
            push_token(out, i, 1, TokenKind::Operator);
            ++i;
            continue;
        }
        if (is_punct_char(c)) {
            push_token(out, i, 1, TokenKind::Punctuation);
            ++i;
            continue;
        }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

// ---------------------------------------------------------------------------
// JSON Tokenizer
// ---------------------------------------------------------------------------

LineState tokenize_json(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t i = 0;
    while (i < n) {
        const char c = line[i];
        if (c == ' ' || c == '\t') { ++i; continue; }
        if (c == '/' && i + 1 < n && line[i + 1] == '/') {
            // Support JSONC comments cleanly
            push_token(out, i, n - i, TokenKind::Comment);
            return state;
        }
        if (c == '"') {
            const size_t end = scan_quoted_string(line, i, '"');
            const TokenKind kind = next_non_ws_is(line, end, ':') ? TokenKind::Attribute : TokenKind::String;
            push_token(out, i, end - i, kind);
            i = end;
            continue;
        }
        if (is_digit(c) || (c == '-' && i + 1 < n && is_digit(line[i + 1]))) {
            size_t start = i;
            if (c == '-') ++i;
            const size_t end = scan_number(line, i);
            push_token(out, start, end - start, TokenKind::Number);
            i = end;
            continue;
        }
        if (is_ident_start(c)) {
            size_t j = i + 1;
            while (j < n && is_ident_char(line[j])) ++j;
            const std::string_view word = line.substr(i, j - i);
            TokenKind kind = TokenKind::Plain;
            if (word == "true" || word == "false" || word == "null") {
                kind = TokenKind::Constant;
            }
            push_token(out, i, j - i, kind);
            i = j;
            continue;
        }
        if (is_punct_char(c)) {
            push_token(out, i, 1, TokenKind::Punctuation);
            ++i;
            continue;
        }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

// ---------------------------------------------------------------------------
// Markdown Tokenizer
// ---------------------------------------------------------------------------

LineState tokenize_markdown(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t ws = 0;
    while (ws < n && (line[ws] == ' ' || line[ws] == '\t')) ++ws;

    // Fenced code block delimiter ```
    if (ws + 3 <= n && line[ws] == '`' && line[ws + 1] == '`' && line[ws + 2] == '`') {
        push_token(out, ws, n - ws, TokenKind::Preprocessor);
        if (state.mode == LexMode::MarkdownCodeFence) {
            return LineState{};
        }
        state.mode = LexMode::MarkdownCodeFence;
        return state;
    }

    if (state.mode == LexMode::MarkdownCodeFence) {
        push_token(out, 0, n, TokenKind::String);
        return state;
    }

    // ATX Heading
    if (ws < n && line[ws] == '#') {
        size_t h = ws;
        while (h < n && line[h] == '#') ++h;
        if (h == n || line[h] == ' ' || line[h] == '\t') {
            push_token(out, ws, n - ws, TokenKind::Heading);
            return state;
        }
    }

    // Blockquote
    if (ws < n && line[ws] == '>') {
        push_token(out, ws, n - ws, TokenKind::Comment);
        return state;
    }

    // Horizontal rule
    if (ws + 3 <= n && (line[ws] == '-' || line[ws] == '*' || line[ws] == '_')) {
        const char ch = line[ws];
        size_t cnt = 0;
        bool only_rule = true;
        for (size_t k = ws; k < n; ++k) {
            if (line[k] == ch) ++cnt;
            else if (line[k] != ' ' && line[k] != '\t') { only_rule = false; break; }
        }
        if (only_rule && cnt >= 3) {
            push_token(out, ws, n - ws, TokenKind::Comment);
            return state;
        }
    }

    size_t i = ws;
    // List bullet
    if (i + 1 < n && (line[i] == '-' || line[i] == '*' || line[i] == '+') &&
        (line[i + 1] == ' ' || line[i + 1] == '\t')) {
        push_token(out, i, 1, TokenKind::Keyword);
        i += 2;
    }

    while (i < n) {
        const char c = line[i];
        // Inline code `...`
        if (c == '`') {
            const size_t close = line.find('`', i + 1);
            if (close != std::string_view::npos) {
                push_token(out, i, close + 1 - i, TokenKind::String);
                i = close + 1;
                continue;
            }
        }
        // Bold **...**
        if (c == '*' && i + 1 < n && line[i + 1] == '*') {
            const size_t close = line.find("**", i + 2);
            if (close != std::string_view::npos) {
                push_token(out, i, close + 2 - i, TokenKind::Constant);
                i = close + 2;
                continue;
            }
        }
        // Links [text](url)
        if (c == '[') {
            const size_t rb = line.find(']', i + 1);
            if (rb != std::string_view::npos && rb + 1 < n && line[rb + 1] == '(') {
                const size_t rp = line.find(')', rb + 2);
                if (rp != std::string_view::npos) {
                    push_token(out, i, rb + 1 - i, TokenKind::Function);
                    push_token(out, rb + 1, rp + 1 - (rb + 1), TokenKind::Type);
                    i = rp + 1;
                    continue;
                }
            }
        }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

// ---------------------------------------------------------------------------
// HTML Tokenizer
// ---------------------------------------------------------------------------

LineState tokenize_html(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t i = 0;

    if (state.mode == LexMode::BlockComment) {
        const size_t end = line.find("-->");
        if (end == std::string_view::npos) {
            push_token(out, 0, n, TokenKind::Comment);
            return state;
        }
        push_token(out, 0, end + 3, TokenKind::Comment);
        i = end + 3;
        state = LineState{};
    }

    while (i < n) {
        if (state.mode == LexMode::HtmlTag) {
            while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
            if (i >= n) return state;
            if (line[i] == '>') {
                push_token(out, i, 1, TokenKind::Punctuation);
                ++i;
                state = LineState{};
                continue;
            }
            if (line[i] == '/' && i + 1 < n && line[i + 1] == '>') {
                push_token(out, i, 2, TokenKind::Punctuation);
                i += 2;
                state = LineState{};
                continue;
            }
            if (line[i] == '"' || line[i] == '\'') {
                const size_t end = scan_quoted_string(line, i, line[i]);
                push_token(out, i, end - i, TokenKind::String);
                i = end;
                continue;
            }
            if (line[i] == '=') {
                push_token(out, i, 1, TokenKind::Operator);
                ++i;
                continue;
            }
            if (is_ident_start(line[i])) {
                size_t j = i + 1;
                while (j < n && (is_ident_char(line[j]) || line[j] == '-' || line[j] == ':')) ++j;
                push_token(out, i, j - i, TokenKind::Attribute);
                i = j;
                continue;
            }
            push_token(out, i, 1, TokenKind::Plain);
            ++i;
            continue;
        }

        // Comment <!-- ... -->
        if (i + 3 < n && line.substr(i, 4) == "<!--") {
            const size_t end = line.find("-->", i + 4);
            if (end == std::string_view::npos) {
                push_token(out, i, n - i, TokenKind::Comment);
                state.mode = LexMode::BlockComment;
                return state;
            }
            push_token(out, i, end + 3 - i, TokenKind::Comment);
            i = end + 3;
            continue;
        }

        // Tag open <tag or </tag or <!DOCTYPE
        if (line[i] == '<') {
            size_t j = i + 1;
            if (j < n && (line[j] == '/' || line[j] == '!')) ++j;
            push_token(out, i, j - i, TokenKind::Punctuation);
            size_t name_start = j;
            while (j < n && (is_ident_char(line[j]) || line[j] == '-' || line[j] == ':')) ++j;
            if (j > name_start) {
                push_token(out, name_start, j - name_start, TokenKind::Tag);
            }
            i = j;
            state.mode = LexMode::HtmlTag;
            continue;
        }

        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

// ---------------------------------------------------------------------------
// CSS Tokenizer
// ---------------------------------------------------------------------------

LineState tokenize_css(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t i = 0;

    if (state.mode == LexMode::BlockComment) {
        const size_t end = line.find("*/");
        if (end == std::string_view::npos) {
            push_token(out, 0, n, TokenKind::Comment);
            return state;
        }
        push_token(out, 0, end + 2, TokenKind::Comment);
        i = end + 2;
        state = LineState{};
    }

    while (i < n) {
        const char c = line[i];
        if (c == ' ' || c == '\t') { ++i; continue; }
        if (c == '/' && i + 1 < n && line[i + 1] == '*') {
            const size_t end = line.find("*/", i + 2);
            if (end == std::string_view::npos) {
                push_token(out, i, n - i, TokenKind::Comment);
                state.mode = LexMode::BlockComment;
                return state;
            }
            push_token(out, i, end + 2 - i, TokenKind::Comment);
            i = end + 2;
            continue;
        }
        if (c == '@' && i + 1 < n && is_ident_start(line[i + 1])) {
            size_t j = i + 2;
            while (j < n && (is_ident_char(line[j]) || line[j] == '-')) ++j;
            push_token(out, i, j - i, TokenKind::Keyword);
            i = j;
            continue;
        }
        if (c == '#' && i + 1 < n && (is_hex_digit(line[i + 1]) || is_ident_start(line[i + 1]))) {
            size_t j = i + 1;
            bool all_hex = true;
            while (j < n && (is_ident_char(line[j]) || line[j] == '-')) {
                if (!is_hex_digit(line[j])) all_hex = false;
                ++j;
            }
            const size_t hex_len = j - (i + 1);
            const TokenKind kind = (all_hex && (hex_len == 3 || hex_len == 4 || hex_len == 6 || hex_len == 8))
                                       ? TokenKind::Constant
                                       : TokenKind::Tag;
            push_token(out, i, j - i, kind);
            i = j;
            continue;
        }
        if (c == '"' || c == '\'') {
            const size_t end = scan_quoted_string(line, i, c);
            push_token(out, i, end - i, TokenKind::String);
            i = end;
            continue;
        }
        if (is_digit(c)) {
            const size_t end = scan_number(line, i);
            size_t unit_end = end;
            if (unit_end < n && line[unit_end] == '%') ++unit_end;
            push_token(out, i, unit_end - i, TokenKind::Number);
            i = unit_end;
            continue;
        }
        if (is_ident_start(c) || c == '-') {
            size_t j = i + 1;
            while (j < n && (is_ident_char(line[j]) || line[j] == '-')) ++j;
            TokenKind kind = TokenKind::Plain;
            if (next_non_ws_is(line, j, ':')) kind = TokenKind::Attribute;
            else if (next_non_ws_is(line, j, '(')) kind = TokenKind::Function;
            else kind = TokenKind::Tag;
            push_token(out, i, j - i, kind);
            i = j;
            continue;
        }
        if (is_punct_char(c)) {
            push_token(out, i, 1, TokenKind::Punctuation);
            ++i;
            continue;
        }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

// ---------------------------------------------------------------------------
// Shell / Bash Tokenizer
// ---------------------------------------------------------------------------

constexpr std::array<std::string_view, 16> kShellKeywords = {
    "function", "local", "export", "readonly", "declare", "typeset",
    "unset", "set", "source", "alias", "shift", "trap", "exec", "eval",
    "echo", "printf"
};

constexpr std::array<std::string_view, 15> kShellControlFlow = {
    "if", "then", "else", "elif", "fi", "for", "while", "until",
    "do", "done", "case", "esac", "in", "return", "exit"
};

LineState tokenize_shell(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t i = 0;

    if (n >= 2 && line[0] == '#' && line[1] == '!') {
        push_token(out, 0, n, TokenKind::Preprocessor);
        return state;
    }

    while (i < n) {
        const char c = line[i];
        if (c == ' ' || c == '\t') { ++i; continue; }
        if (c == '#') {
            push_token(out, i, n - i, TokenKind::Comment);
            return state;
        }
        if (c == '"' || c == '\'') {
            const size_t end = scan_quoted_string(line, i, c);
            push_token(out, i, end - i, TokenKind::String);
            i = end;
            continue;
        }
        if (c == '$') {
            size_t j = i + 1;
            if (j < n && line[j] == '{') {
                const size_t close = line.find('}', j + 1);
                j = (close == std::string_view::npos) ? n : close + 1;
            } else {
                while (j < n && (is_ident_char(line[j]) || line[j] == '?' || line[j] == '@' || line[j] == '#')) ++j;
            }
            push_token(out, i, j - i, TokenKind::Variable);
            i = j;
            continue;
        }
        if (is_digit(c)) {
            const size_t end = scan_number(line, i);
            push_token(out, i, end - i, TokenKind::Number);
            i = end;
            continue;
        }
        if (is_ident_start(c)) {
            size_t j = i + 1;
            while (j < n && (is_ident_char(line[j]) || line[j] == '-')) ++j;
            const std::string_view word = line.substr(i, j - i);
            TokenKind kind = TokenKind::Plain;
            if (in_word_list(word, kShellControlFlow)) kind = TokenKind::ControlFlow;
            else if (in_word_list(word, kShellKeywords)) kind = TokenKind::Keyword;
            else if (j < n && line[j] == '=') kind = TokenKind::Variable;
            push_token(out, i, j - i, kind);
            i = j;
            continue;
        }
        if (is_operator_char(c)) {
            push_token(out, i, 1, TokenKind::Operator);
            ++i;
            continue;
        }
        if (is_punct_char(c)) {
            push_token(out, i, 1, TokenKind::Punctuation);
            ++i;
            continue;
        }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

// ---------------------------------------------------------------------------
// CMake Tokenizer
// ---------------------------------------------------------------------------

constexpr std::array<std::string_view, 14> kCMakeControlFlow = {
    "if", "elseif", "else", "endif", "foreach", "endforeach",
    "while", "endwhile", "break", "continue", "return",
    "function", "endfunction", "macro"
};

constexpr std::array<std::string_view, 12> kCMakeConstants = {
    "ON", "OFF", "TRUE", "FALSE", "PUBLIC", "PRIVATE", "INTERFACE",
    "REQUIRED", "QUIET", "STATIC", "SHARED", "WIN32"
};

LineState tokenize_cmake(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t i = 0;
    while (i < n) {
        const char c = line[i];
        if (c == ' ' || c == '\t') { ++i; continue; }
        if (c == '#') {
            push_token(out, i, n - i, TokenKind::Comment);
            return state;
        }
        if (c == '"') {
            const size_t end = scan_quoted_string(line, i, '"');
            push_token(out, i, end - i, TokenKind::String);
            i = end;
            continue;
        }
        if (c == '$' && i + 1 < n && line[i + 1] == '{') {
            const size_t close = line.find('}', i + 2);
            const size_t end = (close == std::string_view::npos) ? n : close + 1;
            push_token(out, i, end - i, TokenKind::Variable);
            i = end;
            continue;
        }
        if (is_digit(c)) {
            const size_t end = scan_number(line, i);
            push_token(out, i, end - i, TokenKind::Number);
            i = end;
            continue;
        }
        if (is_ident_start(c)) {
            size_t j = i + 1;
            while (j < n && is_ident_char(line[j])) ++j;
            const std::string_view word = line.substr(i, j - i);
            const std::string lower = to_lower_copy(word);
            TokenKind kind = TokenKind::Plain;
            if (in_word_list(lower, kCMakeControlFlow)) kind = TokenKind::ControlFlow;
            else if (next_non_ws_is(line, j, '(')) kind = TokenKind::Function;
            else if (in_word_list(word, kCMakeConstants)) kind = TokenKind::Constant;
            else if (is_all_upper_ident(word)) kind = TokenKind::Keyword;
            push_token(out, i, j - i, kind);
            i = j;
            continue;
        }
        if (is_punct_char(c)) {
            push_token(out, i, 1, TokenKind::Punctuation);
            ++i;
            continue;
        }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

} // namespace

// ---------------------------------------------------------------------------
// Language helpers
// ---------------------------------------------------------------------------

LanguageId detect_language(std::string_view filename_or_path) {
    // Extract basename
    size_t sep = filename_or_path.find_last_of("/\\");
    std::string_view base = (sep == std::string_view::npos)
                                ? filename_or_path
                                : filename_or_path.substr(sep + 1);
    const std::string base_lower = to_lower_copy(base);

    if (base_lower == "cmakelists.txt") return LanguageId::CMake;
    if (base_lower == "makefile") return LanguageId::Shell;

    const size_t dot = base_lower.find_last_of('.');
    if (dot == std::string::npos) return LanguageId::PlainText;
    const std::string_view ext = std::string_view(base_lower).substr(dot);

    if (ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".hpp" ||
        ext == ".hh" || ext == ".hxx" || ext == ".inl" || ext == ".mm") {
        return LanguageId::Cpp;
    }
    if (ext == ".c" || ext == ".h") return LanguageId::C;
    if (ext == ".py" || ext == ".pyw" || ext == ".pyi") return LanguageId::Python;
    if (ext == ".js" || ext == ".mjs" || ext == ".cjs" || ext == ".jsx") return LanguageId::JavaScript;
    if (ext == ".ts" || ext == ".tsx" || ext == ".mts" || ext == ".cts") return LanguageId::TypeScript;
    if (ext == ".json" || ext == ".jsonc") return LanguageId::Json;
    if (ext == ".md" || ext == ".markdown" || ext == ".mdown") return LanguageId::Markdown;
    if (ext == ".rs") return LanguageId::Rust;
    if (ext == ".html" || ext == ".htm" || ext == ".xml" || ext == ".svg") return LanguageId::Html;
    if (ext == ".css" || ext == ".scss" || ext == ".less") return LanguageId::Css;
    if (ext == ".sh" || ext == ".bash" || ext == ".zsh" || ext == ".ps1" || ext == ".bat") {
        return LanguageId::Shell;
    }
    if (ext == ".cmake") return LanguageId::CMake;

    return LanguageId::PlainText;
}

std::string_view language_name(LanguageId lang) noexcept {
    switch (lang) {
        case LanguageId::PlainText:  return "Plain Text";
        case LanguageId::Cpp:        return "C++";
        case LanguageId::C:          return "C";
        case LanguageId::Python:     return "Python";
        case LanguageId::JavaScript: return "JavaScript";
        case LanguageId::TypeScript: return "TypeScript";
        case LanguageId::Json:       return "JSON";
        case LanguageId::Markdown:   return "Markdown";
        case LanguageId::Rust:       return "Rust";
        case LanguageId::Html:       return "HTML";
        case LanguageId::Css:        return "CSS";
        case LanguageId::Shell:      return "Shell";
        case LanguageId::CMake:      return "CMake";
    }
    return "Plain Text";
}

std::string_view language_comment_prefix(LanguageId lang) noexcept {
    switch (lang) {
        case LanguageId::Cpp:
        case LanguageId::C:
        case LanguageId::JavaScript:
        case LanguageId::TypeScript:
        case LanguageId::Rust:
        case LanguageId::Json:
            return "//";
        case LanguageId::Python:
        case LanguageId::Shell:
        case LanguageId::CMake:
            return "#";
        case LanguageId::Html:
            return "<!--";
        case LanguageId::Css:
            return "/*";
        case LanguageId::Markdown:
        case LanguageId::PlainText:
            return "";
    }
    return "";
}

// ---------------------------------------------------------------------------
// SyntaxHighlighter
// ---------------------------------------------------------------------------

SyntaxHighlighter::SyntaxHighlighter(LanguageId lang) : language_(lang) {}

void SyntaxHighlighter::set_language(LanguageId lang) {
    if (language_ == lang) return;
    language_ = lang;
    invalidate_all();
}

void SyntaxHighlighter::invalidate_all() {
    cache_.clear();
    first_dirty_line_ = 0;
    explicit_invalidation_ = true;
}

void SyntaxHighlighter::invalidate_from(size_t start_line) {
    if (start_line < cache_.size()) {
        cache_[start_line].valid = false;
    }
    first_dirty_line_ = std::min(first_dirty_line_, start_line);
    explicit_invalidation_ = true;
}

void SyntaxHighlighter::on_lines_changed(size_t start_line,
                                         size_t old_line_count,
                                         size_t new_line_count) {
    if (cache_.empty()) {
        first_dirty_line_ = 0;
        explicit_invalidation_ = true;
        return;
    }

    if (new_line_count > old_line_count) {
        const size_t added = new_line_count - old_line_count;
        const size_t pos = std::min(start_line + 1, cache_.size());
        cache_.insert(cache_.begin() + static_cast<std::ptrdiff_t>(pos), added, CachedLine{});
    } else if (old_line_count > new_line_count) {
        const size_t removed = old_line_count - new_line_count;
        if (start_line < cache_.size()) {
            const size_t erase_start = std::min(start_line + 1, cache_.size());
            const size_t erase_end = std::min(erase_start + removed, cache_.size());
            cache_.erase(cache_.begin() + static_cast<std::ptrdiff_t>(erase_start),
                         cache_.begin() + static_cast<std::ptrdiff_t>(erase_end));
        }
    }

    if (start_line < cache_.size()) {
        cache_[start_line].valid = false;
    }
    first_dirty_line_ = std::min(first_dirty_line_, start_line);
    explicit_invalidation_ = true;
}

LineState SyntaxHighlighter::tokenize_line(LanguageId lang,
                                           std::string_view line,
                                           LineState in_state,
                                           std::vector<Token>& out_tokens) {
    out_tokens.clear();
    if (line.empty()) return in_state;

    switch (lang) {
        case LanguageId::Cpp:
        case LanguageId::C:
            return tokenize_cpp(line, in_state, out_tokens);
        case LanguageId::Python:
            return tokenize_python(line, in_state, out_tokens);
        case LanguageId::JavaScript:
        case LanguageId::TypeScript:
            return tokenize_js_ts(line, in_state, out_tokens);
        case LanguageId::Rust:
            return tokenize_rust(line, in_state, out_tokens);
        case LanguageId::Json:
            return tokenize_json(line, in_state, out_tokens);
        case LanguageId::Markdown:
            return tokenize_markdown(line, in_state, out_tokens);
        case LanguageId::Html:
            return tokenize_html(line, in_state, out_tokens);
        case LanguageId::Css:
            return tokenize_css(line, in_state, out_tokens);
        case LanguageId::Shell:
            return tokenize_shell(line, in_state, out_tokens);
        case LanguageId::CMake:
            return tokenize_cmake(line, in_state, out_tokens);
        case LanguageId::PlainText:
        default:
            push_token(out_tokens, 0, line.size(), TokenKind::Plain);
            return LineState{};
    }
}

const std::vector<Token>& SyntaxHighlighter::get_line_tokens(const PieceTable& buffer, size_t line) {
    static const std::vector<Token> kEmpty;
    const size_t total_lines = buffer.line_count();
    if (line >= total_lines) return kEmpty;

    if (buffer.revision() != last_revision_) {
        if (!explicit_invalidation_) {
            cache_.clear();
            first_dirty_line_ = 0;
        }
        last_revision_ = buffer.revision();
        explicit_invalidation_ = false;
    }

    if (cache_.size() != total_lines) {
        cache_.resize(total_lines);
    }

    if (language_ == LanguageId::PlainText) {
        CachedLine& cl = cache_[line];
        if (!cl.valid) {
            const std::string text = buffer.get_line(line);
            tokenize_line(language_, text, LineState{}, cl.tokens);
            cl.valid = true;
        }
        return cl.tokens;
    }

    if (line < first_dirty_line_ && cache_[line].valid) {
        return cache_[line].tokens;
    }

    const size_t start = std::min(first_dirty_line_, line);
    for (size_t i = start; i <= line; ++i) {
        const LineState in_state = (i == 0) ? LineState{} : cache_[i - 1].end_state;
        CachedLine& cl = cache_[i];
        if (cl.valid && cl.in_state == in_state) {
            continue;
        }
        const LineState prev_end = cl.end_state;
        const bool was_valid = cl.valid;

        const std::string text = buffer.get_line(i);
        cl.in_state = in_state;
        cl.end_state = tokenize_line(language_, text, in_state, cl.tokens);
        cl.valid = true;

        // If end state changed, ensure the next line re-checks its input state
        if (i + 1 < total_lines && (!was_valid || cl.end_state != prev_end)) {
            cache_[i + 1].valid = false;
        }
    }

    if (line >= first_dirty_line_) {
        first_dirty_line_ = line + 1;
    }

    return cache_[line].tokens;
}

LineState SyntaxHighlighter::line_end_state(size_t line) const noexcept {
    if (line < cache_.size() && cache_[line].valid) {
        return cache_[line].end_state;
    }
    return LineState{};
}

} // namespace lotion
