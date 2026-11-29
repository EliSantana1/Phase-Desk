#!/usr/bin/env python3
"""Phase Desk Host: stage the Windows TrueHDR runtime on any build machine.

Reads the pinned release archive (kept in third-party/windows-prebuilt/truehdr), and
copies vibeshine_truehdr.dll and nvngx_truehdr.dll into the output folder. The archive
must match the pinned SHA-256, so a changed archive fails the build instead of being
shipped.

Usage: fetch_truehdr_runtime_windows.py URL SHA256 OUT_DIR
"""
import hashlib
import io
import pathlib
import sys
import urllib.request
import zipfile

REQUIRED = ("vibeshine_truehdr.dll", "nvngx_truehdr.dll")


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    url, expected, out_dir = sys.argv[1], sys.argv[2].lower(), pathlib.Path(sys.argv[3])
    if all((out_dir / name).is_file() and (out_dir / name).stat().st_size > 0 for name in REQUIRED):
        print(f"TrueHDR runtime already staged in {out_dir}")
        return

    with urllib.request.urlopen(url, timeout=120) as response:
        data = response.read()
    actual = hashlib.sha256(data).hexdigest()
    if actual != expected:
        sys.exit(f"TrueHDR runtime archive sha256 {actual} does not match the pinned {expected}")

    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        found = {}
        for info in archive.infolist():
            name = pathlib.PurePosixPath(info.filename).name
            if name in REQUIRED and not info.is_dir():
                if name in found:
                    sys.exit(f"TrueHDR runtime archive has more than one {name}")
                found[name] = info
        for name in REQUIRED:
            if name not in found or found[name].file_size <= 0:
                sys.exit(f"TrueHDR runtime archive is missing {name}")
        out_dir.mkdir(parents=True, exist_ok=True)
        for name in REQUIRED:
            (out_dir / name).write_bytes(archive.read(found[name]))
            print(f"{name}  {found[name].file_size} bytes")
    print(f"Installed pinned TrueHDR runtime to {out_dir}")


if __name__ == "__main__":
    main()
