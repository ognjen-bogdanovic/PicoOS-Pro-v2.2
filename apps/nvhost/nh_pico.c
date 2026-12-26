/* nh_pico.c -- NVHost as a PicoOS program: the platform functions and the
 * window.  Everything here is PicoOS's own code; the only foreign piece is
 * the NVIDIA driver the user downloads, which NVHost loads at run time.
 */
#include "../picoapp.h"
#include "nh.h"

extern void nh_set_full(int f);

/* ------------------------------------------------------------ platform -- */
void *plat_alloc(u32 n)
{
    u8 *p = api->malloc(n + 32);
    if (!p) return NULL;
    u32 a = ((u32)p + 8 + 15) & ~15u;
    ((u32 *)a)[-1] = (u32)p;
    ((u32 *)a)[-2] = 0x4E564831u;               /* "NVH1" */
    return (void *)a;
}
void plat_free(void *p)
{
    if (!p) return;
    u32 *q = p;
    if (q[-2] != 0x4E564831u) return;           /* not ours: leave it */
    q[-2] = 0;
    api->free((void *)q[-1]);
}
u32 plat_ms(void) { return api->ms(); }
int plat_file_size(const char *name, u32 *size) { return api->fs_size(name, size) < 0 ? -1 : 0; }
int plat_read_at(const char *name, u32 off, void *buf, u32 len)
{
    u32 got = 0;
    while (got < len) {
        u32 n = len - got > (4u << 20) ? (4u << 20) : len - got;
        int r = api->fs_read_at(name, off + got, (char *)buf + got, n);
        if (r <= 0) break;
        got += (u32)r;
        if ((u32)r < n) break;
    }
    return got ? (int)got : -1;
}
int plat_save(const char *name, const void *buf, u32 len) { return api->fs_write(name, buf, len); }

static inline u32 irq_off(void) { u32 f; __asm__ volatile("pushfl; popl %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void irq_on(u32 f) { if (f & 0x200) __asm__ volatile("sti" ::: "memory"); }
static inline void outl(u16 p, u32 v) { __asm__ volatile("outl %0, %1" :: "a"(v), "Nd"(p)); }
static inline u32 inl(u16 p) { u32 v; __asm__ volatile("inl %1, %0" : "=a"(v) : "Nd"(p)); return v; }
u32 plat_pci_read(int bus, int dev, int fn, int off)
{
    if (off >= 256) return 0xFFFFFFFFu;
    u32 f = irq_off();
    outl(0xCF8, 0x80000000u | (u32)bus << 16 | (u32)dev << 11 | (u32)fn << 8 | (u32)(off & 0xFC));
    u32 v = inl(0xCFC);
    irq_on(f);
    return v;
}
void plat_pci_write(int bus, int dev, int fn, int off, u32 v)
{
    if (off >= 256) return;
    u32 f = irq_off();
    outl(0xCF8, 0x80000000u | (u32)bus << 16 | (u32)dev << 11 | (u32)fn << 8 | (u32)(off & 0xFC));
    outl(0xCFC, v);
    irq_on(f);
}
u32 plat_port_in(u16 port, int size)
{
    u32 v;
    if (size == 1) { u8 b; __asm__ volatile("inb %1, %0" : "=a"(b) : "Nd"(port)); v = b; }
    else if (size == 2) { u16 w; __asm__ volatile("inw %1, %0" : "=a"(w) : "Nd"(port)); v = w; }
    else v = inl(port);
    return v;
}
void plat_port_out(u16 port, u32 v, int size)
{
    if (size == 1) __asm__ volatile("outb %b0, %1" :: "a"(v), "Nd"(port));
    else if (size == 2) __asm__ volatile("outw %w0, %1" :: "a"(v), "Nd"(port));
    else outl(port, v);
}
/* PicoOS runs without paging: physical and virtual addresses are the same */
void *plat_map_phys(u64 phys, u32 len)
{
    if (phys + len > 0x100000000ull || phys + len < phys) return NULL;
    return (void *)(u32)phys;
}
u64 plat_virt_to_phys(const void *va) { return (u32)va; }
u32 plat_ram_top(void)
{
    pico_mem_t m;
    api->meminfo(&m);
    return 0x00100000u + m.total;
}
int plat_set_fs(void *base)
{
    if (api->version < 29 || !api->tls_segment) return 0;
    int sel = api->tls_segment((u32)base);
    if (!sel) return 0;
    __asm__ volatile("movw %w0, %%fs" :: "r"(sel));
    return 1;
}
int plat_net_range(const char *url, u32 start, void *buf, u32 cap, u32 *got, u32 *total, char *status, int smax)
{
    (void)url; (void)start; (void)buf; (void)cap; (void)got; (void)total;
    nh_strcpy0(status, "not used", (u32)smax);
    return -1;
}

/* ------------------------------------------------------------ window -- */
static u8 *fb; static int FW, FH, fcap;
#define CUBE(r, g, b) (80 + ((r) * 6 + (g)) * 4 + (b))
#define GREY(n) (176 + (n))
enum {
    C_BG = GREY(22), C_PANEL = 15, C_LINE = GREY(17), C_TEXT = 0, C_DIM = GREY(9),
    C_HEAD = CUBE(0, 1, 2), C_ACC = CUBE(0, 3, 3), C_ACC2 = CUBE(0, 2, 3), C_OK = CUBE(0, 4, 1),
    C_BAD = CUBE(3, 0, 0), C_WARN = CUBE(3, 3, 0), C_NV = CUBE(2, 5, 0), C_WHITE = 15
};
static void rect(int x, int y, int w, int h, int c)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > FW) w = FW - x;
    if (y + h > FH) h = FH - y;
    if (w <= 0 || h <= 0) return;
    for (int j = 0; j < h; j++) nh_memset(fb + (y + j) * FW + x, c, (u32)w);
}
static void frame(int x, int y, int w, int h, int c) { rect(x, y, w, 1, c); rect(x, y + h - 1, w, 1, c); rect(x, y, 1, h, c); rect(x + w - 1, y, 1, h, c); }
static int text(int x, int y, const char *s, int fg, int maxw)
{
    int x0 = x;
    for (; *s; s++) {
        if (maxw > 0 && x - x0 + 8 > maxw) break;
        const u8 *g = api->glyph_rows((u8)*s);
        if (g && x >= 0 && x + 8 <= FW)
            for (int r = 0; r < 16; r++) {
                if (y + r < 0 || y + r >= FH) continue;
                u8 b = g[r], *d = fb + (y + r) * FW + x;
                for (int k = 0; k < 8; k++) if (b & (0x80 >> k)) d[k] = (u8)fg;
            }
        x += 8;
    }
    return x - x0;
}
typedef struct { int x, y, w, h; } box_t;
static int inside(box_t b, int x, int y) { return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h; }
static int mx, my, mb;
static void button(box_t b, const char *label, int enabled, int primary)
{
    int hot = enabled && inside(b, mx, my);
    int bg = !enabled ? GREY(19) : primary ? (hot ? C_ACC : C_ACC2) : (hot ? GREY(20) : C_PANEL);
    rect(b.x, b.y, b.w, b.h, bg);
    frame(b.x, b.y, b.w, b.h, primary && enabled ? C_HEAD : C_LINE);
    int tw = (int)nh_strlen(label) * 8;
    text(b.x + (b.w - tw) / 2, b.y + (b.h - 16) / 2, label, !enabled ? C_DIM : primary ? C_WHITE : C_TEXT, 0);
}

/* the log, as lines */
#define LMAX 3000
#define LW 160
static char (*lines)[LW];
static int nlines, scroll_back;
void plat_out(const char *line)
{
    if (!lines) return;
    if (!nh_strnicmp(line, "  registry ", 11) || !nh_strnicmp(line, "  IoOpenDeviceRegistryKey", 25)) return;   /* file only */
    /* long lines wrap at LW-1 characters */
    do {
        if (nlines == LMAX) { nh_memmove(lines[0], lines[1], (LMAX - 1) * LW); nlines--; }
        nh_strcpy0(lines[nlines++], line, LW);
        u32 n = nh_strlen(line);
        line += n > LW - 1 ? LW - 1 : n;
    } while (*line);
}

static char drv_file[200];
static int busy, ran, armed_full, quit;
static u32 armed_at;
static char note[200];
static box_t b_safe, b_full, b_scan, b_copy, b_close;
static const char *pkg_url = "https://us.download.nvidia.com/Windows/391.35/391.35-desktop-win10-32bit-international-whql.exe";

static void draw(void)
{
    rect(0, 0, FW, FH, C_BG);
    rect(0, 0, FW, 34, C_HEAD);
    rect(0, 34, FW, 3, C_NV);
    text(12, 9, "NVHost - runs NVIDIA's own GeForce driver on PicoOS (experimental)", C_WHITE, FW - 24);
    int y = 46;
    rect(10, y, FW - 20, 92, C_PANEL); frame(10, y, FW - 20, 92, C_LINE);
    char t[220];
    if (nh_gpu.present)
        nh_snprintf(t, sizeof t, "Graphics card: NVIDIA %04x:%04x at PCI %d:%d.%d%s", nh_gpu.vendor, nh_gpu.device, nh_gpu.bus, nh_gpu.dev, nh_gpu.fn,
                    nh_gpu.device == 0x1B80 ? "  (GeForce GTX 1080)" : "");
    else nh_strcpy0(t, "Graphics card: no NVIDIA GeForce found on the PCI bus", sizeof t);
    text(20, y + 8, t, nh_gpu.present ? C_OK : C_WARN, FW - 40);
    if (drv_file[0]) nh_snprintf(t, sizeof t, "Driver: %s", drv_file);
    else nh_strcpy0(t, "Driver: not found yet - download NVIDIA's package (link below) and press Rescan", sizeof t);
    text(20, y + 28, t, drv_file[0] ? C_TEXT : C_BAD, FW - 40);
    text(20, y + 48, "Package: 391.35 for Windows 10 32-bit (NVIDIA's last 32-bit driver, supports GTX 1080)", C_DIM, FW - 40);
    text(20, y + 68, pkg_url, C_ACC2, FW - 40);

    y += 102;
    int x = 10;
    b_safe = (box_t){ x, y, 112, 30 }; x += 112 + 8;
    b_full = (box_t){ x, y, 152, 30 }; x += 152 + 8;
    b_scan = (box_t){ x, y, 72, 30 }; x += 72 + 8;
    b_copy = (box_t){ x, y, 96, 30 }; x += 96 + 8;
    b_close = (box_t){ FW - 10 - 72, y, 72, 30 };
    if (b_close.x < x) b_close.x = x;
    int can = drv_file[0] && !busy && !ran;
    button(b_safe, "Safe test", can, 1);
    button(b_full, armed_full ? "Again: START" : "Start GPU", can && nh_gpu.present, 0);
    button(b_scan, "Rescan", !busy, 0);
    button(b_copy, "Copy link", !busy && api->version >= 33 && api->clip_set, 0);
    button(b_close, "Close", !busy, 0);
    y += 38;
    /* the note, wrapped over at most two lines at word boundaries */
    if (note[0]) {
        int per = (FW - 24) / 8, n = (int)nh_strlen(note);
        char l1[220];
        if (n <= per) text(12, y, note, busy ? C_WARN : C_TEXT, FW - 24);
        else {
            int cut = per; while (cut > per / 2 && note[cut] != ' ') cut--;
            nh_memcpy(l1, note, (u32)cut); l1[cut] = 0;
            text(12, y, l1, busy ? C_WARN : C_TEXT, FW - 24);
            text(12, y + 16, note + cut + (note[cut] == ' '), busy ? C_WARN : C_TEXT, FW - 24);
        }
    }
    y += 38;
    int lh = FH - y - 10;
    rect(10, y, FW - 20, lh, 0); frame(10, y, FW - 20, lh, C_LINE);
    int rows = (lh - 8) / 16;
    int last = nlines - scroll_back;
    int first = last - rows; if (first < 0) first = 0;
    for (int i = first, r = 0; i < last; i++, r++) {
        const char *s = lines[i];
        int c = GREY(20);
        if (s[0] == '=' && s[1] == '=') c = C_NV;
        else if (s[0] == '!' && s[1] == '!') c = CUBE(5, 2, 1);
        else if (!nh_strnicmp(s, "result", 6) || !nh_strnicmp(s, "reason", 6)) c = C_WHITE;
        text(16, y + 4 + r * 16, s, c, FW - 32);
    }
}

static u32 last_draw;
static void show(void)
{
    int w = 640, h = 480;
    api->gfx_size(&w, &h);
    if (w < 480) w = 480;
    if (h < 320) h = 320;
    if (w * h > fcap) { if (fb) api->free(fb); fcap = w * h; fb = api->malloc((u32)fcap); if (!fb) { fcap = 0; return; } }
    FW = w; FH = h;
    draw();
    api->blit(fb, FW, FH);
    last_draw = api->ms();
}
void plat_relax(void)
{
    static u32 last;
    u32 now = api->ms();
    if (now - last < 25) return;
    last = now;
    if (busy && now - last_draw >= 200) {
        int x = mx, y = my, b = 0;
        if (api->mouse_px(&x, &y, &b)) { mx = x; my = y; mb = b; }
        show();
    }
    api->sleep(1);
}

static int ends_with(const char *s, const char *e)
{
    u32 a = nh_strlen(s), b = nh_strlen(e);
    return a >= b && !nh_stricmp(s + a - b, e);
}
static int contains(const char *s, const char *w)
{
    u32 n = nh_strlen(w);
    for (; *s; s++) if (!nh_strnicmp(s, w, n)) return 1;
    return 0;
}
static void find_driver(void)
{
    char nm[200], best[200] = "";
    int rank = 0;
    for (int i = 0; api->fs_name(i, nm, sizeof nm); i++) {
        int r = 0;
        if (ends_with(nm, "nvlddmkm.sys")) r = 3;
        else if (ends_with(nm, "nvlddmkm.sy_")) r = 2;
        else if (ends_with(nm, ".exe") && contains(nm, "391.35") && contains(nm, "32bit")) r = 1;
        if (r > rank) { rank = r; nh_strcpy0(best, nm, sizeof best); }
    }
    nh_strcpy0(drv_file, best, sizeof drv_file);
}

static void run(int full)
{
    busy = 1; ran = 1;
    nh_strcpy0(note, full ? "Running the NVIDIA driver with the card... (the screen may flicker or go dark)" : "Safe test running: loading and starting the driver without touching the card...", sizeof note);
    show();
    u8 *drv; u32 len; char err[160];
    nh_log("NVHost: driver file %s", drv_file);
    if (nh_load_driver(drv_file, &drv, &len, err, sizeof err) < 0) {
        nh_log("!! %s", err);
        nh_strcpy0(note, err, sizeof note);
        busy = 0;
        ran = 0;
        return;
    }
    nh_set_full(full);
    int r = nh_run(drv, len);
    busy = 0;
    if (r < 0) nh_snprintf(note, sizeof note, "Stopped after stage %d of 9 - the log is saved as Downloads/nvhost-log.txt", nh_stage);
    else nh_snprintf(note, sizeof note, "Reached stage %d of 9 - log saved as Downloads/nvhost-log.txt. %s", nh_stage, full ? "Restart the PC before using the card again." : "Close and reopen NVHost for another run.");
}

static void click(int x, int y)
{
    int can = drv_file[0] && !busy && !ran;
    if (inside(b_close, x, y) && !busy) { quit = 1; return; }
    if (inside(b_scan, x, y) && !busy) { find_driver(); if (!nh_gpu.present) nh_gpu_find(); nh_strcpy0(note, drv_file[0] ? "Driver package found." : "No driver package in the storage yet.", sizeof note); return; }
    if (inside(b_copy, x, y) && api->version >= 33 && api->clip_set) {
        api->clip_set(CLIP_TEXT, pkg_url, (int)nh_strlen(pkg_url));
        nh_strcpy0(note, "Link copied: paste it in Download Manager (Ctrl+V), then press Rescan here.", sizeof note);
        return;
    }
    if (inside(b_safe, x, y) && can) { armed_full = 0; run(0); return; }
    if (inside(b_full, x, y) && can && nh_gpu.present) {
        if (!armed_full) {
            armed_full = 1; armed_at = api->ms();
            nh_strcpy0(note, "Start GPU hands the card to NVIDIA's driver. The picture may go away until a restart. Click again to start.", sizeof note);
        } else { armed_full = 0; run(1); }
    }
}

static int g_argc; static char **g_argv;
static void real_main(void)
{
    lines = api->malloc(LMAX * LW);
    if (!lines) return;
    if (!api->gfx_mode(1)) return;
    api->cursor(0);
    nh_log("NVHost 1.0 - a from-scratch NT + WDDM host for NVIDIA's 32-bit GeForce driver");
    nh_gpu_find();
    if (g_argc >= 2 && g_argv[1] && g_argv[1][0]) nh_strcpy0(drv_file, g_argv[1], sizeof drv_file);
    else find_driver();
    if (!drv_file[0]) nh_log("No NVIDIA driver package found. Download it with Download Manager: %s", pkg_url);
    nh_strcpy0(note, "Safe test: loads the driver, runs DriverEntry and finds the card. Start GPU: lets the driver start the card.", sizeof note);
    int prev_b = 0;
    while (!quit) {
        int x = mx, y = my, b = 0;
        if (api->mouse_px(&x, &y, &b)) { mx = x; my = y; mb = b; }
        if ((mb & 1) && !(prev_b & 1)) click(mx, my);
        prev_b = mb;
        int wh = api->mouse_wheel ? api->mouse_wheel() : 0;
        if (wh) { scroll_back += wh > 0 ? 3 : -3; if (scroll_back < 0) scroll_back = 0; if (scroll_back > nlines) scroll_back = nlines; }
        for (int k; (k = api->poll()) > 0; ) {
            if (k == 27 && !busy) { api->cursor(1); return; }
            if (k == 's' || k == 'S') { if (drv_file[0] && !ran) run(0); }
        }
        if (armed_full && api->ms() - armed_at > 6000) armed_full = 0;
        show();
        api->sleep(30);
    }
}

extern void nh_call_on_stack(void *top, void (*fn)(void));
__asm__(".text\n.globl nh_call_on_stack\nnh_call_on_stack:\n"
        "  pushl %ebp\n  movl %esp, %ebp\n  pushl %ebx\n  pushl %esi\n  pushl %edi\n"
        "  movl 8(%ebp), %eax\n  movl 12(%ebp), %ecx\n"
        "  movl %eax, %esp\n  andl $-16, %esp\n  call *%ecx\n"
        "  leal -12(%ebp), %esp\n  popl %edi\n  popl %esi\n  popl %ebx\n  popl %ebp\n  ret\n");

int app_main(int argc, char **argv)
{
    g_argc = argc; g_argv = argv;
    if (api->version < 31 || !api->tls_segment || !api->fs_read_at) {
        api->puts("NVHost needs a newer PicoOS (kernel api 31).\n");
        api->sleep(3000);
        return 1;
    }
    u32 ss = 1024 * 1024;
    u8 *stack = api->malloc(ss);
    if (!stack) return 1;
    nh_call_on_stack(stack + ss - 16, real_main);
    api->free(stack);
    api->cursor(1);
    return 0;
}
