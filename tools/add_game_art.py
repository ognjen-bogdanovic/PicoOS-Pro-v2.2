#!/usr/bin/env python3
from pathlib import Path
for game in ['farm','tower']:
 p=Path(f'store_apps/{game}.c');s=p.read_text();s=s.replace('#include "picoapp.h"',f'#include "picoapp.h"\n#include "assets/{game}-background.h"')
 marker='static void rect(int x,int y,int w,int h,int c)'
 insert=f'''/* Resize the artwork once per window size; game elements reflow independently. */
static u8 *background;static int bgw,bgh;
static void paint_background(void){{
 if(W<=0||H<=0||W>2048||H>2048)return;
 if(!background||W!=bgw||H!=bgh){{
  if(background)api->free(background);background=api->malloc((u32)W*H);bgw=W;bgh=H;
  if(background)for(int j=0;j<H;j++)for(int i=0;i<W;i++)background[j*W+i]={game}_art[(j*213/H)*320+i*320/W];
 }}
 if(background)api->blit(background,W,H);
}}
'''
 assert marker in s;s=s.replace(marker,insert+marker)
 s=s.replace('api->cursor(1);api->gfx_mode(0);return 0;', 'if(background)api->free(background);background=0;api->cursor(1);api->gfx_mode(0);return 0;')
 p.write_text(s)
