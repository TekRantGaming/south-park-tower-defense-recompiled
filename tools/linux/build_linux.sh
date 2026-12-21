#!/usr/bin/env bash
# Builds the game and the launcher for Linux (in WSL Ubuntu 24.04, or any Linux with clang-20, cmake and ninja).
# Everything stays inside the repository: sptd/out/build/sptd-linux-release and launcher/build-linux.
#
#   wsl -d Ubuntu-24.04 -- bash "/mnt/d/.../repo/tools/linux/build_linux.sh"
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
JOBS="${JOBS:-$(nproc)}"
# Keep in step with setup.ps1 and find_package(rexglue ...) in sptd/CMakeLists.txt.
SDK_VERSION=0.12.0
SDK_SHA256=684ccdb0d2b7e27c467282fe1d7e9ea278559bdc7290a3a235609ee22e1101f2  # rexglue-sdk-0.12.0-linux-amd64.zip

# The Linux SDK, unpacked here rather than on Windows so its symlinks and file modes survive.
SDK_DIR="$ROOT/tools/rexglue"
if [ ! -x "$SDK_DIR/linux-amd64/bin/rexglue" ]; then
  if [ -e "$SDK_DIR/linux-amd64" ]; then
    echo "tools/rexglue/linux-amd64 is not a complete SDK $SDK_VERSION: delete it and run this again" >&2
    exit 1
  fi
  ZIP="$SDK_DIR/rexglue-sdk-$SDK_VERSION-linux-amd64.zip"
  mkdir -p "$SDK_DIR"
  echo "== ReXGlue SDK $SDK_VERSION (linux-amd64, about 122 MB)"
  curl -fL --retry 3 -o "$ZIP" \
    "https://github.com/rexglue/rexglue-sdk/releases/download/v$SDK_VERSION/rexglue-sdk-$SDK_VERSION-linux-amd64.zip"
  echo "$SDK_SHA256  $ZIP" | sha256sum -c --quiet || { rm -f "$ZIP"; exit 1; }
  unzip -q -o "$ZIP" -d "$SDK_DIR"
  rm -f "$ZIP"
fi
if ! grep -qs "PACKAGE_VERSION \"$SDK_VERSION\"" "$SDK_DIR"/linux-amd64/lib/cmake/rexglue/rexglueConfigVersion.cmake; then
  echo "tools/rexglue/linux-amd64 is not ReXGlue SDK $SDK_VERSION: delete it and run this again" >&2
  exit 1
fi

echo "== game"
mkdir -p "$ROOT/sptd/out"
cd "$ROOT/sptd"
cmake --preset sptd-linux-release > "$ROOT/sptd/out/linux-configure.log" 2>&1 || { tail -30 "$ROOT/sptd/out/linux-configure.log"; exit 1; }
cmake --build out/build/sptd-linux-release -j "$JOBS" 2>&1 | tail -5

echo "== launcher"
configure_launcher() {
  cmake -S "$ROOT/launcher" -B "$ROOT/launcher/build-linux" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 > "$ROOT/launcher/linux-configure.log" 2>&1 ||
    { tail -30 "$ROOT/launcher/linux-configure.log"; exit 1; }
}
configure_launcher
# An apostrophe in the path ("Let's") breaks SDL2's custom commands under Ninja: quote them and configure again.
SDL2_SRC="$ROOT/launcher/build-linux/_deps/trg_sdl2_src-src"
if [[ "$ROOT" == *"'"* && -f "$SDL2_SRC/CMakeLists.txt" ]]; then
  python3 "$ROOT/tools/linux/sdl2_verbatim.py" "$SDL2_SRC"
  configure_launcher
fi
cmake --build "$ROOT/launcher/build-linux" -j "$JOBS" 2>&1 | tail -5

ls -la "$ROOT/sptd/out/build/sptd-linux-release/south_park_td_game" "$ROOT/launcher/build-linux/south_park_td"
