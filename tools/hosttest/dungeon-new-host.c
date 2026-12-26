#include <stdio.h>
#define app_main dungeon_app_main
#include "../../store_apps/dungeon.c"
picoapi_t *api;static picoapi_t fake;static u32 now(void){return 100;}
int main(void){api=&fake;fake.ms=now;for(int s=0;s<200;s++){seed=s;level=1;lives=3;score=0;mode=0;generate();bfs(1,1);if(dist[idx(kx,ky)]<0||dist[idx(ex,ey)]<0||dist[idx(spawnx[0],spawny[0])]<10||dist[idx(spawnx[1],spawny[1])]<10)return 1;bfs(kx,ky);if(dist[idx(ex,ey)]<0)return 2;}seed=1;level=1;lives=3;score=0;mode=0;generate();immune=0;death(100);if(lives!=2||px!=1||py!=1)return 3;death(101);if(lives!=2)return 4;death(3000);death(6000);if(mode!=2||lives!=0)return 5;puts("PASS: 200 mazes are reachable; enemy spawn, lives, immunity, game-over");return 0;}
