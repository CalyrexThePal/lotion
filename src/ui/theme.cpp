#include "lotion/theme.hpp"

#include <cctype>
#include <string>

namespace lotion {

namespace {

constexpr Theme make_tokyo_night() noexcept {
    Theme t{};
    t.variant = ThemeVariant::TokyoNight;
    t.name = "Tokyo Night";
    t.id = "tokyo-night";

    constexpr auto editor_bg = Color::from_hex(0x1a1b26);
    constexpr auto chrome_bg = Color::from_hex(0x16161e);
    constexpr auto panel_bg = Color::from_hex(0x1f2335);
    constexpr auto active_line = Color::from_hex(0x292e42);
    constexpr auto fg_primary = Color::from_hex(0xc0caf5);
    constexpr auto fg_secondary = Color::from_hex(0xa9b1d6);
    constexpr auto fg_muted = Color::from_hex(0x565f89);
    constexpr auto gutter_fg = Color::from_hex(0x3b4261);

    constexpr auto blue = Color::from_hex(0x7aa2f7);
    constexpr auto magenta = Color::from_hex(0xbb9af7);
    constexpr auto cyan = Color::from_hex(0x7dcfff);
    constexpr auto green = Color::from_hex(0x9ece6a);
    constexpr auto orange = Color::from_hex(0xff9e64);
    constexpr auto yellow = Color::from_hex(0xe0af68);
    constexpr auto red = Color::from_hex(0xf7768e);
    constexpr auto teal = Color::from_hex(0x73daca);
    constexpr auto sky = Color::from_hex(0x89ddff);

    t.ui.editor_bg = editor_bg;
    t.ui.chrome_bg = chrome_bg;
    t.ui.panel_bg = panel_bg;
    t.ui.active_line_bg = active_line;
    t.ui.hover_bg = Color::from_hex(0x292e42);
    t.ui.border = Color::from_hex(0x101014);
    t.ui.border_subtle = Color::from_hex(0x24283b);
    t.ui.border_focused = blue;

    t.ui.fg_primary = fg_primary;
    t.ui.fg_secondary = fg_secondary;
    t.ui.fg_muted = fg_muted;

    t.ui.accent_blue = blue;
    t.ui.accent_magenta = magenta;
    t.ui.accent_cyan = cyan;
    t.ui.accent_green = green;
    t.ui.accent_orange = orange;
    t.ui.accent_yellow = yellow;
    t.ui.accent_red = red;
    t.ui.accent_teal = teal;

    t.ui.gutter_bg = editor_bg;
    t.ui.gutter_fg = gutter_fg;
    t.ui.gutter_active_fg = blue;
    t.ui.gutter_separator = Color::from_hex(0x232637);
    t.ui.indent_guide = Color::from_hex(0x23273a);
    t.ui.indent_guide_active = Color::from_hex(0x3b4261);

    t.ui.selection_bg = Color::from_hex(0x33467c, 195);
    t.ui.selection_inactive_bg = Color::from_hex(0x283457, 145);
    t.ui.caret_primary = fg_primary;
    t.ui.caret_secondary = magenta;
    t.ui.bracket_match_bg = Color::from_hex(0x3b4261, 120);
    t.ui.bracket_match_border = blue.with_alpha(210);
    t.ui.search_match_bg = Color::from_hex(0x3d59a1, 115);
    t.ui.search_match_border = blue.with_alpha(180);
    t.ui.search_current_bg = orange.with_alpha(95);
    t.ui.search_current_border = orange;

    t.ui.tab_bar_bg = chrome_bg;
    t.ui.tab_active_bg = editor_bg;
    t.ui.tab_inactive_bg = chrome_bg;
    t.ui.tab_hover_bg = Color::from_hex(0x1f2130);
    t.ui.tab_active_fg = fg_primary;
    t.ui.tab_inactive_fg = fg_muted;
    t.ui.tab_indicator = blue;
    t.ui.tab_modified_dot = yellow;
    t.ui.tab_close_hover_bg = Color::from_hex(0x3b4261, 165);

    t.ui.sidebar_bg = chrome_bg;
    t.ui.sidebar_header_fg = fg_muted;
    t.ui.sidebar_item_fg = fg_secondary;
    t.ui.sidebar_item_hover_bg = Color::from_hex(0x1f2335);
    t.ui.sidebar_item_active_bg = Color::from_hex(0x283457, 175);
    t.ui.sidebar_item_active_fg = fg_primary;
    t.ui.sidebar_folder_fg = blue;

    t.ui.minimap_bg = Color::from_hex(0x181924);
    t.ui.minimap_viewport_bg = blue.with_alpha(28);
    t.ui.minimap_viewport_hover_bg = blue.with_alpha(48);
    t.ui.minimap_viewport_border = blue.with_alpha(84);
    t.ui.minimap_active_line = active_line.with_alpha(200);

    t.ui.palette_bg = panel_bg;
    t.ui.palette_input_bg = Color::from_hex(0x16161e);
    t.ui.palette_selected_bg = Color::from_hex(0x283457);
    t.ui.palette_hover_bg = Color::from_hex(0x24283b);
    t.ui.palette_match_fg = cyan;
    t.ui.palette_shortcut_bg = Color::from_hex(0x16161e);
    t.ui.palette_shortcut_fg = fg_secondary;
    t.ui.palette_backdrop = Color::from_hex(0x0b0c12, 125);
    t.ui.palette_shadow = Color::from_hex(0x08090e, 185);

    t.ui.find_bg = panel_bg;
    t.ui.find_input_bg = Color::from_hex(0x16161e);
    t.ui.find_pill_bg = Color::from_hex(0x292e42);
    t.ui.find_pill_active_bg = blue.with_alpha(55);
    t.ui.find_pill_active_fg = blue;
    t.ui.find_no_match_fg = red;

    t.ui.status_bg = chrome_bg;
    t.ui.status_fg = fg_secondary;
    t.ui.status_muted_fg = fg_muted;
    t.ui.status_pill_bg = blue;
    t.ui.status_pill_fg = Color::from_hex(0x15161e);
    t.ui.status_mode_bg = Color::from_hex(0x24283b);
    t.ui.status_mode_fg = cyan;

    t.ui.scrollbar_track = Color{0, 0, 0, 0};
    t.ui.scrollbar_thumb = Color::from_hex(0x3b4261, 145);
    t.ui.scrollbar_thumb_hover = Color::from_hex(0x565f89, 210);

    // Syntax colors (Tokyo Night)
    t.syntax.plain = fg_primary;
    t.syntax.keyword = magenta;
    t.syntax.control_flow = magenta;
    t.syntax.type = cyan;
    t.syntax.function = blue;
    t.syntax.string_lit = green;
    t.syntax.number = orange;
    t.syntax.comment = fg_muted;
    t.syntax.op = sky;
    t.syntax.preprocessor = teal;
    t.syntax.variable = fg_primary;
    t.syntax.constant = orange;
    t.syntax.punctuation = fg_secondary;
    t.syntax.tag = red;
    t.syntax.attribute = yellow;
    t.syntax.heading = blue;

    return t;
}

constexpr Theme make_tokyo_night_storm() noexcept {
    Theme t = make_tokyo_night();
    t.variant = ThemeVariant::TokyoNightStorm;
    t.name = "Tokyo Night Storm";
    t.id = "tokyo-night-storm";

    constexpr auto editor_bg = Color::from_hex(0x24283b);
    constexpr auto chrome_bg = Color::from_hex(0x1f2335);
    constexpr auto panel_bg = Color::from_hex(0x292e42);
    constexpr auto active_line = Color::from_hex(0x2f354d);

    t.ui.editor_bg = editor_bg;
    t.ui.chrome_bg = chrome_bg;
    t.ui.panel_bg = panel_bg;
    t.ui.active_line_bg = active_line;
    t.ui.hover_bg = Color::from_hex(0x323852);
    t.ui.border = Color::from_hex(0x1b1e2e);
    t.ui.border_subtle = Color::from_hex(0x2e344d);

    t.ui.gutter_bg = editor_bg;
    t.ui.gutter_fg = Color::from_hex(0x414868);
    t.ui.gutter_separator = Color::from_hex(0x2c3147);
    t.ui.indent_guide = Color::from_hex(0x2e334a);
    t.ui.indent_guide_active = Color::from_hex(0x4a5278);

    t.ui.selection_bg = Color::from_hex(0x364a82, 200);
    t.ui.selection_inactive_bg = Color::from_hex(0x2e3c64, 150);

    t.ui.tab_bar_bg = chrome_bg;
    t.ui.tab_active_bg = editor_bg;
    t.ui.tab_inactive_bg = chrome_bg;
    t.ui.tab_hover_bg = Color::from_hex(0x272c42);

    t.ui.sidebar_bg = chrome_bg;
    t.ui.sidebar_item_hover_bg = Color::from_hex(0x282d44);
    t.ui.sidebar_item_active_bg = Color::from_hex(0x364a82, 175);

    t.ui.minimap_bg = Color::from_hex(0x212536);
    t.ui.minimap_active_line = active_line.with_alpha(200);

    t.ui.palette_bg = panel_bg;
    t.ui.palette_input_bg = chrome_bg;
    t.ui.palette_selected_bg = Color::from_hex(0x364a82);
    t.ui.palette_hover_bg = Color::from_hex(0x2f354d);
    t.ui.palette_shortcut_bg = chrome_bg;

    t.ui.find_bg = panel_bg;
    t.ui.find_input_bg = chrome_bg;
    t.ui.find_pill_bg = Color::from_hex(0x323852);

    t.ui.status_bg = chrome_bg;
    t.ui.status_mode_bg = Color::from_hex(0x2d334c);

    t.ui.scrollbar_thumb = Color::from_hex(0x464e70, 155);
    t.ui.scrollbar_thumb_hover = Color::from_hex(0x5f6a96, 215);

    return t;
}

constexpr Theme make_tokyo_night_moon() noexcept {
    Theme t{};
    t.variant = ThemeVariant::TokyoNightMoon;
    t.name = "Tokyo Night Moon";
    t.id = "tokyo-night-moon";

    constexpr auto editor_bg = Color::from_hex(0x222436);
    constexpr auto chrome_bg = Color::from_hex(0x1e2030);
    constexpr auto panel_bg = Color::from_hex(0x2f334d);
    constexpr auto active_line = Color::from_hex(0x2f334d);
    constexpr auto fg_primary = Color::from_hex(0xc8d3f5);
    constexpr auto fg_secondary = Color::from_hex(0xb4c2f0);
    constexpr auto fg_muted = Color::from_hex(0x636da6);
    constexpr auto gutter_fg = Color::from_hex(0x444a73);

    constexpr auto blue = Color::from_hex(0x82aaff);
    constexpr auto magenta = Color::from_hex(0xc099ff);
    constexpr auto cyan = Color::from_hex(0x86e1fc);
    constexpr auto green = Color::from_hex(0xc3e88d);
    constexpr auto orange = Color::from_hex(0xff966c);
    constexpr auto yellow = Color::from_hex(0xffc777);
    constexpr auto red = Color::from_hex(0xff757f);
    constexpr auto teal = Color::from_hex(0x4fd6be);
    constexpr auto sky = Color::from_hex(0x89ddff);

    t.ui.editor_bg = editor_bg;
    t.ui.chrome_bg = chrome_bg;
    t.ui.panel_bg = panel_bg;
    t.ui.active_line_bg = active_line;
    t.ui.hover_bg = Color::from_hex(0x363b59);
    t.ui.border = Color::from_hex(0x191b29);
    t.ui.border_subtle = Color::from_hex(0x2f334d);
    t.ui.border_focused = blue;

    t.ui.fg_primary = fg_primary;
    t.ui.fg_secondary = fg_secondary;
    t.ui.fg_muted = fg_muted;

    t.ui.accent_blue = blue;
    t.ui.accent_magenta = magenta;
    t.ui.accent_cyan = cyan;
    t.ui.accent_green = green;
    t.ui.accent_orange = orange;
    t.ui.accent_yellow = yellow;
    t.ui.accent_red = red;
    t.ui.accent_teal = teal;

    t.ui.gutter_bg = editor_bg;
    t.ui.gutter_fg = gutter_fg;
    t.ui.gutter_active_fg = blue;
    t.ui.gutter_separator = Color::from_hex(0x2b2f48);
    t.ui.indent_guide = Color::from_hex(0x2d314a);
    t.ui.indent_guide_active = Color::from_hex(0x4a517d);

    t.ui.selection_bg = Color::from_hex(0x2d3f76, 205);
    t.ui.selection_inactive_bg = Color::from_hex(0x2d3f76, 130);
    t.ui.caret_primary = fg_primary;
    t.ui.caret_secondary = magenta;
    t.ui.bracket_match_bg = Color::from_hex(0x444a73, 125);
    t.ui.bracket_match_border = blue.with_alpha(205);
    t.ui.search_match_bg = Color::from_hex(0x3e68d7, 110);
    t.ui.search_match_border = blue.with_alpha(180);
    t.ui.search_current_bg = orange.with_alpha(95);
    t.ui.search_current_border = orange;

    t.ui.tab_bar_bg = chrome_bg;
    t.ui.tab_active_bg = editor_bg;
    t.ui.tab_inactive_bg = chrome_bg;
    t.ui.tab_hover_bg = Color::from_hex(0x26293f);
    t.ui.tab_active_fg = fg_primary;
    t.ui.tab_inactive_fg = fg_muted;
    t.ui.tab_indicator = blue;
    t.ui.tab_modified_dot = yellow;
    t.ui.tab_close_hover_bg = Color::from_hex(0x444a73, 165);

    t.ui.sidebar_bg = chrome_bg;
    t.ui.sidebar_header_fg = fg_muted;
    t.ui.sidebar_item_fg = fg_secondary;
    t.ui.sidebar_item_hover_bg = Color::from_hex(0x272a40);
    t.ui.sidebar_item_active_bg = Color::from_hex(0x2d3f76, 185);
    t.ui.sidebar_item_active_fg = fg_primary;
    t.ui.sidebar_folder_fg = blue;

    t.ui.minimap_bg = Color::from_hex(0x1f2132);
    t.ui.minimap_viewport_bg = blue.with_alpha(30);
    t.ui.minimap_viewport_hover_bg = blue.with_alpha(52);
    t.ui.minimap_viewport_border = blue.with_alpha(84);
    t.ui.minimap_active_line = active_line.with_alpha(200);

    t.ui.palette_bg = panel_bg;
    t.ui.palette_input_bg = chrome_bg;
    t.ui.palette_selected_bg = Color::from_hex(0x2d3f76);
    t.ui.palette_hover_bg = Color::from_hex(0x363b59);
    t.ui.palette_match_fg = cyan;
    t.ui.palette_shortcut_bg = chrome_bg;
    t.ui.palette_shortcut_fg = fg_secondary;
    t.ui.palette_backdrop = Color::from_hex(0x10121c, 125);
    t.ui.palette_shadow = Color::from_hex(0x0a0b12, 185);

    t.ui.find_bg = panel_bg;
    t.ui.find_input_bg = chrome_bg;
    t.ui.find_pill_bg = Color::from_hex(0x383d5c);
    t.ui.find_pill_active_bg = blue.with_alpha(60);
    t.ui.find_pill_active_fg = blue;
    t.ui.find_no_match_fg = red;

    t.ui.status_bg = chrome_bg;
    t.ui.status_fg = fg_secondary;
    t.ui.status_muted_fg = fg_muted;
    t.ui.status_pill_bg = magenta;
    t.ui.status_pill_fg = Color::from_hex(0x191b29);
    t.ui.status_mode_bg = Color::from_hex(0x2b2f4a);
    t.ui.status_mode_fg = cyan;

    t.ui.scrollbar_track = Color{0, 0, 0, 0};
    t.ui.scrollbar_thumb = Color::from_hex(0x444a73, 155);
    t.ui.scrollbar_thumb_hover = Color::from_hex(0x636da6, 215);

    // Syntax colors (Tokyo Night Moon)
    t.syntax.plain = fg_primary;
    t.syntax.keyword = magenta;
    t.syntax.control_flow = magenta;
    t.syntax.type = cyan;
    t.syntax.function = blue;
    t.syntax.string_lit = green;
    t.syntax.number = orange;
    t.syntax.comment = fg_muted;
    t.syntax.op = sky;
    t.syntax.preprocessor = teal;
    t.syntax.variable = fg_primary;
    t.syntax.constant = orange;
    t.syntax.punctuation = fg_secondary;
    t.syntax.tag = red;
    t.syntax.attribute = yellow;
    t.syntax.heading = blue;

    return t;
}

constexpr std::array<Theme, 3> kThemes = {
    make_tokyo_night(),
    make_tokyo_night_storm(),
    make_tokyo_night_moon(),
};

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

} // namespace

const Theme& get_theme(ThemeVariant variant) noexcept {
    const auto idx = static_cast<size_t>(variant);
    if (idx < kThemes.size()) {
        return kThemes[idx];
    }
    return kThemes[0];
}

const Theme& get_default_theme() noexcept {
    return kThemes[0];
}

ThemeVariant next_theme_variant(ThemeVariant current) noexcept {
    const auto next_idx = (static_cast<size_t>(current) + 1) % kThemes.size();
    return static_cast<ThemeVariant>(next_idx);
}

std::string_view theme_variant_name(ThemeVariant variant) noexcept {
    return get_theme(variant).name;
}

ThemeVariant parse_theme_variant(std::string_view name) noexcept {
    const std::string lower = to_lower_ascii(name);
    if (lower == "storm" || lower == "tokyo-night-storm" || lower == "tokyo night storm") {
        return ThemeVariant::TokyoNightStorm;
    }
    if (lower == "moon" || lower == "tokyo-night-moon" || lower == "tokyo night moon") {
        return ThemeVariant::TokyoNightMoon;
    }
    return ThemeVariant::TokyoNight;
}

Color language_accent_color(const Theme& theme, std::string_view ext_or_lang) noexcept {
    // First check exact filename/extension detection across all 51 languages
    const LanguageId detected = detect_language(ext_or_lang);
    if (detected != LanguageId::PlainText) {
        return language_accent_color(theme, detected);
    }

    // Fallback for display names or aliases passed directly
    const std::string key = to_lower_ascii(ext_or_lang);
    for (LanguageId lang : all_languages()) {
        if (to_lower_ascii(language_name(lang)) == key) {
            return language_accent_color(theme, lang);
        }
    }
    if (key == "cpp" || key == "c/c++") return theme.ui.accent_blue;
    if (key == "bash" || key == "shell") return theme.ui.accent_green;
    return theme.ui.fg_muted;
}

Color language_accent_color(const Theme& theme, LanguageId lang) noexcept {
    switch (lang) {
        // Blue family: C-like & typed systems / diagramming
        case LanguageId::C:
        case LanguageId::Cpp:
        case LanguageId::CSharp:
        case LanguageId::ActionScript:
        case LanguageId::D:
        case LanguageId::Pascal:
        case LanguageId::GraphvizDot:
            return theme.ui.accent_blue;

        // Cyan family: Go, TypeScript, CSS, SQL, R, Lua
        case LanguageId::Go:
        case LanguageId::TypeScript:
        case LanguageId::Css:
        case LanguageId::Sql:
        case LanguageId::R:
        case LanguageId::Lua:
            return theme.ui.accent_cyan;

        // Yellow family: Python, JavaScript, Groovy, Batch, Perl
        case LanguageId::Python:
        case LanguageId::JavaScript:
        case LanguageId::Groovy:
        case LanguageId::BatchFile:
        case LanguageId::Perl:
            return theme.ui.accent_yellow;

        // Orange family: Rust, Java, Objective-C, Matlab, OCaml, TOML, LaTeX
        case LanguageId::Rust:
        case LanguageId::Java:
        case LanguageId::ObjectiveC:
        case LanguageId::Matlab:
        case LanguageId::OCaml:
        case LanguageId::Toml:
        case LanguageId::LaTeX:
            return theme.ui.accent_orange;

        // Red family: HTML, XML, DTD, Ruby, Rails, Scala, Erlang, Diff
        case LanguageId::Html:
        case LanguageId::Xml:
        case LanguageId::Dtd:
        case LanguageId::Ruby:
        case LanguageId::Rails:
        case LanguageId::Scala:
        case LanguageId::Erlang:
        case LanguageId::Diff:
            return theme.ui.accent_red;

        // Green family: Shell, Makefile, Clojure, YAML, Git Formats
        case LanguageId::Shell:
        case LanguageId::Makefile:
        case LanguageId::Clojure:
        case LanguageId::Yaml:
        case LanguageId::GitFormats:
            return theme.ui.accent_green;

        // Magenta family: Markdown, Haskell, Lisp, PHP, Regex, RST, Textile, AppleScript
        case LanguageId::Markdown:
        case LanguageId::Haskell:
        case LanguageId::Lisp:
        case LanguageId::Php:
        case LanguageId::Regex:
        case LanguageId::RestructuredText:
        case LanguageId::Textile:
        case LanguageId::AppleScript:
            return theme.ui.accent_magenta;

        // Teal family: JSON, CMake, ASP, TCL
        case LanguageId::Json:
        case LanguageId::CMake:
        case LanguageId::Asp:
        case LanguageId::Tcl:
            return theme.ui.accent_teal;

        case LanguageId::PlainText:
        default:
            return theme.ui.fg_muted;
    }
}

Color syntax_color(const Theme& theme, TokenKind kind) noexcept {
    switch (kind) {
        case TokenKind::Plain:        return theme.syntax.plain;
        case TokenKind::Keyword:      return theme.syntax.keyword;
        case TokenKind::ControlFlow:  return theme.syntax.control_flow;
        case TokenKind::Type:         return theme.syntax.type;
        case TokenKind::Function:     return theme.syntax.function;
        case TokenKind::String:       return theme.syntax.string_lit;
        case TokenKind::Number:       return theme.syntax.number;
        case TokenKind::Comment:      return theme.syntax.comment;
        case TokenKind::Operator:     return theme.syntax.op;
        case TokenKind::Preprocessor: return theme.syntax.preprocessor;
        case TokenKind::Variable:     return theme.syntax.variable;
        case TokenKind::Constant:     return theme.syntax.constant;
        case TokenKind::Punctuation:  return theme.syntax.punctuation;
        case TokenKind::Tag:          return theme.syntax.tag;
        case TokenKind::Attribute:    return theme.syntax.attribute;
        case TokenKind::Heading:      return theme.syntax.heading;
        default:                      return theme.syntax.plain;
    }
}

FontStyle syntax_font_style(TokenKind kind) noexcept {
    switch (kind) {
        case TokenKind::Comment:     return FontStyle::Italic;
        case TokenKind::Heading:     return FontStyle::Bold;
        case TokenKind::ControlFlow: return FontStyle::Italic;
        default:                     return FontStyle::Regular;
    }
}

} // namespace lotion
