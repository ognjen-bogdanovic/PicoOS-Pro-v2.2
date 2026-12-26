#!/usr/bin/env python3
"""Create deterministic malformed/duplicate stss cases from a real MP4."""
import struct
import sys
from pathlib import Path

CONTAINERS = {b"moov", b"trak", b"mdia", b"minf", b"stbl"}

def be32(data, offset):
    return struct.unpack_from(">I", data, offset)[0]

def put32(data, offset, value):
    struct.pack_into(">I", data, offset, value)

def find_stss(data):
    def walk(start, end, ancestors):
        pos = start
        while pos + 8 <= end:
            size = be32(data, pos)
            kind = bytes(data[pos + 4:pos + 8])
            if size < 8 or pos + size > end:
                raise ValueError("unexpected fixture atom layout")
            if kind == b"stss":
                return pos, size, ancestors
            if kind in CONTAINERS:
                found = walk(pos + 8, pos + size, ancestors + [pos])
                if found:
                    return found
            pos += size
        return None
    found = walk(0, len(data), [])
    if not found:
        raise ValueError("fixture has no stss")
    return found

def entry_offset(atom_start, index):
    return atom_start + 16 + index * 4  # size/type, FullBox, entry_count

def duplicate(original, start, size, ancestors, second):
    insertion = start + size
    out = bytearray(original[:insertion] + second + original[insertion:])
    for ancestor in ancestors:
        put32(out, ancestor, be32(out, ancestor) + size)
    return out

def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: make_stss_negatives.py input.mp4 output-dir")
    source = Path(sys.argv[1])
    outdir = Path(sys.argv[2])
    outdir.mkdir(parents=True, exist_ok=True)
    original = source.read_bytes()
    start, size, ancestors = find_stss(original)
    if size != 28 or be32(original, start + 12) != 3:
        raise ValueError("expected the real three-entry stss fixture")
    atom = bytearray(original[start:start + size])

    cases = {}
    for name, index, value in [
        ("zero.mp4", 0, 0),
        ("duplicate-entry.mp4", 1, 1),
        ("descending.mp4", 2, 80),
    ]:
        data = bytearray(original)
        put32(data, entry_offset(start, index), value)
        cases[name] = data
    data = bytearray(original)
    put32(data, start + 12, 4)  # four entries declared, only three remain
    cases["truncated.mp4"] = data

    second = bytearray(atom)
    put32(second, entry_offset(0, 1), 83)
    put32(second, entry_offset(0, 2), 170)
    cases["duplicate-valid.mp4"] = duplicate(original, start, size, ancestors, second)

    second = bytearray(atom)
    put32(second, entry_offset(0, 1), 0)
    cases["duplicate-invalid.mp4"] = duplicate(original, start, size, ancestors, second)

    second = bytearray(atom)
    put32(second, 12, 4)
    cases["duplicate-truncated.mp4"] = duplicate(original, start, size, ancestors, second)

    for name, data in cases.items():
        (outdir / name).write_bytes(data)
    print("generated", len(cases), "stss cases; atom", start, "size", size)

if __name__ == "__main__":
    main()
