#!/usr/bin/env python3
"""QEMU acceptance test for the real Pico Drive app in the real VM image.

The HUD is decoded with the kernel's actual 8x16 font.  This avoids the old
false positive where changing FPS digits were mistaken for gameplay.  Pause
is checked with both decoded speed/distance and stable 3D-client pixels; the
FPS counter and taskbar clock are outside every stability crop.
"""
import hashlib
import json
import os
import re
import sys
import time
from collections import Counter
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import screen

OUT = ROOT / "validation" / "screenshots"
LOGS = ROOT / "validation" / "logs"
OUT.mkdir(parents=True, exist_ok=True)
LOGS.mkdir(parents=True, exist_ok=True)
IMAGE = Path(os.environ.get("PICO_TEST_IMAGE", str(ROOT / "PicoOS-Pro-2.2.img"))).resolve()
SERIAL = Path(os.environ.get("PICO_SERIAL_PATH", "/tmp/drive-vm.serial"))
FONT_SOURCE = (ROOT / "kernel" / "font8x16.c").read_text()
FONT = {}
for rows, code in re.findall(
        r"\{\s*((?:0x[0-9a-fA-F]+,?\s*){16})\},?\s*/\*\s*(\d+)", FONT_SOURCE):
    FONT[int(code)] = [int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", rows)]
if len(FONT) != 256:
    raise RuntimeError("could not read the real kernel font")


def shot(vm, name):
    path = Path("/tmp/drive-vm-current.ppm")
    vm.mon("screendump " + str(path), 0.15)
    im = Image.open(path).convert("RGB")
    if im.size != (640, 480):
        raise AssertionError("unexpected screen size %r" % (im.size,))
    im.save(OUT / (name + ".png"))
    return im


def hud(im):
    """Read the first HUD line at the window's fixed 640x480 desktop position."""
    chars = []
    for n in range(40):
        bits = []
        for y in range(16):
            value = 0
            for x in range(8):
                if im.getpixel((45 + n * 8 + x, 50 + y)) != (0, 0, 0):
                    value |= 0x80 >> x
            bits.append(value)
        matches = [c for c in range(32, 127) if FONT[c] == bits]
        chars.append(chr(matches[0]) if len(matches) == 1 else " ")
    text = "".join(chars)
    match = re.search(r"PICO DRIVE\s+(\d+) km/h\s+DIST (\d+)m", text)
    if not match:
        raise AssertionError("real HUD was not readable: %r" % text)
    return {"speed_kmh": int(match.group(1)), "distance_m": int(match.group(2))}


def digest(im, box):
    return hashlib.sha256(im.crop(box).tobytes()).hexdigest()


def pause_label_check(im):
    # api->text(..., "PAUSED", 14, 0) paints only black and palette yellow
    # in these 6 complete character cells, independently of the 3D scene.
    crop = im.crop((294, 228, 342, 244))
    raw = crop.tobytes()
    counts = Counter(zip(*[iter(raw)] * 3))
    allowed = {(0, 0, 0), (255, 255, 87)}
    if set(counts) - allowed or counts[(255, 255, 87)] < 100 or counts[(0, 0, 0)] < 500:
        raise AssertionError("PAUSED label was not visibly rendered: %r" % counts)
    return {"black": counts[(0, 0, 0)], "yellow": counts[(255, 255, 87)]}


def main():
    for path in (SERIAL, Path("/tmp/drive-vm-current.ppm")):
        try:
            path.unlink()
        except FileNotFoundError:
            pass
    os.environ["PICO_SERIAL"] = "file:" + str(SERIAL)
    vm = screen.VM(str(IMAGE), mem=64, sock="/tmp/drive-vm.sock", snapshot=True)
    try:
        time.sleep(6)
        vm.key("f1")
        vm.typ("Drive")
        time.sleep(3)
        # Keep the pointer outside the game client and all measured regions.
        for _ in range(12):
            vm.mon("mouse_move 80 80", 0.02)

        idle_im = shot(vm, "drive-vm-idle")
        idle = hud(idle_im)
        if idle != {"speed_kmh": 0, "distance_m": 0}:
            raise AssertionError("game did not start cleanly: %r" % idle)

        vm.mon("sendkey up 3000", 3.4)
        moving_im = shot(vm, "drive-vm-moving")
        moving = hud(moving_im)
        if moving["speed_kmh"] < 100 or moving["distance_m"] < 100:
            raise AssertionError("held Up did not produce real speed and distance: %r" % moving)
        road_box = (40, 100, 600, 405)
        if digest(idle_im, road_box) == digest(moving_im, road_box):
            raise AssertionError("3D road did not change while the HUD advanced")

        vm.key("p")
        label = None
        for _ in range(20):
            paused_a_im = shot(vm, "drive-vm-paused-a")
            try:
                label = pause_label_check(paused_a_im)
                break
            except AssertionError:
                time.sleep(0.15)
        if label is None:
            raise AssertionError("P never produced the real PAUSED label; HUD=%r" % hud(paused_a_im))
        paused_a = hud(paused_a_im)
        time.sleep(0.6)
        paused_b_im = shot(vm, "drive-vm-paused-b")
        paused_b = hud(paused_b_im)
        pause_label_check(paused_b_im)
        if paused_a != paused_b:
            raise AssertionError("pause did not freeze speed/distance: %r != %r" %
                                 (paused_a, paused_b))
        if digest(paused_a_im, road_box) != digest(paused_b_im, road_box):
            raise AssertionError("pause did not freeze the 3D client")
        if digest(paused_a_im, (40, 50, 450, 105)) != digest(paused_b_im, (40, 50, 450, 105)):
            raise AssertionError("pause did not freeze score/crash HUD pixels")

        result = {
            "image": str(IMAGE),
            "image_sha256": hashlib.sha256(IMAGE.read_bytes()).hexdigest(),
            "idle": idle,
            "after_held_up": moving,
            "paused": paused_a,
            "pause_label_pixels": label,
            "idle_road_sha256": digest(idle_im, road_box),
            "moving_road_sha256": digest(moving_im, road_box),
            "paused_road_sha256": digest(paused_a_im, road_box),
            "pause_stability_seconds": 0.6,
            "evidence": "QEMU only; software 3D, not hardware acceleration",
            "status": "PASS",
        }
        (LOGS / "drive-vm.json").write_text(json.dumps(result, indent=2) + "\n")
        print("ok: held Up produced %d km/h and %d m (idle was 0/0)" %
              (moving["speed_kmh"], moving["distance_m"]))
        print("ok: PAUSED label, frozen HUD and stable 3D client; FPS/clock excluded")
        print("PASS: real Pico Drive gameplay in QEMU (software 3D)")
    finally:
        vm.mon("quit", 0.1)
        try:
            vm.p.wait(timeout=5)
        except Exception:
            vm.kill()


if __name__ == "__main__":
    main()
