#!/usr/bin/env python3
"""Put the Microsoft-signed USB/IP driver into the Compatibility Options part of the stage.

DualSense haptics over USB needs the usbip-win2 driver. Upstream stages it on Windows
with scripts\\download_usbip_transport.ps1; this does the same staging on Linux, so the
installers can be built here. The pins are read from upstream's own files, which stay
the one place to update them:
  packaging/windows/usbip_transport/package.ps1  the driver release, its SHA-256, its files
  scripts/download_usbip_transport.ps1           the Inno Setup unpacker and its SHA-256

The driver files are copied out of the vendor's installer unchanged; that installer is
never run. The unpacker is a Windows program, so it runs under Wine, in a throwaway
prefix and with no display. Checked here: both downloads against their pinned SHA-256,
and the controller driver's files against the hashes pinned in package.ps1. The
Microsoft signature on the catalogs is checked on the user's computer, by install.ps1,
before anything is installed.

x64 only: the pinned release has no ARM64 driver.

Usage: fetch_usbip.py SOURCE_TREE COMPAT_STAGE CACHE_DIR
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.request
import zipfile

PACKAGE = "packaging/windows/usbip_transport"
SHIPPED_WITH_DRIVER = ("install.ps1", "package.ps1", "LICENSE.txt")


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def pinned(text, name):
    found = re.search(r"^\$" + name + r"\s*=\s*'([^']+)'", text, re.M)
    if not found:
        sys.exit(f"package.ps1 no longer sets ${name}")
    return found.group(1)


def download(url, cache, expected):
    path = os.path.join(cache, os.path.basename(url))
    if os.path.exists(path) and sha256(path) == expected:
        return path
    with urllib.request.urlopen(url, timeout=300) as response, open(path + ".partial", "wb") as f:
        shutil.copyfileobj(response, f)
    if sha256(path + ".partial") != expected:
        os.remove(path + ".partial")
        sys.exit(f"{os.path.basename(url)} does not match the pinned SHA-256")
    os.replace(path + ".partial", path)
    return path


def windows_path(path):
    # Wine shows the whole file system as drive Z:. A path starting with "/" would
    # be read as an option by the unpacker.
    return "Z:" + os.path.abspath(path).replace("/", "\\")


def unpack(unpacker_zip, installer, files, work):
    with zipfile.ZipFile(unpacker_zip) as archive:
        archive.extract("innounp.exe", work)
    out = os.path.join(work, "out")
    env = {k: v for k, v in os.environ.items() if k not in ("DISPLAY", "WAYLAND_DISPLAY")}
    env.update(WINEPREFIX=os.path.join(work, "prefix"), WINEDEBUG="-all", WINEDLLOVERRIDES="mscoree,mshtml=")
    try:
        result = subprocess.run(
            ["wine", os.path.join(work, "innounp.exe"), "-x", "-q", "-y", "-d" + windows_path(out),
             windows_path(installer)] + ["{tmp}\\" + name for name in files],
            env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=600)
    except FileNotFoundError:
        sys.exit("Wine is needed to unpack the USB/IP driver installer")
    finally:
        subprocess.run(["wineserver", "-k"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    source = os.path.join(out, "{tmp}")
    if result.returncode != 0 or not all(os.path.isfile(os.path.join(source, name)) for name in files):
        sys.exit("Unpacking the USB/IP driver installer failed:\n" + result.stdout[-2000:])
    return source


def main():
    tree, compat, cache = sys.argv[1:4]
    package = open(os.path.join(tree, PACKAGE, "package.ps1"), encoding="utf-8").read()
    installer_hash = pinned(package, "UsbIpInstallerHash")
    files = re.findall(r"'([^']+)'", re.search(r"^\$UsbIpFiles\s*=\s*@\((.*?)\)", package, re.M | re.S).group(1))
    controller_hashes = dict(re.findall(
        r"'([^']+)'\s*=\s*'([0-9a-f]{64})'", re.search(r"^\$UsbIpUdeHashes\s*=\s*@\{(.*?)\}", package, re.M | re.S).group(1)))
    stager = open(os.path.join(tree, "scripts/download_usbip_transport.ps1"), encoding="utf-8").read()
    unpacker = re.search(r"Get-VerifiedFile '(https://[^']+/innounp[^']*\.zip)' \$extractorZip '([0-9a-f]{64})'", stager)
    if len(files) != 6 or len(controller_hashes) != 3 or not unpacker:
        sys.exit("The USB/IP pins in package.ps1 or download_usbip_transport.ps1 changed shape: update fetch_usbip.py")

    os.makedirs(cache, exist_ok=True)
    installer = download(pinned(package, "UsbIpInstallerUrl"), cache, installer_hash)
    unpacker_zip = download(unpacker.group(1), cache, unpacker.group(2))

    with tempfile.TemporaryDirectory(dir=cache, prefix="unpack-") as work:
        source = unpack(unpacker_zip, installer, files, work)
        hashes = {name: sha256(os.path.join(source, name)) for name in files}
        for name, expected in controller_hashes.items():
            if hashes.get(name) != expected:
                sys.exit(f"{name} does not match the hash pinned in package.ps1")
        dest = os.path.join(compat, "drivers", "usbip-win2")
        os.makedirs(dest, exist_ok=True)
        for name in files:
            shutil.copy2(os.path.join(source, name), os.path.join(dest, name))

    # The record install.ps1 checks the files against, as upstream's staging writes it.
    lock = {"version": pinned(package, "UsbIpVersion"), "tag": pinned(package, "UsbIpReleaseTag"),
            "architecture": "x64", "installer_sha256": installer_hash, "files": hashes}
    with open(os.path.join(dest, "release-lock.json"), "w", encoding="utf-8", newline="\r\n") as f:
        json.dump(lock, f, indent=2)
        f.write("\n")
    for name in SHIPPED_WITH_DRIVER:
        shutil.copy2(os.path.join(tree, PACKAGE, name), os.path.join(dest, name))
    print(f"USB/IP driver {lock['version']} added")


if __name__ == "__main__":
    main()
