#!/usr/bin/env python3
"""Real target Browser/TCP longevity against a deterministic QEMU-host page."""
import hashlib
import json
import os
import re
import sys
import time
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import screen

OUT = ROOT / "validation" / "screenshots"
LOGS = ROOT / "validation" / "logs"
PREFIX = os.environ.get("PICO_EVIDENCE_PREFIX", "")
OUT.mkdir(parents=True, exist_ok=True)
LOGS.mkdir(parents=True, exist_ok=True)
# range_server.py opens this log for every append, so removing the previous
# run here cannot leave the server writing to a deleted stdout inode.
REQUESTS = Path(os.environ.get("RANGE_LOG", "/tmp/pico-network-requests.log"))
SERIAL = Path("/tmp/browser-longevity-vm.serial")


def delta(vm, dx, dy):
    while dx or dy:
        sx, sy = max(-80, min(80, dx)), max(-80, min(80, dy))
        vm.mon("mouse_move %d %d" % (sx, sy), 0.04)
        dx -= sx
        dy -= sy


def move(vm, x, y):
    delta(vm, -800, -800)
    delta(vm, x, y)
    time.sleep(0.08)


def double(vm, x, y):
    move(vm, x, y)
    for _ in range(2):
        vm.mon("mouse_button 1", 0.08)
        vm.mon("mouse_button 0", 0.08)


def shot(vm, name=None):
    path = Path("/tmp/browser-longevity-current.ppm")
    vm.mon("screendump " + str(path), 0.12)
    im = Image.open(path).convert("RGB")
    if name:
        im.save(OUT / (PREFIX + name + ".png"))
    return im


def content_hash(im):
    # Excludes the desktop clock and mouse. Includes page, toolbar and status.
    return hashlib.sha256(im.crop((45, 52, 620, 420)).tobytes()).hexdigest()


def reloads(vm, baseline, start, count, phase):
    for i in range(count):
        vm.key("f5")
        time.sleep(0.80)
        im = shot(vm)
        got = content_hash(im)
        if got != baseline:
            shot(vm, "network-vm-longevity-FAIL")
            raise AssertionError("%s reload %d changed the known-good page" % (phase, i + 1))
        done = start + i + 1
        if done % 15 == 0:
            print("ok: %d successful target Browser reloads (%s)" % (done, phase), flush=True)


def main():
    for path in (REQUESTS, SERIAL):
        try: path.unlink()
        except FileNotFoundError: pass
    os.environ["PICO_SERIAL"] = "file:" + str(SERIAL)
    vm = screen.VM(str(ROOT / "PicoOS-Pro-2.2.img"), mem=32,
                   sock="/tmp/browser-longevity-vm.sock", snapshot=True)
    started = time.time()
    try:
        time.sleep(6)
        double(vm, 145, 215)
        time.sleep(4)
        vm.key("f6")
        vm.typ("http://10.0.2.2:8000/longevity.html")
        time.sleep(2)
        initial = shot(vm, "network-vm-longevity-start")
        baseline = content_hash(initial)
        reloads(vm, baseline, 0, 60, "before idle")
        print("ok: leaving the booted Browser idle for 65 seconds", flush=True)
        time.sleep(65)
        idle = shot(vm, "network-vm-longevity-after-idle")
        if content_hash(idle) != baseline:
            raise AssertionError("known-good page changed during idle")
        reloads(vm, baseline, 60, 60, "after idle")
        shot(vm, "network-vm-longevity-final")
    finally:
        try:
            vm.mon("quit", 0.1)
            vm.p.wait(timeout=5)
        except Exception:
            vm.kill()
    text = REQUESTS.read_text() if REQUESTS.exists() else ""
    requests = re.findall(r'"GET /longevity\.html HTTP/1\.1" 200', text)
    elapsed = time.time() - started
    if len(requests) != 121:
        raise AssertionError("expected 121 complete page GETs, saw %d" % len(requests))
    if elapsed < 180:
        raise AssertionError("test was too short: %.1f seconds" % elapsed)
    report = {"result": "PASS", "target": "QEMU e1000, real Browser and PicoOS TCP",
              "elapsed_seconds": elapsed, "page_gets": len(requests),
              "reloads_before_idle": 60, "idle_seconds": 65, "reloads_after_idle": 60,
              "scope": "not physical RTL8168 evidence and not a physical-NIC fix claim"}
    (LOGS / (PREFIX + "browser-longevity-vm.json")).write_text(json.dumps(report, indent=2) + "\n")
    print("PASS: 121 real target pages over %.1f seconds including 65-second idle" % elapsed, flush=True)


if __name__ == "__main__":
    main()
