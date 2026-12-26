/* Execute the real windowed YUV -> RGB -> 8-bit palette renderer on host.
 * No decoder or LUT-only shortcut: known limited-range BT.601 bars are fed
 * through browser_media_render() and the resulting palette colours checked. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "picoapp.h"

static picoapi_t fake;
picoapi_t *api = &fake;
#include "../../apps/browser_media.c"
#include "../../apps/browser_palette.h"

static const unsigned char bars[8][3] = {
    {235,128,128}, {210,16,146}, {170,166,16}, {145,54,34},
    {63,222,202}, {81,90,240}, {41,240,110}, {16,128,128}
};
static const unsigned char full_rgb[8][3] = {
    {255,255,255}, {255,255,0}, {0,255,255}, {0,255,0},
    {255,0,255}, {255,0,0}, {0,0,255}, {0,0,0}
};
static const char *names[8] = {"white","yellow","cyan","green","magenta","red","blue","black"};

static void require(int cond, const char *what)
{
    if (!cond) { fprintf(stderr, "FAIL: %s\n", what); exit(1); }
}

int main(void)
{
    enum { BW = 16, BH = 4 };
    browser_media_t m;
    memset(&m, 0, sizeof m);
    m.width = BW; m.height = BH; m.cw = BW / 2; m.ch = BH / 2;
    m.slots[0].used = 1;
    unsigned char *yuv = (unsigned char *)malloc(BW * BH * 3 / 2);
    require(yuv != NULL, "host YUV allocation");
    m.slots[0].yuv = yuv;
    unsigned char *u = yuv + BW * BH;
    unsigned char *v = u + (BW / 2) * (BH / 2);
    for (int bar = 0; bar < 8; bar++) {
        for (int y = 0; y < BH; y++) for (int x = 0; x < 2; x++)
            yuv[y * BW + bar * 2 + x] = bars[bar][0];
        for (int y = 0; y < BH / 2; y++) {
            u[y * (BW / 2) + bar] = bars[bar][1];
            v[y * (BW / 2) + bar] = bars[bar][2];
        }
    }
    unsigned char out[BW * BH];
    unsigned char palette[768];
    memset(palette, 0, sizeof palette);
    browser_display_palette(palette);
    browser_media_render(&m, out, BW, 0, 0, BW, BH);

    int chromatic = 0, exact_dominant = 0;
    unsigned total_error = 0;
    for (int bar = 0; bar < 8; bar++) {
        unsigned idx = out[BW + bar * 2];
        const unsigned char *rgb = palette + idx * 3;
        int spread = 0;
        for (int c = 0; c < 3; c++) {
            int lo = rgb[0], hi = rgb[0];
            for (int k = 1; k < 3; k++) { if (rgb[k] < lo) lo = rgb[k]; if (rgb[k] > hi) hi = rgb[k]; }
            spread = hi - lo;
            int expected = full_rgb[bar][c];
            int error = rgb[c] - expected; if (error < 0) error = -error;
            total_error += (unsigned)error;
        }
        if (bar != 0 && bar != 7 && spread >= 48) chromatic++;
        if (bar >= 1 && bar <= 6) {
            int dominant = bar == 1 ? (rgb[0] > 160 && rgb[1] > 160 && rgb[2] < 160) :
                           bar == 2 ? (rgb[1] > 140 && rgb[2] > 140 && rgb[0] < 160) :
                           bar == 3 ? (rgb[1] > rgb[0] && rgb[1] > rgb[2]) :
                           bar == 4 ? (rgb[0] > rgb[1] && rgb[2] > rgb[1]) :
                           bar == 5 ? (rgb[0] > rgb[1] && rgb[0] > rgb[2]) :
                                      (rgb[2] > rgb[0] && rgb[2] > rgb[1]);
            exact_dominant += dominant;
        }
        printf("  %-7s idx=%3u rgb=%3u,%3u,%3u spread=%d\n",
               names[bar], idx, rgb[0], rgb[1], rgb[2], spread);
    }
    require(chromatic == 6 && exact_dominant == 6,
            "all six chromatic bars retain colour and the correct dominant channels");
    require(total_error < 2000, "palette colour error stays within a bounded 8-bit approximation");

    /* Neutral input must remain neutral; chroma boost or a colour matrix must
     * never manufacture a colour cast for grey/white/black pixels. */
    for (int i = 0; i < BW * BH; i++) yuv[i] = 81;
    for (int i = 0; i < BW * BH / 2; i++) u[i] = v[i] = 128;
    browser_media_render(&m, out, BW, 0, 0, BW, BH);
    const unsigned char *grey = palette + out[0] * 3;
    int glo = grey[0], ghi = grey[0];
    for (int i = 1; i < 3; i++) { if (grey[i] < glo) glo = grey[i]; if (grey[i] > ghi) ghi = grey[i]; }
    require(ghi - glo <= 4, "neutral YUV remains neutral after conversion and quantisation");
    printf("PASS: YUV-plane render contract, six chromatic bars, channel direction and neutral grey (error=%u)\n",
           total_error);
    free(yuv);
    return 0;
}
