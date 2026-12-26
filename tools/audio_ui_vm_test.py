#!/usr/bin/env python3
"""Real 640x480 graphical audio-output/volume/mute/persistence test.

QEMU provides both AC'97 and Intel HDA.  The test clicks the actual taskbar
speaker, popup and compact Settings rows, checks exact 8x16 font pixels, then
authenticates audio.cfg in a disposable USB persistence slot.  A new QEMU
process must restore the same output, volume and mute state.  This is UI and
emulation evidence only: no physical speaker/HDMI/DisplayPort audibility claim.
"""
import json
import os
import re
import shutil
import struct
import sys
import time
import zlib
import wave
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import screen

OUT = ROOT / "validation" / "screenshots"
LOGS = ROOT / "validation" / "logs"
CAPTURES = ROOT / "validation" / "audio"
OUT.mkdir(parents=True, exist_ok=True)
LOGS.mkdir(parents=True, exist_ok=True)
CAPTURES.mkdir(parents=True, exist_ok=True)
PREFIX = os.environ.get("PICO_EVIDENCE_PREFIX", "final-")
FLOPPY = Path("/tmp/pico-audio-ui-floppy.img")
DISK = Path("/tmp/pico-audio-ui-usb.img")
HDA_NAME = "HDA line-out PCM C0 P3"
AC97_NAME = "AC'97 48 kHz stereo PCM"
CURRENT = None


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


def font_values():
    text = (ROOT / "kernel" / "font8x16.c").read_text()
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    body = text[text.index("{") + 1:text.rindex("}")]
    values = [int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]+)", body)]
    if len(values) != 256 * 16:
        raise AssertionError("font parse produced %d rows" % len(values))
    return values


FONT = font_values()


def text_at(im, x, y, text):
    """Match exact glyph pixels while allowing VGA DAC colour quantisation."""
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
    ppm = Path("/tmp") / (name + ".ppm")
    vm.mon("screendump " + str(ppm), 0.4)
    im = Image.open(ppm).convert("RGB")
    if im.size != (640, 480):
        raise AssertionError("expected 640x480, got %r" % (im.size,))
    im.save(OUT / (PREFIX + name + ".png"))
    return im


def speaker_pixels(im, third_wave):
    ink = im.getpixel((428, 455))
    for yy in range(455, 465):
        for xx in range(428, 434):
            if im.getpixel((xx, yy)) != ink:
                raise AssertionError("taskbar speaker body missing at (%d,%d)" % (xx, yy))
    wave = all(im.getpixel((xx, yy)) == ink
               for xx in range(453, 455) for yy in range(450, 470))
    if wave != third_wave:
        raise AssertionError("speaker volume-wave state mismatch: %r" % wave)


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
    sock = "/tmp/pico-audio-ui-%s.sock" % label
    serial = Path("/tmp/pico-audio-ui-%s.serial" % label)
    for path in (sock, serial):
        try:
            os.remove(path)
        except FileNotFoundError:
            pass
    for wav in ("/tmp/pico-audio-ui-ac97.wav", "/tmp/pico-audio-ui-hda.wav"):
        try:
            os.remove(wav)
        except FileNotFoundError:
            pass
    os.environ["PICO_SERIAL"] = "file:" + str(serial)
    extra = [
        "-audiodev", "wav,id=ac97,path=/tmp/pico-audio-ui-ac97.wav",
        "-device", "AC97,audiodev=ac97",
        "-audiodev", "wav,id=hda,path=/tmp/pico-audio-ui-hda.wav",
        "-device", "intel-hda", "-device", "hda-output,audiodev=hda",
        "-device", "qemu-xhci,id=xhci",
        "-drive", "file=%s,format=raw,if=none,id=persist" % DISK,
        "-device", "usb-storage,drive=persist",
    ]
    CURRENT = screen.VM(str(FLOPPY), mem=16, extra=extra, sock=sock,
                        snapshot=False, no_reboot=True)
    time.sleep(8)
    text = serial.read_text(errors="replace") if serial.exists() else ""
    if "Verified USB saves" not in text:
        raise AssertionError("USB persistence unavailable; refusing volatile-only test")
    if "[ok] audio" not in text:
        raise AssertionError("kernel audio initialisation missing")
    return CURRENT, Mouse(CURRENT), serial


def stop(vm, serial, label):
    global CURRENT
    shutil.copy2(serial, LOGS / (PREFIX + "audio-ui-640-%s-serial.log" % label))
    try:
        vm.mon("quit", 0.1)
        vm.p.wait(timeout=5)
    except Exception:
        vm.kill()
    CURRENT = None


def open_settings(mouse):
    mouse.click(514, 402)  # Output settings... in the 640x480 popup
    time.sleep(0.7)


def check_settings(im, selected_hda, volume, muted, saved):
    require_text(im, 49, 226, "Sound output")
    require_text(im, 61, 257, AC97_NAME)
    require_text(im, 61, 291, HDA_NAME)
    require_text(im, 544, 291 if selected_hda else 257, "In use")
    if text_at(im, 544, 257 if selected_hda else 291, "In use"):
        raise AssertionError("both output rows claim to be In use")
    require_text(im, 49, 322, "Volume %d%%" % volume)
    require_text(im, 540 if muted else 548, 346, "Unmute" if muted else "Mute")
    if saved:
        require_text(im, 49, 414, "Audio settings saved in audio.cfg.")


def analyze_test_wav(path, driver):
    path = Path(path)
    if not path.exists():
        raise AssertionError(driver + " WAV capture missing")
    with wave.open(str(path), "rb") as wav:
        channels, width, rate, count = wav.getnchannels(), wav.getsampwidth(), wav.getframerate(), wav.getnframes()
        raw = wav.readframes(count)
    if channels != 2 or width != 2 or rate < 8000 or not raw:
        raise AssertionError("unexpected %s WAV format: channels=%d width=%d rate=%d bytes=%d" %
                             (driver, channels, width, rate, len(raw)))
    samples = struct.unpack("<%dh" % (len(raw) // 2), raw)
    nonzero = left_nonzero = right_nonzero = mismatched = peak = 0
    first_nonzero = last_nonzero = -1
    zero_run = longest_zero_run = 0
    for i in range(0, len(samples) - 1, 2):
        left, right = samples[i], samples[i + 1]
        frame = i // 2
        if left or right:
            if first_nonzero < 0:
                first_nonzero = frame
            elif zero_run > longest_zero_run:
                longest_zero_run = zero_run
            zero_run = 0
            last_nonzero = frame
            nonzero += 1
        elif first_nonzero >= 0:
            zero_run += 1
        if left:
            left_nonzero += 1
        if right:
            right_nonzero += 1
        if abs(left - right) > 32:
            mismatched += 1
        peak = max(peak, abs(left), abs(right))
    metrics = {"driver": driver, "sample_rate": rate, "captured_frames": count,
               "nonzero_frames": nonzero, "left_nonzero_frames": left_nonzero,
               "right_nonzero_frames": right_nonzero,
               "active_span_frames": last_nonzero - first_nonzero + 1,
               "longest_internal_zero_run": longest_zero_run,
               "stereo_mismatch_over_32": mismatched, "peak": peak}
    # The Test sound deliberately generates the same waveform in both channels.
    # Require energy in each channel and dual-mono agreement, not fake stereo
    # differences that the signal generator never produced.
    if (nonzero < 20000 or left_nonzero < 20000 or right_nonzero < 20000 or
            longest_zero_run > 64 or mismatched or peak < 1000):
        raise AssertionError("no convincing continuous %s dual-mono stereo test PCM: %r" % (driver, metrics))
    capture = CAPTURES / (PREFIX + "test-sound-" + driver.lower() + ".wav")
    shutil.copy2(path, capture)
    metrics["capture"] = str(capture.relative_to(ROOT))
    return metrics


def main():
    shutil.copy2(ROOT / "PicoOS-Pro-2.2.img", FLOPPY)
    shutil.copy2(ROOT / "PicoOS-Pro-2.2-usb-small.img", DISK)
    generation, files = active_files()
    if "audio.cfg" in files:
        raise AssertionError("disposable release persistence was not fresh")
    result = {
        "test": "real 640x480 audio UI with AC97 + HDA and power-cycle persistence",
        "evidence_class": "QEMU graphical/UI and raw persistence only",
        "physical_audio_or_hdmi_dp_audibility": False,
        "pcm_playback_in_this_test": False,
        "initial_generation": generation,
    }
    vm = None
    try:
        vm, mouse, serial = boot("first")
        mouse.click(435, 458)
        time.sleep(0.6)
        popup = shot(vm, "audio-ui-640-popup")
        require_text(popup, 340, 308, AC97_NAME)
        require_text(popup, 342, 335, "Volume 100%")
        require_text(popup, 372, 398, "Mute")
        speaker_pixels(popup, True)

        mouse.click(407, 362)  # 25 percent
        mouse.click(387, 402)  # Mute -> Unmute
        time.sleep(0.4)
        open_settings(mouse)
        initial = shot(vm, "audio-ui-640-ac97")
        check_settings(initial, False, 25, True, True)
        speaker_pixels(initial, False)

        mouse.click(120, 296)  # second output: real QEMU HDA line-out
        time.sleep(0.5)
        mouse.click(387, 351)  # 75 percent
        mouse.click(564, 360)  # Unmute -> Mute
        mouse.move(620, 240)   # do not let the pointer cover the glyph assertion
        time.sleep(0.8)
        changed = shot(vm, "audio-ui-640-hda")
        check_settings(changed, True, 75, False, True)
        speaker_pixels(changed, True)

        mouse.click(100, 393)  # real Test sound button on the selected HDA route
        mouse.move(620, 240)
        time.sleep(4.0)
        hda_done = shot(vm, "audio-ui-640-hda-test-done")
        require_text(hda_done, 68, 386, "Test sound")
        require_text(hda_done, 179, 386, "PCM sent.")

        expected = ("AUDIO 1\n75\n0\n" + HDA_NAME + "\n").encode()
        generation, files = active_files()
        if files.get("audio.cfg") != expected:
            raise AssertionError("raw audio.cfg mismatch: %r" % files.get("audio.cfg"))
        result["saved_generation"] = generation
        result["saved_config"] = expected.decode()
        stop(vm, serial, "first")
        vm = None
        result["emulated_hda_pcm"] = analyze_test_wav("/tmp/pico-audio-ui-hda.wav", "HDA")
        print("ok: 640x480 speaker/popup, both output rows, HDA selection, 75% volume and mute")
        print("ok: graphical Test sound queued audible-format stereo PCM to emulated HDA")

        vm, mouse, serial = boot("restored")
        mouse.click(435, 458)
        time.sleep(0.6)
        popup = shot(vm, "audio-ui-640-restored-popup")
        require_text(popup, 340, 308, HDA_NAME)
        require_text(popup, 342, 335, "Volume 75%")
        require_text(popup, 372, 398, "Mute")
        speaker_pixels(popup, True)
        open_settings(mouse)
        restored = shot(vm, "audio-ui-640-restored")
        check_settings(restored, True, 75, False, False)
        speaker_pixels(restored, True)
        mouse.click(120, 262)  # first output: real QEMU AC'97
        time.sleep(0.5)
        mouse.click(100, 393)
        mouse.move(620, 240)
        time.sleep(4.0)
        ac97_done = shot(vm, "audio-ui-640-ac97-test-done")
        require_text(ac97_done, 68, 386, "Test sound")
        require_text(ac97_done, 179, 386, "PCM sent.")
        stop(vm, serial, "restored")
        vm = None
        result["emulated_ac97_pcm"] = analyze_test_wav("/tmp/pico-audio-ui-ac97.wav", "AC97")
        result["pcm_playback_in_this_test"] = True
        result["status"] = "PASS"
        result["checks"] = [
            "taskbar speaker icon and popup at 640x480",
            "AC97 and HDA visible simultaneously in compact Settings",
            "single In use row moves from AC97 to HDA",
            "popup volume 25 and mute; Settings volume 75 and unmute",
            "authenticated audio.cfg exact bytes",
            "new QEMU process restores HDA, volume 75 and unmuted state",
            "real Test sound button produces measured stereo PCM on emulated HDA and AC97",
        ]
        (LOGS / (PREFIX + "audio-ui-640.json")).write_text(json.dumps(result, indent=2) + "\n")
        print("PASS: compact audio UI, persistence and measured Test sound PCM on emulated HDA + AC97")
    finally:
        if vm is not None:
            try:
                vm.mon("quit", 0.1)
                vm.p.wait(timeout=5)
            except Exception:
                vm.kill()


if __name__ == "__main__":
    main()
