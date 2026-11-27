#pragma once

#include "lotion/renderer.hpp"
#include "lotion/syntax.hpp"

#include <array>
#include <cstdint>
#include <string_view>

namespace lotion {

// Color helper utilities complementing renderer.hpp's Color.
constexpr Color color_lerp(Color c1, Color c2, float t) noexcept {
    const float clamped = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    const auto mix = [clamped](uint8_t a_val, uint8_t b_val) -> uint8_t {
        return static_cast<uint8_t>(static_cast<float>(a_val) +
                                    (static_cast<float>(b_val) - static_cast<float>(a_val)) * clamped + 0.5f);
    };
    return Color{mix(c1.r, c2.r), mix(c1.g, c2.g), mix(c1.b, c2.b), mix(c1.a, c2.a)};
}

enum class ThemeVariant : uint8_t {
    TokyoNight = 0,
    TokyoNightStorm = 1,
    TokyoNightMoon = 2,
};

struct SyntaxColors {
    Color plain;
    Color keyword;
    Color control_flow;
    Color type;
    Color function;
    Color string_lit;
    Color number;
    Color comment;
    Color op;
    Color preprocessor;
    Color variable;
    Color constant;
    Color punctuation;
    Color tag;
    Color attribute;
    Color heading;
};

struct UiChromeColors {
    // Core surfaces
    Color editor_bg;
    Color chrome_bg;          // Titlebar, tabbar, sidebar, statusbar
    Color panel_bg;           // Floating overlays (Command Palette, Find/Replace)
    Color active_line_bg;     // Current editor line highlight
    Color hover_bg;           // General hover surface
    Color border;             // Crisp 1px primary border
    Color border_subtle;      // Hairline separators & dividers
    Color border_focused;     // Focused overlay / input accent border

    // Foregrounds
    Color fg_primary;
    Color fg_secondary;
    Color fg_muted;

    // Accents
    Color accent_blue;
    Color accent_magenta;
    Color accent_cyan;
    Color accent_green;
    Color accent_orange;
    Color accent_yellow;
    Color accent_red;
    Color accent_teal;

    // Gutter & code guides
    Color gutter_bg;
    Color gutter_fg;
    Color gutter_active_fg;
    Color gutter_separator;
    Color indent_guide;
    Color indent_guide_active;

    // Selections, carets, brackets, search
    Color selection_bg;
    Color selection_inactive_bg;
    Color caret_primary;
    Color caret_secondary;
    Color bracket_match_bg;
    Color bracket_match_border;
    Color search_match_bg;
    Color search_match_border;
    Color search_current_bg;
    Color search_current_border;

    // Tab bar
    Color tab_bar_bg;
    Color tab_active_bg;
    Color tab_inactive_bg;
    Color tab_hover_bg;
    Color tab_active_fg;
    Color tab_inactive_fg;
    Color tab_indicator;
    Color tab_modified_dot;
    Color tab_close_hover_bg;

    // Sidebar / file explorer
    Color sidebar_bg;
    Color sidebar_header_fg;
    Color sidebar_item_fg;
    Color sidebar_item_hover_bg;
    Color sidebar_item_active_bg;
    Color sidebar_item_active_fg;
    Color sidebar_folder_fg;

    // Minimap
    Color minimap_bg;
    Color minimap_viewport_bg;
    Color minimap_viewport_hover_bg;
    Color minimap_viewport_border;
    Color minimap_active_line;

    // Floating Command Palette & Quick Open
    Color palette_bg;
    Color palette_input_bg;
    Color palette_selected_bg;
    Color palette_hover_bg;
    Color palette_match_fg;
    Color palette_shortcut_bg;
    Color palette_shortcut_fg;
    Color palette_backdrop;
    Color palette_shadow;

    // Find & Replace overlay
    Color find_bg;
    Color find_input_bg;
    Color find_pill_bg;
    Color find_pill_active_bg;
    Color find_pill_active_fg;
    Color find_no_match_fg;

    // Status bar
    Color status_bg;
    Color status_fg;
    Color status_muted_fg;
    Color status_pill_bg;
    Color status_pill_fg;
    Color status_mode_bg;
    Color status_mode_fg;

    // Scrollbars
    Color scrollbar_track;
    Color scrollbar_thumb;
    Color scrollbar_thumb_hover;
};

struct Theme {
    ThemeVariant variant = ThemeVariant::TokyoNight;
    std::string_view name;
    std::string_view id;
    UiChromeColors ui{};
    SyntaxColors syntax{};
};

// Retrieve one of the built-in Tokyo Night theme variants.
const Theme& get_theme(ThemeVariant variant) noexcept;
const Theme& get_default_theme() noexcept;
ThemeVariant next_theme_variant(ThemeVariant current) noexcept;
std::string_view theme_variant_name(ThemeVariant variant) noexcept;
ThemeVariant parse_theme_variant(std::string_view name) noexcept;

// File extension / language accent color for tabs and sidebar badges.
Color language_accent_color(const Theme& theme, std::string_view ext_or_lang) noexcept;
Color language_accent_color(const Theme& theme, LanguageId lang) noexcept;

// Map TokenKind to its Tokyo Night syntax color and font style.
Color syntax_color(const Theme& theme, TokenKind kind) noexcept;
FontStyle syntax_font_style(TokenKind kind) noexcept;

} // namespace lotion
