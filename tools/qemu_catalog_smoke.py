#!/usr/bin/env python3
"""Interactive smoke against TEMPORARILY public concept; disposable USB only."""
import os,sys,time,subprocess
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
root=Path('/home/user/.cache/pico21');root.mkdir(parents=True,exist_ok=True)
os.environ['PICO_SERIAL']='file:'+str(root/'serial.log');screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu'
extra=['-boot','a','-device','qemu-xhci,id=xhci','-drive',f'file={root}/test-usb.img,format=raw,if=none,id=usb','-device','usb-storage,drive=usb','-netdev','user,id=n0','-device','e1000,netdev=n0']
v=screen.VM('PicoOS-Pro-2.2.img',mem=128,extra=extra,snapshot=False,sock='/tmp/pico21.sock')
def shot(name):
 ppm=root/(name+'.ppm');v.mon('screendump '+str(ppm));Image.open(ppm).save(root/(name+'.png'))
 t=subprocess.run(['tesseract',str(root/(name+'.png')),'stdout','--psm','6'],capture_output=True,text=True).stdout
 print(name,repr(t),flush=True)
try:
 time.sleep(19);v.key('f1');v.typ('store');time.sleep(16);shot('store');v.key('down');v.key('ret');time.sleep(15);shot('detail');v.key('d');time.sleep(15);shot('installer');v.key('ret');time.sleep(1);shot('option');v.key('ret');time.sleep(15);shot('finish');v.key('esc');time.sleep(2);v.mon('quit');v.p.wait(timeout=10)
except:
 v.mon('quit');raise
