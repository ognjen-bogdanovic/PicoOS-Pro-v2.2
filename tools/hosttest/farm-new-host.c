#include <stdio.h>
#define app_main farm_app_main
#include "../../store_apps/farm.c"
picoapi_t *api;
int main(void){fresh();x=0;y=0;plant(1);if(farm.coins!=95||farm.p[0].crop!=1)return 1;nextday();if(farm.p[0].stage)return 2;for(int i=0;i<3;i++){water();nextday();}if(farm.p[0].stage!=3||farm.day!=5)return 3;harvest();if(farm.coins!=107||farm.p[0].crop)return 4;if(!valid(&farm))return 5;farm.p[2].stage=8;if(valid(&farm))return 6;puts("PASS: seed cost, watering, day cycle, maturation, harvest and validation");return 0;}
