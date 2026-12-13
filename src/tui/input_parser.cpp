#include "input_parser.hpp"

#include "lotion/encoding.hpp"
#include "lotion/piece_table.hpp"

#include <cstdlib>

namespace lotion::tui {

void append_utf8(std::string& out, char32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

namespace {

constexpr std::string_view kPasteEnd = "\x1b[201~";

Mods mods_from_param(int m) {
    // xterm: value = 1 + (shift ? 1 : 0) + (alt ? 2 : 0) + (ctrl ? 4 : 0) [+ 8 meta]
    Mods out;
    if (m <= 1) return out;
    const int bits = m - 1;
    out.shift = (bits & 1) != 0;
    out.alt = (bits & 2) != 0 || (bits & 8) != 0;
    out.ctrl = (bits & 4) != 0;
    return out;
}

std::vector<int> split_params(std::string_view s) {
    std::vector<int> out;
    int cur = 0;
    bool any = false;
    for (char c : s) {
        if (c >= '0' && c <= '9') {
            if (cur < 100000000) cur = cur * 10 + (c - '0'); // cap: no overflow on junk input
            any = true;
        } else if (c == ';' || c == ':') {
            out.push_back(any ? cur : -1);
            cur = 0;
            any = false;
        }
    }
    out.push_back(any ? cur : -1);
    return out;
}

Key letter_key(char c) {
    switch (c) {
        case 'A': return Key::Up;
        case 'B': return Key::Down;
        case 'C': return Key::Right;
        case 'D': return Key::Left;
        case 'H': return Key::Home;
        case 'F': return Key::End;
        case 'P': return Key::F1;
        case 'Q': return Key::F2;
        case 'R': return Key::F3;
        case 'S': return Key::F4;
        default: return Key::None;
    }
}

Key tilde_key(int n) {
    switch (n) {
        case 1: case 7: return Key::Home;
        case 4: case 8: return Key::End;
        case 2: return Key::Insert;
        case 3: return Key::Delete;
        case 5: return Key::PageUp;
        case 6: return Key::PageDown;
        case 11: return Key::F1;
        case 12: return Key::F2;
        case 13: return Key::F3;
        case 14: return Key::F4;
        case 15: return Key::F5;
        case 17: return Key::F6;
        case 18: return Key::F7;
        case 19: return Key::F8;
        case 20: return Key::F9;
        case 21: return Key::F10;
        case 23: return Key::F11;
        case 24: return Key::F12;
        default: return Key::None;
    }
}

// Maps a control byte (0x00-0x1F, 0x7F) to a key event.
Event control_event(unsigned char c, bool alt) {
    Mods m;
    m.alt = alt;
    switch (c) {
        case 0x0D:
        case 0x0A: return Event::make_key(Key::Enter, m);
        case 0x09: return Event::make_key(Key::Tab, m);
        case 0x7F: return Event::make_key(Key::Backspace, m);
        case 0x1B: return Event::make_key(Key::Escape, m);
        default: break;
    }
    m.ctrl = true;
    if (c == 0x00) return Event::make_char(U' ', m);
    if (c >= 0x01 && c <= 0x1A) return Event::make_char(static_cast<char32_t>(U'a' + (c - 1)), m);
    if (c == 0x1C) return Event::make_char(U'\\', m);
    if (c == 0x1D) return Event::make_char(U']', m);
    if (c == 0x1E) return Event::make_char(U'^', m);
    return Event::make_char(U'/', m); // 0x1F: Ctrl+/ and Ctrl+_ send the same byte
}

} // namespace

void InputParser::feed(std::string_view bytes, std::vector<Event>& out) {
    buf_.append(bytes);
    parse(out, false);
}

void InputParser::flush(std::vector<Event>& out) {
    parse(out, true);
}

void InputParser::parse(std::vector<Event>& out, bool final) {
    size_t guard = 0;
    while (!buf_.empty() && ++guard < 100000) {
        if (in_paste_) {
            const size_t end = buf_.find(kPasteEnd);
            if (end != std::string::npos) {
                paste_.append(buf_, 0, end);
                buf_.erase(0, end + kPasteEnd.size());
                in_paste_ = false;
                out.push_back(Event::make_paste(std::move(paste_)));
                paste_.clear();
                continue;
            }
            // Keep a possible partial terminator at the end of the buffer.
            size_t keep = 0;
            for (size_t k = std::min(buf_.size(), kPasteEnd.size() - 1); k > 0; --k) {
                if (kPasteEnd.substr(0, k) == std::string_view(buf_).substr(buf_.size() - k)) {
                    keep = k;
                    break;
                }
            }
            paste_.append(buf_, 0, buf_.size() - keep);
            buf_.erase(0, buf_.size() - keep);
            return;
        }

        const unsigned char c = static_cast<unsigned char>(buf_[0]);
        size_t used = 0;
        if (c == 0x1B) {
            if (buf_.size() == 1) {
                if (!final) return;
                out.push_back(Event::make_key(Key::Escape));
                used = 1;
            } else if (buf_[1] == '[') {
                used = parse_csi(out);
            } else if (buf_[1] == 'O') {
                used = parse_ss3(out);
            } else if (buf_[1] == 0x1B) {
                out.push_back(Event::make_key(Key::Escape));
                used = 1;
            } else {
                used = parse_plain(1, true, out);
                if (used) ++used; // the Esc prefix
            }
            if (used == 0) {
                if (!final) return;
                // Incomplete sequence and input went quiet: it was a real Esc.
                out.push_back(Event::make_key(Key::Escape));
                used = 1;
            }
        } else {
            used = parse_plain(0, false, out);
            if (used == 0) {
                if (!final) return;
                used = 1; // truncated UTF-8 at end of input: drop the byte
                out.push_back(Event::make_char(0xFFFD));
            }
        }
        buf_.erase(0, used);
    }
}

size_t InputParser::parse_plain(size_t pos, bool alt, std::vector<Event>& out) {
    const unsigned char c = static_cast<unsigned char>(buf_[pos]);
    if (c < 0x20 || c == 0x7F) {
        out.push_back(control_event(c, alt));
        return 1;
    }
    const size_t len = utf8_char_len(c);
    if (buf_.size() - pos < len) return 0;
    size_t dec_len = 1;
    const char32_t cp = utf8_decode_at(buf_, pos, &dec_len);
    Mods m;
    m.alt = alt;
    out.push_back(Event::make_char(cp, m));
    return dec_len;
}

size_t InputParser::parse_ss3(std::vector<Event>& out) {
    if (buf_.size() < 3) return 0;
    const Key k = letter_key(buf_[2]);
    if (k != Key::None) out.push_back(Event::make_key(k));
    return 3;
}

size_t InputParser::parse_csi(std::vector<Event>& out) {
    // Legacy X10 mouse: ESC [ M Cb Cx Cy (only if a terminal ignores 1006).
    if (buf_.size() >= 3 && buf_[2] == 'M') {
        if (buf_.size() < 6) return 0;
        const int b = static_cast<unsigned char>(buf_[3]) - 32;
        const int x = static_cast<unsigned char>(buf_[4]) - 33;
        const int y = static_cast<unsigned char>(buf_[5]) - 33;
        Mods m;
        m.shift = (b & 4) != 0;
        m.alt = (b & 8) != 0;
        m.ctrl = (b & 16) != 0;
        MouseButton btn = MouseButton::None;
        MouseAction act = (b & 32) ? MouseAction::Drag : MouseAction::Press;
        if (b & 64) {
            btn = (b & 1) ? MouseButton::WheelDown : MouseButton::WheelUp;
            act = MouseAction::Press;
        } else {
            switch (b & 3) {
                case 0: btn = MouseButton::Left; break;
                case 1: btn = MouseButton::Middle; break;
                case 2: btn = MouseButton::Right; break;
                default: act = MouseAction::Release; break;
            }
        }
        out.push_back(Event::make_mouse(btn, act, x, y, m));
        return 6;
    }

    size_t i = 2;
    while (i < buf_.size()) {
        const unsigned char ch = static_cast<unsigned char>(buf_[i]);
        if (ch >= 0x40 && ch <= 0x7E) break;
        ++i;
        if (i > 64) return i; // garbage; drop it
    }
    if (i >= buf_.size()) return 0;

    const char final_ch = buf_[i];
    const std::string_view body = std::string_view(buf_).substr(2, i - 2);
    const size_t used = i + 1;

    // SGR mouse: ESC [ < b ; x ; y (M|m)
    if (!body.empty() && body[0] == '<' && (final_ch == 'M' || final_ch == 'm')) {
        const auto p = split_params(body.substr(1));
        if (p.size() < 3) return used;
        const int b = p[0] < 0 ? 0 : p[0];
        Mods m;
        m.shift = (b & 4) != 0;
        m.alt = (b & 8) != 0;
        m.ctrl = (b & 16) != 0;
        const int x = (p[1] < 1 ? 1 : p[1]) - 1;
        const int y = (p[2] < 1 ? 1 : p[2]) - 1;
        MouseButton btn = MouseButton::None;
        MouseAction act = final_ch == 'm' ? MouseAction::Release : MouseAction::Press;
        if (b & 64) {
            static constexpr MouseButton wheels[4] = {MouseButton::WheelUp, MouseButton::WheelDown,
                                                      MouseButton::WheelLeft, MouseButton::WheelRight};
            btn = wheels[b & 3];
            if (act == MouseAction::Release) return used;
            act = MouseAction::Press;
        } else {
            switch (b & 3) {
                case 0: btn = MouseButton::Left; break;
                case 1: btn = MouseButton::Middle; break;
                case 2: btn = MouseButton::Right; break;
                default: btn = MouseButton::None; break;
            }
            if (b & 32) act = (btn == MouseButton::None) ? MouseAction::Move : MouseAction::Drag;
        }
        out.push_back(Event::make_mouse(btn, act, x, y, m));
        return used;
    }

    // Private / unknown parameter prefixes (e.g. ESC [ ? ... ) are replies we ignore.
    if (!body.empty() && (body[0] == '?' || body[0] == '>' || body[0] == '=')) {
        return used;
    }

    const auto p = split_params(body);
    const int mod_param = p.size() >= 2 ? p[1] : 1;

    if (final_ch == '~') {
        if (p[0] == 200) {
            in_paste_ = true;
            paste_.clear();
            return used;
        }
        if (p[0] == 201) return used;
        const Key k = tilde_key(p[0]);
        if (k != Key::None) out.push_back(Event::make_key(k, mods_from_param(mod_param)));
        return used;
    }
    if (final_ch == 'Z') {
        Mods m;
        m.shift = true;
        out.push_back(Event::make_key(Key::Tab, m));
        return used;
    }
    if (final_ch == 'u') {
        // CSI u ("fixterms" / kitty): codepoint ; modifiers u
        const int cp = p[0];
        const Mods m = mods_from_param(mod_param);
        if (cp == 13) out.push_back(Event::make_key(Key::Enter, m));
        else if (cp == 9) out.push_back(Event::make_key(Key::Tab, m));
        else if (cp == 27) out.push_back(Event::make_key(Key::Escape, m));
        else if (cp == 127 || cp == 8) out.push_back(Event::make_key(Key::Backspace, m));
        else if (cp > 0) out.push_back(Event::make_char(static_cast<char32_t>(cp), m));
        return used;
    }
    const Key k = letter_key(final_ch);
    if (k != Key::None) {
        out.push_back(Event::make_key(k, mods_from_param(mod_param)));
    }
    return used;
}

} // namespace lotion::tui
