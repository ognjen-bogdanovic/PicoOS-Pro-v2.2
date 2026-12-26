#include <stdio.h>
#include "../../apps/product_icons.h"
#include "../../apps/store_game_art.h"
static int calls,bad,xx,yy,ss;
static void r(int x,int y,int w,int h,int c){calls++;if(x<xx||y<yy||x+w>xx+ss||y+h>yy+ss||w<=0||h<=0||!((c>=80&&c<=199)||(c>=216&&c<=255)))bad=1;}
int main(void){for(int k=11;k<=20;k++){for(int size=60;size<=72;size+=12){xx=10;yy=20;ss=size;calls=bad=0;store_game_icon(k,xx,yy,ss,r);if(!calls||bad)return 1;}for(int j=11;j<k;j++){int diff=0;for(int i=0;i<48*48;i++)if(store_game_art[k-11][i]!=store_game_art[j-11][i])diff++;if(diff<100)return 2;}}puts("PASS: ten distinct game images, shared-palette indices, bounded drawing at both Store sizes");return 0;}
