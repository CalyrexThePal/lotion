#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [ ! -f "${ROOT_DIR}/CMakeLists.txt" ]; then
    ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
fi
BUILD_DIR="${ROOT_DIR}/build"
CONFIG="Release"
TUI_ONLY=0
for arg in "$@"; do
    case "${arg}" in
        --tui-only) TUI_ONLY=1 ;;
        Release|Debug) CONFIG="${arg}" ;;
        *) echo "usage: $0 [Release|Debug] [--tui-only]" >&2; exit 2 ;;
    esac
done
TUI_FLAG="OFF"
[ "${TUI_ONLY}" = 1 ] && TUI_FLAG="ON"

if command -v cmake >/dev/null 2>&1; then
    echo "[lotion] Configuring CMake (${CONFIG})..."
    cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" -DCMAKE_BUILD_TYPE="${CONFIG}" -DLOTION_TUI_ONLY="${TUI_FLAG}"
    cmake --build "${BUILD_DIR}" -j"$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"
    if [ "${TUI_ONLY}" = 1 ]; then
        echo "[lotion] Built ${BUILD_DIR}/lotion-tui (terminal mode only)"
    else
        echo "[lotion] Built ${BUILD_DIR}/Lotion.app and ${BUILD_DIR}/lotion-tui"
    fi
    exit 0
fi

CXX="${CXX:-clang++}"
mkdir -p "${BUILD_DIR}"

OPT_FLAGS="-O2 -DNDEBUG"
if [ "${CONFIG}" = "Debug" ]; then
    OPT_FLAGS="-Og -g"
fi

echo "[lotion] Building directly with ${CXX} (${CONFIG})..."
for f in piece_table document syntax search encoding; do
    ${CXX} -std=c++20 ${OPT_FLAGS} -Wall -Wextra -Wpedantic -I"${ROOT_DIR}/include" -c \
        "${ROOT_DIR}/src/core/${f}.cpp" -o "${BUILD_DIR}/${f}.o"
done
UI_OBJS="theme"
[ "${TUI_ONLY}" = 0 ] && UI_OBJS="theme components editor_app"
for f in ${UI_OBJS}; do
    ${CXX} -std=c++20 ${OPT_FLAGS} -Wall -Wextra -Wpedantic -I"${ROOT_DIR}/include" -c \
        "${ROOT_DIR}/src/ui/${f}.cpp" -o "${BUILD_DIR}/${f}.o"
done
if [ "${TUI_ONLY}" = 0 ]; then
    mkdir -p "${BUILD_DIR}/Lotion.app/Contents/MacOS" "${BUILD_DIR}/Lotion.app/Contents/Resources"
    ${CXX} -std=c++20 ${OPT_FLAGS} -Wall -Wextra -I"${ROOT_DIR}/include" -c \
        "${ROOT_DIR}/src/main.cpp" -o "${BUILD_DIR}/main.o"
    for f in macos_renderer macos_platform; do
        ${CXX} -std=c++20 ${OPT_FLAGS} -Wall -Wextra -fobjc-arc \
            -I"${ROOT_DIR}/include" -I"${ROOT_DIR}/src/platform/macos" -c \
            "${ROOT_DIR}/src/platform/macos/${f}.mm" -o "${BUILD_DIR}/${f}.o"
    done

    ${CXX} -fobjc-arc \
        "${BUILD_DIR}/main.o" \
        "${BUILD_DIR}/piece_table.o" "${BUILD_DIR}/document.o" "${BUILD_DIR}/syntax.o" "${BUILD_DIR}/search.o" "${BUILD_DIR}/encoding.o" \
        "${BUILD_DIR}/theme.o" "${BUILD_DIR}/components.o" "${BUILD_DIR}/editor_app.o" \
        "${BUILD_DIR}/macos_renderer.o" "${BUILD_DIR}/macos_platform.o" \
        -framework Cocoa -framework CoreGraphics -framework CoreText -framework CoreFoundation \
        -o "${BUILD_DIR}/Lotion.app/Contents/MacOS/Lotion"

    cp "${ROOT_DIR}/src/platform/macos/Info.plist" "${BUILD_DIR}/Lotion.app/Contents/Info.plist"
    if [ -f "${ROOT_DIR}/src/platform/macos/lotion.icns" ]; then
        cp "${ROOT_DIR}/src/platform/macos/lotion.icns" "${BUILD_DIR}/Lotion.app/Contents/Resources/lotion.icns"
    fi
fi

${CXX} -std=c++20 ${OPT_FLAGS} -Wall -Wextra -Wpedantic \
    -I"${ROOT_DIR}/include" \
    "${ROOT_DIR}/tests/core_tests.cpp" \
    "${BUILD_DIR}/piece_table.o" "${BUILD_DIR}/document.o" "${BUILD_DIR}/syntax.o" "${BUILD_DIR}/search.o" "${BUILD_DIR}/encoding.o" \
    -o "${BUILD_DIR}/lotion_core_tests"

# Terminal mode: a plain command-line binary next to the app bundle.
for f in input_parser screen tui_app terminal_posix; do
    ${CXX} -std=c++20 ${OPT_FLAGS} -Wall -Wextra -Wpedantic -I"${ROOT_DIR}/include" -I"${ROOT_DIR}/src/tui" -c \
        "${ROOT_DIR}/src/tui/${f}.cpp" -o "${BUILD_DIR}/tui_${f}.o"
done
TUI_OBJS="${BUILD_DIR}/tui_input_parser.o ${BUILD_DIR}/tui_screen.o ${BUILD_DIR}/tui_tui_app.o ${BUILD_DIR}/tui_terminal_posix.o"
CORE_OBJS="${BUILD_DIR}/piece_table.o ${BUILD_DIR}/document.o ${BUILD_DIR}/syntax.o ${BUILD_DIR}/search.o ${BUILD_DIR}/encoding.o ${BUILD_DIR}/theme.o"
${CXX} -std=c++20 ${OPT_FLAGS} -Wall -Wextra -Wpedantic -I"${ROOT_DIR}/include" -I"${ROOT_DIR}/src/tui" \
    "${ROOT_DIR}/src/tui/main.cpp" ${TUI_OBJS} ${CORE_OBJS} -o "${BUILD_DIR}/lotion-tui"
${CXX} -std=c++20 ${OPT_FLAGS} -Wall -Wextra -Wpedantic -I"${ROOT_DIR}/include" -I"${ROOT_DIR}/src/tui" \
    "${ROOT_DIR}/tests/tui_tests.cpp" ${TUI_OBJS} ${CORE_OBJS} -o "${BUILD_DIR}/lotion_tui_tests"

if [ "${TUI_ONLY}" = 1 ]; then
    echo "[lotion] Built ${BUILD_DIR}/lotion-tui and the tests (terminal mode only)"
else
    echo "[lotion] Built ${BUILD_DIR}/Lotion.app, ${BUILD_DIR}/lotion-tui and the tests"
fi
