#!/usr/bin/env python3
"""Boot the real images with 4096 MiB and inspect the live 32-bit heap.

This is emulation/image evidence, not physical-memory certification.  The
checks read kernel symbols through QEMU's monitor after the desktop boots;
they do not infer success from a loader print or a screenshot alone.
"""
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import time

import screen

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "validation" / "memory-4g"
OUT.mkdir(parents=True, exist_ok=True)


def symbols():
    text = subprocess.check_output(["nm", str(ROOT / "build/kernel.elf")], text=True)
    ans = {}
    for name in ("heap_size", "heap_start", "entries", "nent"):
        m = re.search(r"^([0-9a-fA-F]+)\s+[bB]\s+" + name + r"$", text, re.M)
        if not m:
            raise RuntimeError("missing kernel symbol " + name)
        ans[name] = int(m.group(1), 16)
    return ans


def u32(vm, address):
    raw = vm.mem_bytes(address, 4)
    if len(raw) != 4:
        raise RuntimeError("short physical read at 0x%x: %r" % (address, raw))
    return int.from_bytes(bytes(int(x, 16) for x in raw), "little")


def one(label, image, qemu, uefi, hd, cdrom, wait):
    screen.QEMU = qemu
    vm = screen.VM(str(ROOT / image), mem=4096, sock="/tmp/pico-4g-%s.sock" % label,
                   uefi=uefi, hd=hd, cdrom=cdrom, snapshot=True,
                   no_reboot=not uefi)
    try:
        time.sleep(wait)
        sy = symbols()
        heap_start = u32(vm, sy["heap_start"])
        heap_size = u32(vm, sy["heap_size"])
        nent = u32(vm, sy["nent"])
        if not 0 <= nent <= 24:
            raise AssertionError("invalid live store count %d" % nent)
        raw = vm.mem_bytes(sy["entries"], 24 * 44)
        if len(raw) != 24 * 44:
            raise AssertionError("short live store read: %d bytes" % len(raw))
        data = bytes(int(x, 16) for x in raw)
        programs = []
        for i in range(nent):
            name, data_ptr, packed, original = struct.unpack_from("<32sIII", data, i * 44)
            programs.append(name.split(b"\0", 1)[0].decode("ascii"))
        required = {"browser.pico", "gl3d.pico", "menu.pico"}
        forbidden = {"web.pico", "store.pico", "hello.pico", "TinyTown.pico"}
        assert heap_start >= 0x100000, (label, "heap starts too low", heap_start)
        assert heap_size > 1024 * 1024 * 1024, (label, "4 GiB boot did not expose >1 GiB", heap_size)
        assert heap_start + heap_size <= 0xF0000000, (label, "heap crosses MMIO ceiling")
        assert required.issubset(programs), (label, "missing shipped programs", programs)
        assert not forbidden.intersection(programs), (label, "obsolete/preinstalled app found", programs)
        ppm = OUT / (label + ".ppm")
        png = OUT / (label + ".png")
        vm.mon("screendump " + str(ppm), 0.8)
        subprocess.check_call(["python3", str(ROOT / "tools/ppm2png.py"), str(ppm), str(png)])
        ppm.unlink()
        result = {
            "label": label, "image": image, "memory_mib": 4096,
            "heap_base": "0x%08x" % heap_start,
            "heap_size_bytes": heap_size,
            "heap_size_mib": round(heap_size / 1048576, 2),
            "heap_end_exclusive": "0x%08x" % (heap_start + heap_size),
            "store_programs": programs,
            "screenshot": str(png.relative_to(ROOT)),
            "evidence": "QEMU live physical-memory reads after graphical boot",
        }
        print("PASS %s: heap=%.2f MiB at %s; %d programs; Browser+3D present, legacy apps absent" %
              (label, heap_size / 1048576, result["heap_base"], nent))
        return result
    finally:
        vm.kill()


def main():
    qemu32 = os.environ.get("QEMU32", "/usr/bin/qemu-system-i386")
    qemu64 = os.environ.get("QEMU64", "/usr/bin/qemu-system-x86_64")
    have_iso = (ROOT / "PicoOS-Pro-2.2.iso").exists()
    if not have_iso:
        print("info: no ISO in this delivery; exercising the real UEFI path from the USB image")
    results = [
        one("bios-4g", "PicoOS-Pro-2.2-usb-small.img", qemu64, False, True, False, 12),
        one("uefi-4g", "PicoOS-Pro-2.2.iso" if have_iso else "PicoOS-Pro-2.2-usb-small.img",
            qemu64, True, not have_iso, have_iso, 24),
    ]
    (OUT / "results.json").write_text(json.dumps({
        "scope": "QEMU 4096-MiB boot and live heap/archive inspection; not physical-RAM proof",
        "results": results,
    }, indent=2) + "\n")


if __name__ == "__main__":
    main()
