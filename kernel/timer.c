#include "pico.h"

void (*boot_wait_hook)(void);          /* set by the boot animation while it is on screen */
static volatile u32 ticks = 0;
static u32 hz_rate = 100;
int timer_irq_dead;                    /* no tick interrupt at all: clock comes from the TSC */
static int soft_clock;

u32 prof_on, prof_kbd, prof_i2c, prof_usb, prof_task, prof_total;   /* prof_task unused */
int kbd_poll_off;
static inline u32 tsc32(void) { u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return lo; }

static void timer_isr(regs_t *r)
{
    (void)r;
    ticks++;
    dbg_blink(ticks);
    if (!prof_on) {
        if (!kbd_poll_off) kbd_hw_poll();
        i2chid_tick(); usb_tick(); task_tick();
        return;
    }
    u32 t0 = tsc32(), t1, t2, t3;
    if (!kbd_poll_off) kbd_hw_poll();
    t1 = tsc32(); i2chid_tick();
    t2 = tsc32(); usb_tick();
    t3 = tsc32();
    prof_kbd += t1 - t0; prof_i2c += t2 - t1; prof_usb += t3 - t2;
    prof_total += t3 - t0;
    task_tick();             /* not timed: it may switch tasks and not come back for a while */
}

void timer_init(u32 hz)
{
    hz_rate = hz;
    u32 div = 1193180 / hz;
    outb(0x43, 0x36);                       /* channel 0, lo/hi, mode 3 */
    outb(0x40, (u8)(div & 0xFF));
    outb(0x40, (u8)((div >> 8) & 0xFF));
    irq_install(0, timer_isr);
}

u32 timer_irq_ticks(void) { return ticks; }
u32 timer_ms(void)    { return soft_clock ? apic_soft_ms() : (ticks * 1000) / hz_rate; }
u32 timer_ticks(void) { return soft_clock ? (apic_soft_ms() * hz_rate) / 1000 : ticks; }

/* No timer interrupt reaches the CPU on this machine. Keep time from the TSC
 * and let the idle loops poll the devices that the tick used to poll. */
int timer_soft_arm(void)
{
    if (!apic_soft_arm((ticks * 1000) / hz_rate)) return 0;
    soft_clock = 1;
    timer_irq_dead = 1;
    return 1;
}

void idle_poll(void)
{
    kbd_hw_poll(); i2chid_tick(); usb_tick();
    for (int i = 0; i < 2000; i++) io_wait();       /* ~1 ms: do not spin the bus flat out */
}

/* Sleeping is not halting any more: we hand the CPU to whoever else wants
 * it, and only really halt when nobody does. */
void sleep_ms(u32 ms)
{
    u32 target = timer_ticks() + (ms * hz_rate) / 1000 + 1;
    while ((i32)(timer_ticks() - target) < 0) { if (boot_wait_hook) boot_wait_hook(); task_wait(); }
}
