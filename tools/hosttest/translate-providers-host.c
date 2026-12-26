#include <stdio.h>
#include <string.h>
#define app_main translate_app_main
#include "../../store_apps/translate.c"
picoapi_t *api;static picoapi_t fake;static int calls,fail_google,fail_all;
static void rect_(int a,int b,int c,int d,int e){(void)a;(void)b;(void)c;(void)d;(void)e;}
static void text_(int a,int b,const char*c,int d,int e){(void)a;(void)b;(void)c;(void)d;(void)e;}
static int get_(const char*u,char*b,u32 cap,u32*got,char*s,int sm){(void)s;(void)sm;calls++;if(fail_all)return -1;const char*v;if(strstr(u,"clients5.google.com")){if(fail_google)return -1;v="[\"Good morning\"]";}else if(strstr(u,"api.mymemory.translated.net"))v="{\"translatedText\":\"Hello\",\"responseStatus\":200}";else return -1;*got=strlen(v);if(*got>=cap)return -1;memcpy(b,v,*got);return 0;}
int main(void){api=&fake;fake.fill_rect=rect_;fake.text=text_;fake.net_get=get_;W=600;H=380;strcpy(input,"Goedemorgen");request();if(calls!=1||strcmp(result,"Good morning")||!strstr(status,"Google"))return 1;calls=0;fail_google=1;request();if(calls!=2||strcmp(result,"Hello")||!strstr(status,"MyMemory"))return 2;calls=0;fail_all=1;request();if(calls!=2||result[0]||!strstr(status,"unavailable"))return 3;puts("PASS: Google success, MyMemory fallback and both-services failure");return 0;}
