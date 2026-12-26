#!/usr/bin/env python3
"""Add files to the newest PicoOS persistence slot inside a stick image.
usage: mkstick.py STICK.img file [file ...] [name=path ...]
A plain path keeps its basename; name=path stores path under name."""
import os, struct, sys, zlib
S = 512
img = sys.argv[1]
f = open(img, 'r+b'); data = f.read()
best = None
for off in range(0, len(data) - S, S):
    if data[off:off + 8] != b'PFSLOT1\0': continue
    h = data[off:off + S]
    if struct.unpack_from('<I', h, 24)[0] != zlib.crc32(h[:24]) & 0xFFFFFFFF: continue
    gen, ln, crc = struct.unpack_from('<III', h, 12)
    p = data[off + S:off + S + ln]
    if zlib.crc32(p) & 0xFFFFFFFF != crc: continue
    if best is None or gen > best[1]: best = (off, gen, p)
if not best: sys.exit('no valid PFSLOT1 slot found')
off, gen, p = best
files = []; at = 8
for _ in range(struct.unpack_from('<I', p, 4)[0]):
    nl, fl, sz = struct.unpack_from('<HHI', p, at); at += 8
    nm = p[at:at + nl].decode(); at += nl
    files.append([nm, fl, p[at:at + sz]]); at += sz
for a in sys.argv[2:]:
    if a.startswith('-'):            # -name removes a file
        files = [x for x in files if x[0] != a[1:]]; continue
    nm, path = a.split('=', 1) if '=' in a else (os.path.basename(a), a)
    body = open(path, 'rb').read()
    assert len(nm) < 128, nm
    files = [x for x in files if x[0] != nm] + [[nm, 1, body]]
arc = bytearray(b'PFS1' + struct.pack('<I', len(files)))
for nm, fl, body in files:
    arc += struct.pack('<HHI', len(nm), fl, len(body)) + nm.encode() + body
h = bytearray(S); h[0:8] = b'PFSLOT1\0'
struct.pack_into('<IIII', h, 8, 1, gen + 1, len(arc), zlib.crc32(arc) & 0xFFFFFFFF)
struct.pack_into('<I', h, 24, zlib.crc32(h[:24]) & 0xFFFFFFFF)
struct.pack_into('<I', h, 28, 65536)
assert len(arc) < 65535 * S
f.seek(off); f.write(h + arc); f.close()
print('slot at %d, generation %d, %d bytes, %d files' % (off, gen + 1, len(arc), len(files)))
