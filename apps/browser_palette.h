#ifndef PICO_BROWSER_PALETTE_H
#define PICO_BROWSER_PALETTE_H

/* Shared by the desktop compositor and the standalone Browser.  Indices
 * 80..199 and 216..255 have identical RGB values in both modes.  Indices
 * 0..15 are the classic CGA colours; the desktop translates those to its
 * own CGA slot for a windowed app.  Together these are the same 176 colours
 * available to thumbnails, CSS, downloaded images and real video. */
static void browser_cga_palette(unsigned char *pal)
{
    static const unsigned char cga[16][3] = {
        {0,0,0},{0,0,170},{0,170,0},{0,170,170},{170,0,0},{170,0,170},
        {170,85,0},{170,170,170},{85,85,85},{85,85,255},{85,255,85},
        {85,255,255},{255,85,85},{255,85,255},{255,255,85},{255,255,255}
    };
    for (int i = 0; i < 16; i++) for (int k = 0; k < 3; k++)
        pal[i * 3 + k] = cga[i][k];
}

static inline void browser_shared_palette(unsigned char *pal)
{
    for (int r = 0; r < 4; r++) for (int g = 0; g < 6; g++) for (int b = 0; b < 4; b++) {
        int i = 80 + (r * 6 + g) * 4 + b;
        pal[i * 3] = (unsigned char)(r * 85);
        pal[i * 3 + 1] = (unsigned char)(g * 51);
        pal[i * 3 + 2] = (unsigned char)(b * 85);
    }
    for (int i = 0; i < 24; i++) {
        int v = i * 255 / 23;
        pal[(176 + i) * 3] = pal[(176 + i) * 3 + 1] = pal[(176 + i) * 3 + 2] = (unsigned char)v;
    }
    static const unsigned char hue[5][3] = {
        {255,70,60},{70,220,90},{70,130,255},{255,210,60},{230,230,245}
    };
    for (int h = 0; h < 5; h++) for (int s = 0; s < 8; s++) {
        int f = 30 + s * 100 / 7;
        for (int k = 0; k < 3; k++)
            pal[(216 + h * 8 + s) * 3 + k] = (unsigned char)(hue[h][k] * f / 130);
    }
}

static inline void browser_display_palette(unsigned char *pal)
{
    browser_cga_palette(pal);
    browser_shared_palette(pal);
}

/* Map 0..159 to the actual shared palette index. */
static inline unsigned char browser_shared_palette_index(int n)
{
    if (n < 120) return (unsigned char)(80 + n);
    return (unsigned char)(216 + n - 120);
}

/* One neutral rule for CSS/images/video.  All candidates are neutral, so the
 * chroma-weighted distance reduces to absolute luma error.  CGA greys and
 * the 24-entry smooth ramp are both considered, in the same tie order. */
static inline unsigned char browser_neutral_index(const unsigned char *pal, int value)
{
    static const unsigned char cga_grey[4] = { 0, 7, 8, 15 };
    if (value < 0) value = 0; else if (value > 255) value = 255;
    int best = 15, best_error = 256;
    for (int n = 0; n < 28; n++) {
        int i = n < 4 ? cga_grey[n] : 176 + n - 4;
        int error = value - pal[i * 3];
        if (error < 0) error = -error;
        if (error < best_error) { best_error = error; best = i; }
    }
    return (unsigned char)best;
}

#endif
