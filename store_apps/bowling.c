/* Pico Bowling: ten-frame arcade bowling with real strike/spare scoring. */
#include "picoapp.h"
#define INK 35
#define MUTED 36
#define PAPER 38
#define ACC 95
#define DARK 42
#define ALLPINS 1023
static const int pinx[10]={0,-18,18,-36,0,36,-54,-18,18,54},piny[10]={0,28,28,56,56,56,84,84,84,84};
static int W,H,aim,power=60,power_dir=1,standing,rolls[21],nr,frame,ball,mode,score,impact,shotpower,fallen,seed;static u32 last;
static void number(char*out,int n){char a[16];int i=0,j=0;if(!n)a[i++]='0';while(n>0){a[i++]=(char)('0'+n%10);n/=10;}while(i)out[j++]=a[--i];out[j]=0;}
static int popcount(int m){int n=0;for(;m;m>>=1)n+=m&1;return n;}
static u32 rnd(void){seed=(int)((u32)seed*1664525u+1013904223u);return (u32)seed;}
/* Score only frames whose bonuses are known. The tenth is a simple sum. */
static int total_score(const int*r,int n){int i=0,total=0;for(int f=0;f<9;f++){if(i>=n)return total;if(r[i]==10){if(i+2>=n)return total;total+=10+r[i+1]+r[i+2];i++;}else{if(i+1>=n)return total;if(r[i]+r[i+1]==10){if(i+2>=n)return total;total+=10+r[i+2];}else total+=r[i]+r[i+1];i+=2;}}if(i<n)total+=r[i++];if(i<n)total+=r[i++];if(i<n)total+=r[i++];return total;}
static void reset(void){for(int i=0;i<21;i++)rolls[i]=0;nr=frame=ball=score=aim=0;power=60;power_dir=1;standing=ALLPINS;mode=0;seed=(int)(api->ms()|1);}
static void finish_roll(int knocked){if(nr>=21)return;int before=standing;standing&=~knocked;int n=popcount(before)-popcount(standing);rolls[nr++]=n;
 if(frame<9){if(ball==0&&n==10){frame++;ball=0;standing=ALLPINS;}else if(ball==0){ball=1;}else{frame++;ball=0;standing=ALLPINS;}}
 else if(ball==0){ball=1;if(n==10)standing=ALLPINS;}
 else if(ball==1){int first=rolls[nr-2];if(first==10){ball=2;if(n==10)standing=ALLPINS;}else if(first+n==10){ball=2;standing=ALLPINS;}else mode=2;}
 else mode=2;
 score=total_score(rolls,nr);if(mode!=2)mode=0;}
/* Ball travels up the lane. Pin collisions cascade toward the rear row. */
static int knock(int at,int p){int hit=0;for(int i=0;i<10;i++){if(!(standing&(1<<i)))continue;int direct=at-pinx[i];if(direct<0)direct=-direct;if(direct<=10)hit|=1<<i;}
 for(int row=0;row<3;row++){int original=hit;for(int a=0;a<10;a++)if(original&(1<<a))for(int b=0;b<10;b++){if(!(standing&(1<<b))||(hit&(1<<b))||piny[b]!=piny[a]+28)continue;int d=pinx[a]-pinx[b];if(d<0)d=-d;if(d<=18&&(int)(rnd()%100)<p){hit|=1<<b;}}}return hit;}
static void rect(int x,int y,int w,int h,int c){if(w>0&&h>0)api->fill_rect(x,y,w,h,c);}static void text(int x,int y,const char*s,int c){api->text(x,y,s,c,-1);}
static void draw(void){rect(0,0,W,H,32);rect(0,0,W,50,DARK);text(15,16,"PICO BOWLING",15);text(165,16,"FRAME",38);char b[16];number(b,frame+1);text(215,16,b,15);text(255,16,"SCORE",38);number(b,score);text(305,16,b,15);int lx=W/2-120,ly=65,lw=240,lh=H-120;if(lh<180)lh=180;rect(lx-10,ly-3,lw+20,lh+6,35);rect(lx,ly,lw,lh,41);rect(lx+12,ly+10,lw-24,lh-20,38);rect(lx+lw/2-1,ly+10,2,lh-20,34);for(int i=0;i<10;i++)if(standing&(1<<i)){int x=lx+lw/2+pinx[i],y=ly+32+piny[i]*2/3;rect(x-6,y-8,12,16,36);rect(x-5,y-7,10,14,15);rect(x-5,y-3,10,3,204);}int bx=lx+lw/2+aim,by=ly+lh-38;if(mode==1)by=ly+lh-38-(impact*(lh-70))/100;rect(bx-6,by-6,12,12,95);rect(bx-2,by-3,2,2,38);rect(lx+14,ly+lh-18,(lw-28)*power/100,6,95);text(14,H-48,"Left/Right: aim  |  Space: roll  |  R: restart",MUTED);if(mode==2)text(14,H-72,"GAME OVER - R plays again",ACC);rect(0,H-25,W,25,PAPER);if(mode==2){text(12,H-20,"Ten frames complete.",MUTED);}else if(mode==1){text(12,H-20,"Ball rolling...",MUTED);}else{if(ball==0)text(12,H-20,"First ball - choose aim and power.",MUTED);else text(12,H-20,"Next ball - try to clear the pins.",MUTED);}}
int app_main(int argc,char**argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->cursor(0);api->gfx_size(&W,&H);reset();last=api->ms();while(1){u32 now=api->ms();int dt=(int)(now-last);if(dt<30){api->sleep(5);continue;}last=now;if(dt>80)dt=80;int w,h;api->gfx_size(&w,&h);W=w;H=h;int k=api->poll();if(k==27||k==KEY_F4)break;else if(k=='r'||k=='R')reset();else if(mode==0&&k==KEY_LEFT){aim-=8;if(aim< -95)aim=-95;}else if(mode==0&&k==KEY_RIGHT){aim+=8;if(aim>95)aim=95;}else if(mode==0&&k==' '){mode=1;impact=0;shotpower=power;fallen=knock(aim,shotpower);}
 if(mode==0){power+=power_dir*dt/15;if(power>=100){power=100;power_dir=-1;}if(power<=30){power=30;power_dir=1;}}else if(mode==1){impact+=dt/8;if(impact>=100)finish_roll(fallen);}draw();}api->cursor(1);api->gfx_mode(0);return 0;}
