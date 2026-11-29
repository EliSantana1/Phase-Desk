#!/usr/bin/env python3
"""Write the NSIS uninstall commands for every file and folder in the install stage.

Folders are removed only when empty (deepest first), so files the host writes at run
time are never deleted unless the user asks to delete everything.

Usage: list_stage.py STAGE OUT_NSH
"""
import os
import sys


def main():
    stage, out = sys.argv[1], sys.argv[2]
    lines = []
    for root, dirs, files in os.walk(stage, topdown=False):
        rel = os.path.relpath(root, stage)
        base = "$INSTDIR" if rel == "." else "$INSTDIR\\" + rel.replace("/", "\\")
        for name in sorted(files):
            lines.append(f'  Delete "{base}\\{name}"')
        if rel != ".":
            lines.append(f'  RMDir "{base}"')
    with open(out, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
