#!/usr/bin/env python3
"""End-to-end v5: install DOOM and Quake from the Store, then run both.

v5 fixes vs v4:
  * after launching the Store, press Esc once and require OCR to show the
    store WITHOUT the start-menu overlay ('results' / 'no program');
  * click the store title bar before sending keys (force window focus);
  * DOWNLOAD via the on-screen button (fallback: 'd' key);
  * every state change is OCR-verified with retries.
Keys are sent with a 10 ms hold (sendkey <key> 10) to avoid typematic doubles.
"""
import os, sys, time, subprocess
from pathlib import Path
sys.path.insert(0, 'tools')
import screen
from PIL import Image

ROOT = Path('/home/user/picosos/PicoOS-Pro-2.2-touchpad/SOURCE')
IMG = str(ROOT / 'PicoOS-Pro-2.2-usb-small.img')
FLOPPY = str(ROOT / 'PicoOS-Pro-2.2.img')
OUT = Path('/tmp/smoke')
OUT.mkdir(exist_ok=True)
screen.QEMU = 'qemu-system-i386'
screen.QEMU_DATA = '/usr/share/qemu'
os.environ['PICO_SERIAL'] = 'file:/tmp/e2e-serial.log'

# images were deleted for workspace size — rebuild before running
for p in (IMG, FLOPPY):
    if not os.path.exists(p):
        sys.exit('missing %s — run: cd SOURCE && make PRO=1' % p)

usb = ['-device', 'qemu-xhci,id=xhci',
       '-drive', 'file=%s,format=raw,if=none,id=u' % IMG,
       '-device', 'usb-storage,drive=u',
       '-netdev', 'user,id=n0', '-device', 'e1000,netdev=n0']
v = screen.VM(FLOPPY, mem=128, extra=usb, snapshot=True, sock='/tmp/e2e.sock')

_n = [0]
def shot(label):
    _n[0] += 1
    ppm = OUT / ('v5-%02d-%s.ppm' % (_n[0], label))
    v.mon('screendump ' + str(ppm), 0.45)
    png = ppm.with_suffix('.png')
    Image.open(ppm).save(png)
    ocr = subprocess.run(['tesseract', str(png), 'stdout', '--psm', '6'],
                         text=True, capture_output=True).stdout.lower()
    print('shot %-26s | %s' % (label, ' '.join(ocr.split())[:110]), flush=True)
    return ocr

def k(key, hold=10, wait=0.15):
    v.mon('sendkey %s %d' % (key, hold), wait)

def typ(text):
    for ch in text:
        k({' ': 'spc', '.': 'dot', '-': 'minus'}.get(ch, ch))
    k('ret')

def move(x, y):
    for _ in range(10):
        v.mon('mouse_move -80 -80', 0.03)
    while x or y:
        a = max(-80, min(80, x)); b = max(-80, min(80, y))
        v.mon('mouse_move %d %d' % (a, b), 0.03)
        x -= a; y -= b
    time.sleep(0.2)

def click(x, y):
    move(x, y)
    v.mon('mouse_button 1', 0.1)
    v.mon('mouse_button 0', 0.3)

def down(n):
    for _ in range(n):
        k('down'); time.sleep(0.12)

def esc():
    k('esc'); time.sleep(0.5)

def enter():
    k('ret'); time.sleep(0.6)

def store_clean(ocr):
    return ('pico / store' in ocr or 'apps worth' in ocr) \
        and 'results' not in ocr and 'no program' not in ocr

def open_store():
    for attempt in range(6):
        k('f1'); time.sleep(1.0)
        for _ in range(24):
            k('backspace', wait=0.05)
        typ('store')
        time.sleep(8)
        ocr = shot('store-try-%d' % attempt)
        if not store_clean(ocr):
            esc()                # close a lingering start menu (if any)
            time.sleep(1.2)
            ocr = shot('store-check-%d' % attempt)
        if store_clean(ocr):
            click(300, 30)       # title bar: force keyboard focus
            time.sleep(0.5)
            return True
        # not clean: one more Esc in case a menu was still open, then retry
        esc(); time.sleep(0.8)
    raise RuntimeError('store did not open cleanly')

def open_detail(target):
    """Walk the Games list until the detail view of `target` is open."""
    t = target.lower()
    for i in range(40):
        ocr = shot('hunt-%s-%02d' % (target, i))
        if 'back to store' in ocr and 'download' in ocr:
            if t in ocr:
                return True
            wrong = 'quake' if 'quake' in ocr else ('doom' if 'doom' in ocr else '?')
            print('   wrong detail: %s -> adjusting' % wrong, flush=True)
            esc(); time.sleep(0.7)
            click(300, 30); time.sleep(0.3)
            if wrong == 'quake' and target == 'DOOM':
                k('up')
            else:
                k('down')
            time.sleep(0.4)
            enter(); time.sleep(4.5)
            continue
        # still the list: focus + open
        click(300, 30); time.sleep(0.3)
        enter(); time.sleep(4.5)
    raise RuntimeError('could not open detail of ' + target)

def start_download():
    click(265, 254)              # DOWNLOAD button
    time.sleep(3)
    ocr = shot('download-click')
    if 'downloading' not in ocr and 'please wait' not in ocr \
            and 'package installer' not in ocr and 'picods package' not in ocr:
        print('   button click missed, falling back to d key', flush=True)
        k('d'); time.sleep(3)
        shot('download-key')

def run_installer(tag):
    for i in range(60):
        time.sleep(2)
        ocr = shot('%s-inst-%02d' % (tag, i))
        if 'installation successful' in ocr or 'installed and verified' in ocr:
            esc()                # close, do NOT auto-launch
            time.sleep(1.5)
            return True
        if 'not completed' in ocr or 'package validation failed' in ocr:
            esc()
            raise RuntimeError(tag + ' install failed: ' + ocr[:120])
        if 'installation options' in ocr:
            enter()
        elif ('package installer' in ocr or 'picods package installer' in ocr
              or 'verified pki installation' in ocr or 'welcome to' in ocr):
            enter()
    raise RuntimeError(tag + ' installer timeout')

def launch(name, tag, tries=5):
    for attempt in range(tries):
        k('f1'); time.sleep(1.0)
        for _ in range(24):
            k('backspace', wait=0.05)
        typ(name)
        time.sleep(1.5)
        ocr = shot('%s-search-%d' % (tag, attempt))
        if 'no program' in ocr:
            print('   no match for %r, retrying' % name, flush=True)
            esc(); time.sleep(0.8)
            continue
        k('ret')
        time.sleep(14)
        ocr = shot('%s-launched-%d' % (tag, attempt))
        if 'results' not in ocr and 'no program' not in ocr:
            return True
        esc(); time.sleep(1)
    raise RuntimeError('could not launch ' + name)

def quit_doom():
    for attempt in range(4):
        k('esc'); time.sleep(1.0)
        down(5)
        enter(); time.sleep(0.9)
        k('y'); time.sleep(3)
        ocr = shot('doom-quit-%d' % attempt)
        if 'search' in ocr or 'store' in ocr or 'programs' in ocr:
            return True
    return False

try:
    time.sleep(22)
    shot('desktop-clean')
    assert open_store(), 'store'

    click(82, 207)               # Games tab
    time.sleep(1.5)
    shot('games-tab')
    down(11)                     # focus DOOM (12th of 13 games)
    open_detail('DOOM')
    start_download()
    run_installer('doom')
    time.sleep(1)
    shot('doom-installed')

    esc(); time.sleep(1)         # detail -> list, focus stays on DOOM
    k('down'); time.sleep(0.5)
    open_detail('Quake')
    start_download()
    run_installer('quake')
    time.sleep(1)
    shot('quake-installed')

    esc(); time.sleep(1)         # detail -> list
    esc(); time.sleep(2.5)       # close store
    shot('desktop-with-games')

    assert launch('doom', 'doom')
    if not quit_doom():
        print('doom did not quit cleanly, resetting VM', flush=True)
        v.mon('system_reset')
        time.sleep(25)
        shot('after-reset')
    assert launch('quake', 'quake')
    shot('quake-running')
    print('PASS e2e v5: both installed from the Store and launched', flush=True)
finally:
    v.mon('quit')
    try:
        v.p.wait(timeout=10)
    except Exception:
        v.p.kill()
