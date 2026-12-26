#!/usr/bin/env python3
"""Build a PicoOS PKI version 1 installation package.

Usage: python3 tools/mkpki.py output.pki --title "Name" --exec app.pico \
       internal-name=input-file [internal-name=input-file ...]

The executable may also be given as executable-name=path after --exec.
Every name and payload is authenticated with CRC-32; installation additionally
requires the operating system's verified USB persistence commit.
"""
from pathlib import Path
import argparse
import struct
import zlib

HEADER = 64
ENTRY = 48


def item(text):
    if "=" not in text:
        raise argparse.ArgumentTypeError("use internal-name=input-file")
    name, path = text.split("=", 1)
    raw = name.encode("ascii")
    if not raw or len(raw) >= 32 or any(c in name for c in "/\\:"):
        raise argparse.ArgumentTypeError("unsafe or overlong internal name")
    return name, Path(path)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("output", type=Path)
    p.add_argument("--title", required=True)
    p.add_argument("--exec", dest="executable", required=True, type=item)
    p.add_argument("files", nargs="*", type=item)
    args = p.parse_args()
    if len(args.title.encode("ascii")) >= 32:
        p.error("title must fit in 31 ASCII characters")
    entries = [(args.executable[0], args.executable[1], 1)]
    entries += [(name, path, 0) for name, path in args.files]
    if len(entries) > 8:
        p.error("a PKI package holds at most eight files")
    if len({e[0] for e in entries}) != len(entries):
        p.error("duplicate internal file name")

    payload = bytearray()
    directory = bytearray()
    for name, path, flags in entries:
        data = path.read_bytes()
        off = len(payload)
        payload += data
        directory += name.encode("ascii").ljust(32, b"\0")
        directory += struct.pack("<IIII", off, len(data), zlib.crc32(data) & 0xFFFFFFFF, flags)
    hs = HEADER + ENTRY * len(entries)
    head = bytearray(HEADER)
    head[:4] = b"PKI1"
    struct.pack_into("<IIIIII", head, 4, 1, hs, len(entries), len(payload),
                     zlib.crc32(payload) & 0xFFFFFFFF, 0)
    head[32:64] = args.title.encode("ascii").ljust(32, b"\0")
    whole = head + directory
    struct.pack_into("<I", whole, 28, zlib.crc32(whole) & 0xFFFFFFFF)
    blob = bytes(whole + payload)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(blob)

    # Independent structural/CRC read-back of the file actually written.
    check = args.output.read_bytes()
    assert check == blob and check[:4] == b"PKI1"
    assert struct.unpack_from("<I", check, 20)[0] == zlib.crc32(check[hs:]) & 0xFFFFFFFF
    hcopy = bytearray(check[:hs]); hcopy[28:32] = b"\0" * 4
    assert struct.unpack_from("<I", check, 28)[0] == zlib.crc32(hcopy) & 0xFFFFFFFF
    print(f"{args.output}: {len(entries)} files, {len(payload)} payload bytes, "
          f"{len(blob)} bytes total, PKI1 CRC verified")


if __name__ == "__main__":
    main()
