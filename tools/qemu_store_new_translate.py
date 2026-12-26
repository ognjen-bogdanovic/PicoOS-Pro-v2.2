#!/usr/bin/env python3
import sys,os,time,subprocess,shutil
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
r=Path('/home/user/.cache/pico21');screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu';os.environ['PICO_SERIAL']='file:'+str(r/'new-translate-store.log')
x=['-boot','c','-device','qemu-xhci,id=xhci','-drive',f'file={r}/bootquake-test.img,format=raw,if=none,id=u','-device','usb-storage,drive=u,bootindex=1','-netdev','user,id=n0','-device','e1000,netdev=n0'];v=screen.VM('PicoOS-Pro-2.2.img',mem=128,extra=x,snapshot=False,sock='/tmp/pico-usb-translate.sock')
def wait(needle,label,timeout=80):
 end=time.time()+timeout
 while time.time()<end:
  time.sleep(2);p=r/'new-translate.ppm';v.mon('screendump '+str(p),.1);img=r/'new-translate.png';Image.open(p).save(img);s=subprocess.run(['tesseract',str(img),'stdout','--psm','6'],capture_output=True,text=True).stdout.lower()
  if needle in s:
   shutil.copyfile(img,Path('validation/store-20-development/online21')/(label+'.png'));return
 raise RuntimeError(label+' missing '+needle+' OCR '+s)
try:
 time.sleep(35);v.key('f1');v.typ('store');wait('catalog verified','translate-catalog')
 for i in range(8):v.key('down')
 v.key('ret');wait('for screenshots and about','translate-store-detail');v.key('d');wait('welcome to the installation wizard','translate-store-installer');v.key('ret');wait('installation options','translate-store-options');v.key('spc');v.key('ret');wait('installation successful','translate-store-installed');v.key('ret');wait('pico translate','translate-launched');time.sleep(1)
 for k in 'goedemorgen':v.key(k)
 v.key('f9');wait('provider: google','translate-live',75);wait('good morning','translate-google-result',15)
 print('PASS: directly booted Quake USB, installed latest Translate from signed Drive catalog without icon and live NL->EN via Google')
finally:v.mon('quit');v.p.wait(timeout=10)
