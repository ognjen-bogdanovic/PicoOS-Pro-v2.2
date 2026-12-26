/* Pico Builder: editable isometric block world, saved to verified USB. */
#include "picoapp.h"
#define GRID 12
#define INK 35
#define MUTED 36
#define PAPER 38
#define ACC 95
#define DARK 42
typedef struct{u8 height,type;} Block;
typedef struct{char magic[8];Block block[GRID*GRID];} World;
static World world;static int W,H,cx=5,cy=5,material=1,changed,dirty=1,canundo,undo_idx;static Block undo_block;static char status[96]="Arrows move. 1-5 material. Space build. Backspace remove.";
static const char*const names[]={"","GRASS","STONE","WOOD","SAND","WATER"};
static const int topcolors[]={0,121,188,136,41,123},leftcolors[]={0,92,184,108,157,107},rightcolors[]={0,88,182,112,153,103};
static void cp(char*d,const char*s,int cap){int i=0;while(s[i]&&i<cap-1){d[i]=s[i];i++;}d[i]=0;}static void msg(const char*s){cp(status,s,sizeof status);dirty=1;}
static void fresh(void){for(u32 i=0;i<sizeof world;i++)((u8*)&world)[i]=0;cp(world.magic,"PBUILD1",8);for(int y=0;y<GRID;y++)for(int x=0;x<GRID;x++){Block*b=&world.block[y*GRID+x];b->height=1;b->type=(x<2&&y>7)?5:1;}changed=0;canundo=0;}
static int valid(const World*w){if(w->magic[0]!='P'||w->magic[1]!='B'||w->magic[2]!='U'||w->magic[3]!='I'||w->magic[4]!='L'||w->magic[5]!='D'||w->magic[6]!='1')return 0;for(int i=0;i<GRID*GRID;i++)if(w->block[i].height>5||w->block[i].type<1||w->block[i].type>5)return 0;return 1;}
static void save(void){char s[128];if(!api->persistence||api->persistence(s,sizeof s)<=0){msg("Verified USB storage required; world not saved.");return;}if(api->fs_write("Builder.pbd",(char*)&world,sizeof world)!=(int)sizeof world){msg("Save failed; edits remain in memory.");return;}changed=0;msg("World saved to Builder.pbd on USB.");}
static void open_world(void){static World tmp;if(changed){msg("Save your changes before opening a saved world.");return;}int n=api->fs_read("Builder.pbd",(char*)&tmp,sizeof tmp);if(n!=(int)sizeof tmp||!valid(&tmp)){msg("No valid saved world found; current world kept.");return;}world=tmp;canundo=0;msg("Opened Builder.pbd.");}
static void modify(int inc){int i=cy*GRID+cx;Block*b=&world.block[i];if(inc&&b->height>=5){msg("Maximum height is 5 blocks.");return;}if(!inc&&b->height==0){msg("Nothing left to remove here.");return;}undo_idx=i;undo_block=*b;canundo=1;if(inc){b->height++;b->type=(u8)material;}else b->height--;changed=1;msg("World changed. F6 saves; Z undoes the last edit.");}
static void undo(void){if(!canundo){msg("No edit to undo.");return;}world.block[undo_idx]=undo_block;canundo=0;changed=1;msg("Last edit undone. F6 saves.");}
static void rect(int x,int y,int w,int h,int c){if(w>0&&h>0)api->fill_rect(x,y,w,h,c);}static void text(int x,int y,const char*s,int c){api->text(x,y,s,c,-1);}
/* Diamond with one-pixel horizontal spans. */
static void diamond(int x,int y,int size,int col){int half=size/2;if(half<1)half=1;for(int j=-half;j<=half;j++){int a=j<0?-j:j,hw=size-(size*a/half);rect(x-hw,y+j,2*hw+1,1,col);}}
static void block(int x,int y,int s,int h,int type,int selected){int depth=h*s/2;for(int k=depth;k>0;k--){int half=s/2;if(half<1)half=1;for(int j=-half;j<=half;j++){int a=j<0?-j:j,hw=s-(s*a/half);rect(x-hw,y+j+k,hw,1,leftcolors[type]);rect(x,y+j+k,hw+1,1,rightcolors[type]);}}diamond(x,y,s,topcolors[type]);if(selected){rect(x-3,y-2,7,5,15);rect(x-1,y-4,3,9,15);}}
static void number(char*b,int n){char a[12];int i=0,j=0;if(!n)a[i++]='0';while(n){a[i++]=(char)('0'+n%10);n/=10;}while(i)b[j++]=a[--i];b[j]=0;}
static void draw(void){rect(0,0,W,H,32);rect(0,0,W,50,DARK);text(15,16,"PICO BUILDER",15);text(155,16,changed?"Unsaved world":"Isometric creative world",38);int s=(W-38)/(GRID*2+2),sh=(H-130)/(GRID+4);if(s>sh)s=sh;if(s<3)s=3;int originx=W/2,originy=74+s*3;rect(0,51,W,H-125,123);for(int sum=0;sum<=2*(GRID-1);sum++)for(int y=0;y<GRID;y++){int x=sum-y;if(x<0||x>=GRID)continue;Block*b=&world.block[y*GRID+x];int px=originx+(x-y)*s,py=originy+(x+y)*s/2-b->height*s/2;block(px,py,s,b->height,b->type,x==cx&&y==cy);}rect(0,H-73,W,48,PAPER);text(12,H-69,"1 Grass  2 Stone  3 Wood  4 Sand  5 Water",MUTED);text(12,H-49,"Selected:",MUTED);text(92,H-49,names[material],ACC);char n[12];number(n,world.block[cy*GRID+cx].height);text(185,H-49,"Height:",MUTED);text(249,H-49,n,INK);text(285,H-49,"F6 save  |  F9 open",MUTED);rect(0,H-25,W,25,PAPER);text(12,H-20,status,MUTED);dirty=0;}
int app_main(int argc,char**argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->cursor(0);api->gfx_size(&W,&H);fresh();open_world();while(1){int w,h;api->gfx_size(&w,&h);if(w!=W||h!=H){W=w;H=h;dirty=1;}int k=api->poll();if(k==27||k==KEY_F4)break;else if(k==KEY_LEFT&&cx>0){cx--;dirty=1;}else if(k==KEY_RIGHT&&cx<GRID-1){cx++;dirty=1;}else if(k==KEY_UP&&cy>0){cy--;dirty=1;}else if(k==KEY_DOWN&&cy<GRID-1){cy++;dirty=1;}else if(k>='1'&&k<='5'){material=k-'0';dirty=1;}else if(k==' ')modify(1);else if(k==8||k==KEY_DEL)modify(0);else if(k=='z'||k=='Z')undo();else if(k==KEY_F6)save();else if(k==KEY_F9)open_world();if(dirty)draw();api->sleep(20);}api->cursor(1);api->gfx_mode(0);return 0;}
