#!/usr/bin/env python3
"""Real target Browser rich-Wikipedia replay through QEMU TCP and local HTTP."""
import json
import os
import re
import shutil
import sys
import time
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import screen

OUT = ROOT / "validation/screenshots"
LOGS = ROOT / "validation/logs"
OUT.mkdir(parents=True, exist_ok=True)
LOGS.mkdir(parents=True, exist_ok=True)
REQUESTS = Path(os.environ.get("RANGE_LOG", "/tmp/pico-network-requests.log"))
SERIAL = Path("/tmp/browser-rich-vm.serial")
PREFIX = os.environ.get("PICO_EVIDENCE_PREFIX", "stability-candidate-")


def delta(vm, dx, dy):
    while dx or dy:
        sx, sy = max(-80, min(80, dx)), max(-80, min(80, dy))
        vm.mon("mouse_move %d %d" % (sx, sy), 0.04)
        dx -= sx; dy -= sy


def move(vm, x, y):
    delta(vm, -800, -800); delta(vm, x, y); time.sleep(0.08)


def double(vm, x, y):
    move(vm, x, y)
    for _ in range(2):
        vm.mon("mouse_button 1", 0.08); vm.mon("mouse_button 0", 0.08)


def shot(vm, name):
    ppm = Path("/tmp/browser-rich-vm.ppm")
    vm.mon("screendump " + str(ppm), 0.15)
    im = Image.open(ppm).convert("RGB")
    im.save(OUT / (PREFIX + name + ".png"))
    return im


def main():
    os.environ["PICO_SERIAL"] = "file:" + str(SERIAL)
    for path in (SERIAL,):
        try: path.unlink()
        except FileNotFoundError: pass
    request_start = REQUESTS.stat().st_size if REQUESTS.exists() else 0
    vm = screen.VM(str(ROOT / "PicoOS-Pro-2.2.img"), mem=32,
                   sock="/tmp/browser-rich-vm.sock", snapshot=True)
    try:
        time.sleep(6)
        double(vm, 145, 215)
        time.sleep(4)
        vm.key("f6")
        vm.typ("http://10.0.2.2:8000/wikipedia-qemu.html#bodyContent")
        deadline = time.time() + int(os.environ.get("RICH_TIMEOUT", "100"))
        request_text = ""
        while time.time() < deadline:
            time.sleep(5)
            if REQUESTS.exists():
                with REQUESTS.open("rb") as f:
                    f.seek(request_start); request_text = f.read().decode(errors="replace")
                if ('"GET /flag.png HTTP/1.1" 200' in request_text and
                    '"GET /wikipedia-vector-1.css HTTP/1.1" 200' in request_text):
                    break
        else:
            shot(vm, "wikipedia-qemu-TIMEOUT")
            (LOGS / (PREFIX + "wikipedia-qemu-timeout-requests.log")).write_text(request_text)
            raise AssertionError("target did not fetch the real Wikipedia CSS and flag")
        time.sleep(3)
        im = shot(vm, "wikipedia-qemu-bodycontent")
    finally:
        try:
            vm.mon("quit", 0.1); vm.p.wait(timeout=5)
        except Exception:
            vm.kill()
    with REQUESTS.open("rb") as f:
        f.seek(request_start); request_text = f.read().decode(errors="replace")
    for name in ("wikipedia-qemu.html", "wikipedia-vector-0.css",
                 "wikipedia-vector-1.css", "flag.png"):
        if not re.search(r'"GET /' + re.escape(name) + r' HTTP/1\.1" 200', request_text):
            raise AssertionError("missing successful target request for " + name)
    content = im.crop((45, 52, 620, 430))
    dark = red = blue = 0
    for r, g, b in content.getdata():
        dark += r < 100 and g < 100 and b < 100
        red += r > 110 and r > g + 55 and r > b + 45
        blue += b > 65 and b > r + 35 and b > g + 15
    if dark < 2500 or red < 40 or blue < 40:
        raise AssertionError("rich target pixels missing: dark=%d red=%d blue=%d" % (dark, red, blue))
    serial = SERIAL.read_text(errors="replace") if SERIAL.exists() else ""
    if "[ok] scheduler" not in serial:
        raise AssertionError("target serial did not reach/retain the scheduler")
    shutil.copy2(SERIAL, LOGS / (PREFIX + "wikipedia-qemu-serial.log"))
    (LOGS / (PREFIX + "wikipedia-qemu-requests.log")).write_text(request_text)
    report = {"result": "PASS", "target": "QEMU i386, real PicoOS Browser/TCP/image decoder",
              "html_gets": request_text.count('"GET /wikipedia-qemu.html HTTP/1.1" 200'),
              "real_flag_gets": request_text.count('"GET /flag.png HTTP/1.1" 200'),
              "dark_pixels": dark, "red_pixels": red, "blue_pixels": blue,
              "scope": "genuine retained Wikipedia markup/resources; not live-site or Chrome-class proof"}
    (LOGS / (PREFIX + "wikipedia-qemu.json")).write_text(json.dumps(report, indent=2) + "\n")
    print("PASS: target rich Wikipedia HTML/CSS/flag; dark=%d red=%d blue=%d" % (dark, red, blue))


if __name__ == "__main__":
    main()
