#define main old_host_main
#include "menu_host.c"
#undef main
static unsigned char bytes[2000];static unsigned used;static int available=1;
static int ps(char *s,int n){(void)s;(void)n;return available;}
static int wr(const char*n,const char*b,u32 z){if(strcmp(n,"desktop.icn")||z>sizeof bytes)return -1;memcpy(bytes,b,z);used=z;return (int)z;}
static int rd(const char*n,char*b,u32 z){if(strcmp(n,"desktop.icn")||!used)return -1;if(z>used)z=used;memcpy(b,bytes,z);return (int)z;}
int main(void){W=640;H=480;fake.persistence=ps;fake.fs_write=wr;fake.fs_read=rd;icon_count=10;scpy(icon_prog[8],"recipes.pico");scpy(icon_prog[9],"slides.pico");icon_defaults();icon_x[0]=300;icon_y[0]=180;icon_x[8]=350;icon_y[8]=200;if(icon_layout_save())return 1;
 scpy(icon_prog[8],"slides.pico");scpy(icon_prog[9],"recipes.pico");icon_defaults();icon_layout_load();if(icon_x[0]!=300||icon_y[0]!=180||icon_x[9]!=350||icon_y[9]!=200)return 2;
 icon_defaults();bytes[0]='X';icon_layout_load();if(icon_x[0]!=22)return 3;
 available=0;if(icon_layout_save()!=-1)return 4;
 puts("PASS: desktop layout keyed by identity survives reordering; rejects corrupt layout and missing verified USB");return 0;}
