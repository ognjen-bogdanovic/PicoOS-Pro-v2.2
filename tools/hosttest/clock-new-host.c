#include <stdio.h>
#include <string.h>
#define app_main clock_app_main
#include "../../store_apps/clock.c"
picoapi_t *api;static picoapi_t fake;static int beeps;
static void beep(u32 hz,u32 ms){if(hz&&ms)beeps++;}
int main(void){api=&fake;fake.beep=beep;char t[24];timefmt(t,3661000);if(strcmp(t,"01:01:01"))return 1;datefmt(t,2026,11,8);if(strcmp(t,"08-11-2026"))return 2;last=1000;view=1;control(' ');tick(62000);if(watch_ms!=61000)return 3;control(' ');tick(63000);if(watch_ms!=61000)return 4;control('r');if(watch_ms||runwatch)return 5;view=2;timer_ms=5000;control(' ');tick(68000);if(timer_ms||runtimer||!alarm||beeps!=1)return 6;control('r');if(timer_ms!=300000)return 7;puts("PASS: RTC formatting, stopwatch elapsed/pause/reset and timer alert/reset");return 0;}
