#!/usr/bin/env bash
# Launch Unity 6000.0.67f1 inside the unityhub FHS env on a throwaway Xvfb display,
# with a spy shim logging every XSetClassHint / XStoreName / window-type change.
# Fully isolated from the real desktop (temp HOME, temp XDG dirs, own X server).
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
UNITY="$HOME/Unity/Hub/Editor/6000.0.67f1/Editor/Unity"
FHS=/nix/store/z7j1zr4708hd9jfmfc7zfdh0n6ravfsd-unityhub-fhs-env-3.22.6/bin/unityhub-fhs-env
SPY="$HERE/unity-popupfix.so"
LOG="$HERE/capture.log"
SPYLOG="$HERE/spy-events.log"
XDUMP="$HERE/xwininfo.txt"
XVFB="$(command -v Xvfb)"
XWININFO="$(command -v xwininfo)"
: > "$LOG"; : > "$SPYLOG"

TMPHOME=$(mktemp -d /tmp/opencode/unity-re/tmp-home.XXXXXX)
cleanup() {
  [[ -n "${UPID:-}" ]] && kill "$UPID" 2>/dev/null
  [[ -n "${XPID:-}" ]] && kill "$XPID" 2>/dev/null
  rm -rf "$TMPHOME"
}
trap cleanup EXIT

"$XVFB" :99 -screen 0 1920x1080x24 &
XPID=$!
sleep 2
export DISPLAY=:99
export HOME="$TMPHOME"
export XDG_CONFIG_HOME="$TMPHOME/.config"
export XDG_CACHE_HOME="$TMPHOME/.cache"
export XDG_DATA_HOME="$TMPHOME/.local/share"
mkdir -p "$XDG_CONFIG_HOME" "$XDG_CACHE_HOME" "$XDG_DATA_HOME"

echo "=== launching Unity via FHS $(date) ===" >> "$LOG"
PROJ=/tmp/opencode/unity-re/emptyproj
( cd "$PROJ" && UNITY_POPUP_DEBUG=1 UNITY_POPUP_LOG=/tmp/opencode/unity-re/popupfix.log LD_PRELOAD="$SPY" "$FHS" "$UNITY" \
  -projectPath "$PROJ" -logFile "$TMPHOME/unity.log" >>"$LOG" 2>&1 ) &
UPID=$!

sleep 40
"$XWININFO" -root -tree > "$XDUMP" 2>&1 || true
echo "=== xwininfo tree ===" >> "$LOG"; cat "$XDUMP" >> "$LOG"

# GUI mode won't quit on its own; kill after capture
sleep 5
kill "$UPID" 2>/dev/null
wait "$UPID" 2>/dev/null; rc=$?
echo "=== unity exited rc=$rc $(date) ===" >> "$LOG"
tail -8 "$TMPHOME/unity.log" 2>/dev/null >> "$LOG" || true
echo "DONE rc=$rc"
