#!/usr/bin/env python3
"""Graphical wallpaper selection plus real USB-image reset/power-cycle persistence.

Run from the source root after building PicoOS-Pro-2.2-usb-small.img.  The
test uses a disposable /tmp copy, never the release image.  QEMU and OVMF use
the same environment overrides as tools/screen.py.
"""
import os
import shutil
import sys
import time
from pathlib import Path

from PIL import Image, ImageChops

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import screen

OUT = ROOT / "validation" / "screenshots"
OUT.mkdir(parents=True, exist_ok=True)
DISK = Path("/tmp/pico-wallpaper-persistence.img")
FLOPPY = Path("/tmp/pico-wallpaper-floppy.img")
CROP = (250, 250, 400, 400)
PREFIX = os.environ.get("PICO_EVIDENCE_PREFIX", "")
current = None


def delta(vm, dx, dy):
    # PS/2 relative moves are deliberately bounded; large HMP deltas can be
    # discarded by a guest packet driver and make a UI test click elsewhere.
    while dx or dy:
        sx = max(-80, min(80, dx))
        sy = max(-80, min(80, dy))
        vm.mon("mouse_move %d %d" % (sx, sy), 0.05)
        dx -= sx
        dy -= sy


def move(vm, x, y):
    delta(vm, -800, -800)  # clamp at the top-left, then use known coordinates
    delta(vm, x, y)
    time.sleep(0.2)


def click(vm, x, y, right=False):
    move(vm, x, y)
    vm.mon("mouse_button %d" % (2 if right else 1), 0.12)
    vm.mon("mouse_button 0", 0.3)


def shot(vm, name):
    ppm = Path("/tmp") / (name + ".ppm")
    vm.mon("screendump " + str(ppm), 0.7)
    im = Image.open(ppm).convert("RGB")
    if im.size != (640, 480):
        raise AssertionError("unexpected target resolution %r" % (im.size,))
    im.save(OUT / (PREFIX + name + ".png"))
    return im


def boot(label):
    global current
    sock = "/tmp/wallpaper-%s.sock" % label
    serial = "/tmp/wallpaper-%s.serial" % label
    for path in (sock, serial):
        try:
            os.remove(path)
        except FileNotFoundError:
            pass
    os.environ["PICO_SERIAL"] = "file:" + serial
    usb = ["-device", "qemu-xhci,id=xhci",
           "-drive", "file=%s,format=raw,if=none,id=persist" % DISK,
           "-device", "usb-storage,drive=persist"]
    current = screen.VM(str(FLOPPY), mem=16, extra=usb, sock=sock,
                        snapshot=False, no_reboot=False)
    time.sleep(7)
    serial_text = Path(serial).read_text(errors="replace")
    if "Verified USB saves" not in serial_text:
        raise AssertionError("USB persistence was not available; refusing a volatile-only test")
    return current


def stop(vm):
    global current
    try:
        vm.mon("quit", 0.2)
        vm.p.wait(timeout=5)
    except Exception:
        vm.kill()
    current = None


def changed(a, b):
    return ImageChops.difference(a.crop(CROP), b.crop(CROP)).getbbox() is not None


def main():
    global current
    shutil.copy2(ROOT / "PicoOS-Pro-2.2-usb-small.img", DISK)
    shutil.copy2(ROOT / "PicoOS-Pro-2.2.img", FLOPPY)
    try:
        vm = boot("apply")
        move(vm, 600, 400)
        initial = shot(vm, "wallpaper-vm-initial")

        click(vm, 300, 200, right=True)
        click(vm, 320, 250)  # Change wallpaper
        time.sleep(0.8)
        shot(vm, "wallpaper-vm-gallery-640")

        click(vm, 528, 344)  # Rainbow: row 4, column 3 at 640x480
        time.sleep(0.5)
        shot(vm, "wallpaper-vm-preview")
        click(vm, 458, 415)  # Apply; a successful verified save closes the chooser
        time.sleep(2)
        move(vm, 600, 400)
        applied = shot(vm, "wallpaper-vm-applied")
        if not changed(initial, applied):
            raise AssertionError("Apply did not change the desktop wallpaper")
        print("ok: graphical Rainbow preview and Apply changed the desktop")

        vm.mon("system_reset", 0.5)
        time.sleep(8)
        move(vm, 600, 400)
        reset = shot(vm, "wallpaper-vm-after-reset")
        if changed(applied, reset):
            raise AssertionError("wallpaper pixels changed across emulated reset")
        print("ok: identical wallpaper crop after emulated reset")
        stop(vm)
        shutil.copy2("/tmp/wallpaper-apply.serial",
                     ROOT / "validation" / "logs" / (PREFIX + "wallpaper-vm-apply-reset-serial.log"))

        vm = boot("powercycle")
        move(vm, 600, 400)
        power = shot(vm, "wallpaper-vm-after-powercycle")
        if changed(applied, power):
            raise AssertionError("wallpaper pixels changed after a new QEMU process")
        print("ok: identical wallpaper crop after disk-backed power cycle")
        stop(vm)
        shutil.copy2("/tmp/wallpaper-powercycle.serial",
                     ROOT / "validation" / "logs" / (PREFIX + "wallpaper-vm-powercycle-serial.log"))
        print("PASS: wallpaper gallery, Apply, reset and power-cycle persistence")
    finally:
        if current is not None:
            current.kill()


if __name__ == "__main__":
    main()
