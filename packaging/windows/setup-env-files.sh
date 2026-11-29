#!/bin/bash
# Writes the toolchain, Qt and qmake files of the Windows build environment into PD_WIN_WORK,
# from templates/ with that folder's path filled in. Run it once after creating the environment
# (see BUILDING.md) and again whenever a template changes.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
W=${PD_WIN_WORK:-$HOME/PhaseDeskWin}
[ -d "$W" ] || { echo "no build environment at $W (set PD_WIN_WORK)" >&2; exit 1; }
cd "$HERE/templates"
find . -name '*.in' | while read -r t; do
  out="$W/${t#./}"; out=${out%.in}
  mkdir -p "$(dirname "$out")"
  sed "s|@PD_WIN_WORK@|$W|g" "$t" > "$out"
done
echo "environment files written to $W"
