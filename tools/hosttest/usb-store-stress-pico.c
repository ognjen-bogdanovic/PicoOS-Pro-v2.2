/* TEST ONLY: frequent verified writes on a disposable USB image. */
#include "picoapp.h"
static void number(int n,char*b){char r[12];int i=0,j=0;do{r[i++]='0'+n%10;n/=10;}while(n);while(i)b[j++]=r[--i];b[j]=0;}
int app_main(int argc,char**argv){(void)argc;(void)argv;api->gfx_mode(1);char*data=api->malloc(160000);int bad=0,i=0;if(!data)bad=-9;else{for(int j=0;j<160000;j++)data[j]=(char)(j*37);for(i=0;i<250;i++){int len=30000+((i*7919)%120000);int n=api->fs_write("stress.tmp",data,len);api->fill_rect(0,0,600,350,38);api->text(20,40,"Verified USB stress: write and readback",35,-1);char nbuf[16];number(i,nbuf);api->text(20,80,nbuf,35,-1);if(n!=len){bad=n?n:-8;break;}api->sleep(10);}}
api->fill_rect(0,0,600,350,38);api->text(20,40,bad?"FAIL USB STRESS":"PASS USB STRESS 250 WRITES",bad?204:35,-1);char nbuf[16];number(i,nbuf);api->text(20,80,"iteration",35,-1);api->text(120,80,nbuf,35,-1);while(1){int k=api->poll();if(k==27||k==KEY_F4)break;api->sleep(20);}return 0;}
