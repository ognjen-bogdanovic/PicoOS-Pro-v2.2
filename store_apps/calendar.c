/* Pico Calendar: offline Gregorian calendar and per-day notes. */
#include "picoapp.h"
#define MAXEVENTS 64
#define EVLEN 72
#define INK 35
#define MUTED 36
#define PAPER 38
#define CAL_BLUE 95
#define DARK 42
typedef struct{int date;char text[EVLEN];} Event;
typedef struct{char magic[8];int count;Event ev[MAXEVENTS];} Calendar;
static Calendar data;static int W,H,year,month,day,changed,dirty=1;static char status[96]="Arrows: choose day  |  PgUp/PgDn: month  |  F6: save";
static const char*const months[]={"January","February","March","April","May","June","July","August","September","October","November","December"};
static int length(const char*s){int n=0;while(s[n])n++;return n;}
static void copy(char*d,const char*s,int cap){int i=0;while(s[i]&&i<cap-1){d[i]=s[i];i++;}d[i]=0;}
static void msg(const char*s){copy(status,s,sizeof status);dirty=1;}
static int leap(int y){return y%4==0&&(y%100!=0||y%400==0);}
static int days(int y,int m){static const int d[]={31,28,31,30,31,30,31,31,30,31,30,31};return d[m-1]+(m==2&&leap(y));}
/* Monday=0. */
static int weekday(int y,int m,int d){static const int t[]={0,3,2,5,0,3,5,1,4,6,2,4};if(m<3)y--;int n=(y+y/4-y/100+y/400+t[m-1]+d)%7;return (n+6)%7;}
static int datekey(void){return year*10000+month*100+day;}
static int event_index(int key){for(int i=0;i<data.count;i++)if(data.ev[i].date==key)return i;return -1;}
static int valid(Calendar*c){if(c->magic[0]!='P'||c->magic[1]!='C'||c->magic[2]!='A'||c->magic[3]!='L'||c->magic[4]!='1'||c->count<0||c->count>MAXEVENTS)return 0;for(int i=0;i<c->count;i++){int k=c->ev[i].date,y=k/10000,m=k/100%100,d=k%100;if(y<1900||y>2099||m<1||m>12||d<1||d>days(y,m)||c->ev[i].text[EVLEN-1])return 0;for(int j=0;j<i;j++)if(c->ev[j].date==k)return 0;}return 1;}
static void init(void){for(u32 i=0;i<sizeof data;i++)((u8*)&data)[i]=0;copy(data.magic,"PCAL1",8);}
static void load(void){static Calendar tmp;int n=api->fs_read("Calendar.pca",(char*)&tmp,sizeof tmp);if(n==(int)sizeof tmp&&valid(&tmp)){data=tmp;msg("Saved calendar loaded.");}}
static void save(void){char st[128];if(!api->persistence||api->persistence(st,sizeof st)<=0){msg("USB storage not verified; calendar not saved.");return;}if(api->fs_write("Calendar.pca",(const char*)&data,sizeof data)!=(int)sizeof data){msg("Save failed; changes remain in memory.");return;}changed=0;msg("Calendar saved to USB.");}
static void rect(int x,int y,int w,int h,int c){if(w>0&&h>0)api->fill_rect(x,y,w,h,c);}
static void text(int x,int y,const char*s,int c){api->text(x,y,s,c,-1);}
static void box(int x,int y,int w,int h,int b,int c){rect(x,y,w,h,b);rect(x+1,y+1,w-2,h-2,c);}
static void number(int x,int y,int n,int c){char r[12],s[12];int i=0,j=0;if(!n)r[i++]='0';while(n){r[i++]=(char)('0'+n%10);n/=10;}while(i)s[j++]=r[--i];s[j]=0;text(x,y,s,c);}
static void draw(void){rect(0,0,W,H,32);rect(0,0,W,50,DARK);text(16,16,"PICO CALENDAR",15);text(148,16,changed?"Unsaved changes":"Your month at a glance",38);int gx=16,gw=W-32,cw=gw/7,gh=H-207;if(gh<96)gh=96;int rh=gh/6;box(16,58,gw,38,34,PAPER);text(28,68,"<",CAL_BLUE);text(54,68,months[month-1],INK);number(154,68,year,INK);text(W-40,68,">",CAL_BLUE);static const char*const wd[]={"Mon","Tue","Wed","Thu","Fri","Sat","Sun"};for(int i=0;i<7;i++)text(gx+i*cw+5,102,wd[i],MUTED);int start=weekday(year,month,1),limit=days(year,month);for(int d=1;d<=limit;d++){int p=start+d-1,x=gx+(p%7)*cw,y=124+(p/7)*rh;box(x,y,cw-2,rh-2,d==day?CAL_BLUE:34,d==day?40:PAPER);number(x+6,y+5,d,INK);int k=year*10000+month*100+d;if(event_index(k)>=0)rect(x+cw-11,y+7,5,5,CAL_BLUE);}int by=124+gh+8;text(18,by,"NOTE FOR",MUTED);number(92,by,day,INK);text(117,by,months[month-1],INK);int e=event_index(datekey());box(16,by+22,gw,27,34,PAPER);if(e>=0)text(23,by+28,data.ev[e].text,INK);else text(23,by+28,"Type a note for this day...",MUTED);rect(0,H-25,W,25,PAPER);text(12,H-20,status,MUTED);dirty=0;}
static void shift_day(int n){while(n>0){if(year==2099&&month==12&&day==31)break;if(++day>days(year,month)){day=1;if(++month>12){month=1;year++;}}n--;}while(n<0){if(year==1900&&month==1&&day==1)break;if(--day<1){if(--month<1){month=12;year--;}day=days(year,month);}n++;}dirty=1;}
static void shift_month(int n){int v=year*12+(month-1)+n;if(v<1900*12||v>2099*12+11)return;year=v/12;month=v%12+1;int d=days(year,month);if(day>d)day=d;dirty=1;}
static void typed(int k){int ix=event_index(datekey());if(k==8){if(ix<0)return;int n=length(data.ev[ix].text);if(n){data.ev[ix].text[n-1]=0;changed=dirty=1;}if(!data.ev[ix].text[0]){for(int i=ix;i<data.count-1;i++)data.ev[i]=data.ev[i+1];data.count--;}}else if(k>=32&&k<127){if(ix<0){if(data.count>=MAXEVENTS){msg("Calendar is full (64 dated notes).");return;}ix=data.count++;data.ev[ix].date=datekey();data.ev[ix].text[0]=0;}int n=length(data.ev[ix].text);if(n<EVLEN-1){data.ev[ix].text[n]=(char)k;data.ev[ix].text[n+1]=0;changed=dirty=1;}}}
int app_main(int argc,char**argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->cursor(0);api->gfx_size(&W,&H);int h,m,s;api->clock(&h,&m,&s,&year,&month,&day);if(year<1900||year>2099||month<1||month>12){year=2026;month=1;day=1;}if(day<1||day>days(year,month))day=1;init();load();int old=0;while(1){int w,hh;api->gfx_size(&w,&hh);if(w!=W||hh!=H){W=w;H=hh;dirty=1;}int k=api->poll();if(k==27||k==KEY_F4)break;else if(k==KEY_F6)save();else if(k==KEY_LEFT)shift_day(-1);else if(k==KEY_RIGHT)shift_day(1);else if(k==KEY_UP)shift_day(-7);else if(k==KEY_DOWN)shift_day(7);else if(k==KEY_PGUP)shift_month(-1);else if(k==KEY_PGDN)shift_month(1);else if(k)typed(k);int x=0,y=0,b=0;if(api->mouse_px(&x,&y,&b)){if((b&1)&&!(old&1)){if(y>=58&&y<96){if(x<50)shift_month(-1);else if(x>W-55)shift_month(1);}else{int gh=H-207;if(gh<96)gh=96;int rh=gh/6,cw=(W-32)/7;if(cw>0&&rh>0&&x>=16&&x<16+cw*7&&y>=124&&y<124+rh*6){int d=((y-124)/rh)*7+(x-16)/cw-weekday(year,month,1)+1;if(d>=1&&d<=days(year,month)){day=d;dirty=1;}}}}old=b;}if(dirty)draw();api->sleep(20);}api->cursor(1);api->gfx_mode(0);return 0;}
