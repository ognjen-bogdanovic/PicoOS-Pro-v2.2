/* wl_gdi.c -- WinLite's gdi32 (and msimg32): device contexts, pens,
 * brushes, fonts, bitmaps and DIBs, regions (rectangles) and palettes,
 * drawn into 0x00RRGGBB surfaces. */
#include "wl.h"

#define A(n) static u32 WINAPI n
enum { GO_FREE, GO_PEN, GO_BRUSH, GO_FONT, GO_BITMAP, GO_RGN, GO_DC, GO_PAL };

typedef struct { int style, width; u32 color; } pen_t;
typedef struct { int style; u32 color; u32 pattern; } brush_t;
typedef struct { int h, w, weight, italic, underline; char face[32]; } font_t;
typedef struct {
    int w, h, bpp, mono, dib, bottom_up, ncol, masks_565, sel;
    u32 *pix; int stride;            /* our pixels */
    u8  *bits; int bstride;          /* program-visible DIB bits (dib only) */
    u32 ctab[256];
    void *own_pix, *own_bits;
} bmp_t;
typedef struct { RECT r; } rgn_t;
typedef struct { int n; u32 e[256]; } pal_t;
typedef struct {
    int kind;                         /* 1 client, 2 whole window, 3 memory, 4 screen */
    u32 hwnd, bmp, pen, brush, font, pal;
    u32 txt, bk, dcbrush, dcpen;
    int bkmode, rop2, align, cx, cy, vox, voy, wox, woy, has_clip, stretch, polyfill;
    RECT clip;
    int nsaved; void *saved[8];
} dc_t;
typedef struct { int type, stock; void *p; } gobj_t;

#define NGO 4096
#define GBASE 0x00A00000u
static gobj_t go[NGO];
static u32 stock[20], stock_bmp;

static u32 g_new(int type, void *p)
{
    for (int i = 1; i < NGO; i++) if (go[i].type == GO_FREE) { go[i].type = type; go[i].p = p; go[i].stock = 0; return GBASE + (u32)i * 4; }
    return 0;
}
static gobj_t *g_get(u32 h)
{
    if (h < GBASE || h >= GBASE + NGO * 4 || (h & 3)) return 0;
    gobj_t *g = &go[(h - GBASE) / 4];
    return g->type ? g : 0;
}
static void *g_ptr(u32 h, int type) { gobj_t *g = g_get(h); return g && g->type == type ? g->p : 0; }
static dc_t *DC(u32 h) { return g_ptr(h, GO_DC); }

static u32 mk_pen(int style, int width, u32 color) { pen_t *p = wl_alloc(sizeof *p); p->style = style; p->width = width; p->color = color; return g_new(GO_PEN, p); }
static u32 mk_brush(int style, u32 color) { brush_t *b = wl_alloc(sizeof *b); b->style = style; b->color = color; return g_new(GO_BRUSH, b); }
static u32 mk_font(int h) { font_t *f = wl_alloc(sizeof *f); f->h = h; return g_new(GO_FONT, f); }
static bmp_t *new_bmp(int w, int h)
{
    bmp_t *b = wl_alloc(sizeof *b);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    b->w = w; b->h = h; b->bpp = 32;
    b->own_pix = wl_alloc((u32)w * (u32)h * 4);
    if (!b->own_pix) { wl_free(b); return 0; }
    b->pix = b->own_pix; b->stride = w;
    return b;
}

void wl_gdi_reset(void)
{
    for (int i = 0; i < NGO; i++) { go[i].type = GO_FREE; go[i].p = 0; }
    static const u32 grey[5] = { 0xFFFFFF, 0xC0C0C0, 0x808080, 0x404040, 0x000000 };
    for (int i = 0; i < 5; i++) stock[i] = mk_brush(0, PX2CR(grey[i]));
    stock[5] = mk_brush(1, 0);
    stock[6] = mk_pen(0, 1, 0xFFFFFF);
    stock[7] = mk_pen(0, 1, 0);
    stock[8] = mk_pen(5, 1, 0);
    for (int i = 10; i <= 17; i++) if (i != 15) stock[i] = mk_font(16);
    pal_t *p = wl_alloc(sizeof *p); p->n = 20;
    for (int i = 0; i < 16; i++) { static const u32 c[16] = { 0, 0x80, 0x8000, 0x8080, 0x800000, 0x800080, 0x808000, 0xC0C0C0, 0x808080, 0xFF, 0xFF00, 0xFFFF, 0xFF0000, 0xFF00FF, 0xFFFF00, 0xFFFFFF }; p->e[i] = c[i]; }
    stock[15] = g_new(GO_PAL, p);
    stock[18] = mk_brush(0, 0xFFFFFF);
    stock[19] = mk_pen(0, 1, 0);
    for (int i = 0; i < 20; i++) { gobj_t *g = g_get(stock[i]); if (g) g->stock = 1; }
    bmp_t *b = new_bmp(1, 1); b->mono = 1; b->pix[0] = 0;
    stock_bmp = g_new(GO_BITMAP, b);
    go[(stock_bmp - GBASE) / 4].stock = 1;
}

static u32 cr2px(dc_t *d, u32 cr)
{
    if ((cr >> 24) == 1) {           /* PALETTEINDEX */
        pal_t *p = d ? g_ptr(d->pal, GO_PAL) : 0;
        u32 i = cr & 0xFFFF;
        if (p && i < (u32)p->n) return p->e[i];
        return 0;
    }
    return CR2PX(cr & 0xFFFFFF);
}
u32 wl_syscolor(int i)
{
    static const u32 sc[31] = { 0xC0C0C0, 0x008080, 0x000080, 0x808080, 0xC0C0C0, 0xFFFFFF, 0x000000, 0x000000,
        0x000000, 0xFFFFFF, 0xC0C0C0, 0xC0C0C0, 0x808080, 0x000080, 0xFFFFFF, 0xC0C0C0, 0x808080, 0x808080,
        0x000000, 0xC0C0C0, 0xFFFFFF, 0x404040, 0xDFDFDF, 0x000000, 0xFFFFE1, 0xC0C0C0, 0x0000FF, 0x1084D0,
        0xB5B5B5, 0x000080, 0xC0C0C0 };
    return (i >= 0 && i < 31) ? sc[i] : 0xC0C0C0;
}
u32 wl_brush_px(u32 hbr, int *hollow)
{
    *hollow = 0;
    if (hbr && hbr <= 31) return wl_syscolor((int)hbr - 1);
    brush_t *b = g_ptr(hbr, GO_BRUSH);
    if (!b) { *hollow = 1; return 0; }
    if (b->style == 1) { *hollow = 1; return 0; }
    return cr2px(0, b->color);
}

/* ------------------------------------------------------------ DCs -- */
static u32 new_dc(int kind, u32 hwnd)
{
    dc_t *d = wl_alloc(sizeof *d);
    d->kind = kind; d->hwnd = hwnd;
    d->pen = stock[7]; d->brush = stock[0]; d->font = stock[13]; d->pal = stock[15];
    d->bmp = kind == 3 ? stock_bmp : 0;
    d->txt = 0; d->bk = 0xFFFFFF; d->bkmode = 2; d->rop2 = 13;
    d->dcbrush = 0xFFFFFF; d->dcpen = 0;
    return g_new(GO_DC, d);
}
u32 wl_get_dc_for(u32 hwnd, int whole) { return new_dc(hwnd ? (whole ? 2 : 1) : 4, hwnd); }
void wl_dc_release(u32 hdc)
{
    gobj_t *g = g_get(hdc);
    if (!g || g->type != GO_DC) return;
    dc_t *d = g->p;
    if (d->kind == 3) { bmp_t *b = g_ptr(d->bmp, GO_BITMAP); if (b) b->sel = 0; }
    for (int i = 0; i < d->nsaved; i++) wl_free(d->saved[i]);
    wl_free(d);
    g->type = GO_FREE; g->p = 0;
}

static void dib_sync(bmp_t *b);
static u32 scratch_px[4];
/* where a DC draws: the surface, the offset from device to surface
 * coordinates and the clip in surface coordinates */
int wl_gdi_dc_kind(u32 hdc) { dc_t *d = DC(hdc); return d ? d->kind : 0; }
u32 wl_gdi_surface_of_dc(u32 hdc, wl_surf_t *s, int *ox, int *oy, RECT *clip)
{
    dc_t *d = DC(hdc);
    if (!d) return 0;
    if (d->kind == 3) {
        bmp_t *b = g_ptr(d->bmp, GO_BITMAP);
        if (!b) return 0;
        s->pix = b->pix; s->w = b->w; s->h = b->h; s->stride = b->stride;
        *ox = 0; *oy = 0;
        clip->left = 0; clip->top = 0; clip->right = b->w; clip->bottom = b->h;
    } else if (d->kind == 4 || !wl_window_surface(d->hwnd, s, ox, oy, clip, d->kind == 2)) {
        s->pix = scratch_px; s->w = 1; s->h = 1; s->stride = 1;
        *ox = 0; *oy = 0; clip->left = clip->top = 0; clip->right = clip->bottom = 0;
        return 1;
    }
    *ox += d->vox - d->wox;
    *oy += d->voy - d->woy;
    if (d->has_clip) {
        RECT c = { d->clip.left + *ox, d->clip.top + *oy, d->clip.right + *ox, d->clip.bottom + *oy };
        if (c.left > clip->left) clip->left = c.left;
        if (c.top > clip->top) clip->top = c.top;
        if (c.right < clip->right) clip->right = c.right;
        if (c.bottom < clip->bottom) clip->bottom = c.bottom;
    }
    return 1;
}
static void drawn(dc_t *d) { if (d->kind == 1 || d->kind == 2) { wl_window_drawn(d->hwnd); wl_ui_dirty(); } }

typedef struct { wl_surf_t s; int ox, oy; RECT c; dc_t *d; } tgt_t;
static int target(u32 hdc, tgt_t *t)
{
    t->d = DC(hdc);
    if (!t->d || !wl_gdi_surface_of_dc(hdc, &t->s, &t->ox, &t->oy, &t->c)) return 0;
    return 1;
}
static inline void put_rop(tgt_t *t, int x, int y, u32 px)
{
    if (x < t->c.left || y < t->c.top || x >= t->c.right || y >= t->c.bottom || x < 0 || y < 0 || x >= t->s.w || y >= t->s.h) return;
    u32 *p = t->s.pix + y * t->s.stride + x;
    switch (t->d->rop2) {
    case 1: *p = 0; break;
    case 6: *p = ~*p & 0xFFFFFF; break;
    case 7: *p ^= px; break;
    case 10: *p = ~(*p ^ px) & 0xFFFFFF; break;
    case 11: break;
    case 16: *p = 0xFFFFFF; break;
    case 9: *p &= px; break;
    case 15: *p |= px; break;
    default: *p = px;
    }
}
static void span(tgt_t *t, int x0, int x1, int y, u32 px)   /* [x0,x1) */
{
    if (y < t->c.top || y >= t->c.bottom || y < 0 || y >= t->s.h) return;
    if (x0 < t->c.left) x0 = t->c.left;
    if (x1 > t->c.right) x1 = t->c.right;
    if (x0 < 0) x0 = 0;
    if (x1 > t->s.w) x1 = t->s.w;
    if (t->d->rop2 != 13) { for (int x = x0; x < x1; x++) put_rop(t, x, y, px); return; }
    u32 *p = t->s.pix + y * t->s.stride;
    for (int x = x0; x < x1; x++) p[x] = px;
}
static int pen_px(dc_t *d, u32 *px, int *w)
{
    pen_t *p = g_ptr(d->pen, GO_PEN);
    if (!p || p->style == 5) return 0;
    *px = d->pen == stock[19] ? cr2px(d, d->dcpen) : cr2px(d, p->color);
    *w = p->width < 1 ? 1 : p->width;
    return 1;
}
static int brush_of(dc_t *d, u32 *px)
{
    if (d->brush == stock[18]) { *px = cr2px(d, d->dcbrush); return 1; }
    int hollow; *px = wl_brush_px(d->brush, &hollow);
    if (!hollow) { brush_t *b = g_ptr(d->brush, GO_BRUSH); if (b) *px = cr2px(d, b->color); }
    return !hollow;
}
static void line_px(tgt_t *t, int x0, int y0, int x1, int y1, u32 px, int w, int last)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx - dy;
    for (;;) {
        if (x0 == x1 && y0 == y1 && !last) break;
        if (w <= 1) put_rop(t, x0, y0, px);
        else for (int yy = -w / 2; yy < w - w / 2; yy++) span(t, x0 - w / 2, x0 + w - w / 2, y0 + yy, px);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx) { err += dx; y0 += sy; }
    }
}

/* small accessors for user32 (controls, DrawText) */
u32 wl_dc_get(u32 hdc, int what)
{
    dc_t *d = DC(hdc);
    if (!d) return 0;
    switch (what) {
    case 0: return d->txt; case 1: return d->bk; case 2: return (u32)d->bkmode;
    case 3: return d->font; case 4: return d->brush; case 5: return (u32)d->align;
    }
    return 0;
}
void wl_dc_set(u32 hdc, int what, u32 v)
{
    dc_t *d = DC(hdc);
    if (!d) return;
    switch (what) {
    case 0: d->txt = v; break; case 1: d->bk = v; break; case 2: d->bkmode = (int)v; break;
    case 3: if (g_ptr(v, GO_FONT)) d->font = v; break;
    case 4: d->brush = v; break; case 5: d->align = (int)v; break;
    }
}
u32 wl_stock(int i) { return i >= 0 && i < 20 ? stock[i] : 0; }
int wl_is_bitmap(u32 h) { return g_ptr(h, GO_BITMAP) != 0; }
/* draw a bitmap object at a DC position (for STATIC SS_BITMAP, DrawIcon...) */
void wl_draw_bitmap(u32 hdc, u32 hbm, int x, int y)
{
    bmp_t *b = g_ptr(hbm, GO_BITMAP);
    tgt_t t;
    if (!b || !target(hdc, &t)) return;
    if (b->dib && b->bpp != 32) dib_sync(b);
    for (int j = 0; j < b->h; j++) {
        int yy = y + j + t.oy;
        if (yy < t.c.top || yy >= t.c.bottom || yy < 0 || yy >= t.s.h) continue;
        for (int i = 0; i < b->w; i++) {
            int xx = x + i + t.ox;
            if (xx < t.c.left || xx >= t.c.right || xx < 0 || xx >= t.s.w) continue;
            t.s.pix[yy * t.s.stride + xx] = b->pix[j * b->stride + i] & 0xFFFFFF;
        }
    }
    drawn(t.d);
}

/* ---------------------------------------------------------- objects -- */
A(g_GetStockObject)(int i) { return i >= 0 && i < 20 ? stock[i] : 0; }
A(g_CreatePen)(int style, int w, u32 c) { return mk_pen(style & 0xF, w, c); }
A(g_CreatePenIndirect)(u32 *lp) { return mk_pen((int)lp[0] & 0xF, (int)lp[1], lp[3]); }
A(g_ExtCreatePen)(u32 style, u32 w, u32 *lb, u32 n, void *s) { (void)n; (void)s; return mk_pen((int)style & 0xF, (int)w, lb ? lb[1] : 0); }
A(g_CreateSolidBrush)(u32 c) { return mk_brush(0, c); }
A(g_CreateHatchBrush)(int h, u32 c) { (void)h; return mk_brush(0, c); }
A(g_CreatePatternBrush)(u32 bmp)
{
    bmp_t *b = g_ptr(bmp, GO_BITMAP);
    return mk_brush(0, b ? PX2CR(b->pix[0]) : 0);
}
A(g_CreateBrushIndirect)(u32 *lb) { return mk_brush(lb[0] == 1 ? 1 : 0, lb[1]); }
A(g_CreateDIBPatternBrushPt)(void *p, u32 u) { (void)p; (void)u; return mk_brush(0, 0x808080); }
static u32 font_from(const s32 *lf, const char *face)
{
    font_t *f = wl_alloc(sizeof *f);
    f->h = lf[0]; f->w = lf[1]; f->weight = lf[4];
    f->italic = ((const u8 *)lf)[20]; f->underline = ((const u8 *)lf)[21];
    if (face) wl_strncpy0(f->face, face, 32);
    return g_new(GO_FONT, f);
}
A(g_CreateFontIndirectA)(const s32 *lf) { return font_from(lf, (const char *)(lf + 7)); }
A(g_CreateFontIndirectW)(const s32 *lf) { char face[32]; wl_w2a((const WCHAR *)(lf + 7), 32, face, 32); face[31] = 0; return font_from(lf, face); }
A(g_CreateFontA)(int h, int w, int esc, int ori, int wt, u32 it, u32 un, u32 so, u32 cs, u32 op, u32 cp, u32 q, u32 pf, const char *face)
{
    s32 lf[15] = { h, w, esc, ori, wt, 0 };
    ((u8 *)lf)[20] = (u8)it; ((u8 *)lf)[21] = (u8)un; (void)so; (void)cs; (void)op; (void)cp; (void)q; (void)pf;
    return font_from(lf, face);
}
A(g_CreateFontW)(int h, int w, int esc, int ori, int wt, u32 it, u32 un, u32 so, u32 cs, u32 op, u32 cp, u32 q, u32 pf, const WCHAR *face)
{
    char *f = wl_w2a_dup(face);
    u32 r = g_CreateFontA(h, w, esc, ori, wt, it, un, so, cs, op, cp, q, pf, f);
    wl_free(f);
    return r;
}
int wl_font_scale_of(u32 hf, int *sy)
{
    font_t *f = g_ptr(hf, GO_FONT);
    int h = f ? (f->h < 0 ? -f->h : f->h) : 16;
    int s = h <= 22 ? 1 : (h + 8) / 16;
    if (s > 8) s = 8;
    if (sy) *sy = s;
    return s;
}
A(g_SelectObject)(u32 hdc, u32 obj)
{
    dc_t *d = DC(hdc);
    gobj_t *g = g_get(obj);
    if (!d) return 0;
    if (!g) {
        if (obj && obj <= 31) { u32 o = d->brush; d->brush = obj; return o; }
        return 0;
    }
    u32 old = 0;
    switch (g->type) {
    case GO_PEN: old = d->pen; d->pen = obj; break;
    case GO_BRUSH: old = d->brush; d->brush = obj; break;
    case GO_FONT: old = d->font; d->font = obj; break;
    case GO_BITMAP: {
        if (d->kind != 3) return 0;
        bmp_t *ob = g_ptr(d->bmp, GO_BITMAP); if (ob) ob->sel = 0;
        old = d->bmp; d->bmp = obj;
        ((bmp_t *)g->p)->sel = 1;
        break; }
    case GO_RGN: {
        rgn_t *r = g->p; d->clip = r->r; d->has_clip = 1;
        return 2; }
    case GO_PAL: old = d->pal; d->pal = obj; break;
    }
    return old;
}
A(g_DeleteObject)(u32 h)
{
    gobj_t *g = g_get(h);
    if (!g || g->stock) return g != 0;
    if (g->type == GO_DC) return 0;
    if (g->type == GO_BITMAP) {
        bmp_t *b = g->p;
        wl_free(b->own_pix); wl_free(b->own_bits);
    }
    wl_free(g->p);
    g->type = GO_FREE; g->p = 0;
    return 1;
}
A(g_GetObjectType)(u32 h)
{
    gobj_t *g = g_get(h);
    if (!g) return h && h <= 31 ? 2 : 0;
    static const u32 t[] = { 0, 1, 2, 6, 7, 8, 3, 5 };
    if (g->type == GO_DC) return ((dc_t *)g->p)->kind == 3 ? 10 : 3;
    return t[g->type];
}
A(g_GetObjectA)(u32 h, int n, void *out)
{
    gobj_t *g = g_get(h);
    if (!g) return 0;
    if (g->type == GO_BITMAP) {
        bmp_t *b = g->p;
        u32 bm[6] = { 0, (u32)b->w, (u32)b->h, (u32)b->w * 4, 0x00200001, (u32)b->bits };
        if (!b->dib) bm[5] = 0;
        ((u16 *)bm)[8] = 1; ((u16 *)bm)[9] = (u16)(b->dib ? b->bpp : 32);
        if (!out) return n >= 84 && b->dib ? 84 : 24;
        int len = n < 24 ? n : 24;
        memcpy(out, bm, (size_t)len);
        if (n >= 84 && b->dib) {
            u32 *ds = out;
            ds[6] = 40; ds[7] = (u32)b->w; ds[8] = (u32)(b->bottom_up ? b->h : -b->h);
            ((u16 *)ds)[18] = 1; ((u16 *)ds)[19] = (u16)b->bpp;
            ds[10] = 0; ds[11] = (u32)b->bstride * (u32)b->h;
            return 84;
        }
        return (u32)len;
    }
    if (g->type == GO_PEN) { pen_t *p = g->p; u32 lp[4] = { (u32)p->style, (u32)p->width, 0, p->color }; if (out) memcpy(out, lp, (size_t)(n < 16 ? n : 16)); return 16; }
    if (g->type == GO_BRUSH) { brush_t *b = g->p; u32 lb[3] = { (u32)b->style, b->color, 0 }; if (out) memcpy(out, lb, (size_t)(n < 12 ? n : 12)); return 12; }
    if (g->type == GO_FONT) {
        font_t *f = g->p; u8 lf[60]; memset(lf, 0, 60);
        ((s32 *)lf)[0] = f->h; ((s32 *)lf)[1] = f->w; ((s32 *)lf)[4] = f->weight; wl_strncpy0((char *)lf + 28, f->face, 32);
        if (out) memcpy(out, lf, (size_t)(n < 60 ? n : 60));
        return 60;
    }
    if (g->type == GO_PAL) { if (out && n >= 2) *(u16 *)out = (u16)((pal_t *)g->p)->n; return 2; }
    return 0;
}
A(g_GetObjectW)(u32 h, int n, void *out) { return g_GetObjectA(h, n, out); }
A(g_GetCurrentObject)(u32 hdc, u32 t)
{
    dc_t *d = DC(hdc);
    if (!d) return 0;
    switch (t) { case 1: return d->pen; case 2: return d->brush; case 5: return d->pal; case 6: return d->font; case 7: return d->bmp; }
    return 0;
}

A(g_SetTextColor)(u32 h, u32 c) { dc_t *d = DC(h); if (!d) return 0xFFFFFFFF; u32 o = d->txt; d->txt = c; return o; }
A(g_GetTextColor)(u32 h) { dc_t *d = DC(h); return d ? d->txt : 0; }
A(g_SetBkColor)(u32 h, u32 c) { dc_t *d = DC(h); if (!d) return 0xFFFFFFFF; u32 o = d->bk; d->bk = c; return o; }
A(g_GetBkColor)(u32 h) { dc_t *d = DC(h); return d ? d->bk : 0; }
A(g_SetBkMode)(u32 h, int m) { dc_t *d = DC(h); if (!d) return 0; int o = d->bkmode; d->bkmode = m; return (u32)o; }
A(g_GetBkMode)(u32 h) { dc_t *d = DC(h); return d ? (u32)d->bkmode : 0; }
A(g_SetTextAlign)(u32 h, u32 a) { dc_t *d = DC(h); if (!d) return 0xFFFFFFFF; int o = d->align; d->align = (int)a; return (u32)o; }
A(g_GetTextAlign)(u32 h) { dc_t *d = DC(h); return d ? (u32)d->align : 0; }
A(g_SetROP2)(u32 h, int r) { dc_t *d = DC(h); if (!d) return 0; int o = d->rop2; d->rop2 = r; return (u32)o; }
A(g_GetROP2)(u32 h) { dc_t *d = DC(h); return d ? (u32)d->rop2 : 0; }
A(g_SetDCBrushColor)(u32 h, u32 c) { dc_t *d = DC(h); if (!d) return 0xFFFFFFFF; u32 o = d->dcbrush; d->dcbrush = c; return o; }
A(g_SetDCPenColor)(u32 h, u32 c) { dc_t *d = DC(h); if (!d) return 0xFFFFFFFF; u32 o = d->dcpen; d->dcpen = c; return o; }
A(g_GetDCBrushColor)(u32 h) { dc_t *d = DC(h); return d ? d->dcbrush : 0; }
A(g_SetStretchBltMode)(u32 h, int m) { dc_t *d = DC(h); if (!d) return 0; int o = d->stretch; d->stretch = m; return (u32)(o ? o : 1); }
A(g_GetStretchBltMode)(u32 h) { dc_t *d = DC(h); return d && d->stretch ? (u32)d->stretch : 1; }
A(g_SetPolyFillMode)(u32 h, int m) { dc_t *d = DC(h); if (!d) return 0; int o = d->polyfill; d->polyfill = m; return (u32)(o ? o : 1); }
A(g_SetMapMode)(u32 h, int m) { (void)h; (void)m; return 1; }
A(g_GetMapMode)(u32 h) { (void)h; return 1; }
A(g_SetViewportOrgEx)(u32 h, int x, int y, POINT *o) { dc_t *d = DC(h); if (!d) return 0; if (o) { o->x = d->vox; o->y = d->voy; } d->vox = x; d->voy = y; return 1; }
A(g_SetWindowOrgEx)(u32 h, int x, int y, POINT *o) { dc_t *d = DC(h); if (!d) return 0; if (o) { o->x = d->wox; o->y = d->woy; } d->wox = x; d->woy = y; return 1; }
A(g_GetViewportOrgEx)(u32 h, POINT *o) { dc_t *d = DC(h); if (!d) return 0; o->x = d->vox; o->y = d->voy; return 1; }
A(g_GetWindowOrgEx)(u32 h, POINT *o) { dc_t *d = DC(h); if (!d) return 0; o->x = d->wox; o->y = d->woy; return 1; }
A(g_OffsetViewportOrgEx)(u32 h, int x, int y, POINT *o) { dc_t *d = DC(h); if (!d) return 0; if (o) { o->x = d->vox; o->y = d->voy; } d->vox += x; d->voy += y; return 1; }
A(g_OffsetWindowOrgEx)(u32 h, int x, int y, POINT *o) { dc_t *d = DC(h); if (!d) return 0; if (o) { o->x = d->wox; o->y = d->woy; } d->wox += x; d->woy += y; return 1; }
A(g_SetViewportExtEx)(u32 h, int x, int y, void *o) { (void)h; (void)x; (void)y; (void)o; return 1; }
A(g_SetBrushOrgEx)(u32 h, int x, int y, POINT *o) { (void)h; (void)x; (void)y; if (o) o->x = o->y = 0; return 1; }
A(g_SaveDC)(u32 h)
{
    dc_t *d = DC(h);
    if (!d || d->nsaved >= 8) return 0;
    dc_t *c = wl_alloc(sizeof *c); *c = *d; c->nsaved = 0;
    d->saved[d->nsaved++] = c;
    return (u32)d->nsaved;
}
A(g_RestoreDC)(u32 h, int n)
{
    dc_t *d = DC(h);
    if (!d || !d->nsaved) return 0;
    int idx = n < 0 ? d->nsaved + n : n - 1;
    if (idx < 0 || idx >= d->nsaved) return 0;
    void *sv[8]; memcpy(sv, d->saved, sizeof sv);
    int ns = d->nsaved;
    *d = *(dc_t *)sv[idx];
    for (int i = idx; i < ns; i++) { wl_free(sv[i]); sv[i] = 0; }
    memcpy(d->saved, sv, sizeof sv);
    d->nsaved = idx;
    return 1;
}
A(g_GetDeviceCaps)(u32 h, int i)
{
    (void)h;
    switch (i) {
    case 8: return (u32)wl_W; case 10: return (u32)wl_H;          /* HORZRES VERTRES */
    case 4: return 320; case 6: return 240;                       /* HORZSIZE VERTSIZE mm */
    case 12: return 32; case 14: return 1;                        /* BITSPIXEL PLANES */
    case 24: return 0x7FFFFFFF;                                   /* NUMCOLORS */
    case 38: return 0x7E99;                                       /* RASTERCAPS */
    case 88: case 90: return 96;                                  /* LOGPIXELSX/Y */
    case 104: return 0; case 106: return 0; case 108: return 24;  /* SIZEPALETTE NUMRESERVED COLORRES */
    case 116: return 60;                                          /* VREFRESH */
    case 117: return (u32)wl_W; case 118: return (u32)wl_H;       /* DESKTOPVERTRES/HORZRES */
    case 2: return 1;                                             /* TECHNOLOGY: raster display */
    }
    return 0;
}
A(g_CreateCompatibleDC)(u32 h) { (void)h; return new_dc(3, 0); }
A(g_CreateDCA)(const char *a, const char *b, const char *c, void *d) { (void)a; (void)b; (void)c; (void)d; return new_dc(4, 0); }
A(g_DeleteDC)(u32 h) { wl_dc_release(h); return 1; }
A(g_GdiFlush)(void) { return 1; }
A(g_GdiSetBatchLimit)(u32 n) { (void)n; return 1; }

/* regions: rectangles only */
static u32 mk_rgn(int l, int t, int r, int b) { rgn_t *g = wl_alloc(sizeof *g); g->r.left = l; g->r.top = t; g->r.right = r; g->r.bottom = b; return g_new(GO_RGN, g); }
A(g_CreateRectRgn)(int l, int t, int r, int b) { return mk_rgn(l, t, r, b); }
A(g_CreateRectRgnIndirect)(const RECT *r) { return mk_rgn(r->left, r->top, r->right, r->bottom); }
A(g_CreateRoundRectRgn)(int l, int t, int r, int b, int w, int h) { (void)w; (void)h; return mk_rgn(l, t, r, b); }
A(g_SetRectRgn)(u32 h, int l, int t, int r, int b) { rgn_t *g = g_ptr(h, GO_RGN); if (!g) return 0; g->r.left = l; g->r.top = t; g->r.right = r; g->r.bottom = b; return 1; }
A(g_CombineRgn)(u32 d, u32 a, u32 b, int mode)
{
    rgn_t *D = g_ptr(d, GO_RGN), *X = g_ptr(a, GO_RGN), *Y = g_ptr(b, GO_RGN);
    if (!D || !X) return 0;
    RECT r = X->r;
    if (Y && mode == 1) {
        if (Y->r.left > r.left) r.left = Y->r.left; if (Y->r.top > r.top) r.top = Y->r.top;
        if (Y->r.right < r.right) r.right = Y->r.right; if (Y->r.bottom < r.bottom) r.bottom = Y->r.bottom;
    } else if (Y && (mode == 2 || mode == 3)) {
        if (Y->r.left < r.left) r.left = Y->r.left; if (Y->r.top < r.top) r.top = Y->r.top;
        if (Y->r.right > r.right) r.right = Y->r.right; if (Y->r.bottom > r.bottom) r.bottom = Y->r.bottom;
    } else if (Y && mode == 4) {                                     /* RGN_DIFF: X minus Y */
        RECT y = Y->r;
        int empty_y = y.right <= y.left || y.bottom <= y.top;
        if (!empty_y && y.left <= r.left && y.right >= r.right && y.top <= r.top && y.bottom >= r.bottom) r.right = r.left, r.bottom = r.top;   /* all covered */
        else if (!empty_y && y.left <= r.left && y.right >= r.right) {          /* a full-width band */
            if (y.top <= r.top && y.bottom > r.top) r.top = y.bottom;
            else if (y.bottom >= r.bottom && y.top < r.bottom) r.bottom = y.top;
        } else if (!empty_y && y.top <= r.top && y.bottom >= r.bottom) {        /* a full-height band */
            if (y.left <= r.left && y.right > r.left) r.left = y.right;
            else if (y.right >= r.right && y.left < r.right) r.right = y.left;
        }
    }
    D->r = r;
    return r.right <= r.left || r.bottom <= r.top ? 1 : 2;
}
A(g_GetRgnBox)(u32 h, RECT *r) { rgn_t *g = g_ptr(h, GO_RGN); if (!g) return 0; *r = g->r; return 2; }
A(g_OffsetRgn)(u32 h, int x, int y) { rgn_t *g = g_ptr(h, GO_RGN); if (!g) return 0; g->r.left += x; g->r.right += x; g->r.top += y; g->r.bottom += y; return 2; }
A(g_PtInRegion)(u32 h, int x, int y) { rgn_t *g = g_ptr(h, GO_RGN); return g && x >= g->r.left && x < g->r.right && y >= g->r.top && y < g->r.bottom; }
A(g_SelectClipRgn)(u32 hdc, u32 r)
{
    dc_t *d = DC(hdc); rgn_t *g = g_ptr(r, GO_RGN);
    if (!d) return 0;
    if (!g) { d->has_clip = 0; return 2; }
    d->clip = g->r; d->has_clip = 1;
    return 2;
}
A(g_ExtSelectClipRgn)(u32 hdc, u32 r, int mode) { (void)mode; return g_SelectClipRgn(hdc, r); }
A(g_IntersectClipRect)(u32 hdc, int l, int t, int r, int b)
{
    dc_t *d = DC(hdc);
    if (!d) return 0;
    if (!d->has_clip) { d->clip.left = l; d->clip.top = t; d->clip.right = r; d->clip.bottom = b; d->has_clip = 1; return 2; }
    if (l > d->clip.left) d->clip.left = l; if (t > d->clip.top) d->clip.top = t;
    if (r < d->clip.right) d->clip.right = r; if (b < d->clip.bottom) d->clip.bottom = b;
    return 2;
}
A(g_ExcludeClipRect)(u32 hdc, int l, int t, int r, int b) { (void)hdc; (void)l; (void)t; (void)r; (void)b; return 2; }
A(g_GetClipBox)(u32 hdc, RECT *r)
{
    tgt_t t;
    if (!target(hdc, &t)) return 0;
    r->left = t.c.left - t.ox; r->top = t.c.top - t.oy; r->right = t.c.right - t.ox; r->bottom = t.c.bottom - t.oy;
    return 2;
}
A(g_GetClipRgn)(u32 hdc, u32 rgn) { dc_t *d = DC(hdc); rgn_t *g = g_ptr(rgn, GO_RGN); if (!d || !g || !d->has_clip) return 0; g->r = d->clip; return 1; }
A(g_FillRgn)(u32 hdc, u32 rgn, u32 br)
{
    tgt_t t; rgn_t *g = g_ptr(rgn, GO_RGN);
    if (!g || !target(hdc, &t)) return 0;
    int hollow; u32 px = wl_brush_px(br, &hollow);
    if (hollow) return 1;
    for (int y = g->r.top; y < g->r.bottom; y++) span(&t, g->r.left + t.ox, g->r.right + t.ox, y + t.oy, px);
    drawn(t.d);
    return 1;
}
A(g_PaintRgn)(u32 hdc, u32 rgn) { dc_t *d = DC(hdc); return d ? g_FillRgn(hdc, rgn, d->brush) : 0; }

/* palettes */
A(g_CreatePalette)(const u16 *lp)
{
    pal_t *p = wl_alloc(sizeof *p);
    p->n = lp[1] > 256 ? 256 : lp[1];
    const u8 *e = (const u8 *)(lp + 2);
    for (int i = 0; i < p->n; i++) p->e[i] = ((u32)e[i * 4] << 16) | ((u32)e[i * 4 + 1] << 8) | e[i * 4 + 2];
    return g_new(GO_PAL, p);
}
A(g_SelectPalette)(u32 hdc, u32 pal, u32 bg) { (void)bg; dc_t *d = DC(hdc); if (!d) return 0; u32 o = d->pal; if (g_ptr(pal, GO_PAL)) d->pal = pal; return o; }
A(g_RealizePalette)(u32 hdc) { dc_t *d = DC(hdc); pal_t *p = d ? g_ptr(d->pal, GO_PAL) : 0; return p ? (u32)p->n : 0; }
A(g_SetPaletteEntries)(u32 h, u32 s, u32 n, const u8 *e)
{
    pal_t *p = g_ptr(h, GO_PAL);
    if (!p) return 0;
    for (u32 i = 0; i < n && s + i < 256; i++) { p->e[s + i] = ((u32)e[i * 4] << 16) | ((u32)e[i * 4 + 1] << 8) | e[i * 4 + 2]; if ((int)(s + i) >= p->n) p->n = (int)(s + i + 1); }
    wl_ui_dirty();
    return n;
}
A(g_AnimatePalette)(u32 h, u32 s, u32 n, const u8 *e) { return g_SetPaletteEntries(h, s, n, e) != 0; }
A(g_GetPaletteEntries)(u32 h, u32 s, u32 n, u8 *e)
{
    pal_t *p = g_ptr(h, GO_PAL);
    if (!p) return 0;
    if (!e) return (u32)p->n;
    for (u32 i = 0; i < n && s + i < 256; i++) { u32 c = p->e[s + i]; e[i * 4] = (u8)(c >> 16); e[i * 4 + 1] = (u8)(c >> 8); e[i * 4 + 2] = (u8)c; e[i * 4 + 3] = 0; }
    return n;
}
A(g_GetSystemPaletteEntries)(u32 hdc, u32 s, u32 n, u8 *e)
{
    (void)hdc;
    if (!e) return 256;
    for (u32 i = 0; i < n; i++) { u32 v = s + i; e[i * 4] = (u8)((v & 0xE0)); e[i * 4 + 1] = (u8)((v & 0x1C) << 3); e[i * 4 + 2] = (u8)((v & 3) << 6); e[i * 4 + 3] = 0; }
    return n;
}
A(g_GetNearestColor)(u32 h, u32 c) { (void)h; return c; }
A(g_GetNearestPaletteIndex)(u32 h, u32 c)
{
    pal_t *p = g_ptr(h, GO_PAL);
    if (!p) return 0;
    u32 best = 0, bd = 0xFFFFFFFF, px = CR2PX(c);
    for (int i = 0; i < p->n; i++) {
        int dr = (int)((p->e[i] >> 16) & 255) - (int)((px >> 16) & 255), dg = (int)((p->e[i] >> 8) & 255) - (int)((px >> 8) & 255), db = (int)(p->e[i] & 255) - (int)(px & 255);
        u32 d = (u32)(dr * dr + dg * dg + db * db);
        if (d < bd) { bd = d; best = (u32)i; }
    }
    return best;
}

/* ---------------------------------------------------------- drawing -- */
A(g_SetPixel)(u32 hdc, int x, int y, u32 c)
{
    tgt_t t;
    if (!target(hdc, &t)) return 0xFFFFFFFF;
    u32 px = cr2px(t.d, c);
    int r = t.d->rop2; t.d->rop2 = 13;
    put_rop(&t, x + t.ox, y + t.oy, px);
    t.d->rop2 = r;
    drawn(t.d);
    return c;
}
A(g_SetPixelV)(u32 hdc, int x, int y, u32 c) { return g_SetPixel(hdc, x, y, c) != 0xFFFFFFFF; }
A(g_GetPixel)(u32 hdc, int x, int y)
{
    tgt_t t;
    if (!target(hdc, &t)) return 0xFFFFFFFF;
    x += t.ox; y += t.oy;
    if (x < 0 || y < 0 || x >= t.s.w || y >= t.s.h) return 0xFFFFFFFF;
    if (t.d->kind == 3) { bmp_t *b = g_ptr(t.d->bmp, GO_BITMAP); if (b && b->dib && b->bpp != 32) dib_sync(b); }
    return PX2CR(t.s.pix[y * t.s.stride + x]);
}
A(g_MoveToEx)(u32 hdc, int x, int y, POINT *o) { dc_t *d = DC(hdc); if (!d) return 0; if (o) { o->x = d->cx; o->y = d->cy; } d->cx = x; d->cy = y; return 1; }
A(g_GetCurrentPositionEx)(u32 hdc, POINT *o) { dc_t *d = DC(hdc); if (!d) return 0; o->x = d->cx; o->y = d->cy; return 1; }
A(g_LineTo)(u32 hdc, int x, int y)
{
    tgt_t t;
    if (!target(hdc, &t)) return 0;
    u32 px; int w;
    if (pen_px(t.d, &px, &w)) line_px(&t, t.d->cx + t.ox, t.d->cy + t.oy, x + t.ox, y + t.oy, px, w, 0);
    t.d->cx = x; t.d->cy = y;
    drawn(t.d);
    return 1;
}
A(g_Polyline)(u32 hdc, const POINT *p, int n)
{
    tgt_t t;
    if (!target(hdc, &t) || n < 2) return 0;
    u32 px; int w;
    if (pen_px(t.d, &px, &w)) for (int i = 1; i < n; i++) line_px(&t, p[i - 1].x + t.ox, p[i - 1].y + t.oy, p[i].x + t.ox, p[i].y + t.oy, px, w, i == n - 1 ? 0 : 0);
    drawn(t.d);
    return 1;
}
A(g_PolylineTo)(u32 hdc, const POINT *p, u32 n)
{
    for (u32 i = 0; i < n; i++) g_LineTo(hdc, p[i].x, p[i].y);
    return 1;
}
static void fill_poly(tgt_t *t, const POINT *p, int n, u32 px)
{
    int miny = 0x7FFFFFFF, maxy = -0x7FFFFFFF;
    for (int i = 0; i < n; i++) { if (p[i].y < miny) miny = p[i].y; if (p[i].y > maxy) maxy = p[i].y; }
    if (miny < t->c.top - t->oy) miny = t->c.top - t->oy;
    if (maxy > t->c.bottom - t->oy) maxy = t->c.bottom - t->oy;
    int xs[64];
    for (int y = miny; y < maxy; y++) {
        int k = 0;
        double yc = y + 0.5;
        for (int i = 0; i < n && k < 64; i++) {
            const POINT *a = &p[i], *b = &p[(i + 1) % n];
            if ((a->y <= yc && b->y > yc) || (b->y <= yc && a->y > yc)) {
                double x = a->x + (yc - a->y) * (double)(b->x - a->x) / (double)(b->y - a->y);
                xs[k++] = (int)(x + 0.5);
            }
        }
        for (int i = 1; i < k; i++) for (int j = i; j > 0 && xs[j - 1] > xs[j]; j--) { int tt = xs[j]; xs[j] = xs[j - 1]; xs[j - 1] = tt; }
        for (int i = 0; i + 1 < k; i += 2) span(t, xs[i] + t->ox, xs[i + 1] + t->ox, y + t->oy, px);
    }
}
A(g_Polygon)(u32 hdc, const POINT *p, int n)
{
    tgt_t t;
    if (!target(hdc, &t) || n < 2) return 0;
    u32 px; int w;
    if (brush_of(t.d, &px)) fill_poly(&t, p, n, px);
    if (pen_px(t.d, &px, &w)) for (int i = 0; i < n; i++) line_px(&t, p[i].x + t.ox, p[i].y + t.oy, p[(i + 1) % n].x + t.ox, p[(i + 1) % n].y + t.oy, px, w, 0);
    drawn(t.d);
    return 1;
}
A(g_PolyPolygon)(u32 hdc, const POINT *p, const int *cnt, int n) { for (int i = 0; i < n; i++) { g_Polygon(hdc, p, cnt[i]); p += cnt[i]; } return 1; }
A(g_Rectangle)(u32 hdc, int l, int tp, int r, int b)
{
    tgt_t t;
    if (!target(hdc, &t)) return 0;
    if (r < l) { int x = l; l = r; r = x; }
    if (b < tp) { int x = tp; tp = b; b = x; }
    u32 px; int w;
    int haspen = pen_px(t.d, &px, &w);
    u32 bpx;
    if (brush_of(t.d, &bpx)) for (int y = tp + haspen; y < b - haspen; y++) span(&t, l + haspen + t.ox, r - haspen + t.ox, y + t.oy, bpx);
    if (haspen) {
        for (int k = 0; k < w && k < (r - l) / 2 + 1; k++) {
            span(&t, l + t.ox, r + t.ox, tp + k + t.oy, px);
            span(&t, l + t.ox, r + t.ox, b - 1 - k + t.oy, px);
            for (int y = tp; y < b; y++) { put_rop(&t, l + k + t.ox, y + t.oy, px); put_rop(&t, r - 1 - k + t.ox, y + t.oy, px); }
        }
    }
    drawn(t.d);
    return 1;
}
A(g_RoundRect)(u32 hdc, int l, int tp, int r, int b, int w, int h) { (void)w; (void)h; return g_Rectangle(hdc, l, tp, r, b); }
A(g_Ellipse)(u32 hdc, int l, int tp, int r, int b)
{
    tgt_t t;
    if (!target(hdc, &t)) return 0;
    if (r < l) { int x = l; l = r; r = x; }
    if (b < tp) { int x = tp; tp = b; b = x; }
    double cx = (l + r) / 2.0, cy = (tp + b) / 2.0, a = (r - l) / 2.0, bb = (b - tp) / 2.0;
    if (a <= 0 || bb <= 0) return 1;
    u32 px, ppx; int w;
    int hasb = brush_of(t.d, &px), hasp = pen_px(t.d, &ppx, &w);
    int prev0 = 0, prev1 = 0;
    for (int y = tp; y < b; y++) {
        double dy = (y + 0.5 - cy) / bb;
        double k = 1 - dy * dy;
        double hw = k > 0 ? a * wl_sqrt(k) : 0;
        int x0 = (int)(cx - hw + 0.5), x1 = (int)(cx + hw + 0.5);
        if (hasb) span(&t, x0 + t.ox, x1 + t.ox, y + t.oy, px);
        if (hasp) {
            int e0 = y == tp ? x1 : prev0, e1 = y == tp ? x0 : prev1;
            if (y == tp || y == b - 1) span(&t, x0 + t.ox, x1 + t.ox, y + t.oy, ppx);
            span(&t, x0 + t.ox, (e0 > x0 ? e0 : x0 + 1) + t.ox, y + t.oy, ppx);
            span(&t, (e1 < x1 ? e1 : x1 - 1) + t.ox, x1 + t.ox, y + t.oy, ppx);
        }
        prev0 = x0; prev1 = x1;
    }
    (void)w;
    drawn(t.d);
    return 1;
}
A(g_Arc)(u32 hdc, int l, int t, int r, int b, int a, int bb, int c, int d) { (void)a; (void)bb; (void)c; (void)d; dc_t *x = DC(hdc); if (!x) return 0; u32 o = x->brush; x->brush = stock[5]; g_Ellipse(hdc, l, t, r, b); x->brush = o; return 1; }
A(g_Pie)(u32 hdc, int l, int t, int r, int b, int a, int bb, int c, int d) { (void)a; (void)bb; (void)c; (void)d; return g_Ellipse(hdc, l, t, r, b); }
A(g_Chord)(u32 hdc, int l, int t, int r, int b, int a, int bb, int c, int d) { (void)a; (void)bb; (void)c; (void)d; return g_Ellipse(hdc, l, t, r, b); }
A(g_FloodFill)(u32 hdc, int x, int y, u32 c) { (void)hdc; (void)x; (void)y; (void)c; return 1; }
A(g_ExtFloodFill)(u32 hdc, int x, int y, u32 c, u32 t) { (void)hdc; (void)x; (void)y; (void)c; (void)t; return 1; }

/* text */
static void text_out(u32 hdc, int x, int y, const char *s, int n, const RECT *opaque_rc, u32 opts)
{
    tgt_t t;
    if (!target(hdc, &t)) return;
    int sy, sx = wl_font_scale_of(t.d->font, &sy);
    int tw = n * 8 * sx, th = 16 * sy;
    if (t.d->align & 1) { x = t.d->cx; y = t.d->cy; }
    int ha = t.d->align & 6, va = t.d->align & 24;
    if (ha == 6) x -= tw / 2; else if (ha == 2) x -= tw;
    if (va == 8) y -= th; else if (va == 24) y -= th * 3 / 4;
    if (opaque_rc && (opts & 2)) {
        u32 bk = cr2px(t.d, t.d->bk);
        for (int yy = opaque_rc->top; yy < opaque_rc->bottom; yy++) span(&t, opaque_rc->left + t.ox, opaque_rc->right + t.ox, yy + t.oy, bk);
    } else if (t.d->bkmode == 2) {
        u32 bk = cr2px(t.d, t.d->bk);
        for (int yy = y; yy < y + th; yy++) span(&t, x + t.ox, x + tw + t.ox, yy + t.oy, bk);
    }
    RECT c = t.c;
    if (opaque_rc && (opts & 4)) {
        RECT r = { opaque_rc->left + t.ox, opaque_rc->top + t.oy, opaque_rc->right + t.ox, opaque_rc->bottom + t.oy };
        if (r.left > c.left) c.left = r.left; if (r.top > c.top) c.top = r.top;
        if (r.right < c.right) c.right = r.right; if (r.bottom < c.bottom) c.bottom = r.bottom;
    }
    wl_text(&t.s, &c, x + t.ox, y + t.oy, s, n, cr2px(t.d, t.d->txt), sx, sy);
    if (t.d->align & 1) t.d->cx += tw;
    drawn(t.d);
}
A(g_TextOutA)(u32 hdc, int x, int y, const char *s, int n) { if (n < 0) n = (int)wl_strlen(s); text_out(hdc, x, y, s, n, 0, 0); return 1; }
A(g_TextOutW)(u32 hdc, int x, int y, const WCHAR *s, int n)
{
    if (n < 0) n = (int)wl_wcslen(s);
    char *a = wl_alloc((u32)n + 1); wl_w2a(s, n, a, n);
    text_out(hdc, x, y, a, n, 0, 0);
    wl_free(a);
    return 1;
}
A(g_ExtTextOutA)(u32 hdc, int x, int y, u32 opt, const RECT *rc, const char *s, u32 n, const int *dx)
{
    (void)dx;
    if (!s) n = 0;
    text_out(hdc, x, y, s ? s : "", (int)n, rc, opt);
    return 1;
}
A(g_ExtTextOutW)(u32 hdc, int x, int y, u32 opt, const RECT *rc, const WCHAR *s, u32 n, const int *dx)
{
    char *a = wl_alloc(n + 1);
    if (s && !(opt & 0x10)) wl_w2a(s, (int)n, a, (int)n);
    else if (s) for (u32 i = 0; i < n; i++) a[i] = '?';
    g_ExtTextOutA(hdc, x, y, opt, rc, a, s ? n : 0, dx);
    wl_free(a);
    return 1;
}
A(g_GetTextExtentPoint32A)(u32 hdc, const char *s, int n, s32 *sz)
{
    dc_t *d = DC(hdc); (void)s;
    int sy, sx = wl_font_scale_of(d ? d->font : 0, &sy);
    sz[0] = n * 8 * sx; sz[1] = 16 * sy;
    return 1;
}
A(g_GetTextExtentPoint32W)(u32 hdc, const WCHAR *s, int n, s32 *sz) { (void)s; return g_GetTextExtentPoint32A(hdc, 0, n, sz); }
A(g_GetTextExtentExPointA)(u32 hdc, const char *s, int n, int max, int *fit, int *dx, s32 *sz)
{
    dc_t *d = DC(hdc); (void)s;
    int sy, sx = wl_font_scale_of(d ? d->font : 0, &sy);
    if (fit) *fit = max / (8 * sx) < n ? max / (8 * sx) : n;
    if (dx) for (int i = 0; i < n; i++) dx[i] = (i + 1) * 8 * sx;
    sz[0] = n * 8 * sx; sz[1] = 16 * sy;
    return 1;
}
A(g_GetTextExtentExPointW)(u32 hdc, const WCHAR *s, int n, int max, int *fit, int *dx, s32 *sz) { (void)s; return g_GetTextExtentExPointA(hdc, 0, n, max, fit, dx, sz); }
static void fill_tm(u32 hdc, s32 *tm, int wide)
{
    dc_t *d = DC(hdc);
    int sy, sx = wl_font_scale_of(d ? d->font : 0, &sy);
    memset(tm, 0, wide ? 60 : 56);
    tm[0] = 16 * sy; tm[1] = 13 * sy; tm[2] = 3 * sy; tm[3] = 0; tm[4] = 0; tm[5] = 8 * sx; tm[6] = 8 * sx;
    tm[7] = 400; tm[9] = 96; tm[10] = 96;
    u8 *b = (u8 *)(tm + 11);
    if (wide) { u16 *w = (u16 *)b; w[0] = 32; w[1] = 255; w[2] = '?'; w[3] = ' '; b += 8; }
    else { b[0] = 32; b[1] = 255; b[2] = '?'; b[3] = ' '; b += 4; }
    b[3] = 0x31;            /* fixed pitch flags as Windows reports them: FF_MODERN | TMPF_FIXED_PITCH cleared */
}
A(g_GetTextMetricsA)(u32 hdc, s32 *tm) { fill_tm(hdc, tm, 0); return 1; }
A(g_GetTextMetricsW)(u32 hdc, s32 *tm) { fill_tm(hdc, tm, 1); return 1; }
A(g_GetCharWidthA)(u32 hdc, u32 a, u32 b, int *w)
{
    dc_t *d = DC(hdc);
    int sx = wl_font_scale_of(d ? d->font : 0, 0);
    for (u32 i = a; i <= b; i++) w[i - a] = 8 * sx;
    return 1;
}
A(g_GetCharABCWidthsA)(u32 hdc, u32 a, u32 b, s32 *abc)
{
    dc_t *d = DC(hdc);
    int sx = wl_font_scale_of(d ? d->font : 0, 0);
    for (u32 i = a; i <= b; i++) { abc[(i - a) * 3] = 0; abc[(i - a) * 3 + 1] = 8 * sx; abc[(i - a) * 3 + 2] = 0; }
    return 1;
}
A(g_GetTextFaceA)(u32 hdc, int n, char *b) { (void)hdc; if (b && n) wl_strncpy0(b, "System", (size_t)n); return 6; }
A(g_SetTextCharacterExtra)(u32 hdc, int e) { (void)hdc; (void)e; return 0; }
A(g_AddFontResourceA)(const char *f) { (void)f; return 1; }
A(g_EnumFontFamiliesA)(u32 hdc, const char *f, u32 fn, u32 lp) { (void)hdc; (void)f; (void)fn; (void)lp; return 1; }

/* ---------------------------------------------------------- bitmaps -- */
static int dib_stride(int w, int bpp) { return ((w * bpp + 31) / 32) * 4; }
/* convert one row of DIB bits into 0x00RRGGBB */
static void dib_row(const u8 *src, int bpp, int x0, int n, const u32 *ctab, int is565, u32 *out)
{
    for (int i = 0; i < n; i++) {
        int x = x0 + i;
        u32 v;
        switch (bpp) {
        case 1: v = ctab[(src[x >> 3] >> (7 - (x & 7))) & 1]; break;
        case 4: v = ctab[(src[x >> 1] >> ((x & 1) ? 0 : 4)) & 15]; break;
        case 8: v = ctab[src[x]]; break;
        case 16: {
            u16 p = ((const u16 *)src)[x];
            if (is565) v = ((u32)((p >> 11) & 31) * 255 / 31) << 16 | ((u32)((p >> 5) & 63) * 255 / 63) << 8 | (u32)(p & 31) * 255 / 31;
            else v = ((u32)((p >> 10) & 31) * 255 / 31) << 16 | ((u32)((p >> 5) & 31) * 255 / 31) << 8 | (u32)(p & 31) * 255 / 31;
            break; }
        case 24: v = (u32)src[x * 3] | (u32)src[x * 3 + 1] << 8 | (u32)src[x * 3 + 2] << 16; break;
        default: v = ((const u32 *)src)[x] & 0xFFFFFF;
        }
        out[i] = v;
    }
}
/* colour table of a BITMAPINFO; usage 1 = indices into the DC palette */
static int read_bmi(const u8 *bmi, u32 usage, dc_t *d, int *w, int *h, int *bpp, int *bottom_up, u32 *ctab, int *is565, const u8 **after)
{
    u32 hs = *(const u32 *)bmi;
    if (hs == 12) {                    /* BITMAPCOREHEADER */
        *w = *(const u16 *)(bmi + 4); *h = *(const u16 *)(bmi + 6); *bpp = *(const u16 *)(bmi + 10);
        *bottom_up = 1; *is565 = 0;
        int nc = *bpp <= 8 ? 1 << *bpp : 0;
        for (int i = 0; i < nc; i++) ctab[i] = (u32)bmi[12 + i * 3 + 2] << 16 | (u32)bmi[12 + i * 3 + 1] << 8 | bmi[12 + i * 3];
        if (after) *after = bmi + 12 + nc * 3;
        return nc;
    }
    s32 hh = *(const s32 *)(bmi + 8);
    *w = *(const s32 *)(bmi + 4); *h = hh < 0 ? -hh : hh; *bottom_up = hh > 0;
    *bpp = *(const u16 *)(bmi + 14);
    u32 comp = *(const u32 *)(bmi + 16), used = *(const u32 *)(bmi + 32);
    const u8 *ct = bmi + hs;
    *is565 = 0;
    if (comp == 3) { u32 rmask = *(const u32 *)ct; if (hs == 40) ct += 12; *is565 = rmask == 0xF800; }
    else if (hs >= 56 && comp == 3) *is565 = *(const u32 *)(bmi + 40) == 0xF800;
    int nc = *bpp <= 8 ? (used ? (int)used : 1 << *bpp) : 0;
    if (nc > 256) nc = 256;
    pal_t *p = d ? g_ptr(d->pal, GO_PAL) : 0;
    for (int i = 0; i < nc; i++) {
        if (usage == 1) { u16 ix = ((const u16 *)ct)[i]; ctab[i] = p && ix < p->n ? p->e[ix] : (u32)(ix * 0x010101); }
        else ctab[i] = (u32)ct[i * 4 + 2] << 16 | (u32)ct[i * 4 + 1] << 8 | ct[i * 4];
    }
    if (*bpp <= 8) for (int i = nc; i < (1 << *bpp); i++) ctab[i] = 0;
    if (after) *after = ct + nc * (usage == 1 ? 2 : 4);
    return nc;
}
static void dib_sync(bmp_t *b)
{
    if (!b->dib || b->bpp == 32 || !b->bits) return;
    for (int y = 0; y < b->h; y++) {
        const u8 *row = b->bits + (b->bottom_up ? b->h - 1 - y : y) * b->bstride;
        dib_row(row, b->bpp, 0, b->w, b->ctab, b->masks_565, b->pix + y * b->stride);
    }
}
A(g_CreateCompatibleBitmap)(u32 hdc, int w, int h)
{
    (void)hdc;
    bmp_t *b = new_bmp(w, h);
    return b ? g_new(GO_BITMAP, b) : 0;
}
A(g_CreateDiscardableBitmap)(u32 hdc, int w, int h) { return g_CreateCompatibleBitmap(hdc, w, h); }
A(g_CreateBitmap)(int w, int h, u32 planes, u32 bpp, const u8 *bits)
{
    (void)planes;
    bmp_t *b = new_bmp(w, h);
    if (!b) return 0;
    if (bpp == 1) {
        b->mono = 1;
        int st = ((w + 15) / 16) * 2;
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++)
            b->pix[y * w + x] = bits ? (((bits[y * st + (x >> 3)] >> (7 - (x & 7))) & 1) ? 0xFFFFFF : 0) : 0;
    } else if (bits) {
        int st = ((w * (int)bpp + 15) / 16) * 2;
        u32 ct[256]; for (int i = 0; i < 256; i++) ct[i] = (u32)i * 0x010101;
        for (int y = 0; y < h; y++) dib_row(bits + y * st, (int)bpp, 0, w, ct, 1, b->pix + y * w);
    }
    return g_new(GO_BITMAP, b);
}
A(g_CreateBitmapIndirect)(const u32 *bm) { return g_CreateBitmap((int)bm[1], (int)bm[2], ((const u16 *)bm)[8], ((const u16 *)bm)[9], (const u8 *)bm[5]); }
A(g_CreateDIBSection)(u32 hdc, const u8 *bmi, u32 usage, u8 **bits, u32 sec, u32 off)
{
    (void)sec; (void)off;
    int w, h, bpp, bu, is565;
    u32 ctab[256];
    read_bmi(bmi, usage, DC(hdc), &w, &h, &bpp, &bu, ctab, &is565, 0);
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return 0;
    bmp_t *b = wl_alloc(sizeof *b);
    b->w = w; b->h = h; b->bpp = bpp; b->dib = 1; b->bottom_up = bu; b->masks_565 = is565;
    memcpy(b->ctab, ctab, sizeof ctab);
    b->bstride = dib_stride(w, bpp);
    b->own_bits = wl_alloc((u32)b->bstride * (u32)h + 16);
    if (!b->own_bits) { wl_free(b); return 0; }
    b->bits = b->own_bits;
    if (bpp == 32) {
        if (bu) { b->pix = (u32 *)(b->bits + (h - 1) * b->bstride); b->stride = -w; }
        else { b->pix = (u32 *)b->bits; b->stride = w; }
    } else {
        b->own_pix = wl_alloc((u32)w * (u32)h * 4);
        b->pix = b->own_pix; b->stride = w;
    }
    if (bits) *bits = b->bits;
    return g_new(GO_BITMAP, b);
}
A(g_SetDIBColorTable)(u32 hdc, u32 start, u32 n, const u8 *rgbq)
{
    dc_t *d = DC(hdc);
    bmp_t *b = d ? g_ptr(d->bmp, GO_BITMAP) : 0;
    if (!b) return 0;
    for (u32 i = 0; i < n && start + i < 256; i++) b->ctab[start + i] = (u32)rgbq[i * 4 + 2] << 16 | (u32)rgbq[i * 4 + 1] << 8 | rgbq[i * 4];
    return n;
}
A(g_GetDIBColorTable)(u32 hdc, u32 start, u32 n, u8 *rgbq)
{
    dc_t *d = DC(hdc);
    bmp_t *b = d ? g_ptr(d->bmp, GO_BITMAP) : 0;
    if (!b) return 0;
    for (u32 i = 0; i < n && start + i < 256; i++) { u32 c = b->ctab[start + i]; rgbq[i * 4] = (u8)c; rgbq[i * 4 + 1] = (u8)(c >> 8); rgbq[i * 4 + 2] = (u8)(c >> 16); rgbq[i * 4 + 3] = 0; }
    return n;
}
static void set_bits(bmp_t *b, u32 start, u32 lines, const u8 *bits, const u8 *bmi, u32 usage, dc_t *d)
{
    int w, h, bpp, bu, is565; u32 ct[256];
    read_bmi(bmi, usage, d, &w, &h, &bpp, &bu, ct, &is565, 0);
    int st = dib_stride(w, bpp);
    for (u32 i = 0; i < lines; i++) {
        int sy = (int)(start + i);                     /* scan line in the DIB (bottom-up: from the bottom) */
        int y = bu ? h - 1 - sy : sy;
        if (y < 0 || y >= b->h) continue;
        dib_row(bits + i * st, bpp, 0, w < b->w ? w : b->w, ct, is565, b->pix + y * b->stride);
    }
}
A(g_SetDIBits)(u32 hdc, u32 hbm, u32 start, u32 lines, const u8 *bits, const u8 *bmi, u32 usage)
{
    bmp_t *b = g_ptr(hbm, GO_BITMAP);
    if (!b || !bits) return 0;
    set_bits(b, start, lines, bits, bmi, usage, DC(hdc));
    return lines;
}
A(g_CreateDIBitmap)(u32 hdc, const u8 *bih, u32 init, const u8 *bits, const u8 *bmi, u32 usage)
{
    int w = *(const s32 *)(bih + 4), h = *(const s32 *)(bih + 8);
    if (*(const u32 *)bih == 12) { w = *(const u16 *)(bih + 4); h = *(const u16 *)(bih + 6); }
    if (h < 0) h = -h;
    bmp_t *b = new_bmp(w, h);
    if (!b) return 0;
    if ((init & 4) && bits && bmi) set_bits(b, 0, (u32)h, bits, bmi, usage, DC(hdc));
    return g_new(GO_BITMAP, b);
}
A(g_GetDIBits)(u32 hdc, u32 hbm, u32 start, u32 lines, u8 *bits, u8 *bmi, u32 usage)
{
    (void)hdc; (void)usage;
    bmp_t *b = g_ptr(hbm, GO_BITMAP);
    if (!b) return 0;
    if (b->dib && b->bpp != 32) dib_sync(b);
    s32 *h = (s32 *)bmi;
    if (!bits) {
        if (!h[3] || ((u16 *)bmi)[7] == 0) { h[1] = b->w; h[2] = b->h; ((u16 *)bmi)[6] = 1; ((u16 *)bmi)[7] = 32; h[4] = 0; h[5] = b->w * 4 * b->h; }
        else { h[1] = b->w; h[2] = b->h; }
        return (u32)b->h;
    }
    int bpp = ((u16 *)bmi)[7], hh = h[2], bu = hh > 0;
    int st = dib_stride(b->w, bpp);
    for (u32 i = 0; i < lines; i++) {
        int sy = (int)(start + i), y = bu ? b->h - 1 - sy : sy;
        if (y < 0 || y >= b->h) continue;
        u8 *row = bits + i * st;
        const u32 *src = b->pix + y * b->stride;
        for (int x = 0; x < b->w; x++) {
            u32 p = src[x];
            if (bpp == 32) ((u32 *)row)[x] = p;
            else if (bpp == 24) { row[x * 3] = (u8)p; row[x * 3 + 1] = (u8)(p >> 8); row[x * 3 + 2] = (u8)(p >> 16); }
            else if (bpp == 16) ((u16 *)row)[x] = (u16)(((p >> 19) & 31) << 10 | ((p >> 11) & 31) << 5 | ((p >> 3) & 31));
            else if (bpp == 8) row[x] = (u8)(((p >> 16) & 0xE0) | ((p >> 11) & 0x1C) | ((p >> 6) & 3));
        }
    }
    return lines;
}
A(g_GetBitmapBits)(u32 hbm, s32 n, u8 *out)
{
    bmp_t *b = g_ptr(hbm, GO_BITMAP);
    if (!b) return 0;
    s32 need = b->w * b->h * 4;
    if (n > need) n = need;
    for (int y = 0; y < b->h && (y + 1) * b->w * 4 <= n; y++) memcpy(out + y * b->w * 4, b->pix + y * b->stride, (size_t)b->w * 4);
    return (u32)n;
}
A(g_SetBitmapBits)(u32 hbm, u32 n, const u8 *in)
{
    bmp_t *b = g_ptr(hbm, GO_BITMAP);
    if (!b) return 0;
    for (int y = 0; y < b->h && (u32)(y + 1) * (u32)b->w * 4 <= n; y++) memcpy(b->pix + y * b->stride, in + y * b->w * 4, (size_t)b->w * 4);
    return n;
}
A(g_GetBitmapDimensionEx)(u32 hbm, s32 *sz) { bmp_t *b = g_ptr(hbm, GO_BITMAP); if (!b) return 0; sz[0] = b->w; sz[1] = b->h; return 1; }

/* raster operations on 0x00RRGGBB values */
static inline u32 rop3(u32 rop, u32 s, u32 d, u32 p)
{
    switch (rop) {
    case 0xCC0020: return s;
    case 0xEE0086: return s | d;
    case 0x8800C6: return s & d;
    case 0x660046: return s ^ d;
    case 0x440328: return s & ~d;
    case 0x330008: return ~s;
    case 0x1100A6: return ~(s | d);
    case 0xBB0226: return ~s | d;
    case 0x550009: return ~d;
    case 0x000042: return 0;
    case 0xFF0062: return 0xFFFFFF;
    case 0xF00021: return p;
    case 0x5A0049: return p ^ d;
    case 0xC000CA: return s & p;
    case 0xFB0A09: return p | ~s | d;
    case 0x00AA0029: return d;
    case 0x220326: return ~s & d;
    case 0xB8074A: return (s & p) | (~s & d);
    default: return s;
    }
}
static int rop_uses_src(u32 rop) { return rop != 0xF00021 && rop != 0x5A0049 && rop != 0x550009 && rop != 0x42 && rop != 0xFF0062 && rop != 0xAA0029; }

static void blit(u32 hd, int dx, int dy, int dw, int dh, u32 hs, int sx, int sy, int sw, int sh, u32 rop)
{
    tgt_t T, S;
    if (!target(hd, &T)) return;
    int src = rop_uses_src(rop) && target(hs, &S);
    if (rop_uses_src(rop) && !src) return;
    bmp_t *sb = 0, *db = 0;
    if (src && S.d->kind == 3) { sb = g_ptr(S.d->bmp, GO_BITMAP); if (sb && sb->dib && sb->bpp != 32) dib_sync(sb); }
    if (T.d->kind == 3) db = g_ptr(T.d->bmp, GO_BITMAP);
    u32 pat = 0; brush_of(T.d, &pat);
    u32 mono_fg = cr2px(T.d, T.d->txt), mono_bg = cr2px(T.d, T.d->bk);
    u32 src_bk = src ? cr2px(S.d, S.d->bk) : 0;
    int mirror_x = 0, mirror_y = 0;
    if (dw < 0) { dx += dw; dw = -dw; mirror_x = !mirror_x; }
    if (dh < 0) { dy += dh; dh = -dh; mirror_y = !mirror_y; }
    if (sw < 0) { sx += sw; sw = -sw; mirror_x = !mirror_x; }
    if (sh < 0) { sy += sh; sh = -sh; mirror_y = !mirror_y; }
    if (!dw || !dh || (src && (!sw || !sh))) return;
    int X0 = dx + T.ox, Y0 = dy + T.oy;
    int cx0 = T.c.left > 0 ? T.c.left : 0, cy0 = T.c.top > 0 ? T.c.top : 0;
    int cx1 = T.c.right < T.s.w ? T.c.right : T.s.w, cy1 = T.c.bottom < T.s.h ? T.c.bottom : T.s.h;
    int same = dw == sw && dh == sh && !mirror_x && !mirror_y;
    for (int j = 0; j < dh; j++) {
        int y = Y0 + j;
        if (y < cy0 || y >= cy1) continue;
        int syy = src ? sy + S.oy + (same ? j : (int)(((s64)(mirror_y ? dh - 1 - j : j) * sh) / dh)) : 0;
        const u32 *srow = (src && syy >= 0 && syy < S.s.h) ? S.s.pix + syy * S.s.stride : 0;
        if (src && !srow) continue;
        u32 *drow = T.s.pix + y * T.s.stride;
        for (int i = 0; i < dw; i++) {
            int x = X0 + i;
            if (x < cx0 || x >= cx1) continue;
            u32 s = 0;
            if (src) {
                int sxx = sx + S.ox + (same ? i : (int)(((s64)(mirror_x ? dw - 1 - i : i) * sw) / dw));
                if (sxx < 0 || sxx >= S.s.w) continue;
                s = srow[sxx];
                if (sb && sb->mono && !(db && db->mono)) s = s ? mono_bg : mono_fg;
                else if (db && db->mono && !(sb && sb->mono)) s = s == src_bk ? 0xFFFFFF : 0;
            }
            drow[x] = rop3(rop, s, drow[x], pat) & 0xFFFFFF;
        }
    }
    drawn(T.d);
}
A(g_BitBlt)(u32 hd, int x, int y, int w, int h, u32 hs, int sx, int sy, u32 rop) { blit(hd, x, y, w, h, hs, sx, sy, w, h, rop); return 1; }
A(g_StretchBlt)(u32 hd, int x, int y, int w, int h, u32 hs, int sx, int sy, int sw, int sh, u32 rop) { blit(hd, x, y, w, h, hs, sx, sy, sw, sh, rop); return 1; }
A(g_PatBlt)(u32 hd, int x, int y, int w, int h, u32 rop) { blit(hd, x, y, w, h, 0, 0, 0, w, h, rop); return 1; }
A(g_MaskBlt)(u32 hd, int x, int y, int w, int h, u32 hs, int sx, int sy, u32 mask, int mx, int my, u32 rop) { (void)mask; (void)mx; (void)my; blit(hd, x, y, w, h, hs, sx, sy, w, h, rop & 0xFFFFFF ? rop & 0xFFFFFF : 0xCC0020); return 1; }
A(g_TransparentBlt)(u32 hd, int x, int y, int w, int h, u32 hs, int sx, int sy, int sw, int sh, u32 key)
{
    tgt_t T, S;
    if (!target(hd, &T) || !target(hs, &S)) return 0;
    bmp_t *sb = S.d->kind == 3 ? g_ptr(S.d->bmp, GO_BITMAP) : 0;
    if (sb && sb->dib && sb->bpp != 32) dib_sync(sb);
    u32 k = cr2px(S.d, key);
    for (int j = 0; j < h; j++) {
        int yy = y + j + T.oy, syy = sy + S.oy + (int)((s64)j * sh / h);
        if (yy < T.c.top || yy >= T.c.bottom || yy < 0 || yy >= T.s.h || syy < 0 || syy >= S.s.h) continue;
        for (int i = 0; i < w; i++) {
            int xx = x + i + T.ox, sxx = sx + S.ox + (int)((s64)i * sw / w);
            if (xx < T.c.left || xx >= T.c.right || xx < 0 || xx >= T.s.w || sxx < 0 || sxx >= S.s.w) continue;
            u32 p = S.s.pix[syy * S.s.stride + sxx] & 0xFFFFFF;
            if (p != k) T.s.pix[yy * T.s.stride + xx] = p;
        }
    }
    drawn(T.d);
    return 1;
}
A(g_AlphaBlend)(u32 hd, int x, int y, int w, int h, u32 hs, int sx, int sy, int sw, int sh, u32 bf)
{
    tgt_t T, S;
    if (!target(hd, &T) || !target(hs, &S)) return 0;
    u32 ca = (bf >> 16) & 0xFF; int per_pixel = (bf >> 24) & 1;
    for (int j = 0; j < h; j++) {
        int yy = y + j + T.oy, syy = sy + S.oy + (int)((s64)j * sh / h);
        if (yy < T.c.top || yy >= T.c.bottom || yy < 0 || yy >= T.s.h || syy < 0 || syy >= S.s.h) continue;
        for (int i = 0; i < w; i++) {
            int xx = x + i + T.ox, sxx = sx + S.ox + (int)((s64)i * sw / w);
            if (xx < T.c.left || xx >= T.c.right || xx < 0 || xx >= T.s.w || sxx < 0 || sxx >= S.s.w) continue;
            u32 s = S.s.pix[syy * S.s.stride + sxx], *d = &T.s.pix[yy * T.s.stride + xx];
            u32 a = per_pixel ? ((s >> 24) * ca) / 255 : ca;
            u32 r = ((((s >> 16) & 255) * ca / 255) + ((*d >> 16) & 255) * (255 - a) / 255);
            u32 g = ((((s >> 8) & 255) * ca / 255) + ((*d >> 8) & 255) * (255 - a) / 255);
            u32 b = (((s & 255) * ca / 255) + (*d & 255) * (255 - a) / 255);
            *d = (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
        }
    }
    drawn(T.d);
    return 1;
}
A(g_GradientFill)(u32 hdc, void *v, u32 nv, void *m, u32 nm, u32 mode) { (void)hdc; (void)v; (void)nv; (void)m; (void)nm; (void)mode; return 1; }
static int dib_draw(u32 hdc, int xd, int yd, int wd, int hd, int xs, int ys, int ws, int hs, const u8 *bits, const u8 *bmi, u32 usage, u32 rop)
{
    tgt_t T;
    if (!target(hdc, &T) || !bits || !bmi) return 0;
    int w, h, bpp, bu, is565; u32 ct[256];
    read_bmi(bmi, usage, T.d, &w, &h, &bpp, &bu, ct, &is565, 0);
    int st = dib_stride(w, bpp);
    int mirror_x = 0, mirror_y = 0;
    if (wd < 0) { xd += wd; wd = -wd; mirror_x = 1; }
    if (hd < 0) { yd += hd; hd = -hd; mirror_y = 1; }
    if (!wd || !hd || ws <= 0 || hs <= 0) return 0;
    /* source rows: for a bottom-up DIB the source origin is its lower-left corner */
    int top = bu ? h - (ys + hs) : ys;
    static u32 rowbuf[8192];
    int last_sy = -1;
    for (int j = 0; j < hd; j++) {
        int y = yd + j + T.oy;
        if (y < T.c.top || y >= T.c.bottom || y < 0 || y >= T.s.h) continue;
        int sy = top + (int)((s64)(mirror_y ? hd - 1 - j : j) * hs / hd);
        if (sy < 0 || sy >= h) continue;
        if (sy != last_sy) {
            const u8 *row = bits + (bu ? h - 1 - sy : sy) * st;
            int n = ws < 8192 ? ws : 8192;
            if (xs + n > w) n = w - xs;
            if (n <= 0) continue;
            dib_row(row, bpp, xs, n, ct, is565, rowbuf);
            last_sy = sy;
        }
        u32 *drow = T.s.pix + y * T.s.stride;
        int fast = wd == ws && !mirror_x && rop == 0xCC0020;
        for (int i = 0; i < wd; i++) {
            int x = xd + i + T.ox;
            if (x < T.c.left || x >= T.c.right || x < 0 || x >= T.s.w) continue;
            int sx = fast ? i : (int)((s64)(mirror_x ? wd - 1 - i : i) * ws / wd);
            if (sx >= w - xs) continue;
            drow[x] = rop == 0xCC0020 ? rowbuf[sx] : rop3(rop, rowbuf[sx], drow[x], 0) & 0xFFFFFF;
        }
    }
    drawn(T.d);
    return hd;
}
A(g_StretchDIBits)(u32 hdc, int xd, int yd, int wd, int hd, int xs, int ys, int ws, int hs, const u8 *bits, const u8 *bmi, u32 usage, u32 rop)
{
    return (u32)dib_draw(hdc, xd, yd, wd, hd, xs, ys, ws, hs, bits, bmi, usage, rop);
}
A(g_SetDIBitsToDevice)(u32 hdc, int xd, int yd, u32 w, u32 h, int xs, int ys, u32 start, u32 lines, const u8 *bits, const u8 *bmi, u32 usage)
{
    (void)start; (void)lines;
    dib_draw(hdc, xd, yd, (int)w, (int)h, xs, ys, (int)w, (int)h, bits, bmi, usage, 0xCC0020);
    return h;
}

/* a bitmap from a resource or a .bmp file (BITMAPINFOHEADER + bits) */
u32 wl_bitmap_from_dib(const u8 *bmi, u32 size)
{
    (void)size;
    int w, h, bpp, bu, is565; u32 ct[256]; const u8 *after;
    read_bmi(bmi, 0, 0, &w, &h, &bpp, &bu, ct, &is565, &after);
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return 0;
    bmp_t *b = new_bmp(w, h);
    if (!b) return 0;
    int st = dib_stride(w, bpp);
    for (int y = 0; y < h; y++) dib_row(after + (bu ? h - 1 - y : y) * st, bpp, 0, w, ct, is565, b->pix + y * w);
    return g_new(GO_BITMAP, b);
}
/* a bitmap's pixels (0xAARRGGBB, alpha only meaningful for 32 bpp), for image lists */
const u32 *wl_bitmap_pixels(u32 hbm, int *w, int *h, int *stride, int *bpp)
{
    bmp_t *b = g_ptr(hbm, GO_BITMAP);
    if (!b || !b->pix) return 0;
    if (b->dib && b->bpp != 32) dib_sync(b);
    *w = b->w; *h = b->h; *stride = b->stride; *bpp = b->dib ? b->bpp : 24;
    return b->pix;
}
int wl_bitmap_size(u32 hbm, int *w, int *h) { bmp_t *b = g_ptr(hbm, GO_BITMAP); if (!b) return 0; *w = b->w; *h = b->h; return 1; }

A(g_ChoosePixelFormat)(u32 hdc, void *p) { (void)hdc; (void)p; return 0; }
A(g_SetPixelFormat)(u32 hdc, int f, void *p) { (void)hdc; (void)f; (void)p; return 0; }
A(g_DescribePixelFormat)(u32 hdc, int f, u32 n, void *p) { (void)hdc; (void)f; (void)n; (void)p; return 0; }
A(g_SwapBuffers)(u32 hdc) { (void)hdc; return 0; }
A(g_GetRegionData)(u32 h, u32 n, void *d) { (void)h; (void)n; (void)d; return 0; }
A(g_CreateEllipticRgn)(int l, int t, int r, int b) { return mk_rgn(l, t, r, b); }
A(g_EqualRgn)(u32 a, u32 b) { rgn_t *x = g_ptr(a, GO_RGN), *y = g_ptr(b, GO_RGN); return x && y && !wl_memcmp(&x->r, &y->r, sizeof(RECT)); }
A(g_RectVisible)(u32 hdc, const RECT *r) { (void)hdc; (void)r; return 1; }
A(g_PtVisible)(u32 hdc, int x, int y) { (void)hdc; (void)x; (void)y; return 1; }
A(g_GetBoundsRect)(u32 hdc, RECT *r, u32 f) { (void)hdc; (void)f; r->left = r->top = 0; r->right = wl_W; r->bottom = wl_H; return 1; }
A(g_StartDocA)(u32 hdc, void *d) { (void)hdc; (void)d; return 0; }
A(g_One1)(u32 a) { (void)a; return 1; }

#define E(n) { #n, (void *)g_##n }
#define EA(n, f) { n, (void *)f }
const wl_export_t wl_exp_gdi[] = {
    E(GetStockObject), E(CreatePen), E(CreatePenIndirect), E(ExtCreatePen), E(CreateSolidBrush), E(CreateHatchBrush),
    E(CreatePatternBrush), E(CreateBrushIndirect), E(CreateDIBPatternBrushPt), E(CreateFontIndirectA), E(CreateFontIndirectW),
    EA("CreateFontIndirectExA", g_CreateFontIndirectA), EA("CreateFontIndirectExW", g_CreateFontIndirectW),
    E(CreateFontA), E(CreateFontW), E(SelectObject), E(DeleteObject), E(GetObjectType), E(GetObjectA), E(GetObjectW),
    EA("GetObject", g_GetObjectA), E(GetCurrentObject), E(SetTextColor), E(GetTextColor), E(SetBkColor), E(GetBkColor),
    E(SetBkMode), E(GetBkMode), E(SetTextAlign), E(GetTextAlign), E(SetROP2), E(GetROP2), E(SetDCBrushColor),
    E(SetDCPenColor), E(GetDCBrushColor), E(SetStretchBltMode), E(GetStretchBltMode), E(SetPolyFillMode), E(SetMapMode),
    E(GetMapMode), E(SetViewportOrgEx), E(SetWindowOrgEx), E(GetViewportOrgEx), E(GetWindowOrgEx), E(OffsetViewportOrgEx),
    E(OffsetWindowOrgEx), E(SetViewportExtEx), EA("SetWindowExtEx", g_SetViewportExtEx), E(SetBrushOrgEx), E(SaveDC), E(RestoreDC),
    E(GetDeviceCaps), E(CreateCompatibleDC), E(CreateDCA), EA("CreateICA", g_CreateDCA), E(DeleteDC), E(GdiFlush), E(GdiSetBatchLimit),
    E(CreateRectRgn), E(CreateRectRgnIndirect), E(CreateRoundRectRgn), E(CreateEllipticRgn), EA("CreateEllipticRgnIndirect", g_CreateRectRgnIndirect),
    E(SetRectRgn), E(CombineRgn), E(GetRgnBox), E(OffsetRgn), E(PtInRegion), E(SelectClipRgn), E(ExtSelectClipRgn),
    E(IntersectClipRect), E(ExcludeClipRect), E(GetClipBox), E(GetClipRgn), E(FillRgn), E(PaintRgn), E(EqualRgn), E(GetRegionData),
    E(RectVisible), E(PtVisible), E(GetBoundsRect),
    E(CreatePalette), E(SelectPalette), E(RealizePalette), E(SetPaletteEntries), E(AnimatePalette), E(GetPaletteEntries),
    E(GetSystemPaletteEntries), E(GetNearestColor), E(GetNearestPaletteIndex), EA("UnrealizeObject", g_One1),
    EA("SetSystemPaletteUse", g_One1), EA("GetSystemPaletteUse", g_One1),
    E(SetPixel), E(SetPixelV), E(GetPixel), E(MoveToEx), E(GetCurrentPositionEx), E(LineTo), E(Polyline), E(PolylineTo),
    E(Polygon), E(PolyPolygon), E(Rectangle), E(RoundRect), E(Ellipse), E(Arc), E(Pie), E(Chord), E(FloodFill), E(ExtFloodFill),
    E(TextOutA), E(TextOutW), E(ExtTextOutA), E(ExtTextOutW), E(GetTextExtentPoint32A), E(GetTextExtentPoint32W),
    EA("GetTextExtentPointA", g_GetTextExtentPoint32A), EA("GetTextExtentPointW", g_GetTextExtentPoint32W),
    E(GetTextExtentExPointA), E(GetTextExtentExPointW), E(GetTextMetricsA), E(GetTextMetricsW), E(GetCharWidthA),
    EA("GetCharWidth32A", g_GetCharWidthA), EA("GetCharWidthW", g_GetCharWidthA), EA("GetCharWidth32W", g_GetCharWidthA),
    E(GetCharABCWidthsA), EA("GetCharABCWidthsW", g_GetCharABCWidthsA), E(GetTextFaceA), E(SetTextCharacterExtra),
    E(AddFontResourceA), EA("AddFontResourceExA", g_AddFontResourceA), E(EnumFontFamiliesA), EA("EnumFontFamiliesExA", g_EnumFontFamiliesA),
    EA("EnumFontsA", g_EnumFontFamiliesA),
    E(CreateCompatibleBitmap), E(CreateDiscardableBitmap), E(CreateBitmap), E(CreateBitmapIndirect), E(CreateDIBSection),
    E(SetDIBColorTable), E(GetDIBColorTable), E(SetDIBits), E(CreateDIBitmap), E(GetDIBits), E(GetBitmapBits), E(SetBitmapBits),
    E(GetBitmapDimensionEx), E(BitBlt), E(StretchBlt), E(PatBlt), E(MaskBlt), E(TransparentBlt), E(AlphaBlend), E(GradientFill),
    EA("GdiTransparentBlt", g_TransparentBlt), EA("GdiAlphaBlend", g_AlphaBlend), EA("GdiGradientFill", g_GradientFill),
    E(StretchDIBits), E(SetDIBitsToDevice), E(ChoosePixelFormat), E(SetPixelFormat), E(DescribePixelFormat), E(SwapBuffers),
    E(StartDocA),
    { 0, 0 }
};
