#!/usr/bin/env python3
import os,sys,time,subprocess
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
r=Path('/home/user/.cache/pico21');screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu';os.environ['PICO_SERIAL']='file:'+str(r/'migration-serial.log')
x=['-boot','a','-device','qemu-xhci,id=xhci','-drive',f'file={r}/migrated-quake.img,format=raw,if=none,id=u','-device','usb-storage,drive=u'];v=screen.VM(str(r/'migration-boot.img'),mem=128,extra=x,snapshot=True,sock='/tmp/pico-migration.sock')
try:
 time.sleep(19);v.key('f1');v.typ('slides');time.sleep(7);p=r/'migration.ppm';v.mon('screendump '+str(p));png=Path('validation/store-20-development/migration-slides.png');Image.open(p).save(png);t=subprocess.run(['tesseract',str(png),'stdout','--psm','6'],capture_output=True,text=True).stdout;print(t)
 if 'SLIDES' not in t.upper():raise RuntimeError('Installed app did not open after migration')
 print('PASS: migrated persisted Slides opens from copied USB image in BIOS QEMU; no real hardware tested')
finally:v.mon('quit');v.p.wait(timeout=10)
