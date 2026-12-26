/* Freestanding i386 MP4 -> ASC/ADTS -> libxaac actual-object test. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define MINIMP4_IMPLEMENTATION
#include "minimp4.h"
#include "media_aac.h"

extern const unsigned char test_mp4[], test_crc32[];
extern const unsigned int test_mp4_size, test_crc32_size;
typedef struct { const unsigned char *data; size_t size; } Reader;
static int read_mem(int64_t offset, void *buffer, size_t size, void *token)
{
    Reader *r = token;
    if (offset < 0 || (uint64_t)offset > r->size || size > r->size - (size_t)offset) return 1;
    memcpy(buffer, r->data + (size_t)offset, size);
    return 0;
}
static unsigned crc32_bytes(const unsigned char *p, unsigned n)
{
    unsigned crc = 0xffffffffu;
    for (unsigned i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xedb88320u & (unsigned)-(int)(crc & 1));
    }
    return ~crc;
}
int main(void)
{
    Reader reader = {test_mp4, test_mp4_size};
    MP4D_demux_t mp4;
    if (!MP4D_open(&mp4, read_mem, &reader, test_mp4_size)) return 2;
    unsigned track;
    for (track = 0; track < mp4.track_count; track++) {
        unsigned type = mp4.track[track].object_type_indication;
        if (type == 0x40 || (type >= 0x66 && type <= 0x68)) break;
    }
    if (track == mp4.track_count) return 2;
    MP4D_track_t *tr = &mp4.track[track];
    unsigned freq, channels;
    if (tr->sample_count < 2 || media_aac_asc(tr->dsi, tr->dsi_bytes, &freq, &channels)) return 2;
    unsigned init_bytes[2] = {0, 0};
    MP4D_file_offset_t init_offset[2];
    for (unsigned i = 0; i < 2; i++) {
        unsigned timestamp, duration;
        init_offset[i] = MP4D_frame_offset(&mp4, track, i, &init_bytes[i], &timestamp, &duration);
        if (!init_bytes[i] || init_offset[i] > reader.size || init_bytes[i] > reader.size - init_offset[i]) return 2;
    }
    unsigned init_size = init_bytes[0] + init_bytes[1] + 14;
    unsigned char *init = malloc(init_size);
    if (!init) return 2;
    unsigned at = 0;
    for (unsigned i = 0; i < 2; i++) {
        media_aac_adts(init + at, init_bytes[i], freq, channels); at += 7;
        memcpy(init + at, test_mp4 + init_offset[i], init_bytes[i]); at += init_bytes[i];
    }
    media_aac_t aac;
    if (media_aac_init(&aac, init, init_size, 0)) { printf("MP4 AAC init error %d\n", aac.last_error); return 1; }
    free(init);
    unsigned expected_frames = test_crc32_size / 4, capacity = expected_frames * 4096;
    unsigned char *pcm = malloc(capacity);
    unsigned used = 0, done = 0;
    int failed = !pcm || expected_frames != tr->sample_count;
    for (unsigned i = 0; i < tr->sample_count && !failed; i++) {
        unsigned bytes, timestamp, duration;
        MP4D_file_offset_t offset = MP4D_frame_offset(&mp4, track, i, &bytes, &timestamp, &duration);
        if (!bytes || offset > reader.size || bytes > reader.size - offset) { failed = 1; break; }
        unsigned char *frame = malloc(bytes + 7);
        if (!frame) { failed = 1; break; }
        media_aac_adts(frame, bytes, freq, channels);
        memcpy(frame + 7, test_mp4 + offset, bytes);
        const short *out; unsigned produced;
        failed = media_aac_decode(&aac, frame, bytes + 7, &out, &produced);
        free(frame);
        if (!failed && produced > capacity - used) failed = 1;
        if (!failed && produced) { memcpy(pcm + used, out, produced); used += produced; }
        done++;
    }
    if (!failed) {
        const short *out; unsigned produced;
        failed = media_aac_flush(&aac, &out, &produced);
        if (!failed && produced > capacity - used) produced = capacity - used;
        if (!failed && produced) { memcpy(pcm + used, out, produced); used += produced; }
        if (used != capacity) failed = 1;
    }
    unsigned errors = 0;
    for (unsigned i = 0; i < expected_frames && !failed; i++) {
        unsigned expected = (unsigned)test_crc32[i * 4] | ((unsigned)test_crc32[i * 4 + 1] << 8) |
                            ((unsigned)test_crc32[i * 4 + 2] << 16) | ((unsigned)test_crc32[i * 4 + 3] << 24);
        if (crc32_bytes(pcm + i * 4096, 4096) != expected) {
            if (errors < 8) printf("MP4 AAC CRC mismatch frame %u\n", i);
            errors++;
        }
    }
    unsigned rate = aac.rate, out_channels = aac.channels;
    media_aac_close(&aac); MP4D_close(&mp4); free(pcm);
    printf("I386_MP4_AUDIO frames=%u rate=%u channels=%u bytes=%u crc-errors=%u status=%s\n",
           done, rate, out_channels, used, errors, !failed && !errors ? "PASS" : "FAIL");
    return failed || errors;
}
