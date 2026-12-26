#ifndef PICO_BROWSER_DOWNLOAD_H
#define PICO_BROWSER_DOWNLOAD_H

#define BROWSER_DOWNLOAD_CAP (2 * 1024 * 1024)

/* Ordinary bounded downloads only: no PKI parsing, validation or install. */
void browser_download_basename(const char *source, char *out, int max);
int browser_download_unique_name(const char *base, char *out, int max);
int browser_download_save(const char *base, const void *data, unsigned size,
                          char *saved, int saved_max);
int browser_download_fetch(const char *url, char *saved, int saved_max);
const char *browser_download_error(int error);
/* Any size, streamed by the kernel straight into Downloads/NAME on the USB
 * stick.  progress(ctx, got, total) is called a few times a second and
 * returns non-zero to cancel.  0 = saved (name in saved), < 0 = error. */
int browser_download_stream(const char *url, char *saved, int saved_max,
                            int (*progress)(void *ctx, unsigned got, unsigned total), void *ctx);
int browser_download_is_file(const char *url);

#endif
