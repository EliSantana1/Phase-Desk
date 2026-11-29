#!/bin/bash
# Phase Desk Host: the Windows tray's black-and-white icons, made from the same symbolic icons
# the Linux tray uses. Windows does not recolour tray icons, so there are two of each: white
# for a dark taskbar and black for a light one. Run after changing the symbolic icons; the
# results are committed next to the colour tray icons.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
src="$here/../linux/icons"
out="$here/../../src_assets/common/assets/web/public/images"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

# state in the Windows tray : symbolic icon of the Linux tray
declare -A states=([tray]=tray [playing]=streaming [pausing]=paused [locked]=stopped)
declare -A colours=([white]='#FFFFFF' [black]='#1F1F1F')

for state in "${!states[@]}"; do
  for tone in "${!colours[@]}"; do
    sed "s/color:#232629;/color:${colours[$tone]};/" "$src/phase-desk-host-${states[$state]}-symbolic.svg" > "$work/icon.svg"
    pngs=()
    for size in 256 64 48 40 32 24 20 16; do
      rsvg-convert -w "$size" -h "$size" "$work/icon.svg" -o "$work/$size.png"
      pngs+=("$work/$size.png")
    done
    magick "${pngs[@]}" "$out/phase-desk-host-$tone-$state.ico"
  done
done
