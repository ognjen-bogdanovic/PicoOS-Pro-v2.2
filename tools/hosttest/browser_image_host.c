/* Native checks for the real PNG/JPEG decoder and its bounded RGB output. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "browser_image.h"

static unsigned char *load(const char *path, int *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
    if (n <= 0 || n > 2 * 1024 * 1024) exit(2);
    unsigned char *p = (unsigned char *)malloc((size_t)n);
    if (!p || fread(p, 1, (size_t)n, f) != (size_t)n) exit(2);
    fclose(f); *size = (int)n; return p;
}

static void require(int condition, const char *message)
{
    if (!condition) { fprintf(stderr, "FAIL: %s (%s)\n", message, browser_image_error()); exit(1); }
}

static unsigned check_image(const char *path, int w, int h, int colourful)
{
    int n = 0, ow = 0, oh = 0; unsigned char *input = load(path, &n), *rgb = NULL;
    require(browser_image_decode(input, n, w, h, &rgb, &ow, &oh) == 0, path);
    require(rgb && ow == w && oh == h, "decoded dimensions do not match the HTML box");
    unsigned hash = 2166136261u; int chromatic = 0, nonblack = 0;
    for (int i = 0; i < w * h; i++) {
        int r = rgb[i * 3], g = rgb[i * 3 + 1], b = rgb[i * 3 + 2];
        int hi = r > g ? r : g; if (b > hi) hi = b;
        int lo = r < g ? r : g; if (b < lo) lo = b;
        if (hi - lo > 32) chromatic++;
        if (hi > 24) nonblack++;
        hash = (hash ^ r) * 16777619u; hash = (hash ^ g) * 16777619u; hash = (hash ^ b) * 16777619u;
    }
    require(nonblack > w * h / 2, "decoded image is unexpectedly black");
    if (colourful) require(chromatic > w * h / 20, "real colour image became monochrome");
    free(rgb);
    /* A truncated network body must never be presented as a partial picture. */
    rgb = (unsigned char *)1;
    require(browser_image_decode(input, n / 2, w, h, &rgb, &ow, &oh) < 0 && !rgb,
            "truncated image was accepted");
    free(input);
    printf("%s: %dx%d RGB FNV=%08x chromatic=%d nonblack=%d\n", path, w, h, hash, chromatic, nonblack);
    return hash;
}

int main(void)
{
    unsigned png = check_image("tests/web/wikipedia-netherlands-flag.png", 125, 83, 1);
    unsigned jpg = check_image("tests/web/youtube-me-at-the-zoo.jpg", 320, 180, 1);
    unsigned char junk[64]; memset(junk, 0xa5, sizeof junk);
    unsigned char *rgb = (unsigned char *)1; int w = 0, h = 0;
    require(browser_image_decode(junk, sizeof junk, 100, 100, &rgb, &w, &h) < 0 && !rgb,
            "random bytes were accepted as an image");
    require(browser_image_decode(junk, sizeof junk, 0, 100, &rgb, &w, &h) < 0 && !rgb,
            "zero-sized layout was accepted");
    printf("BROWSER IMAGE HOST CHECKS PASSED (PNG FNV=%08x JPEG FNV=%08x)\n", png, jpg);
    return 0;
}
