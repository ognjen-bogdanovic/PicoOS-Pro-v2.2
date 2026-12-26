/* drv_crt.c -- the first bytes of every PicoOS driver image. */
#include "drv.h"

const kdrv_api_t *K;

__attribute__((section(".text.start"), used))
int _start(const kdrv_api_t *k, char *status, int max)
{
    if (!k || k->abi != KDRV_ABI || k->size < sizeof(kdrv_api_t)) return -1;
    K = k;
    if (status && max > 0) status[0] = 0;
    return drv_main(status, max);
}

void *memset(void *d, int c, size_t n)
{
    u8 *p = (u8 *)d;
    unsigned v = (u8)c; v |= v << 8; v |= v << 16;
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
