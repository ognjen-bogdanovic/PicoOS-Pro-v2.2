#include <stdio.h>
#define app_main tower_app_main
#include "../../store_apps/tower.c"
picoapi_t *api;
int main(void){reset();tx=0;ty=3;build(1);if(nt||money!=220)return 1;tx=1;ty=5;build(1);if(nt!=1||money!=150)return 2;build(2);if(nt!=1||money!=150)return 3;upgrade();if(towers[0].level!=2||money!=50)return 4;begin_wave();if(wave!=1||spawnleft!=6||!active)return 5;for(int i=0;i<1000&&!mode&&active;i++)tick(35);if(active||hearts>=15)return 6;reset();hearts=1;begin_wave();for(int i=0;i<1000&&!mode;i++)tick(35);if(mode!=2||hearts!=0)return 7;puts("PASS: placement, costs, upgrade, wave spawning, leaks, loss");return 0;}
