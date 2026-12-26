/* Host-only UI harness: media decoding is tested separately with the real
 * i386 objects.  These stubs keep ordinary Browser layout tests small. */
#include "browser_media.h"
#include <string.h>
browser_media_t *browser_media_open(const void *d, unsigned n, unsigned now, char *e, int max)
{ (void)d; (void)n; (void)now; if (e && max) { strncpy(e, "No decoder in the host UI shim", (unsigned)max - 1); e[max - 1] = 0; } return 0; }
browser_media_t *browser_media_open_reader(browser_media_read_fn read, void *token, unsigned size,
                                           unsigned now, char *e, int max)
{ (void)read; (void)token; (void)size; (void)now; if (e && max) { strncpy(e, "No decoder in the host UI shim", (unsigned)max - 1); e[max - 1] = 0; } return 0; }
void browser_media_close(browser_media_t *m) { (void)m; }
int browser_media_poll(browser_media_t *m, unsigned now) { (void)m; (void)now; return 0; }
void browser_media_render(browser_media_t *m, unsigned char *f, int fw, int x, int y, int w, int h)
{ (void)m; (void)f; (void)fw; (void)x; (void)y; (void)w; (void)h; }
void browser_media_pause(browser_media_t *m, int p, unsigned now) { (void)m; (void)p; (void)now; }
unsigned browser_media_position(browser_media_t *m, unsigned now) { (void)m; (void)now; return 0; }
unsigned browser_media_duration(browser_media_t *m) { (void)m; return 0; }
unsigned browser_media_presented(browser_media_t *m) { (void)m; return 0; }
const char *browser_media_status(browser_media_t *m) { (void)m; return "No media in host UI shim"; }
int browser_media_finished(browser_media_t *m, unsigned now) { (void)m; (void)now; return 1; }
int browser_media_audio(browser_media_t *m) { (void)m; return 0; }
const unsigned char *browser_media_yuv(browser_media_t *m, int *w, int *h, int *b)
{ (void)m; (void)w; (void)h; (void)b; return 0; }
