#!/usr/bin/env python3
"""Validate the directory and required Quake 1 files in the supplied PAK.
Usage: python3 tools/check_quake_pak.py quake-pak0.pak
Does not claim the game can run on PicoOS or that all assets are valid.
"""
import hashlib, pathlib, struct, sys
p = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else 'quake-pak0.pak')
b = p.read_bytes()
if len(b) < 12: raise SystemExit('Not a complete PAK header')
magic, directory, size = struct.unpack_from('<4sII', b)
if magic != b'PACK' or size % 64 or directory > len(b) or size > len(b)-directory:
    raise SystemExit('Invalid PAK directory')
files = {}
for i in range(size // 64):
    name, offset, length = struct.unpack_from('<56sII', b, directory + i*64)
    try: name = name.split(b'\0', 1)[0].decode('ascii')
    except UnicodeDecodeError: raise SystemExit(f'Entry {i}: non-ASCII filename')
    if not name or offset > len(b) or length > len(b)-offset:
        raise SystemExit(f'Entry {i}: invalid file range: {name}')
    files[name.lower()] = (offset,length)
required = ['progs.dat','gfx/palette.lmp','gfx/colormap.lmp','maps/start.bsp','maps/e1m1.bsp']
missing = [name for name in required if name not in files]
if missing: raise SystemExit('Missing required Quake 1 data: ' + ', '.join(missing))
print('Valid PACK directory and file bounds:', len(files), 'entries')
print('Required Quake 1 data found:', ', '.join(required))
print('Bytes:', len(b), 'SHA256:', hashlib.sha256(b).hexdigest())
print('This validates the data structure, not gameplay or hardware compatibility.')
