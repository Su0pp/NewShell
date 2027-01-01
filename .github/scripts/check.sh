#!/bin/bash
# The program starts as far as its help, and installs with the links that belong to it.
set -euo pipefail
./build/NewShell help
root=$(mktemp -d)
DESTDIR=$root meson install -C build --no-rebuild
cd "$root/usr/local/bin"
ls -l
test -x NewShell
test -x newshell-greeter
for link in shell-new newshell-share-picker; do
    [ "$(readlink "$link")" = NewShell ] || { echo "$link does not point to NewShell"; exit 1; }
done
