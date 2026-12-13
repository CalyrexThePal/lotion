#include "terminal.hpp"
#include "tui_app.hpp"

#include "lotion/encoding.hpp"
#include "lotion/theme.hpp"

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

void print_usage() {
    std::cout
        << "lotion-tui - Lotion in the terminal\n"
        << "Usage: lotion-tui [options] [+LINE] [files...]\n\n"
        << "Options:\n"
        << "  --theme <night|storm|moon>   Tokyo Night color variant\n"
        << "  --encoding <name>            Open files as utf-8|utf-8-bom|utf-16le|utf-16be|\n"
        << "                               gb18030 (gbk/gb2312)|big5 (default: auto-detect)\n"
        << "  +LINE                        Start on line LINE of the first file\n"
        << "  -h, --help                   Show this help\n\n"
        << "A path that does not exist opens as a new file, created on save.\n"
        << "Inside the editor: Ctrl+S save, Ctrl+Q quit, Ctrl+P commands, F1 help.\n";
}

#if defined(_WIN32)
std::vector<std::string> utf8_args(int argc, char** argv) {
    int wargc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    std::vector<std::string> out;
    if (wargv) {
        for (int i = 0; i < wargc; ++i) {
            const int n = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, nullptr, 0, nullptr, nullptr);
            std::string s(n > 0 ? static_cast<size_t>(n - 1) : 0, '\0');
            if (n > 1) WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, s.data(), n, nullptr, nullptr);
            out.push_back(std::move(s));
        }
        LocalFree(wargv);
        return out;
    }
    for (int i = 0; i < argc; ++i) out.emplace_back(argv[i] ? argv[i] : "");
    return out;
}
#else
std::vector<std::string> utf8_args(int argc, char** argv) {
    std::vector<std::string> out;
    for (int i = 0; i < argc; ++i) out.emplace_back(argv[i] ? argv[i] : "");
    return out;
}
#endif

} // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args = utf8_args(argc, argv);
    lotion::tui::TuiOptions options;

    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        auto value = [&](const std::string& name, std::string& out) {
            if (a.rfind(name + "=", 0) == 0) {
                out = a.substr(name.size() + 1);
                return true;
            }
            if (a == name && i + 1 < args.size()) {
                out = args[++i];
                return true;
            }
            return false;
        };
        std::string v;
        if (a == "-h" || a == "--help") {
            print_usage();
            return 0;
        } else if (value("--theme", v)) {
            options.theme = lotion::parse_theme_variant(v);
        } else if (value("--encoding", v)) {
            if (const auto enc = lotion::parse_encoding_name(v)) {
                options.encoding = *enc;
            } else {
                std::cerr << "lotion-tui: unknown encoding '" << v << "', using auto-detection.\n";
            }
        } else if (a.size() > 1 && a[0] == '+' && a.find_first_not_of("0123456789", 1) == std::string::npos) {
            options.goto_line = std::strtoull(a.c_str() + 1, nullptr, 10);
        } else if (a == "--") {
            for (++i; i < args.size(); ++i) options.files.push_back(args[i]);
        } else if (!a.empty() && a[0] == '-') {
            std::cerr << "lotion-tui: unknown option '" << a << "' (see --help)\n";
            return 2;
        } else {
            options.files.push_back(a);
        }
    }

    auto term = lotion::tui::create_system_terminal();
    lotion::tui::TuiApp app(*term, std::move(options));
    const int rc = app.run();
    if (rc == 2) {
        std::cerr << "lotion-tui: needs an interactive terminal (stdin and stdout must be a TTY/console).\n";
    }
    return rc;
}
