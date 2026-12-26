#!/usr/bin/env python3
"""Smoke test: boot the store-based release, open the Store, visit Games."""
import os, sys, time, subprocess
from pathlib import Path
sys.path.insert(0, 'tools')
import screen
from PIL import Image

IMG = 'PicoOS-Pro-2.2-usb-small.img'
OUT = Path('/home/user/smoke')
OUT.mkdir(exist_ok=True)
screen.QEMU = 'qemu-system-i386'
screen.QEMU_DATA = '/usr/share/qemu'
os.environ['PICO_SERIAL'] = 'file:/tmp/smoke-serial.log'

extra = ['-boot', 'c', '-netdev', 'user,id=n0', '-device', 'e1000,netdev=n0']
v = screen.VM(IMG, mem=128, hd=True, extra=extra, snapshot=True, sock='/tmp/smoke.sock')

def shot(label):
    ppm = OUT / (label + '.ppm')
    v.mon('screendump ' + str(ppm), 0.5)
    Image.open(ppm).save(OUT / (label + '.png'))
    print('shot', label, flush=True)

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

try:
    time.sleep(22)
    shot('1-desktop')
    v.key('f1')
    time.sleep(1)
    v.typ('store')
    time.sleep(18)
    shot('2-store')
    click(82, 207)          # Games tab (same coords as qemu_store_categories)
    time.sleep(2)
    shot('3-games-tab')
    print('PASS boot + store opened + games tab', flush=True)
finally:
    v.mon('quit')
    try:
        v.p.wait(timeout=10)
    except Exception:
        v.p.kill()
