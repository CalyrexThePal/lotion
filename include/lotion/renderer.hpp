#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace lotion {

struct Color {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    uint8_t a = 255;

    static constexpr Color from_hex(uint32_t rgb, uint8_t alpha = 255) noexcept {
        return Color{
            static_cast<uint8_t>((rgb >> 16) & 0xFFu),
            static_cast<uint8_t>((rgb >> 8) & 0xFFu),
            static_cast<uint8_t>(rgb & 0xFFu),
            alpha
        };
    }

    static constexpr Color from_rgba(uint32_t rgba) noexcept {
        return Color{
            static_cast<uint8_t>((rgba >> 24) & 0xFFu),
            static_cast<uint8_t>((rgba >> 16) & 0xFFu),
            static_cast<uint8_t>((rgba >> 8) & 0xFFu),
            static_cast<uint8_t>(rgba & 0xFFu)
        };
    }

    constexpr Color with_alpha(uint8_t alpha) const noexcept {
        return Color{r, g, b, alpha};
    }

    constexpr float rf() const noexcept { return static_cast<float>(r) / 255.0f; }
    constexpr float gf() const noexcept { return static_cast<float>(g) / 255.0f; }
    constexpr float bf() const noexcept { return static_cast<float>(b) / 255.0f; }
    constexpr float af() const noexcept { return static_cast<float>(a) / 255.0f; }

    constexpr bool operator==(const Color&) const noexcept = default;
};

struct Point {
    float x = 0.0f;
    float y = 0.0f;

    constexpr bool operator==(const Point&) const noexcept = default;
};

struct Size {
    float width = 0.0f;
    float height = 0.0f;

    constexpr bool empty() const noexcept { return width <= 0.0f || height <= 0.0f; }
    constexpr bool operator==(const Size&) const noexcept = default;
};

struct Rect {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;

    constexpr float right() const noexcept { return x + width; }
    constexpr float bottom() const noexcept { return y + height; }
    constexpr bool empty() const noexcept { return width <= 0.0f || height <= 0.0f; }

    constexpr bool contains(float px, float py) const noexcept {
        return px >= x && px < (x + width) && py >= y && py < (y + height);
    }

    constexpr bool contains(Point p) const noexcept {
        return contains(p.x, p.y);
    }

    constexpr Rect inset(float dx, float dy) const noexcept {
        const float w = (width - 2.0f * dx) > 0.0f ? (width - 2.0f * dx) : 0.0f;
        const float h = (height - 2.0f * dy) > 0.0f ? (height - 2.0f * dy) : 0.0f;
        return Rect{x + dx, y + dy, w, h};
    }

    constexpr bool operator==(const Rect&) const noexcept = default;
};

enum class FontRole : uint8_t {
    Code = 0,
    UI,
    Bold,
    Minimap
};

enum class FontStyle : uint8_t {
    Regular = 0,
    Bold = 1,
    Italic = 2,
    BoldItalic = 3
};

enum class TextAlign : uint8_t {
    Left = 0,
    Center,
    Right
};

struct FontMetrics {
    float font_size = 14.0f;
    float line_height = 20.0f;
    float ascent = 15.0f;
    float descent = 5.0f;
    float char_advance = 8.4f;
};

// A styled byte range inside a UTF-8 string passed to draw_text_runs().
// Runs should be sorted by start and non-overlapping. Any uncovered byte spans
// are drawn with the fallback color and FontStyle::Regular.
struct TextRun {
    uint32_t start = 0;
    uint32_t length = 0;
    Color color{};
    FontStyle style = FontStyle::Regular;
};

class Renderer {
public:
    virtual ~Renderer() = default;

    // Frame lifecycle
    virtual void begin_frame(Color clear_color) = 0;
    virtual void end_frame() = 0;
    virtual void resize(uint32_t physical_width, uint32_t physical_height, float dpi_scale) = 0;

    // Display & typography metrics (logical DIP coordinates)
    virtual float dpi_scale() const = 0;
    virtual Size viewport_size() const = 0;
    virtual void set_font_zoom(float zoom_factor) = 0;
    virtual float font_zoom() const = 0;
    virtual FontMetrics font_metrics(FontRole role) const = 0;
    virtual float measure_text(std::string_view utf8,
                               FontRole role,
                               FontStyle style = FontStyle::Regular) const = 0;

    // Hierarchical axis-aligned clip stack
    virtual void push_clip(Rect rect) = 0;
    virtual void pop_clip() = 0;

    // 2D primitives
    virtual void draw_rect(Rect rect, Color color) = 0;
    virtual void draw_rect_outline(Rect rect, Color color, float stroke_width = 1.0f) = 0;
    virtual void draw_rounded_rect(Rect rect,
                                   float radius,
                                   Color fill_color,
                                   Color border_color = Color{0, 0, 0, 0},
                                   float border_width = 0.0f) = 0;
    virtual void draw_line(Point a, Point b, Color color, float stroke_width = 1.0f) = 0;

    // Text rendering (origin is top-left of the line box)
    virtual void draw_text(std::string_view utf8,
                           Point origin,
                           Color color,
                           FontRole role = FontRole::UI,
                           FontStyle style = FontStyle::Regular) = 0;

    virtual void draw_text_clipped(std::string_view utf8,
                                   Rect bounds,
                                   Color color,
                                   FontRole role = FontRole::UI,
                                   FontStyle style = FontStyle::Regular,
                                   TextAlign align = TextAlign::Left) = 0;

    virtual void draw_text_runs(std::string_view utf8,
                                Point origin,
                                const TextRun* runs,
                                size_t run_count,
                                FontRole role = FontRole::Code,
                                Color fallback_color = Color::from_hex(0xc0caf5)) = 0;

    void draw_text_runs(std::string_view utf8,
                        Point origin,
                        std::span<const TextRun> runs,
                        FontRole role = FontRole::Code,
                        Color fallback_color = Color::from_hex(0xc0caf5)) {
        draw_text_runs(utf8, origin, runs.data(), runs.size(), role, fallback_color);
    }
};

} // namespace lotion
