/* Fragmented MP4 (DASH, as served by YouTube for 480p/720p/1080p) track
 * index for the PicoOS Browser.  Written for PicoOS from the ISO BMFF box
 * layout: the init segment (ftyp + moov + sidx) gives the segment table,
 * and each moof is parsed lazily while playing, so opening a two-hour video
 * costs one small read instead of hundreds of range requests. */
#ifndef PICO_BROWSER_FRAG_H
#define PICO_BROWSER_FRAG_H

#include <stdint.h>
#include <stddef.h>

/* 0 = complete, 1 = fatal error, 2 = would block (try again later) */
typedef int (*frag_read_fn)(int64_t offset, void *buffer, size_t size, void *token);

typedef struct {
    uint32_t offset, size;      /* absolute byte span of the segment */
    int64_t time;               /* start, in media timescale units    */
    uint32_t duration;
} frag_seg_t;

typedef struct {
    uint32_t offset, size, duration;
    int32_t cts;                /* composition offset (pts - dts) */
    uint8_t sync;
} frag_sample_t;

typedef struct {
    uint32_t track_id, timescale;           /* from tkhd / mdhd          */
    uint32_t trex_duration, trex_size, trex_flags;
    uint32_t file_size;
    frag_seg_t *seg;
    int nseg;
    int64_t total;                          /* duration in timescale units */

    /* playback cursor */
    int seg_i;                              /* current segment            */
    uint32_t moof_at;                       /* next box to inspect        */
    int loaded;                             /* a fragment table is loaded */
    frag_sample_t *s;
    unsigned ns, cap, si;
    int64_t dts;                            /* decode time of sample si   */
    uint8_t *box;                           /* moof scratch buffer        */
    unsigned box_cap;
} frag_track_t;

/* Parse an init segment that ends after the sidx box.  The moov must hold a
 * track with the given handler ('vide' or 'soun').  0 on success. */
int  frag_init(frag_track_t *t, const uint8_t *init, unsigned len, uint32_t file_size,
               const char *handler);
void frag_free(frag_track_t *t);
/* The current sample: 0 ok, 1 end of stream, 2 would block, -1 error. */
int  frag_peek(frag_track_t *t, frag_read_fn read, void *token, frag_sample_t *out, int64_t *dts);
void frag_next(frag_track_t *t);
/* Position at the segment that contains `time` (timescale units), or at
 * the first segment that starts at or after it when after != 0.  Returns
 * the segment index or -1 when there is none. */
int  frag_find(const frag_track_t *t, int64_t time, int after);
void frag_seek(frag_track_t *t, int seg);
/* Bytes from the start of segment `seg` (prefetch hint). */
uint32_t frag_seg_offset(const frag_track_t *t, int seg);

#endif
