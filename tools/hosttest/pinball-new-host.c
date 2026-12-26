#include <stdio.h>
#define app_main pinball_app_main
#include "../../store_apps/pinball.c"
picoapi_t *api;
int main(void){reset_game();if(balls!=3||mode!=0)return 1;launch();if(mode!=1||vy>=0)return 2;ballx=100000;bally=500000;vy=100;leftkey=1;update(25);if(vy>=0||score!=10)return 3;ballx=200000;bally=571000;vy=100;leftkey=0;update(25);if(balls!=2||mode!=0)return 4;launch();ballx=200000;bally=571000;vy=100;update(25);launch();ballx=200000;bally=571000;vy=100;update(25);if(mode!=2||balls!=0)return 5;reset_game();ballx=150000;bally=190000;vx=0;vy=-200;launch();vy=-200;update(25);if(score!=100||vy<=0)return 6;puts("PASS: launch, flipper, ball loss, game over, bumper score");return 0;}
