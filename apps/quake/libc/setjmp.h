/* dtoa includes this header but does not use non-local jumps. */
#ifndef _PICO_QJS_SETJMP_H
#define _PICO_QJS_SETJMP_H
typedef unsigned long jmp_buf[8];
int setjmp(jmp_buf env) __attribute__((returns_twice));
void longjmp(jmp_buf env, int value) __attribute__((noreturn));
#endif
