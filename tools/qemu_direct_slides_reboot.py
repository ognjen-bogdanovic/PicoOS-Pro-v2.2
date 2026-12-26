#!/usr/bin/env python3
import os,sys,time,subprocess
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
r=Path('/home/user/.cache/pico21');screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu';os.environ['PICO_SERIAL']='file:'+str(r/'direct-reboot.log')
x=['-boot','c','-device','qemu-xhci,id=xhci','-drive',f'file={r}/bootquake-test.img,format=raw,if=none,id=u','-device','usb-storage,drive=u,bootindex=1'];v=screen.VM('PicoOS-Pro-2.2.img',mem=128,extra=x,snapshot=True,sock='/tmp/pico-direct-reboot.sock')
try:
 time.sleep(35);v.key('f1');v.typ('slides');time.sleep(4);p=r/'direct-reboot.ppm';v.mon('screendump '+str(p));png=Path('validation/store-20-development/online21/direct-boot-slides-reboot.png');Image.open(p).save(png);t=subprocess.run(['tesseract',str(png),'stdout','--psm','6'],capture_output=True,text=True).stdout;print(t)
 if 'PICO SLIDES' not in t.upper():raise RuntimeError('Slides did not open after reboot')
 print('PASS: app launched from same directly booted USB image after reboot')
finally:v.mon('quit');v.p.wait(timeout=10)
