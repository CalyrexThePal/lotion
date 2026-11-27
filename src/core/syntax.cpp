#include "lotion/syntax.hpp"
#include "lotion/piece_table.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <unordered_map>

namespace lotion {

namespace {

// ---------------------------------------------------------------------------
// Low-level scanning & character helpers
// ---------------------------------------------------------------------------

inline char ascii_lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string to_lower_copy(std::string_view sv) {
    std::string out(sv.size(), '\0');
    for (size_t i = 0; i < sv.size(); ++i) out[i] = ascii_lower(sv[i]);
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

inline bool starts_with_at(std::string_view line, size_t pos, std::string_view pat) noexcept {
    return !pat.empty() && pos + pat.size() <= line.size() &&
           line.substr(pos, pat.size()) == pat;
}

inline bool starts_with_ci(std::string_view line, size_t pos, std::string_view pat) noexcept {
    if (pat.empty() || pos + pat.size() > line.size()) return false;
    for (size_t i = 0; i < pat.size(); ++i) {
        if (ascii_lower(line[pos + i]) != ascii_lower(pat[i])) return false;
    }
    return true;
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
    } else if (i + 1 < n && line[i] == '0' && (line[i + 1] == 'o' || line[i + 1] == 'O')) {
        i += 2;
        while (i < n && ((line[i] >= '0' && line[i] <= '7') || line[i] == '_')) ++i;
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
        if (line[i] == quote) return i + 1;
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
// Fast O(1) keyword lookup table built once per language from compact strings
// ---------------------------------------------------------------------------

struct FastWordTable {
    struct Entry {
        std::string_view word;
        TokenKind kind = TokenKind::Plain;
    };
    std::vector<Entry> slots;
    size_t mask = 0;
    bool case_insensitive = false;

    static uint64_t hash_word(std::string_view s, bool ci) noexcept {
        uint64_t h = 14695981039346656037ULL;
        for (char c : s) {
            const unsigned char uc = static_cast<unsigned char>(ci ? ascii_lower(c) : c);
            h ^= uc;
            h *= 1099511628211ULL;
        }
        return h;
    }

    static bool eq_word(std::string_view a, std::string_view b, bool ci) noexcept {
        if (a.size() != b.size()) return false;
        if (!ci) return a == b;
        for (size_t i = 0; i < a.size(); ++i) {
            if (ascii_lower(a[i]) != ascii_lower(b[i])) return false;
        }
        return true;
    }

    void build(bool ci,
               std::string_view keywords,
               std::string_view control_flow,
               std::string_view types,
               std::string_view constants) {
        case_insensitive = ci;
        auto count_words = [](std::string_view sv) {
            size_t cnt = 0;
            size_t i = 0;
            while (i < sv.size()) {
                while (i < sv.size() && sv[i] == ' ') ++i;
                if (i < sv.size()) {
                    ++cnt;
                    while (i < sv.size() && sv[i] != ' ') ++i;
                }
            }
            return cnt;
        };
        const size_t total = count_words(keywords) + count_words(control_flow) +
                             count_words(types) + count_words(constants);
        size_t cap = 16;
        while (cap < total * 3 + 4) cap <<= 1;
        slots.assign(cap, Entry{});
        mask = cap - 1;

        auto insert_list = [&](std::string_view sv, TokenKind kind) {
            size_t i = 0;
            while (i < sv.size()) {
                while (i < sv.size() && sv[i] == ' ') ++i;
                size_t start = i;
                while (i < sv.size() && sv[i] != ' ') ++i;
                if (i > start) {
                    const std::string_view w = sv.substr(start, i - start);
                    size_t idx = static_cast<size_t>(hash_word(w, ci)) & mask;
                    while (!slots[idx].word.empty()) {
                        if (eq_word(slots[idx].word, w, ci)) break;
                        idx = (idx + 1) & mask;
                    }
                    slots[idx] = Entry{w, kind};
                }
            }
        };

        insert_list(constants, TokenKind::Constant);
        insert_list(types, TokenKind::Type);
        insert_list(keywords, TokenKind::Keyword);
        insert_list(control_flow, TokenKind::ControlFlow);
    }

    TokenKind lookup(std::string_view w) const noexcept {
        if (slots.empty() || w.empty()) return TokenKind::Plain;
        size_t idx = static_cast<size_t>(hash_word(w, case_insensitive)) & mask;
        while (!slots[idx].word.empty()) {
            if (eq_word(slots[idx].word, w, case_insensitive)) {
                return slots[idx].kind;
            }
            idx = (idx + 1) & mask;
        }
        return TokenKind::Plain;
    }
};

// ---------------------------------------------------------------------------
// Declarative Language Specification Table (all 51 languages)
// ---------------------------------------------------------------------------

enum class TokenizerKind : uint8_t {
    PlainText = 0,
    Generic,
    Json,
    Markdown,
    Html,
    Xml,
    Dtd,
    Asp,
    Rails,
    Css,
    Diff,
    BatchFile,
    GitFormats,
    LaTeX,
    Makefile,
    Php,
    Regex,
    RestructuredText,
    Textile,
    Toml,
    Yaml,
};

enum LangFlags : uint32_t {
    kNone                  = 0,
    kNestedBlockComments   = 1u << 0,
    kCaseInsensitive       = 1u << 1,
    kHashPreprocessor      = 1u << 2,
    kAtPreprocessor        = 1u << 3,
    kDollarVars            = 1u << 4,
    kPerlSigils            = 1u << 5,
    kRubySymbols           = 1u << 6,
    kClojureKeywords       = 1u << 7,
    kLispSyntax            = 1u << 8,
    kNoSingleQuoteString   = 1u << 9,
    kSingleQuoteCharOnly   = 1u << 10,
    kBacktickRawString     = 1u << 11,
    kTripleQuoteStrings    = 1u << 12,
    kCppRawStrings         = 1u << 13,
    kRustMacrosAttrs       = 1u << 14,
    kCSharpAttrsVerbatim   = 1u << 15,
    kErlangSyntax          = 1u << 16,
    kPascalBraceComment    = 1u << 17,
    kDPlusComment          = 1u << 18,
    kDashInIdent           = 1u << 19,
    kNoPascalCaseTypes     = 1u << 20,
    kArrowKeyword          = 1u << 21,
    kPrefixStrings         = 1u << 22,
    kShebangPreproc        = 1u << 23,
    kApostropheNumSep      = 1u << 24,
    kCMakeVars             = 1u << 25,
    kObjCAtKeywords        = 1u << 26,
    kErlangCommentPct      = 1u << 27,
};

struct LanguageDef {
    LanguageId id;
    std::string_view name;
    std::string_view line_comment;
    std::string_view extensions; // space-separated extensions or exact basenames (lowercase)
    TokenizerKind tokenizer = TokenizerKind::Generic;

    // Generic tokenizer config
    std::string_view line_comment2{};
    std::string_view block_open{};
    std::string_view block_close{};
    uint32_t flags = kNone;
    std::string_view keywords{};
    std::string_view control_flow{};
    std::string_view types{};
    std::string_view constants{};
};

constexpr std::array<LanguageDef, kLanguageCount> kLanguageDefs = {{
    // 0. PlainText (enum 0)
    {LanguageId::PlainText, "Plain Text", "", ".txt .text .log", TokenizerKind::PlainText},

    // 1. ActionScript 2.0
    {LanguageId::ActionScript, "ActionScript 2.0", "//", ".as", TokenizerKind::Generic,
     "", "/*", "*/", kNone,
     "class interface extends implements package import public private protected static dynamic "
     "final function var const get set new delete typeof instanceof in as is super intrinsic",
     "if else for while do switch case default break continue return try catch finally throw with",
     "Void void Boolean Number String Object Array Function MovieClip XML Date Math RegExp uint int",
     "true false null undefined NaN Infinity this _root _parent _global"},

    // 2. AppleScript
    {LanguageId::AppleScript, "AppleScript", "--", ".applescript .scpt", TokenizerKind::Generic,
     "#", "(*", "*)", kNestedBlockComments | kCaseInsensitive | kNoSingleQuoteString | kNoPascalCaseTypes,
     "tell end set to copy get of the in on to as script property global local handler considering "
     "ignoring using terms from with timeout transaction application activate display dialog log "
     "and or not contains starts ends is equal",
     "if then else repeat while until times from by exit return try error on error continue",
     "integer real number text string list record boolean date alias file POSIX path reference",
     "true false missing value me it result space tab return linefeed quote"},

    // 3. ASP
    {LanguageId::Asp, "ASP", "<!--", ".asp .aspx", TokenizerKind::Asp,
     "", "<!--", "-->", kCaseInsensitive,
     "Dim Set ReDim Const Function Sub End Class Public Private Property Get Let ByVal ByRef "
     "New Nothing Option Explicit Response Request Server Session Application",
     "If Then Else ElseIf For To Step Next Each In Do While Until Loop Select Case Exit On Error Resume",
     "Integer Long String Boolean Variant Object Date Double Single Byte",
     "True False Nothing Null Empty vbCrLf vbTab"},

    // 4. Batch File
    {LanguageId::BatchFile, "Batch File", "REM", ".bat .cmd", TokenizerKind::BatchFile},

    // 5. C
    {LanguageId::C, "C", "//", ".c .h", TokenizerKind::Generic,
     "", "/*", "*/", kHashPreprocessor | kSingleQuoteCharOnly,
     "auto const enum extern inline register restrict sizeof static struct typedef union volatile "
     "_Alignas _Alignof _Atomic _Generic _Noreturn _Static_assert _Thread_local",
     "if else for while do switch case default break continue return goto",
     "void char short int long signed unsigned float double _Bool bool size_t ptrdiff_t "
     "int8_t int16_t int32_t int64_t uint8_t uint16_t uint32_t uint64_t FILE",
     "true false NULL EOF stdin stdout stderr"},

    // 6. C#
    {LanguageId::CSharp, "C#", "//", ".cs", TokenizerKind::Generic,
     "", "/*", "*/", kHashPreprocessor | kCSharpAttrsVerbatim | kSingleQuoteCharOnly,
     "abstract as base class const delegate event explicit extern fixed get implicit in interface "
     "internal is lock namespace new operator out override params partial private protected public "
     "readonly ref sealed set sizeof stackalloc static struct typeof unchecked unsafe using "
     "virtual volatile where async record init required var nameof",
     "if else for foreach while do switch case default break continue return goto try catch "
     "finally throw yield await when",
     "bool byte char decimal double float int long nint nuint object sbyte short string uint ulong "
     "ushort void dynamic Task List Dictionary IEnumerable Action Func Span ReadOnlySpan",
     "true false null this base value default"},

    // 7. C++
    {LanguageId::Cpp, "C++", "//", ".cpp .cc .cxx .hpp .hh .hxx .inl", TokenizerKind::Generic,
     "", "/*", "*/", kHashPreprocessor | kCppRawStrings | kSingleQuoteCharOnly | kApostropheNumSep,
     "alignas alignof and asm auto class concept const consteval constexpr constinit const_cast "
     "decltype default delete dynamic_cast enum explicit export extern final friend inline mutable "
     "namespace new noexcept operator override private protected public register reinterpret_cast "
     "requires sizeof static static_assert static_cast struct template thread_local typedef typeid "
     "typename union using virtual volatile module import co_await co_return co_yield",
     "if else for while do switch case break continue return goto try catch throw",
     "void bool char char8_t char16_t char32_t wchar_t short int long signed unsigned float double "
     "size_t ptrdiff_t intptr_t uintptr_t int8_t int16_t int32_t int64_t uint8_t uint16_t uint32_t "
     "uint64_t std string string_view vector optional span unique_ptr shared_ptr map unordered_map",
     "true false nullptr NULL this"},

    // 8. Clojure
    {LanguageId::Clojure, "Clojure", ";", ".clj .cljs .cljc .edn", TokenizerKind::Generic,
     "", "", "", kLispSyntax | kClojureKeywords | kNoSingleQuoteString | kDashInIdent | kNoPascalCaseTypes,
     "def defn defn- defmacro defmulti defmethod defprotocol defrecord deftype defstruct ns require "
     "import use refer fn let letfn binding do quote var set! new monitor-enter monitor-exit "
     "declare atom ref agent swap! reset! deref assoc dissoc conj cons first rest next seq map "
     "filter reduce apply comp partial str vec hash-map hash-set",
     "if if-let if-not when when-let when-not cond condp case loop recur for doseq dotimes "
     "while try catch finally throw",
     "Object String Long Double Boolean Keyword Symbol PersistentVector PersistentList",
     "true false nil"},

    // 9. CMake
    {LanguageId::CMake, "CMake", "#", "cmakelists.txt .cmake", TokenizerKind::Generic,
     "", "#[[", "]]", kCaseInsensitive | kCMakeVars | kNoSingleQuoteString | kNoPascalCaseTypes,
     "",
     "if elseif else endif foreach endforeach while endwhile break continue return function "
     "endfunction macro endmacro",
     "CACHE PATH FILEPATH STRING BOOL INTERNAL",
     "ON OFF TRUE FALSE YES NO NOT AND OR PUBLIC PRIVATE INTERFACE REQUIRED QUIET STATIC SHARED "
     "WIN32 APPLE UNIX MSVC"},

    // 10. CSS
    {LanguageId::Css, "CSS", "/*", ".css .scss .less", TokenizerKind::Css},

    // 11. D
    {LanguageId::D, "D", "//", ".d", TokenizerKind::Generic,
     "", "/*", "*/", kDPlusComment | kSingleQuoteCharOnly | kBacktickRawString,
     "abstract alias align asm assert auto body cast class const debug delegate delete deprecated "
     "enum export extern final function immutable import in inout interface invariant is lazy "
     "macro mixin module new nothrow out override package pragma private protected public pure ref "
     "scope shared static struct super synchronized template typedef typeid typeof union unittest "
     "version volatile with __gshared __traits",
     "if else for foreach foreach_reverse while do switch final switch case default break continue "
     "return goto try catch finally throw",
     "void bool byte ubyte short ushort int uint long ulong cent ucent float double real ifloat "
     "idouble ireal cfloat cdouble creal char wchar dchar string wstring dstring size_t ptrdiff_t",
     "true false null this super __FILE__ __LINE__ __MODULE__"},

    // 12. Diff
    {LanguageId::Diff, "Diff", "", ".diff .patch", TokenizerKind::Diff},

    // 13. DTD
    {LanguageId::Dtd, "DTD", "<!--", ".dtd", TokenizerKind::Dtd},

    // 14. Erlang
    {LanguageId::Erlang, "Erlang", "%", ".erl .hrl", TokenizerKind::Generic,
     "", "", "", kErlangSyntax | kSingleQuoteCharOnly | kNoPascalCaseTypes,
     "after and andalso band begin bnot bor bsl bsr bxor div end fun not of or orelse rem "
     "module export import record define include include_lib spec type opaque behaviour callback",
     "case catch cond if let maybe receive try when throw exit error",
     "integer float atom binary bitstring list tuple map pid port reference fun term any ok",
     "true false undefined ok error"},

    // 15. Git Formats
    {LanguageId::GitFormats, "Git Formats", "#",
     ".gitignore .gitattributes .gitmodules commit_editmsg git-rebase-todo .gitconfig",
     TokenizerKind::GitFormats},

    // 16. Go
    {LanguageId::Go, "Go", "//", ".go", TokenizerKind::Generic,
     "", "/*", "*/", kBacktickRawString | kSingleQuoteCharOnly,
     "package import func type struct interface map chan const var make new len cap append copy "
     "delete close complex real imag panic recover",
     "if else for range switch case default select break continue return goto defer go fallthrough",
     "bool byte complex64 complex128 error float32 float64 int int8 int16 int32 int64 rune string "
     "uint uint8 uint16 uint32 uint64 uintptr any comparable",
     "true false nil iota"},

    // 17. Graphviz (DOT)
    {LanguageId::GraphvizDot, "Graphviz (DOT)", "//", ".dot .gv", TokenizerKind::Generic,
     "#", "/*", "*/", kCaseInsensitive | kNoPascalCaseTypes,
     "strict graph digraph subgraph node edge",
     "",
     "label shape color fillcolor style fontname fontsize rankdir dir arrowhead arrowtail weight "
     "splines nodesep ranksep pos width height margin penwidth bgcolor layout",
     "box ellipse circle diamond record plaintext filled dashed dotted bold rounded LR TB RL BT"},

    // 18. Groovy
    {LanguageId::Groovy, "Groovy", "//", ".groovy .gradle", TokenizerKind::Generic,
     "", "/*", "*/", kAtPreprocessor | kTripleQuoteStrings | kShebangPreproc,
     "abstract as assert class const def enum extends final implements import in instanceof "
     "interface native new package private protected public static strictfp super synchronized "
     "threadsafety trait transient var volatile plugins dependencies repositories tasks task",
     "if else for while do switch case default break continue return goto try catch finally throw",
     "boolean byte char double float int long short void String Object List Map Set Closure File",
     "true false null this super it"},

    // 19. Haskell
    {LanguageId::Haskell, "Haskell", "--", ".hs .lhs", TokenizerKind::Generic,
     "", "{-", "-}", kNestedBlockComments | kSingleQuoteCharOnly,
     "module import qualified as hiding where let in do data newtype type class instance deriving "
     "default infix infixl infixr foreign forall family role pattern",
     "if then else case of otherwise",
     "Int Integer Float Double Bool Char String IO Maybe Either Ordering Eq Ord Show Read Functor "
     "Applicative Monad Foldable Traversable Semigroup Monoid",
     "True False Nothing Just Left Right EQ LT GT undefined"},

    // 20. HTML
    {LanguageId::Html, "HTML", "<!--", ".html .htm .xhtml", TokenizerKind::Html},

    // 21. Java
    {LanguageId::Java, "Java", "//", ".java", TokenizerKind::Generic,
     "", "/*", "*/", kAtPreprocessor | kSingleQuoteCharOnly,
     "abstract assert class const enum extends final implements import instanceof interface native "
     "new package private protected public static strictfp super synchronized throws transient "
     "volatile var record sealed permits non-sealed module requires exports",
     "if else for while do switch case default break continue return goto try catch finally throw yield",
     "boolean byte char double float int long short void String Object Integer Long Double Boolean "
     "List ArrayList Map HashMap Set Optional Stream",
     "true false null this super"},

    // 22. JavaScript
    {LanguageId::JavaScript, "JavaScript", "//", ".js .mjs .cjs .jsx", TokenizerKind::Generic,
     "", "/*", "*/", kBacktickRawString | kArrowKeyword | kShebangPreproc,
     "const let var function class extends import from export default new delete typeof instanceof "
     "in of async static get set super with debugger",
     "if else for while do switch case break continue return try catch finally throw yield await",
     "Array Object String Number Boolean Symbol BigInt Promise Map Set WeakMap WeakSet Date RegExp "
     "Error JSON Math console window document",
     "true false null undefined NaN Infinity this globalThis"},

    // 23. JSON
    {LanguageId::Json, "JSON", "//", ".json .jsonc", TokenizerKind::Json},

    // 24. LaTeX
    {LanguageId::LaTeX, "LaTeX", "%", ".tex .sty .cls .bib", TokenizerKind::LaTeX},

    // 25. Lisp
    {LanguageId::Lisp, "Lisp", ";", ".lisp .lsp .cl .el .scm .rkt", TokenizerKind::Generic,
     "", "#|", "|#", kNestedBlockComments | kLispSyntax | kNoSingleQuoteString | kDashInIdent | kNoPascalCaseTypes,
     "defun defmacro defvar defparameter defconstant defstruct defclass defmethod defgeneric "
     "define define-syntax lambda let let* flet labels setq setf quote function progn prog1 block "
     "values multiple-value-bind require provide import export module car cdr cons list append mapcar "
     "apply funcall format print eval",
     "if when unless cond case ecase typecase loop do dolist dotimes return return-from go tagbody "
     "catch throw unwind-protect handler-case ignore-errors",
     "integer fixnum float double-float string symbol cons list vector array hash-table stream boolean",
     "t nil true false #t #f"},

    // 26. Lua
    {LanguageId::Lua, "Lua", "--", ".lua", TokenizerKind::Generic,
     "", "--[[", "]]", kShebangPreproc | kNoPascalCaseTypes,
     "local function end and or not in require module pairs ipairs next type tonumber tostring "
     "pcall xpcall assert error select rawget rawset setmetatable getmetatable print",
     "if then else elseif for while repeat until do break return goto",
     "string table math io os debug coroutine utf8 package",
     "true false nil _G _VERSION self"},

    // 27. Makefile
    {LanguageId::Makefile, "Makefile", "#", "makefile gnumakefile .mk .mak", TokenizerKind::Makefile},

    // 28. Markdown
    {LanguageId::Markdown, "Markdown", "", ".md .markdown .mdx", TokenizerKind::Markdown},

    // 29. MATLAB
    {LanguageId::Matlab, "MATLAB", "%", ".m .mlx", TokenizerKind::Generic,
     "", "%{", "%}", kNoPascalCaseTypes,
     "function end classdef properties methods events enumeration persistent global spmd parfor "
     "arguments import",
     "if elseif else for while switch case otherwise break continue return try catch",
     "double single int8 int16 int32 int64 uint8 uint16 uint32 uint64 logical char string cell "
     "struct table datetime categorical",
     "true false Inf NaN pi eps i j nargin nargout varargin varargout"},

    // 30. Objective-C
    {LanguageId::ObjectiveC, "Objective-C", "//", ".mm .objc", TokenizerKind::Generic,
     "", "/*", "*/", kHashPreprocessor | kObjCAtKeywords | kSingleQuoteCharOnly,
     "auto class const enum extern inline namespace operator override private protected public "
     "register sizeof static struct template typedef typename union using virtual volatile "
     "nonatomic atomic strong weak copy assign readonly readwrite retain unsafe_unretained "
     "nullable nonnull __bridge __weak __strong in out inout bycopy byref oneway",
     "if else for while do switch case default break continue return goto try catch throw",
     "void bool BOOL char short int long signed unsigned float double id Class SEL IMP instancetype "
     "NSObject NSString NSArray NSDictionary NSNumber NSInteger NSUInteger CGFloat CGRect CGPoint "
     "CGSize NSWindow NSView NSColor NSFont NSEvent",
     "YES NO nil Nil NULL true false nullptr self super"},

    // 31. OCaml
    {LanguageId::OCaml, "OCaml", "(*", ".ml .mli", TokenizerKind::Generic,
     "", "(*", "*)", kNestedBlockComments | kSingleQuoteCharOnly,
     "let rec and in fun function type of module struct sig functor open include val external "
     "exception class object method inherit virtual private mutable constraint as begin end "
     "assert lazy ref",
     "if then else match with when for to downto while do done try raise",
     "int float bool char string bytes unit list array option result exn ref",
     "true false None Some Ok Error"},

    // 32. Pascal
    {LanguageId::Pascal, "Pascal", "//", ".pas .pp .dpr", TokenizerKind::Generic,
     "", "(*", "*)", kCaseInsensitive | kPascalBraceComment | kNoPascalCaseTypes,
     "program unit uses interface implementation initialization finalization type const var "
     "procedure function constructor destructor class record object array set file of packed "
     "begin end with inherited property read write virtual override abstract published public "
     "private protected and or xor not div mod shl shr in is as out",
     "if then else case for to downto while do repeat until break continue exit goto try except "
     "finally raise",
     "integer longint int64 cardinal word byte shortint real double single extended boolean char "
     "string ansistring widestring pointer tobject",
     "true false nil self result"},

    // 33. Perl
    {LanguageId::Perl, "Perl", "#", ".pl .pm .t", TokenizerKind::Generic,
     "", "=pod", "=cut", kDollarVars | kPerlSigils | kShebangPreproc | kNoPascalCaseTypes,
     "sub my our local state package use no require import bless ref shift pop push unshift splice "
     "split join grep map sort keys values exists delete defined undef scalar wantarray print say "
     "printf open close die warn chomp chop length substr index and or not xor eq ne lt gt le ge cmp",
     "if elsif else unless for foreach while until do next last redo continue return goto eval given when default",
     "STDIN STDOUT STDERR ARGV",
     "undef __FILE__ __LINE__ __PACKAGE__ __END__ __DATA__"},

    // 34. PHP
    {LanguageId::Php, "PHP", "//", ".php .phtml", TokenizerKind::Php,
     "#", "/*", "*/", kDollarVars | kShebangPreproc,
     "function class interface trait enum extends implements namespace use as abstract final "
     "public private protected static readonly const var new clone instanceof global echo print "
     "unset isset empty list array fn declare include include_once require require_once and or xor",
     "if else elseif endif for endfor foreach endforeach while endwhile do switch endswitch case "
     "default break continue return goto try catch finally throw yield match",
     "int float string bool array object callable iterable void mixed never self parent static",
     "true false null TRUE FALSE NULL __FILE__ __LINE__ __DIR__ __CLASS__ __FUNCTION__"},

    // 35. Python
    {LanguageId::Python, "Python", "#", ".py .pyw .pyi", TokenizerKind::Generic,
     "", "", "", kAtPreprocessor | kTripleQuoteStrings | kPrefixStrings | kShebangPreproc,
     "def class lambda import from as global nonlocal del in is not and or async assert type match case",
     "if elif else for while break continue return yield try except finally raise with pass await",
     "int float str bool bytes list dict set tuple object Any Optional Union List Dict Tuple Set Callable",
     "True False None self cls __name__ __main__"},

    // 36. R
    {LanguageId::R, "R", "#", ".r .rmd", TokenizerKind::Generic,
     "", "", "", kShebangPreproc | kNoPascalCaseTypes,
     "function library require source attach detach rm ls c list vector matrix array data.frame "
     "factor apply lapply sapply tapply print cat paste paste0 sprintf length nrow ncol dim names "
     "summary str head tail subset merge",
     "if else for in while repeat next break return tryCatch stop warning message",
     "numeric integer double character logical complex raw factor dataframe tibble",
     "TRUE FALSE T F NULL NA NA_integer_ NA_real_ NA_character_ NaN Inf pi letters LETTERS"},

    // 37. Rails
    {LanguageId::Rails, "Rails", "<!--", ".erb .rhtml gemfile rakefile", TokenizerKind::Rails,
     "#", "<!--", "-->", kRubySymbols,
     "def class module end do alias attr_reader attr_writer attr_accessor include extend require "
     "gem source group task desc namespace render link_to form_with content_for partial yield",
     "if elsif else unless case when while until for in break next redo return begin rescue ensure",
     "ActiveRecord ApplicationController ActionView String Array Hash Symbol Integer",
     "true false nil self __FILE__ __LINE__"},

    // 38. Regular Expression
    {LanguageId::Regex, "Regular Expression", "", ".regex .re", TokenizerKind::Regex},

    // 39. reStructuredText
    {LanguageId::RestructuredText, "reStructuredText", "", ".rst", TokenizerKind::RestructuredText},

    // 40. Ruby
    {LanguageId::Ruby, "Ruby", "#", ".rb .gemspec", TokenizerKind::Generic,
     "", "=begin", "=end", kRubySymbols | kShebangPreproc,
     "def class module end do alias and or not in defined? super undef attr_reader attr_writer "
     "attr_accessor public private protected include extend prepend require require_relative "
     "puts print p lambda proc",
     "if elsif else unless then case when while until for break next redo retry return yield "
     "begin rescue ensure raise",
     "Object Class Module String Symbol Integer Float Array Hash Range Regexp Proc Time File Dir IO",
     "true false nil self __FILE__ __LINE__ __ENCODING__"},

    // 41. Rust
    {LanguageId::Rust, "Rust", "//", ".rs", TokenizerKind::Generic,
     "", "/*", "*/", kNestedBlockComments | kRustMacrosAttrs | kSingleQuoteCharOnly,
     "fn let mut const static struct enum trait impl type pub mod use crate super as where unsafe "
     "extern async move ref dyn in union macro_rules box abstract",
     "if else match for while loop break continue return await yield try",
     "bool char str i8 i16 i32 i64 i128 isize u8 u16 u32 u64 u128 usize f32 f64 "
     "String Vec Option Result Box Arc Rc HashMap BTreeMap",
     "true false self Self Some None Ok Err"},

    // 42. Scala
    {LanguageId::Scala, "Scala", "//", ".scala .sc", TokenizerKind::Generic,
     "", "/*", "*/", kNestedBlockComments | kAtPreprocessor | kTripleQuoteStrings | kSingleQuoteCharOnly | kArrowKeyword,
     "abstract class def extends final implicit import lazy new object override package private "
     "protected sealed super trait type val var with given using extension enum export transparent "
     "inline opaque open derives end",
     "if else then for while do match case yield return throw try catch finally",
     "Any AnyVal AnyRef Unit Boolean Byte Short Int Long Float Double Char String Option Some None "
     "Either Left Right Try List Seq Vector Map Set Future",
     "true false null this super Nil None"},

    // 43. ShellScript
    {LanguageId::Shell, "ShellScript", "#", ".sh .bash .zsh .ksh .bashrc .zshrc .profile .ps1",
     TokenizerKind::Generic,
     "", "", "", kDollarVars | kDashInIdent | kShebangPreproc | kNoPascalCaseTypes,
     "function local export readonly declare typeset unset set source alias shift trap exec eval "
     "echo printf read cd pwd ls mkdir rm cp mv grep sed awk find chmod chown",
     "if then else elif fi for while until do done case esac in return exit break continue select",
     "",
     "true false"},

    // 44. SQL
    {LanguageId::Sql, "SQL", "--", ".sql", TokenizerKind::Generic,
     "", "/*", "*/", kCaseInsensitive | kNoPascalCaseTypes,
     "SELECT FROM WHERE JOIN INNER LEFT RIGHT FULL OUTER CROSS ON AS INSERT INTO VALUES UPDATE SET "
     "DELETE CREATE ALTER DROP TABLE INDEX VIEW TRIGGER PROCEDURE FUNCTION DATABASE SCHEMA PRIMARY "
     "FOREIGN KEY REFERENCES UNIQUE CHECK CONSTRAINT DEFAULT NOT NULL AND OR IN IS LIKE ILIKE "
     "BETWEEN EXISTS DISTINCT ALL ORDER BY GROUP HAVING LIMIT OFFSET FETCH UNION INTERSECT EXCEPT "
     "ASC DESC WITH RECURSIVE OVER PARTITION BEGIN COMMIT ROLLBACK TRANSACTION GRANT REVOKE EXPLAIN",
     "CASE WHEN THEN ELSE END IF ELSIF WHILE LOOP FOR RETURN DECLARE",
     "INT INTEGER BIGINT SMALLINT TINYINT DECIMAL NUMERIC FLOAT DOUBLE REAL BOOLEAN BOOL CHAR "
     "VARCHAR TEXT BLOB DATE TIME TIMESTAMP DATETIME JSON JSONB UUID SERIAL",
     "TRUE FALSE NULL CURRENT_TIMESTAMP CURRENT_DATE CURRENT_USER"},

    // 45. TCL
    {LanguageId::Tcl, "TCL", "#", ".tcl .tk", TokenizerKind::Generic,
     "", "", "", kDollarVars | kShebangPreproc | kNoPascalCaseTypes,
     "proc set unset global upvar uplevel variable namespace eval expr puts gets open close read "
     "flush format scan string list lindex llength lappend linsert lreplace lrange lsearch lsort "
     "split join array dict regexp regsub source package require info rename trace after vwait "
     "incr append",
     "if elseif else then for foreach while switch break continue return catch try finally throw error",
     "",
     "true false yes no on off"},

    // 46. Textile
    {LanguageId::Textile, "Textile", "", ".textile", TokenizerKind::Textile},

    // 47. TOML
    {LanguageId::Toml, "TOML", "#", ".toml", TokenizerKind::Toml},

    // 48. TypeScript
    {LanguageId::TypeScript, "TypeScript", "//", ".ts .tsx .mts .cts", TokenizerKind::Generic,
     "", "/*", "*/", kBacktickRawString | kArrowKeyword | kAtPreprocessor,
     "const let var function class extends implements interface type enum namespace import from "
     "export default new delete typeof instanceof in of as async static public private protected "
     "readonly abstract declare keyof infer satisfies get set super",
     "if else for while do switch case break continue return try catch finally throw yield await",
     "string number boolean void any unknown never object symbol bigint Array Promise Map Set "
     "Record Partial Required Readonly Pick Omit Date RegExp Error",
     "true false null undefined NaN Infinity this super"},

    // 49. XML
    {LanguageId::Xml, "XML", "<!--", ".xml .svg .plist .csproj .xaml .xsd .xsl", TokenizerKind::Xml},

    // 50. YAML
    {LanguageId::Yaml, "YAML", "#", ".yaml .yml", TokenizerKind::Yaml},
}};

// Alphabetically sorted list of all 51 LanguageIds (matches #35 1..51 order)
constexpr std::array<LanguageId, kLanguageCount> kSortedLanguages = {
    LanguageId::ActionScript,
    LanguageId::AppleScript,
    LanguageId::Asp,
    LanguageId::BatchFile,
    LanguageId::C,
    LanguageId::CSharp,
    LanguageId::Cpp,
    LanguageId::Clojure,
    LanguageId::CMake,
    LanguageId::Css,
    LanguageId::D,
    LanguageId::Diff,
    LanguageId::Dtd,
    LanguageId::Erlang,
    LanguageId::GitFormats,
    LanguageId::Go,
    LanguageId::GraphvizDot,
    LanguageId::Groovy,
    LanguageId::Haskell,
    LanguageId::Html,
    LanguageId::Java,
    LanguageId::JavaScript,
    LanguageId::Json,
    LanguageId::LaTeX,
    LanguageId::Lisp,
    LanguageId::Lua,
    LanguageId::Makefile,
    LanguageId::Markdown,
    LanguageId::Matlab,
    LanguageId::ObjectiveC,
    LanguageId::OCaml,
    LanguageId::Pascal,
    LanguageId::Perl,
    LanguageId::Php,
    LanguageId::PlainText,
    LanguageId::Python,
    LanguageId::R,
    LanguageId::Rails,
    LanguageId::Regex,
    LanguageId::RestructuredText,
    LanguageId::Ruby,
    LanguageId::Rust,
    LanguageId::Scala,
    LanguageId::Shell,
    LanguageId::Sql,
    LanguageId::Tcl,
    LanguageId::Textile,
    LanguageId::Toml,
    LanguageId::TypeScript,
    LanguageId::Xml,
    LanguageId::Yaml,
};

const LanguageDef& get_def(LanguageId lang) noexcept {
    const size_t idx = static_cast<size_t>(lang);
    if (idx < kLanguageDefs.size() && kLanguageDefs[idx].id == lang) {
        return kLanguageDefs[idx];
    }
    return kLanguageDefs[0];
}

const FastWordTable& get_word_table(LanguageId lang) {
    static const std::array<FastWordTable, kLanguageCount> kTables = []() {
        std::array<FastWordTable, kLanguageCount> arr;
        for (size_t i = 0; i < kLanguageCount; ++i) {
            const auto& d = kLanguageDefs[i];
            if (!d.keywords.empty() || !d.control_flow.empty() ||
                !d.types.empty() || !d.constants.empty()) {
                arr[i].build((d.flags & kCaseInsensitive) != 0,
                             d.keywords, d.control_flow, d.types, d.constants);
            }
        }
        return arr;
    }();
    const size_t idx = static_cast<size_t>(lang);
    return kTables[idx < kLanguageCount ? idx : 0];
}

// ---------------------------------------------------------------------------
// Generic Table-Driven Tokenizer (handles 35+ programming/scripting languages)
// ---------------------------------------------------------------------------

bool scan_block_comment_close(std::string_view line,
                              size_t& pos,
                              std::string_view open_tok,
                              std::string_view close_tok,
                              bool nested,
                              uint8_t& depth) noexcept {
    const size_t n = line.size();
    while (pos < n) {
        if (nested && starts_with_at(line, pos, open_tok)) {
            if (depth < 250) ++depth;
            pos += open_tok.size();
            continue;
        }
        if (starts_with_at(line, pos, close_tok)) {
            pos += close_tok.size();
            if (!nested || depth <= 1) {
                depth = 0;
                return true;
            }
            --depth;
            continue;
        }
        ++pos;
    }
    return false;
}

LineState tokenize_generic(const LanguageDef& def,
                           const FastWordTable& words,
                           std::string_view line,
                           LineState state,
                           std::vector<Token>& out) {
    const size_t n = line.size();
    const uint32_t f = def.flags;
    size_t i = 0;

    // 1. Continue multiline states
    if (state.mode == LexMode::BlockComment && !def.block_close.empty()) {
        size_t pos = 0;
        const bool nested = (f & kNestedBlockComments) != 0;
        if (scan_block_comment_close(line, pos, def.block_open, def.block_close, nested, state.depth)) {
            push_token(out, 0, pos, TokenKind::Comment);
            i = pos;
            state = LineState{};
        } else {
            push_token(out, 0, n, TokenKind::Comment);
            return state;
        }
    } else if (state.mode == LexMode::AltBlockComment) {
        const std::string_view alt_open = (f & kDPlusComment) ? "/+" : "{";
        const std::string_view alt_close = (f & kDPlusComment) ? "+/" : "}";
        const bool nested = (f & kDPlusComment) != 0;
        size_t pos = 0;
        if (scan_block_comment_close(line, pos, alt_open, alt_close, nested, state.depth)) {
            push_token(out, 0, pos, TokenKind::Comment);
            i = pos;
            state = LineState{};
        } else {
            push_token(out, 0, n, TokenKind::Comment);
            return state;
        }
    } else if (state.mode == LexMode::RawString) {
        const std::string_view close = (f & kCppRawStrings) ? ")\"" : "\"";
        const size_t end = line.find(close);
        if (end == std::string_view::npos) {
            push_token(out, 0, n, TokenKind::String);
            return state;
        }
        push_token(out, 0, end + close.size(), TokenKind::String);
        i = end + close.size();
        state = LineState{};
    } else if (state.mode == LexMode::TripleDoubleString || state.mode == LexMode::TripleSingleString) {
        const std::string_view delim = (state.mode == LexMode::TripleDoubleString) ? "\"\"\"" : "'''";
        size_t pos = 0;
        bool closed = false;
        while (pos < n) {
            if (line[pos] == '\\' && pos + 1 < n) { pos += 2; continue; }
            if (starts_with_at(line, pos, delim)) {
                push_token(out, 0, pos + 3, TokenKind::String);
                i = pos + 3;
                state = LineState{};
                closed = true;
                break;
            }
            ++pos;
        }
        if (!closed) {
            push_token(out, 0, n, TokenKind::String);
            return state;
        }
    } else if (state.mode == LexMode::TemplateString) {
        size_t pos = 0;
        bool closed = false;
        while (pos < n) {
            if (def.id != LanguageId::Go && line[pos] == '\\' && pos + 1 < n) { pos += 2; continue; }
            if (line[pos] == '`') { ++pos; closed = true; break; }
            ++pos;
        }
        push_token(out, 0, pos, TokenKind::String);
        if (!closed) return state;
        i = pos;
        state = LineState{};
    }

    // 2. Shebang on line start
    if (i == 0 && (f & kShebangPreproc) && n >= 2 && line[0] == '#' && line[1] == '!') {
        push_token(out, 0, n, TokenKind::Preprocessor);
        return state;
    }

    // 3. C/C++/C#/ObjC leading preprocessor directive (#include, #define, #region, etc.)
    if (i == 0 && (f & kHashPreprocessor)) {
        size_t ws = 0;
        while (ws < n && (line[ws] == ' ' || line[ws] == '\t')) ++ws;
        if (ws < n && line[ws] == '#') {
            size_t j = ws + 1;
            while (j < n && (line[j] == ' ' || line[j] == '\t')) ++j;
            size_t dir_start = j;
            while (j < n && is_ident_char(line[j])) ++j;
            push_token(out, ws, j - ws, TokenKind::Preprocessor);
            const std::string_view dir = line.substr(dir_start, j - dir_start);
            i = j;
            if (dir == "include" || dir == "import") {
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
    }

    // 4. Main scan loop
    while (i < n) {
        const char c = line[i];
        if (c == ' ' || c == '\t') { ++i; continue; }

        // Block comment open (must check BEFORE line comment for Lua `--[[` vs `--`, MATLAB `%{` vs `%`)
        if (!def.block_open.empty() && starts_with_at(line, i, def.block_open)) {
            const bool nested = (f & kNestedBlockComments) != 0;
            size_t pos = i + def.block_open.size();
            uint8_t depth = 1;
            if (scan_block_comment_close(line, pos, def.block_open, def.block_close, nested, depth)) {
                push_token(out, i, pos - i, TokenKind::Comment);
                i = pos;
                continue;
            }
            push_token(out, i, n - i, TokenKind::Comment);
            state.mode = LexMode::BlockComment;
            state.depth = depth;
            return state;
        }

        // Secondary block comments: D `/+ ... +/` or Pascal `{ ... }`
        if ((f & kDPlusComment) && starts_with_at(line, i, "/+")) {
            size_t pos = i + 2;
            uint8_t depth = 1;
            if (scan_block_comment_close(line, pos, "/+", "+/", true, depth)) {
                push_token(out, i, pos - i, TokenKind::Comment);
                i = pos;
                continue;
            }
            push_token(out, i, n - i, TokenKind::Comment);
            state.mode = LexMode::AltBlockComment;
            state.depth = depth;
            return state;
        }
        if ((f & kPascalBraceComment) && c == '{') {
            const size_t close = line.find('}', i + 1);
            if (close == std::string_view::npos) {
                push_token(out, i, n - i, TokenKind::Comment);
                state.mode = LexMode::AltBlockComment;
                return state;
            }
            push_token(out, i, close + 1 - i, TokenKind::Comment);
            i = close + 1;
            continue;
        }

        // Line comments
        if ((!def.line_comment.empty() && def.line_comment != "(*" && def.line_comment != "/*" &&
             starts_with_at(line, i, def.line_comment)) ||
            (!def.line_comment2.empty() && starts_with_at(line, i, def.line_comment2))) {
            push_token(out, i, n - i, TokenKind::Comment);
            return state;
        }

        // Rust attributes #[...] / #![...]
        if ((f & kRustMacrosAttrs) && c == '#' &&
            ((i + 1 < n && line[i + 1] == '[') ||
             (i + 2 < n && line[i + 1] == '!' && line[i + 2] == '['))) {
            const size_t close = line.find(']', i);
            const size_t end = (close == std::string_view::npos) ? n : close + 1;
            push_token(out, i, end - i, TokenKind::Preprocessor);
            i = end;
            continue;
        }

        // Objective-C @keywords / @"string"
        if ((f & kObjCAtKeywords) && c == '@') {
            if (i + 1 < n && line[i + 1] == '"') {
                const size_t end = scan_quoted_string(line, i + 1, '"');
                push_token(out, i, end - i, TokenKind::String);
                i = end;
                continue;
            }
            if (i + 1 < n && is_ident_start(line[i + 1])) {
                size_t j = i + 2;
                while (j < n && is_ident_char(line[j])) ++j;
                push_token(out, i, j - i, TokenKind::Keyword);
                i = j;
                continue;
            }
        }

        // C# @"verbatim" string
        if ((f & kCSharpAttrsVerbatim) && c == '@' && i + 1 < n && line[i + 1] == '"') {
            size_t j = i + 2;
            bool closed = false;
            while (j < n) {
                if (line[j] == '"') {
                    if (j + 1 < n && line[j + 1] == '"') { j += 2; continue; }
                    ++j;
                    closed = true;
                    break;
                }
                ++j;
            }
            push_token(out, i, j - i, TokenKind::String);
            if (!closed) {
                state.mode = LexMode::RawString;
                return state;
            }
            i = j;
            continue;
        }

        // Decorators / annotations (@decorator, @Override)
        if ((f & kAtPreprocessor) && c == '@' && i + 1 < n && is_ident_start(line[i + 1])) {
            size_t j = i + 2;
            while (j < n && (is_ident_char(line[j]) || line[j] == '.')) ++j;
            push_token(out, i, j - i, TokenKind::Preprocessor);
            i = j;
            continue;
        }

        // Erlang directives (-module, -export, -define, etc. at line start)
        if ((f & kErlangSyntax) && i == 0 && c == '-' && i + 1 < n && is_ident_start(line[i + 1])) {
            size_t j = i + 2;
            while (j < n && is_ident_char(line[j])) ++j;
            push_token(out, i, j - i, TokenKind::Preprocessor);
            i = j;
            continue;
        }

        // CMake ${VAR}
        if ((f & kCMakeVars) && c == '$' && i + 1 < n && line[i + 1] == '{') {
            const size_t close = line.find('}', i + 2);
            const size_t end = (close == std::string_view::npos) ? n : close + 1;
            push_token(out, i, end - i, TokenKind::Variable);
            i = end;
            continue;
        }

        // Shell / Perl / PHP / TCL $var
        if ((f & kDollarVars) && c == '$') {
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

        // Perl @arr, %hash
        if ((f & kPerlSigils) && (c == '@' || c == '%') && i + 1 < n && is_ident_start(line[i + 1])) {
            size_t j = i + 2;
            while (j < n && is_ident_char(line[j])) ++j;
            push_token(out, i, j - i, TokenKind::Variable);
            i = j;
            continue;
        }

        // Ruby :symbol and @ivar / @@cvar
        if ((f & kRubySymbols) && c == '@' && i + 1 < n && (is_ident_start(line[i + 1]) || line[i + 1] == '@')) {
            size_t j = i + 1;
            if (j < n && line[j] == '@') ++j;
            while (j < n && is_ident_char(line[j])) ++j;
            push_token(out, i, j - i, TokenKind::Variable);
            i = j;
            continue;
        }
        if (((f & kRubySymbols) || (f & kClojureKeywords)) && c == ':' &&
            i + 1 < n && is_ident_start(line[i + 1]) && (i == 0 || !is_ident_char(line[i - 1]))) {
            size_t j = i + 2;
            while (j < n && (is_ident_char(line[j]) || line[j] == '-' || line[j] == '?' || line[j] == '!')) ++j;
            push_token(out, i, j - i, TokenKind::Attribute);
            i = j;
            continue;
        }

        // C++ raw string R"(...)"
        if ((f & kCppRawStrings) && c == 'R' && i + 2 < n && line[i + 1] == '"' && line[i + 2] == '(') {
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

        // Triple-quoted strings """...""" / '''...'''
        if ((f & kTripleQuoteStrings) && (c == '"' || c == '\'') &&
            i + 2 < n && line[i + 1] == c && line[i + 2] == c) {
            const std::string_view delim = (c == '"') ? "\"\"\"" : "'''";
            size_t j = i + 3;
            bool closed = false;
            while (j < n) {
                if (line[j] == '\\' && j + 1 < n) { j += 2; continue; }
                if (starts_with_at(line, j, delim)) { j += 3; closed = true; break; }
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

        // Python string prefixes f"", r"", b"", u""
        if ((f & kPrefixStrings) &&
            (c == 'f' || c == 'r' || c == 'b' || c == 'u' || c == 'F' || c == 'R' || c == 'B') &&
            i + 1 < n && (line[i + 1] == '"' || line[i + 1] == '\'')) {
            const char q = line[i + 1];
            if (i + 3 < n && line[i + 2] == q && line[i + 3] == q) {
                const std::string_view delim = (q == '"') ? "\"\"\"" : "'''";
                size_t j = i + 4;
                bool closed = false;
                while (j < n) {
                    if (line[j] == '\\' && j + 1 < n) { j += 2; continue; }
                    if (starts_with_at(line, j, delim)) { j += 3; closed = true; break; }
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

        // Backtick raw/template string
        if ((f & kBacktickRawString) && c == '`') {
            size_t j = i + 1;
            bool closed = false;
            while (j < n) {
                if (def.id != LanguageId::Go && line[j] == '\\' && j + 1 < n) { j += 2; continue; }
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

        // Double-quoted string
        if (c == '"') {
            const size_t end = scan_quoted_string(line, i, '"');
            push_token(out, i, end - i, TokenKind::String);
            i = end;
            continue;
        }

        // Single-quoted string / char literal / Rust lifetime
        if (c == '\'' && !(f & kNoSingleQuoteString)) {
            if (f & kSingleQuoteCharOnly) {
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
            } else {
                const size_t end = scan_quoted_string(line, i, '\'');
                push_token(out, i, end - i, TokenKind::String);
                i = end;
                continue;
            }
        }

        // Numbers
        if (is_digit(c) || (c == '.' && i + 1 < n && is_digit(line[i + 1]))) {
            const size_t end = scan_number(line, i, (f & kApostropheNumSep) != 0);
            push_token(out, i, end - i, TokenKind::Number);
            i = end;
            continue;
        }

        // Identifiers
        if (is_ident_start(c) || (def.id == LanguageId::JavaScript && c == '$')) {
            size_t j = i + 1;
            while (j < n && (is_ident_char(line[j]) ||
                             ((f & kDashInIdent) && line[j] == '-') ||
                             ((f & kLispSyntax) && (line[j] == '?' || line[j] == '!' || line[j] == '*')) ||
                             (def.id == LanguageId::JavaScript && line[j] == '$'))) {
                ++j;
            }
            const std::string_view word = line.substr(i, j - i);

            // Rust macro invocation `println!`
            if ((f & kRustMacrosAttrs) && j < n && line[j] == '!') {
                push_token(out, i, j + 1 - i, TokenKind::Preprocessor);
                i = j + 1;
                continue;
            }

            TokenKind kind = words.lookup(word);
            if (kind == TokenKind::Plain) {
                if ((f & kErlangSyntax) && word[0] >= 'A' && word[0] <= 'Z') {
                    kind = TokenKind::Variable;
                } else if (next_non_ws_is(line, j, '(')) {
                    kind = TokenKind::Function;
                } else if (def.id == LanguageId::Shell && j < n && line[j] == '=') {
                    kind = TokenKind::Variable;
                } else if (is_all_upper_ident(word)) {
                    kind = TokenKind::Constant;
                } else if (!(f & kNoPascalCaseTypes) && is_pascal_case(word)) {
                    kind = TokenKind::Type;
                }
            }
            push_token(out, i, j - i, kind);
            i = j;
            continue;
        }

        // Multi-char operators
        if ((f & kArrowKeyword) && c == '=' && i + 1 < n && line[i + 1] == '>') {
            push_token(out, i, 2, TokenKind::Keyword);
            i += 2;
            continue;
        }
        if ((c == ':' && i + 1 < n && line[i + 1] == ':') ||
            (c == '-' && i + 1 < n && line[i + 1] == '>') ||
            (c == '<' && i + 1 < n && line[i + 1] == '-')) {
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
// Specialized Tokenizers (Markup, Data Formats, Diff, Regex, Batch, etc.)
// ---------------------------------------------------------------------------

LineState tokenize_json(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t i = 0;
    while (i < n) {
        const char c = line[i];
        if (c == ' ' || c == '\t') { ++i; continue; }
        if (c == '/' && i + 1 < n && line[i + 1] == '/') {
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
            const std::string_view w = line.substr(i, j - i);
            const TokenKind kind = (w == "true" || w == "false" || w == "null")
                                       ? TokenKind::Constant
                                       : TokenKind::Plain;
            push_token(out, i, j - i, kind);
            i = j;
            continue;
        }
        if (is_punct_char(c)) { push_token(out, i, 1, TokenKind::Punctuation); ++i; continue; }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

LineState tokenize_markdown(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t ws = 0;
    while (ws < n && (line[ws] == ' ' || line[ws] == '\t')) ++ws;

    if (ws + 3 <= n && line.substr(ws, 3) == "```") {
        push_token(out, ws, n - ws, TokenKind::Preprocessor);
        if (state.mode == LexMode::MarkdownCodeFence) return LineState{};
        state.mode = LexMode::MarkdownCodeFence;
        return state;
    }
    if (state.mode == LexMode::MarkdownCodeFence) {
        push_token(out, 0, n, TokenKind::String);
        return state;
    }
    if (ws < n && line[ws] == '#') {
        size_t h = ws;
        while (h < n && line[h] == '#') ++h;
        if (h == n || line[h] == ' ' || line[h] == '\t') {
            push_token(out, ws, n - ws, TokenKind::Heading);
            return state;
        }
    }
    if (ws < n && line[ws] == '>') {
        push_token(out, ws, n - ws, TokenKind::Comment);
        return state;
    }

    size_t i = ws;
    if (i + 1 < n && (line[i] == '-' || line[i] == '*' || line[i] == '+') &&
        (line[i + 1] == ' ' || line[i + 1] == '\t')) {
        push_token(out, i, 1, TokenKind::Keyword);
        i += 2;
    }
    while (i < n) {
        const char c = line[i];
        if (c == '`') {
            const size_t close = line.find('`', i + 1);
            if (close != std::string_view::npos) {
                push_token(out, i, close + 1 - i, TokenKind::String);
                i = close + 1;
                continue;
            }
        }
        if (c == '*' && i + 1 < n && line[i + 1] == '*') {
            const size_t close = line.find("**", i + 2);
            if (close != std::string_view::npos) {
                push_token(out, i, close + 2 - i, TokenKind::Constant);
                i = close + 2;
                continue;
            }
        }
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

LineState tokenize_markup(std::string_view line,
                          LineState state,
                          std::vector<Token>& out,
                          LanguageId embedded_lang,
                          bool allow_scriptlet,
                          bool dtd_mode) {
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

    auto tokenize_embedded_slice = [&](size_t start, size_t len) {
        if (len == 0) return;
        std::vector<Token> sub;
        const auto& sub_def = get_def(embedded_lang);
        tokenize_generic(sub_def, get_word_table(embedded_lang),
                         line.substr(start, len), LineState{}, sub);
        for (const auto& t : sub) {
            push_token(out, start + t.start, t.length, t.kind);
        }
    };

    if (state.mode == LexMode::EmbeddedCode && allow_scriptlet) {
        const size_t end = line.find("%>");
        if (end == std::string_view::npos) {
            tokenize_embedded_slice(0, n);
            return state;
        }
        tokenize_embedded_slice(0, end);
        push_token(out, end, 2, TokenKind::Preprocessor);
        i = end + 2;
        state = LineState{};
    }

    while (i < n) {
        if (state.mode == LexMode::HtmlTag) {
            while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
            if (i >= n) return state;
            if (allow_scriptlet && starts_with_at(line, i, "<%")) {
                size_t open_len = (i + 2 < n && (line[i + 2] == '=' || line[i + 2] == '-')) ? 3 : 2;
                push_token(out, i, open_len, TokenKind::Preprocessor);
                const size_t end = line.find("%>", i + open_len);
                if (end == std::string_view::npos) {
                    tokenize_embedded_slice(i + open_len, n - (i + open_len));
                    state.mode = LexMode::EmbeddedCode;
                    return state;
                }
                tokenize_embedded_slice(i + open_len, end - (i + open_len));
                push_token(out, end, 2, TokenKind::Preprocessor);
                i = end + 2;
                continue;
            }
            if (line[i] == '>') {
                push_token(out, i, 1, TokenKind::Punctuation);
                ++i;
                state = LineState{};
                continue;
            }
            if ((line[i] == '/' || line[i] == '?') && i + 1 < n && line[i + 1] == '>') {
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
            if (line[i] == '=') { push_token(out, i, 1, TokenKind::Operator); ++i; continue; }
            if (dtd_mode && line[i] == '#') {
                size_t j = i + 1;
                while (j < n && is_ident_char(line[j])) ++j;
                push_token(out, i, j - i, TokenKind::Keyword);
                i = j;
                continue;
            }
            if (is_ident_start(line[i]) || line[i] == '%') {
                size_t j = i + 1;
                while (j < n && (is_ident_char(line[j]) || line[j] == '-' || line[j] == ':')) ++j;
                const std::string_view w = line.substr(i, j - i);
                TokenKind kind = TokenKind::Attribute;
                if (dtd_mode && (w == "CDATA" || w == "ID" || w == "IDREF" || w == "EMPTY" || w == "ANY")) {
                    kind = TokenKind::Type;
                }
                push_token(out, i, j - i, kind);
                i = j;
                continue;
            }
            push_token(out, i, 1, TokenKind::Punctuation);
            ++i;
            continue;
        }

        // Scriptlet <% ... %>
        if (allow_scriptlet && starts_with_at(line, i, "<%")) {
            size_t open_len = (i + 2 < n && (line[i + 2] == '=' || line[i + 2] == '-' || line[i + 2] == '#')) ? 3 : 2;
            push_token(out, i, open_len, TokenKind::Preprocessor);
            const size_t end = line.find("%>", i + open_len);
            if (end == std::string_view::npos) {
                tokenize_embedded_slice(i + open_len, n - (i + open_len));
                state.mode = LexMode::EmbeddedCode;
                return state;
            }
            tokenize_embedded_slice(i + open_len, end - (i + open_len));
            push_token(out, end, 2, TokenKind::Preprocessor);
            i = end + 2;
            continue;
        }

        // Comment <!-- ... -->
        if (starts_with_at(line, i, "<!--")) {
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

        // Tag / DTD declaration
        if (line[i] == '<') {
            size_t j = i + 1;
            if (j < n && (line[j] == '/' || line[j] == '!' || line[j] == '?')) ++j;
            push_token(out, i, j - i, TokenKind::Punctuation);
            size_t name_start = j;
            while (j < n && (is_ident_char(line[j]) || line[j] == '-' || line[j] == ':')) ++j;
            if (j > name_start) {
                const TokenKind tk = (dtd_mode && i + 1 < n && line[i + 1] == '!')
                                         ? TokenKind::Preprocessor
                                         : TokenKind::Tag;
                push_token(out, name_start, j - name_start, tk);
            }
            i = j;
            state.mode = LexMode::HtmlTag;
            continue;
        }

        // Entity &amp;
        if (line[i] == '&') {
            size_t j = i + 1;
            while (j < n && (is_ident_char(line[j]) || line[j] == '#')) ++j;
            if (j < n && line[j] == ';') {
                push_token(out, i, j + 1 - i, TokenKind::Constant);
                i = j + 1;
                continue;
            }
        }

        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

LineState tokenize_php(std::string_view line, LineState state, std::vector<Token>& out) {
    // Handle <?php / <?= / ?> tags anywhere on the line and delegate PHP code to generic PHP spec
    const auto& def = get_def(LanguageId::Php);
    const auto& wt = get_word_table(LanguageId::Php);
    const size_t n = line.size();
    size_t i = 0;

    // Locate <?php or <?= if present
    size_t open_pos = std::string_view::npos;
    size_t open_len = 0;
    for (size_t k = 0; k + 2 < n; ++k) {
        if (starts_with_ci(line, k, "<?php")) {
            open_pos = k;
            open_len = 5;
            break;
        }
        if (starts_with_at(line, k, "<?=")) {
            open_pos = k;
            open_len = 3;
            break;
        }
    }

    if (open_pos != std::string_view::npos) {
        if (open_pos > 0) {
            std::vector<Token> html_sub;
            tokenize_markup(line.substr(0, open_pos), LineState{}, html_sub,
                            LanguageId::PlainText, false, false);
            for (const auto& t : html_sub) push_token(out, t.start, t.length, t.kind);
        }
        push_token(out, open_pos, open_len, TokenKind::Preprocessor);
        i = open_pos + open_len;
        state.mode = LexMode::Normal;
    }

    const size_t close_tag = line.find("?>", i);
    if (close_tag != std::string_view::npos) {
        std::vector<Token> sub;
        state = tokenize_generic(def, wt, line.substr(i, close_tag - i), state, sub);
        for (const auto& t : sub) push_token(out, i + t.start, t.length, t.kind);
        push_token(out, close_tag, 2, TokenKind::Preprocessor);
        if (close_tag + 2 < n) {
            std::vector<Token> tail;
            tokenize_markup(line.substr(close_tag + 2), LineState{}, tail,
                            LanguageId::PlainText, false, false);
            for (const auto& t : tail) push_token(out, close_tag + 2 + t.start, t.length, t.kind);
        }
        return state;
    }

    if (i == 0) {
        return tokenize_generic(def, wt, line, state, out);
    }
    std::vector<Token> sub;
    state = tokenize_generic(def, wt, line.substr(i), state, sub);
    for (const auto& t : sub) push_token(out, i + t.start, t.length, t.kind);
    return state;
}

LineState tokenize_css(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t i = 0;
    if (state.mode == LexMode::BlockComment) {
        const size_t end = line.find("*/");
        if (end == std::string_view::npos) { push_token(out, 0, n, TokenKind::Comment); return state; }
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
        if (c == '/' && i + 1 < n && line[i + 1] == '/') {
            push_token(out, i, n - i, TokenKind::Comment);
            return state;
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
            const size_t len = j - (i + 1);
            const TokenKind kind = (all_hex && (len == 3 || len == 4 || len == 6 || len == 8))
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
            size_t end = scan_number(line, i);
            if (end < n && line[end] == '%') ++end;
            push_token(out, i, end - i, TokenKind::Number);
            i = end;
            continue;
        }
        if (is_ident_start(c) || c == '-') {
            size_t j = i + 1;
            while (j < n && (is_ident_char(line[j]) || line[j] == '-')) ++j;
            TokenKind kind = TokenKind::Tag;
            if (next_non_ws_is(line, j, ':')) kind = TokenKind::Attribute;
            else if (next_non_ws_is(line, j, '(')) kind = TokenKind::Function;
            push_token(out, i, j - i, kind);
            i = j;
            continue;
        }
        if (is_punct_char(c)) { push_token(out, i, 1, TokenKind::Punctuation); ++i; continue; }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

LineState tokenize_diff(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    if (n == 0) return state;
    if (starts_with_at(line, 0, "@@")) {
        push_token(out, 0, n, TokenKind::Heading);
    } else if (starts_with_at(line, 0, "diff ") || starts_with_at(line, 0, "index ") ||
               starts_with_at(line, 0, "--- ") || starts_with_at(line, 0, "+++ ") ||
               starts_with_at(line, 0, "new file") || starts_with_at(line, 0, "deleted file")) {
        push_token(out, 0, n, TokenKind::Preprocessor);
    } else if (line[0] == '+') {
        push_token(out, 0, n, TokenKind::String); // Green in Tokyo Night
    } else if (line[0] == '-') {
        push_token(out, 0, n, TokenKind::Tag);    // Red in Tokyo Night
    } else {
        push_token(out, 0, n, TokenKind::Plain);
    }
    return state;
}

LineState tokenize_batch(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t i = 0;
    while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
    if (i >= n) return state;

    // :: comment or REM comment
    if (starts_with_at(line, i, "::") ||
        (starts_with_ci(line, i, "rem") && (i + 3 == n || line[i + 3] == ' ' || line[i + 3] == '\t'))) {
        push_token(out, i, n - i, TokenKind::Comment);
        return state;
    }
    // :label
    if (line[i] == ':') {
        push_token(out, i, n - i, TokenKind::Function);
        return state;
    }

    static const FastWordTable kBatchWords = []() {
        FastWordTable t;
        t.build(true,
                "echo set setlocal endlocal call start cd pushd popd mkdir md rmdir rd del erase "
                "copy xcopy robocopy move ren rename type cls pause title color path prompt shift "
                "not exist defined equ neq lss leq gtr geq",
                "if else for in do goto exit",
                "",
                "on off nul errorlevel");
        return t;
    }();

    while (i < n) {
        const char c = line[i];
        if (c == ' ' || c == '\t') { ++i; continue; }
        if (c == '@') { push_token(out, i, 1, TokenKind::Preprocessor); ++i; continue; }
        if (c == '"') {
            const size_t end = scan_quoted_string(line, i, '"');
            push_token(out, i, end - i, TokenKind::String);
            i = end;
            continue;
        }
        // %VAR% or %1 or %%i or !VAR!
        if (c == '%' || c == '!') {
            size_t j = i + 1;
            if (c == '%' && j < n && line[j] == '%') {
                j += (j + 1 < n) ? 2 : 1;
                push_token(out, i, j - i, TokenKind::Variable);
                i = j;
                continue;
            }
            if (c == '%' && j < n && (is_digit(line[j]) || line[j] == '*' || line[j] == '~')) {
                ++j;
                while (j < n && (is_ident_char(line[j]) || line[j] == '~')) ++j;
                push_token(out, i, j - i, TokenKind::Variable);
                i = j;
                continue;
            }
            const size_t close = line.find(c, j);
            if (close != std::string_view::npos && close > j) {
                push_token(out, i, close + 1 - i, TokenKind::Variable);
                i = close + 1;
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
            const TokenKind kind = kBatchWords.lookup(line.substr(i, j - i));
            push_token(out, i, j - i, kind);
            i = j;
            continue;
        }
        if (is_operator_char(c)) { push_token(out, i, 1, TokenKind::Operator); ++i; continue; }
        if (is_punct_char(c)) { push_token(out, i, 1, TokenKind::Punctuation); ++i; continue; }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

LineState tokenize_git_formats(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t ws = 0;
    while (ws < n && (line[ws] == ' ' || line[ws] == '\t')) ++ws;
    if (ws >= n) return state;

    if (line[ws] == '#') {
        push_token(out, ws, n - ws, TokenKind::Comment);
        return state;
    }
    if (line[ws] == '[') {
        push_token(out, ws, n - ws, TokenKind::Heading);
        return state;
    }

    // Check rebase verbs at start of line
    size_t j = ws;
    while (j < n && is_ident_char(line[j])) ++j;
    const std::string_view first = line.substr(ws, j - ws);
    if (first == "pick" || first == "reword" || first == "edit" || first == "squash" ||
        first == "fixup" || first == "drop" || first == "exec" || first == "break" ||
        first == "label" || first == "reset" || first == "merge") {
        push_token(out, ws, j - ws, TokenKind::Keyword);
        size_t k = j;
        while (k < n && line[k] == ' ') ++k;
        size_t h = k;
        while (h < n && is_hex_digit(line[h])) ++h;
        if (h > k + 3) {
            push_token(out, k, h - k, TokenKind::Number);
            if (h < n) push_token(out, h, n - h, TokenKind::Plain);
        } else if (k < n) {
            push_token(out, k, n - k, TokenKind::Plain);
        }
        return state;
    }

    // key = value (.gitconfig)
    const size_t eq = line.find('=', ws);
    if (eq != std::string_view::npos) {
        push_token(out, ws, eq - ws, TokenKind::Attribute);
        push_token(out, eq, 1, TokenKind::Operator);
        if (eq + 1 < n) push_token(out, eq + 1, n - (eq + 1), TokenKind::String);
        return state;
    }

    // .gitignore patterns
    size_t i = ws;
    if (line[i] == '!') { push_token(out, i, 1, TokenKind::Keyword); ++i; }
    while (i < n) {
        if (line[i] == '*' || line[i] == '?') push_token(out, i, 1, TokenKind::Operator);
        else if (line[i] == '/') push_token(out, i, 1, TokenKind::Punctuation);
        else push_token(out, i, 1, TokenKind::String);
        ++i;
    }
    return state;
}

LineState tokenize_latex(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t i = 0;
    while (i < n) {
        const char c = line[i];
        if (c == '%') {
            push_token(out, i, n - i, TokenKind::Comment);
            return state;
        }
        if (c == '\\') {
            size_t j = i + 1;
            if (j < n && is_ident_start(line[j])) {
                while (j < n && (std::isalpha(static_cast<unsigned char>(line[j])) != 0 || line[j] == '*')) ++j;
            } else if (j < n) {
                ++j;
            }
            const std::string_view cmd = line.substr(i, j - i);
            TokenKind kind = TokenKind::Function;
            if (cmd == "\\begin" || cmd == "\\end" || cmd == "\\documentclass" ||
                cmd == "\\usepackage" || cmd == "\\section" || cmd == "\\subsection" ||
                cmd == "\\chapter" || cmd == "\\title") {
                kind = TokenKind::Keyword;
            }
            push_token(out, i, j - i, kind);
            i = j;
            continue;
        }
        if (c == '$') {
            const bool dbl = (i + 1 < n && line[i + 1] == '$');
            size_t j = i + (dbl ? 2 : 1);
            const size_t close = dbl ? line.find("$$", j) : line.find('$', j);
            const size_t end = (close == std::string_view::npos) ? n : close + (dbl ? 2 : 1);
            push_token(out, i, end - i, TokenKind::Number);
            i = end;
            continue;
        }
        if (c == '{' || c == '}' || c == '[' || c == ']') {
            push_token(out, i, 1, TokenKind::Punctuation);
            ++i;
            continue;
        }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

LineState tokenize_makefile(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t ws = 0;
    while (ws < n && (line[ws] == ' ' || line[ws] == '\t')) ++ws;
    if (ws >= n) return state;

    if (line[ws] == '#') {
        push_token(out, ws, n - ws, TokenKind::Comment);
        return state;
    }

    // Target rule at column 0: `target: deps`
    if (ws == 0 && line[0] != '\t') {
        const size_t colon = line.find(':');
        const size_t eq = line.find('=');
        if (colon != std::string_view::npos && (eq == std::string_view::npos || colon < eq)) {
            const TokenKind tk = (line[0] == '.') ? TokenKind::Preprocessor : TokenKind::Function;
            push_token(out, 0, colon, tk);
            push_token(out, colon, 1, TokenKind::Punctuation);
            size_t i = colon + 1;
            while (i < n) {
                if (line[i] == '#') { push_token(out, i, n - i, TokenKind::Comment); return state; }
                if (line[i] == '$' && i + 1 < n && (line[i + 1] == '(' || line[i + 1] == '{')) {
                    const char close = (line[i + 1] == '(') ? ')' : '}';
                    const size_t end = line.find(close, i + 2);
                    const size_t to = (end == std::string_view::npos) ? n : end + 1;
                    push_token(out, i, to - i, TokenKind::Variable);
                    i = to;
                    continue;
                }
                push_token(out, i, 1, TokenKind::Plain);
                ++i;
            }
            return state;
        }
    }

    size_t i = ws;
    while (i < n) {
        const char c = line[i];
        if (c == ' ' || c == '\t') { ++i; continue; }
        if (c == '#') { push_token(out, i, n - i, TokenKind::Comment); return state; }
        if (c == '$' && i + 1 < n) {
            if (line[i + 1] == '(' || line[i + 1] == '{') {
                const char close = (line[i + 1] == '(') ? ')' : '}';
                const size_t end = line.find(close, i + 2);
                const size_t to = (end == std::string_view::npos) ? n : end + 1;
                push_token(out, i, to - i, TokenKind::Variable);
                i = to;
                continue;
            }
            push_token(out, i, 2, TokenKind::Variable);
            i += 2;
            continue;
        }
        if (c == '"' || c == '\'') {
            const size_t end = scan_quoted_string(line, i, c);
            push_token(out, i, end - i, TokenKind::String);
            i = end;
            continue;
        }
        if (is_ident_start(c)) {
            size_t j = i + 1;
            while (j < n && (is_ident_char(line[j]) || line[j] == '-')) ++j;
            const std::string_view w = line.substr(i, j - i);
            TokenKind kind = TokenKind::Plain;
            if (w == "ifeq" || w == "ifneq" || w == "ifdef" || w == "ifndef" ||
                w == "else" || w == "endif") {
                kind = TokenKind::ControlFlow;
            } else if (w == "include" || w == "export" || w == "override" || w == "define" || w == "endef") {
                kind = TokenKind::Keyword;
            } else if (next_non_ws_is(line, j, '=') || next_non_ws_is(line, j, ':') ||
                       next_non_ws_is(line, j, '?') || next_non_ws_is(line, j, '+')) {
                kind = TokenKind::Variable;
            }
            push_token(out, i, j - i, kind);
            i = j;
            continue;
        }
        if (is_operator_char(c)) { push_token(out, i, 1, TokenKind::Operator); ++i; continue; }
        if (is_punct_char(c)) { push_token(out, i, 1, TokenKind::Punctuation); ++i; continue; }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

LineState tokenize_regex(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t i = 0;
    while (i < n) {
        const char c = line[i];
        if (c == '\\' && i + 1 < n) {
            push_token(out, i, 2, TokenKind::Constant);
            i += 2;
            continue;
        }
        if (c == '[') {
            size_t j = i + 1;
            if (j < n && line[j] == '^') ++j;
            if (j < n && line[j] == ']') ++j;
            while (j < n && line[j] != ']') {
                if (line[j] == '\\' && j + 1 < n) j += 2;
                else ++j;
            }
            if (j < n) ++j;
            push_token(out, i, j - i, TokenKind::String);
            i = j;
            continue;
        }
        if (c == '{') {
            const size_t close = line.find('}', i + 1);
            if (close != std::string_view::npos) {
                push_token(out, i, close + 1 - i, TokenKind::Number);
                i = close + 1;
                continue;
            }
        }
        if (c == '^' || c == '$') { push_token(out, i, 1, TokenKind::Keyword); ++i; continue; }
        if (c == '*' || c == '+' || c == '?' || c == '|') {
            push_token(out, i, 1, TokenKind::Operator);
            ++i;
            continue;
        }
        if (c == '(' || c == ')') {
            push_token(out, i, 1, TokenKind::Punctuation);
            if (c == '(' && i + 2 < n && line[i + 1] == '?' &&
                (line[i + 2] == ':' || line[i + 2] == '=' || line[i + 2] == '!' || line[i + 2] == '<')) {
                push_token(out, i + 1, 2, TokenKind::Type);
                i += 3;
                continue;
            }
            ++i;
            continue;
        }
        if (c == '.') { push_token(out, i, 1, TokenKind::Type); ++i; continue; }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

LineState tokenize_rst(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    if (n == 0) return state;

    // Heading underline ruler (===, ---, ~~~, ^^^, +++)
    if (n >= 3 && (line[0] == '=' || line[0] == '-' || line[0] == '~' ||
                   line[0] == '^' || line[0] == '+')) {
        bool all_same = true;
        for (char c : line) {
            if (c != line[0]) { all_same = false; break; }
        }
        if (all_same) {
            push_token(out, 0, n, TokenKind::Heading);
            return state;
        }
    }

    size_t ws = 0;
    while (ws < n && (line[ws] == ' ' || line[ws] == '\t')) ++ws;

    // Directive `.. directive::` or comment `.. text`
    if (starts_with_at(line, ws, ".. ")) {
        const size_t dcol = line.find("::", ws + 3);
        if (dcol != std::string_view::npos) {
            push_token(out, ws, dcol + 2 - ws, TokenKind::Keyword);
            if (dcol + 2 < n) push_token(out, dcol + 2, n - (dcol + 2), TokenKind::String);
            return state;
        }
        push_token(out, ws, n - ws, TokenKind::Comment);
        return state;
    }

    size_t i = ws;
    while (i < n) {
        if (starts_with_at(line, i, "``")) {
            const size_t close = line.find("``", i + 2);
            if (close != std::string_view::npos) {
                push_token(out, i, close + 2 - i, TokenKind::String);
                i = close + 2;
                continue;
            }
        }
        if (line[i] == ':' && i + 1 < n && is_ident_start(line[i + 1])) {
            const size_t close = line.find(':', i + 1);
            if (close != std::string_view::npos) {
                push_token(out, i, close + 1 - i, TokenKind::Attribute);
                i = close + 1;
                continue;
            }
        }
        if (line[i] == '*') {
            const size_t close = line.find('*', i + 1);
            if (close != std::string_view::npos && close > i + 1) {
                push_token(out, i, close + 1 - i, TokenKind::Constant);
                i = close + 1;
                continue;
            }
        }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

LineState tokenize_textile(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    if (n == 0) return state;

    // Headings h1. .. h6.
    if (n >= 3 && line[0] == 'h' && line[1] >= '1' && line[1] <= '6' && line[2] == '.') {
        push_token(out, 0, n, TokenKind::Heading);
        return state;
    }
    // Block tags bc., bq., p., pre.
    size_t i = 0;
    if (starts_with_at(line, 0, "bc.") || starts_with_at(line, 0, "bq.") ||
        starts_with_at(line, 0, "pre.") || starts_with_at(line, 0, "p.")) {
        const size_t dot = line.find('.');
        push_token(out, 0, dot + 1, TokenKind::Keyword);
        i = dot + 1;
    }
    while (i < n) {
        const char c = line[i];
        if (c == '@') {
            const size_t close = line.find('@', i + 1);
            if (close != std::string_view::npos) {
                push_token(out, i, close + 1 - i, TokenKind::String);
                i = close + 1;
                continue;
            }
        }
        if (c == '*') {
            const size_t close = line.find('*', i + 1);
            if (close != std::string_view::npos && close > i + 1) {
                push_token(out, i, close + 1 - i, TokenKind::Constant);
                i = close + 1;
                continue;
            }
        }
        if (c == '_') {
            const size_t close = line.find('_', i + 1);
            if (close != std::string_view::npos && close > i + 1) {
                push_token(out, i, close + 1 - i, TokenKind::Attribute);
                i = close + 1;
                continue;
            }
        }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

LineState tokenize_toml(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t i = 0;

    if (state.mode == LexMode::TripleDoubleString) {
        const size_t end = line.find("\"\"\"");
        if (end == std::string_view::npos) { push_token(out, 0, n, TokenKind::String); return state; }
        push_token(out, 0, end + 3, TokenKind::String);
        i = end + 3;
        state = LineState{};
    }

    while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
    if (i >= n) return state;

    if (line[i] == '#') {
        push_token(out, i, n - i, TokenKind::Comment);
        return state;
    }
    if (line[i] == '[') {
        const size_t close = line.rfind(']');
        const size_t end = (close == std::string_view::npos) ? n : close + 1;
        push_token(out, i, end - i, TokenKind::Heading);
        i = end;
    }

    bool seen_eq = false;
    while (i < n) {
        const char c = line[i];
        if (c == ' ' || c == '\t') { ++i; continue; }
        if (c == '#') { push_token(out, i, n - i, TokenKind::Comment); return state; }
        if (c == '=') { push_token(out, i, 1, TokenKind::Operator); seen_eq = true; ++i; continue; }
        if (starts_with_at(line, i, "\"\"\"")) {
            const size_t end = line.find("\"\"\"", i + 3);
            if (end == std::string_view::npos) {
                push_token(out, i, n - i, TokenKind::String);
                state.mode = LexMode::TripleDoubleString;
                return state;
            }
            push_token(out, i, end + 3 - i, TokenKind::String);
            i = end + 3;
            continue;
        }
        if (c == '"' || c == '\'') {
            const size_t end = scan_quoted_string(line, i, c);
            push_token(out, i, end - i, seen_eq ? TokenKind::String : TokenKind::Attribute);
            i = end;
            continue;
        }
        if (seen_eq && (is_digit(c) || (c == '-' && i + 1 < n && is_digit(line[i + 1])))) {
            size_t j = i;
            if (c == '-') ++j;
            while (j < n && (is_digit(line[j]) || line[j] == '-' || line[j] == ':' ||
                             line[j] == 'T' || line[j] == 'Z' || line[j] == '.' ||
                             line[j] == '_' || line[j] == 'x' || is_hex_digit(line[j]))) {
                ++j;
            }
            push_token(out, i, j - i, TokenKind::Number);
            i = j;
            continue;
        }
        if (is_ident_start(c)) {
            size_t j = i + 1;
            while (j < n && (is_ident_char(line[j]) || line[j] == '-')) ++j;
            const std::string_view w = line.substr(i, j - i);
            TokenKind kind = seen_eq ? TokenKind::Plain : TokenKind::Attribute;
            if (seen_eq && (w == "true" || w == "false" || w == "inf" || w == "nan")) {
                kind = TokenKind::Constant;
            }
            push_token(out, i, j - i, kind);
            i = j;
            continue;
        }
        if (is_punct_char(c)) { push_token(out, i, 1, TokenKind::Punctuation); ++i; continue; }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

LineState tokenize_yaml(std::string_view line, LineState state, std::vector<Token>& out) {
    const size_t n = line.size();
    size_t i = 0;
    while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
    if (i >= n) return state;

    if (line[i] == '#') {
        push_token(out, i, n - i, TokenKind::Comment);
        return state;
    }
    if ((n == 3 && (line == "---" || line == "...")) ||
        starts_with_at(line, i, "--- ") || starts_with_at(line, i, "... ")) {
        push_token(out, i, 3, TokenKind::Preprocessor);
        i += 3;
    }
    if (i < n && line[i] == '-' && (i + 1 == n || line[i + 1] == ' ')) {
        push_token(out, i, 1, TokenKind::Operator);
        ++i;
        while (i < n && line[i] == ' ') ++i;
    }

    // Check for `key:`
    size_t colon = std::string_view::npos;
    for (size_t k = i; k < n; ++k) {
        if (line[k] == '"' || line[k] == '\'' || line[k] == '#') break;
        if (line[k] == ':' && (k + 1 == n || line[k + 1] == ' ' || line[k + 1] == '\t')) {
            colon = k;
            break;
        }
    }
    if (colon != std::string_view::npos) {
        push_token(out, i, colon - i, TokenKind::Attribute);
        push_token(out, colon, 1, TokenKind::Punctuation);
        i = colon + 1;
    }

    while (i < n) {
        const char c = line[i];
        if (c == ' ' || c == '\t') { ++i; continue; }
        if (c == '#') { push_token(out, i, n - i, TokenKind::Comment); return state; }
        if (c == '"' || c == '\'') {
            const size_t end = scan_quoted_string(line, i, c);
            push_token(out, i, end - i, TokenKind::String);
            i = end;
            continue;
        }
        if ((c == '&' || c == '*') && i + 1 < n && is_ident_start(line[i + 1])) {
            size_t j = i + 2;
            while (j < n && (is_ident_char(line[j]) || line[j] == '-')) ++j;
            push_token(out, i, j - i, TokenKind::Variable);
            i = j;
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
            while (j < n && (is_ident_char(line[j]) || line[j] == '-' || line[j] == '.' || line[j] == '/')) ++j;
            const std::string_view w = line.substr(i, j - i);
            TokenKind kind = TokenKind::String;
            if (w == "true" || w == "false" || w == "null" || w == "yes" || w == "no" ||
                w == "True" || w == "False" || w == "Null" || w == "~") {
                kind = TokenKind::Constant;
            }
            push_token(out, i, j - i, kind);
            i = j;
            continue;
        }
        if (is_punct_char(c)) { push_token(out, i, 1, TokenKind::Punctuation); ++i; continue; }
        push_token(out, i, 1, TokenKind::Plain);
        ++i;
    }
    return state;
}

} // namespace

// ---------------------------------------------------------------------------
// Public Language Registry & Metadata Helpers
// ---------------------------------------------------------------------------

std::span<const LanguageId> all_languages() noexcept {
    return kSortedLanguages;
}

LanguageId detect_language(std::string_view filename_or_path) {
    static const std::unordered_map<std::string, LanguageId> kExtMap = []() {
        std::unordered_map<std::string, LanguageId> m;
        for (const auto& def : kLanguageDefs) {
            size_t i = 0;
            const std::string_view exts = def.extensions;
            while (i < exts.size()) {
                while (i < exts.size() && exts[i] == ' ') ++i;
                const size_t start = i;
                while (i < exts.size() && exts[i] != ' ') ++i;
                if (i > start) {
                    m.emplace(std::string(exts.substr(start, i - start)), def.id);
                }
            }
        }
        return m;
    }();

    const size_t sep = filename_or_path.find_last_of("/\\");
    const std::string_view base = (sep == std::string_view::npos)
                                      ? filename_or_path
                                      : filename_or_path.substr(sep + 1);
    const std::string base_lower = to_lower_copy(base);

    // 1. Exact filename match (CMakeLists.txt, Makefile, Gemfile, .gitignore, COMMIT_EDITMSG, etc.)
    if (auto it = kExtMap.find(base_lower); it != kExtMap.end()) {
        return it->second;
    }

    // 2. Extension match
    const size_t dot = base_lower.find_last_of('.');
    if (dot != std::string::npos) {
        if (auto it = kExtMap.find(base_lower.substr(dot)); it != kExtMap.end()) {
            return it->second;
        }
    }

    return LanguageId::PlainText;
}

std::string_view language_name(LanguageId lang) noexcept {
    return get_def(lang).name;
}

std::string_view language_line_comment(LanguageId lang) noexcept {
    return get_def(lang).line_comment;
}

std::string_view language_extensions(LanguageId lang) noexcept {
    return get_def(lang).extensions;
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

    const LanguageDef& def = get_def(lang);
    switch (def.tokenizer) {
        case TokenizerKind::Generic:
            return tokenize_generic(def, get_word_table(lang), line, in_state, out_tokens);
        case TokenizerKind::Json:
            return tokenize_json(line, in_state, out_tokens);
        case TokenizerKind::Markdown:
            return tokenize_markdown(line, in_state, out_tokens);
        case TokenizerKind::Html:
        case TokenizerKind::Xml:
            return tokenize_markup(line, in_state, out_tokens, LanguageId::PlainText, false, false);
        case TokenizerKind::Dtd:
            return tokenize_markup(line, in_state, out_tokens, LanguageId::PlainText, false, true);
        case TokenizerKind::Asp:
            return tokenize_markup(line, in_state, out_tokens, LanguageId::Asp, true, false);
        case TokenizerKind::Rails:
            if (in_state.mode == LexMode::Normal && line.find('<') == std::string_view::npos) {
                return tokenize_generic(def, get_word_table(LanguageId::Rails),
                                        line, in_state, out_tokens);
            }
            return tokenize_markup(line, in_state, out_tokens, LanguageId::Rails, true, false);
        case TokenizerKind::Css:
            return tokenize_css(line, in_state, out_tokens);
        case TokenizerKind::Diff:
            return tokenize_diff(line, in_state, out_tokens);
        case TokenizerKind::BatchFile:
            return tokenize_batch(line, in_state, out_tokens);
        case TokenizerKind::GitFormats:
            return tokenize_git_formats(line, in_state, out_tokens);
        case TokenizerKind::LaTeX:
            return tokenize_latex(line, in_state, out_tokens);
        case TokenizerKind::Makefile:
            return tokenize_makefile(line, in_state, out_tokens);
        case TokenizerKind::Php:
            return tokenize_php(line, in_state, out_tokens);
        case TokenizerKind::Regex:
            return tokenize_regex(line, in_state, out_tokens);
        case TokenizerKind::RestructuredText:
            return tokenize_rst(line, in_state, out_tokens);
        case TokenizerKind::Textile:
            return tokenize_textile(line, in_state, out_tokens);
        case TokenizerKind::Toml:
            return tokenize_toml(line, in_state, out_tokens);
        case TokenizerKind::Yaml:
            return tokenize_yaml(line, in_state, out_tokens);
        case TokenizerKind::PlainText:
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
