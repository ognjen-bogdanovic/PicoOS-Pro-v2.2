#define main old_host_main
#include "menu_host.c"
#undef main
int main(void){W=640;H=480;icon_defaults();icon_count=29;if(icon_page_size()!=8||icon_pages()!=3)return 1;int seen[40]={0};for(int page=0;page<icon_pages();page++){icon_page=page;for(int i=BASE_ICON;i<icon_count;i++){if(!icon_visible(i))continue;int x,y;icon_pos(i,&x,&y);if(x>=W-190||y>=H-TB_H||hit_hover(x,y)!=500+i)return 2;seen[i]++;}}for(int i=BASE_ICON;i<icon_count;i++)if(seen[i]!=1)return 3;icon_page=0;icon_page_step(1);if(icon_page!=1)return 4;icon_page_step(1);icon_page_step(1);if(icon_page!=2)return 5;icon_page_step(-1);if(icon_page!=1)return 6;puts("PASS: 21 optional icons on three pages, distinct visible targets and bounded navigation at 640x480");return 0;}
