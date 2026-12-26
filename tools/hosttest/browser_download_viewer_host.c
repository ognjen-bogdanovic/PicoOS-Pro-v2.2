/* Real downloader/viewer/decoder/colour code with a fault-injecting host FS. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "picoapp.h"
#include "browser_image.h"
#include "browser_download.h"
#include "browser_viewer.h"

static picoapi_t fake; picoapi_t *api = &fake;
typedef struct { char name[32]; unsigned char *data; unsigned size, cap; int used; } file_t;
static file_t files[24]; static int persistence_off, write_fail, corrupt_next_read, corrupt_after_write, launch_count;
static unsigned char *png_data, *jpg_data; static int png_size, jpg_size;

static unsigned char *load(const char *path, int *size)
{
    FILE *f=fopen(path,"rb"); if(!f){perror(path);exit(2);} fseek(f,0,SEEK_END);long n=ftell(f);rewind(f);
    unsigned char *p=malloc((size_t)n); if(!p||fread(p,1,(size_t)n,f)!=(size_t)n)exit(2);fclose(f);*size=(int)n;return p;
}
static void clear_files(void)
{
    for (int i=0;i<24;i++) { if(files[i].used&&files[i].cap)free(files[i].data); files[i].used=0;files[i].data=0;files[i].size=files[i].cap=0; }
    write_fail=corrupt_next_read=corrupt_after_write=launch_count=0;
}
static int find(const char *name) { for(int i=0;i<24;i++)if(files[i].used&&!strcmp(files[i].name,name))return i;return-1; }
static void add_static(const char *name,unsigned char *data,unsigned size)
{
    int i=find(name);if(i<0)for(i=0;i<24&&files[i].used;i++);if(i>=24)exit(2);
    files[i].used=1;files[i].cap=0;files[i].data=data;files[i].size=size;strncpy(files[i].name,name,31);files[i].name[31]=0;
}
static int f_read(const char *name,char *buf,u32 max)
{
    int i=find(name);if(i<0)return-1;unsigned n=files[i].size<max?files[i].size:max;memcpy(buf,files[i].data,n);
    if(corrupt_next_read&&n){buf[0]^=0x55;corrupt_next_read=0;}return(int)n;
}
static int f_write(const char *name,const char *buf,u32 size)
{
    if(write_fail)return-1;int i=find(name);if(i<0)for(i=0;i<24&&files[i].used;i++);if(i>=24)return-1;
    if(files[i].cap<size){unsigned char *p=realloc(files[i].cap?files[i].data:0,size);if(!p)return-2;files[i].data=p;files[i].cap=size;}
    memcpy(files[i].data,buf,size);files[i].size=size;files[i].used=1;strncpy(files[i].name,name,31);files[i].name[31]=0;
    corrupt_next_read=corrupt_after_write;corrupt_after_write=0;return(int)size;
}
static int f_delete(const char *name)
{
    int i=find(name);if(i<0)return-1;if(files[i].cap)free(files[i].data);files[i].used=0;files[i].data=0;files[i].size=files[i].cap=0;return 0;
}
static int f_files(int i,char *name,u32 *size)
{
    if(i<0||i>=24||!files[i].used)return 0;memset(name,0,16);strncpy(name,files[i].name,15);if(size)*size=files[i].size;return 1;
}
static void *f_malloc(size_t n){return malloc(n);}static void f_free(void *p){free(p);}
static int f_persistence(char *s,int max){if(max>2)strcpy(s,"ok");return persistence_off?0:1;}
static int f_net_get(const char *url,char *buf,u32 cap,u32 *got,char *status,int sm)
{
    (void)sm;strcpy(status,"HTTP/1.1 200 OK");const unsigned char *data=jpg_data;unsigned size=(unsigned)jpg_size;
    if(strstr(url,".png")){data=png_data;size=(unsigned)png_size;}if(size>cap)return-20;memcpy(buf,data,size);*got=size;return 0;
}
static const char *f_launch(const char *name){if(name){if(!strcmp(name,"@wallpaper"))launch_count++;return name;}return 0;}
static void require(int ok,const char *what){if(!ok){fprintf(stderr,"FAIL: %s\n",what);exit(1);}}
static void require_saved(const char *name,const unsigned char *data,unsigned size)
{
    int i=find(name);require(i>=0,"saved file exists");require(files[i].size==size,"saved file exact length");require(!memcmp(files[i].data,data,size),"saved file full byte comparison");
}
static int file_count(void){int n=0;for(int i=0;i<24;i++)n+=files[i].used;return n;}

int main(void)
{
    memset(&fake,0,sizeof fake);fake.version=25;fake.size=sizeof fake;
    fake.fs_read=f_read;fake.fs_write=f_write;fake.fs_delete=f_delete;fake.files=f_files;
    fake.malloc=f_malloc;fake.free=f_free;fake.persistence=f_persistence;fake.net_get=f_net_get;fake.win_launch=f_launch;
    png_data=load("tests/web/wikipedia-netherlands-flag.png",&png_size);
    jpg_data=load("tests/web/youtube-me-at-the-zoo.jpg",&jpg_size);
    char name[64],second[64];
    browser_download_basename("https://example.test/a%20photo.JPEG?x=1",name,sizeof name);
    require(!strcmp(name,"a photo.JPEG"),"basename sanitising and percent decoding");

    clear_files();strcpy(name,"1234567890123456789012345678901");add_static(name,(unsigned char*)"old",3);
    require(browser_download_unique_name(name,second,sizeof second)==0,"long collision gets a unique name");
    require(strcmp(name,second)&&strlen(second)<=31&&strstr(second,"-2"),"long collision is shortened for numeric suffix");

    clear_files();add_static("report.bin",(unsigned char*)"old",3);
    require(browser_download_save("report.bin","abcdef",6,name,sizeof name)==0,"ordinary save");
    require(!strcmp(name,"report-2.bin"),"ordinary save avoids overwrite");require_saved(name,(const unsigned char*)"abcdef",6);
    require_saved("report.bin",(const unsigned char*)"old",3);
    persistence_off=1;int before=file_count();require(browser_download_save("new.bin","x",1,name,sizeof name)==-30,"persistence is mandatory");require(file_count()==before&&!name[0],"persistence failure saves nothing");persistence_off=0;
    write_fail=1;require(browser_download_save("new.bin","x",1,name,sizeof name)<0,"write failure is reported");require(find("new.bin")<0,"write failure leaves no successful file");write_fail=0;
    corrupt_after_write=1;
    require(browser_download_save("bad.bin","xyz",3,name,sizeof name)==-31,"readback mismatch is reported");
    require(find("bad.bin")<0&&!name[0],"readback mismatch removes the partial file");
    require(browser_download_save("good.bin","xyz",3,name,sizeof name)==0,"normal readback succeeds");require_saved("good.bin",(const unsigned char*)"xyz",3);

    clear_files();
    require(browser_download_fetch("https://example.test/youtube-me-at-the-zoo.jpg",name,sizeof name)==0,"general fetch and save");
    require_saved(name,jpg_data,(unsigned)jpg_size);
    browser_viewer_t v;memset(&v,0,sizeof v);
    require(browser_viewer_open_url(&v,"https://example.test/youtube-me-at-the-zoo.jpg",160,100)==0,"remote JPEG viewer");
    int sw=0,sh=0;require(browser_image_dimensions(jpg_data,jpg_size,&sw,&sh)==0,"JPEG source dimensions");
    int aspect=v.width*sh-v.height*sw;if(aspect<0)aspect=-aspect;require(aspect<=sw,"viewer preserves aspect ratio within integer rounding");
    require(v.original_size==jpg_size&&!memcmp(v.original,jpg_data,(unsigned)jpg_size),"viewer retains original JPEG bytes");
    require(browser_viewer_save(&v)==0&&v.saved,"viewer Save image");require_saved(v.name,jpg_data,(unsigned)jpg_size);require(strstr(v.name,"-2") != NULL,"viewer save also avoids overwriting");
    unsigned char *pixels=malloc((unsigned)(v.width*v.height));require(pixels!=0,"test allocation");memcpy(pixels,v.pixels,(unsigned)(v.width*v.height));int vw=v.width,vh=v.height;
    require(browser_viewer_set_wallpaper(&v)==0,"Set wallpaper succeeds");
    int wi=find("wallpaper.img");require(wi>=0&&files[wi].size==8u+(unsigned)vw*vh,"PWL exact size");
    require(!memcmp(files[wi].data,"PWL1",4),"PWL magic");require(files[wi].data[4]+(files[wi].data[5]<<8)==vw&&files[wi].data[6]+(files[wi].data[7]<<8)==vh,"PWL dimensions");
    require(!memcmp(files[wi].data+8,pixels,(unsigned)(vw*vh)),"PWL contains exact visible pixels");
    require(find("wallpaper.cfg")>=0&&f_read("wallpaper.cfg",name,sizeof name)==15&&!memcmp(name,"WALLPAPER 1\n99\n",15),"persistent custom theme 99");require(launch_count==1,"running desktop refresh request");free(pixels);browser_viewer_close(&v);

    clear_files();add_static("small.jpg",jpg_data,(unsigned)jpg_size);memset(&v,0,sizeof v);
    require(browser_viewer_open_file(&v,"small.jpg",512,384)==0,"local JPEG viewer");
    require(v.width==sw&&v.height==sh&&v.saved,"small images are not unnecessarily upscaled and local files are already saved");
    before=file_count();require(browser_viewer_save(&v)==0&&file_count()==before,"saving a local image does not duplicate it");browser_viewer_close(&v);
    add_static("big.png",png_data,BROWSER_DOWNLOAD_CAP+1u);require(browser_viewer_open_file(&v,"big.png",100,100)<0,"oversized local file is rejected before decoding");require(!v.active,"oversized file never becomes an active viewer");
    browser_viewer_close(&v);
    printf("PASS: real PNG/JPEG viewer, aspect/no-upscale, original-byte saves, unique long names, 2 MiB bound, PWL wallpaper and launch refresh\n");
    free(png_data);free(jpg_data);clear_files();return 0;
}
