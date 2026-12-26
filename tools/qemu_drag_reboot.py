#!/usr/bin/env python3
import os,sys,time,shutil
from pathlib import Path
from PIL import Image,ImageChops
sys.path.insert(0,'tools');import screen
r=Path('/home/user/.cache/iconfix');o=Path('validation/iconfix');o.mkdir(parents=True,exist_ok=True)
screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu';os.environ['PICO_SERIAL']='file:'+str(r/'drag-serial.log')
def start():
 x=['-boot','c','-device','qemu-xhci,id=xhci','-drive',f'file={r}/dragtest.img,format=raw,if=none,id=u','-device','usb-storage,drive=u,bootindex=1'];return screen.VM('PicoOS-Pro-2.2.img',mem=128,extra=x,snapshot=False,sock='/tmp/pico-drag.sock')
def snap(v,n):
 p=r/(n+'.ppm');v.mon('screendump '+str(p));Image.open(p).save(o/(n+'.png'));print(n,Image.open(p).size,flush=True)
def mv(v,dx,dy):
 while dx or dy:
  a=max(-40,min(40,dx));b=max(-40,min(40,dy));v.mon(f'mouse_move {a} {b}',.06);dx-=a;dy-=b
try:
 v=start();time.sleep(30);snap(v,'initial')
 # Pointer starts in centre: send far top-left, then the icon This PC.
 mv(v,-1200,-1200);mv(v,42,30);v.mon('mouse_button 1',.2);mv(v,280,210);v.mon('mouse_button 0',1.5);snap(v,'dragged')
 # Open an unrelated window, drag another visible icon while it is open.
 v.key('f1');v.typ('note');time.sleep(3);snap(v,'window-open');mv(v,-1200,-1200);mv(v,42,120);v.mon('mouse_button 1',.2);mv(v,190,20);v.mon('mouse_button 0',1);snap(v,'dragged-with-window');v.mon('quit');v.p.wait(timeout=10)
 v=start();time.sleep(30);snap(v,'reboot');v.mon('quit');v.p.wait(timeout=10)
 print('Done; verify coordinates from persisted desktop.icn and screen images',flush=True)
except:
 try:v.mon('quit');v.p.wait(timeout=10)
 except:pass
 raise
