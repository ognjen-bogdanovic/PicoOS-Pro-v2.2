/* Execute the real freestanding i386 minimp4/edge264 path without hosted libc.
 * The MP4 and FFmpeg per-frame CRC32 vector are linked into the process. */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define MINIMP4_IMPLEMENTATION
#include "minimp4.h"
#include "edge264.h"

extern const unsigned char _binary_tests_media_format18_mp4_start[];
extern const unsigned char _binary_tests_media_format18_mp4_end[];
extern const uint32_t _binary_tests_media_format18_video_crc32_bin_start[];

typedef struct { const unsigned char *data; size_t size; } Reader;
typedef struct {
    Edge264Decoder *dec;
    const int64_t *sorted_pts;
    unsigned char *seen;
    unsigned samples, frames, bad;
    int width, height;
} Context;
static uint32_t crc_table[256];

static void crc_init(void)
{
    for (unsigned i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int j = 0; j < 8; j++) c = (c >> 1) ^ (0xEDB88320u & (uint32_t)-(int)(c & 1));
        crc_table[i] = c;
    }
}
static uint32_t crc_bytes(uint32_t c, const unsigned char *p, size_t n)
{
    while (n--) c = (c >> 8) ^ crc_table[(c ^ *p++) & 255];
    return c;
}
static int read_mem(int64_t offset, void *buffer, size_t size, void *token)
{
    Reader *r = (Reader *)token;
    if (offset < 0 || (uint64_t)offset > r->size || size > r->size - (size_t)offset) return 1;
    memcpy(buffer, r->data + (size_t)offset, size);
    return 0;
}
static int cmp_i64(const void *a, const void *b)
{
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return x < y ? -1 : x > y;
}
static int pts_rank(const Context *c, int64_t pts)
{
    unsigned lo = 0, hi = c->samples;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if (c->sorted_pts[mid] < pts) lo = mid + 1; else hi = mid;
    }
    return lo < c->samples && c->sorted_pts[lo] == pts ? (int)lo : -1;
}
static int store_frame(Context *c, const Edge264Frame *f)
{
    if (f->bit_depth_Y != 8 || f->bit_depth_C != 8 || f->width_Y != 320 ||
        f->height_Y != 240 || f->width_C != 160 || f->height_C != 120) return -1;
    int rank = pts_rank(c, f->presentation_timestamp);
    if (rank < 0 || c->seen[rank]) return -1;
    uint32_t crc = 0xFFFFFFFFu;
    for (int y = 0; y < f->height_Y; y++)
        crc = crc_bytes(crc, f->samples[0] + y * f->stride_Y, f->width_Y);
    for (int p = 1; p < 3; p++)
        for (int y = 0; y < f->height_C; y++)
            crc = crc_bytes(crc, f->samples[p] + y * f->stride_C, f->width_C);
    crc ^= 0xFFFFFFFFu;
    if (crc != _binary_tests_media_format18_video_crc32_bin_start[rank]) {
        if (c->bad < 8) printf("frame CRC mismatch: rank=%u got=%x expected=%x\n", rank, crc,
                               _binary_tests_media_format18_video_crc32_bin_start[rank]);
        c->bad++;
    }
    c->seen[rank] = 1;
    c->frames++;
    c->width = f->width_Y; c->height = f->height_Y;
    return 0;
}
static int drain(Context *c)
{
    Edge264Frame f;
    int res;
    while ((res = edge264_get_frame(c->dec, &f, 0)) == 0)
        if (store_frame(c, &f)) return -1;
    return res == ENOMSG ? 0 : -1;
}
static int decode_nal(Context *c, const unsigned char *nal, const unsigned char *end)
{
    for (;;) {
        int res = edge264_decode_NAL(c->dec, nal, end, NULL, NULL);
        if (drain(c)) return -1;
        if (res != ENOBUFS) return res;
    }
}
int main(void)
{
    crc_init();
    Reader reader = {_binary_tests_media_format18_mp4_start,
                     (size_t)(_binary_tests_media_format18_mp4_end - _binary_tests_media_format18_mp4_start)};
    MP4D_demux_t mp4;
    if (!MP4D_open(&mp4, read_mem, &reader, (int64_t)reader.size)) { printf("MP4 open failed\n"); return 1; }
    unsigned track;
    for (track = 0; track < mp4.track_count; track++)
        if (mp4.track[track].object_type_indication == MP4_OBJECT_TYPE_AVC) break;
    if (track == mp4.track_count) return 1;
    MP4D_track_t *tr = &mp4.track[track];
    if (tr->sample_count != 284 || tr->composition_offset_count < 284) { printf("unexpected MP4 vector\n"); return 1; }
    int64_t *pts = malloc(284 * sizeof(*pts)), *sorted = malloc(284 * sizeof(*sorted));
    unsigned char *seen = calloc(284, 1);
    if (!pts || !sorted || !seen) return 1;
    for (unsigned i = 0; i < 284; i++) {
        unsigned dts;
        MP4D_sample_time(&mp4, track, i, &dts, NULL);
        pts[i] = (int64_t)(unsigned)dts + tr->composition_offset[i];
        sorted[i] = pts[i];
    }
    qsort(sorted, 284, sizeof(*sorted), cmp_i64);
    Context c; memset(&c, 0, sizeof(c));
    c.sorted_pts = sorted; c.seen = seen; c.samples = 284;
    c.dec = edge264_alloc(0, NULL, NULL, 0, NULL, NULL, NULL);
    if (!c.dec) { printf("edge264 allocation failed\n"); return 1; }
    int res = 0;
    for (int pass = 0; pass < 2 && res == 0; pass++)
        for (int i = 0;; i++) {
            int bytes = 0;
            const unsigned char *nal = pass ? MP4D_read_pps(&mp4, track, i, &bytes) : MP4D_read_sps(&mp4, track, i, &bytes);
            if (!nal) break;
            if (bytes <= 0 || (res = decode_nal(&c, nal, nal + bytes)) != 0) break;
        }
    unsigned char *sample = NULL; size_t cap = 0;
    for (unsigned i = 0; i < 284 && res == 0; i++) {
        unsigned bytes, dts, duration;
        MP4D_file_offset_t offset = MP4D_frame_offset(&mp4, track, i, &bytes, &dts, &duration);
        if (!bytes || bytes > 1024 * 1024 || offset > reader.size || bytes > reader.size - offset) { res = EBADMSG; break; }
        if (bytes > cap) { sample = realloc(sample, bytes); cap = bytes; if (!sample) { res = ENOMEM; break; } }
        if (read_mem(offset, sample, bytes, &reader)) { res = EIO; break; }
        edge264_set_presentation_timestamp(c.dec, pts[i]);
        unsigned pos = 0;
        while (pos < bytes && res == 0) {
            if (bytes - pos < tr->avc_nal_length_size) { res = EBADMSG; break; }
            unsigned nal_bytes = 0;
            for (unsigned j = 0; j < tr->avc_nal_length_size; j++) nal_bytes = (nal_bytes << 8) | sample[pos + j];
            pos += tr->avc_nal_length_size;
            if (!nal_bytes || nal_bytes > bytes - pos) { res = EBADMSG; break; }
            res = decode_nal(&c, sample + pos, sample + pos + nal_bytes);
            pos += nal_bytes;
        }
        (void)dts; (void)duration;
    }
    static const unsigned char eos = 0;
    while (res == 0 || res == ENOBUFS) {
        res = edge264_decode_NAL(c.dec, &eos, &eos, NULL, NULL);
        if (drain(&c)) { res = EBADMSG; break; }
    }
    unsigned missing = 0;
    for (unsigned i = 0; i < 284; i++) missing += !seen[i];
    printf("i386 MP4/H264: result=%u frames=%u missing=%u CRC-errors=%u %ux%u\n",
           (unsigned)res, c.frames, missing, c.bad, c.width, c.height);
    edge264_free(&c.dec);
    MP4D_close(&mp4);
    if (res == ENODATA && c.frames == 284 && !missing && !c.bad) {
        printf("I386 MP4/H264 CHECKS PASSED (284 CTS-ordered frames, all CRC32 values match FFmpeg)\n");
        return 0;
    }
    return 1;
}
