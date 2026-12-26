#include <stdio.h>
#define app_main deepsea_app_main
#include "../../store_apps/deepsea.c"
picoapi_t *api;
int main(void){for(int i=0;i<200;i++){seed=i;generate();bfs(1,1);int n=0;for(int j=0;j<SZ;j++)if(loot[j]){n++;if(dist[j]<0)return 1;}if(n!=5)return 2;}mode=0;found=5;px=1;py=2;wall[ix(1,1)]=0;step(0,-1);if(mode!=1)return 3;mode=0;air=20;last=100;tick(125);if(mode!=2||air!=0)return 4;puts("PASS: 200 maps contain five reachable treasures; return win and oxygen loss");return 0;}
