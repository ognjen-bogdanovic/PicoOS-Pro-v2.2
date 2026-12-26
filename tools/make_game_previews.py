#!/usr/bin/env python3
"""Build the Store preview thumbnails (.pss) for DOOM and Quake.

DOOM uses the shipped in-game screenshots; Quake composes its previews from
the real Quake art inside quake-pak0.pak (the conback Q plaque and the main
menu drawn over it), so no emulator run is needed.  Output matches the
existing previews exactly: PSS1 + 160x96 bytes quantised to the shared
176-colour palette (CGA 0..15, cube 80..175, greys 176..199, hues 216..255),
the same palette tools/make_store_previews.py uses.

Usage: python3 tools/make_game_previews.py   (writes dist/*.pss)
"""
from pathlib import Path
import struct
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
DIST = ROOT / "dist"
W, H = 160, 96


def palette():
    """(index, rgb) pairs -- identical to make_store_previews.py."""
    pal = []
    cga = [(0, 0, 0), (0, 0, 170), (0, 170, 0), (0, 170, 170),
           (170, 0, 0), (170, 0, 170), (170, 85, 0), (170, 170, 170),
           (85, 85, 85), (85, 85, 255), (85, 255, 85), (85, 255, 255),
           (255, 85, 85), (255, 85, 255), (255, 255, 85), (255, 255, 255)]
    for i, c in enumerate(cga):
        pal.append((i, c))
    for r in range(4):
        for g in range(6):
            for b in range(4):
                pal.append((80 + (r * 6 + g) * 4 + b, (r * 85, g * 51, b * 85)))
    for i in range(24):
        v = i * 255 // 23
        pal.append((176 + i, (v, v, v)))
    hues = [(255, 70, 60), (70, 220, 90), (70, 130, 255),
            (255, 210, 60), (230, 230, 245)]
    for h, base in enumerate(hues):
        for s in range(8):
            f = 30 + s * 100 / 7
            pal.append((216 + h * 8 + s, tuple(v * f // 130 for v in base)))
    return pal


PAL = palette()
IDS = np.array([i for i, _ in PAL], dtype=np.uint8)
COLS = np.array([c for _, c in PAL], dtype=np.int32)
WEIGHT = np.array([3, 6, 2], dtype=np.int32)


def quantize(im):
    im = im.convert("RGB").resize((W, H), Image.Resampling.LANCZOS)
    pix = np.asarray(im, dtype=np.int32).reshape(-1, 3)
    out = []
    for part in np.array_split(pix, 32):
        diff = part[:, None, :] - COLS[None, :, :]
        dist = (diff * diff * WEIGHT).sum(axis=2)
        out.extend(IDS[dist.argmin(axis=1)].tolist())
    return bytes(out)


def write_pss(path, rgb_bytes):
    data = b"PSS1" + bytes([W, H]) + rgb_bytes
    path.write_bytes(data)
    print(f"{path}: {len(data)} bytes")


def centre_crop_53(im):
    """Crop to the 160:96 (=5:3) aspect, centred."""
    w, h = im.size
    if w * 3 >= h * 5:
        nw = h * 5 // 3
        x = (w - nw) // 2
        im = im.crop((x, 0, x + nw, h))
    else:
        nh = w * 3 // 5
        y = (h - nh) // 2
        im = im.crop((0, y, w, y + nh))
    return im


def doom_previews():
    shots = ["screenshots/f_usb_doom.png", "screenshots/f_iso_doom.png"]
    for i, s in enumerate(shots, 1):
        im = centre_crop_53(Image.open(ROOT / s))
        write_pss(DIST / f"doom{i}.pss", quantize(im))


def pak_files():
    b = (ROOT / "quake-pak0.pak").read_bytes()
    _, directory, size = struct.unpack_from("<4sII", b)
    files = {}
    for i in range(size // 64):
        name, off, ln = struct.unpack_from("<56sII", b, directory + i * 64)
        files[name.split(b"\0")[0].decode("ascii")] = b[off:off + ln]
    return files


def qpic(files, name):
    d = files[name]
    w, h = struct.unpack_from("<II", d)
    idx = np.frombuffer(d, dtype=np.uint8, offset=8).reshape(h, w)
    pal = np.frombuffer(files["gfx/palette.lmp"], dtype=np.uint8).reshape(256, 3)
    return pal[idx]


def quake_previews():
    files = pak_files()
    title = qpic(files, "gfx/conback.lmp")            # the Q plaque
    menu = qpic(files, "gfx/mainmenu.lmp")            # menu item strip
    # The real Quake main menu: menu items centred over the conback art.
    with_menu = title.copy()
    mh, mw = menu.shape[:2]
    y, x = (200 - mh) // 2, (320 - mw) // 2
    with_menu[y:y + mh, x:x + mw] = menu
    write_pss(DIST / "quake1.pss", quantize(Image.fromarray(title)))
    write_pss(DIST / "quake2.pss", quantize(Image.fromarray(with_menu)))


def main():
    DIST.mkdir(exist_ok=True)
    doom_previews()
    quake_previews()


if __name__ == "__main__":
    main()
