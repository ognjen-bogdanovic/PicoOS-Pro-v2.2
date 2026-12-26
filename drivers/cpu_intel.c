/* cpu_intel.c -- Intel processor power meter, written for PicoOS from the
 * Intel SDM vol. 3, "Running Average Power Limit" (RAPL).
 *
 * The built-in CPU driver already does cores, clocks, turbo and the
 * temperature.  This adds what a laptop user wants next: how many watts the
 * processor package is drawing right now (Sandy Bridge, 2011, and newer).
 * Shown in `cpu` and This PC as "... | 41 C, 12.3 W".
 */
#include "drv.h"

#define MSR_RAPL_UNIT   0x606
#define MSR_PKG_ENERGY  0x611
#define MSR_PP0_ENERGY  0x639

static u32 shift, last_e, last_ms, last_mw;
static unsigned msr_e = MSR_PKG_ENERGY;

static int power_mw(void)
{
    unsigned v[2];
    u32 now = K->ms();
    if (now - last_ms < 250) return (int)last_mw;          /* average over >= 1/4 s */
    if (K->msr_rd(msr_e, v)) return -1;
    u32 de = v[0] - last_e, dt = now - last_ms;
    last_e = v[0]; last_ms = now;
    /* energy unit is 1/2^shift J: mW = de * 1000 / 2^shift / (dt / 1000) */
    u32 uj = shift >= 10 ? (de >> (shift - 10)) * 1000 / 1024 : de * 1000;   /* micro-joules */
    last_mw = dt ? uj / dt : 0;
    return (int)last_mw;
}

int drv_main(char *st, int max)
{
    unsigned r[4], v[2];
    K->cpuid(0, 0, r);
    if (r[1] != 0x756e6547 || r[3] != 0x49656e69) { d_cat(st, max, "not an Intel processor"); return 0; }
    if (K->msr_rd(MSR_RAPL_UNIT, v)) { d_cat(st, max, "this Intel processor has no power meter (RAPL)"); return 0; }
    shift = (v[0] >> 8) & 0x1F;
    if (K->msr_rd(MSR_PKG_ENERGY, v)) {
        if (K->msr_rd(MSR_PP0_ENERGY, v)) { d_cat(st, max, "no package energy counter"); return 0; }
        msr_e = MSR_PP0_ENERGY;
    }
    last_e = v[0]; last_ms = K->ms();
    K->delay(300);
    int mw = power_mw();
    K->cpu_sensor("Intel RAPL", 0, power_mw);
    d_cat(st, max, msr_e == MSR_PKG_ENERGY ? "package power " : "core power ");
    d_num(st, max, (u32)mw / 1000); d_cat(st, max, "."); d_num(st, max, (u32)mw % 1000 / 100); d_cat(st, max, " W");
    return 1;
}
