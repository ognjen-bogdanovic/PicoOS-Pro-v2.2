#include <stdio.h>
#define app_main slides_app_main
#include "../../store_apps/slides.c"
picoapi_t *api;static picoapi_t fake;static int reads;
static int read_stub(const char*n,char*b,u32 cap){(void)n;(void)b;(void)cap;reads++;return -1;}
int main(void){api=&fake;fake.fs_read=read_stub;fresh();changed=1;action(1);if(reads)return 1;changed=0;action(1);if(reads!=1)return 2;append('X');if(!seq(deck.slide[0].title,"X"))return 3;addslide();if(deck.count!=2||deck.current!=1)return 4;delete_slide();if(deck.count!=2||!delete_pending)return 5;delete_slide();if(deck.count!=1||deck.current||delete_pending)return 6;action(4);if(deck.slide[0].theme!=1)return 7;puts("PASS: unsaved open protection, placeholder replacement, add, guarded delete, theme");return 0;}
