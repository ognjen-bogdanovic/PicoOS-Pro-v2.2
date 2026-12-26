#!/usr/bin/env python3
import os,sys,time,subprocess
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
r=Path('/home/user/.cache/pico21');screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu';os.environ['PICO_SERIAL']='file:'+str(r/'new-note-serial.log')
x=['-boot','a','-device','qemu-xhci,id=xhci','-drive',f'file={r}/old-to-new.img,format=raw,if=none,id=u','-device','usb-storage,drive=u'];v=screen.VM(str(r/'migration-boot.img'),mem=128,extra=x,snapshot=True,sock='/tmp/pico-newnote.sock')
try:
 time.sleep(19);v.key('f1');v.typ('note');time.sleep(4);p=r/'new-note.ppm';v.mon('screendump '+str(p));png=Path('validation/store-20-development/migrated-note.png');Image.open(p).save(png);t=subprocess.run(['tesseract',str(png),'stdout','--psm','6'],capture_output=True,text=True).stdout;print(t)
 if 'migration note' not in t.lower():raise RuntimeError('New Note did not open saved old text')
 print('PASS: new BIOS QEMU boots with migrated old-release USB data and opens old Note.txt')
finally:v.mon('quit');v.p.wait(timeout=10)
