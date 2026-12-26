/* Fragmented MP4 track index - see browser_frag.h.  PicoOS original code. */
#include "browser_frag.h"
#include <stdlib.h>
#include <string.h>

#define FRAG_MAX_SEGMENTS 20000
#define FRAG_MAX_MOOF (512 * 1024)
#define FRAG_MAX_SAMPLES 65536

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }
static int is_type(const uint8_t *p, const char *t) { return p[0] == (uint8_t)t[0] && p[1] == (uint8_t)t[1] && p[2] == (uint8_t)t[2] && p[3] == (uint8_t)t[3]; }

/* One box inside [p, end): returns the header size (8/16) and stores the
 * payload size, or 0 when the box is malformed. */
static unsigned box_at(const uint8_t *p, const uint8_t *end, uint64_t *size)
{
    if (end - p < 8) return 0;
    uint64_t s = be32(p);
    unsigned h = 8;
    if (s == 1) {
        if (end - p < 16) return 0;
        s = be64(p + 8); h = 16;
    } else if (s == 0) s = (uint64_t)(end - p);
    if (s < h || s > (uint64_t)(end - p)) return 0;
    *size = s;
    return h;
}

typedef struct {
    uint32_t id, timescale;
    int match;
} trak_info_t;

static void parse_trak(const uint8_t *p, const uint8_t *end, trak_info_t *ti, const char *handler)
{
    while (p < end) {
        uint64_t s; unsigned h = box_at(p, end, &s);
        if (!h) return;
        const uint8_t *b = p + h, *e = p + s;
        if (is_type(p + 4, "tkhd") && e - b >= 24) {
            ti->id = be32(b + (b[0] == 1 ? 20 : 12));
        } else if (is_type(p + 4, "mdia")) {
            parse_trak(b, e, ti, handler);
        } else if (is_type(p + 4, "mdhd") && e - b >= 24) {
            ti->timescale = be32(b + (b[0] == 1 ? 20 : 12));
        } else if (is_type(p + 4, "hdlr") && e - b >= 12) {
            if (is_type(b + 8, handler)) ti->match = 1;
        }
        p = e;
    }
}

int frag_init(frag_track_t *t, const uint8_t *init, unsigned len, uint32_t file_size,
              const char *handler)
{
    memset(t, 0, sizeof *t);
    t->file_size = file_size;
    const uint8_t *p = init, *end = init + len;
    const uint8_t *sidx = 0; uint64_t sidx_size = 0; uint32_t sidx_end = 0;
    int have_track = 0;
    while (p < end) {
        uint64_t s; unsigned h = box_at(p, end, &s);
        if (!h) break;
        const uint8_t *b = p + h, *e = p + s;
        if (is_type(p + 4, "moov")) {
            /* first pass: the wanted trak; second: its trex defaults */
            for (const uint8_t *q = b; q < e;) {
                uint64_t qs; unsigned qh = box_at(q, e, &qs);
                if (!qh) break;
                if (is_type(q + 4, "trak") && !have_track) {
                    trak_info_t ti; memset(&ti, 0, sizeof ti);
                    parse_trak(q + qh, q + qs, &ti, handler);
                    if (ti.match && ti.timescale) {
                        t->track_id = ti.id; t->timescale = ti.timescale; have_track = 1;
                    }
                }
                q += qs;
            }
            for (const uint8_t *q = b; q < e && have_track;) {
                uint64_t qs; unsigned qh = box_at(q, e, &qs);
                if (!qh) break;
                if (is_type(q + 4, "mvex")) {
                    for (const uint8_t *r = q + qh; r < q + qs;) {
                        uint64_t rs; unsigned rh = box_at(r, q + qs, &rs);
                        if (!rh) break;
                        if (is_type(r + 4, "trex") && rs >= rh + 24 && be32(r + rh + 4) == t->track_id) {
                            t->trex_duration = be32(r + rh + 12);
                            t->trex_size = be32(r + rh + 16);
                            t->trex_flags = be32(r + rh + 20);
                        }
                        r += rs;
                    }
                }
                q += qs;
            }
        } else if (is_type(p + 4, "sidx") && !sidx) {
            sidx = b; sidx_size = s - h; sidx_end = (uint32_t)(e - init);
        }
        p = e;
    }
    if (!have_track || !sidx || sidx_size < 24) return -1;

    /* sidx: version/flags, reference_ID, timescale, earliest time, first
     * offset, reserved, reference count, then 12 bytes per reference. */
    const uint8_t *q = sidx;
    int v1 = q[0] == 1;
    uint32_t sidx_ts = be32(q + 8);
    uint64_t earliest = v1 ? be64(q + 12) : be32(q + 12);
    uint64_t first = v1 ? be64(q + 20) : be32(q + 16);
    q += v1 ? 28 : 20;
    if ((uint64_t)(q + 4 - sidx) > sidx_size || !sidx_ts) return -1;
    unsigned count = (unsigned)q[2] << 8 | q[3];
    q += 4;
    if (!count || count > FRAG_MAX_SEGMENTS || (uint64_t)(q - sidx) + 12ull * count > sidx_size) return -1;
    t->seg = (frag_seg_t *)malloc(sizeof(frag_seg_t) * count);
    if (!t->seg) return -1;
    uint64_t offset = (uint64_t)sidx_end + first;
    uint64_t time = earliest;           /* in sidx timescale */
    for (unsigned i = 0; i < count; i++, q += 12) {
        uint32_t ref = be32(q), dur = be32(q + 4);
        if (ref & 0x80000000u) { free(t->seg); t->seg = 0; return -1; } /* nested sidx: unsupported */
        uint32_t size = ref & 0x7fffffffu;
        if (offset + size > file_size) { free(t->seg); t->seg = 0; return -1; }
        frag_seg_t *g = &t->seg[t->nseg++];
        g->offset = (uint32_t)offset; g->size = size;
        g->time = (int64_t)(time * t->timescale / sidx_ts);
        g->duration = (uint32_t)((uint64_t)dur * t->timescale / sidx_ts);
        offset += size; time += dur;
    }
    t->total = (int64_t)(time * t->timescale / sidx_ts);
    t->seg_i = 0; t->moof_at = t->seg[0].offset; t->loaded = 0;
    return 0;
}

void frag_free(frag_track_t *t)
{
    if (!t) return;
    free(t->seg); free(t->s); free(t->box);
    memset(t, 0, sizeof *t);
}

uint32_t frag_seg_offset(const frag_track_t *t, int seg)
{
    if (seg < 0 || seg >= t->nseg) return t->file_size;
    return t->seg[seg].offset;
}

int frag_find(const frag_track_t *t, int64_t time, int after)
{
    if (!t->nseg) return -1;
    int lo = 0, hi = t->nseg;               /* first segment with start > time */
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (t->seg[mid].time <= time) lo = mid + 1; else hi = mid;
    }
    if (after) {
        int i = lo;
        if (i > 0 && t->seg[i - 1].time == time) i--;
        return i < t->nseg ? i : -1;
    }
    return lo > 0 ? lo - 1 : 0;
}

void frag_seek(frag_track_t *t, int seg)
{
    if (seg < 0) seg = t->nseg;
    t->seg_i = seg;
    t->moof_at = seg < t->nseg ? t->seg[seg].offset : t->file_size;
    t->loaded = 0; t->ns = 0; t->si = 0;
}

/* Parse one moof (already in t->box, `size` bytes, starting at file offset
 * `at`).  Only the traf of our track is used. */
static int parse_moof(frag_track_t *t, uint32_t at, unsigned size)
{
    const uint8_t *p = t->box + 8, *end = t->box + size;
    t->ns = 0; t->si = 0;
    int have_time = 0;
    while (p < end) {
        uint64_t s; unsigned h = box_at(p, end, &s);
        if (!h) return -1;
        if (is_type(p + 4, "traf")) {
            const uint8_t *e = p + s;
            uint32_t tf_flags = 0, def_dur = t->trex_duration, def_size = t->trex_size, def_flags = t->trex_flags;
            uint64_t base = at;
            int ours = 0;
            for (const uint8_t *q = p + h; q < e;) {
                uint64_t qs; unsigned qh = box_at(q, e, &qs);
                if (!qh) return -1;
                const uint8_t *b = q + qh, *be = q + qs;
                if (is_type(q + 4, "tfhd") && be - b >= 8) {
                    tf_flags = be32(b) & 0xffffff;
                    ours = be32(b + 4) == t->track_id;
                    const uint8_t *f = b + 8;
                    if (tf_flags & 0x1) { if (be - f < 8) return -1; base = be64(f); f += 8; }
                    if (tf_flags & 0x2) f += 4;
                    if (tf_flags & 0x8) { if (be - f < 4) return -1; def_dur = be32(f); f += 4; }
                    if (tf_flags & 0x10) { if (be - f < 4) return -1; def_size = be32(f); f += 4; }
                    if (tf_flags & 0x20) { if (be - f < 4) return -1; def_flags = be32(f); f += 4; }
                } else if (ours && is_type(q + 4, "tfdt") && be - b >= 8) {
                    t->dts = b[0] == 1 ? (int64_t)be64(b + 4) : (int64_t)be32(b + 4);
                    have_time = 1;
                } else if (ours && is_type(q + 4, "trun") && be - b >= 8) {
                    uint32_t flags = be32(b) & 0xffffff, count = be32(b + 4);
                    int version = b[0];
                    const uint8_t *f = b + 8;
                    int32_t data_off = 0; uint32_t first_flags = 0;
                    if (flags & 0x1) { if (be - f < 4) return -1; data_off = (int32_t)be32(f); f += 4; }
                    if (flags & 0x4) { if (be - f < 4) return -1; first_flags = be32(f); f += 4; }
                    unsigned per = ((flags & 0x100) ? 4 : 0) + ((flags & 0x200) ? 4 : 0) +
                                   ((flags & 0x400) ? 4 : 0) + ((flags & 0x800) ? 4 : 0);
                    if (count > FRAG_MAX_SAMPLES || t->ns + count > FRAG_MAX_SAMPLES ||
                        (uint64_t)per * count > (uint64_t)(be - f)) return -1;
                    if (t->ns + count > t->cap) {
                        unsigned nc = t->ns + count + 64;
                        frag_sample_t *ns = (frag_sample_t *)realloc(t->s, sizeof(frag_sample_t) * nc);
                        if (!ns) return -1;
                        t->s = ns; t->cap = nc;
                    }
                    uint64_t pos = base + (uint64_t)(int64_t)data_off;
                    for (uint32_t i = 0; i < count; i++) {
                        frag_sample_t *sm = &t->s[t->ns++];
                        uint32_t sf = def_flags;
                        sm->duration = def_dur; sm->size = def_size; sm->cts = 0;
                        if (flags & 0x100) { sm->duration = be32(f); f += 4; }
                        if (flags & 0x200) { sm->size = be32(f); f += 4; }
                        if (flags & 0x400) { sf = be32(f); f += 4; }
                        else if (i == 0 && (flags & 0x4)) sf = first_flags;
                        if (flags & 0x800) {
                            uint32_t c = be32(f); f += 4;
                            sm->cts = version ? (int32_t)c : (int32_t)(c > 0x7fffffffu ? 0x7fffffff : c);
                        }
                        sm->sync = !(sf & 0x10000);
                        if (pos + sm->size > t->file_size) return -1;
                        sm->offset = (uint32_t)pos;
                        pos += sm->size;
                    }
                }
                q += qs;
            }
        }
        p += s;
    }
    if (!have_time) {
        /* no tfdt: continue from the segment start */
        t->dts = t->seg_i < t->nseg ? t->seg[t->seg_i].time : 0;
    }
    return 0;
}

static int load_fragment(frag_track_t *t, frag_read_fn read, void *token)
{
    for (int guard = 0; guard < 64; guard++) {
        if (t->seg_i >= t->nseg) return 1;
        uint32_t seg_end = t->seg[t->seg_i].offset + t->seg[t->seg_i].size;
        if (t->moof_at + 8 > seg_end) {
            t->seg_i++;
            if (t->seg_i >= t->nseg) return 1;
            t->moof_at = t->seg[t->seg_i].offset;
            continue;
        }
        uint8_t hdr[8];
        int r = read(t->moof_at, hdr, 8, token);
        if (r) return r == 2 ? 2 : -1;
        uint32_t size = be32(hdr);
        if (size < 8 || t->moof_at + size > seg_end) return -1;
        if (!is_type(hdr + 4, "moof")) { t->moof_at += size; continue; }   /* styp, emsg, mdat ... */
        if (size > FRAG_MAX_MOOF) return -1;
        if (size > t->box_cap) {
            uint8_t *nb = (uint8_t *)realloc(t->box, size);
            if (!nb) return -1;
            t->box = nb; t->box_cap = size;
        }
        r = read(t->moof_at, t->box, size, token);
        if (r) return r == 2 ? 2 : -1;
        if (parse_moof(t, t->moof_at, size)) return -1;
        /* the next box after this fragment's media data */
        uint32_t next = t->moof_at + size;
        for (unsigned i = 0; i < t->ns; i++)
            if (t->s[i].offset + t->s[i].size > next) next = t->s[i].offset + t->s[i].size;
        t->moof_at = next;
        if (!t->ns) continue;
        t->loaded = 1;
        return 0;
    }
    return -1;
}

int frag_peek(frag_track_t *t, frag_read_fn read, void *token, frag_sample_t *out, int64_t *dts)
{
    while (!t->loaded || t->si >= t->ns) {
        t->loaded = 0;
        int r = load_fragment(t, read, token);
        if (r) return r;
    }
    *out = t->s[t->si];
    if (dts) *dts = t->dts;
    return 0;
}

void frag_next(frag_track_t *t)
{
    if (!t->loaded || t->si >= t->ns) return;
    t->dts += t->s[t->si].duration;
    t->si++;
}
