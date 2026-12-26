/* Mountain Rider: side-scrolling downhill cycling, three trails. */
#include "picoapp.h"
#define LEFT 0x14b
#define RIGHT 0x14d
#define PAPER 38
#define MUTED 36
#define DARK 42
static const short sine[33]={0,3196,6270,9102,11585,13623,15137,16069,16384,16069,15137,13623,11585,9102,6270,3196,0,-3196,-6270,-9102,-11585,-13623,-15137,-16069,-15137,-13623,-11585,-9102,-6270,-3196,0};
static int W,H,x,y,vx,vy,route,lives,mode,grounded,checkpoint;static u32 last,immune;static char status[96]="Right: pedal | Left: brake | Space: jump rocks";
static int sn(int a){a&=255;int i=a>>3,f=a&7;return sine[i]+(sine[i+1]-sine[i])*f/8;}
static int terrain(int a){return 245+sn((a+route*120)/6)*35/16384+sn((a+route*80)/3)*10/16384;}
static void cp(char*d,const char*s,int cap){int i=0;while(s[i]&&i<cap-1){d[i]=s[i];i++;}d[i]=0;}static void msg(const char*s){cp(status,s,sizeof status);}
static void position(u32 now){x=checkpoint*1000;y=(terrain(checkpoint)-12)*1000;vx=50;vy=0;grounded=1;immune=now+1200;}
static void reset(void){route=0;lives=3;mode=checkpoint=0;u32 now=api->ms();position(now);last=now;msg("Right: pedal | Left: brake | Space: jump rocks");}
static void crash(u32 now){if((s32)(now-immune)<0)return;lives--;if(!lives){mode=2;msg("Ride over. R starts again.");return;}position(now);msg("Crash! Restarted at the last checkpoint.");}
static void jump(void){if(!mode&&grounded){vy=-260;grounded=0;}}
static void tick(int dt,u32 now,int left,int right){if(mode)return;if(dt>60)dt=60;if(right)vx+=110*dt/1000;if(left)vx-=180*dt/1000;if(vx<0)vx=0;if(vx>180)vx=180;vy+=600*dt/1000;if(vy>500)vy=500;x+=vx*dt;y+=vy*dt;int X=x/1000,floor=(terrain(X)-12)*1000;if(y>=floor){if(vy>430){crash(now);return;}y=floor;vy=0;grounded=1;}else grounded=0;for(int i=0;i<6;i++){int rock=450+i*500+route*35;if(X>=rock-8&&X<=rock+8&&grounded&&vx>55){crash(now);return;}}if(X>=2000&&checkpoint<2000){checkpoint=2000;msg("Checkpoint reached!");}if(X>=3600){route++;if(route==3){mode=1;msg("All three mountain trails complete! R restarts.");}else{checkpoint=0;position(now);msg("Trail complete! A new route begins.");}}}
static void rect(int x,int y,int w,int h,int c){if(w>0&&h>0)api->fill_rect(x,y,w,h,c);}static void text(int x,int y,const char*s,int c){api->text(x,y,s,c,-1);}static void num(int x,int y,int n,int c){char a[12],b[12];int i=0,j=0;if(!n)a[i++]='0';while(n){a[i++]=(char)('0'+n%10);n/=10;}while(i)b[j++]=a[--i];b[j]=0;text(x,y,b,c);}
static void line(int x1,int y1,int x2,int y2,int c){int dx=x2-x1,dy=y2-y1,n=dx<0?-dx:dx,ay=dy<0?-dy:dy;if(ay>n)n=ay;if(n<1)n=1;for(int i=0;i<=n;i+=2)rect(x1+dx*i/n,y1+dy*i/n,2,2,c);}
static void wheel(int x,int y,int r){for(int a=0;a<32;a++){int xx=x+sn(a*8+64)*r/16384,yy=y+sn(a*8)*r/16384;rect(xx,yy,2,2,35);}}
static void draw(void){rect(0,0,W,H,32);rect(0,0,W,50,DARK);text(12,16,"MOUNTAIN RIDER",15);text(152,16,"TRAIL",38);num(200,16,route<3?route+1:3,15);text(230,16,"LIVES",38);num(280,16,lives,15);text(310,16,"SPEED",38);num(360,16,vx,15);int gx=12,gy=58,gw=W-24,gh=H-100;rect(gx,gy,gw,gh,123);int X=x/1000,camera=X-135;for(int i=0;i<gw;i++){int wx=camera+i*400/gw;int mountain=130+sn((wx/3)+50)*32/16384;int my=gy+mountain*gh/350;rect(gx+i,my,1,gh-(my-gy),118);int ground=terrain(wx);int Y=gy+ground*gh/350;rect(gx+i,Y,1,gh-(Y-gy),121);rect(gx+i,Y,1,3,92);}for(int i=0;i<6;i++){int rock=450+i*500+route*35,rel=rock-camera;if(rel>=0&&rel<400){int rx=gx+rel*gw/400,ry=gy+terrain(rock)*gh/350;rect(rx-4,ry-7,9,7,187);}}int bx=gx+135*gw/400,by=gy+(y/1000)*gh/350;wheel(bx-8,by+6,6);wheel(bx+8,by+6,6);line(bx-8,by+6,bx,by-2,35);line(bx,by-2,bx+8,by+6,35);line(bx+8,by+6,bx-8,by+6,35);line(bx,by-2,bx-2,by-12,35);rect(bx-5,by-17,7,7,41);rect(0,H-25,W,25,PAPER);text(12,H-20,status,MUTED);}
int app_main(int argc,char**argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->cursor(0);api->gfx_size(&W,&H);reset();while(1){u32 now=api->ms();int dt=(int)(now-last);if(dt<30){api->sleep(5);continue;}last=now;int w,h;api->gfx_size(&w,&h);W=w;H=h;int k=api->poll();if(k==27||k==KEY_F4)break;else if(k=='r'||k=='R')reset();else if(k==' ')jump();tick(dt,now,api->keydown(LEFT),api->keydown(RIGHT));draw();}api->cursor(1);api->gfx_mode(0);return 0;}
