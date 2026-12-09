#!/bin/bash
# Phase Desk portable for Windows: Phase Desk and Phase Desk Host as folders that run without
# installing anything (a portable.dat beside each program). Packs one zip per processor holding
# both folders. Run after build-client.sh and build-host.sh for that processor.
#
# Usage: build-portable.sh <x64|arm64>
# Needs Microsoft's Visual C++ runtime DLLs (redistributable files) for that processor in
# $W/vcruntime-<arch>/: Phase Desk's Qt libraries use them, and a PC without the Visual C++
# runtime installed has none.
set -euo pipefail
arch=${1:?usage: build-portable.sh <x64|arm64>}
W=${W:-$HOME/PhaseDeskWin}
REPO=$(cd "$(dirname "$0")/../.." && pwd)
VERSION=$(tr -d '[:space:]' < "$REPO/client/app/version.txt")
HOST_STAGE=$W/stage-$arch
CLIENT_STAGE=$W/client-stage-$arch
VCRT=$W/vcruntime-$arch
[ -f "$HOST_STAGE/sunshine.exe" ] || { echo "no host stage for $arch"; exit 1; }
[ -f "$CLIENT_STAGE/PhaseDesk.exe" ] || { echo "no client stage for $arch"; exit 1; }
case $arch in
  x64) dlls="vcruntime140.dll vcruntime140_1.dll msvcp140.dll msvcp140_1.dll msvcp140_2.dll" ;;
  arm64) dlls="vcruntime140.dll msvcp140.dll msvcp140_1.dll msvcp140_2.dll" ;;
  *) echo "unknown processor $arch"; exit 1 ;;
esac
for d in $dlls; do [ -f "$VCRT/$d" ] || { echo "missing $VCRT/$d"; exit 1; }; done

name="Phase-Desk-Portable-$VERSION-windows-$arch"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
top="$work/$name"
host="$top/Phase Desk Host"
client="$top/Phase Desk"
mkdir -p "$host" "$client"

# ---- Phase Desk Host: the host without its service, drivers, setup scripts, display helper
# and gaming parts. The program is renamed so it is obvious which one to open.
excl=(--exclude=/drivers/ --exclude=/scripts/ --exclude=/tools/sunshinesvc.exe --exclude=/tools/sunshine_display_helper.exe)
while IFS= read -r line; do
  line=${line%%#*}; line=$(echo "$line" | xargs)
  [ -n "$line" ] && excl+=("--exclude=/$line")
done < "$REPO/host/packaging/windows/nsis/compatibility-files.txt"
rsync -a "${excl[@]}" "$HOST_STAGE/" "$host/"
mv "$host/sunshine.exe" "$host/Phase Desk Host.exe"
mkdir -p "$host/config"
printf '%s\r\n' "# Phase Desk Host settings. Change them in its web interface." > "$host/config/sunshine.conf"
# Windows Firewall lets nothing reach a new program until a rule allows it, and only an
# administrator can add one: these add and remove that one rule, when the user chooses to.
sed 's/$/\r/' "$REPO/packaging/windows/portable-allow-network.cmd" > "$host/Allow network access.cmd"
sed 's/$/\r/' "$REPO/packaging/windows/portable-remove-network.cmd" > "$host/Remove network access.cmd"
printf '%s\r\n' \
  "This file makes Phase Desk Host portable: it runs from this folder without installing" \
  "anything, shows no window, tray icon or notification, and keeps its settings, pairings" \
  "and logs in the config folder. Delete the folder to remove it." > "$host/portable.dat"

# ---- Phase Desk: the app, its runtime, and portable.dat (settings, logs and caches in its folder)
cp -a "$CLIENT_STAGE/." "$client/"
for d in $dlls; do cp "$VCRT/$d" "$client/"; done
printf '%s\r\n' \
  "This file makes Phase Desk portable: its settings, pairings, logs and caches stay in this" \
  "folder. Delete the folder to remove it." > "$client/portable.dat"

cat "$REPO/packaging/windows/portable-readme.txt" | sed 's/$/\r/' > "$top/README.txt"

rm -f "$W/installers/$name.zip"
python3 - "$work" "$name" "$W/installers/$name.zip" <<'EOF'
import os, sys, zipfile
base, name, out = sys.argv[1:4]
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for root, dirs, files in os.walk(os.path.join(base, name)):
        dirs.sort()
        rel = os.path.relpath(root, base)
        if not files and not dirs:
            z.write(root, rel + "/")
        for f in sorted(files):
            z.write(os.path.join(root, f), os.path.join(rel, f))
EOF
ls -la "$W/installers/$name.zip"
echo "host files: $(find "$host" -type f | wc -l), client files: $(find "$client" -type f | wc -l)"
