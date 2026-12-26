#!/usr/bin/env python3
"""Convert ten illustrated Store icons to the desktop's shared 8-bit palette.
The Store screenshots remain separate captures from real PicoOS games.
"""
from pathlib import Path
from PIL import Image
names=['flight','pinball','rider','deepsea','farm','delivery','tower','bowling','dungeon','builder']
pal=[]
for r in range(4):
 for g in range(6):
  for b in range(4):pal.append((80+(r*6+g)*4+b,(r*85,g*51,b*85)))
for i in range(24):pal.append((176+i,(i*255//23,)*3))
for h,(r,g,b) in enumerate([(255,70,60),(70,220,90),(70,130,255),(255,210,60),(230,230,245)]):
 for s in range(8):
  f=30+s*100//7;pal.append((216+h*8+s,(r*f//130,g*f//130,b*f//130)))
lines=['#ifndef PICO_STORE_GAME_ART_H','#define PICO_STORE_GAME_ART_H', '/* Game icons are illustrations, not gameplay screenshots. Generated from PNGs by tools/make_store_game_icons.py. */', 'static const unsigned char store_game_art[10][48*48]={']
for name in names:
 image=Image.open('store_apps/assets/game-icons/'+name+'.png').convert('RGB').resize((48,48),Image.Resampling.LANCZOS)
 data=[]
 for r,g,b in image.getdata():
  index=min(pal,key=lambda p: 3*(p[1][0]-r)**2+5*(p[1][1]-g)**2+2*(p[1][2]-b)**2)[0];data.append(index)
 lines.append('/* '+name+' */ {')
 for i in range(0,len(data),48):lines.append(','.join(map(str,data[i:i+48]))+',')
 lines.append('},')
lines += ['};', '''static void store_game_icon(int kind,int x,int y,int size,product_rect_fn rect) {
 if(kind<11||kind>20||size<=0)return;
 const unsigned char *img=store_game_art[kind-11];
 for(int j=0;j<48;j++) { int yy=y+j*size/48, hh=y+(j+1)*size/48-yy;
  for(int i=0;i<48;) { int n=i+1; while(n<48&&img[j*48+n]==img[j*48+i])n++;
   int xx=x+i*size/48, ww=x+n*size/48-xx;
   if(ww>0&&hh>0)rect(xx,yy,ww,hh,img[j*48+i]); i=n;
  }
 }
}''','#endif']
Path('apps/store_game_art.h').write_text('\n'.join(lines)+'\n')
