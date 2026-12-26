#!/usr/bin/env python3
"""List the files of the newest PicoOS storage slot on a stick image and
print the sha256 of a big-area file (flags & 2: size, lba, sectors).
usage: bigcheck.py STICK.img [name]
The slot is searched at the raw LBA 26624, then over the whole image."""
import hashlib, struct, sys, zlib

S = 512
img = open(sys.argv[1], 'rb')


def slot_at(off):
    img.seek(off)
    h = img.read(S)
    if h[:8] != b'PFSLOT1\0':
        return None
    if struct.unpack_from('<I', h, 24)[0] != zlib.crc32(h[:24]) & 0xFFFFFFFF:
        return None
    gen, ln, crc = struct.unpack_from('<III', h, 12)
    p = img.read(ln)
    if zlib.crc32(p) & 0xFFFFFFFF != crc:
        return None
    return gen, p


best = None
img.seek(0, 2)
total = img.tell()
off = 0
while off < min(total, 512 << 20):          # slots live in the first 512 MB
    img.seek(off)
    if img.read(8) == b'PFSLOT1\0':
        r = slot_at(off)
        if r and (best is None or r[0] > best[0]):
            best = r
    off += S
if not best:
    sys.exit('no slot found')
gen, p = best
print('generation', gen)
at = 8
for _ in range(struct.unpack_from('<I', p, 4)[0]):
    nl, fl, sz = struct.unpack_from('<HHI', p, at); at += 8
    nm = p[at:at + nl].decode(); at += nl
    body = p[at:at + sz]; at += sz
    if fl & 2:
        real, lba, secs = struct.unpack('<III', body)
        print('  %-24s %10d bytes  BIG lba=%d sectors=%d' % (nm, real, lba, secs))
        if len(sys.argv) > 2 and nm == sys.argv[2]:
            h = hashlib.sha256(); img.seek(lba * S); left = real
            while left:
                b = img.read(min(left, 1 << 22)); h.update(b); left -= len(b)
            print('  sha256', h.hexdigest())
    else:
        print('  %-24s %10d bytes' % (nm, sz))
