#ifndef BROWSER_IMAGE_H
#define BROWSER_IMAGE_H

/* Decode a bounded PNG or JPEG from memory into an exact-size RGB24 bitmap.
 * The caller owns *rgb and releases it with free().  No files, network or
 * whole-page side effects are involved. */
int browser_image_dimensions(const void *data, int size, int *width, int *height);
int browser_image_decode(const void *data, int size, int width, int height,
                         unsigned char **rgb, int *decoded_width,
                         int *decoded_height);
const char *browser_image_error(void);

#endif
