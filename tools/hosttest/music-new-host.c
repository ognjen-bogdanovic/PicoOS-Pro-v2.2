#include <stdio.h>
#include <string.h>
#define app_main music_app_main
#include "../../store_apps/music.c"
picoapi_t *api;
static void put16(u8*p,int n){p[0]=n;p[1]=n>>8;}static void put32(u8*p,int n){p[0]=n;p[1]=n>>8;p[2]=n>>16;p[3]=n>>24;}
int main(void){u8 w[52]={0};memcpy(w,"RIFF",4);put32(w+4,44);memcpy(w+8,"WAVEfmt ",8);put32(w+16,16);put16(w+20,1);put16(w+22,2);put32(w+24,48000);put32(w+28,192000);put16(w+32,4);put16(w+34,16);memcpy(w+36,"data",4);put32(w+40,8);if(!parse(w,sizeof w)||frames!=2||channels!=2||rate!=48000)return 1;put16(w+34,24);if(parse(w,sizeof w))return 2;put16(w+34,16);put32(w+40,100);if(parse(w,sizeof w))return 3;puts("PASS: PCM WAV format, channels, rate, frame count; rejects unsupported and truncated data");return 0;}
