#pragma once

#include "lotion/renderer.hpp"

#include <X11/Xlib.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <pango/pangocairo.h>

#include <array>
#include <cstdint>
#include <string>

namespace lotion {

class LinuxRenderer final : public Renderer {
public:
    LinuxRenderer() = default;
    ~LinuxRenderer() override;

    LinuxRenderer(const LinuxRenderer&) = delete;
    LinuxRenderer& operator=(const LinuxRenderer&) = delete;

    bool initialize(Display* display,
                    Window window,
                    Visual* visual,
                    uint32_t physical_width,
                    uint32_t physical_height,
                    float dpi_scale);
    void shutdown();

    bool save_png(const std::string& utf8_path) const;

    // Renderer interface
    void begin_frame(Color clear_color) override;
    void end_frame() override;
    void resize(uint32_t physical_width, uint32_t physical_height, float dpi_scale) override;

    float dpi_scale() const override { return dpi_scale_; }
    Size viewport_size() const override;
    void set_font_zoom(float zoom_factor) override;
    float font_zoom() const override { return font_zoom_; }
    FontMetrics font_metrics(FontRole role) const override;
    float measure_text(std::string_view utf8,
                       FontRole role,
                       FontStyle style = FontStyle::Regular) const override;

    void push_clip(Rect rect) override;
    void pop_clip() override;

    void draw_rect(Rect rect, Color color) override;
    void draw_rect_outline(Rect rect, Color color, float stroke_width = 1.0f) override;
    void draw_rounded_rect(Rect rect,
                           float radius,
                           Color fill_color,
                           Color border_color = Color{0, 0, 0, 0},
                           float border_width = 0.0f) override;
    void draw_line(Point a, Point b, Color color, float stroke_width = 1.0f) override;

    void draw_text(std::string_view utf8,
                   Point origin,
                   Color color,
                   FontRole role = FontRole::UI,
                   FontStyle style = FontStyle::Regular) override;

    void draw_text_clipped(std::string_view utf8,
                           Rect bounds,
                           Color color,
                           FontRole role = FontRole::UI,
                           FontStyle style = FontStyle::Regular,
                           TextAlign align = TextAlign::Left) override;

    void draw_text_runs(std::string_view utf8,
                        Point origin,
                        const TextRun* runs,
                        size_t run_count,
                        FontRole role = FontRole::Code,
                        Color fallback_color = Color::from_hex(0xc0caf5)) override;

private:
    static constexpr size_t kRoleCount = 4;
    static constexpr size_t kStyleCount = 4;

    bool recreate_surfaces();
    void rebuild_fonts();
    PangoFontDescription* get_font(FontRole role, FontStyle style) const;

    Display* display_ = nullptr;
    Window window_ = 0;
    Visual* visual_ = nullptr;

    uint32_t physical_width_ = 1;
    uint32_t physical_height_ = 1;
    float dpi_scale_ = 1.0f;
    float font_zoom_ = 1.0f;

    cairo_surface_t* window_surface_ = nullptr;
    cairo_surface_t* back_surface_ = nullptr;
    cairo_t* cr_ = nullptr;
    PangoContext* pango_context_ = nullptr;

    bool in_frame_ = false;
    int clip_depth_ = 0;

    std::array<std::array<PangoFontDescription*, kStyleCount>, kRoleCount> fonts_{};
    std::array<FontMetrics, kRoleCount> metrics_{};
};

} // namespace lotion
