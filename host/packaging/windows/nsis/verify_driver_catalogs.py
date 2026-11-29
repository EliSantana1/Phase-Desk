#!/usr/bin/env python3
"""Refuse to package a driver whose setup file Windows would reject.

A driver ships with a signed catalog (.cat) that lists the hash of each of its files.
Windows refuses the whole driver when one file differs from the catalog. The setup
file (.inf) is plain text, so a checkout that changes its line endings changes its
hash: that is how a build made on Linux once shipped a driver that never installed.

For every catalog under STAGE/drivers, each .inf beside it must be listed in the
catalog (by SHA-1 or SHA-256 of the file as it will be installed).

Usage: verify_driver_catalogs.py STAGE
"""
import glob
import hashlib
import os
import sys


def listed(catalog, path):
    data = open(path, "rb").read()
    return any(hashlib.new(name, data).digest() in catalog for name in ("sha1", "sha256"))


def main():
    stage = sys.argv[1]
    checked, rejected = 0, []
    for cat in sorted(glob.glob(os.path.join(stage, "drivers", "**", "*.cat"), recursive=True)):
        catalog = open(cat, "rb").read()
        for inf in sorted(glob.glob(os.path.join(os.path.dirname(cat), "*.inf"))):
            checked += 1
            if not listed(catalog, inf):
                rejected.append(os.path.relpath(inf, stage))
    if rejected:
        sys.exit("Driver setup files that do not match their signed catalog (Windows would refuse "
                 "these drivers): " + ", ".join(rejected) +
                 ". Check the files' line endings against .gitattributes.")
    print(f"driver setup files match their catalogs: {checked} checked")


if __name__ == "__main__":
    main()
