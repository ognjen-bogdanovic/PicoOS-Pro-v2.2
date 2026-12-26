/* wm.c -- windowed programs
 *
 * Until now a program owned the whole screen: it called gfx_mode(1), drew
 * pixels, and the desktop sat frozen underneath until it quit. That is not
 * multitasking you can see. This file is what makes it visible.
 *
 * A windowed program gets a *surface*: a private block of pixels plus a
 * small text terminal drawn onto it. The program does not know the
 * difference -- the api table (kernel/exec.c) checks "does the calling
 * task own a surface?" and, if so, draws there instead of on the screen:
 *
 *     pixel / fill_rect / text / blit_rect   -> the surface
 *     putc / puts / printf / gotoxy / clear  -> the terminal on the surface
 *     getkey / poll / keydown                -> the key queue of the window
 *     mouse / mouse_px                       -> pointer relative to window
 *
 * The desktop (apps/menu.c) reads the surfaces and composites them into
 * titled windows with minimise, maximise and close buttons. Because every
 * program is already its own pre-emptive task (kernel/task.c), several
 * windows really do run at the same time.
 *
 * Pixels hold whatever colour number the program wrote (0..15 are the
 * classic VGA colours); the desktop translates them to its own palette.
 */

#include "pico.h"

#define WM_MAX    8
#define WM_KEYQ   64

typedef struct wm_surf {
    int   used;
    int   pid;              /* 0 until the task has started          */
    int   w, h;
    int   stride, cap_h; /* fixed backing allocation for responsive windows */
    u8   *pix;
    int   bpp;              /* 1: colour numbers, 4: true colour 0x00RRGGBB */
    u32  *pal;              /* the program's own palette (setpal), or NULL  */
    u8   *old8;             /* the 8-bit buffer before the switch: freed at close */

    /* the terminal drawn on top of the pixels */
    int   cols, rows, cx, cy;
    u8    fg, bg;

    /* what changed since the desktop last looked: x0,y0,x1,y1 */
    int   dx0, dy0, dx1, dy1;
    int   busy;             /* >0: this program changes (nearly) every pixel each frame: skip the diff for a while */

    /* input, written by the desktop, read by the program */
    int   focus;
    int   has_mouse;
    int   mx, my, mb;
    int   wheel;
    volatile int kh, kt;
    u8    kq[WM_KEYQ];
} wm_surf_t;

static wm_surf_t *surf[WM_MAX];

/* A window cannot register a new visible desktop window by calling
 * wm_spawn() itself: only the desktop owns its window list.  Keep one
 * bounded launch request here instead.  The installer submits a name and
 * the desktop consumes it through its normal app_open() path. */
static char launch_pending_name[300];   /* "program" or "program\x01argument" */
static char launch_result[300];
static int launch_pending;

int wm_launch_request(const char *name)
{
    /* An empty name is a refresh-only request used when installation
     * reaches 100%; a nonempty name is opened by the desktop. */
    if (!name || strlen(name) >= sizeof launch_pending_name) return -1;
    u32 f = irq_save();
    if (launch_pending) { irq_restore(f); return -1; }
    strcpy(launch_pending_name, name);
    launch_pending = 1;
    irq_restore(f);
    return 0;
}

const char *wm_launch_next(void)
{
    u32 f = irq_save();
    if (!launch_pending) { irq_restore(f); return NULL; }
    strcpy(launch_result, launch_pending_name);
    launch_pending_name[0] = 0;
    launch_pending = 0;
    irq_restore(f);
    return launch_result;
}

/* ------------------------------------------------------------ lookup -- */

wm_surf_t *wm_self(void)
{
    int pid = task_self();
    if (!pid) return NULL;
    for (int i = 0; i < WM_MAX; i++)
        if (surf[i] && surf[i]->pid == pid) return surf[i];
    return NULL;
}

void wm_attach(wm_surf_t *s, int pid)
{
    if (s) s->pid = pid;
}

static wm_surf_t *by_id(int id)
{
    if (id < 0 || id >= WM_MAX) return NULL;
    return surf[id];
}

/* ------------------------------------------------------------- dirty -- */

static void mark(wm_surf_t *s, int x0, int y0, int x1, int y1)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > s->w) x1 = s->w;
    if (y1 > s->h) y1 = s->h;
    if (x1 <= x0 || y1 <= y0) return;
    u32 f = irq_save();
    if (s->dx1 <= s->dx0) {
        s->dx0 = x0; s->dy0 = y0; s->dx1 = x1; s->dy1 = y1;
    } else {
        if (x0 < s->dx0) s->dx0 = x0;
        if (y0 < s->dy0) s->dy0 = y0;
        if (x1 > s->dx1) s->dx1 = x1;
        if (y1 > s->dy1) s->dy1 = y1;
    }
    irq_restore(f);
}

/* ----------------------------------------------------------- drawing -- */

/* True colour windows.  A program that sets its own palette or sends a
 * 0x00RRGGBB frame gets a 32-bit surface; from then on its colours reach the
 * screen exactly (no more sharing the desktop's 256 colours).  Programs that
 * never ask keep the small 8-bit surface, so they cost no extra memory. */
static const u32 cga16[16] = {
    0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
    0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF };

static u32 wm_col(wm_surf_t *s, int c)
{
    c &= 255;
    if (s->pal) return s->pal[c];
    return c < 16 ? cga16[c] : gfx_pal_rgb(c);
}

static int to32(wm_surf_t *s)
{
    if (s->bpp == 4) return 1;
    u32 n = (u32)s->stride * (u32)s->cap_h;
    u32 *p = (u32 *)kmalloc(n * 4);
    if (!p) return 0;
    for (u32 i = 0; i < n; i++) p[i] = wm_col(s, s->pix[i]);
    u32 f = irq_save();
    s->old8 = s->pix;              /* the desktop may still be reading it */
    s->pix = (u8 *)p;
    s->bpp = 4;
    irq_restore(f);
    mark(s, 0, 0, s->w, s->h);
    return 1;
}

void wm_setpal(wm_surf_t *s, const u8 *rgb)
{
    if (!rgb) return;
    if (!s->pal) { s->pal = (u32 *)kmalloc(256 * 4); if (!s->pal) return; }
    for (int i = 0; i < 256; i++)
        s->pal[i] = ((u32)rgb[i * 3] << 16) | ((u32)rgb[i * 3 + 1] << 8) | rgb[i * 3 + 2];
    to32(s);
}

__attribute__((optimize("O2"))) int wm_blit32(wm_surf_t *s, const u32 *frame, int fw, int fh, int x, int y, int w, int h)
{
    if (!frame || fw <= 0 || fh <= 0 || !to32(s)) return 0;
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > fw) x1 = fw;
    if (y1 > fh) y1 = fh;
    if (x1 > s->w) x1 = s->w;
    if (y1 > s->h) y1 = s->h;
    if (x1 <= x || y1 <= y) return 0;
    u32 *d = (u32 *)s->pix;
    if (s->busy > 0) {                 /* games / 3D: every pixel changes, comparing is wasted work */
        s->busy--;
        for (int j = y; j < y1; j++)
            memcpy(d + j * s->stride + x, frame + j * fw + x, (size_t)(x1 - x) * 4);
        mark(s, x, y, x1, y1);
        return 1;
    }
    /* Compare while copying and report only the box that really changed.
     * A program that redraws its whole window for a mouse move used to make
     * the desktop recompose and push the whole window to the screen every
     * time; now an unchanged frame costs the desktop nothing. */
    int cx0 = x1, cx1 = x, cy0 = y1, cy1 = y;
    for (int j = y; j < y1; j++) {
        u32 *dr = d + j * s->stride;
        const u32 *sr = frame + j * fw;
        int a = x, b = x1 - 1;
        while (a <= b && dr[a] == sr[a]) a++;
        if (a > b) continue;
        while (dr[b] == sr[b]) b--;
        memcpy(dr + a, sr + a, (size_t)(b - a + 1) * 4);
        if (a < cx0) cx0 = a;
        if (b + 1 > cx1) cx1 = b + 1;
        if (j < cy0) cy0 = j;
        cy1 = j + 1;
    }
    if (cy1 > cy0) mark(s, cx0, cy0, cx1, cy1);
    if ((long)(cx1 - cx0) * (cy1 - cy0) * 10 > (long)(x1 - x) * (y1 - y) * 7) s->busy = 16;
    return 1;
}

void wm_pixel(wm_surf_t *s, int x, int y, int c)
{
    if (x < 0 || y < 0 || x >= s->w || y >= s->h) return;
    if (s->bpp == 4) ((u32 *)s->pix)[y * s->stride + x] = wm_col(s, c);
    else s->pix[y * s->stride + x] = (u8)c;
    mark(s, x, y, x + 1, y + 1);
}

void wm_fill(wm_surf_t *s, int x, int y, int w, int h, int c)
{
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > s->w) x1 = s->w;
    if (y1 > s->h) y1 = s->h;
    if (x1 <= x || y1 <= y) return;
    if (s->bpp == 4) {
        u32 v = wm_col(s, c);
        for (int j = y; j < y1; j++) {
            u32 *r = (u32 *)s->pix + j * s->stride;
            for (int i = x; i < x1; i++) r[i] = v;
        }
    } else
        for (int j = y; j < y1; j++)
            memset(s->pix + j * s->stride + x, c, (size_t)(x1 - x));
    mark(s, x, y, x1, y1);
}

static void draw_glyph(wm_surf_t *s, int px, int py, int ch, int fg, int bg)
{
    const u8 *g = gfx_glyph(ch & 255);
    if (!g) return;
    for (int r = 0; r < 16; r++) {
        int y = py + r;
        if (y < 0 || y >= s->h) continue;
        u8 bits = g[r];
        if (s->bpp == 4) {
            u32 *row = (u32 *)s->pix + y * s->stride, f = wm_col(s, fg), b = bg >= 0 ? wm_col(s, bg) : 0;
            for (int c = 0; c < 8; c++) {
                int x = px + c;
                if (x < 0 || x >= s->w) continue;
                if (bits & (0x80 >> c)) row[x] = f;
                else if (bg >= 0)       row[x] = b;
            }
            continue;
        }
        u8 *row = s->pix + y * s->stride;
        for (int c = 0; c < 8; c++) {
            int x = px + c;
            if (x < 0 || x >= s->w) continue;
            if (bits & (0x80 >> c)) row[x] = (u8)fg;
            else if (bg >= 0)       row[x] = (u8)bg;
        }
    }
}

void wm_text(wm_surf_t *s, int x, int y, const char *t, int fg, int bg)
{
    int n = 0;
    for (; t[n]; n++) draw_glyph(s, x + n * 8, y, (u8)t[n], fg, bg);
    mark(s, x, y, x + n * 8, y + 16);
}

__attribute__((optimize("O2"))) int wm_blit(wm_surf_t *s, const u8 *frame, int fw, int fh, int x, int y, int w, int h)
{
    if (!frame || fw <= 0 || fh <= 0) return 0;
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > fw) x1 = fw;
    if (y1 > fh) y1 = fh;
    if (x1 > s->w) x1 = s->w;
    if (y1 > s->h) y1 = s->h;
    if (x1 <= x || y1 <= y) return 0;
    if (s->busy > 0) {                    /* games / 3D: skip the compare, copy and mark everything */
        s->busy--;
        if (s->bpp == 4) {
            u32 lut[256];
            for (int i = 0; i < 256; i++) lut[i] = wm_col(s, i);
            for (int j = y; j < y1; j++) {
                u32 *d = (u32 *)s->pix + j * s->stride;
                const u8 *src = frame + j * fw;
                for (int i = x; i < x1; i++) d[i] = lut[src[i]];
            }
        } else
            for (int j = y; j < y1; j++)
                memcpy(s->pix + j * s->stride + x, frame + j * fw + x, (size_t)(x1 - x));
        mark(s, x, y, x1, y1);
        return 1;
    }
    if (s->bpp == 4) {                    /* colour numbers through the palette */
        u32 lut[256];
        for (int i = 0; i < 256; i++) lut[i] = wm_col(s, i);
        int cx0 = x1, cx1 = x, cy0 = y1, cy1 = y;
        for (int j = y; j < y1; j++) {
            u32 *d = (u32 *)s->pix + j * s->stride;
            const u8 *src = frame + j * fw;
            int a = -1, b = -1;
            for (int i = x; i < x1; i++) {
                u32 v = lut[src[i]];
                if (d[i] != v) { d[i] = v; if (a < 0) a = i; b = i; }
            }
            if (a < 0) continue;
            if (a < cx0) cx0 = a;
            if (b + 1 > cx1) cx1 = b + 1;
            if (j < cy0) cy0 = j;
            cy1 = j + 1;
        }
        if (cy1 > cy0) mark(s, cx0, cy0, cx1, cy1);
        if ((long)(cx1 - cx0) * (cy1 - cy0) * 10 > (long)(x1 - x) * (y1 - y) * 7) s->busy = 16;
        return 1;
    }
    {   /* 8-bit surface: same idea, byte compare */
        int cx0 = x1, cx1 = x, cy0 = y1, cy1 = y;
        for (int j = y; j < y1; j++) {
            u8 *dr = s->pix + j * s->stride;
            const u8 *sr = frame + j * fw;
            int a = x, b = x1 - 1;
            while (a <= b && dr[a] == sr[a]) a++;
            if (a > b) continue;
            while (dr[b] == sr[b]) b--;
            memcpy(dr + a, sr + a, (size_t)(b - a + 1));
            if (a < cx0) cx0 = a;
            if (b + 1 > cx1) cx1 = b + 1;
            if (j < cy0) cy0 = j;
            cy1 = j + 1;
        }
        if (cy1 > cy0) mark(s, cx0, cy0, cx1, cy1);
        if ((long)(cx1 - cx0) * (cy1 - cy0) * 10 > (long)(x1 - x) * (y1 - y) * 7) s->busy = 16;
    }
    return 1;
}

void wm_size(wm_surf_t *s, int *w, int *h)
{
    if (w) *w = s->w;
    if (h) *h = s->h;
}

/* ---------------------------------------------------------- terminal -- */

int wm_cols(wm_surf_t *s) { return s->cols; }
int wm_rows(wm_surf_t *s) { return s->rows; }

void wm_clear(wm_surf_t *s)
{
    if (s->bpp == 4) wm_fill(s, 0, 0, s->w, s->h, s->bg);
    else memset(s->pix, s->bg, (size_t)s->stride * (size_t)s->h);
    s->cx = s->cy = 0;
    mark(s, 0, 0, s->w, s->h);
}

void wm_gotoxy(wm_surf_t *s, int x, int y)
{
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= s->cols) x = s->cols - 1;
    if (y >= s->rows) y = s->rows - 1;
    s->cx = x; s->cy = y;
}

void wm_setcolor(wm_surf_t *s, int fg, int bg)
{
    s->fg = (u8)(fg & 15);
    s->bg = (u8)(bg & 15);
}

static void scroll_up(wm_surf_t *s)
{
    int rowbytes = s->stride * 16;
    int used = s->rows * 16;
    /* destination is below the source, so memcpy's forward copy is safe */
    if (s->bpp == 4) {
        memcpy(s->pix, s->pix + rowbytes * 4, (size_t)(used - 16) * (size_t)s->stride * 4);
        wm_fill(s, 0, used - 16, s->w, 16, s->bg);
    } else {
        memcpy(s->pix, s->pix + rowbytes, (size_t)(used - 16) * (size_t)s->stride);
        memset(s->pix + (used - 16) * s->stride, s->bg, (size_t)rowbytes);
    }
    mark(s, 0, 0, s->w, s->h);
}

static void newline(wm_surf_t *s)
{
    s->cx = 0;
    if (++s->cy >= s->rows) { s->cy = s->rows - 1; scroll_up(s); }
}

void wm_putc(wm_surf_t *s, char c)
{
    switch (c) {
    case '\n': newline(s); return;
    case '\r': s->cx = 0; return;
    case '\b': if (s->cx > 0) { s->cx--; draw_glyph(s, s->cx * 8, s->cy * 16, ' ', s->fg, s->bg);
                                mark(s, s->cx * 8, s->cy * 16, s->cx * 8 + 8, s->cy * 16 + 16); }
               return;
    case '\t': { int n = 8 - (s->cx & 7); while (n--) wm_putc(s, ' '); return; }
    case 0x0C: wm_clear(s); return;
    default: break;
    }
    if (s->cx >= s->cols) newline(s);
    draw_glyph(s, s->cx * 8, s->cy * 16, (u8)c, s->fg, s->bg);
    mark(s, s->cx * 8, s->cy * 16, s->cx * 8 + 8, s->cy * 16 + 16);
    s->cx++;
}

void wm_puts(wm_surf_t *s, const char *t)
{
    while (*t) wm_putc(s, *t++);
}

/* ------------------------------------------------------------- input -- */

int wm_key_pop(wm_surf_t *s)
{
    if (s->kh == s->kt) return 0;
    int c = s->kq[s->kt];
    s->kt = (s->kt + 1) % WM_KEYQ;
    return c;
}

int wm_mouse(wm_surf_t *s, int *x, int *y, int *b)
{
    if (!s->has_mouse) return 0;
    if (x) *x = s->mx;
    if (y) *y = s->my;
    if (b) *b = s->mb;
    return 1;
}

int wm_wheel(wm_surf_t *s)
{
    int w = s->wheel;
    s->wheel = 0;
    return w;
}

int wm_focused(wm_surf_t *s) { return s->focus; }

/* ---------------------------------------------- desktop side (api v16) -- */

static int spawn_sized(const char *name, int argc, char **argv, int w, int h, int capw, int caph)
{
    if (!name || argc < 0 || (argc > 0 && !argv) || w < 160 || h < 96 || w > 2048 || h > 1536) return -1;

    if (capw < w || caph < h || capw > 2048 || caph > 1536) return -1;
    int id = -1;
    for (int i = 0; i < WM_MAX; i++) if (!surf[i]) { id = i; break; }
    if (id < 0) return -2;

    wm_surf_t *s = (wm_surf_t *)kmalloc(sizeof *s);
    if (!s) return -3;
    memset(s, 0, sizeof *s);
    s->pix = (u8 *)kmalloc((size_t)capw * (size_t)caph);
    if (!s->pix) { kfree(s); return -3; }

    s->used = 1;
    s->bpp = 1;
    s->w = w; s->h = h; s->stride = capw; s->cap_h = caph;
    s->cols = w / 8; s->rows = h / 16;
    s->fg = 7; s->bg = 0;
    memset(s->pix, 0, (size_t)capw * (size_t)caph);
    mark(s, 0, 0, w, h);

    if (!fs_find(name)) store_extract(name);
    surf[id] = s;
    int pid = pico_bg_surf(name, argc, argv, s);
    if (pid < 0) {
        surf[id] = NULL;
        kfree(s->pix);
        kfree(s);
        return -4;
    }
    s->pid = pid;            /* the task also claims it itself on start */
    return id;
}

int wm_spawn_args(const char *name, int argc, char **argv, int w, int h)
{
    return spawn_sized(name, argc, argv, w, h, w, h);
}
int wm_spawn_resizable(const char *name, int argc, char **argv, int w, int h, int capw, int caph)
{
    return spawn_sized(name, argc, argv, w, h, capw, caph);
}

int wm_spawn(const char *name, int w, int h)
{
    return wm_spawn_args(name, 0, 0, w, h);
}

int wm_info(int id, u8 **pix, int *w, int *h)
{
    wm_surf_t *s = by_id(id);
    if (!s) return -1;
    if (pix) *pix = s->pix;
    if (w) *w = s->w;
    if (h) *h = s->h;
    return s->pid == 0 || !task_done(s->pid);
}

/* A stable stride and allocation mean the app and desktop can safely draw
 * concurrently while dimensions change; no surface pointer is freed on resize. */
int wm_info_stride(int id, u8 **pix, int *w, int *h, int *stride)
{
    wm_surf_t *s = by_id(id); if (!s) return -1;
    u32 f = irq_save();
    if (pix) *pix = s->pix;
    if (w) *w = s->w; if (h) *h = s->h; if (stride) *stride = s->stride;
    irq_restore(f);
    return s->pid == 0 || !task_done(s->pid);
}
/* the same, plus the depth (1 or 4 bytes per pixel), read together so a
 * program switching to true colour can never be seen half-way */
int wm_info32(int id, u8 **pix, int *w, int *h, int *stride, int *bpp)
{
    wm_surf_t *s = by_id(id); if (!s) return -1;
    u32 f = irq_save();
    if (pix) *pix = s->pix;
    if (w) *w = s->w; if (h) *h = s->h; if (stride) *stride = s->stride;
    if (bpp) *bpp = s->bpp;
    irq_restore(f);
    return s->pid == 0 || !task_done(s->pid);
}
int wm_resize(int id, int w, int h)
{
    wm_surf_t *s = by_id(id);
    if (!s || w < 160 || h < 96 || w > s->stride || h > s->cap_h) return -1;
    u32 f = irq_save();
    s->w = w; s->h = h; s->cols = w / 8; s->rows = h / 16;
    if (s->cx >= s->cols) s->cx = s->cols - 1;
    if (s->cy >= s->rows) s->cy = s->rows - 1;
    s->dx0 = s->dy0 = 0; s->dx1 = w; s->dy1 = h;
    irq_restore(f);
    return 0;
}

int wm_dirty(int id, int *r)
{
    wm_surf_t *s = by_id(id);
    if (!s) return 0;
    u32 f = irq_save();
    int any = s->dx1 > s->dx0;
    if (any && r) { r[0] = s->dx0; r[1] = s->dy0; r[2] = s->dx1; r[3] = s->dy1; }
    s->dx0 = s->dy0 = s->dx1 = s->dy1 = 0;
    irq_restore(f);
    return any;
}

void wm_input(int id, int focus, int mx, int my, int buttons, int wheel)
{
    wm_surf_t *s = by_id(id);
    if (!s) return;
    s->focus = focus;
    s->has_mouse = focus && mx != -32768;
    s->mx = mx; s->my = my; s->mb = buttons;
    if (wheel) s->wheel += wheel;
}

void wm_key(int id, int key)
{
    wm_surf_t *s = by_id(id);
    if (!s) return;
    int nh = (s->kh + 1) % WM_KEYQ;
    if (nh == s->kt) return;          /* full: drop it, never block the desktop */
    s->kq[s->kh] = (u8)key;
    s->kh = nh;
}

int wm_cursor(int id, int *col, int *row)
{
    wm_surf_t *s = by_id(id);
    if (!s) return 0;
    if (col) *col = s->cx;
    if (row) *row = s->cy;
    return 1;
}

/* Ctrl+Alt+Backspace (keyboard interrupt): stop the program of the window
 * that has the focus.  Only flags the task; the desktop then sees that the
 * program ended and closes its window as usual.  0 = no such window. */
int wm_kill_focused(void)
{
    for (int i = 0; i < WM_MAX; i++) {
        wm_surf_t *s = surf[i];
        if (s && s->focus && s->pid && !task_done(s->pid)) return task_kill(s->pid) == 0;
    }
    return 0;
}

/* Stop the program (if it is still running), wait for it, give back every
 * byte the window owned. The desktop calls this on the close button, and
 * also for a window whose program ended by itself. */
void wm_close(int id)
{
    wm_surf_t *s = by_id(id);
    if (!s) return;

    int pid = s->pid;
    if (pid && !task_done(pid)) {
        task_kill(pid);
        for (int i = 0; i < 300 && !task_done(pid); i++) sleep_ms(10);
    }
    if (pid && task_done(pid)) task_reap(pid);

    surf[id] = NULL;
    if (s->pix) kfree(s->pix);
    if (s->old8) kfree(s->old8);
    if (s->pal) kfree(s->pal);
    kfree(s);
}
