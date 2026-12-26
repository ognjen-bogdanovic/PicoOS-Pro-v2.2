#!/usr/bin/env python3
import os,sys,time,subprocess
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
r=Path('/home/user/.cache/pico21');screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu';os.environ['PICO_SERIAL']='file:'+str(r/'categories-serial.log')
x=['-boot','a','-device','qemu-xhci,id=xhci','-drive',f'file={r}/fresh/PicoOS-Pro-2.2-usb-small.img,format=raw,if=none,id=u','-device','usb-storage,drive=u','-netdev','user,id=n0','-device','e1000,netdev=n0'];v=screen.VM('PicoOS-Pro-2.2.img',mem=128,extra=x,snapshot=True,sock='/tmp/pico-categories.sock')
def move(x,y):
 for dx,dy in [(-80,-80)]*10: v.mon('mouse_move %d %d'%(dx,dy),.03)
 while x or y:
  a=max(-80,min(80,x));b=max(-80,min(80,y));v.mon('mouse_move %d %d'%(a,b),.03);x-=a;y-=b
 time.sleep(.2)
def click(x,y):move(x,y);v.mon('mouse_button 1',.1);v.mon('mouse_button 0',.3)
def grab(label):
 p=r/(label+'.ppm');v.mon('screendump '+str(p));png=Path('validation/store-20-development/online21')/(label+'.png');Image.open(p).save(png);s=subprocess.run(['tesseract',str(png),'stdout','--psm','6'],text=True,capture_output=True).stdout;print(label,repr(s),flush=True);return s.lower()
try:
 time.sleep(20);v.key('f1');v.typ('store');time.sleep(15)
 click(82,207);time.sleep(1);a=grab('category-games');v.key('down');time.sleep(.5);b=grab('category-games-flight')
 click(82,247);time.sleep(1);c=grab('category-apps')
 if 'minesweeper' not in a or 'pico flight' not in b or 'pico slides' not in c: raise RuntimeError('Store category UI content did not match')
 print('PASS actual mouse category selection + keyboard navigation in BIOS QEMU',flush=True)
finally:v.mon('quit');v.p.wait(timeout=10)
