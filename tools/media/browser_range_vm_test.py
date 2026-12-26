#!/usr/bin/env python3
"""Real QEMU Browser progressive-MP4, cursor/drag and AC'97 validation.

Start tools/media/range_server.py on port 8000 first.  The guest uses only
HTTP byte ranges; the test never injects an MP4 into the guest filesystem.
"""
import hashlib
import json
import os
import re
import sys
import time
import wave
from pathlib import Path

import numpy as np
from PIL import Image, ImageChops

ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import screen

OUT = ROOT / "validation" / "screenshots"
LOGS = ROOT / "validation" / "logs"
PREFIX = os.environ.get("PICO_EVIDENCE_PREFIX", "")
OUT.mkdir(parents=True, exist_ok=True)
LOGS.mkdir(parents=True, exist_ok=True)
REQUESTS = Path(os.environ.get("RANGE_LOG", "/tmp/pico-range-requests.log"))
IMAGE = Path(os.environ.get("PICO_TEST_IMAGE", str(ROOT / "PicoOS-Pro-2.2.img"))).resolve()
MEMORY = int(os.environ.get("PICO_TEST_MEMORY", "32"))
AUDIO_DEVICE = os.environ.get("PICO_AUDIO_DEVICE", "AC97")
WAV = Path(os.environ.get("PICO_AUDIO_WAV", "/tmp/browser-range-audio.wav"))
SERIAL = Path(os.environ.get("PICO_SERIAL_PATH", "/tmp/browser-range-vm.serial"))

CURSOR = (
    "X           ", "XX          ", "XOX         ", "XOOX        ",
    "XOOOX       ", "XOOOOX      ", "XOOOOOX     ", "XOOOOOOX    ",
    "XOOOOOOOX   ", "XOOOOOOOOX  ", "XOOOOOOXXXXX", "XOOXOOX     ",
    "XOX XOOX    ", "XX  XOOX    ", "X    XOOX   ", "     XOOX   ",
    "      XOOX  ", "      XOOX  ", "       XX   ",
)


class Mouse:
    def __init__(self, vm):
        self.vm = vm
        self.x = self.y = 0
        self.delta(-800, -800)
        self.x = self.y = 0  # the guest clamps the calibration at the origin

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


def shot(vm, name=None):
    path = Path("/tmp/browser-range-current.ppm")
    vm.mon("screendump " + str(path), 0.12)
    im = Image.open(path).convert("RGB")
    if im.size != (640, 480):
        raise AssertionError("unexpected resolution %r" % (im.size,))
    if name:
        im.save(OUT / (PREFIX + name + ".png"))
    return im


def cursor_check(im, x, y, label, results):
    mismatch = []
    count = 0
    for row, art in enumerate(CURSOR):
        for col, ch in enumerate(art):
            if ch == " ":
                continue
            count += 1
            expected = (0, 0, 0) if ch == "X" else (255, 255, 255)
            if im.getpixel((x + col, y + row)) != expected:
                mismatch.append([x + col, y + row])
    results.append({"case": label, "origin": [x, y],
                    "cursor_pixels": count, "mismatches": len(mismatch)})
    if mismatch:
        raise AssertionError("%s: %d cursor pixels corrupted" % (label, len(mismatch)))


def digest(im, box):
    return hashlib.sha256(im.crop(box).tobytes()).hexdigest()


def colour_metrics(im, box=(150, 90, 527, 270)):
    """Measured displayed video chroma, not a LUT or decoder-only result."""
    rgb = np.asarray(im.crop(box), dtype=np.int16)
    spread = rgb.max(axis=2) - rgb.min(axis=2)
    return {
        "chromatic_pixels_spread_over_24": int((spread > 24).sum()),
        "mean_rgb_spread": float(spread.mean()),
        "unique_rgb_colours": int(len(np.unique(rgb.reshape(-1, 3), axis=0))),
    }


def require_real_colour(metrics, label):
    # The genuine low-saturation fixture used to collapse to only a few
    # hundred chromatic pixels.  These bounds require substantial colour in
    # the actual QEMU screen while allowing normal 8-bit palette variation.
    if (metrics["chromatic_pixels_spread_over_24"] < 1000 or
            metrics["mean_rgb_spread"] < 4.0 or
            metrics["unique_rgb_colours"] < 40):
        raise AssertionError(label + " lacks real displayed video colour: %r" % metrics)


def audio_metrics(path):
    with wave.open(str(path), "rb") as w:
        channels, width, rate, frames = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(frames)
    if width != 2 or channels not in (1, 2):
        raise AssertionError("unexpected QEMU WAV format")
    samples = np.frombuffer(raw, dtype="<i2").astype(np.float64)
    if channels == 2:
        samples = samples.reshape(-1, 2).mean(axis=1)
    mono_frames = len(samples)
    window = max(1, rate // 10)
    rms = []
    for at in range(0, mono_frames, window):
        part = samples[at:at + window]
        if len(part):
            rms.append(float(np.sqrt(np.mean(part * part))))
    active = [v for v in rms if v > 100.0]
    return {"sample_rate": rate, "channels": channels, "duration_seconds": mono_frames / rate,
            "active_100ms_windows_over_rms_100": len(active),
            "active_seconds_approx": len(active) / 10.0,
            "peak_pcm": int(np.max(np.abs(samples))) if mono_frames else 0,
            "rms_max": max(rms) if rms else 0.0}


def main():
    for path in (REQUESTS, WAV, SERIAL):
        try:
            path.unlink()
        except FileNotFoundError:
            pass
    os.environ["PICO_SERIAL"] = "file:" + str(SERIAL)
    audio = ["-audiodev", "wav,id=audio0,path=" + str(WAV)]
    if AUDIO_DEVICE == "hda":
        audio += ["-device", "intel-hda", "-device", "hda-output,audiodev=audio0"]
    elif AUDIO_DEVICE == "AC97":
        audio += ["-device", "AC97,audiodev=audio0"]
    else:
        raise ValueError("PICO_AUDIO_DEVICE must be AC97 or hda")
    vm = screen.VM(str(IMAGE), mem=MEMORY, extra=audio,
                   sock="/tmp/browser-range-vm.sock", snapshot=True)
    results = []
    try:
        time.sleep(6)
        mouse = Mouse(vm)
        mouse.double(145, 215)  # Browser desktop icon
        time.sleep(4)
        home = shot(vm)
        # A real Browser window, not merely an icon selection.
        red, green, blue = home.getpixel((600, 58))
        if not (blue > red + 30 and blue > green + 10):
            raise AssertionError("Browser window did not open")

        def load_video():
            """Navigate afresh and require buffering before genuine new pixels."""
            vm.key("f6")
            vm.typ("http://10.0.2.2:8000/format18.mp4")
            saw_buffering = False
            dark = nonwhite = 0
            for startup_poll in range(60):
                current = shot(vm)
                # An error/start page is nearly white.  The genuine fixture
                # has a substantial dark photographic client.  Cursor pixels
                # are excluded from this band and cannot satisfy the gate.
                video_pixels = list(current.crop((150, 90, 527, 270)).getdata())
                dark = sum(max(p) < 100 for p in video_pixels)
                nonwhite = sum(min(p) < 220 for p in video_pixels)
                real_video = dark >= 10000 and nonwhite >= 20000
                if not real_video:
                    saw_buffering = True
                elif saw_buffering:
                    print("ok: real video client pixels presented after a fresh buffered navigation")
                    return current
                time.sleep(0.5)
            shot(vm, "range-video-start-failure")
            raise AssertionError("Browser did not present newly buffered real video pixels (dark=%d nonwhite=%d)" %
                                 (dark, nonwhite))

        started = load_video()
        started.save(OUT / (PREFIX + "range-video-start.png"))
        colour_start = colour_metrics(started)
        require_real_colour(colour_start, "initial decoded video")
        print("ok: real displayed video colour at start:", colour_start)
        mouse.move(180, 300)
        initial_cursor_frame = shot(vm)
        video_hashes = [digest(initial_cursor_frame, (150, 90, 527, 270))]
        for i in range(16):
            x, y = 180 + i * 20, 300
            mouse.move(x, y)
            # Every case must observe a new decoded client hash.  The cursor
            # travels along y=300 and is excluded from the hashed band.
            for frame_poll in range(30):
                im = shot(vm, "range-video-moving" if i == 5 else None)
                current_hash = digest(im, (150, 90, 527, 270))
                if current_hash != video_hashes[-1]:
                    break
                time.sleep(0.1)
            else:
                raise AssertionError("decoded video stalled before cursor case %d" % i)
            cursor_check(im, x, y, "moving-%02d" % i, results)
            video_hashes.append(current_hash)
        print("ok: 16/16 exact cursor masks, each after a real decoded-client change")

        load_video()  # fresh playback for the pause/resume phase
        vm.key("p")
        time.sleep(0.25)
        paused_a = shot(vm, "range-video-paused")
        time.sleep(0.45)
        paused_b = shot(vm)
        if digest(paused_a, (150, 90, 527, 370)) != digest(paused_b, (150, 90, 527, 370)):
            raise AssertionError("paused video pixels changed")
        vm.key("p")
        time.sleep(1.2)
        resumed = shot(vm, "range-video-resumed")
        if digest(paused_b, (150, 90, 527, 370)) == digest(resumed, (150, 90, 527, 370)):
            raise AssertionError("resume did not advance video")
        colour_resumed = colour_metrics(resumed)
        require_real_colour(colour_resumed, "resumed decoded video")
        print("ok: pause is pixel-stable and resume advances with real colour:", colour_resumed)

        load_video()  # do not run this phase at the end of the clip
        mouse.move(100, 32)
        drag_start = shot(vm)  # reference with the cursor outside the client
        mouse.button(1)
        previous_drag = digest(drag_start, (150, 90, 527, 370))
        for i in range(8):
            mouse.delta(-2, 6)
            dx, dy = -2 * (i + 1), 6 * (i + 1)
            for frame_poll in range(30):
                im = shot(vm, "range-video-window-drag" if i == 6 else None)
                current_drag = digest(im, (150 + dx, 90 + dy, 527 + dx, 370 + dy))
                if current_drag != previous_drag:
                    break
                time.sleep(0.1)
            else:
                raise AssertionError("decoded video stalled during window-drag case %d" % i)
            cursor_check(im, mouse.x, mouse.y, "drag-%02d" % i, results)
            previous_drag = current_drag
        mouse.button(0)
        shot(vm, "range-video-window-drag-released")
        print("ok: 8/8 exact cursor masks during drag, each with a real decoded-client change")

        mouse.move(600, 400)
        time.sleep(14)
        shot(vm, "range-video-finished")
        vm.key("f4")
        time.sleep(1)
        mouse.double(50, 120)  # Files
        time.sleep(2)
        shot(vm, "range-video-no-download")
    finally:
        try:
            vm.mon("quit", 0.1)
            vm.p.wait(timeout=5)
        except Exception:
            vm.kill()

    request_text = REQUESTS.read_text() if REQUESTS.exists() else ""
    ranges = [(int(a), int(b)) for a, b in re.findall(r"Range='bytes=(\d+)-(\d+)'", request_text)]
    whole_get = re.search(r"Range=None", request_text)
    if len(ranges) < 2 or ranges[0][0] != 0 or ranges[0][1] >= 629171 or whole_get:
        raise AssertionError("server did not prove bounded progressive Range playback: %r" % ranges)
    if any(a % 262144 for a, b in ranges):
        raise AssertionError("unaligned production chunk request")
    print("ok: server observed bounded aligned ranges only:", ranges)

    metrics = audio_metrics(WAV)
    if metrics["active_100ms_windows_over_rms_100"] < 80 or metrics["peak_pcm"] < 1000:
        raise AssertionError(AUDIO_DEVICE + " WAV contains no substantial decoded audio: %r" % metrics)
    print("ok: QEMU recorded substantial " + AUDIO_DEVICE + " PCM:", metrics)
    report = {"cursor_cases": results, "range_requests": ranges, "audio": metrics,
              "audio_device": AUDIO_DEVICE,
              "displayed_video_colour": {"start": colour_start, "resumed": colour_resumed},
              "scope": "QEMU target; real displayed chroma, not physical-speaker or physical-NIC evidence"}
    (LOGS / (PREFIX + "browser-range-vm.json")).write_text(json.dumps(report, indent=2) + "\n")
    print("PASS: real target progressive playback, cursor/drag, PCM and bounded requests")


if __name__ == "__main__":
    main()
