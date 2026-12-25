#!/usr/bin/env bash
set -euo pipefail

APP_BUNDLE="${1:-build/app/gp2forArm.app}"
MAIN_BIN="${APP_BUNDLE}/Contents/MacOS/gp2forArm"
FRAMEWORKS_DIR="${APP_BUNDLE}/Contents/Frameworks"

if [[ ! -x "${MAIN_BIN}" ]]; then
    echo "Error: Executable not found at ${MAIN_BIN}" >&2
    exit 1
fi

mkdir -p "${FRAMEWORKS_DIR}"

# Add @executable_path/../Frameworks to rpath so dlopen() (e.g. sdl2-compat -> libSDL3) finds bundled dylibs
install_name_tool -add_rpath "@executable_path/../Frameworks" "${MAIN_BIN}" 2>/dev/null || true

bundle_deps() {
    local target="$1"
    local deps
    deps=$(otool -L "${target}" | tail -n +2 | awk '{print $1}' | grep -E '^/opt/homebrew/|^/usr/local/' || true)

    for dep in ${deps}; do
        local base
        base=$(basename "${dep}")
        local dest="${FRAMEWORKS_DIR}/${base}"

        if [[ ! -f "${dest}" ]]; then
            echo "  Bundling ${base} from ${dep}"
            cp -L "${dep}" "${dest}"
            chmod 755 "${dest}"
            install_name_tool -id "@executable_path/../Frameworks/${base}" "${dest}"
            bundle_deps "${dest}"
        fi

        install_name_tool -change "${dep}" "@executable_path/../Frameworks/${base}" "${target}"
    done
}

echo "[bundle] Bundling Homebrew dylibs into ${APP_BUNDLE}..."
bundle_deps "${MAIN_BIN}"

# sdl2-compat dynamically dlopen()s libSDL3.0.dylib at runtime; bundle it if present
BREW_PREFIX=$(brew --prefix 2>/dev/null || echo "/opt/homebrew")
SDL3_DYLIB="${BREW_PREFIX}/lib/libSDL3.0.dylib"
if [[ -f "${SDL3_DYLIB}" && ! -f "${FRAMEWORKS_DIR}/libSDL3.0.dylib" ]]; then
    echo "  Bundling libSDL3.0.dylib (for sdl2-compat)"
    cp -L "${SDL3_DYLIB}" "${FRAMEWORKS_DIR}/libSDL3.0.dylib"
    chmod 755 "${FRAMEWORKS_DIR}/libSDL3.0.dylib"
    install_name_tool -id "@executable_path/../Frameworks/libSDL3.0.dylib" "${FRAMEWORKS_DIR}/libSDL3.0.dylib"
    bundle_deps "${FRAMEWORKS_DIR}/libSDL3.0.dylib"
fi

echo "[bundle] Ad-hoc signing ${APP_BUNDLE}..."
codesign --force --deep --sign - "${APP_BUNDLE}"

echo "[bundle] Verifying dependencies of ${MAIN_BIN}:"
otool -L "${MAIN_BIN}"
