/* Pico Flight: arcade-style 3D approaches at worldwide named destinations.
 * Landscapes are stylised and not geographically accurate. */
#include "picoapp.h"
#define SC_UP 0x148
#define SC_DOWN 0x150
#define SC_LEFT 0x14b
#define SC_RIGHT 0x14d
#define RW0 2000
#define RW1 3000
static const char *places[]={"AMSTERDAM / NETHERLANDS","LONDON / UNITED KINGDOM","PARIS / FRANCE","ROME / ITALY","ZURICH / SWITZERLAND","REYKJAVIK / ICELAND","NEW YORK / USA","SAN FRANCISCO / USA","VANCOUVER / CANADA","MEXICO CITY / MEXICO","RIO DE JANEIRO / BRAZIL","BUENOS AIRES / ARGENTINA","CAPE TOWN / SOUTH AFRICA","NAIROBI / KENYA","CAIRO / EGYPT","DUBAI / UAE","DELHI / INDIA","SINGAPORE / SINGAPORE","BANGKOK / THAILAND","TOKYO / JAPAN","SEOUL / SOUTH KOREA","SYDNEY / AUSTRALIA","AUCKLAND / NEW ZEALAND","HONOLULU / USA"};
#define ROUTES ((int)(sizeof places/sizeof places[0]))
static const short sine[33]={0,3196,6270,9102,11585,13623,15137,16069,16384,16069,15137,13623,11585,9102,6270,3196,0,-3196,-6270,-9102,-11585,-13623,-15137,-16069,-16384,-16069,-15137,-13623,-11585,-9102,-6270,-3196,0};
static int W,H,PW,PH,plane_x,alt,pos,speed,route,state,passengers,score,paused,phase;static u8 *fb,*screen;
static int sn(int a){a&=255;int i=a>>3,f=a&7;return sine[i]+(sine[i+1]-sine[i])*f/8;}
static int ab(int x){return x<0?-x:x;}
static void rect(int x,int y,int w,int h,int c){if(x<0){w+=x;x=0;}if(y<0){h+=y;y=0;}if(x+w>W)w=W-x;if(y+h>H)h=H-y;for(int j=0;j<h;j++)for(int i=0;i<w;i++)fb[(y+j)*W+x+i]=(u8)c;}
static void tri(int ax,int ay,int bx,int by,int cx,int cy,int col){int area=(bx-ax)*(cy-ay)-(by-ay)*(cx-ax);if(area<0){int t=bx;bx=cx;cx=t;t=by;by=cy;cy=t;area=-area;}if(!area)return;int x0=ax<bx?ax:bx;if(cx<x0)x0=cx;int x1=ax>bx?ax:bx;if(cx>x1)x1=cx;int y0=ay<by?ay:by;if(cy<y0)y0=cy;int y1=ay>by?ay:by;if(cy>y1)y1=cy;if(x0<0)x0=0;if(y0<0)y0=0;if(x1>=W)x1=W-1;if(y1>=H)y1=H-1;if(x0>x1||y0>y1)return;int a0=-(cy-by),b0=cx-bx,a1=-(ay-cy),b1=ax-cx,a2=-(by-ay),b2=bx-ax;for(int y=y0;y<=y1;y++){int e0=a0*(x0-bx)+b0*(y-by),e1=a1*(x0-cx)+b1*(y-cy),e2=a2*(x0-ax)+b2*(y-ay);u8*row=fb+y*W;for(int x=x0;x<=x1;x++){if((e0|e1|e2)>=0)row[x]=col;e0+=a0;e1+=a1;e2+=a2;}}}
typedef struct {int x,y,ok;} Pt;
static Pt project(int x,int height,int z){Pt p={0,0,0};int dz=z-pos;if(dz<70)return p;int focal=H*6/5;p.x=W/2+(x-plane_x)*focal/dz;p.y=H*35/100+(alt+40-height)*focal/dz;if(p.x< -2000)p.x=-2000;if(p.x>2000)p.x=2000;if(p.y< -2000)p.y=-2000;if(p.y>2000)p.y=2000;p.ok=1;return p;}
static void quad(Pt a,Pt b,Pt c,Pt d,int col){if(!a.ok||!b.ok||!c.ok||!d.ok)return;tri(a.x,a.y,b.x,b.y,c.x,c.y,col);tri(a.x,a.y,c.x,c.y,d.x,d.y,col);}
static void runway_band(int x0,int x1,int z0,int z1,int col){
    int near=pos+70;
    if(z1<=near)return;
    if(z0<near)z0=near;
    quad(project(x0,0,z0),project(x1,0,z0),project(x1,0,z1),project(x0,0,z1),col);
}
static void mountain(int x,int z,int size,int height){Pt a=project(x-size,0,z),b=project(x, height,z),c=project(x+size,0,z),d=project(x+size/3,0,z-130);if(a.ok&&b.ok&&c.ok){tri(a.x,a.y,b.x,b.y,c.x,c.y,185);if(d.ok)tri(b.x,b.y,d.x,d.y,c.x,c.y,190);}}
static void scenery(void){int sky=123;rect(0,0,W,H,sky);rect(0,H*35/100,W,H,(route%4)==2?140:116);
 /* mountains and low hills are perspective-projected world landmarks */
 for(int i=8;i>=0;i--){int z=(i+1)*600+400;int shift=sn(i*19+route*30)*180/16384;mountain(-1100+shift,z,500,220+(i%3)*65);mountain(1100-shift,z,450,220+(i%4)*55);}
 runway_band(-150,150,RW0,RW1,187);
 for(int i=0;i<8;i++){int z=RW0+55+i*112;runway_band(-8,8,z,z+48,199);}
 for(int side=-1;side<=1;side+=2){int xx=side*145;runway_band(xx-4,xx+4,RW0,RW1,199);}
 /* simple cockpit with flight instruments */
 tri(0,H,W/3,H-25,W/2,H,42);tri(W,H,W*2/3,H-25,W/2,H,42);rect(W/2-45,H-27,90,27,42);rect(W/2-25,H-20,50,3,175);rect(W/2-2,H-22,4,12,175);
}
static int init_size(int w,int h){if(w<160||h<100)return 0;PW=w;PH=h;W=w/2;H=h/2;fb=api->malloc((u32)W*H);screen=api->malloc((u32)PW*PH);return fb&&screen;}
static void out(const char*s,int x,int y,int c){api->text(x,y,s,c,-1);}
static void number(int value,int x,int y,int c){char b[16],r[16];int n=0,j=0;if(value<0){b[j++]='-';value=-value;}if(!value)r[n++]='0';while(value&&n<10){r[n++]=(char)('0'+value%10);value/=10;}while(n)b[j++]=r[--n];b[j]=0;out(b,x,y,c);}
static void render(void){scenery();for(int y=0;y<PH;y++)for(int x=0;x<PW;x++)screen[y*PW+x]=fb[(y/2)*W+x/2];api->blit_rect(screen,PW,PH,0,0,PW,PH);api->fill_rect(0,0,PW,42,42);out(phase?"PICO FLIGHT  /  APPROACH":"PICO FLIGHT  /  TAKEOFF",12,7,15);out(places[route],12,23,38);out("ALT",PW-238,7,15);number(alt,PW-204,7,15);out("SPD",PW-148,7,15);number(speed,PW-114,7,15);out("DIST",PW-238,23,15);number(phase?(RW0-pos>0?RW0-pos:0):(RW1-pos>0?RW1-pos:0),PW-194,23,15);out("PAX",PW-100,23,15);number(passengers,PW-65,23,15);
 api->fill_rect(0,PH-43,PW,43,42);out("Arrows: steer/climb  W/S: speed  J/K: destination",12,PH-36,15);out(phase?"Land low and slow on the runway":"Accelerate to 120; hold Up to take off",12,PH-20,38);
 if(state){int bw=PW-80;if(bw>470)bw=470;int x=(PW-bw)/2,y=PH/2-48;api->fill_rect(x,y,bw,108,38);api->fill_rect(x,y,bw,3,95);if(state==1){out("LANDING COMPLETE!",x+18,y+18,35);out("Passengers safely arrived.",x+18,y+40,36);out("Press N for your next destination.",x+18,y+67,35);}else{out("APPROACH UNSUCCESSFUL",x+18,y+18,204);out("Stay aligned and land at low speed.",x+18,y+40,35);out("Press R to try again.",x+18,y+67,36);}}else if(paused)out("PAUSED",PW/2-24,PH/2,15);
}
static void reset(void){plane_x=0;alt=0;pos=RW0;speed=80;phase=0;state=paused=0;passengers=12+(route%10)*7;}
static void step(int dt){if(state||paused)return;if(dt>60)dt=60;if(api->keydown(SC_LEFT))plane_x-=150*dt/1000;if(api->keydown(SC_RIGHT))plane_x+=150*dt/1000;if(api->keydown(SC_UP)&&(phase||speed>=120))alt+=45*dt/1000;if(api->keydown(SC_DOWN)&&phase)alt-=45*dt/1000;if(alt>500)alt=500;if(alt<0)alt=0;pos+=speed*dt/1000;
 if(!phase){if(ab(plane_x)>135||pos>RW1){state=2;return;}if(alt>=60){phase=1;pos=0;alt=220;plane_x=0;}return;}
 if(alt==0){if(pos>=RW0&&pos<=RW1&&ab(plane_x)<130&&speed<=165&&speed>=65){state=1;score+=passengers;}else state=2;}if(pos>RW1+300)state=2;}
int app_main(int argc,char**argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->cursor(0);int w,h;api->gfx_size(&w,&h);if(!init_size(w,h)){api->puts("Pico Flight: not enough memory\n");return 1;}reset();u32 last=api->ms();while(1){u32 now=api->ms();int dt=(int)(now-last);if(dt<24){api->sleep(4);continue;}last=now;int nw,nh;api->gfx_size(&nw,&nh);if(nw!=PW||nh!=PH){api->free(fb);api->free(screen);if(!init_size(nw,nh))return 1;}int k,handled=0;while(handled++<24&&(k=api->poll())){if(k==27||k==KEY_F4)goto done;else if(k=='r'||k=='R')reset();else if(k=='n'||k=='N'){if(state==1){route=(route+1)%ROUTES;reset();}}else if(k=='j'||k=='J'){route=(route+ROUTES-1)%ROUTES;reset();}else if(k=='k'||k=='K'){route=(route+1)%ROUTES;reset();}else if(k=='w'||k=='W'){speed+=10;if(speed>220)speed=220;}else if(k=='s'||k=='S'){speed-=10;if(speed<50)speed=50;}else if(k=='p'||k=='P')paused=!paused;}step(dt);render();}done:api->free(fb);api->free(screen);api->cursor(1);api->gfx_mode(0);return 0;}
