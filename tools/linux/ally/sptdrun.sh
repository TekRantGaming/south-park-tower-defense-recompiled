#!/usr/bin/env bash
# Ally (Bazzite) test runs of the Linux release. Everything lives in ~/south_park_td-test; remove the folder afterwards.
#   sptdrun.sh rl-prepare            the tarball as RecompLauncher runs it: --prepare with the files in ~/south_park_td-test/files
#   sptdrun.sh rl-play <seconds>     the same install: --play, muted, stopped after <seconds>
#   sptdrun.sh appimage <seconds>    the AppImage as a player starts it (portable folder beside it), launcher screenshot
#   sptdrun.sh join <address> <seconds> [name]   online: the release game joins the direct game at <address>
#   sptdrun.sh steam <seconds>      online: the release game with Steam (init, overlay, invites listener)
#   sptdrun.sh host <seconds> <input> [mode] [name]   online: the test build in ~/south_park_td-test/testbuild
#                                   (sptd-linux-relwithdebinfo, stripped) with SPTD_DEV_INPUT=<input> hosts a game
#   sptdrun.sh stop | status
# Bazzite ends processes started over ssh when the connection closes, so runs are a systemd user unit (south_park_td-test)
# with the desktop session's environment (plasmashell's). No xdotool or ydotool (KWin would ask the player).
set -u
T=$HOME/south_park_td-test
F=$T/files
cmd=${1:-status}; shift || true
desktop_env() {
  local pid; pid=$(pgrep -u "$(id -u)" -x plasmashell | head -1)
  [ -n "$pid" ] || { echo "no plasmashell: is the Ally in desktop mode?" >&2; return 1; }
  tr '\0' '\n' < /proc/$pid/environ | grep -E '^(WAYLAND_DISPLAY|DISPLAY|XDG_RUNTIME_DIR|XDG_SESSION_TYPE|XDG_CURRENT_DESKTOP|DBUS_SESSION_BUS_ADDRESS|XAUTHORITY|PULSE_SERVER)='
}
run_unit() {  # <working dir> <log> <env...> -- <program> <args...>
  local dir=$1 log=$2; shift 2
  local envs=(--setenv=XDG_CACHE_HOME=$T/xdg/cache --setenv=XDG_CONFIG_HOME=$T/xdg/config --setenv=XDG_DATA_HOME=$T/xdg/data)
  while IFS= read -r kv; do envs+=(--setenv="$kv"); done < <(desktop_env) || exit 1
  while [ "$1" != -- ]; do envs+=(--setenv="$1"); shift; done; shift
  systemctl --user reset-failed south_park_td-test 2>/dev/null
  systemd-run --user --quiet --unit=south_park_td-test --working-directory="$dir" "${envs[@]}" -p ExitType=cgroup \
    -p StandardOutput=append:"$log" -p StandardError=append:"$log" "$@"
}
wait_unit() {  # <max seconds>
  for i in $(seq 1 "$1"); do systemctl --user is-active --quiet south_park_td-test || return 0; sleep 1; done; return 1
}
stop_unit() {
  pkill -TERM -f '(usr/bin|testbuild)/south_park_td(_game)?( |$)' 2>/dev/null
  wait_unit 15 || systemctl --user stop south_park_td-test
}
mkdir -p "$T/xdg"
case $cmd in
rl-prepare)
  rm -rf "$T/rl"; mkdir -p "$T/rl"; tar -C "$T/rl" -xJf "$T"/SouthParkTD-*-linux-x86_64.tar.xz
  I=$T/rl/SouthParkTD; mkdir -p "$I/recompdata"; : > "$T/rl-prepare.txt"
  run_unit "$T" "$T/rl-prepare.txt" RECOMPLAUNCHER=1 RECOMPLAUNCHER_DATA="$I/recompdata" APPDIR="$I" -- \
    "$I/AppRun" --prepare "--game=$F/base" "--dlc1=$F/dlc_bonus" "--dlc2=$F/dlc_chaos"
  wait_unit 900 || echo "still running after 15 minutes"
  cat "$T/rl-prepare.txt"; systemctl --user status south_park_td-test --no-pager 2>/dev/null | grep -i "status=" ;;
rl-play)
  I=$T/rl/SouthParkTD; : > "$T/rl-play.txt"
  run_unit "$T" "$T/rl-play.txt" RECOMPLAUNCHER=1 RECOMPLAUNCHER_DATA="$I/recompdata" APPDIR="$I" -- "$I/AppRun" --play --apu.mute=true
  sleep "${1:-30}"; stop_unit
  L=$(ls -t "$I"/recompdata/games/south_park_td/logs/*.log | head -1)
  grep -E "SPTD:|Created|loaded from|VulkanPresenter|E core|E gpu" "$L" | grep -v "Vulkan Info" | tail -25 ;;
appimage)
  rm -rf "$T/ai"; mkdir -p "$T/ai"; cp "$T"/SouthParkTD-*-linux-x86_64.AppImage "$T/ai/"; chmod +x "$T"/ai/*.AppImage
  : > "$T/ai.txt"
  run_unit "$T/ai" "$T/ai.txt" -- "$T/ai/$(ls "$T/ai" | grep AppImage)" --screenshot "$T/ai/home.bmp" --frames 600 --view home
  wait_unit "${1:-60}" || stop_unit
  cat "$T/ai.txt" | tail -5; find "$T/ai" -maxdepth 3 | sed "s|$T/||" | head -20
  echo "xdg folders (should be empty):"; find "$T/xdg" -mindepth 1 | head ;;
join|steam)  # the game alone from the unpacked tarball, with the game files in $F/base as they are
  [ -x "$T/rl/SouthParkTD/usr/bin/south_park_td_game" ] || { rm -rf "$T/rl"; mkdir -p "$T/rl"; tar -C "$T/rl" -xJf "$T"/SouthParkTD-*-linux-x86_64.tar.xz; }
  B=$T/rl/SouthParkTD/usr/bin; D=$T/$cmd; mkdir -p "$D"; rm -rf "$D/logs"; : > "$T/$cmd.txt"
  if [ "$cmd" = join ]; then
    online=(--sptd.online=direct "--sptd.online_join=$1" "--sptd.online_name=${3:-ALLY}"); secs=${2:-60}
  else
    online=(--sptd.online=steam); secs=${1:-40}
  fi
  run_unit "$D" "$T/$cmd.txt" -- "$B/south_park_td_game" "--app.root=$D" "--game_data_root=$F/base" --ui.fullscreen=false \
    --apu.mute=true "${online[@]}"
  sleep "$secs"; stop_unit
  grep -h "SPTD online\|E core\|crash" "$D"/logs/*.log | cut -c25- | grep -v "answering" | head -40 ;;
host)
  D=$T/host; mkdir -p "$D"; rm -rf "$D/logs"; : > "$T/host.txt"
  run_unit "$D" "$T/host.txt" "SPTD_DEV_INPUT=$2" -- "$T/testbuild/south_park_td_game" "--app.root=$D" \
    "--game_data_root=$F/base" --ui.fullscreen=false --apu.mute=true "--sptd.online=${3:-direct}" \
    "--sptd.online_name=${4:-ALLYHOST}"
  sleep "${1:-200}"; stop_unit
  grep -h "SPTD online\|E core\|crash" "$D"/logs/*.log | cut -c25- | grep -v "answering" | head -40 ;;
stop) stop_unit ;;
status) systemctl --user status south_park_td-test --no-pager 2>&1 | head -5 ;;
esac
