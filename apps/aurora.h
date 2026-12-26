/* aurora.h -- the "Aurora" look of the PicoOS desktop.
 *
 * True-colour, anti-aliased drawing for the shell: rounded rectangles with smooth
 * edges and gradients, frosted glass (a blurred copy of the wallpaper behind a
 * tinted panel), soft shadows, and a set of icons that are drawn from shapes at
 * ANY size (no bitmaps): squircle tiles with a gloss and a white glyph.
 *
 * Included by menu.c, after the palette, the dirty-rectangle clip (kx0..ky1), the
 * back buffer (bb), the wallpaper (wp) and isqrt_i() exist. It only touches bb.
 * No floating point (the apps have no FPU state): everything is integer, with
 * positions in 1/16 pixel where it matters.
 */
#ifndef AURORA_H
#define AURORA_H

/* ---- plain blending ------------------------------------------------------ */

static inline int ax_clamp(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* a: 0..255 of c over the pixel in bb; clipped to the dirty rectangle */
static inline void ax_px(int x, int y, u32 c, int a)
{
    if (a <= 0 || x < kx0 || x >= kx1 || y < ky0 || y >= ky1) return;
    u32 *p = bb + y * W + x;
    *p = a >= 255 ? c : mix32(*p, c, a + (a >> 7));
}

/* ---- rounded rectangle coverage ----------------------------------------- */

/* 0..255: how much of pixel (px,py) lies inside the rounded rectangle. Straight edges
 * are pixel-aligned (full coverage); only the four corner arcs are anti-aliased. */
static int ax_cov(int px, int py, int x, int y, int w, int h, int r)
{
    if (px < x || py < y || px >= x + w || py >= y + h) return 0;
    int c16x = -1, c16y = -1;
    int p16x = px * 16 + 8, p16y = py * 16 + 8;
    if (p16x < (x + r) * 16) c16x = (x + r) * 16;
    else if (p16x > (x + w - r) * 16) c16x = (x + w - r) * 16;
    if (p16y < (y + r) * 16) c16y = (y + r) * 16;
    else if (p16y > (y + h - r) * 16) c16y = (y + h - r) * 16;
    if (c16x < 0 || c16y < 0) return 255;
    int dx = p16x - c16x, dy = p16y - c16y;
    int d = isqrt_i((unsigned)(dx * dx + dy * dy));
    int cv = ((r * 16 + 8 - d) * 255) / 16;
    return ax_clamp(cv, 0, 255);
}

/* Rounded rectangle, vertical colour gradient ct->cb and vertical alpha gradient at->ab (0..255). */
static void ax_rrx(int x, int y, int w, int h, int r, u32 ct, u32 cb, int at, int ab)
{
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r < 0) r = 0;
    int y0 = y < ky0 ? ky0 : y, y1 = y + h > ky1 ? ky1 : y + h;
    int x0 = x < kx0 ? kx0 : x, x1 = x + w > kx1 ? kx1 : x + w;
    for (int py = y0; py < y1; py++) {
        int t = h > 1 ? (py - y) * 256 / (h - 1) : 0;
        u32 col = ct == cb ? ct : mix32(ct, cb, t);
        int ra = at == ab ? at : at + (ab - at) * t / 256;
        if (ra <= 0) continue;
        int corner_row = py < y + r || py >= y + h - r;
        u32 *p = bb + py * W + x0;
        for (int px = x0; px < x1; px++, p++) {
            int cv = 255;
            if (corner_row && (px < x + r || px >= x + w - r)) cv = ax_cov(px, py, x, y, w, h, r);
            int a = cv * ra / 255;
            if (a <= 0) continue;
            *p = a >= 255 ? col : mix32(*p, col, a + (a >> 7));
        }
    }
}
static void ax_rr(int x, int y, int w, int h, int r, u32 c, int a) { ax_rrx(x, y, w, h, r, c, c, a, a); }

/* One-pixel outline just inside the rounded rectangle. */
static void ax_outline(int x, int y, int w, int h, int r, u32 c, int a)
{
    if (w <= 2 || h <= 2) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    int y0 = y < ky0 ? ky0 : y, y1 = y + h > ky1 ? ky1 : y + h;
    int x0 = x < kx0 ? kx0 : x, x1 = x + w > kx1 ? kx1 : x + w;
    for (int py = y0; py < y1; py++) {
        int band = py < y + r || py >= y + h - r || py < y + 1 || py >= y + h - 1;
        for (int px = x0; px < x1; px++) {
            if (!band && px >= x + 1 && px < x + w - 1) { px = x + w - 2; if (px < x0) px = x0 - 1; continue; }
            int co = ax_cov(px, py, x, y, w, h, r);
            if (co == 0) continue;
            int ci = ax_cov(px, py, x + 1, y + 1, w - 2, h - 2, r > 1 ? r - 1 : 0);
            int cv = co - ci;
            if (cv > 0) ax_px(px, py, c, cv * a / 255);
        }
    }
}

/* Soft shadow under a rounded panel: a few translucent layers that grow outwards. */
static void ax_shadow(int x, int y, int w, int h, int r, int spread, int dy, int strength)
{
    for (int i = spread; i >= 1; i--) {
        int a = strength * (spread - i + 1) / (spread * (spread + 3) / 2 + 1);
        if (a < 2) a = 2;
        ax_rr(x - i, y - i + dy, w + 2 * i, h + 2 * i, r + i, 0x000000, a);
    }
}

/* ---- smooth shapes in 1/16 pixel units ----------------------------------- */

/* dist16: distance from the pixel centre to the centre, in 1/16 px, as a coverage ramp */
static inline int ax_ramp(int edge16, int d16)       /* edge16: where the shape ends */
{
    return ax_clamp(((edge16 + 8 - d16) * 255) / 16, 0, 255);
}

static void ax_disc(int cx16, int cy16, int r16, u32 c, int a)
{
    int x0 = (cx16 - r16) / 16 - 1, x1 = (cx16 + r16) / 16 + 2;
    int y0 = (cy16 - r16) / 16 - 1, y1 = (cy16 + r16) / 16 + 2;
    for (int py = y0; py < y1; py++) {
        if (py < ky0 || py >= ky1) continue;
        for (int px = x0; px < x1; px++) {
            if (px < kx0 || px >= kx1) continue;
            int dx = px * 16 + 8 - cx16, dy = py * 16 + 8 - cy16;
            int d = isqrt_i((unsigned)(dx * dx + dy * dy));
            ax_px(px, py, c, ax_ramp(r16, d) * a / 255);
        }
    }
}

/* mode: 0 full ring, 1 upper half, 2 upward cone (+-45 deg), 4 lower half, 8 right half, 16 rightward cone */
static void ax_ring(int cx16, int cy16, int r16, int t16, u32 c, int a, int mode)
{
    int ro = r16 + t16 / 2 + 16;
    int x0 = (cx16 - ro) / 16 - 1, x1 = (cx16 + ro) / 16 + 2;
    int y0 = (cy16 - ro) / 16 - 1, y1 = (cy16 + ro) / 16 + 2;
    for (int py = y0; py < y1; py++) {
        if (py < ky0 || py >= ky1) continue;
        for (int px = x0; px < x1; px++) {
            if (px < kx0 || px >= kx1) continue;
            int dx = px * 16 + 8 - cx16, dy = py * 16 + 8 - cy16;
            if (mode == 1 && dy > 0) continue;
            if (mode == 4 && dy < 0) continue;
            if (mode == 2 && (dy > 0 || (dx < 0 ? -dx : dx) > -dy)) continue;
            if (mode == 8 && dx < 0) continue;
            if (mode == 16 && (dx < 0 || (dy < 0 ? -dy : dy) > dx)) continue;
            int d = isqrt_i((unsigned)(dx * dx + dy * dy));
            int off = d > r16 ? d - r16 : r16 - d;
            ax_px(px, py, c, ax_ramp(t16 / 2, off) * a / 255);
        }
    }
}

/* thick line with round ends */
static void ax_seg(int ax16, int ay16, int bx16, int by16, int t16, u32 c, int a)
{
    int pad = t16 / 2 + 24;
    int x0 = (ax16 < bx16 ? ax16 : bx16) - pad, x1 = (ax16 > bx16 ? ax16 : bx16) + pad;
    int y0 = (ay16 < by16 ? ay16 : by16) - pad, y1 = (ay16 > by16 ? ay16 : by16) + pad;
    int ex = bx16 - ax16, ey = by16 - ay16;
    int len2 = ex * ex + ey * ey;
    for (int py = y0 / 16; py < y1 / 16 + 1; py++) {
        if (py < ky0 || py >= ky1) continue;
        for (int px = x0 / 16; px < x1 / 16 + 1; px++) {
            if (px < kx0 || px >= kx1) continue;
            int dx = px * 16 + 8 - ax16, dy = py * 16 + 8 - ay16;
            int t = len2 ? (dx * ex + dy * ey) / (len2 / 256 + 1) : 0;     /* 0..256 along the line */
            t = ax_clamp(t, 0, 256);
            int qx = dx - ex * t / 256, qy = dy - ey * t / 256;
            int d = isqrt_i((unsigned)(qx * qx + qy * qy));
            ax_px(px, py, c, ax_ramp(t16 / 2, d) * a / 255);
        }
    }
}

/* filled triangle, 4x4 supersampled */
static void ax_tri(int x0, int y0, int x1, int y1, int x2, int y2, u32 c, int a)   /* 1/16 px */
{
    int minx = x0, maxx = x0, miny = y0, maxy = y0;
    if (x1 < minx) minx = x1; if (x1 > maxx) maxx = x1; if (x2 < minx) minx = x2; if (x2 > maxx) maxx = x2;
    if (y1 < miny) miny = y1; if (y1 > maxy) maxy = y1; if (y2 < miny) miny = y2; if (y2 > maxy) maxy = y2;
    int area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    if (!area) return;
    for (int py = miny / 16; py <= maxy / 16; py++) {
        if (py < ky0 || py >= ky1) continue;
        for (int px = minx / 16; px <= maxx / 16; px++) {
            if (px < kx0 || px >= kx1) continue;
            int in = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    int qx = px * 16 + sx * 4 + 2, qy = py * 16 + sy * 4 + 2;
                    int w0 = (x1 - x0) * (qy - y0) - (qx - x0) * (y1 - y0);
                    int w1 = (x2 - x1) * (qy - y1) - (qx - x1) * (y2 - y1);
                    int w2 = (x0 - x2) * (qy - y2) - (qx - x2) * (y0 - y2);
                    if (area > 0 ? (w0 >= 0 && w1 >= 0 && w2 >= 0) : (w0 <= 0 && w1 <= 0 && w2 <= 0)) in++;
                }
            if (in) ax_px(px, py, c, in * 255 / 16 * a / 255);
        }
    }
}

/* ---- text with alpha ----------------------------------------------------- */

static void ax_text(int x, int y, const char *s, u32 c, int a)
{
    if (y + 16 <= ky0 || y >= ky1 || x >= kx1) return;
    for (; *s; s++, x += 8) {
        if (x + 8 <= kx0) continue;
        if (x >= kx1) break;
        const u8 *g = api->glyph_rows((u8)*s);
        for (int r = 0; r < 16; r++) {
            u8 b = g[r];
            if (!b) continue;
            for (int cc = 0; cc < 8; cc++)
                if (b & (0x80 >> cc)) ax_px(x + cc, y + r, c, a);
        }
    }
}
/* text with a soft dark shadow, for use straight on the wallpaper */
static void ax_text_s(int x, int y, const char *s, u32 c)
{
    ax_text(x + 1, y + 2, s, 0x000000, 70);
    ax_text(x + 1, y + 1, s, 0x000000, 110);
    ax_text(x, y, s, c, 255);
}
static int ax_len(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void ax_text_c(int x, int w, int y, const char *s, u32 c, int a) { ax_text(x + (w - ax_len(s) * 8) / 2, y, s, c, a); }
static void ax_text_cs(int x, int w, int y, const char *s, u32 c) { ax_text_s(x + (w - ax_len(s) * 8) / 2, y, s, c); }

/* ---- frosted glass --------------------------------------------------------
 * wpb is the wallpaper reduced to a quarter and blurred. Glass samples it
 * bilinearly, so the panel shows a soft, colourful haze of what is behind it. */
static u32 *wpb;
static int wpb_w, wpb_h, wpb_dirty = 1;

static void ax_blur_build(void)
{
    int bw = (W + 3) / 4, bh = (H + 3) / 4;
    if (wpb && (bw != wpb_w || bh != wpb_h)) { api->free(wpb); wpb = 0; }
    if (!wpb) {
        wpb = (u32 *)api->malloc((size_t)bw * (size_t)bh * 4 * 2);
        if (!wpb) return;
        wpb_w = bw; wpb_h = bh;
    }
    u32 *tmp = wpb + bw * bh;
    for (int y = 0; y < bh; y++)
        for (int x = 0; x < bw; x++) {
            int r = 0, g = 0, b = 0, n = 0;
            for (int j = 0; j < 4; j++) {
                int sy = y * 4 + j; if (sy >= H) continue;
                for (int i = 0; i < 4; i++) {
                    int sx = x * 4 + i; if (sx >= W) continue;
                    u32 p = wp[sy * W + sx];
                    r += (int)((p >> 16) & 255); g += (int)((p >> 8) & 255); b += (int)(p & 255); n++;
                }
            }
            if (!n) n = 1;
            wpb[y * bw + x] = ((u32)(r / n) << 16) | ((u32)(g / n) << 8) | (u32)(b / n);
        }
    for (int pass = 0; pass < 3; pass++) {            /* three box passes ~ a gaussian */
        for (int y = 0; y < bh; y++)                  /* horizontal, radius 1 */
            for (int x = 0; x < bw; x++) {
                int xm = x > 0 ? x - 1 : 0, xp = x < bw - 1 ? x + 1 : bw - 1;
                u32 a = wpb[y * bw + xm], b = wpb[y * bw + x], c = wpb[y * bw + xp];
                int r = (int)(((a >> 16) & 255) + ((b >> 16) & 255) + ((c >> 16) & 255)) / 3;
                int g = (int)(((a >> 8) & 255) + ((b >> 8) & 255) + ((c >> 8) & 255)) / 3;
                int bl = (int)((a & 255) + (b & 255) + (c & 255)) / 3;
                tmp[y * bw + x] = ((u32)r << 16) | ((u32)g << 8) | (u32)bl;
            }
        for (int y = 0; y < bh; y++)                  /* vertical, radius 1 */
            for (int x = 0; x < bw; x++) {
                int ym = y > 0 ? y - 1 : 0, yp = y < bh - 1 ? y + 1 : bh - 1;
                u32 a = tmp[ym * bw + x], b = tmp[y * bw + x], c = tmp[yp * bw + x];
                int r = (int)(((a >> 16) & 255) + ((b >> 16) & 255) + ((c >> 16) & 255)) / 3;
                int g = (int)(((a >> 8) & 255) + ((b >> 8) & 255) + ((c >> 8) & 255)) / 3;
                int bl = (int)((a & 255) + (b & 255) + (c & 255)) / 3;
                wpb[y * bw + x] = ((u32)r << 16) | ((u32)g << 8) | (u32)bl;
            }
    }
    wpb_dirty = 0;
}

static inline u32 ax_blur_at(int x, int y)
{
    if (!wpb) return 0x303848;
    int u = ax_clamp(x * 64 - 128, 0, (wpb_w - 1) * 256), v = ax_clamp(y * 64 - 128, 0, (wpb_h - 1) * 256);
    int ix = u >> 8, iy = v >> 8, tx = u & 255, ty = v & 255;
    int ix1 = ix + 1 < wpb_w ? ix + 1 : ix, iy1 = iy + 1 < wpb_h ? iy + 1 : iy;
    u32 a = mix32(wpb[iy * wpb_w + ix], wpb[iy * wpb_w + ix1], tx);
    u32 b = mix32(wpb[iy1 * wpb_w + ix], wpb[iy1 * wpb_w + ix1], tx);
    return mix32(a, b, ty);
}

/* Glass panel: blurred wallpaper + a tint, a faint light from above, a bright rim. */
static void ax_glass(int x, int y, int w, int h, int r, u32 tint, int ta, int rim)
{
    if (wpb_dirty) ax_blur_build();
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    int y0 = y < ky0 ? ky0 : y, y1 = y + h > ky1 ? ky1 : y + h;
    int x0 = x < kx0 ? kx0 : x, x1 = x + w > kx1 ? kx1 : x + w;
    for (int py = y0; py < y1; py++) {
        int t = h > 1 ? (py - y) * 256 / (h - 1) : 0;
        int lift = t < 128 ? 22 * (128 - t) / 128 : 0;       /* a little light at the top */
        int corner_row = py < y + r || py >= y + h - r;
        u32 *p = bb + py * W + x0;
        for (int px = x0; px < x1; px++, p++) {
            int cv = 255;
            if (corner_row && (px < x + r || px >= x + w - r)) cv = ax_cov(px, py, x, y, w, h, r);
            if (cv <= 0) continue;
            u32 col = mix32(ax_blur_at(px, py), tint, ta + (ta >> 7));
            if (lift) col = mix32(col, 0xFFFFFF, lift);
            *p = cv >= 255 ? col : mix32(*p, col, cv + (cv >> 7));
        }
    }
    if (rim > 0) {
        ax_outline(x, y, w, h, r, 0xFFFFFF, rim);
    }
}

/* ---- icons ----------------------------------------------------------------- */

enum {
    AX_NONE = 0, AX_PC, AX_FOLDER, AX_USB, AX_TERM, AX_APPS, AX_NET, AX_BROWSER, AX_STORE,
    AX_GEAR, AX_CALC, AX_NOTE, AX_DRAW, AX_DRIVE, AX_CUBE, AX_MAKE, AX_INFO, AX_GAME,
    AX_TASK, AX_CODE, AX_PHOTO, AX_CLOCK, AX_WARN, AX_USER, AX_LETTER, AX_LOGO
};

typedef struct { u32 top, bot; } ax_pair_t;
static const ax_pair_t ax_tint[] = {
    { 0x6CC3FF, 0x2563EB },   /* 0 blue    */
    { 0x5EEAA6, 0x0F9D58 },   /* 1 green   */
    { 0xFFC15A, 0xF2711C },   /* 2 orange  */
    { 0xFF8DA0, 0xE0245E },   /* 3 pink    */
    { 0xC3A4FF, 0x6D3FE0 },   /* 4 violet  */
    { 0x5FE3E0, 0x0E8FA3 },   /* 5 teal    */
    { 0xFFE680, 0xF2B200 },   /* 6 yellow  */
    { 0xA9B4C8, 0x5C677C },   /* 7 slate   */
    { 0x4B5368, 0x161A25 },   /* 8 night   */
    { 0x95A0FF, 0x4338CA },   /* 9 indigo  */
};
#define AX_NTINT ((int)(sizeof ax_tint / sizeof ax_tint[0]))

static int ax_kind_tint(int kind)
{
    switch (kind) {
    case AX_PC: return 0;     case AX_FOLDER: return 6;  case AX_USB: return 5;   case AX_TERM: return 8;
    case AX_APPS: return 4;   case AX_NET: return 0;     case AX_BROWSER: return 5; case AX_STORE: return 3;
    case AX_GEAR: return 7;   case AX_CALC: return 1;    case AX_NOTE: return 6;  case AX_DRAW: return 3;
    case AX_DRIVE: return 0;  case AX_CUBE: return 4;    case AX_MAKE: return 2;  case AX_INFO: return 5;
    case AX_GAME: return 3;   case AX_TASK: return 1;    case AX_CODE: return 9;  case AX_PHOTO: return 5;
    case AX_CLOCK: return 7;  case AX_WARN: return 2;    case AX_USER: return 7;  case AX_LOGO: return 9;
    }
    return 0;
}

/* The tile every icon sits on: a squircle with depth. */
static void ax_tile(int x, int y, int s, u32 top, u32 bot)
{
    int r = s * 15 / 64; if (r < 4) r = 4;
    int sh = s / 14 + 1;
    ax_rr(x - 1, y + sh - 1, s + 2, s + 2, r + 2, 0x000000, 16);      /* soft shadow */
    ax_rr(x, y + sh, s, s, r, 0x000000, 40);
    ax_rrx(x, y, s, s, r, top, bot, 255, 255);                         /* colour */
    ax_rrx(x + 1, y + 1, s - 2, s * 11 / 20, r - 1, 0xFFFFFF, 0xFFFFFF, 84, 0);   /* gloss */
    ax_rrx(x, y + s * 11 / 20, s, s - s * 11 / 20, r, 0x000000, 0x000000, 0, 46);  /* shade */
    ax_outline(x, y, s, s, r, 0xFFFFFF, 70);                           /* light rim */
}

/* glyph state: colour/alpha, and whether this is the shadow pass */
static u32 ax_gc; static int ax_ga, ax_gpass, ax_gdy16;
static void ax_gcol(u32 c, int a) { if (!ax_gpass) return; ax_gc = c; ax_ga = a; }

static void ax_g_disc(int cx, int cy, int r)             { ax_disc(cx, cy + ax_gdy16, r, ax_gc, ax_ga); }
static void ax_g_ring(int cx, int cy, int r, int t, int m) { ax_ring(cx, cy + ax_gdy16, r, t, ax_gc, ax_ga, m); }
static void ax_g_seg(int a, int b, int c, int d, int t)  { ax_seg(a, b + ax_gdy16, c, d + ax_gdy16, t, ax_gc, ax_ga); }
static void ax_g_tri(int a, int b, int c, int d, int e, int f)
                                                         { ax_tri(a, b + ax_gdy16, c, d + ax_gdy16, e, f + ax_gdy16, ax_gc, ax_ga); }
static void ax_g_box(int x, int y, int w, int h, int r)  { ax_rr(x, y + (ax_gdy16 + 8) / 16, w, h, r, ax_gc, ax_ga); }

/* Glyphs are designed on a 64 x 64 grid and scaled to the tile. */
static void ax_glyph(int kind, int x, int y, int s, u32 tile_mid)
{
#define F(v)   (((v) * s * 16 + 32) / 64)
#define PXU(v) (((v) * s + 32) / 64)
#define X16(v) (x * 16 + F(v))
#define Y16(v) (y * 16 + F(v))
#define GD(cx, cy, r)         ax_g_disc(X16(cx), Y16(cy), F(r))
#define GR(cx, cy, r, t, m)   ax_g_ring(X16(cx), Y16(cy), F(r), F(t), m)
#define GS(a, b, c, d, t)     ax_g_seg(X16(a), Y16(b), X16(c), Y16(d), F(t))
#define GT(a, b, c, d, e, f)  ax_g_tri(X16(a), Y16(b), X16(c), Y16(d), X16(e), Y16(f))
#define GB(bx, by, bw, bh, br) ax_g_box(x + PXU(bx), y + PXU(by), PXU(bw), PXU(bh), PXU(br))
    for (int pass = 0; pass < 2; pass++) {
        ax_gpass = pass == 0 ? 0 : 1;
        if (pass == 0) { ax_gc = 0x000000; ax_ga = 54; ax_gdy16 = F(2); }
        else { ax_gc = 0xFFFFFF; ax_ga = 255; ax_gdy16 = 0; }
        if (pass == 0) ax_gpass = 0;
        switch (kind) {
        case AX_PC:
            ax_gcol(0xFFFFFF, 255); GB(11, 13, 42, 29, 5);
            ax_gcol(0x1F4FC4, 255); GB(15, 17, 34, 21, 3);
            ax_gcol(0xFFFFFF, 60);  GT(15, 17, 33, 17, 15, 33);
            ax_gcol(0xFFFFFF, 255); GB(28, 42, 8, 6, 1); GB(19, 47, 26, 4, 2);
            break;
        case AX_FOLDER:
            ax_gcol(0xFFFFFF, 170); GB(10, 15, 21, 12, 4);
            ax_gcol(0xFFFFFF, 255); GB(8, 22, 48, 30, 6);
            ax_gcol(0xFFF3C4, 255); GB(8, 29, 48, 23, 6);
            break;
        case AX_USB:
            ax_gcol(0xFFFFFF, 255);
            GS(32, 18, 32, 46, 4);
            GD(32, 49, 6);
            for (int k = 0; k < 8; k++) GS(32 - (k * 3 / 4 + 1), 9 + k, 32 + (k * 3 / 4 + 1), 9 + k, 2);
            GS(32, 38, 21, 31, 3); GB(15, 22, 10, 10, 2);
            GS(32, 31, 43, 25, 3); GD(43, 21, 5);
            break;
        case AX_TERM:
            ax_gcol(0x5EEAA6, 255); GS(17, 24, 29, 33, 5); GS(29, 33, 17, 42, 5);
            ax_gcol(0xFFFFFF, 255); GS(34, 43, 47, 43, 4);
            break;
        case AX_APPS:
            ax_gcol(0xFFFFFF, 250); GB(13, 13, 17, 17, 5); GB(34, 13, 17, 17, 5);
            ax_gcol(0xFFFFFF, 205); GB(13, 34, 17, 17, 5);
            ax_gcol(0xFFFFFF, 250); GB(34, 34, 17, 17, 5);
            break;
        case AX_NET:
            ax_gcol(0xFFFFFF, 255); GD(32, 46, 4);
            GR(32, 46, 11, 4, 2); GR(32, 46, 19, 4, 2); GR(32, 46, 27, 4, 2);
            break;
        case AX_BROWSER:
            ax_gcol(0xFFFFFF, 255); GR(32, 32, 21, 4, 0);
            ax_gcol(0xFF5A5F, 255); GT(44, 20, 28, 28, 36, 36);
            ax_gcol(0xFFFFFF, 255); GT(20, 44, 28, 28, 36, 36);
            break;
        case AX_STORE:
            ax_gcol(0xFFFFFF, 255); GB(15, 25, 34, 26, 6);
            GR(32, 25, 8, 3, 1);
            ax_gcol(tile_mid, 255); GD(26, 35, 2); GD(38, 35, 2);
            break;
        case AX_GEAR:
            ax_gcol(0xFFFFFF, 255);
            { static const int dx[8] = { 1000, 707, 0, -707, -1000, -707, 0, 707 };
              static const int dy[8] = { 0, 707, 1000, 707, 0, -707, -1000, -707 };
              for (int k = 0; k < 8; k++)
                  GS(32 + dx[k] * 15 / 1000, 32 + dy[k] * 15 / 1000, 32 + dx[k] * 21 / 1000, 32 + dy[k] * 21 / 1000, 7); }
            GR(32, 32, 13, 7, 0);
            break;
        case AX_CALC:
            ax_gcol(0xFFFFFF, 255); GB(15, 10, 34, 44, 6);
            ax_gcol(tile_mid, 255); GB(20, 15, 24, 10, 3);
            ax_gcol(tile_mid, 120);
            for (int j = 0; j < 3; j++) for (int i = 0; i < 3; i++) GB(20 + i * 8, 30 + j * 7, 6, 5, 2);
            break;
        case AX_NOTE:
            ax_gcol(0xFFFFFF, 255); GB(15, 9, 34, 46, 5);
            ax_gcol(0xD6A100, 255); GB(21, 22, 22, 3, 1); GB(21, 30, 22, 3, 1); GB(21, 38, 15, 3, 1);
            break;
        case AX_DRAW:
            ax_gcol(0xFFFFFF, 255); GS(20, 45, 42, 22, 8);
            ax_gcol(0xFFD166, 255); GD(17, 48, 6);
            ax_gcol(0xFFFFFF, 190); GS(40, 46, 52, 46, 4);
            break;
        case AX_DRIVE:
            ax_gcol(0xFFFFFF, 255); GD(23, 38, 10); GD(35, 31, 13); GD(46, 39, 8); GB(20, 37, 32, 11, 5);
            break;
        case AX_CUBE:
            ax_gcol(0xFFFFFF, 255); GT(32, 10, 51, 21, 32, 32); GT(32, 10, 13, 21, 32, 32);
            ax_gcol(0xFFFFFF, 205); GT(13, 24, 31, 35, 31, 54); GT(13, 24, 13, 44, 31, 54);
            ax_gcol(0xFFFFFF, 150); GT(51, 24, 33, 35, 33, 54); GT(51, 24, 51, 44, 33, 54);
            break;
        case AX_MAKE:
            ax_gcol(0xFFFFFF, 255); GS(20, 47, 37, 30, 7); GS(30, 22, 46, 38, 14);
            break;
        case AX_INFO:
            ax_gcol(0xFFFFFF, 255); GR(32, 32, 20, 4, 0); GD(32, 22, 3); GS(32, 30, 32, 43, 4);
            break;
        case AX_GAME:
            ax_gcol(0xFFFFFF, 255); GB(8, 22, 48, 26, 13);
            ax_gcol(0xBE123C, 255); GS(21, 28, 21, 42, 4); GS(14, 35, 28, 35, 4);
            ax_gcol(0xFFB3C2, 255); GD(41, 30, 4); GD(47, 37, 4);
            break;
        case AX_TASK:
            ax_gcol(0xFFFFFF, 255); GB(13, 33, 9, 17, 2); GB(27, 21, 9, 29, 2); GB(41, 13, 9, 37, 2);
            ax_gcol(0xFFFFFF, 150); GB(10, 52, 44, 3, 1);
            break;
        case AX_CODE:
            ax_gcol(0xFFFFFF, 255);
            GS(24, 22, 14, 32, 4); GS(14, 32, 24, 42, 4);
            GS(40, 22, 50, 32, 4); GS(50, 32, 40, 42, 4);
            ax_gcol(0xFFFFFF, 190); GS(35, 18, 29, 46, 3);
            break;
        case AX_PHOTO:
            ax_gcol(0xFFE066, 255); GD(45, 20, 6);
            ax_gcol(0xFFFFFF, 255); GT(9, 50, 25, 24, 41, 50);
            ax_gcol(0xFFFFFF, 215); GT(28, 50, 41, 31, 55, 50);
            break;
        case AX_CLOCK:
            ax_gcol(0xFFFFFF, 255); GR(32, 32, 19, 4, 0); GS(32, 32, 32, 20, 3); GS(32, 32, 41, 37, 3);
            break;
        case AX_WARN:
            ax_gcol(0xFFFFFF, 255); GS(32, 14, 32, 35, 6); GD(32, 46, 4);
            break;
        case AX_USER:
            ax_gcol(0xFFFFFF, 255); GD(32, 25, 10); GB(15, 39, 34, 20, 10);
            break;
        case AX_LOGO:
            ax_gcol(0xFFFFFF, 255); GB(12, 12, 18, 18, 5); GB(34, 12, 18, 18, 5);
            GB(12, 34, 18, 18, 5); GB(34, 34, 18, 18, 5);
            break;
        }
    }
    ax_gpass = 1;
#undef F
#undef PXU
#undef X16
#undef Y16
#undef GD
#undef GR
#undef GS
#undef GT
#undef GB
}

/* Any icon, at any size: a tile in the kind's colour with its glyph. tint < 0 -> the kind's own. */
static void ax_icon(int kind, int x, int y, int s, int tint)
{
    if (tint < 0 || tint >= AX_NTINT) tint = ax_kind_tint(kind);
    ax_pair_t c = ax_tint[tint];
    if (kind == AX_USER) {                                   /* a round avatar */
        ax_rr(x - 1, y + 1, s + 2, s + 2, s / 2 + 1, 0x000000, 28);
        ax_rrx(x, y, s, s, s / 2, c.top, c.bot, 255, 255);
        ax_glyph(kind, x, y, s, mix32(c.top, c.bot, 128));
        ax_outline(x, y, s, s, s / 2, 0xFFFFFF, 80);
        return;
    }
    ax_tile(x, y, s, c.top, c.bot);
    ax_glyph(kind, x, y, s, mix32(c.top, c.bot, 128));
}

/* A tile with a big letter, for programs that have no glyph of their own. */
static void ax_icon_letter(char letter, int x, int y, int s, int hash)
{
    int ti = hash < 0 ? -hash : hash;
    static const int pick[7] = { 0, 1, 2, 3, 4, 5, 9 };
    ax_pair_t c = ax_tint[pick[ti % 7]];
    ax_tile(x, y, s, c.top, c.bot);
    char b[2]; b[0] = letter; b[1] = 0;
    int k = s >= 64 ? 3 : (s >= 36 ? 2 : 1);
    int tx = x + (s - 8 * k) / 2, ty = y + (s - 16 * k) / 2;
    u32 sh = 0x000000;
    for (int r = 0; r < 16; r++) {
        const u8 *g = api->glyph_rows((u8)letter);
        for (int cc = 0; cc < 8; cc++)
            if (g[r] & (0x80 >> cc)) {
                ax_rr(tx + cc * k, ty + r * k + (k + 1) / 2, k, k, 0, sh, 60);
                ax_rr(tx + cc * k, ty + r * k, k, k, 0, 0xFFFFFF, 255);
            }
    }
    (void)b;
}

/* the shell's palette on glass */
#define UI_INK   0xF4F6FA
#define UI_DIM   0xA3ACBD
#define UI_GLASS 0x0C1019

#endif
