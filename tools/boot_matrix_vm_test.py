#!/usr/bin/env python3
"""Boot the current release images and retain screenshots plus serial evidence."""
import os
import shutil
import sys
import time
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import screen

OUT = ROOT / "validation" / "screenshots"
LOGS = ROOT / "validation" / "logs"
PREFIX = os.environ.get("PICO_EVIDENCE_PREFIX", "final-candidate-")
OUT.mkdir(parents=True, exist_ok=True)
LOGS.mkdir(parents=True, exist_ok=True)


def executable(env, name):
    if os.environ.get(env):
        return os.environ[env]
    found = shutil.which(name)
    return found or "/tmp/qroot/usr/bin/" + name


def boot(label, image, qemu, uefi=False, memory=32, wait=9, hd=False, cdrom=False):
    serial = Path("/tmp/boot-" + label + ".serial")
    sock = "/tmp/boot-" + label + ".sock"
    for path in (serial, sock):
        try: Path(path).unlink()
        except FileNotFoundError: pass
    os.environ["PICO_SERIAL"] = "file:" + str(serial)
    screen.QEMU = qemu
    screen.BIOS = os.environ.get("OVMF", "/usr/share/ovmf/OVMF.fd")
    vm = screen.VM(str(ROOT / image), mem=memory, sock=sock, uefi=uefi,
                   snapshot=True, no_reboot=not uefi, hd=hd, cdrom=cdrom)
    try:
        time.sleep(wait)
        ppm = Path("/tmp/boot-" + label + ".ppm")
        vm.mon("screendump " + str(ppm), 0.2)
        im = Image.open(ppm).convert("RGB")
        colors = im.getcolors(1 << 24)
        if not colors or len(colors) < 20:
            raise AssertionError(label + ": display did not reach the graphical desktop")
        text = serial.read_text(errors="replace") if serial.exists() else ""
        if "[ok] scheduler" not in text:
            raise AssertionError(label + ": kernel did not reach the scheduler")
        im.save(OUT / (PREFIX + label + ".png"))
        shutil.copy2(serial, LOGS / (PREFIX + label + "-serial.log"))
        print("ok: %s reached the desktop at %dx%d" % (label, im.width, im.height))
    finally:
        try:
            vm.mon("quit", 0.1)
            vm.p.wait(timeout=5)
        except Exception:
            vm.kill()


def main():
    have_iso = (ROOT / "PicoOS-Pro-2.2.iso").exists()
    boot("usb-bios", "PicoOS-Pro-2.2-usb-small.img", executable("QEMU32", "qemu-system-i386"), hd=True)
    if have_iso:
        boot("iso-bios", "PicoOS-Pro-2.2.iso", executable("QEMU32", "qemu-system-i386"), wait=11, cdrom=True)
    boot("floppy-bios", "PicoOS-Pro-2.2.img", executable("QEMU32", "qemu-system-i386"), memory=16, wait=7)
    if have_iso:
        boot("iso-uefi", "PicoOS-Pro-2.2.iso", executable("QEMU64", "qemu-system-x86_64"),
             uefi=True, memory=256, wait=22, cdrom=True)
        print("PASS: current USB/ISO/floppy BIOS and ISO UEFI boot matrix")
    else:
        print("info: no ISO in this delivery; exercising UEFI from the current USB image")
        boot("usb-uefi", "PicoOS-Pro-2.2-usb-small.img", executable("QEMU64", "qemu-system-x86_64"),
             uefi=True, memory=256, wait=22, hd=True)
        print("PASS: current USB BIOS/UEFI and floppy BIOS boot matrix; ISO not part of this delivery")


if __name__ == "__main__":
    main()
