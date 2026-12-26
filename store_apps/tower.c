/* Tower Defender: build, upgrade and defend against ten waves. */
#include "picoapp.h"
#include "assets/tower-background.h"
#define GW 12
#define GH 8
#define MAXEN 32
#define MAXTOW 48
#define PAPER 38
#define MUTED 36
#define DARK 42
#define ACC 95
static const int pathx[]={0,1,2,3,3,3,4,5,6,7,8,8,8,8,8,9,10,11};
static const int pathy[]={3,3,3,3,2,1,1,1,1,1,1,2,3,4,5,5,5,5};
#define PATHN ((int)(sizeof pathx/sizeof pathx[0]))
typedef struct{int x,y,type,level,cooldown,shotx,shoty,flash;}Tower;
typedef struct{int live,hp,maxhp,step,frac;}Enemy;
static Tower towers[MAXTOW];static Enemy enemies[MAXEN];static int W,H,tx,ty,money,hearts,wave,spawnleft,spawntimer,active,mode,nt,paused,speed;static u32 last;static char status[90]="Select a grass tile. 1/2/3 build; W starts wave.";
static void cp(char*d,const char*s,int cap){int i=0;while(s[i]&&i<cap-1){d[i]=s[i];i++;}d[i]=0;}static void msg(const char*s){cp(status,s,sizeof status);}
static int pathcell(int x,int y){for(int i=0;i<PATHN;i++)if(pathx[i]==x&&pathy[i]==y)return 1;return 0;}
static int towerat(int x,int y){for(int i=0;i<nt;i++)if(towers[i].x==x&&towers[i].y==y)return i;return -1;}
static void reset(void){for(int i=0;i<MAXEN;i++)enemies[i].live=0;nt=0;tx=1;ty=5;money=220;hearts=15;wave=0;active=mode=spawnleft=paused=0;speed=1;msg("Build on grass. W starts the first wave.");}
static void build(int type){static const int prices[]={70,100,140};if(mode)return;if(pathcell(tx,ty)||towerat(tx,ty)>=0){msg("Choose an empty grass tile.");return;}if(nt>=MAXTOW){msg("No room for more towers.");return;}int cost=prices[type-1];if(money<cost){msg("Not enough coins.");return;}money-=cost;Tower*t=&towers[nt++];t->x=tx;t->y=ty;t->type=type;t->level=1;t->cooldown=0;t->flash=0;msg("Tower built. U upgrades the selected tower.");}
static void upgrade(void){int i=towerat(tx,ty);if(i<0){msg("Select a tower to upgrade.");return;}Tower*t=&towers[i];if(t->level>=3){msg("Tower is already at maximum level.");return;}int cost=60+t->level*40;if(money<cost){msg("Not enough coins to upgrade.");return;}money-=cost;t->level++;msg("Tower upgraded!");}
static void sell(void){static const int prices[]={0,70,100,140};int i=towerat(tx,ty);if(mode||i<0){msg("Select a tower to sell.");return;}Tower*t=&towers[i];int k=t->level-1;money+=(prices[t->type]+100*k+20*k*(k-1))/2;for(int j=i;j<nt-1;j++)towers[j]=towers[j+1];nt--;msg("Tower sold for half its total cost.");}
static void begin_wave(void){if(mode)return;if(active){msg("The wave is already running.");return;}wave++;spawnleft=4+wave*2;spawntimer=0;active=1;msg("Wave started! Defend the road.");}
static void spawn(void){for(int i=0;i<MAXEN;i++)if(!enemies[i].live){Enemy*e=&enemies[i];e->live=1;e->maxhp=e->hp=18+wave*5;e->step=e->frac=0;spawnleft--;return;}}
static void pos(const Enemy*e,int*x,int*y){int a=e->step;if(a>=PATHN-1)a=PATHN-2;*x=pathx[a]*1000+(pathx[a+1]-pathx[a])*e->frac;*y=pathy[a]*1000+(pathy[a+1]-pathy[a])*e->frac;}
static void tick(int dt){if(mode||!active||paused)return;if(dt>70)dt=70;spawntimer-=dt;if(spawnleft>0&&spawntimer<=0){spawn();spawntimer=600;}for(int i=0;i<MAXEN;i++)if(enemies[i].live){Enemy*e=&enemies[i];e->frac+=(900+wave*35)*dt/1000;if(e->frac>=1000){e->frac-=1000;if(++e->step>=PATHN-1){e->live=0;hearts--;if(hearts<=0){mode=2;active=0;msg("The road fell. R: play again.");return;}}}}
 for(int i=0;i<nt;i++){Tower*t=&towers[i];if(t->flash>0)t->flash-=dt;if(t->cooldown>0)t->cooldown-=dt;if(t->cooldown>0)continue;int target=-1,progress=-1;int range=t->type==3?3000:t->type==1?2600:2100;for(int j=0;j<MAXEN;j++){Enemy*e=&enemies[j];if(!e->live)continue;int x,y;pos(e,&x,&y);int dx=x-t->x*1000,dy=y-t->y*1000;if(dx< -range||dx>range||dy< -range||dy>range)continue;if(dx*dx/1000+dy*dy/1000>range*range/1000)continue;int p=e->step*1000+e->frac;if(p>progress){progress=p;target=j;}}if(target>=0){static const int dmg[]={0,5,3,14},cd[]={0,600,230,1000};Enemy*e=&enemies[target];pos(e,&t->shotx,&t->shoty);t->flash=120;e->hp-=dmg[t->type]+(t->level-1)*(t->type==3?5:2);t->cooldown=cd[t->type];if(e->hp<=0){e->live=0;money+=10+wave;}}}
 int living=0;for(int i=0;i<MAXEN;i++)living+=enemies[i].live;if(!living&&!spawnleft){active=0;money+=45;if(wave==10){mode=1;msg("All ten waves defeated! R: play again.");}else msg("Wave cleared! Bonus 45 coins. W: next wave.");}}
/* Resize the artwork once per window size; game elements reflow independently. */
static u8 *background;static int bgw,bgh;
static void paint_background(void){
 if(W<=0||H<=0||W>2048||H>2048)return;
 if(!background||W!=bgw||H!=bgh){
  if(background)api->free(background);background=api->malloc((u32)W*H);bgw=W;bgh=H;
  if(background)for(int j=0;j<H;j++)for(int i=0;i<W;i++)background[j*W+i]=tower_art[(j*213/H)*320+i*320/W];
 }
 if(background)api->blit(background,W,H);
}
static void rect(int x,int y,int w,int h,int c){if(w>0&&h>0)api->fill_rect(x,y,w,h,c);}static void text(int x,int y,const char*s,int c){api->text(x,y,s,c,-1);}static void num(int x,int y,int n,int c){char a[12],b[12];int i=0,j=0;if(!n)a[i++]='0';while(n){a[i++]=(char)('0'+n%10);n/=10;}while(i)b[j++]=a[--i];b[j]=0;text(x,y,b,c);}
static void line(int x,int y,int X,int Y,int c){int dx=X-x,dy=Y-y,n=dx<0?-dx:dx,ay=dy<0?-dy:dy;if(ay>n)n=ay;if(n<1)n=1;for(int i=0;i<=n;i+=2)rect(x+dx*i/n,y+dy*i/n,2,2,c);}
static void draw(void){
 rect(0,0,W,H,32);paint_background();rect(0,0,W,48,DARK);rect(0,46,W,3,95);text(12,13,"TOWER DEFENDER",15);text(160,13,"WAVE",38);num(203,13,wave,15);text(232,13,"LIVES",38);num(281,13,hearts,15);text(321,13,"COINS",38);num(371,13,money,15);if(paused&&W>480)text(449,13,"PAUSED",41);
 int t=(W-32)/GW,th=(H-155)/GH;if(t>th)t=th;if(t>26)t=26;if(t<4)t=4;int ox=(W-GW*t)/2,oy=H-86-GH*t;if(oy<58)oy=58;
 for(int y=0;y<GH;y++)for(int x=0;x<GW;x++){int X=ox+x*t,Y=oy+y*t;int path=pathcell(x,y);if(path){rect(X,Y,t,t,108);rect(X+1,Y+1,t-2,t-2,136);rect(X+3+(x*7+y*3)%(t>8?t-7:1),Y+t/2,3,2,132);}}
 for(int i=0;i<nt;i++){Tower*q=&towers[i];int x=ox+q->x*t,y=oy+q->y*t,c=q->type==1?95:q->type==2?123:149;rect(x+t/7,y+t/4,t*5/7,t*3/5,35);rect(x+t/7+2,y+t/4+2,t*5/7-4,t*3/5-4,c);rect(x+t/3,y+t/8,t/3,t/2,38);rect(x+t/3+2,y+t/8+2,t/3-4,t/2-4,42);rect(x+t/2-1,y+t/8-2,4,t/3,38);for(int j=0;j<q->level;j++)rect(x+2+j*5,y+2,3,3,41);if(q->flash>0)line(x+t/2,y+t/2,ox+q->shotx*t/1000+t/2,oy+q->shoty*t/1000+t/2,41);}
 for(int i=0;i<MAXEN;i++)if(enemies[i].live){int x,y;pos(&enemies[i],&x,&y);x=ox+x*t/1000+t/2;y=oy+y*t/1000+t/2;rect(x-t/5-1,y-t/5-1,t*2/5+2,t*2/5+2,35);rect(x-t/5,y-t/5,t*2/5,t*2/5,220);rect(x-3,y-2,2,2,15);rect(x+2,y-2,2,2,15);rect(x-t/5,y-t/5-5,t*2/5,3,35);rect(x-t/5,y-t/5-5,(t*2/5)*enemies[i].hp/enemies[i].maxhp,2,121);}
 int x=ox+tx*t,y=oy+ty*t;rect(x,y,t-1,2,15);rect(x,y+t-3,t-1,2,15);rect(x,y,2,t-1,15);rect(x+t-3,y,2,t-1,15);
 rect(0,H-78,W,78,38);rect(0,H-78,W,2,34);text(12,H-70,"1 Arrow 70 | 2 Rapid 100 | 3 Cannon 140 | U upgrade",36);text(12,H-49,"Arrows select  S sell  W wave  P pause  F speed",36);rect(0,H-25,W,25,32);text(12,H-20,status,36);
}
int app_main(int argc,char**argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->cursor(0);api->gfx_size(&W,&H);reset();last=api->ms();int old=0;while(1){u32 now=api->ms();int dt=(int)(now-last);if(dt<35){api->sleep(8);continue;}last=now;int w,h;api->gfx_size(&w,&h);W=w;H=h;int k=api->poll();if(k==27||k==KEY_F4)break;else if(k==KEY_LEFT&&tx>0)tx--;else if(k==KEY_RIGHT&&tx<GW-1)tx++;else if(k==KEY_UP&&ty>0)ty--;else if(k==KEY_DOWN&&ty<GH-1)ty++;else if(k>='1'&&k<='3')build(k-'0');else if(k=='u'||k=='U')upgrade();else if(k=='s'||k=='S')sell();else if(k=='p'||k=='P'){paused=!paused;msg(paused?"Paused. P resumes.":"Resumed.");}else if(k=='f'||k=='F'){speed=speed==1?2:1;msg(speed==2?"Speed 2x.":"Speed 1x.");}else if(k=='w'||k=='W')begin_wave();else if(k=='r'||k=='R')reset();int mx=0,my=0,mb=0;if(api->mouse_px(&mx,&my,&mb)){if((mb&1)&&!(old&1)){int t=(W-32)/GW,th=(H-155)/GH;if(t>th)t=th;if(t>26)t=26;if(t<4)t=4;int ox=(W-GW*t)/2,oy=H-86-GH*t;if(oy<58)oy=58;if(mx>=ox&&mx<ox+GW*t&&my>=oy&&my<oy+GH*t){tx=(mx-ox)/t;ty=(my-oy)/t;}}old=mb;}tick(dt);if(speed==2)tick(dt);draw();}if(background)api->free(background);background=0;api->cursor(1);api->gfx_mode(0);return 0;}
