#!/usr/bin/env python3
"""Generate per-presentation-frame CRC32 values with FFmpeg as reference."""
import hashlib
import json
import struct
import subprocess
import sys
import zlib

if len(sys.argv) != 4:
    raise SystemExit("usage: make_video_crc32.py input.mp4 widthxheight output.bin")
mp4, geometry, output = sys.argv[1:]
width, height = (int(x) for x in geometry.split("x"))
raw = subprocess.check_output([
    "ffmpeg", "-v", "error", "-i", mp4, "-map", "0:v:0",
    "-pix_fmt", "yuv420p", "-f", "rawvideo", "-"
])
frame_size = width * height * 3 // 2
if not raw or len(raw) % frame_size:
    raise SystemExit("unexpected reference raw-video size")
frames = len(raw) // frame_size
crc = [zlib.crc32(raw[i * frame_size:(i + 1) * frame_size]) for i in range(frames)]
with open(output, "wb") as f:
    f.write(struct.pack("<%dI" % frames, *crc))
print(json.dumps({
    "frames": frames, "width": width, "height": height,
    "frame_bytes": frame_size, "crc32_file": output,
    "raw_sha256": hashlib.sha256(raw).hexdigest(),
    "crc32_sha256": hashlib.sha256(open(output, "rb").read()).hexdigest()
}, indent=2))
