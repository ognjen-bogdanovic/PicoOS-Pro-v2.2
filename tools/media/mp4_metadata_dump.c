/* Dump every demux record so compact-stts changes can be compared exactly. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#define MINIMP4_IMPLEMENTATION
#include "minimp4.h"

static int read_at(int64_t offset, void *buffer, size_t size, void *token)
{
    FILE *f = token;
    return fseek(f, (long)offset, SEEK_SET) || fread(buffer, 1, size, f) != size;
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 2;
    fseek(f, 0, SEEK_END);
    long bytes = ftell(f);
    fseek(f, 0, SEEK_SET);
    MP4D_demux_t mp4;
    if (!MP4D_open(&mp4, read_at, f, bytes)) return 1;
    printf("tracks=%u\n", mp4.track_count);
    for (unsigned t = 0; t < mp4.track_count; t++) {
        MP4D_track_t *track = &mp4.track[t];
        printf("track=%u samples=%u scale=%u\n", t, track->sample_count, track->timescale);
        for (unsigned i = 0; i < track->sample_count; i++) {
            unsigned size, timestamp, duration;
            MP4D_file_offset_t offset = MP4D_frame_offset(&mp4, t, i, &size, &timestamp, &duration);
            int ct = track->composition_offset && i < track->composition_offset_count
                         ? track->composition_offset[i] : 0;
            printf("%u %u %u %u %d %llu\n", t, i, timestamp, duration, ct,
                   (unsigned long long)offset);
            if (!size) return 3;
        }
    }
    MP4D_close(&mp4);
    fclose(f);
    return 0;
}
