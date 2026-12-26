/* wc.c -- a write-combined framebuffer, written for PicoOS from the Intel
 * SDM vol. 3 chapter 11 (memory cache control) and AMD APM vol. 2 ch. 7.
 *
 * Why: PicoOS ran with paging off, so the processor's memory type for the
 * screen came only from the firmware's MTRRs, which mark all PCI memory
 * "uncacheable". Every pixel write then waits for the bus on its own: a
 * 1920x1080 frame is 8 MB, and at UC speed (~100-300 MB/s on a real PC)
 * the desktop, Files, DOOM and Quake crawl at high resolutions.
 *
 * How: one page directory of 4 MB pages maps all 4 GB 1:1 (nothing moves,
 * DMA addresses stay what they are). PAT entry 4 is set to write-combining
 * and only the framebuffer's pages select it; every other page uses PAT 0
 * (write-back), which leaves the MTRR type exactly as before. WC from the
 * PAT wins over an UC MTRR, so this works whatever the firmware set.
 * Writes are gathered in the CPU's WC buffers and leave as whole bursts:
 * typically 10-40x the uncached speed.
 */
#include "pico.h"

static u32 pdpt_phys;               /* the shared PAE tables (kernel/hmmio.c), switched on here */
static int wc_on;
static char wc_msg[80] = "off";
static u32 pat_lo, pat_hi;

static void cpuid(u32 leaf, u32 r[4])
{
    __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(0));
}

/* the SDM's sequence for changing memory types on a running core */
static void pat_load(void)
{
    u32 f = irq_save(), cr0, cr4;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile("mov %%cr0, %%eax; orl $0x40000000, %%eax; andl $0xDFFFFFFF, %%eax; mov %%eax, %%cr0; wbinvd" ::: "eax", "memory");
    cpu_msr_wr(0x277, pat_lo, pat_hi);
    __asm__ volatile("wbinvd" ::: "memory");
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1u << 4) | (1u << 5);                         /* PSE + PAE: 2 MB pages, and room for 64-bit addresses */
    __asm__ volatile("mov %0, %%cr4" :: "r"(cr4));
    __asm__ volatile("mov %0, %%cr3" :: "r"(pdpt_phys) : "memory");
    cr0 = (cr0 & ~0x60000000u) | 0x80000000u;              /* caches on, paging on */
    __asm__ volatile("mov %0, %%cr0; jmp 1f; 1:" :: "r"(cr0) : "memory");
    irq_restore(f);
}

static void ap_job(void *a, int core, int n) { (void)a; (void)n; if (core) pat_load(); }
void wc_ap_enable(void) { if (wc_on) smp_each(ap_job, 0); }

const char *wc_status(void) { return wc_msg; }

static void num(char *o, u32 v) { char t[12]; itoa((int)v, t, 10); strncat(o, t, 80); }

int wc_framebuffer(u32 addr)
{
    u32 r[4];
    if (!addr) return 0;
    cpuid(0, r);
    u32 maxleaf = r[0];
    if (maxleaf < 1) return 0;
    cpuid(1, r);
    if (!(r[3] & (1u << 3)) || !(r[3] & (1u << 16))) { strcpy(wc_msg, "no PAT on this processor"); return 0; }
    u32 base, size;
    if (!pci_bar_containing(addr, &base, &size)) { strcpy(wc_msg, "framebuffer not in a PCI BAR"); return 0; }
    if (size < 0x400000u) { strcpy(wc_msg, "framebuffer BAR smaller than 4 MB"); return 0; }
    if (size > 0x10000000u) size = 0x10000000u;           /* 256 MB is plenty for any mode */
    u32 cr0_now;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0_now));
    if (cr0_now & 0x80000000u) { strcpy(wc_msg, "paging already on (loader)"); return 0; }
    if (!pdpt_phys) {
        /* identity map of the low 4 GB in PAE form; the same tables also carry the
         * windows onto device registers above 4 GB (kernel/hmmio.c) */
        u64 *t = hmmio_tables();
        if (!t) { strcpy(wc_msg, "no PAE or no memory"); return 0; }
        pdpt_phys = (u32)t;
    }
    hmmio_wc_range(base, size);                            /* PAT bit -> entry 4 = WC */
    u32 v[2];
    if (cpu_msr_rd(0x277, v)) { strcpy(wc_msg, "PAT register not readable"); return 0; }
    pat_lo = v[0];
    pat_hi = (v[1] & ~0xFFu) | 0x01;                       /* PA4 = WC */
    pat_load();
    wc_on = 1;
    wc_msg[0] = 0;
    strncat(wc_msg, "write-combining on (PAT), ", sizeof wc_msg);
    num(wc_msg, size >> 20);
    strncat(wc_msg, " MB", sizeof wc_msg);
    return 1;
}
