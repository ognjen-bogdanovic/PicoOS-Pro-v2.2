#!/usr/bin/env python3
"""Create PICOOS/PERSIST.BIN: the PicoOS storage file (64 MiB, two 32 MiB
verified slots, see include/pstore.h) with an empty archive in slot 0.
The kernel finds this file on a FAT16/FAT32 or ISO9660 stick and keeps all
installed apps and saved files in it, so they survive a reboot."""
import struct, sys, zlib
SECTOR = 512
SLOT_SECTORS = 65536
SLOTS = 2
out = sys.argv[1]
archive = b"PFS1" + struct.pack("<I", 0)
header = bytearray(SECTOR)
header[0:8] = b"PFSLOT1\0"
struct.pack_into("<IIII", header, 8, 1, 1, len(archive), zlib.crc32(archive) & 0xFFFFFFFF)
struct.pack_into("<I", header, 24, zlib.crc32(header[:24]) & 0xFFFFFFFF)
struct.pack_into("<I", header, 28, SLOT_SECTORS)
with open(out, "wb") as f:
    f.write(header)
    f.write(archive)
    f.truncate(SLOT_SECTORS * SLOTS * SECTOR)
print("  %s: %d MB PicoOS storage file" % (out, SLOT_SECTORS * SLOTS * SECTOR >> 20))
