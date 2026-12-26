/* Pico Farm: small offline garden with crops, water and harvest economy. */
#include "picoapp.h"
#include "assets/farm-background.h"
#define FW 8
#define FH 6
#define INK 35
#define MUTED 36
#define PAPER 38
#define ACC 95
#define DARK 42
typedef struct{u8 crop,stage,water;}Plot;
typedef struct{char magic[8];int day,coins;Plot p[FW*FH];}Farm;
static Farm farm;static int W,H,x=2,y=2,changed,dirty=1;static char status[96]="Select a plot. 1 wheat, 2 carrot, 3 tomato.";
static const int cost[]={0,5,8,12,16,20,24},price[]={0,12,20,30,39,49,60};static const char*const cropname[]={"EMPTY","WHEAT","CARROT","TOMATO","CORN","BERRY","PUMPKIN"};
static void cp(char*d,const char*s,int cap){int i=0;while(s[i]&&i<cap-1){d[i]=s[i];i++;}d[i]=0;}static void msg(const char*s){cp(status,s,sizeof status);dirty=1;}
static void fresh(void){for(u32 i=0;i<sizeof farm;i++)((u8*)&farm)[i]=0;cp(farm.magic,"PFARM1",8);farm.day=1;farm.coins=100;changed=0;}
static int valid(const Farm*f){if(f->magic[0]!='P'||f->magic[1]!='F'||f->magic[2]!='A'||f->magic[3]!='R'||f->magic[4]!='M'||f->magic[5]!='1'||f->day<1||f->day>999999||f->coins<0||f->coins>10000000)return 0;for(int i=0;i<FW*FH;i++)if(f->p[i].crop>6||f->p[i].stage>3||f->p[i].water>1||(!f->p[i].crop&&(f->p[i].stage||f->p[i].water)))return 0;return 1;}
static void save(void){char s[128];if(!api->persistence||api->persistence(s,sizeof s)<=0){msg("Verified USB storage required; farm not saved.");return;}if(api->fs_write("Farm.pfm",(char*)&farm,sizeof farm)!=(int)sizeof farm){msg("Save failed; changes remain in memory.");return;}changed=0;msg("Farm saved to USB.");}
static void load(void){static Farm f;if(changed){msg("Save changes before opening a saved farm.");return;}int n=api->fs_read("Farm.pfm",(char*)&f,sizeof f);if(n!=(int)sizeof f||!valid(&f)){msg("No valid saved farm. Start planting!");return;}farm=f;msg("Farm loaded from USB.");}
static void plant(int c){Plot*p=&farm.p[y*FW+x];if(p->crop){msg("Plot is occupied. Harvest it first.");return;}if(farm.coins<cost[c]){msg("Not enough coins for these seeds.");return;}farm.coins-=cost[c];p->crop=(u8)c;p->stage=p->water=0;changed=1;msg("Seeds planted. Press W to water them.");}
static void water(void){Plot*p=&farm.p[y*FW+x];if(!p->crop){msg("Plant seeds here first.");return;}if(p->stage==3){msg("This crop is ready to harvest.");return;}if(p->water){msg("This plot is already watered today.");return;}p->water=1;changed=1;msg("Watered. Press D to begin the next day.");}
static void harvest(void){Plot*p=&farm.p[y*FW+x];if(!p->crop||p->stage<3){msg("This crop is not ready to harvest.");return;}farm.coins+=price[p->crop];p->crop=p->stage=p->water=0;changed=1;msg("Harvest sold! Coins added to your farm.");}
static void water_all(void){int n=0;for(int i=0;i<FW*FH;i++){Plot*p=&farm.p[i];if(p->crop&&p->stage<3&&!p->water){p->water=1;n++;}}if(n){changed=1;msg("All growing crops watered.");}else msg("No crops need water today.");}
static void harvest_all(void){int n=0;for(int i=0;i<FW*FH;i++){Plot*p=&farm.p[i];if(p->crop&&p->stage==3){farm.coins+=price[p->crop];p->crop=p->stage=p->water=0;n++;}}if(n){changed=1;msg("All ripe crops harvested and sold!");}else msg("No crops are ripe yet.");}
static void nextday(void){if(farm.day>=999999){msg("The calendar is full.");return;}farm.day++;for(int i=0;i<FW*FH;i++){Plot*p=&farm.p[i];if(p->crop&&p->stage<3&&p->water)p->stage++;p->water=0;}changed=1;msg("New day! Water plants again to help them grow.");}
/* Resize the artwork once per window size; game elements reflow independently. */
static u8 *background;static int bgw,bgh;
static void paint_background(void){
 if(W<=0||H<=0||W>2048||H>2048)return;
 if(!background||W!=bgw||H!=bgh){
  if(background)api->free(background);background=api->malloc((u32)W*H);bgw=W;bgh=H;
  if(background)for(int j=0;j<H;j++)for(int i=0;i<W;i++)background[j*W+i]=farm_art[(j*213/H)*320+i*320/W];
 }
 if(background)api->blit(background,W,H);
}
static void rect(int x,int y,int w,int h,int c){if(w>0&&h>0)api->fill_rect(x,y,w,h,c);}static void text(int x,int y,const char*s,int c){api->text(x,y,s,c,-1);}static void num(int x,int y,int n,int c){char a[16],b[16];int i=0,j=0;if(!n)a[i++]='0';while(n){a[i++]=(char)('0'+n%10);n/=10;}while(i)b[j++]=a[--i];b[j]=0;text(x,y,b,c);}
static void draw(void){
 rect(0,0,W,H,32);paint_background();
 rect(0,0,W,48,DARK);rect(0,46,W,3,121);text(14,13,"PICO FARM",15);text(120,13,"DAY",38);num(152,13,farm.day,15);text(218,13,"COINS",38);num(270,13,farm.coins,15);if(changed&&W>410)text(367,13,"UNSAVED",41);
 int tw=(W-64)/FW,th=(H-166)/FH;if(tw>42)tw=42;if(th>22)th=22;if(tw<5)tw=5;if(th<5)th=5;
 int ox=(W-tw*FW)/2,oy=H-107-FH*th;if(oy<58)oy=58;rect(ox-8,oy-6,FW*tw+16,FH*th+14,108);rect(ox-5,oy-4,FW*tw+10,FH*th+9,132);
 for(int j=0;j<FH;j++)for(int i=0;i<FW;i++){
  Plot*p=&farm.p[j*FW+i];int X=ox+i*tw,Y=oy+j*th;int soil=p->water?108:132;
  rect(X+1,Y+1,tw-3,th-3,108);rect(X+2,Y+2,tw-5,th-6,soil);rect(X+3,Y+3,tw-8,2,p->water?112:136);
  rect(X+tw/5,Y+th-8,tw/4,1,108);rect(X+tw*3/5,Y+th-11,tw/5,1,108);
  if(p->crop){int mx=X+tw/2,my=Y+th-7,h=4+p->stage*4;rect(mx-1,my-h,3,h,88);rect(mx-6,my-h+3,6,3,121);rect(mx+2,my-h+1,6,3,121);if(p->stage>=2){int c=p->crop==1?41:p->crop==2?149:p->crop==3?220:p->crop==4?41:p->crop==5?245:149;rect(mx-3,my-h-3,7,6,c);if(p->stage==3){rect(mx-7,my-h+1,5,5,c);rect(mx+4,my-h+1,5,5,c);rect(mx-1,my-h-4,2,2,15);}}}
  if(i==x&&j==y){rect(X,Y,tw-1,2,15);rect(X,Y+th-3,tw-1,2,15);rect(X,Y,2,th-1,15);rect(X+tw-3,Y,2,th-1,15);}
 }
 rect(0,H-99,W,99,38);rect(0,H-99,W,2,34);Plot*p=&farm.p[y*FW+x];text(12,H-91,"PLOT",36);text(56,H-91,cropname[p->crop],95);text(160,H-91,"GROWTH",36);num(220,H-91,p->stage,35);text(233,H-91,"/3",36);if(p->water&&W>345)text(283,H-91,"WATERED",95);
 text(12,H-70,"1 Wheat  2 Carrot  3 Tomato  4 Corn  5 Berry  6 Pumpkin",36);
 text(12,H-49,"Arrows select W/A water H/B harvest D day F6 save F9 open",36);
 rect(0,H-25,W,25,32);text(12,H-20,status,36);dirty=0;}
int app_main(int argc,char**argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->cursor(0);api->gfx_size(&W,&H);fresh();load();int old=0;while(1){int w,h;api->gfx_size(&w,&h);if(w!=W||h!=H){W=w;H=h;dirty=1;}int k=api->poll();if(k==27||k==KEY_F4)break;else if(k==KEY_LEFT&&x>0){x--;dirty=1;}else if(k==KEY_RIGHT&&x<FW-1){x++;dirty=1;}else if(k==KEY_UP&&y>0){y--;dirty=1;}else if(k==KEY_DOWN&&y<FH-1){y++;dirty=1;}else if(k>='1'&&k<='6')plant(k-'0');else if(k=='a'||k=='A')water_all();else if(k=='b'||k=='B')harvest_all();else if(k=='w'||k=='W')water();else if(k=='h'||k=='H')harvest();else if(k=='d'||k=='D')nextday();else if(k==KEY_F6)save();else if(k==KEY_F9)load();int mx=0,my=0,mb=0;if(api->mouse_px(&mx,&my,&mb)){if((mb&1)&&!(old&1)){int tw=(W-64)/FW,th=(H-166)/FH;if(tw>42)tw=42;if(th>22)th=22;if(tw<5)tw=5;if(th<5)th=5;int ox=(W-tw*FW)/2,oy=H-107-FH*th;if(oy<58)oy=58;if(mx>=ox&&mx<ox+FW*tw&&my>=oy&&my<oy+FH*th){x=(mx-ox)/tw;y=(my-oy)/th;dirty=1;}}old=mb;}if(dirty)draw();api->sleep(20);}if(background)api->free(background);background=0;api->cursor(1);api->gfx_mode(0);return 0;}
