<p align="center">
  <img src="assets/icons/lotion.svg" alt="Lotion Silk Pump Logo" width="128" height="128" />
</p>

<h1 align="center">Lotion</h1>

<p align="center">
  <strong>An ultrafast, lightweight, cross-platform C++20 text editor with a sleek Tokyo Night UI.</strong><br/>
  Inspired by Sublime Text &amp; Notepad++ &bull; Zero heavy frameworks &bull; 51 languages &bull; Native Win32 / X11 / Cocoa backends
</p>

<p align="center">
  <img src="assets/screenshots/tokyo-night-main.png" alt="Lotion Tokyo Night Main Editor" width="100%" />
</p>

## UI Previews

| **51-Language Syntax Selector (`Ctrl+Shift+L`)** | **Multi-Language Syntax Highlighting (Tokyo Night)** |
| :---: | :---: |
| ![Lotion 51-Language Selector](assets/screenshots/language-selector.png) | ![Lotion Python Syntax Highlighting](assets/screenshots/python-tokyo-night.png) |

<p align="center">
  <strong>Tokyo Night Storm Theme (SQL)</strong><br/>
  <img src="assets/screenshots/sql-tokyo-night-storm.png" alt="Lotion Tokyo Night Storm SQL" width="85%" />
</p>

## Highlights

- **Ultrafast C++20 Core**: Immutable-original + append-only Piece Table buffer with line-start indexing (loads 5.5 MB / 68k lines in ~1.6 ms), coalesced undo/redo, multi-cursor editing, regex/literal/fuzzy search, and incremental stateful syntax highlighting across **51 languages** (full Sublime Text syntax catalog + TypeScript & CMake).
- **Sleek Tokyo Night UI**: Native dark titlebar (`#16161e`), hardware-accelerated rendering, 38px tab strip with active `#7aa2f7` accent, resizable File Explorer sidebar (`Ctrl+B`), Sublime-style syntax-colored minimap, floating Command Palette (`Ctrl+Shift+P`), interactive **Language / Syntax Selector** (`Ctrl+Shift+L` or click the status bar language pill), Quick Open (`Ctrl+P`), Go to Line (`Ctrl+G`), floating Find & Replace (`Ctrl+F` / `Ctrl+H`), and clickable status bar pills.
- **Switchable Themes**: Tokyo Night (default), Tokyo Night Storm, and Tokyo Night Moon (`--theme night|storm|moon` or via Command Palette).
- **Zero Heavy Frameworks — Native OS Backends & Branches**:
  - `main` — Full cross-platform repository (core, UI, and all OS backends)
  - `os/windows` — Native Win32 + Direct2D + DirectWrite + DWM dark titlebar + DPI manifest (`build.ps1` / `scripts/build_windows.ps1`)
  - `os/linux` — Native X11 + Cairo/Pango + `lotion.desktop` + Linux `Makefile` / `scripts/build_linux.sh`
  - `os/macos` — Native Cocoa/AppKit + CoreGraphics/CoreText + `Info.plist` / `Lotion.app` bundle (`scripts/build_macos.sh`)

## Keyboard Shortcuts

| Shortcut | Action |
|---|---|
| `Ctrl+Shift+P` | Command Palette |
| `Ctrl+Shift+L` | Language / Syntax Selector (51 languages) |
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

### Windows (`os/windows` or `main`)

Requires a C++20 compiler (MinGW-w64 UCRT GCC or MSVC) and CMake (optional — fallback direct `g++` build supported):

```powershell
# CMake + Ninja (or MinGW Makefiles / MSVC) + run core unit tests:
.\scripts\build_windows.ps1 -Config Release -RunTests

# Direct g++ fallback without CMake:
.\scripts\build_windows.ps1 -Config Release -DirectGpp -RunTests

# Run Lotion:
.\build\lotion.exe
```

### Linux (`os/linux` or `main`)

Requires `g++` or `clang++` (C++20), `pkg-config`, and development headers for `x11`, `cairo`, and `pangocairo`:

```bash
# CMake or direct compiler fallback:
./scripts/build_linux.sh Release

# Or on the os/linux branch:
make && make test
```

### macOS (`os/macos` or `main`)

Requires Xcode Command Line Tools (`clang++` with C++20 & Objective-C++ ARC):

```bash
./scripts/build_macos.sh Release
open build/Lotion.app
```

## CLI Options

```text
lotion [options] [files_or_folder...]
  --theme <night|storm|moon>   Select Tokyo Night color variant
  --folder <path>              Open workspace folder in sidebar
  --geometry <WxH>             Initial window size (default: 1280x800)
  --sidebar / --no-sidebar     Show or hide file explorer sidebar
  --minimap / --no-minimap     Show or hide Sublime-style minimap
  --word-wrap                  Enable soft word wrap
  --palette                    Open Command Palette on launch
  --languages                  Open 51-language Syntax Selector on launch
  --find [query]               Open Find overlay on launch
  --screenshot <path>          Capture window screenshot and exit
```
