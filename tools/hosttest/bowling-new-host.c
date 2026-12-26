#include <stdio.h>
#define app_main bowling_app_main
#include "../../store_apps/bowling.c"
picoapi_t *api;static picoapi_t fake;static u32 ms(void){return 33;}
int main(void){api=&fake;fake.ms=ms;int perfect[12];for(int i=0;i<12;i++)perfect[i]=10;if(total_score(perfect,12)!=300)return 1;int spares[21];for(int i=0;i<21;i++)spares[i]=5;if(total_score(spares,21)!=150)return 2;int open[20];for(int i=0;i<20;i++)open[i]=(i%2)?4:5;if(total_score(open,20)!=90)return 3;reset();for(int i=0;i<12;i++)finish_roll(ALLPINS);if(mode!=2||nr!=12||score!=300)return 4;reset();for(int i=0;i<20;i++){int mask=standing&0x1f;finish_roll(i%2?0:mask);}if(mode!=2||nr!=20||score!=50)return 5;puts("PASS: perfect/spare/open scoring and 10th-frame roll rules");return 0;}
