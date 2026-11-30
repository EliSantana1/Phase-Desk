<p align="center">
  <img src="client/app/res/local.phasedesk.PhaseDesk.svg" width="96" alt="Phase Desk">
</p>

<h1 align="center">Phase Desk</h1>

<p align="center">Fast remote desktop for Windows and Linux</p>

<p align="center">
  <a href="../../releases/latest"><img src="https://img.shields.io/badge/download-latest%20release-0b5d56" alt="Download"></a>
  <img src="https://img.shields.io/badge/license-GPL--3.0-3f3f46" alt="License: GPL-3.0">
  <img src="https://img.shields.io/badge/Windows-x64%20%7C%20ARM64-3f3f46" alt="Windows x64 and ARM64">
  <img src="https://img.shields.io/badge/Linux-client%20%7C%20host-3f3f46" alt="Linux">
</p>

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/computers-dark.png">
    <img src="docs/screenshots/computers-light.png" width="900" alt="The Computers screen">
  </picture>
</p>

Phase Desk is two apps: **Phase Desk**, the client you connect from, and **Phase Desk Host**, which
runs on the PC you connect to. Both work on Windows and Linux, and they are compatible with the
wider Moonlight family: the client connects to Sunshine-family hosts, and the host accepts
Moonlight-compatible clients.

## Features

### Connecting

- **Open Desktop** streams the host's own screen.
- **Virtual Display** creates a screen on the host at your screen's resolution, refresh rate and
  scaling, and removes it when you leave.
- **Remote Monitor** adds your screen as an extra monitor beside the host's own. Open it alone or
  together with the desktop, each in its own window.
- **Sign-in screen access** reaches a PC right after it starts, before anyone signs in (Windows
  hosts, and Linux hosts with KDE Plasma and an NVIDIA GPU).
- **Several sessions at once**, each in its own window that you can move to any virtual desktop.

### Performance

- **The best codec for each PC.** On the first connection Phase Desk tests what each host streams
  best (AV1, HEVC or H.264) and keeps that choice for it. Test again any time, or pick one yourself.
- **PyroWave**, a wavelet codec for very low latency on wired networks (Windows x64 and Linux).
- **Hardware encoding** on NVIDIA, AMD and Intel GPUs, with a software encoder as the fallback, so
  a session never fails for lack of an encoder.

### Networking

- **Pick the network per PC**: Local Network, ZeroTier or Tailscale. VPN apps are never mistaken
  for your local network.
- **Wake on LAN** is always sent on the local network, whichever address you used last.
- **Test Network** and a **Connection Log** for each PC.

### During a Session

- **Session menu**: change settings while connected, from Ctrl+Alt+Shift+O or an on-screen button
  you can place, size and fade. Changes become your saved settings.
- **Shared clipboard**: copied text moves between your device and the host.
- **Statistics overlay** with frame rate, latency and decode time.
- **Session Idle Timeout** per PC, so a forgotten session doesn't keep a host awake.

### Host

- A **web console** for each host, with per-client permissions.
- **Compatibility Options** for game-streaming extras, off and out of sight until you turn them on.

### Privacy

- No accounts, no cloud relay and no telemetry. Everything stays between your devices.

## Screenshots

<table>
  <tr>
    <td width="50%"><img src="docs/screenshots/settings-Display-light.png" alt="Display settings, light"></td>
    <td width="50%"><img src="docs/screenshots/settings-Display-dark.png" alt="Display settings, dark"></td>
  </tr>
  <tr>
    <td><img src="docs/screenshots/menu-light.png" alt="A computer's menu, light"></td>
    <td><img src="docs/screenshots/menu-dark.png" alt="A computer's menu, dark"></td>
  </tr>
  <tr>
    <td><img src="docs/screenshots/settings-Video-light.png" alt="Video settings, light"></td>
    <td><img src="docs/screenshots/settings-Session-dark.png" alt="Session settings, dark"></td>
  </tr>
</table>

During a session, the session menu, the statistics overlay and the session button sit over the picture:

<p align="center">
  <img src="docs/screenshots/session-menu.png" width="600" alt="The session menu">
</p>

<table>
  <tr>
    <td width="50%"><img src="docs/screenshots/session-statistics.png" alt="The statistics overlay"></td>
    <td width="50%"><img src="docs/screenshots/session-button.png" alt="The session button"></td>
  </tr>
</table>

Pick an accent color in **Settings → Appearance**:

<table>
  <tr>
    <td width="33%"><img src="docs/screenshots/computers-light-blue.png" alt="Blue accent"></td>
    <td width="33%"><img src="docs/screenshots/computers-dark-purple.png" alt="Purple accent, dark"></td>
    <td width="33%"><img src="docs/screenshots/computers-light-orange.png" alt="Orange accent"></td>
  </tr>
  <tr>
    <td><img src="docs/screenshots/computers-dark-green.png" alt="Green accent, dark"></td>
    <td><img src="docs/screenshots/computers-light-rose.png" alt="Rose accent"></td>
    <td><img src="docs/screenshots/computers-dark-blue.png" alt="Blue accent, dark"></td>
  </tr>
</table>

## Download

From the [latest release](../../releases/latest):

- **Windows** (Intel/AMD and ARM): `Phase-Desk-Setup-<version>.exe` installs Phase Desk, Phase
  Desk Host, or both.
- **Linux, Phase Desk** (any distribution with Flatpak): `Phase-Desk-x86_64.flatpak`, or the
  command below.
- **Linux, Phase Desk Host** (Arch Linux): `Phase-Desk-Host-x86_64.pkg.tar.zst`, or the command
  below.

Phase Desk is the app you connect from. Phase Desk Host goes on the computer you want to reach.

## Installing

**Windows**

1. Download `Phase-Desk-Setup-<version>.exe` from the [latest release](../../releases/latest).
2. Double-click it and choose Phase Desk, Phase Desk Host, or both. Windows asks for permission:
   click **Yes**.

The installer isn't code-signed yet, so Windows may show a SmartScreen warning the first time:
click **More info**, then **Run anyway**.

**Linux, Phase Desk.** Copy this into a terminal:

```
flatpak install --user -y https://elisantana1.github.io/Phase-Desk/phase-desk.flatpakref
```

**Linux, Phase Desk Host** (Arch Linux). Copy this into a terminal; it asks for your password:

```
curl -L -o /tmp/Phase-Desk-Host.pkg.tar.zst https://github.com/EliSantana1/Phase-Desk/releases/latest/download/Phase-Desk-Host-x86_64.pkg.tar.zst && sudo pacman -U /tmp/Phase-Desk-Host.pkg.tar.zst
```

## Getting Started

1. **On the computer you want to reach**, open Phase Desk Host (on Windows from the Start menu, on
   Linux at `https://localhost:47990` in a browser) and create its login.
2. **On the computer you connect from**, open Phase Desk. The host shows up under **Computers**:
   select it.
3. Type the PIN that Phase Desk shows into Phase Desk Host's page.

## Updates

Phase Desk tells you when there's a new version: click **Update Now** and it updates itself.
Phase Desk Host updates itself too, from its tray icon, its web page, or from Phase Desk (on that
computer's card). Updates can be turned off in each app's settings.

## Requirements

- **Compatibility:** Phase Desk works with any Sunshine host, and Phase Desk Host works with any
  Moonlight client. All features need both the Phase Desk client and Phase Desk Host.
- **Phase Desk:** Windows 10 or 11 (x64 or ARM64), or Linux with Flatpak.
- **Phase Desk Host on Windows:** Windows 10 or 11. Virtual Display and Remote Monitor need an x64
  PC.
- **Phase Desk Host on Linux:** Arch Linux or an Arch-based distribution, KDE Plasma 6 on Wayland,
  and Linux 6.16 or newer for virtual displays.
- A GPU with a hardware video encoder on the host gives the best results.

## Credits

Phase Desk is built on the work of these projects, and would not exist without them:

- [Moonlight](https://github.com/moonlight-stream/moonlight-qt): the streaming client Phase Desk is built on.
- [StreamLight](https://github.com/FoggyBytes/StreamLight) by FoggyBytes: the Moonlight fork Phase Desk started from.
- [Nonary's Moonlight fork](https://github.com/Nonary/moonlight-qt): frame pacing and the PyroWave codec in the client.
- [Sunshine](https://github.com/LizardByte/Sunshine) by LizardByte: the streaming host Phase Desk Host is built on.
- [Apollo](https://github.com/ClassicOldSong/Apollo) by ClassicOldSong: virtual displays and per-client permissions.
- [Vibepollo](https://github.com/Nonary/Vibepollo) by Nonary: the Apollo fork Phase Desk Host started from.

Every library, its authors and its license are listed in [CREDITS.md](CREDITS.md).

## Building

See [BUILDING.md](BUILDING.md).

## License

Phase Desk is free software under the [GNU General Public License v3.0](LICENSE), the license of
the projects it is built on.
