/* hshim.h -- lets kernel/wm.c compile as a normal 64-bit host program */
#ifndef HSHIM_H
#define HSHIM_H
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;
#define irq_save() 0u
#define irq_restore(f) ((void)(f))
#define kmalloc malloc
#define kfree free
struct wm_surf;
int  task_self(void); int task_done(int); int task_kill(int); void task_reap(int);
void sleep_ms(u32);
const u8 *gfx_glyph(int c);
void *fs_find(const char *);
int  store_extract(const char *);
int  pico_bg_surf(const char *name, int argc, char **argv, void *surf);
void wm_attach(struct wm_surf *s, int pid);
#endif
