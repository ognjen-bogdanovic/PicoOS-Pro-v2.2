#include <stdio.h>
#define app_main builder_app_main
#include "../../store_apps/builder.c"
picoapi_t *api;
int main(void){fresh();if(!valid(&world)||world.block[65].height!=1)return 1;cx=5;cy=5;material=3;modify(1);if(world.block[65].height!=2||world.block[65].type!=3||!changed)return 2;undo();if(world.block[65].height!=1||world.block[65].type!=1)return 3;for(int i=0;i<10;i++)modify(1);if(world.block[65].height!=5)return 4;for(int i=0;i<10;i++)modify(0);if(world.block[65].height!=0)return 5;world.block[0].type=9;if(valid(&world))return 6;puts("PASS: creation, validation, build, undo, height limits and invalid save rejection");return 0;}
