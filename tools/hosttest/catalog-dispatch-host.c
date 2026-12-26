/* Host-only: local files emulate Drive, no real install, icon, QEMU or USB. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define app_main store_app_main
#include "../../apps/store.c"
picoapi_t *api;static picoapi_t fake;
static char names[60][128],ids[60][128],saved[1048576];static int lens,launches,opens;
static int load(const char *path,unsigned char **out){FILE*f=fopen(path,"rb");if(!f){perror(path);exit(1);}fseek(f,0,SEEK_END);int n=ftell(f);rewind(f);*out=malloc(n+1);if(!*out||fread(*out,1,n,f)!=(size_t)n)exit(2);fclose(f);(*out)[n]=0;return n;}
static void fr(int x,int y,int w,int h,int c){(void)x;(void)y;(void)w;(void)h;(void)c;}
static void tx(int x,int y,const char*s,int f,int b){(void)x;(void)y;(void)s;(void)f;(void)b;}
static int bl(const u8*f,int fw,int fh,int x,int y,int w,int h){(void)f;(void)fw;(void)fh;(void)x;(void)y;(void)w;(void)h;return 0;}
static int persist(char*s,int m){(void)s;(void)m;return 1;}
static int fswrite(const char *s,const char *b,u32 n){if(strcmp(s,"store-download.pki")||n>sizeof saved)return -1;memcpy(saved,b,n);lens=n;return n;}
static int openpki(const char*s,pki_info_t*out){(void)out;if(strcmp(s,"store-download.pki")||lens<4||memcmp(saved,"PKI1",4))return -1;opens++;return 0;}
static const char*launch(const char*s){if(strcmp(s,"installer.pico"))return 0;launches++;return s;}
static int get(const char*url,char*out,u32 max,u32*got,char*status,int stmax){(void)status;(void)stmax;const char*id=strstr(url,"&id=");if(!id)return -1;id+=4;int i=0;while(i<60&&strcmp(ids[i],id))i++;if(i==60)return -1;char p[256];snprintf(p,sizeof p,"store_content/%s%s",strstr(names[i],".pss")?"previews/":"",names[i]);unsigned char*b;int n=load(p,&b);if(n>(int)max){free(b);return -1;}memcpy(out,b,n);free(b);*got=n;return 0;}
int main(void){FILE*f=fopen("store_content/concept-drive-ids.tsv","r");if(!f)return 1;int n=0;while(n<60&&fscanf(f,"%127s %127s",names[n],ids[n])==2)n++;fclose(f);if(n!=60)return 2;unsigned char *cat;int len=load("store_content/concept-catalog.pcat",&cat);if(len<71||!ed25519_verify(cat+6,cat+70,len-70,store_public_key)||!parse((char*)cat+70)||count!=21)return 3;api=&fake;fake.fill_rect=fr;fake.text=tx;fake.blit_rect=bl;fake.net_get=get;fake.persistence=persist;fake.fs_write=fswrite;fake.pki_open=openpki;fake.win_launch=launch;W=640;H=400;data=malloc(MAXDL+1);frame=malloc(W*H);
for(selected=1;selected<count;selected++){lens=0;previews();if(!shotok[0]||!shotok[1]){printf("Preview fail %s\n",item[selected].name);return 4;}download();if(lens!=(int)item[selected].bytes||opens!=selected||launches!=selected){printf("Download dispatch fail %s %s\n",item[selected].name,message);return 5;}}
selected=1;char save=item[1].hash[0];item[1].hash[0]=save=='0'?'1':'0';download();if(opens!=20||launches!=20){puts("Tampered hash accepted");return 6;}puts("PASS: 20 products locally mocked screenshots and download to installer; bad hash rejected. No installation or real Drive tested.");return 0;}
