/* Mines - a small independently distributed PicoOS game. */
#include "picoapp.h"
#define N 9
#define BOMBS 10
static unsigned char mine[81],open[81],flag[81],count[81];
static int W,H,cell,bx,by,first,over,won,flags,selx,sely,redraw=1;
static void fill(int x,int y,int w,int h,int c){if(w>0&&h>0)api->fill_rect(x,y,w,h,c);}
static void text(int x,int y,const char*s,int c){api->text(x,y,s,c,-1);}
static void num(int x,int y,int value,int c){char b[12];int n=0;if(value<0){text(x,y,"-",c);x+=8;value=-value;}if(!value)b[n++]='0';while(value&&n<10){b[n++]=(char)('0'+value%10);value/=10;}for(int i=0;i<n/2;i++){char t=b[i];b[i]=b[n-1-i];b[n-1-i]=t;}b[n]=0;text(x,y,b,c);}
static void reset(void){for(int i=0;i<81;i++)mine[i]=open[i]=flag[i]=count[i]=0;first=1;over=won=flags=selx=sely=0;redraw=1;}
static void geometry(void){cell=(W-36)/9;if((H-130)/9<cell)cell=(H-130)/9;if(cell>42)cell=42;if(cell<10)cell=10;bx=(W-cell*9)/2;by=68;}
static void generate(int safe){int placed=0;while(placed<BOMBS){int n=(int)(api->rand()%81);if(n==safe||mine[n])continue;mine[n]=1;placed++;}for(int i=0;i<81;i++){int x=i%9,y=i/9;for(int dy=-1;dy<=1;dy++)for(int dx=-1;dx<=1;dx++){int xx=x+dx,yy=y+dy;if(xx>=0&&xx<9&&yy>=0&&yy<9&&mine[yy*9+xx])count[i]++;}}first=0;}
static void reveal(int id){if(over||flag[id]||open[id])return;if(first)generate(id);open[id]=1;if(mine[id]){over=1;return;}if(!count[id]){int todo[81],head=0,tail=0;todo[tail++]=id;while(head<tail){int p=todo[head++],x=p%9,y=p/9;for(int dy=-1;dy<=1;dy++)for(int dx=-1;dx<=1;dx++){int xx=x+dx,yy=y+dy;if(xx<0||xx>=9||yy<0||yy>=9)continue;int q=yy*9+xx;if(!open[q]&&!flag[q]&&!mine[q]){open[q]=1;if(!count[q])todo[tail++]=q;}}}}int n=0;for(int i=0;i<81;i++)if(open[i]&&!mine[i])n++;if(n==81-BOMBS){over=1;won=1;}redraw=1;}
static void toggle(int id){if(over||open[id])return;flag[id]=!flag[id];flags+=flag[id]?1:-1;redraw=1;}
static void paint(void){fill(0,0,W,H,32);fill(0,0,W,48,42);fill(12,10,28,28,72);text(18,16,"M",15);text(50,9,"MINESWEEPER",15);text(50,27,"A tiny game for PicoOS",40);text(W-130,17,"New game [R]",15);
 geometry();fill(bx-8,by-8,cell*9+16,cell*9+16,34);
 for(int y=0;y<9;y++)for(int x=0;x<9;x++){int i=y*9+x,px=bx+x*cell,py=by+y*cell;int visible=open[i]||(over&&!won&&mine[i]);fill(px+1,py+1,cell-2,cell-2,visible?32:40);if(!visible){fill(px+2,py+2,cell-4,2,15);fill(px+2,py+2,2,cell-4,15);}if(visible&&mine[i]){fill(px+cell/2-3,py+cell/2-3,7,7,4);text(px+(cell-8)/2,py+(cell-16)/2,"*",4);}else if(visible&&count[i]){char s[2]={(char)('0'+count[i]),0};text(px+(cell-8)/2,py+(cell-16)/2,s,count[i]==1?72:count[i]==2?202:204);}else if(flag[i]){fill(px+cell/2,py+cell/2-6,2,12,0);fill(px+cell/2-6,py+cell/2-6,7,5,4);}if(x==selx&&y==sely){fill(px+1,py+1,cell-2,2,72);fill(px+1,py+cell-3,cell-2,2,72);}}
 int y=by+9*cell+15;text(bx,y,over?(won?"You won! Press R to play again":"Mine! Press R to try again") :"Click to reveal  |  Right-click: flag",0);text(bx,y+20,"Mines:",36);num(bx+56,y+20,BOMBS-flags,72);text(bx+110,y+20,"Arrows + Enter / F",36);
}
int app_main(int argc,char **argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->gfx_size(&W,&H);api->cursor(0);reset();int old=0;while(1){int w,h;api->gfx_size(&w,&h);if(w!=W||h!=H){W=w;H=h;redraw=1;}int k=api->poll();if(k){if(k==27||k==KEY_F4)break;else if(k=='r'||k=='R')reset();else if(k==KEY_LEFT&&selx>0)selx--;else if(k==KEY_RIGHT&&selx<8)selx++;else if(k==KEY_UP&&sely>0)sely--;else if(k==KEY_DOWN&&sely<8)sely++;else if(k=='\r'||k=='\n'||k==' ')reveal(sely*9+selx);else if(k=='f'||k=='F')toggle(sely*9+selx);redraw=1;}int x=0,y=0,b=0;if(api->mouse_px(&x,&y,&b)){int left=(b&1)&&!(old&1),right=(b&2)&&!(old&2);if((left||right)&&x>=bx&&x<bx+9*cell&&y>=by&&y<by+9*cell){selx=(x-bx)/cell;sely=(y-by)/cell;if(right)toggle(sely*9+selx);else reveal(sely*9+selx);redraw=1;}else if(left&&y<48&&x>W-140)reset();old=b;}if(redraw){paint();redraw=0;}api->sleep(15);}api->cursor(1);api->gfx_mode(0);return 0;}
