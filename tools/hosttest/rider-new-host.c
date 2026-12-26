#include <stdio.h>
#define app_main rider_app_main
#include "../../store_apps/rider.c"
picoapi_t *api;static picoapi_t fake;static u32 ms(void){return 10;}
int main(void){api=&fake;fake.ms=ms;reset();jump();if(vy>=0||grounded)return 1;int a=vx;tick(40,2000,0,1);if(vx<=a)return 2;immune=0;x=450000;y=(terrain(450)-12)*1000;vy=0;vx=80;tick(0,4000,0,0);if(lives!=2)return 3;immune=0;x=2001000;y=(terrain(2001)-12)*1000;vx=0;tick(0,6000,0,0);if(checkpoint!=2000)return 4;for(int i=0;i<3;i++){x=3600000;y=(terrain(3600)-12)*1000;vy=vx=0;tick(0,10000+i*2000,0,0);}if(mode!=1||route!=3)return 5;puts("PASS: jump, pedal, rock collision, checkpoint, three-trail completion");return 0;}
