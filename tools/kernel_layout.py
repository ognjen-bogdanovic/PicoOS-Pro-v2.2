#!/usr/bin/env python3
"""Shared validation for a sector-aligned kernel plus PAPP archive."""
import struct

SECTOR = 512
MAGIC = b"PAPP"
MAX_ARCHIVE = 12 * 1024 * 1024


def archive_offset(data):
    """Return the validated archive's byte offset, or None when absent."""
    for off in range(0, max(0, len(data) - 15), SECTOR):
        if data[off:off + 4] != MAGIC:
            continue
        total, count, version = struct.unpack_from("<III", data, off + 4)
        if not 16 <= total <= MAX_ARCHIVE or off + total > len(data):
            continue
        if not 1 <= count <= 64:
            continue
        name_len = 32 if version >= 3 else 16
        ent_size = name_len + (16 if version >= 2 else 8)
        head = 16 + count * ent_size
        if head > total:
            continue
        good = True
        for i in range(count):
            p = off + 16 + i * ent_size + name_len
            size, pos = struct.unpack_from("<II", data, p)
            if pos < head or pos + size > total:
                good = False
                break
        if good:
            return off
    return None
