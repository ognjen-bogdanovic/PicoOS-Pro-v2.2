#!/usr/bin/env python3
"""Real graphical PKI install + Start/desktop launches across reboot/power loss.

The test builds a synthetic long-name application, injects its PKI into a
DISPOSABLE image pair, and uses only the graphical Files/Install/Start/desktop
workflows.  It independently authenticates the raw persistence slots and
compares the restored executable and data bytes with the original package.
Nothing in this test modifies or preinstalls an application in the release.
"""
import os
import re
import shutil
import struct
import subprocess
import sys
import time
import zlib
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import screen

BUILD = ROOT / "build_host" / "install-persistence"
OUT = ROOT / "validation" / "screenshots"
LOGS = ROOT / "validation" / "logs"
DISK = Path("/tmp/pico-longname-persistence.img")
FLOPPY = Path("/tmp/pico-longname-floppy.img")
EXECUTABLE = "TinyTown-Deluxe-Edition.pico"
DATA_NAME = "LongNameData.txt"
ICON_NAME = "TinyTown-Deluxe-Edition.icon"
PACKAGE_NAME = "LongNameTest.pki"
DATA = b"LONG-NAME-DATA-v1"
CURRENT = None
PREFIX = os.environ.get("PICO_EVIDENCE_PREFIX", "")


def run(cmd, **kwargs):
    return subprocess.run([str(x) for x in cmd], check=True, text=True,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          **kwargs).stdout


def build_package():
    BUILD.mkdir(parents=True, exist_ok=True)
    data_path = BUILD / DATA_NAME
    data_path.write_bytes(DATA)
    app_c = ROOT / "tools" / "persistence" / "longname_app.c"
    cflags = ["-m32", "-march=i386", "-mtune=i386", "-std=gnu99",
              "-ffreestanding", "-fno-pie", "-fno-stack-protector",
              "-fno-asynchronous-unwind-tables", "-fno-builtin", "-nostdlib",
              "-nostdinc", "-Wall", "-Wextra", "-Os", "-I" + str(ROOT / "apps")]
    log = ""
    log += run(["gcc", *cflags, "-c", app_c, "-o", BUILD / "longname_app.o"])
    log += run(["gcc", *cflags, "-c", ROOT / "apps" / "crt0.c",
                "-o", BUILD / "crt0.o"])
    log += run(["ld", "-m", "elf_i386", "-T", ROOT / "apps" / "app.ld",
                "-nostdlib", "--build-id=none", "--no-warn-rwx-segments", "-q",
                "-o", BUILD / "longname_app.elf", BUILD / "crt0.o",
                BUILD / "longname_app.o"])
    log += run(["objcopy", "-O", "binary", BUILD / "longname_app.elf",
                BUILD / "longname_app.bin"])
    log += run(["python3", ROOT / "tools" / "mkpico.py",
                BUILD / "longname_app.elf", BUILD / "longname_app.bin",
                BUILD / "longname_app.pico", "nm", "readelf"])
    package = BUILD / PACKAGE_NAME
    log += run(["python3", ROOT / "tools" / "mkpki.py", package,
                "--title", "Long Name Install Test", "--exec",
                EXECUTABLE + "=" + str(BUILD / "longname_app.pico"),
                DATA_NAME + "=" + str(data_path)])
    (LOGS / (PREFIX + "install-persistence-package-build.log")).write_text(log)
    return package


class Mouse:
    def __init__(self, vm):
        self.vm = vm
        self.x = self.y = 0
        self.delta(-800, -800)
        self.x = self.y = 0

    def delta(self, dx, dy):
        while dx or dy:
            sx = max(-80, min(80, dx))
            sy = max(-80, min(80, dy))
            self.vm.mon("mouse_move %d %d" % (sx, sy), 0.04)
            self.x += sx
            self.y += sy
            dx -= sx
            dy -= sy

    def move(self, x, y):
        self.delta(x - self.x, y - self.y)
        time.sleep(0.08)

    def button(self, mask):
        self.vm.mon("mouse_button %d" % mask, 0.08)

    def click(self, x, y):
        self.move(x, y)
        self.button(1)
        self.button(0)

    def double(self, x, y):
        self.move(x, y)
        for _ in range(2):
            self.button(1)
            self.button(0)


def shot(vm, name):
    ppm = Path("/tmp") / (name + ".ppm")
    vm.mon("screendump " + str(ppm), 0.5)
    im = Image.open(ppm).convert("RGB")
    if im.size != (640, 480):
        raise AssertionError("unexpected target resolution %r" % (im.size,))
    im.save(OUT / (PREFIX + name + ".png"))
    return im


def boot(label):
    global CURRENT
    sock = "/tmp/longname-%s.sock" % label
    serial = "/tmp/longname-%s.serial" % label
    for path in (sock, serial):
        try:
            os.remove(path)
        except FileNotFoundError:
            pass
    os.environ["PICO_SERIAL"] = "file:" + serial
    usb = ["-device", "qemu-xhci,id=xhci",
           "-drive", "file=%s,format=raw,if=none,id=persist" % DISK,
           "-device", "usb-storage,drive=persist"]
    CURRENT = screen.VM(str(FLOPPY), mem=16, extra=usb, sock=sock,
                        snapshot=False, no_reboot=False)
    time.sleep(8)
    text = Path(serial).read_text(errors="replace")
    if "Verified USB saves" not in text:
        raise AssertionError("USB persistence unavailable; refusing volatile-only test")
    return CURRENT, serial


def active_files():
    raw = DISK.read_bytes()
    choices = []
    for slot in range(2):
        start = (26624 + slot * 65536) * 512
        h = raw[start:start + 512]
        if len(h) != 512 or h[:8] != b"PFSLOT1\0":
            continue
        version, generation, length, payload_crc = struct.unpack_from("<IIII", h, 8)
        if version != 1 or struct.unpack_from("<I", h, 28)[0] != 65536:
            continue
        if zlib.crc32(h[:24]) & 0xFFFFFFFF != struct.unpack_from("<I", h, 24)[0]:
            continue
        payload = raw[start + 512:start + 512 + length]
        if len(payload) != length or zlib.crc32(payload) & 0xFFFFFFFF != payload_crc:
            continue
        if payload[:4] != b"PFS1":
            continue
        count = struct.unpack_from("<I", payload, 4)[0]
        at = 8
        files = {}
        for _ in range(count):
            nl, flags, size = struct.unpack_from("<HHI", payload, at)
            at += 8
            name = payload[at:at + nl].decode("ascii")
            at += nl
            files[name] = payload[at:at + size]
            at += size
        if at != length:
            continue
        choices.append((generation, files))
    if not choices:
        raise AssertionError("no authenticated persistence slot")
    return max(choices, key=lambda item: item[0])


def font_values():
    text = (ROOT / "kernel" / "font8x16.c").read_text()
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    body = text[text.index("{") + 1:text.rindex("}")]
    values = [int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]+)", body)]
    if len(values) != 256 * 16:
        raise AssertionError("font parse produced %d rows" % len(values))
    return values


FONT = None


def assert_text(im, x, y, text, fg, bg):
    """Exact 8x16 target pixels, not OCR and not a screenshot-only claim."""
    global FONT
    if FONT is None:
        FONT = font_values()
    for col, ch in enumerate(text):
        rows = FONT[ord(ch) * 16:(ord(ch) + 1) * 16]
        for yy, bits in enumerate(rows):
            for xx in range(8):
                expected = fg if bits & (0x80 >> xx) else bg
                actual = im.getpixel((x + col * 8 + xx, y + yy))
                if actual != expected:
                    raise AssertionError("text %r mismatch at (%d,%d): %r != %r" %
                                         (text, x + col * 8 + xx, y + yy, actual, expected))


def find_text(im, text, fg, bg):
    """Find an exact 8x16 string in the top of any cascaded app window."""
    global FONT
    if FONT is None:
        FONT = font_values()
    for y in range(40, min(180, im.height - 16)):
        for x in range(0, im.width - len(text) * 8):
            matched = True
            for col, ch in enumerate(text):
                rows = FONT[ord(ch) * 16:(ord(ch) + 1) * 16]
                for yy, bits in enumerate(rows):
                    for xx in range(8):
                        expected = fg if bits & (0x80 >> xx) else bg
                        if im.getpixel((x + col * 8 + xx, y + yy)) != expected:
                            matched = False
                            break
                    if not matched:
                        break
                if not matched:
                    break
            if matched:
                return x, y
    raise AssertionError("exact target text %r was not found" % text)


def assert_launch(vm, label, mouse):
    mouse.move(620, 420)
    deadline = time.monotonic() + 12
    while True:
        im = shot(vm, label)
        try:
            # VGA's 6-bit DAC reads the menu's 85 green back as 87.  Match the
            # real target pixels and require the data line directly below.
            x, y = find_text(im, "LONG NAME LAUNCH OK", (87, 255, 87), (0, 0, 0))
            assert_text(im, x, y + 16, "DATA FILE RESTORED OK", (87, 255, 87), (0, 0, 0))
            print("ok: %s launched the long executable and reread its data file" % label)
            return
        except AssertionError:
            # Loading immediately after a verified USB install can take longer
            # than the old fixed 1.5 s screenshot delay.  Never accept a
            # pre-launch frame as proof; keep observing the real target.
            if time.monotonic() >= deadline:
                raise
            time.sleep(0.3)


def launch_from_start(vm, label, mouse):
    vm.key("f1")
    time.sleep(0.4)
    vm.typ("deluxe")
    time.sleep(1.5)
    assert_launch(vm, label, mouse)


def launch_from_desktop(vm, label, mouse):
    mouse.double(144, 303)  # first appended desktop icon at 640x480
    time.sleep(1.5)
    assert_launch(vm, label, mouse)


def close_front(vm, required_gone=None):
    vm.key("f4")
    if not required_gone:
        time.sleep(0.8)
        return
    deadline = time.monotonic() + 8
    while True:
        im = shot(vm, "install-persistence-close-wait")
        try:
            find_text(im, required_gone, (87, 255, 87), (0, 0, 0))
        except AssertionError:
            # The old application is really gone; later Start/power clicks
            # cannot race a window that only looked closed in an old frame.
            time.sleep(0.3)
            return
        if time.monotonic() >= deadline:
            raise AssertionError("application text remained visible after F4: %s" % required_gone)
        time.sleep(0.25)


def boot_count(serial):
    return Path(serial).read_text(errors="replace").count("Verified USB saves")


def restart_graphically(vm, mouse, serial):
    before = boot_count(serial)
    vm.key("f1")
    time.sleep(0.3)
    shot(vm, "install-persistence-start-before-restart-action")
    mouse.click(354, 403)  # Start power button
    time.sleep(0.3)
    shot(vm, "install-persistence-restart-menu")
    mouse.click(300, 316)  # Restart
    for _ in range(200):
        if boot_count(serial) > before:
            time.sleep(7)
            print("ok: OS Restart produced a new verified-USB boot in the same VM")
            return
        time.sleep(0.1)
    shot(vm, "install-persistence-restart-failed")
    raise AssertionError("graphical Restart did not produce a new boot")


def shutdown_graphically(vm, mouse):
    vm.key("f1")
    time.sleep(0.3)
    shot(vm, "install-persistence-start-before-shutdown")
    mouse.click(354, 403)
    time.sleep(0.3)
    shot(vm, "install-persistence-shutdown-menu")
    mouse.click(300, 280)  # Shut down
    for _ in range(120):
        if vm.p.poll() is not None:
            return
        time.sleep(0.1)
    shot(vm, "install-persistence-shutdown-failed")
    raise AssertionError("graphical Shut down did not terminate QEMU")


def check_installed(expected_executable, label):
    generation, files = active_files()
    if files.get(EXECUTABLE) != expected_executable:
        raise AssertionError("%s: restored executable bytes differ or are absent" % label)
    if files.get(DATA_NAME) != DATA:
        raise AssertionError("%s: restored data bytes differ or are absent" % label)
    if files.get(ICON_NAME) != b"PKI1\n":
        raise AssertionError("%s: desktop icon marker is absent" % label)
    print("ok: %s authenticated generation %d; executable/data/icon bytes verified" %
          (label, generation))
    return generation


def main():
    global CURRENT
    OUT.mkdir(parents=True, exist_ok=True)
    LOGS.mkdir(parents=True, exist_ok=True)
    package = build_package()
    expected_executable = (BUILD / "longname_app.pico").read_bytes()
    if len(EXECUTABLE) < 16 or len(EXECUTABLE) >= 32:
        raise AssertionError("test executable does not exercise the long-name boundary")
    shutil.copy2(ROOT / "PicoOS-Pro-2.2-usb-small.img", DISK)
    shutil.copy2(ROOT / "PicoOS-Pro-2.2.img", FLOPPY)
    subprocess.run(["python3", str(ROOT / "tools" / "addapp.py"), str(DISK),
                    str(package)], check=True)
    subprocess.run(["python3", str(ROOT / "tools" / "addapp.py"), str(FLOPPY),
                    str(package)], check=True)
    _, initial = active_files()
    if EXECUTABLE in initial or DATA_NAME in initial:
        raise AssertionError("test application was preinstalled")
    print("ok: fresh disposable persistence does not contain the test application")

    try:
        vm, serial = boot("install")
        mouse = Mouse(vm)
        mouse.double(52, 127)  # Files
        time.sleep(1)
        shot(vm, "install-persistence-files")
        for _ in range(5):     # row six: LongNameTest.pki in the release file order
            vm.key("down")
        vm.key("ret")
        time.sleep(1)
        welcome = shot(vm, "install-persistence-welcome")
        # Installer window with Files behind it: content origin (39,55).
        assert_text(welcome, 251, 155, "Long Name Install Test", (0, 0, 0), (255, 255, 255))
        vm.key("ret")          # installation options
        time.sleep(0.5)
        vm.key("ret")          # Install; success requires a verified commit
        time.sleep(3)
        shot(vm, "install-persistence-success")
        check_installed(expected_executable, "post-install disk")
        vm.key("esc")          # close installer without its immediate-open shortcut
        time.sleep(0.8)
        close_front(vm)        # close Files
        shutil.copy2(serial, LOGS / (PREFIX + "install-persistence-install-serial.log"))

        launch_from_start(vm, "install-persistence-start-before-restart", mouse)
        close_front(vm, "LONG NAME LAUNCH OK")
        print("ok: Start launched the complete long name before restart")

        restart_graphically(vm, mouse, serial)
        mouse = Mouse(vm)           # guest pointer position resets with the OS
        launch_from_desktop(vm, "install-persistence-desktop-after-restart", mouse)
        check_installed(expected_executable, "post-restart disk")
        close_front(vm, "LONG NAME LAUNCH OK")
        print("ok: desktop shortcut and launch survived the OS Restart path")
        shutil.copy2(serial, LOGS / (PREFIX + "install-persistence-restart-serial.log"))

        shutdown_graphically(vm, mouse)
        CURRENT = None
        vm, serial = boot("powercycle")
        mouse = Mouse(vm)
        launch_from_desktop(vm, "install-persistence-desktop-after-powercycle", mouse)
        check_installed(expected_executable, "post-power-cycle disk")
        close_front(vm, "LONG NAME LAUNCH OK")
        print("ok: desktop shortcut and launch survived OS Shut down + new QEMU process")
        shutil.copy2(serial, LOGS / (PREFIX + "install-persistence-powercycle-serial.log"))
        print("PASS: one explicit graphical install, full-name Start launch, persistent data, "
              "desktop shortcut, Restart and complete power cycle")
    finally:
        if CURRENT is not None:
            CURRENT.kill()
            CURRENT = None


if __name__ == "__main__":
    main()
