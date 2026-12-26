#include "pico.h"
#include "net.h"
#include "usb.h"
#include "pstore.h"
#include "block.h"

bootinfo_t *bootinfo(void)
{
    if (!boot_info_ptr) return NULL;
    bootinfo_t *bi = (bootinfo_t *)boot_info_ptr;
    return bi->magic == BOOTINFO_MAGIC ? bi : NULL;
}

void reboot(void)
{
    /* Flush, but never hang here: a stuck USB transfer used to freeze the
     * whole machine before it ever got to the reset. */
    block_sync_all_timeout(1500);
    cli();

    /* 1. ACPI reset register: works on UEFI laptops without an 8042 */
    acpi_reset();

    /* 2. Reset control register 0xCF9 (Intel chipsets) */
    outb(0xCF9, 0x02);
    for (volatile int i = 0; i < 100000; i++) ;
    outb(0xCF9, 0x06);
    for (volatile int i = 0; i < 2000000; i++) ;

    /* 3. 8042 keyboard controller. The wait is BOUNDED: with no 8042 the
     * status port reads 0xFF and the old loop spun forever (the freeze). */
    for (int i = 0; i < 100000; i++) {
        u8 tmp = inb(0x64);
        if (tmp == 0xFF) break;
        if (tmp & 1) (void)inb(0x60);
        if (!(tmp & 2)) break;
    }
    outb(0x64, 0xFE);
    for (volatile int i = 0; i < 2000000; i++) ;

    /* 4. triple fault */
    __asm__ volatile("lidt %0; int $3" :: "m"(*(char *)0));
    for (;;) hlt();
}

void shutdown(void)
{
    block_sync_all_timeout(1500);
    /* The real thing first. On a machine built after about 1999 this is the
     * only one of the four that does anything, and it is the only one that
     * actually cuts the power rather than parking the processor. */
    acpi_poweroff();

    /* Then the ports the emulators watch. QEMU, Bochs and VirtualBox each
     * picked a different one, and none of them exist on real hardware. */
    outw(0x604,  0x2000);
    outw(0xB004, 0x2000);
    outw(0x4004, 0x3400);

    /* Nothing worked: say so rather than leaving a dead-looking screen, and
     * park the processor cold so the fans at least wind down. */
    con_setcolor(YELLOW, BLACK);
    puts("\n  This machine will not power off under software control.\n");
    con_setcolor(LGREY, BLACK);
    puts("  It is safe to switch it off now.\n");
    cli();
    for (;;) hlt();
}

void panic(const char *msg)
{
    bootanim_abort();
    con_setcolor(WHITE, RED);
    kprintf("\n*** KERNEL PANIC: %s ***\n", msg);
    cli();
    for (;;) hlt();
}

/* ---- boot output ------------------------------------------------------
 * At power-on the stages are shown by the boot animation (bootanim.c), not as
 * scrolling text.  Until the heap exists and the animation has been started
 * (boot_decide) lines are only recorded; they always go to the serial port in
 * the familiar "[ok] what detail" form.  If no animation is possible the
 * recorded lines are replayed to the screen and the old text boot continues. */
enum { BM_HIDDEN = 0, BM_ANIM, BM_TEXT };
static int  boot_mode = BM_HIDDEN;
#define REC_MAX 24
static char rec_what[REC_MAX][24], rec_detail[REC_MAX][96];
static int  rec_n;

static const char banner_text[] =
    "\n"
    "   ___  _         ___  ___ \n"
    "  | _ \\(_) __ ___ / _ \\/ __|\n"
    "  |  _/| |/ _/ _ \\ (_) \\__ \\\n"
    "  |_|  |_|\\__\\___/\\___/|___/   v2.2\n\n";

static void copy_to(char *d, const char *s, size_t max)
{
    size_t i = 0;
    while (s[i] && i + 1 < max) { d[i] = s[i]; i++; }
    d[i] = 0;
}

static void log_serial(const char *what, const char *detail)
{
    char b[176];
    strcpy(b, "  [ok] ");
    copy_to(b + 7, what, 24);
    size_t l = strlen(b);
    while (l < 7 + 22) b[l++] = ' ';
    b[l] = 0;
    copy_to(b + l, detail, sizeof b - l - 2);
    l = strlen(b);
    b[l] = '\n'; b[l + 1] = 0;
    if (!serial_is_muted()) serial_write(b);
}

static void boot_line_text(const char *what, const char *detail, int con_only)
{
    void (*out)(const char *) = con_only ? con_puts : puts;
    con_setcolor(LGREY, BLACK);
    out("  [");
    con_setcolor(LGREEN, BLACK);
    out("ok");
    con_setcolor(LGREY, BLACK);
    out("] ");
    out(what);
    for (size_t i = strlen(what); i < 22; i++) out(" ");
    con_setcolor(DGREY, BLACK);
    out(detail);
    {   /* bring-up aid: when the line appeared, by the tick and by the RTC */
        static int rtc0 = -1;
        int h, m, sec; rtc_time(&h, &m, &sec);
        int now = h * 3600 + m * 60 + sec;
        if (rtc0 < 0) rtc0 = now;
        char a[16], b[16];
        itoa((int)timer_ms(), a, 10); itoa(now - rtc0, b, 10);
        out("   ["); out(a); out(" ms, rtc +"); out(b); out(" s]");
    }
    out("\n");
    con_setcolor(LGREY, BLACK);
}

static void boot_line(const char *what, const char *detail)
{
    if (boot_mode == BM_TEXT) { boot_line_text(what, detail, 0); return; }
    log_serial(what, detail);
    if (boot_mode == BM_ANIM) { bootanim_step(what); return; }
    if (rec_n < REC_MAX) {
        copy_to(rec_what[rec_n], what, sizeof rec_what[0]);
        copy_to(rec_detail[rec_n], detail, sizeof rec_detail[0]);
        rec_n++;
    }
}

/* Called once the heap exists: start the animation, or fall back to text. */
static void boot_decide(void)
{
    bootinfo_t *bi_ = bootinfo();
    /* Clean release: always try the one-bar animation. (The UEFI loader sets
     * bit 0 by default, so that bit no longer means anything here.) If the
     * animation cannot start, the text boot below is the fallback. */
    int want_text = 0; (void)bi_;
    if (!want_text && bootanim_start()) {
        boot_mode = BM_ANIM;
        for (int i = 0; i < rec_n; i++) bootanim_step(rec_what[i]);
        return;
    }
    boot_mode = BM_TEXT;
    con_setcolor(LGREEN, BLACK);
    con_puts(banner_text);
    con_setcolor(LGREY, BLACK);
    for (int i = 0; i < rec_n; i++) boot_line_text(rec_what[i], rec_detail[i], 1);
}


/* How fast can the CPU write to the framebuffer? (a UC mapping is ~100x slower
 * than write-combining and makes every redraw crawl). Needs the TSC frequency
 * from apic_tick_hz(). Overwrites the bottom rows, which are empty this early. */
extern u32 fb_write_mbs;            /* gpu.c */
static void fb_speed_report(void)
{
    bootinfo_t *bi = bootinfo();
    u32 khz = apic_tsc_khz();
    if (!bi || !bi->fb_base || bi->fb_bpp != 32 || !khz || bi->fb_height < 200) return;
    u32 rows = 32, words = bi->fb_width * rows;
    u32 lo, hi, lo2, hi2;
    volatile u32 *p = (volatile u32 *)(bi->fb_base + (bi->fb_height - rows) * bi->fb_pitch);
    u32 stride = bi->fb_pitch / 4;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    for (u32 y = 0; y < rows; y++)
        for (u32 x = 0; x < bi->fb_width; x++) p[y * stride + x] = 0;
    __asm__ volatile("rdtsc" : "=a"(lo2), "=d"(hi2));
    u32 cyc = lo2 - lo;                      /* 32-bit is enough for this short a run */
    u32 mhz = khz / 1000;
    u32 us = mhz ? cyc / mhz : 1;
    if (!us) us = 1;
    u32 mbs = words * 4 / us;                /* bytes per microsecond = MB/s */
    fb_write_mbs = mbs;
    (void)hi; (void)hi2;
    char msg[64], n[16];
    msg[0] = 0;
    strncat(msg, "framebuffer write ", sizeof msg);
    itoa((int)mbs, n, 10); strncat(msg, n, sizeof msg); strncat(msg, " MB/s", sizeof msg);
    boot_line("graphics", msg);
}

/* ---- where does the time go? (bring-up report) ----
 * Prints how fast the CPU runs a plain loop out of kernel text, how fast it
 * writes kernel memory vs. heap memory (a mapping that is uncached shows up
 * here as ~100x slower), and what share of the CPU the timer interrupt spends
 * on its polling jobs. Read it on screen; it takes about a second. */
static inline u32 tsc_lo(void) { u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return lo; }

static void put_num(char *dst, const char *label, u32 v, const char *unit)
{
    char n[16];
    strncat(dst, label, 96); itoa((int)v, n, 10); strncat(dst, n, 96); strncat(dst, unit, 96);
}
static void put_pm(char *dst, const char *label, u32 permille)
{
    char a[16], b[16];
    itoa((int)(permille / 10), a, 10); itoa((int)(permille % 10), b, 10);
    strncat(dst, label, 96); strncat(dst, a, 96); strncat(dst, ".", 96); strncat(dst, b, 96); strncat(dst, "%", 96);
}

static __attribute__((unused)) void perf_report(void)
{
    u32 khz = apic_tsc_khz(), mhz = khz / 1000;
    if (!mhz) { boot_line("perf", "no TSC reference, skipped"); return; }
    char msg[100];

    /* 1. plain loop out of kernel text */
    volatile u32 x = 0;
    u32 a = tsc_lo();
    for (u32 i = 0; i < 200000; i++) x += i;
    u32 cyc = tsc_lo() - a;
    msg[0] = 0; put_num(msg, "cpu: ", cyc / 200000, " cycles per loop pass (1-4 is normal), ");
    put_num(msg, "", mhz, " MHz TSC");
    boot_line("perf", msg);

    /* 2. memory write speed: kernel image vs heap */
    static volatile u32 kb[16384];
    u32 *hb = (u32 *)kmalloc(65536);
    u32 kmb = 0, hmb = 0;
    a = tsc_lo();
    for (int pass = 0; pass < 8; pass++) for (u32 i = 0; i < 16384; i++) kb[i] = i;
    cyc = tsc_lo() - a;
    kmb = (65536u * 8) / (cyc / mhz ? cyc / mhz : 1);
    if (hb) {
        volatile u32 *hv = hb;
        a = tsc_lo();
        for (int pass = 0; pass < 8; pass++) for (u32 i = 0; i < 16384; i++) hv[i] = i;
        cyc = tsc_lo() - a;
        hmb = (65536u * 8) / (cyc / mhz ? cyc / mhz : 1);
    }
    msg[0] = 0; put_num(msg, "memory write: kernel ", kmb, " MB/s, heap ");
    put_num(msg, "", hmb, " MB/s (both should be thousands)");
    boot_line("perf", msg);

    /* 3. what the timer interrupt itself costs, over half a second */
    prof_on = 1; prof_kbd = prof_i2c = prof_usb = prof_total = 0;
    u32 n0 = timer_irq_ticks();
    a = tsc_lo();
    sleep_ms(500);
    u32 dt = tsc_lo() - a;
    prof_on = 0;
    u32 per_mille = dt / 1000 ? dt / 1000 : 1;
    msg[0] = 0;
    put_num(msg, "tick: ", (timer_irq_ticks() - n0) * 2, " per s, interrupt work ");
    put_pm(msg, "", prof_total / per_mille);
    put_pm(msg, " (keyboard ", prof_kbd / per_mille);
    put_pm(msg, ", touchpad ", prof_i2c / per_mille);
    put_pm(msg, ", usb ", prof_usb / per_mille);
    strncat(msg, ")", 100);
    boot_line("perf", msg);
}

void kmain(void)
{
    dbg_mark(0);
    serial_init(); dbg_mark(1);
    con_init(); dbg_mark(2);


    bootinfo_t *bi = bootinfo();
    int uefi = (bi && bi->firmware == FW_UEFI);

    if (!serial_is_muted()) serial_write(banner_text);   /* the screen shows the animation */

    {
        char b[64], t[16];
        strcpy(b, uefi ? "UEFI, " : "BIOS, ");
        strcpy(b + 6, con_driver());
        size_t l = strlen(b);
        strcpy(b + l, " ");
        itoa(con_width(), t, 10);  strcpy(b + l + 1, t);
        l = strlen(b); strcpy(b + l, "x");
        itoa(con_height(), t, 10); strcpy(b + l + 1, t);
        boot_line("firmware", b);
    }

    idt_init(); dbg_mark(3);    boot_line("interrupts",  "GDT + IDT + PIC remapped");
    cpu_init(); apic_init(); dbg_mark(4);    boot_line("processor",  cpu_name());
    mem_init(); dbg_mark(5);

    char d[48], num[16];
    utoa(mem_total() / 1024, num, 10);
    strcpy(d, num); strcpy(d + strlen(d), " KB heap");
    boot_line("memory", d);
    boot_decide(); dbg_mark(6);

    timer_init(100); dbg_mark(7);
    boot_line("timer", "PIT @ 100 Hz");

    kbd_init(); dbg_mark(8);
#ifdef PICO_TEST_NOPIC
    outb(0x21, 0xFF);                       /* test builds: kill the PIC path */
#endif
    boot_line("keyboard", "PS/2, scancode set 1");

    con_shadow_init();      /* the heap exists now: stop reading video memory */

    acpi_init(); dbg_mark(9);
    boot_line("power", acpi_available() ? "ACPI S5 soft-off"
                                        : "no ACPI, halt only");

    fs_init();
    block_init();
    store_init(); dbg_mark(10);
    {
        const char *t =
            "Welcome to PicoOS!\n"
            "This whole OS is a bootloader in assembly plus a C kernel.\n"
            "Type 'help' to see what it can do.\n";
        fs_write("readme.txt", t, strlen(t));
        const char *m = "PicoOS " PICOOS_VERSION
                          " - built from scratch, no Linux inside.\n";
        fs_write("motd.txt", m, strlen(m));
        {
            char cpuinfo[192];
            cpu_report(cpuinfo, sizeof(cpuinfo));
            fs_write("cpuinfo.txt", cpuinfo, strlen(cpuinfo));
        }
        const char *demo =
            "/* cc demo -- press F5 to compile and run */\n"
            "int i;\n"
            "int total;\n"
            "\n"
            "int twice(int n)\n"
            "{\n"
            "    return n + n;\n"
            "}\n"
            "\n"
            "void main(void)\n"
            "{\n"
            "    puts(\"the machine compiling its own C\\n\");\n"
            "    for (i = 1; i <= 5; i++) {\n"
            "        total += twice(i);\n"
            "        puts(\"added \");\n"
            "        putc(48 + twice(i));\n"
            "        putc(10);\n"
            "    }\n"
            "    beep(440, 120);\n"
            "    puts(\"total: \");\n"
            "    putc(48 + total / 10);\n"
            "    putc(48 + total % 10);\n"
            "    putc(10);\n"
            "}\n";
        fs_write("CC.C", demo, strlen(demo));
    }
    apps_install();               /* into the store, packed, no heap */
    papp_install();               /* and anything added after the build */ dbg_mark(11);
    {
        char msg[48], num[12];
        itoa(fs_count(), num, 10);
        strcpy(msg, num);
        strcpy(msg + strlen(msg), " files");
        boot_line("ramdisk", msg);

        u32 packed = store_packed_bytes(), orig = store_orig_bytes();
        itoa(store_count(), num, 10);
        strcpy(msg, num);
        strcpy(msg + strlen(msg), " programs, ");
        itoa((int)packed, num, 10);
        strcpy(msg + strlen(msg), num);
        strcpy(msg + strlen(msg), " B packed (was ");
        itoa((int)orig, num, 10);
        strcpy(msg + strlen(msg), num);
        strcpy(msg + strlen(msg), ")");
        boot_line("store", msg);

        if (papp_size()) {
            char m2[40];
            itoa(papp_count(), num, 10);
            strcpy(m2, num);
            strcpy(m2 + strlen(m2), " added, ");
            itoa((int)((papp_size() + 1023) / 1024), num, 10);
            strcpy(m2 + strlen(m2), num);
            strcpy(m2 + strlen(m2), " KB behind the kernel");
            boot_line("app archive", m2);
        }
    }

    /* The cards have to be found with interrupts on: a chip that is
     * settling after a reset is waited for, and waiting is an interrupt. */
    sti(); dbg_mark(12);
    {   /* is the tick really arriving, and really 100 Hz? Some laptops hand IRQ0 to
         * the HPET (a slow or dead timer): then everything that waits crawls */
        int hz = apic_tick_hz();
        if (hz < 75 || hz > 130) {
            if (!apic_rescue()) {
                dbg_mark(-1);
                /* no interrupt reaches us at all: keep time from the TSC and let the
                 * idle loops poll, rather than wait for a tick that never comes */
                if (timer_irq_ticks() == 0 || hz < 20) timer_soft_arm();
            }
            hz = apic_tick_hz();
        }
        char t[16], line[80];
        itoa(hz, t, 10);
        line[0] = 0;
        /* this strncat's last argument is the destination's total size */
        strncat(line, apic_route(), sizeof line); strncat(line, ", ", sizeof line);
        strncat(line, t, sizeof line); strncat(line, " Hz measured by ", sizeof line);
        strncat(line, apic_ref_name(), sizeof line);
        boot_line("timer", line);
        {   bootinfo_t *b = bootinfo();
            if (b && b->fb_base) wc_framebuffer(b->fb_base);
            boot_line("graphics", wc_status());
        }
        fb_speed_report();
    }
    bootanim_time_ready();          /* the timer runs now: pace the animation */

    pcm_init(); dbg_mark(13);
    boot_line("audio", pcm_name());
    {   char gi[256];
        gpu_report(gi, sizeof gi);
        fs_write("gpuinfo.txt", gi, strlen(gi));
        int e = 0; while (gi[e] && gi[e] != '\n') e++;
        gi[e] = 0;
        boot_line("gpu", gi);
    }

    {   bootinfo_t *bf = bootinfo();
        if (bf && (bf->flags & 8)) kbd_poll_off = 1;
        if (bf && (bf->flags & 4)) boot_line("usb", "skipped: boot.txt says nousb");
        else usb_init();
    }
    dbg_mark(14);
    {
        char msg[72];
        if (usb_controller_count() == 0) strcpy(msg, "no USB host controller found");
        else usb_summary(msg, sizeof msg);
        boot_line("usb", msg);
    }
    {   bootinfo_t *bf = bootinfo();
        if (bf && (bf->flags & 2)) boot_line("pointer", "skipped: boot.txt says noi2c");
        else { i2chid_init(); boot_line("pointer", i2chid_status()); }
    }
    {   /* What are we running on, and which pointers does it have? A laptop's
         * touchpad is I2C or PS/2 whatever USB devices are plugged in, so on
         * anything that is not a desktop the PS/2 aux port is probed right
         * now instead of waiting for the first program that asks. */
        char msg[80], t[12];
        int mk = machine_kind(), pm = machine_pm_profile();
        strcpy(msg, mk == MACHINE_LAPTOP ? "laptop" : mk == MACHINE_DESKTOP ? "desktop" : "unknown type");
        if (pm >= 0) { strcpy(msg + strlen(msg), " (ACPI profile "); itoa(pm, t, 10);
                       strcpy(msg + strlen(msg), t); strcpy(msg + strlen(msg), ")"); }
        else strcpy(msg + strlen(msg), " (no ACPI)");
        boot_line("machine", msg);
        if (mk != MACHINE_DESKTOP) mouse_autoprobe();
        mouse_sources(msg, sizeof msg);
        boot_line("pointers", msg);
    }
    pstore_init(); dbg_mark(15);
    display_boot();                 /* \picoos\display.txt: the resolution choice */
    {
        char msg[96];
        pstore_status(msg, sizeof msg);
        boot_line("persistent", msg);
    }

    { extern int quake_media_init(void); if (quake_media_init()) boot_line("quake", "Quake data loaded from USB"); }

    net_init(); dbg_mark(16);
    {
        char msg[64], num[12];
        if (net_count() == 0) {
            strcpy(msg, "no network card found");
        } else {
            char mbuf[18];
            net_fmt_mac(net_at(0)->mac, mbuf);
            strcpy(msg, net_at(0)->name);
            strcpy(msg + strlen(msg), " ");
            strcpy(msg + strlen(msg), mbuf);
            if (net_count() > 1) {
                itoa(net_count(), num, 10);
                strcpy(msg + strlen(msg), " (+");
                strcpy(msg + strlen(msg), num);
                strcpy(msg + strlen(msg), " more)");
            }
        }
        boot_line("network", msg);
    }

    task_init(); dbg_mark(17);
    boot_line("scheduler", "pre-emptive, round-robin, 100 Hz");
    cpu_driver_init();              /* features, speed + turbo, temperature */
    smp_init();                     /* the other cores become helper cores  */
    wc_ap_enable();                 /* their PAT the same as core 0's       */
    {
        int drv_autoload(void), drv_count(void);
        int ok = drv_autoload(), all = drv_count();
        if (all) {
            char l[48], n[12];
            utoa((u32)ok, n, 10); strcpy(l, n);
            strcpy(l + strlen(l), " of ");
            utoa((u32)all, n, 10); strcpy(l + strlen(l), n);
            strcpy(l + strlen(l), " downloaded drivers running");
            boot_line("drivers", l);
        }
    }
    {
        char cpuinfo[400], n[12], l[48];
        cpu_info_text(cpuinfo, sizeof(cpuinfo));
        fs_write("cpuinfo.txt", cpuinfo, strlen(cpuinfo));
        utoa((u32)smp_count(), n, 10);
        strcpy(l, n); strcpy(l + strlen(l), smp_count() == 1 ? " core working" : " cores working");
        boot_line("cores", l);
    }
    if (boot_mode == BM_TEXT) {
        con_puts("\n  Starting the desktop...\n");   /* text fallback: no more 10 s wait */
    }
    /* Receive polling and DHCP lease maintenance must continue while the
     * desktop and browser are idle; the desktop's connect worker is only a
     * short-lived operation and cannot provide this service. */
    (void)net_task_start();

    putc('\n');
    bootanim_finish();              /* complete the bar, fade out */
    display_apply();                /* a screen standing upright: turn the picture */

    /* Boot straight into the graphical Menu. There is no USB setup wizard:
     * input is PS/2 (or USB devices emulated as PS/2 by the firmware),
     * which works immediately with no countdown and no waiting. */
    if (!fs_find("menu.pico")) store_extract("menu.pico");
    pico_exec("menu.pico", 0, 0);
    if (gfx_ready()) gfx_mode(0);    /* never leave the shell on a graphics screen */
    con_setcolor(WHITE, BLACK);
    puts("  Graphical menu ended. Type 'help' for commands.\n\n");
    con_setcolor(LGREY, BLACK);

    shell_run();

    panic("shell returned");
}
