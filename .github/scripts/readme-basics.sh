#!/bin/bash
# Prints the first pacman command of the README (the basics), made to run as root without questions.
set -euo pipefail
command=$(awk '/^sudo pacman -S --needed/ { on = 1 } on { print } on && !/\\$/ { exit }' README.md)
[ -n "$command" ] || { echo "README.md has no pacman command" >&2; exit 1; }
echo "${command/sudo pacman -S/pacman -S --noconfirm}"
