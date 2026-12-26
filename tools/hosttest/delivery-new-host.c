#include <stdio.h>
#define app_main delivery_app_main
#include "../../store_apps/delivery.c"
picoapi_t *api;static picoapi_t fake;static u32 ms(void){return 10;}
int main(void){api=&fake;fake.ms=ms;reset();tick(50,100,0,1,0,0);if(vx<=0||sx<=60000||fuel>=100000)return 1;immune=0;sx=210000;sy=140000;tick(0,110,0,0,0,0);if(lives!=2||sx!=60000)return 2;immune=0;sx=stationx*1000;sy=stationy*1000;vx=vy=0;tick(0,5000,0,0,0,0);if(route!=1||score<1000)return 3;for(int i=0;i<3;i++){immune=0;sx=stationx*1000;sy=stationy*1000;vx=vy=0;tick(0,10000+i*3000,0,0,0,0);}if(mode!=1||route!=4)return 4;reset();immune=0;sx=stationx*1000;sy=stationy*1000;vx=100;tick(0,5000,0,0,0,0);if(lives!=2||route!=0)return 5;puts("PASS: thrust/fuel, obstacle collision, safe docking, all routes and fast-dock failure");return 0;}
