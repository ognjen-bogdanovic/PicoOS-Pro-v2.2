/* gfx.c -- pixels, video modes and fonts, new in 1.0
 *
 * Everything here goes through the VGA BIOS (see vgaintr.S for how a
 * 32-bit kernel calls it), which is the one interface every video card
 * since 1987 promises to honour. Two ways to draw:
 *
 *   - BIOS boot: mode 12h, 640x480 in 16 colours, planar. A pixel is
 *     one bit in each of four planes; writing it is a matter of the
 *     graphics controller's write mode 2 and a per-pixel bit mask.
 *   - UEFI boot: the loader already left us a linear framebuffer, so
 *     there is no mode to switch -- pixels go straight to memory, in
 *     whatever depth the firmware picked, through the console's packer.
 *
 * The same app code draws on both, because the differences stop at this
 * file. Also here: 80x50 text (an 8x8 font), and patching one glyph --
 * the pointing hand the mouse wears -- into whichever font is running.
 */

#include "pico.h"

u32  vga_bios_int10(u32 ax, u32 bx, u32 cx, u32 dx, u32 es, u32 bp);
extern void idt_load(void);

static int gfx;                     /* 1 = the drawing screen is up   */
static int lines = 25;              /* text rows, 25 or 50            */

/* the pointing hand, 8x16. Drawn as a filled silhouette: one finger up,
 * three fingers folded, a thumb to the right, a wrist at the bottom.
 * In 50-line mode every other row is used, which keeps the same shape. */
const u8 hand_glyph[16] = {
    0x18, 0x18, 0x18, 0x18, 0x18, 0x18,
    0x7E, 0x7E, 0x7E, 0x7F, 0x3F, 0x3E,
    0x7C, 0x78, 0x70, 0x60
};

static u32 int10(u32 ax, u32 bx, u32 cx, u32 dx, const void *p)
{
    u32 seg = p ? ((u32)p) >> 4 : 0;
    u32 off = p ? ((u32)p) & 0x0F : 0;
    u32 r;

    /* The trip runs with interrupts off, but the PIC still has whatever
     * was pending latched -- and some video BIOSes switch interrupts on
     * inside the call. In real mode a latched timer tick would vector
     * through the IVT's exception slots into a handler that expects a
     * completely different century. So: interrupts off around the whole
     * thing, every irq masked, and the kernel's IDT and the masks back
     * before anything can fire again. The thunk returns with interrupts
     * still disabled -- that is what makes the window between "the BIOS
     * answered" and "the PIC is whole again" atomic. */
    u32 f = irq_save();
    u16 sfs, sgs;
    __asm__ volatile("movw %%fs, %0; movw %%gs, %1" : "=r"(sfs), "=r"(sgs));
    u8 m1 = inb(0x21), m2 = inb(0xA1);
    outb(0x21, 0xFF);
    outb(0xA1, 0xFF);
    u32 cr0_was;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0_was));
    r = vga_bios_int10(ax, bx, cx, dx, seg, off);
    /* real mode switched paging off (wc.c's identity map): back on */
    if (cr0_was & 0x80000000u) __asm__ volatile("mov %0, %%cr0; jmp 1f; 1:" :: "r"(cr0_was) : "memory");
    /* the thunk pointed the IDTR at the real-mode IVT; the kernel table
     * comes back before any irq can fire (the PIC is still masked) */
    idt_load();
    gdt_reload();
    __asm__ volatile("movw %0, %%fs; movw %1, %%gs" :: "r"(sfs), "r"(sgs));
    outb(0x21, m1);
    outb(0xA1, m2);
    irq_restore(f);
    return r;
}

static int is_fb(void) { return con_driver()[0] == 'f'; }

/* ---- fonts ---------------------------------------------------------- */

/* Writing into the VGA's font memory (plane 2) by hand. The BIOS offers
 * to do this (int 0x10, ax=0x1100), and that call is exactly where two
 * different video BIOSes were observed to derail when called from a
 * protected-mode kernel's trip into real mode -- so the registers are
 * programmed directly instead, which is the same six writes every time
 * and does not depend on firmware at all.
 *
 * Glyph cells are 32 bytes apart in plane 2 no matter how many rows the
 * font actually uses: an 8x8 cell is 8 bytes in a 32-byte slot. */
static u8 seq_read(u8 i) { outb(0x3C4, i); return inb(0x3C5); }
static u8 gc_read(u8 i)  { outb(0x3CE, i); return inb(0x3CF); }

static void font_write(u32 off, const u8 *rows, int n)
{
    u8 s2 = seq_read(2), s4 = seq_read(4);
    u8 g5 = gc_read(5),  g6 = gc_read(6);

    outb(0x3C4, 0x00); outb(0x3C5, 0x01);      /* synchronous reset  */
    outb(0x3C4, 0x02); outb(0x3C5, 0x04);      /* writes go to plane 2 */
    outb(0x3C4, 0x04); outb(0x3C5, 0x06);      /* odd/even off, plain  */
    outb(0x3C4, 0x00); outb(0x3C5, 0x03);      /* reset done         */
    outb(0x3CE, 0x05); outb(0x3CF, 0x00);      /* write mode 0       */
    outb(0x3CE, 0x06); outb(0x3CF, 0x05);      /* a000 mapping, oe off */

    volatile u8 *dst = (volatile u8 *)(0xA0000 + off);
    for (int i = 0; i < n; i++) dst[i] = rows[i];

    outb(0x3C4, 0x00); outb(0x3C5, 0x01);      /* put it all back    */
    outb(0x3C4, 0x02); outb(0x3C5, s2);
    outb(0x3C4, 0x04); outb(0x3C5, s4);
    outb(0x3C4, 0x00); outb(0x3C5, 0x03);
    outb(0x3CE, 0x05); outb(0x3CF, g5);
    outb(0x3CE, 0x06); outb(0x3CF, g6);
}

/* The 8x8 font for 50-line mode, made from the 8x16 one by keeping
 * every other row. Made once, on demand, into a scratch buffer. */
static u8 font8[256][8];          /* 2 KB of bss, reused every switch */
static int font8_ready;

static void font8_build(void)
{
    extern const u8 font8x16[256][16];
    for (int c = 0; c < 256; c++)
        for (int r = 0; r < 8; r++)
            font8[c][r] = font8x16[c][r * 2 + 1];   /* the lower half of */
    font8_ready = 1;                                /* each pair is the  */
}                                                   /* denser one        */

static void load_font8(void)
{
    if (!font8_ready) font8_build();
    for (int c = 0; c < 256; c++)
        font_write((u32)c * 32, font8[c], 8);
}

static void load_font16(void)
{
    extern const u8 font8x16[256][16];
    for (int c = 0; c < 256; c++)
        font_write((u32)c * 32, font8x16[c], 16);
}

/* Patch one character of the font the screen is using. `rows16` is 16
 * bytes (an 8x16 cell); in 50-line mode the top 8 of them are used. */
void gfx_set_glyph(int code, const u8 *rows16)
{
    if (code < 0 || code > 255 || !rows16) return;

    if (is_fb()) {
        con_font_override((u8)code, rows16);
        return;
    }

    font_write((u32)code * 32, rows16, lines == 50 ? 8 : 16);
}

static void hand_upload(void) { gfx_set_glyph(0xFF, hand_glyph); }

/* ---- VBE: 256 colours on a linear frame buffer -----------------------
 *
 * Mode 12h is four-bit planar and 1987. Everything from the mid-nineties
 * on also speaks VBE, and mode 101h is 640x480 with one byte per pixel
 * and 256 colours in a linear frame buffer (the 0x4000 bit in the mode
 * number asks for the linear one). Paging is off and the buffer sits
 * under 4 GB, so the physical address is simply an address.
 *
 * The 256-colour DAC is loaded from the same table a UEFI framebuffer
 * packs with, so the desktop looks identical either way, and programs
 * written against the sixteen CGA colours keep working: the low nibble
 * of every extended index stays the same hue. */
static void memset8(u8 *p, u8 v, u32 n) { for (u32 i = 0; i < n; i++) p[i] = v; }

static int  fb8;                       /* VBE linear 8-bit frame buffer    */
static u8 *fb8_base;
static u32 fb8_pitch;
static int fb8_w = 640, fb8_h = 480;   /* the logical (drawn-on) size      */
static int fb8_pw = 640, fb8_ph = 480; /* the mode's real size             */
static int fb8_rot;                    /* turned picture, see display.c    */

/* Bytes per pixel: 1 = 256 colours through the DAC; 2, 3 or 4 = a direct
 * colour mode (many cards offer their widescreen modes only that way), fed
 * through pk[], the current 256-colour palette packed for that mode. */
static int fb8_bytes = 1;
static u32 pk[256];
static u8  pk_rs, pk_rp, pk_gs, pk_gp, pk_bs, pk_bp;

static u32 pk_one(u32 r, u32 g, u32 b)
{
    return ((r >> (8 - pk_rs)) << pk_rp) | ((g >> (8 - pk_gs)) << pk_gp) |
           ((b >> (8 - pk_bs)) << pk_bp);
}
static void pk_build(const u8 *pal)            /* NULL = the system palette */
{
    for (int i = 0; i < 256; i++) {
        if (pal) pk[i] = pk_one(pal[i * 3], pal[i * 3 + 1], pal[i * 3 + 2]);
        else {
            u32 rgb = con_pal256(i);
            pk[i] = pk_one((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
        }
    }
}
static inline void px_set(u8 *d, u32 v)
{
    if (fb8_bytes == 4) *(u32 *)d = v;
    else if (fb8_bytes == 2) *(u16 *)d = (u16)v;
    else if (fb8_bytes == 3) { d[0] = (u8)v; d[1] = (u8)(v >> 8); d[2] = (u8)(v >> 16); }
    else *d = (u8)v;
}
static inline u32 px_get(const u8 *d)
{
    if (fb8_bytes == 4) return *(const u32 *)d;
    if (fb8_bytes == 2) return *(const u16 *)d;
    if (fb8_bytes == 3) return (u32)d[0] | ((u32)d[1] << 8) | ((u32)d[2] << 16);
    return *d;
}
static inline u32 px_of(int idx) { return fb8_bytes == 1 ? (u32)(idx & 255) : pk[idx & 255]; }

/* where logical pixel (x,y) lives, and the step to (x+1,y) */
static inline u8 *fb8_at(int x, int y)
{
    int px = x, py = y;
    if (fb8_rot == 1)      { px = fb8_pw - 1 - y; py = x; }
    else if (fb8_rot == 2) { px = fb8_pw - 1 - x; py = fb8_ph - 1 - y; }
    else if (fb8_rot == 3) { px = y; py = fb8_ph - 1 - x; }
    return fb8_base + (u32)py * fb8_pitch + (u32)px * (u32)fb8_bytes;
}
static inline int fb8_step(void)
{
    if (fb8_rot == 1) return (int)fb8_pitch;
    if (fb8_rot == 2) return -fb8_bytes;
    if (fb8_rot == 3) return -(int)fb8_pitch;
    return fb8_bytes;
}
static void fb8_row(int x, int y, const u8 *src, int w)
{
    u8 *d = fb8_at(x, y);
    int st = fb8_step();
    if (st == 1) { for (int c = 0; c < w; c++) d[c] = src[c]; return; }
    if (st == 4) { u32 *q = (u32 *)d; for (int c = 0; c < w; c++) q[c] = pk[src[c]]; return; }
    if (fb8_bytes == 1) { for (int c = 0; c < w; c++, d += st) *d = src[c]; return; }
    for (int c = 0; c < w; c++, d += st) px_set(d, pk[src[c]]);
}
static void fb8_span(int x, int y, u8 idx, int w)
{
    u8 *d = fb8_at(x, y);
    int st = fb8_step();
    u32 v = px_of(idx);
    if (st == 1) { memset8(d, (u8)v, (u32)w); return; }
    if (st == 4) { u32 *q = (u32 *)d; for (int c = 0; c < w; c++) q[c] = v; return; }
    for (int c = 0; c < w; c++, d += st) px_set(d, v);
}

/* 512: a VBE 2.0 controller block ("VBE2" asks for the long one); also
 * the mode blocks and the EDID.  Must sit under 1 MB, as the kernel does. */
static u8 vmi[512] __attribute__((aligned(16)));

static void dac_load(void)
{
    outb(0x3C6, 0xFF);                 /* pel mask: all bits               */
    outb(0x3C8, 0);
    for (int i = 0; i < 256; i++) {
        u32 rgb = con_pal256(i);
        outb(0x3C9, (u8)(((rgb >> 16) & 0xFF) >> 2));
        outb(0x3C9, (u8)(((rgb >> 8) & 0xFF) >> 2));
        outb(0x3C9, (u8)((rgb & 0xFF) >> 2));
    }
}

/* the same DAC, but with a caller-supplied palette (768 bytes of RGB) */
static void dac_load_raw(const u8 *pal)
{
    outb(0x3C6, 0xFF);
    outb(0x3C8, 0);
    for (int i = 0; i < 256; i++) {
        outb(0x3C9, (u8)(pal[i * 3] >> 2));
        outb(0x3C9, (u8)(pal[i * 3 + 1] >> 2));
        outb(0x3C9, (u8)(pal[i * 3 + 2] >> 2));
    }
}

/* the palette blit() uses on a firmware framebuffer (VBE holds its own
 * copy in the DAC). Set by gfx_setpal, one 768-byte copy. */
static u8 blit_pal[768];
static int blit_pal_set;
/* one entry of the desktop's palette as 0xRRGGBB (windows without their own
 * palette use it, exactly like the desktop's own lookup) */
u32 gfx_pal_rgb(int i)
{
    i &= 255;
    return ((u32)blit_pal[i * 3] << 16) | ((u32)blit_pal[i * 3 + 1] << 8) | blit_pal[i * 3 + 2];
}

void gfx_setpal(const u8 *rgb)
{
    int i;
    if (!rgb) return;
    for (i = 0; i < 768; i++) blit_pal[i] = rgb[i];
    blit_pal_set = 1;
    if (fb8 && fb8_bytes == 1) dac_load_raw(rgb);
    else if (fb8) pk_build(rgb);
}

int gfx_is256(void)
{
    if (!gfx) return 0;
    if (fb8) return 1;
    if (is_fb()) return 1;
    return 0;             /* planar mode 12h: sixteen colours only */
}

/* An indexed frame (fw*fh bytes) to the screen, integer-scaled and
 * centred with black bars. VBE writes bytes straight to video memory;
 * a firmware framebuffer goes through con_fb_blit, which packs the
 * palette. Returns 0 on the planar fallback, which cannot do this. */
int gfx_blit(const u8 *frame, int fw, int fh)
{
    int sw, sh, scale, dw, dh, dx, dy, sx, sy, kx, ky;

    if (!gfx || !frame || fw <= 0 || fh <= 0 || !blit_pal_set) return 0;
    gfx_size(&sw, &sh);
    scale = sw / fw;
    if (sh / fh < scale) scale = sh / fh;
    if (scale < 1) scale = 1;
    dw = fw * scale;
    dh = fh * scale;
    dx = (sw - dw) / 2;
    dy = (sh - dh) / 2;

    if (fb8) {
        static u8 *line;                    /* one scaled row, from the heap */
        static int line_cap;
        if (dw > line_cap) {
            if (line) kfree(line);
            line = (u8 *)kmalloc((u32)dw);
            line_cap = line ? dw : 0;
            if (!line) return 0;
        }
        if (dy > 0) {                       /* letterbox, top and bottom */
            for (int y = 0; y < dy; y++) fb8_span(0, y, 0, sw);
            for (int y = dy + dh; y < sh; y++) fb8_span(0, y, 0, sw);
        }
        if (dx > 0) {
            for (int y = dy; y < dy + dh; y++) {
                fb8_span(0, y, 0, dx);
                fb8_span(dx + dw, y, 0, sw - dx - dw);
            }
        }
        for (sy = 0; sy < fh; sy++) {
            for (sx = 0; sx < fw; sx++) {
                u8 v = frame[(u32)sy * (u32)fw + (u32)sx];
                for (kx = 0; kx < scale; kx++) line[sx * scale + kx] = v;
            }
            for (ky = 0; ky < scale; ky++) fb8_row(dx, dy + sy * scale + ky, line, dw);
        }
        return 1;
    }
    if (is_fb()) {
        if (dy > 0) {
            con_fb_fill(0, 0, sw, dy, 0);
            con_fb_fill(0, dy + dh, sw, sh - dy - dh, 0);
        }
        if (dx > 0) {
            con_fb_fill(0, dy, dx, dh, 0);
            con_fb_fill(dx + dw, dy, sw - dx - dw, dh, 0);
        }
        con_fb_blit(frame, fw, fh, dx, dy, scale, blit_pal);
        return 1;
    }
    return 0;
}

static void cur_blit(const u8 *frame, int fw, int x, int y, int w, int h);
extern const u8 font8x16[256][16];

/* The desktop's screen update: copy one rectangle of a W x H indexed frame
 * to the same place on screen, no scaling. If the pointer overlaps, its
 * artwork and saved background are updated in that same pass instead of
 * hiding it for the duration of every video/window copy. */
int gfx_blit_rect(const u8 *frame, int fw, int fh, int x, int y, int w, int h)
{
    if (!gfx || !frame || !blit_pal_set || fw <= 0 || fh <= 0) return 0;
    if (!fb8 && !is_fb()) return 0;

    int sw, sh;
    gfx_size(&sw, &sh);
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > sw) w = sw - x;
    if (y + h > sh) h = sh - y;
    if (x + w > fw) w = fw - x;
    if (y + h > fh) h = fh - y;
    if (w <= 0 || h <= 0) return 0;

    if (fb8) {
        for (int r = 0; r < h; r++)
            fb8_row(x, y + r, frame + (u32)(y + r) * (u32)fw + (u32)x, w);
    } else {
        con_fb_blit_rect(frame, fw, x, y, w, h, blit_pal);
    }
    cur_blit(frame, fw, x, y, w, h);
    return 1;
}

/* True colour (api v36). A 256-colour VBE mode gets the nearest entry of
 * the loaded palette through a 32 K (15-bit RGB) table, rebuilt when the
 * palette changes; direct-colour modes are packed per pixel. */
static u8 *inv15;
static u32 inv15_sum;
static const u8 *inv_table(void)
{
    u32 s = 2166136261u;
    for (int i = 0; i < 768; i++) s = (s ^ blit_pal[i]) * 16777619u;
    if (inv15 && inv15_sum == s) return inv15;
    if (!inv15) { inv15 = kmalloc(32768); if (!inv15) return 0; mem_disown(inv15); }
    for (u32 c = 0; c < 32768; c++) {
        int r = (int)((c >> 10) & 31) << 3, g = (int)((c >> 5) & 31) << 3, b = (int)(c & 31) << 3;
        int best = 0, bd = 0x7fffffff;
        for (int i = 0; i < 256; i++) {
            int dr = blit_pal[i * 3] - r, dg = blit_pal[i * 3 + 1] - g, db = blit_pal[i * 3 + 2] - b;
            int d = 3 * dr * dr + 5 * dg * dg + 2 * db * db;
            if (d < bd) { bd = d; best = i; }
        }
        inv15[c] = (u8)best;
    }
    inv15_sum = s;
    return inv15;
}

int gfx_depth(void)
{
    if (!gfx) return 0;
    if (fb8) return fb8_bytes * 8;
    return is_fb() ? 32 : 4;
}

int gfx_blit_rect32(const u32 *frame, int fw, int fh, int x, int y, int w, int h)
{
    if (!gfx || !frame || fw <= 0 || fh <= 0) return 0;
    if (!fb8 && !is_fb()) return 0;
    int sw, sh;
    gfx_size(&sw, &sh);
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > sw) w = sw - x;
    if (y + h > sh) h = sh - y;
    if (x + w > fw) w = fw - x;
    if (y + h > fh) h = fh - y;
    if (w <= 0 || h <= 0) return 0;
    if (!fb8) { con_fb_blit_rect32(frame, fw, x, y, w, h); return 1; }
    const u8 *inv = fb8_bytes == 1 ? inv_table() : 0;
    if (fb8_bytes == 1 && !inv) return 0;
    int st = fb8_step();
    int direct = fb8_bytes == 4 && st == 4 && pk_rp == 16 && pk_gp == 8 && pk_bp == 0 && pk_rs == 8 && pk_gs == 8 && pk_bs == 8;
    for (int r = 0; r < h; r++) {
        const u32 *s = frame + (u32)(y + r) * (u32)fw + (u32)x;
        u8 *d = fb8_at(x, y + r);
        if (direct) { u32 *q = (u32 *)d; int n = w; __asm__ volatile("cld; rep movsl" : "+S"(s), "+D"(q), "+c"(n) : : "memory"); continue; }
        for (int c = 0; c < w; c++, d += st) {
            u32 v = s[c];
            if (inv) *d = inv[((v >> 9) & 0x7C00) | ((v >> 6) & 0x3E0) | ((v >> 3) & 31)];
            else px_set(d, pk_one((v >> 16) & 255, (v >> 8) & 255, v & 255));
        }
    }
    return 1;
}

const u8 *gfx_glyph(int c) { return font8x16[(u8)c]; }

/* VBE modes the desktop can use: 8 bits per pixel, packed, linear frame
 * buffer, at least 640x480.  Found once, by asking the card for its list
 * (4F00) and each mode's details (4F01), and offered to the Display window
 * through display.c.  The screen's own size comes from its EDID (4F15). */
#define VBE_MAX 48
static u16 vbe_mode[VBE_MAX], vbe_w[VBE_MAX], vbe_h[VBE_MAX];
static u8  vbe_q[VBE_MAX];
static int vbe_n = -1;
static int edid_w, edid_h;

static u32 vbe_ptr(u32 farp) { return ((farp >> 16) << 4) + (farp & 0xFFFF); }

static void vbe_scan(void)
{
    static u16 list[128];
    int nl = 0;
    if (vbe_n >= 0) return;
    vbe_n = 0;
    for (int i = 0; i < 512; i++) vmi[i] = 0;
    vmi[0] = 'V'; vmi[1] = 'B'; vmi[2] = 'E'; vmi[3] = '2';
    u32 r = int10(0x4F00, 0, 0, 0, vmi);
    if ((r & 0xFFFF) == 0x004F && vmi[0] == 'V' && vmi[1] == 'E' && vmi[2] == 'S' && vmi[3] == 'A') {
        u32 lp = vbe_ptr((u32)vmi[14] | ((u32)vmi[15] << 8) | ((u32)vmi[16] << 16) | ((u32)vmi[17] << 24));
        if (lp && lp < 0x100000u) {
            const u16 *m = (const u16 *)lp;
            while (nl < 128 && m[nl] != 0xFFFF) { list[nl] = m[nl]; nl++; }
        }
    }
    for (int i = 0; i < nl && vbe_n < VBE_MAX; i++) {
        for (int k = 0; k < 256; k++) vmi[k] = 0;
        r = int10(0x4F01, 0, list[i], 0, vmi);
        if ((r & 0xFFFF) != 0x004F) continue;
        u16 attr = (u16)(vmi[0] | (vmi[1] << 8));
        if ((attr & 0x0099) != 0x0099) continue;    /* on, colour, graphics, linear */
        int bpp = vmi[25], model = vmi[27], q;
        if (model == 6 && bpp == 32) q = 4;         /* true colour: the desktop's own */
        else if (bpp == 8 && model == 4) q = 3;     /* 256 colours                  */
        else if (model == 6 && (bpp == 16 || bpp == 15)) q = 2;
        else if (model == 6 && bpp == 24) q = 1;
        else continue;
        int w = vmi[18] | (vmi[19] << 8), h = vmi[20] | (vmi[21] << 8);
        u32 pitch = (u32)(vmi[16] | (vmi[17] << 8));
        u32 phys = (u32)vmi[40] | ((u32)vmi[41] << 8) | ((u32)vmi[42] << 16) | ((u32)vmi[43] << 24);
        if (w < 640 || h < 480 || w > 2560 || h > 2560 || (u32)w * (u32)h > 2560u * 1600u) continue;
        if (!phys || (u64)phys + (u64)(pitch ? pitch : (u32)w * (u32)((bpp + 7) / 8)) * (u32)h > 0x100000000ULL) continue;
        int dup = -1;
        for (int k = 0; k < vbe_n; k++) if (vbe_w[k] == w && vbe_h[k] == h) dup = k;
        if (dup >= 0) {                              /* same size: keep the better depth */
            if (q > vbe_q[dup]) { vbe_mode[dup] = list[i]; vbe_q[dup] = (u8)q; }
            continue;
        }
        vbe_mode[vbe_n] = list[i]; vbe_w[vbe_n] = (u16)w; vbe_h[vbe_n] = (u16)h;
        vbe_q[vbe_n] = (u8)q;
        vbe_n++;
        display_add_mode(w, h);
    }
    /* EDID, block 0: the first detailed timing is the panel's own size */
    for (int k = 0; k < 128; k++) vmi[k] = 0;
    r = int10(0x4F15, 0x0001, 0, 0, vmi);
    if ((r & 0xFFFF) == 0x004F && vmi[0] == 0 && vmi[1] == 0xFF && vmi[7] == 0 &&
        (vmi[54] || vmi[55])) {
        edid_w = vmi[56] | ((vmi[58] & 0xF0) << 4);
        edid_h = vmi[59] | ((vmi[61] & 0xF0) << 4);
        if (edid_w >= 640 && edid_h >= 480) display_set_native(edid_w, edid_h);
        else edid_w = edid_h = 0;
    }
}

/* which mode: the saved choice; else the screen's native size; else the
 * biggest mode up to 1024x768 (a screen we know nothing about surely
 * shows that); 640x480 (mode 101h) as the last resort */
static int vbe_pick(void)
{
    int w, h, best = -1;
    if (display_want(&w, &h))
        for (int i = 0; i < vbe_n; i++) if (vbe_w[i] == w && vbe_h[i] == h) return i;
    if (edid_w)
        for (int i = 0; i < vbe_n; i++) if (vbe_w[i] == edid_w && vbe_h[i] == edid_h) return i;
    u32 bs = 0;
    for (int i = 0; i < vbe_n; i++) {
        int iw = vbe_w[i], ih = vbe_h[i];
        if (edid_w ? (iw > edid_w || ih > edid_h) : (iw > 1024 || ih > 768)) continue;
        u32 sc = (u32)iw * (u32)ih;
        if (edid_w && (u32)iw * (u32)edid_h == (u32)ih * (u32)edid_w) sc += 10000000u;
        if (sc > bs) { bs = sc; best = i; }
    }
    return best;
}

static int vbe_set(u16 mode)
{
    u32 r, phys;
    u16 attr, pitch;

    for (int i = 0; i < 256; i++) vmi[i] = 0;
    r = int10(0x4F01, 0, mode, 0, vmi);
    if ((r & 0xFFFF) != 0x004F) return 0;
    attr  = (u16)(vmi[0] | (vmi[1] << 8));
    if (!(attr & 0x0001)) return 0;            /* hardware says no    */
    if (!(attr & 0x0080)) return 0;            /* no linear buffer    */
    int bpp = vmi[25], model = vmi[27];
    if (!(bpp == 8 && model == 4) &&
        !(model == 6 && (bpp == 15 || bpp == 16 || bpp == 24 || bpp == 32))) return 0;
    int w = vmi[18] | (vmi[19] << 8), h = vmi[20] | (vmi[21] << 8);
    int bytes = (bpp + 7) / 8;
    u8 rs = vmi[31], rp = vmi[32], gs = vmi[33], gp = vmi[34], bs = vmi[35], bp = vmi[36];
    if (bytes > 1 && (!rs || !gs || !bs || rs > 8 || gs > 8 || bs > 8)) {
        /* no mask fields (old VBE): the usual layouts */
        if (bpp == 15)      { rs = 5; rp = 10; gs = 5; gp = 5; bs = 5; bp = 0; }
        else if (bpp == 16) { rs = 5; rp = 11; gs = 6; gp = 5; bs = 5; bp = 0; }
        else                { rs = 8; rp = 16; gs = 8; gp = 8; bs = 8; bp = 0; }
    }
    pitch = (u16)(vmi[16] | (vmi[17] << 8));
    phys  = (u32)vmi[40] | ((u32)vmi[41] << 8) | ((u32)vmi[42] << 16)
          | ((u32)vmi[43] << 24);
    /* 32-bit flat, paging off: anything under 4 GB is an address. A
     * frame buffer at 0xFD000000 (where an emulator puts it) or at the
     * top of a real machine's PCI space is equally fine. */
    if (w < 640 || h < 480) return 0;
    if (!phys || (u64)phys + (u64)(pitch ? pitch : (u32)w * (u32)bytes) * (u32)h > 0x100000000ULL) return 0;

    r = int10(0x4F02, 0x4000u | mode, 0, 0, 0);   /* set it, LFB bit on  */
    if ((r & 0xFFFF) != 0x004F) return 0;

    fb8_base  = (u8 *)phys;
    fb8_pitch = pitch ? pitch : (u32)w * (u32)bytes;
    fb8_bytes = bytes;
    pk_rs = rs; pk_rp = rp; pk_gs = gs; pk_gp = gp; pk_bs = bs; pk_bp = bp;
    fb8_pw = w; fb8_ph = h;
    fb8_rot = display_rotation() & 3;
    fb8_w = (fb8_rot & 1) ? h : w;
    fb8_h = (fb8_rot & 1) ? w : h;
    fb8 = 1;
    wc_framebuffer(phys);                        /* fast writes to this mode */
    if (bytes == 1) dac_load();
    else if (blit_pal_set) pk_build(blit_pal);
    else pk_build(NULL);
    return 1;
}

static int vbe_try(void)
{
    vbe_scan();
    int k = vbe_pick();
    if (k >= 0 && vbe_set(vbe_mode[k])) return 1;
    return vbe_set(0x0101);                    /* 640x480x256, the classic */
}

/* ---- text modes ------------------------------------------------------ */

/* 25 or 50 lines of text, by hand rather than by int 0x10:
 *
 *  - 50 lines: load the 8-row font, tell the CRTC the character cell
 *    is 8 scanlines (register 9), and the same 400 scanlines that held
 *    25 rows of 16 now hold 50 rows of 8. The cursor shrinks too.
 *  - 25 lines: put the 16-row font back and the cell with it.
 *
 * A framebuffer machine has its geometry fixed by the firmware loader;
 * this says so rather than pretending. */
int gfx_lines(int want)
{
    if (is_fb()) return 0;

    if (want == 50) {
        load_font8();
        outb(0x3D4, 0x09); outb(0x3D5, 0x07);      /* 8-line cells    */
        outb(0x3D4, 0x0A); outb(0x3D5, 0x06);      /* cursor 6..7     */
        outb(0x3D4, 0x0B); outb(0x3D5, 0x07);
        lines = 50;
    } else {
        outb(0x3D4, 0x09); outb(0x3D5, 0x0F);      /* 16-line cells   */
        outb(0x3D4, 0x0A); outb(0x3D5, 0x0E);      /* cursor 14..15   */
        outb(0x3D4, 0x0B); outb(0x3D5, 0x0F);
        load_font16();
        lines = 25;
    }
    con_set_rows(lines);
    hand_upload();
    return lines;
}

int gfx_lines_now(void) { return lines; }

/* ---- the drawing screen ---------------------------------------------- */

static int cur_on, cur_vis;          /* the mouse pointer, see below */

int gfx_mode(int on)
{
    cur_vis = 0;                     /* the screen is about to be repainted */
    cur_on = 0;
    if (is_fb()) {
        /* already a framebuffer: nothing to switch, just remember it,
         * and point the mouse at the pixel grid */
        gfx = on ? 1 : 0;
        if (on) {
            int w = 0, h = 0;
            con_fb_dims(&w, &h);
            mouse_pixel_mode(w, h);
        } else {
            mouse_pixel_mode(0, 0);
            con_clear();
        }
        return 1;
    }

    if (on) {
        fb8 = 0;
        blit_pal_set = 0;
        if (vbe_try()) {                    /* 256 colours first */
            gfx = 1;
            mouse_pixel_mode(fb8_w, fb8_h);
            return 1;
        }
        int10(0x0012, 0, 0, 0, 0);           /* 640x480x16 */
        /* write mode 2: the byte written is the colour; the bit mask
         * register decides which of the eight bits in the addressed
         * byte it lands in. Set once, used per pixel. */
        outb(0x3CE, 5);  outb(0x3CF, 2);
        outb(0x3CE, 8);  outb(0x3CF, 0xFF);
        gfx = 1;
        mouse_pixel_mode(640, 480);
    } else {
        int10(0x0003, 0, 0, 0, 0);           /* back to 80x(25|50) text */
        gfx = 0;
        fb8 = 0;
        mouse_pixel_mode(0, 0);
        con_set_rows(lines);                 /* re-clear, reset CRTC    */
        hand_upload();
    }
    return 1;
}

int gfx_ready(void) { return gfx; }

/* ---- the speaker's off switch ----------------------------------------
 * The PC speaker is a square wave with no volume knob -- the two honest
 * controls are pitch and silence, so those are the two there are. */
static int snd = 1;

void sound_set(int on) { snd = on ? 1 : 0; }
int  sound_is_on(void) { return snd; }


/* ---- the mouse pointer ------------------------------------------------
 *
 * A software pointer, drawn by the kernel straight on the framebuffer so
 * every program that asks for the mouse gets one for free. It remembers the
 * pixels underneath and puts them back before moving. A program that draws
 * on top of it (gfx_pixel / gfx_fill) makes it hide first, and it comes
 * back the next time the pointer is updated -- the program polls the mouse
 * every frame, so that is within a few tens of milliseconds.
 *
 * Only on the 256-colour VBE screen and the firmware framebuffer: the
 * 16-colour planar fallback has no cheap way to read a pixel back. */
#define CUR_W 12
#define CUR_H 19
static const char *const cur_art[CUR_H] = {
    "X           ", "XX          ", "XOX         ", "XOOX        ",
    "XOOOX       ", "XOOOOX      ", "XOOOOOX     ", "XOOOOOOX    ",
    "XOOOOOOOX   ", "XOOOOOOOOX  ", "XOOOOOOXXXXX", "XOOXOOX     ",
    "XOX XOOX    ", "XX  XOOX    ", "X    XOOX   ", "     XOOX   ",
    "      XOOX  ", "      XOOX  ", "       XX   "
};
static int  cur_on, cur_vis, cur_x, cur_y, cur_sc = 1;
static u32  cur_save[CUR_W * CUR_H * 4];

extern u32  con_fb_peek(int x, int y);
extern void con_fb_poke(int x, int y, u32 v);

static int cur_ok(void) { return gfx && (fb8 || is_fb()); }

static void cur_dims(int *w, int *h)
{
    if (fb8) { *w = fb8_w; *h = fb8_h; }
    else con_fb_dims(w, h);
}

static u32 raw_get(int x, int y)
{
    if (fb8) return px_get(fb8_at(x, y));
    return con_fb_peek(x, y);
}

static void raw_put(int x, int y, u32 v)
{
    if (fb8) px_set(fb8_at(x, y), v);
    else con_fb_poke(x, y, v);
}

static void cur_plot(int x, int y, int idx)
{
    if (fb8) px_set(fb8_at(x, y), px_of(idx));
    else con_fb_putpixel(x, y, (u8)idx);
}

static void cur_hide(void)
{
    if (!cur_vis) return;
    int sw, sh;
    cur_dims(&sw, &sh);
    int n = 0;
    for (int r = 0; r < CUR_H * cur_sc; r++)
        for (int c = 0; c < CUR_W * cur_sc; c++, n++) {
            int x = cur_x + c, y = cur_y + r;
            if (x >= 0 && y >= 0 && x < sw && y < sh) raw_put(x, y, cur_save[n]);
        }
    cur_vis = 0;
}

static void cur_show(void)
{
    if (!cur_on || cur_vis || !cur_ok()) return;
    int sw, sh;
    cur_dims(&sw, &sh);
    int n = 0;
    for (int r = 0; r < CUR_H * cur_sc; r++)
        for (int c = 0; c < CUR_W * cur_sc; c++, n++) {
            int x = cur_x + c, y = cur_y + r;
            cur_save[n] = (x >= 0 && y >= 0 && x < sw && y < sh) ? raw_get(x, y) : 0;
        }
    for (int r = 0; r < CUR_H * cur_sc; r++)
        for (int c = 0; c < CUR_W * cur_sc; c++) {
            char ch = cur_art[r / cur_sc][c / cur_sc];
            int x = cur_x + c, y = cur_y + r;
            if (ch == ' ' || x < 0 || y < 0 || x >= sw || y >= sh) continue;
            cur_plot(x, y, ch == 'X' ? 0 : 15);
        }
    cur_vis = 1;
}

/* Composite the still-visible pointer after an overlapping rectangle copy.
 * cur_save must describe the NEW underlying pixels, otherwise the next move
 * would restore the previous video frame.  Only pixels inside this blit are
 * touched; the rest of the pointer remains continuously on screen. */
static void cur_blit(const u8 *frame, int fw, int x, int y, int w, int h)
{
    (void)frame; (void)fw;                 /* raw_get also handles packed FB */
    if (!cur_vis || !cur_ok()) return;
    if (x >= cur_x + CUR_W * cur_sc || x + w <= cur_x ||
        y >= cur_y + CUR_H * cur_sc || y + h <= cur_y) return;
    int sw, sh, n = 0;
    cur_dims(&sw, &sh);
    for (int r = 0; r < CUR_H * cur_sc; r++) {
        for (int c = 0; c < CUR_W * cur_sc; c++, n++) {
            int px = cur_x + c, py = cur_y + r;
            if (px < x || px >= x + w || py < y || py >= y + h ||
                px < 0 || py < 0 || px >= sw || py >= sh) continue;
            cur_save[n] = raw_get(px, py);
            char ch = cur_art[r / cur_sc][c / cur_sc];
            if (ch != ' ') cur_plot(px, py, ch == 'X' ? 0 : 15);
        }
    }
}

void gfx_cursor(int x, int y, int on)
{
    if (!on || !cur_ok()) {
        cur_hide();
        cur_on = 0;
        return;
    }
    int sw, sh;
    cur_dims(&sw, &sh);
    cur_sc = (sw >= 1800) ? 2 : 1;
    cur_on = 1;
    if (cur_vis && x == cur_x && y == cur_y) return;
    cur_hide();
    cur_x = x;
    cur_y = y;
    cur_show();
}

/* 8x16 text in the kernel font: crisp, and fast enough for a desktop.
 * bg < 0 leaves the background alone. */
void gfx_text(int x, int y, const char *s, int fg, int bg)
{
    if (!gfx) return;
    int len = 0;
    while (s[len]) len++;
    if (bg >= 0) gfx_fill(x, y, len * 8, 16, bg);
    for (int i = 0; i < len; i++) {
        const u8 *gl = font8x16[(u8)s[i]];
        for (int r = 0; r < 16; r++) {
            u8 bits = gl[r];
            if (!bits) continue;
            for (int c = 0; c < 8; c++)
                if (bits & (0x80 >> c)) gfx_pixel(x + i * 8 + c, y + r, fg);
        }
    }
}

void gfx_size(int *w, int *h)
{
    if (is_fb()) {
        con_fb_dims(w, h);
    } else if (fb8 && gfx) {
        if (w) *w = fb8_w;
        if (h) *h = fb8_h;
    } else {
        if (w) *w = 640;
        if (h) *h = 480;
    }
}

void gfx_pixel(int x, int y, int c)
{
    if (!gfx) return;
    /* PICO-FIX-gfxclip: on a firmware framebuffer the screen is bigger
     * than 640x480 (usually 1280x800) and con_fb_putpixel already clips
     * at the real fb_w/fb_h, so the legacy 640x480 check must not run
     * there -- it silently ate every icon and text pixel past x=639. */
    if (fb8) {                           /* VBE: a byte per pixel      */
        if (x < 0 || y < 0 || x >= fb8_w || y >= fb8_h) return;
        px_set(fb8_at(x, y), px_of(c));
        cur_blit(NULL, 0, x, y, 1, 1);
        return;
    }
    if (is_fb()) {
        con_fb_putpixel(x, y, (u8)(c & 255));
        cur_blit(NULL, 0, x, y, 1, 1);
        return;
    }
    if (x < 0 || y < 0 || x > 639 || y > 479) return;
    c &= 15;

    /* mode 12h: one byte covers 8 horizontal pixels; latch a read so
     * the other seven survive, mask our bit, write the colour */
    volatile u8 *v = (volatile u8 *)(0xA0000 + y * 80 + (x >> 3));
    (void)*v;                                 /* load the latches      */
    outb(0x3CE, 8);
    outb(0x3CF, 0x80 >> (x & 7));
    *v = (u8)c;
}

void gfx_fill(int x, int y, int w, int h, int c)
{
    if (!gfx || w <= 0 || h <= 0) return;

    if (fb8) {                           /* VBE: a byte per pixel      */
        if (x < 0) { w += x; x = 0; }
        if (y < 0) { h += y; y = 0; }
        if (x + w > fb8_w) w = fb8_w - x;
        if (y + h > fb8_h) h = fb8_h - y;
        if (w <= 0 || h <= 0) return;
        u8 v = (u8)(c & 255);
        for (int j = 0; j < h; j++) fb8_span(x, y + j, v, w);
        cur_blit(NULL, 0, x, y, w, h);
        return;
    }
    if (is_fb()) {
        con_fb_fill(x, y, w, h, (u8)(c & 255));
        /* con_fb_fill clips at the real firmware framebuffer bounds. */
        if (x < 0) { w += x; x = 0; }
        if (y < 0) { h += y; y = 0; }
        if (w > 0 && h > 0) cur_blit(NULL, 0, x, y, w, h);
        return;
    }

    /* mode 12h, filled a byte at a time. A per-pixel fill pays two port
     * writes per pixel -- nearly a million of them for one full screen,
     * which a virtual machine turns into a slow scan you can watch.
     * Whole bytes need the mask register set once: two mask writes per
     * row at the edges, and the middle of the row is plain stores.    */
    c &= 15;
    int x1 = x + w - 1;
    if (x1 > 639) x1 = 639;
    if (x < 0) x = 0;
    outb(0x3CE, 8);
    for (int yy = y; yy < y + h && yy < 480; yy++) {
        volatile u8 *row = (volatile u8 *)(0xA0000 + yy * 80);
        int i  = x >> 3;
        int i1 = x1 >> 3;
        u8 lm = (u8)(0xFF >> (x & 7));
        u8 rm = (u8)~(0x7F >> (x1 & 7));
        if (i == i1) {
            outb(0x3CF, lm & rm);
            row[i] = (u8)c;
        } else {
            outb(0x3CF, lm);
            row[i++] = (u8)c;
            outb(0x3CF, 0xFF);
            while (i < i1) row[i++] = (u8)c;
            outb(0x3CF, rm);
            row[i] = (u8)c;
        }
    }
}

