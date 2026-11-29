#!/bin/bash
# Release build of the Phase Desk client for Linux, from this repository's client/ folder:
# builds out/, exports to repo/, writes phase-desk.flatpak (all in this folder; needs
# flatpak, the org.flatpak.Builder app and the org.kde.Sdk 6.11 runtime).
# The build is then started once in the background (no window) and its log checked for QML
# errors; with any, phase-desk.flatpak is removed so a broken build can't be installed.
cd "$(dirname "$0")" || exit 1
export XDG_RUNTIME_DIR=/run/user/$(id -u) DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/$(id -u)/bus
git -C ../.. log --oneline -1 2>/dev/null
flatpak run --no-documents-portal org.flatpak.Builder --force-clean --state-dir=.fb --ccache --repo=repo out local.phasedesk.PhaseDesk.json > build-rel.log 2>&1
r=$?
echo "BUILD $r"
if [ $r -ne 0 ]; then
  grep -nE "error:|\*\*\*" build-rel.log | head -20
  rm -f phase-desk.flatpak
  exit 1
fi

# QML check: every QML file in the app (screens and dialogs that load later included) is
# compiled by the app itself (PD_QML_SELFTEST, main.cpp); any error fails the build.
qmllog=$(mktemp)
timeout 120 flatpak build --env=QT_QPA_PLATFORM=offscreen --env=SDL_VIDEODRIVER=offscreen --env=PD_QML_SELFTEST=1 out /app/bin/phase-desk > "$qmllog" 2>&1
qr=$?
grep "QML SELFTEST" "$qmllog" | head -25
qmlwarn=$(grep -E "qrc:/|\.qml:" "$qmllog" | grep -v "QML SELFTEST" | head -10)
rm -f "$qmllog"
if [ $qr -ne 0 ] || [ -n "$qmlwarn" ]; then
  echo "QML CHECK FAILED"
  [ -n "$qmlwarn" ] && echo "$qmlwarn"
  rm -f phase-desk.flatpak
  exit 1
fi
echo "QML CHECK OK"

# Start check: run it offscreen for 12 s and look for QML problems in what it logs.
startlog=$(mktemp)
timeout 12 flatpak build --env=QT_QPA_PLATFORM=offscreen --env=SDL_VIDEODRIVER=offscreen out /app/bin/phase-desk > "$startlog" 2>&1
problems=$(grep -E "qrc:/|\.qml:" "$startlog" | grep -iE "warning|error|cannot|is not a type|referenceerror|typeerror|unable|failed|not defined|override" )
started=$(grep -c "Processing new PC\|\[mdns\]\|Qt Info" "$startlog")
rm -f "$startlog"
if [ -n "$problems" ]; then
  echo "START CHECK FAILED: QML errors"
  echo "$problems" | head -20
  rm -f phase-desk.flatpak
  exit 1
fi
if [ "$started" -eq 0 ]; then
  echo "START CHECK FAILED: the app logged nothing"
  rm -f phase-desk.flatpak
  exit 1
fi
echo "START CHECK OK"

flatpak build-bundle repo phase-desk.flatpak local.phasedesk.PhaseDesk && echo "BUNDLE OK"
