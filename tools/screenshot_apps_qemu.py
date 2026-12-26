#!/usr/bin/env python3
"""Capture genuine PicoOS windows in BIOS QEMU, one disposable image per app."""
import os,sys,time,shutil,subprocess,wave,math,struct
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu'
root=Path('/home/user/.cache'); root.mkdir(exist_ok=True)
out=Path('validation/store-20-development/screenshots');out.mkdir(parents=True,exist_ok=True)
base=root/'screenshot-base.img';
with base.open('wb') as f: subprocess.run(['unzip','-p','/home/user/PicoOS-Pro-2.2-Store.zip','PicoOS-Pro-v2.2/PicoOS-Pro-2.2.img'],stdout=f,check=True)
with wave.open(str(root/'demo.wav'),'wb') as w:
 w.setnchannels(1);w.setsampwidth(2);w.setframerate(22050);w.writeframes(b''.join(struct.pack('<h',int(3500*math.sin(2*math.pi*440*i/22050))) for i in range(44100)))
Image.open('store_apps/assets/farm-background.jpg').resize((640,426)).save(root/'demo.png')
os.environ['PICO_SERIAL']='file:/home/user/.cache/previews-batch-qemu.log'
apps=[('slides',['h','e','l','l','o','f5']),('recipes',['ret']),('sheet',['1','2','ret','right','equal','a','1','shift-8','2','ret']),('calendar',['m','e','e','t','i','n','g']),('music',['ret']),('photos',['down']),('clock',['2','spc']),('cards',['m','y','spc','n','o','t','e']),('weather',['r']),('flight',['w','w']),('pinball',['spc']),('rider',['spc']),('deepsea',['right','down']),('farm',['1','a','d']),('delivery',['up']),('tower',['1','w']),('bowling',['spc']),('dungeon',['right','down']),('builder',['spc','right','2','spc'])]
for app,keys in apps:
 print('START',app,flush=True);img=root/'single-preview.img';shutil.copyfile(base,img)
 files=[f'store_content/{app}.pico'];
 if app=='music':files.append(str(root/'demo.wav'))
 if app=='photos':files.append(str(root/'demo.png'))
 subprocess.run(['python3','tools/addapp.py',str(img),*files],stdout=subprocess.DEVNULL,check=True)
 x=['-boot','a','-device','qemu-xhci,id=xhci','-drive',f'file={root}/games-usb.img,format=raw,if=none,id=usb','-device','usb-storage,drive=usb','-netdev','user,id=n0','-device','e1000,netdev=n0']
 v=screen.VM(str(img),mem=128,extra=x,snapshot=True,sock='/tmp/preview-one.sock');
 try:
  time.sleep(17);v.key('f1');v.typ(app);time.sleep(2)
  for n in (1,2):
   if n==2:
    for k in keys:v.key(k)
    time.sleep(3 if app=='weather' else 1)
   ppm=root/f'actual-{app}-{n}.ppm';v.mon('screendump '+str(ppm));Image.open(ppm).save(out/f'{app}{n}.png')
  print('DONE',app,flush=True)
 finally:v.mon('quit');v.p.wait(timeout=10)
print('DONE ALL',flush=True)
