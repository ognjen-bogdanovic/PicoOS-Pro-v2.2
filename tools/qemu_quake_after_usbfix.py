#!/usr/bin/env python3
import os,sys,time,subprocess
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
r=Path('/home/user/.cache/pico21');screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu';os.environ['PICO_SERIAL']='file:'+str(r/'quake-new-serial.log')
x=['-boot','a','-device','qemu-xhci,id=xhci','-drive',f'file={r}/quake-test.img,format=raw,if=none,id=u','-device','usb-storage,drive=u'];v=screen.VM(str(r/'quake-boot.img'),mem=128,extra=x,snapshot=True,sock='/tmp/pico-quake-new.sock')
def snap(n):
 p=r/(n+'.ppm');v.mon('screendump '+str(p));png=Path('validation/store-20-development')/(n+'.png');Image.open(p).save(png);t=subprocess.run(['tesseract',str(png),'stdout','--psm','6'],capture_output=True,text=True).stdout;print(n,repr(t),flush=True);return t
try:
 time.sleep(30);v.key('f1');v.typ('quake');time.sleep(40);t=snap('quake-after-usbfix');print('SERIAL', (r/'quake-new-serial.log').read_text(errors='replace')[-1200:],flush=True)
finally:v.mon('quit');v.p.wait(timeout=10)
