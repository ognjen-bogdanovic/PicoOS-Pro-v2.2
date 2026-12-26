#!/usr/bin/env python3
import os,sys,time,subprocess
from pathlib import Path
from PIL import Image
sys.path.insert(0,'tools');import screen
r=Path('/home/user/.cache/pico21');screen.QEMU='qemu-system-i386';screen.QEMU_DATA='/usr/share/qemu';os.environ['PICO_SERIAL']='file:'+str(r/'stress-serial.log')
x=['-boot','a','-device','qemu-xhci,id=xhci','-drive',f'file={r}/stress-usb.img,format=raw,if=none,id=u','-device','usb-storage,drive=u'];v=screen.VM(str(r/'stress-boot.img'),mem=128,extra=x,snapshot=False,sock='/tmp/pico-stress.sock')
try:
 time.sleep(20);v.key('f1');v.typ('stress');end=time.time()+240
 while time.time()<end:
  time.sleep(5);p=r/'stress.ppm';v.mon('screendump '+str(p),.12);png=r/'stress.png';Image.open(p).save(png);t=subprocess.run(['tesseract',str(png),'stdout','--psm','6'],capture_output=True,text=True).stdout
  if 'FAIL USB STRESS' in t or 'PASS USB STRESS' in t:
   print(t,flush=True);print((r/'stress-serial.log').read_text(errors='replace')[-1500:],flush=True)
   if 'FAIL' in t:raise RuntimeError('USB stress failed')
   break
 else:raise RuntimeError('USB stress timed out')
finally:v.mon('quit');v.p.wait(timeout=10)
