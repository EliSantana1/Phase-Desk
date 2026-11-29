#!/usr/bin/env python3
"""Put the pinned ViGEmBus installer into the Compatibility Options part of the stage.

The host's web UI installs ViGEmBus (the virtual game controller driver) by running
scripts\\vigembus_installer.exe /quiet, the file upstream Sunshine shipped. The version
is upstream's (VIGEMBUS_PACKAGED_V in cmake/compile_definitions/windows.cmake), so the
web UI's "bundled version" stays true; the download must match the pinned SHA-256.

Usage: fetch_vigembus.py SOURCE_TREE COMPAT_STAGE CACHE_DIR
"""
import hashlib
import os
import re
import shutil
import sys
import urllib.request

VERSION = "1.21.442"
URL = "https://github.com/nefarius/ViGEmBus/releases/download/v1.21.442.0/ViGEmBus_1.21.442_x64_x86_arm64.exe"
SHA256 = "155c50f1eec07bdc28d2f61a3e3c2c6c132fee7328412de224695f89143316bc"


def main():
    tree, compat, cache = sys.argv[1:4]
    cmake = open(os.path.join(tree, "cmake/compile_definitions/windows.cmake"), encoding="utf-8").read()
    pinned = re.search(r'set\(VIGEMBUS_PACKAGED_V "([^"]+)"\)', cmake)
    if not pinned or pinned.group(1) != VERSION:
        sys.exit(f"ViGEmBus {VERSION} here, but the host reports {pinned.group(1) if pinned else 'none'}: update both")

    os.makedirs(cache, exist_ok=True)
    cached = os.path.join(cache, os.path.basename(URL))
    if not os.path.exists(cached) or hashlib.sha256(open(cached, "rb").read()).hexdigest() != SHA256:
        with urllib.request.urlopen(URL, timeout=120) as response:
            data = response.read()
        if hashlib.sha256(data).hexdigest() != SHA256:
            sys.exit("ViGEmBus installer does not match the pinned SHA-256")
        with open(cached + ".partial", "wb") as f:
            f.write(data)
        os.replace(cached + ".partial", cached)

    dest = os.path.join(compat, "scripts", "vigembus_installer.exe")
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    shutil.copy2(cached, dest)
    print(f"ViGEmBus {VERSION} added")


if __name__ == "__main__":
    main()
