#!/usr/bin/env python3
from PIL import Image,ImageDraw,ImageFont
from pathlib import Path
font=ImageFont.truetype('/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf',12)
codes=list(range(0x530))+list(range(0x1e00,0x1f00))
a=[]
for code in codes:
 im=Image.new('1',(8,16));d=ImageDraw.Draw(im)
 try:
  char=chr(code);d.text((0,-1),char,fill=1,font=font,stroke_width=0)
 except:pass
 for y in range(16):
  v=0
  for x in range(8):v=(v<<1)|int(im.getpixel((x,y))!=0)
  a.append(v)
p=Path('store_apps/assets/translate-font.h')
with p.open('w') as f:
 f.write('/* Rasterized DejaVu Sans 12px, see assets/DEJAVU-LICENSE.txt. */\nstatic const unsigned char translation_font[%d] = {\n'%len(a))
 for i in range(0,len(a),32):f.write(','.join(map(str,a[i:i+32]))+',\n')
 f.write('};\n')
print(len(codes),'glyphs',len(a),'bytes')
