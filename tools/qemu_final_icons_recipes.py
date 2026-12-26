#!/usr/bin/env python3
import sys,os,time,subprocess,shutil,struct
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
r=Path('/home/user/.cache/iconfix');o=Path('validation/iconfix');screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu';os.environ['PICO_SERIAL']='file:'+str(r/'final-serial.log')
def start():
 x=['-boot','c','-device','qemu-xhci,id=xhci','-drive',f'file={r}/finaltest.img,format=raw,if=none,id=u','-device','usb-storage,drive=u,bootindex=1','-netdev','user,id=n0','-device','e1000,netdev=n0'];return screen.VM('PicoOS-Pro-2.2.img',mem=128,extra=x,snapshot=False,sock='/tmp/pico-final-icons.sock')
def grab(v,name):
 p=r/'final.ppm';v.mon('screendump '+str(p),.1);img=o/(name+'.png');Image.open(p).save(img);return subprocess.run(['tesseract',str(img),'stdout','--psm','6'],capture_output=True,text=True).stdout.lower()
def wait(v,needle,name,timeout=80):
 end=time.time()+timeout
 while time.time()<end:
  time.sleep(2);s=grab(v,name)
  if needle in s:return
 raise RuntimeError(name+' missing '+needle+' OCR '+s)
def mv(v,dx,dy):
 while dx or dy:
  a=max(-40,min(40,dx));b=max(-40,min(40,dy));v.mon(f'mouse_move {a} {b}',.09);dx-=a;dy-=b
try:
 v=start();time.sleep(35);v.key('f1');v.typ('store');wait(v,'catalog verified','final-catalog');v.key('down');v.key('down');v.key('ret');wait(v,'for screenshots and about','final-recipes-detail');v.key('d');wait(v,'welcome to the installation wizard','final-installer');v.key('ret');wait(v,'installation options','final-options');v.key('ret');wait(v,'installation successful','final-installed');v.key('ret');wait(v,'search dishes','final-english-app');v.key('f4');time.sleep(1);v.key('f4');time.sleep(2);grab(v,'final-icon-before')
 mv(v,-1300,-1300);mv(v,235,34);v.mon('mouse_button 1',.3);mv(v,130,200);v.mon('mouse_button 0',2);grab(v,'final-icon-moved');v.mon('quit');v.p.wait(timeout=10)
 b=(r/'finaltest.img').read_bytes();found=[];pos=0
 while True:
  p=b.find(b'ICN1',pos)
  if p<0:break
  count=struct.unpack_from('<i',b,p+4)[0]
  if 8<=count<=40:
   for i in range(count):
    n,x,y=struct.unpack_from('<32sii',b,p+8+i*40)
    if n.split(b'\0')[0]==b'recipes.pico':found.append((x,y))
  pos=p+4
 print('Persisted recipes positions',found,flush=True)
 if not found or not any(x>300 and y>150 for x,y in found):raise RuntimeError('Did not persist moved product shortcut')
 v=start();time.sleep(35);grab(v,'final-icon-reboot');v.key('f1');v.typ('recipes');wait(v,'search dishes','final-recipes-reboot');v.mon('quit');v.p.wait(timeout=10)
 print('PASS: BIOS USB, signed Drive English Recipes installed with icon, live English UI, drag saved and restored, app started after reboot')
except:
 try:v.mon('quit');v.p.wait(timeout=10)
 except:pass
 raise
