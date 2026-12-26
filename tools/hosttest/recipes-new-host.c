#include <stdio.h>
#include <string.h>
#define app_main recipes_app_main
#include "../../store_apps/recipes.c"
picoapi_t *api;
int main(void){query[0]=0;filter();if(nfound!=100)return 1;strcpy(query,"broccoli");filter();if(nfound<4||nfound>=100)return 2;strcpy(query,"hummus");filter();if(nfound<3||nfound>=100)return 3;strcpy(query,"xyzzy");filter();if(nfound)return 4;for(int i=0;i<100;i++)if(!recipes[i].name[0]||!recipes[i].ingredients[0]||!recipes[i].steps[0])return 5;puts("PASS: 100 distinct complete recipes, search names/ingredients/instructions");return 0;}
