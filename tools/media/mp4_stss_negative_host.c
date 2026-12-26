/* Functional and ASan/LSan coverage for real malformed/duplicate stss atoms. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#define MINIMP4_IMPLEMENTATION
#include "minimp4.h"

typedef struct { const unsigned char *data; size_t size; } memory_file;
static int read_at(int64_t offset, void *buffer, size_t size, void *token)
{
    memory_file *f = (memory_file *)token;
    if (offset < 0 || (uint64_t)offset > f->size ||
        size > f->size - (size_t)offset) return 1;
    memcpy(buffer, f->data + (size_t)offset, size);
    return 0;
}
static unsigned char *load(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    unsigned char *data;
    long n;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) || (n = ftell(f)) <= 0 || fseek(f, 0, SEEK_SET)) {
        fclose(f); return NULL;
    }
    data = (unsigned char *)malloc((size_t)n);
    if (!data || fread(data, 1, (size_t)n, f) != (size_t)n) {
        free(data); fclose(f); return NULL;
    }
    fclose(f); *size = (size_t)n; return data;
}
static void require(int condition, const char *message)
{
    if (!condition) { fprintf(stderr, "FAIL: %s\n", message); exit(1); }
}
static void expect_sync(MP4D_demux_t *mp4, unsigned from, int expected,
                        const char *what)
{
    int got = MP4D_next_sync_sample(mp4, 0, from);
    if (got != expected) {
        fprintf(stderr, "FAIL: %s from=%u got=%d expected=%d\n",
                what, from, got, expected);
        exit(1);
    }
}
static void open_file(const char *path, MP4D_demux_t *mp4, memory_file *f,
                      unsigned char **data)
{
    *data = load(path, &f->size);
    if (!*data) { fprintf(stderr, "cannot load %s\n", path); exit(2); }
    f->data = *data;
    if (!MP4D_open(mp4, read_at, f, (int64_t)f->size)) {
        fprintf(stderr, "unexpected open failure: %s\n", path); exit(1);
    }
    require(mp4->track_count == 2 && mp4->track[0].sample_count == 284 &&
            mp4->track[1].sample_count == 816,
            "real fixture video/audio track and sample counts");
}
static void negative(const char *path)
{
    MP4D_demux_t mp4;
    memory_file f;
    unsigned char *data = load(path, &f.size);
    if (!data) { fprintf(stderr, "cannot load %s\n", path); exit(2); }
    f.data = data;
    int ok = MP4D_open(&mp4, read_at, &f, (int64_t)f.size);
    if (ok) {
        fprintf(stderr, "FAIL: malformed stss accepted: %s\n", path);
        MP4D_close(&mp4); free(data); exit(1);
    }
    require(mp4.track_count == 0 && mp4.track == NULL,
            "failed open released track state");
    MP4D_close(&mp4); /* explicit idempotent-cleanup check */
    free(data);
    printf("PASS rejected %s\n", path);
}

int main(int argc, char **argv)
{
    MP4D_demux_t mp4;
    memory_file f;
    unsigned char *data;
    const char *dir;
    char path[1024];
    static const char *const negatives[] = {
        "zero.mp4", "duplicate-entry.mp4", "descending.mp4", "truncated.mp4",
        "duplicate-invalid.mp4", "duplicate-truncated.mp4"
    };
    if (argc != 3) {
        fprintf(stderr, "usage: mp4_stss_negative_host original.mp4 generated-dir\n");
        return 2;
    }
    dir = argv[2];
    open_file(argv[1], &mp4, &f, &data);
    require(mp4.track[0].sync_sample_count == 3, "baseline stss count");
    require(mp4.track[0].sync_sample[0] == 1 &&
            mp4.track[0].sync_sample[1] == 82 &&
            mp4.track[0].sync_sample[2] == 169, "baseline stss entries");
    expect_sync(&mp4, 0, 0, "baseline first sync");
    expect_sync(&mp4, 1, 81, "baseline second sync");
    expect_sync(&mp4, 81, 81, "baseline exact second sync");
    expect_sync(&mp4, 82, 168, "baseline third sync");
    expect_sync(&mp4, 168, 168, "baseline exact third sync");
    expect_sync(&mp4, 169, -1, "baseline exhausted syncs");
    expect_sync(&mp4, 284, -1, "baseline beyond sample count");
    require(MP4D_next_sync_sample(NULL, 0, 0) == -1 &&
            MP4D_next_sync_sample(&mp4, mp4.track_count, 0) == -1,
            "invalid lookup arguments");
    MP4D_close(&mp4); free(data);
    printf("PASS baseline sync lookup and bounds\n");

    snprintf(path, sizeof path, "%s/duplicate-valid.mp4", dir);
    open_file(path, &mp4, &f, &data);
    require(mp4.track[0].sync_sample_count == 3 &&
            mp4.track[0].sync_sample[0] == 1 &&
            mp4.track[0].sync_sample[1] == 83 &&
            mp4.track[0].sync_sample[2] == 170,
            "valid duplicate replaces table without stale entries");
    expect_sync(&mp4, 1, 82, "replacement second sync");
    expect_sync(&mp4, 82, 82, "replacement exact second sync");
    expect_sync(&mp4, 83, 169, "replacement third sync");
    expect_sync(&mp4, 170, -1, "replacement exhausted syncs");
    MP4D_close(&mp4); free(data);
    printf("PASS valid duplicate table replacement and cleanup\n");

    for (unsigned i = 0; i < sizeof negatives / sizeof negatives[0]; i++) {
        snprintf(path, sizeof path, "%s/%s", dir, negatives[i]);
        negative(path);
    }
    puts("PASS all stss malformed/duplicate cases");
    return 0;
}
