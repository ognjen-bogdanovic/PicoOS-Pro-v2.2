/* nh_lzma.h -- streaming LZMA / LZMA2 decoder state (nh_lzma.c) */
#ifndef NH_LZMA_H
#define NH_LZMA_H
#include "nh.h"

typedef struct {
    nh_src_fn src; void *ctx;
    u8 *buf; u32 cap;
    u32 pos, end;          /* next source offset to read, source end   */
    u32 bp, bl;            /* position / length inside buf             */
    int err;
} lz_in_t;

typedef struct { u16 choice, choice2, low[16][8], mid[16][8], high[256]; } lz_len_t;

typedef struct {
    lz_in_t *in;
    void (*sink)(void *ctx, const u8 *d, u32 n);
    void *sink_ctx;
    u8  *dict; u32 dsize, dpos, dflushed; int dfull;
    u64  total;
    u32  range, code;
    u32  lc, lp, pb, state, rep[4];
    struct {
        u16 ismatch[12][16], isrep[12], isrepg0[12], isrepg1[12], isrepg2[12], isrep0long[12][16];
        u16 slot[4][64], spec[115], align[16];
        lz_len_t len, replen;
    } pr;
    u16 *lit;
} lz_t;

int  lz_init(lz_t *z, u32 dict_size);
void lz_free(lz_t *z);
int  lz_lzma(lz_t *z, const u8 *props5, u64 outlen);
int  lz_lzma2(lz_t *z, u64 stop_at);
#endif
