#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define app_main store_app_main
#include "../../apps/store.c"
picoapi_t *api;
static int load(const char *path,unsigned char **out){FILE*f=fopen(path,"rb");if(!f){perror(path);exit(1);}fseek(f,0,SEEK_END);int n=ftell(f);rewind(f);*out=malloc(n+1);if(!*out||fread(*out,1,n,f)!=(size_t)n)exit(2);fclose(f);(*out)[n]=0;return n;}
int main(void){unsigned char *signedcat;int n=load("store_content/concept-catalog.pcat",&signedcat);if(n<71||memcmp(signedcat,"PCAT1\n",6)||!ed25519_verify(signedcat+6,signedcat+70,n-70,store_public_key))return 1;if(!parse((char*)signedcat+70)||count!=21)return 2;
char names[60][128],ids[60][128];FILE*f=fopen("store_content/concept-drive-ids.tsv","r");if(!f)return 3;int cnt=0;while(cnt<60&&fscanf(f,"%127s %127s",names[cnt],ids[cnt])==2)cnt++;fclose(f);if(cnt!=60)return 4;
for(int i=1;i<count;i++){struct item*t=&item[i];for(int j=-1;j<2;j++){const char *id=j<0?t->id:t->sid[j];const char *hash=j<0?t->hash:t->shash[j];int k=0;while(k<cnt&&strcmp(ids[k],id))k++;if(k==cnt){printf("Missing id %s %s\n",t->name,id);return 5;}char path[256];snprintf(path,sizeof path,"store_content/%s%s",j<0?"":"previews/",names[k]);unsigned char *blob;int size=load(path,&blob);if(!checkhash(blob,size,hash)||(j<0&&(size!=(int)t->bytes||memcmp(blob,"PKI1",4)))||(j>=0&&(size!=15366||memcmp(blob,"PSS1\240\140",6)))){printf("Mismatch %s %s\n",t->name,path);return 6;}free(blob);}}
printf("PASS: real Ed25519 signature, parser, %d product PKI and %d screenshot hashes (local only)\n",count-1,(count-1)*2);free(signedcat);return 0;}
