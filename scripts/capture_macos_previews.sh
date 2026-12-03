#!/usr/bin/env bash
# Regenerates the README UI previews (assets/screenshots/*.png) from a real
# macOS build of Lotion.app, using the app's own --screenshot export.
#
#   ./scripts/build_macos.sh Release
#   ./scripts/capture_macos_previews.sh [path/to/Lotion.app] [output_dir]
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
APP_ARG="${1:-${ROOT_DIR}/build/Lotion.app}"
APP="$(cd "$(dirname "${APP_ARG}")" && pwd)/$(basename "${APP_ARG}")"
OUT_DIR="${2:-${ROOT_DIR}/assets/screenshots}"
SAMPLES="${ROOT_DIR}/assets/lang_samples"
TIMEOUT_SECONDS="${LOTION_CAPTURE_TIMEOUT:-60}"

if [ ! -x "${APP}/Contents/MacOS/Lotion" ]; then
    echo "[lotion] ${APP} not found; build it first with ./scripts/build_macos.sh Release" >&2
    exit 1
fi
mkdir -p "${OUT_DIR}"
OUT_DIR="$(cd "${OUT_DIR}" && pwd)"

# Launch through LaunchServices so the window becomes the active, frontmost window
# (colored traffic lights), exactly as when the app is opened from Finder or the Dock.
shot() {
    local name="$1"
    shift
    local out="${OUT_DIR}/${name}"
    rm -f "${out}"
    echo "[lotion] Capturing ${name}"
    open -n -W "${APP}" --args --geometry 1280x800 --screenshot "${out}" "$@" &
    local launcher=$!
    local waited=0
    while kill -0 "${launcher}" 2>/dev/null; do
        if [ "${waited}" -ge "${TIMEOUT_SECONDS}" ]; then
            echo "[lotion] ${name}: timed out after ${TIMEOUT_SECONDS}s" >&2
            pkill -f "${APP}/Contents/MacOS/Lotion" || true
            kill "${launcher}" 2>/dev/null || true
            return 1
        fi
        sleep 1
        waited=$((waited + 1))
    done
    wait "${launcher}" || true
    if [ ! -s "${out}" ]; then
        echo "[lotion] ${name}: no screenshot was written" >&2
        return 1
    fi
}

shot tokyo-night-main.png \
    --folder "${ROOT_DIR}" \
    "${ROOT_DIR}/README.md" \
    "${ROOT_DIR}/include/lotion/theme.hpp" \
    "${ROOT_DIR}/src/ui/theme.cpp"

shot language-selector.png --languages \
    --folder "${SAMPLES}" \
    "${SAMPLES}/server.go" \
    "${SAMPLES}/analytics.sql" \
    "${SAMPLES}/deploy.yaml" \
    "${SAMPLES}/pipeline.py"

shot python-tokyo-night.png \
    --folder "${SAMPLES}" \
    "${SAMPLES}/server.go" \
    "${SAMPLES}/analytics.sql" \
    "${SAMPLES}/deploy.yaml" \
    "${SAMPLES}/changes.diff" \
    "${SAMPLES}/pipeline.py"

shot sql-tokyo-night-storm.png --theme storm \
    --folder "${SAMPLES}" \
    "${SAMPLES}/pipeline.py" \
    "${SAMPLES}/server.go" \
    "${SAMPLES}/deploy.yaml" \
    "${SAMPLES}/analytics.sql"

echo "[lotion] Wrote previews to ${OUT_DIR}"
