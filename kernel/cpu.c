#include "pico.h"

/* CPU identification is kept in one small driver rather than duplicated in
 * the shell and the desktop. It uses only the architected CPUID instruction,
 * so it is safe on the 386/early-486 machines PicoOS still supports. */

static int available;
static u32 max_basic, max_extended;
static u32 family_no, model_no, stepping_no, signature;
static char vendor_text[13];
static char brand_text[49];

static int cpuid_available(void)
{
    u32 before, after;
    __asm__ volatile(
        "pushfl\n"
        "popl %0\n"
        "movl %0, %1\n"
        "xorl $0x200000, %1\n"
        "pushl %1\n"
        "popfl\n"
        "pushfl\n"
        "popl %1\n"
        "popfl\n"
        : "=r"(before), "=r"(after));
    return ((before ^ after) & 0x200000u) != 0;
}

static void cpuid(u32 leaf, u32 *a, u32 *b, u32 *c, u32 *d)
{
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b),
                     "=c"(*c), "=d"(*d) : "a"(leaf));
}

static void put4(char *out, int at, u32 v)
{
    out[at + 0] = (char)(v & 0xFF);
    out[at + 1] = (char)((v >> 8) & 0xFF);
    out[at + 2] = (char)((v >> 16) & 0xFF);
    out[at + 3] = (char)((v >> 24) & 0xFF);
}

static void trim_brand(void)
{
    int first = 0, last = 48;
    while (first < 48 && (brand_text[first] == ' ' || brand_text[first] == 0)) first++;
    while (last > first && (brand_text[last - 1] == ' ' || brand_text[last - 1] == 0)) last--;
    if (first) {
        int i = 0;
        while (first < last) brand_text[i++] = brand_text[first++];
        brand_text[i] = 0;
    } else {
        brand_text[48] = 0;
    }
}

void cpu_init(void)
{
    u32 a, b, c, d;
    available = cpuid_available();
    vendor_text[0] = 0;
    brand_text[0] = 0;
    family_no = model_no = stepping_no = signature = 0;
    max_basic = max_extended = 0;

    if (!available) {
        strcpy(vendor_text, "unknown");
        strcpy(brand_text, "i386-compatible CPU");
        return;
    }

    cpuid(0, &a, &b, &c, &d);
    max_basic = a;
    put4(vendor_text, 0, b);
    put4(vendor_text, 4, d);
    put4(vendor_text, 8, c);
    vendor_text[12] = 0;

    if (max_basic >= 1) {
        cpuid(1, &a, &b, &c, &d);
        signature = a;
        stepping_no = a & 0xF;
        family_no = (a >> 8) & 0xF;
        model_no = (a >> 4) & 0xF;
        if (family_no == 0xF) family_no += (a >> 20) & 0xFF;
        if (family_no == 0x6 || family_no == 0xF)
            model_no += ((a >> 16) & 0xF) << 4;
    }

    cpuid(0x80000000u, &a, &b, &c, &d);
    max_extended = a;
    if (max_extended >= 0x80000004u) {
        cpuid(0x80000002u, &a, &b, &c, &d);
        put4(brand_text, 0, a);  put4(brand_text, 4, b);
        put4(brand_text, 8, c);  put4(brand_text, 12, d);
        cpuid(0x80000003u, &a, &b, &c, &d);
        put4(brand_text, 16, a); put4(brand_text, 20, b);
        put4(brand_text, 24, c); put4(brand_text, 28, d);
        cpuid(0x80000004u, &a, &b, &c, &d);
        put4(brand_text, 32, a); put4(brand_text, 36, b);
        put4(brand_text, 40, c); put4(brand_text, 44, d);
        brand_text[48] = 0;
        trim_brand();
    }
    if (!brand_text[0]) strcpy(brand_text, "compatible x86 processor");
}

int cpu_has_cpuid(void) { return available; }
const char *cpu_vendor(void) { return vendor_text; }
const char *cpu_name(void) { return brand_text; }
u32 cpu_family(void) { return family_no; }
u32 cpu_model(void) { return model_no; }
u32 cpu_stepping(void) { return stepping_no; }
u32 cpu_signature(void) { return signature; }

static void append(char *out, u32 max, u32 *at, const char *s)
{
    while (*s && *at + 1 < max) out[(*at)++] = *s++;
    if (*at < max) out[*at] = 0;
}

static void append_num(char *out, u32 max, u32 *at, u32 n)
{
    char t[12]; int k = 0;
    if (!n) t[k++] = '0';
    while (n && k < 11) { t[k++] = (char)('0' + n % 10); n /= 10; }
    while (k && *at + 1 < max) out[(*at)++] = t[--k];
    if (*at < max) out[*at] = 0;
}

void cpu_report(char *out, u32 max)
{
    u32 at = 0;
    if (!max) return;
    out[0] = 0;
    append(out, max, &at, "CPU: "); append(out, max, &at, brand_text);
    append(out, max, &at, "\nVendor: "); append(out, max, &at, vendor_text);
    append(out, max, &at, "\nFamily "); append_num(out, max, &at, family_no);
    append(out, max, &at, " Model "); append_num(out, max, &at, model_no);
    append(out, max, &at, " Stepping "); append_num(out, max, &at, stepping_no);
}

/* ======================================================================
 * The processor driver: features, cores, speed / turbo and temperature.
 *
 * What Windows splits over intelppm.sys, the chipset INF and the power
 * plan, written here from the Intel SDM (vol. 3: ch. 14 power and thermal
 * management, ch. 2 MSRs) and the AMD manuals for the CPUID leaves.
 *  - Intel with HWP (Skylake and newer): IA32_PM_ENABLE + IA32_HWP_REQUEST,
 *    the processor picks its own speed between the limits we give it, turbo
 *    included; the "energy performance preference" sets max / balanced / save.
 *  - Intel with Enhanced SpeedStep only (2nd-5th gen Core, Core 2): enable
 *    EIST, keep turbo enabled and ask for the top ratio in IA32_PERF_CTL on
 *    every core.
 *  - Temperature from the digital thermal sensor (IA32_THERM_STATUS and
 *    MSR_TEMPERATURE_TARGET), the real clock from APERF/MPERF.
 * Every MSR goes through cpu_msr_rd/wr, so a model without it just reports
 * "unknown" instead of crashing.
 * ====================================================================== */

static int intel, amd;
static u32 f1c, f1d, f6a, f6c, f7b;
static int hwp, epp_ok, epb_ok, eist, turbo_hw, turbo_off_bit, aperf_ok, dts, pkg_dts;
static u32 r_base, r_turbo, r_min, tjmax = 100, base_mhz, max_mhz, ucode;
static int cores_pkg, threads_pkg;
static volatile int pmode;            /* 0 max performance, 1 balanced, 2 power saving */
static const char *pm_how = "set by the firmware";

int cpu_gp_fixup(struct regs *r)
{
    extern char cpu_msr_rd_at[], cpu_msr_wr_at[];
    if (r->eip != (u32)cpu_msr_rd_at && r->eip != (u32)cpu_msr_wr_at) return 0;
    r->eip += 2;                      /* rdmsr / wrmsr are two bytes */
    r->ecx = ~r->ecx;                 /* tells the routine it faulted */
    r->eax = r->edx = 0;
    return 1;
}

static void cpuid2(u32 leaf, u32 sub, u32 *a, u32 *b, u32 *c, u32 *d)
{
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(sub));
}

static u32 div64(u64 n, u32 d)
{
    u64 q = 0, r = 0;
    if (!d) return 0;
    for (int i = 63; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1);
        if (r >= d) { r -= d; q |= (u64)1 << i; }
    }
    return (u32)q;
}

/* apply the speed setting on the core this runs on (every core calls it) */
static void power_local(void)
{
    u32 v[2];
    if (!intel) return;
    if (hwp) {
        cpu_msr_wr(0x770, 1, 0);                              /* IA32_PM_ENABLE */
        if (!cpu_msr_rd(0x771, v)) {                          /* IA32_HWP_CAPABILITIES */
            u32 hi = v[0] & 0xFF, gu = (v[0] >> 8) & 0xFF, lo = (v[0] >> 24) & 0xFF;
            u32 maxp = pmode == 2 ? (gu ? gu : hi) : hi;
            u32 epp = pmode == 0 ? 0x00 : pmode == 1 ? 0x80 : 0xC0;
            cpu_msr_wr(0x774, lo | (maxp << 8) | (epp << 24), 0);   /* IA32_HWP_REQUEST */
        }
    } else if (eist) {
        if (!cpu_msr_rd(0x1A0, v)) {                          /* IA32_MISC_ENABLE */
            v[0] |= 1u << 16;                                 /* Enhanced SpeedStep on */
            if (turbo_hw || turbo_off_bit) {
                if (pmode == 2) v[1] |= 1u << 6;              /* bit 38: turbo off */
                else            v[1] &= ~(1u << 6);
            }
            cpu_msr_wr(0x1A0, v[0], v[1]);
        }
        u32 r = pmode == 0 ? (r_turbo ? r_turbo : r_base) : pmode == 1 ? r_base : (r_min ? r_min : r_base);
        if (r) cpu_msr_wr(0x199, r << 8, 0);                  /* IA32_PERF_CTL */
    }
    if (epb_ok) cpu_msr_wr(0x1B0, pmode == 0 ? 0 : pmode == 1 ? 6 : 15, 0);   /* energy bias */
}

void cpu_ap_init(void)
{
    __asm__ volatile("clts; fninit");
    u32 x = task_xcr0();
    if (x) __asm__ volatile("xsetbv" :: "c"(0), "a"(x), "d"(0) : "memory");
    power_local();
}

/* remote cores pick a new setting up through a job run once on every core */
static void power_job(void *a, int core, int cores) { (void)a; (void)core; (void)cores; power_local(); }

int cpu_power(int mode)
{
    if (mode < 0 || mode > 2) return pmode;
    pmode = mode;
    smp_each(power_job, 0);
    return pmode;
}

void cpu_driver_init(void)
{
    u32 a, b, c, d, v[2];
    if (!available) return;
    intel = !strcmp(vendor_text, "GenuineIntel");
    amd = !strcmp(vendor_text, "AuthenticAMD");
    if (max_basic >= 1) cpuid2(1, 0, &a, &b, &f1c, &f1d);
    if (max_basic >= 6) cpuid2(6, 0, &f6a, &b, &f6c, &d);
    if (max_basic >= 7) cpuid2(7, 0, &a, &f7b, &c, &d);
    if (max_basic >= 0x16) {
        cpuid2(0x16, 0, &a, &b, &c, &d);
        base_mhz = a & 0xFFFF;
        max_mhz = b & 0xFFFF;
    }

    /* cores and threads per processor package */
    if (intel && max_basic >= 0xB) {
        u32 smt, all;
        cpuid2(0xB, 0, &a, &smt, &c, &d);
        cpuid2(0xB, 1, &a, &all, &c, &d);
        smt &= 0xFFFF; all &= 0xFFFF;
        if (all) { threads_pkg = (int)all; cores_pkg = smt ? (int)(all / smt) : (int)all; }
    } else if (amd && max_extended >= 0x80000008u) {
        cpuid2(0x80000008u, 0, &a, &b, &c, &d);
        threads_pkg = (int)(c & 0xFF) + 1;
        cores_pkg = threads_pkg;
        if (max_extended >= 0x8000001Eu) {
            cpuid2(0x8000001Eu, 0, &a, &b, &c, &d);
            u32 tpc = ((b >> 8) & 0xFF) + 1;
            if (tpc) cores_pkg = threads_pkg / (int)tpc;
        }
    }
    if (!threads_pkg) {
        cpuid2(1, 0, &a, &b, &c, &d);
        threads_pkg = (f1d & (1u << 28)) ? (int)((b >> 16) & 0xFF) : 1;
        if (threads_pkg < 1) threads_pkg = 1;
        cores_pkg = threads_pkg;
    }

    if (intel) {
        hwp = (f6a >> 7) & 1;
        epp_ok = (f6a >> 10) & 1;
        epb_ok = (f6c >> 3) & 1;
        eist = (f1c >> 7) & 1;
        turbo_hw = (f6a >> 1) & 1;
        dts = f6a & 1;
        pkg_dts = (f6a >> 6) & 1;
        if (!cpu_msr_rd(0x1A0, v)) turbo_off_bit = (v[1] >> 6) & 1;    /* turbo exists but is off */
        if (!cpu_msr_rd(0xCE, v)) {                                     /* MSR_PLATFORM_INFO */
            r_base = (v[0] >> 8) & 0xFF;
            r_min = (v[1] >> 8) & 0xFF;
        }
        if ((turbo_hw || turbo_off_bit) && !cpu_msr_rd(0x1AD, v))      /* MSR_TURBO_RATIO_LIMIT */
            r_turbo = v[0] & 0xFF;
        if (!r_base && !cpu_msr_rd(0x198, v)) r_base = (v[1] >> 8) & 0x1F;   /* Core 2 */
        if (!cpu_msr_rd(0x1A2, v) && ((v[0] >> 16) & 0xFF) >= 60) tjmax = (v[0] >> 16) & 0xFF;
        cpu_msr_wr(0x8B, 0, 0);
        cpuid2(1, 0, &a, &b, &c, &d);
        if (!cpu_msr_rd(0x8B, v)) ucode = v[1];
        if (!base_mhz && r_base) base_mhz = r_base * 100;
        if (!max_mhz && r_turbo) max_mhz = r_turbo * 100;
        pm_how = hwp ? "Intel HWP (Speed Shift)" : eist ? "Intel SpeedStep" : "set by the firmware";
    } else if (amd) {
        pm_how = "AMD: set by the firmware (CPPC)";
    }
    aperf_ok = f6c & 1;
    /* the TSC ticks at the base clock on every modern processor: trust it
     * over a ratio that does not match it (virtual machines, odd boards) */
    u32 tsc_mhz = apic_tsc_khz() / 1000;
    if (tsc_mhz > 200 && (!base_mhz || base_mhz * 2 < tsc_mhz || base_mhz > tsc_mhz * 2)) base_mhz = tsc_mhz;
    if (max_mhz && max_mhz < base_mhz) max_mhz = 0;
    cpu_power(0);
}

int drv_sensor_temp(void);
int drv_sensor_power(void);
static int cpu_temp_builtin(void);
int cpu_temp_c(void)
{
    int t = cpu_temp_builtin();
    return t >= 0 ? t : drv_sensor_temp();
}
static int cpu_temp_builtin(void)
{
    u32 v[2];
    if (!intel) return -1;
    if (pkg_dts && !cpu_msr_rd(0x1B1, v)) {
        int t = (int)tjmax - (int)((v[0] >> 16) & 0x7F);
        if (t > 0 && t < 130) return t;
    }
    if (dts && !cpu_msr_rd(0x19C, v) && (v[0] & (1u << 31))) {
        int t = (int)tjmax - (int)((v[0] >> 16) & 0x7F);
        if (t > 0 && t < 130) return t;
    }
    return -1;
}

int cpu_mhz_now(void)
{
    static u32 la[2], lm[2];
    static int primed;
    u32 a[2], m[2];
    if (aperf_ok && base_mhz && !cpu_msr_rd(0xE8, a) && !cpu_msr_rd(0xE7, m)) {
        u64 da = (((u64)a[1] << 32) | a[0]) - (((u64)la[1] << 32) | la[0]);
        u64 dm = (((u64)m[1] << 32) | m[0]) - (((u64)lm[1] << 32) | lm[0]);
        la[0] = a[0]; la[1] = a[1]; lm[0] = m[0]; lm[1] = m[1];
        int was = primed; primed = 1;
        while (dm >> 31) { dm >>= 1; da >>= 1; }
        if (was && dm) {
            u32 mhz = div64(da * base_mhz, (u32)dm);
            if (mhz > 100 && mhz < 10000) return (int)mhz;
        }
    }
    if (intel && !cpu_msr_rd(0x198, a)) {                      /* IA32_PERF_STATUS */
        u32 r = (a[0] >> 8) & 0xFF;
        if (r >= 5 && r < 80) return (int)r * 100;
    }
    return 0;
}

static void addc(char *o, int max, int *at, const char *s) { while (*s && *at + 1 < max) o[(*at)++] = *s++; o[*at] = 0; }
static void addn(char *o, int max, int *at, u32 n) { char t[12]; utoa(n, t, 10); addc(o, max, at, t); }
static void addghz(char *o, int max, int *at, u32 mhz)
{
    addn(o, max, at, mhz / 1000); addc(o, max, at, ".");
    addn(o, max, at, (mhz % 1000) / 100); addn(o, max, at, (mhz % 100) / 10);
    addc(o, max, at, " GHz");
}

int cpu_info_text(char *o, int max)
{
    int at = 0;
    if (!o || max < 2) return 0;
    o[0] = 0;
    addc(o, max, &at, brand_text);
    addc(o, max, &at, "\n");
    /* cores */
    int on = smp_count(), found = smp_found();
    if (cores_pkg && threads_pkg && threads_pkg != cores_pkg) {
        addn(o, max, &at, (u32)cores_pkg); addc(o, max, &at, " cores / ");
        addn(o, max, &at, (u32)threads_pkg); addc(o, max, &at, " threads - ");
    } else if (cores_pkg > 1) {
        addn(o, max, &at, (u32)cores_pkg); addc(o, max, &at, " cores - ");
    }
    addn(o, max, &at, (u32)on); addc(o, max, &at, " of ");
    addn(o, max, &at, (u32)(found > on ? found : on));
    addc(o, max, &at, " working");
    if (ucode) { char h[12]; addc(o, max, &at, " | ucode 0x"); utoa(ucode, h, 16); addc(o, max, &at, h); }
    addc(o, max, &at, "\n");
    /* clocks, live */
    int mhz = cpu_mhz_now(), t = cpu_temp_c();
    if (base_mhz) addghz(o, max, &at, base_mhz);
    if (max_mhz > base_mhz) { addc(o, max, &at, ", turbo "); addghz(o, max, &at, max_mhz); }
    addc(o, max, &at, base_mhz ? " | now " : "now ");
    if (mhz) addghz(o, max, &at, (u32)mhz); else addc(o, max, &at, "?");
    if (t >= 0) { addc(o, max, &at, ", "); addn(o, max, &at, (u32)t); addc(o, max, &at, " C"); }
    {
        int mw = drv_sensor_power();
        if (mw > 0) { addc(o, max, &at, ", "); addn(o, max, &at, (u32)mw / 1000); addc(o, max, &at, "."); addn(o, max, &at, (u32)(mw % 1000) / 100); addc(o, max, &at, " W"); }
    }
    addc(o, max, &at, "\n");
    addc(o, max, &at, pmode == 0 ? "Max performance - " : pmode == 1 ? "Balanced - " : "Power saving - ");
    addc(o, max, &at, pm_how);
    addc(o, max, &at, "\n");
    /* features */
    int k = at;
    if (f1d & (1u << 26)) addc(o, max, &at, " SSE2");
    if (f1c & (1u << 20)) addc(o, max, &at, " SSE4.2");
    else if (f1c & (1u << 19)) addc(o, max, &at, " SSE4.1");
    else if (f1c & 1) addc(o, max, &at, " SSE3");
    if (f1c & (1u << 28)) addc(o, max, &at, " AVX");
    if (f7b & (1u << 5))  addc(o, max, &at, " AVX2");
    if (f1c & (1u << 12)) addc(o, max, &at, " FMA");
    if (f1c & (1u << 25)) addc(o, max, &at, " AES");
    if (f7b & (1u << 16)) addc(o, max, &at, " AVX-512");
    addc(o, max, &at, task_fpu_mode() == 3 ? " - AVX on" : task_fpu_mode() == 2 ? " - SSE on" : "");
    if (at > k && o[k] == ' ') { for (int i = k; i < at; i++) o[i] = o[i + 1]; at--; }
    addc(o, max, &at, "\n");
    return at;
}
