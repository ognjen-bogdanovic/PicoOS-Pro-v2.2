#!/usr/bin/env python3
"""Generate per-AAC-frame CRC32 vectors from the validated host API PCM."""
import hashlib
import struct
import sys
import zlib
from pathlib import Path

if len(sys.argv) != 3:
    raise SystemExit("usage: make_audio_crc32.py INPUT.s16le OUTPUT.crc32")
raw = Path(sys.argv[1]).read_bytes()
if not raw or len(raw) % 4096:
    raise SystemExit("PCM must contain complete 4096-byte AAC-LC stereo frames")
out = b"".join(struct.pack("<I", zlib.crc32(raw[o:o + 4096]) & 0xffffffff)
               for o in range(0, len(raw), 4096))
Path(sys.argv[2]).write_bytes(out)
print("AUDIO_CRC32", "frames=" + str(len(raw) // 4096), "pcm_bytes=" + str(len(raw)),
      "vector_sha256=" + hashlib.sha256(out).hexdigest(),
      "pcm_sha256=" + hashlib.sha256(raw).hexdigest())
