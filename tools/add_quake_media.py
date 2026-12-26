#!/usr/bin/env python3
"""Append Quake payload after the existing PicoOS persistence area.
Only operate on a fresh, unused image COPY, never directly on a device.
"""
import pathlib, struct, sys, zlib
if len(sys.argv)!=4: raise SystemExit('usage: add_quake_media.py fresh-image quake.pico pak0.pak')
img,app,pak=map(pathlib.Path,sys.argv[1:]); raw=img.read_bytes(); a=app.read_bytes(); p=pak.read_bytes()
base=59392*512
if len(raw)!=base: raise SystemExit('Expected a fresh small image of exactly 59392 sectors; refusing to overwrite anything')
if len(a)>2*1024*1024 or len(p)>24*1024*1024 or p[:4]!=b'PACK': raise SystemExit('Invalid or oversized input')
header=struct.pack('<8sIIII',b'PICOQK1\0',len(a),len(p),zlib.crc32(a),zlib.crc32(p)).ljust(512,b'\0')
def pad(x):return x+b'\0'*((-len(x))%512)
with img.open('ab') as f:f.write(header);f.write(pad(a));f.write(pad(p))
print('Quake data appended without changing the existing partitions:',img, 'bytes',img.stat().st_size)
