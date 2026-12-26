#!/usr/bin/env python3
"""Real QEMU Browser download -> Files -> image -> wallpaper persistence chain.

A temporary local HTTP server supplies the real tests/media/flag.png over
QEMU user networking.  The graphical Browser downloads and saves it, Files
opens the persistent original through the windowed argv API, and Set wallpaper
writes PWL/theme 99.  Raw authenticated USB sectors and pixels are checked
across reset and a new QEMU process.  No release image is modified.
"""
import functools
import hashlib
import http.server
import json
import os
import re
import shutil
import struct
import sys
import threading
import time
import zlib
from pathlib import Path

from PIL import Image, ImageChops

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import screen

OUT = ROOT / "validation" / "screenshots"
LOGS = ROOT / "validation" / "logs"
OUT.mkdir(parents=True, exist_ok=True)
LOGS.mkdir(parents=True, exist_ok=True)
PREFIX = os.environ.get("PICO_EVIDENCE_PREFIX", "round3-")
FLOPPY = Path("/tmp/pico-browser-download-wallpaper-floppy.img")
DISK = Path("/tmp/pico-browser-download-wallpaper-usb.img")
CURRENT = None
# This strip remains exposed even while Files/Browser are open. It contains
# only desktop wallpaper: no clock, icons, window shadow or likely pointer.
CROP = (0, 120, 12, 420)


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

    def calibrate(self):
        # Window teardown can leave queued relative packets behind. Clamp at
        # the desktop origin again before a precision double-click.
        self.delta(-800, -800)
        self.x = self.y = 0
        time.sleep(0.4)

    def click(self, x, y):
        self.move(x, y)
        self.vm.mon("mouse_button 1", 0.09)
        self.vm.mon("mouse_button 0", 0.16)

    def double(self, x, y):
        self.move(x, y)
        for _ in range(2):
            self.vm.mon("mouse_button 1", 0.08)
            self.vm.mon("mouse_button 0", 0.08)


def font_values():
    text = (ROOT / "kernel" / "font8x16.c").read_text()
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    body = text[text.index("{") + 1:text.rindex("}")]
    values = [int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]+)", body)]
    if len(values) != 256 * 16:
        raise AssertionError("font parse failed")
    return values


FONT = font_values()


def text_at(im, x, y, text):
    if x < 0 or y < 0 or x + len(text) * 8 > im.width or y + 16 > im.height:
        return False
    first_on = first_off = None
    for col, ch in enumerate(text):
        for yy, bits in enumerate(FONT[ord(ch) * 16:(ord(ch) + 1) * 16]):
            for xx in range(8):
                if first_on is None and bits & (0x80 >> xx):
                    first_on = (x + col * 8 + xx, y + yy)
                if first_off is None and not bits & (0x80 >> xx):
                    first_off = (x + col * 8 + xx, y + yy)
    fg, bg = im.getpixel(first_on), im.getpixel(first_off)
    if fg == bg:
        return False
    for col, ch in enumerate(text):
        for yy, bits in enumerate(FONT[ord(ch) * 16:(ord(ch) + 1) * 16]):
            for xx in range(8):
                expected = fg if bits & (0x80 >> xx) else bg
                if im.getpixel((x + col * 8 + xx, y + yy)) != expected:
                    return False
    return True


def require_text(im, x, y, text):
    if not text_at(im, x, y, text):
        raise AssertionError("exact text %r absent at (%d,%d)" % (text, x, y))


def shot(vm, name):
    ppm = Path("/tmp/browser-download-wallpaper.ppm")
    vm.mon("screendump " + str(ppm), 0.35)
    im = Image.open(ppm).convert("RGB")
    if im.size != (640, 480):
        raise AssertionError("expected 640x480, got %r" % (im.size,))
    im.save(OUT / (PREFIX + name + ".png"))
    return im


def active_files():
    raw = DISK.read_bytes()
    choices = []
    for slot in range(2):
        start = (26624 + slot * 65536) * 512
        header = raw[start:start + 512]
        if len(header) != 512 or header[:8] != b"PFSLOT1\0":
            continue
        version, generation, length, payload_crc = struct.unpack_from("<IIII", header, 8)
        if version != 1 or struct.unpack_from("<I", header, 28)[0] != 65536:
            continue
        if zlib.crc32(header[:24]) & 0xffffffff != struct.unpack_from("<I", header, 24)[0]:
            continue
        payload = raw[start + 512:start + 512 + length]
        if len(payload) != length or zlib.crc32(payload) & 0xffffffff != payload_crc:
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
        if at == length:
            choices.append((generation, files))
    if not choices:
        raise AssertionError("no authenticated USB persistence slot")
    return max(choices, key=lambda item: item[0])


def boot(label):
    global CURRENT
    sock = "/tmp/browser-download-wallpaper-%s.sock" % label
    serial = Path("/tmp/browser-download-wallpaper-%s.serial" % label)
    for path in (sock, serial):
        try:
            os.remove(path)
        except FileNotFoundError:
            pass
    os.environ["PICO_SERIAL"] = "file:" + str(serial)
    extra = ["-device", "qemu-xhci,id=xhci",
             "-drive", "file=%s,format=raw,if=none,id=persist" % DISK,
             "-device", "usb-storage,drive=persist"]
    CURRENT = screen.VM(str(FLOPPY), mem=32, extra=extra, sock=sock,
                        snapshot=False, no_reboot=False)
    time.sleep(8)
    text = serial.read_text(errors="replace") if serial.exists() else ""
    if "Verified USB saves" not in text:
        raise AssertionError("USB persistence unavailable; refusing volatile-only test")
    if "[ok] network" not in text:
        raise AssertionError("QEMU network device did not initialise")
    return CURRENT, Mouse(CURRENT), serial


def stop(vm, serial, label):
    global CURRENT
    shutil.copy2(serial, LOGS / (PREFIX + "browser-download-wallpaper-%s-serial.log" % label))
    try:
        vm.mon("quit", 0.1)
        vm.p.wait(timeout=5)
    except Exception:
        vm.kill()
    CURRENT = None


def colour_metrics(im):
    red = blue = white = 0
    for r, g, b in im.crop((0, 40, 640, 430)).getdata():
        red += r > 110 and r > g + 55 and r > b + 45
        blue += b > 65 and b > r + 35 and b > g + 15
        white += r > 205 and g > 205 and b > 205
    if red < 3000 or blue < 3000 or white < 3000:
        raise AssertionError("real flag pixels missing: red=%d blue=%d white=%d" % (red, blue, white))
    return {"red_pixels": red, "blue_pixels": blue, "white_pixels": white}


def same_crop(a, b):
    return ImageChops.difference(a.crop(CROP), b.crop(CROP)).getbbox() is None


def check_saved(files, original):
    if files.get("flag.png") != original:
        raise AssertionError("persistent PNG is not byte-identical to the HTTP source")
    if files.get("wallpaper.cfg") != b"WALLPAPER 1\n99\n":
        raise AssertionError("theme-99 wallpaper.cfg missing or incorrect")
    pwl = files.get("wallpaper.img", b"")
    if len(pwl) != 8 + 250 * 167 or pwl[:4] != b"PWL1" or struct.unpack_from("<HH", pwl, 4) != (250, 167):
        raise AssertionError("persistent PWL dimensions/length incorrect: %d bytes" % len(pwl))


def main():
    global CURRENT
    original = (ROOT / "tests" / "media" / "flag.png").read_bytes()
    shutil.copy2(ROOT / "PicoOS-Pro-2.2.img", FLOPPY)
    shutil.copy2(ROOT / "PicoOS-Pro-2.2-usb-small.img", DISK)
    initial_generation, initial_files = active_files()
    if initial_files:
        raise AssertionError("disposable release persistence was not fresh: %r" % sorted(initial_files))

    requests = []
    class Handler(http.server.SimpleHTTPRequestHandler):
        def log_message(self, fmt, *args):
            requests.append(fmt % args)

    handler = functools.partial(Handler, directory=str(ROOT / "tests" / "media"))
    server = http.server.ThreadingHTTPServer(("0.0.0.0", 0), handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = server.server_address[1]
    result = {"test": "Browser HTTP PNG download, Files argv viewer, custom PWL wallpaper and persistence",
              "evidence_class": "QEMU GUI/network/raw USB sectors; not physical display evidence",
              "initial_generation": initial_generation,
              "source_sha256": hashlib.sha256(original).hexdigest()}
    vm = None
    try:
        vm, mouse, serial = boot("download")
        mouse.double(145, 215)  # Browser desktop icon
        time.sleep(4)
        vm.key("f6")
        vm.typ("http://10.0.2.2:%d/flag.png" % port)
        time.sleep(6)
        downloaded = shot(vm, "browser-downloaded-image")
        result["download_pixels"] = colour_metrics(downloaded)
        require_text(downloaded, 47, 411,
                     "flag.png   |   Image opened. Save keeps the original PNG/JPEG bytes.")

        mouse.click(195, 69)  # toolbar Save: original bytes, not a screenshot
        mouse.move(620, 240)
        time.sleep(2)
        saved = shot(vm, "browser-download-saved")
        require_text(saved, 47, 411, "flag.png   |   Saved and verified: flag.png")
        generation, files = active_files()
        if files.get("flag.png") != original:
            raise AssertionError("Save image did not persist the original HTTP bytes")
        result["download_generation"] = generation
        print("ok: genuine numeric-IP HTTP image download and original-byte USB save")
        stop(vm, serial, "download")
        vm = None

        # A genuinely new process must restore the downloaded original before
        # Files can see it. This also avoids reusing any Browser GUI state.
        vm, mouse, serial = boot("wallpaper")
        generation, files = active_files()
        if files.get("flag.png") != original:
            raise AssertionError("downloaded PNG did not survive the first power cycle")
        mouse.double(50, 130)  # Files desktop icon
        time.sleep(1)
        for _ in range(40):
            vm.key("down")
        listing = shot(vm, "files-downloaded-image-selected")
        require_text(listing, 165, 210, "flag.png")
        require_text(listing, 519, 210, "440 B")
        mouse.click(220, 218)  # explicit visible flag.png row, not "last file"
        mouse.move(400, 300)   # uncover the selected filename for exact pixels
        time.sleep(0.3)
        listing = shot(vm, "files-downloaded-image-selected")
        require_text(listing, 165, 210, "flag.png")
        vm.key("ret")
        time.sleep(4)
        reopened = shot(vm, "files-browser-image-reopened")
        result["reopened_pixels"] = colour_metrics(reopened)
        require_text(reopened, 47, 420,
                     "flag.png   |   Image opened. Save keeps the original PNG/JPEG bytes.")
        print("ok: Files -> windowed Browser argv reopened the persistent PNG")

        mouse.click(231, 397)  # Set wallpaper in the reopened local viewer
        time.sleep(3)
        wallpaper = shot(vm, "browser-custom-wallpaper-status")
        status = "flag.png   |   Wallpaper applied and saved. The 12-theme chooser remains available."
        require_text(wallpaper, 47, 420, status[:73])
        generation, files = active_files()
        check_saved(files, original)
        result["wallpaper_generation"] = generation
        result["pwl_sha256"] = hashlib.sha256(files["wallpaper.img"]).hexdigest()
        print("ok: Set wallpaper wrote verified PWL1 250x167 and theme 99")

        # Keep the successful status visible. CROP is the exposed desktop
        # strip at x=0..11, so these open windows cannot contaminate pixels.
        applied = shot(vm, "custom-wallpaper-applied")

        vm.mon("system_reset", 0.4)
        time.sleep(8)
        reset = shot(vm, "custom-wallpaper-after-reset")
        if not same_crop(applied, reset):
            raise AssertionError("custom wallpaper pixels changed across emulated reset")
        print("ok: identical custom-wallpaper crop after emulated reset")
        stop(vm, serial, "wallpaper")
        vm = None

        vm, mouse, serial = boot("powercycle")
        power = shot(vm, "custom-wallpaper-after-powercycle")
        if not same_crop(applied, power):
            raise AssertionError("custom wallpaper pixels changed after a new QEMU process")
        final_generation, final_files = active_files()
        check_saved(final_files, original)
        result["final_generation"] = final_generation
        result["http_requests"] = requests
        if not any('"GET /flag.png HTTP/1.1" 200' in line for line in requests):
            raise AssertionError("local server did not log a successful guest PNG GET")
        result["status"] = "PASS"
        result["checks"] = [
            "numeric-IP HTTP GET returned a genuine PNG",
            "Save image persisted byte-identical original data",
            "Files selected flag.png and launched Browser with file: argv",
            "local viewer decoded real red/white/blue pixels",
            "Set wallpaper persisted PWL1 250x167 plus WALLPAPER 1/theme 99",
            "desktop crop identical after reset and a new QEMU process",
        ]
        (LOGS / (PREFIX + "browser-download-wallpaper.json")).write_text(json.dumps(result, indent=2) + "\n")
        stop(vm, serial, "powercycle")
        vm = None
        print("PASS: Browser download -> Files -> image -> wallpaper -> reset/power-cycle persistence")
    finally:
        if vm is not None or CURRENT is not None:
            try:
                (vm or CURRENT).kill()
            except Exception:
                pass
            CURRENT = None
        server.shutdown()
        server.server_close()
        thread.join(timeout=3)


if __name__ == "__main__":
    main()
