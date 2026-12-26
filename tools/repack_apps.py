#!/usr/bin/env python3
"""Swap programs inside a released kernel.bin, keeping everything else byte-identical.

    repack_apps.py <old kernel.bin> <new kernel.bin> build/apps/menu.pico [build/apps/browser.pico ...]

Every given file replaces the archive entry with the same file name."""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from addapp import pack, unpack
from kernel_layout import archive_offset
src, out, *apps = sys.argv[1:]
if not apps:
    sys.exit(__doc__)
k = open(src, 'rb').read(); off = archive_offset(k)
files = unpack(k[off:])
new = {os.path.basename(p): open(p, 'rb').read() for p in apps}
hits = set()
files2 = []
for n, b in files:
    if n in new: b = new[n]; hits.add(n)
    files2.append((n, b))
missing = set(new) - hits
if missing:
    sys.exit('not in the archive: ' + ', '.join(sorted(missing)))
arc = pack(files2); assert unpack(arc) == files2
open(out, 'wb').write(k[:off] + arc)
print('kernel.bin:', len(k), '->', off + len(arc), 'bytes;',
      ', '.join('%s %d' % (n, len(b)) for n, b in new.items()))
