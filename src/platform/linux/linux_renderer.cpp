#include "linux_renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace lotion {

namespace {

constexpr double kPi = 3.14159265358979323846;

inline void set_cairo_color(cairo_t* cr, Color c) noexcept {
    cairo_set_source_rgba(cr, c.rf(), c.gf(), c.bf(), c.af());
}

inline uint16_t color_u16(uint8_t v) noexcept {
    return static_cast<uint16_t>(static_cast<uint32_t>(v) * 65535u / 255u);
}

inline PangoWeight style_to_pango_weight(FontRole role, FontStyle style) noexcept {
    if (role == FontRole::Bold || style == FontStyle::Bold || style == FontStyle::BoldItalic) {
        return PANGO_WEIGHT_SEMIBOLD;
    }
    return PANGO_WEIGHT_NORMAL;
}

inline PangoStyle style_to_pango_style(FontStyle style) noexcept {
    if (style == FontStyle::Italic || style == FontStyle::BoldItalic) {
        return PANGO_STYLE_ITALIC;
    }
    return PANGO_STYLE_NORMAL;
}

void trace_rounded_rect(cairo_t* cr, Rect rect, float radius) {
    const double x = rect.x;
    const double y = rect.y;
    const double w = rect.width;
    const double h = rect.height;
    const double r = std::max(0.0, std::min({static_cast<double>(radius), w * 0.5, h * 0.5}));

    cairo_new_sub_path(cr);
    if (r <= 0.01) {
        cairo_rectangle(cr, x, y, w, h);
        return;
    }
    cairo_arc(cr, x + w - r, y + r, r, -0.5 * kPi, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0, 0.5 * kPi);
    cairo_arc(cr, x + r, y + h - r, r, 0.5 * kPi, kPi);
    cairo_arc(cr, x + r, y + r, r, kPi, 1.5 * kPi);
    cairo_close_path(cr);
}

} // namespace

LinuxRenderer::~LinuxRenderer() {
    shutdown();
}

bool LinuxRenderer::initialize(Display* display,
                               Window window,
                               Visual* visual,
                               uint32_t physical_width,
                               uint32_t physical_height,
                               float dpi_scale) {
    display_ = display;
    window_ = window;
    visual_ = visual;
    physical_width_ = std::max<uint32_t>(1, physical_width);
    physical_height_ = std::max<uint32_t>(1, physical_height);
    dpi_scale_ = std::max(0.5f, dpi_scale);

    if (!recreate_surfaces()) {
        return false;
    }
    rebuild_fonts();
    return true;
}

void LinuxRenderer::shutdown() {
    for (auto& role_arr : fonts_) {
        for (auto*& desc : role_arr) {
            if (desc) {
                pango_font_description_free(desc);
                desc = nullptr;
            }
        }
    }
    if (pango_context_) {
        g_object_unref(pango_context_);
        pango_context_ = nullptr;
    }
    if (cr_) {
        cairo_destroy(cr_);
        cr_ = nullptr;
    }
    if (back_surface_) {
        cairo_surface_destroy(back_surface_);
        back_surface_ = nullptr;
    }
    if (window_surface_) {
        cairo_surface_destroy(window_surface_);
        window_surface_ = nullptr;
    }
    display_ = nullptr;
    window_ = 0;
    visual_ = nullptr;
}

bool LinuxRenderer::recreate_surfaces() {
    if (!display_ || !window_ || !visual_) {
        return false;
    }
    if (pango_context_) {
        g_object_unref(pango_context_);
        pango_context_ = nullptr;
    }
    if (cr_) {
        cairo_destroy(cr_);
        cr_ = nullptr;
    }
    if (back_surface_) {
        cairo_surface_destroy(back_surface_);
        back_surface_ = nullptr;
    }
    if (window_surface_) {
        cairo_surface_destroy(window_surface_);
        window_surface_ = nullptr;
    }

    window_surface_ = cairo_xlib_surface_create(
        display_,
        window_,
        visual_,
        static_cast<int>(physical_width_),
        static_cast<int>(physical_height_));
    if (!window_surface_ || cairo_surface_status(window_surface_) != CAIRO_STATUS_SUCCESS) {
        return false;
    }

    back_surface_ = cairo_image_surface_create(
        CAIRO_FORMAT_ARGB32,
        static_cast<int>(physical_width_),
        static_cast<int>(physical_height_));
    if (!back_surface_ || cairo_surface_status(back_surface_) != CAIRO_STATUS_SUCCESS) {
        return false;
    }

    cr_ = cairo_create(back_surface_);
    if (!cr_ || cairo_status(cr_) != CAIRO_STATUS_SUCCESS) {
        return false;
    }

    cairo_font_options_t* fopts = cairo_font_options_create();
    cairo_font_options_set_antialias(fopts, CAIRO_ANTIALIAS_SUBPIXEL);
    cairo_font_options_set_hint_style(fopts, CAIRO_HINT_STYLE_SLIGHT);
    cairo_font_options_set_subpixel_order(fopts, CAIRO_SUBPIXEL_ORDER_RGB);
    cairo_set_font_options(cr_, fopts);

    pango_context_ = pango_cairo_create_context(cr_);
    pango_cairo_context_set_font_options(pango_context_, fopts);
    cairo_font_options_destroy(fopts);

    return pango_context_ != nullptr;
}

void LinuxRenderer::rebuild_fonts() {
    for (auto& role_arr : fonts_) {
        for (auto*& desc : role_arr) {
            if (desc) {
                pango_font_description_free(desc);
                desc = nullptr;
            }
        }
    }

    const float code_size = std::clamp(14.0f * font_zoom_, 8.0f, 48.0f);
    const float ui_size = 13.0f;
    const float bold_size = 13.0f;
    const float minimap_size = std::clamp(3.0f * font_zoom_, 2.0f, 8.0f);

    const std::array<float, kRoleCount> sizes = {
        code_size, ui_size, bold_size, minimap_size
    };

    static constexpr const char* kMonoFamilies =
        "JetBrains Mono, Cascadia Code, Fira Code, DejaVu Sans Mono, Liberation Mono, monospace";
    static constexpr const char* kUiFamilies =
        "Inter, Noto Sans, Ubuntu, DejaVu Sans, sans-serif";

    for (size_t r = 0; r < kRoleCount; ++r) {
        const FontRole role = static_cast<FontRole>(r);
        const bool is_mono = (role == FontRole::Code || role == FontRole::Minimap);
        const float size = sizes[r];

        for (size_t s = 0; s < kStyleCount; ++s) {
            const FontStyle style = static_cast<FontStyle>(s);
            PangoFontDescription* desc = pango_font_description_new();
            pango_font_description_set_family(desc, is_mono ? kMonoFamilies : kUiFamilies);
            pango_font_description_set_absolute_size(desc, static_cast<double>(size) * PANGO_SCALE);
            pango_font_description_set_weight(desc, style_to_pango_weight(role, style));
            pango_font_description_set_style(desc, style_to_pango_style(style));
            fonts_[r][s] = desc;
        }

        FontMetrics m{};
        m.font_size = size;
        m.ascent = size * 0.8f;
        m.descent = size * 0.25f;
        m.line_height = std::ceil(size * (is_mono ? 1.50f : 1.45f));
        m.char_advance = size * (is_mono ? 0.60f : 0.55f);

        if (pango_context_ && fonts_[r][0]) {
            PangoLayout* layout = pango_layout_new(pango_context_);
            pango_layout_set_font_description(layout, fonts_[r][0]);
            pango_layout_set_text(layout, "MMMMMMMM", 8);
            int w_pango = 0;
            int h_pango = 0;
            pango_layout_get_size(layout, &w_pango, &h_pango);
            const float w_dip = static_cast<float>(w_pango) / static_cast<float>(PANGO_SCALE);
            const float h_dip = static_cast<float>(h_pango) / static_cast<float>(PANGO_SCALE);
            m.char_advance = w_dip / 8.0f;
            if (role == FontRole::Code) {
                m.line_height = std::ceil(std::max(h_dip * 1.18f, size * 1.48f));
            } else if (role == FontRole::Minimap) {
                m.line_height = std::max(2.5f, std::ceil(size * 1.15f));
            } else {
                m.line_height = std::ceil(std::max(h_dip * 1.15f, size * 1.40f));
            }

            const int baseline = pango_layout_get_baseline(layout);
            if (baseline > 0) {
                m.ascent = static_cast<float>(baseline) / static_cast<float>(PANGO_SCALE);
                m.descent = std::max(1.0f, h_dip - m.ascent);
            }
            g_object_unref(layout);
        }

        metrics_[r] = m;
    }
}

PangoFontDescription* LinuxRenderer::get_font(FontRole role, FontStyle style) const {
    const size_t r = static_cast<size_t>(role);
    const size_t s = static_cast<size_t>(style);
    if (r >= kRoleCount || s >= kStyleCount) {
        return fonts_[0][0];
    }
    return fonts_[r][s] ? fonts_[r][s] : fonts_[r][0];
}

bool LinuxRenderer::save_png(const std::string& utf8_path) const {
    if (!back_surface_ || utf8_path.empty()) {
        return false;
    }
    cairo_surface_flush(back_surface_);
    return cairo_surface_write_to_png(back_surface_, utf8_path.c_str()) == CAIRO_STATUS_SUCCESS;
}

void LinuxRenderer::begin_frame(Color clear_color) {
    if (!cr_) {
        return;
    }
    clip_depth_ = 0;
    cairo_save(cr_);
    cairo_identity_matrix(cr_);
    cairo_set_operator(cr_, CAIRO_OPERATOR_SOURCE);
    set_cairo_color(cr_, clear_color);
    cairo_paint(cr_);
    cairo_set_operator(cr_, CAIRO_OPERATOR_OVER);
    cairo_scale(cr_, dpi_scale_, dpi_scale_);
    in_frame_ = true;
}

void LinuxRenderer::end_frame() {
    if (!cr_ || !in_frame_) {
        return;
    }
    while (clip_depth_ > 0) {
        cairo_restore(cr_);
        --clip_depth_;
    }
    cairo_restore(cr_);
    in_frame_ = false;

    if (window_surface_ && back_surface_) {
        cairo_t* win_cr = cairo_create(window_surface_);
        cairo_set_operator(win_cr, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_surface(win_cr, back_surface_, 0.0, 0.0);
        cairo_paint(win_cr);
        cairo_destroy(win_cr);
        cairo_surface_flush(window_surface_);
    }
}

void LinuxRenderer::resize(uint32_t physical_width, uint32_t physical_height, float dpi_scale) {
    physical_width_ = std::max<uint32_t>(1, physical_width);
    physical_height_ = std::max<uint32_t>(1, physical_height);
    dpi_scale_ = std::max(0.5f, dpi_scale);
    recreate_surfaces();
}

Size LinuxRenderer::viewport_size() const {
    return Size{
        static_cast<float>(physical_width_) / dpi_scale_,
        static_cast<float>(physical_height_) / dpi_scale_
    };
}

void LinuxRenderer::set_font_zoom(float zoom_factor) {
    const float clamped = std::clamp(zoom_factor, 0.5f, 3.0f);
    if (std::fabs(clamped - font_zoom_) < 0.001f) {
        return;
    }
    font_zoom_ = clamped;
    rebuild_fonts();
}

FontMetrics LinuxRenderer::font_metrics(FontRole role) const {
    const size_t r = static_cast<size_t>(role);
    return (r < kRoleCount) ? metrics_[r] : metrics_[0];
}

float LinuxRenderer::measure_text(std::string_view utf8, FontRole role, FontStyle style) const {
    if (utf8.empty() || !pango_context_) {
        return 0.0f;
    }
    PangoLayout* layout = pango_layout_new(pango_context_);
    pango_layout_set_font_description(layout, get_font(role, style));
    pango_layout_set_text(layout, utf8.data(), static_cast<int>(utf8.size()));
    int w_pango = 0;
    int h_pango = 0;
    pango_layout_get_size(layout, &w_pango, &h_pango);
    g_object_unref(layout);
    return static_cast<float>(w_pango) / static_cast<float>(PANGO_SCALE);
}

void LinuxRenderer::push_clip(Rect rect) {
    if (!cr_ || !in_frame_) {
        return;
    }
    cairo_save(cr_);
    cairo_rectangle(cr_, rect.x, rect.y, rect.width, rect.height);
    cairo_clip(cr_);
    ++clip_depth_;
}

void LinuxRenderer::pop_clip() {
    if (!cr_ || !in_frame_ || clip_depth_ <= 0) {
        return;
    }
    cairo_restore(cr_);
    --clip_depth_;
}

void LinuxRenderer::draw_rect(Rect rect, Color color) {
    if (!cr_ || !in_frame_ || rect.empty() || color.a == 0) {
        return;
    }
    set_cairo_color(cr_, color);
    cairo_rectangle(cr_, rect.x, rect.y, rect.width, rect.height);
    cairo_fill(cr_);
}

void LinuxRenderer::draw_rect_outline(Rect rect, Color color, float stroke_width) {
    if (!cr_ || !in_frame_ || rect.empty() || color.a == 0 || stroke_width <= 0.0f) {
        return;
    }
    const float half = stroke_width * 0.5f;
    set_cairo_color(cr_, color);
    cairo_set_line_width(cr_, stroke_width);
    cairo_rectangle(cr_,
                    rect.x + half,
                    rect.y + half,
                    std::max(0.0f, rect.width - stroke_width),
                    std::max(0.0f, rect.height - stroke_width));
    cairo_stroke(cr_);
}

void LinuxRenderer::draw_rounded_rect(Rect rect,
                                      float radius,
                                      Color fill_color,
                                      Color border_color,
                                      float border_width) {
    if (!cr_ || !in_frame_ || rect.empty()) {
        return;
    }
    if (fill_color.a > 0) {
        trace_rounded_rect(cr_, rect, radius);
        set_cairo_color(cr_, fill_color);
        cairo_fill(cr_);
    }
    if (border_color.a > 0 && border_width > 0.0f) {
        const float half = border_width * 0.5f;
        const Rect inset_rect{
            rect.x + half,
            rect.y + half,
            std::max(0.0f, rect.width - border_width),
            std::max(0.0f, rect.height - border_width)
        };
        trace_rounded_rect(cr_, inset_rect, std::max(0.0f, radius - half));
        set_cairo_color(cr_, border_color);
        cairo_set_line_width(cr_, border_width);
        cairo_stroke(cr_);
    }
}

void LinuxRenderer::draw_line(Point a, Point b, Color color, float stroke_width) {
    if (!cr_ || !in_frame_ || color.a == 0 || stroke_width <= 0.0f) {
        return;
    }
    set_cairo_color(cr_, color);
    cairo_set_line_width(cr_, stroke_width);
    cairo_move_to(cr_, a.x, a.y);
    cairo_line_to(cr_, b.x, b.y);
    cairo_stroke(cr_);
}

void LinuxRenderer::draw_text(std::string_view utf8,
                              Point origin,
                              Color color,
                              FontRole role,
                              FontStyle style) {
    if (!cr_ || !in_frame_ || !pango_context_ || utf8.empty() || color.a == 0) {
        return;
    }
    PangoLayout* layout = pango_layout_new(pango_context_);
    pango_layout_set_font_description(layout, get_font(role, style));
    pango_layout_set_text(layout, utf8.data(), static_cast<int>(utf8.size()));

    set_cairo_color(cr_, color);
    cairo_move_to(cr_, origin.x, origin.y);
    pango_cairo_show_layout(cr_, layout);
    g_object_unref(layout);
}

void LinuxRenderer::draw_text_clipped(std::string_view utf8,
                                      Rect bounds,
                                      Color color,
                                      FontRole role,
                                      FontStyle style,
                                      TextAlign align) {
    if (!cr_ || !in_frame_ || !pango_context_ || utf8.empty() || bounds.empty() || color.a == 0) {
        return;
    }

    PangoLayout* layout = pango_layout_new(pango_context_);
    pango_layout_set_font_description(layout, get_font(role, style));
    pango_layout_set_text(layout, utf8.data(), static_cast<int>(utf8.size()));

    int w_pango = 0;
    int h_pango = 0;
    pango_layout_get_size(layout, &w_pango, &h_pango);
    const float text_w = static_cast<float>(w_pango) / static_cast<float>(PANGO_SCALE);
    const float text_h = static_cast<float>(h_pango) / static_cast<float>(PANGO_SCALE);

    float draw_x = bounds.x;
    if (align == TextAlign::Center) {
        draw_x = bounds.x + (bounds.width - text_w) * 0.5f;
    } else if (align == TextAlign::Right) {
        draw_x = bounds.right() - text_w;
    }
    const float draw_y = bounds.y + (bounds.height - text_h) * 0.5f;

    push_clip(bounds);
    set_cairo_color(cr_, color);
    cairo_move_to(cr_, draw_x, draw_y);
    pango_cairo_show_layout(cr_, layout);
    pop_clip();

    g_object_unref(layout);
}

void LinuxRenderer::draw_text_runs(std::string_view utf8,
                                   Point origin,
                                   const TextRun* runs,
                                   size_t run_count,
                                   FontRole role,
                                   Color fallback_color) {
    if (!cr_ || !in_frame_ || !pango_context_ || utf8.empty()) {
        return;
    }
    if (!runs || run_count == 0) {
        draw_text(utf8, origin, fallback_color, role, FontStyle::Regular);
        return;
    }

    PangoLayout* layout = pango_layout_new(pango_context_);
    pango_layout_set_font_description(layout, get_font(role, FontStyle::Regular));
    pango_layout_set_text(layout, utf8.data(), static_cast<int>(utf8.size()));

    PangoAttrList* attrs = pango_attr_list_new();
    const size_t n = utf8.size();

    for (size_t i = 0; i < run_count; ++i) {
        const TextRun& run = runs[i];
        if (run.length == 0 || run.start >= n) {
            continue;
        }
        const guint start_idx = static_cast<guint>(run.start);
        const guint end_idx = static_cast<guint>(std::min<size_t>(n, static_cast<size_t>(run.start) + run.length));

        PangoAttribute* fg = pango_attr_foreground_new(
            color_u16(run.color.r), color_u16(run.color.g), color_u16(run.color.b));
        fg->start_index = start_idx;
        fg->end_index = end_idx;
        pango_attr_list_insert(attrs, fg);

        if (run.color.a < 255) {
            PangoAttribute* alpha = pango_attr_foreground_alpha_new(color_u16(run.color.a));
            alpha->start_index = start_idx;
            alpha->end_index = end_idx;
            pango_attr_list_insert(attrs, alpha);
        }

        if (run.style == FontStyle::Bold || run.style == FontStyle::BoldItalic) {
            PangoAttribute* wt = pango_attr_weight_new(PANGO_WEIGHT_SEMIBOLD);
            wt->start_index = start_idx;
            wt->end_index = end_idx;
            pango_attr_list_insert(attrs, wt);
        }
        if (run.style == FontStyle::Italic || run.style == FontStyle::BoldItalic) {
            PangoAttribute* st = pango_attr_style_new(PANGO_STYLE_ITALIC);
            st->start_index = start_idx;
            st->end_index = end_idx;
            pango_attr_list_insert(attrs, st);
        }
    }

    pango_layout_set_attributes(layout, attrs);
    pango_attr_list_unref(attrs);

    set_cairo_color(cr_, fallback_color);
    cairo_move_to(cr_, origin.x, origin.y);
    pango_cairo_show_layout(cr_, layout);
    g_object_unref(layout);
}

} // namespace lotion
