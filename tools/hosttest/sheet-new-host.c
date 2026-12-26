#include <stdio.h>
#include <string.h>
#define app_main sheet_app_main
#include "../../store_apps/sheet.c"
picoapi_t *api;
static int check(int c,int r,int value,int bad){int err=0,v=eval_cell(r*COLS+c,0,&err);if((!!err)!=bad||(!err&&v!=value)){printf("FAIL %d,%d got %d err %d\n",c,r,v,err);return 0;}return 1;}
int main(void){fresh();strcpy(sheet.cell[0],"12");strcpy(sheet.cell[1],"=A1*2+3");strcpy(sheet.cell[2],"=(B1-3)/2");if(!check(1,0,27,0)||!check(2,0,12,0))return 1;strcpy(sheet.cell[3],"=1/0");if(!check(3,0,0,1))return 2;strcpy(sheet.cell[4],"=F1");strcpy(sheet.cell[5],"=E1");if(!check(4,0,0,1))return 3;strcpy(sheet.cell[6],"=999999*999999");if(!check(6,0,0,1))return 4;strcpy(sheet.cell[7],"=H21");if(!check(7,0,0,1))return 5;strcpy(sheet.cell[7],"=A1+H20");if(!check(7,0,12,0)||!valid(&sheet))return 6;puts("PASS: references, precedence, parentheses, integer division, divide-by-zero, cycles, overflow, invalid references, empty cells");return 0;}
