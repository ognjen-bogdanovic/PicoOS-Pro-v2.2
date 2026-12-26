/* Pico Photos -- local PNG/JPEG gallery. Decoder: browser_image.c / stb_image. */
#include "picoapp.h"
#include "browser_image.h"
void free(void *p);
#define MAXFILES 32
#define INK 35
#define MUTED 36
#define PAPER 38
#define ACC 95
#define DARK 42
static int W,H,count,sel,offset,dirty=1,iw,ih;static char names[MAXFILES][32],status[100]="Select a photo with arrows or mouse.";static u8 *frame,*rgb;
static int len(const char*s){int n=0;while(s[n])n++;return n;}static void cp(char*d,const char*s,int cap){int i=0;while(s[i]&&i<cap-1){d[i]=s[i];i++;}d[i]=0;}
static void msg(const char*s){cp(status,s,sizeof status);dirty=1;}
static char lower(char c){return c>='A'&&c<='Z'?c+32:c;}
static int photo(const char*s){int n=len(s);return (n>=4&&s[n-4]=='.'&&lower(s[n-3])=='p'&&lower(s[n-2])=='n'&&lower(s[n-1])=='g')||(n>=4&&s[n-4]=='.'&&lower(s[n-3])=='j'&&lower(s[n-2])=='p'&&lower(s[n-1])=='g')||(n>=5&&s[n-5]=='.'&&lower(s[n-4])=='j'&&lower(s[n-3])=='p'&&lower(s[n-2])=='e'&&lower(s[n-1])=='g');}
static void list(void){char n[32];count=0;for(int i=0;api->fs_name(i,n,sizeof n);i++)if(photo(n)&&count<MAXFILES)cp(names[count++],n,32);if(sel>=count)sel=count?count-1:0;offset=0;dirty=1;}
static void clear_image(void){if(rgb){free(rgb);rgb=0;}if(frame){api->free(frame);frame=0;}iw=ih=0;}
static void select_photo(void){clear_image();if(!count){msg("No PNG or JPEG files found in Files.");return;}u32 bytes=0;const char*d=api->fsmap(names[sel],&bytes);int sw=0,sh=0;if(!d||browser_image_dimensions(d,(int)bytes,&sw,&sh)<0){msg("Photo not supported, incomplete, or above 12 MP / 8 MB.");return;}int maxw=W>500?W-190:W-32,maxh=H-165;if(maxw<32||maxh<32){msg("Enlarge the window to display this photo.");return;}if(maxw>512)maxw=512;if(maxh>384)maxh=384;iw=maxw;ih=(int)((u32)sh*iw/sw);if(ih>maxh){ih=maxh;iw=(int)((u32)sw*ih/sh);}if(iw<1)iw=1;if(ih<1)ih=1;int dw,dh;if(browser_image_decode(d,(int)bytes,iw,ih,&rgb,&dw,&dh)<0){rgb=0;msg("Photo could not be decoded. Check available memory.");return;}frame=(u8*)api->malloc((u32)W*H);if(!frame){clear_image();msg("Not enough memory to display the photo.");return;}int x=W>500?170+(W-170-iw)/2:(W-iw)/2,y=100+(maxh-ih)/2;for(int j=0;j<ih;j++)for(int i=0;i<iw;i++){int n=(j*iw+i)*3,r=rgb[n],g=rgb[n+1],b=rgb[n+2];int ri=(r*3+127)/255,gi=(g*5+127)/255,bi=(b*3+127)/255;frame[(y+j)*W+x+i]=(u8)(80+(ri*6+gi)*4+bi);}msg("PNG / JPEG viewer. R: rescan files.");}
static void rect(int x,int y,int w,int h,int c){if(w>0&&h>0)api->fill_rect(x,y,w,h,c);}static void text(int x,int y,const char*s,int c){api->text(x,y,s,c,-1);}static void box(int x,int y,int w,int h,int b,int c){rect(x,y,w,h,b);rect(x+1,y+1,w-2,h-2,c);}
static void draw(void){rect(0,0,W,H,32);rect(0,0,W,50,DARK);text(16,16,"PICO PHOTOS",15);text(145,16,"Local photo gallery",38);if(W>500){rect(0,50,158,H-75,PAPER);text(12,65,"PHOTOS",MUTED);int rows=(H-128)/27;if(rows<1)rows=1;if(sel<offset)offset=sel;if(sel>=offset+rows)offset=sel-rows+1;for(int j=0;j<rows&&j+offset<count;j++){int n=j+offset,y=88+j*27;box(8,y,142,25,n==sel?ACC:34,n==sel?40:PAPER);char s[17];cp(s,names[n],17);text(13,y+5,s,INK);}}if(count)text(W>500?170:16,65,names[sel],INK);else text(20,100,"No PNG or JPEG files found.",MUTED);if(frame){int maxh=H-165,x=W>500?170+(W-170-iw)/2:(W-iw)/2,y=100+(maxh-ih)/2;api->blit_rect(frame,W,H,x,y,iw,ih);}text(W>500?170:16,H-48,"Up/Down: photo | R: rescan",MUTED);rect(0,H-25,W,25,PAPER);text(12,H-20,status,MUTED);dirty=0;}
int app_main(int argc,char**argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->cursor(0);api->gfx_size(&W,&H);list();select_photo();int old=0;while(1){int w,h;api->gfx_size(&w,&h);if(w!=W||h!=H){W=w;H=h;select_photo();}int k=api->poll();if(k==27||k==KEY_F4)break;else if(k==KEY_DOWN&&sel<count-1){sel++;select_photo();}else if(k==KEY_UP&&sel>0){sel--;select_photo();}else if(k=='r'||k=='R'){list();select_photo();}int x=0,y=0,b=0;if(api->mouse_px(&x,&y,&b)){if((b&1)&&!(old&1)&&W>500&&x<158&&y>=88&&y<H-40){int i=offset+(y-88)/27;if(i<count){sel=i;select_photo();}}old=b;}if(dirty)draw();api->sleep(30);}clear_image();api->cursor(1);api->gfx_mode(0);return 0;}
