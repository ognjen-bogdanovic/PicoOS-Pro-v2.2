/* Pico Music: local PCM-WAV player; no streaming or MP3 decoder. */
#include "picoapp.h"
#define MAXFILES 32
#define INK 35
#define MUTED 36
#define PAPER 38
#define ACC 95
#define DARK 42
static int W,H,count,sel,offset,dirty=1,state,rate,channels;static u32 frames,pos;static const u8*audio;static char names[MAXFILES][32],status[96]="Select a WAV file and press Enter.";
static u16 r16(const u8*p){return (u16)(p[0]|p[1]<<8);}static u32 r32(const u8*p){return (u32)p[0]|(u32)p[1]<<8|(u32)p[2]<<16|(u32)p[3]<<24;}
static int eq4(const u8*p,const char*s){return p[0]==s[0]&&p[1]==s[1]&&p[2]==s[2]&&p[3]==s[3];}
static int len(const char*s){int n=0;while(s[n])n++;return n;}
static void cp(char*d,const char*s,int cap){int i=0;while(s[i]&&i<cap-1){d[i]=s[i];i++;}d[i]=0;}
static void msg(const char*s){cp(status,s,sizeof status);dirty=1;}
static int wavname(const char*s){int n=len(s);return n>=4&&s[n-4]=='.'&&(s[n-3]=='w'||s[n-3]=='W')&&(s[n-2]=='a'||s[n-2]=='A')&&(s[n-1]=='v'||s[n-1]=='V');}
static void list(void){char n[32];count=0;for(int i=0;api->fs_name(i,n,sizeof n);i++)if(wavname(n)&&count<MAXFILES)cp(names[count++],n,32);if(sel>=count)sel=count?count-1:0;offset=0;dirty=1;}
/* Parse within both the RIFF-declared container and actual file bytes. */
static int parse(const u8*d,u32 size){if(size<12||!eq4(d,"RIFF")||!eq4(d+8,"WAVE"))return 0;u32 rsize=r32(d+4);if(rsize>size-8||rsize<4)return 0;u32 end=rsize+8,i=12,dataoff=0,datalen=0;int fmt=0,fr=0,ch=0,align=0;while(i<=end&&end-i>=8){u32 z=r32(d+i+4),off=i+8;if(z>end-off)return 0;if(eq4(d+i,"fmt ")){if(z<16||r16(d+off)!=1||r16(d+off+14)!=16)return 0;ch=r16(d+off+2);fr=(int)r32(d+off+4);align=r16(d+off+12);fmt=1;}else if(eq4(d+i,"data")){dataoff=off;datalen=z;}if(z==0xffffffffu||z+(z&1)>end-off)return 0;i=off+z+(z&1);}if(!fmt||!dataoff||!datalen||(ch!=1&&ch!=2)||fr<8000||fr>96000||align!=ch*2||datalen%(u32)align)return 0;audio=d+dataoff;frames=datalen/(u32)align;rate=fr;channels=ch;pos=0;return frames>1;}
static void stop(void){if(state){api->audio_close();state=0;}audio=0;}
static void start(void){if(!count)return;stop();u32 size=0;const u8*d=(const u8*)api->fsmap(names[sel],&size);if(!d||!parse(d,size)){msg("Not a supported 16-bit mono/stereo PCM WAV.");return;}if(api->audio_open(rate,channels)<0){audio=0;msg("No available audio output. Check sound settings.");return;}state=1;msg("Playing WAV  |  Space: pause  S: stop");}
static void fill(void){if(state!=1||!audio)return;short pcm[2048];u32 remaining=frames-pos;if(remaining>=2){u32 n=remaining;if(n>1024)n=1024;for(u32 i=0;i<n*(u32)channels;i++)pcm[i]=(short)r16(audio+(pos*channels+i)*2);int wrote=api->audio_write(pcm,(int)n);if(wrote<0||(u32)wrote>n){stop();msg("Audio output error.");return;}pos+=(u32)wrote;}else if(remaining==1){for(int i=0;i<channels;i++)pcm[i]=pcm[channels+i]=(short)r16(audio+(pos*channels+i)*2);int wrote=api->audio_write(pcm,2);if(wrote<0){stop();msg("Audio output error.");return;}if(wrote>0)pos++;}else{if(api->audio_write(NULL,0)<0){stop();msg("Audio flush failed.");return;}state=3;}}
static void rect(int x,int y,int w,int h,int c){if(w>0&&h>0)api->fill_rect(x,y,w,h,c);}
static void text(int x,int y,const char*s,int c){api->text(x,y,s,c,-1);}
static void box(int x,int y,int w,int h,int b,int c){rect(x,y,w,h,b);rect(x+1,y+1,w-2,h-2,c);}
static void draw(void){rect(0,0,W,H,32);rect(0,0,W,50,DARK);text(15,16,"PICO MUSIC",15);text(130,16,"Local WAV player",38);text(16,65,"YOUR WAV FILES",MUTED);int rows=(H-180)/30;if(rows<1)rows=1;if(sel<offset)offset=sel;if(sel>=offset+rows)offset=sel-rows+1;for(int r=0;r<rows&&r+offset<count;r++){int i=r+offset,y=90+r*30;box(16,y,W-32,27,i==sel?ACC:34,i==sel?40:PAPER);text(26,y+6,names[i],INK);}if(!count)text(16,96,"No .wav files found in Files.",MUTED);text(16,H-77,"PCM WAV, 16 bit, mono or stereo",MUTED);text(16,H-55,"Enter: play | Space: pause | S: stop | R: rescan",MUTED);rect(0,H-25,W,25,PAPER);text(12,H-20,status,MUTED);dirty=0;}
int app_main(int argc,char**argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->cursor(0);api->gfx_size(&W,&H);list();int old=0;while(1){int w,h;api->gfx_size(&w,&h);if(w!=W||h!=H){W=w;H=h;dirty=1;}int k=api->poll();if(k==27||k==KEY_F4)break;else if(k==KEY_DOWN&&sel<count-1){sel++;dirty=1;}else if(k==KEY_UP&&sel>0){sel--;dirty=1;}else if(k=='\r'||k=='\n')start();else if(k=='r'||k=='R'){list();msg("File list refreshed.");}else if(k=='s'||k=='S'){stop();msg("Stopped.");}else if(k==' '&&state==1){api->audio_pause(1);state=2;msg("Paused. Space resumes.");}else if(k==' '&&state==2){api->audio_pause(0);state=1;msg("Playing WAV. Space pauses.");}int x=0,y=0,b=0;if(api->mouse_px(&x,&y,&b)){if((b&1)&&!(old&1)&&y>=90&&y<H-90){int i=offset+(y-90)/30;if(i<count){sel=i;start();dirty=1;}}old=b;}fill();if(state==3&&api->audio_buffered_ms()<=0){stop();msg("Finished.");}if(dirty)draw();api->sleep(10);}stop();api->cursor(1);api->gfx_mode(0);return 0;}
