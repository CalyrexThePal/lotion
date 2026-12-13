#pragma once

#include "terminal.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace lotion::tui {

// Turns raw bytes from a VT/xterm-compatible terminal into events: UTF-8 text,
// control keys, CSI / SS3 key sequences with modifiers, SGR (1006) mouse
// reports and bracketed paste (2004). Bytes may be split anywhere across
// feed() calls; an incomplete sequence is held until more bytes arrive or
// flush() is called (a lone Esc is only known to be Esc once input goes quiet).
class InputParser {
public:
    void feed(std::string_view bytes, std::vector<Event>& out);
    // Emits whatever is held back as plain keys (Esc, then the rest).
    void flush(std::vector<Event>& out);
    bool has_pending() const noexcept { return !buf_.empty() && !in_paste_; }

private:
    void parse(std::vector<Event>& out, bool final);
    // Each returns the number of bytes consumed, 0 if more bytes are needed.
    size_t parse_csi(std::vector<Event>& out);
    size_t parse_ss3(std::vector<Event>& out);
    size_t parse_plain(size_t pos, bool alt, std::vector<Event>& out);

    std::string buf_;
    bool in_paste_ = false;
    std::string paste_;
};

} // namespace lotion::tui
