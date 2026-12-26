#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#define app_main store_app_main
#include "../../apps/store.c"
picoapi_t *api;
int ed25519_verify(const unsigned char*a,const unsigned char*b,size_t c,const unsigned char*d){(void)a;(void)b;(void)c;(void)d;return 1;}
void store_sha256(const u8*a,u32 b,u8*c){(void)a;(void)b;(void)c;}
int main(void){FILE*f=fopen("store_content/concept-catalog.txt","rb");char b[16000];if(!f)return 1;int n=fread(b,1,sizeof(b)-1,f);fclose(f);b[n]=0;if(!parse(b)||shown_count!=21||shown[0]!=0)return 2;choose_category(1);if(shown_count!=11||shown[0]!=0||strcmp(item[shown[1]].name,"Pico Flight"))return 3;choose_category(2);if(shown_count!=10||strcmp(item[shown[0]].name,"Pico Slides")||strcmp(item[shown[9]].name,"Pico Weather"))return 4;choose_category(0);if(shown_count!=21||focus||scroll||selected!=-1)return 5;puts("PASS: Home 21, Games 11 including Minesweeper, Apps 10, focus reset");return 0;}
