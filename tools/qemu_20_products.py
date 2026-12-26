#!/usr/bin/env python3
"""20 real Store downloads + USB installs in BIOS QEMU; disposable image only.
Requires the draft folder temporarily link-public and new test Store build.
This is not a hardware, UEFI, gameplay-quality or clean-up test.
"""
import os,sys,time,subprocess,struct,zlib
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
root=Path('/home/user/.cache/pico21');usb=root/'batch-usb.img';output=Path('validation/store-20-development/online21');output.mkdir(parents=True,exist_ok=True)
products=[('Pico Slides','slides'),('Pico Recipes','recipes'),('Pico Sheet','sheet'),('Pico Calendar','calendar'),('Pico Music','music'),('Pico Photos','photos'),('Pico Clock','clock'),('Pico Translate','translate'),('Pico Cards','cards'),('Pico Weather','weather'),('Pico Flight','flight'),('Pico Pinball','pinball'),('Mountain Rider','rider'),('Deep Sea','deepsea'),('Pico Farm','farm'),('Space Delivery','delivery'),('Tower Defender','tower'),('Pico Bowling','bowling'),('Dungeon Escape','dungeon'),('Pico Builder','builder')]
os.environ['PICO_SERIAL']='file:'+str(root/'batch-serial.log');screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu'
extra=['-boot','a','-device','qemu-xhci,id=xhci','-drive',f'file={usb},format=raw,if=none,id=usb','-device','usb-storage,drive=usb','-netdev','user,id=n0','-device','e1000,netdev=n0']
v=screen.VM('PicoOS-Pro-2.2.img',mem=128,extra=extra,snapshot=False,sock='/tmp/pico20batch.sock')
def grab(tag):
 ppm=root/'batch.ppm'; png=root/'batch.png';v.mon('screendump '+str(ppm),.12); Image.open(ppm).save(png)
 text=subprocess.run(['tesseract',str(png),'stdout','--psm','6'],capture_output=True,text=True).stdout.lower()
 return png,text
def wait(what,needle,timeout=55):
 deadline=time.time()+timeout;text=''
 while time.time()<deadline:
  png,text=grab(what)
  if needle in text:return png
  if 'cannot save package' in text or 'download failed or checksum' in text:
   png.replace(output/(what+'-FAILED.png'));raise RuntimeError(f'{what}: {text!r}')
  time.sleep(2)
 png.replace(output/(what+'-FAILED.png'));raise RuntimeError(f'{what}: expected {needle!r}; got {text!r}')
def files():
 with usb.open('rb') as f:
  slots=[]
  for slot in range(2):
   f.seek((26624+slot*65536)*512);h=f.read(512)
   if h[:8]!=b'PFSLOT1\0':continue
   ver,gen,ln,crc=struct.unpack_from('<IIII',h,8)
   if ver!=1 or ln>8*1024*1024 or zlib.crc32(h[:24])!=struct.unpack_from('<I',h,24)[0]:continue
   a=f.read(ln)
   if len(a)!=ln or zlib.crc32(a)!=crc or a[:4]!=b'PFS1':continue
   d={};at=8
   for _ in range(struct.unpack_from('<I',a,4)[0]):
    nl,fl,sz=struct.unpack_from('<HHI',a,at);at+=8;name=a[at:at+nl].decode('ascii');at+=nl;d[name]=a[at:at+sz];at+=sz
   if at==ln:slots.append((gen,d))
  if not slots:raise RuntimeError('No valid USB persistence slot')
  return max(slots,key=lambda x:x[0])
try:
 time.sleep(19);v.key('f1');v.typ('store');wait('catalog','online catalog verified',90);print('PASS catalog',flush=True)
 start = int(sys.argv[1]) if len(sys.argv)>1 else 0
 for _ in range(start): v.key('down')
 for i,(title,exe) in enumerate(products[start:],start):
  v.key('down');v.key('ret');wait(f'{i:02d}-{exe}-detail','for screenshots and about',75)
  v.key('d');wait(f'{i:02d}-{exe}-installer','welcome to the installation wizard',75)
  v.key('ret');wait(f'{i:02d}-{exe}-options','installation options',30)
  icon=(i%2==0)
  if not icon:v.key('spc')
  v.key('ret');p=wait(f'{i:02d}-{exe}-finished','installation successful',90)
  # Retain representative, genuine screenshots rather than hundreds of intermediates.
  if exe in ('slides','photos','flight','farm','tower','builder'):
   import shutil;shutil.copyfile(p,output/(exe+'-installed.png'))
  gen,arch=files();expected=(Path('store_content')/(exe+'.pico')).read_bytes()
  if arch.get(exe+'.pico')!=expected:raise RuntimeError(exe+' persisted bytes do not match package')
  if (exe+'.icon' in arch)!=icon:raise RuntimeError(exe+' icon preference wrong')
  print(f'PASS {i+1}/20 {title}: exact persisted executable, icon {icon}, generation {gen}',flush=True)
  v.key('esc');time.sleep(.6);v.key('esc');time.sleep(.6)
 print('DONE: all 20 real downloads and USB installs in BIOS QEMU; reboot test still required',flush=True)
finally:
 v.mon('quit');v.p.wait(timeout=10)
