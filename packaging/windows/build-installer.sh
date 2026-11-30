#!/bin/bash
# Phase Desk for Windows: build the NSIS installers from the staged builds.
# Usage: build-installer.sh host|client arm64|x64, or build-installer.sh setup (Phase Desk
# Setup: the six installers of this version, for both processors, in one).
set -euo pipefail
REPO=$(cd "$(dirname "$0")/../.." && pwd)
W=${PD_WIN_WORK:-$HOME/PhaseDeskWin}
what=${1:?host|client|setup}; arch=${2:-}
[ "$what" = setup ] || [ "$arch" = arm64 ] || [ "$arch" = x64 ] || { echo "arch: arm64 or x64"; exit 1; }
VERSION=$(sed -n 's/^pkgver=//p' "$REPO/packaging/arch/PKGBUILD")
mkdir -p "$W/installers"
case "$what" in
  host)
    # The main installer and the separate Compatibility Options one (the gaming parts).
    stage="$W/stage-$arch"
    [ -f "$stage/sunshine.exe" ] || { echo "no staged host for $arch"; exit 1; }
    nsis="${HOST_NSIS_DIR:-$W/tree/packaging/windows/nsis}"
    split="$W/installer-stage-$arch"
    # A driver whose setup file differs from its signed catalog never installs on Windows.
    python3 "$nsis/verify_driver_catalogs.py" "$stage"
    python3 "$nsis/split_stage.py" "$stage" "$nsis/compatibility-files.txt" "$split/main" "$split/compat"
    python3 "$nsis/fetch_vigembus.py" "${HOST_SOURCE:-$W/tree}" "$split/compat" "$REPO/host/third-party/windows-prebuilt/vigembus"
    # The DualSense haptics driver (USB/IP) exists for x64 only.
    if [ "$arch" = x64 ]; then
      python3 "$nsis/fetch_usbip.py" "${HOST_SOURCE:-$W/tree}" "$split/compat" "$REPO/host/third-party/windows-prebuilt/usbip"
    fi
    common=(-V2 -INPUTCHARSET UTF8 -DARCH="$arch" -DVERSION="$VERSION" -DICON="$W/tree/phase-desk-host.ico")
    out="$W/installers/Phase-Desk-Host-$VERSION-windows-$arch-setup.exe"
    NSISDIR="$W/nsis" "$W/nsis/makensis" "${common[@]}" -DSTAGE="$split/main" -DCOMPAT_STAGE="$split/compat" -DOUTFILE="$out" "$nsis/phase-desk-host.nsi"
    compat="$W/installers/Phase-Desk-Host-Compatibility-Options-$VERSION-windows-$arch-setup.exe"
    vigem=$(sed -n 's/^set(VIGEMBUS_PACKAGED_V "\(.*\)")$/\1/p' "${HOST_SOURCE:-$W/tree}/cmake/compile_definitions/windows.cmake")
    NSISDIR="$W/nsis" "$W/nsis/makensis" "${common[@]}" -DSTAGE="$split/compat" -DVIGEMBUS_VERSION="$vigem" -DOUTFILE="$compat" "$nsis/phase-desk-host-compatibility.nsi"
    rm -rf "$split"
    ls -la "$compat"
    ;;
  client)
    stage="$W/client-stage-$arch"
    VERSION=$(tr -d '[:space:]' < $REPO/client/app/version.txt)
    [ -f "$stage/PhaseDesk.exe" ] || { echo "no deployed client for $arch"; exit 1; }
    out="$W/installers/Phase-Desk-$VERSION-windows-$arch-setup.exe"
    # The Visual C++ runtime Moonlight's setup installs (its pinned version, URL and SHA-512).
    bundle=$REPO/client/wix/MoonlightSetup/Bundle.wxs
    A=${arch^^}
    def() { sed -n "s/.*<?define $1 = \"\(.*\)\" ?>.*/\1/p" "$bundle"; }
    extra=(-DVCREDIST_VER="$(def VCREDIST_VER)" -DVCREDIST_URL="$(def VCREDIST_${A}_URL)" -DVCREDIST_SHA512="$(def VCREDIST_${A}_SHA512)")
    for v in "${extra[@]}"; do [ -n "${v#*=}" ] || { echo "missing $v in $bundle"; exit 1; }; done
    NSISDIR="$W/nsis" "$W/nsis/makensis" -V2 -INPUTCHARSET UTF8 \
      -DARCH="$arch" -DVERSION="$VERSION" -DSTAGE="$stage" \
      -DICON=$REPO/client/app/phasedesk.ico -DOUTFILE="$out" "${extra[@]}" \
      $REPO/client/installer/phase-desk.nsi
    ;;
  setup)
    # Phase Desk Setup: runs the client, host and Compatibility Options installers built above
    # for this computer's processor (packaging/windows/setup/phase-desk-setup.nsi).
    VERSION=$(tr -d '[:space:]' < $REPO/client/app/version.txt)
    host_version=$(sed -n 's/^pkgver=//p' "$REPO/packaging/arch/PKGBUILD")
    [ "$VERSION" = "$host_version" ] || { echo "client $VERSION and host $host_version differ"; exit 1; }
    I="$W/installers"
    parts=()
    for p in "CLIENT_X64=Phase-Desk-$VERSION-windows-x64-setup.exe" \
             "CLIENT_ARM64=Phase-Desk-$VERSION-windows-arm64-setup.exe" \
             "HOST_X64=Phase-Desk-Host-$VERSION-windows-x64-setup.exe" \
             "HOST_ARM64=Phase-Desk-Host-$VERSION-windows-arm64-setup.exe" \
             "COMPAT_X64=Phase-Desk-Host-Compatibility-Options-$VERSION-windows-x64-setup.exe" \
             "COMPAT_ARM64=Phase-Desk-Host-Compatibility-Options-$VERSION-windows-arm64-setup.exe"; do
      f="$I/${p#*=}"
      [ -f "$f" ] || { echo "missing $f"; exit 1; }
      parts+=("-D${p%%=*}=$f")
    done
    out="$I/Phase-Desk-Setup-$VERSION.exe"
    NSISDIR="$W/nsis" "$W/nsis/makensis" -V2 -INPUTCHARSET UTF8 \
      -DVERSION="$VERSION" -DICON=$REPO/client/app/phasedesk.ico -DOUTFILE="$out" "${parts[@]}" \
      "$REPO/packaging/windows/setup/phase-desk-setup.nsi"
    ;;
  *) echo "unknown: $what"; exit 1 ;;
esac
ls -la "$out"
