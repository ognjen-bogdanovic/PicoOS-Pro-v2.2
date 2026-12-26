/* bootanim.c -- the graphical start-up screen.
 *
 * Replaces the scrolling text log that used to appear while the drivers
 * came up.  It runs only from kmain() at power-on: starting the desktop
 * again from the shell ("menu") never shows it, and the shell itself is
 * untouched.
 *
 * Everything is drawn into one 8-bit frame as a single "light" intensity
 * (index 0..239 along a black-navy -> blue -> white ramp), so glow, spinner
 * and text composite with plain adds/max and the same code works on a
 * VBE 640x480x256 screen and on a UEFI framebuffer.  No floating point.
 * The look (clean release): the PicoOS name and ONE bar with three blue
 * blocks sliding through it, like the Windows XP start-up.  No spinner, no
 * stage text, no minimum duration: the animation ends the moment the drivers
 * are up, so it never makes a boot slower than the work itself.
 *
 * If the machine cannot give us a 256-colour screen or the heap is too small
 * for the frame, bootanim_start() returns 0 and main.c falls back to the old
 * text boot, so a boot can never be made worse by this file.
 */

#include "pico.h"

int con_quiet;                       /* putc(): keep the text off the screen */
extern void (*boot_wait_hook)(void); /* timer.c / task.c call this while waiting */

#define TOP        239               /* brightest ramp index                 */

static int  on, timed, in_tick;
static u8  *fb;                      /* sw * sh indexed frame                */
static int  sw, sh, u;               /* screen size, layout unit             */
static int  bar_x, bar_y, bar_w, bar_h;
static u32  frames, t_first, t_frame;
static u8   pal[768];

/* ---- palette --------------------------------------------------------- */

static void build_pal(int scale)     /* scale 0..256: global brightness     */
{
    static const struct { u8 i, r, g, b; } st[] = {
        {0, 0, 4, 12}, {24, 0, 18, 44}, {80, 22, 70, 150},
        {150, 45, 130, 235}, {200, 150, 205, 255}, {239, 255, 255, 255}
    };
    for (int i = 0; i < 256; i++) {
        int x = i > TOP ? TOP : i, k = 0;
        while (k < 4 && x > st[k + 1].i) k++;
        int span = st[k + 1].i - st[k].i;
        int t = (x - st[k].i) * 256 / span;
        int r = st[k].r + ((int)st[k + 1].r - st[k].r) * t / 256;
        int g = st[k].g + ((int)st[k + 1].g - st[k].g) * t / 256;
        int b = st[k].b + ((int)st[k + 1].b - st[k].b) * t / 256;
        pal[i * 3]     = (u8)(r * scale >> 8);
        pal[i * 3 + 1] = (u8)(g * scale >> 8);
        pal[i * 3 + 2] = (u8)(b * scale >> 8);
    }
}

/* ---- drawing ----------------------------------------------------------- */

static void fill(int x, int y, int w, int h, int level)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > sw) w = sw - x;
    if (y + h > sh) h = sh - y;
    for (int j = 0; j < h; j++) {
        u8 *p = fb + (y + j) * sw + x;
        for (int i = 0; i < w; i++) p[i] = (u8)level;
    }
}

static int text_w(const char *s, int sc, int gap)
{
    int n = 0;
    while (s[n]) n++;
    return n ? n * (8 * sc + gap) - gap : 0;
}

static void text(int cx, int y, const char *s, int sc, int gap, int level)
{
    int x0 = cx - text_w(s, sc, gap) / 2;
    for (int i = 0; s[i]; i++) {
        const u8 *g = gfx_glyph((u8)s[i]);
        for (int r = 0; r < 16; r++) {
            u8 bits = g[r];
            for (int c = 0; c < 8; c++)
                if (bits & (0x80 >> c))
                    fill(x0 + i * (8 * sc + gap) + c * sc, y + r * sc, sc, sc, level);
        }
    }
}

/* The bar: a thin light frame, a dark inside, and three glossy blue blocks
 * that slide from left to right and wrap round, one block after the other. */
#define BLOCKS   3
#define SWEEP_MS 1500                /* one block crosses the bar in this time */

static void draw_bar(u32 t)
{
    int b = u > 1 ? u / 2 : 1;                      /* frame thickness      */
    int ix = bar_x + b + u, iy = bar_y + b + u;     /* inner area           */
    int iw = bar_w - 2 * (b + u), ih = bar_h - 2 * (b + u);
    int bw = 6 * u, gap = u;                        /* block width, spacing */

    fill(bar_x, bar_y, bar_w, bar_h, 120);          /* frame                */
    fill(bar_x + b, bar_y + b, bar_w - 2 * b, bar_h - 2 * b, 12);   /* inside */
    /* soft round corners: cut the very corners back to the dark background */
    fill(bar_x, bar_y, b, b, 0);                  fill(bar_x + bar_w - b, bar_y, b, b, 0);
    fill(bar_x, bar_y + bar_h - b, b, b, 0);      fill(bar_x + bar_w - b, bar_y + bar_h - b, b, b, 0);

    int pitch = bw + gap;
    int period = iw + BLOCKS * pitch;
    int head = (int)((t % SWEEP_MS) * (u32)period / SWEEP_MS);   /* lead block's right edge */
    for (int k = 0; k < BLOCKS; k++) {
        int right = head - k * pitch;
        if (right < 0) right += period;
        int left = right - bw;
        int x0 = left < 0 ? 0 : left, x1 = right > iw ? iw : right;
        if (x1 <= x0) continue;
        /* glossy: light top, strong middle, darker bottom */
        int h1 = ih / 3 > 0 ? ih / 3 : 1, h2 = ih - h1;
        fill(ix + x0, iy,      x1 - x0, h1, 190);
        fill(ix + x0, iy + h1, x1 - x0, h2, 140);
        fill(ix + x0, iy + ih - (ih / 4 > 0 ? ih / 4 : 1), x1 - x0, ih / 4 > 0 ? ih / 4 : 1, 100);
    }
    gfx_blit_rect(fb, sw, sh, bar_x, bar_y, bar_w, bar_h);
}

static void frame(u32 now)
{
    draw_bar(timed ? now - t_first : frames * 20);
    frames++;
}

void bootanim_tick(void)
{
    if (!on || !timed || in_tick) return;
    u32 now = timer_ms();
    if ((u32)(now - t_frame) < 20) return;
    t_frame = now;
    in_tick = 1;
    frame(now);
    in_tick = 0;
}

/* ---- public ------------------------------------------------------------ */

int bootanim_active(void) { return on; }

static void release(void)
{
    if (fb) kfree(fb);
    fb = 0;
}

int bootanim_start(void)
{
    if (on) return 1;
    if (!gfx_mode(1)) return 0;
    if (!gfx_is256()) { gfx_mode(0); return 0; }
    gfx_size(&sw, &sh);
    if (sw < 320 || sh < 200) { gfx_mode(0); return 0; }

    u = (sw < sh ? sw : sh) / 180;
    if (u < 2) u = 2;
    if (u > 8) u = 8;

    int ts = u + u / 2; if (ts < 2) ts = 2;
    bar_w = 100 * u; if (bar_w > sw - 40) bar_w = sw - 40;
    bar_h = 10 * u;
    bar_x = (sw - bar_w) / 2;
    int y_title = sh * 36 / 100;
    bar_y = y_title + 16 * ts + 10 * u;
    if (bar_y + bar_h > sh) { gfx_mode(0); return 0; }

    fb = (u8 *)kmalloc((size_t)sw * sh);
    if (!fb) { gfx_mode(0); return 0; }
    for (int i = 0; i < sw * sh; i++) fb[i] = 0;

    text(sw / 2, y_title, "PicoOS", ts, 2 * ts, TOP);

    frames = 0; timed = 0; in_tick = 0; t_frame = 0;
    build_pal(256);
    gfx_setpal(pal);
    gfx_blit_rect(fb, sw, sh, 0, 0, sw, sh);
    draw_bar(0);

    on = 1;
    con_quiet = 1;
    boot_wait_hook = bootanim_tick;
    return 1;
}

void bootanim_time_ready(void)         /* interrupts are on: the clock runs */
{
    if (!on) return;
    timed = 1;
    t_first = t_frame = timer_ms();
}

void bootanim_step(const char *what)   /* a stage finished: move the blocks on */
{
    (void)what;
    if (!on) return;
    if (!timed) frame(0);              /* before interrupts: one frame by hand */
    else bootanim_tick();
}

void bootanim_finish(void)             /* no waiting, no fade: straight to the desktop */
{
    if (!on) return;
    for (int i = 0; i < sw * sh; i++) fb[i] = 0;
    gfx_blit_rect(fb, sw, sh, 0, 0, sw, sh);
    boot_wait_hook = 0;
    on = 0;
    con_quiet = 0;
    release();
}

/* a fault or panic while the animation owns the screen: give the text
 * console back first, or the message would never be seen */
void bootanim_abort(void)
{
    if (!on) { con_quiet = 0; return; }
    boot_wait_hook = 0;
    on = 0;
    con_quiet = 0;
    gfx_mode(0);
}
