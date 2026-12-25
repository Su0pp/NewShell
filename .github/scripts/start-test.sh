#!/bin/bash
# Starts the shell in a sway that has no screen, draws in software, and checks that it stays up and answers.
set -euo pipefail
work=$(mktemp -d)
export HOME=$work/home XDG_RUNTIME_DIR=$work/run
mkdir -p "$HOME" && mkdir -m 700 "$XDG_RUNTIME_DIR"
unset WAYLAND_DISPLAY DISPLAY XDG_STATE_HOME XDG_CACHE_HOME XDG_CONFIG_HOME XDG_DATA_HOME
export WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 WLR_RENDERER=pixman LIBGL_ALWAYS_SOFTWARE=1
echo 'output HEADLESS-1 mode 1280x900' > "$work/sway.conf"

sway -c "$work/sway.conf" > "$work/sway.log" 2>&1 &
sway=$!
shell=
finish() {
    result=$?
    echo "--- the shell said"; cat "$work/shell.log" 2>/dev/null || true
    [ $result = 0 ] || { echo "--- sway said"; tail -n 40 "$work/sway.log"; }
    [ -z "$shell" ] || kill "$shell" 2>/dev/null || true
    kill "$sway" 2>/dev/null || true
}
trap finish EXIT

for _ in $(seq 50); do
    for socket in "$XDG_RUNTIME_DIR"/wayland-?; do [ -S "$socket" ] && export WAYLAND_DISPLAY=${socket##*/}; done
    [ -n "${WAYLAND_DISPLAY:-}" ] && break
    sleep 0.2
done
[ -n "${WAYLAND_DISPLAY:-}" ] || { echo "sway did not start"; exit 1; }

stdbuf -oL ./build/NewShell > "$work/shell.log" 2>&1 &
shell=$!
for _ in $(seq 100); do
    grep -q "bar is" "$work/shell.log" && break
    kill -0 "$shell" 2>/dev/null || { echo "the shell ended early"; exit 1; }
    sleep 0.2
done
grep -q "bar is" "$work/shell.log" || { echo "the bar never came up"; exit 1; }

for page in launcher settings wallpapers; do
    ./build/NewShell toggle "$page"
    sleep 2
    kill -0 "$shell" 2>/dev/null || { echo "the shell ended after: toggle $page"; exit 1; }
done
echo "the shell runs and answers"
