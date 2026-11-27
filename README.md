# Lotion

**Lotion** is an ultrafast, lightweight, cross-platform C++20 text editor inspired by Sublime Text and Notepad++, dressed in a sleek **Tokyo Night** UI.

## Highlights

- **Ultrafast C++20 Core**: Immutable-original + append-only Piece Table buffer with line-start indexing, coalesced undo/redo, multi-cursor editing, incremental regex/literal/fuzzy search, and hand-crafted syntax highlighting (C/C++, Python, JS/TS, Rust, JSON, Markdown, Shell, CMake).
- **Sleek Tokyo Night UI**: Native dark titlebar, crisp hardware-accelerated rendering, 36px tab strip, collapsible file explorer sidebar, Sublime-style minimap, floating Command Palette (`Ctrl+Shift+P`), Quick Open (`Ctrl+P`), Go to Line (`Ctrl+G`), and floating Find & Replace (`Ctrl+F` / `Ctrl+H`).
- **Switchable Themes**: Tokyo Night (default), Tokyo Night Storm, and Tokyo Night Moon.
- **Native Cross-Platform Backends** (zero heavy frameworks):
  - `os/windows` — Win32 + Direct2D + DirectWrite + DWM dark titlebar
  - `os/linux` — X11 + Cairo/Pango + `.desktop` launcher
  - `os/macos` — Cocoa/AppKit + CoreGraphics/CoreText + `Lotion.app` bundle

## Keyboard Shortcuts

| Shortcut | Action |
|---|---|
| `Ctrl+Shift+P` | Command Palette |
| `Ctrl+P` | Quick Open |
| `Ctrl+G` | Go to Line |
| `Ctrl+F` / `Ctrl+H` | Find / Find & Replace |
| `Ctrl+B` | Toggle File Explorer Sidebar |
| `Ctrl+N` / `Ctrl+W` | New Tab / Close Tab |
| `Ctrl+O` / `Ctrl+S` | Open File / Save File |
| `Ctrl+D` | Select Next Occurrence (Multi-Cursor) |
| `Ctrl+/` | Toggle Line Comment |
| `Ctrl+Shift+D` | Duplicate Line |
| `Ctrl+=` / `Ctrl+-` / `Ctrl+0` | Zoom In / Zoom Out / Reset Zoom |

## Building

See the platform-specific build scripts and `CMakeLists.txt` on `main` or the dedicated OS branches (`os/windows`, `os/linux`, `os/macos`).
