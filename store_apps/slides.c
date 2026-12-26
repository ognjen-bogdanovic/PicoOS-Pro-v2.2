/* Pico Slides -- independent downloadable application for PicoOS Pro 2.2.
 * Compact offline slide editor; saves a single deck to verified USB storage. */
#include "picoapp.h"
#define KEY_F7 0x96
#define KEY_F8 0x97
#define MAXSLIDES 12
#define TITLE 64
#define BODY 320
#define SLBLUE 95
#define PAPER 38
#define INK 35
#define MUTED 36
#define BG 32
#define BORDER 34
#define DARK 42
typedef struct { char title[TITLE],body[BODY]; int theme; } Slide;
typedef struct { char magic[8]; int count,current; Slide slide[MAXSLIDES]; } Deck;
static Deck deck;static int W,H,focus,playing,dirty=1,changed,new_pending,delete_pending;static char status[96]="Tab edit  F6 save  F7 theme  F8 add  F9 open  F10 delete";
static int slen(const char*s){int n=0;while(s[n])n++;return n;}
static int seq(const char*a,const char*b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static void cp(char*d,const char*s,int cap){int i=0;while(s[i]&&i<cap-1){d[i]=s[i];i++;}d[i]=0;}
static void R(int x,int y,int w,int h,int c){if(w>0&&h>0)api->fill_rect(x,y,w,h,c);}
static void T(int x,int y,const char*s,int c){api->text(x,y,s,c,-1);}
static void box(int x,int y,int w,int h,int b,int c){R(x,y,w,h,b);R(x+1,y+1,w-2,h-2,c);}
static void number(char*b,int n){char r[12];int i=0,j=0;if(!n)r[i++]='0';while(n>0){r[i++]=(char)('0'+n%10);n/=10;}while(i)b[j++]=r[--i];b[j]=0;}
static void button(int x,int y,int w,const char*s,int active){box(x,y,w,28,active?SLBLUE:BORDER,active?SLBLUE:PAPER);T(x+8,y+6,s,active?15:INK);}
static void msg(const char*s){cp(status,s,sizeof status);dirty=1;}
static void fresh(void){for(unsigned i=0;i<sizeof deck;i++)((u8*)&deck)[i]=0;cp(deck.magic,"PSLD1",8);deck.count=1;cp(deck.slide[0].title,"My presentation",TITLE);cp(deck.slide[0].body,"Type your ideas here.",BODY);changed=0;}
static int valid(void){if(deck.magic[0]!='P'||deck.magic[1]!='S'||deck.magic[2]!='L'||deck.magic[3]!='D'||deck.magic[4]!='1'||deck.count<1||deck.count>MAXSLIDES||deck.current<0||deck.current>=deck.count)return 0;for(int i=0;i<deck.count;i++){if(deck.slide[i].title[TITLE-1]||deck.slide[i].body[BODY-1]||deck.slide[i].theme<0||deck.slide[i].theme>3)return 0;}return 1;}
static void save(void){if(!api->persistence){msg("USB persistence not available; deck not saved.");return;}char st[128];if(api->persistence(st,sizeof st)<=0){msg("USB storage not verified; deck not saved.");return;}int r=api->fs_write("Slides.psl",(const char*)&deck,sizeof deck);if(r!=(int)sizeof deck){msg("Save failed. Your changes are still in memory.");return;}changed=0;msg("Saved Slides.psl to verified USB storage.");}
static void open_saved(void){Deck tmp;int n=api->fs_read("Slides.psl",(char*)&tmp,sizeof tmp);if(n!=(int)sizeof tmp){msg("No saved presentation found.");return;}Deck prev=deck;deck=tmp;if(!valid()){deck=prev;msg("Saved presentation is invalid; current deck kept.");return;}changed=0;msg("Opened Slides.psl.");}
static void content(int x,int y,int w,int h,Slide*s,int detail){int colors[]={38,42,40,33};int bg=colors[s->theme],fg=s->theme==1?15:INK,mut=s->theme==1?38:MUTED;box(x,y,w,h,BORDER,bg);R(x+20,y+20,6,24,SLBLUE);char shorttitle[TITLE];int titlecap=(w-80)/8;if(titlecap<1)titlecap=1;if(titlecap>=TITLE)titlecap=TITLE-1;cp(shorttitle,s->title,titlecap+1);T(x+36,y+24,shorttitle,fg);R(x+22,y+58,w-44,2,s->theme==1?36:34);int cx=0,cy=0,max=(w-54)/8;if(max<1)max=1;for(int i=0;s->body[i]&&y+78+cy*18<y+h-12;i++){char ch=s->body[i];if(ch=='\n'){cx=0;cy++;continue;}if(cx>=max){cx=0;cy++;}char t[2]={ch,0};T(x+28+cx*8,y+78+cy*18,t,fg);cx++;}if(detail&&focus==0)T(x+w-58,y+24,"TITLE",mut);}
static void draw(void){Slide*s=&deck.slide[deck.current];if(playing){R(0,0,W,H,DARK);int x=24,y=24,w=W-48,h=H-75;if(w<80)w=80;if(h<80)h=80;content(x,y,w,h,s,0);T(24,H-33,"Left / Right: slides     Esc: back to editor",15);return;}
 R(0,0,W,H,BG);R(0,0,W,50,DARK);T(16,17,"PICO SLIDES",15);T(140,17,changed?"Unsaved changes":"Your presentation studio",38);
 button(14,59,65,"New",0);button(84,59,65,"Open",0);button(154,59,65,"Save",0);button(224,59,85,"+ Slide",0);button(314,59,75,"Theme",0);button(394,59,90,"Present",1);
 int left=W>500?124:0;R(0,96,left,H-122,PAPER);if(left){T(13,103,"SLIDES",MUTED);for(int i=0;i<deck.count;i++){int y=130+i*29;if(y>H-56)break;box(8,y,108,25,i==deck.current?SLBLUE:BORDER,i==deck.current?40:BG);char b[12];number(b,i+1);T(16,y+5,b,INK);char title[11];cp(title,deck.slide[i].title,11);T(38,y+5,title,MUTED);}}
 int x=left+16,y=108,w=W-x-16,h=H-y-68;if(h<80)h=80;content(x,y,w,h,s,1);T(x,y+h+10,focus?"Editing body (Tab: title)":"Editing title (Tab: body)",MUTED);char no[12];number(no,deck.current+1);T(W-72,y+h+10,no,SLBLUE);T(W-56,y+h+10,"/",MUTED);number(no,deck.count);T(W-40,y+h+10,no,MUTED);
 R(0,H-25,W,25,PAPER);T(12,H-21,status,MUTED);dirty=0;}
static void append(int k){char*s=focus?deck.slide[deck.current].body:deck.slide[deck.current].title;int cap=focus?BODY:TITLE;if(k>=32&&k<=126&&((!focus&&(seq(s,"My presentation")||seq(s,"New slide")))||(focus&&seq(s,"Type your ideas here."))))s[0]=0;int n=slen(s);if(k==8){if(n)s[n-1]=0;}else if((k>=32&&k<=126)||(focus&&(k=='\r'||k=='\n'))){if(n<cap-1){s[n++]=(k=='\r')?'\n':(char)k;s[n]=0;}}else return;changed=1;new_pending=0;dirty=1;}
static void addslide(void){if(deck.count>=MAXSLIDES){msg("This deck is full (12 slides maximum).");return;}deck.current=deck.count++;Slide*s=&deck.slide[deck.current];for(unsigned i=0;i<sizeof *s;i++)((u8*)s)[i]=0;cp(s->title,"New slide",TITLE);changed=1;msg("New slide added. Tab selects title or body.");}
static void delete_slide(void){if(deck.count==1){msg("Keep at least one slide.");delete_pending=0;return;}if(!delete_pending){delete_pending=1;msg("Press F10 again to delete this slide.");return;}for(int i=deck.current;i<deck.count-1;i++)deck.slide[i]=deck.slide[i+1];deck.count--;if(deck.current>=deck.count)deck.current=deck.count-1;delete_pending=0;changed=1;msg("Slide deleted. F6 saves the presentation.");}
static void nextslide(int d){int a=deck.current+d;if(a>=0&&a<deck.count){deck.current=a;dirty=1;}}
static void action(int id){if(id==0){if(changed&&!new_pending){msg("Unsaved changes: save first, or press New again.");new_pending=1;return;}new_pending=0;fresh();msg("New presentation.");}else if(id==1){if(changed){msg("Unsaved changes: save first before opening.");return;}open_saved();}else if(id==2)save();else if(id==3)addslide();else if(id==4){deck.slide[deck.current].theme=(deck.slide[deck.current].theme+1)%4;changed=1;dirty=1;}else if(id==5){playing=1;dirty=1;}}
int app_main(int argc,char**argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->cursor(0);api->gfx_size(&W,&H);fresh();int old=0,enter_guard=1;u32 guard=api->ms()+300;while(1){int w,h;api->gfx_size(&w,&h);if(w!=W||h!=H){W=w;H=h;dirty=1;}if((s32)(api->ms()-guard)>=0&&!api->keydown(0x1c))enter_guard=0;int k=api->poll();if(k){if(playing){if(k==27||k==KEY_F4){playing=0;dirty=1;}else if(k==KEY_LEFT)nextslide(-1);else if(k==KEY_RIGHT||k==' ')nextslide(1);}else{if(k!=KEY_F10)delete_pending=0;if(k==27||k==KEY_F4)break;else if(k==KEY_F5)action(5);else if(k==KEY_F6||k==19)save();else if(k==KEY_F9)action(1);else if(k==KEY_F7)action(4);else if(k==KEY_F8)addslide();else if(k==KEY_F10)delete_slide();else if(k=='\t'){focus=!focus;dirty=1;}else if(k==KEY_PGUP)nextslide(-1);else if(k==KEY_PGDN)nextslide(1);else if(k=='\r'||k=='\n'){if(!enter_guard){append(k);enter_guard=1;}}else append(k);}}
 int x=0,y=0,b=0;if(api->mouse_px(&x,&y,&b)){if((b&1)&&!(old&1)){if(!playing&&y>=59&&y<87){int id=x<79?0:x<149?1:x<219?2:x<309?3:x<389?4:x<484?5:-1;if(id>=0)action(id);}else if(!playing&&W>500&&x<124&&y>=130){int n=(y-130)/29;if(n>=0&&n<deck.count){deck.current=n;dirty=1;}}else if(!playing&&y>=132){focus=(y<170)?0:1;dirty=1;}else if(playing){playing=0;dirty=1;}}old=b;}if(dirty){draw();dirty=0;}api->sleep(20);}api->cursor(1);api->gfx_mode(0);return 0;}
