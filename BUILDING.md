# Building Phase Desk

Phase Desk is built on Linux, for Linux and for Windows. Everything the builds need from other
projects' source is in this repository, except the toolchains and the libraries listed under
"Fetched while building" in [CREDITS.md](CREDITS.md).

| Folder | What it is |
|---|---|
| `client/` | Phase Desk, the client (Qt 6, qmake) |
| `host/` | Phase Desk Host (CMake) |
| `packaging/arch/` | The host's Linux package for Arch Linux and its derivatives |
| `packaging/flatpak/` | The client's Linux package (Flatpak) |
| `packaging/windows/` | Windows builds and installers, cross-built on Linux |
| `tools/` | Checks run before a release |

## Phase Desk Host for Linux (Arch Linux package)

1. Install the packages in `makedepends` and `depends` of `packaging/arch/PKGBUILD`.
2. In `packaging/arch`, run `makepkg -f`. This builds the host, runs its test suite and writes
   `phase-desk-host-*.pkg.tar.zst` and the optional `phase-desk-host-compat-*.pkg.tar.zst`.
   - `_build_tests=OFF makepkg -f --nocheck` builds without the test suite.
   - NVIDIA encoding: with the `cuda` package installed (or `_use_cuda=true`), the build downloads
     NVIDIA's CUDA 12.9 toolkit installer, checked against its SHA-256, and uses it at build time
     only.
3. Install with `sudo pacman -U phase-desk-host-*.pkg.tar.zst`.

## Phase Desk for Linux (Flatpak)

1. Install `flatpak`, the `org.flatpak.Builder` app and the `org.kde.Sdk` / `org.kde.Platform`
   6.11 runtimes.
2. Run `packaging/flatpak/build.sh`. It builds the client and its libraries (libplacebo, FFmpeg,
   SDL), checks every QML screen, starts the app once without a window, and writes
   `packaging/flatpak/phase-desk.flatpak`.
3. Install with `flatpak install --user phase-desk.flatpak`.

## Phase Desk and Phase Desk Host for Windows (x64 and ARM64)

Both are cross-built on Linux in a build-environment folder, `PD_WIN_WORK`
(default `~/PhaseDeskWin`), that holds:

| In `PD_WIN_WORK` | What |
|---|---|
| `toolchain/` | [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) (clang 23) |
| `sysroot/x64u`, `sysroot/arm64` | MSYS2 UCRT64 and CLANGARM64 packages, installed with `pacman --config pacman-<arch>.conf`; the lists are in `packaging/windows/msys2-packages-*.txt` |
| `qt/6.12.0/gcc_64`, `qt/6.12.0/msvc2022_64`, `qt/6.12.0/msvc2022_arm64` | Qt 6.12.0 for the build machine and for Windows (`packaging/windows/qtfetch.py` downloads the Windows modules from qt.io) |
| `xwin/` | The Microsoft C runtime and Windows SDK, fetched with [xwin](https://github.com/Jake-Shadle/xwin) (you accept Microsoft's license by doing so) |
| `nsis/` | [NSIS](https://nsis.sourceforge.io/), for the installers |

The system also needs `x86_64-w64-mingw32-gcc` and `i686-w64-mingw32-gcc` (the x64 host and its
32-bit Vulkan layer), Wine (to unpack the usbip-win2 installer for the optional Compatibility
Options), `rsync`, `ninja`, CMake and Python 3.

Then:

1. `packaging/windows/setup-env-files.sh` writes the toolchain, Qt and qmake files into
   `PD_WIN_WORK` (once, and again after a change in `packaging/windows/templates`).
2. Host: `packaging/windows/build-host.sh x64` (or `arm64`, or `both`), then
   `packaging/windows/build-installer.sh host x64`.
3. Client: `packaging/windows/build-client.sh x64`, then
   `packaging/windows/build-installer.sh client x64`.

The installers are written to `PD_WIN_WORK/installers`.

## Before a release

- `tools/check_no_gaming_words.py`: no gaming wording outside the host's Compatibility Options.
- Both Linux builds above with their checks, and the Windows installers for x64 and ARM64.
- `packaging/release/make-source-archives.py OUT_DIR`: the source code of the prebuilt parts
  (CREDITS.md). Upload its archives and `SOURCES.txt` with the release.
