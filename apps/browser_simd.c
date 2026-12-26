/* SSE2 inner loops for the PicoOS Browser video renderer (round 6).
 * Built separately with -msse2 and only called after pico_simd_level()
 * confirmed that the CPU has SSE2 and the kernel saves SSE state. */
#include <emmintrin.h>
#include <stdint.h>
#include "browser_simd.h"

/* out = a*(256-f)/256 + b*f/256 per byte channel, f in 0..256 */
void simd_vlerp(unsigned *out, const unsigned *a, const unsigned *b, unsigned f, int n)
{
    __m128i z = _mm_setzero_si128();
    __m128i wf = _mm_set1_epi16((short)f), wn = _mm_set1_epi16((short)(256 - f));
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        __m128i va = _mm_loadu_si128((const __m128i *)(a + i));
        __m128i vb = _mm_loadu_si128((const __m128i *)(b + i));
        __m128i lo = _mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(va, z), wn),
                                   _mm_mullo_epi16(_mm_unpacklo_epi8(vb, z), wf));
        __m128i hi = _mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(va, z), wn),
                                   _mm_mullo_epi16(_mm_unpackhi_epi8(vb, z), wf));
        _mm_storeu_si128((__m128i *)(out + i),
                         _mm_packus_epi16(_mm_srli_epi16(lo, 8), _mm_srli_epi16(hi, 8)));
    }
    for (; i < n; i++) {
        unsigned x = a[i], y = b[i], nf = 256 - f;
        unsigned rb = ((x & 0xff00ffu) * nf + (y & 0xff00ffu) * f) >> 8;
        unsigned g = ((x & 0x00ff00u) * nf + (y & 0x00ff00u) * f) >> 8;
        out[i] = (rb & 0xff00ffu) | (g & 0x00ff00u);
    }
}

/* Horizontal bilinear: xm[i] = source index << 8 | weight. */
void simd_hscale(const unsigned *src, unsigned *dst, const unsigned *xm, int n)
{
    __m128i z = _mm_setzero_si128();
    int i = 0;
    for (; i + 2 <= n; i += 2) {
        unsigned e0 = xm[i], e1 = xm[i + 1];
        unsigned i0 = e0 >> 8, i1 = e1 >> 8;
        short f0 = (short)(e0 & 255), f1 = (short)(e1 & 255);
        /* a = src[i0] src[i1], b = src[i0+1] src[i1+1] as 16-bit channels */
        __m128i a = _mm_unpacklo_epi8(_mm_unpacklo_epi32(_mm_cvtsi32_si128((int)src[i0]),
                                                          _mm_cvtsi32_si128((int)src[i1])), z);
        __m128i b = _mm_unpacklo_epi8(_mm_unpacklo_epi32(_mm_cvtsi32_si128((int)src[i0 + 1]),
                                                          _mm_cvtsi32_si128((int)src[i1 + 1])), z);
        __m128i wf = _mm_set_epi16(f1, f1, f1, f1, f0, f0, f0, f0);
        __m128i wn = _mm_sub_epi16(_mm_set1_epi16(256), wf);
        __m128i r = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(a, wn), _mm_mullo_epi16(b, wf)), 8);
        _mm_storel_epi64((__m128i *)(dst + i), _mm_packus_epi16(r, z));
    }
    for (; i < n; i++) {
        unsigned e = xm[i], ix = e >> 8, f = e & 255, nf = 256 - f;
        unsigned x = src[ix], y = src[ix + 1];
        unsigned rb = ((x & 0xff00ffu) * nf + (y & 0xff00ffu) * f) >> 8;
        unsigned g = ((x & 0x00ff00u) * nf + (y & 0x00ff00u) * f) >> 8;
        dst[i] = (rb & 0xff00ffu) | (g & 0x00ff00u);
    }
}

/* One 4:2:0 row, limited-range BT.601 -> 0x00RRGGBB, 8 pixels per step.
 * 6-bit fixed point: 1.164 = 74/64, 1.596 = 102/64, 0.391 = 25/64,
 * 0.813 = 52/64, 2.018 = 129/64; every intermediate fits in int16. */
int simd_yuv_row(const uint8_t *y, const uint8_t *u, const uint8_t *v, unsigned *out, int w)
{
    __m128i z = _mm_setzero_si128();
    __m128i k16 = _mm_set1_epi16(16), k128 = _mm_set1_epi16(128), r32 = _mm_set1_epi16(32);
    __m128i c74 = _mm_set1_epi16(74), c102 = _mm_set1_epi16(102), c25 = _mm_set1_epi16(25);
    __m128i c52 = _mm_set1_epi16(52), c129 = _mm_set1_epi16(129);
    int i = 0;
    for (; i + 8 <= w; i += 8) {
        __m128i yy = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(y + i)), z);
        __m128i uu = _mm_cvtsi32_si128(*(const int *)(u + (i >> 1)));
        __m128i vv = _mm_cvtsi32_si128(*(const int *)(v + (i >> 1)));
        uu = _mm_unpacklo_epi8(_mm_unpacklo_epi8(uu, uu), z);
        vv = _mm_unpacklo_epi8(_mm_unpacklo_epi8(vv, vv), z);
        __m128i c = _mm_sub_epi16(yy, k16);
        c = _mm_max_epi16(c, z);
        c = _mm_add_epi16(_mm_mullo_epi16(c, c74), r32);
        __m128i d = _mm_sub_epi16(uu, k128), e = _mm_sub_epi16(vv, k128);
        __m128i r = _mm_srai_epi16(_mm_add_epi16(c, _mm_mullo_epi16(e, c102)), 6);
        __m128i g = _mm_srai_epi16(_mm_sub_epi16(_mm_sub_epi16(c, _mm_mullo_epi16(d, c25)),
                                                 _mm_mullo_epi16(e, c52)), 6);
        __m128i b = _mm_srai_epi16(_mm_add_epi16(c, _mm_mullo_epi16(d, c129)), 6);
        __m128i r8 = _mm_packus_epi16(r, z), g8 = _mm_packus_epi16(g, z), b8 = _mm_packus_epi16(b, z);
        __m128i bg = _mm_unpacklo_epi8(b8, g8);          /* B G B G ... */
        __m128i r0 = _mm_unpacklo_epi8(r8, z);           /* R 0 R 0 ... */
        _mm_storeu_si128((__m128i *)(out + i), _mm_unpacklo_epi16(bg, r0));
        _mm_storeu_si128((__m128i *)(out + i + 4), _mm_unpackhi_epi16(bg, r0));
    }
    return i;     /* pixels done; the caller converts the rest */
}
