/* Direct PNG/JPEG viewer, original-image saving and persistent PWL wallpaper. */
#include "picoapp.h"
#include "browser_viewer.h"
#include "browser_image.h"
#include "browser_color.h"
#include "browser_download.h"
#include <string.h>

static void copy_text(char *out, int max, const char *in)
{
    if (!out || max <= 0) return;
    int n = 0; if (in) while (in[n] && n < max - 1) { out[n] = in[n]; n++; }
    out[n] = 0;
}
static void status_text(browser_viewer_t *v, const char *text)
{
    copy_text(v->status, sizeof v->status, text);
}

void browser_viewer_close(browser_viewer_t *v)
{
    if (!v) return;
    if (v->original) api->free(v->original);
    if (v->pixels) api->free(v->pixels);
    memset(v, 0, sizeof *v);
}

static int decode_owned(browser_viewer_t *v, unsigned char *data, int size,
                        int maxw, int maxh)
{
    int sw = 0, sh = 0;
    if (browser_image_dimensions(data, size, &sw, &sh) < 0) {
        status_text(v, browser_image_error()); api->free(data); return -1;
    }
    int dw = sw, dh = sh;
    if (dw > maxw || dh > maxh) {
        if (maxw * sh <= maxh * sw) { dw = maxw; dh = sh * dw / sw; }
        else { dh = maxh; dw = sw * dh / sh; }
    }
    if (dw < 1) dw = 1; if (dh < 1) dh = 1;
    unsigned char *rgb = 0;
    if (browser_image_decode(data, size, dw, dh, &rgb, &dw, &dh) < 0 || !rgb) {
        status_text(v, browser_image_error()); api->free(data); api->free(rgb); return -1;
    }
    unsigned int *pixels = (unsigned int *)api->malloc((unsigned)(dw * dh) * 4);
    if (!pixels) {
        status_text(v, "Not enough memory for the aspect-correct image view.");
        api->free(rgb); api->free(data); return -36;
    }
    browser_rgb_to32(rgb, dw * dh, pixels);
    api->free(rgb);
    v->original = data; v->original_size = size;
    v->pixels = pixels; v->width = dw; v->height = dh; v->active = 1;
    status_text(v, "Image opened. Save keeps the original PNG/JPEG bytes.");
    return 0;
}

int browser_viewer_open_url(browser_viewer_t *v, const char *url, int maxw, int maxh)
{
    if (!v || !url || maxw < 1 || maxh < 1 || !api->net_get) return -1;
    browser_viewer_close(v);
    copy_text(v->source, sizeof v->source, url);
    browser_download_basename(url, v->name, sizeof v->name);
    unsigned char *data = (unsigned char *)api->malloc(BROWSER_DOWNLOAD_CAP);
    if (!data) { status_text(v, "Not enough memory for this image download."); return -36; }
    unsigned got = 0; char status[80]; status[0] = 0;
    int r = api->net_get(url, (char *)data, BROWSER_DOWNLOAD_CAP, &got, status, sizeof status);
    if (r < 0 || got < 8 || got > BROWSER_DOWNLOAD_CAP) {
        api->free(data); status_text(v, "Image download failed or was incomplete."); return r < 0 ? r : -33;
    }
    return decode_owned(v, data, (int)got, maxw, maxh);
}

static int local_file_size(const char *name, unsigned *size)
{
    if (!api->files) return -1;
    for (int i = 0; i < 256; i++) {
        char other[32]; unsigned bytes = 0;
        if (api->files(i, other, &bytes) <= 0) break;
        if (!strcmp(other, name)) { *size = bytes; return 0; }
    }
    return -1;
}

int browser_viewer_open_file(browser_viewer_t *v, const char *name, int maxw, int maxh)
{
    if (!v || !name || maxw < 1 || maxh < 1 || !api->fs_read) return -1;
    browser_viewer_close(v);
    copy_text(v->source, sizeof v->source, "file:"); copy_text(v->source + 5, sizeof v->source - 5, name);
    copy_text(v->name, sizeof v->name, name);
    unsigned size = 0;
    if (local_file_size(name, &size) < 0 || !size || size > BROWSER_DOWNLOAD_CAP) {
        status_text(v, "Image is missing, empty, or larger than 2 MiB."); return -33;
    }
    unsigned char *data = (unsigned char *)api->malloc(BROWSER_DOWNLOAD_CAP);
    if (!data) { status_text(v, "Not enough memory for this image."); return -36; }
    int got = api->fs_read(name, (char *)data, BROWSER_DOWNLOAD_CAP);
    if (got != (int)size) { api->free(data); status_text(v, "The saved image could not be read completely."); return -1; }
    int r = decode_owned(v, data, (int)size, maxw, maxh);
    if (r == 0) v->saved = 1;
    return r;
}

int browser_viewer_save(browser_viewer_t *v)
{
    if (!v || !v->active || !v->original) return -1;
    if (v->saved) {
        copy_text(v->status, sizeof v->status, "Already saved as ");
        int n = (int)strlen(v->status); copy_text(v->status + n, sizeof v->status - n, v->name); return 0;
    }
    char saved[32];
    int r = browser_download_save(v->name, v->original, (unsigned)v->original_size, saved, sizeof saved);
    if (r < 0) { status_text(v, browser_download_error(r)); return r; }
    copy_text(v->name, sizeof v->name, saved); v->saved = 1;
    copy_text(v->status, sizeof v->status, "Saved and verified: "); copy_text(v->status + 20, sizeof v->status - 20, saved);
    return 0;
}

static int persistence_ready(void)
{
    char status[64]; return api->persistence && api->persistence(status, sizeof status) > 0;
}

int browser_viewer_set_wallpaper(browser_viewer_t *v)
{
    if (!v || !v->active || !v->pixels) return -1;
    if (!persistence_ready()) { status_text(v, browser_download_error(-30)); return -30; }
    unsigned size = 8u + (unsigned)v->width * (unsigned)v->height;
    unsigned char *pwl = (unsigned char *)api->malloc(size);
    if (!pwl) { status_text(v, "Not enough memory for the wallpaper image."); return -36; }
    pwl[0] = 'P'; pwl[1] = 'W'; pwl[2] = 'L'; pwl[3] = '1';
    pwl[4] = (unsigned char)v->width; pwl[5] = (unsigned char)(v->width >> 8);
    pwl[6] = (unsigned char)v->height; pwl[7] = (unsigned char)(v->height >> 8);
    memcpy(pwl + 8, v->pixels, size - 8);
    int r = api->fs_write("wallpaper.img", (const char *)pwl, size);
    unsigned char *verify = 0;
    if (r == (int)size) {
        verify = (unsigned char *)api->malloc(size);
        if (!verify) r = -36;
        else {
            int got = api->fs_read("wallpaper.img", (char *)verify, size);
            if (got != (int)size || memcmp(verify, pwl, size)) r = -31;
            api->free(verify);
        }
    }
    api->free(pwl);
    if (r != (int)size) {
        status_text(v, r == -36 ? "Not enough memory to verify wallpaper." : "Wallpaper image saving or readback failed.");
        return r < 0 ? r : -31;
    }
    static const char config[] = "WALLPAPER 1\n99\n";
    r = api->fs_write("wallpaper.cfg", config, (unsigned)sizeof(config) - 1);
    char check[sizeof config];
    if (r != (int)sizeof(config) - 1 || api->fs_read("wallpaper.cfg", check, sizeof check) != (int)sizeof(config) - 1 ||
        memcmp(check, config, sizeof(config) - 1)) {
        status_text(v, "Wallpaper image saved, but wallpaper.cfg verification failed."); return -31;
    }
    if (api->win_launch && api->win_launch("@wallpaper"))
        status_text(v, "Wallpaper applied and saved. The 12-theme chooser remains available.");
    else status_text(v, "Wallpaper saved; it will be applied at the next startup.");
    return 0;
}

void browser_viewer_render(const browser_viewer_t *v, unsigned int *fb, int fbw,
                           int x, int y, int w, int h)
{
    if (!fb || w <= 0 || h <= 0) return;
    for (int row = 0; row < h; row++) memset(fb + (y + row) * fbw + x, 0, (unsigned)w * 4);
    if (!v || !v->active || !v->pixels) return;
    int dx = x + (w - v->width) / 2, dy = y + (h - v->height) / 2;
    for (int row = 0; row < v->height; row++)
        memcpy(fb + (dy + row) * fbw + dx, v->pixels + row * v->width, (unsigned)v->width * 4);
}
