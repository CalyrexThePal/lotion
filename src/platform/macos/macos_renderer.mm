#import "macos_renderer.hpp"

#import <CoreFoundation/CoreFoundation.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace lotion {

namespace {

CGColorRef create_cg_color(CGColorSpaceRef cs, Color c) {
    const CGFloat comps[4] = {
        static_cast<CGFloat>(c.rf()),
        static_cast<CGFloat>(c.gf()),
        static_cast<CGFloat>(c.bf()),
        static_cast<CGFloat>(c.af())
    };
    return CGColorCreate(cs, comps);
}

CTFontRef create_mono_font(CGFloat size, FontStyle style) {
    static const CFStringRef kCandidates[] = {
        CFSTR("JetBrains Mono"),
        CFSTR("SF Mono"),
        CFSTR("Menlo"),
        CFSTR("Monaco")
    };

    CTFontRef base = nullptr;
    for (CFStringRef name : kCandidates) {
        CTFontDescriptorRef desc = CTFontDescriptorCreateWithNameAndSize(name, size);
        if (desc) {
            CTFontRef candidate = CTFontCreateWithFontDescriptor(desc, size, nullptr);
            CFRelease(desc);
            if (candidate) {
                CFStringRef actual = CTFontCopyFamilyName(candidate);
                const bool matched = actual && CFStringCompare(actual, name, kCFCompareCaseInsensitive) == kCFCompareEqualTo;
                if (actual) CFRelease(actual);
                if (matched) {
                    base = candidate;
                    break;
                }
                CFRelease(candidate);
            }
        }
    }
    if (!base) {
        base = CTFontCreateWithName(CFSTR("Menlo"), size, nullptr);
    }

    CTFontSymbolicTraits traits = 0;
    if (style == FontStyle::Bold || style == FontStyle::BoldItalic) {
        traits |= kCTFontTraitBold;
    }
    if (style == FontStyle::Italic || style == FontStyle::BoldItalic) {
        traits |= kCTFontTraitItalic;
    }
    if (traits != 0 && base) {
        CTFontRef styled = CTFontCreateCopyWithSymbolicTraits(base, size, nullptr, traits, traits);
        if (styled) {
            CFRelease(base);
            return styled;
        }
    }
    return base;
}

CTFontRef create_ui_font(CGFloat size, FontRole role, FontStyle style) {
    CTFontRef base = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, size, nullptr);
    if (!base) {
        base = CTFontCreateWithName(CFSTR("Helvetica Neue"), size, nullptr);
    }

    CTFontSymbolicTraits traits = 0;
    if (role == FontRole::Bold || style == FontStyle::Bold || style == FontStyle::BoldItalic) {
        traits |= kCTFontTraitBold;
    }
    if (style == FontStyle::Italic || style == FontStyle::BoldItalic) {
        traits |= kCTFontTraitItalic;
    }
    if (traits != 0 && base) {
        CTFontRef styled = CTFontCreateCopyWithSymbolicTraits(base, size, nullptr, traits, traits);
        if (styled) {
            CFRelease(base);
            return styled;
        }
    }
    return base;
}

// Map UTF-8 byte offsets -> UTF-16 code unit indices (CFString / CoreText indexing).
void build_utf8_to_utf16_map(std::string_view utf8, std::vector<CFIndex>& byte_to_u16) {
    byte_to_u16.resize(utf8.size() + 1);
    CFIndex u16_pos = 0;
    size_t i = 0;
    const size_t n = utf8.size();
    while (i < n) {
        const uint8_t b0 = static_cast<uint8_t>(utf8[i]);
        size_t seq_len = 1;
        CFIndex u16_step = 1;
        if (b0 < 0x80u) {
            seq_len = 1;
        } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < n) {
            seq_len = 2;
        } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < n) {
            seq_len = 3;
        } else if ((b0 & 0xF8u) == 0xF0u && i + 3 < n) {
            seq_len = 4;
            u16_step = 2; // surrogate pair in UTF-16
        }
        for (size_t k = 0; k < seq_len; ++k) {
            byte_to_u16[i + k] = u16_pos;
        }
        u16_pos += u16_step;
        i += seq_len;
    }
    byte_to_u16[n] = u16_pos;
}

} // namespace

MacOSRenderer::~MacOSRenderer() {
    shutdown();
}

bool MacOSRenderer::initialize(uint32_t physical_width, uint32_t physical_height, float dpi_scale) {
    physical_width_ = std::max<uint32_t>(1, physical_width);
    physical_height_ = std::max<uint32_t>(1, physical_height);
    dpi_scale_ = std::max(0.5f, dpi_scale);
    color_space_ = CGColorSpaceCreateDeviceRGB();
    rebuild_fonts();
    return color_space_ != nullptr;
}

void MacOSRenderer::shutdown() {
    for (auto& role_arr : fonts_) {
        for (auto*& font : role_arr) {
            if (font) {
                CFRelease(font);
                font = nullptr;
            }
        }
    }
    if (color_space_) {
        CGColorSpaceRelease(color_space_);
        color_space_ = nullptr;
    }
    ctx_ = nullptr;
}

void MacOSRenderer::rebuild_fonts() {
    for (auto& role_arr : fonts_) {
        for (auto*& font : role_arr) {
            if (font) {
                CFRelease(font);
                font = nullptr;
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

    for (size_t r = 0; r < kRoleCount; ++r) {
        const FontRole role = static_cast<FontRole>(r);
        const bool is_mono = (role == FontRole::Code || role == FontRole::Minimap);
        const float size = sizes[r];

        for (size_t s = 0; s < kStyleCount; ++s) {
            const FontStyle style = static_cast<FontStyle>(s);
            fonts_[r][s] = is_mono ? create_mono_font(size, style) : create_ui_font(size, role, style);
        }

        FontMetrics m{};
        m.font_size = size;
        if (CTFontRef f = fonts_[r][0]) {
            m.ascent = static_cast<float>(CTFontGetAscent(f));
            m.descent = static_cast<float>(CTFontGetDescent(f));
            const float leading = static_cast<float>(CTFontGetLeading(f));
            const float raw_h = m.ascent + m.descent + leading;
            if (role == FontRole::Code) {
                m.line_height = std::ceil(std::max(raw_h * 1.18f, size * 1.48f));
            } else if (role == FontRole::Minimap) {
                m.line_height = std::max(2.5f, std::ceil(size * 1.15f));
            } else {
                m.line_height = std::ceil(std::max(raw_h * 1.15f, size * 1.40f));
            }

            UniChar ch = 'M';
            CGGlyph glyph = 0;
            if (CTFontGetGlyphsForCharacters(f, &ch, &glyph, 1)) {
                m.char_advance = static_cast<float>(
                    CTFontGetAdvancesForGlyphs(f, kCTFontOrientationHorizontal, &glyph, nullptr, 1));
            } else {
                m.char_advance = size * 0.60f;
            }
        }
        metrics_[r] = m;
    }
}

CTFontRef MacOSRenderer::get_font(FontRole role, FontStyle style) const {
    const size_t r = static_cast<size_t>(role);
    const size_t s = static_cast<size_t>(style);
    if (r >= kRoleCount || s >= kStyleCount) {
        return fonts_[0][0];
    }
    return fonts_[r][s] ? fonts_[r][s] : fonts_[r][0];
}

void MacOSRenderer::begin_frame(Color clear_color) {
    if (!ctx_) {
        return;
    }
    clip_depth_ = 0;
    CGContextSaveGState(ctx_);
    CGContextSetShouldAntialias(ctx_, true);
    CGContextSetShouldSmoothFonts(ctx_, true);
    CGContextSetAllowsFontSmoothing(ctx_, true);
    CGContextSetAllowsFontSubpixelPositioning(ctx_, true);
    CGContextSetShouldSubpixelPositionFonts(ctx_, true);

    const Size vp = viewport_size();
    CGColorRef bg = create_cg_color(color_space_, clear_color);
    CGContextSetFillColorWithColor(ctx_, bg);
    CGContextFillRect(ctx_, CGRectMake(0, 0, vp.width, vp.height));
    CGColorRelease(bg);

    in_frame_ = true;
}

void MacOSRenderer::end_frame() {
    if (!ctx_ || !in_frame_) {
        return;
    }
    while (clip_depth_ > 0) {
        CGContextRestoreGState(ctx_);
        --clip_depth_;
    }
    CGContextRestoreGState(ctx_);
    in_frame_ = false;
}

void MacOSRenderer::resize(uint32_t physical_width, uint32_t physical_height, float dpi_scale) {
    physical_width_ = std::max<uint32_t>(1, physical_width);
    physical_height_ = std::max<uint32_t>(1, physical_height);
    dpi_scale_ = std::max(0.5f, dpi_scale);
}

Size MacOSRenderer::viewport_size() const {
    return Size{
        static_cast<float>(physical_width_) / dpi_scale_,
        static_cast<float>(physical_height_) / dpi_scale_
    };
}

void MacOSRenderer::set_font_zoom(float zoom_factor) {
    const float clamped = std::clamp(zoom_factor, 0.5f, 3.0f);
    if (std::fabs(clamped - font_zoom_) < 0.001f) {
        return;
    }
    font_zoom_ = clamped;
    rebuild_fonts();
}

FontMetrics MacOSRenderer::font_metrics(FontRole role) const {
    const size_t r = static_cast<size_t>(role);
    return (r < kRoleCount) ? metrics_[r] : metrics_[0];
}

float MacOSRenderer::measure_text(std::string_view utf8, FontRole role, FontStyle style) const {
    if (utf8.empty()) {
        return 0.0f;
    }
    CTFontRef font = get_font(role, style);
    if (!font) {
        return 0.0f;
    }
    CFStringRef str = CFStringCreateWithBytes(
        kCFAllocatorDefault,
        reinterpret_cast<const UInt8*>(utf8.data()),
        static_cast<CFIndex>(utf8.size()),
        kCFStringEncodingUTF8,
        false);
    if (!str) {
        return 0.0f;
    }
    const void* keys[] = {kCTFontAttributeName};
    const void* vals[] = {font};
    CFDictionaryRef attrs = CFDictionaryCreate(
        kCFAllocatorDefault, keys, vals, 1,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFAttributedStringRef astr = CFAttributedStringCreate(kCFAllocatorDefault, str, attrs);
    CTLineRef line = CTLineCreateWithAttributedString(astr);
    const double width = CTLineGetTypographicBounds(line, nullptr, nullptr, nullptr);

    CFRelease(line);
    CFRelease(astr);
    CFRelease(attrs);
    CFRelease(str);
    return static_cast<float>(width);
}

void MacOSRenderer::push_clip(Rect rect) {
    if (!ctx_ || !in_frame_) {
        return;
    }
    CGContextSaveGState(ctx_);
    CGContextClipToRect(ctx_, CGRectMake(rect.x, rect.y, rect.width, rect.height));
    ++clip_depth_;
}

void MacOSRenderer::pop_clip() {
    if (!ctx_ || !in_frame_ || clip_depth_ <= 0) {
        return;
    }
    CGContextRestoreGState(ctx_);
    --clip_depth_;
}

void MacOSRenderer::draw_rect(Rect rect, Color color) {
    if (!ctx_ || !in_frame_ || rect.empty() || color.a == 0) {
        return;
    }
    CGColorRef fill = create_cg_color(color_space_, color);
    CGContextSetFillColorWithColor(ctx_, fill);
    CGContextFillRect(ctx_, CGRectMake(rect.x, rect.y, rect.width, rect.height));
    CGColorRelease(fill);
}

void MacOSRenderer::draw_rect_outline(Rect rect, Color color, float stroke_width) {
    if (!ctx_ || !in_frame_ || rect.empty() || color.a == 0 || stroke_width <= 0.0f) {
        return;
    }
    const float half = stroke_width * 0.5f;
    CGColorRef stroke = create_cg_color(color_space_, color);
    CGContextSetStrokeColorWithColor(ctx_, stroke);
    CGContextSetLineWidth(ctx_, stroke_width);
    CGContextStrokeRect(ctx_, CGRectMake(
        rect.x + half,
        rect.y + half,
        std::max(0.0f, rect.width - stroke_width),
        std::max(0.0f, rect.height - stroke_width)));
    CGColorRelease(stroke);
}

void MacOSRenderer::draw_rounded_rect(Rect rect,
                                      float radius,
                                      Color fill_color,
                                      Color border_color,
                                      float border_width) {
    if (!ctx_ || !in_frame_ || rect.empty()) {
        return;
    }
    const float r = std::max(0.0f, std::min({radius, rect.width * 0.5f, rect.height * 0.5f}));

    if (fill_color.a > 0) {
        CGPathRef path = CGPathCreateWithRoundedRect(
            CGRectMake(rect.x, rect.y, rect.width, rect.height), r, r, nullptr);
        CGColorRef fill = create_cg_color(color_space_, fill_color);
        CGContextSetFillColorWithColor(ctx_, fill);
        CGContextAddPath(ctx_, path);
        CGContextFillPath(ctx_);
        CGColorRelease(fill);
        CGPathRelease(path);
    }
    if (border_color.a > 0 && border_width > 0.0f) {
        const float half = border_width * 0.5f;
        const float ir = std::max(0.0f, r - half);
        CGPathRef path = CGPathCreateWithRoundedRect(
            CGRectMake(rect.x + half, rect.y + half,
                       std::max(0.0f, rect.width - border_width),
                       std::max(0.0f, rect.height - border_width)),
            ir, ir, nullptr);
        CGColorRef stroke = create_cg_color(color_space_, border_color);
        CGContextSetStrokeColorWithColor(ctx_, stroke);
        CGContextSetLineWidth(ctx_, border_width);
        CGContextAddPath(ctx_, path);
        CGContextStrokePath(ctx_);
        CGColorRelease(stroke);
        CGPathRelease(path);
    }
}

void MacOSRenderer::draw_line(Point a, Point b, Color color, float stroke_width) {
    if (!ctx_ || !in_frame_ || color.a == 0 || stroke_width <= 0.0f) {
        return;
    }
    CGColorRef stroke = create_cg_color(color_space_, color);
    CGContextSetStrokeColorWithColor(ctx_, stroke);
    CGContextSetLineWidth(ctx_, stroke_width);
    CGContextBeginPath(ctx_);
    CGContextMoveToPoint(ctx_, a.x, a.y);
    CGContextAddLineToPoint(ctx_, b.x, b.y);
    CGContextStrokePath(ctx_);
    CGColorRelease(stroke);
}

void MacOSRenderer::draw_text(std::string_view utf8,
                              Point origin,
                              Color color,
                              FontRole role,
                              FontStyle style) {
    if (!ctx_ || !in_frame_ || utf8.empty() || color.a == 0) {
        return;
    }
    CTFontRef font = get_font(role, style);
    if (!font) {
        return;
    }
    CFStringRef str = CFStringCreateWithBytes(
        kCFAllocatorDefault,
        reinterpret_cast<const UInt8*>(utf8.data()),
        static_cast<CFIndex>(utf8.size()),
        kCFStringEncodingUTF8,
        false);
    if (!str) {
        return;
    }

    CGColorRef fg = create_cg_color(color_space_, color);
    const void* keys[] = {kCTFontAttributeName, kCTForegroundColorAttributeName};
    const void* vals[] = {font, fg};
    CFDictionaryRef attrs = CFDictionaryCreate(
        kCFAllocatorDefault, keys, vals, 2,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFAttributedStringRef astr = CFAttributedStringCreate(kCFAllocatorDefault, str, attrs);
    CTLineRef line = CTLineCreateWithAttributedString(astr);

    const FontMetrics m = font_metrics(role);
    CGContextSaveGState(ctx_);
    CGContextSetTextMatrix(ctx_, CGAffineTransformMakeScale(1.0, -1.0));
    CGContextSetTextPosition(ctx_, origin.x, origin.y + m.ascent);
    CTLineDraw(line, ctx_);
    CGContextRestoreGState(ctx_);

    CFRelease(line);
    CFRelease(astr);
    CFRelease(attrs);
    CGColorRelease(fg);
    CFRelease(str);
}

void MacOSRenderer::draw_text_clipped(std::string_view utf8,
                                      Rect bounds,
                                      Color color,
                                      FontRole role,
                                      FontStyle style,
                                      TextAlign align) {
    if (!ctx_ || !in_frame_ || utf8.empty() || bounds.empty() || color.a == 0) {
        return;
    }
    const FontMetrics m = font_metrics(role);
    const float text_w = measure_text(utf8, role, style);
    float draw_x = bounds.x;
    if (align == TextAlign::Center) {
        draw_x = bounds.x + (bounds.width - text_w) * 0.5f;
    } else if (align == TextAlign::Right) {
        draw_x = bounds.right() - text_w;
    }
    const float glyph_h = m.ascent + m.descent;
    const float draw_y = bounds.y + (bounds.height - glyph_h) * 0.5f;

    push_clip(bounds);
    draw_text(utf8, Point{draw_x, draw_y}, color, role, style);
    pop_clip();
}

void MacOSRenderer::draw_text_runs(std::string_view utf8,
                                   Point origin,
                                   const TextRun* runs,
                                   size_t run_count,
                                   FontRole role,
                                   Color fallback_color) {
    if (!ctx_ || !in_frame_ || utf8.empty()) {
        return;
    }
    if (!runs || run_count == 0) {
        draw_text(utf8, origin, fallback_color, role, FontStyle::Regular);
        return;
    }

    CFStringRef str = CFStringCreateWithBytes(
        kCFAllocatorDefault,
        reinterpret_cast<const UInt8*>(utf8.data()),
        static_cast<CFIndex>(utf8.size()),
        kCFStringEncodingUTF8,
        false);
    if (!str) {
        return;
    }

    const CFIndex u16_total = CFStringGetLength(str);
    CFMutableAttributedStringRef mastr = CFAttributedStringCreateMutable(kCFAllocatorDefault, u16_total);
    CFAttributedStringReplaceString(mastr, CFRangeMake(0, 0), str);

    CTFontRef base_font = get_font(role, FontStyle::Regular);
    CGColorRef base_color = create_cg_color(color_space_, fallback_color);
    const CFRange full_range = CFRangeMake(0, u16_total);
    CFAttributedStringSetAttribute(mastr, full_range, kCTFontAttributeName, base_font);
    CFAttributedStringSetAttribute(mastr, full_range, kCTForegroundColorAttributeName, base_color);

    std::vector<CFIndex> byte_to_u16;
    build_utf8_to_utf16_map(utf8, byte_to_u16);

    const size_t n = utf8.size();
    for (size_t i = 0; i < run_count; ++i) {
        const TextRun& run = runs[i];
        if (run.length == 0 || run.start >= n) {
            continue;
        }
        const size_t b_end = std::min<size_t>(n, static_cast<size_t>(run.start) + run.length);
        const CFIndex u16_start = std::min(byte_to_u16[run.start], u16_total);
        const CFIndex u16_end = std::min(byte_to_u16[b_end], u16_total);
        if (u16_end <= u16_start) {
            continue;
        }
        const CFRange range = CFRangeMake(u16_start, u16_end - u16_start);

        CGColorRef run_color = create_cg_color(color_space_, run.color);
        CFAttributedStringSetAttribute(mastr, range, kCTForegroundColorAttributeName, run_color);
        CGColorRelease(run_color);

        if (run.style != FontStyle::Regular) {
            if (CTFontRef styled_font = get_font(role, run.style)) {
                CFAttributedStringSetAttribute(mastr, range, kCTFontAttributeName, styled_font);
            }
        }
    }

    CTLineRef line = CTLineCreateWithAttributedString(mastr);
    const FontMetrics m = font_metrics(role);

    CGContextSaveGState(ctx_);
    CGContextSetTextMatrix(ctx_, CGAffineTransformMakeScale(1.0, -1.0));
    CGContextSetTextPosition(ctx_, origin.x, origin.y + m.ascent);
    CTLineDraw(line, ctx_);
    CGContextRestoreGState(ctx_);

    CFRelease(line);
    CGColorRelease(base_color);
    CFRelease(mastr);
    CFRelease(str);
}

} // namespace lotion
