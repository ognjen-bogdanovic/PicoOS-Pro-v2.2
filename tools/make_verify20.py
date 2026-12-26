#!/usr/bin/env python3
"""Generate TEST-ONLY program validating exact installed files after reboot."""
from pathlib import Path
names=['slides','recipes','sheet','calendar','music','photos','clock','translate','cards','weather','flight','pinball','rider','deepsea','farm','delivery','tower','bowling','dungeon','builder']
def fnv(b):
 h=2166136261
 for c in b:h=((h^c)*16777619)&0xffffffff
 return h
rows=[]
for i,n in enumerate(names):
 b=(Path('store_content')/(n+'.pico')).read_bytes();rows.append('{"%s.pico","%s.icon",%d,%du,%d}'%(n,n,len(b),fnv(b),i%2==0))
s='''#include "picoapp.h"
typedef struct {const char *file,*icon;int size;u32 hash;int expected_icon;} Item;
static const Item items[]={ROWS};
int app_main(int argc,char **argv){(void)argc;(void)argv;u8 *b=api->malloc(100000);int failed=0,first=-1;
for(int i=0;i<20;i++){int n=api->fs_read(items[i].file,(char*)b,100000);u32 h=2166136261u;if(n>0)for(int j=0;j<n;j++)h=(h^b[j])*16777619u;char icon[8];int present=api->fs_read(items[i].icon,icon,sizeof icon)>0;if(n!=items[i].size||h!=items[i].hash||present!=items[i].expected_icon){failed++;if(first<0)first=i;}}
api->gfx_mode(1);api->fill_rect(0,0,600,350,38);api->text(20,40,failed?"FAIL: post-reboot product verification":"PASS: 20 products and icon choices after reboot",failed?204:35,-1);if(first>=0)api->text(20,80,items[first].file,204,-1);while(1){int k=api->poll();if(k==27||k==KEY_F4)break;api->sleep(20);}api->free(b);api->gfx_mode(0);return 0;}
'''.replace('ROWS',','.join(rows))
Path('/home/user/.cache/pico21/verify20.c').write_text(s)
