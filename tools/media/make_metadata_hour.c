/* Generate a one-hour, two-track MP4 metadata stress vector.
 * Samples are deliberately tiny private payloads: this tests demux indexing,
 * not H.264/AAC decoding or playback performance. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define MINIMP4_IMPLEMENTATION
#include "minimp4.h"

static int write_at(int64_t offset, const void *buffer, size_t size, void *token)
{
    FILE *f = token;
    return fseek(f, (long)offset, SEEK_SET) || fwrite(buffer, 1, size, f) != size;
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    FILE *f = fopen(argv[1], "wb");
    if (!f) return 2;
    MP4E_mux_t *mux = MP4E_open(0, 0, f, write_at);
    if (!mux) return 1;

    MP4E_track_t track;
    memset(&track, 0, sizeof(track));
    strcpy((char *)track.language, "und");
    track.object_type_indication = 0x20;
    track.track_media_kind = e_private;
    track.time_scale = 15360;
    track.default_duration = 512;
    if (MP4E_add_track(mux, &track) != 0) return 1;
    track.time_scale = 44100;
    track.default_duration = 1024;
    if (MP4E_add_track(mux, &track) != 1) return 1;

    unsigned char payload = 0x55;
    /* 108000 / 30 = 3600 seconds. 155039 AAC-sized runs cover 3599.998 s. */
    for (unsigned i = 0; i < 108000; i++)
        if (MP4E_put_sample(mux, 0, &payload, 1, 512, MP4E_SAMPLE_DEFAULT)) return 1;
    for (unsigned i = 0; i < 155039; i++)
        if (MP4E_put_sample(mux, 1, &payload, 1, 1024, MP4E_SAMPLE_DEFAULT)) return 1;
    if (MP4E_close(mux)) return 1;
    return fclose(f) != 0;
}
