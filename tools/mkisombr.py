#!/usr/bin/env python3
"""Patch low-kernel and total sector counts into the ISO MBR boot sector."""
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from kernel_layout import archive_offset

bin_p, elf_p, kern_p = sys.argv[1:4]
img_p = sys.argv[4] if len(sys.argv) > 4 else None
SECTOR = 512
kern = open(kern_p, "rb").read()
ksectors = (len(kern) + SECTOR - 1) // SECTOR
arch = archive_offset(kern)
konly = arch // SECTOR if arch is not None else ksectors
if img_p and arch is not None:
    # The El Torito boot image is the floppy image, and addapp.py may have
    # grown its app archive after kernel.bin was built (TinyTownDeluxe.pki).
    # Load the archive as it is in that image, or it is read truncated and
    # rejected, and the desktop never starts when the ISO boots from disk.
    import struct
    img = open(img_p, "rb").read()
    a = img[SECTOR + arch:]
    if a[:4] == kern[arch:arch + 4]:
        total = struct.unpack_from("<I", a, 4)[0]
        ksectors = konly + (total + SECTOR - 1) // SECTOR
if not 1 <= konly <= ksectors:
    sys.exit("mkisombr: invalid kernel/archive split")

nm = subprocess.run(["nm", elf_p], capture_output=True, text=True).stdout
offsets = {}
for line in nm.splitlines():
    p = line.split()
    if len(p) == 3 and p[2] in ("kernel_sectors", "kernel_only"):
        offsets[p[2]] = int(p[0], 16) - 0x7C00
if len(offsets) != 2:
    sys.exit("mkisombr: missing kernel sector symbols")

d = bytearray(open(bin_p, "rb").read())
if len(d) > 512:
    sys.exit("mkisombr: the MBR exceeds 512 bytes")
d += bytearray(512 - len(d))
for name, value in (("kernel_sectors", ksectors), ("kernel_only", konly)):
    off = offsets[name]
    if off + 2 > 432:
        sys.exit("mkisombr: sector count overlaps the xorrisofs patch area")
    d[off:off + 2] = value.to_bytes(2, "little")
d[510:512] = b"\x55\xaa"
open(bin_p, "wb").write(d)
print(f"  iso mbr      : {len(d)} bytes, {konly} low + "
      f"{ksectors - konly} archive sectors")
