# Credits

Phase Desk stands on years of work by other open-source projects. The client and the host are
forks, and almost everything that makes streaming fast and reliable was written by the people
below. Phase Desk is distributed under the same license they chose, the
[GNU General Public License v3.0](LICENSE), and every bundled component keeps its own license and
copyright notices.

## The projects Phase Desk is built on

### Phase Desk (client)

| Project | By | What it gave Phase Desk | License |
|---|---|---|---|
| [Moonlight (moonlight-qt)](https://github.com/moonlight-stream/moonlight-qt) | The Moonlight project | The streaming client itself: video decoding and rendering, input, audio, pairing and the GameStream protocol | GPL-3.0 |
| [Nonary's Moonlight fork](https://github.com/Nonary/moonlight-qt) | Nonary | VRR frame pacing and the PyroWave codec in the client | GPL-3.0 |
| [StreamLight](https://github.com/FoggyBytes/StreamLight) | FoggyBytes | The Moonlight fork Phase Desk started from, and much of its interface groundwork | GPL-3.0 |

### Phase Desk Host

| Project | By | What it gave Phase Desk Host | License |
|---|---|---|---|
| [Sunshine](https://github.com/LizardByte/Sunshine) | LizardByte | The streaming host itself: capture, encoding, the GameStream-compatible server and the web interface | GPL-3.0 |
| [Apollo](https://github.com/ClassicOldSong/Apollo) | ClassicOldSong | Virtual displays and per-client permissions on top of Sunshine | GPL-3.0 |
| [Vibepollo](https://github.com/Nonary/Vibepollo) | Nonary (Chase Payne) | The Apollo fork Phase Desk Host started from: Linux virtual displays, KMS capture, PyroWave, TrueHDR and much more | GPL-3.0 |

## Libraries included in this repository

### Client (`client/`)

| Library | License |
|---|---|
| [moonlight-common-c](https://github.com/moonlight-stream/moonlight-common-c), with [ENet](http://enet.bespin.org/) inside it | GPL-3.0 (ENet: MIT) |
| [qmdnsengine](https://github.com/nitroshare/qmdnsengine) (Nathan Osman) | MIT |
| [h264bitstream](https://github.com/aizvorski/h264bitstream) | LGPL-2.1 |
| [PyroWave](https://github.com/Themaister/pyrowave) (Hans-Kristian Arntzen) | MIT |
| [SAxense](https://github.com/egormanga/SAxense) (Egor Vorontsov), via Nonary's Moonlight fork | MPL-2.0 |
| AntiHooking (from Moonlight), which uses [Microsoft Detours](https://github.com/microsoft/Detours) | GPL-3.0 (Detours: MIT) |
| Prebuilt Windows libraries in `client/libs/windows`, as they came with StreamLight's source: [FFmpeg](https://ffmpeg.org/), [SDL](https://www.libsdl.org/), [OpenSSL](https://www.openssl.org/), [Opus](https://opus-codec.org/), [dav1d](https://code.videolan.org/videolan/dav1d), [libplacebo](https://code.videolan.org/videolan/libplacebo), Detours, discord-rpc | FFmpeg and libplacebo: LGPL-2.1+; SDL: zlib; OpenSSL: Apache-2.0; Opus: BSD-3-Clause; dav1d: BSD-2-Clause; Detours and discord-rpc: MIT |

### Host (`host/third-party/`)

| Library | License |
|---|---|
| [moonlight-common-c](https://github.com/moonlight-stream/moonlight-common-c), with ENet, [nanors](https://github.com/sleepybishop/nanors) and [SIMDe](https://github.com/simd-everywhere/simde) inside it | GPL-3.0 (ENet, nanors, SIMDe: MIT) |
| [libdisplaydevice](https://github.com/LizardByte/libdisplaydevice) (LizardByte) | AGPL-3.0 |
| [libvirtualdisplay](https://github.com/Nonary/libvirtualdisplay) and [libvirtualgamepad](https://github.com/Nonary/libvirtualgamepad) (Chase Payne), including the signed Windows virtual display driver in `src_assets/windows/drivers` | MIT |
| [inputtino](https://github.com/games-on-whales/inputtino) (Games on Whales) | MIT |
| [Simple-Web-Server](https://gitlab.com/eidheim/Simple-Web-Server) (Ole Christian Eidheim) | MIT |
| [tray](https://github.com/LizardByte/tray) (Serge Zaitsev, LizardByte) | MIT |
| [ViGEmClient](https://github.com/nefarius/ViGEmClient) (Benjamin Höglinger-Stelzer) | MIT |
| [PyroWave](https://github.com/Themaister/pyrowave) (Hans-Kristian Arntzen) | MIT |
| [glad](https://github.com/Dav1dde/glad) | MIT |
| [TPCircularBuffer](https://github.com/michaeltyson/TPCircularBuffer) (A Tasty Pixel) | zlib-style |
| [nv-codec-headers](https://github.com/FFmpeg/nv-codec-headers), NvFBC and [NVAPI](https://github.com/NVIDIA/nvapi) headers (NVIDIA) | MIT-style NVIDIA licenses |
| [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) (The Khronos Group) | Apache-2.0 / MIT |
| [wayland-protocols](https://gitlab.freedesktop.org/wayland/wayland-protocols) and [wlr-protocols](https://gitlab.freedesktop.org/wlroots/wlr-protocols) | MIT |
| [plasma-wayland-protocols](https://invent.kde.org/libraries/plasma-wayland-protocols) (KDE) | LGPL-2.1 |
| SudoVDA interface headers (SudoMaker), carried over from Apollo | no separate notice in the files |
| [googletest](https://github.com/google/googletest) (tests only) | BSD-3-Clause |
| [doxyconfig](https://github.com/LizardByte/doxyconfig) (documentation tooling) | MIT |
| [flatpak-builder-tools](https://github.com/flatpak/flatpak-builder-tools) and [Flathub shared-modules](https://github.com/flathub/shared-modules) (packaging) | MIT and per module |

### Prebuilt components included in this repository

| Component | Where | License |
|---|---|---|
| FFmpeg static libraries for Linux x86_64 and Windows x64 / ARM64, built by the [build-deps](https://github.com/LizardByte/build-deps) project ([Nonary's variant](https://github.com/Nonary/build-deps) on x86_64) with [x264](https://www.videolan.org/developers/x264.html), [x265](https://www.x265.org/), [SVT-AV1](https://gitlab.com/AOMediaCodec/SVT-AV1), [AMD AMF](https://github.com/GPUOpen-LibrariesAndSDKs/AMF) headers and NVIDIA codec headers. Exact versions: `host/cmake/dependencies/ffmpeg-release.cmake` | `host/third-party/ffmpeg-prebuilt` | GPL-2.0-or-later (with x264 and x265) |
| TrueHDR runtime: `vibeshine_truehdr.dll` (Nonary) and NVIDIA's `nvngx_truehdr.dll` from the NVIDIA RTX Video SDK | `host/third-party/windows-prebuilt/truehdr` | NVIDIA SDK license terms for `nvngx_truehdr.dll` |
| [ViGEmBus](https://github.com/nefarius/ViGEmBus) installer (Nefarius), for the optional Compatibility Options | `host/third-party/windows-prebuilt/vigembus` | BSD-3-Clause |
| [usbip-win2](https://github.com/vadimgrn/usbip-win2) installer, for the optional Compatibility Options | `host/third-party/windows-prebuilt/usbip` | GPL-3.0 |

### Source code of the prebuilt parts

Each release carries the source code of the parts above that were built by other projects, next
to its downloads: the FFmpeg builds in the host, the client's Windows libraries, the libraries in
the Linux client's Flatpak, and usbip-win2. `SOURCES.txt` in the release says which archive holds
what, at which version. `packaging/release/make-source-archives.py` makes them. Qt is used
unmodified, and its source code is available from the [Qt Project](https://download.qt.io/archive/qt/).

## Fetched while building

These come from their own projects when Phase Desk is built and are not stored here:
[Qt 6](https://www.qt.io/) (LGPL-3.0), [KDE Frameworks and the KDE Flatpak runtime](https://kde.org/),
[Boost](https://www.boost.org/) (BSL-1.0), [nlohmann/json](https://github.com/nlohmann/json) (MIT),
[minhook-detours](https://github.com/m417z/minhook-detours), [Vue](https://vuejs.org/),
[Vue Router](https://router.vuejs.org/), [Vue I18n](https://vue-i18n.intlify.dev/) and
[Pinia](https://pinia.vuejs.org/) for the host's web interface (MIT), the
[NVIDIA CUDA Toolkit](https://developer.nvidia.com/cuda-toolkit), the Microsoft C/C++ runtime and
Windows SDK, and [NSIS](https://nsis.sourceforge.io/) for the Windows installers.

## Trademarks

Steam and the Steam logo are trademarks and/or registered trademarks of Valve Corporation in the
U.S. and/or other countries. NVIDIA, NVIDIA RTX, GeForce RTX and related marks are trademarks
and/or registered trademarks of NVIDIA Corporation in the United States and other countries. All
other trademarks belong to their owners. Phase Desk is not affiliated with or endorsed by any of
the projects or companies named here.
