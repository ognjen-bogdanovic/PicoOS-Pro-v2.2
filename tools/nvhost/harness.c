/* harness.c -- runs NVHost on a Linux PC (32-bit, no libc) with a
 * simulated GeForce GTX 1080 on the PCI bus, so DriverEntry and the WDDM
 * start-up sequence can be exercised without the card.
 *
 *   ./nvhost-harness nvlddmkm.sys [full] [trace]
 */
#include "../../apps/nvhost/nh.h"
extern nh_image_t nh_driver_image;

static int sys(int n, int a, int b, int c, int d, int e, int f)
{
    int r;
    __asm__ volatile("push %%ebp\n mov %7, %%ebp\n int $0x80\n pop %%ebp"
                     : "=a"(r) : "a"(n), "b"(a), "c"(b), "d"(c), "S"(d), "D"(e), "g"(f) : "memory");
    return r;
}
#define SYS_exit 1
#define SYS_read 3
#define SYS_write 4
#define SYS_open 5
#define SYS_close 6
#define SYS_lseek 19
#define SYS_mmap2 192
#define SYS_clock_gettime 265
#define SYS_set_thread_area 243

static void wr(const char *s) { sys(SYS_write, 1, (int)s, (int)nh_strlen(s), 0, 0, 0); }

/* ---- memory: a bump allocator over a big reservation ---------------------- */
static u8 *heap, *heap_end, *heap_cur;
void *plat_alloc(u32 n)
{
    if (!heap) {
        u32 sz = 1400u * 1024 * 1024;
        heap = (u8 *)sys(SYS_mmap2, 0, (int)sz, 7, 0x22 | 0x4000 /* PRIVATE|ANON|NORESERVE */, -1, 0);
        if ((u32)heap > 0xFFFFF000u) { wr("mmap failed\n"); sys(SYS_exit, 1, 0, 0, 0, 0, 0); }
        heap_cur = heap; heap_end = heap + sz;
    }
    n = (n + 15) & ~15u;
    if (heap_cur + n > heap_end) return NULL;
    void *p = heap_cur; heap_cur += n;
    return p;
}
void plat_free(void *p) { (void)p; }
void plat_out(const char *line) { wr(line); wr("\n"); }
u32 plat_ms(void) { u32 ts[2]; sys(SYS_clock_gettime, 1, (int)ts, 0, 0, 0, 0); return ts[0] * 1000u + ts[1] / 1000000u; }
void plat_relax(void) {}

int plat_file_size(const char *name, u32 *size)
{
    int fd = sys(SYS_open, (int)name, 0, 0, 0, 0, 0);
    if (fd < 0) return -1;
    *size = (u32)sys(SYS_lseek, fd, 0, 2, 0, 0, 0);
    sys(SYS_close, fd, 0, 0, 0, 0, 0);
    return 0;
}
int plat_read_at(const char *name, u32 off, void *buf, u32 len)
{
    int fd = sys(SYS_open, (int)name, 0, 0, 0, 0, 0);
    if (fd < 0) return -1;
    sys(SYS_lseek, fd, (int)off, 0, 0, 0, 0);
    u32 got = 0;
    while (got < len) { int r = sys(SYS_read, fd, (int)((u8 *)buf + got), (int)(len - got), 0, 0, 0); if (r <= 0) break; got += (u32)r; }
    sys(SYS_close, fd, 0, 0, 0, 0, 0);
    return (int)got;
}
int plat_save(const char *name, const void *buf, u32 len)
{
    const char *base = name; for (const char *p = name; *p; p++) if (*p == '/') base = p + 1;
    char path[128]; nh_snprintf(path, sizeof path, "out-%s", base);
    int fd = sys(SYS_open, (int)path, 01 | 0100 | 01000, 0644, 0, 0, 0);
    if (fd < 0) return -1;
    sys(SYS_write, fd, (int)buf, (int)len, 0, 0, 0);
    sys(SYS_close, fd, 0, 0, 0, 0, 0);
    return (int)len;
}
int plat_net_range(const char *url, u32 start, void *buf, u32 cap, u32 *got, u32 *total, char *status, int smax)
{ (void)url; (void)start; (void)buf; (void)cap; (void)got; (void)total; nh_strcpy0(status, "no network in the harness", (u32)smax); return -1; }

/* ---- the simulated machine -------------------------------------------------- */
static u32 gpu_cfg[1024], bridge_cfg[64];
static u32 bar_mask[6];
static u8 *bar_mem[6], *bar_trap[6];
static u32 bar_trap_size[6];
static int mmio_log_left = 400;
static int sim_on = 1;
static void sim_init(void)
{
    gpu_cfg[0] = 0x1B8010DEu;
    gpu_cfg[1] = 0x00100007u;            /* status: capabilities list */
    gpu_cfg[2] = 0x030000A1u;
    gpu_cfg[3] = 0x00800000u;            /* multifunction (HDMI audio at .1) */
    gpu_cfg[4] = 0xF6000000u;            bar_mask[0] = ~(16u * 1024 * 1024 - 1);
    gpu_cfg[5] = 0xE000000Cu;            bar_mask[1] = ~(256u * 1024 * 1024 - 1);
    gpu_cfg[6] = 0x00000000u;            bar_mask[2] = 0xFFFFFFFFu;
    gpu_cfg[7] = 0xF000000Cu;            bar_mask[3] = ~(32u * 1024 * 1024 - 1);
    gpu_cfg[8] = 0x00000000u;            bar_mask[4] = 0xFFFFFFFFu;
    gpu_cfg[9] = 0x0000E001u;            bar_mask[5] = ~127u;
    gpu_cfg[11] = 0x37331462u;           /* subsystem: MSI GTX 1080 */
    gpu_cfg[13] = 0x60;                  /* capabilities pointer */
    gpu_cfg[15] = 0x0000010Bu;           /* IRQ 11, pin A */
    gpu_cfg[0x60 / 4] = 0x00036801u;     /* PM cap -> 0x68 */
    gpu_cfg[0x68 / 4] = 0x00807805u;     /* MSI cap -> 0x78 */
    gpu_cfg[0x78 / 4] = 0x00020010u;     /* PCIe cap, end */
    bridge_cfg[0] = 0x19018086u; bridge_cfg[2] = 0x06040000u; bridge_cfg[3] = 0x00010000u;
    bridge_cfg[6] = 0x00010100u;         /* primary 0, secondary 1, subordinate 1 */
}
u32 plat_pci_read(int bus, int dev, int fn, int off)
{
    if (!sim_on) return 0xFFFFFFFFu;
    if (bus == 1 && dev == 0 && fn == 0) {
        int i = off / 4;
        if (i >= 4 && i <= 9 && gpu_cfg[i] == 0xFFFFFFFFu) return bar_mask[i - 4] | (i == 9 ? 1 : (i == 5 || i == 7) ? 0xC : 0);
        return gpu_cfg[i & 1023];
    }
    if (bus == 0 && dev == 1 && fn == 0) return bridge_cfg[(off / 4) & 63];
    if (bus == 0 && dev == 0 && fn == 0) return off == 0 ? 0x29C08086u : off == 8 ? 0x06000000u : 0;
    return 0xFFFFFFFFu;
}
void plat_pci_write(int bus, int dev, int fn, int off, u32 v)
{
    if (bus == 1 && dev == 0 && fn == 0) {
        int i = off / 4;
        if (i == 4 && v != 0xFFFFFFFFu) v = (v & bar_mask[0]);
        gpu_cfg[i & 1023] = v;
    }
}
u32 plat_port_in(u16 port, int size) { (void)size; (void)port; return 0xFFFFFFFFu; }
void plat_port_out(u16 port, u32 v, int size) { (void)port; (void)v; (void)size; }
void *plat_map_phys(u64 phys, u32 len)
{
    static const u64 base[6] = { 0xF6000000u, 0xE0000000u, 0, 0xF0000000u, 0, 0 };
    static const u32 size[6] = { 16u << 20, 256u << 20, 0, 32u << 20, 0, 0 };
    for (int b = 0; b < 6; b++) if (size[b] && phys >= base[b] && phys + len <= base[b] + size[b]) {
        if (!bar_mem[b]) {
            bar_mem[b] = (u8 *)sys(SYS_mmap2, 0, (int)size[b], 3, 0x22 | 0x4000, -1, 0);
            if (b == 0) {
                *(u32 *)(bar_mem[0] + 0x000000) = 0x134000A1u;   /* PMC_BOOT_0: GP104 A1 */
                *(u32 *)(bar_mem[0] + 0x000A00) = 0x134000A1u;   /* PMC_BOOT_42 */
                /* every BAR0 access traps, so the harness sees the register traffic */
                bar_trap[0] = (u8 *)sys(SYS_mmap2, 0, (int)size[0], 0, 0x22 | 0x4000, -1, 0);
                bar_trap_size[0] = size[0];
            }
        }
        if (bar_trap[b]) return bar_trap[b] + (u32)(phys - base[b]);
        return bar_mem[b] + (u32)(phys - base[b]);
    }
    return NULL;
}
u64 plat_virt_to_phys(const void *va) { return (u32)va; }
u32 plat_ram_top(void) { return 0x40000000u; }

struct user_desc { u32 entry, base, limit, flags; };
int plat_set_fs(void *base)
{
    struct user_desc d = { 0xFFFFFFFFu, (u32)base, 0xFFFFF, 0x51 };
    if (sys(SYS_set_thread_area, (int)&d, 0, 0, 0, 0, 0) < 0) return 0;
    u32 sel = d.entry * 8 + 3;
    __asm__ volatile("movw %w0, %%fs" :: "r"(sel));
    return 1;
}

/* ---- ring-0 instructions: the driver runs in ring 0 on PicoOS; here it
 * runs in ring 3, so privileged instructions fault and get emulated ---- */
enum { R_GS, R_FS, R_ES, R_DS, R_EDI, R_ESI, R_EBP, R_ESP, R_EBX, R_EDX, R_ECX, R_EAX, R_TRAPNO, R_ERR, R_EIP, R_CS, R_EFL, R_UESP, R_SS };
static u32 *reg_by_num(u32 *g, int r)
{
    static const int map[8] = { R_EAX, R_ECX, R_EDX, R_EBX, R_ESP, R_EBP, R_ESI, R_EDI };
    return &g[map[r & 7]];
}
static int emulated;
static u8 *reg8(u32 *g, int r) { static const int map[4] = { R_EAX, R_ECX, R_EDX, R_EBX }; return (u8 *)&g[map[r & 3]] + ((r & 4) ? 1 : 0); }
/* length of a ModRM memory operand (after the ModRM byte itself) */
static int modrm_extra(const u8 *m)
{
    int mod = m[0] >> 6, rm = m[0] & 7, n = 0;
    if (mod == 3) return 0;
    if (rm == 4) { n++; if (mod == 0 && (m[1] & 7) == 5) n += 4; }
    else if (mod == 0 && rm == 5) n += 4;
    if (mod == 1) n += 1; else if (mod == 2) n += 4;
    return n;
}
static int mmio_access(u32 *g, u8 *ip, u32 addr)
{
    int b = -1;
    for (int i = 0; i < 6; i++) if (bar_trap[i] && addr >= (u32)bar_trap[i] && addr < (u32)bar_trap[i] + bar_trap_size[i]) b = i;
    if (b < 0) return 0;
    u32 off = addr - (u32)bar_trap[b];
    u8 *mem = bar_mem[b] + off;
    if (b == 0 && off >= 0x88000 && off < 0x89000) mem = (u8 *)gpu_cfg + (off - 0x88000);   /* NV_PCFG mirror */
    u8 *p = ip; int o16 = 0;
    if (*p == 0x66) { o16 = 1; p++; }
    int len = 0, w = 0, size = o16 ? 2 : 4; u32 val = 0;
    if (p[0] == 0x8B || p[0] == 0x8A) {
        size = p[0] == 0x8A ? 1 : size;
        val = size == 1 ? *mem : size == 2 ? *(u16 *)mem : *(u32 *)mem;
        int r = (p[1] >> 3) & 7;
        if (size == 1) *reg8(g, r) = (u8)val; else if (size == 2) *(u16 *)reg_by_num(g, r) = (u16)val; else *reg_by_num(g, r) = val;
        len = 2 + modrm_extra(p + 1);
    } else if (p[0] == 0x89 || p[0] == 0x88) {
        size = p[0] == 0x88 ? 1 : size; w = 1;
        int r = (p[1] >> 3) & 7;
        val = size == 1 ? *reg8(g, r) : *reg_by_num(g, r);
        if (size == 1) *mem = (u8)val; else if (size == 2) *(u16 *)mem = (u16)val; else *(u32 *)mem = val;
        len = 2 + modrm_extra(p + 1);
    } else if (p[0] == 0xC7 || p[0] == 0xC6) {
        size = p[0] == 0xC6 ? 1 : size; w = 1;
        int ml = 2 + modrm_extra(p + 1);
        val = size == 1 ? p[ml] : size == 2 ? *(u16 *)(p + ml) : *(u32 *)(p + ml);
        if (size == 1) *mem = (u8)val; else if (size == 2) *(u16 *)mem = (u16)val; else *(u32 *)mem = val;
        len = ml + size;
    } else if (p[0] == 0x0F && (p[1] == 0xB6 || p[1] == 0xB7)) {
        size = p[1] == 0xB6 ? 1 : 2;
        val = size == 1 ? *mem : *(u16 *)mem;
        *reg_by_num(g, (p[2] >> 3) & 7) = val;
        len = 3 + modrm_extra(p + 2);
    } else if (p[0] == 0xA1) { size = 4; val = *(u32 *)mem; g[R_EAX] = val; len = 5; }
    else if (p[0] == 0xA3) { size = 4; w = 1; val = g[R_EAX]; *(u32 *)mem = val; len = 5; }
    else {
        nh_log("!! harness: GPU register access by an instruction the harness cannot decode: %02x %02x %02x %02x at rva %x (BAR%d+%x)", p[0], p[1], p[2], p[3], (u32)ip - (u32)nh_driver_image.base, b, off);
        nh_abort("harness MMIO decoder needs another instruction");
    }
    if (mmio_log_left > 0) { mmio_log_left--; nh_log("  [mmio] %s BAR%d+%06x %s %08x (%d bytes) at rva %x", w ? "write" : "read ", b, off, w ? "<-" : "->", val, size, (u32)ip - (u32)nh_driver_image.base); }
    g[R_EIP] += (u32)(len + o16);
    return 1;
}
static void on_fault(int sig, void *info, u8 *uc)
{
    u32 *g = (u32 *)(uc + 20);
    u8 *ip = (u8 *)g[R_EIP];
    if (sig == 11 && mmio_access(g, ip, ((u32 *)info)[3])) return;
    int len = 0, opsz16 = 0;
    char what[48] = "";
    if (ip[0] == 0x66) { opsz16 = 1; ip++; len++; }
    if (ip[0] == 0x0F && ip[1] == 0x20) {          /* mov r32, crN */
        int cr = (ip[2] >> 3) & 7;
        *reg_by_num(g, ip[2]) = cr == 0 ? 0x80050033u : cr == 4 ? 0x000406E9u : 0;
        len += 3; nh_snprintf(what, sizeof what, "mov from cr%d", cr);
    } else if (ip[0] == 0x0F && ip[1] == 0x22) { len += 3; nh_snprintf(what, sizeof what, "mov to cr%d", (ip[2] >> 3) & 7); }
    else if (ip[0] == 0x0F && ip[1] == 0x32) { g[R_EAX] = 0; g[R_EDX] = 0; len += 2; nh_snprintf(what, sizeof what, "rdmsr 0x%x", g[R_ECX]); }
    else if (ip[0] == 0x0F && ip[1] == 0x30) { len += 2; nh_snprintf(what, sizeof what, "wrmsr 0x%x", g[R_ECX]); }
    else if (ip[0] == 0x0F && (ip[1] == 0x09 || ip[1] == 0x08)) { len += 2; nh_strcpy0(what, "wbinvd", sizeof what); }
    else if (ip[0] == 0xFA || ip[0] == 0xFB || ip[0] == 0xF4) { len += 1; nh_strcpy0(what, ip[0] == 0xFA ? "cli" : ip[0] == 0xFB ? "sti" : "hlt", sizeof what); }
    else if (ip[0] == 0xEC || ip[0] == 0xED) { g[R_EAX] = ip[0] == 0xEC ? (g[R_EAX] | 0xFF) : opsz16 ? (g[R_EAX] | 0xFFFF) : 0xFFFFFFFFu; len += 1; nh_snprintf(what, sizeof what, "in dx=%x", g[R_EDX] & 0xFFFF); }
    else if (ip[0] == 0xE4 || ip[0] == 0xE5) { g[R_EAX] = 0xFFFFFFFFu; len += 2; nh_snprintf(what, sizeof what, "in %x", ip[1]); }
    else if (ip[0] == 0xEE || ip[0] == 0xEF) { len += 1; nh_snprintf(what, sizeof what, "out dx=%x", g[R_EDX] & 0xFFFF); }
    else if (ip[0] == 0xE6 || ip[0] == 0xE7) { len += 2; nh_snprintf(what, sizeof what, "out %x", ip[1]); }
    else {
        nh_log("!! harness: fault %d at %p (driver rva %x), bytes %02x %02x %02x %02x, cr2-ish access", sig, ip, (u32)ip - (u32)nh_driver_image.base, ip[0], ip[1], ip[2], ip[3]);
        nh_abort("the driver crashed (access fault) in the harness");
    }
    if (emulated++ < 40) nh_log("  [ring0] %s at rva %x", what, (u32)ip - (u32)nh_driver_image.base);
    g[R_EIP] += (u32)len;
}
__asm__(".text\nsig_restorer:\n  movl $173, %eax\n  int $0x80\n");
extern void sig_restorer(void);
static void install_fault_handler(void)
{
    struct { void *h; u32 flags; void *restorer; u32 mask[2]; } sa = { (void *)on_fault, 0x04000004u | 0x40000000u /* SIGINFO|RESTORER|NODEFER */, (void *)sig_restorer, { 0, 0 } };
    sys(174, 11, (int)&sa, 0, 8, 0, 0);    /* SIGSEGV */
    sys(174, 4, (int)&sa, 0, 8, 0, 0);     /* SIGILL  */
    sys(174, 7, (int)&sa, 0, 8, 0, 0);     /* SIGBUS  */
}

extern void nh_set_full(int f);
extern int nt_trace;

int harness_main(int argc, char **argv)
{
    if (argc < 2) { wr("usage: nvhost-harness nvlddmkm.sys [full] [trace] [nogpu]\n"); return 2; }
    for (int i = 2; i < argc; i++) {
        if (!nh_strcmp(argv[i], "full")) nh_set_full(1);
        if (!nh_strcmp(argv[i], "trace")) nt_trace = 1;
        if (!nh_strcmp(argv[i], "nogpu")) sim_on = 0;
    }
    sim_init();
    install_fault_handler();
    nh_gpu.simulated = 1;
    u32 sz; u8 *buf; char err[128];
    if (nh_load_driver(argv[1], &buf, &sz, err, sizeof err) < 0) { nh_log("!! %s", err); return 1; }
    for (int i = 2; i < argc; i++) if (!nh_strcmp(argv[i], "extract")) { plat_save("nvlddmkm.sys", buf, sz); return 0; }
    int r = nh_run(buf, sz);
    return r < 0 ? 1 : 0;
}

__asm__(".text\n.globl _start\n_start:\n"
        "  movl (%esp), %eax\n  leal 4(%esp), %ecx\n  andl $-16, %esp\n"
        "  pushl %ecx\n  pushl %eax\n  call harness_main\n"
        "  movl %eax, %ebx\n  movl $1, %eax\n  int $0x80\n");
