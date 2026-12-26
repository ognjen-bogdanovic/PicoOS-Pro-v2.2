#include "pico.h"
#include <touchpad.h>
#include "../../kernel/touchpad.c"
static int fails;
#define CHECK(c) do{ if(!(c)){printf("FAIL line %d: %s\n",__LINE__,#c);fails++;} }while(0)
typedef struct { int dx,dy,wh,b; } ev_t; static ev_t ev[4096]; static int nev;
static void out(int dx,int dy,int wh,int b){ if(nev<4096) ev[nev++]=(ev_t){dx,dy,wh,b}; }
static tp_t T; static u32 now;
/* pad 1000x600 units = 100x60 mm : 10 units per mm */
static void reset(void){ tp_setup(&T,1000,600,100,60,1,out); nev=0; now=1000; key_seen=0; }
static void frame(int n, int x0,int y0,int x1,int y1,int btn){
  tp_contact_t c[3]={{1,x0,y0,0},{2,x1,y1,0},{3,(x0+x1)/2,y0+60,0}}; now+=20; tp_frame(&T,now,c,n,btn); }
static void lift(void){ now+=20; tp_frame(&T,now,0,0,0); }
static int sumdx(void){int s=0;for(int i=0;i<nev;i++)s+=ev[i].dx;return s;}
static int sumdy(void){int s=0;for(int i=0;i<nev;i++)s+=ev[i].dy;return s;}
static int sumwh(void){int s=0;for(int i=0;i<nev;i++)s+=ev[i].wh;return s;}
static int maxbtn(void){int s=0;for(int i=0;i<nev;i++)s|=ev[i].b;return s;}
static void idle(int ms){ for(int i=0;i<ms/20;i++){ now+=20; tp_poll(&T,now);} }
int main(void){
  /* 1. slow swipe of 30 mm to the right: pointer moves, roughly 7-10 px/mm */
  reset();
  for(int i=0;i<10;i++) frame(1,300+i*30,300,0,0,0);
  lift(); idle(400);
  CHECK(sumdx()>150 && sumdx()<400); CHECK(sumdy()==0); CHECK(maxbtn()==0);
  printf("  30mm slow swipe -> %d px\n", sumdx());
  /* fast flick travels farther per mm */
  int slow=sumdx(); reset();
  for(int i=0;i<10;i++) frame(1,100+i*70,300,0,0,0);   /* 63 mm at ~350mm/s */
  lift(); idle(400);
  CHECK(sumdx()*30 > slow*63*12/10);                    /* more px/mm than slow */
  /* 2. tap = left click, released after the tap-drag window */
  reset(); frame(1,500,300,0,0,0); frame(1,500,300,0,0,0); lift();
  CHECK(maxbtn()==1); CHECK(ev[nev-1].b==1); idle(300); CHECK(ev[nev-1].b==0);
  /* long touch is not a tap */
  reset(); for(int i=0;i<20;i++) frame(1,500,300,0,0,0); lift(); idle(300); CHECK(maxbtn()==0);
  /* touch that moved is not a tap */
  reset(); frame(1,500,300,0,0,0); frame(1,540,300,0,0,0); lift(); idle(300); CHECK(maxbtn()==0);
  /* 3. two-finger tap = right click */
  reset(); frame(2,400,300,600,300,0); frame(2,400,300,600,300,0); lift(); CHECK(maxbtn()==2); idle(100); CHECK(ev[nev-1].b==0);
  /* 4. two-finger slide down 40 mm -> positive wheel (classic) */
  reset(); for(int i=0;i<10;i++) frame(2,400,100+i*40,600,100+i*40,0);
  lift(); CHECK(sumwh()>=5 && sumwh()<=12); CHECK(sumdy()==0); CHECK(maxbtn()==0);
  printf("  40mm two-finger slide -> %d wheel clicks\n", sumwh());
  reset(); T.natural=1; for(int i=0;i<10;i++) frame(2,400,100+i*40,600,100+i*40,0); CHECK(sumwh()<0);
  /* 5. tap-and-drag: tap, touch again at once, move, lift */
  reset(); frame(1,300,300,0,0,0); frame(1,300,300,0,0,0); lift();
  now+=60; frame(1,300,300,0,0,0); frame(1,300,300,0,0,0); frame(1,300,300,0,0,0);
  for(int i=0;i<8;i++) frame(1,300+i*30,300,0,0,0);
  CHECK(ev[nev-1].b==1); CHECK(sumdx()>100); lift(); CHECK(ev[nev-1].b==0);
  idle(400); CHECK(ev[nev-1].b==0);
  /* double tap: two separate clicks (release in between) */
  reset(); frame(1,300,300,0,0,0); lift(); now+=40; frame(1,300,300,0,0,0); lift(); idle(300);
  { int pr=0,prev=0; for(int i=0;i<nev;i++){ if(ev[i].b&1 && !prev) pr++; prev=ev[i].b&1; } CHECK(pr==2); }
  /* 6. clickpad: physical click */
  reset(); frame(1,300,200,0,0,1); CHECK(ev[nev-1].b==1); frame(1,300,200,0,0,0); CHECK(ev[nev-1].b==0);
  reset(); frame(1,900,550,0,0,1); CHECK(ev[nev-1].b==2);             /* bottom-right zone */
  frame(1,900,550,0,0,0); CHECK(ev[nev-1].b==0);
  reset(); frame(2,400,200,600,200,1); CHECK(ev[nev-1].b==2);        /* two fingers */
  reset(); frame(3,400,200,600,200,1); CHECK(ev[nev-1].b==4);                /* three fingers */
  /* 7. palm: flagged contact does nothing; edge-start contact does nothing */
  reset(); { tp_contact_t c={1,500,300,1}; for(int i=0;i<10;i++){ c.x=500+i*20; now+=20; tp_frame(&T,now,&c,1,0);} now+=20; tp_frame(&T,now,0,0,0);} CHECK(sumdx()==0 && maxbtn()==0);
  reset(); for(int i=0;i<6;i++) frame(1,20,300+i*5,0,0,0); lift(); idle(300); CHECK(sumdx()==0 && sumdy()==0 && maxbtn()==0);
  /* 8. typing suppresses motion and taps */
  reset(); tp_typing(now); frame(1,300,300,0,0,0); frame(1,300,300,0,0,0); lift(); idle(300); CHECK(maxbtn()==0);
  reset(); tp_typing(now); for(int i=0;i<5;i++) frame(1,300+i*30,300,0,0,0); CHECK(sumdx()==0);
  lift(); idle(600); nev=0; for(int i=0;i<5;i++) frame(1,300+i*30,300,0,0,0); CHECK(sumdx()>0);
  /* 9. glitch: one 40 mm jump is ignored */
  reset(); frame(1,300,300,0,0,0); frame(1,310,300,0,0,0); frame(1,710,300,0,0,0); CHECK(sumdx()<40);
  /* 10. finger count change does not jump the pointer */
  reset(); frame(2,400,300,600,300,0); frame(2,400,300,600,300,0); frame(1,600,300,0,0,0); frame(1,600,300,0,0,0); CHECK(sumdx()==0);
  /* 11. garbage in: random contacts never crash */
  reset(); unsigned s=1; for(int i=0;i<5000;i++){ s=s*1664525u+1013904223u; tp_contact_t c[2]={{(int)(s>>28)&7,(int)(s>>5)&4095,(int)(s>>9)&4095,(s>>3)&1},{(int)(s>>25)&7,(int)(s>>7)&4095,(int)(s>>11)&4095,0}}; now+=(s>>20)&31; tp_frame(&T,now,c,(s>>30)&3 ? 2:0,(s>>2)&7); nev=0; }
  printf(fails?"FAILED (%d)\n":"touchpad gesture engine tests passed\n",fails); return fails!=0; }
