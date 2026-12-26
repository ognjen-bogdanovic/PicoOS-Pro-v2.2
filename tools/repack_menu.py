#!/usr/bin/env python3
"""Swap menu.pico inside a released kernel.bin, keeping everything else byte-identical."""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from addapp import pack, unpack
from kernel_layout import archive_offset
src, menu, out = sys.argv[1:4]
k = open(src, 'rb').read(); off = archive_offset(k)
files = unpack(k[off:]); new = open(menu, 'rb').read(); hit = 0
files2 = []
for n, b in files:
    if n == 'menu.pico': b = new; hit += 1
    files2.append((n, b))
assert hit == 1
arc = pack(files2); assert unpack(arc) == files2
open(out, 'wb').write(k[:off] + arc)
print('kernel.bin:', len(k), '->', off + len(arc), 'bytes; menu.pico', len(new))
