#!/usr/bin/env python3
"""Copy an Amiga tool icon with a new stack size and no fixed position.

    scripts/mkinfo.py SOURCE.info DEST.info [--stack BYTES]

The DiskObject header is big-endian; do_CurrentX/Y (offsets 58 and 62) get
NO_ICON_POSITION and do_StackSize (offset 74) the given size. Everything else,
including the image chunks after the header, is copied unchanged.
"""
import argparse
import struct
import sys

p = argparse.ArgumentParser()
p.add_argument("source")
p.add_argument("dest")
p.add_argument("--stack", type=int, default=262144)
a = p.parse_args()
data = bytearray(open(a.source, "rb").read())
if len(data) < 78 or data[0:2] != b"\xe3\x10":
    sys.exit(f"{a.source}: not an icon")
if data[48] != 3:
    sys.exit(f"{a.source}: not a tool icon (type {data[48]})")
struct.pack_into(">I", data, 58, 0x80000000)
struct.pack_into(">I", data, 62, 0x80000000)
struct.pack_into(">I", data, 74, a.stack)
open(a.dest, "wb").write(data)
