#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
cd "$build"
if [ -n "${QMAKE:-}" ]; then
    "$QMAKE" "$root/tests/maintenance.pro"
elif command -v qmake-qt5 >/dev/null 2>&1; then
    qmake-qt5 "$root/tests/maintenance.pro"
else
    qmake "$root/tests/maintenance.pro"
fi
make -j2
./maintenance-test
