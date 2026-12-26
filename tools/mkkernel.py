#!/usr/bin/env python3
"""Concatenate a low-memory kernel and its high-memory PAPP archive."""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from kernel_layout import SECTOR, archive_offset

if len(sys.argv) != 4:
    sys.exit("usage: mkkernel.py <kernel-core.bin> <apps.papp> <kernel.bin>")
core = open(sys.argv[1], "rb").read()
archive = open(sys.argv[2], "rb").read()
if not core:
    sys.exit("mkkernel: empty kernel")
if len(core) > 0x80000 - 0x10000:
    sys.exit(f"mkkernel: low kernel is {len(core)} bytes; ceiling is {0x80000 - 0x10000}")
if not archive:
    sys.exit("mkkernel: empty application archive")
total, count, version = struct.unpack_from("<III", archive, 4)
if archive[:4] != b"PAPP" or total != len(archive) or version != 3:
    sys.exit("mkkernel: invalid PAPP-v3 archive")
aligned = (len(core) + SECTOR - 1) // SECTOR * SECTOR
out = core + b"\0" * (aligned - len(core)) + archive
if archive_offset(out) != aligned:
    sys.exit("mkkernel: archive boundary validation failed")
open(sys.argv[3], "wb").write(out)
print(f"kernel core : {len(core)} bytes ({(len(core) + 511) // 512} sectors)")
print(f"app archive : {len(archive)} bytes, {count} programs")
print(f"kernel.bin  : {len(out)} bytes; archive at 0x{aligned:x}")
