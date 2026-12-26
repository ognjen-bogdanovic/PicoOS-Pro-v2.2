/* nh_7z.c -- finding and unpacking one file in a 7z archive.
 *
 * Written for NVHost from the 7z format description (signature header,
 * property-tagged header, folders/coders, substreams, file names).  It
 * handles what self-extracting driver packages use: an optional program
 * stub in front, an LZMA-packed ("encoded") header, and solid blocks of
 * LZMA or LZMA2 data.  Only the bytes up to the wanted file are decoded.
 */
#include "nh.h"
#include "nh_lzma.h"

/* ---- CRC-32 (the zip/7z polynomial) -------------------------------------- */
static u32 crc_tab[256];
static u32 crc32(u32 c, const u8 *p, u32 n)
{
    if (!crc_tab[1])
        for (u32 i = 0; i < 256; i++) {
            u32 r = i;
            for (int k = 0; k < 8; k++) r = (r >> 1) ^ (0xEDB88320u & (0 - (r & 1)));
            crc_tab[i] = r;
        }
    c = ~c;
    while (n--) c = crc_tab[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return ~c;
}

/* ---- header reader ------------------------------------------------------- */
typedef struct { const u8 *p, *end; int bad; } rd_t;
static u32 rd_byte(rd_t *r) { if (r->p >= r->end) { r->bad = 1; return 0; } return *r->p++; }
static u64 rd_num(rd_t *r)
{
    u32 first = rd_byte(r), mask = 0x80;
    u64 v = 0;
    for (int i = 0; i < 8; i++) {
        if (!(first & mask)) { v |= (u64)(first & (mask - 1)) << (8 * i); return v; }
        v |= (u64)rd_byte(r) << (8 * i);
        mask >>= 1;
    }
    return v;
}
static u32 rd_u32(rd_t *r) { u32 v = rd_byte(r); v |= rd_byte(r) << 8; v |= rd_byte(r) << 16; v |= rd_byte(r) << 24; return v; }
static void rd_skip(rd_t *r, u64 n) { if (n > (u64)(r->end - r->p)) { r->bad = 1; r->p = r->end; } else r->p += (u32)n; }

#define MAXF 8           /* folders (solid blocks) */
#define MAXS 4096        /* substreams / files     */
typedef struct {
    u8  method;          /* 0 copy, 1 LZMA, 2 LZMA2 */
    u8  props[8]; u32 nprops;
    u32 packidx;         /* first pack stream */
    u64 unpack;          /* folder output size */
    u32 nsub;
    u32 nout, mainout;
} folder_t;
typedef struct {
    u64 packpos; u32 npack; u64 packsz[MAXF + 4];
    u32 nfold; folder_t f[MAXF];
    u32 nsub; u64 subsz[MAXS]; u32 subfold[MAXS]; u64 suboff[MAXS];
} streams_t;

static void bits(rd_t *r, u8 *v, u32 n)     /* bit vector, MSB first */
{
    u32 b = 0, m = 0;
    for (u32 i = 0; i < n; i++) { if (!m) { b = rd_byte(r); m = 0x80; } v[i] = (b & m) != 0; m >>= 1; }
}
static void digests(rd_t *r, u32 n)
{
    static u8 def[MAXS];
    u32 all = rd_byte(r);
    if (n > MAXS) { r->bad = 1; return; }
    if (all) for (u32 i = 0; i < n; i++) def[i] = 1; else bits(r, def, n);
    for (u32 i = 0; i < n; i++) if (def[i]) rd_u32(r);
}

static int read_folder(rd_t *r, folder_t *f, u32 *npacked)
{
    u32 nc = (u32)rd_num(r), tin = 0, tout = 0;
    if (nc < 1 || nc > 8) return -2;
    f->method = 0xFF;                          /* chains (BCJ2 ...): not decoded */
    for (u32 c = 0; c < nc; c++) {
        u32 fl = rd_byte(r), idl = fl & 0xF;
        u8 id[16]; for (u32 i = 0; i < idl; i++) id[i] = (u8)rd_byte(r);
        u32 ni = 1, no = 1;
        if (fl & 0x10) { ni = (u32)rd_num(r); no = (u32)rd_num(r); }
        tin += ni; tout += no;
        f->nprops = 0;
        if (fl & 0x20) {
            u32 np = (u32)rd_num(r);
            for (u32 i = 0; i < np; i++) { u8 b = (u8)rd_byte(r); if (i < 8) f->props[i] = b; }
            f->nprops = np;
        }
        if (nc == 1) {
            if (idl == 1 && id[0] == 0) f->method = 0;
            else if (idl == 1 && id[0] == 0x21) f->method = 2;
            else if (idl == 3 && id[0] == 3 && id[1] == 1 && id[2] == 1) f->method = 1;
        }
    }
    u32 nbind = tout - 1;
    u8 bound[32]; nh_memset(bound, 0, sizeof bound);
    for (u32 i = 0; i < nbind; i++) { rd_num(r); u32 o = (u32)rd_num(r); if (o < 32) bound[o] = 1; }
    f->nout = tout; f->mainout = 0;
    for (u32 o = 0; o < tout && o < 32; o++) if (!bound[o]) { f->mainout = o; break; }
    u32 np = tin - nbind;
    if (np > 1) for (u32 i = 0; i < np; i++) rd_num(r);
    *npacked = np;
    return 0;
}

static int read_streams(rd_t *r, streams_t *s)
{
    nh_memset(s, 0, sizeof *s);
    u32 t = (u32)rd_num(r);
    if (t == 0x06) {                            /* PackInfo */
        s->packpos = rd_num(r);
        s->npack = (u32)rd_num(r);
        if (s->npack > MAXF + 4) return -1;
        for (;;) {
            t = (u32)rd_num(r);
            if (t == 0) break;
            if (t == 0x09) for (u32 i = 0; i < s->npack; i++) s->packsz[i] = rd_num(r);
            else if (t == 0x0A) digests(r, s->npack);
            else return -1;
            if (r->bad) return -1;
        }
        t = (u32)rd_num(r);
    }
    if (t == 0x07) {                            /* UnPackInfo */
        if (rd_num(r) != 0x0B) return -1;
        s->nfold = (u32)rd_num(r);
        if (s->nfold > MAXF || rd_byte(r) != 0) return -1;
        u32 pk = 0;
        for (u32 i = 0; i < s->nfold; i++) {
            u32 np;
            int e = read_folder(r, &s->f[i], &np);
            if (e < 0) return e;
            s->f[i].packidx = pk; pk += np;
            s->f[i].nsub = 1;
        }
        if (rd_num(r) != 0x0C) return -1;
        for (u32 i = 0; i < s->nfold; i++) {
            /* one size per coder output; the folder's result is the last
             * for the single-coder folders we decode, and for chains it is
             * only used to place substreams, where the main output is the
             * one listed first by 7-Zip's chains (BCJ2 output) */
            u32 no = s->f[i].nout;
            for (u32 j = 0; j < no; j++) { u64 v = rd_num(r); if (j == s->f[i].mainout) s->f[i].unpack = v; }
        }
        for (;;) {
            t = (u32)rd_num(r);
            if (t == 0) break;
            if (t == 0x0A) digests(r, s->nfold); else return -1;
            if (r->bad) return -1;
        }
        t = (u32)rd_num(r);
    }
    int have_sizes = 0;
    if (t == 0x08) {                            /* SubStreamsInfo */
        t = (u32)rd_num(r);
        if (t == 0x0D) { for (u32 i = 0; i < s->nfold; i++) s->f[i].nsub = (u32)rd_num(r); t = (u32)rd_num(r); }
        u32 n = 0;
        for (u32 i = 0; i < s->nfold; i++) n += s->f[i].nsub;
        if (n > MAXS) return -1;
        if (t == 0x09) {
            u32 k = 0;
            for (u32 i = 0; i < s->nfold; i++) {
                if (!s->f[i].nsub) continue;
                u64 sum = 0, off = 0;
                for (u32 j = 0; j + 1 < s->f[i].nsub; j++) { u64 v = rd_num(r); s->subsz[k] = v; s->subfold[k] = i; s->suboff[k] = off; off += v; sum += v; k++; }
                s->subsz[k] = s->f[i].unpack - sum; s->subfold[k] = i; s->suboff[k] = off; k++;
            }
            have_sizes = 1;
            t = (u32)rd_num(r);
        }
        while (t != 0) {
            if (t == 0x0A) {                    /* digests of streams without folder CRC: skip */
                u32 m = 0;
                for (u32 i = 0; i < s->nfold; i++) m += s->f[i].nsub;
                digests(r, m);
            } else return -1;
            if (r->bad) return -1;
            t = (u32)rd_num(r);
        }
        s->nsub = n;
        t = (u32)rd_num(r);
    }
    if (!have_sizes) {
        u32 k = 0;
        for (u32 i = 0; i < s->nfold && k < MAXS; i++)
            for (u32 j = 0; j < s->f[i].nsub; j++) { s->subsz[k] = s->f[i].unpack; s->subfold[k] = i; s->suboff[k] = 0; k++; }
        s->nsub = k;
    }
    if (t != 0) return -1;
    return r->bad ? -1 : 0;
}

/* ---- decoding a folder into a window of its output ------------------------ */
typedef struct {
    u64 seen, want_off; u32 want_len;
    u8 *out; u32 got;
    u32 next_note, t0;
} take_t;
static void take(void *ctx, const u8 *d, u32 n)
{
    take_t *t = ctx;
    u64 a = t->seen, b = t->seen + n;
    u64 lo = a > t->want_off ? a : t->want_off;
    u64 hi = b < t->want_off + t->want_len ? b : t->want_off + t->want_len;
    if (hi > lo) { nh_memcpy(t->out + (u32)(lo - t->want_off), d + (u32)(lo - a), (u32)(hi - lo)); t->got += (u32)(hi - lo); }
    t->seen = b;
    if ((u32)(b >> 20) >= t->next_note) {
        u64 end = t->want_off + t->want_len;
        nh_log("  unpacking... %u of %u MB", (u32)(b >> 20), (u32)(end >> 20));
        t->next_note += 8;
    }
    plat_relax();
}

static int unpack_folder(nh_src_fn src, void *ctx, u32 base, streams_t *s, u32 fi,
                         u64 off, u32 len, u8 *out, char *err, int emax)
{
    folder_t *f = &s->f[fi];
    if (f->method > 2) { nh_snprintf(err, emax, "the file is in a block packed with a filter chain (not supported)"); return -1; }
    u64 pos = s->packpos;
    for (u32 i = 0; i < f->packidx; i++) pos += s->packsz[i];
    u32 pstart = base + 32 + (u32)pos, pend = pstart + (u32)s->packsz[f->packidx];
    if (f->method == 0) {
        if (src(ctx, pstart + (u32)off, out, len) != (int)len) { nh_snprintf(err, emax, "read error"); return -1; }
        return 0;
    }
    static u8 ibuf[1 << 18];
    lz_in_t in = { src, ctx, ibuf, sizeof ibuf, pstart, pend, 0, 0, 0 };
    u32 ds;
    if (f->method == 2) {
        u32 p = f->props[0];
        ds = p >= 40 ? 0xFFFFFFFFu : (2u | (p & 1)) << (p / 2 + 11);
    } else ds = f->props[1] | f->props[2] << 8 | f->props[3] << 16 | (u32)f->props[4] << 24;
    u64 need = off + len;
    if (ds > need) ds = (u32)need;
    lz_t *z = plat_alloc(sizeof *z);
    if (!z || lz_init(z, ds) < 0) {
        if (z) plat_free(z);
        nh_snprintf(err, emax, "not enough memory to unpack (%u MB dictionary)", ds >> 20);
        return -1;
    }
    take_t t = { 0, off, len, out, 0, 8, plat_ms() };
    z->in = &in; z->sink = take; z->sink_ctx = &t;
    int r = f->method == 2 ? lz_lzma2(z, need) : lz_lzma(z, f->props, need);
    lz_free(z); plat_free(z);
    if (r < 0 || t.got != len) { nh_snprintf(err, emax, "the archive data is damaged (unpacked %u of %u bytes)", t.got, len); return -1; }
    return 0;
}

/* ---- names ------------------------------------------------------------------ */
static int name_match(const u8 *w, u32 nchars, const char *want)
{
    char a[260];
    u32 n = 0;
    for (u32 i = 0; i < nchars && n + 1 < sizeof a; i++) {
        u32 c = w[2 * i] | w[2 * i + 1] << 8;
        if (!c) break;
        a[n++] = c == '\\' ? '/' : c < 128 ? (char)c : '?';
    }
    a[n] = 0;
    u32 wl = nh_strlen(want);
    if (n < wl) return 0;
    if (nh_stricmp(a + n - wl, want)) return 0;
    return n == wl || a[n - wl - 1] == '/';
}

int nh_7z_extract(nh_src_fn src, void *ctx, u32 total, const char *want,
                  u8 **out, u32 *outlen, char *err, int emax)
{
    static const u8 sig[6] = { '7', 'z', 0xBC, 0xAF, 0x27, 0x1C };
    u8 *scan = plat_alloc(65536 + 32);
    if (!scan) { nh_snprintf(err, emax, "out of memory"); return -1; }
    u32 base = 0xFFFFFFFFu;
    u8 sh[32];
    /* the archive may follow a program stub: look through the first 8 MB */
    for (u32 off = 0; off < total && off < (8u << 20) && base == 0xFFFFFFFFu; off += 65536) {
        int got = src(ctx, off, scan, 65536 + 32);
        if (got < 32) break;
        for (int i = 0; i + 32 <= got && base == 0xFFFFFFFFu; i++) {
            if (scan[i] != '7' || nh_memcmp(scan + i, sig, 6)) continue;
            if (crc32(0, scan + i + 12, 20) != (scan[i + 8] | scan[i + 9] << 8 | scan[i + 10] << 16 | (u32)scan[i + 11] << 24)) continue;
            base = off + (u32)i; nh_memcpy(sh, scan + i, 32);
        }
    }
    plat_free(scan);
    if (base == 0xFFFFFFFFu) { nh_snprintf(err, emax, "no 7z archive inside this file"); return -1; }
    u64 nho = 0, nhs = 0;
    for (int i = 7; i >= 0; i--) { nho = (nho << 8) | sh[12 + i]; nhs = (nhs << 8) | sh[20 + i]; }
    u32 nhcrc = sh[28] | sh[29] << 8 | sh[30] << 16 | (u32)sh[31] << 24;
    if (nhs > (16u << 20) || base + 32 + nho + nhs > total) { nh_snprintf(err, emax, "7z header out of range (file incomplete?)"); return -1; }
    u8 *hdr = plat_alloc((u32)nhs);
    if (!hdr || src(ctx, base + 32 + (u32)nho, hdr, (u32)nhs) != (int)nhs) { nh_snprintf(err, emax, "cannot read the 7z header"); return -1; }
    if (crc32(0, hdr, (u32)nhs) != nhcrc) { nh_snprintf(err, emax, "7z header checksum mismatch"); return -1; }
    nh_log("  7z archive at offset %u, header %u bytes", base, (u32)nhs);

    static streams_t s;
    rd_t r = { hdr, hdr + nhs, 0 };
    u32 hlen = (u32)nhs;
    while (r.p < r.end && *r.p == 0x17) {      /* packed header */
        r.p++;
        int e = read_streams(&r, &s);
        if (e < 0 || s.nfold != 1) { nh_snprintf(err, emax, "unsupported 7z header (%d)", e); return -1; }
        u32 n = (u32)s.f[0].unpack;
        if (n > (32u << 20)) { nh_snprintf(err, emax, "7z header too large"); return -1; }
        u8 *h2 = plat_alloc(n);
        if (!h2 || unpack_folder(src, ctx, base, &s, 0, 0, n, h2, err, emax) < 0) return -1;
        plat_free(hdr); hdr = h2; hlen = n;
        r.p = hdr; r.end = hdr + n;
        nh_log("  7z header unpacked: %u bytes", n);
    }
    (void)hlen;
    if (rd_num(&r) != 0x01) { nh_snprintf(err, emax, "bad 7z header"); return -1; }
    u32 t = (u32)rd_num(&r);
    if (t == 0x02) {                            /* archive properties */
        for (;;) { u64 ty = rd_num(&r); if (!ty) break; rd_skip(&r, rd_num(&r)); }
        t = (u32)rd_num(&r);
    }
    if (t == 0x03) { streams_t dummy; if (read_streams(&r, &dummy) < 0) goto bad; t = (u32)rd_num(&r); }
    if (t == 0x04) { int e = read_streams(&r, &s); if (e < 0) { nh_snprintf(err, emax, "unsupported 7z archive layout (%d)", e); return -1; } t = (u32)rd_num(&r); }
    if (t != 0x05) goto bad;
    u32 nfiles = (u32)rd_num(&r);
    if (nfiles > MAXS) { nh_snprintf(err, emax, "too many files in the archive"); return -1; }
    static u8 empty[MAXS];
    nh_memset(empty, 0, sizeof empty);
    const u8 *names = NULL; u32 namelen = 0;
    for (;;) {
        u32 ty = (u32)rd_num(&r);
        if (!ty) break;
        u64 sz = rd_num(&r);
        const u8 *pp = r.p;
        if (ty == 0x0E) { rd_t b = { pp, pp + sz, 0 }; bits(&b, empty, nfiles); }
        else if (ty == 0x11) { if (sz < 1 || pp[0] != 0) goto bad; names = pp + 1; namelen = (u32)sz - 1; }
        rd_skip(&r, sz);
        if (r.bad) goto bad;
    }
    if (!names) goto bad;
    u32 np = 0, sub = 0;
    for (u32 i = 0; i < nfiles; i++) {
        u32 start = np;
        while (np + 1 < namelen && (names[np] | names[np + 1])) np += 2;
        u32 nch = (np - start) / 2;
        np += 2;
        if (empty[i]) continue;
        if (sub >= s.nsub) goto bad;
        if (name_match(names + start, nch, want)) {
            u32 fi = s.subfold[sub];
            u64 sz = s.subsz[sub];
            if (sz > (256u << 20)) { nh_snprintf(err, emax, "file too large"); return -1; }
            nh_log("  found %s: %u bytes in block %u at %u MB", want, (u32)sz, fi, (u32)(s.suboff[sub] >> 20));
            u8 *o = plat_alloc((u32)sz + 16);
            if (!o) { nh_snprintf(err, emax, "out of memory for %u bytes", (u32)sz); return -1; }
            plat_free(hdr);
            if (unpack_folder(src, ctx, base, &s, fi, s.suboff[sub], (u32)sz, o, err, emax) < 0) { plat_free(o); return -1; }
            *out = o; *outlen = (u32)sz;
            return 0;
        }
        sub++;
    }
    nh_snprintf(err, emax, "%s is not in this package", want);
    return -1;
bad:
    nh_snprintf(err, emax, "damaged or unsupported 7z header");
    return -1;
}

u32 nh_crc32(const void *p, u32 n) { return crc32(0, p, n); }
