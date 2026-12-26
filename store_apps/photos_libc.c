#include "picoapp.h"
void *malloc(size_t n){size_t *p=(size_t*)api->malloc(n+sizeof(size_t));if(!p)return NULL;*p=n;return p+1;}
void free(void *p){if(p)api->free((size_t*)p-1);}
void *memcpy(void*d,const void*s,size_t n);
int memcmp(const void*a,const void*b,size_t n){const u8*x=a,*y=b;for(size_t i=0;i<n;i++)if(x[i]!=y[i])return x[i]-y[i];return 0;}
void *realloc(void*p,size_t n){if(!p)return malloc(n);if(!n){free(p);return NULL;}size_t old=*((size_t*)p-1);void*q=malloc(n);if(q){memcpy(q,p,n<old?n:old);free(p);}return q;}
