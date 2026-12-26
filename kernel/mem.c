#include "pico.h"

/* Simple first-fit heap with block splitting and coalescing on free.
 * Deliberately tiny: no paging, no slabs -- this OS is meant to be able to
 * live inside a couple of hundred KB of RAM. */

typedef struct block {
    u32 size;              /* payload bytes */
    struct block *next;
    struct block *prev;
    u8  free;
    u8  pad;
    u16 owner;             /* which task asked for it, 0 = the kernel */
} block_t;

#define HDR sizeof(block_t)
#define ALIGN4(x) (((x) + 3u) & ~3u)

static block_t *head_blk = NULL;
static block_t *alloc_hint = NULL; /* roving next-fit cursor, never a caller pointer */
static u32 heap_start = 0, heap_size = 0, used_bytes = 0, extra = 0;

extern char _kernel_end[];   /* from the linker script */

void mem_init(void)
{
    bootinfo_t *bi = bootinfo();
    if (bi && bi->heap_size >= 64 * 1024) {
        /* the UEFI loader walked the firmware memory map for us */
        heap_start = bi->heap_base;
        heap_size  = bi->heap_size;
        goto have_heap;
    }

    /* BIOS path: the boot sector stored "KB above 1MB" at physical 0x500 */
    u16 ext_kb = *(volatile u16 *)0x500;

    if (ext_kb >= 256) {
        heap_start = 0x00100000;
        heap_size  = (u32)ext_kb * 1024u;
        if (heap_size > 60u * 1024u * 1024u) heap_size = 60u * 1024u * 1024u;
    } else {
        /* No extended memory reported, so the heap lives in conventional
         * RAM: everything from just above the kernel to the top of the
         * 640 KB area, leaving the extended bios data area alone.
         *
         * Nothing is reserved for programs. They are relocatable, so they
         * are loaded out of this same heap and cost exactly their own size.
         * That is what puts the floor for PicoOS just above the kernel. */
        heap_start = ALIGN4((u32)_kernel_end);
        heap_size  = 0x0009F000 - heap_start;
    }

have_heap:
    /* If programs were added after the build, their archive is sitting
     * directly behind the kernel and must not be handed out as heap. */
    {
        u32 papp = papp_size();
        if (papp) {
            u32 end = ALIGN4(papp_base() + papp);
            if (end > heap_start && end < heap_start + heap_size) {
                heap_size -= end - heap_start;
                heap_start = end;
            }
        }
    }

    head_blk = (block_t *)heap_start;
    alloc_hint = head_blk;
    head_blk->size = heap_size - HDR;
    head_blk->next = NULL;
    head_blk->prev = NULL;
    head_blk->free = 1;
    used_bytes = 0;

    extra = 0;
    if (bi && bi->heap_size >= 64 * 1024 && bi->heap2_size >= 64 * 1024) {
        block_t *b = (block_t *)bi->heap2_base;
        b->size = bi->heap2_size - HDR;
        b->next = NULL;
        b->prev = head_blk;
        b->free = 1;
        b->owner = 0;
        head_blk->next = b;
        extra = bi->heap2_size;
    }
}

/* --- what this kernel actually costs, measured rather than claimed --- */

extern u32 stack_bottom[], stack_top[];

u32 stack_size(void)
{
    return (u32)((char *)stack_top - (char *)stack_bottom);
}

u32 stack_used(void)
{
    /* entry.S painted the stack with 0xB5B5B5B5; whatever is still painted
     * was never touched. */
    u32 *p = stack_bottom;
    while (p < stack_top && *p == 0xB5B5B5B5u) p++;
    return (u32)((char *)stack_top - (char *)p);
}

u32 mem_footprint(void)
{
    /* The highest byte PicoOS can touch: its own image plus the heap. */
    return heap_start + heap_size;
}

u32 mem_base(void)
{
    return heap_start;
}

/* kmalloc and kfree walk a linked list, and with pre-emption there can be
 * a second task halfway through the same walk. Interrupts go off for the
 * few microseconds that takes -- the cheapest lock there is. */
/* Old Windows programs (installers above all) carry no relocation table
 * and only run at the address they were linked for, nearly always
 * 0x00400000.  Without paging that is a physical address, so ordinary
 * allocations keep out of [PE_LO, PE_HI) while there is memory anywhere
 * else; mem_claim_at() can then always hand it to such a program. */
#define PE_LO 0x00400000u
#define PE_HI 0x02000000u

static void *heap_alloc_x(size_t n, int allow_window);
static void *heap_alloc(size_t n)
{
    if (!n) return NULL;
    void *p = heap_alloc_x(n, 0);
    return p ? p : heap_alloc_x(n, 1);   /* memory is that short: use it */
}

static void *heap_alloc_x(size_t n, int allow_window)
{
    n = ALIGN4(n);
    /* Keep the original head-based placement for surfaces, task stacks and
     * other large objects.  Only small, DOM-heavy allocations use the roving
     * cursor, so window lifetime and large-contiguous-block behaviour do not
     * inherit next-fit fragmentation. */
    block_t *start = n <= 256 && alloc_hint ? alloc_hint : head_blk;
    if (!start) return NULL;

    /* Always walking from head made a document with tens of thousands of
     * small live DOM nodes quadratic.  Start after the previous small
     * allocation and wrap at most once.  The block format, splitting and
     * coalescing stay identical to the original allocator. */
    for (int pass = 0; pass < 2; pass++) {
        block_t *b = pass ? head_blk : start;
        block_t *stop = pass ? start : NULL;
        for (; b && b != stop; b = b->next) {
            if (!b->free || b->size < n) continue;
            if (!allow_window) {
                u32 ps = (u32)b + HDR, pe = ps + b->size;
                if (ps < PE_HI && ps + n + 2 * HDR + 32 > PE_LO) {    /* would touch the window (or leave no room for a header below it) */
                    /* the part above the window becomes its own free block */
                    if (pe > PE_HI + HDR + n && ps + 16 <= PE_HI) {
                        block_t *t = (block_t *)PE_HI;
                        t->size = pe - PE_HI - HDR;
                        t->free = 1;
                        t->next = b->next;
                        t->prev = b;
                        if (b->next) b->next->prev = t;
                        b->next = t;
                        b->size = PE_HI - ps;
                    }
                    continue;                                  /* next one is t */
                }
            }
            block_t *next_hint;

            /* split if the leftover can hold a header plus something useful */
            if (b->size >= n + HDR + 16) {
                block_t *nb = (block_t *)((u8 *)b + HDR + n);
                nb->size = b->size - n - HDR;
                nb->free = 1;
                nb->next = b->next;
                nb->prev = b;
                if (b->next) b->next->prev = nb;
                b->next = nb;
                b->size = n;
                next_hint = nb;
            } else {
                next_hint = b->next ? b->next : head_blk;
            }
            b->free = 0;
            b->owner = (u16)task_self();
            used_bytes += b->size + HDR;
            alloc_hint = next_hint;
            return (u8 *)b + HDR;
        }
    }
    return NULL;    /* out of memory */
}

static void heap_free(void *p)
{
    if (!p) return;
    block_t *b = (block_t *)((u8 *)p - HDR);
    if (b->free) return;
    b->free = 1;
    used_bytes -= b->size + HDR;

    /* Coalescing removes block headers.  Repair the roving cursor before
     * unlinking either neighbour so it can never become a dangling pointer. */
    if (b->next && b->next->free && (u8 *)b + HDR + b->size == (u8 *)b->next) {
        if (alloc_hint == b->next) alloc_hint = b;
        b->size += HDR + b->next->size;
        b->next = b->next->next;
        if (b->next) b->next->prev = b;
    }
    if (b->prev && b->prev->free && (u8 *)b->prev + HDR + b->prev->size == (u8 *)b) {
        if (alloc_hint == b) alloc_hint = b->prev;
        b->prev->size += HDR + b->size;
        b->prev->next = b->next;
        if (b->next) b->next->prev = b->prev;
    }
}

/* Claim exactly [addr, addr+size) if that range is free heap.  Programs
 * whose code was linked for one fixed address and carries no relocation
 * table (old executables) can only run there.  Owned by the calling task
 * and released with it, like any other allocation. */
void *mem_claim_at(u32 addr, u32 size)
{
    if (!size || (addr & 3u) || addr < HDR) return NULL;
    size = ALIGN4(size);
    u32 f = irq_save();
    for (block_t *b = head_blk; b; b = b->next) {
        if (!b->free) continue;
        u32 ps = (u32)b + HDR, pe = ps + b->size;
        if (addr < ps || addr + size > pe || addr + size < addr) continue;
        block_t *t = b;
        if (addr != ps && addr - HDR < ps + 16) {
            /* too small a gap for a block of its own: the block before
             * (in use, ending where b starts) takes those few bytes */
            block_t *pv = b->prev;
            if (!pv || pv->free || (u32)pv + HDR + pv->size != (u32)b || addr < (u32)b + HDR) break;
            block_t *nb = (block_t *)(addr - HDR);
            u32 grow = (u32)nb - (u32)b;
            block_t save = *b;
            nb->size = save.size - grow;
            nb->free = 1; nb->pad = 0; nb->owner = save.owner;
            nb->next = save.next;
            nb->prev = pv;
            if (nb->next) nb->next->prev = nb;
            pv->next = nb;
            pv->size += grow;
            used_bytes += grow;
            if (alloc_hint == b) alloc_hint = nb;
            b = nb; t = nb; ps = addr; pe = ps + b->size;
        }
        if (addr != ps) {
            if (addr - HDR < ps + 16) break;       /* no room for a header */
            t = (block_t *)(addr - HDR);
            t->size = pe - addr;
            t->free = 1;
            t->next = b->next;
            t->prev = b;
            if (b->next) b->next->prev = t;
            b->next = t;
            b->size = (u32)t - ps;
        }
        if (t->size >= size + HDR + 16) {
            block_t *nb = (block_t *)(addr + size);
            nb->size = t->size - size - HDR;
            nb->free = 1;
            nb->next = t->next;
            nb->prev = t;
            if (t->next) t->next->prev = nb;
            t->next = nb;
            t->size = size;
        }
        t->free = 0;
        t->owner = (u16)task_self();
        used_bytes += t->size + HDR;
        alloc_hint = head_blk;
        irq_restore(f);
        return (void *)addr;
    }
    irq_restore(f);
    /* say on COM1 what is in the way, for diagnosing */
    for (block_t *b = head_blk; b; b = b->next) {
        u32 ps = (u32)b + HDR, pe = ps + b->size;
        if (pe <= addr || ps >= addr + size) continue;
        char m[16];
        serial_write("mem_at: block ");
        utoa(ps, m, 16); serial_write(m); serial_write(" size ");
        utoa(b->size, m, 16); serial_write(m); serial_write(b->free ? " free owner " : " used owner ");
        utoa(b->owner, m, 10); serial_write(m); serial_write("\n");
        if (ps > addr + 0x100000) break;
    }
    return NULL;
}

/* kmalloc and kfree walk a linked list, and with pre-emption there can be a
 * second task halfway through the same walk. Interrupts go off for the few
 * microseconds that takes -- with one CPU and no user mode, that is the
 * cheapest correct lock there is. */
void *kmalloc(size_t n)
{
    u32 f = irq_save();
    void *p = heap_alloc(n);
    irq_restore(f);
    return p;
}

/* DMA memory handed to hardware (the USB controller) must outlive the task
 * that happened to be running when it was allocated, so it is given to the
 * kernel (owner 0), which mem_free_task() never touches. */
void mem_disown(void *p)
{
    if (!p) return;
    u32 f = irq_save();
    ((block_t *)((u8 *)p - HDR))->owner = 0;
    irq_restore(f);
}

void kfree(void *p)
{
    u32 f = irq_save();
    heap_free(p);
    irq_restore(f);
}

/* Everything a task asked for and never gave back.
 *
 * A program lives as a task, and a program that mallocs a page buffer and
 * then returns -- or divides by zero on the way out -- used to take that
 * memory with it to the grave. The kernel cannot ask a program to tidy up
 * after itself; it can only know what belonged to the task and take it
 * back when the task dies, which is what this does. Called from the reaper
 * just before the stack goes. */
void mem_free_task(int id)
{
    if (!id) return;

    u32 f = irq_save();
    int again = 1;
    while (again) {
        again = 0;
        for (block_t *b = head_blk; b; b = b->next) {
            if (!b->free && (int)b->owner == id) {
                heap_free((u8 *)b + HDR);
                again = 1;              /* the list just changed under us */
                break;
            }
        }
    }
    irq_restore(f);
}

u32 mem_total(void) { return heap_size + extra; }
u32 mem_used(void)  { return used_bytes; }
u32 mem_free(void)  { return heap_size + extra - used_bytes; }

int mem_blocks(void)
{
    int n = 0;
    for (block_t *b = head_blk; b; b = b->next) n++;
    return n;
}
