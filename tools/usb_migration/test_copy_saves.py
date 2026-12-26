#!/usr/bin/env python3
import hashlib,importlib.util,os,shutil,tempfile
from pathlib import Path
spec=importlib.util.spec_from_file_location('migration',Path(__file__).with_name('copy_saves.py'));m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
root=Path('/home/user/.cache/pico21');old=root/'old-quake.img';new=Path('/home/user/.cache/pico20/PicoOS-Pro-2.2-Quake-USB.img')
sha=lambda p:hashlib.sha256(p.read_bytes()).digest(); before=[sha(old),sha(new)]
with tempfile.TemporaryDirectory(dir=root) as d:
 d=Path(d);out=d/'ok.img';m.migrate(old,new,out)
 ob=old.read_bytes();nb=new.read_bytes();xb=out.read_bytes();assert xb[:m.START]==nb[:m.START] and xb[m.START:m.START+m.LENGTH]==ob[m.START:m.START+m.LENGTH] and xb[m.START+m.LENGTH:]==nb[m.START+m.LENGTH:]
 def rejected(src,dst,o):
  try:m.migrate(src,dst,o)
  except (ValueError,OSError):return
  raise AssertionError('should refuse')
 rejected(old,new,out);assert xb==out.read_bytes()
 rejected(old,old,d/'nonempty-target.img');assert not (d/'nonempty-target.img').exists()
 broken=d/'broken.img';shutil.copyfile(old,broken)
 with broken.open('r+b') as f:
  for i in range(2):f.seek(m.START+i*m.SLOT);f.write(b'BADMAGIC')
 rejected(broken,new,d/'bad-output.img');assert not (d/'bad-output.img').exists()
 assert before==[sha(old),sha(new)]
 print('PASS: old backup and new input unmodified; destination refuse overwrite, nonempty and bad slots; kernel and Quake trailer preserved')
