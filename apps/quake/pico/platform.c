/* PicoOS backend for quakegeneric, GPL-2.0-or-later. */
#include "picoapp.h"
#include "quakegeneric.h"
static u32 last;
int pico_quake_graphics_active;
void QG_Init(void) { if(!api->gfx_mode(1) || !api->gfx256()) { api->puts("Quake needs 256 colour graphics\n"); api->exit(1); } pico_quake_graphics_active=1; api->cursor(0); }
void QG_Quit(void) { pico_quake_graphics_active=0; api->gfx_mode(0); }
void QG_DrawFrame(void *pixels) { api->blit((const u8 *)pixels,320,240); }
void QG_SetPalette(unsigned char pal[768]) { api->setpal(pal); }
void QG_GetMouseMove(int *x,int *y) { *x=0;*y=0; }
void QG_GetJoyAxes(float *axes) { for(int i=0;i<QUAKEGENERIC_JOY_MAX_AXES;i++) axes[i]=0; }
int app_main(int argc,char **argv) {
    u32 n=0; if(!api->fsmap("pak0.pak",&n) || n < 12) {api->puts("Quake data pak0.pak is unavailable.\n");return 1;}
    QG_Create(argc,argv); last=api->ms();
    for(;;){ u32 now=api->ms();u32 dt=now-last;if(dt<14){api->sleep(2);continue;} last=now;if(dt>100)dt=100; QG_Tick((double)dt/1000.0); }
}
