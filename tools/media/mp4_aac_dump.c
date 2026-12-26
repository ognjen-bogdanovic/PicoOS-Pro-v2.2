/* Decode the raw AAC track of an MP4 through the shared media_aac adapter. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define MINIMP4_IMPLEMENTATION
#include "minimp4.h"
#include "media_aac.h"

typedef struct { const unsigned char *data; size_t size; } Reader;
static int read_mem(int64_t offset, void *buffer, size_t size, void *token)
{
    Reader *r = token;
    if (offset < 0 || (uint64_t)offset > r->size || size > r->size - (size_t)offset) return 1;
    memcpy(buffer, r->data + (size_t)offset, size);
    return 0;
}
int main(int argc, char **argv)
{
    if (argc != 3) return 2;
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 2;
    fseek(f, 0, SEEK_END); long length = ftell(f); rewind(f);
    unsigned char *data = malloc((size_t)length);
    if (length <= 0 || !data || fread(data, 1, (size_t)length, f) != (size_t)length) return 2;
    fclose(f);
    Reader reader = {data, (size_t)length};
    MP4D_demux_t mp4;
    if (!MP4D_open(&mp4, read_mem, &reader, length)) return 2;
    unsigned track;
    for (track = 0; track < mp4.track_count; track++) {
        unsigned type = mp4.track[track].object_type_indication;
        if (type == 0x40 || (type >= 0x66 && type <= 0x68)) break;
    }
    if (track == mp4.track_count) return 2;
    MP4D_track_t *tr = &mp4.track[track];
    fprintf(stderr, "MP4 AAC: samples=%u ASC=%u bytes timescale=%u\n",
            tr->sample_count, tr->dsi_bytes, tr->timescale);
    for (unsigned i = 0; i < tr->dsi_bytes; i++) fprintf(stderr, "%02x%s", tr->dsi[i], i + 1 == tr->dsi_bytes ? "\n" : " ");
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
        memcpy(init + at, data + init_offset[i], init_bytes[i]); at += init_bytes[i];
    }
    media_aac_t aac;
    if (media_aac_init(&aac, init, init_size, 0)) {
        fprintf(stderr, "MP4 AAC ADTS init failed: %d\n", aac.last_error); return 1;
    }
    free(init);
    FILE *out = fopen(argv[2], "wb");
    if (!out) return 2;
    unsigned total = 0, done = 0;
    int failed = 0;
    for (unsigned i = 0; i < tr->sample_count && !failed; i++) {
        unsigned bytes, timestamp, duration;
        MP4D_file_offset_t offset = MP4D_frame_offset(&mp4, track, i, &bytes, &timestamp, &duration);
        if (!bytes || offset > reader.size || bytes > reader.size - offset) { failed = 1; break; }
        unsigned char *frame = malloc(bytes + 7);
        if (!frame) { failed = 1; break; }
        media_aac_adts(frame, bytes, freq, channels);
        memcpy(frame + 7, data + offset, bytes);
        const short *pcm; unsigned produced;
        failed = media_aac_decode(&aac, frame, bytes + 7, &pcm, &produced);
        free(frame);
        if (!failed && produced && fwrite(pcm, 1, produced, out) != produced) failed = 1;
        total += produced; done++;
    }
    if (!failed) {
        const short *pcm; unsigned produced;
        failed = media_aac_flush(&aac, &pcm, &produced);
        unsigned target = tr->sample_count * 1024 * aac.channels * 2;
        if (produced > target - total) produced = target - total;
        if (!failed && produced && fwrite(pcm, 1, produced, out) != produced) failed = 1;
        total += produced;
        if (total != target) failed = 1;
    }
    unsigned rate = aac.rate, out_channels = aac.channels;
    fclose(out); media_aac_close(&aac); MP4D_close(&mp4); free(data);
    printf("MP4_AAC frames=%u rate=%u channels=%u bytes=%u status=%s\n",
           done, rate, out_channels, total, failed ? "FAIL" : "PASS");
    return failed;
}
