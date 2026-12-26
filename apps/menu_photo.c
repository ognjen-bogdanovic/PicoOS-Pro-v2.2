/* The built-in photo wallpaper (El Capitan, Yosemite) for the Menu desktop.
 *
 * The photo is stored as a baseline JPEG (tools/mkphotowall.py).  At start-up
 * it is decoded with stb_image, scaled to cover the real desktop area (centre
 * crop, box filter when shrinking, bilinear when enlarging) and converted to
 * the 8-bit desktop palette with serpentine Floyd-Steinberg dithering.
 *
 * Compiled with the Browser's freestanding libc (malloc/free from pico_libc),
 * linked into menu.pico only.  Nothing here touches the screen or files.
 */
#include <stdlib.h>
#include <string.h>
#include "menu_photo.h"
#include "menu_photo_data.h"

#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_THREAD_LOCALS
#define STBI_ASSERT(x) ((void)0)
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#include "stb_image.h"

/* Desktop palette slots that only the gradient themes use. */
int photo_wall_slot(int i)
{
    return i < 16 ? 16 + i : 43 + (i - 16);          /* 16..31, 43..79 */
}
#if 0   /* the 8-bit (256-colour) path: the desktop is true colour now */
static int is_photo_slot(int i) { return (i >= 16 && i <= 31) || (i >= 43 && i <= 79); }

#endif

int photo_wall_ncolors(void) { return PHOTO_WALL_NCOL; }
const unsigned char *photo_wall_colors(void) { return photo_wall_cols; }

#if 0   /* the 8-bit (256-colour) path: the desktop is true colour now */
/* ---- colour lookup: 15-bit RGB -> nearest palette index ---- */
typedef struct { unsigned char lut[32768]; unsigned sum; int mode; int ready; } lut_t;
static lut_t *luts[2];

static unsigned pal_sum(const unsigned char *pal)
{
    unsigned s = 2166136261u;
    for (int i = 0; i < 768; i++) s = (s ^ pal[i]) * 16777619u;
    return s;
}

/* mode 0: every palette entry (photo slots hold photo colours)
 * mode 1: no photo slots (they hold gradient-theme colours right now) */
static const unsigned char *get_lut(const unsigned char *pal, int mode)
{
    unsigned s = pal_sum(pal);
    lut_t *l = luts[mode];
    if (!l) { l = (lut_t *)malloc(sizeof *l); if (!l) return 0; l->ready = 0; luts[mode] = l; }
    if (l->ready && l->sum == s) return l->lut;
    int cand[256], nc = 0;
    for (int i = 0; i < 256; i++) {
        if (mode == 1 && is_photo_slot(i)) continue;
        int dup = 0;
        for (int j = 0; j < nc && !dup; j++) {
            int k = cand[j];
            dup = pal[k * 3] == pal[i * 3] && pal[k * 3 + 1] == pal[i * 3 + 1] && pal[k * 3 + 2] == pal[i * 3 + 2];
        }
        if (!dup) cand[nc++] = i;
    }
    for (int key = 0; key < 32768; key++) {
        int r = ((key >> 10) & 31) * 255 / 31, g = ((key >> 5) & 31) * 255 / 31, b = (key & 31) * 255 / 31;
        int best = cand[0], bd = 0x7fffffff;
        for (int j = 0; j < nc; j++) {
            const unsigned char *p = pal + cand[j] * 3;
            int dr = r - p[0], dg = g - p[1], db = b - p[2];
            int d = 3 * dr * dr + 4 * dg * dg + 2 * db * db;
            if (d < bd) { bd = d; best = cand[j]; }
        }
        l->lut[key] = (unsigned char)best;
    }
    l->sum = s; l->mode = mode; l->ready = 1;
    return l->lut;
}

#endif

/* ---- decoding and a small cached copy for gallery thumbnails ---- */
#define THUMB_W 320
static unsigned char *thumb_rgb;
static int thumb_w, thumb_h;

static unsigned char *decode(int *w, int *h)
{
    int n = 0;
    return stbi_load_from_memory(photo_wall_jpg, (int)photo_wall_jpg_len, w, h, &n, 3);
}

/* Fill one destination row (dw RGB ints) from src, cover-cropped. */
typedef struct {
    const unsigned char *src; int sw, sh;
    int dw, dh;
    /* crop window in source, 16.16 fixed point */
    long cx0, cy0, cw, ch;
} sampler_t;

static void sampler_init(sampler_t *s, const unsigned char *src, int sw, int sh, int dw, int dh)
{
    s->src = src; s->sw = sw; s->sh = sh; s->dw = dw; s->dh = dh;
    /* cover: crop the source to the destination aspect ratio, centred */
    if ((long)sw * dh >= (long)sh * dw) {           /* source wider: crop sides */
        s->ch = (long)sh << 16;
        s->cw = (long)(((long long)sh * dw << 16) / dh);
        s->cx0 = (((long)sw << 16) - s->cw) / 2; s->cy0 = 0;
    } else {                                         /* source taller: crop top/bottom */
        s->cw = (long)sw << 16;
        s->ch = (long)(((long long)sw * dh << 16) / dw);
        s->cy0 = (((long)sh << 16) - s->ch) / 2; s->cx0 = 0;
    }
}

static void sample_row(const sampler_t *s, int y, int *out)
{
    const unsigned char *src = s->src;
    int sw = s->sw, sh = s->sh;
    long fy0 = s->cy0 + (long)((long long)s->ch * y / s->dh);
    long fy1 = s->cy0 + (long)((long long)s->ch * (y + 1) / s->dh);
    int shrink = s->cw > ((long)s->dw << 16);       /* more than one source pixel per pixel */
    for (int x = 0; x < s->dw; x++) {
        long fx0 = s->cx0 + (long)((long long)s->cw * x / s->dw);
        long fx1 = s->cx0 + (long)((long long)s->cw * (x + 1) / s->dw);
        int r = 0, g = 0, b = 0;
        if (shrink) {                                /* box filter over the footprint */
            int x0 = (int)(fx0 >> 16), x1 = (int)((fx1 + 65535) >> 16);
            int y0 = (int)(fy0 >> 16), y1 = (int)((fy1 + 65535) >> 16);
            if (x1 > sw) x1 = sw; if (y1 > sh) y1 = sh;
            if (x1 <= x0) x1 = x0 + 1; if (y1 <= y0) y1 = y0 + 1;
            int n = 0;
            for (int yy = y0; yy < y1; yy++) {
                const unsigned char *p = src + ((long)yy * sw + x0) * 3;
                for (int xx = x0; xx < x1; xx++, p += 3) { r += p[0]; g += p[1]; b += p[2]; n++; }
            }
            r /= n; g /= n; b /= n;
        } else {                                     /* bilinear at the pixel centre */
            long fx = (fx0 + fx1) / 2 - 32768, fy = (fy0 + fy1) / 2 - 32768;
            if (fx < 0) fx = 0; if (fy < 0) fy = 0;
            int ix = (int)(fx >> 16), iy = (int)(fy >> 16);
            int ax = (int)((fx >> 8) & 255), ay = (int)((fy >> 8) & 255);
            if (ix >= sw - 1) { ix = sw - 1; ax = 0; }
            if (iy >= sh - 1) { iy = sh - 1; ay = 0; }
            int ix1 = ix + 1 < sw ? ix + 1 : ix, iy1 = iy + 1 < sh ? iy + 1 : iy;
            const unsigned char *p00 = src + ((long)iy * sw + ix) * 3, *p01 = src + ((long)iy * sw + ix1) * 3;
            const unsigned char *p10 = src + ((long)iy1 * sw + ix) * 3, *p11 = src + ((long)iy1 * sw + ix1) * 3;
            for (int k = 0; k < 3; k++) {
                int top = p00[k] * (256 - ax) + p01[k] * ax;
                int bot = p10[k] * (256 - ax) + p11[k] * ax;
                int v = (top * (256 - ay) + bot * ay) >> 16;
                if (k == 0) r = v; else if (k == 1) g = v; else b = v;
            }
        }
        out[x * 3] = r; out[x * 3 + 1] = g; out[x * 3 + 2] = b;
    }
}

static int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

#if 0   /* the 8-bit (256-colour) path: the desktop is true colour now */
/* Scale + serpentine Floyd-Steinberg into dst (w*h palette indices). */
static int render(const unsigned char *src, int sw, int sh, unsigned char *dst, int w, int h,
                  const unsigned char *pal, const unsigned char *lut)
{
    int *row = (int *)malloc(sizeof(int) * 3 * (size_t)w);
    int *err = (int *)malloc(sizeof(int) * 3 * (size_t)(w + 2) * 2);
    if (!row || !err) { free(row); free(err); return -1; }
    memset(err, 0, sizeof(int) * 3 * (size_t)(w + 2) * 2);
    sampler_t s;
    sampler_init(&s, src, sw, sh, w, h);
    for (int y = 0; y < h; y++) {
        int *cur = err + (y & 1) * 3 * (w + 2) + 3;          /* index -1 .. w valid */
        int *nxt = err + ((y & 1) ^ 1) * 3 * (w + 2) + 3;
        memset(nxt - 3, 0, sizeof(int) * 3 * (size_t)(w + 2));
        sample_row(&s, y, row);
        int ltr = !(y & 1), step = ltr ? 1 : -1;
        for (int i = 0; i < w; i++) {
            int x = ltr ? i : w - 1 - i;
            int r = clamp8(row[x * 3] + cur[x * 3] / 16);
            int g = clamp8(row[x * 3 + 1] + cur[x * 3 + 1] / 16);
            int b = clamp8(row[x * 3 + 2] + cur[x * 3 + 2] / 16);
            int idx = lut[((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)];
            dst[(long)y * w + x] = (unsigned char)idx;
            int e[3] = { r - pal[idx * 3], g - pal[idx * 3 + 1], b - pal[idx * 3 + 2] };
            for (int k = 0; k < 3; k++) {
                cur[(x + step) * 3 + k] += e[k] * 7;
                nxt[(x - step) * 3 + k] += e[k] * 3;
                nxt[x * 3 + k] += e[k] * 5;
                nxt[(x + step) * 3 + k] += e[k];
            }
        }
    }
    free(row); free(err);
    return 0;
}

#endif

/* True colour: scale only, no palette and no dithering needed. */
static int render32(const unsigned char *src, int sw, int sh, unsigned *dst, int w, int h)
{
    int *row = (int *)malloc(sizeof(int) * 3 * (size_t)w);
    if (!row) return -1;
    sampler_t s;
    sampler_init(&s, src, sw, sh, w, h);
    for (int y = 0; y < h; y++) {
        sample_row(&s, y, row);
        unsigned *d = dst + (long)y * w;
        for (int x = 0; x < w; x++)
            d[x] = ((unsigned)clamp8(row[x * 3]) << 16) | ((unsigned)clamp8(row[x * 3 + 1]) << 8) | (unsigned)clamp8(row[x * 3 + 2]);
    }
    free(row);
    return 0;
}

static void make_thumb(const unsigned char *src, int sw, int sh)
{
    if (thumb_rgb) return;
    int tw = THUMB_W, th = THUMB_W * sh / sw;
    unsigned char *t = (unsigned char *)malloc((size_t)tw * th * 3);
    int *row = (int *)malloc(sizeof(int) * 3 * (size_t)tw);
    if (!t || !row) { free(t); free(row); return; }
    sampler_t s;
    sampler_init(&s, src, sw, sh, tw, th);
    for (int y = 0; y < th; y++) {
        sample_row(&s, y, row);
        for (int i = 0; i < tw * 3; i++) t[(y * tw) * 3 + i] = (unsigned char)row[i];
    }
    free(row);
    thumb_rgb = t; thumb_w = tw; thumb_h = th;
}

#if 0   /* the 8-bit (256-colour) path: the desktop is true colour now */
int photo_wall_render(unsigned char *dst, int w, int h, const unsigned char *pal)
{
    if (!dst || w <= 0 || h <= 0 || !pal) return -1;
    const unsigned char *lut = get_lut(pal, 0);
    if (!lut) return -1;
    int sw = 0, sh = 0;
    unsigned char *src = decode(&sw, &sh);
    if (!src || sw <= 0 || sh <= 0) { if (src) stbi_image_free(src); return -1; }
    make_thumb(src, sw, sh);
    int r = render(src, sw, sh, dst, w, h, pal, lut);
    stbi_image_free(src);
    return r;
}

int photo_wall_thumb(unsigned char *dst, int w, int h, const unsigned char *pal, int photo_slots_loaded)
{
    if (!dst || w <= 0 || h <= 0 || !pal) return -1;
    if (!thumb_rgb) {
        int sw = 0, sh = 0;
        unsigned char *src = decode(&sw, &sh);
        if (!src) return -1;
        make_thumb(src, sw, sh);
        stbi_image_free(src);
        if (!thumb_rgb) return -1;
    }
    const unsigned char *lut = get_lut(pal, photo_slots_loaded ? 0 : 1);
    if (!lut) return -1;
    return render(thumb_rgb, thumb_w, thumb_h, dst, w, h, pal, lut);
}

#endif

int photo_wall_render32(unsigned *dst, int w, int h)
{
    if (!dst || w <= 0 || h <= 0) return -1;
    int sw = 0, sh = 0;
    unsigned char *src = decode(&sw, &sh);
    if (!src || sw <= 0 || sh <= 0) { if (src) stbi_image_free(src); return -1; }
    make_thumb(src, sw, sh);
    int r = render32(src, sw, sh, dst, w, h);
    stbi_image_free(src);
    return r;
}

int photo_wall_thumb32(unsigned *dst, int w, int h)
{
    if (!dst || w <= 0 || h <= 0) return -1;
    if (!thumb_rgb) {
        int sw = 0, sh = 0;
        unsigned char *src = decode(&sw, &sh);
        if (!src) return -1;
        make_thumb(src, sw, sh);
        stbi_image_free(src);
        if (!thumb_rgb) return -1;
    }
    return render32(thumb_rgb, thumb_w, thumb_h, dst, w, h);
}
