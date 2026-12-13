#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lotion::tui {

enum Attr : uint8_t {
    kAttrNone = 0,
    kAttrBold = 1,
    kAttrItalic = 2,
    kAttrUnderline = 4,
    kAttrReverse = 8,
    kAttrDim = 16,
};

struct Style {
    uint32_t fg = 0xc0caf5; // 0xRRGGBB
    uint32_t bg = 0x1a1b26;
    uint8_t attrs = kAttrNone;

    bool operator==(const Style&) const = default;
};

struct Cell {
    char32_t ch = U' '; // 0 marks the right half of a double-width character
    Style style{};

    bool operator==(const Cell&) const = default;
};

// A cell grid with a front buffer (what the terminal shows) and a back buffer
// (the frame being drawn). flush() returns only the escape sequences needed to
// turn the front into the back.
class Screen {
public:
    void resize(int width, int height);
    int width() const noexcept { return width_; }
    int height() const noexcept { return height_; }

    void clear(const Style& style);
    void fill(int x, int y, int w, int h, const Style& style, char32_t ch = U' ');
    // Draws one code point; returns its cell width (0 if clipped). A wide
    // character that does not fit before `clip_x` becomes a space.
    int put(int x, int y, char32_t ch, const Style& style, int clip_x = -1);
    // Draws UTF-8 text from x, stopping before clip_x (default: right edge).
    // Returns the column after the last cell written.
    int text(int x, int y, std::string_view utf8, const Style& style, int clip_x = -1);
    void set_style(int x, int y, const Style& style);
    void set_bg(int x, int y, uint32_t bg);

    void set_cursor(int x, int y) { cursor_x_ = x; cursor_y_ = y; }
    void hide_cursor() { cursor_x_ = -1; cursor_y_ = -1; }

    // Out-of-range coordinates return a blank cell (the grid can be smaller
    // than the layout on a tiny terminal).
    const Cell& cell(int x, int y) const;
    std::string row_text(int y) const; // for tests and debugging
    int cursor_x() const noexcept { return cursor_x_; }
    int cursor_y() const noexcept { return cursor_y_; }

    // Builds the update. `full` repaints everything (after a resize).
    std::string flush(bool truecolor, bool full = false);

private:
    Cell* at(int x, int y) { return &back_[static_cast<size_t>(y * width_ + x)]; }

    int width_ = 0;
    int height_ = 0;
    std::vector<Cell> back_;
    std::vector<Cell> front_;
    int cursor_x_ = -1;
    int cursor_y_ = -1;
    bool front_valid_ = false;
};

// Number of cells `cp` occupies: 2 for wide CJK / fullwidth, else 1. Matches
// lotion::codepoint_display_width so carets line up with the core's columns.
int cell_width(char32_t cp) noexcept;

// Display width of a UTF-8 string, in cells.
int text_width(std::string_view utf8) noexcept;

} // namespace lotion::tui
