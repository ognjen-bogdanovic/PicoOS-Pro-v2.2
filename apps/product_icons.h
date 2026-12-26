#ifndef PICO_PRODUCT_ICONS_H
#define PICO_PRODUCT_ICONS_H
/* Shared vector art for the Store and desktop. Palette 80..199 is shared.
 * Kinds 22 (DOOM) and 23 (Quake) draw their generated badge bitmaps from
 * game_icons.h instead of vector rectangles. */
#include "game_icons.h"
#include "app_icons.h"
typedef void (*product_rect_fn)(int,int,int,int,int);
typedef void (*product_text_fn)(int,int,const char*,int);
static int product_prefix(const char*s,const char*p){while(*p){char a=*s++,b=*p++;if(a>='A'&&a<='Z')a+=32;if(b>='A'&&b<='Z')b+=32;if(a!=b)return 0;}return 1;}
static int product_kind(const char *s){
 if(product_prefix(s,"pico "))s+=5;
 if(product_prefix(s,"slides"))return 1;if(product_prefix(s,"recipes"))return 2;if(product_prefix(s,"sheet"))return 3;if(product_prefix(s,"calendar"))return 4;if(product_prefix(s,"music"))return 5;if(product_prefix(s,"photos"))return 6;if(product_prefix(s,"clock"))return 7;if(product_prefix(s,"translate"))return 8;if(product_prefix(s,"cards"))return 9;if(product_prefix(s,"weather"))return 10;
 if(product_prefix(s,"flight"))return 11;if(product_prefix(s,"pinball"))return 12;if(product_prefix(s,"mountain")||product_prefix(s,"rider"))return 13;if(product_prefix(s,"deep sea")||product_prefix(s,"deepsea"))return 14;if(product_prefix(s,"farm"))return 15;if(product_prefix(s,"space delivery")||product_prefix(s,"delivery"))return 16;if(product_prefix(s,"tower"))return 17;if(product_prefix(s,"bowling"))return 18;if(product_prefix(s,"dungeon"))return 19;if(product_prefix(s,"builder"))return 20;if(product_prefix(s,"mines"))return 21;
 if(product_prefix(s,"doom"))return 22;if(product_prefix(s,"quake"))return 23;
 if(product_prefix(s,"winlite"))return 24;if(product_prefix(s,"download manager")||product_prefix(s,"dlmgr"))return 25;if(product_prefix(s,"nvhost"))return 26;return 0;
}
static const char *product_title(int k){static const char *const t[]={"","Pico Slides","Pico Recipes","Pico Sheet","Pico Calendar","Pico Music","Pico Photos","Pico Clock","Pico Translate","Pico Cards","Pico Weather","Pico Flight","Pico Pinball","Mountain Rider","Deep Sea","Pico Farm","Space Delivery","Tower Defender","Pico Bowling","Dungeon Escape","Pico Builder","Minesweeper","DOOM","Quake","WinLite","Download Manager","NVHost"};return k>0&&k<=26?t[k]:"";}
/* The Store badge, scaled to z by nearest-neighbour and drawn as horizontal
 * runs; index 255 leaves the icon tile showing through the corners. */
static void product_badge(int k,int x,int y,int z,product_rect_fn r){
 const unsigned char *p=k==22?game_icon_doom:k==23?game_icon_quake:k==24?app_icon_winlite:app_icon_dlmgr;
 r(x,y,z,z,176);r(x+1,y+1,z-2,z-2,176);r(x+2,y+2,z-4,2,199);
 for(int dy=0;dy<z;dy++){int sy=dy*GAME_ICON_N/z;int start=-1,col=0;
  for(int dx=0;dx<=z;dx++){
   unsigned v=dx<z?(unsigned)p[sy*GAME_ICON_N+dx*GAME_ICON_N/z]:255;
   int c=v==255?-1:(int)v;
   if(c==col&&start>=0)continue;
   if(start>=0)r(x+start,y+dy,dx-start,1,col);
   start=c>=0?dx:-1;col=c;
  }}
}
static void product_icon(int k,int x,int y,int z,product_rect_fn r,product_text_fn t){
 if(k>=22&&k<=25){product_badge(k,x,y,z,r);return;}
 if(k==26){ /* NVHost: a graphics card on a dark tile */
  int a=z/12;if(a<1)a=1;
  r(x,y,z,z,176);r(x+1,y+1,z-2,z-2,179);r(x+2,y+2,z-4,2,148);
  int cx=x+z/8,cy=y+z/3,cw=z*3/4,ch=z*3/8;
  r(cx,cy,cw,ch,190);r(cx,cy,a,ch+z/8,199);                      /* board, bracket */
  r(cx+a*2,cy+a,ch-2*a,ch-2*a,177);r(cx+a*2+ch/2-a-a/2,cy+ch/2-a/2,a+1,a+1,190);   /* fan */
  r(cx+ch+a,cy+a,cw-ch-3*a,a*2,148);r(cx+ch+a,cy+ch-3*a,cw-ch-3*a,a,148);         /* green trim */
  r(cx+cw/3,cy+ch,cw/2,a,246);                                    /* contacts */
  return;}
 static const unsigned char bg[]={95,95,149,121,95,245,123,123,95,164,123,123,220,121,99,121,95,123,245,108,121,95};
 if(k<1||k>21)k=0;int a=z/8;if(a<1)a=1;int c=bg[k];
 r(x,y,z,z,176);r(x+1,y+1,z-2,z-2,c);r(x+2,y+2,z-4,2,199);
 int l=x+z/5,top=y+z/5,w=z*3/5,h=z*3/5;
 if(k==1){r(l,top,w,h*2/3,199);r(l+a,top+a,w-2*a,h/2-a,95);r(x+z/2-a,y+z*2/3,2*a,z/8,199);r(x+z/3,y+z*4/5,z/3,2,199);}
 else if(k==2||k==9){r(l,top,w,h,199);for(int j=0;j<3;j++)r(l+a,top+a+j*h/4,w-2*a,2,c);}
 else if(k==3||k==4||k==21){r(l,top,w,h,199);for(int j=0;j<2;j++)r(l,top+h*(j+1)/3,w,2,c);for(int i=0;i<2;i++)r(l+w*(i+1)/3,top,2,h,c);if(k==21)r(x+z/2-a,y+z/2-a,2*a,2*a,220);}
 else if(k==5){r(x+z/2,y+z/5,2*a,z/2,199);r(x+z/3,y+z*2/3,z/4,z/6,199);r(x+z/2,y+z/5,z/4,2*a,199);}
 else if(k==6){r(l,top,w,h,199);r(l+a,top+a,w-2*a,h-2*a,123);r(l+2*a,top+h/2,w-4*a,h/3,121);r(l+w/2,top+2*a,2*a,2*a,41);}
 else if(k==7){r(l,top,w,h,199);r(l+a,top+a,w-2*a,h-2*a,c);r(x+z/2,y+z/3,2,z/5,199);r(x+z/2,y+z/2,z/6,2,199);}
 else if(k==8){t(x+z/2-8,y+z/2-8,"Aa",199);}
 else if(k==10){r(x+z/3,y+z/4,z/3,z/3,41);r(x+z/4,y+z/2,z/2,z/5,199);r(x+z/3,y+z*2/3,z/3,2,199);}
 else if(k==11){r(x+z/2-a,y+z/5,2*a,z*3/5,199);r(l,y+z/2,w,2*a,199);r(x+z/3,y+z*3/4,z/3,2*a,199);}
 else if(k==12||k==18){r(x+z/4,y+z/3,z/3,z/3,199);r(x+z*2/3,y+z/4,z/8,z/2,199);r(x+z*2/3,y+z/2,z/8,2,220);}
 else if(k==13){r(l,y+z*2/3,z/5,z/5,199);r(x+z*3/5,y+z*2/3,z/5,z/5,199);r(x+z/3,y+z/2,z/3,2*a,199);r(x+z/2,y+z/3,2*a,z/3,199);}
 else if(k==14){r(l,y+z/2,w,z/4,199);r(x+z/2,y+z/3,z/5,z/4,199);r(x+z/3,y+z/2,2*a,2*a,95);}
 else if(k==15){r(x+z/2-a,y+z/3,2*a,z/2,199);r(x+z/4,y+z/3,z/4,z/5,199);r(x+z/2,y+z/5,z/4,z/5,199);}
 else if(k==16){r(x+z/3,y+z/4,z/3,z/2,199);r(x+z/4,y+z/2,z/2,2*a,199);r(x+z/2-a,y+z*3/4,2*a,z/8,41);}
 else if(k==17){r(x+z/3,y+z/3,z/3,z/2,199);r(x+z/4,y+z/4,z/2,z/5,199);r(x+z/2-a,y+z/2,2*a,z/3,c);}
 else if(k==19){r(x+z/3,y+z/5,z/3,z*3/5,199);r(x+z/3+a,y+z/5+a,z/3-2*a,z*3/5-a,108);r(x+z/2,y+z/2,2,2,41);}
 else if(k==20){r(x+z/4,y+z/4,z/3,z/3,199);r(x+z/2,y+z/2,z/3,z/3,41);}
 else t(x+z/2-4,y+z/2-8,"?",199);
}
#endif
