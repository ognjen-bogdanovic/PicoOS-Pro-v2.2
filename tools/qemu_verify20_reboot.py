#!/usr/bin/env python3
import os,sys,time,subprocess
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
r=Path('/home/user/.cache/pico21');screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu';os.environ['PICO_SERIAL']='file:'+str(r/'verify-serial.log')
x=['-boot','a','-device','qemu-xhci,id=xhci','-drive',f'file={r}/all20-usb.img,format=raw,if=none,id=u','-device','usb-storage,drive=u'];v=screen.VM(str(r/'verify-boot.img'),mem=128,extra=x,snapshot=True,sock='/tmp/pico-verify20.sock')
try:
 time.sleep(20);v.key('f1');v.typ('verify20');time.sleep(4);p=r/'verify20.ppm';v.mon('screendump '+str(p));png=Path('validation/store-20-development/online21/reboot-verify20.png');Image.open(p).save(png);t=subprocess.run(['tesseract',str(png),'stdout','--psm','6'],capture_output=True,text=True).stdout;print(t)
 if '20 products' not in t.lower() or 'pass' not in t.lower():raise RuntimeError('20-product post-reboot verification failed')
 print('PASS: 20 installed executables and their icon choices read from the USB after reboot (BIOS QEMU).')
finally:v.mon('quit');v.p.wait(timeout=10)
