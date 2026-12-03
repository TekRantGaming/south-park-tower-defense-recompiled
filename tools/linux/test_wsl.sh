#!/usr/bin/env bash
# Tests the Linux release in WSL as RecompLauncher runs it: the tarball unpacked, APPIMAGE unset, APPDIR set,
# RECOMPLAUNCHER=1 and RECOMPLAUNCHER_DATA in the folder. Everything stays in <work>/linux-test.
#   bash test_wsl.sh <version> <work folder> <game files folder>
set -uo pipefail
VERSION="$1"; WORK="$2"; FILES="$3"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
T="$WORK/linux-test"
rm -rf "$T"; mkdir -p "$T"
tar -C "$T" -xJf "$ROOT/dist/linux/SouthParkTD-v$VERSION-linux-x86_64.tar.xz"
I="$T/SouthParkTD"
export RECOMPLAUNCHER=1 RECOMPLAUNCHER_DATA="$I/recompdata" APPDIR="$I"
# Their own XDG folders, which must stay empty (portable): nothing goes in ~/.local, ~/.config or ~/.cache.
export XDG_DATA_HOME="$T/xdg/data" XDG_CACHE_HOME="$T/xdg/cache" XDG_CONFIG_HOME="$T/xdg/config"
mkdir -p "$XDG_DATA_HOME" "$XDG_CACHE_HOME" "$XDG_CONFIG_HOME"
unset APPIMAGE
mkdir -p "$RECOMPLAUNCHER_DATA"
cd "$T"
echo "== prepare"
"$I/AppRun" --prepare \
  "--game=$FILES/Base game/South Park - Let's Go Tower Defense Play! (World) (XBLA)/58410931/000D0000/A7603793FD5268F4CDA9EC80D1921F0F2F8392D558" \
  "--dlc1=$FILES/DLC/South Park - Let's Go Tower Defense Play! - Bonus Challenge Levels (World) (Addon)/58410931/00000002/7A56F969503EB6FC3B7D98866AFC10FDACB6738058"
echo "prepare exit $?"
echo "== prepare again (both packs)"
"$I/AppRun" --prepare \
  "--dlc1=$FILES/DLC/South Park - Let's Go Tower Defense Play! - Bonus Challenge Levels (World) (Addon)/58410931/00000002/7A56F969503EB6FC3B7D98866AFC10FDACB6738058" \
  "--dlc2=$FILES/DLC/South Park - Let's Go Tower Defense Play! - Unlock Professor Chaos (World) (Addon)/58410931/00000002/6C2A0E1B0548F49C695D4692D4F462E70DCCB3A058"
echo "prepare exit $?"
echo "== play (20 s, muted)"
timeout -s INT 20 "$I/AppRun" --play --apu.mute=true; echo "play exit $?"
L=$(ls -t "$RECOMPLAUNCHER_DATA/games/south_park_td/logs/"*.log 2>/dev/null | head -1)
[ -n "$L" ] && grep -E "SPTD:|vulkan|Vulkan|error|Created" "$L" | head -20
echo "== XDG folders (should be empty)"
find "$T/xdg" -mindepth 2 | head -20
echo "== files written outside the folder?"
find "$T" -newer "$T/SouthParkTD/AppRun" -maxdepth 3 -type d | sed "s|$T||" | head -20
