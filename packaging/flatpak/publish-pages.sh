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

# The published copy leaves out the debug-symbols extension (local.phasedesk.PhaseDesk.Debug):
# about 60 MB a version against about 8 MB for the app, nothing installs it by itself, and it
# is what made the site grow with each release (170 MB with it, 13 MB without, at 0.1.6). It
# stays in the local repo/ for looking into a crash. Taking a branch out changes the summary,
# so that is written and signed again with the Phase Desk key.
pub="$work/site/repo"
KEYHOME=${PD_FLATPAK_GPG_HOME:-$HOME/PhaseDesk-build/flatpak-gpg}
KEY=$(gpg --homedir "$KEYHOME" --list-secret-keys --with-colons 2>/dev/null | awk -F: '/^fpr/ {print $10; exit}')
[ -n "$KEY" ] || { echo "no signing key at $KEYHOME: the published copy can't be signed"; exit 1; }
for r in $(ostree --repo="$pub" refs | grep -E '^runtime/.*\.Debug/' || true); do
  ostree --repo="$pub" refs --delete "$r"
done
flatpak build-update-repo "$pub" --title="Phase Desk" --gpg-sign="$KEY" --gpg-homedir="$KEYHOME" \
  --generate-static-deltas --prune --prune-depth=1 > /dev/null
# Never publish something a PC would refuse: the app and the app-store data must still be
# there and still carry our signature, and the summary must be signed.
ostree --repo="$pub" rev-parse app/local.phasedesk.PhaseDesk/x86_64/master > /dev/null ||
  { echo "the app is missing from the published copy"; exit 1; }
for ref in app/local.phasedesk.PhaseDesk/x86_64/master appstream/x86_64 appstream2/x86_64; do
  ostree --repo="$pub" rev-parse "$ref" > /dev/null 2>&1 || continue
  ostree --repo="$pub" show "$ref" 2>/dev/null | grep -q "key ID ${KEY: -16}" ||
    { echo "$ref has no Phase Desk signature in the published copy"; exit 1; }
done
[ -f "$pub/summary.sig" ] || { echo "the published copy has no signed summary"; exit 1; }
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
# The site itself, without the temporary .git folder beside it (which about doubled the figure).
echo "site: $(du -sh --exclude=.git "$work/site" | cut -f1), $(find "$work/site" -path "$work/site/.git" -prune -o -type f -print | wc -l) files"
if [ "${1:-}" = "--dry-run" ]; then
  echo "dry run: not pushed"
  exit 0
fi
git -C "$work/site" -c credential.helper= -c 'credential.helper=!gh auth git-credential' \
  push -q --force "$remote" gh-pages
echo "published to gh-pages"
