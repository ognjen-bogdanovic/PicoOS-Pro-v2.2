#!/usr/bin/env python3
"""Live YouTube watch-page playback in the real PicoOS Browser under QEMU.

This is not a download test and not physical-hardware evidence.  It requires
real changing video pixels, displayed chroma, decoded PCM and Browser recovery
without rebooting.  External YouTube availability remains a test prerequisite.
"""
import hashlib
import json
import os
import sys
import time
import wave
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import screen

OUT = ROOT / "validation" / "screenshots"
LOGS = ROOT / "validation" / "logs"
OUT.mkdir(parents=True, exist_ok=True)
LOGS.mkdir(parents=True, exist_ok=True)
PREFIX = os.environ.get("PICO_EVIDENCE_PREFIX", "round4-")
URL = os.environ.get("YOUTUBE_TEST_URL", "https://www.youtube.com/watch?v=jNQXAC9IVRw")
WAV = Path(os.environ.get("PICO_AUDIO_WAV", "/tmp/browser-youtube-live.wav"))
SERIAL = Path(os.environ.get("PICO_SERIAL_PATH", "/tmp/browser-youtube-live.serial"))
BOX = (150, 90, 527, 270)


class Mouse:
    def __init__(self, vm):
        self.vm = vm
        self.x = self.y = 0
        self.delta(-800, -800)
        self.x = self.y = 0

    def delta(self, dx, dy):
        while dx or dy:
            sx, sy = max(-80, min(80, dx)), max(-80, min(80, dy))
            self.vm.mon("mouse_move %d %d" % (sx, sy), 0.04)
            self.x += sx; self.y += sy
            dx -= sx; dy -= sy

    def move(self, x, y):
        self.delta(x - self.x, y - self.y)
        time.sleep(0.08)

    def double(self, x, y):
        self.move(x, y)
        for _ in range(2):
            self.vm.mon("mouse_button 1", 0.08)
            self.vm.mon("mouse_button 0", 0.08)


def shot(vm, name=None):
    path = Path("/tmp/browser-youtube-live.ppm")
    vm.mon("screendump " + str(path), 0.12)
    im = Image.open(path).convert("RGB")
    if name:
        im.save(OUT / (PREFIX + name + ".png"))
    return im


def digest(im):
    return hashlib.sha256(im.crop(BOX).tobytes()).hexdigest()


def real_video(im):
    pixels = list(im.crop(BOX).getdata())
    dark = sum(max(p) < 100 for p in pixels)
    nonwhite = sum(min(p) < 220 for p in pixels)
    return dark >= 10000 and nonwhite >= 20000


def colour(im):
    rgb = np.asarray(im.crop(BOX), dtype=np.int16)
    spread = rgb.max(axis=2) - rgb.min(axis=2)
    return {"chromatic_pixels_spread_over_24": int((spread > 24).sum()),
            "mean_rgb_spread": float(spread.mean()),
            "unique_rgb_colours": int(len(np.unique(rgb.reshape(-1, 3), axis=0)))}


def audio_metrics(path):
    with wave.open(str(path), "rb") as w:
        channels, width, rate, frames = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(frames)
    if width != 2 or channels not in (1, 2):
        raise AssertionError("unexpected QEMU WAV format")
    samples = np.frombuffer(raw, dtype="<i2").astype(np.float64)
    if channels == 2:
        samples = samples.reshape(-1, 2).mean(axis=1)
    window = max(1, rate // 10)
    rms = [float(np.sqrt(np.mean(samples[at:at + window] ** 2)))
           for at in range(0, len(samples), window) if len(samples[at:at + window])]
    return {"sample_rate": rate, "channels": channels,
            "duration_seconds": len(samples) / rate,
            "active_100ms_windows_over_rms_100": sum(v > 100 for v in rms),
            "peak_pcm": int(np.max(np.abs(samples))) if len(samples) else 0,
            "rms_max": max(rms) if rms else 0}


def main():
    for path in (WAV, SERIAL):
        try: path.unlink()
        except FileNotFoundError: pass
    os.environ["PICO_SERIAL"] = "file:" + str(SERIAL)
    audio = ["-audiodev", "wav,id=audio0,path=" + str(WAV),
             "-device", "intel-hda", "-device", "hda-output,audiodev=audio0"]
    vm = screen.VM(str(ROOT / "PicoOS-Pro-2.2.img"), mem=32, extra=audio,
                   sock="/tmp/browser-youtube-live.sock", snapshot=True)
    started_at = time.time()
    try:
        time.sleep(6)
        mouse = Mouse(vm)
        mouse.double(145, 215)
        time.sleep(4)
        vm.key("f6")
        vm.typ(URL)
        deadline = time.time() + int(os.environ.get("YOUTUBE_TIMEOUT", "100"))
        previous = None
        first = None
        while time.time() < deadline:
            im = shot(vm)
            current = digest(im) if real_video(im) else None
            if current and previous and current != previous:
                first = im
                break
            previous = current
            time.sleep(0.5)
        if first is None:
            shot(vm, "youtube-live-start-FAIL")
            raise AssertionError("live watch page did not present changing real video pixels")
        first.save(OUT / (PREFIX + "youtube-live-start.png"))
        startup_seconds = time.time() - started_at
        start_metrics = colour(first)
        if (start_metrics["chromatic_pixels_spread_over_24"] < 1000 or
                start_metrics["mean_rgb_spread"] < 4 or start_metrics["unique_rgb_colours"] < 40):
            raise AssertionError("live video lacks displayed colour: %r" % start_metrics)
        print("ok: live YouTube decoded video and colour after %.1f seconds: %r" %
              (startup_seconds, start_metrics), flush=True)

        hashes = [digest(first)]
        longest_same = run = 0
        sample_start = time.time()
        while time.time() - sample_start < 17:
            time.sleep(0.45)
            im = shot(vm, "youtube-live-middle" if time.time() - sample_start > 8 and
                        not (OUT / (PREFIX + "youtube-live-middle.png")).exists() else None)
            h = digest(im)
            if h == hashes[-1]:
                run += 1
                longest_same = max(longest_same, run)
            else:
                run = 0
                hashes.append(h)
        distinct = len(set(hashes))
        unchanged_seconds = longest_same * 0.57  # sleep + approximate screendump interval
        if distinct < 8 or unchanged_seconds >= 6.0:
            shot(vm, "youtube-live-stall-FAIL")
            raise AssertionError("live video stalled or stopped: distinct=%d longest=%.1fs" %
                                 (distinct, unchanged_seconds))
        print("ok: live playback changed throughout the observation window; longest identical interval %.1fs" %
              unchanged_seconds, flush=True)
        shot(vm, "youtube-live-final")
        vm.key("f4")
        time.sleep(1)
        mouse.double(145, 215)
        time.sleep(3)
        reopened = shot(vm, "youtube-live-browser-reopened")
        r, g, b = reopened.getpixel((600, 58))
        if not (b > r + 30 and b > g + 10):
            raise AssertionError("Browser did not recover without restarting the PC")
    finally:
        try:
            vm.mon("quit", 0.1); vm.p.wait(timeout=5)
        except Exception:
            vm.kill()
    pcm = audio_metrics(WAV)
    if pcm["active_100ms_windows_over_rms_100"] < 60 or pcm["peak_pcm"] < 1000:
        raise AssertionError("live YouTube produced no substantial decoded HDA PCM: %r" % pcm)
    serial = SERIAL.read_text(errors="replace") if SERIAL.exists() else ""
    fatal = [s for s in ("page fault", "general protection", "kernel panic") if s in serial.lower()]
    if fatal:
        raise AssertionError("kernel fault in live run: %r" % fatal)
    report = {"result": "PASS", "url": URL, "startup_seconds": startup_seconds,
              "observation_seconds": 17, "distinct_video_samples": distinct,
              "longest_identical_video_interval_seconds_approx": unchanged_seconds,
              "displayed_video_colour": start_metrics, "emulated_hda_audio": pcm,
              "browser_reopened_without_pc_restart": True,
              "scope": "live external service in QEMU; not physical GPU audio, NIC or smoothness evidence"}
    (LOGS / (PREFIX + "browser-youtube-live.json")).write_text(json.dumps(report, indent=2) + "\n")
    print("PASS: live YouTube watch-page A/V and Browser recovery; QEMU HDA PCM: %r" % pcm, flush=True)


if __name__ == "__main__":
    main()
