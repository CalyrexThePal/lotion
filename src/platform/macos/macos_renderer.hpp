#pragma once

#include "lotion/renderer.hpp"

#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>

#include <array>
#include <cstdint>

namespace lotion {

class MacOSRenderer final : public Renderer {
public:
    MacOSRenderer() = default;
    ~MacOSRenderer() override;

    MacOSRenderer(const MacOSRenderer&) = delete;
    MacOSRenderer& operator=(const MacOSRenderer&) = delete;

    bool initialize(uint32_t physical_width, uint32_t physical_height, float dpi_scale);
    void shutdown();

    // Bound by LotionView::drawRect: before invoking WindowCallbacks::on_paint.
    void set_context(CGContextRef ctx) { ctx_ = ctx; }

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

    void rebuild_fonts();
    CTFontRef get_font(FontRole role, FontStyle style) const;

    CGContextRef ctx_ = nullptr;
    CGColorSpaceRef color_space_ = nullptr;

    uint32_t physical_width_ = 1;
    uint32_t physical_height_ = 1;
    float dpi_scale_ = 1.0f;
    float font_zoom_ = 1.0f;

    bool in_frame_ = false;
    int clip_depth_ = 0;

    std::array<std::array<CTFontRef, kStyleCount>, kRoleCount> fonts_{};
    std::array<FontMetrics, kRoleCount> metrics_{};
};

} // namespace lotion
