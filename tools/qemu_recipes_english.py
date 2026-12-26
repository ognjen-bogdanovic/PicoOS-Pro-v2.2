#!/usr/bin/env python3
import os,sys,time,subprocess
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
r=Path('/home/user/.cache/iconfix');o=Path('validation/store-20-development/screenshots');screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu';os.environ['PICO_SERIAL']='file:'+str(r/'recipes-serial.log');v=screen.VM(str(r/'recipes-boot.img'),mem=128,extra=['-boot','a'],snapshot=True,sock='/tmp/pico-recipes-en.sock')
def shot(n):
 p=r/f'recipes{n}.ppm';v.mon('screendump '+str(p));png=o/f'recipes{n}.png';Image.open(p).save(png);txt=subprocess.run(['tesseract',str(png),'stdout','--psm','6'],capture_output=True,text=True).stdout;print(txt,flush=True);return txt.lower()
try:
 time.sleep(20);v.key('f1');v.typ('recipes');time.sleep(2);a=shot(1);v.key('ret');time.sleep(2);b=shot(2)
 if 'recipes' not in a or 'search' not in a or ('ingredients' not in b and 'method' not in b):raise RuntimeError('English UI missing')
 print('PASS: English recipe list and detail in BIOS QEMU')
finally:v.mon('quit');v.p.wait(timeout=10)
