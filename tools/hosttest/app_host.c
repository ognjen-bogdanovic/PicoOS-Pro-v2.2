/* app_host.c -- runs one graphical .pico app on the host with a fake screen.
 * Build: gcc -Iapps -DAPP_SRC='"../../apps/gl3d.c"' app_host.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "picoapp.h"

#ifndef SW
#define SW 640
#endif
#ifndef SH
#define SH 480
#endif
static u8 hpal[768];
static unsigned hfb[SW * SH];
static int hframes, hshots;
static int script_keys[] = { 0 };

static void dump(const char *name)
{
    FILE *f = fopen(name, "wb");
    fprintf(f, "P6\n%d %d\n255\n", SW, SH);
    for (int i = 0; i < SW * SH; i++) { fputc(hfb[i] >> 16, f); fputc((hfb[i] >> 8) & 255, f); fputc(hfb[i] & 255, f); }
    fclose(f);
}
static int f_blit_rect(const u8 *fr, int fw, int fh, int x, int y, int w, int h)
{
    (void)fh;
    for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) {
        const u8 *c = hpal + fr[j * fw + i] * 3;
        hfb[j * SW + i] = (unsigned)c[0] << 16 | (unsigned)c[1] << 8 | c[2];
    }
    return 1;
}
static int f_gfx_mode(int on) { (void)on; return 1; }
static int f_gfx_size(int *w, int *h) { *w = SW; *h = SH; return 1; }
static void f_setpal(const u8 *p) { memcpy(hpal, p, 768); }
static void *f_malloc(size_t n) { return calloc(1, n); }
static void f_free(void *p) { free(p); }
static void f_puts(const char *s) { fputs(s, stdout); }
static u32 f_ms(void) { return (u32)hframes * 16; }
static int f_mouse(int *x, int *y, int *b) { *x = *y = *b = 0; return 0; }
static int f_wheel(void) { return 0; }
static void f_text(int x, int y, const char *s, int fg, int bg) { (void)x; (void)y; (void)s; (void)fg; (void)bg; }

static const char *plan = "";    /* keys fed one per frame, from argv */
static int f_poll(void)
{
    static int last_shot = -1;
    if ((hframes == 30 || hframes == 60 || hframes == 90 || hframes == 120 || hframes == 150) && last_shot != hframes) {
        char n[64]; last_shot = hframes; sprintf(n, "shot%d.ppm", ++hshots); dump(n);
    }
    static int esc_sent;
    if (hframes >= 151 && !esc_sent) { esc_sent = 1; return 27; }
    if (hframes >= 10 && hframes < 10 + (int)strlen(plan) && 0) {}
    static int last_fed = -1;
    int idx = hframes - 5;
    if (idx >= 0 && idx < (int)strlen(plan) && plan[idx] != '~' && last_fed != hframes) {
        last_fed = hframes;
        return (unsigned char)plan[idx];
    }
    return 0;
}
extern const u8 font8x16[256][16];
static const u8 *f_glyph_rows(int c) { return font8x16[(u8)c]; }
static const char *f_tls_error(void) { return "test error"; }
static int f_net_get(const char *url, char *buf, u32 max, u32 *got, char *st, int sm)
{
    (void)sm; (void)url;
    FILE *f = fopen(getenv("PAGE") ? getenv("PAGE") : "page.html", "rb");
    if (!f) return -2;
    *got = (u32)fread(buf, 1, max, f); fclose(f);
    strcpy(st, "HTTP/1.1 200 OK");
    return 0;
}
static int hmx = 0, hmy = 0, hmb = 0;
static int f_mouse_env(int *x, int *y, int *b) { *x = hmx; *y = hmy; *b = hmb; return 1; }
static void mouse_script(void)
{
    const char *m = getenv("MSCRIPT");           /* "frame:x,y,b;frame:x,y,b" */
    while (m && *m) {
        int f, x, y, b, n = 0;
        if (sscanf(m, "%d:%d,%d,%d%n", &f, &x, &y, &b, &n) < 4) break;
        if (f == hframes) { hmx = x; hmy = y; hmb = b; }
        m += n; if (*m == ';') m++;
    }
}
static void f_sleep(u32 ms) { (void)ms; hframes++; mouse_script(); }

picoapi_t fake;
picoapi_t *api = &fake;

#include APP_SRC

int main(int argc, char **argv)
{
    if (argc > 1) plan = argv[1];
    (void)script_keys;
    fake.blit_rect = f_blit_rect; fake.gfx_mode = f_gfx_mode; fake.gfx_size = f_gfx_size;
    fake.setpal = f_setpal; fake.malloc = f_malloc; fake.free = f_free; fake.puts = f_puts;
    fake.ms = f_ms; fake.mouse_px = f_mouse; fake.mouse_wheel = f_wheel; fake.text = f_text;
    fake.poll = f_poll; fake.sleep = f_sleep;
    fake.glyph_rows = f_glyph_rows; fake.tls_error = f_tls_error; fake.net_get = f_net_get; fake.mouse_px = f_mouse_env;
    if (getenv("MOUSE")) sscanf(getenv("MOUSE"), "%d,%d,%d", &hmx, &hmy, &hmb);
    return app_main(0, 0);
}
