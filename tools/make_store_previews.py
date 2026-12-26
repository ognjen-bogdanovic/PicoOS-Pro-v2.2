#!/usr/bin/env python3
"""Create PSS1 thumbnails from unmodified screenshots of running PicoOS apps."""
from pathlib import Path
from PIL import Image
import numpy as np
pal=[]
cga=[(0,0,0),(0,0,170),(0,170,0),(0,170,170),(170,0,0),(170,0,170),(170,85,0),(170,170,170),(85,85,85),(85,85,255),(85,255,85),(85,255,255),(255,85,85),(255,85,255),(255,255,85),(255,255,255)]
for i,c in enumerate(cga):pal.append((i,c))
for r in range(4):
 for g in range(6):
  for b in range(4):pal.append((80+(r*6+g)*4+b,(r*85,g*51,b*85)))
for i in range(24):pal.append((176+i,(i*255//23,)*3))
for h,base in enumerate([(255,70,60),(70,220,90),(70,130,255),(255,210,60),(230,230,245)]):
 for s in range(8):pal.append((216+h*8+s,tuple(v*(30+s*100//7)//130 for v in base)))
colors=np.array([c for _,c in pal],dtype=np.int32);ids=np.array([i for i,_ in pal],dtype=np.uint8)
indir=Path('validation/store-20-development/screenshots');out=Path('store_content/previews');out.mkdir(exist_ok=True)
for p in sorted(indir.glob('*.png')):
 im=Image.open(p).convert('RGB').crop((39,46,639,430)).resize((160,96),Image.Resampling.LANCZOS)
 pix=np.asarray(im,dtype=np.int32).reshape(-1,3);result=[]
 for part in np.array_split(pix,32):
  diff=part[:,None,:]-colors[None,:,:];dist=(diff*diff*np.array([3,6,2])).sum(axis=2);result.extend(ids[dist.argmin(axis=1)].tolist())
 (out/(p.stem+'.pss')).write_bytes(b'PSS1'+bytes([160,96])+bytes(result))
print('Built',len(list(indir.glob('*.png'))),'genuine QEMU app screenshots')
