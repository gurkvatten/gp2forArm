#!/usr/bin/env bash
set -euo pipefail

# Fetches SDL2 2.30.11 official Android Java bridge sources into android/app/build/sdl-java
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
DEST="$SCRIPT_DIR/app/build/sdl-java"

if [ -d "$DEST/org/libsdl/app" ]; then
    echo "[ANDROID] SDL2 Java sources already present at $DEST"
    exit 0
fi

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

echo "[ANDROID] Fetching SDL2 release-2.30.11 Android Java sources..."
git clone --depth 1 --branch release-2.30.11 --filter=blob:none --sparse \
    https://github.com/libsdl-org/SDL.git "$TMP_DIR/sdl"
git -C "$TMP_DIR/sdl" sparse-checkout set android-project/app/src/main/java

mkdir -p "$DEST"
cp -R "$TMP_DIR/sdl/android-project/app/src/main/java/"* "$DEST/"
echo "[ANDROID] Installed SDL2 Java sources into $DEST"
