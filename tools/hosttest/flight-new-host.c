#include <stdio.h>
#define app_main flight_app_main
#include "../../store_apps/flight.c"
picoapi_t *api;static picoapi_t fake;static int key(int a){(void)a;return 0;}
int main(void){api=&fake;fake.keydown=key;if(ROUTES!=24)return 1;for(route=0;route<ROUTES;route++){reset();phase=1;alt=0;pos=2400;speed=100;step(30);if(state!=1||passengers<=0)return 2;}reset();phase=1;alt=0;pos=500;step(30);if(state!=2)return 3;reset();phase=1;alt=0;pos=2400;speed=200;step(30);if(state!=2)return 4;puts("PASS: 24 routes, landing, off-runway crash and excessive speed");return 0;}
