#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [ ! -f "${ROOT_DIR}/CMakeLists.txt" ]; then
    ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
fi
BUILD_DIR="${ROOT_DIR}/build"
CONFIG="${1:-Release}"

if command -v cmake >/dev/null 2>&1; then
    echo "[lotion] Configuring CMake (${CONFIG})..."
    cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" -DCMAKE_BUILD_TYPE="${CONFIG}"
    cmake --build "${BUILD_DIR}" -j"$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"
    echo "[lotion] Built ${BUILD_DIR}/Lotion.app and ${BUILD_DIR}/lotion-tui"
    exit 0
fi

CXX="${CXX:-clang++}"
mkdir -p "${BUILD_DIR}/Lotion.app/Contents/MacOS" "${BUILD_DIR}/Lotion.app/Contents/Resources"

OPT_FLAGS="-O2 -DNDEBUG"
if [ "${CONFIG}" = "Debug" ]; then
    OPT_FLAGS="-Og -g"
fi

echo "[lotion] Building Lotion.app directly with ${CXX} (${CONFIG})..."
${CXX} -std=c++20 ${OPT_FLAGS} -Wall -Wextra -I"${ROOT_DIR}/include" -c \
    "${ROOT_DIR}/src/main.cpp" -o "${BUILD_DIR}/main.o"
for f in piece_table document syntax search encoding; do
    ${CXX} -std=c++20 ${OPT_FLAGS} -Wall -Wextra -Wpedantic -I"${ROOT_DIR}/include" -c \
        "${ROOT_DIR}/src/core/${f}.cpp" -o "${BUILD_DIR}/${f}.o"
done
for f in theme components editor_app; do
    ${CXX} -std=c++20 ${OPT_FLAGS} -Wall -Wextra -Wpedantic -I"${ROOT_DIR}/include" -c \
        "${ROOT_DIR}/src/ui/${f}.cpp" -o "${BUILD_DIR}/${f}.o"
done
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

echo "[lotion] Built ${BUILD_DIR}/Lotion.app, ${BUILD_DIR}/lotion-tui and the tests"
