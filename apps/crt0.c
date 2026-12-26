/* crt0.c -- the first thing in every .pico image.
 *
 * The linker script puts .text.start at the very beginning, so the entry
 * point is always exactly PICO_LOAD_ADDR and the kernel never has to look
 * up a symbol. All this does is stash the api pointer and call app_main.
 */
#include "picoapp.h"

picoapi_t *api = NULL;

__attribute__((section(".text.start"), used))
int _start(picoapi_t *a, int argc, char **argv)
{
    api = a;
    return app_main(argc, argv);
}

/* gcc emits calls to these for struct copies and array initialisers even
 * with -ffreestanding, so a freestanding program has to supply them. */
void *memset(void *d, int c, size_t n)
{
    u8 *p = (u8 *)d;
    u32 v = (u8)c; v |= v << 8; v |= v << 16;
    size_t words = n >> 2, rest = n & 3;
    __asm__ volatile("cld; rep stosl" : "+D"(p), "+c"(words) : "a"(v) : "memory");
    __asm__ volatile("rep stosb" : "+D"(p), "+c"(rest) : "a"(v) : "memory");
    return d;
}

void *memcpy(void *d, const void *s, size_t n)
{
    /* Round 6: rep movsl/stosl instead of a byte loop (4-8x faster on every
     * x86, and far faster into write-combined video memory).  An overlapping
     * copy to a higher address keeps the exact old byte-by-byte semantics. */
    u8 *a = (u8 *)d; const u8 *b = (const u8 *)s;
    if (a > b && a < b + n) { while (n--) *a++ = *b++; return d; }
    size_t words = n >> 2, rest = n & 3;
    __asm__ volatile("cld; rep movsl" : "+D"(a), "+S"(b), "+c"(words) : : "memory");
    __asm__ volatile("rep movsb" : "+D"(a), "+S"(b), "+c"(rest) : : "memory");
    return d;
}
