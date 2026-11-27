#pragma once

#include "lotion/renderer.hpp"

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace lotion {

class Win32Renderer final : public Renderer {
public:
    Win32Renderer() = default;
    ~Win32Renderer() override;

    Win32Renderer(const Win32Renderer&) = delete;
    Win32Renderer& operator=(const Win32Renderer&) = delete;

    bool initialize(HWND hwnd, uint32_t physical_width, uint32_t physical_height, float dpi_scale);
    void shutdown();

    // Render one frame directly to a GDI HDC (used by WM_PRINTCLIENT and screenshot capture).
    bool render_to_dc(HDC hdc,
                      uint32_t physical_width,
                      uint32_t physical_height,
                      const std::function<void(Renderer&)>& paint_cb);

    // Render offscreen at current window size and save as PNG (or BMP if .bmp).
    bool capture_screenshot(const std::string& utf8_path,
                            const std::function<void(Renderer&)>& paint_cb);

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

    bool create_device_resources();
    void discard_device_resources();
    void resolve_font_families();
    void rebuild_text_formats();
    void clear_brush_cache();
    ID2D1SolidColorBrush* get_brush(Color color);
    IDWriteTextFormat* get_text_format(FontRole role, FontStyle style) const;

    HWND hwnd_ = nullptr;
    uint32_t physical_width_ = 1;
    uint32_t physical_height_ = 1;
    float dpi_scale_ = 1.0f;
    float font_zoom_ = 1.0f;

    ID2D1Factory* d2d_factory_ = nullptr;
    IDWriteFactory* dwrite_factory_ = nullptr;
    ID2D1HwndRenderTarget* hwnd_target_ = nullptr;
    ID2D1RenderTarget* active_target_ = nullptr;

    bool in_frame_ = false;
    int clip_depth_ = 0;

    std::wstring code_font_family_ = L"Consolas";
    std::wstring ui_font_family_ = L"Segoe UI";

    std::array<std::array<IDWriteTextFormat*, kStyleCount>, kRoleCount> text_formats_{};
    std::array<FontMetrics, kRoleCount> metrics_{};

    // Cached solid color brushes keyed by packed RGBA on the active render target
    std::unordered_map<uint32_t, ID2D1SolidColorBrush*> brush_cache_;
    ID2D1RenderTarget* brush_cache_owner_ = nullptr;
};

} // namespace lotion
