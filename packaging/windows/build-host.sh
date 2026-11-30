#!/bin/bash
# Phase Desk Host for Windows: build x64 and ARM64 from this repository's host/ folder, on Linux.
# Needs the Windows build environment in PD_WIN_WORK (see BUILDING.md).
# Usage: build-host.sh [arm64|x64|both]
set -euo pipefail
REPO=$(cd "$(dirname "$0")/../.." && pwd)
W=${PD_WIN_WORK:-$HOME/PhaseDeskWin}
which_arch=${1:-both}

# 1. A clean copy of host/ (the web interface's node_modules are kept between builds).
mkdir -p "$W/tree"
rsync -a --delete --exclude /src_assets/common/assets/web/node_modules "$REPO/host/" "$W/tree/"
python3 "$REPO/packaging/windows/mkcaseinc.py" "$W/caseinc-llvm" "$W/toolchain/generic-w64-mingw32/include" "$W/sysroot/arm64/clangarm64/include" >/dev/null
python3 "$REPO/packaging/windows/mkcaseinc.py" "$W/caseinc-gcc" /usr/x86_64-w64-mingw32/include "$W/sysroot/x64u/ucrt64/include" >/dev/null

# The release version is the Linux package's (packaging/arch/PKGBUILD pkgver).
VERSION=$(sed -n 's/^pkgver=//p' "$REPO/packaging/arch/PKGBUILD")
[ -n "$VERSION" ] || { echo "no pkgver in PKGBUILD"; exit 1; }
export BUILD_VERSION="$VERSION"

# The Microsoft-signed USB/IP driver (DualSense haptics, a Compatibility Options part) is not
# staged by CMake, whose step needs Windows. build-installer.sh adds it to the x64
# Compatibility Options installer with packaging/windows/nsis/fetch_usbip.py.
USBIP=(-DSUNSHINE_BUNDLE_USBIP_TRANSPORT=OFF)

build_one() {
  local arch=$1 tc sysroot
  if [ "$arch" = arm64 ]; then tc=arm64; sysroot=arm64/clangarm64; else tc=x64gcc; sysroot=x64u/ucrt64; fi
  local B="$W/build-$arch"
  mkdir -p "$B"
  if [ ! -f "$B/CMakeCache.txt" ] || ! grep -q "CMAKE_HOME_DIRECTORY:INTERNAL=$W/tree$" "$B/CMakeCache.txt"; then
    rm -rf "$B"/CMakeCache.txt "$B"/CMakeFiles
    cmake -G Ninja -S "$W/tree" -B "$B" -DCMAKE_TOOLCHAIN_FILE="$W/toolchain-$tc.cmake" -DCMAKE_BUILD_TYPE=Release \
      -DBUILD_DOCS=OFF -DBUILD_TESTS=ON -DSUNSHINE_ENABLE_WEBRTC=OFF -DSUNSHINE_WINDOWS_DOTNET_COMPONENTS=OFF \
      -DZLIB="$W/sysroot/$sysroot/bin/zlib1.dll" -DBUILD_VERSION="$VERSION" "${USBIP[@]}" > "$B/configure.log" 2>&1 || { tail -20 "$B/configure.log"; return 1; }
  else
    # -U: the update repository comes from build_version.cmake, not from an older cache.
    cmake -USUNSHINE_REPO_OWNER -USUNSHINE_REPO_NAME -DBUILD_VERSION="$VERSION" "${USBIP[@]}" "$B" > "$B/configure.log" 2>&1 || { tail -20 "$B/configure.log"; return 1; }
  fi
  # The VERSIONINFO revision counts from the commit time, so a new commit restarts it; the
  # cache from the previous commit would otherwise be refused as "from the future".
  rm -f "$B"/generated_versioninfo/windows_versioninfo_generated.*
  # The web UI builds in the shared source tree (npm ci replaces its node_modules), so the
  # two architectures build it one after the other; the rest builds in parallel.
  ninja -C "$B" web_ui > "$B/web.log" 2>&1 || { grep -m20 -E "error|ERR|FAILED" "$B/web.log"; return 1; }
}

build_rest() {
  local arch=$1 B="$W/build-$1"
  ninja -C "$B" -j"$(nproc)" > "$B/build.log" 2>&1 || { grep -m20 -E "error|FAILED" "$B/build.log"; return 1; }
  if [ "$arch" = x64 ]; then
    # The x64 package also carries the 32-bit Vulkan HDR layer for 32-bit programs.
    local L="$W/build-x86layer" layer="$W/tree/src_assets/windows/drivers/sunshine/vulkan-layer"
    cmake -G Ninja -S "$W/tree/packaging/windows/virtual_display_driver/vulkan_layer_x86" -B "$L" \
      -DCMAKE_TOOLCHAIN_FILE="$W/toolchain-x86.cmake" -DCMAKE_BUILD_TYPE=Release \
      -DLIBVIRTUALDISPLAY_DIR="$W/tree/third-party/libvirtualdisplay" > "$L.log" 2>&1 &&
      ninja -C "$L" >> "$L.log" 2>&1 || { tail -20 "$L.log"; return 1; }
    if i686-w64-mingw32-objdump -p "$L/VkLayer_sunshine_hdr_x86.dll" | grep -iE "DLL Name: (libgcc|libstdc|libwinpthread)"; then
      echo "x86 Vulkan layer depends on a MinGW runtime DLL"; return 1
    fi
    i686-w64-mingw32-objdump -p "$L/VkLayer_sunshine_hdr_x86.dll" | grep -E " vkGetInstanceProcAddr$" >/dev/null ||
      { echo "x86 Vulkan layer lacks the undecorated loader entry point"; return 1; }
    cp "$L/VkLayer_sunshine_hdr_x86.dll" "$layer/"
  fi
  rm -rf "$W/stage-$arch"
  cmake --install "$B" --prefix "$W/stage-$arch" > "$B/install.log" 2>&1 || { grep -A3 "Error" "$B/install.log" | head; return 1; }
  strip_stage "$arch" || return 1
  echo "$arch: built and staged"
}

# Release programs carry no debug information, as upstream's release step does (Vibepollo
# ci-windows.yml, "Strip Windows binaries": strip --strip-debug --strip-unneeded, then no
# .debug/.zdebug section may remain). Unstripped, the display helper was 22 MB instead of 4 MB
# and Microsoft Defender quarantined it as Trojan:Win32/Cloxer, while upstream's stripped
# helper scanned clean (29/11/2026). Only files that have debug sections are touched, so
# signed third-party files (drivers, NVIDIA runtime) stay byte for byte as shipped.
strip_stage() {
  local arch=$1 n=0 f fmt tool
  while IFS= read -r -d '' f; do
    if [ "$arch" = arm64 ]; then tool="$W/toolchain/bin/aarch64-w64-mingw32"
    else fmt=$(x86_64-w64-mingw32-objdump -f "$f" 2>/dev/null | sed -n 's/.*file format //p')
         if [ "$fmt" = pei-i386 ]; then tool=i686-w64-mingw32; else tool=x86_64-w64-mingw32; fi
    fi
    "$tool-objdump" -h "$f" 2>/dev/null | grep -Eq ' \.(debug|zdebug)' || continue
    "$tool-strip" --strip-debug --strip-unneeded "$f" || { echo "could not strip $f"; return 1; }
    if "$tool-objdump" -h "$f" | grep -Eq ' \.(debug|zdebug)'; then echo "debug sections remain in $f"; return 1; fi
    n=$((n + 1))
  done < <(find "$W/stage-$arch" -type f \( -iname '*.exe' -o -iname '*.dll' \) -print0)
  echo "$arch: stripped debug information from $n programs"
}

case "$which_arch" in
  both) build_one arm64; build_one x64; build_rest arm64 & a=$!; build_rest x64 & b=$!; wait $a; wait $b ;;
  *) build_one "$which_arch"; build_rest "$which_arch" ;;
esac
