#include "pico.h"

/* ---- Timer rescue for machines where the legacy PIT -> PIC path is dead ----
 *
 * PicoOS takes its timer (IRQ0), keyboard (IRQ1) and mouse through the old
 * 8259 PIC, with the 8254 PIT as the clock. That is true of every BIOS PC and
 * most UEFI desktops. Modern UEFI-only laptops (seen on an Intel N250) can
 * differ in three ways, and every timed wait in the kernel then hangs:
 *
 *   - the local APIC's LINT0 is masked, so the PIC cannot reach the CPU;
 *   - the firmware put the HPET in "legacy replacement" mode: IRQ0 now comes
 *     from HPET timer 0 at whatever rate the firmware left it (or none);
 *   - the PIT itself does not count at all.
 *
 * What this file does, in order:
 *   apic_init():   find the HPET (ACPI table, else 0xFED00000). If it drives
 *                  IRQ0, program its timer 0 as a real 100 Hz periodic tick
 *                  and leave it driving IRQ0. If it does not and the PIT is
 *                  dead, switch legacy replacement on ourselves. Restore
 *                  virtual wire on the local APIC (LINT0 = ExtINT).
 *   apic_rescue(): if the tick is still not 100 Hz after sti: route IRQ0 and
 *                  the keyboard through the I/O APIC; then try a local APIC
 *                  timer calibrated against whatever reference clock works.
 *   timer_soft_arm() (timer.c) is the last resort: no interrupt at all, a
 *                  clock from the TSC, and idle loops that poll.
 *
 * The reference clock for all measuring is the HPET main counter, else the
 * ACPI PM timer, else the PIT's counter: any of them keeps counting no matter
 * what happens to interrupts. Nothing here can wait forever. */

#define MSR_APIC_BASE 0x1B
#define LAPIC_ID      0x20
#define LAPIC_EOI     0xB0
#define LAPIC_SVR     0xF0
#define LAPIC_LINT0   0x350
#define LAPIC_LVT_TMR 0x320
#define LAPIC_LVT_THM 0x330
#define LAPIC_LVT_PMC 0x340
#define LAPIC_LVT_ERR 0x370
#define LAPIC_TMR_INIT 0x380
#define LAPIC_TMR_CUR  0x390
#define LAPIC_TMR_DIV  0x3E0
#define IOAPIC_BASE   0xFEC00000u

static volatile u32 *lapic = (volatile u32 *)0xFEE00000u;
static int apic_on, x2apic;
static int eoi_needed;
static const char *route = "PIC";
static u32 tsc_khz_v;
static int has_tsc;

static void rdmsr32(u32 m, u32 *lo, u32 *hi)
{ __asm__ volatile("rdmsr" : "=a"(*lo), "=d"(*hi) : "c"(m)); }

static u64 rdtsc64(void)
{
    u32 lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}

/* There is no libgcc here, so no 64-bit division operator: shift and subtract. */
static u64 udiv64(u64 n, u32 d)
{
    u64 q = 0, r = 0;
    if (!d) return 0;
    for (int i = 63; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1);
        if (r >= d) { r -= d; q |= (u64)1 << i; }
    }
    return q;
}

u32 apic_tsc_khz(void) { return tsc_khz_v; }

static u32 lrd(u32 reg)
{
    if (x2apic) { u32 lo, hi; rdmsr32(0x800 + (reg >> 4), &lo, &hi); return lo; }
    return lapic[reg / 4];
}
static void lwr(u32 reg, u32 v)
{
    if (x2apic) { __asm__ volatile("wrmsr" :: "c"(0x800 + (reg >> 4)), "a"(v), "d"(0)); return; }
    lapic[reg / 4] = v;
}

void apic_eoi(void) { if (eoi_needed) lwr(LAPIC_EOI, 0); }
const char *apic_route(void) { return route; }

/* ---- reference clocks ---------------------------------------------------- */

static int pit_count(void)
{
    outb(0x43, 0x00);
    int lo = inb(0x40);
    int hi = inb(0x40);
    return (hi << 8) | lo;
}

static int pit_counting(void)
{
    int first = pit_count(), changed = 0;
    for (int i = 0; i < 400 && changed < 8; i++) {
        int c = pit_count();
        if (c != first) changed++;
    }
    return changed >= 8;
}

/* HPET */
static volatile u32 *hpet;
static int hpet_ok, hpet_legacy_on, hpet_drives_irq0;
static u32 hpet_period_fs, hpet_freq;

static u32 hpet_counter(void) { return hpet[0xF0 / 4]; }

static void hpet_probe(void)
{
    u32 base = 0xFED00000u;
    const u8 *t = (const u8 *)acpi_table("HPET");
    if (t) {
        u32 a = *(const u32 *)(t + 44);                 /* GAS address, low dword */
        if (a >= 0x1000 && a < 0xFFFF0000u) base = a;
    }
    hpet = (volatile u32 *)base;
    u32 id = hpet[0], period = hpet[1];
    if (id == 0 || id == 0xFFFFFFFFu || period < 1000000u || period > 100000000u) return;
    hpet_period_fs = period;
    hpet_freq = (u32)udiv64(1000000000000000ULL, period);        /* Hz */
    u32 cfg = hpet[0x10 / 4];
    hpet_legacy_on = (cfg >> 1) & 1;
    if (!(cfg & 1)) hpet[0x10 / 4] = cfg | 1;                    /* main counter on */
    /* the counter must really run */
    u32 c0 = hpet_counter();
    for (int i = 0; i < 20000; i++) { if (hpet_counter() != c0) { hpet_ok = 1; return; } io_wait(); }
}

/* Timer 0 as a periodic tick; in legacy replacement mode it is IRQ0. */
static int hpet_t0_periodic(u32 hz)
{
    if (!hpet_ok || !hz) return 0;
    u32 t0 = hpet[0x100 / 4];
    if (!(t0 & (1u << 4))) return 0;                              /* no periodic mode */
    u32 delta = hpet_freq / hz;
    if (delta < 100) return 0;

    u32 gen = hpet[0x10 / 4];
    hpet[0x10 / 4] = gen & ~1u;                                   /* stop the counter */
    hpet[0xF0 / 4] = 0; hpet[0xF4 / 4] = 0;
    t0 &= ~((1u << 1) | (1u << 5));                               /* edge, 32-bit not forced off */
    t0 |= (1u << 2) | (1u << 3) | (1u << 6) | (1u << 8);          /* INT_ENB, periodic, SETVAL, 32-bit */
    hpet[0x100 / 4] = t0;
    hpet[0x108 / 4] = delta;                                      /* accumulator */
    io_wait();
    hpet[0x108 / 4] = delta;                                      /* period */
    hpet[0x10 / 4] = gen | 1u;                                    /* counter on again */
    return 1;
}

/* ACPI PM timer: 3.579545 MHz, 24 or 32 bits */
static u32 pm_port, pm_mask;
static void pm_probe(void)
{
    const u8 *f = (const u8 *)acpi_table("FACP");
    if (!f) return;
    u32 port = *(const u32 *)(f + 76);
    u32 flags = *(const u32 *)(f + 112);
    if (port < 0x100 || port > 0xFFFF) return;
    pm_port = port;
    pm_mask = (flags & (1u << 8)) ? 0xFFFFFFFFu : 0x00FFFFFFu;
}
static u32 pm_read(void) { return inl((u16)pm_port) & pm_mask; }

enum { REF_NONE, REF_HPET, REF_PM, REF_PIT };
static int ref_kind;
static const char *ref_names[] = { "none", "HPET", "ACPI PM timer", "PIT" };
const char *apic_ref_name(void) { return ref_names[ref_kind]; }

static void ref_select(void)
{
    if (ref_kind) return;
    if (hpet_ok) { ref_kind = REF_HPET; return; }
    if (pm_port) {
        u32 a = pm_read();
        for (int i = 0; i < 4000; i++) { if (pm_read() != a) { ref_kind = REF_PM; return; } io_wait(); }
    }
    if (pit_counting()) { ref_kind = REF_PIT; return; }
    ref_kind = REF_NONE;
}

/* Wait ms milliseconds by the reference clock. Returns 0 if there is none or
 * it stopped. (PIT: ms must be a multiple of 10; mode 3 wraps twice a tick.) */
static int ref_wait(u32 ms)
{
    ref_select();
    if (ref_kind == REF_HPET) {
        u32 want = (hpet_freq / 1000) * ms, s = hpet_counter();
        for (u32 g = 0; g < 200000000u; g++)
            if ((u32)(hpet_counter() - s) >= want) return 1;
        return 0;
    }
    if (ref_kind == REF_PM) {
        u32 want = (3579545u / 1000) * ms, s = pm_read();
        for (u32 g = 0; g < 100000000u; g++)
            if (((pm_read() - s) & pm_mask) >= want) return 1;
        return 0;
    }
    if (ref_kind == REF_PIT) {
        int wraps = 0, need = (int)(ms / 10) * 2, prev = pit_count();
        for (int g = 0; g < 8000000; g++) {
            int now = pit_count();
            if (now > prev + 1000 && ++wraps >= need) return 1;
            prev = now;
        }
    }
    return 0;
}

/* ---- the local APIC, and the decisions made at start-up ---------------- */

void apic_init(void)
{
    u32 a, b, c, d;
    if (!cpu_has_cpuid()) return;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1));
    has_tsc = (d >> 4) & 1;

    /* Who provides IRQ0? */
    hpet_probe();
    pm_probe();
    int pit_alive = pit_counting();
#ifdef PICO_TEST_PITDEAD
    pit_alive = 0;                               /* test builds: pretend the PIT does not count */
#endif
    if (hpet_ok) {
        if (hpet_legacy_on) {
            if (hpet_t0_periodic(100)) {                /* keep legacy mode: HPET is IRQ0, now at 100 Hz */
                hpet_drives_irq0 = 1;
                serial_write("HPET: legacy replacement on, timer 0 set to 100 Hz\n");
            } else if (pit_alive) {
                hpet[0x10 / 4] &= ~2u;                  /* hand IRQ0 back to the PIT */
                serial_write("HPET: legacy replacement switched off\n");
            }
        } else if (!pit_alive) {
            if (hpet_t0_periodic(100)) {                /* the PIT is dead: take over IRQ0 ourselves */
                hpet[0x10 / 4] |= 2u;
                hpet_drives_irq0 = 1;
                serial_write("HPET: PIT not counting, HPET timer 0 now drives IRQ0\n");
            }
        }
    }
    if (hpet_drives_irq0) route = "HPET";

    if (!(d & (1u << 9))) return;                       /* no local APIC     */

    u32 lo, hi;
    rdmsr32(MSR_APIC_BASE, &lo, &hi);
    if (!(lo & (1u << 11))) return;                     /* APIC off: PIC wired straight to the CPU */
    x2apic = (lo >> 10) & 1;
    if (!x2apic) lapic = (volatile u32 *)(lo & 0xFFFFF000u);
    apic_on = 1;

    /* software-enable with a spurious vector that already has a handler
     * (0x2F = the slave PIC's spurious line), and keep every other local
     * source quiet: this kernel has no handlers for them */
    if (!(lrd(LAPIC_SVR) & 0x100)) lwr(LAPIC_SVR, 0x100 | 0x2F);
    lwr(LAPIC_LVT_TMR, lrd(LAPIC_LVT_TMR) | 0x10000);
    lwr(LAPIC_LVT_THM, lrd(LAPIC_LVT_THM) | 0x10000);
    lwr(LAPIC_LVT_PMC, lrd(LAPIC_LVT_PMC) | 0x10000);
    lwr(LAPIC_LVT_ERR, lrd(LAPIC_LVT_ERR) | 0x10000);

    /* virtual wire: LINT0 = ExtINT, unmasked, edge, active high */
    lwr(LAPIC_LINT0, 0x700);
}

/* ---- I/O APIC ---- */
static volatile u32 *ioapic = (volatile u32 *)IOAPIC_BASE;
static u32 io_rd(u32 r) { ioapic[0] = r; return ioapic[4]; }
static void io_wr(u32 r, u32 v) { ioapic[0] = r; ioapic[4] = v; }
static int ioapic_present(void) { u32 v = io_rd(1); return v != 0xFFFFFFFFu && v != 0; }

static void io_route(int gsi, int vector, int masked)
{
    u32 id = lrd(LAPIC_ID);
    if (!x2apic) id >>= 24;
    io_wr(0x11 + 2 * (u32)gsi, (id & 0xFF) << 24);
    io_wr(0x10 + 2 * (u32)gsi, (u32)vector | (masked ? 0x10000u : 0));
}

static int tick_arrives(void)
{
    u32 t0 = timer_irq_ticks();
    for (int i = 0; i < 600000 && timer_irq_ticks() - t0 < 3; i++) io_wait();
    return timer_irq_ticks() - t0 >= 3;
}

/* Real tick rate against the reference clock: interrupt ticks over 100 ms.
 * Also measures the TSC frequency. Needs interrupts on. 0 = no reference. */
int apic_tick_hz(void)
{
    u32 t0 = timer_irq_ticks();
    u64 c0 = has_tsc ? rdtsc64() : 0;
    if (!ref_wait(100)) return 0;
    u32 t1 = timer_irq_ticks();
    if (has_tsc) tsc_khz_v = (u32)(rdtsc64() - c0) / 100;
    return (int)((t1 - t0) * 10);
}

static int hz_ok(void)
{
    int hz = apic_tick_hz();
    char b[16];
    itoa(hz, b, 10);
    serial_write("APIC: measured "); serial_write(b); serial_write(" Hz\n");
    return hz >= 75 && hz <= 130;
}

/* ---- local APIC timer, calibrated against the reference clock ---- */
static int lapic_timer_start(void)
{
#ifdef PICO_TEST_NOLAPICTMR
    return 0;
#endif
    lwr(LAPIC_TMR_DIV, 0x3);                    /* divide by 16 */
    lwr(LAPIC_LVT_TMR, 0x10000 | 0x20);         /* masked, vector 0x20, one-shot */
    lwr(LAPIC_TMR_INIT, 0xFFFFFFFFu);
    if (!ref_wait(10)) return 0;                /* 10 ms of real time */
    u32 per_tick = 0xFFFFFFFFu - lrd(LAPIC_TMR_CUR);
    if (per_tick < 1000 || per_tick > 0x7FFFFFFF) return 0;
    lwr(LAPIC_LVT_TMR, 0x20 | (1u << 17));      /* periodic, vector 0x20, unmasked */
    lwr(LAPIC_TMR_INIT, per_tick);
    return 1;
}

/* Called with interrupts on when the tick is not 100 Hz. Returns 1 if it is now. */
int apic_rescue(void)
{
    serial_write(apic_on ? "APIC: rescue, apic on\n" : "APIC: rescue, apic OFF\n");
    if (!apic_on) return 0;
    eoi_needed = 1;                              /* APIC-delivered IRQs need a LAPIC EOI */

#ifndef PICO_TEST_NOIOAPIC
    if (ioapic_present()) {
        static const int gsis[2] = { 2, 0 };     /* ACPI usually moves IRQ0 to pin 2 */
        for (int i = 0; i < 2; i++) {
            io_route(gsis[i], 0x20, 0);
            serial_write("APIC: routed IRQ0, waiting\n");
            if (tick_arrives() && hz_ok()) {
                io_route(1, 0x21, 0);            /* keyboard */
                io_route(12, 0x2C, 0);           /* PS/2 mouse */
                route = gsis[i] == 2 ? "I/O APIC pin 2" : "I/O APIC pin 0";
                return 1;
            }
            io_route(gsis[i], 0x20, 1);          /* masked again */
        }
    }
#endif
    serial_write("APIC: trying LAPIC timer\n");
    if (lapic_timer_start() && tick_arrives() && hz_ok()) {
        if (ioapic_present()) {
            io_route(1, 0x21, 0);
            io_route(12, 0x2C, 0);
        }
        route = "local APIC timer";
        return 1;
    }
    eoi_needed = 0;
    return 0;
}

/* ---- last resort: a clock from the TSC ---- */
static u64 soft_tsc0;
static u32 soft_base_ms;

int apic_soft_arm(u32 base_ms)
{
    if (!has_tsc || !tsc_khz_v) return 0;
    soft_tsc0 = rdtsc64();
    soft_base_ms = base_ms;
    route = "no interrupt (polled)";
    return 1;
}

u32 apic_soft_ms(void)
{
    if (!tsc_khz_v) return soft_base_ms;
    return soft_base_ms + (u32)udiv64(rdtsc64() - soft_tsc0, tsc_khz_v);
}

/* ---- helpers for the other processor cores (kernel/smp.c) ---------------- */

int apic_enabled(void) { return apic_on; }
int apic_is_x2(void)   { return x2apic; }
u32 apic_self_id(void) { return x2apic ? lrd(LAPIC_ID) : (lrd(LAPIC_ID) >> 24); }

/* send an inter-processor interrupt: low = ICR low word (vector, delivery
 * mode, level, shorthand); dest = APIC id when no shorthand is used */
void apic_ipi(u32 dest, u32 low)
{
    if (x2apic) {
        __asm__ volatile("wrmsr" :: "c"(0x830), "a"(low), "d"(dest) : "memory");
        return;
    }
    for (int i = 0; i < 100000 && (lrd(0x300) & (1u << 12)); i++) __asm__ volatile("pause");
    lwr(0x310, dest << 24);
    lwr(0x300, low);
    for (int i = 0; i < 100000 && (lrd(0x300) & (1u << 12)); i++) __asm__ volatile("pause");
}

/* a helper core's own local APIC: on, spurious vector 0xFF, every local
 * interrupt source masked (it only ever receives the wake-up IPI) */
void apic_ap_init(void)
{
    lwr(LAPIC_SVR, 0x100 | 0xFF);
    lwr(LAPIC_LVT_TMR, 0x10000);
    lwr(LAPIC_LVT_THM, 0x10000);
    lwr(LAPIC_LVT_PMC, 0x10000);
    lwr(LAPIC_LVT_ERR, 0x10000);
    lwr(LAPIC_LINT0, 0x10000);
    lwr(0x360, 0x10000);                     /* LINT1 */
    lwr(0x80, 0);                            /* task priority: accept all */
}

void apic_eoi_local(void) { lwr(LAPIC_EOI, 0); }
