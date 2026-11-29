#!/bin/bash
# Phase Desk client for Windows: builds PhaseDesk.exe from this repository's client/ folder with
# Qt's MSVC-ABI build and clang, on Linux, then stages it (deploy-client.sh).
# Needs the Windows build environment in PD_WIN_WORK (see BUILDING.md).
# Usage: build-client.sh arm64|x64
set -euo pipefail
REPO=$(cd "$(dirname "$0")/../.." && pwd)
W=${PD_WIN_WORK:-$HOME/PhaseDeskWin}
A=${1:?arm64 or x64}
case $A in arm64|x64) ;; *) echo "arm64 or x64" >&2; exit 1 ;; esac
B=$W/client-msvc-$A
mkdir -p "$B"
# qmake keeps the project it was made for; a build folder from another source tree starts over.
if [ -f "$B/Makefile" ] && ! grep -q -- "-o Makefile $REPO/client/moonlight-qt.pro " "$B/Makefile"; then
  rm -rf "$B"; mkdir -p "$B"
fi
cd "$B"
if [ ! -f Makefile ]; then
  "$W/qt/6.12.0/gcc_64/bin/qmake" -o Makefile "$REPO/client/moonlight-qt.pro" -qtconf "$W/qt-msvc-$A.conf" \
    -spec "$W/mkspecs/win32-clang-msvcabi-$A" CONFIG+=release > qmake.log 2>&1 || { tail -20 qmake.log; exit 1; }
fi
# The resource object keeps the old version text when only version.txt changed.
rm -f app/release/PhaseDesk_resource_res.o
make -j"$(nproc)" > make.log 2>&1 || { grep -m20 -E "error|Error" make.log; exit 1; }
"$REPO/packaging/windows/deploy-client.sh" "$A"
echo "$A: client built and staged"
