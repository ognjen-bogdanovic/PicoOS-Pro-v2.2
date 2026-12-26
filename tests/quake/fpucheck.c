/* Target-machine regression: two tasks retain different x87 stack values
 * over voluntary yields and preemption. Run only in an expendable VM image. */
#include "picoapp.h"
int app_main(int argc, char **argv) {
    int child = argc > 1;
    if(!child) {
        char *args[]={"fpucheck.pico","child",0};
        if(api->win_spawn_args("fpucheck.pico",2,args,160,96)<0) {api->puts("FPU TEST SPAWN FAIL\n");return 1;}
    }
    double expected=child?2468.5:1357.25,actual=0;
    int ok=1;
    for(int i=0;i<160;i++) {
        __asm__ volatile("fldl %0" :: "m"(expected));
        api->sleep(10);
        __asm__ volatile("fstpl %0" : "=m"(actual));
        if(actual!=expected) {ok=0;break;}
    }
    if(child) {api->fs_write("fpu-result.txt",ok?"PASS":"FAIL",4);return ok?0:1;}
    char b[8]={0};for(int i=0;i<100;i++){ if(api->fs_read("fpu-result.txt",b,4)==4)break;api->sleep(20); }
    if(ok && b[0]=='P' && b[1]=='A') api->puts("FPU TWO-TASK TEST PASS\n");
    else api->puts("FPU TWO-TASK TEST FAIL\n");
    return 0;
}
