/* Pico Translate: online translation via Google, with MyMemory fallback. */
#include "picoapp.h"
#define KEY_F8 0x97
#include "assets/translate-font.h"
typedef struct{const char*name,*code;}Lang;
static const Lang langs[]={
 {"Afrikaans","af"},
 {"Albanian","sq"},
 {"Asturian","ast"},
 {"Basque","eu"},
 {"Belarusian","be"},
 {"Bosnian","bs"},
 {"Breton","br"},
 {"Bulgarian","bg"},
 {"Catalan","ca"},
 {"Croatian","hr"},
 {"Czech","cs"},
 {"Danish","da"},
 {"Dutch","nl"},
 {"English","en"},
 {"Esperanto","eo"},
 {"Estonian","et"},
 {"Filipino","fil"},
 {"Finnish","fi"},
 {"French","fr"},
 {"Frisian","fy"},
 {"Galician","gl"},
 {"German","de"},
 {"Greek","el"},
 {"Haitian Creole","ht"},
 {"Hausa","ha"},
 {"Hawaiian","haw"},
 {"Hungarian","hu"},
 {"Icelandic","is"},
 {"Igbo","ig"},
 {"Indonesian","id"},
 {"Irish","ga"},
 {"Italian","it"},
 {"Kinyarwanda","rw"},
 {"Kurdish","ku"},
 {"Latin","la"},
 {"Latvian","lv"},
 {"Lithuanian","lt"},
 {"Luxembourgish","lb"},
 {"Macedonian","mk"},
 {"Malagasy","mg"},
 {"Malay","ms"},
 {"Maltese","mt"},
 {"Maori","mi"},
 {"Norwegian","no"},
 {"Polish","pl"},
 {"Portuguese","pt"},
 {"Romanian","ro"},
 {"Russian","ru"},
 {"Scottish Gaelic","gd"},
 {"Serbian","sr"},
 {"Slovak","sk"},
 {"Slovenian","sl"},
 {"Somali","so"},
 {"Spanish","es"},
 {"Swahili","sw"},
 {"Swedish","sv"},
 {"Turkish","tr"},
 {"Ukrainian","uk"},
 {"Uzbek","uz"},
 {"Vietnamese","vi"},
 {"Welsh","cy"},
 {"Xhosa","xh"},
 {"Yoruba","yo"},
 {"Zulu","zu"}};
#define LANGS ((int)(sizeof langs/sizeof langs[0]))
static int W,H,src=12,dst=13,selecting,choice,dirty=1;static char input[401],result[1500],buffer[8192],status[120]="Text goes to Google or MyMemory; do not enter private information.";
static int len(const char*s){int n=0;while(s[n])n++;return n;}static void cp(char*d,const char*s,int cap){int i=0;while(s[i]&&i<cap-1){d[i]=s[i];i++;}d[i]=0;}static void msg(const char*s){cp(status,s,sizeof status);dirty=1;}
static int hex(char c){if(c>='0'&&c<='9')return c-'0';if(c>='A'&&c<='F')return c-'A'+10;if(c>='a'&&c<='f')return c-'a'+10;return -1;}
static int pututf(char*out,int n,int max,int c){if(c==0||c>0x10ffff||(c>=0xd800&&c<=0xdfff))return -1;if(c<128){if(n+1>=max)return -1;out[n++]=c;}else if(c<2048){if(n+2>=max)return -1;out[n++]=0xc0|(c>>6);out[n++]=0x80|(c&63);}else if(c<65536){if(n+3>=max)return -1;out[n++]=0xe0|(c>>12);out[n++]=0x80|((c>>6)&63);out[n++]=0x80|(c&63);}else{if(n+4>=max)return -1;out[n++]=0xf0|(c>>18);out[n++]=0x80|((c>>12)&63);out[n++]=0x80|((c>>6)&63);out[n++]=0x80|(c&63);}return n;}
static int utf(const unsigned char**p){int c=*(*p)++;if(c<128)return c;int count=(c&0xe0)==0xc0?1:(c&0xf0)==0xe0?2:(c&0xf8)==0xf0?3:0;if(!count)return '?';int v=c&((1<<(6-count))-1);while(count--){c=**p;if((c&0xc0)!=0x80)return '?';(*p)++;v=(v<<6)|(c&63);}return v;}
static const char*find(const char*s,const char*key){int n=len(key);for(;*s;s++){int i=0;while(i<n&&s[i]&&s[i]==key[i])i++;if(i==n)return s+n;}return 0;}
/* Strictly decode JSON string + common HTML escapes; reject malformed or empty data. */
static int parse(const char*s){const char*st=find(s,"\"responseStatus\":");if(!st)return 0;while(*st==' ')st++;if(st[0]!='2'||st[1]!='0'||st[2]!='0'||(st[3]!=','&&st[3]!='}'&&st[3]!=' '))return 0;const char*p=find(s,"\"translatedText\":");if(!p)return 0;while(*p==' ')p++;if(*p++!='\"')return 0;int n=0;while(*p&&*p!='\"'){int c=(unsigned char)*p++;if(c=='\\'){c=(unsigned char)*p++;if(!c)return 0;if(c=='u'){int v=0;for(int i=0;i<4;i++){int h=hex(*p++);if(h<0)return 0;v=(v<<4)|h;}if(v>=0xd800&&v<=0xdbff){if(p[0]!='\\'||p[1]!='u')return 0;p+=2;int u=0;for(int i=0;i<4;i++){int h=hex(*p++);if(h<0)return 0;u=(u<<4)|h;}if(u<0xdc00||u>0xdfff)return 0;v=0x10000+((v-0xd800)<<10)+(u-0xdc00);}n=pututf(result,n,sizeof result,v);if(n<0)return 0;continue;}if(c=='n'||c=='r'||c=='t')c=' ';else if(c!='\"'&&c!='\\'&&c!='/')return 0;}
  if(c=='&'){if(p[0]=='#'){p++;int base=10,v=0,digits=0;if(*p=='x'||*p=='X'){base=16;p++;}while(*p&&*p!=';'){int a=base==16?hex(*p):(*p>='0'&&*p<='9'?*p-'0':-1);if(a<0||a>=base||v>0x10ffff/base)return 0;v=v*base+a;p++;digits++;}if(*p!=';'||!digits)return 0;p++;n=pututf(result,n,sizeof result,v);if(n<0)return 0;continue;}if(p[0]=='a'&&p[1]=='m'&&p[2]=='p'&&p[3]==';'){p+=4;c='&';}else if(p[0]=='q'&&p[1]=='u'&&p[2]=='o'&&p[3]=='t'&&p[4]==';'){p+=5;c='\"';}else if(p[0]=='l'&&p[1]=='t'&&p[2]==';'){p+=3;c='<';}else if(p[0]=='g'&&p[1]=='t'&&p[2]==';'){p+=3;c='>';}else if(p[0]=='a'&&p[1]=='p'&&p[2]=='o'&&p[3]=='s'&&p[4]==';'){p+=5;c=39;}}
  if(c<32)c=' ';if(n+1>=(int)sizeof result)return 0;result[n++]=c;
 }if(*p!='\"'||!n)return 0;result[n]=0;if(find(result,"MYMEMORY WARNING")||find(result,"INVALID TARGET LANGUAGE"))return 0;return 1;}
static void append(char*d,const char*s,int cap){int i=len(d);while(*s&&i<cap-1)d[i++]=*s++;d[i]=0;}
static int url_encode(char*d,int cap,const char*s){static const char H[]="0123456789ABCDEF";int n=len(d);for(;*s;s++){int c=(u8)*s;if((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'){if(n+1>=cap)return 0;d[n++]=c;}else{if(n+3>=cap)return 0;d[n++]='%';d[n++]=H[c>>4];d[n++]=H[c&15];}}d[n]=0;return 1;}
static void rect(int x,int y,int w,int h,int c){if(w>0&&h>0)api->fill_rect(x,y,w,h,c);}static void text(int x,int y,const char*s,int c){api->text(x,y,s,c,-1);}
static void glyph(int x,int y,int c,int color){int k=c<0x530?c:c>=0x1e00&&c<0x1f00?0x530+c-0x1e00:-1;if(k<0){text(x,y,"?",color);return;}for(int j=0;j<16;j++){int b=translation_font[k*16+j];for(int i=0;i<8;i++)if(b&(128>>i))rect(x+i,y+j,1,1,color);}}
static void utfblock(int x,int y,int w,int h,const char*s,int col){const unsigned char*p=(const unsigned char*)s;int X=x,Y=y;while(*p&&Y+16<=y+h){int c=utf(&p);if(c=='\n'||X+8>x+w){X=x;Y+=18;if(c=='\n')continue;if(Y+16>y+h)break;}if(c>=0x300&&c<0x370){glyph(X>=x+8?X-8:X,Y,c,col);continue;}if(c>=32&&c<127){char t[2]={(char)c,0};text(X,Y,t,col);}else glyph(X,Y,c,col);X+=8;}}
static void draw(void){rect(0,0,W,H,32);rect(0,0,W,48,42);text(14,14,"PICO TRANSLATE",15);text(162,14,"Online translation",38);text(16,59,"FROM",36);text(62,59,langs[src].name,95);text(W/2,59,"TO",36);text(W/2+28,59,langs[dst].name,95);
 int split=H/2;rect(15,83,W-30,split-91,34);rect(16,84,W-32,split-93,38);utfblock(24,91,W-48,split-110,input,35);text(16,split+4,"TRANSLATION",36);rect(15,split+25,W-30,H-split-82,34);rect(16,split+26,W-32,H-split-84,38);utfblock(24,split+33,W-48,H-split-103,result,35);
 text(14,H-51,"F5 source  F6 target  F8 import text  F9 translate",36);rect(0,H-25,W,25,38);text(10,H-20,status,36);
 if(selecting){int n=H/30-5;if(n<3)n=3;if(n>9)n=9;int top=choice-n/2;if(top<0)top=0;if(top>LANGS-n)top=LANGS-n;int bx=W/2-145,by=70;rect(bx,by,290,n*25+52,34);rect(bx+1,by+1,288,n*25+50,38);text(bx+12,by+9,selecting==1?"Choose source language":"Choose target language",35);for(int j=0;j<n;j++){int q=top+j,yy=by+30+j*25;if(q==choice)rect(bx+6,yy,278,22,95);text(bx+13,yy+3,langs[q].name,q==choice?15:35);}text(bx+10,by+n*25+32,"Arrows/PgUp/PgDn; Enter",36);}
 dirty=0;}
/* Google response for a specified source is a JSON array containing one
 * quoted translation. Reuse the strict MyMemory string decoder; do not guess
 * on malformed responses or HTML errors. */
static int parse_google(const char *s){
 static char wrap[8192];int n=0,escaped=0;
 while(*s==' '||*s=='\r'||*s=='\n'||*s=='\t')s++;
 if(*s++!='[')return 0;while(*s==' '||*s=='\r'||*s=='\n'||*s=='\t')s++;
 if(*s!='"')return 0;const char *begin=s++;
 while(*s){char c=*s++;if(escaped){escaped=0;continue;}if(c=='\\'){escaped=1;continue;}if(c=='"')break;}
 if(s[-1]!='"')return 0;const char*end=s;while(*s==' '||*s=='\r'||*s=='\n'||*s=='\t')s++;
 if(*s++!=']')return 0;while(*s==' '||*s=='\r'||*s=='\n'||*s=='\t')s++;if(*s)return 0;
 const char *prefix="{\"responseStatus\":200,\"translatedText\":";
 while(*prefix)wrap[n++]=*prefix++;while(begin<end){if(n>=(int)sizeof wrap-2)return 0;wrap[n++]=*begin++;}wrap[n++]='}';wrap[n]=0;
 return parse(wrap);
}
static void request(void){
 if(!input[0]){msg("Type text first.");return;}if(src==dst){msg("Choose two different languages.");return;}
 char url[1800]="https://clients5.google.com/translate_a/t?client=dict-chrome-ex&sl=";
 append(url,langs[src].code,sizeof url);append(url,"&tl=",sizeof url);append(url,langs[dst].code,sizeof url);append(url,"&q=",sizeof url);
 if(!url_encode(url,sizeof url,input)){msg("Text is too long.");return;}
 msg("Sending text to Google; MyMemory is fallback...");draw();u32 n=0;char net[100];
 int rc=api->net_get(url,buffer,sizeof buffer-1,&n,net,sizeof net);
 if(rc>=0&&n<sizeof buffer){buffer[n]=0;if(parse_google(buffer)){msg("Machine translation may be inaccurate. Provider: Google.");return;}}
 cp(url,"https://api.mymemory.translated.net/get?q=",sizeof url);
 if(!url_encode(url,sizeof url,input)){msg("Text is too long.");return;}
 append(url,"&langpair=",sizeof url);append(url,langs[src].code,sizeof url);append(url,"%7C",sizeof url);append(url,langs[dst].code,sizeof url);
 msg("Google unavailable; sending text to MyMemory...");draw();n=0;rc=api->net_get(url,buffer,sizeof buffer-1,&n,net,sizeof net);
 if(rc<0||n>=sizeof buffer){result[0]=0;msg("Translation services unavailable. Check network or try later.");return;}
 buffer[n]=0;if(!parse(buffer)){result[0]=0;msg("No usable translation returned. Try another language or text.");return;}
 msg("Machine translation may be inaccurate. Provider: MyMemory.");
}
static void import_text(void){char t[401];int n=api->fs_read("Translate.txt",t,400);if(n<=0||n>400){msg("Put UTF-8 text (up to 400 bytes) in Translate.txt first.");return;}for(int i=0;i<n;i++)if(t[i]==0){msg("Translate.txt contains invalid text.");return;}t[n]=0;cp(input,t,sizeof input);msg("Text imported. F9 sends it for translation.");}
int app_main(int argc,char**argv){(void)argc;(void)argv;if(!api->gfx_mode(1))return 1;api->cursor(0);api->gfx_size(&W,&H);while(1){int w,h;api->gfx_size(&w,&h);if(w!=W||h!=H){W=w;H=h;dirty=1;}int k=api->poll();if(selecting){if(k==27){selecting=0;dirty=1;}else if(k==KEY_UP&&choice>0){choice--;dirty=1;}else if(k==KEY_DOWN&&choice<LANGS-1){choice++;dirty=1;}else if(k==KEY_PGUP){choice-=10;if(choice<0)choice=0;dirty=1;}else if(k==KEY_PGDN){choice+=10;if(choice>=LANGS)choice=LANGS-1;dirty=1;}else if(k=='\n'||k=='\r'){if(selecting==1)src=choice;else dst=choice;selecting=0;result[0]=0;dirty=1;}}else if(k==27||k==KEY_F4)break;else if(k==KEY_F5){selecting=1;choice=src;dirty=1;}else if(k==KEY_F6){selecting=2;choice=dst;dirty=1;}else if(k==KEY_F8)import_text();else if(k==KEY_F9)request();else if(k==8){int n=len(input);if(n){do{n--;}while(n>0&&((u8)input[n]&0xc0)==0x80);input[n]=0;result[0]=0;dirty=1;}}else if(k>=32&&k<127){int n=len(input);if(n<400){input[n]=k;input[n+1]=0;result[0]=0;dirty=1;}}if(dirty)draw();api->sleep(20);}api->cursor(1);api->gfx_mode(0);return 0;}
