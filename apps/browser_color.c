/* Shared, chroma-aware colour conversion for Browser CSS and real images. */
#include "browser_color.h"
#include "browser_palette.h"
#include "browser_video_lut.h"
#include <string.h>

#define COLOR_MAX_W 512

static unsigned char colour_palette[256 * 3];
static int palette_ready;
static int error_rows[2][COLOR_MAX_W * 3];

static void palette_init(void)
{
    if (palette_ready) return;
    browser_display_palette(colour_palette);
    palette_ready = 1;
}

static int distance(int r, int g, int b, int index)
{
    int pr = colour_palette[index * 3], pg = colour_palette[index * 3 + 1];
    int pb = colour_palette[index * 3 + 2];
    int dr = r - pr, dg = g - pg, db = b - pb;
    int o1 = dr - dg, o2 = db - dg;
    return dr * dr + dg * dg + db * db + o1 * o1 + o2 * o2;
}

static int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

int browser_color_index(int r, int g, int b)
{
    palette_init();
    r = clamp8(r); g = clamp8(g); b = clamp8(b);
    int best = 15, best_distance = 0x7fffffff;
    if (r == g && g == b) return browser_neutral_index(colour_palette, r);
    for (int i = 0; i < 256; i++) {
        if (i >= 16 && i < 80) continue;
        if (i >= 200 && i < 216) continue;
        int d = distance(r, g, b, i);
        if (d < best_distance) { best_distance = d; best = i; }
    }
    return best;
}

void browser_color_quantize(const unsigned char *rgb, int width, int height,
                            unsigned char *pixels)
{
    if (!rgb || !pixels || width <= 0 || height <= 0) return;
    palette_init();
    int dither = width <= COLOR_MAX_W;
    if (dither) memset(error_rows, 0, sizeof error_rows);
    for (int y = 0; y < height; y++) {
        int row = y & 1, next = row ^ 1;
        if (dither) memset(error_rows[next], 0, sizeof error_rows[next]);
        for (int x = 0; x < width; x++) {
            int at = (y * width + x) * 3;
            int neutral = rgb[at] == rgb[at + 1] && rgb[at + 1] == rgb[at + 2];
            int r = rgb[at], g = rgb[at + 1], b = rgb[at + 2];
            if (dither && !neutral) {
                r = clamp8(r + error_rows[row][x * 3]);
                g = clamp8(g + error_rows[row][x * 3 + 1]);
                b = clamp8(b + error_rows[row][x * 3 + 2]);
            }
            int key = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
            int index = neutral ? browser_color_index(r, g, b) : browser_video_lut[key];
            pixels[y * width + x] = (unsigned char)index;
            if (!dither || neutral) continue;
            int er = r - colour_palette[index * 3];
            int eg = g - colour_palette[index * 3 + 1];
            int eb = b - colour_palette[index * 3 + 2];
            int errors[3]; errors[0] = er; errors[1] = eg; errors[2] = eb;
            for (int k = 0; k < 3; k++) {
                int e = errors[k];
                if (x + 1 < width) error_rows[row][(x + 1) * 3 + k] += e * 7 / 16;
                if (y + 1 < height) {
                    if (x > 0) error_rows[next][(x - 1) * 3 + k] += e * 3 / 16;
                    error_rows[next][x * 3 + k] += e * 5 / 16;
                    if (x + 1 < width) error_rows[next][(x + 1) * 3 + k] += e / 16;
                }
            }
        }
    }
}

void browser_rgb_to32(const unsigned char *rgb, int count, unsigned int *out)
{
    if (!rgb || !out) return;
    for (int i = 0; i < count; i++, rgb += 3)
        out[i] = ((unsigned)rgb[0] << 16) | ((unsigned)rgb[1] << 8) | rgb[2];
}
