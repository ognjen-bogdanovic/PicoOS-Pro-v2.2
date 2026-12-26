/* Pico Clock - clock, stopwatch and countdown timer. No files needed. */
#include "picoapp.h"
#define BG 32
#define PAPER 38
#define INK 35
#define MUTED 36
#define CLK_BLUE 95
#define DARK 42
static int W,H,view,dirty=1,runwatch,runtimer,alarm;static u32 watch_ms,timer_ms=300000,last;
static void rect(int x,int y,int w,int h,int c){if(w>0&&h>0)api->fill_rect(x,y,w,h,c);}
static void text(int x,int y,const char*s,int c){api->text(x,y,s,c,-1);}
static void box(int x,int y,int w,int h,int border,int fill){rect(x,y,w,h,border);rect(x+1,y+1,w-2,h-2,fill);}
static void append2(char*s,int *p,int n){s[(*p)++]=(char)('0'+(n/10)%10);s[(*p)++]=(char)('0'+n%10);}
static void timefmt(char*s,u32 ms){u32 sec=ms/1000;int i=0;append2(s,&i,(int)((sec/3600)%100));s[i++]=':';append2(s,&i,(int)((sec/60)%60));s[i++]=':';append2(s,&i,(int)(sec%60));s[i]=0;}
static void datefmt(char*s,int year,int month,int day){int i=0;append2(s,&i,day);s[i++]='-';append2(s,&i,month);s[i++]='-';s[i++]=(char)('0'+(year/1000)%10);s[i++]=(char)('0'+(year/100)%10);append2(s,&i,year%100);s[i]=0;}
static void drawbutton(int x,int y,int w,const char*s,int active){box(x,y,w,30,active?CLK_BLUE:34,active?CLK_BLUE:PAPER);text(x+8,y+7,s,active?15:INK);}
static void draw(void){rect(0,0,W,H,BG);rect(0,0,W,50,DARK);text(16,16,"PICO CLOCK",15);text(124,16,"Time, stopwatch and timer",38);
 drawbutton(15,60,94,"1 Clock",view==0);drawbutton(114,60,118,"2 Stopwatch",view==1);drawbutton(237,60,94,"3 Timer",view==2);
 int x=20,y=110,w=W-40,h=H-155;if(w<10)w=10;if(h<40)h=40;box(x,y,w,h,34,PAPER);char s[24];
 if(view==0){int hh=0,mm=0,ss=0,yr=0,mo=0,day=0;api->clock(&hh,&mm,&ss,&yr,&mo,&day);int i=0;append2(s,&i,hh);s[i++]=':';append2(s,&i,mm);s[i++]=':';append2(s,&i,ss);s[i]=0;text(x+18,y+22,"CURRENT TIME",MUTED);text(x+18,y+52,s,INK);datefmt(s,yr,mo,day);text(x+18,y+82,s,CLK_BLUE);text(x+18,y+116,"Time from the computer clock",MUTED);}
 else if(view==1){timefmt(s,watch_ms);text(x+18,y+22,"STOPWATCH",MUTED);text(x+18,y+52,s,INK);text(x+18,y+82,runwatch?"Running":"Paused",CLK_BLUE);text(x+18,y+116,"Space: start/pause   R: reset",MUTED);}
 else {timefmt(s,timer_ms);text(x+18,y+22,"COUNTDOWN",MUTED);text(x+18,y+52,s,INK);text(x+18,y+82,alarm?"Time is up!":runtimer?"Running":"Paused",CLK_BLUE);text(x+18,y+116,"+ / -: minutes   Space: start/pause",MUTED);text(x+18,y+140,"R: reset to five minutes",MUTED);}
 rect(0,H-25,W,25,PAPER);text(15,H-20,"Choose 1-3  |  Esc: close",MUTED);dirty=0;}
static void tick(u32 now){u32 d=now-last;last=now;if(runwatch){if(0xffffffffu-watch_ms<d){watch_ms=0xffffffffu;runwatch=0;}else watch_ms+=d;}if(runtimer){if(d>=timer_ms){timer_ms=0;runtimer=0;alarm=1;api->beep(800,180);}else timer_ms-=d;}}
static void control(int k){if(k>='1'&&k<='3'){view=k-'1';dirty=1;return;}if(view==1){if(k==' '){runwatch=!runwatch;dirty=1;}else if(k=='r'||k=='R'){runwatch=0;watch_ms=0;dirty=1;}}else if(view==2){if(k==' '){if(timer_ms){runtimer=!runtimer;alarm=0;}dirty=1;}else if(k=='r'||k=='R'){runtimer=alarm=0;timer_ms=300000;dirty=1;}else if((k=='+'||k=='=')&&!runtimer){if(timer_ms<=5939000)timer_ms+=60000;alarm=0;dirty=1;}else if(k=='-'&&!runtimer){if(timer_ms>=60000)timer_ms-=60000;else timer_ms=0;alarm=0;dirty=1;}}}
int app_main(int argc,char**argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->cursor(0);api->gfx_size(&W,&H);last=api->ms();u32 frame=last;int old=0;while(1){u32 now=api->ms();tick(now);int w,h;api->gfx_size(&w,&h);if(w!=W||h!=H){W=w;H=h;dirty=1;}int k=api->poll();if(k==27||k==KEY_F4)break;if(k)control(k);int mx=0,my=0,b=0;if(api->mouse_px(&mx,&my,&b)){if((b&1)&&!(old&1)&&my>=60&&my<90){if(mx>=15&&mx<109)control('1');else if(mx>=114&&mx<232)control('2');else if(mx>=237&&mx<331)control('3');}old=b;}if(now-frame>=200){frame=now;dirty=1;}if(dirty)draw();api->sleep(20);}api->cursor(1);api->gfx_mode(0);return 0;}
