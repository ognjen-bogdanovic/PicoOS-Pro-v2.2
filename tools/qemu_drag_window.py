import os,sys,time,struct
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
r=Path('/home/user/.cache/iconfix');o=Path('validation/iconfix');screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu';os.environ['PICO_SERIAL']='file:'+str(r/'window-serial.log');x=['-boot','c','-device','qemu-xhci,id=xhci','-drive',f'file={r}/finaltest.img,format=raw,if=none,id=u','-device','usb-storage,drive=u,bootindex=1'];v=screen.VM('PicoOS-Pro-2.2.img',mem=128,extra=x,snapshot=False,sock='/tmp/pico-window-drag.sock')
def mv(x,y):
 while x or y:
  a=max(-40,min(40,x));b=max(-40,min(40,y));v.mon(f'mouse_move {a} {b}',.12);x-=a;y-=b
def shot(name):
 p=r/'tmp.ppm';v.mon('screendump '+str(p));Image.open(p).save(o/(name+'.png'))
try:
 time.sleep(30);v.key('f1');v.typ('note');time.sleep(3);mv(-1300,-1300);mv(85,30);v.mon('mouse_button 1',.3);mv(195,0);v.mon('mouse_button 0',.6);shot('window-shifted');mv(-1300,-1300);mv(52,120);v.mon('mouse_button 1',.3);mv(105,35);v.mon('mouse_button 0',1);shot('window-icon-moved');v.mon('quit');v.p.wait(timeout=10)
 b=(r/'finaltest.img').read_bytes();results=[];pos=0
 while True:
  p=b.find(b'ICN1',pos)
  if p<0:break
  n=struct.unpack_from('<i',b,p+4)[0]
  if 8<=n<=40:
   for j in range(n):
    k,x,y=struct.unpack_from('<32sii',b,p+8+j*40)
    if k.split(b'\0')[0]==b'#1':results.append((x,y))
  pos=p+4
 print('Files icon positions',results)
 if not any(x>100 and y>120 for x,y in results):raise RuntimeError('not moved with open window')
 print('PASS: dragged and persisted desktop icon while an unrelated window is open')
finally:
 try:v.mon('quit');v.p.wait(timeout=10)
 except:pass
