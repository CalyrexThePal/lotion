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
    cmake --build "${BUILD_DIR}" -j"$(nproc 2>/dev/null || echo 4)"
    echo "[lotion] Built ${BUILD_DIR}/lotion and ${BUILD_DIR}/lotion-tui"
    exit 0
fi

CXX="${CXX:-g++}"
PKG_FLAGS="$(pkg-config --cflags --libs x11 cairo pangocairo)"
mkdir -p "${BUILD_DIR}"

OPT_FLAGS="-O2 -DNDEBUG"
STRIP_FLAGS="-s"
if [ "${CONFIG}" = "Debug" ]; then
    OPT_FLAGS="-Og -g"
    STRIP_FLAGS=""
fi

echo "[lotion] Building directly with ${CXX} (${CONFIG})..."
${CXX} -std=c++20 ${OPT_FLAGS} -Wall -Wextra -ffunction-sections -fdata-sections \
    -I"${ROOT_DIR}/include" -I"${ROOT_DIR}/src/platform/linux" \
    "${ROOT_DIR}/src/main.cpp" \
    "${ROOT_DIR}/src/core/piece_table.cpp" \
    "${ROOT_DIR}/src/core/document.cpp" \
    "${ROOT_DIR}/src/core/syntax.cpp" \
    "${ROOT_DIR}/src/core/search.cpp" \
    "${ROOT_DIR}/src/core/encoding.cpp" \
    "${ROOT_DIR}/src/ui/theme.cpp" \
    "${ROOT_DIR}/src/ui/components.cpp" \
    "${ROOT_DIR}/src/ui/editor_app.cpp" \
    "${ROOT_DIR}/src/platform/linux/linux_renderer.cpp" \
    "${ROOT_DIR}/src/platform/linux/linux_platform.cpp" \
    -Wl,--gc-sections ${STRIP_FLAGS} \
    ${PKG_FLAGS} \
    -o "${BUILD_DIR}/lotion"

${CXX} -std=c++20 ${OPT_FLAGS} -Wall -Wextra -Wpedantic \
    -I"${ROOT_DIR}/include" \
    "${ROOT_DIR}/tests/core_tests.cpp" \
    "${ROOT_DIR}/src/core/piece_table.cpp" \
    "${ROOT_DIR}/src/core/document.cpp" \
    "${ROOT_DIR}/src/core/syntax.cpp" \
    "${ROOT_DIR}/src/core/search.cpp" \
    "${ROOT_DIR}/src/core/encoding.cpp" \
    -o "${BUILD_DIR}/lotion_core_tests"

# Terminal mode: needs only the core and the theme tables (no X11).
CORE_SOURCES="${ROOT_DIR}/src/core/piece_table.cpp ${ROOT_DIR}/src/core/document.cpp ${ROOT_DIR}/src/core/syntax.cpp ${ROOT_DIR}/src/core/search.cpp ${ROOT_DIR}/src/core/encoding.cpp"
TUI_SOURCES="${ROOT_DIR}/src/tui/input_parser.cpp ${ROOT_DIR}/src/tui/screen.cpp ${ROOT_DIR}/src/tui/tui_app.cpp ${ROOT_DIR}/src/tui/terminal_posix.cpp ${ROOT_DIR}/src/ui/theme.cpp"
${CXX} -std=c++20 ${OPT_FLAGS} -Wall -Wextra -Wpedantic \
    -I"${ROOT_DIR}/include" -I"${ROOT_DIR}/src/tui" \
    "${ROOT_DIR}/src/tui/main.cpp" ${TUI_SOURCES} ${CORE_SOURCES} ${STRIP_FLAGS} \
    -o "${BUILD_DIR}/lotion-tui"
${CXX} -std=c++20 ${OPT_FLAGS} -Wall -Wextra -Wpedantic \
    -I"${ROOT_DIR}/include" -I"${ROOT_DIR}/src/tui" \
    "${ROOT_DIR}/tests/tui_tests.cpp" ${TUI_SOURCES} ${CORE_SOURCES} \
    -o "${BUILD_DIR}/lotion_tui_tests"

echo "[lotion] Built ${BUILD_DIR}/lotion, ${BUILD_DIR}/lotion-tui and the tests"
