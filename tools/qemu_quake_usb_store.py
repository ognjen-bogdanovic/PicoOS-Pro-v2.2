#!/usr/bin/env python3
"""Boot new hybrid/Quake image directly as disposable xHCI USB; install first app."""
import sys,os,time,subprocess,struct,zlib
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
r=Path('/home/user/.cache/pico21');screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu';os.environ['PICO_SERIAL']='file:'+str(r/'direct-usb.log')
x=['-boot','c','-device','qemu-xhci,id=xhci','-drive',f'file={r}/bootquake-test.img,format=raw,if=none,id=u','-device','usb-storage,drive=u,bootindex=1','-netdev','user,id=n0','-device','e1000,netdev=n0'];v=screen.VM('PicoOS-Pro-2.2.img',mem=128,extra=x,snapshot=False,sock='/tmp/pico-usb-direct.sock')
def wait(needle,label,timeout=80):
 end=time.time()+timeout
 while time.time()<end:
  time.sleep(2);p=r/'direct.ppm';v.mon('screendump '+str(p),.1);img=r/'direct.png';Image.open(p).save(img);s=subprocess.run(['tesseract',str(img),'stdout','--psm','6'],capture_output=True,text=True).stdout.lower()
  if needle in s:
   import shutil;shutil.copyfile(img,Path('validation/store-20-development/online21')/(label+'.png'));return
 raise RuntimeError(label+' missing '+needle+' OCR '+s)
try:
 time.sleep(35);v.key('f1');v.typ('store');wait('catalog verified','direct-boot-store');v.key('down');v.key('ret');wait('for screenshots and about','direct-boot-detail');v.key('d');wait('welcome to the installation wizard','direct-boot-installer');v.key('ret');wait('installation options','direct-boot-options');v.key('spc');v.key('ret');wait('installation successful','direct-boot-finished');print('PASS: booted direct BIOS USB Quake image, downloaded Slides and installed without icon',flush=True)
finally:v.mon('quit');v.p.wait(timeout=10)
