#include "lotion/editor_app.hpp"
#include "lotion/platform.hpp"
#include "lotion/theme.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

bool parse_geometry(std::string_view spec, uint32_t& width, uint32_t& height) {
    const size_t sep = spec.find_first_of("xX");
    if (sep == std::string_view::npos || sep == 0 || sep + 1 >= spec.size()) {
        return false;
    }
    try {
        const unsigned long w = std::stoul(std::string(spec.substr(0, sep)));
        const unsigned long h = std::stoul(std::string(spec.substr(sep + 1)));
        if (w < 320 || h < 240 || w > 8192 || h > 8192) {
            return false;
        }
        width = static_cast<uint32_t>(w);
        height = static_cast<uint32_t>(h);
        return true;
    } catch (...) {
        return false;
    }
}

bool parse_theme(std::string_view name, lotion::ThemeVariant& out) {
    const std::string lower = to_lower_ascii(name);
    if (lower == "night" || lower == "tokyonight" || lower == "tokyo-night" || lower == "default") {
        out = lotion::ThemeVariant::TokyoNight;
        return true;
    }
    if (lower == "storm" || lower == "tokyonightstorm" || lower == "tokyo-night-storm") {
        out = lotion::ThemeVariant::TokyoNightStorm;
        return true;
    }
    if (lower == "moon" || lower == "tokyonightmoon" || lower == "tokyo-night-moon") {
        out = lotion::ThemeVariant::TokyoNightMoon;
        return true;
    }
    return false;
}

void print_usage() {
    std::cout
        << "Lotion - Ultrafast C++20 Tokyo Night Text Editor\n"
        << "Usage: lotion [options] [files_or_folder...]\n\n"
        << "Options:\n"
        << "  --theme <night|storm|moon>   Select Tokyo Night color variant\n"
        << "  --folder <path>              Open workspace folder in sidebar\n"
        << "  --geometry <WxH>             Initial window size (default: 1280x800)\n"
        << "  --sidebar / --no-sidebar     Show or hide file explorer sidebar\n"
        << "  --minimap / --no-minimap     Show or hide Sublime-style minimap\n"
        << "  --word-wrap                  Enable soft word wrap\n"
        << "  --palette                    Open Command Palette on launch\n"
        << "  --languages                  Open 51-language Syntax Selector on launch\n"
        << "  --find [query]               Open Find overlay on launch\n"
        << "  --encoding <name>            Open files as utf-8|utf-8-bom|utf-16le|utf-16be|\n"
        << "                               gb18030 (gbk/gb2312)|big5 (default: auto-detect)\n"
        << "  --screenshot <path>          Capture window screenshot and exit\n"
        << "  -h, --help                   Show this help message\n";
}

#if defined(_WIN32)
std::string wide_to_utf8(const wchar_t* wstr) {
    if (!wstr || !*wstr) {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) {
        return {};
    }
    std::string out(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

std::vector<std::string> get_utf8_args(int argc, char** argv) {
    int wargc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    if (wargv && wargc > 0) {
        std::vector<std::string> args;
        args.reserve(static_cast<size_t>(wargc));
        for (int i = 0; i < wargc; ++i) {
            args.push_back(wide_to_utf8(wargv[i]));
        }
        LocalFree(wargv);
        return args;
    }
    std::vector<std::string> fallback;
    fallback.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        fallback.emplace_back(argv[i] ? argv[i] : "");
    }
    return fallback;
}
#else
std::vector<std::string> get_utf8_args(int argc, char** argv) {
    std::vector<std::string> args;
    args.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        args.emplace_back(argv[i] ? argv[i] : "");
    }
    return args;
}
#endif

} // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args = get_utf8_args(argc, argv);
    lotion::AppLaunchOptions options;

    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        auto next_value = [&](std::string_view prefix, std::string& out) -> bool {
            if (arg.rfind(prefix, 0) == 0 && arg.size() > prefix.size() && arg[prefix.size()] == '=') {
                out = arg.substr(prefix.size() + 1);
                return true;
            }
            if (arg == prefix && i + 1 < args.size()) {
                out = args[++i];
                return true;
            }
            return false;
        };

        std::string val;
        if (arg == "-h" || arg == "--help") {
            print_usage();
            return 0;
        } else if (next_value("--theme", val)) {
            parse_theme(val, options.theme);
        } else if (next_value("--folder", val) || next_value("-d", val)) {
            options.folder = val;
        } else if (next_value("--geometry", val)) {
            parse_geometry(val, options.width, options.height);
        } else if (next_value("--encoding", val)) {
            if (const auto enc = lotion::parse_encoding_name(val)) {
                options.encoding = *enc;
            } else {
                std::cerr << "lotion: unknown encoding '" << val << "', using auto-detection.\n";
            }
        } else if (next_value("--screenshot", val)) {
            options.screenshot_path = val;
        } else if (arg == "--sidebar") {
            options.show_sidebar = true;
        } else if (arg == "--no-sidebar") {
            options.show_sidebar = false;
        } else if (arg == "--minimap") {
            options.show_minimap = true;
        } else if (arg == "--no-minimap") {
            options.show_minimap = false;
        } else if (arg == "--word-wrap") {
            options.word_wrap = true;
        } else if (arg == "--palette") {
            options.open_palette = true;
        } else if (arg == "--languages") {
            options.language_picker = true;
        } else if (arg == "--find") {
            options.open_find = true;
            if (i + 1 < args.size() && !args[i + 1].empty() && args[i + 1][0] != '-') {
                options.initial_find_query = args[++i];
            }
        } else if (arg.rfind("--find=", 0) == 0) {
            options.open_find = true;
            options.initial_find_query = arg.substr(7);
        } else if (!arg.empty() && arg[0] != '-') {
            std::error_code ec;
            const std::u8string u8arg(reinterpret_cast<const char8_t*>(arg.data()), arg.size());
            const std::filesystem::path p(u8arg);
            if (std::filesystem::is_directory(p, ec)) {
                options.folder = arg;
            } else {
                options.files.push_back(arg);
            }
        }
    }

    auto window = lotion::create_platform_window();
    if (!window) {
        std::cerr << "lotion: failed to create platform window backend.\n";
        return 1;
    }

    lotion::EditorApp app(*window, std::move(options));
    if (!app.start()) {
        std::cerr << "lotion: failed to initialize editor window.\n";
        return 1;
    }

    return app.run();
}
