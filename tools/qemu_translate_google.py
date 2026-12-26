#!/usr/bin/env python3
import os,sys,time,subprocess
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
r=Path('/home/user/.cache/pico21');screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu';os.environ['PICO_SERIAL']='file:'+str(r/'translate-google-serial.log')
x=['-boot','a','-device','qemu-xhci,id=xhci','-drive',f'file={r}/fresh/PicoOS-Pro-2.2-usb-small.img,format=raw,if=none,id=u','-device','usb-storage,drive=u','-netdev','user,id=n0','-device','e1000,netdev=n0'];v=screen.VM(str(r/'translate-boot.img'),mem=128,extra=x,snapshot=True,sock='/tmp/pico-translate-google.sock')
try:
 time.sleep(20);v.key('f1');v.typ('translate');time.sleep(2)
 initial=r/'translate-initial.ppm';v.mon('screendump '+str(initial));Image.open(initial).save('validation/store-20-development/screenshots/translate1.png')
 for k in 'goedemorgen':v.key(k)
 v.key('f9');time.sleep(20);p=r/'translate-google.ppm';v.mon('screendump '+str(p));png=Path('validation/store-20-development/translate-google-nl-en.png');Image.open(p).save(png);Image.open(p).save('validation/store-20-development/screenshots/translate2.png');t=subprocess.run(['tesseract',str(png),'stdout','--psm','6'],capture_output=True,text=True).stdout;print(t)
 if 'good morning' not in t.lower():raise RuntimeError('Translation missing')
 if 'provider: google' not in t.lower():raise RuntimeError('Google provider not verified; fallback used')
 print('PASS: PicoOS QEMU NL->EN used live Google provider')
finally:v.mon('quit');v.p.wait(timeout=10)
