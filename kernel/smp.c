#include "pico.h"

/* Multi-core support: wake every other processor core (and Hyper-Thread)
 * and use them as helper cores.
 *
 * The PicoOS scheduler, drivers and file system stay on the bootstrap core,
 * exactly as before -- nothing in the kernel had to become multi-core safe.
 * The helper cores only run *jobs*: smp_run(fn, arg, parts) cuts work into
 * parts, every core (the caller included) grabs parts until none are left,
 * and the call returns when all parts are done.  A job function must only
 * compute (pixels, physics, decompression, a software renderer): it must not
 * call the kernel, because the kernel lives on the bootstrap core.
 *
 * Idle helper cores sleep in HLT and are woken by an IPI, so they use no
 * power while there is no work.  Their core speed / turbo setting is applied
 * by cpu_ap_init() (kernel/cpu.c).
 *
 * Written for PicoOS from the Intel SDM (vol. 3, ch. 8 and 10) and the ACPI
 * specification (MADT); no code from any other system. */

#define TRAMP     0x7000u
#define MAXCPU    64
#define AP_STACK  16384
#define WAKE_VEC  0xF0
#define SPUR_VEC  0xFF

extern u8 smp_tramp_start[], smp_tramp_end[];
extern u8 smp_t_kgdt[], smp_t_kidt[], smp_t_cr0[], smp_t_cr3[], smp_t_cr4[];
extern u8 smp_t_stack[], smp_t_index[], smp_t_entry[];
extern void smp_wake_stub(void);
extern void smp_spur_stub(void);

static int ncpu = 1, nfound = 1;
static u32 ids[MAXCPU];
static volatile u32 alive;
static const char *why = "not started";

static struct {
    void (*fn)(void *, int, int);
    void *arg;
    int parts;
    volatile u32 next;          /* (generation & 0xFF) << 24 | next part  */
    volatile u32 done;          /* parts finished                         */
    volatile u32 gen;           /* bumped for every new job               */
    volatile int each;          /* 1 = run fn once on every helper core   */
} job;
static volatile u32 busy;
static volatile u32 jobs_run, parts_helped;

static inline u32 xchg32(volatile u32 *p, u32 v)
{ __asm__ volatile("xchgl %0, %1" : "+r"(v), "+m"(*p) :: "memory"); return v; }
static inline int cas32(volatile u32 *p, u32 old, u32 nw)
{
    u32 prev;
    __asm__ volatile("lock cmpxchgl %2, %1" : "=a"(prev), "+m"(*p) : "r"(nw), "0"(old) : "memory");
    return prev == old;
}
static inline void inc32(volatile u32 *p) { __asm__ volatile("lock incl %0" : "+m"(*p) :: "memory"); }
static inline void barrier(void) { __asm__ volatile("" ::: "memory"); }

static u64 tsc(void) { u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }

/* microseconds: the measured TSC when we have it, else port-0x80 writes */
static void udelay(u32 us)
{
    u32 khz = apic_tsc_khz();
    if (khz) {
        u64 end = tsc() + (u64)us * (khz / 1000 ? khz / 1000 : 1);
        while (tsc() < end) __asm__ volatile("pause");
    } else {
        while (us--) io_wait();
    }
}

/* take parts of job generation g until there are none left */
static int work(u32 g)
{
    void (*fn)(void *, int, int) = job.fn;
    void *arg = job.arg;
    int parts = job.parts, n = 0;
    for (;;) {
        u32 v = job.next;
        if ((v >> 24) != (g & 0xFF)) break;          /* an older job: stop */
        u32 i = v & 0xFFFFFFu;
        if ((int)i >= parts) break;
        if (!cas32(&job.next, v, v + 1)) continue;
        fn(arg, (int)i, parts);
        inc32(&job.done);
        n++;
    }
    return n;
}

/* every helper core ends up here, on its own stack, interrupts off */
void smp_ap_entry(int index)
{
    cpu_ap_init();              /* FPU/SSE/AVX state, speed + turbo     */
    apic_ap_init();             /* own local APIC: only the wake IPI    */
    u32 seen = job.gen;
    alive = 1;
    for (;;) {
        __asm__ volatile("cli");
        if (job.gen == seen) {
            /* STI's one-instruction shadow makes "sti; hlt" atomic: a wake
             * IPI that arrives after the check still ends the HLT */
            __asm__ volatile("sti; hlt; cli" ::: "memory");
            continue;
        }
        seen = job.gen;
        if (job.each) {
            job.fn(job.arg, index, ncpu);
            inc32(&job.done);
            continue;
        }
        int n = work(seen);
        if (n) { __asm__ volatile("lock addl %1, %0" : "+m"(parts_helped) : "r"((u32)n) : "memory"); }
    }
}

int smp_run(void (*fn)(void *, int, int), void *arg, int parts)
{
    if (!fn || parts <= 0) return 0;
    if (parts > 0xFFFFFF) parts = 0xFFFFFF;
    if (ncpu < 2 || parts == 1 || xchg32(&busy, 1)) {
        for (int i = 0; i < parts; i++) fn(arg, i, parts);   /* one core */
        return 1;
    }
    u32 g = job.gen + 1;
    job.each = 0;
    job.fn = fn;
    job.arg = arg;
    job.parts = parts;
    job.done = 0;
    barrier();
    job.next = (g & 0xFF) << 24;
    barrier();
    job.gen = g;
    barrier();
    apic_ipi(0, WAKE_VEC | (1u << 14) | (3u << 18));   /* fixed, all but me */
    work(g);
    while (job.done != (u32)parts) __asm__ volatile("pause");
    inc32(&jobs_run);
    xchg32(&busy, 0);
    return ncpu;
}

/* run fn(arg, core, cores) once on every core, this one included (core 0):
 * per-core settings such as the speed / turbo request */
int smp_each(void (*fn)(void *, int, int), void *arg)
{
    if (!fn) return 0;
    if (ncpu > 1) {
        while (xchg32(&busy, 1)) __asm__ volatile("pause");
        u32 g = job.gen + 1;
        job.fn = fn;
        job.arg = arg;
        job.parts = 0;
        job.done = 0;
        job.each = 1;
        barrier();
        job.next = (g & 0xFF) << 24;
        barrier();
        job.gen = g;
        barrier();
        apic_ipi(0, WAKE_VEC | (1u << 14) | (3u << 18));
        u64 end = tsc() + (u64)(apic_tsc_khz() ? apic_tsc_khz() : 3000000u) * 1000u;
        while (job.done != (u32)(ncpu - 1) && tsc() < end) __asm__ volatile("pause");
        xchg32(&busy, 0);
    }
    fn(arg, 0, ncpu);
    return ncpu;
}

int smp_count(void) { return ncpu; }
int smp_found(void) { return nfound; }
const char *smp_why(void) { return why; }
u32 smp_parts_helped(void) { return parts_helped; }

static void put32(u8 *sym, u32 v)
{
    *(volatile u32 *)(TRAMP + (u32)(sym - smp_tramp_start)) = v;
}

void smp_init(void)
{
    u32 cr0, cr3 = 0, cr4 = 0;
    if (!cpu_has_cpuid()) { why = "no CPUID"; return; }
    if (!apic_enabled()) { why = "no local APIC"; return; }
    const u8 *m = (const u8 *)acpi_table("APIC");
    if (!m) { why = "no ACPI processor table (MADT)"; return; }

    u32 len = *(const u32 *)(m + 4), me = apic_self_id();
    ids[0] = me;
    nfound = 1;
    for (u32 o = 44; o + 2 <= len && m[o + 1] >= 2; o += m[o + 1]) {
        u32 id, fl;
        if (m[o] == 0)      { id = m[o + 3]; fl = *(const u32 *)(m + o + 4); }
        else if (m[o] == 9) { id = *(const u32 *)(m + o + 4); fl = *(const u32 *)(m + o + 8); }
        else continue;
        if (!(fl & 1) || id == me || id == 0xFFu || id == 0xFFFFFFFFu) continue;
        if (!apic_is_x2() && id > 254) continue;
        int dup = 0;
        for (int i = 0; i < nfound; i++) if (ids[i] == id) dup = 1;
        if (!dup && nfound < MAXCPU) ids[nfound++] = id;
    }
    if (nfound < 2) { why = "one core in the processor table"; return; }

    u32 tlen = (u32)(smp_tramp_end - smp_tramp_start);
    if (boot_info_ptr && boot_info_ptr < TRAMP + 0x1000 && boot_info_ptr + 256 > TRAMP) {
        why = "start-up page in use"; return;
    }
    memcpy((void *)TRAMP, smp_tramp_start, tlen);

    __asm__ volatile("sgdt (%0)" :: "r"(TRAMP + (u32)(smp_t_kgdt - smp_tramp_start)) : "memory");
    __asm__ volatile("sidt (%0)" :: "r"(TRAMP + (u32)(smp_t_kidt - smp_tramp_start)) : "memory");
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    if (cr0 & 0x80000000u) __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    put32(smp_t_cr0, cr0 & ~(1u << 3));                /* TS off */
    put32(smp_t_cr3, cr3);
    put32(smp_t_cr4, cr4);
    put32(smp_t_entry, (u32)smp_ap_entry);
    idt_gate(WAKE_VEC, (u32)smp_wake_stub);
    idt_gate(SPUR_VEC, (u32)smp_spur_stub);

    for (int i = 1; i < nfound; i++) {
        u8 *stk = kmalloc(AP_STACK);
        if (!stk) { why = "out of memory"; break; }
        put32(smp_t_stack, ((u32)stk + AP_STACK) & ~15u);
        put32(smp_t_index, (u32)ncpu);
        alive = 0;
        barrier();
        apic_ipi(ids[i], 0x4500);                      /* INIT */
        udelay(10000);
        apic_ipi(ids[i], 0x4600 | (TRAMP >> 12));      /* STARTUP */
        udelay(300);
        if (!alive) apic_ipi(ids[i], 0x4600 | (TRAMP >> 12));
        for (int t = 0; t < 2000 && !alive; t++) udelay(100);
        if (!alive) {
            /* never reuse that stack: a late core could still arrive */
            why = "a core did not answer";
            break;
        }
        ncpu++;
    }
    if (ncpu == nfound) why = "all cores working";

    char b[96], n[12];
    strcpy(b, "SMP: ");
    utoa((u32)ncpu, n, 10); strcpy(b + strlen(b), n);
    strcpy(b + strlen(b), " of ");
    utoa((u32)nfound, n, 10); strcpy(b + strlen(b), n);
    strcpy(b + strlen(b), " cores working (");
    strcpy(b + strlen(b), why);
    strcpy(b + strlen(b), ")\n");
    serial_write(b);
}
