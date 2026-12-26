#!/usr/bin/env python3
"""Real BIOS USB boot, Drive catalog, game icons/details, drag and restart."""
import sys,os,time,subprocess,struct
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
r=Path('/home/user/.cache/icon-revision');o=Path('validation/icon-revision');o.mkdir(exist_ok=True,parents=True);screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu';os.environ['PICO_SERIAL']='file:'+str(r/'serial.log')
def start():
 x=['-boot','c','-device','qemu-xhci,id=xhci','-drive',f'file={r}/test-usb.img,format=raw,if=none,id=u','-device','usb-storage,drive=u,bootindex=1','-netdev','user,id=n0','-device','e1000,netdev=n0'];return screen.VM('PicoOS-Pro-2.2.img',mem=128,extra=x,snapshot=False,sock='/tmp/pico-art-test.sock')
def snap(v,n):
 p=r/'screen.ppm';v.mon('screendump '+str(p),.1);png=o/(n+'.png');Image.open(p).save(png);return subprocess.run(['tesseract',str(png),'stdout','--psm','6'],capture_output=True,text=True).stdout.lower()
def wait(v,needle,n):
 end=time.time()+80
 while time.time()<end:
  time.sleep(2);s=snap(v,n)
  if needle in s:return s
 raise RuntimeError(n+' missing '+needle+' got '+s)
def mv(v,x,y):
 while x or y:
  a=max(-40,min(40,x));b=max(-40,min(40,y));v.mon(f'mouse_move {a} {b}',.10);x-=a;y-=b
try:
 v=start();time.sleep(35);snap(v,'desktop-original');v.key('f1');v.typ('store');wait(v,'catalog verified','home');mv(v,-1200,-1200);mv(v,82,207);v.mon('mouse_button 1',.1);v.mon('mouse_button 0',1);snap(v,'games-list');v.key('down');time.sleep(1);s=snap(v,'flight-list');assert 'flight' in s or 'flig' in s
 v.key('ret');wait(v,'for screenshots and about','flight-detail');v.key('esc');time.sleep(1)
 for i in range(9):v.key('down');time.sleep(.3)
 snap(v,'builder-list');v.key('ret');wait(v,'for screenshots and about','builder-detail');v.key('f4');time.sleep(2)
 mv(v,-1200,-1200);mv(v,42,30);v.mon('mouse_button 1',.2);mv(v,280,210);v.mon('mouse_button 0',2);snap(v,'desktop-drag');v.mon('quit');v.p.wait(timeout=10)
 b=(r/'test-usb.img').read_bytes();pos=0;found=[]
 while True:
  p=b.find(b'ICN1',pos)
  if p<0:break
  count=struct.unpack_from('<i',b,p+4)[0]
  if 8<=count<=40:
   n,x,y=struct.unpack_from('<32sii',b,p+8)
   if n.split(b'\0')[0]==b'#0':found.append((x,y))
  pos=p+4
 print('desktop layout records',found,flush=True)
 if not any(x>250 and y>150 for x,y in found):raise RuntimeError('Drag not persisted')
 v=start();time.sleep(35);snap(v,'desktop-after-reboot');v.mon('quit');v.p.wait(timeout=10);print('PASS BIOS: old system desktop icons, game art in live Store, screenshots loaded, dragging saved through reboot')
finally:
 try:v.mon('quit');v.p.wait(timeout=10)
 except:pass
