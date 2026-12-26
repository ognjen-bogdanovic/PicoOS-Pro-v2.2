/* Execute the real PicoOS kernel allocator in a freestanding Linux-i386
 * process.  Only mmap/write/munmap and process entry are host adapters. */
#include "pico.h"

/* A sparse 640-MiB i386 mapping checks allocations beyond the former 512-MiB
 * boundary without requiring the host to touch every page. */
#define HEAP_BYTES (640u * 1024u * 1024u)
#define LARGE_BYTES (520u * 1024u * 1024u)
#define SLOTS 256
#define OPS 30000
#define MANY 20000

static long sc1(long n, long a)
{
    long r; __asm__ volatile ("int $0x80" : "=a" (r) : "0" (n), "b" (a) : "memory"); return r;
}
static long sc2(long n, long a, long b)
{
    long r; __asm__ volatile ("int $0x80" : "=a" (r) : "0" (n), "b" (a), "c" (b) : "memory"); return r;
}
static long sc3(long n, long a, long b, long c)
{
    long r; __asm__ volatile ("int $0x80" : "=a" (r) : "0" (n), "b" (a), "c" (b), "d" (c) : "memory"); return r;
}
static void write_n(const char *s, unsigned n) { if (n) sc3(4, 2, (long)s, n); }
static void write_s(const char *s) { unsigned n = 0; while (s[n]) n++; write_n(s, n); }
static void write_u(u32 v)
{
    char b[16]; int n = 0;
    do { b[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n) { char c = b[--n]; write_n(&c, 1); }
}

static void *arena;
static int current_task = 1;
bootinfo_t *bootinfo(void)
{
    static bootinfo_t bi;
    bi.heap_base = (u32)arena;
    bi.heap_size = HEAP_BYTES;
    return &bi;
}
u32 papp_size(void) { return 0; }
u32 papp_base(void) { return 0; }
int task_self(void) { return current_task; }
static u32 host_irq_save(void) { return 0; }
static void host_irq_restore(u32 f) { (void)f; }
char _kernel_end[1];
u32 stack_bottom[1], stack_top[1];

#define irq_save host_irq_save
#define irq_restore host_irq_restore
/* host_serial_stub */
void serial_write(const char *s) { (void)s; }
void utoa(u32 v, char *b, int base) { (void)v; (void)base; b[0] = 0; }
#include "../../kernel/mem.c"
#undef irq_save
#undef irq_restore

typedef struct { unsigned char *p; size_t n; unsigned char value; } slot_t;
static slot_t slots[SLOTS];
static unsigned char *many[MANY];
static u32 rng_state = 0x51f15e5du;
static u32 rnd(void)
{
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state;
}
static void fail(const char *what, int op)
{
    write_s("FAIL "); write_s(what); write_s(" op="); write_u((u32)op);
    write_s(" used="); write_u(mem_used()); write_s(" blocks=");
    write_u((u32)mem_blocks()); write_n("\n", 1);
    sc1(1, 1); for (;;) {}
}
static void fill(slot_t *s)
{
    for (size_t i = 0; i < s->n; i++) s->p[i] = s->value;
}
static void check(const slot_t *s, const char *what, int op)
{
    if (!s->p) return;
    for (size_t i = 0; i < s->n; i++)
        if (s->p[i] != s->value) fail(what, op);
}
static void check_all(const char *what, int op)
{
    for (int i = 0; i < SLOTS; i++) check(&slots[i], what, op);
}
static void require_empty_heap(int op)
{
    check_all("live allocation before final cleanup", op);
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].p) { kfree(slots[i].p); slots[i].p = NULL; }
    }
    if (mem_used() != 0) fail("used bytes after cleanup", op);
    if (!head_blk || head_blk->next || !head_blk->free ||
        head_blk->size != HEAP_BYTES - HDR)
        fail("complete coalescing after cleanup", op);
}

int main(void)
{
    struct { void *addr; u32 len, prot, flags, fd, off; } args = {
        0, HEAP_BYTES, 3u, 0x22u, (u32)-1, 0
    };
    long got = sc1(90, (long)&args); /* i386 old_mmap */
    if (got < 0 && got >= -4095) { write_s("FAIL mmap\n"); return 2; }
    arena = (void *)got;
    mem_init();
    if (mem_total() != HEAP_BYTES || mem_used() != 0 || mem_blocks() != 1)
        fail("initial heap", -1);

    for (int op = 0; op < OPS; op++) {
        int i = (int)(rnd() % SLOTS);
        slot_t *s = &slots[i];
        if (s->p) {
            check(s, "before random free", op);
            kfree(s->p); s->p = NULL;
        } else {
            size_t n = 1 + (rnd() % 4096);
            unsigned char *p = (unsigned char *)kmalloc(n);
            if (p) {
                if (((u32)p & 3u) != 0) fail("alignment", op);
                s->p = p; s->n = n;
                s->value = (unsigned char)(i * 37 + op);
                fill(s);
            }
        }
        check(s, "after random operation", op);
        if ((op & 127) == 0) check_all("periodic live blocks", op);
    }
    require_empty_heap(OPS);

    /* Cross the old 512-MiB allocation boundary in the real i386 allocator.
     * Touch distant pages and verify a neighbouring small allocation before
     * requiring complete coalescing back to one 640-MiB free block. */
    unsigned char *large = (unsigned char *)kmalloc(LARGE_BYTES);
    unsigned char *guard = (unsigned char *)kmalloc(32);
    if (!large || !guard) fail("520-MiB allocation or guard", 0);
    large[0] = 0x51;
    large[LARGE_BYTES / 2] = 0x52;
    large[LARGE_BYTES - 1] = 0x53;
    for (int i = 0; i < 32; i++) guard[i] = 0xA5;
    if (large[0] != 0x51 || large[LARGE_BYTES / 2] != 0x52 ||
        large[LARGE_BYTES - 1] != 0x53) fail("520-MiB sparse contents", 0);
    for (int i = 0; i < 32; i++) if (guard[i] != 0xA5) fail("large-block guard", i);
    kfree(guard);
    kfree(large);
    if (mem_used() != 0 || head_blk->next || !head_blk->free ||
        head_blk->size != HEAP_BYTES - HDR) fail("520-MiB coalescing", 0);

    /* Permanent small blocks made head-based first-fit quadratic.  Alternate
     * frees exercise hint repairs during forward/backward coalescing. */
    for (int i = 0; i < MANY; i++) {
        many[i] = (unsigned char *)kmalloc(24);
        if (!many[i]) fail("many small allocations", i);
        many[i][0] = (unsigned char)i;
    }
    for (int i = 0; i < MANY; i += 97)
        if (many[i][0] != (unsigned char)i) fail("many-block contents", i);
    for (int i = 1; i < MANY; i += 2) { kfree(many[i]); many[i] = 0; }
    for (int i = 0; i < MANY; i += 2) { kfree(many[i]); many[i] = 0; }
    if (mem_used() != 0 || head_blk->next || !head_blk->free ||
        head_blk->size != HEAP_BYTES - HDR)
        fail("many-block final coalescing", MANY);

    current_task = 7;
    unsigned char *owned7 = (unsigned char *)kmalloc(64);
    current_task = 8;
    unsigned char *owned8 = (unsigned char *)kmalloc(64);
    unsigned char *disowned = (unsigned char *)kmalloc(32);
    if (!owned7 || !owned8 || !disowned) fail("ownership allocations", 0);
    for (int i = 0; i < 64; i++) { owned7[i] = 0x77; owned8[i] = 0x88; }
    for (int i = 0; i < 32; i++) disowned[i] = 0xdd;
    mem_free_task(7);
    for (int i = 0; i < 64; i++) if (owned8[i] != 0x88) fail("other task freed", i);
    mem_disown(disowned);
    mem_free_task(8);
    for (int i = 0; i < 32; i++) if (disowned[i] != 0xdd) fail("disowned block freed", i);
    kfree(disowned);
    if (mem_used() != 0 || head_blk->next || !head_blk->free)
        fail("ownership cleanup", 0);

    write_s("PASS random="); write_u(OPS); write_s(" slots="); write_u(SLOTS);
    write_s(" large-MiB="); write_u(LARGE_BYTES / 1048576u);
    write_s(" many="); write_u(MANY);
    write_s(" ownership+disown coalesced blocks="); write_u((u32)mem_blocks());
    write_s(" used="); write_u(mem_used()); write_n("\n", 1);
    sc2(91, (long)arena, HEAP_BYTES);
    return 0;
}
