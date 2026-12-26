/* SSE2 helpers for the Browser video renderer (browser_simd.c). */
#ifndef PICO_BROWSER_SIMD_H
#define PICO_BROWSER_SIMD_H
#include <stdint.h>
void simd_vlerp(unsigned *out, const unsigned *a, const unsigned *b, unsigned f, int n);
void simd_hscale(const unsigned *src, unsigned *dst, const unsigned *xm, int n);
int  simd_yuv_row(const uint8_t *y, const uint8_t *u, const uint8_t *v, unsigned *out, int w);
#endif
