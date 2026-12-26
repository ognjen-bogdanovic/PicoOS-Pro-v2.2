/* Host validation: minimp4 -> CTS timestamps -> edge264 -> ordered YUV420. */
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MINIMP4_IMPLEMENTATION
#include "minimp4.h"
#include "edge264.h"

typedef struct { const unsigned char *data; size_t size; } Reader;
typedef struct {
    Edge264Decoder *dec;
    FILE *out;
    const int64_t *sorted_pts;
    unsigned char *seen;
    unsigned samples;
    unsigned frames;
    int width, height;
    size_t frame_size;
} DecodeContext;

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
static int pts_rank(const DecodeContext *c, int64_t pts)
{
    unsigned lo = 0, hi = c->samples;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if (c->sorted_pts[mid] < pts) lo = mid + 1; else hi = mid;
    }
    return lo < c->samples && c->sorted_pts[lo] == pts ? (int)lo : -1;
}
static int store_frame(DecodeContext *c, const Edge264Frame *f)
{
    if (f->bit_depth_Y != 8 || f->bit_depth_C != 8 || f->width_Y <= 0 ||
        f->height_Y <= 0 || f->width_C <= 0 || f->height_C <= 0) return -1;
    if (!c->frame_size) {
        c->width = f->width_Y; c->height = f->height_Y;
        c->frame_size = (size_t)f->width_Y * f->height_Y + 2 * (size_t)f->width_C * f->height_C;
    }
    if (c->width != f->width_Y || c->height != f->height_Y) return -1;
    int rank = pts_rank(c, f->presentation_timestamp);
    if (rank < 0 || c->seen[rank]) {
        fprintf(stderr, "unknown or duplicate PTS %" PRId64 "\n", f->presentation_timestamp);
        return -1;
    }
    if (fseek(c->out, (long)((size_t)rank * c->frame_size), SEEK_SET)) return -1;
    for (int y = 0; y < f->height_Y; y++)
        if (fwrite(f->samples[0] + y * f->stride_Y, 1, f->width_Y, c->out) != (size_t)f->width_Y) return -1;
    for (int p = 1; p < 3; p++)
        for (int y = 0; y < f->height_C; y++)
            if (fwrite(f->samples[p] + y * f->stride_C, 1, f->width_C, c->out) != (size_t)f->width_C) return -1;
    c->seen[rank] = 1;
    c->frames++;
    return 0;
}
static int drain(DecodeContext *c)
{
    Edge264Frame f;
    int res;
    while ((res = edge264_get_frame(c->dec, &f, 0)) == 0)
        if (store_frame(c, &f)) return -1;
    return res == ENOMSG ? 0 : -1;
}
static int decode_nal(DecodeContext *c, const unsigned char *nal, const unsigned char *end)
{
    for (;;) {
        int res = edge264_decode_NAL(c->dec, nal, end, NULL, NULL);
        if (drain(c)) return -1;
        if (res != ENOBUFS) return res;
    }
}
int main(int argc, char **argv)
{
    if (argc != 3) { fprintf(stderr, "usage: mp4_edge264_dump in.mp4 out.yuv\n"); return 2; }
    FILE *in = fopen(argv[1], "rb");
    if (!in) return 2;
    fseek(in, 0, SEEK_END); long file_size = ftell(in); rewind(in);
    if (file_size <= 0) return 2;
    unsigned char *file_data = malloc((size_t)file_size);
    if (!file_data || fread(file_data, 1, (size_t)file_size, in) != (size_t)file_size) return 2;
    fclose(in);
    Reader reader = {file_data, (size_t)file_size};
    MP4D_demux_t mp4;
    if (!MP4D_open(&mp4, read_mem, &reader, file_size)) { fprintf(stderr, "MP4D_open failed\n"); return 1; }
    unsigned track;
    for (track = 0; track < mp4.track_count; track++)
        if (mp4.track[track].object_type_indication == MP4_OBJECT_TYPE_AVC) break;
    if (track == mp4.track_count) { fprintf(stderr, "no AVC track\n"); return 1; }
    MP4D_track_t *tr = &mp4.track[track];
    if (!tr->sample_count || tr->sample_count > 100000 ||
        (tr->composition_offset_count && tr->composition_offset_count < tr->sample_count) ||
        (tr->avc_nal_length_size != 1 && tr->avc_nal_length_size != 2 && tr->avc_nal_length_size != 4)) {
        fprintf(stderr, "bad AVC sample table\n"); return 1;
    }
    int64_t *pts = malloc(tr->sample_count * sizeof(*pts));
    int64_t *sorted = malloc(tr->sample_count * sizeof(*sorted));
    unsigned char *seen = calloc(tr->sample_count, 1);
    if (!pts || !sorted || !seen) return 1;
    for (unsigned i = 0; i < tr->sample_count; i++) {
        int offset = i < tr->composition_offset_count ? tr->composition_offset[i] : 0;
        unsigned dts;
        MP4D_sample_time(&mp4, track, i, &dts, NULL);
        pts[i] = (int64_t)(unsigned)dts + offset;
        sorted[i] = pts[i];
    }
    qsort(sorted, tr->sample_count, sizeof(*sorted), cmp_i64);
    for (unsigned i = 1; i < tr->sample_count; i++) if (sorted[i] == sorted[i-1]) { fprintf(stderr, "duplicate sample PTS\n"); return 1; }

    DecodeContext c;
    memset(&c, 0, sizeof(c));
    c.sorted_pts = sorted; c.seen = seen; c.samples = tr->sample_count;
    c.out = fopen(argv[2], "wb"); if (!c.out) return 2;
    c.dec = edge264_alloc(0, NULL, NULL, 0, NULL, NULL, NULL);
    if (!c.dec) return 1;
    edge264_set_presentation_timestamp(c.dec, 0);
    int res = 0;
    for (int pass = 0; pass < 2 && res == 0; pass++)
        for (int i = 0;; i++) {
            int bytes = 0;
            const unsigned char *nal = pass ? MP4D_read_pps(&mp4, track, i, &bytes) : MP4D_read_sps(&mp4, track, i, &bytes);
            if (!nal) break;
            if (bytes <= 0 || (res = decode_nal(&c, nal, nal + bytes)) != 0) break;
        }
    unsigned char *sample = NULL; size_t sample_cap = 0;
    for (unsigned i = 0; i < tr->sample_count && res == 0; i++) {
        unsigned bytes, dts, duration;
        MP4D_file_offset_t offset = MP4D_frame_offset(&mp4, track, i, &bytes, &dts, &duration);
        if (!bytes || bytes > 16 * 1024 * 1024 || offset > reader.size || bytes > reader.size - offset) { res = EBADMSG; break; }
        if (bytes > sample_cap) {
            unsigned char *p = realloc(sample, bytes);
            if (!p) { res = ENOMEM; break; }
            sample = p; sample_cap = bytes;
        }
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
    if (res != ENODATA) fprintf(stderr, "decoder result %d after %u samples\n", res, tr->sample_count);
    for (unsigned i = 0; i < tr->sample_count; i++) if (!seen[i]) { fprintf(stderr, "missing PTS rank %u\n", i); res = EBADMSG; break; }
    printf("MP4/edge264 result=%d, frames=%u/%u, %dx%d, timescale=%u, NAL-length=%u\n",
           res, c.frames, tr->sample_count, c.width, c.height, tr->timescale, tr->avc_nal_length_size);
    free(sample); edge264_free(&c.dec); fclose(c.out); MP4D_close(&mp4);
    free(pts); free(sorted); free(seen); free(file_data);
    return res == ENODATA && c.frames == c.samples ? 0 : 1;
}
