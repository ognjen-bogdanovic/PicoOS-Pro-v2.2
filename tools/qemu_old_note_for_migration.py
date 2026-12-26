#!/usr/bin/env python3
import os,sys,time,subprocess
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
r=Path('/home/user/.cache/pico21');screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu';os.environ['PICO_SERIAL']='file:'+str(r/'old-note-serial.log')
x=['-boot','a','-device','qemu-xhci,id=xhci','-drive',f'file={r}/old-quake.img,format=raw,if=none,id=u','-device','usb-storage,drive=u'];v=screen.VM(str(r/'old-floppy.img'),mem=128,extra=x,snapshot=False,sock='/tmp/pico-oldnote.sock')
try:
 time.sleep(19);v.key('f1');v.typ('note');time.sleep(3)
 # typed independently, no trailing Return, save via Ctrl+S
 for k in ['m','i','g','r','a','t','i','o','n','spc','n','o','t','e'] :v.key(k)
 v.key('ctrl-s');time.sleep(3);p=r/'old-note.ppm';v.mon('screendump '+str(p));png=Path('validation/store-20-development/old-note-saved.png');Image.open(p).save(png);t=subprocess.run(['tesseract',str(png),'stdout','--psm','6'],capture_output=True,text=True).stdout;print(t)
 if 'Saved Note' not in t or 'migration note' not in t.lower():raise RuntimeError('Old note not saved')
 print('PASS: old Store release wrote Note.txt in its USB image')
finally:v.mon('quit');v.p.wait(timeout=10)
