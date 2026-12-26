#include <stdio.h>
#include <string.h>
#define app_main translate_app_main
#include "../../store_apps/translate.c"
picoapi_t *api;
int main(void){
 if(LANGS<50)return 1;
 if(!parse("{\"responseData\":{\"translatedText\":\"Goedemorgen\"},\"responseStatus\":200}")||strcmp(result,"Goedemorgen"))return 2;
 if(!parse("{\"translatedText\":\"caf\\u00e9 &amp; tea &#39;yes&#39;\",\"responseStatus\":200}")||strcmp(result,"caf\xc3\xa9 & tea 'yes'"))return 3;
 if(parse("{\"translatedText\":\"\",\"responseStatus\":200}")||parse("{\"translatedText\":\"bad\",\"responseStatus\":403}")||parse("{\"translatedText\":\"bad\\u00zz\",\"responseStatus\":200}")||parse("{\"translatedText\":\"bad\",\"responseStatus\":2001}"))return 4;
 char a[100]="https://example/?q=";if(!url_encode(a,sizeof a,"hello & caf\xc3\xa9")||strcmp(a,"https://example/?q=hello%20%26%20caf%C3%A9"))return 5;
 const unsigned char *p=(const unsigned char*)"\xc3\xa9";if(utf(&p)!=233||*p)return 6;
 if(!parse_google("[\"Bonjour\"]")||strcmp(result,"Bonjour"))return 7;
 if(!parse_google("[\"caf\\u00e9\"]")||strcmp(result,"caf\xc3\xa9"))return 8;
 if(parse_google("[\"unterminated")||parse_google("[]")||parse_google("[\"bad\\u00zz\"]")||parse_google("[\"first\",\"second\"]"))return 9;
 puts("PASS: 64 languages, MyMemory and Google array parsing, UTF-8, errors and URL encoding");return 0;
}
