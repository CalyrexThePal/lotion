#if !defined(_WIN32)

#include "input_parser.hpp"
#include "terminal.hpp"

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace lotion::tui {

namespace {

constexpr std::string_view kEnterSeq =
    "\x1b[?1049h"  // alternate screen
    "\x1b[?25l"    // hide cursor until first frame
    "\x1b[?1002h"  // mouse: press, release, drag
    "\x1b[?1006h"  // SGR mouse encoding
    "\x1b[?2004h"; // bracketed paste

constexpr std::string_view kLeaveSeq =
    "\x1b[?2004l"
    "\x1b[?1006l"
    "\x1b[?1002l"
    "\x1b[0m"
    "\x1b[?25h"
    "\x1b[0 q"     // default cursor shape
    "\x1b[?1049l";

// State the signal handlers need, kept at file scope.
struct termios g_saved{};
bool g_active = false;
int g_resize_pipe[2] = {-1, -1};

void write_all(int fd, std::string_view bytes) {
    while (!bytes.empty()) {
        const ssize_t n = ::write(fd, bytes.data(), bytes.size());
        if (n < 0) {
            if (errno == EINTR) continue;
            return;
        }
        bytes.remove_prefix(static_cast<size_t>(n));
    }
}

void restore_terminal() {
    if (!g_active) return;
    g_active = false;
    write_all(STDOUT_FILENO, kLeaveSeq);
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_saved);
}

void on_fatal_signal(int sig) {
    restore_terminal();
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

void on_winch(int) {
    const int saved_errno = errno;
    if (g_resize_pipe[1] >= 0) {
        const char c = 'r';
        [[maybe_unused]] const ssize_t n = ::write(g_resize_pipe[1], &c, 1);
    }
    errno = saved_errno;
}

std::string base64(std::string_view in) {
    static constexpr char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        const uint32_t v = (static_cast<unsigned char>(in[i]) << 16) |
                           (static_cast<unsigned char>(in[i + 1]) << 8) |
                           static_cast<unsigned char>(in[i + 2]);
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out.push_back(tbl[(v >> 6) & 63]);
        out.push_back(tbl[v & 63]);
    }
    if (i < in.size()) {
        uint32_t v = static_cast<unsigned char>(in[i]) << 16;
        if (i + 1 < in.size()) v |= static_cast<unsigned char>(in[i + 1]) << 8;
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out.push_back(i + 1 < in.size() ? tbl[(v >> 6) & 63] : '=');
        out.push_back('=');
    }
    return out;
}

class PosixTerminal final : public Terminal {
public:
    ~PosixTerminal() override { stop(); }

    bool start() override {
        if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) return false;
        if (tcgetattr(STDIN_FILENO, &g_saved) != 0) return false;
        struct termios raw = g_saved;
        raw.c_iflag &= ~static_cast<tcflag_t>(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
        raw.c_oflag &= ~static_cast<tcflag_t>(OPOST);
        raw.c_cflag |= CS8;
        raw.c_lflag &= ~static_cast<tcflag_t>(ECHO | ICANON | IEXTEN | ISIG);
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;
        if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0) return false;

        if (::pipe(g_resize_pipe) == 0) {
            fcntl(g_resize_pipe[0], F_SETFL, O_NONBLOCK);
            fcntl(g_resize_pipe[1], F_SETFL, O_NONBLOCK);
        }
        struct sigaction sa{};
        sa.sa_handler = on_winch;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_RESTART;
        sigaction(SIGWINCH, &sa, nullptr);
        std::signal(SIGTERM, on_fatal_signal);
        std::signal(SIGHUP, on_fatal_signal);
        std::signal(SIGINT, on_fatal_signal);
        std::signal(SIGQUIT, on_fatal_signal);
        std::signal(SIGSEGV, on_fatal_signal);
        std::signal(SIGABRT, on_fatal_signal);

        g_active = true;
        std::atexit(restore_terminal);
        write_all(STDOUT_FILENO, kEnterSeq);

        const char* ct = std::getenv("COLORTERM");
        truecolor_ = ct && (std::strstr(ct, "truecolor") || std::strstr(ct, "24bit"));
        if (!truecolor_) {
            const char* tp = std::getenv("TERM_PROGRAM");
            truecolor_ = tp && (std::strcmp(tp, "iTerm.app") == 0 || std::strcmp(tp, "WezTerm") == 0 ||
                                std::strcmp(tp, "vscode") == 0);
        }
        started_ = true;
        return true;
    }

    void stop() override {
        if (!started_) return;
        started_ = false;
        restore_terminal();
        signal(SIGWINCH, SIG_DFL);
        for (int& fd : g_resize_pipe) {
            if (fd >= 0) ::close(fd);
            fd = -1;
        }
    }

    TermSize size() override {
        struct winsize ws{};
        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
            return TermSize{ws.ws_col, ws.ws_row};
        }
        return TermSize{80, 24};
    }

    void poll_events(int timeout_ms, std::vector<Event>& out) override {
        // A pending Esc needs only a short wait to tell it apart from a sequence.
        if (parser_.has_pending()) timeout_ms = 25;
        struct pollfd fds[2];
        fds[0] = {STDIN_FILENO, POLLIN, 0};
        fds[1] = {g_resize_pipe[0], POLLIN, 0};
        const int nfds = g_resize_pipe[0] >= 0 ? 2 : 1;
        const int rc = ::poll(fds, static_cast<nfds_t>(nfds), timeout_ms);
        if (rc < 0) return; // EINTR (e.g. SIGWINCH): resize pipe is read next time
        if (rc == 0) {
            parser_.flush(out);
            return;
        }
        if (nfds > 1 && (fds[1].revents & POLLIN)) {
            char drain[64];
            while (::read(g_resize_pipe[0], drain, sizeof drain) > 0) {
            }
            const TermSize sz = size();
            out.push_back(Event::make_resize(sz.width, sz.height));
        }
        if (fds[0].revents & POLLIN) {
            char buf[4096];
            const ssize_t n = ::read(STDIN_FILENO, buf, sizeof buf);
            if (n > 0) parser_.feed(std::string_view(buf, static_cast<size_t>(n)), out);
        } else if (fds[0].revents & (POLLHUP | POLLERR)) {
            // The terminal went away without SIGHUP: nothing left to draw on.
            restore_terminal();
            std::_Exit(1);
        }
    }

    void write(std::string_view bytes) override { write_all(STDOUT_FILENO, bytes); }

    bool truecolor() const override { return truecolor_; }

    bool set_clipboard(const std::string& utf8) override {
        // OSC 52: most modern terminals (and tmux with set-clipboard on) put
        // this on the system clipboard, including over SSH.
        std::string seq = "\x1b]52;c;";
        seq += base64(utf8);
        seq += "\x07";
        write_all(STDOUT_FILENO, seq);
        return false; // we cannot read it back, so keep the internal copy authoritative
    }

    std::optional<std::string> get_clipboard() override { return std::nullopt; }

private:
    InputParser parser_;
    bool started_ = false;
    bool truecolor_ = false;
};

} // namespace

std::unique_ptr<Terminal> create_system_terminal() {
    return std::make_unique<PosixTerminal>();
}

} // namespace lotion::tui

#endif // !_WIN32
