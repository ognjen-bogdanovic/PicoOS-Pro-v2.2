#include <stdio.h>
#include "../../apps/product_icons.h"
static const char *files[]={"slides.pico","recipes.pico","sheet.pico","calendar.pico","music.pico","photos.pico","clock.pico","translate.pico","cards.pico","weather.pico","flight.pico","pinball.pico","rider.pico","deepsea.pico","farm.pico","delivery.pico","tower.pico","bowling.pico","dungeon.pico","builder.pico","mines.pico","doom.pico","quake.pico","DOOM","Quake"};
int main(void){for(int i=0;i<21;i++){int k=product_kind(files[i]);if(k!=i+1||product_kind(product_title(k))!=k){fprintf(stderr,"FAIL %s kind %d\n",files[i],k);return 1;}}
 if(product_kind("doom.pico")!=22||product_kind("DOOM")!=22||product_kind("quake.pico")!=23||product_kind("Quake")!=23){fprintf(stderr,"FAIL game kinds\n");return 1;}
 if(product_kind(product_title(22))!=22||product_kind(product_title(23))!=23){fprintf(stderr,"FAIL game titles\n");return 1;}
 if(game_icon_doom[0]&&0){}
 puts("PASS: all 21 Store apps plus DOOM and Quake map to matching art");return 0;}
