/* Narrow adapter test only; does not execute the game or PicoOS. */
#include <stdio.h>
#include <stdlib.h>
#include "picoapp.h"
#include "quakegeneric.h"
static int state[512];
static int kd(int sc) { return sc >= 0 && sc < 512 ? state[sc] : 0; }
picoapi_t fake, *api=&fake;
int QG_GetKey(int *,int *);
static void check(int sc,int value,int expected,int event) {
    int d=-1,k=-1; state[sc]=value;
    int got=QG_GetKey(&d,&k);
    if(got!=event || (event && (d!=value || k!=expected))) {
        fprintf(stderr,"FAIL scan=%x got=%d key=%d down=%d\n",sc,got,k,d); exit(1);
    }
}
int main(void) {
 fake.keydown=kd;
 const int scans[]={0x148,0x150,0x14b,0x14d,0x39,0x1d,0x15,0x31};
 const int keys[]={K_UPARROW,K_DOWNARROW,K_LEFTARROW,K_RIGHTARROW,K_SPACE,K_CTRL,'y','n'};
 for(int i=0;i<8;i++){check(scans[i],1,keys[i],1);check(scans[i],0,keys[i],1);}
 /* Releasing one Ctrl while the other stays down must not release attack. */
 check(0x1d,1,K_CTRL,1); check(0x11d,1,K_CTRL,0);
 check(0x1d,0,K_CTRL,0); check(0x11d,0,K_CTRL,1);
 puts("PASS Quake input adapter: arrows, space, ctrl, y/n edges and combined ctrl");
}
