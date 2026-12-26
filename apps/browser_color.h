#ifndef PICO_BROWSER_COLOR_H
#define PICO_BROWSER_COLOR_H

/* Nearest solid CSS colour across CGA plus all 160 shared entries. */
int browser_color_index(int r, int g, int b);

/* Bounded RGB24 -> shared-palette conversion.  Uses the generated 32,768
 * entry chroma-weighted LUT and error diffusion for natural images. */
void browser_color_quantize(const unsigned char *rgb, int width, int height,
                            unsigned char *pixels);

/* RGB24 -> 0x00RRGGBB, for the true-colour page buffer */
void browser_rgb_to32(const unsigned char *rgb, int count, unsigned int *out);

#endif
