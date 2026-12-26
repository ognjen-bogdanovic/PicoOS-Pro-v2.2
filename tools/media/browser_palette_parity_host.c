/* Byte-for-byte parity between real YUV video rendering and Browser image
 * quantisation for the identical computed RGB pixels.  No chroma gain or
 * relaxed pixel threshold is used: every palette index must be identical. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "picoapp.h"
#include "browser_color.h"

static picoapi_t fake;
picoapi_t *api = &fake;
#include "../../apps/browser_media.c"

static void require(int cond, const char *what)
{
    if (!cond) { fprintf(stderr, "FAIL: %s\n", what); exit(1); }
}
static int clamp(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

int main(void)
{
    enum { W = 64, H = 32, N = W * H };
    browser_media_t m;
    memset(&m, 0, sizeof m);
    m.width = W; m.height = H; m.cw = W / 2; m.ch = H / 2; m.current = 0;
    m.frame_bytes = W * H * 3 / 2;
    unsigned char *yuv = malloc((size_t)m.frame_bytes);
    unsigned char *rgb = malloc((size_t)N * 3);
    unsigned char *video = malloc(N), *image = malloc(N);
    require(yuv && rgb && video && image, "host allocations");
    m.slots[0].yuv = yuv; m.slots[0].used = 1;
    unsigned char *up = yuv + W * H, *vp = up + (W / 2) * (H / 2);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        yuv[y * W + x] = (unsigned char)(16 + (x * 7 + y * 11) % 220);
    }
    for (int y = 0; y < H / 2; y++) for (int x = 0; x < W / 2; x++) {
        int neutral = (x >= 4 && x < 12 && y >= 2 && y < 10);
        up[y * (W / 2) + x] = neutral ? 128 : (unsigned char)(24 + (x * 29 + y * 17) % 208);
        vp[y * (W / 2) + x] = neutral ? 128 : (unsigned char)(232 - (x * 13 + y * 23) % 208);
    }
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        int luma = yuv[y * W + x] - 16; if (luma < 0) luma = 0;
        int ys = luma * 298;
        int u = up[(y / 2) * (W / 2) + x / 2] - 128;
        int v = vp[(y / 2) * (W / 2) + x / 2] - 128;
        int at = (y * W + x) * 3;
        rgb[at] = (unsigned char)clamp((ys + 409 * v) >> 8);
        rgb[at + 1] = (unsigned char)clamp((ys - 100 * u - 208 * v) >> 8);
        rgb[at + 2] = (unsigned char)clamp((ys + 516 * u) >> 8);
    }

    browser_color_quantize(rgb, W, H, image);
    browser_media_render(&m, video, W, 0, 0, W, H);
    int seen[256] = {0}, unique = 0, neutral_checked = 0;
    for (int i = 0; i < N; i++) {
        if (video[i] != image[i]) {
            fprintf(stderr, "FAIL: palette parity at pixel %d: video=%u image=%u RGB=%u,%u,%u\n",
                    i, video[i], image[i], rgb[i*3], rgb[i*3+1], rgb[i*3+2]);
            return 1;
        }
        if (!seen[video[i]]++) unique++;
        if (rgb[i*3] == rgb[i*3+1] && rgb[i*3+1] == rgb[i*3+2]) {
            int idx = video[i] * 3;
            require(media_palette[idx] == media_palette[idx+1] &&
                    media_palette[idx+1] == media_palette[idx+2],
                    "neutral converted RGB remains neutral");
            neutral_checked++;
        }
    }
    require(unique >= 48, "natural YUV pattern retains broad colour variety");
    require(neutral_checked > 100, "neutral parity path was substantially exercised");
    printf("PASS: %d/%d video/image palette indices identical; %d colours; %d neutral pixels; no chroma gain\n",
           N, N, unique, neutral_checked);
    free(yuv); free(rgb); free(video); free(image);
    return 0;
}
