/* Native host allocation/lifetime test for compact MP4 decoding-time runs. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

static size_t live_bytes, peak_bytes, requested_bytes, allocation_calls;

static void *test_malloc(size_t size)
{
    size_t *p = malloc(size + sizeof(*p));
    if (!p) return NULL;
    *p = size;
    live_bytes += size;
    requested_bytes += size;
    allocation_calls++;
    if (live_bytes > peak_bytes) peak_bytes = live_bytes;
    return p + 1;
}

static void *test_realloc(void *old, size_t size)
{
    if (!old) return test_malloc(size);
    size_t *p = (size_t *)old - 1;
    size_t old_size = *p;
    size_t *replacement = realloc(p, size + sizeof(*p));
    if (!replacement) return NULL;
    live_bytes = live_bytes - old_size + size;
    requested_bytes += size;
    allocation_calls++;
    *replacement = size;
    if (live_bytes > peak_bytes) peak_bytes = live_bytes;
    return replacement + 1;
}

static void test_free(void *old)
{
    if (!old) return;
    size_t *p = (size_t *)old - 1;
    live_bytes -= *p;
    free(p);
}

#define malloc test_malloc
#define realloc test_realloc
#define free test_free
#define MINIMP4_IMPLEMENTATION
#include "minimp4.h"
#undef malloc
#undef realloc
#undef free

static int read_at(int64_t offset, void *buffer, size_t size, void *token)
{
    FILE *f = token;
    return fseek(f, (long)offset, SEEK_SET) || fread(buffer, 1, size, f) != size;
}

static int check_run_lookups(void)
{
    MP4D_time_to_sample_t runs[3] = {
        {0, 100, 2, 7},
        {2, 114, 3, 11},
        {5, 0xfffffff0u, 2, 32}
    };
    MP4D_track_t track;
    MP4D_demux_t mp4;
    memset(&track, 0, sizeof(track));
    memset(&mp4, 0, sizeof(mp4));
    mp4.track = &track;
    mp4.track_count = 1;
    track.time_to_sample = runs;
    track.time_to_sample_count = 3;
    track.timestamp_count = 7;

    static const unsigned probes[8] = {6, 0, 4, 1, 5, 3, 2, 7};
    static const unsigned expected_ts[8] = {
        0x10u, 100, 136, 107, 0xfffffff0u, 125, 114, 0
    };
    static const unsigned expected_duration[8] = {32, 7, 11, 7, 32, 11, 11, 0};
    for (unsigned i = 0; i < 8; i++) {
        unsigned timestamp = 99, duration = 99;
        MP4D_sample_time(&mp4, 0, probes[i], &timestamp, &duration);
        if (timestamp != expected_ts[i] || duration != expected_duration[i]) {
            fprintf(stderr, "run lookup %u failed: ts=%u duration=%u\n",
                    probes[i], timestamp, duration);
            return 1;
        }
    }
    unsigned only_duration = 0, invalid_ts = 99, invalid_duration = 99;
    MP4D_sample_time(&mp4, 0, 6, NULL, &only_duration);
    if (only_duration != 32) return 1;
    MP4D_sample_time(&mp4, 9, 0, &invalid_ts, &invalid_duration);
    if (invalid_ts || invalid_duration) return 1;
    puts("run lookups: sequential/random/wrap/NULL/out-of-range PASS");
    return 0;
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
    printf("open live=%zu peak=%zu requested=%zu allocations=%zu tracks=%u\n",
           live_bytes, peak_bytes, requested_bytes, allocation_calls, mp4.track_count);

    const unsigned counts[2] = {108000, 155039};
    const unsigned durations[2] = {512, 1024};
    for (unsigned t = 0; t < 2; t++) {
        MP4D_track_t *track = &mp4.track[t];
        if (track->sample_count != counts[t] || track->time_to_sample_count != 1 ||
            track->timestamp_count != counts[t]) return 3;
        printf("track=%u stts-runs=%u samples=%u\n",
               t, track->time_to_sample_count, track->timestamp_count);
        const unsigned probes[5] = {0, 1, counts[t] / 2, counts[t] - 2, counts[t] - 1};
        for (unsigned k = 0; k < 5; k++) {
            unsigned i = probes[k], timestamp = 0, duration = 0, size = 0;
            MP4D_sample_time(&mp4, t, i, &timestamp, &duration);
            MP4D_file_offset_t offset = MP4D_frame_offset(&mp4, t, i, &size, NULL, NULL);
            if (timestamp != i * durations[t] || duration != durations[t] || size != 1 || !offset)
                return 4;
            printf("probe track=%u sample=%u ts=%u dur=%u size=%u offset=%llu\n",
                   t, i, timestamp, duration, size, (unsigned long long)offset);
        }
    }
    MP4D_close(&mp4);
    fclose(f);
    printf("close live=%zu peak=%zu\n", live_bytes, peak_bytes);
    if (live_bytes) return 5;
    return check_run_lookups();
}
