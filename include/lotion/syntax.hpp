#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace lotion {

class PieceTable;

enum class TokenKind : uint8_t {
    Plain = 0,
    Keyword,
    ControlFlow,
    Type,
    Function,
    String,
    Number,
    Comment,
    Operator,
    Preprocessor,
    Variable,
    Constant,
    Punctuation,
    Tag,
    Attribute,
    Heading,
};

constexpr size_t kTokenKindCount = 16;

enum class LanguageId : uint8_t {
    PlainText = 0,
    ActionScript,
    AppleScript,
    Asp,
    BatchFile,
    C,
    CSharp,
    Cpp,
    Clojure,
    CMake,
    Css,
    D,
    Diff,
    Dtd,
    Erlang,
    GitFormats,
    Go,
    GraphvizDot,
    Groovy,
    Haskell,
    Html,
    Java,
    JavaScript,
    Json,
    LaTeX,
    Lisp,
    Lua,
    Makefile,
    Markdown,
    Matlab,
    ObjectiveC,
    OCaml,
    Pascal,
    Perl,
    Php,
    Python,
    R,
    Rails,
    Regex,
    RestructuredText,
    Ruby,
    Rust,
    Scala,
    Shell,
    Sql,
    Tcl,
    Textile,
    Toml,
    TypeScript,
    Xml,
    Yaml,
};

constexpr size_t kLanguageCount = 51;

struct Token {
    uint32_t start = 0;  // UTF-8 byte offset within line
    uint32_t length = 0; // UTF-8 byte length
    TokenKind kind = TokenKind::Plain;

    bool operator==(const Token& other) const = default;
};

enum class LexMode : uint8_t {
    Normal = 0,
    BlockComment,       // /* ... */, (* ... *), {- ... -}, <!-- ... -->, etc.
    AltBlockComment,    // Secondary block comment (Pascal {...}, D /+...+/)
    RawString,          // C++ R"(...)", C# @"..."
    TripleDoubleString, // Python/Groovy/Scala/TOML """..."""
    TripleSingleString, // Python/Groovy '''...'''
    TemplateString,     // JS/TS/Go `...`
    MarkdownCodeFence,  // ``` ... ```
    HtmlTag,            // Multiline HTML/XML/ASP/Rails/DTD tag
    EmbeddedCode,       // Multiline <% ... %> (ASP/Rails) or <?php ... ?> (PHP)
};

struct LineState {
    LexMode mode = LexMode::Normal;
    uint8_t depth = 0;   // Nested comment depth (Rust, Haskell, OCaml, Lisp, D)
    uint16_t extra = 0;  // Language-specific delimiter/submode tag

    bool operator==(const LineState& other) const = default;
};

// Language registry & metadata helpers (all 51 languages)
std::span<const LanguageId> all_languages() noexcept; // sorted alphabetically by display name
LanguageId detect_language(std::string_view filename_or_path);
std::string_view language_name(LanguageId lang) noexcept;
std::string_view language_line_comment(LanguageId lang) noexcept;
std::string_view language_extensions(LanguageId lang) noexcept;

// Backward-compatible alias for language_line_comment
inline std::string_view language_comment_prefix(LanguageId lang) noexcept {
    return language_line_comment(lang);
}

// Fast incremental line-by-line stateful syntax highlighter.
// Caches per-line tokens and end-of-line lexer state so edits re-highlight only affected lines.
class SyntaxHighlighter {
public:
    explicit SyntaxHighlighter(LanguageId lang = LanguageId::PlainText);

    void set_language(LanguageId lang);
    LanguageId language() const noexcept { return language_; }

    // Cache invalidation
    void invalidate_all();
    void invalidate_from(size_t start_line);
    void on_lines_changed(size_t start_line, size_t old_line_count, size_t new_line_count);

    // Returns cached syntax tokens for `line`, incrementally updating only stale lines up to `line`.
    const std::vector<Token>& get_line_tokens(const PieceTable& buffer, size_t line);
    LineState line_end_state(size_t line) const noexcept;

    // Stateless single-line tokenizer entry point.
    static LineState tokenize_line(LanguageId lang,
                                   std::string_view line,
                                   LineState in_state,
                                   std::vector<Token>& out_tokens);

private:
    struct CachedLine {
        std::vector<Token> tokens;
        LineState in_state{};
        LineState end_state{};
        bool valid = false;
    };

    LanguageId language_ = LanguageId::PlainText;
    std::vector<CachedLine> cache_;
    uint64_t last_revision_ = 0;
    size_t first_dirty_line_ = 0;
    bool explicit_invalidation_ = false;
};

} // namespace lotion
