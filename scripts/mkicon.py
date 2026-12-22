#!/usr/bin/env python3
"""Make a tool icon from two PNGs.

    scripts/mkicon.py NORMAL.png SELECTED.png DEST.info [--stack BYTES]

An AROS PNG icon is a PNG with an icOn chunk (tag and value pairs, big-endian)
after IHDR, followed by a second PNG for the selected state. No position is
stored, so Workbench places the icon.
"""
import argparse
import struct
import sys
import zlib

TYPE, STACK, FRAMELESS = 0x8000100F, 0x80001009, 0x80001010
WBTOOL = 3


def load(path):
    data = open(path, "rb").read()
    if data[:8] != b"\x89PNG\r\n\x1a\n" or data[12:16] != b"IHDR":
        sys.exit(f"{path}: not a PNG")
    if data[-8:-4] != b"IEND":
        sys.exit(f"{path}: data after the end of the picture")
    return data


p = argparse.ArgumentParser()
p.add_argument("normal")
p.add_argument("selected")
p.add_argument("dest")
p.add_argument("--stack", type=int, default=262144)
a = p.parse_args()
normal, selected = load(a.normal), load(a.selected)
if normal[16:24] != selected[16:24]:
    sys.exit("the two pictures differ in size")
tags = ((TYPE, WBTOOL), (STACK, a.stack), (FRAMELESS, 1))
body = b"".join(struct.pack(">II", t, v) for t, v in tags)
chunk = struct.pack(">I", len(body)) + b"icOn" + body + struct.pack(">I", zlib.crc32(b"icOn" + body))
with open(a.dest, "wb") as f:
    for png in (normal, selected):
        f.write(png[:33] + chunk + png[33:])
