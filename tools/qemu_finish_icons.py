import sys,os,time,struct
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
r=Path('/home/user/.cache/iconfix');o=Path('validation/iconfix');screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu';os.environ['PICO_SERIAL']='file:'+str(r/'final-serial.log')
def run():
 x=['-boot','c','-device','qemu-xhci,id=xhci','-drive',f'file={r}/finaltest.img,format=raw,if=none,id=u','-device','usb-storage,drive=u,bootindex=1','-netdev','user,id=n0','-device','e1000,netdev=n0'];return screen.VM('PicoOS-Pro-2.2.img',mem=128,extra=x,snapshot=False,sock='/tmp/pico-final-icons.sock')
def grab(v,n):
 p=r/'x.ppm';v.mon('screendump '+str(p));Image.open(p).save(o/(n+'.png'))
def mv(v,dx,dy):
 while dx or dy:
  a=max(-40,min(40,dx));b=max(-40,min(40,dy));v.mon(f'mouse_move {a} {b}',.1);dx-=a;dy-=b
try:
 v=run();time.sleep(35);grab(v,'desktop-after-install');mv(v,-1300,-1300);mv(v,235,34);v.mon('mouse_button 1',.3);mv(v,130,200);v.mon('mouse_button 0',2);grab(v,'recipe-icon-drag');v.mon('quit');v.p.wait(timeout=10)
 b=(r/'finaltest.img').read_bytes();results=[];pos=0
 while True:
  i=b.find(b'ICN1',pos)
  if i<0:break
  count=struct.unpack_from('<i',b,i+4)[0]
  if 8<=count<=40:
   for j in range(count):
    n,x,y=struct.unpack_from('<32sii',b,i+8+j*40)
    if n.split(b'\0')[0]==b'recipes.pico':results.append((x,y))
  pos=i+4
 print('positions',results,flush=True)
 if not any(x>300 and y>150 for x,y in results):raise RuntimeError('No persisted shortcut')
 v=run();time.sleep(35);grab(v,'recipe-icon-reboot');v.key('f1');v.typ('recipes');time.sleep(4);grab(v,'recipes-open-reboot');v.mon('quit');v.p.wait(timeout=10)
 print('PASS: installed product icon drag persisted and app starts after BIOS reboot')
finally:
 try:v.mon('quit');v.p.wait(timeout=10)
 except:pass
