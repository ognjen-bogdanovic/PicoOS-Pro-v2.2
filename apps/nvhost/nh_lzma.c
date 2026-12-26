/* nh_lzma.c -- LZMA / LZMA2 decoding and SZDD ("compress.exe") unpacking.
 *
 * Written for NVHost from the published descriptions of the formats: the
 * LZMA range coder and model, the LZMA2 chunk framing (as used inside 7z
 * archives) and the SZDD layout of Microsoft's compress.exe (a 4 KB
 * window LZSS).  Needed because the NVIDIA driver package the user
 * downloads is a 7z archive whose files are additionally SZDD-packed.
 */
#include "nh.h"
#include "nh_lzma.h"

/* ---- SZDD ----------------------------------------------------------------
 * "SZDD\x88\xF0\x27\x33" 'A' <missing char> <u32 size>, then LZSS data:
 * a flag byte, LSB first, 1 = literal byte, 0 = 2-byte reference
 * (12-bit window position, 4-bit length - 3); window 4096 bytes filled
 * with spaces, writing starts at 4096 - 16. */
int nh_szdd_size(const u8 *d, u32 n)
{
    static const u8 sig[8] = { 'S', 'Z', 'D', 'D', 0x88, 0xF0, 0x27, 0x33 };
    if (n < 14 || nh_memcmp(d, sig, 8) || d[8] != 'A') return -1;
    return (int)(d[10] | d[11] << 8 | d[12] << 16 | (u32)d[13] << 24);
}

int nh_szdd_unpack(const u8 *d, u32 n, u8 *out, u32 cap)
{
    int sz = nh_szdd_size(d, n);
    if (sz < 0 || (u32)sz > cap) return -1;
    static u8 win[4096];
    nh_memset(win, ' ', sizeof win);
    u32 wp = 4096 - 16, ip = 14, op = 0;
    while (ip < n && op < (u32)sz) {
        u32 flags = d[ip++];
        for (int b = 0; b < 8 && ip < n && op < (u32)sz; b++, flags >>= 1) {
            if (flags & 1) {
                u8 c = d[ip++];
                out[op++] = c; win[wp] = c; wp = (wp + 1) & 4095;
            } else {
                if (ip + 1 >= n) return -1;
                u32 pos = d[ip] | ((d[ip + 1] & 0xF0) << 4), len = (d[ip + 1] & 0x0F) + 3;
                ip += 2;
                while (len-- && op < (u32)sz) {
                    u8 c = win[pos]; pos = (pos + 1) & 4095;
                    out[op++] = c; win[wp] = c; wp = (wp + 1) & 4095;
                }
            }
        }
    }
    return op == (u32)sz ? sz : -1;
}

/* ---- input ---------------------------------------------------------------- */
static int in_fill(lz_in_t *in)
{
    if (in->pos >= in->end) return -1;
    u32 want = in->end - in->pos;
    if (want > in->cap) want = in->cap;
    int got = in->src(in->ctx, in->pos, in->buf, want);
    if (got <= 0) return -1;
    in->pos += (u32)got; in->bp = 0; in->bl = (u32)got;
    return 0;
}
static inline u8 in_byte(lz_in_t *in)
{
    if (in->bp >= in->bl && in_fill(in) < 0) { in->err = 1; return 0; }
    return in->buf[in->bp++];
}
static u32 in_tell(lz_in_t *in) { return in->pos - in->bl + in->bp; }
static void in_seek(lz_in_t *in, u32 off)
{
    u32 start = in->pos - in->bl;
    if (off >= start && off <= in->pos) { in->bp = off - start; return; }
    in->pos = off; in->bp = in->bl = 0;
}

/* ---- range decoder ---------------------------------------------------- */
#define TOP (1u << 24)
static int rc_init(lz_t *z)
{
    if (in_byte(z->in) != 0) return -1;
    z->code = 0; z->range = 0xFFFFFFFFu;
    for (int i = 0; i < 4; i++) z->code = (z->code << 8) | in_byte(z->in);
    return z->in->err ? -1 : 0;
}
static inline u32 bit(lz_t *z, u16 *p)
{
    u32 bound = (z->range >> 11) * *p, b;
    if (z->code < bound) { z->range = bound; *p += (u16)((2048 - *p) >> 5); b = 0; }
    else { z->range -= bound; z->code -= bound; *p -= (u16)(*p >> 5); b = 1; }
    if (z->range < TOP) { z->range <<= 8; z->code = (z->code << 8) | in_byte(z->in); }
    return b;
}
static u32 direct(lz_t *z, int n)
{
    u32 r = 0;
    while (n--) {
        z->range >>= 1;
        u32 b = z->code >= z->range;
        if (b) z->code -= z->range;
        r = (r << 1) | b;
        if (z->range < TOP) { z->range <<= 8; z->code = (z->code << 8) | in_byte(z->in); }
    }
    return r;
}
static u32 tree(lz_t *z, u16 *p, int n)
{
    u32 m = 1;
    for (int i = 0; i < n; i++) m = (m << 1) | bit(z, &p[m]);
    return m - (1u << n);
}
static u32 rtree(lz_t *z, u16 *p, int n)
{
    u32 m = 1, s = 0;
    for (int i = 0; i < n; i++) { u32 b = bit(z, &p[m]); m = (m << 1) | b; s |= b << i; }
    return s;
}
static u32 len_dec(lz_t *z, lz_len_t *l, u32 ps)
{
    if (!bit(z, &l->choice)) return tree(z, l->low[ps], 3);
    if (!bit(z, &l->choice2)) return 8 + tree(z, l->mid[ps], 3);
    return 16 + tree(z, l->high, 8);
}

/* ---- model ---------------------------------------------------------------- */
static void probs_reset(lz_t *z)
{
    u16 *p = (u16 *)&z->pr;
    for (u32 i = 0; i < sizeof z->pr / 2; i++) p[i] = 1024;
    u32 nlit = 0x300u << (z->lc + z->lp);
    for (u32 i = 0; i < nlit; i++) z->lit[i] = 1024;
    z->state = 0; z->rep[0] = z->rep[1] = z->rep[2] = z->rep[3] = 0;
}
static int set_props(lz_t *z, u32 b)
{
    if (b >= 9 * 5 * 5) return -1;
    z->lc = b % 9; b /= 9; z->lp = b % 5; z->pb = b / 5;
    if (z->lc + z->lp > 4) return -1;                 /* LZMA2 rule; keeps lit small */
    return 0;
}

/* ---- dictionary / output ---------------------------------------------- */
static void flush(lz_t *z)
{
    if (z->dpos > z->dflushed) {
        if (z->sink) z->sink(z->sink_ctx, z->dict + z->dflushed, z->dpos - z->dflushed);
        z->dflushed = z->dpos;
    }
    if (z->dpos == z->dsize) { z->dpos = z->dflushed = 0; z->dfull = 1; }
}
static inline void put(lz_t *z, u8 c)
{
    z->dict[z->dpos++] = c;
    z->total++;
    if (z->dpos == z->dsize) flush(z);
}
static inline u8 peek(lz_t *z, u32 dist)       /* dist >= 1 */
{
    u32 i = z->dpos >= dist ? z->dpos - dist : z->dsize - dist + z->dpos;
    return z->dict[i];
}

/* decode until z->total reaches `limit` (whole symbols only) */
static int lzma_run(lz_t *z, u64 limit)
{
    u32 pbm = (1u << z->pb) - 1, lpm = (1u << z->lp) - 1;
    while (z->total < limit) {
        if (z->in->err) return -1;
        u32 ps = (u32)z->total & pbm, st = z->state;
        if (!bit(z, &z->pr.ismatch[st][ps])) {
            u8 prev = (z->total || z->dfull) ? peek(z, 1) : 0;
            u16 *p = z->lit + 0x300u * (((((u32)z->total) & lpm) << z->lc) + (prev >> (8 - z->lc)));
            u32 s = 1;
            if (st >= 7) {
                u32 mb = peek(z, z->rep[0] + 1);
                do {
                    u32 m = (mb >> 7) & 1; mb <<= 1;
                    u32 b = bit(z, &p[((1 + m) << 8) + s]);
                    s = (s << 1) | b;
                    if (m != b) break;
                } while (s < 0x100);
            }
            while (s < 0x100) s = (s << 1) | bit(z, &p[s]);
            put(z, (u8)s);
            z->state = st < 4 ? 0 : st < 10 ? st - 3 : st - 6;
            continue;
        }
        u32 len;
        if (bit(z, &z->pr.isrep[st])) {
            if (!z->total && !z->dfull) return -1;
            if (!bit(z, &z->pr.isrepg0[st])) {
                if (!bit(z, &z->pr.isrep0long[st][ps])) {
                    z->state = st < 7 ? 9 : 11;
                    put(z, peek(z, z->rep[0] + 1));
                    continue;
                }
            } else {
                u32 d;
                if (!bit(z, &z->pr.isrepg1[st])) d = z->rep[1];
                else {
                    if (!bit(z, &z->pr.isrepg2[st])) d = z->rep[2];
                    else { d = z->rep[3]; z->rep[3] = z->rep[2]; }
                    z->rep[2] = z->rep[1];
                }
                z->rep[1] = z->rep[0]; z->rep[0] = d;
            }
            len = len_dec(z, &z->pr.replen, ps);
            z->state = st < 7 ? 8 : 11;
        } else {
            z->rep[3] = z->rep[2]; z->rep[2] = z->rep[1]; z->rep[1] = z->rep[0];
            len = len_dec(z, &z->pr.len, ps);
            z->state = st < 7 ? 7 : 10;
            u32 ls = len < 3 ? len : 3;
            u32 slot = tree(z, z->pr.slot[ls], 6), d;
            if (slot < 4) d = slot;
            else {
                int nd = (int)(slot >> 1) - 1;
                d = (2 | (slot & 1)) << nd;
                if (slot < 14) d += rtree(z, z->pr.spec + d - slot, nd);
                else { d += direct(z, nd - 4) << 4; d += rtree(z, z->pr.align, 4); }
            }
            if (d == 0xFFFFFFFFu) return 1;            /* end marker */
            z->rep[0] = d;
            if (!z->dfull && d >= z->dpos) return -1;
            if (d >= z->dsize) return -1;
        }
        len += 2;
        if (z->total + len > limit) return -1;
        u32 dist = z->rep[0] + 1;
        while (len--) put(z, peek(z, dist));
    }
    return z->in->err ? -1 : 0;
}

int lz_init(lz_t *z, u32 dict_size)
{
    nh_memset(z, 0, sizeof *z);
    if (dict_size < 4096) dict_size = 4096;
    z->dsize = dict_size;
    z->dict = plat_alloc(dict_size);
    z->lit = plat_alloc(0x300 * 2 << 4);
    if (!z->dict || !z->lit) { lz_free(z); return -1; }
    return 0;
}
void lz_free(lz_t *z)
{
    if (z->dict) plat_free(z->dict);
    if (z->lit) plat_free(z->lit);
    z->dict = NULL; z->lit = NULL;
}

/* plain LZMA (7z coder 03 01 01): 5 property bytes, known unpacked size */
int lz_lzma(lz_t *z, const u8 *props5, u64 outlen)
{
    if (set_props(z, props5[0]) < 0) return -1;
    probs_reset(z);
    if (rc_init(z) < 0) return -1;
    int r = lzma_run(z, outlen);
    flush(z);
    return r < 0 ? -1 : 0;
}

/* LZMA2 (7z coder 21): stops at the end marker or once `stop_at` bytes
 * have been produced (0 = run to the end) */
int lz_lzma2(lz_t *z, u64 stop_at)
{
    lz_in_t *in = z->in;
    int need_props = 1;
    for (;;) {
        if (stop_at && z->total >= stop_at) { flush(z); return 0; }
        u32 c = in_byte(in);
        if (in->err) return -1;
        if (c == 0) { flush(z); return 0; }
        if (c == 1 || c == 2) {                        /* stored chunk */
            u32 n = ((u32)in_byte(in) << 8 | in_byte(in)) + 1;
            while (n--) put(z, in_byte(in));
            if (in->err) return -1;
            continue;
        }
        if (c < 0x80) return -1;
        u32 un = ((c & 0x1F) << 16) + ((u32)in_byte(in) << 8) + in_byte(in) + 1;
        u32 pk = ((u32)in_byte(in) << 8 | in_byte(in)) + 1;
        u32 mode = (c >> 5) & 3;
        if (mode >= 2) { if (set_props(z, in_byte(in)) < 0) return -1; need_props = 0; }
        else if (need_props) return -1;
        u32 start = in_tell(in);
        if (mode >= 1) probs_reset(z);
        if (rc_init(z) < 0) return -1;
        if (lzma_run(z, z->total + un) != 0) return -1;
        flush(z);
        in_seek(in, start + pk);
    }
}

/* convenience: a whole raw LZMA stream in memory */
static int mem_src(void *ctx, u32 off, void *buf, u32 len)
{
    const u8 **m = ctx;
    u32 n = (u32)(m[1] - m[0]);
    if (off >= n) return -1;
    if (len > n - off) len = n - off;
    nh_memcpy(buf, m[0] + off, len);
    return (int)len;
}
struct mem_sink { u8 *out; u32 got, cap; };
static void mem_put(void *ctx, const u8 *d, u32 n)
{
    struct mem_sink *s = ctx;
    if (s->got + n > s->cap) n = s->cap - s->got;
    nh_memcpy(s->out + s->got, d, n); s->got += n;
}
int nh_lzma_raw(const u8 *props5, const u8 *in, u32 inlen, u8 *out, u32 outlen)
{
    const u8 *m[2] = { in, in + inlen };
    static u8 ibuf[65536];
    lz_in_t li = { mem_src, (void *)m, ibuf, sizeof ibuf, 0, inlen, 0, 0, 0 };
    struct mem_sink s = { out, 0, outlen };
    lz_t z;
    u32 ds = props5[1] | props5[2] << 8 | props5[3] << 16 | (u32)props5[4] << 24;
    if (ds > outlen) ds = outlen;
    if (lz_init(&z, ds) < 0) return -1;
    z.in = &li; z.sink = mem_put; z.sink_ctx = &s;
    int r = lz_lzma(&z, props5, outlen);
    lz_free(&z);
    return r < 0 || s.got != outlen ? -1 : 0;
}
