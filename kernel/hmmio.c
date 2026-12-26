/* hmmio.c -- reaching device registers that sit above 4 GB
 *
 * Modern laptops (UEFI with "Above 4G decoding", which is most of them) put the
 * registers of the USB controller, the I2C controllers and more at addresses like
 * 0x4000000000. PicoOS is a 32-bit kernel that normally runs with paging off, so
 * a pointer IS a physical address and those registers are simply out of reach:
 * the USB and touchpad drivers used to skip such a controller ("registers above
 * 4 GB"), and the machine had no USB at all.
 *
 * The cure is PAE paging, which has 64-bit page-table entries and so can point a
 * 32-bit virtual address at a 64-bit physical one. hmmio_map() does that:
 *
 *   - If the machine is already running PAE paging (the UEFI loader turns it on
 *     when the *framebuffer* is above 4 GB), the tables are simply extended.
 *   - Otherwise the first call builds tables that map the low 4 GB onto
 *     themselves (so nothing in the kernel can tell the difference), and
 *     switches paging on.
 *
 * WHERE does the window go? Not at a fixed virtual address: some machine could
 * have a real device there. Instead the kernel takes 2 MB blocks of its OWN
 * heap, which nobody else will ever touch, and re-points their page-table entry
 * at the device. The memory behind them is given up for good. The mapping is
 * uncacheable (PWT+PCD), as register access must be.
 *
 * Paging is only turned on when the kernel was started by the UEFI loader: the
 * BIOS boot path calls the VGA BIOS through a real-mode trip that paging would
 * break.
 */
#include "pico.h"

#define MB2         0x200000u
#define MAXWIN      16                /* 2 MB windows in the pool (one pool, allocated once) */

static u64 *pdpt;                     /* the four page directories hang off this */
static int  paging_state;             /* 0 untried, 1 ready, -1 impossible */
static u32  pool;                     /* 2 MB-aligned start of MAXWIN heap blocks whose mapping we re-point */
static struct { u64 phys; u8 used; u8 span; } slot[MAXWIN];   /* span: slots in the mapping that starts here */

static inline u32 rd_cr0(void) { u32 v; __asm__ volatile("movl %%cr0,%0" : "=r"(v)); return v; }
static inline u32 rd_cr3(void) { u32 v; __asm__ volatile("movl %%cr3,%0" : "=r"(v)); return v; }
static inline u32 rd_cr4(void) { u32 v; __asm__ volatile("movl %%cr4,%0" : "=r"(v)); return v; }
static inline void reload_cr3(void) { u32 v = rd_cr3(); __asm__ volatile("movl %0,%%cr3" :: "r"(v) : "memory"); }

static int cpu_has_pae(void)
{
    u32 a = 1, b, c, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    return (d >> 6) & 1;
}

static void *aligned_alloc_forever(u32 size, u32 align)
{
    u8 *p = kmalloc(size + align);
    if (!p) return NULL;
    mem_disown(p);
    return (void *)(((u32)p + align - 1) & ~(align - 1));
}

/* Is the kernel under the UEFI loader (which owns the memory map)? */
static int started_by_uefi(void)
{
    bootinfo_t *bi = bootinfo();
    return bi && bi->heap_size >= 64 * 1024;
}

static void set_pde(u32 v, u64 entry)
{
    u64 *pd = (u64 *)(u32)(pdpt[v >> 30] & ~0xFFFull);
    pd[(v >> 21) & 511] = entry;
}

/* The PAE page tables: the low 4 GB mapped onto itself (nothing moves, DMA addresses
 * stay what they are), user-accessible like the non-PAE map wc.c used to build. Built
 * once and shared: kernel/wc.c switches them on for the write-combined framebuffer,
 * and this file adds the windows to 64-bit device registers. Does not switch paging on. */
u64 *hmmio_tables(void)
{
    if (pdpt) return pdpt;
    if (!cpu_has_pae()) return NULL;
    /* page 0: PDPT, pages 1-4: the four directories, pages 5-6: 4 KB tables for the
     * first 4 MB (fixed-range MTRRs live there; large pages must not span memory
     * types, so 0-4 MB gets small pages, exactly as the loader does it) */
    u64 *t = aligned_alloc_forever(7 * 4096, 4096);
    if (!t) return NULL;
    for (u32 i = 0; i < 7 * 512; i++) t[i] = 0;
    u32 a = (u32)t;
    u64 *pd = t + 512, *pt = t + 5 * 512;
    for (u32 g = 0; g < 4; g++) {
        t[g] = (u64)(a + 4096 * (1 + g)) | 1;
        for (u32 i = 0; i < 512; i++)
            pd[g * 512 + i] = ((u64)(g * 512 + i) << 21) | 0x87;       /* P | RW | US | PS */
    }
    for (u32 i = 0; i < 1024; i++) pt[i] = ((u64)i << 12) | 0x7;
    pd[0] = (u64)(a + 4096 * 5) | 0x7;
    pd[1] = (u64)(a + 4096 * 6) | 0x7;
    pdpt = t;
    return pdpt;
}

/* Mark [base, base+size) as write-combining: PAT entry 4 (the PAT bit of a 2 MB page).
 * The caller (wc.c) programs PAT entry 4. */
void hmmio_wc_range(u32 base, u32 size)
{
    if (!pdpt) return;
    u32 first = base & ~(MB2 - 1);
    for (u32 a = first; a < base + size && a >= first; a += MB2)
        set_pde(a, (u64)a | 0x87 | (1u << 12));
}

static int paging_setup(void)
{
    if (paging_state) return paging_state > 0;
    paging_state = -1;

    if (!cpu_has_pae()) return 0;

    if (rd_cr0() & 0x80000000u) {
        /* paging is already on (wc.c, or the loader for a high framebuffer): extend it */
        if (!(rd_cr4() & 0x20)) return 0;                /* some other paging: leave it */
        pdpt = (u64 *)(rd_cr3() & ~0x1Fu);
        paging_state = 1;
        return 1;
    }
    if (!started_by_uefi()) return 0;
    if (!hmmio_tables()) return 0;

    u32 a = (u32)pdpt;
    u32 f = irq_save();
    __asm__ volatile(
        "movl %%cr4,%%eax\n\t"
        "orl  $0x20,%%eax\n\t"            /* CR4.PAE */
        "movl %%eax,%%cr4\n\t"
        "movl %0,%%cr3\n\t"
        "movl %%cr0,%%eax\n\t"
        "orl  $0x80000000,%%eax\n\t"      /* CR0.PG  */
        "movl %%eax,%%cr0\n\t"
        "jmp  1f\n1:\n\t"
        : : "r"(a) : "eax", "memory");
    irq_restore(f);
    paging_state = 1;
    return 1;
}

/* Map `len` bytes at 64-bit physical address `phys`. Returns a usable pointer,
 * or NULL. Below 4 GB nothing is needed and the address is returned as it is. */
volatile u8 *hmmio_map(u64 phys, u32 len)
{
    if (phys < 0x100000000ull && phys + len <= 0x100000000ull) return (volatile u8 *)(u32)phys;
    if (!len) len = 1;

    u64 base = phys & ~(u64)(MB2 - 1);
    u32 off  = (u32)(phys - base);
    u32 n    = (off + len + MB2 - 1) / MB2;
    if (n == 0 || n > 2) return NULL;

    for (int i = 0; i + (int)n <= MAXWIN; i++)                  /* already mapped? */
        if (slot[i].used && slot[i].phys == base &&
            (n == 1 || (slot[i + 1].used && slot[i + 1].phys == base + MB2)))
            return (volatile u8 *)(pool + (u32)i * MB2 + off);

    if (!paging_setup()) return NULL;

    if (!pool) {
        /* The windows live on 2 MB blocks of our own heap, which nobody else will
         * touch (the memory behind them is given up). They must lie above 4 MB:
         * below that the identity map uses 4 KB pages. So ask for 4 MB extra and
         * start at the first suitable boundary inside the block. */
        u32 total = (MAXWIN + 1) * MB2 + 0x400000u;
        u8 *p = kmalloc(total);
        if (!p) return NULL;
        mem_disown(p);
        u32 v = ((u32)p + MB2 - 1) & ~(MB2 - 1);
        if (v < 0x400000u) v = 0x400000u;
        if (v + MAXWIN * MB2 > (u32)p + total) return NULL;
        pool = v;
    }

    for (int i = 0; i + (int)n <= MAXWIN; i++) {                /* a free run of n slots */
        if (slot[i].used || (n == 2 && slot[i + 1].used)) continue;
        u32 f = irq_save();
        for (u32 k = 0; k < n; k++) {
            /* P | RW | PWT | PCD | PS : uncacheable device registers */
            set_pde(pool + (u32)(i + (int)k) * MB2, (base + (u64)k * MB2) | 0x9B);
            slot[i + (int)k].phys = base + (u64)k * MB2;
            slot[i + (int)k].used = 1;
            slot[i + (int)k].span = k == 0 ? (u8)n : 0;
        }
        reload_cr3();                                           /* flush the TLB */
        irq_restore(f);
        return (volatile u8 *)(pool + (u32)i * MB2 + off);
    }
    return NULL;
}

/* Give a window back (a controller that turned out not to be there). The block
 * goes back to being plain memory. */
void hmmio_unmap(volatile u8 *p)
{
    u32 v = (u32)p;
    if (!pool || v < pool || v >= pool + MAXWIN * MB2) return;
    int i = (int)((v - pool) / MB2);
    while (i > 0 && slot[i].used && !slot[i].span) i--;         /* start of this mapping */
    if (!slot[i].used) return;
    int cnt = slot[i].span ? slot[i].span : 1;
    u32 f = irq_save();
    for (int k = i; k < i + cnt && k < MAXWIN; k++) {
        set_pde(pool + (u32)k * MB2, (u64)(pool + (u32)k * MB2) | 0x83);   /* back to plain, write-back memory */
        slot[k].used = 0; slot[k].span = 0;
    }
    reload_cr3();
    irq_restore(f);
}

/* The first memory BAR of a PCI function as a 64-bit address (0 = none/IO). */
u64 pci_bar64(const pci_dev_t *d, int index)
{
    u32 lo = pci_read32(d->bus, d->dev, d->fn, (u8)(0x10 + index * 4));
    if (lo & 1) return 0;
    u64 a = lo & ~0xFull;
    if (((lo >> 1) & 3) == 2)
        a |= (u64)pci_read32(d->bus, d->dev, d->fn, (u8)(0x14 + index * 4)) << 32;
    return a;
}
