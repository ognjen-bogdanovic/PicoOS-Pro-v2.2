#!/usr/bin/env python3
"""Merge the shipped PAPP and ISO-only payloads into one kernel archive."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from addapp import pack, unpack
from kernel_layout import archive_offset

if len(sys.argv) < 4:
    sys.exit("usage: mkiso_kernel.py <kernel.bin> <out.bin> <name=path> ...")
kernel = open(sys.argv[1], "rb").read()
off = archive_offset(kernel)
if off is None:
    sys.exit("mkiso_kernel: shipped PAPP archive not found")
files = unpack(kernel[off:])
if not files:
    sys.exit("mkiso_kernel: shipped PAPP archive is unreadable")
for spec in sys.argv[3:]:
    if "=" not in spec:
        sys.exit(f"mkiso_kernel: bad file spec {spec!r}")
    name, path = spec.split("=", 1)
    data = open(path, "rb").read()
    files = [(n, d) for n, d in files if n != name]
    files.append((name, data))
archive = pack(files)
out = kernel[:off] + archive
if archive_offset(out) != off or len(unpack(out[off:])) != len(files):
    sys.exit("mkiso_kernel: merged archive validation failed")
open(sys.argv[2], "wb").write(out)
print(f"ISO kernel  : {len(files)} files in one PAPP, {len(out)} bytes")
