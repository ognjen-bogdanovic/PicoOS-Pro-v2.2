#!/usr/bin/env python3
"""Make indexed RGB artwork using PicoOS' shared desktop/window palette."""
import sys
from PIL import Image
import numpy as np
from pathlib import Path
src,out,sym=sys.argv[1:]
im=Image.open(src).convert('RGB').resize((320,213),Image.Resampling.LANCZOS)
pal=[]
for r in range(4):
 for g in range(6):
  for b in range(4):pal.append((80+(r*6+g)*4+b,(r*85,g*51,b*85)))
for i in range(24):pal.append((176+i,(i*255//23,)*3))
for h,base in enumerate([(255,70,60),(70,220,90),(70,130,255),(255,210,60),(230,230,245)]):
 for s in range(8):pal.append((216+h*8+s,tuple(v*(30+s*100//7)//130 for v in base)))
colors=np.array([c for _,c in pal],dtype=np.int32);ids=np.array([i for i,_ in pal],dtype=np.uint8)
pixels=np.asarray(im,dtype=np.int32).reshape(-1,3);outdata=[]
for part in np.array_split(pixels,128):
 diff=part[:,None,:]-colors[None,:,:];dist=(diff*diff*np.array([3,6,2])).sum(axis=2);outdata.extend(ids[dist.argmin(axis=1)].tolist())
with open(out,'w') as f:
 f.write('/* Generated from artwork: indices in PicoOS shared palette. */\nstatic const unsigned char '+sym+'[320*213] = {\n')
 for i in range(0,len(outdata),32):f.write(','.join(map(str,outdata[i:i+32]))+',\n')
 f.write('};\n')
