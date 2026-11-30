#!/bin/bash
# Publishes the Phase Desk Flatpak repository (repo/, signed by build.sh) on GitHub Pages:
#   https://elisantana1.github.io/Phase-Desk/repo/                    the repository
#   https://elisantana1.github.io/Phase-Desk/phase-desk.flatpakref    one-command install
# The gh-pages branch holds only the newest build (one commit, replaced each time), so the
# repository's history doesn't grow with every release. Usage: publish-pages.sh [--dry-run]
set -euo pipefail
cd "$(dirname "$0")"
here=$(pwd)
root=$(git rev-parse --show-toplevel)
remote=$(git -C "$root" remote get-url origin)
[ -f repo/summary.sig ] || { echo "repo/ is not signed: run build.sh with the signing key first"; exit 1; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

mkdir -p "$work/site"
cp -a repo "$work/site/repo"
rm -f "$work/site/repo/.lock"
touch "$work/site/.nojekyll"   # serve every file as it is
key=$(base64 -w 0 phase-desk.gpg)
cat > "$work/site/phase-desk.flatpakref" <<EOF
[Flatpak Ref]
Title=Phase Desk
Name=local.phasedesk.PhaseDesk
Branch=master
Url=https://elisantana1.github.io/Phase-Desk/repo/
SuggestRemoteName=phasedesk
Homepage=https://github.com/EliSantana1/Phase-Desk
RuntimeRepo=https://dl.flathub.org/repo/flathub.flatpakrepo
IsRuntime=false
GPGKey=$key
EOF
cat > "$work/site/phase-desk.flatpakrepo" <<EOF
[Flatpak Repo]
Title=Phase Desk
Url=https://elisantana1.github.io/Phase-Desk/repo/
Homepage=https://github.com/EliSantana1/Phase-Desk
GPGKey=$key
EOF
cat > "$work/site/index.html" <<'EOF'
<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><title>Phase Desk</title>
<meta http-equiv="refresh" content="0; url=https://github.com/EliSantana1/Phase-Desk"></head>
<body><p>Phase Desk's Flatpak updates. The project: <a href="https://github.com/EliSantana1/Phase-Desk">github.com/EliSantana1/Phase-Desk</a></p></body></html>
EOF

git -C "$work/site" init -q -b gh-pages
git -C "$work/site" add -A
git -C "$work/site" -c user.name="Phase Desk developers" -c user.email=noreply@phasedesk.invalid \
  commit -q -m "Phase Desk Flatpak repository ($(git -C "$root" log -1 --format=%h))"
echo "site: $(du -sh "$work/site" | cut -f1), $(find "$work/site" -type f | wc -l) files"
if [ "${1:-}" = "--dry-run" ]; then
  echo "dry run: not pushed"
  exit 0
fi
git -C "$work/site" -c credential.helper= -c 'credential.helper=!gh auth git-credential' \
  push -q --force "$remote" gh-pages
echo "published to gh-pages"
