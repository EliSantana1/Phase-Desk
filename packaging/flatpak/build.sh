#!/bin/bash
# Release build of the Phase Desk client for Linux, from this repository's client/ folder:
# builds out/, exports to repo/, writes phase-desk.flatpak (all in this folder; needs
# flatpak, the org.flatpak.Builder app and the org.kde.Sdk 6.11 runtime).
# The build is then started once in the background (no window) and its log checked for QML
# errors; with any, phase-desk.flatpak is removed so a broken build can't be installed.
# With the Phase Desk signing key (PD_FLATPAK_GPG_HOME, default ~/PhaseDesk-build/flatpak-gpg)
# repo/ is signed and the bundle points at the update repository (publish-pages.sh puts repo/
# there): a Phase Desk installed from it updates itself (Update Now, or any Flatpak update).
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

REPO_URL=https://elisantana1.github.io/Phase-Desk/repo/
RUNTIME_REPO=https://dl.flathub.org/repo/flathub.flatpakrepo
KEYHOME=${PD_FLATPAK_GPG_HOME:-$HOME/PhaseDesk-build/flatpak-gpg}
if [ -d "$KEYHOME" ]; then
  KEY=$(gpg --homedir "$KEYHOME" --list-secret-keys --with-colons | awk -F: '/^fpr/ {print $10; exit}')
  # The app-store data (appstream branches) is written by the builder unsigned; a PC whose
  # remote verifies signatures refuses it ("GPG verification enabled, but no signatures
  # found"). Sign each branch's newest commit that our key hasn't signed yet.
  sign_appstream() {
    for ref in appstream/x86_64 appstream2/x86_64; do
      ostree --repo=repo rev-parse "$ref" > /dev/null 2>&1 || continue
      # "key ID <last 16 hex digits>": already signed by our key (no second signature).
      if ! ostree --repo=repo show "$ref" 2>/dev/null | grep -q "key ID ${KEY: -16}"; then
        ostree --repo=repo gpg-sign "$ref" "$KEY" --gpg-homedir="$KEYHOME" || return 1
      fi
    done
  }
  # A static delta carries its commit's signatures as they were when the delta was made, and
  # Flatpak pulls the app-store data through the delta. Remake the app-store deltas after
  # signing so they carry the signatures (otherwise PCs still see "no signatures found").
  refresh_appstream_deltas() {
    for ref in appstream/x86_64 appstream2/x86_64; do
      local c
      c=$(ostree --repo=repo rev-parse "$ref" 2>/dev/null) || continue
      for d in $(ostree --repo=repo static-delta list 2>/dev/null | grep -E "(^|-)${c}\$"); do
        ostree --repo=repo static-delta delete "$d" || return 1
      done
    done
    flatpak build-update-repo repo --title="Phase Desk" --gpg-sign="$KEY" --gpg-homedir="$KEYHOME" \
      --generate-static-deltas > /dev/null
  }
  flatpak build-sign repo local.phasedesk.PhaseDesk --gpg-sign="$KEY" --gpg-homedir="$KEYHOME" &&
    sign_appstream &&
    flatpak build-update-repo repo --title="Phase Desk" --gpg-sign="$KEY" --gpg-homedir="$KEYHOME" \
      --generate-static-deltas --prune --prune-depth=1 > /dev/null &&
    flatpak build-bundle repo phase-desk.flatpak local.phasedesk.PhaseDesk \
      --repo-url="$REPO_URL" --runtime-repo="$RUNTIME_REPO" --gpg-keys=phase-desk.gpg &&
    sign_appstream &&
    refresh_appstream_deltas &&
    sign_appstream &&
    echo "BUNDLE OK (signed; updates from $REPO_URL)"
else
  flatpak build-bundle repo phase-desk.flatpak local.phasedesk.PhaseDesk --runtime-repo="$RUNTIME_REPO" &&
    echo "BUNDLE OK (unsigned, no updates: no signing key at $KEYHOME)"
fi
