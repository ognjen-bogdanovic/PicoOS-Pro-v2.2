/* Run the real graphical installer app with scripted input and a fake screen.
 * PKI persistence itself is tested separately by pki_host.c with real code. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "picoapp.h"

#define SW 640
#define SH 480
static u32 pixels[SW * SH];
extern const u8 font8x16[256][16];
static picoapi_t fake;
picoapi_t *api = &fake;

#include "../../apps/installer.c"

static int ticks, usb_ok = 1;
static int shot_welcome, shot_options, shot_progress, shot_success, shot_error;
static int steps, opened_id, closed, refreshes;
static int have_selection = 1, open_attempts;
static char pki_err[160];
static const int stage_percent[] = {10, 45, 80, 85, 90, 95, 100};

static void require(int cond, const char *what)
{
    if (!cond) { fprintf(stderr, "FAIL: %s (tick %d screen %d progress %d)\n", what, ticks, screen, progress); exit(1); }
}
static void dump(const char *name)
{
    FILE *f = fopen(name, "wb");
    if (!f) { perror(name); exit(2); }
    fprintf(f, "P6\n%d %d\n255\n", SW, SH);
    for (int i = 0; i < SW * SH; i++) {
        fputc((int)(pixels[i] >> 16), f);
        fputc((int)(pixels[i] >> 8 & 255), f);
        fputc((int)(pixels[i] & 255), f);
    }
    fclose(f);
    fprintf(stderr, "wrote %s\n", name);
}
static u32 colour(int c)
{
    static const u32 cga[16] = {
        0x000000,0x0000AA,0x00AA00,0x00AAAA,0xAA0000,0xAA00AA,0xAA5500,0xAAAAAA,
        0x555555,0x5555FF,0x55FF55,0x55FFFF,0xFF5555,0xFF55FF,0xFFFF55,0xFFFFFF
    };
    return cga[c & 15];
}
static void plot(int x, int y, int c)
{
    if (x >= 0 && y >= 0 && x < SW && y < SH) pixels[y * SW + x] = colour(c);
}
static void f_fill(int x, int y, int w, int h, int c)
{
    for (int yy = y; yy < y + h; yy++) for (int xx = x; xx < x + w; xx++) plot(xx, yy, c);
}
static void f_text(int x, int y, const char *s, int fg, int bg)
{
    for (int k = 0; s[k]; k++) {
        const u8 *g = font8x16[(u8)s[k]];
        for (int r = 0; r < 16; r++) for (int b = 0; b < 8; b++) {
            if (g[r] & (0x80 >> b)) plot(x + k * 8 + b, y + r, fg);
            else if (bg >= 0) plot(x + k * 8 + b, y + r, bg);
        }
    }
}
static int f_gfx_size(int *w, int *h) { *w = SW; *h = SH; return 1; }
static void f_cursor(int on) { (void)on; }
static int f_poll(void)
{
    /* f_poll runs after draw(), so these are the frames actually shown. */
    if (screen == 0 && !shot_welcome) { dump("installer-welcome.ppm"); shot_welcome = 1; }
    else if (screen == 1 && !shot_options) { dump("installer-options.ppm"); shot_options = 1; }
    else if (screen == 3 && !shot_success) { dump("installer-success.ppm"); shot_success = 1; }
    else if (screen == 4 && !shot_error) { dump("installer-no-usb.ppm"); shot_error = 1; }
    if (screen == 0 && shot_welcome) return '\n';
    if (screen == 1 && shot_options) return '\n';
    if (screen == 3 && shot_success && !opened) return '\n';
    if (screen == 3 && opened) return 27;
    if (screen == 4 && shot_error) return 27;
    return 0;
}
static int f_mouse(int *x, int *y, int *b) { (void)x; (void)y; (void)b; return 0; }
static int f_pki_info(pki_info_t *out)
{
    memset(out, 0, sizeof *out);
    if (!have_selection) return 0;
    strcpy(out->title, "TinyTown Deluxe");
    strcpy(out->executable, "TinyTown.pico");
    out->files = 2; out->bytes = 9175;
    return 1;
}
static int f_pki_open(const char *name, pki_info_t *out)
{ (void)name; open_attempts++; require(have_selection, "installer guessed/opened a package without selection"); return f_pki_info(out) ? 0 : -1; }
static int f_pki_step(int icon, int *percent)
{
    require(icon == 1, "desktop option changed unexpectedly");
    if (!usb_ok) {
        strcpy(pki_err, "Verified USB storage is unavailable. Installation was cancelled; nothing is reported as installed.");
        return -1;
    }
    require(steps < 7, "too many PKI steps");
    *percent = stage_percent[steps++];
    return 0;
}
static void f_pki_close(void) { closed++; }
static const char *f_pki_error(void) { return pki_err; }
static int f_persistence(char *status, int max)
{
    if (max > 0) {
        strncpy(status, usb_ok ? "Verified USB saves: mock" : "Persistent USB storage unavailable", (size_t)max - 1);
        status[max - 1] = 0;
    }
    return usb_ok;
}
static const char *f_launch(const char *name)
{
    require(name != NULL, "NULL launch request");
    if (!*name) { refreshes++; return name; }
    require(!strcmp(name, "TinyTown.pico"), "wrong installed app launch requested");
    opened_id = 42;
    return name;
}
static void f_sleep(u32 ms)
{
    require(ms == 10 || ms == 20, "unexpected installer polling delay");
    ticks++;
    if (screen == 2 && progress >= 80 && !shot_progress) {
        /* The frame just drawn was the preceding real 45% stage. */
        dump("installer-progress.ppm");
        shot_progress = 1;
    }
}

static void reset_run(int with_usb)
{
    screen = 0; progress = 0; desktop_icon = 1; opened = 0; need_step = 0; redraw = 1;
    message[0] = 0; pki_err[0] = 0;
    usb_ok = with_usb; steps = 0; opened_id = 0; closed = 0; refreshes = 0;
    shot_welcome = shot_options = shot_progress = shot_success = shot_error = 0;
}

int main(void)
{
    fake.gfx_size = f_gfx_size;
    fake.fill_rect = f_fill;
    fake.text = f_text;
    fake.cursor = f_cursor;
    fake.poll = f_poll;
    fake.mouse_px = f_mouse;
    fake.sleep = f_sleep;
    fake.pki_info = f_pki_info;
    fake.pki_open = f_pki_open;
    fake.pki_step = f_pki_step;
    fake.pki_close = f_pki_close;
    fake.pki_error = f_pki_error;
    fake.persistence = f_persistence;
    fake.win_launch = f_launch;

    reset_run(1);
    require(app_main(0, NULL) == 0, "successful installer run exits cleanly");
    require(shot_welcome && shot_options && shot_progress && shot_success, "not all successful wizard stages were captured");
    require(steps == 7 && progress == 100, "successful wizard did not execute every real stage");
    require(opened_id == 42 && opened == 1, "Open installed app was not exercised");
    require(refreshes == 1, "100% installation did not request exactly one desktop refresh");
    require(closed == 1, "PKI session was not closed");

    /* A fresh run with no persistence must reach the error screen, never success. */
    reset_run(0);
    shot_welcome = shot_options = 1;  /* drive straight through the first two screens */
    require(app_main(0, NULL) == 0, "failed installer run still closes cleanly");
    require(shot_error && !shot_success && progress != 100, "missing USB did not produce the honest error state");
    require(strstr(pki_err, "unavailable") != NULL, "missing USB error was not explained");

    /* No selected package: never guess TinyTownDeluxe.pki or install it. */
    have_selection = 0;
    reset_run(1);
    require(app_main(0, NULL) == 0, "no-selection installer run closes cleanly");
    require(shot_error && !shot_success && steps == 0 && open_attempts == 0,
            "no-selection run opened a fallback package or installed anything");
    require(strstr(message, "Open a .pki package from Files") != NULL,
            "no-selection instructions are not visible");

    printf("INSTALLER GRAPHICAL HOST CHECKS PASSED (welcome/options/progress/success/open/no-USB/no-selection)\n");
    return 0;
}
