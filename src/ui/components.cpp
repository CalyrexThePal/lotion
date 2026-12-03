#include "lotion/editor_app.hpp"
#include "lotion/encoding.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace lotion {

namespace {

constexpr float kTabBarHeight = 38.0f;
constexpr float kStatusBarHeight = 26.0f;
constexpr float kMinimapWidth = 88.0f;
constexpr float kScrollbarThickness = 8.0f;
constexpr float kCodeLeftPad = 14.0f;
constexpr float kCodeTopPad = 8.0f;

// Draw a crisp vector 'X' close glyph centered in `rect`.
void draw_close_icon(Renderer& r, Rect rect, Color color, float size = 7.0f, float stroke = 1.35f) {
    const float cx = rect.x + rect.width * 0.5f;
    const float cy = rect.y + rect.height * 0.5f;
    const float half = size * 0.5f;
    r.draw_line(Point{cx - half, cy - half}, Point{cx + half, cy + half}, color, stroke);
    r.draw_line(Point{cx + half, cy - half}, Point{cx - half, cy + half}, color, stroke);
}

// Draw a crisp vector '+' glyph centered in `rect`.
void draw_plus_icon(Renderer& r, Rect rect, Color color, float size = 9.0f, float stroke = 1.5f) {
    const float cx = rect.x + rect.width * 0.5f;
    const float cy = rect.y + rect.height * 0.5f;
    const float half = size * 0.5f;
    r.draw_line(Point{cx - half, cy}, Point{cx + half, cy}, color, stroke);
    r.draw_line(Point{cx, cy - half}, Point{cx, cy + half}, color, stroke);
}

// Draw a crisp vector chevron (right, down, up, left) centered at (cx, cy).
void draw_chevron(Renderer& r, float cx, float cy, float radius, int dir, Color color, float stroke = 1.4f) {
    // dir: 0=right, 1=down, 2=up, 3=left
    if (dir == 0) {
        r.draw_line(Point{cx - radius * 0.45f, cy - radius}, Point{cx + radius * 0.55f, cy}, color, stroke);
        r.draw_line(Point{cx + radius * 0.55f, cy}, Point{cx - radius * 0.45f, cy + radius}, color, stroke);
    } else if (dir == 1) {
        r.draw_line(Point{cx - radius, cy - radius * 0.45f}, Point{cx, cy + radius * 0.55f}, color, stroke);
        r.draw_line(Point{cx, cy + radius * 0.55f}, Point{cx + radius, cy - radius * 0.45f}, color, stroke);
    } else if (dir == 2) {
        r.draw_line(Point{cx - radius, cy + radius * 0.45f}, Point{cx, cy - radius * 0.55f}, color, stroke);
        r.draw_line(Point{cx, cy - radius * 0.55f}, Point{cx + radius, cy + radius * 0.45f}, color, stroke);
    } else {
        r.draw_line(Point{cx + radius * 0.45f, cy - radius}, Point{cx - radius * 0.55f, cy}, color, stroke);
        r.draw_line(Point{cx - radius * 0.55f, cy}, Point{cx + radius * 0.45f, cy + radius}, color, stroke);
    }
}

// Draw a filled circle using draw_rounded_rect.
void draw_dot(Renderer& r, float cx, float cy, float diameter, Color color) {
    const float rad = diameter * 0.5f;
    r.draw_rounded_rect(Rect{cx - rad, cy - rad, diameter, diameter}, rad, color);
}

// Draw a crisp vector checkmark centered at (cx, cy) — renders cleanly on all OSes.
void draw_checkmark(Renderer& r, float cx, float cy, float size, Color color, float stroke = 1.75f) {
    const Point p0{cx - size * 0.42f, cy + size * 0.02f};
    const Point p1{cx - size * 0.10f, cy + size * 0.36f};
    const Point p2{cx + size * 0.46f, cy - size * 0.34f};
    r.draw_line(p0, p1, color, stroke);
    r.draw_line(p1, p2, color, stroke);
}

// Returns a vertically centered single-line rect for crisp cross-backend text placement.
Rect centered_text_rect(Rect container, float line_height, float pad_left = 0.0f, float pad_right = 0.0f) {
    const float y = container.y + std::floor((container.height - line_height) * 0.5f);
    const float w = std::max(0.0f, container.width - pad_left - pad_right);
    return Rect{container.x + pad_left, y, w, line_height};
}

// Expands hard tabs to spaces while building a byte-index -> expanded-byte-index map.
struct ExpandedLine {
    std::string text;
    std::vector<uint32_t> byte_map; // size == raw.size() + 1
};

ExpandedLine expand_line_tabs(std::string_view raw, int tab_size) {
    ExpandedLine out;
    const int safe_tab = std::max(1, tab_size);
    out.text.reserve(raw.size() + 16);
    out.byte_map.resize(raw.size() + 1, 0);

    size_t visual_col = 0;
    size_t i = 0;
    while (i < raw.size()) {
        out.byte_map[i] = static_cast<uint32_t>(out.text.size());
        const unsigned char ch = static_cast<unsigned char>(raw[i]);
        if (ch == '\t') {
            const size_t spaces = static_cast<size_t>(safe_tab) - (visual_col % static_cast<size_t>(safe_tab));
            out.text.append(spaces, ' ');
            visual_col += spaces;
            ++i;
        } else {
            const size_t char_len = std::min(utf8_char_len(ch), raw.size() - i);
            const uint32_t mapped = static_cast<uint32_t>(out.text.size());
            for (size_t k = 0; k < char_len; ++k) {
                out.byte_map[i + k] = mapped;
                out.text.push_back(raw[i + k]);
            }
            // Wide (CJK) characters take two cells, so later tab stops line up
            size_t cells = 1;
            if (ch >= 0xE1u) {
                size_t len = 0;
                const char32_t cp = utf8_decode_at(raw, i, &len);
                if (len == char_len) {
                    cells = static_cast<size_t>(codepoint_display_width(cp));
                }
            }
            visual_col += cells;
            i += char_len;
        }
    }
    out.byte_map[raw.size()] = static_cast<uint32_t>(out.text.size());
    return out;
}

// True if the line holds any East Asian wide character (CJK, kana, Hangul,
// fullwidth forms), i.e. one that occupies two monospace cells.
bool line_has_wide_chars(std::string_view text) {
    for (size_t i = 0; i < text.size(); ++i) {
        if (static_cast<unsigned char>(text[i]) >= 0xE1u) {
            size_t len = 0;
            if (codepoint_display_width(utf8_decode_at(text, i, &len)) == 2) {
                return true;
            }
        }
    }
    return false;
}

// Draws a (tab-expanded) line so every character starts exactly on its
// monospace cell: runs of narrow characters are drawn together, and each wide
// character is drawn on its own at the start of its two cells. This keeps the
// caret, selection and mouse hit-testing (which assume 1 or 2 cells per
// character) aligned with the glyphs even when the CJK fallback font's advance
// is not exactly twice the code font's.
void draw_runs_on_cell_grid(Renderer& r,
                            std::string_view text,
                            Point origin,
                            const std::vector<TextRun>& runs,
                            float cell_w,
                            Color fallback,
                            float clip_left,
                            float clip_right) {
    std::vector<TextRun> seg_runs;
    size_t seg_start = 0;
    size_t seg_col = 0;
    size_t col = 0;
    // Draws text[seg_start, seg_end), which spans cells [seg_col, end_col),
    // unless it lies entirely outside the visible clip range.
    auto flush = [&](size_t seg_end, size_t end_col) {
        if (seg_end <= seg_start ||
            origin.x + static_cast<float>(end_col) * cell_w < clip_left) {
            return;
        }
        seg_runs.clear();
        for (const TextRun& run : runs) {
            const size_t a = std::max<size_t>(run.start, seg_start);
            const size_t b = std::min<size_t>(static_cast<size_t>(run.start) + run.length, seg_end);
            if (a < b) {
                seg_runs.push_back(TextRun{static_cast<uint32_t>(a - seg_start), static_cast<uint32_t>(b - a),
                                           run.color, run.style});
            }
        }
        r.draw_text_runs(text.substr(seg_start, seg_end - seg_start),
                         Point{origin.x + static_cast<float>(seg_col) * cell_w, origin.y},
                         seg_runs, FontRole::Code, fallback);
    };

    for (size_t i = 0; i < text.size();) {
        if (origin.x + static_cast<float>(col) * cell_w > clip_right) {
            flush(i, col); // the rest of the line is off-screen
            return;
        }
        const size_t next = utf8_next_char(text, i);
        size_t len = 0;
        const char32_t cp = utf8_decode_at(text, i, &len);
        if (i + len == next && codepoint_display_width(cp) == 2) {
            flush(i, col);
            seg_start = i;
            seg_col = col;
            flush(next, col + 2);
            col += 2;
            seg_start = next;
            seg_col = col;
        } else {
            ++col;
        }
        i = next;
    }
    flush(text.size(), col);
}

std::string format_load_time(double ms) {
    char buf[32];
    if (ms < 0.01) {
        std::snprintf(buf, sizeof(buf), "0.01 ms");
    } else if (ms < 10.0) {
        std::snprintf(buf, sizeof(buf), "%.2f ms", ms);
    } else if (ms < 100.0) {
        std::snprintf(buf, sizeof(buf), "%.1f ms", ms);
    } else {
        std::snprintf(buf, sizeof(buf), "%.0f ms", ms);
    }
    return buf;
}

} // namespace

void EditorApp::compute_layout(Renderer& r) {
    const Size vp = r.viewport_size();
    last_code_metrics_ = r.font_metrics(FontRole::Code);
    last_ui_metrics_ = r.font_metrics(FontRole::UI);

    layout_.full = Rect{0.0f, 0.0f, vp.width, vp.height};
    layout_.tab_bar = Rect{0.0f, 0.0f, vp.width, kTabBarHeight};
    layout_.status_bar = Rect{0.0f, std::max(kTabBarHeight, vp.height - kStatusBarHeight), vp.width, kStatusBarHeight};

    const float middle_y = layout_.tab_bar.bottom();
    const float middle_h = std::max(0.0f, layout_.status_bar.y - middle_y);

    const float clamped_sidebar_w = show_sidebar_ ? std::clamp(sidebar_width_, 160.0f, std::max(160.0f, vp.width * 0.45f)) : 0.0f;
    layout_.sidebar = Rect{0.0f, middle_y, clamped_sidebar_w, middle_h};
    layout_.sidebar_splitter = show_sidebar_
        ? Rect{clamped_sidebar_w - 2.0f, middle_y, 5.0f, middle_h}
        : Rect{};

    const float editor_x = clamped_sidebar_w;
    const float editor_w = std::max(0.0f, vp.width - editor_x);
    layout_.editor_area = Rect{editor_x, middle_y, editor_w, middle_h};

    // Dynamic gutter width based on total line count of active document
    size_t lines = 1;
    if (const EditorTab* tab = active_tab()) {
        lines = std::max<size_t>(1, tab->doc.line_count());
    }
    int digits = 1;
    for (size_t v = lines; v >= 10; v /= 10) {
        ++digits;
    }
    const int min_digits = std::max(3, digits);
    const float gutter_w = std::max(54.0f, static_cast<float>(min_digits) * last_code_metrics_.char_advance + 26.0f);
    layout_.gutter = Rect{editor_x, middle_y, std::min(gutter_w, editor_w), middle_h};

    const bool minimap_visible = show_minimap_ && (editor_w - layout_.gutter.width > 240.0f);
    const float minimap_w = minimap_visible ? kMinimapWidth : 0.0f;
    layout_.minimap = Rect{layout_.editor_area.right() - minimap_w, middle_y, minimap_w, middle_h};

    const float code_x = layout_.gutter.right();
    const float code_w = std::max(0.0f, layout_.minimap.x - code_x);
    layout_.code_viewport = Rect{code_x, middle_y, code_w, middle_h};

    // Overlay scrollbars tucked neatly inside code_viewport
    layout_.v_scrollbar = Rect{
        std::max(code_x, layout_.code_viewport.right() - kScrollbarThickness - 3.0f),
        middle_y + 3.0f,
        kScrollbarThickness,
        std::max(0.0f, middle_h - kScrollbarThickness - 8.0f)
    };
    layout_.h_scrollbar = Rect{
        code_x + 4.0f,
        std::max(middle_y, layout_.code_viewport.bottom() - kScrollbarThickness - 3.0f),
        std::max(0.0f, code_w - kScrollbarThickness - 10.0f),
        kScrollbarThickness
    };

    // Tab bar right-side toolbar pills
    const float btn_h = 24.0f;
    const float btn_y = (kTabBarHeight - btn_h) * 0.5f;
    float right_cursor = vp.width - 10.0f;

    const float palette_w = 64.0f;
    right_cursor -= palette_w;
    layout_.toolbar_palette_btn = Rect{right_cursor, btn_y, palette_w, btn_h};
    right_cursor -= 6.0f;

    const float map_w = 62.0f;
    right_cursor -= map_w;
    layout_.toolbar_minimap_btn = Rect{right_cursor, btn_y, map_w, btn_h};
    right_cursor -= 6.0f;

    const float side_w = 66.0f;
    right_cursor -= side_w;
    layout_.toolbar_sidebar_btn = Rect{right_cursor, btn_y, side_w, btn_h};
    right_cursor -= 10.0f;

    // Tab rects
    layout_.tab_rects.clear();
    const float new_btn_w = 28.0f;
    const float max_strip_w = std::max(0.0f, right_cursor - new_btn_w - 8.0f);
    const size_t n_tabs = tabs_.size();
    float tab_w = 176.0f;
    if (n_tabs > 0 && max_strip_w > 0.0f) {
        tab_w = std::clamp(max_strip_w / static_cast<float>(n_tabs), 108.0f, 196.0f);
    }

    float tx = 0.0f;
    for (size_t i = 0; i < n_tabs; ++i) {
        const Rect tr{tx, 0.0f, tab_w, kTabBarHeight};
        const Rect cb{tr.right() - 25.0f, (kTabBarHeight - 18.0f) * 0.5f, 18.0f, 18.0f};
        layout_.tab_rects.push_back(LayoutMetrics::TabRect{tr, cb});
        tx += tab_w;
    }
    layout_.new_tab_btn = Rect{std::min(tx + 6.0f, right_cursor - new_btn_w), (kTabBarHeight - 24.0f) * 0.5f, new_btn_w, 24.0f};

    // Find & Replace floating card layout
    if (find_.visible) {
        const float card_w = std::min(430.0f, std::max(280.0f, layout_.code_viewport.width - 28.0f));
        const float card_h = find_.show_replace ? 86.0f : 46.0f;
        const float card_x = std::max(layout_.code_viewport.x + 12.0f, layout_.code_viewport.right() - card_w - 16.0f);
        const float card_y = layout_.code_viewport.y + 12.0f;
        layout_.find_card = Rect{card_x, card_y, card_w, card_h};

        const float row1_y = card_y + 9.0f;
        const float row_h = 28.0f;
        layout_.find_toggle_replace_btn = Rect{card_x + 8.0f, row1_y, 22.0f, row_h};

        float rx = card_x + card_w - 8.0f;
        layout_.find_close_btn = Rect{rx - 22.0f, row1_y + 2.0f, 22.0f, 24.0f};
        rx -= 26.0f;
        layout_.find_next_btn = Rect{rx - 22.0f, row1_y + 2.0f, 22.0f, 24.0f};
        rx -= 24.0f;
        layout_.find_prev_btn = Rect{rx - 22.0f, row1_y + 2.0f, 22.0f, 24.0f};
        rx -= 28.0f;

        layout_.find_regex_btn = Rect{rx - 24.0f, row1_y + 3.0f, 24.0f, 22.0f};
        rx -= 27.0f;
        layout_.find_word_btn = Rect{rx - 26.0f, row1_y + 3.0f, 26.0f, 22.0f};
        rx -= 29.0f;
        layout_.find_case_btn = Rect{rx - 26.0f, row1_y + 3.0f, 26.0f, 22.0f};
        rx -= 32.0f;

        const float input_x = layout_.find_toggle_replace_btn.right() + 6.0f;
        layout_.find_input_rect = Rect{input_x, row1_y, std::max(90.0f, rx - input_x), row_h};

        if (find_.show_replace) {
            const float row2_y = row1_y + row_h + 10.0f;
            const float all_w = 40.0f;
            const float rep_w = 64.0f;
            layout_.replace_all_btn = Rect{card_x + card_w - 8.0f - all_w, row2_y + 2.0f, all_w, 24.0f};
            layout_.replace_one_btn = Rect{layout_.replace_all_btn.x - 6.0f - rep_w, row2_y + 2.0f, rep_w, 24.0f};
            layout_.replace_input_rect = Rect{
                input_x,
                row2_y,
                std::max(90.0f, layout_.replace_one_btn.x - 8.0f - input_x),
                row_h
            };
        } else {
            layout_.replace_input_rect = Rect{};
            layout_.replace_one_btn = Rect{};
            layout_.replace_all_btn = Rect{};
        }
    } else {
        layout_.find_card = Rect{};
    }

    // Command Palette / Quick Open / Go to Line / Language Selector floating card
    if (palette_mode_ != PaletteMode::None) {
        const float card_w = std::min(580.0f, std::max(320.0f, vp.width - 64.0f));
        const int max_vis = palette_max_visible_rows();
        const int visible_rows = (palette_mode_ == PaletteMode::GotoLine)
            ? 1
            : std::min<int>(max_vis, std::max<int>(1, static_cast<int>(palette_items_.size())));
        const float list_h = static_cast<float>(visible_rows) * layout_.palette_row_height + 10.0f;
        const float card_h = 52.0f + list_h;
        const float card_x = std::floor((vp.width - card_w) * 0.5f);
        const float card_y = layout_.tab_bar.bottom() + 20.0f;

        layout_.palette_card = Rect{card_x, card_y, card_w, card_h};
        layout_.palette_input_rect = Rect{card_x + 12.0f, card_y + 10.0f, card_w - 24.0f, 32.0f};
        layout_.palette_list_rect = Rect{card_x + 6.0f, card_y + 52.0f, card_w - 12.0f, list_h - 6.0f};
    } else {
        layout_.palette_card = Rect{};
    }
}

void EditorApp::render(Renderer& r) {
    const Theme& t = theme();
    compute_layout(r);

    r.begin_frame(t.ui.editor_bg);

    render_editor_viewport(r);
    render_minimap(r);
    render_scrollbars(r);
    render_sidebar(r);
    render_tab_bar(r);
    render_status_bar(r);

    if (find_.visible) {
        render_find_overlay(r);
    }
    if (palette_mode_ != PaletteMode::None) {
        render_palette_overlay(r);
    }

    r.end_frame();

    // Automated screenshot export if requested via CLI --screenshot (deferred to next tick after WM_PAINT completes)
    if (screenshot_frames_remaining_ > 0) {
        --screenshot_frames_remaining_;
        if (screenshot_frames_remaining_ == 0 && !options_.screenshot_path.empty()) {
            screenshot_ready_ = true;
            window_.set_animation_active(true);
        } else {
            window_.request_redraw();
        }
    }
}

void EditorApp::render_tab_bar(Renderer& r) {
    const Theme& t = theme();
    const Rect bar = layout_.tab_bar;

    r.draw_rect(bar, t.ui.tab_bar_bg);
    r.draw_line(Point{bar.x, bar.bottom() - 0.5f}, Point{bar.right(), bar.bottom() - 0.5f}, t.ui.border, 1.0f);

    // Clip tabs before toolbar buttons so narrow windows never overlap
    const float strip_limit_x = layout_.toolbar_sidebar_btn.x - 8.0f;
    r.push_clip(Rect{bar.x, bar.y, std::max(0.0f, strip_limit_x), bar.height});

    for (size_t i = 0; i < tabs_.size() && i < layout_.tab_rects.size(); ++i) {
        const auto& tr = layout_.tab_rects[i];
        const EditorTab& tab = tabs_[i];
        const bool is_active = (i == active_tab_);
        const bool is_hovered = tr.bounds.contains(mouse_pos_);
        const bool close_hovered = tr.close_btn.contains(mouse_pos_);

        const Color bg = is_active ? t.ui.tab_active_bg : (is_hovered ? t.ui.tab_hover_bg : t.ui.tab_inactive_bg);
        r.draw_rect(tr.bounds, bg);

        // Right hairline divider between tabs
        r.draw_line(Point{tr.bounds.right() - 0.5f, tr.bounds.y + (is_active ? 0.0f : 6.0f)},
                    Point{tr.bounds.right() - 0.5f, tr.bounds.bottom() - (is_active ? 0.0f : 6.0f)},
                    is_active ? t.ui.border : t.ui.border_subtle, 1.0f);

        if (is_active) {
            // Top 2px Tokyo Night blue active accent indicator
            r.draw_rect(Rect{tr.bounds.x, tr.bounds.y, tr.bounds.width, 2.0f}, t.ui.tab_indicator);
            // Seamlessly erase bottom border under active tab so it merges into editor/chrome
            r.draw_rect(Rect{tr.bounds.x, tr.bounds.bottom() - 1.5f, tr.bounds.width - 1.0f, 2.0f}, t.ui.tab_active_bg);
        }

        // Language color accent dot
        const Color lang_dot = language_accent_color(t, tab.doc.language());
        draw_dot(r, tr.bounds.x + 14.0f, tr.bounds.y + tr.bounds.height * 0.5f, 6.5f,
                 is_active ? lang_dot : lang_dot.with_alpha(180));

        // Tab title
        const Rect title_box{
            tr.bounds.x + 25.0f,
            tr.bounds.y,
            std::max(0.0f, tr.close_btn.x - (tr.bounds.x + 29.0f)),
            tr.bounds.height
        };
        r.draw_text_clipped(tab.doc.display_name(),
                            centered_text_rect(title_box, last_ui_metrics_.line_height),
                            is_active ? t.ui.tab_active_fg : (is_hovered ? t.ui.fg_secondary : t.ui.tab_inactive_fg),
                            FontRole::UI,
                            is_active ? FontStyle::Bold : FontStyle::Regular,
                            TextAlign::Left);

        // Close button or modified amber dot
        const bool dirty = tab.doc.is_dirty();
        if (dirty && !is_hovered) {
            draw_dot(r, tr.close_btn.x + tr.close_btn.width * 0.5f,
                     tr.close_btn.y + tr.close_btn.height * 0.5f, 7.0f, t.ui.tab_modified_dot);
        } else if (is_active || is_hovered) {
            if (close_hovered) {
                r.draw_rounded_rect(tr.close_btn, 4.0f, t.ui.tab_close_hover_bg);
            }
            const Color icon_col = close_hovered ? t.ui.fg_primary : (dirty ? t.ui.tab_modified_dot : t.ui.fg_muted);
            draw_close_icon(r, tr.close_btn, icon_col, 7.0f, 1.35f);
        }
    }

    // '+' New Tab button
    if (layout_.new_tab_btn.right() <= strip_limit_x + 4.0f) {
        const bool hovered = layout_.new_tab_btn.contains(mouse_pos_);
        if (hovered) {
            r.draw_rounded_rect(layout_.new_tab_btn, 5.0f, t.ui.hover_bg);
        }
        draw_plus_icon(r, layout_.new_tab_btn, hovered ? t.ui.fg_primary : t.ui.fg_muted, 9.5f, 1.5f);
    }

    r.pop_clip();

    // Right-side sleek toolbar buttons: Explorer, Minimap, Palette
    auto draw_toolbar_pill = [&](Rect rect, std::string_view label, bool active) {
        const bool hovered = rect.contains(mouse_pos_);
        Color bg = Color{0, 0, 0, 0};
        Color border = Color{0, 0, 0, 0};
        Color fg = t.ui.fg_muted;
        if (active) {
            bg = t.ui.accent_blue.with_alpha(hovered ? 48 : 30);
            border = t.ui.accent_blue.with_alpha(95);
            fg = t.ui.accent_blue;
        } else if (hovered) {
            bg = t.ui.hover_bg;
            border = t.ui.border_subtle;
            fg = t.ui.fg_primary;
        }
        if (bg.a > 0 || border.a > 0) {
            r.draw_rounded_rect(rect, 5.0f, bg, border, border.a > 0 ? 1.0f : 0.0f);
        }
        r.draw_text_clipped(label,
                            centered_text_rect(rect, last_ui_metrics_.line_height),
                            fg, FontRole::UI, FontStyle::Regular, TextAlign::Center);
    };

    draw_toolbar_pill(layout_.toolbar_sidebar_btn, "Explorer", show_sidebar_);
    draw_toolbar_pill(layout_.toolbar_minimap_btn, "Minimap", show_minimap_);
    draw_toolbar_pill(layout_.toolbar_palette_btn, "Palette", palette_mode_ != PaletteMode::None);
}

void EditorApp::render_sidebar(Renderer& r) {
    if (!show_sidebar_ || layout_.sidebar.empty()) {
        return;
    }

    const Theme& t = theme();
    const Rect sb = layout_.sidebar;
    r.draw_rect(sb, t.ui.sidebar_bg);
    r.draw_line(Point{sb.right() - 0.5f, sb.y}, Point{sb.right() - 0.5f, sb.bottom()}, t.ui.border, 1.0f);

    r.push_clip(Rect{sb.x, sb.y, sb.width - 1.0f, sb.height});

    float y = sb.y + 10.0f;
    const float row_h = layout_.sidebar_row_height;

    // Section 1: OPEN EDITORS
    r.draw_text_clipped("OPEN EDITORS",
                        centered_text_rect(Rect{sb.x + 14.0f, y, sb.width - 24.0f, 20.0f}, last_ui_metrics_.line_height),
                        t.ui.sidebar_header_fg, FontRole::Bold, FontStyle::Bold, TextAlign::Left);
    y += 22.0f;
    layout_.sidebar_open_editors_top = y;

    for (size_t i = 0; i < tabs_.size(); ++i) {
        const Rect row{sb.x + 6.0f, y, sb.width - 13.0f, row_h};
        const bool is_active = (i == active_tab_);
        const bool is_hovered = row.contains(mouse_pos_);

        if (is_active) {
            r.draw_rounded_rect(row, 4.0f, t.ui.sidebar_item_active_bg);
            r.draw_rect(Rect{sb.x, y + 3.0f, 2.5f, row_h - 6.0f}, t.ui.accent_blue);
        } else if (is_hovered) {
            r.draw_rounded_rect(row, 4.0f, t.ui.sidebar_item_hover_bg);
        }

        const Color dot_col = language_accent_color(t, tabs_[i].doc.language());
        draw_dot(r, row.x + 12.0f, row.y + row.height * 0.5f, 6.0f, dot_col);

        const float right_pad = tabs_[i].doc.is_dirty() ? 22.0f : 8.0f;
        r.draw_text_clipped(tabs_[i].doc.display_name(),
                            centered_text_rect(Rect{row.x + 22.0f, row.y, std::max(0.0f, row.width - 22.0f - right_pad), row.height},
                                               last_ui_metrics_.line_height),
                            is_active ? t.ui.sidebar_item_active_fg : t.ui.sidebar_item_fg,
                            FontRole::UI,
                            is_active ? FontStyle::Bold : FontStyle::Regular,
                            TextAlign::Left);

        if (tabs_[i].doc.is_dirty()) {
            draw_dot(r, row.right() - 10.0f, row.y + row.height * 0.5f, 6.0f, t.ui.tab_modified_dot);
        }
        y += row_h + 1.0f;
    }

    y += 10.0f;
    r.draw_line(Point{sb.x + 12.0f, y}, Point{sb.right() - 12.0f, y}, t.ui.border_subtle, 1.0f);
    y += 10.0f;

    // Section 2: WORKSPACE / FOLDER EXPLORER
    const std::string header = workspace_name_.empty() ? "EXPLORER" : workspace_name_;
    r.draw_text_clipped(header,
                        centered_text_rect(Rect{sb.x + 14.0f, y, sb.width - 72.0f, 22.0f}, last_ui_metrics_.line_height),
                        t.ui.sidebar_header_fg, FontRole::Bold, FontStyle::Bold, TextAlign::Left);

    // Compact "Open" pill in header when folder is open
    if (!workspace_folder_.empty()) {
        layout_.sidebar_open_folder_btn = Rect{sb.right() - 56.0f, y, 44.0f, 20.0f};
        const bool hov = layout_.sidebar_open_folder_btn.contains(mouse_pos_);
        r.draw_rounded_rect(layout_.sidebar_open_folder_btn, 4.0f,
                            hov ? t.ui.hover_bg : t.ui.border_subtle.with_alpha(150),
                            t.ui.border_subtle, 1.0f);
        r.draw_text_clipped("Open",
                            centered_text_rect(layout_.sidebar_open_folder_btn, last_ui_metrics_.line_height),
                            hov ? t.ui.fg_primary : t.ui.fg_secondary,
                            FontRole::UI, FontStyle::Regular, TextAlign::Center);
    }

    y += 26.0f;
    layout_.sidebar_tree_top = y;

    if (workspace_folder_.empty()) {
        // Inviting sleek Open Folder card
        const Rect card{sb.x + 12.0f, y + 2.0f, sb.width - 25.0f, 92.0f};
        r.draw_rounded_rect(card, 7.0f, t.ui.panel_bg.with_alpha(150), t.ui.border_subtle, 1.0f);

        r.draw_text_clipped("No folder opened yet",
                            centered_text_rect(Rect{card.x + 12.0f, card.y + 12.0f, card.width - 24.0f, 20.0f},
                                               last_ui_metrics_.line_height),
                            t.ui.fg_secondary, FontRole::UI, FontStyle::Regular, TextAlign::Left);
        r.draw_text_clipped("Browse project files here",
                            centered_text_rect(Rect{card.x + 12.0f, card.y + 30.0f, card.width - 24.0f, 18.0f},
                                               last_ui_metrics_.line_height),
                            t.ui.fg_muted, FontRole::UI, FontStyle::Regular, TextAlign::Left);

        layout_.sidebar_open_folder_btn = Rect{card.x + 12.0f, card.y + 54.0f, card.width - 24.0f, 26.0f};
        const bool hov = layout_.sidebar_open_folder_btn.contains(mouse_pos_);
        r.draw_rounded_rect(layout_.sidebar_open_folder_btn, 5.0f,
                            hov ? t.ui.accent_blue : t.ui.accent_blue.with_alpha(220));
        r.draw_text_clipped("Open Folder...",
                            centered_text_rect(layout_.sidebar_open_folder_btn, last_ui_metrics_.line_height),
                            t.ui.status_pill_fg, FontRole::Bold, FontStyle::Bold, TextAlign::Center);
    } else {
        // Render scrollable file tree
        const Rect tree_clip{sb.x, y, sb.width - 1.0f, std::max(0.0f, sb.bottom() - y)};
        r.push_clip(tree_clip);

        const std::string active_path = active_tab() ? active_tab()->doc.file_path() : std::string{};
        float ty = y - sidebar_scroll_y_;
        for (size_t i = 0; i < file_tree_.size(); ++i) {
            const auto& node = file_tree_[i];
            if (ty + row_h >= y && ty <= sb.bottom()) {
                const Rect row{sb.x + 6.0f, ty, sb.width - 13.0f, row_h};
                const bool is_active = (!node.is_dir && !active_path.empty() && node.full_path == active_path);
                const bool is_hovered = row.contains(mouse_pos_) && tree_clip.contains(mouse_pos_);

                if (is_active) {
                    r.draw_rounded_rect(row, 4.0f, t.ui.sidebar_item_active_bg);
                    r.draw_rect(Rect{sb.x, ty + 3.0f, 2.5f, row_h - 6.0f}, t.ui.accent_blue);
                } else if (is_hovered) {
                    r.draw_rounded_rect(row, 4.0f, t.ui.sidebar_item_hover_bg);
                }

                const float indent = 10.0f + static_cast<float>(node.depth) * 14.0f;
                const float mid_y = row.y + row.height * 0.5f;

                if (node.is_dir) {
                    draw_chevron(r, row.x + indent + 2.0f, mid_y, 3.6f, node.expanded ? 1 : 0,
                                 t.ui.sidebar_folder_fg, 1.4f);
                    r.draw_text_clipped(node.name,
                                        centered_text_rect(Rect{row.x + indent + 12.0f, row.y,
                                                                std::max(0.0f, row.width - indent - 16.0f), row.height},
                                                           last_ui_metrics_.line_height),
                                        t.ui.fg_primary, FontRole::UI, FontStyle::Bold, TextAlign::Left);
                } else {
                    const LanguageId lang = detect_language(node.name);
                    draw_dot(r, row.x + indent + 2.0f, mid_y, 5.5f, language_accent_color(t, lang));
                    r.draw_text_clipped(node.name,
                                        centered_text_rect(Rect{row.x + indent + 11.0f, row.y,
                                                                std::max(0.0f, row.width - indent - 15.0f), row.height},
                                                           last_ui_metrics_.line_height),
                                        is_active ? t.ui.sidebar_item_active_fg : t.ui.sidebar_item_fg,
                                        FontRole::UI,
                                        is_active ? FontStyle::Bold : FontStyle::Regular,
                                        TextAlign::Left);
                }
            }
            ty += row_h;
        }
        r.pop_clip();
    }

    r.pop_clip();
}

void EditorApp::render_editor_viewport(Renderer& r) {
    const Theme& t = theme();
    EditorTab* tab = active_tab();
    if (!tab) {
        return;
    }

    const FontMetrics& fm = last_code_metrics_;
    clamp_scroll(*tab, fm);
    if (find_.visible && !find_.query.empty()) {
        refresh_search_matches(*tab, false);
    }

    Document& doc = tab->doc;
    const size_t total_lines = std::max<size_t>(1, doc.line_count());
    const float line_h = std::max(12.0f, fm.line_height);
    const float char_w = std::max(4.0f, fm.char_advance);

    // Gutter background + vertical hairline
    r.draw_rect(layout_.gutter, t.ui.gutter_bg);
    r.draw_line(Point{layout_.gutter.right() - 0.5f, layout_.gutter.y},
                Point{layout_.gutter.right() - 0.5f, layout_.gutter.bottom()},
                t.ui.gutter_separator, 1.0f);

    // Code surface background
    r.draw_rect(layout_.code_viewport, t.ui.editor_bg);

    // Visible line range
    const float view_top = tab->scroll_y;
    const size_t first_line = static_cast<size_t>(std::max(0.0f, std::floor((view_top - kCodeTopPad) / line_h)));
    const size_t visible_count = static_cast<size_t>(std::ceil(layout_.code_viewport.height / line_h)) + 2;
    const size_t last_line = std::min(total_lines, first_line + visible_count);

    // Collect cursor positions & active lines
    const auto& cursors = doc.cursors();
    const TextPosition primary_pos = doc.primary_position();
    std::vector<TextPosition> cursor_positions;
    cursor_positions.reserve(cursors.size());
    for (const auto& sel : cursors) {
        cursor_positions.push_back(doc.buffer().offset_to_position(sel.head));
    }

    const BracketMatch bracket = doc.find_matching_bracket();

    // 1. Render Gutter line numbers
    r.push_clip(layout_.gutter);
    for (size_t line = first_line; line < last_line; ++line) {
        const float y = layout_.code_viewport.y + kCodeTopPad + static_cast<float>(line) * line_h - tab->scroll_y;
        const bool is_active_line = (line == primary_pos.line);
        if (is_active_line) {
            r.draw_rect(Rect{layout_.gutter.x, y, layout_.gutter.width - 1.0f, line_h},
                        t.ui.active_line_bg.with_alpha(150));
            // Crisp subtle active-line gutter tick on left edge
            r.draw_rect(Rect{layout_.gutter.x, y + 2.0f, 2.0f, std::max(4.0f, line_h - 4.0f)},
                        t.ui.accent_blue.with_alpha(190));
        }
        char num_buf[24];
        std::snprintf(num_buf, sizeof(num_buf), "%zu", line + 1);
        r.draw_text_clipped(num_buf,
                            Rect{layout_.gutter.x + 4.0f, y, std::max(0.0f, layout_.gutter.width - 16.0f), line_h},
                            is_active_line ? t.ui.gutter_active_fg : t.ui.gutter_fg,
                            FontRole::Code,
                            is_active_line ? FontStyle::Bold : FontStyle::Regular,
                            TextAlign::Right);
    }
    r.pop_clip();

    // 2. Render Code Viewport (active lines, guides, selections, brackets, search, syntax text, carets)
    r.push_clip(layout_.code_viewport);

    // Active line backgrounds (for every cursor line)
    for (const auto& cpos : cursor_positions) {
        if (cpos.line >= first_line && cpos.line < last_line) {
            const float y = layout_.code_viewport.y + kCodeTopPad + static_cast<float>(cpos.line) * line_h - tab->scroll_y;
            r.draw_rect(Rect{layout_.code_viewport.x, y, layout_.code_viewport.width, line_h},
                        t.ui.active_line_bg.with_alpha(165));
        }
    }

    // Selections (translucent, multi-cursor aware)
    const Color sel_col = window_focused_ ? t.ui.selection_bg : t.ui.selection_inactive_bg;
    for (const auto& sel : cursors) {
        if (sel.empty()) {
            continue;
        }
        const TextPosition p_start = doc.buffer().offset_to_position(sel.start());
        const TextPosition p_end = doc.buffer().offset_to_position(sel.end());
        const size_t sl_begin = std::max(first_line, p_start.line);
        const size_t sl_end = std::min(last_line, p_end.line + 1);

        for (size_t line = sl_begin; line < sl_end; ++line) {
            const std::string line_str = doc.get_line(line);
            const size_t start_byte = (line == p_start.line) ? p_start.col : 0;
            const size_t end_byte = (line == p_end.line) ? p_end.col : line_str.size();
            const size_t v_start = utf8_byte_to_visual_col(line_str, start_byte, doc.tab_size());
            size_t v_end = utf8_byte_to_visual_col(line_str, end_byte, doc.tab_size());
            if (line < p_end.line) {
                v_end += 1; // Visual newline highlight stub
            }
            const float x1 = visual_col_to_x(v_start, *tab, fm);
            const float x2 = std::max(x1 + 4.0f, visual_col_to_x(v_end, *tab, fm));
            const float y = layout_.code_viewport.y + kCodeTopPad + static_cast<float>(line) * line_h - tab->scroll_y;
            r.draw_rounded_rect(Rect{x1, y, x2 - x1, line_h}, 2.0f, sel_col);
        }
    }

    // Search match highlights
    if (find_.visible && !tab->search_matches.empty()) {
        for (size_t mi = 0; mi < tab->search_matches.size(); ++mi) {
            const auto& m = tab->search_matches[mi];
            if (m.end_line < first_line || m.line >= last_line) {
                continue;
            }
            const bool is_current = (static_cast<int>(mi) == tab->current_match_index);
            const Color fill = is_current ? t.ui.search_current_bg : t.ui.search_match_bg;
            const Color border = is_current ? t.ui.search_current_border : t.ui.search_match_border;

            const size_t ml_begin = std::max(first_line, m.line);
            const size_t ml_end = std::min(last_line, m.end_line + 1);
            for (size_t line = ml_begin; line < ml_end; ++line) {
                const std::string line_str = doc.get_line(line);
                const size_t b1 = (line == m.line) ? m.col : 0;
                const size_t b2 = (line == m.end_line) ? m.end_col : line_str.size();
                const size_t v1 = utf8_byte_to_visual_col(line_str, b1, doc.tab_size());
                const size_t v2 = utf8_byte_to_visual_col(line_str, b2, doc.tab_size());
                const float x1 = visual_col_to_x(v1, *tab, fm);
                const float x2 = std::max(x1 + char_w * 0.5f, visual_col_to_x(v2, *tab, fm));
                const float y = layout_.code_viewport.y + kCodeTopPad + static_cast<float>(line) * line_h - tab->scroll_y;
                r.draw_rounded_rect(Rect{x1 - 1.0f, y + 0.5f, (x2 - x1) + 2.0f, line_h - 1.0f},
                                    3.0f, fill, border, is_current ? 1.5f : 1.0f);
            }
        }
    }

    // Matching bracket outlines
    if (bracket.found) {
        auto draw_bracket_box = [&](TextPosition pos) {
            if (pos.line < first_line || pos.line >= last_line) {
                return;
            }
            const std::string line_str = doc.get_line(pos.line);
            const size_t vcol = utf8_byte_to_visual_col(line_str, pos.col, doc.tab_size());
            const float bx = visual_col_to_x(vcol, *tab, fm);
            const float by = layout_.code_viewport.y + kCodeTopPad + static_cast<float>(pos.line) * line_h - tab->scroll_y;
            r.draw_rounded_rect(Rect{bx - 0.5f, by + 1.0f, char_w + 1.0f, line_h - 2.0f},
                                2.5f, t.ui.bracket_match_bg, t.ui.bracket_match_border, 1.0f);
        };
        draw_bracket_box(bracket.open_pos);
        draw_bracket_box(bracket.close_pos);
    }

    // Indent guides + syntax-highlighted code lines
    std::vector<TextRun> runs;
    runs.reserve(64);
    const int tab_size = std::max(1, doc.tab_size());
    // If the CJK glyph advance already equals two code cells (true for CJK
    // monospace fonts like Sarasa / Noto Sans Mono CJK), lines are drawn in one
    // call; otherwise wide characters are snapped to the cell grid.
    const float wide_glyph_w = r.measure_text("\xE4\xB8\xAD", FontRole::Code); // U+4E2D
    const bool snap_wide_chars = std::fabs(wide_glyph_w - 2.0f * fm.char_advance) > 0.5f;

    for (size_t line = first_line; line < last_line; ++line) {
        const float y = layout_.code_viewport.y + kCodeTopPad + static_cast<float>(line) * line_h - tab->scroll_y;
        const std::string raw_line = doc.get_line(line);

        // Compute leading visual indentation for subtle vertical indent guides
        size_t leading_cols = 0;
        for (char c : raw_line) {
            if (c == ' ') {
                ++leading_cols;
            } else if (c == '\t') {
                leading_cols += static_cast<size_t>(tab_size) - (leading_cols % static_cast<size_t>(tab_size));
            } else {
                break;
            }
        }
        for (size_t col = static_cast<size_t>(tab_size); col <= leading_cols; col += static_cast<size_t>(tab_size)) {
            const float gx = std::floor(visual_col_to_x(col, *tab, fm)) + 0.5f;
            if (gx >= layout_.code_viewport.x && gx <= layout_.code_viewport.right()) {
                r.draw_line(Point{gx, y}, Point{gx, y + line_h}, t.ui.indent_guide, 1.0f);
            }
        }

        if (raw_line.empty()) {
            continue;
        }

        const auto& tokens = doc.get_line_tokens(line);
        const bool has_tabs = (raw_line.find('\t') != std::string::npos);
        const Point origin{layout_.code_viewport.x + kCodeLeftPad - tab->scroll_x, y};

        runs.clear();
        if (!has_tabs) {
            for (const auto& tok : tokens) {
                if (tok.length == 0 || tok.start >= raw_line.size()) {
                    continue;
                }
                const uint32_t clamped_len = std::min<uint32_t>(tok.length, static_cast<uint32_t>(raw_line.size() - tok.start));
                runs.push_back(TextRun{
                    tok.start,
                    clamped_len,
                    syntax_color(t, tok.kind),
                    syntax_font_style(tok.kind)
                });
            }
            if (snap_wide_chars && line_has_wide_chars(raw_line)) {
                draw_runs_on_cell_grid(r, raw_line, origin, runs, fm.char_advance, t.syntax.plain,
                                       layout_.code_viewport.x, layout_.code_viewport.right());
            } else {
                r.draw_text_runs(raw_line, origin, runs, FontRole::Code, t.syntax.plain);
            }
        } else {
            const ExpandedLine expanded = expand_line_tabs(raw_line, tab_size);
            for (const auto& tok : tokens) {
                if (tok.length == 0 || tok.start >= raw_line.size()) {
                    continue;
                }
                const size_t raw_end = std::min<size_t>(static_cast<size_t>(tok.start) + tok.length, raw_line.size());
                const uint32_t exp_start = expanded.byte_map[tok.start];
                const uint32_t exp_end = expanded.byte_map[raw_end];
                if (exp_end > exp_start) {
                    runs.push_back(TextRun{
                        exp_start,
                        exp_end - exp_start,
                        syntax_color(t, tok.kind),
                        syntax_font_style(tok.kind)
                    });
                }
            }
            if (snap_wide_chars && line_has_wide_chars(expanded.text)) {
                draw_runs_on_cell_grid(r, expanded.text, origin, runs, fm.char_advance, t.syntax.plain,
                                       layout_.code_viewport.x, layout_.code_viewport.right());
            } else {
                r.draw_text_runs(expanded.text, origin, runs, FontRole::Code, t.syntax.plain);
            }
        }
    }

    // Blinking carets (only when editor has focus — not palette/find)
    const bool editor_has_focus = window_focused_ && palette_mode_ == PaletteMode::None && !find_.visible;
    if (editor_has_focus && caret_visible_) {
        const Selection* primary_ptr = &doc.primary_cursor();
        for (size_t ci = 0; ci < cursor_positions.size(); ++ci) {
            const TextPosition cpos = cursor_positions[ci];
            if (cpos.line < first_line || cpos.line >= last_line) {
                continue;
            }
            const std::string line_str = doc.get_line(cpos.line);
            const size_t vcol = utf8_byte_to_visual_col(line_str, cpos.col, doc.tab_size());
            const float cx = std::floor(visual_col_to_x(vcol, *tab, fm));
            const float cy = layout_.code_viewport.y + kCodeTopPad + static_cast<float>(cpos.line) * line_h - tab->scroll_y;
            const bool is_primary = (&cursors[ci] == primary_ptr);
            const Color caret_col = is_primary ? t.ui.caret_primary : t.ui.caret_secondary;
            r.draw_rect(Rect{cx, cy + 1.0f, 2.0f, std::max(6.0f, line_h - 2.0f)}, caret_col);
        }
    }

    r.pop_clip();
}

void EditorApp::render_minimap(Renderer& r) {
    if (layout_.minimap.empty()) {
        return;
    }
    EditorTab* tab = active_tab();
    if (!tab) {
        return;
    }

    const Theme& t = theme();
    const Rect mm = layout_.minimap;
    r.draw_rect(mm, t.ui.minimap_bg);
    r.draw_line(Point{mm.x + 0.5f, mm.y}, Point{mm.x + 0.5f, mm.bottom()}, t.ui.border_subtle, 1.0f);

    r.push_clip(Rect{mm.x + 1.0f, mm.y, std::max(0.0f, mm.width - 1.0f), mm.height});

    Document& doc = tab->doc;
    const size_t total_lines = std::max<size_t>(1, doc.line_count());
    const float line_h = std::max(12.0f, last_code_metrics_.line_height);
    constexpr float kMiniRowPitch = 3.0f;
    constexpr float kMiniBarH = 2.0f;
    constexpr float kMiniLeftPad = 8.0f;
    const float max_bar_w = std::max(10.0f, mm.width - kMiniLeftPad - 6.0f);

    const size_t max_mm_lines = static_cast<size_t>(std::max(1.0f, std::floor(mm.height / kMiniRowPitch)));
    const float max_sy = std::max(1.0f, max_scroll_y(*tab, last_code_metrics_));
    const float scroll_ratio = std::clamp(tab->scroll_y / max_sy, 0.0f, 1.0f);

    size_t start_line = 0;
    if (total_lines > max_mm_lines) {
        start_line = static_cast<size_t>(scroll_ratio * static_cast<float>(total_lines - max_mm_lines));
    }
    const size_t end_line = std::min(total_lines, start_line + max_mm_lines + 1);

    const TextPosition primary_pos = doc.primary_position();

    // Draw syntax-colored miniature token bars
    for (size_t line = start_line; line < end_line; ++line) {
        const float my = mm.y + 4.0f + static_cast<float>(line - start_line) * kMiniRowPitch;
        if (my > mm.bottom()) {
            break;
        }
        if (line == primary_pos.line) {
            r.draw_rect(Rect{mm.x + 1.0f, my - 0.5f, mm.width - 1.0f, kMiniRowPitch}, t.ui.minimap_active_line);
        }

        const std::string line_str = doc.get_line(line);
        if (line_str.empty()) {
            continue;
        }
        const auto& tokens = doc.get_line_tokens(line);
        const int tab_size = std::max(1, doc.tab_size());

        // Fast visual column scan per token
        for (const auto& tok : tokens) {
            if (tok.length == 0 || tok.start >= line_str.size()) {
                continue;
            }
            // Skip pure whitespace tokens
            bool has_non_ws = false;
            const size_t tok_end = std::min<size_t>(static_cast<size_t>(tok.start) + tok.length, line_str.size());
            for (size_t k = tok.start; k < tok_end; ++k) {
                if (line_str[k] != ' ' && line_str[k] != '\t') {
                    has_non_ws = true;
                    break;
                }
            }
            if (!has_non_ws) {
                continue;
            }

            const size_t v1 = utf8_byte_to_visual_col(line_str, tok.start, tab_size);
            const size_t v2 = utf8_byte_to_visual_col(line_str, tok_end, tab_size);
            const float x1 = mm.x + kMiniLeftPad + static_cast<float>(v1) * 0.9f;
            const float x2 = mm.x + kMiniLeftPad + static_cast<float>(v2) * 0.9f;
            if (x1 >= mm.right() - 4.0f) {
                break;
            }
            const float bar_w = std::clamp(x2 - x1, 1.5f, std::max(1.5f, (mm.x + kMiniLeftPad + max_bar_w) - x1));
            const Color col = syntax_color(t, tok.kind).with_alpha(tok.kind == TokenKind::Comment ? 95 : 155);
            r.draw_rect(Rect{x1, my, bar_w, kMiniBarH}, col);
        }
    }

    // Search match amber markers in minimap
    if (find_.visible && !tab->search_matches.empty()) {
        for (const auto& m : tab->search_matches) {
            if (m.line >= start_line && m.line < end_line) {
                const float my = mm.y + 4.0f + static_cast<float>(m.line - start_line) * kMiniRowPitch;
                r.draw_rect(Rect{mm.right() - 6.0f, my, 4.0f, kMiniBarH + 0.5f}, t.ui.accent_orange);
            }
        }
    }

    // Translucent draggable viewport highlight lens
    const float vis_first_line = std::max(0.0f, (tab->scroll_y - kCodeTopPad) / line_h);
    const float vis_lines = layout_.code_viewport.height / line_h;
    const float lens_y = mm.y + 4.0f + (vis_first_line - static_cast<float>(start_line)) * kMiniRowPitch;
    const float lens_h = std::clamp(vis_lines * kMiniRowPitch, 18.0f, mm.height);
    const Rect lens{mm.x + 2.0f, std::clamp(lens_y, mm.y, std::max(mm.y, mm.bottom() - lens_h)), mm.width - 4.0f, lens_h};
    const bool lens_hov = mm.contains(mouse_pos_) || drag_mode_ == DragMode::Minimap;
    r.draw_rounded_rect(lens, 3.0f,
                        lens_hov ? t.ui.minimap_viewport_hover_bg : t.ui.minimap_viewport_bg,
                        t.ui.minimap_viewport_border, 1.0f);

    r.pop_clip();
}

void EditorApp::render_scrollbars(Renderer& r) {
    const EditorTab* tab = active_tab();
    if (!tab) {
        return;
    }
    const Theme& t = theme();
    const FontMetrics& fm = last_code_metrics_;

    // Vertical overlay scrollbar
    const float max_sy = max_scroll_y(*tab, fm);
    if (max_sy > 1.0f && layout_.v_scrollbar.height > 20.0f) {
        const float content_h = max_sy + layout_.code_viewport.height;
        const float thumb_ratio = std::clamp(layout_.code_viewport.height / content_h, 0.08f, 1.0f);
        const float thumb_h = std::max(28.0f, layout_.v_scrollbar.height * thumb_ratio);
        const float travel = std::max(0.0f, layout_.v_scrollbar.height - thumb_h);
        const float thumb_y = layout_.v_scrollbar.y + (tab->scroll_y / max_sy) * travel;
        const Rect thumb{layout_.v_scrollbar.x, thumb_y, layout_.v_scrollbar.width, thumb_h};
        const bool hov = layout_.v_scrollbar.contains(mouse_pos_) || drag_mode_ == DragMode::VerticalScrollbar;
        r.draw_rounded_rect(thumb, 4.0f, hov ? t.ui.scrollbar_thumb_hover : t.ui.scrollbar_thumb);
    }

    // Horizontal overlay scrollbar
    const float max_sx = max_scroll_x(*tab, fm);
    if (max_sx > 1.0f && layout_.h_scrollbar.width > 30.0f) {
        const float content_w = max_sx + layout_.code_viewport.width;
        const float thumb_ratio = std::clamp(layout_.code_viewport.width / content_w, 0.1f, 1.0f);
        const float thumb_w = std::max(32.0f, layout_.h_scrollbar.width * thumb_ratio);
        const float travel = std::max(0.0f, layout_.h_scrollbar.width - thumb_w);
        const float thumb_x = layout_.h_scrollbar.x + (tab->scroll_x / max_sx) * travel;
        const Rect thumb{thumb_x, layout_.h_scrollbar.y, thumb_w, layout_.h_scrollbar.height};
        const bool hov = layout_.h_scrollbar.contains(mouse_pos_) || drag_mode_ == DragMode::HorizontalScrollbar;
        r.draw_rounded_rect(thumb, 4.0f, hov ? t.ui.scrollbar_thumb_hover : t.ui.scrollbar_thumb);
    }
}

void EditorApp::render_find_overlay(Renderer& r) {
    const Theme& t = theme();
    const Rect card = layout_.find_card;
    if (card.empty()) {
        return;
    }

    // Soft layered drop shadow
    r.draw_rounded_rect(Rect{card.x + 2.0f, card.y + 6.0f, card.width, card.height}, 9.0f, t.ui.palette_shadow);
    r.draw_rounded_rect(card, 8.0f, t.ui.find_bg, t.ui.border_focused.with_alpha(190), 1.0f);

    // Replace expand chevron button
    {
        const bool hov = layout_.find_toggle_replace_btn.contains(mouse_pos_);
        if (hov) {
            r.draw_rounded_rect(layout_.find_toggle_replace_btn, 4.0f, t.ui.hover_bg);
        }
        draw_chevron(r,
                     layout_.find_toggle_replace_btn.x + layout_.find_toggle_replace_btn.width * 0.5f,
                     layout_.find_toggle_replace_btn.y + layout_.find_toggle_replace_btn.height * 0.5f,
                     4.0f, find_.show_replace ? 1 : 0, t.ui.fg_secondary, 1.4f);
    }

    // Helper for input boxes
    auto draw_input_box = [&](Rect box, const std::string& text, std::string_view placeholder, bool focused, bool is_error, float pad_right = 8.0f) {
        const Color border = is_error
            ? t.ui.accent_red
            : (focused ? t.ui.border_focused : t.ui.border_subtle);
        r.draw_rounded_rect(box, 5.0f, t.ui.find_input_bg, border, focused ? 1.25f : 1.0f);

        const Rect inner = centered_text_rect(box, last_ui_metrics_.line_height, 8.0f, pad_right);
        if (text.empty()) {
            r.draw_text_clipped(placeholder, inner, t.ui.fg_muted, FontRole::UI, FontStyle::Regular, TextAlign::Left);
        } else {
            r.draw_text_clipped(text, inner, t.ui.fg_primary, FontRole::UI, FontStyle::Regular, TextAlign::Left);
        }

        if (focused && window_focused_ && caret_visible_) {
            const float tw = r.measure_text(text, FontRole::UI, FontStyle::Regular);
            const float cx = std::min(box.right() - pad_right, inner.x + tw + 1.0f);
            r.draw_rect(Rect{cx, box.y + 5.0f, 1.8f, box.height - 10.0f}, t.ui.accent_blue);
        }
    };

    const bool has_regex_err = !find_.regex_error.empty();
    std::string match_badge;
    Color match_badge_col = t.ui.fg_secondary;
    float badge_w = 0.0f;
    if (!find_.query.empty()) {
        const EditorTab* tab = active_tab();
        const size_t total = tab ? tab->search_matches.size() : 0;
        const int cur = (tab && total > 0 && tab->current_match_index >= 0) ? (tab->current_match_index + 1) : 0;
        if (has_regex_err) {
            match_badge = "err";
            match_badge_col = t.ui.find_no_match_fg;
        } else if (total == 0) {
            match_badge = "0/0";
            match_badge_col = t.ui.find_no_match_fg;
        } else {
            match_badge = std::to_string(cur) + "/" + std::to_string(total);
        }
        badge_w = r.measure_text(match_badge, FontRole::UI, FontStyle::Regular) + 10.0f;
    }

    draw_input_box(layout_.find_input_rect, find_.query, "Find...", !find_.focus_replace, has_regex_err,
                   badge_w > 0.0f ? (badge_w + 10.0f) : 8.0f);

    if (!match_badge.empty()) {
        const Rect count_rect{layout_.find_input_rect.right() - badge_w - 4.0f, layout_.find_input_rect.y + 3.0f, badge_w, layout_.find_input_rect.height - 6.0f};
        r.draw_rounded_rect(count_rect, 4.0f, t.ui.find_bg.with_alpha(230));
        r.draw_text_clipped(match_badge, centered_text_rect(count_rect, last_ui_metrics_.line_height),
                            match_badge_col, FontRole::UI, FontStyle::Regular, TextAlign::Center);
    }

    // Option toggle pills: Aa, Ab, .*
    auto draw_opt_pill = [&](Rect rect, std::string_view label, bool active) {
        const bool hov = rect.contains(mouse_pos_);
        const Color bg = active ? t.ui.find_pill_active_bg : (hov ? t.ui.hover_bg : t.ui.find_pill_bg);
        const Color border = active ? t.ui.accent_blue.with_alpha(150) : Color{0, 0, 0, 0};
        const Color fg = active ? t.ui.find_pill_active_fg : (hov ? t.ui.fg_primary : t.ui.fg_secondary);
        r.draw_rounded_rect(rect, 4.0f, bg, border, active ? 1.0f : 0.0f);
        r.draw_text_clipped(label, centered_text_rect(rect, last_ui_metrics_.line_height),
                            fg, FontRole::UI, active ? FontStyle::Bold : FontStyle::Regular, TextAlign::Center);
    };

    draw_opt_pill(layout_.find_case_btn, "Aa", find_.options.case_sensitive);
    draw_opt_pill(layout_.find_word_btn, "Ab", find_.options.whole_word);
    draw_opt_pill(layout_.find_regex_btn, ".*", find_.options.use_regex);

    // Prev / Next / Close buttons
    auto draw_icon_btn = [&](Rect rect, auto draw_fn) {
        const bool hov = rect.contains(mouse_pos_);
        if (hov) {
            r.draw_rounded_rect(rect, 4.0f, t.ui.hover_bg);
        }
        draw_fn(hov ? t.ui.fg_primary : t.ui.fg_secondary);
    };

    draw_icon_btn(layout_.find_prev_btn, [&](Color c) {
        draw_chevron(r, layout_.find_prev_btn.x + layout_.find_prev_btn.width * 0.5f,
                     layout_.find_prev_btn.y + layout_.find_prev_btn.height * 0.5f, 3.8f, 2, c, 1.4f);
    });
    draw_icon_btn(layout_.find_next_btn, [&](Color c) {
        draw_chevron(r, layout_.find_next_btn.x + layout_.find_next_btn.width * 0.5f,
                     layout_.find_next_btn.y + layout_.find_next_btn.height * 0.5f, 3.8f, 1, c, 1.4f);
    });
    draw_icon_btn(layout_.find_close_btn, [&](Color c) {
        draw_close_icon(r, layout_.find_close_btn, c, 7.0f, 1.4f);
    });

    // Replace Row
    if (find_.show_replace) {
        draw_input_box(layout_.replace_input_rect, find_.replacement, "Replace...", find_.focus_replace, false);

        auto draw_action_btn = [&](Rect rect, std::string_view label) {
            const bool hov = rect.contains(mouse_pos_);
            r.draw_rounded_rect(rect, 4.0f, hov ? t.ui.accent_blue.with_alpha(45) : t.ui.find_pill_bg,
                                hov ? t.ui.accent_blue : t.ui.border_subtle, 1.0f);
            r.draw_text_clipped(label, centered_text_rect(rect, last_ui_metrics_.line_height),
                                hov ? t.ui.accent_blue : t.ui.fg_primary,
                                FontRole::UI, FontStyle::Regular, TextAlign::Center);
        };
        draw_action_btn(layout_.replace_one_btn, "Replace");
        draw_action_btn(layout_.replace_all_btn, "All");
    }
}

void EditorApp::render_palette_overlay(Renderer& r) {
    const Theme& t = theme();
    const Rect card = layout_.palette_card;
    if (card.empty()) {
        return;
    }

    // Subtle translucent dimmed backdrop
    r.draw_rect(layout_.full, t.ui.palette_backdrop);

    // Layered drop shadow + main floating card
    r.draw_rounded_rect(Rect{card.x + 4.0f, card.y + 10.0f, card.width, card.height}, 10.0f, t.ui.palette_shadow);
    r.draw_rounded_rect(card, 9.0f, t.ui.palette_bg, t.ui.border_focused, 1.5f);

    // Input box
    const Rect in_box = layout_.palette_input_rect;
    r.draw_rounded_rect(in_box, 6.0f, t.ui.palette_input_bg, t.ui.border_subtle, 1.0f);

    // Mode badge pill on left of input
    std::string_view badge_text = ">";
    std::string_view placeholder = "Type a command...";
    Color badge_col = t.ui.accent_blue;
    if (palette_mode_ == PaletteMode::QuickOpen) {
        badge_text = "@";
        placeholder = "Quick open file by name...";
        badge_col = t.ui.accent_cyan;
    } else if (palette_mode_ == PaletteMode::GotoLine) {
        badge_text = ":";
        placeholder = "Go to line number (e.g. 42)...";
        badge_col = t.ui.accent_magenta;
    } else if (palette_mode_ == PaletteMode::LanguageSelector) {
        badge_text = "{}";
        placeholder = "Select syntax language (51 languages)...";
        badge_col = t.ui.accent_teal;
    }

    const Rect badge_rect{in_box.x + 6.0f, in_box.y + 5.0f, 26.0f, in_box.height - 10.0f};
    r.draw_rounded_rect(badge_rect, 4.0f, badge_col.with_alpha(38));
    r.draw_text_clipped(badge_text, centered_text_rect(badge_rect, last_ui_metrics_.line_height),
                        badge_col, FontRole::Bold, FontStyle::Bold, TextAlign::Center);

    // Optional right-aligned count pill in LanguageSelector
    float right_in_pad = 10.0f;
    if (palette_mode_ == PaletteMode::LanguageSelector) {
        const std::string cnt = palette_query_.empty()
            ? (std::to_string(kLanguageCount) + " languages")
            : (std::to_string(palette_items_.size()) + " / " + std::to_string(kLanguageCount));
        const float cw = r.measure_text(cnt, FontRole::UI, FontStyle::Regular) + 12.0f;
        const Rect cnt_rect{in_box.right() - cw - 6.0f, in_box.y + 5.0f, cw, in_box.height - 10.0f};
        r.draw_rounded_rect(cnt_rect, 4.0f, t.ui.palette_bg);
        r.draw_text_clipped(cnt, centered_text_rect(cnt_rect, last_ui_metrics_.line_height),
                            t.ui.fg_muted, FontRole::UI, FontStyle::Regular, TextAlign::Center);
        right_in_pad = cw + 14.0f;
    }

    const Rect text_rect = centered_text_rect(
        Rect{badge_rect.right() + 8.0f, in_box.y,
             std::max(0.0f, in_box.right() - badge_rect.right() - 8.0f - right_in_pad), in_box.height},
        last_ui_metrics_.line_height);

    if (palette_query_.empty()) {
        r.draw_text_clipped(placeholder, text_rect, t.ui.fg_muted, FontRole::UI, FontStyle::Regular, TextAlign::Left);
    } else {
        r.draw_text_clipped(palette_query_, text_rect, t.ui.fg_primary, FontRole::UI, FontStyle::Regular, TextAlign::Left);
    }

    // Input caret
    if (window_focused_ && caret_visible_) {
        const float tw = r.measure_text(palette_query_, FontRole::UI, FontStyle::Regular);
        const float cx = std::min(in_box.right() - right_in_pad, text_rect.x + tw + 1.0f);
        r.draw_rect(Rect{cx, in_box.y + 6.0f, 2.0f, in_box.height - 12.0f}, badge_col);
    }

    // Hairline divider
    r.draw_line(Point{card.x + 1.0f, layout_.palette_list_rect.y - 4.0f},
                Point{card.right() - 1.0f, layout_.palette_list_rect.y - 4.0f},
                t.ui.border_subtle, 1.0f);

    // Results area
    r.push_clip(layout_.palette_list_rect);

    if (palette_mode_ == PaletteMode::GotoLine) {
        const EditorTab* tab = active_tab();
        const size_t max_lines = tab ? tab->doc.line_count() : 1;
        const std::string hint = palette_query_.empty()
            ? ("Enter a line number between 1 and " + std::to_string(max_lines))
            : ("Press Enter to jump to line " + palette_query_ + " of " + std::to_string(max_lines));
        const Rect row{layout_.palette_list_rect.x + 4.0f, layout_.palette_list_rect.y + 2.0f,
                       layout_.palette_list_rect.width - 8.0f, layout_.palette_row_height};
        r.draw_rounded_rect(row, 5.0f, t.ui.palette_selected_bg);
        r.draw_text_clipped(hint, centered_text_rect(row, last_ui_metrics_.line_height, 12.0f, 12.0f),
                            t.ui.fg_primary, FontRole::UI, FontStyle::Regular, TextAlign::Left);
    } else if (palette_items_.empty()) {
        const Rect row{layout_.palette_list_rect.x + 4.0f, layout_.palette_list_rect.y + 2.0f,
                       layout_.palette_list_rect.width - 8.0f, layout_.palette_row_height};
        r.draw_text_clipped("No matching results",
                            centered_text_rect(row, last_ui_metrics_.line_height, 12.0f, 12.0f),
                            t.ui.fg_muted, FontRole::UI, FontStyle::Italic, TextAlign::Left);
    } else {
        const int max_vis = palette_max_visible_rows();
        const int total_items = static_cast<int>(palette_items_.size());
        const bool has_scrollbar = (total_items > max_vis);
        const float sb_reserve = has_scrollbar ? 12.0f : 0.0f;
        const int max_scroll = std::max(0, total_items - max_vis);
        const int start_i = std::clamp(palette_scroll_, 0, max_scroll);
        const int end_i = std::min<int>(total_items, start_i + max_vis);
        const bool is_lang_mode = (palette_mode_ == PaletteMode::LanguageSelector);

        std::vector<TextRun> hl_runs;
        for (int idx = start_i; idx < end_i; ++idx) {
            const auto& item = palette_items_[static_cast<size_t>(idx)];
            const float ry = layout_.palette_list_rect.y + static_cast<float>(idx - start_i) * layout_.palette_row_height;
            const Rect row{layout_.palette_list_rect.x + 4.0f, ry + 1.0f,
                           layout_.palette_list_rect.width - 8.0f - sb_reserve, layout_.palette_row_height - 2.0f};
            const bool is_sel = (idx == palette_selected_);
            const bool is_hov = row.contains(mouse_pos_);

            if (is_sel) {
                r.draw_rounded_rect(row, 5.0f, t.ui.palette_selected_bg);
                r.draw_rect(Rect{row.x, row.y + 4.0f, 2.5f, row.height - 8.0f},
                            is_lang_mode ? t.ui.accent_teal : t.ui.accent_blue);
            } else if (is_hov) {
                r.draw_rounded_rect(row, 5.0f, t.ui.palette_hover_bg);
            }

            // Right-side shortcut pill (or file/extension detail)
            float right_edge = row.right() - 10.0f;
            if (!item.shortcut.empty()) {
                const float sw = r.measure_text(item.shortcut, FontRole::UI, FontStyle::Regular) + 14.0f;
                const Rect pill{right_edge - sw, row.y + 5.0f, sw, row.height - 10.0f};
                r.draw_rounded_rect(pill, 4.0f, t.ui.palette_shortcut_bg, t.ui.border_subtle, 1.0f);
                r.draw_text_clipped(item.shortcut, centered_text_rect(pill, last_ui_metrics_.line_height),
                                    t.ui.palette_shortcut_fg, FontRole::UI, FontStyle::Regular, TextAlign::Center);
                right_edge = pill.x - 10.0f;
            } else if (!item.detail.empty()) {
                const float dw = std::min(220.0f, r.measure_text(item.detail, FontRole::UI, FontStyle::Regular) + 8.0f);
                const Rect det{right_edge - dw, row.y, dw, row.height};
                r.draw_text_clipped(item.detail, centered_text_rect(det, last_ui_metrics_.line_height),
                                    t.ui.fg_muted, FontRole::UI, FontStyle::Regular, TextAlign::Right);
                right_edge = det.x - 10.0f;
            }

            // Optional left checkmark + language accent dot in LanguageSelector
            float label_x = row.x + 12.0f;
            if (is_lang_mode) {
                const float mid_y = row.y + row.height * 0.5f;
                if (item.is_active_item) {
                    draw_checkmark(r, row.x + 16.0f, mid_y, 9.5f, t.ui.accent_green, 1.85f);
                }
                draw_dot(r, row.x + 32.0f, mid_y, 6.5f, language_accent_color(t, item.language));
                label_x = row.x + 44.0f;
            }

            // Label with fuzzy-match highlighting via draw_text_runs
            const Rect lbl_rect = centered_text_rect(
                Rect{label_x, row.y, std::max(0.0f, right_edge - label_x), row.height},
                last_ui_metrics_.line_height);
            r.push_clip(lbl_rect);
            hl_runs.clear();
            size_t last_end = 0;
            for (size_t pos : item.matched_indices) {
                if (pos < item.label.size() && pos >= last_end) {
                    hl_runs.push_back(TextRun{
                        static_cast<uint32_t>(pos),
                        1u,
                        t.ui.palette_match_fg,
                        FontStyle::Bold
                    });
                    last_end = pos + 1;
                }
            }
            const Color base_fg = (is_sel || item.is_active_item) ? t.ui.fg_primary : t.ui.fg_secondary;
            r.draw_text_runs(item.label,
                             Point{lbl_rect.x, lbl_rect.y},
                             hl_runs,
                             FontRole::UI,
                             base_fg);
            r.pop_clip();
        }

        // Sleek scrollbar indicator when palette list exceeds visible rows (e.g. 51 languages)
        if (has_scrollbar && max_scroll > 0) {
            const float track_x = layout_.palette_list_rect.right() - 8.0f;
            const float track_y = layout_.palette_list_rect.y + 3.0f;
            const float track_h = std::max(20.0f, layout_.palette_list_rect.height - 6.0f);
            const float thumb_ratio = std::clamp(static_cast<float>(max_vis) / static_cast<float>(total_items), 0.12f, 1.0f);
            const float thumb_h = std::max(22.0f, track_h * thumb_ratio);
            const float scroll_frac = static_cast<float>(start_i) / static_cast<float>(max_scroll);
            const float thumb_y = track_y + scroll_frac * (track_h - thumb_h);
            r.draw_rounded_rect(Rect{track_x, thumb_y, 5.0f, thumb_h}, 2.5f, t.ui.scrollbar_thumb_hover);
        }
    }

    r.pop_clip();
}

void EditorApp::render_status_bar(Renderer& r) {
    const Theme& t = theme();
    const Rect sb = layout_.status_bar;

    r.draw_rect(sb, t.ui.status_bg);
    r.draw_line(Point{sb.x, sb.y + 0.5f}, Point{sb.right(), sb.y + 0.5f}, t.ui.border, 1.0f);

    // Left: LOTION mode pill
    const Rect brand_pill{sb.x + 6.0f, sb.y + 3.0f, 68.0f, sb.height - 6.0f};
    r.draw_rounded_rect(brand_pill, 4.0f, t.ui.status_pill_bg);
    r.draw_text_clipped("LOTION", centered_text_rect(brand_pill, last_ui_metrics_.line_height),
                        t.ui.status_pill_fg, FontRole::Bold, FontStyle::Bold, TextAlign::Center);

    float left_x = brand_pill.right() + 8.0f;

    // Theme switch pill
    const std::string_view theme_name = t.name;
    const float theme_w = r.measure_text(theme_name, FontRole::UI, FontStyle::Regular) + 24.0f;
    layout_.status_theme_btn = Rect{left_x, sb.y + 3.0f, theme_w, sb.height - 6.0f};
    const bool theme_hov = layout_.status_theme_btn.contains(mouse_pos_);
    r.draw_rounded_rect(layout_.status_theme_btn, 4.0f,
                        theme_hov ? t.ui.hover_bg : t.ui.status_mode_bg.with_alpha(175));
    draw_dot(r, layout_.status_theme_btn.x + 10.0f, sb.y + sb.height * 0.5f, 6.0f, t.ui.accent_magenta);
    r.draw_text_clipped(theme_name,
                        centered_text_rect(Rect{layout_.status_theme_btn.x + 17.0f, layout_.status_theme_btn.y,
                                                theme_w - 20.0f, layout_.status_theme_btn.height},
                                           last_ui_metrics_.line_height),
                        theme_hov ? t.ui.fg_primary : t.ui.status_fg,
                        FontRole::UI, FontStyle::Regular, TextAlign::Left);
    left_x = layout_.status_theme_btn.right() + 10.0f;

    // Transient toast or file dirty status
    const double now = window_.monotonic_seconds();
    if (!toast_message_.empty() && now < toast_expire_time_) {
        r.draw_text_clipped(toast_message_,
                            centered_text_rect(Rect{left_x, sb.y, 260.0f, sb.height}, last_ui_metrics_.line_height),
                            t.ui.accent_teal, FontRole::UI, FontStyle::Regular, TextAlign::Left);
    } else if (const EditorTab* tab = active_tab()) {
        const std::string status_txt = tab->doc.is_dirty() ? "Modified" : "Saved";
        const Color status_col = tab->doc.is_dirty() ? t.ui.accent_yellow : t.ui.status_muted_fg;
        r.draw_text_clipped(status_txt,
                            centered_text_rect(Rect{left_x, sb.y, 120.0f, sb.height}, last_ui_metrics_.line_height),
                            status_col, FontRole::UI, FontStyle::Regular, TextAlign::Left);
    }

    // Right side items (laid out cleanly right-to-left so nothing ever overlaps)
    const EditorTab* tab = active_tab();
    if (!tab) {
        return;
    }

    float right_x = sb.right() - 8.0f;
    const float min_right_x = left_x + 80.0f;

    auto push_right_pill = [&](std::string_view text, Color bg, Color fg, FontStyle style = FontStyle::Regular) -> Rect {
        const float w = r.measure_text(text, FontRole::UI, style) + 14.0f;
        if (right_x - w < min_right_x) {
            return Rect{};
        }
        const Rect rect{right_x - w, sb.y + 3.0f, w, sb.height - 6.0f};
        if (bg.a > 0) {
            r.draw_rounded_rect(rect, 4.0f, bg);
        }
        r.draw_text_clipped(text, centered_text_rect(rect, last_ui_metrics_.line_height),
                            fg, FontRole::UI, style, TextAlign::Center);
        right_x = rect.x - 6.0f;
        return rect;
    };

    // 1. Load time metric
    const std::string load_str = format_load_time(tab->doc.load_time_ms());
    push_right_pill(load_str, Color{0, 0, 0, 0}, t.ui.status_muted_fg);

    // 2. Language mode badge (clickable -> opens Language Selector)
    {
        const std::string_view lang_str = language_name(tab->doc.language());
        const Color lang_col = language_accent_color(t, tab->doc.language());
        const float lw = r.measure_text(lang_str, FontRole::UI, FontStyle::Bold) + 32.0f;
        if (right_x - lw >= min_right_x) {
            const Rect rect{right_x - lw, sb.y + 3.0f, lw, sb.height - 6.0f};
            layout_.status_language_btn = rect;
            const bool lang_active = (palette_mode_ == PaletteMode::LanguageSelector);
            const bool lang_hov = rect.contains(mouse_pos_);
            const Color bg = lang_active
                ? t.ui.accent_teal.with_alpha(45)
                : (lang_hov ? t.ui.hover_bg : t.ui.status_mode_bg);
            const Color border = lang_active ? t.ui.accent_teal : (lang_hov ? lang_col.with_alpha(150) : Color{0, 0, 0, 0});
            r.draw_rounded_rect(rect, 4.0f, bg, border, border.a > 0 ? 1.0f : 0.0f);
            draw_dot(r, rect.x + 9.0f, rect.y + rect.height * 0.5f, 5.5f, lang_col);
            r.draw_text_clipped(lang_str,
                                centered_text_rect(Rect{rect.x + 15.0f, rect.y, lw - 27.0f, rect.height},
                                                   last_ui_metrics_.line_height),
                                lang_col, FontRole::UI, FontStyle::Bold, TextAlign::Left);
            draw_chevron(r, rect.right() - 8.0f, rect.y + rect.height * 0.5f, 2.8f, 1,
                         lang_hov || lang_active ? t.ui.fg_primary : t.ui.fg_muted, 1.2f);
            right_x = rect.x - 6.0f;
        } else {
            layout_.status_language_btn = Rect{};
        }
    }

    // 3. Encoding
    push_right_pill(tab->doc.encoding(), Color{0, 0, 0, 0}, t.ui.status_fg);

    // 4. Line ending (clickable)
    const std::string_view eol_str = (tab->doc.line_ending() == LineEnding::CRLF) ? "CRLF" : "LF";
    layout_.status_eol_btn = push_right_pill(
        eol_str,
        layout_.status_eol_btn.contains(mouse_pos_) ? t.ui.hover_bg : Color{0, 0, 0, 0},
        t.ui.status_fg);

    // 5. Indentation (clickable)
    const std::string indent_str = (tab->doc.insert_spaces() ? "Spaces: " : "Tabs: ") + std::to_string(tab->doc.tab_size());
    layout_.status_indent_btn = push_right_pill(
        indent_str,
        layout_.status_indent_btn.contains(mouse_pos_) ? t.ui.hover_bg : Color{0, 0, 0, 0},
        t.ui.status_fg);

    if (word_wrap_) {
        push_right_pill("Wrap", t.ui.accent_teal.with_alpha(38), t.ui.accent_teal);
    }

    // 6. Selection count (if active)
    if (tab->doc.has_selection()) {
        const std::string sel_str = std::to_string(tab->doc.total_selected_bytes()) + " sel";
        push_right_pill(sel_str, t.ui.accent_blue.with_alpha(38), t.ui.accent_blue);
    }

    // 7. Multi-cursor badge (if > 1 cursor)
    if (tab->doc.cursors().size() > 1) {
        const std::string mc_str = std::to_string(tab->doc.cursors().size()) + " cursors";
        push_right_pill(mc_str, t.ui.accent_magenta.with_alpha(45), t.ui.accent_magenta, FontStyle::Bold);
    }

    // 8. Cursor Ln X, Col Y (clickable -> Go to Line)
    const TextPosition pos = tab->doc.primary_position();
    const std::string line_str = tab->doc.get_line(pos.line);
    const size_t visual_col = utf8_byte_to_visual_col(line_str, pos.col, tab->doc.tab_size());
    const std::string pos_str = "Ln " + std::to_string(pos.line + 1) + ", Col " + std::to_string(visual_col + 1);
    layout_.status_cursor_btn = push_right_pill(
        pos_str,
        layout_.status_cursor_btn.contains(mouse_pos_) ? t.ui.hover_bg : Color{0, 0, 0, 0},
        t.ui.fg_primary);
}

} // namespace lotion
