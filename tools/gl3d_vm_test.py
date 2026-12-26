#!/usr/bin/env python3
"""Launch the shipped software 3D app through Start in the real QEMU image."""
import json
import os
from pathlib import Path
import subprocess
import struct
import time
import screen

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "validation" / "gl3d"
OUT.mkdir(parents=True, exist_ok=True)
screen.QEMU = os.environ.get("QEMU64", "/usr/bin/qemu-system-x86_64")
vm = screen.VM(str(ROOT / "PicoOS-Pro-2.2-usb-small.img"), mem=256,
               sock="/tmp/pico-gl3d.sock", hd=True, snapshot=True)
try:
    time.sleep(10)
    vm.key("f1")
    time.sleep(0.5)
    vm.typ("3d")                       # search + Enter, no Terminal procedure
    time.sleep(5)

    # Inspect the actual window surface, not merely the desktop screenshot.
    nm = subprocess.check_output(["nm", str(ROOT / "build/kernel.elf")], text=True)
    import re
    surf_addr = int(re.search(r"^([0-9a-fA-F]+)\s+b\s+surf$", nm, re.M).group(1), 16)
    def read_u32(addr):
        return int.from_bytes(bytes(int(x, 16) for x in vm.mem_bytes(addr, 4)), "little")
    surf = 0
    for i in range(8):
        candidate = read_u32(surf_addr + i * 4)
        if candidate:
            surf = candidate
            break
    assert surf, "no live window surface"
    raw_head = bytes(int(x, 16) for x in vm.mem_bytes(surf, 20))
    used, pid, sw, sh, pix_addr = struct.unpack_from("<IIIII", raw_head)
    floor_y = (sh // 2) * 5 // 6 * 2
    floor = bytes(int(x, 16) for x in vm.mem_bytes(pix_addr + floor_y * sw, sw))
    floor_nonzero = sum(v != 0 for v in floor)
    print("live surface: used=%d pid=%d %dx%d floor-nonzero=%d" % (used, pid, sw, sh, floor_nonzero))
    if floor_nonzero <= sw * 9 // 10:
        debug_ppm = OUT / "gl3d-failure.ppm"
        debug_png = OUT / "gl3d-failure.png"
        vm.mon("screendump " + str(debug_ppm), 0.8)
        subprocess.check_call(["python3", str(ROOT / "tools/ppm2png.py"), str(debug_ppm), str(debug_png)])
        debug_ppm.unlink()
        raise AssertionError("3D renderer never presented its floor line")

    vm.key("5")                        # select the shaded sphere model
    time.sleep(1)
    ppm = OUT / "gl3d-studio.ppm"
    png = OUT / "gl3d-studio.png"
    vm.mon("screendump " + str(ppm), 0.8)
    data = ppm.read_bytes()
    parts = data.split(b"\n", 3)
    assert parts[0] == b"P6"
    w, h = map(int, parts[1].split())
    pix = parts[3]
    assert (w, h) == (640, 480)
    black = colored = scene_nonblack = 0
    for y in range(46, 430):           # exact 600x384 app client at this boot resolution
        for x in range(39, 639):
            i = (y * w + x) * 3
            r, g, b = pix[i:i + 3]
            if r < 20 and g < 20 and b < 20:
                black += 1
            else:
                scene_nonblack += 1
            if max(r, g, b) - min(r, g, b) > 65:
                colored += 1
    assert black > 5000, ("3D app did not present its black render surface", black)
    assert scene_nonblack > 1000, ("3D client is an empty black surface", scene_nonblack)
    assert colored > 100, ("3D scene has too few coloured pixels", colored)
    subprocess.check_call(["python3", str(ROOT / "tools/ppm2png.py"), str(ppm), str(png)])
    ppm.unlink()
    (OUT / "result.json").write_text(json.dumps({
        "launch": "Start/F1 -> search '3d' -> Enter; key '5' selects sphere",
        "resolution": [w, h], "black_render_pixels": black,
        "nonblack_client_pixels": scene_nonblack,
        "chromatic_client_pixels": colored,
        "renderer": "fixed-point CPU software 3D; no hardware-GPU claim",
        "screenshot": "validation/gl3d/gl3d-studio.png",
    }, indent=2) + "\n")
    print("PASS: graphical 3D Studio launched and rendered in QEMU (black=%d, chromatic=%d)" %
          (black, colored))
finally:
    vm.kill()
