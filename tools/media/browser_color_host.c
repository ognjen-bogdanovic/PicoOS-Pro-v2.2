/* Exhaustively verify every generated video lookup entry against the same
 * 176-colour direct Browser search, with an independent distance loop too. */
#include <stdio.h>
#include <stdlib.h>
#include "browser_color.h"
#include "browser_palette.h"
#include "browser_video_lut.h"

static const unsigned char cga[16][3] = {
    {0,0,0},{0,0,170},{0,170,0},{0,170,170},{170,0,0},{170,0,170},
    {170,85,0},{170,170,170},{85,85,85},{85,85,255},{85,255,85},
    {85,255,255},{255,85,85},{255,85,255},{255,255,85},{255,255,255}
};

static int distance(int r, int g, int b, int pr, int pg, int pb)
{
    int base = (r-pr)*(r-pr) + (g-pg)*(g-pg) + (b-pb)*(b-pb);
    int o1 = (r-g) - (pr-pg), o2 = (b-g) - (pb-pg);
    return base + o1*o1 + o2*o2;
}

int main(void)
{
    unsigned char pal[768] = {0};
    for (int i = 0; i < 16; i++) for (int k = 0; k < 3; k++) pal[i*3+k] = cga[i][k];
    browser_shared_palette(pal);
    for (int r = 0; r < 32; r++) for (int g = 0; g < 32; g++) for (int b = 0; b < 32; b++) {
        int rv = r*8+4 > 255 ? 255 : r*8+4;
        int gv = g*8+4 > 255 ? 255 : g*8+4;
        int bv = b*8+4 > 255 ? 255 : b*8+4;
        int best = 0, best_d = -1;
        int neutral = rv == gv && gv == bv;
        static const unsigned char grey[4] = {0,7,8,15};
        int candidates = neutral ? 28 : 176;
        for (int n = 0; n < candidates; n++) {
            int idx = neutral ? (n < 4 ? grey[n] : 176 + n - 4) :
                      (n < 16 ? n : browser_shared_palette_index(n - 16));
            int d = distance(rv, gv, bv, pal[idx*3], pal[idx*3+1], pal[idx*3+2]);
            if (best_d < 0 || d < best_d) { best_d = d; best = idx; }
        }
        unsigned key = ((unsigned)r << 10) | ((unsigned)g << 5) | (unsigned)b;
        int direct = browser_color_index(rv, gv, bv);
        if (browser_video_lut[key] != best || direct != best) {
            fprintf(stderr, "colour mismatch at %u: LUT=%u direct=%d independent=%d\n",
                    key, browser_video_lut[key], direct, best);
            return 1;
        }
    }
    unsigned red = browser_video_lut[(31u << 10)];
    if (pal[red*3] <= pal[red*3+1] || pal[red*3] <= pal[red*3+2]) {
        fprintf(stderr, "saturated red was not preserved (index %u)\n", red);
        return 1;
    }
    printf("BROWSER COLOUR LUT HOST CHECKS PASSED (32768/32768 bins, 176 display colours, direct+independent, red index %u)\n", red);
    return 0;
}
