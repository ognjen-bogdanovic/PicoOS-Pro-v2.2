/* Bounded PNG/JPEG decoding for PicoOS Web.  stb_image does the actual
 * format decoding; this layer adds the OS-specific memory/dimension policy
 * and converts the result to a small RGB24 bitmap for the browser cache. */
#include "browser_image.h"
#include <stdlib.h>
#include <string.h>

#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_THREAD_LOCALS
#define STBI_ASSERT(x) ((void)0)
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#ifndef BROWSER_IMAGE_INPUT_MAX
#define BROWSER_IMAGE_INPUT_MAX (2 * 1024 * 1024)
#endif
#ifndef BROWSER_IMAGE_SOURCE_PIXELS
#define BROWSER_IMAGE_SOURCE_PIXELS 2000000
#endif
#define BROWSER_IMAGE_MAX_W 512
#define BROWSER_IMAGE_MAX_H 384

static const char *image_error;

static int complete_container(const unsigned char *p, int n)
{
    static const unsigned char png_sig[8] = { 137, 'P', 'N', 'G', 13, 10, 26, 10 };
    if (n >= 8 && !memcmp(p, png_sig, 8)) {
        int pos = 8;
        while (pos <= n - 12) {
            unsigned long len = ((unsigned long)p[pos] << 24) |
                                ((unsigned long)p[pos + 1] << 16) |
                                ((unsigned long)p[pos + 2] << 8) | p[pos + 3];
            if (len > (unsigned long)(n - pos - 12)) return 0;
            int iend = p[pos + 4] == 'I' && p[pos + 5] == 'E' &&
                       p[pos + 6] == 'N' && p[pos + 7] == 'D';
            pos += (int)len + 12;
            if (iend) return len == 0 && pos == n;
        }
        return 0;
    }
    /* The browser does not need to accept trailing garbage after JPEG EOI.
     * Requiring it also prevents a half-body from becoming a partial photo. */
    if (n >= 4 && p[0] == 0xff && p[1] == 0xd8)
        return p[n - 2] == 0xff && p[n - 1] == 0xd9;
    return 0;
}

const char *browser_image_error(void)
{
    return image_error ? image_error : "unknown image error";
}

int browser_image_dimensions(const void *data, int size, int *width, int *height)
{
    if (width) *width = 0; if (height) *height = 0;
    image_error = NULL;
    if (!data || size < 8 || size > BROWSER_IMAGE_INPUT_MAX || !width || !height) {
        image_error = "invalid image input"; return -1;
    }
    if (!complete_container((const unsigned char *)data, size)) {
        image_error = "incomplete or unsupported PNG/JPEG container"; return -1;
    }
    int sw = 0, sh = 0, channels = 0;
    if (!stbi_info_from_memory((const stbi_uc *)data, size, &sw, &sh, &channels)) {
        image_error = stbi_failure_reason(); return -1;
    }
    if (sw <= 0 || sh <= 0 || sw > BROWSER_IMAGE_SOURCE_PIXELS ||
        sh > BROWSER_IMAGE_SOURCE_PIXELS ||
        (unsigned long)sw * (unsigned long)sh > BROWSER_IMAGE_SOURCE_PIXELS) {
        image_error = "source image exceeds the decoding limit"; return -2;
    }
    *width = sw; *height = sh; return 0;
}

int browser_image_decode(const void *data, int size, int width, int height,
                         unsigned char **rgb, int *decoded_width,
                         int *decoded_height)
{
    if (rgb) *rgb = NULL;
    image_error = NULL;
    if (!data || size < 8 || size > BROWSER_IMAGE_INPUT_MAX || !rgb ||
        width <= 0 || height <= 0) {
        image_error = "invalid image input or display size";
        return -1;
    }
    if (width > BROWSER_IMAGE_MAX_W) width = BROWSER_IMAGE_MAX_W;
    if (height > BROWSER_IMAGE_MAX_H) height = BROWSER_IMAGE_MAX_H;
    if (!complete_container((const unsigned char *)data, size)) {
        image_error = "incomplete or unsupported PNG/JPEG container";
        return -1;
    }

    int sw = 0, sh = 0, source_channels = 0;
    if (!stbi_info_from_memory((const stbi_uc *)data, size, &sw, &sh, &source_channels)) {
        image_error = stbi_failure_reason();
        return -1;
    }
    if (sw <= 0 || sh <= 0 || sw > BROWSER_IMAGE_SOURCE_PIXELS ||
        sh > BROWSER_IMAGE_SOURCE_PIXELS || (unsigned long)sw * (unsigned long)sh > BROWSER_IMAGE_SOURCE_PIXELS) {
        image_error = "source image exceeds the decoding limit";
        return -2;
    }

    int channels = 0;
    stbi_uc *source = stbi_load_from_memory((const stbi_uc *)data, size, &sw, &sh,
                                            &channels, 4);
    if (!source) {
        image_error = stbi_failure_reason();
        return -3;
    }
    /* transparent PNG/GIF pixels: blend over the white page instead of
     * showing whatever colour hides under alpha 0; packed down to RGB in place */
    {
        unsigned long np = (unsigned long)sw * (unsigned long)sh;
        for (unsigned long i = 0; i < np; i++) {
            const stbi_uc *q = source + i * 4u;
            unsigned a = q[3], r = q[0], g = q[1], b = q[2];
            if (a != 255) { r = (r * a + 255u * (255u - a)) / 255u; g = (g * a + 255u * (255u - a)) / 255u; b = (b * a + 255u * (255u - a)) / 255u; }
            stbi_uc *d = source + i * 3u;
            d[0] = (stbi_uc)r; d[1] = (stbi_uc)g; d[2] = (stbi_uc)b;
        }
    }

    size_t output_size = (size_t)width * (size_t)height * 3u;
    unsigned char *out = (unsigned char *)malloc(output_size);
    if (!out) {
        stbi_image_free(source);
        image_error = "not enough memory for the decoded image";
        return -4;
    }

    /* Centre-sampled nearest neighbour is deterministic on the i386 and does
     * not need floating point or a second full-size image allocation.  The
     * HTML dimensions remain authoritative, so loading never moves links or
     * causes the page to jump under the pointer. */
    for (int y = 0; y < height; y++) {
        int sy = (int)(((unsigned long)y * (unsigned long)sh) / (unsigned)height);
        if (sy >= sh) sy = sh - 1;
        const stbi_uc *row = source + (size_t)sy * (size_t)sw * 3u;
        unsigned char *dst = out + (size_t)y * (size_t)width * 3u;
        if (width == sw) {
            memcpy(dst, row, (size_t)width * 3u);
        } else {
            for (int x = 0; x < width; x++) {
                int sx = (int)(((unsigned long)x * (unsigned long)sw) / (unsigned)width);
                if (sx >= sw) sx = sw - 1;
                dst[x * 3] = row[sx * 3];
                dst[x * 3 + 1] = row[sx * 3 + 1];
                dst[x * 3 + 2] = row[sx * 3 + 2];
            }
        }
    }
    stbi_image_free(source);
    *rgb = out;
    if (decoded_width) *decoded_width = width;
    if (decoded_height) *decoded_height = height;
    return 0;
}
