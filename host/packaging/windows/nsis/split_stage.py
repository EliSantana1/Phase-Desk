#!/usr/bin/env python3
"""Split a Phase Desk Host install stage into the main and the Compatibility Options parts.

Usage: split_stage.py STAGE LIST OUT_MAIN OUT_COMPAT

Copies every file of STAGE into OUT_MAIN, except the paths LIST names, which go to
OUT_COMPAT.
"""
import os
import shutil
import sys


def read_list(path):
    entries = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if line and not line.startswith("#"):
                entries.append(line)
    return entries


def main():
    stage, list_path, out_main, out_compat = sys.argv[1:5]
    entries = read_list(list_path)
    for out in (out_main, out_compat):
        if os.path.exists(out):
            shutil.rmtree(out)
        os.makedirs(out)

    def is_compat(rel):
        for entry in entries:
            if entry.endswith("/") and (rel + "/").startswith(entry):
                return True
            if rel == entry:
                return True
        return False

    counts = {out_main: 0, out_compat: 0}
    for root, _, files in os.walk(stage):
        for name in files:
            rel = os.path.relpath(os.path.join(root, name), stage).replace(os.sep, "/")
            out = out_compat if is_compat(rel) else out_main
            dest = os.path.join(out, rel)
            os.makedirs(os.path.dirname(dest), exist_ok=True)
            shutil.copy2(os.path.join(root, name), dest)
            counts[out] += 1
    print(f"main: {counts[out_main]} files, compatibility options: {counts[out_compat]} files")


if __name__ == "__main__":
    main()
