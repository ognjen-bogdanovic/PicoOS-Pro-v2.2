/* Pico Sheet -- small integer spreadsheet with USB save. */
#include "picoapp.h"
#define COLS 8
#define ROWS 20
#define CELLS (COLS*ROWS)
#define CELL 32
#define LIMIT 999999
#define INK 35
#define MUTED 36
#define PAPER 38
#define SB 95
#define DARK 42
typedef struct {char magic[8];char cell[CELLS][CELL];} Sheet;
static Sheet sheet;static int W,H,row,col,top,left,editing,changed,dirty=1;static char edit[CELL];static char status[96]="Enter: edit  |  F6: save  |  F9: open  |  Esc: close";static u8 visiting[CELLS];
static int len(const char*s){int n=0;while(s[n])n++;return n;}
static void cp(char*d,const char*s,int cap){int i=0;while(s[i]&&i<cap-1){d[i]=s[i];i++;}d[i]=0;}
static void msg(const char*s){cp(status,s,sizeof status);dirty=1;}
static void fresh(void){for(u32 i=0;i<sizeof sheet;i++)((u8*)&sheet)[i]=0;cp(sheet.magic,"PSHEET1",8);}
static int valid(Sheet*s){if(s->magic[0]!='P'||s->magic[1]!='S'||s->magic[2]!='H'||s->magic[3]!='E'||s->magic[4]!='E'||s->magic[5]!='T'||s->magic[6]!='1')return 0;for(int i=0;i<CELLS;i++){if(s->cell[i][CELL-1])return 0;for(int j=0;s->cell[i][j];j++)if(s->cell[i][j]<32||s->cell[i][j]>126)return 0;}return 1;}
static void save(void){char st[128];if(editing){msg("Press Enter to finish editing before saving.");return;}if(!api->persistence||api->persistence(st,sizeof st)<=0){msg("USB storage not verified; sheet not saved.");return;}if(api->fs_write("Sheet.psh",(char*)&sheet,sizeof sheet)!=(int)sizeof sheet){msg("Save failed; changes remain in memory.");return;}changed=0;msg("Saved Sheet.psh to USB.");}
static void load(int manual){static Sheet tmp;if(manual&&changed){msg("Save changes before opening.");return;}int n=api->fs_read("Sheet.psh",(char*)&tmp,sizeof tmp);if(n!=(int)sizeof tmp||!valid(&tmp)){if(manual)msg("No valid saved sheet; current sheet kept.");return;}sheet=tmp;row=col=0;top=left=0;changed=0;msg("Opened Sheet.psh.");}
/* Recursive descent: integers, references A1..H20, parentheses, + - * /.
 * All integer values are constrained to +-999999 to make overflow explicit. */
typedef struct{const char*p;int error,depth;} Parser;
static int eval_cell(int idx,int depth,int*err);
static void spaces(Parser*p){while(*p->p==' ')p->p++;}
static int expression(Parser*p);
static int atom(Parser*p){spaces(p);if(++p->depth>32){p->error=1;return 0;}int v=0;if(*p->p=='('){p->p++;v=expression(p);spaces(p);if(*p->p!=')')p->error=1;else p->p++;}else if(*p->p=='+'||*p->p=='-'){int neg=(*p->p++=='-');v=atom(p);if(neg)v=-v;}else if((*p->p>='A'&&*p->p<='H')||(*p->p>='a'&&*p->p<='h')){int c=(*p->p>='a'?*p->p-'a':*p->p-'A');p->p++;int r=0,n=0;while(*p->p>='0'&&*p->p<='9'){if(r>100){p->error=1;break;}r=r*10+*p->p++-'0';n++;}if(!n||r<1||r>ROWS)p->error=1;else v=eval_cell((r-1)*COLS+c,p->depth,&p->error);}else if(*p->p>='0'&&*p->p<='9'){while(*p->p>='0'&&*p->p<='9'){int d=*p->p++-'0';if(v>(LIMIT-d)/10){p->error=1;v=0;}else v=v*10+d;}}else p->error=1;p->depth--;return v;}
static int product(Parser*p){int a=atom(p);for(;;){spaces(p);char op=*p->p;if(op!='*'&&op!='/')return a;p->p++;int b=atom(p);if(op=='/'){if(!b){p->error=1;return 0;}a/=b;}else{int aa=a<0?-a:a,bb=b<0?-b:b;if(bb&&aa>LIMIT/bb){p->error=1;return 0;}a*=b;}}}
static int expression(Parser*p){int a=product(p);for(;;){spaces(p);char op=*p->p;if(op!='+'&&op!='-')return a;p->p++;int b=product(p);a=op=='+'?a+b:a-b;if(a>LIMIT||a< -LIMIT){p->error=1;return 0;}}}
static int eval_cell(int idx,int depth,int*err){if(depth>32||visiting[idx]){*err=1;return 0;}const char*s=sheet.cell[idx];if(!s[0])return 0;visiting[idx]=1;Parser p={s,0,depth};if(*p.p=='=')p.p++;int v=expression(&p);spaces(&p);if(*p.p)p.error=1;visiting[idx]=0;if(p.error)*err=1;return v;}
static void number(char*out,int n){char r[16];int i=0,j=0;if(n<0){out[j++]='-';n=-n;}if(!n)r[i++]='0';while(n){r[i++]=(char)('0'+n%10);n/=10;}while(i)out[j++]=r[--i];out[j]=0;}
static void rect(int x,int y,int w,int h,int c){if(w>0&&h>0)api->fill_rect(x,y,w,h,c);}
static void text(int x,int y,const char*s,int c){api->text(x,y,s,c,-1);}
static void box(int x,int y,int w,int h,int b,int c){rect(x,y,w,h,b);rect(x+1,y+1,w-2,h-2,c);}
static void draw(void){rect(0,0,W,H,32);rect(0,0,W,50,DARK);text(16,16,"PICO SHEET",15);text(124,16,changed?"Unsaved changes":"Simple offline spreadsheet",38);box(16,59,W-32,32,34,PAPER);char addr[8],n[12];addr[0]='A'+col;number(n,row+1);cp(addr+1,n,7);text(24,68,addr,SB);text(64,68,editing?edit:sheet.cell[row*COLS+col],INK);
 int cw=80, rh=28,gx=42,gy=116,visible=(W-gx-16)/cw,rows=(H-gy-52)/rh;if(visible<1)visible=1;if(visible>COLS)visible=COLS;if(rows<1)rows=1;if(rows>ROWS)rows=ROWS;if(col<left)left=col;if(col>=left+visible)left=col-visible+1;if(row<top)top=row;if(row>=top+rows)top=row-rows+1;for(int c=0;c<visible&&c+left<COLS;c++){char a[2]={(char)('A'+left+c),0};text(gx+c*cw+8,98,a,MUTED);}for(int r=0;r<rows&&r+top<ROWS;r++){number(n,r+top+1);text(8,gy+r*rh+6,n,MUTED);for(int c=0;c<visible&&c+left<COLS;c++){int idx=(r+top)*COLS+c+left,x=gx+c*cw,y=gy+r*rh;box(x,y,cw-2,rh-2,(r+top==row&&c+left==col)?SB:34,PAPER);char out[CELL];const char*s=sheet.cell[idx];if(s[0]=='='){int err=0,v=eval_cell(idx,0,&err);if(err)cp(out,"ERR",CELL);else number(out,v);}else cp(out,s,9);out[8]=0;text(x+6,y+5,out,INK);}}text(15,H-43,editing?"Editing: Enter = accept, Esc = cancel":"Integers, cell references and + - * /",MUTED);rect(0,H-25,W,25,PAPER);text(12,H-20,status,MUTED);dirty=0;}
static void begin(void){cp(edit,sheet.cell[row*COLS+col],CELL);editing=1;msg("Editing cell. Enter accepts; Esc cancels.");}
static void accept(void){cp(sheet.cell[row*COLS+col],edit,CELL);editing=0;changed=1;msg("Cell updated. F6 saves to USB.");}
int app_main(int argc,char**argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->cursor(0);api->gfx_size(&W,&H);fresh();load(0);int old=0;while(1){int w,h;api->gfx_size(&w,&h);if(w!=W||h!=H){W=w;H=h;dirty=1;}int k=api->poll();if(editing){if(k==27){editing=0;msg("Edit cancelled.");}else if(k=='\n'||k=='\r')accept();else if(k==8){int n=len(edit);if(n)edit[n-1]=0;dirty=1;}else if(k>=32&&k<127){int n=len(edit);if(n<CELL-1){edit[n]=(char)k;edit[n+1]=0;}dirty=1;}}else if(k==27||k==KEY_F4)break;else if(k==KEY_F6)save();else if(k==KEY_F9)load(1);else if(k==KEY_LEFT){if(col>0)col--;dirty=1;}else if(k==KEY_RIGHT){if(col<COLS-1)col++;dirty=1;}else if(k==KEY_UP){if(row>0)row--;dirty=1;}else if(k==KEY_DOWN){if(row<ROWS-1)row++;dirty=1;}else if(k=='\r'||k=='\n')begin();else if(k>=32&&k<127){begin();edit[0]=(char)k;edit[1]=0;dirty=1;}int x=0,y=0,b=0;if(api->mouse_px(&x,&y,&b)){if((b&1)&&!(old&1)&&!editing&&x>=42&&y>=116){int c=left+(x-42)/80,r=top+(y-116)/28;if(c<COLS&&r<ROWS&&c>=0&&r>=0){row=r;col=c;dirty=1;}}old=b;}if(dirty)draw();api->sleep(20);}api->cursor(1);api->gfx_mode(0);return 0;}
