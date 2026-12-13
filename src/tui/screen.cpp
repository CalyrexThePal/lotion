#include "screen.hpp"

#include "terminal.hpp"

#include "lotion/encoding.hpp"

#include <algorithm>
#include <cstdio>

namespace lotion::tui {

int cell_width(char32_t cp) noexcept {
    return codepoint_display_width(cp);
}

int text_width(std::string_view utf8) noexcept {
    int w = 0;
    size_t i = 0;
    while (i < utf8.size()) {
        size_t len = 1;
        const char32_t cp = utf8_decode_at(utf8, i, &len);
        w += cell_width(cp);
        i += len;
    }
    return w;
}

void Screen::resize(int width, int height) {
    width = std::max(1, width);
    height = std::max(1, height);
    if (width == width_ && height == height_) return;
    width_ = width;
    height_ = height;
    back_.assign(static_cast<size_t>(width_ * height_), Cell{});
    front_.assign(back_.size(), Cell{});
    front_valid_ = false;
}

void Screen::clear(const Style& style) {
    std::fill(back_.begin(), back_.end(), Cell{U' ', style});
}

void Screen::fill(int x, int y, int w, int h, const Style& style, char32_t ch) {
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(width_, x + w);
    const int y1 = std::min(height_, y + h);
    for (int yy = y0; yy < y1; ++yy) {
        for (int xx = x0; xx < x1; ++xx) {
            *at(xx, yy) = Cell{ch, style};
        }
    }
}

int Screen::put(int x, int y, char32_t ch, const Style& style, int clip_x) {
    if (clip_x < 0 || clip_x > width_) clip_x = width_;
    if (y < 0 || y >= height_ || x < 0 || x >= clip_x) return 0;
    const int w = cell_width(ch);
    // Overwriting half of an existing wide character: blank the other half.
    if (at(x, y)->ch == 0 && x > 0) at(x - 1, y)->ch = U' ';
    if (w == 2) {
        if (x + 1 >= clip_x) {
            *at(x, y) = Cell{U' ', style};
            return 1;
        }
        if (x + 2 < width_ && at(x + 2, y)->ch == 0) at(x + 2, y)->ch = U' ';
        *at(x, y) = Cell{ch, style};
        *at(x + 1, y) = Cell{0, style};
        return 2;
    }
    if (x + 1 < width_ && at(x + 1, y)->ch == 0) at(x + 1, y)->ch = U' ';
    *at(x, y) = Cell{ch, style};
    return 1;
}

int Screen::text(int x, int y, std::string_view utf8, const Style& style, int clip_x) {
    if (clip_x < 0 || clip_x > width_) clip_x = width_;
    size_t i = 0;
    while (i < utf8.size() && x < clip_x) {
        size_t len = 1;
        char32_t cp = utf8_decode_at(utf8, i, &len);
        if (cp < 0x20 || cp == 0x7F) cp = U'?';
        const int w = put(x, y, cp, style, clip_x);
        if (w == 0) break;
        x += w;
        i += len;
    }
    return x;
}

void Screen::set_style(int x, int y, const Style& style) {
    if (x < 0 || y < 0 || x >= width_ || y >= height_) return;
    at(x, y)->style = style;
}

void Screen::set_bg(int x, int y, uint32_t bg) {
    if (x < 0 || y < 0 || x >= width_ || y >= height_) return;
    at(x, y)->style.bg = bg;
}

const Cell& Screen::cell(int x, int y) const {
    static const Cell kBlank{};
    if (x < 0 || y < 0 || x >= width_ || y >= height_) return kBlank;
    return back_[static_cast<size_t>(y * width_ + x)];
}

std::string Screen::row_text(int y) const {
    std::string out;
    for (int x = 0; x < width_; ++x) {
        const char32_t ch = cell(x, y).ch;
        if (ch != 0) append_utf8(out, ch);
    }
    return out;
}

namespace {

int nearest_256(uint32_t rgb) {
    const int r = static_cast<int>((rgb >> 16) & 0xFF);
    const int g = static_cast<int>((rgb >> 8) & 0xFF);
    const int b = static_cast<int>(rgb & 0xFF);
    auto level = [](int v) { return v < 48 ? 0 : (v < 115 ? 1 : (v - 35) / 40); };
    static constexpr int steps[6] = {0, 95, 135, 175, 215, 255};
    const int ri = level(r), gi = level(g), bi = level(b);
    const int cube = 16 + 36 * ri + 6 * gi + bi;
    const int cr = steps[ri], cg = steps[gi], cb = steps[bi];
    const int avg = (r + g + b) / 3;
    const int gray_i = avg > 238 ? 23 : (avg < 8 ? 0 : (avg - 8) / 10);
    const int gv = 8 + gray_i * 10;
    auto dist = [&](int rr, int gg, int bb) {
        return (rr - r) * (rr - r) + (gg - g) * (gg - g) + (bb - b) * (bb - b);
    };
    return dist(gv, gv, gv) < dist(cr, cg, cb) ? 232 + gray_i : cube;
}

void append_color(std::string& out, bool fg, uint32_t rgb, bool truecolor) {
    char buf[32];
    if (truecolor) {
        std::snprintf(buf, sizeof buf, "%d;2;%u;%u;%u", fg ? 38 : 48,
                      static_cast<unsigned>((rgb >> 16) & 0xFF), static_cast<unsigned>((rgb >> 8) & 0xFF),
                      static_cast<unsigned>(rgb & 0xFF));
    } else {
        std::snprintf(buf, sizeof buf, "%d;5;%d", fg ? 38 : 48, nearest_256(rgb));
    }
    out += buf;
}

void append_style(std::string& out, const Style& s, bool truecolor) {
    out += "\x1b[0";
    if (s.attrs & kAttrBold) out += ";1";
    if (s.attrs & kAttrDim) out += ";2";
    if (s.attrs & kAttrItalic) out += ";3";
    if (s.attrs & kAttrUnderline) out += ";4";
    if (s.attrs & kAttrReverse) out += ";7";
    out += ';';
    append_color(out, true, s.fg, truecolor);
    out += ';';
    append_color(out, false, s.bg, truecolor);
    out += 'm';
}

void append_move(std::string& out, int x, int y) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "\x1b[%d;%dH", y + 1, x + 1);
    out += buf;
}

} // namespace

std::string Screen::flush(bool truecolor, bool full) {
    std::string out;
    out.reserve(full || !front_valid_ ? back_.size() * 8 : 1024);
    out += "\x1b[?2026h\x1b[?25l"; // synchronized update; hide cursor while drawing
    if (full || !front_valid_) out += "\x1b[0m\x1b[2J";

    const bool repaint = full || !front_valid_;
    bool have_style = false;
    Style cur{};
    int px = -1, py = -1; // where the terminal cursor is after the last write

    for (int y = 0; y < height_; ++y) {
        for (int x = 0; x < width_; ++x) {
            const size_t idx = static_cast<size_t>(y * width_ + x);
            const Cell& c = back_[idx];
            if (c.ch == 0) continue; // drawn with its lead cell
            const bool wide = (x + 1 < width_) && back_[idx + 1].ch == 0;
            bool changed = repaint || c != front_[idx];
            if (wide && !changed) changed = back_[idx + 1] != front_[idx + 1];
            if (!changed) continue;

            if (px != x || py != y) append_move(out, x, y);
            if (!have_style || cur != c.style) {
                append_style(out, c.style, truecolor);
                cur = c.style;
                have_style = true;
            }
            append_utf8(out, c.ch);
            px = x + (wide ? 2 : 1);
            py = y;
            if (px >= width_) px = -1; // pending wrap: position is unreliable
        }
    }
    front_ = back_;
    front_valid_ = true;

    out += "\x1b[0m";
    if (cursor_x_ >= 0 && cursor_y_ >= 0 && cursor_x_ < width_ && cursor_y_ < height_) {
        append_move(out, cursor_x_, cursor_y_);
        out += "\x1b[5 q\x1b[?25h"; // blinking bar, like the GUI caret
    }
    out += "\x1b[?2026l";
    return out;
}

} // namespace lotion::tui
