#!/usr/bin/env python3
"""Make the source archives that go next to each Phase Desk release.

Phase Desk ships some parts prebuilt by other projects: FFmpeg (with x264 and x265, GPL) in the
host, the client's Windows libraries (FFmpeg and libplacebo, LGPL), the libraries built into the
Linux client's Flatpak, and the usbip-win2 installer (GPL). Their licenses ask that their source
code is offered from the same place as the downloads, so every release carries these archives.
Everything else is built from this repository, whose own source archive GitHub adds to a release.

Usage: make-source-archives.py OUT_DIR
Needs git, tar and xz, and network access to the source repositories listed below.
"""
import json
import pathlib
import re
import shutil
import subprocess
import sys

REPO = pathlib.Path(__file__).resolve().parents[2]

# Pins that live elsewhere in this repository are read from there, so they cannot drift.
def host_ffmpeg():
    """The build-deps commits that built host/third-party/ffmpeg-prebuilt."""
    text = (REPO / "host/cmake/dependencies/ffmpeg-release.cmake").read_text()
    found = re.findall(r"^#\s+(Linux x86_64|Windows AMD64|Windows ARM64)\s+(\S+)\s+\S+,?\s+commit ([0-9a-f]{40})",
                       text, re.M)
    if len(found) != 3:
        sys.exit("ffmpeg-release.cmake: expected three build-deps commits")
    names = {"Linux x86_64": "linux-x86_64", "Windows AMD64": "windows-x64", "Windows ARM64": "windows-arm64"}
    return [(f"host-ffmpeg-{names[p]}", f"https://github.com/{repo}", commit) for p, repo, commit in found]

def flatpak_modules():
    """The libraries the Linux client's Flatpak builds from source (not the app itself)."""
    manifest = json.loads((REPO / "packaging/flatpak/local.phasedesk.PhaseDesk.json").read_text())
    out = []
    for module in manifest["modules"]:
        for source in module.get("sources", []):
            if source.get("type") == "git":
                ref = source.get("commit") or f"refs/tags/{source['tag']}"
                out.append((module["name"], source["url"], ref))
    return out

def qt_version():
    """The Qt the Windows client is deployed with (packaging/windows/deploy-client.sh)."""
    found = set(re.findall(r"/qt/(\d+\.\d+\.\d+)/", (REPO / "packaging/windows/deploy-client.sh").read_text()))
    if len(found) != 1:
        sys.exit("deploy-client.sh: expected one Qt version")
    return found.pop()

# The client's Windows DLLs (client/libs/windows) are Moonlight's, built by moonlight-deps
# release v19 (see client/libs/README.md). Of those, FFmpeg and libplacebo are LGPL; the others
# (SDL, OpenSSL, Opus, dav1d, Detours, discord-rpc) are under permissive licenses and their
# source (about 800 MB unpacked, most of it OpenSSL's) is not part of the archive.
CLIENT_WINDOWS = ("client-windows-libraries", "https://github.com/cgutman/moonlight-deps", "refs/tags/v19")
ONLY_SUBMODULES = {
    "client-windows-libraries": (["FFmpeg", "libplacebo", "Vulkan-Headers"],
        "only the LGPL libraries (FFmpeg, libplacebo) and the Vulkan headers libplacebo is built "
        "with; the other submodules are under permissive licenses (CREDITS.md)"),
}
# The usbip-win2 installer in host/third-party/windows-prebuilt/usbip (USBip-0.9.8.1-x64.exe).
USBIP = ("usbip-win2", "https://github.com/vadimgrn/usbip-win2", "refs/tags/v.0.9.8.1")

# Submodules of which the build uses only some folders: only those are fetched and archived.
PARTIAL = {
    "third-party/FFmpeg/AMF": (["amf", "LICENSE.txt", "README.md"],
        "AMD AMF: only amf/ and its license; the build copies only amf/public/include "
        "(cmake/ffmpeg/amf.cmake), and the Thirdparty folder of other SDKs and binaries (about "
        "1.2 GB) is left out"),
}

def run(*args, cwd=None):
    subprocess.run(args, cwd=cwd, check=True)

def output(*args, cwd=None):
    return subprocess.run(args, cwd=cwd, check=True, capture_output=True, text=True).stdout.strip()

def checkout(dest, url, ref, notes, only=None):
    """A shallow checkout of one commit or tag, with its submodules at their pinned commits
    (all of them, or only the top-level ones named in `only`)."""
    dest.mkdir(parents=True)
    run("git", "init", "-q", ".", cwd=dest)
    run("git", "fetch", "-q", "--depth", "1", url, ref, cwd=dest)
    run("git", "checkout", "-q", "FETCH_HEAD", cwd=dest)
    run("git", "submodule", "init", "-q", cwd=dest)
    if only:
        paths = output("git", "config", "-f", ".gitmodules", "--get-regexp", r"\.path$", cwd=dest).splitlines()
        for line in paths:
            key, path = line.split(" ", 1)
            if path not in only[0]:
                run("git", "config", f"{key.removesuffix('.path')}.update", "none", cwd=dest)
        notes.append(f"  {only[1]}")
    partial = [path for path in PARTIAL if output("git", "ls-tree", "HEAD", path, cwd=dest)]
    for path in partial:
        run("git", "config", f"submodule.{path}.update", "none", cwd=dest)
    run("git", "submodule", "update", "-q", "--init", "--recursive", "--depth", "1", "--jobs", "4", cwd=dest)
    for path in partial:
        keep, why = PARTIAL[path]
        commit = output("git", "ls-tree", "HEAD", path, cwd=dest).split()[2]
        sub_url = output("git", "config", "-f", ".gitmodules", f"submodule.{path}.url", cwd=dest)
        sub = dest / path
        sub.mkdir(parents=True, exist_ok=True)
        run("git", "init", "-q", ".", cwd=sub)
        run("git", "sparse-checkout", "set", "--no-cone", *keep, cwd=sub)
        run("git", "fetch", "-q", "--depth", "1", "--filter=blob:none", sub_url, commit, cwd=sub)
        run("git", "checkout", "-q", "FETCH_HEAD", cwd=sub)
        notes.append(f"  {path} ({commit}): {why}")
    return output("git", "rev-parse", "HEAD", cwd=dest)

def archive(out, name, tree):
    target = out / f"{name}-source.tar.xz"
    with open(target, "wb") as f:
        tar = subprocess.Popen(["tar", "--exclude-vcs", "--sort=name", "-C", str(tree.parent), "-cf", "-", tree.name],
                               stdout=subprocess.PIPE)
        subprocess.run(["xz", "-T0", "-6"], stdin=tar.stdout, stdout=f, check=True)
        if tar.wait():
            sys.exit(f"tar failed for {name}")
    return target

def describe(ref):
    return ref.removeprefix("refs/tags/")

def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    out = pathlib.Path(sys.argv[1]).resolve()
    work = out / "work"
    shutil.rmtree(work, ignore_errors=True)
    out.mkdir(parents=True, exist_ok=True)
    listing = ["Source code of the prebuilt parts of this Phase Desk release.",
               "Phase Desk's own source code is this release's \"Source code\" archive.", ""]

    for name, url, ref in host_ffmpeg() + [CLIENT_WINDOWS, USBIP]:
        notes = []
        commit = checkout(work / name, url, ref, notes, ONLY_SUBMODULES.get(name))
        target = archive(out, name, work / name)
        listing.append(f"{target.name}: {url} {describe(ref)} ({commit}), with its submodules")
        listing += notes
        print("made", target.name, flush=True)

    # The Flatpak's libraries in one archive, with the manifest and the patches it applies.
    linux = work / "client-linux-libraries"
    lines = []
    for name, url, ref in flatpak_modules():
        notes = []
        commit = checkout(linux / name, url, ref, notes)
        lines.append(f"  {name}: {url} {describe(ref)} ({commit})")
        lines += notes
    shutil.copytree(REPO / "packaging/flatpak/patches", linux / "patches")
    shutil.copy(REPO / "packaging/flatpak/local.phasedesk.PhaseDesk.json", linux)
    target = archive(out, "client-linux-libraries", linux)
    listing.append(f"{target.name}: the libraries in the Linux client's Flatpak, with its manifest and patches:")
    listing += lines
    print("made", target.name, flush=True)

    qt = qt_version()
    listing += ["", f"Qt {qt}, used unmodified by the Windows client, is available from the Qt Project:",
                f"  https://download.qt.io/archive/qt/{qt.rsplit('.', 1)[0]}/{qt}/single/"]
    (out / "SOURCES.txt").write_text("\n".join(listing) + "\n")
    shutil.rmtree(work)
    print("done:", out)

if __name__ == "__main__":
    main()
