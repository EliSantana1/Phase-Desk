#!/bin/bash
# Stages the Phase Desk Windows client: PhaseDesk.exe with the Qt runtime, plugins and QML
# modules it uses, and its prebuilt libraries, in client-stage-<arch>/ (windeployqt's layout,
# made on Linux). Usage: deploy-client.sh arm64|x64
set -e
A=${1:?arm64 or x64}
REPO=$(cd "$(dirname "$0")/../.." && pwd)
W=${PD_WIN_WORK:-$HOME/PhaseDeskWin}
S=$REPO/client
B=$W/client-msvc-$A
case $A in
  arm64) Q=$W/qt/6.12.0/msvc2022_arm64; L=$S/libs/windows/lib/arm64 ;;
  x64) Q=$W/qt/6.12.0/msvc2022_64; L=$S/libs/windows/lib/x64 ;;
  *) echo "arm64 or x64"; exit 1 ;;
esac
O=$W/client-stage-$A
rm -rf "$O"
mkdir -p "$O"

cp "$B/app/release/PhaseDesk.exe" "$O/"
cp "$B/AntiHooking/release/AntiHooking.dll" "$O/"
for d in "$L"/*.dll; do
  case "$(basename "$d")" in
    discord-rpc.dll) ;;  # no Discord presence (SDL2.dll is sdl2-compat and loads SDL3.dll)
    *) cp "$d" "$O/" ;;
  esac
done

# Plugins the app loads at run time.
mkdir -p "$O/plugins"
for p in platforms/qwindows.dll styles/qmodernwindowsstyle.dll imageformats/qsvg.dll imageformats/qico.dll \
         imageformats/qjpeg.dll imageformats/qgif.dll iconengines/qsvgicon.dll tls/qschannelbackend.dll \
         tls/qcertonlybackend.dll networkinformation/qnetworklistmanager.dll; do
  if [ -f "$Q/plugins/$p" ]; then
    mkdir -p "$O/plugins/$(dirname "$p")"
    cp "$Q/plugins/$p" "$O/plugins/$p"
  fi
done

# QML modules the app imports, as Qt's scanner finds them.
mkdir -p "$O/qml"
"$W/qt/6.12.0/gcc_64/libexec/qmlimportscanner" -rootPath "$S/app/gui" -importPath "$Q/qml" > "$O/imports.json"
python3 - "$O" "$Q/qml" <<'EOF'
import json, os, shutil, sys
out, qml = sys.argv[1], sys.argv[2]
seen = set()
for entry in json.load(open(os.path.join(out, 'imports.json'))):
    path = entry.get('path')
    if not path or not path.startswith(qml):
        continue
    rel = os.path.relpath(path, qml)
    # The app sets the Material style (main.cpp); the scanner lists every style that
    # QtQuick.Controls could pick, which a Material app never loads.
    if rel.split('/')[:3] in (['QtQuick', 'Controls', s] for s in ('FluentWinUI3', 'Fusion', 'Imagine', 'Universal', 'Windows')) \
            or rel.startswith('QtQuick/NativeStyle'):
        continue
    if rel in seen:
        continue
    seen.add(rel)
    # Each module directory on its own: its subdirectories are modules the scanner lists
    # separately, when they are used.
    dest = os.path.join(out, 'qml', rel)
    os.makedirs(dest, exist_ok=True)
    for f in os.listdir(path):
        src = os.path.join(path, f)
        if os.path.isfile(src) and not f.endswith(('.pdb', '.qmltypes')) and not f.endswith('d.dll'):
            shutil.copy2(src, dest)
os.remove(os.path.join(out, 'imports.json'))
EOF

# Qt libraries: everything PhaseDesk.exe, the plugins and the QML plugins import, followed
# through the Qt bin directory.
python3 - "$O" "$Q/bin" <<'EOF'
import os, subprocess, sys
out, qtbin = sys.argv[1], sys.argv[2]
available = {f.lower(): f for f in os.listdir(qtbin) if f.lower().endswith('.dll')}
def imports(path):
    r = subprocess.run(['llvm-readobj', '--coff-imports', path], capture_output=True, text=True)
    return [l.split(':', 1)[1].strip() for l in r.stdout.splitlines() if l.strip().startswith('Name:')]
todo = []
for root, _, files in os.walk(out):
    todo += [os.path.join(root, f) for f in files if f.lower().endswith(('.exe', '.dll'))]
copied = set()
while todo:
    for dll in imports(todo.pop()):
        key = dll.lower()
        if key in available and key not in copied:
            copied.add(key)
            dest = os.path.join(out, available[key])
            if not os.path.exists(dest):
                subprocess.run(['cp', os.path.join(qtbin, available[key]), dest], check=True)
                todo.append(dest)
print('Qt libraries:', len(copied))
EOF

cat > "$O/qt.conf" <<'EOF'
[Paths]
Prefix = .
Plugins = plugins
QmlImports = qml
EOF
echo "staged $(du -sh "$O" | cut -f1) in $O"
