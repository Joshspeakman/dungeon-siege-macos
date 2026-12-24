#!/bin/bash
# dev/dropin_test.sh <app> <game folder> <scratch folder>: a check of a built release app, as a player installs it.
# The app is started by launchd, as the Finder does (256 open files), with a home folder of its own in the scratch folder:
# setup from the game folder, the main button pressed on each screen; then the game it built, muted, in the test window.
# The app's signature has to be whole after each: nothing may be written into the app.
# DROPIN_STEP=setup or boot does one half. Pictures and logs are in the scratch folder. DROPIN_BIN: one game of a suite
# (GTA3). BOOT_SECONDS: how long the game runs before its picture is taken (60). BOOT_SCRIPT: DS_SCRIPT for it.
set -uo pipefail
A="$(cd "$1" && pwd)"; G="$(cd "$2" && pwd)"; mkdir -p "$3/home" "$3/boot"; T="$(cd "$3" && pwd)"; H="$T/home"
X="$A/Contents/MacOS/${DROPIN_BIN:-$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$A/Contents/Info.plist")}"
CFG="$A/Contents/Resources/setup/game.json"; [ -z "${DROPIN_BIN:-}" ] || CFG="$A/Contents/Resources/setup/$DROPIN_BIN.json"
R="$H/Games/$(/usr/bin/plutil -extract folder raw -o - "$CFG")"; RC="$R/$(/usr/bin/plutil -extract build_dir raw -o - "$CFG" 2>/dev/null || echo recomp)"
P=
start() {   # start <name> <VAR=value>...: opens the app; P: its process
  local n="$1" e=(); shift; for v in HOME="$H" CFFIXED_USER_HOME="$H" DS_TEST=1 W32_AUDIO_MUTE=1 "$@"; do e+=(--env "$v"); done
  local before; before=" $(pgrep -f "^$X" | tr '\n' ' ') "; open -g -n -a "$A" "${e[@]}" --stdout "$T/$n.out" --stderr "$T/$n.txt"
  P=; for _ in $(seq 1 50); do for p in $(pgrep -f "^$X"); do case "$before" in *" $p "*) ;; *) P=$p;; esac; done; [ -n "$P" ] && break; sleep 0.2; done
  [ -n "$P" ] || { echo "the app didn't start"; exit 1; }
}
stop() { kill -0 "$P" 2>/dev/null && kill "$P"; for _ in $(seq 1 50); do kill -0 "$P" 2>/dev/null || return 0; sleep 0.2; done; kill -9 "$P"; }
signed() { local w; w="$(codesign --verify --deep --strict "$A" 2>&1)" && echo "signature whole after $1" || { echo "SIGNATURE BROKEN after $1: $w"; exit 1; }; }
if [ "${DROPIN_STEP:-setup}" = setup ]; then
[ ! -e "$RC" ] || { echo "already set up: $RC"; exit 1; }
start setup DS_SETUP_SHOTS="$T" DS_SETUP_FOLDER="$G" DS_SETUP_PRESS=1 DS_EXIT_AFTER=5; t=$(date +%s)
while kill -0 "$P" 2>/dev/null && [ ! -f "$RC/ready.json" ] && [ $(( $(date +%s) - t )) -lt 3000 ]; do sleep 2; done
[ -f "$RC/ready.json" ] || { echo "setup didn't finish"; grep -a "setup" "$T/setup.txt" | tail -5; stop; exit 1; }
echo "set up in $(( $(date +%s) - t )) s"; sleep 3; stop; signed setup
fi
[ "${DROPIN_STEP:-boot}" = boot ] || exit 0
: > "$T/boot/cmd.txt"; start boot DS_CMDFILE="$T/boot/cmd.txt" ${BOOT_SCRIPT:+DS_SCRIPT="$BOOT_SCRIPT"}; sleep "${BOOT_SECONDS:-60}"
echo "shot:$T/boot/shot.png" >> "$T/boot/cmd.txt"; sleep 3
kill -0 "$P" 2>/dev/null && echo "the game runs after ${BOOT_SECONDS:-60} s" || echo "the game ended by itself"; stop
echo "picture: $([ -s "$T/boot/shot.png" ] && echo "$T/boot/shot.png" || echo none); crash reports: $(ls "$R/CrashReports" 2>/dev/null | wc -l | tr -d ' ')"
signed play
