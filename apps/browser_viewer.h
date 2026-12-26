#ifndef PICO_BROWSER_VIEWER_H
#define PICO_BROWSER_VIEWER_H

#define BROWSER_VIEWER_SOURCE_MAX 512

typedef struct {
    int active, saved;
    int width, height, original_size;
    unsigned char *original;
    unsigned int *pixels;          /* 0x00RRGGBB */
    char source[BROWSER_VIEWER_SOURCE_MAX];
    char name[32];
    char status[160];
} browser_viewer_t;

void browser_viewer_close(browser_viewer_t *v);
int browser_viewer_open_url(browser_viewer_t *v, const char *url, int maxw, int maxh);
int browser_viewer_open_file(browser_viewer_t *v, const char *name, int maxw, int maxh);
int browser_viewer_save(browser_viewer_t *v);
int browser_viewer_set_wallpaper(browser_viewer_t *v);
void browser_viewer_render(const browser_viewer_t *v, unsigned int *fb, int fbw,
                           int x, int y, int w, int h);

#endif
