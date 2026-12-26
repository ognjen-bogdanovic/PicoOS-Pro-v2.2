/* Dungeon Escape: ten procedurally generated, guaranteed-solvable floors. */
#include "picoapp.h"
#define MW 19
#define MH 13
#define SZ (MW*MH)
#define WALL 1
#define FLOOR 0
#define FLOORCOUNT 10
#define INK 35
#define MUTED 36
#define PAPER 38
#define ACC 95
#define DARK 42
static u8 maze[SZ],visited[SZ],treasure[SZ];static short queue[SZ],dist[SZ];
static int W,H,level,lives,score,px,py,kx,ky,ex,ey,havekey,mode,seed,monsterx[2],monstery[2],spawnx[2],spawny[2];static u32 lastmove,immune;static char message[96]="Find the key, then reach the glowing exit.";
static int idx(int x,int y){return y*MW+x;}static int inside(int x,int y){return x>0&&y>0&&x<MW-1&&y<MH-1;}
static u32 random32(void){seed=(int)((u32)seed*1664525u+1013904223u);return (u32)seed;}
static void cp(char*d,const char*s,int cap){int i=0;while(s[i]&&i<cap-1){d[i]=s[i];i++;}d[i]=0;}
static void msg(const char*s){cp(message,s,sizeof message);}
static const int dx[4]={1,0,-1,0},dy[4]={0,1,0,-1};
/* Compute all distances to a source; no diagonal movement. */
static void bfs(int x,int y){for(int i=0;i<SZ;i++)dist[i]=-1;int head=0,tail=0,start=idx(x,y);queue[tail++]=start;dist[start]=0;while(head<tail){int p=queue[head++],cx=p%MW,cy=p/MW;for(int k=0;k<4;k++){int xx=cx+dx[k],yy=cy+dy[k];if(!inside(xx,yy))continue;int n=idx(xx,yy);if(maze[n]!=WALL&&dist[n]<0){dist[n]=dist[p]+1;queue[tail++]=n;}}}}
static int farthest(void){int best=idx(1,1);for(int i=0;i<SZ;i++)if(dist[i]>dist[best])best=i;return best;}
static void generate(void){for(int i=0;i<SZ;i++){maze[i]=WALL;visited[i]=0;treasure[i]=0;}short stack[SZ];int n=0;stack[n++]=(short)idx(1,1);maze[idx(1,1)]=FLOOR;visited[idx(1,1)]=1;while(n){int p=stack[n-1],x=p%MW,y=p/MW,options[4],q=0;for(int k=0;k<4;k++){int a=x+dx[k]*2,b=y+dy[k]*2;if(inside(a,b)&&!visited[idx(a,b)])options[q++]=k;}if(!q){n--;continue;}int k=options[random32()%(u32)q],a=x+dx[k]*2,b=y+dy[k]*2;maze[idx(x+dx[k],y+dy[k])]=FLOOR;maze[idx(a,b)]=FLOOR;visited[idx(a,b)]=1;stack[n++]=(short)idx(a,b);}px=py=1;havekey=0;bfs(px,py);int key=farthest();kx=key%MW;ky=key/MW;bfs(kx,ky);int exit=farthest();ex=exit%MW;ey=exit/MW;
 bfs(px,py);for(int j=0;j<2;j++){int best=-1;for(int tries=0;tries<400;tries++){int p=(int)(random32()%SZ);if(maze[p]==FLOOR&&dist[p]>=10&&p!=key&&p!=exit&&(j==0||p!=idx(spawnx[0],spawny[0]))){best=p;break;}}if(best<0)best=key;spawnx[j]=monsterx[j]=best%MW;spawny[j]=monstery[j]=best/MW;}
 for(int k=0;k<8;k++){int p=(int)(random32()%SZ);if(maze[p]==FLOOR&&p!=idx(px,py)&&p!=key&&p!=exit&&p!=idx(spawnx[0],spawny[0])&&p!=idx(spawnx[1],spawny[1]))treasure[p]=1;}msg("Find the key, then reach the glowing exit.");}
static void newgame(void){level=1;lives=3;score=0;mode=0;seed=(int)(api->ms()|1);generate();lastmove=api->ms();immune=lastmove+1500;}
static void death(u32 now){if((s32)(now-immune)<0)return;lives--;if(!lives){mode=2;msg("Game over. Press R to begin a new run.");return;}px=py=1;for(int i=0;i<2;i++){monsterx[i]=spawnx[i];monstery[i]=spawny[i];}immune=now+2000;msg("Caught! Back at the start. Keep the key.");}
static void collide(u32 now){for(int i=0;i<2;i++)if(px==monsterx[i]&&py==monstery[i]){death(now);break;}}
static void move_player(int x,int y,u32 now){if(mode)return;int a=px+x,b=py+y;if(!inside(a,b)||maze[idx(a,b)]==WALL)return;px=a;py=b;if(treasure[idx(px,py)]){treasure[idx(px,py)]=0;score+=25;msg("Treasure +25!");}if(px==kx&&py==ky&&!havekey){havekey=1;score+=100;msg("Key collected! Find the glowing exit.");}collide(now);if(mode==0&&havekey&&px==ex&&py==ey){score+=level*100;if(level==FLOORCOUNT){mode=1;msg("You escaped all ten floors! R: new adventure.");}else{level++;generate();immune=now+1500;lastmove=now;msg("Floor cleared! Find the next key.");}}}
static void update_enemies(u32 now){if(mode||(u32)(now-lastmove)<(u32)(850-level*30))return;lastmove=now;bfs(px,py);for(int i=0;i<2;i++){int x=monsterx[i],y=monstery[i],best=dist[idx(x,y)],dir=-1;int start=(int)(random32()%4);for(int j=0;j<4;j++){int k=(start+j)%4,a=x+dx[k],b=y+dy[k];if(inside(a,b)&&dist[idx(a,b)]>=0&&dist[idx(a,b)]<best){best=dist[idx(a,b)];dir=k;}}if(dir>=0){monsterx[i]+=dx[dir];monstery[i]+=dy[dir];}}collide(now);}
static void rect(int x,int y,int w,int h,int c){if(w>0&&h>0)api->fill_rect(x,y,w,h,c);}static void text(int x,int y,const char*s,int c){api->text(x,y,s,c,-1);}static void num(int x,int y,int n,int c){char a[12],b[12];int i=0,j=0;if(!n)a[i++]='0';while(n){a[i++]=(char)('0'+n%10);n/=10;}while(i)b[j++]=a[--i];b[j]=0;text(x,y,b,c);}
static void draw(u32 now){rect(0,0,W,H,32);rect(0,0,W,50,DARK);text(14,16,"DUNGEON ESCAPE",15);text(160,16,"FLOOR",38);num(208,16,level,15);text(245,16,"LIVES",38);num(293,16,lives,15);text(330,16,"SCORE",38);num(380,16,score,15);int t=(W-30)/MW,th=(H-104)/MH;if(t>th)t=th;if(t<2)t=2;int ox=(W-t*MW)/2,oy=57;for(int y=0;y<MH;y++)for(int x=0;x<MW;x++){int X=ox+x*t,Y=oy+y*t;if(maze[idx(x,y)]==WALL){rect(X,Y,t,t,42);rect(X+1,Y+1,t-2,t-2,35);}else{rect(X,Y,t,t,38);rect(X,Y,t,1,34);rect(X,Y,1,t,34);if(treasure[idx(x,y)]){rect(X+t/3,Y+t/3,t/3,t/3,41);}}}int X=ox+ex*t,Y=oy+ey*t;rect(X+2,Y+2,t-4,t-4,havekey?143:36);rect(X+t/3,Y+t/4,t/3,t/2,38);if(!havekey){X=ox+kx*t;Y=oy+ky*t;rect(X+t/4,Y+t/3,t/2,t/3,41);rect(X+t/2,Y+t/2,t/3,t/6,41);}for(int i=0;i<2;i++){X=ox+monsterx[i]*t;Y=oy+monstery[i]*t;rect(X+t/5,Y+t/5,t*3/5,t*3/5,204);rect(X+t/3,Y+t/3,t/7,t/7,15);}X=ox+px*t;Y=oy+py*t;rect(X+t/5,Y+t/5,t*3/5,t*3/5,(s32)(now-immune)<0?41:ACC);rect(X+t/3,Y+t/3,t/7,t/7,15);rect(0,H-28,W,28,PAPER);text(12,H-22,message,MUTED);}
int app_main(int argc,char**argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->cursor(0);api->gfx_size(&W,&H);newgame();u32 paint=0;while(1){u32 now=api->ms();int w,h;api->gfx_size(&w,&h);if(w!=W||h!=H){W=w;H=h;paint=0;}int k=api->poll();if(k==27||k==KEY_F4)break;else if(k=='r'||k=='R')newgame();else if(k==KEY_LEFT)move_player(-1,0,now);else if(k==KEY_RIGHT)move_player(1,0,now);else if(k==KEY_UP)move_player(0,-1,now);else if(k==KEY_DOWN)move_player(0,1,now);update_enemies(now);if((u32)(now-paint)>=100){draw(now);paint=now;}api->sleep(20);}api->cursor(1);api->gfx_mode(0);return 0;}
