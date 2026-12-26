#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#define MINIMP4_IMPLEMENTATION
#include "minimp4.h"
static int rd(int64_t off, void *buf, size_t size, void *token)
{
    FILE *f = token;
    return fseek(f, (long)off, SEEK_SET) || fread(buf, 1, size, f) != size;
}
int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    FILE *f = fopen(argv[1], "rb"); if (!f) return 2;
    fseek(f, 0, SEEK_END); long bytes = ftell(f); fseek(f, 0, SEEK_SET);
    MP4D_demux_t mp4;
    if (!MP4D_open(&mp4, rd, f, bytes)) return 1;
    printf("movie scale=%u duration=%u tracks=%u\n", mp4.timescale, mp4.duration_lo, mp4.track_count);
    for (unsigned t = 0; t < mp4.track_count; t++) {
        MP4D_track_t *tr = &mp4.track[t];
        printf("track=%u type=%02x scale=%u duration=%u samples=%u edit=%lld delay=%llu complex=%d\n",
               t, tr->object_type_indication, tr->timescale, tr->duration_lo, tr->sample_count,
               (long long)tr->edit_media_time, (unsigned long long)tr->edit_delay_movie, tr->edit_complex);
        for (unsigned i = 0; i < tr->sample_count && i < 4; i++) {
            unsigned size, ts, dur; MP4D_frame_offset(&mp4, t, i, &size, &ts, &dur);
            int ct = tr->composition_offset && i < tr->composition_offset_count ? tr->composition_offset[i] : 0;
            printf(" sample=%u dts=%u ct=%d pts=%lld dur=%u\n", i, ts, ct,
                   (long long)((int64_t)ts + ct - tr->edit_media_time), dur);
        }
    }
    MP4D_close(&mp4); fclose(f); return 0;
}
