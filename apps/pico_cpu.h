/* pico_cpu.h -- which SIMD code paths this CPU and kernel allow. */
#ifndef PICO_CPU_H
#define PICO_CPU_H
/* PicoOS SIMD level: 0 none, 1 SSE2, 2 SSE2+SSE3+SSSE3+SSE4.1+SSE4.2+POPCNT.
 * PicoOS apps run in ring 0, so CR4.OSFXSR (bit 9) can be checked directly:
 * SSE code is used only when the kernel saves the SSE registers on a task
 * switch (it sets OSFXSR exactly when it does). */
static inline int pico_simd_level(void)
{
    static int level = -1;
    if (level >= 0) return level;
    level = 0;
    unsigned fl0, fl1;
    __asm__ volatile("pushfl; popl %0; movl %0, %1; xorl $0x200000, %1; pushl %1; popfl; pushfl; popl %1; pushl %0; popfl"
                     : "=&r"(fl0), "=&r"(fl1));
    if (!((fl0 ^ fl1) & 0x200000)) return level;          /* no CPUID */
    unsigned a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0));
    if (a < 1) return level;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    unsigned cs, cr4;
    __asm__ volatile("mov %%cs, %0" : "=r"(cs));
    if (!(cs & 3)) {                                       /* ring 0 (PicoOS apps) */
        __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
        if (!(cr4 & (1u << 9))) return level;              /* OS has not enabled SSE */
    }
    if (!(d & (1u << 26)) || !(d & (1u << 25))) return level;   /* SSE2, SSE */
    level = 1;
    if ((c & 1) && (c & (1u << 9)) && (c & (1u << 19)) && (c & (1u << 20)) && (c & (1u << 23)))
        level = 2;                                         /* SSE3 SSSE3 SSE4.1 SSE4.2 POPCNT */
    return level;
}

#endif
