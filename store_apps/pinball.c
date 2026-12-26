/* Pico Pinball: compact self-contained arcade table. Positions are 1/1000 px. */
#include "picoapp.h"
#define KEY_LEFT_SCAN 0x14b
#define KEY_RIGHT_SCAN 0x14d
#define BG 42
#define PAPER 38
#define INK 35
#define MUTED 36
#define ACC 95
static int W,H,ox,oy,scale,ballx,bally,vx,vy,balls,score,mode,leftkey,rightkey,hitcool[3];static u32 prev;
static const int bx[3]={150,250,200},by[3]={160,160,260};
static void rect(int x,int y,int w,int h,int c){if(w>0&&h>0)api->fill_rect(x,y,w,h,c);}
static int px(int x){return ox+x*scale/1000;}static int py(int y){return oy+y*scale/1000;}static int sz(int a){int n=a*scale/1000;return n>0?n:1;}
static void R(int x,int y,int w,int h,int c){rect(px(x),py(y),sz(w),sz(h),c);}
static void circle(int x,int y,int rad,int color){for(int dy=-rad;dy<=rad;dy++){int dx=rad;while(dx>0&&dx*dx+dy*dy>rad*rad)dx--;R(x-dx,y+dy,2*dx+1,1,color);}}
static void reset_ball(void){ballx=340000;bally=490000;vx=vy=0;mode=0;for(int i=0;i<3;i++)hitcool[i]=0;}
static void reset_game(void){score=0;balls=3;reset_ball();}
static void launch(void){if(mode==0){vx=-220;vy=-690;mode=1;}}
static void update(int dt){if(mode!=1)return;if(dt>40)dt=40;for(int i=0;i<3;i++)if(hitcool[i]>0)hitcool[i]-=dt;vy+=850*dt/1000;if(vy>740)vy=740;if(vy< -800)vy=-800;if(vx>650)vx=650;if(vx< -650)vx=-650;ballx+=vx*dt;bally+=vy*dt;int x=ballx/1000,y=bally/1000;
 if(x<29){ballx=29000;vx=vx<0?-vx:vx;}if(x>371){ballx=371000;vx=vx>0?-vx:vx;}if(y<48){bally=48000;vy=vy<0?-vy:vy;}
 for(int i=0;i<3;i++){int dx=ballx/1000-bx[i],dy=bally/1000-by[i],r2=dx*dx+dy*dy;if(r2<30*30&&r2>0){int dot=vx*dx+vy*dy;if(dot<0){vx-=2*dot*dx/r2;vy-=2*dot*dy/r2;if(!hitcool[i]){score+=100;hitcool[i]=200;}}}}
 /* flippers work on downward crossing and only when held. */
 x=ballx/1000;y=bally/1000;if(y>=498&&y<=525&&vy>0){if(leftkey&&x>=55&&x<=187){vy=-620;vx=(x<125?220:-120);bally=497000;score+=10;}else if(rightkey&&x>=213&&x<=345){vy=-620;vx=(x>275?-220:120);bally=497000;score+=10;}}
 if(y>570){balls--;if(balls>0)reset_ball();else mode=2;}}
static void line(int x1,int y1,int x2,int y2,int width,int c){int dx=x2-x1,dy=y2-y1,steps=dx<0?-dx:dx;int ay=dy<0?-dy:dy;if(ay>steps)steps=ay;if(!steps)steps=1;for(int i=0;i<=steps;i+=2)R(x1+dx*i/steps-width/2,y1+dy*i/steps-width/2,width,width,c);}
static void draw(void){rect(0,0,W,H,32);rect(0,0,W,38,BG);api->text(14,11,"PICO PINBALL",15,-1);api->text(150,11,"SCORE",38,-1);char out[16],rev[16];int n=score,i=0,j=0;if(!n)rev[i++]='0';while(n){rev[i++]=(char)('0'+n%10);n/=10;}while(i)out[j++]=rev[--i];out[j]=0;api->text(200,11,out,15,-1);api->text(W-75,11,"BALL",38,-1);out[0]=(char)('0'+balls);out[1]=0;api->text(W-32,11,out,15,-1);
 R(10,10,380,570,BG);R(18,38,364,530,34);R(23,43,354,520,33);
 R(30,55,340,8,95);for(int i=0;i<3;i++){circle(bx[i],by[i],23,i==2?41:95);circle(bx[i],by[i],14,38);circle(bx[i],by[i],8,i==2?41:95);}
 line(35,405,80,465,7,95);line(365,405,320,465,7,95);line(55,500,170,leftkey?478:520,12,41);line(345,500,230,rightkey?478:520,12,41);circle(ballx/1000,bally/1000,8,15);
 if(mode==0){api->text(W/2-52,py(325),"SPACE: LAUNCH",INK,-1);api->text(W/2-68,py(355),"ARROWS: FLIPPERS",INK,-1);}else if(mode==2){api->text(W/2-36,py(325),"GAME OVER",INK,-1);api->text(W/2-52,py(355),"R: PLAY AGAIN",INK,-1);}rect(0,H-25,W,25,PAPER);api->text(12,H-20,"Arrows: flippers  |  R: restart",MUTED,-1);}

int app_main(int argc,char**argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->cursor(0);api->gfx_size(&W,&H);reset_game();prev=api->ms();while(1){u32 now=api->ms();int dt=(int)(now-prev);if(dt<25){api->sleep(5);continue;}prev=now;int w,h;api->gfx_size(&w,&h);W=w;H=h;int sx=W*1000/400,sy=(H-65)*1000/580;scale=sx<sy?sx:sy;ox=(W-400*scale/1000)/2;oy=38+(H-63-580*scale/1000)/2;int k=api->poll();if(k==27||k==KEY_F4)break;else if(k==' ')launch();else if(k=='r'||k=='R')reset_game();leftkey=api->keydown(KEY_LEFT_SCAN);rightkey=api->keydown(KEY_RIGHT_SCAN);update(dt);draw();}api->cursor(1);api->gfx_mode(0);return 0;}
