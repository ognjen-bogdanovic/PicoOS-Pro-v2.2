/* Pico Cards: small offline note/task/idea cards stored as one USB file. */
#include "picoapp.h"
#define KEY_F7 0x96
#define KEY_F8 0x97
#define MAXCARDS 24
#define MAXTEXT 160
#define INK 35
#define MUTED 36
#define PAPER 38
#define CARD_BLUE 95
#define DARK 42
typedef struct {int kind,done;char content[MAXTEXT];} Card;
typedef struct {char magic[8];int count;Card card[MAXCARDS];} Board;
static Board board;static int W,H,sel,offset,changed,dirty=1,confirm_delete,confirm_exit;static char status[100]="F5 new  |  F6 save  |  F7 category  |  F8 delete";
static const char*const kinds[]={"NOTE","TASK","IDEA"};
static int length(const char*s){int n=0;while(s[n])n++;return n;}
static void copy(char*d,const char*s,int cap){int i=0;while(s[i]&&i<cap-1){d[i]=s[i];i++;}d[i]=0;}
static void msg(const char*s){copy(status,s,sizeof status);dirty=1;}
static void rect(int x,int y,int w,int h,int c){if(w>0&&h>0)api->fill_rect(x,y,w,h,c);}
static void text(int x,int y,const char*s,int c){api->text(x,y,s,c,-1);}
static void box(int x,int y,int w,int h,int b,int c){rect(x,y,w,h,b);rect(x+1,y+1,w-2,h-2,c);}
static void number(int x,int y,int n,int c){char s[8],r[8];int i=0,j=0;if(!n)r[i++]='0';while(n){r[i++]=(char)('0'+n%10);n/=10;}while(i)s[j++]=r[--i];s[j]=0;text(x,y,s,c);}
static void fresh(void){for(u32 i=0;i<sizeof board;i++)((u8*)&board)[i]=0;copy(board.magic,"PCARD1",8);board.count=1;sel=0;}
static int valid(const Board*b){if(b->magic[0]!='P'||b->magic[1]!='C'||b->magic[2]!='A'||b->magic[3]!='R'||b->magic[4]!='D'||b->magic[5]!='1'||b->count<1||b->count>MAXCARDS)return 0;for(int i=0;i<b->count;i++)if(b->card[i].kind<0||b->card[i].kind>2||b->card[i].done<0||b->card[i].done>1||b->card[i].content[MAXTEXT-1])return 0;return 1;}
static void save(void){char st[128];if(!api->persistence||api->persistence(st,sizeof st)<=0){msg("USB storage not verified. Changes not saved.");return;}if(api->fs_write("Cards.pca",(const char*)&board,sizeof board)!=(int)sizeof board){msg("Save failed; changes remain in memory.");return;}changed=0;msg("Saved Cards.pca to USB.");}
static int load(int manual){static Board tmp;if(changed&&manual){msg("Save changes before opening.");return 0;}int n=api->fs_read("Cards.pca",(char*)&tmp,sizeof tmp);if(n!=(int)sizeof tmp||!valid(&tmp)){if(manual)msg("No valid Cards.pca found; current cards kept.");return 0;}board=tmp;sel=offset=0;changed=0;msg("Opened saved Cards.pca.");return 1;}
static void wrapped(int x,int y,int w,const char*s){int cols=w/8;if(cols<1)return;int cx=0;for(int i=0;s[i]&&y<H-45;i++){if(cx>=cols){cx=0;y+=19;}char a[2]={s[i],0};text(x+cx*8,y,a,INK);cx++;}}
static void draw(void){rect(0,0,W,H,32);rect(0,0,W,50,DARK);text(15,16,"PICO CARDS",15);text(116,16,changed?"Unsaved changes":"Notes, tasks and ideas",38);int lw=W>460?160:90;rect(0,51,lw,H-76,PAPER);text(12,63,"CARDS",MUTED);number(66,63,board.count,MUTED);int rows=(H-125)/31;if(rows<1)rows=1;if(sel<offset)offset=sel;if(sel>=offset+rows)offset=sel-rows+1;for(int i=0;i<rows&&offset+i<board.count;i++){int n=offset+i,yy=88+i*31;box(8,yy,lw-16,27,n==sel?CARD_BLUE:34,n==sel?40:38);number(14,yy+6,n+1,INK);text(40,yy+6,kinds[board.card[n].kind],INK);}
 int x=lw+16,w=W-x-16;box(x,64,w,H-115,34,PAPER);Card*c=&board.card[sel];text(x+14,79,kinds[c->kind],CARD_BLUE);if(c->kind==1)text(x+100,79,c->done?"[x] DONE":"[ ] TO DO",INK);rect(x+14,105,w-28,1,34);wrapped(x+14,120,w-28,c->content);if(!c->content[0])text(x+14,120,"Type your card here...",MUTED);text(x+14,H-76,"Type | Tab: done | Up/Down: card",MUTED);
 rect(0,H-25,W,25,PAPER);text(12,H-20,status,MUTED);dirty=0;}
static void add(void){if(board.count>=MAXCARDS){msg("Board is full (24 cards maximum).");return;}sel=board.count++;Card*c=&board.card[sel];for(u32 i=0;i<sizeof *c;i++)((u8*)c)[i]=0;changed=1;msg("New card. Type your text; F7 changes category.");}
static void erase(void){for(int i=sel;i<board.count-1;i++)board.card[i]=board.card[i+1];board.count--;if(!board.count){board.count=1;Card*c=&board.card[0];for(u32 i=0;i<sizeof *c;i++)((u8*)c)[i]=0;}if(sel>=board.count)sel=board.count-1;changed=1;confirm_delete=0;msg("Card deleted. F6 saves the change.");}
static void input(int k){Card*c=&board.card[sel];int n=length(c->content);if(k==8){if(n){c->content[n-1]=0;changed=1;}}else if(k>=32&&k<=126&&n<MAXTEXT-1){c->content[n]=(char)k;c->content[n+1]=0;changed=1;}else return;confirm_exit=confirm_delete=0;dirty=1;}
int app_main(int argc,char**argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->cursor(0);api->gfx_size(&W,&H);fresh();load(0);int old=0;while(1){int w,h;api->gfx_size(&w,&h);if(w!=W||h!=H){W=w;H=h;dirty=1;}int k=api->poll();if(k){if(confirm_delete){if(k=='y'||k=='Y')erase();else{confirm_delete=0;msg("Deletion cancelled.");}}else if(k==27||k==KEY_F4){if(changed&&!confirm_exit){confirm_exit=1;msg("Unsaved changes. F6 to save, Esc again to discard.");}else break;}else if(k==KEY_F5){confirm_exit=0;add();}else if(k==KEY_F6){confirm_exit=0;save();}else if(k==KEY_F9){confirm_exit=0;load(1);}else if(k==KEY_F7){board.card[sel].kind=(board.card[sel].kind+1)%3;changed=1;confirm_exit=0;dirty=1;}else if(k==KEY_F8){confirm_delete=1;msg("Delete this card? Y = yes, any other key = no.");}else if(k==KEY_UP){if(sel>0)sel--;dirty=1;}else if(k==KEY_DOWN){if(sel<board.count-1)sel++;dirty=1;}else if(k=='\t'){if(board.card[sel].kind==1){board.card[sel].done=!board.card[sel].done;changed=1;dirty=1;}}else input(k);}
 int x=0,y=0,b=0;if(api->mouse_px(&x,&y,&b)){int lw=W>460?160:90;if((b&1)&&!(old&1)&&x<lw&&y>=88){int n=offset+(y-88)/31;if(n<board.count){sel=n;dirty=1;}}old=b;}if(dirty)draw();api->sleep(20);}api->cursor(1);api->gfx_mode(0);return 0;}
