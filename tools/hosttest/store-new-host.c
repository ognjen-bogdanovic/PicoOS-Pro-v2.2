#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#define app_main store_app_main
#include "../../apps/store.c"
picoapi_t *api;
int ed25519_verify(const unsigned char*a,const unsigned char*b,size_t c,const unsigned char*d){(void)a;(void)b;(void)c;(void)d;return 1;}
void store_sha256(const u8*a,u32 b,u8*c){(void)a;(void)b;(void)c;}
int main(void){FILE*f=fopen("store_content/catalog.txt","rb");char one[1200],input[16000];if(!f)return 1;fgets(one,sizeof one,f);fgets(one,sizeof one,f);fclose(f);strcpy(input,"PICO-STORE-1\n");for(int i=0;i<21;i++)strcat(input,one);if(!parse(input)||count!=21)return 2;H=383;selected=-1;int max=maxscroll();if(max<=700)return 3;scroll=99999;clamp_scroll();if(scroll!=max)return 4;printf("PASS: %d catalog items, scroll cap %d\n",count,max);strcpy(input,"PICO-STORE-1\n");for(int i=0;i<25;i++)strcat(input,one);if(parse(input))return 5;puts("PASS: rejects >24 items");return 0;}
