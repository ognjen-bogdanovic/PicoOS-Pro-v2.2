/* Space Delivery: momentum-based spacecraft delivery through four routes. */
#include "picoapp.h"
#define LEFT 0x14b
#define RIGHT 0x14d
#define UP 0x148
#define DOWN 0x150
#define INK 35
#define MUTED 36
#define PAPER 38
#define DARK 42
#define ACC 95
static const int desty[]={110,280,130,290};
static const int ax[]={210,300,395},ay[]={140,280,200};
static int W,H,route,lives,fuel,score,mode,sx,sy,vx,vy,stationx,stationy;static u32 last,immune;static char status[96]="Deliver cargo. Slow down before docking.";
static void cp(char*d,const char*s,int cap){int i=0;while(s[i]&&i<cap-1){d[i]=s[i];i++;}d[i]=0;}static void msg(const char*s){cp(status,s,sizeof status);}
static int absn(int n){return n<0?-n:n;}
static void begin_route(u32 now){sx=60000;sy=200000;vx=vy=0;fuel=100000;stationx=540;stationy=desty[route];immune=now+1000;msg("Deliver cargo. Slow down before docking.");}
static void reset(void){route=0;lives=3;score=0;mode=0;u32 now=api->ms();begin_route(now);last=now;}
static void collision(u32 now){if((s32)(now-immune)<0)return;lives--;if(!lives){mode=2;msg("Ship lost. R starts a new mission.");}else{begin_route(now);msg("Collision! Cargo recovered; one ship lost.");}}
/* Coordinates use thousandths of a virtual pixel; velocity uses px/second. */
static void tick(int dt,u32 now,int l,int r,int u,int d){if(mode)return;if(dt>60)dt=60;int thrust=l||r||u||d;if(thrust&&fuel>0){vx+=(r-l)*210*dt/1000;vy+=(d-u)*210*dt/1000;fuel-=dt*7;if(fuel<0)fuel=0;}if(vx>250)vx=250;if(vx< -250)vx=-250;if(vy>250)vy=250;if(vy< -250)vy=-250;sx+=vx*dt;sy+=vy*dt;int x=sx/1000,y=sy/1000;if(x<15||x>585||y<15||y>385){collision(now);return;}for(int i=0;i<3;i++){int xx=x-ax[i],yy=y-ay[i];if(xx*xx+yy*yy<23*23){collision(now);return;}}int xx=x-stationx,yy=y-stationy;if(xx*xx+yy*yy<24*24){if(absn(vx)<=80&&absn(vy)<=80){score+=1000+fuel/1000;route++;if(route==4){mode=1;msg("All deliveries complete! R starts again.");}else{begin_route(now);msg("Cargo delivered! Next route unlocked.");}}else collision(now);}if(!fuel&&vx==0&&vy==0)msg("Out of fuel. R restarts the mission.");}
static void rect(int x,int y,int w,int h,int c){if(w>0&&h>0)api->fill_rect(x,y,w,h,c);}static void text(int x,int y,const char*s,int c){api->text(x,y,s,c,-1);}static void num(int x,int y,int n,int c){char a[12],b[12];int i=0,j=0;if(!n)a[i++]='0';while(n){a[i++]=(char)('0'+n%10);n/=10;}while(i)b[j++]=a[--i];b[j]=0;text(x,y,b,c);}
static void circle(int x,int y,int r,int c){for(int dy=-r;dy<=r;dy++){int dx=r;while(dx>0&&dx*dx+dy*dy>r*r)dx--;rect(x-dx,y+dy,dx*2+1,1,c);}}
static void draw(void){rect(0,0,W,H,32);rect(0,0,W,50,DARK);text(12,16,"SPACE DELIVERY",15);text(145,16,"ROUTE",38);num(193,16,route<4?route+1:4,15);text(225,16,"LIVES",38);num(273,16,lives,15);text(305,16,"FUEL",38);num(345,16,fuel/1000,15);int fw=W-30,fh=H-100;if(fw<60)fw=60;if(fh<40)fh=40;int ox=15,oy=58;rect(ox,oy,fw,fh,42);for(int i=0;i<60;i++){int x=(i*73+19)%600,y=(i*127+5)%400;rect(ox+x*fw/600,oy+y*fh/400,2,2,(i%3)?36:38);}for(int i=0;i<3;i++){int x=ox+ax[i]*fw/600,y=oy+ay[i]*fh/400,r=fw/45;if(r<4)r=4;circle(x,y,r,36);circle(x-r/3,y-r/3,r/3,37);}int tx=ox+stationx*fw/600,ty=oy+stationy*fh/400;rect(tx-16,ty-12,32,24,95);rect(tx-11,ty-7,22,14,38);rect(tx-24,ty-2,48,4,95);int x=ox+(sx/1000)*fw/600,y=oy+(sy/1000)*fh/400;rect(x-8,y-5,16,10,41);rect(x-3,y-9,6,18,41);rect(x-2,y-2,5,4,15);rect(0,H-25,W,25,PAPER);text(12,H-20,status,MUTED);text(15,H-45,"Arrows: thrust | Dock slow | R: restart",MUTED);}
int app_main(int argc,char**argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->cursor(0);api->gfx_size(&W,&H);reset();while(1){u32 now=api->ms();int dt=(int)(now-last);if(dt<25){api->sleep(5);continue;}last=now;int w,h;api->gfx_size(&w,&h);W=w;H=h;int k=api->poll();if(k==27||k==KEY_F4)break;else if(k=='r'||k=='R')reset();tick(dt,now,api->keydown(LEFT),api->keydown(RIGHT),api->keydown(UP),api->keydown(DOWN));draw();}api->cursor(1);api->gfx_mode(0);return 0;}
