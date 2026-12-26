/* Deep Sea: underwater cave exploration with oxygen and five treasures. */
#include "picoapp.h"
#define MW 23
#define MH 15
#define SZ (MW*MH)
#define INK 35
#define MUTED 36
#define PAPER 38
#define ACC 95
#define DARK 42
static u8 wall[SZ],seen[SZ],loot[SZ];static short stack[SZ],queue[SZ],dist[SZ];static int W,H,px,py,air,found,mode,seed;static u32 last;static char status[96]="Collect five treasures, then return to the surface.";
static const int dx[]={1,0,-1,0},dy[]={0,1,0,-1};
static int ix(int x,int y){return y*MW+x;}static int inside(int x,int y){return x>0&&y>0&&x<MW-1&&y<MH-1;}
static u32 rnd(void){seed=(int)((u32)seed*1664525u+1013904223u);return (u32)seed;}
static void cp(char*d,const char*s,int cap){int i=0;while(s[i]&&i<cap-1){d[i]=s[i];i++;}d[i]=0;}static void msg(const char*s){cp(status,s,sizeof status);}
static void bfs(int x,int y){int head=0,tail=0;for(int i=0;i<SZ;i++)dist[i]=-1;queue[tail++]=(short)ix(x,y);dist[ix(x,y)]=0;while(head<tail){int p=queue[head++],xx=p%MW,yy=p/MW;for(int k=0;k<4;k++){int a=xx+dx[k],b=yy+dy[k];if(!inside(a,b))continue;int n=ix(a,b);if(!wall[n]&&dist[n]<0){dist[n]=dist[p]+1;queue[tail++]=(short)n;}}}}
static void generate(void){for(int i=0;i<SZ;i++){wall[i]=1;seen[i]=loot[i]=0;}int n=0;stack[n++]=(short)ix(1,1);wall[ix(1,1)]=0;seen[ix(1,1)]=1;while(n){int p=stack[n-1],x=p%MW,y=p/MW,opts[4],c=0;for(int k=0;k<4;k++){int a=x+dx[k]*2,b=y+dy[k]*2;if(inside(a,b)&&!seen[ix(a,b)])opts[c++]=k;}if(!c){n--;continue;}int k=opts[rnd()%(u32)c],a=x+dx[k]*2,b=y+dy[k]*2;wall[ix(x+dx[k],y+dy[k])]=wall[ix(a,b)]=0;seen[ix(a,b)]=1;stack[n++]=(short)ix(a,b);}bfs(1,1);int placed=0;for(int tries=0;tries<2000&&placed<5;tries++){int p=(int)(rnd()%SZ);if(!wall[p]&&!loot[p]&&dist[p]>=12){loot[p]=1;placed++;}}for(int p=0;placed<5&&p<SZ;p++)if(!wall[p]&&!loot[p]&&dist[p]>=5){loot[p]=1;placed++;}px=py=1;found=0;air=240000;mode=0;msg("Collect five treasures, then return to the surface.");}
static void reset(void){seed=(int)(api->ms()|1);generate();last=api->ms();}
static void step(int a,int b){if(mode)return;int x=px+a,y=py+b;if(!inside(x,y)||wall[ix(x,y)])return;px=x;py=y;if(loot[ix(x,y)]){loot[ix(x,y)]=0;found++;if(air<=210000)air+=30000;else air=240000;msg("Treasure found! Oxygen restored by 30 seconds.");}if(px==1&&py==1&&found==5){mode=1;msg("All treasure recovered! R starts a new dive.");}}
static void tick(u32 now){u32 d=now-last;last=now;if(mode)return;if(d>1000)d=1000;if((u32)air<=d){air=0;mode=2;msg("Out of oxygen. R starts a new dive.");}else air-=d;}
static void rect(int x,int y,int w,int h,int c){if(w>0&&h>0)api->fill_rect(x,y,w,h,c);}static void text(int x,int y,const char*s,int c){api->text(x,y,s,c,-1);}static void num(int x,int y,int n,int c){char a[12],b[12];int i=0,j=0;if(!n)a[i++]='0';while(n){a[i++]=(char)('0'+n%10);n/=10;}while(i)b[j++]=a[--i];b[j]=0;text(x,y,b,c);}
static void draw(void){rect(0,0,W,H,32);rect(0,0,W,50,DARK);text(14,16,"DEEP SEA",15);text(105,16,"TREASURE",38);num(180,16,found,15);text(195,16,"/ 5",38);text(245,16,"AIR",38);num(280,16,air/1000,15);text(320,16,"SECONDS",38);int t=(W-30)/MW,th=(H-103)/MH;if(t>th)t=th;if(t<2)t=2;int ox=(W-MW*t)/2,oy=57;for(int y=0;y<MH;y++)for(int x=0;x<MW;x++){int X=ox+x*t,Y=oy+y*t;if(wall[ix(x,y)]){rect(X,Y,t,t,35);rect(X+2,Y+2,t-3,t-3,42);}else{rect(X,Y,t,t,99);rect(X+t/3,Y+t/4,2,2,123);if(loot[ix(x,y)]){rect(X+t/5,Y+t/3,t*3/5,t/3,41);rect(X+t/3,Y+t/3,t/5,t/3,15);}}}int X=ox+t,Y=oy+t;rect(X+t/6,Y+t/6,t*2/3,t*2/3,found==5?121:38);X=ox+px*t;Y=oy+py*t;rect(X+t/7,Y+t/3,t*5/7,t/3,41);rect(X+t/3,Y+t/6,t/3,t/4,41);rect(X+t/3,Y+t/3,t/5,t/5,95);rect(0,H-25,W,25,PAPER);text(12,H-20,status,MUTED);}
int app_main(int argc,char**argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->cursor(0);api->gfx_size(&W,&H);reset();u32 paint=0;while(1){u32 now=api->ms();tick(now);int w,h;api->gfx_size(&w,&h);if(w!=W||h!=H){W=w;H=h;paint=0;}int k=api->poll();if(k==27||k==KEY_F4)break;else if(k=='r'||k=='R')reset();else if(k==KEY_LEFT)step(-1,0);else if(k==KEY_RIGHT)step(1,0);else if(k==KEY_UP)step(0,-1);else if(k==KEY_DOWN)step(0,1);if(now-paint>=150){draw();paint=now;}api->sleep(20);}api->cursor(1);api->gfx_mode(0);return 0;}
