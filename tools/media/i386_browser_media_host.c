/* End-to-end i386 MP4 demux/decode/queue/audio integration test.
 * Runs the identical vectors through memory and a forced-eviction range source. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "picoapp.h"
#include "browser_media.h"
#include "browser_range.h"
#include "browser_palette.h"

extern const unsigned char test_mp4[], test_video_crc32[];
extern const unsigned int test_mp4_size, test_video_crc32_size;
extern unsigned host_audio_frames, host_audio_rate, host_audio_channels, host_audio_crc;
extern unsigned host_audio_wrap_test, host_audio_wrap_ok, host_audio_wrap_rejects, host_audio_flushes;
extern unsigned host_audio_pause_calls;
extern int host_audio_pause_last, host_audio_buffer_ms;
extern void host_audio_reset(void);
extern unsigned host_alloc_live_bytes, host_alloc_live_blocks, host_alloc_peak_bytes;
extern unsigned host_alloc_corruptions, host_alloc_failures;
extern void host_alloc_fail_after(long allocations);
extern void host_alloc_dump(void);
extern int host_alloc_trace;

static unsigned range_calls, range_bytes, range_open_bytes, range_open_calls;
static int async_active, async_handle, async_next_handle = 1, async_busy;
static unsigned async_completions, async_fail_at = 0xffffffffu;
static u32 async_start, async_cap;
static int test_net_range(const char *url, u32 start, char *buf, u32 cap, u32 *got,
                          u32 *total, char *status, int status_max)
{
    (void)url;
    if (start >= test_mp4_size) return -41;
    u32 want = test_mp4_size - start;
    if (want > cap) want = cap;
    for (u32 i = 0; i < want; i++) buf[i] = (char)test_mp4[start + i];
    *got = want; *total = test_mp4_size;
    const char *text = "HTTP/1.1 206 Partial Content";
    int i = 0;
    while (text[i] && i < status_max - 1) { status[i] = text[i]; i++; }
    if (status_max > 0) status[i] = 0;
    range_calls++; range_bytes += want;
    return 0;
}

/* Synchronous host model of API v26.  Completion takes three polls and one
 * transaction fails; the production cache/media code makes every decision. */
static int test_range_begin(const char *url, u32 start, u32 cap)
{
    (void)url;
    if (async_active) return -12;
    async_active = 1; async_handle = async_next_handle++;
    async_start = start; async_cap = cap; async_busy = 2;
    return async_handle;
}
static int test_range_poll(int handle, char *buf, u32 cap, u32 *got,
                           u32 *total, char *status, int status_max)
{
    if (!async_active || handle != async_handle || cap != async_cap) return -1;
    if (async_busy) { async_busy--; return 1; }
    async_active = 0;
    unsigned completion = async_completions++;
    if (completion == async_fail_at) { *got = *total = 0; return -7; }
    return test_net_range("test.mp4", async_start, buf, cap, got, total, status, status_max);
}
static void test_range_cancel(int handle)
{
    if (async_active && handle == async_handle) async_active = 0;
}

static unsigned crc_update(unsigned crc, const unsigned char *p, unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xedb88320u & (unsigned)-(int)(crc & 1));
    }
    return crc;
}
static unsigned expected_crc(unsigned i)
{
    return (unsigned)test_video_crc32[i * 4] | ((unsigned)test_video_crc32[i * 4 + 1] << 8) |
           ((unsigned)test_video_crc32[i * 4 + 2] << 16) | ((unsigned)test_video_crc32[i * 4 + 3] << 24);
}

static unsigned run_test(int ranged)
{
    char error[128];
    unsigned errors = 0, yuv_crc = 0xffffffffu, seen = 0, open_sync_fetches = 0;
    unsigned async_retries = 0, async_pending = 0, async_fetches = 0, async_sync_after = 0;
    unsigned chroma_non_neutral = 0, chroma_samples = 0;
    unsigned output_chromatic = 0, output_samples = 0, output_unique = 0;
    uint64_t chroma_abs = 0, output_spread = 0;
    host_audio_reset(); host_audio_wrap_test = 1;
    media_range_t source;
    browser_media_t *m;
    range_calls = range_bytes = range_open_bytes = range_open_calls = 0;
    async_active = async_busy = async_completions = 0;
    async_fail_at = ranged == 2 ? 6 : 0xffffffffu;
    api->version = ranged == 2 ? 26 : 20;
    api->net_range_begin = ranged == 2 ? test_range_begin : 0;
    api->net_range_poll = ranged == 2 ? test_range_poll : 0;
    api->net_range_cancel = ranged == 2 ? test_range_cancel : 0;
    if (ranged) {
        api->net_range = test_net_range;
        if (browser_range_start(&source, "test.mp4", 16384, 0, 0) < 0 || browser_range_prime(&source) < 0) {
            printf("RANGE prime failed\n"); return 1;
        }
        m = browser_media_open_reader(browser_range_read, &source, source.size, 0, error, sizeof error);
        range_open_bytes = range_bytes; range_open_calls = range_calls;
    } else {
        m = browser_media_open(test_mp4, test_mp4_size, 0, error, sizeof error);
    }
    if (!m) {
        printf("MEDIA open failed (range=%d): %s\n", ranged, error);
        if (ranged) browser_range_reset(&source);
        return 1;
    }
    if (ranged == 2) {
        open_sync_fetches = source.sync_fetches;
        if (browser_range_stream(&source) != 0) {
            printf("I386_ASYNC_RANGE streaming mode was not enabled\n");
            errors++;
        }
    }
    static int memory_profile_done;
    int memory_profile = !ranged && !memory_profile_done;
    if (memory_profile) {
        printf("I386_MEMORY after-open live=%u/%u peak=%u\n",
               host_alloc_live_bytes, host_alloc_live_blocks, host_alloc_peak_bytes);
        host_alloc_dump();
    }
    for (unsigned now = 0; now <= 20000; now++) {
        if (now) browser_media_poll(m, now);
        if (ranged == 2) (void)browser_range_poll(&source);
        while (seen < browser_media_presented(m)) {
            int w = 0, h = 0, bytes = 0;
            const unsigned char *yuv = browser_media_yuv(m, &w, &h, &bytes);
            if (!yuv || w != 320 || h != 240 || bytes != 115200) {
                printf("MEDIA bad presented frame %u (%p %dx%d %d)\n", seen, yuv, w, h, bytes);
                errors++; seen++; continue;
            }
            unsigned crc = crc_update(0xffffffffu, yuv, (unsigned)bytes) ^ 0xffffffffu;
            if (seen >= test_video_crc32_size / 4 || crc != expected_crc(seen)) {
                if (errors < 8) printf("MEDIA video CRC mismatch frame %u got %x\n", seen, crc);
                errors++;
            }
            for (int ci = w * h; ci < bytes; ci++) {
                int delta = (int)yuv[ci] - 128;
                if (delta < 0) delta = -delta;
                chroma_abs += (unsigned)delta;
                if (delta > 4) chroma_non_neutral++;
                chroma_samples++;
            }
            if (seen == 30) {
                static unsigned char rendered[320 * 240], palette[768], used_index[256];
                for (int ui = 0; ui < 256; ui++) used_index[ui] = 0;
                browser_display_palette(palette);
                browser_media_render(m, rendered, 320, 0, 0, 320, 240);
                for (int pi = 0; pi < 320 * 240; pi++) {
                    unsigned char index = rendered[pi];
                    const unsigned char *rgb = palette + index * 3;
                    int lo = rgb[0], hi = rgb[0];
                    for (int c = 1; c < 3; c++) {
                        if (rgb[c] < lo) lo = rgb[c];
                        if (rgb[c] > hi) hi = rgb[c];
                    }
                    output_spread += (unsigned)(hi - lo);
                    if (hi - lo > 16) output_chromatic++;
                    output_samples++;
                    if (!used_index[index]) { used_index[index] = 1; output_unique++; }
                }
            }
            yuv_crc = crc_update(yuv_crc, yuv, (unsigned)bytes);
            seen++;
        }
    }
    unsigned audio_crc = host_audio_crc ^ 0xffffffffu;
    yuv_crc ^= 0xffffffffu;
    int finished = browser_media_finished(m, 20000);
    unsigned duration = browser_media_duration(m);
    int audio = browser_media_audio(m);
    if (ranged == 2) {
        async_retries = source.retries; async_pending = source.pending_reads;
        async_fetches = source.async_fetches;
        async_sync_after = source.sync_fetches - open_sync_fetches;
        if (source.failed || source.retries != 1 || !source.pending_reads ||
            source.async_fetches < 7 || source.sync_fetches != open_sync_fetches) {
            printf("I386_ASYNC_RANGE recovery/accounting failed failed=%d retries=%u pending=%u async=%u sync=%u/%u\n",
                   source.failed, source.retries, source.pending_reads, source.async_fetches,
                   source.sync_fetches, open_sync_fetches);
            errors++;
        }
    }
    if (memory_profile) {
        printf("I386_MEMORY before-close live=%u/%u peak=%u\n",
               host_alloc_live_bytes, host_alloc_live_blocks, host_alloc_peak_bytes);
        host_alloc_dump();
        memory_profile_done = 1;
    }
    browser_media_close(m);
    if (ranged) browser_range_reset(&source);
    if (seen != 284 || test_video_crc32_size != 284 * 4 || yuv_crc != 0xe653e851u) errors++;
    if (chroma_samples != 284u * 320u * 240u / 2u ||
        chroma_abs < (uint64_t)chroma_samples * 2u ||
        chroma_non_neutral < chroma_samples / 20u) {
        printf("MEDIA decoded chroma is absent or implausibly weak\n");
        errors++;
    }
    if (output_samples != 320u * 240u || output_unique < 64 ||
        output_chromatic * 100u < output_samples * 17u ||
        output_spread / (output_samples ? output_samples : 1) < 14u) {
        printf("MEDIA real rendered frame lost too much chroma or colour variety\n");
        errors++;
    }
    if (!finished || duration != 18947 || !audio || host_audio_rate != 44100 ||
        host_audio_channels != 2 || host_audio_frames != 835584 || audio_crc != 0x796e3c27u ||
        !host_audio_wrap_ok || host_audio_wrap_rejects || host_audio_flushes != 1) errors++;
    if (ranged && (range_open_bytes >= test_mp4_size || range_open_calls < 1 || range_calls <= MEDIA_RANGE_SLOTS)) {
        printf("RANGE did not demonstrate progressive startup/eviction: open=%u/%u calls=%u\n",
               range_open_bytes, test_mp4_size, range_calls);
        errors++;
    }
    printf("%s video=%u/284 yuv-crc=%x audio-frames=%u audio-crc=%x wrap-ok=%u wrap-rejects=%u flushes=%u duration=%u finished=%d errors=%u status=%s\n",
           ranged == 2 ? "I386_ASYNC_RANGE" : ranged ? "I386_RANGE" : "I386_MEDIA", seen, yuv_crc, host_audio_frames, audio_crc,
           host_audio_wrap_ok, host_audio_wrap_rejects, host_audio_flushes, duration, finished,
           errors, errors ? "FAIL" : "PASS");
    printf("I386_CHROMA samples=%u non-neutral=%u mean-abs=%llu status=%s\n",
           chroma_samples, chroma_non_neutral,
           (unsigned long long)(chroma_abs / (chroma_samples ? chroma_samples : 1)),
           errors ? "FAIL" : "PASS");
    printf("I386_OUTPUT_COLOR frame=30 pixels=%u chromatic=%u unique=%u mean-spread=%llu\n",
           output_samples, output_chromatic, output_unique,
           (unsigned long long)(output_spread / (output_samples ? output_samples : 1)));
    if (ranged)
        printf("I386_RANGE_PROGRESS open-bytes=%u/%u open-calls=%u total-calls=%u total-fetched=%u chunk=16384 slots=%d\n",
               range_open_bytes, test_mp4_size, range_open_calls, range_calls, range_bytes, MEDIA_RANGE_SLOTS);
    if (ranged == 2)
        printf("I386_ASYNC_RECOVERY retries=%u pending-reads=%u async-fetches=%u sync-after-open=%u delayed-polls-per-fetch=3 injected-errors=1\n",
               async_retries, async_pending, async_fetches, async_sync_after);
    return errors;
}

static unsigned check_lifetime(unsigned base_bytes, unsigned base_blocks, const char *where)
{
    if (host_alloc_live_bytes == base_bytes && host_alloc_live_blocks == base_blocks &&
        !host_alloc_corruptions) return 0;
    printf("I386_LIFETIME FAIL %s live=%u/%u expected=%u/%u corruptions=%u\n", where,
           host_alloc_live_bytes, host_alloc_live_blocks, base_bytes, base_blocks,
           host_alloc_corruptions);
    host_alloc_dump();
    return 1;
}

static unsigned oom_open_test(unsigned base_bytes, unsigned base_blocks)
{
    unsigned errors = 0, cases = 0, rejected = 0, opened = 0;
    for (long at = 0; at < 512; at++) {
        char error[96]; error[0] = 0;
        unsigned failures_before = host_alloc_failures;
        host_alloc_trace = at == 5;
        if (host_alloc_trace) printf("I386_OOM TRACE allocation index %ld\n", at);
        host_alloc_fail_after(at);
        browser_media_t *m = browser_media_open(test_mp4, test_mp4_size, 0, error, sizeof error);
        host_alloc_fail_after(-1);
        int injected = host_alloc_failures != failures_before;
        if (m) { opened++; browser_media_close(m); }
        else if (injected) rejected++;
        host_alloc_trace = 0;
        cases++;
        if (host_alloc_live_bytes != base_bytes || host_alloc_live_blocks != base_blocks)
            printf("I386_OOM leak after allocation index %ld\n", at);
        errors += check_lifetime(base_bytes, base_blocks, "after OOM open/close");
        if (errors) break;
        if (!injected) {
            if (!m) {
                printf("I386_OOM open failed without an injected allocation failure: %s\n", error);
                errors++;
            }
            break; /* allocation index is now beyond the complete open path */
        }
    }
    if (!rejected || !opened || cases < 2) {
        printf("I386_OOM insufficient coverage cases=%u rejected=%u opened=%u\n", cases, rejected, opened);
        errors++;
    }
    printf("I386_OOM cases=%u rejected=%u opened=%u live=%u/%u corruptions=%u status=%s\n",
           cases, rejected, opened, host_alloc_live_bytes, host_alloc_live_blocks,
           host_alloc_corruptions, errors ? "FAIL" : "PASS");
    return errors;
}

typedef struct { int pending; unsigned reads, blocked; } gated_reader_t;

static int gated_read(long long offset, void *buffer, size_t size, void *token)
{
    gated_reader_t *g = token;
    if (offset < 0 || (unsigned long long)offset > test_mp4_size ||
        size > test_mp4_size - (unsigned)offset) return 1;
    g->reads++;
    if (g->pending) { g->blocked++; return 2; }
    memcpy(buffer, test_mp4 + (unsigned)offset, size);
    return 0;
}

static unsigned audio_headroom_test(unsigned base_bytes, unsigned base_blocks)
{
    unsigned errors = 0;
    char error[128];
    gated_reader_t gated = {0, 0, 0};
    host_audio_reset();
    api->version = 27;
    browser_media_t *m = browser_media_open_reader(gated_read, &gated, test_mp4_size,
                                                   1000, error, sizeof error);
    if (!m) {
        printf("I386_AUDIO_HEADROOM open failed: %s\n", error);
        host_audio_reset(); api->version = 20;
        return 1;
    }
    /* Fill the video output queue while the presentation clock is fixed.
     * Subsequent reader stalls therefore come from AAC decode-ahead only. */
    for (int i = 0; i < 32; i++) browser_media_poll(m, 1000);
    unsigned blocked_before = gated.blocked;
    gated.pending = 1;
    host_audio_buffer_ms = 900;
    browser_media_poll(m, 1100);
    if (gated.blocked == blocked_before ||
        strcmp(browser_media_status(m), "Playing") || host_audio_pause_calls ||
        !browser_media_position(m, 1100)) {
        printf("I386_AUDIO_HEADROOM high-buffer prefetch caused false buffering: blocked=%u status=%s pauses=%u position=%u\n",
               gated.blocked, browser_media_status(m), host_audio_pause_calls,
               browser_media_position(m, 1100));
        errors++;
    }

    /* With no DMA or software headroom the identical reader stall is real
     * starvation: freeze the clock, pause PCM, then recover without reload. */
    host_audio_buffer_ms = 0;
    browser_media_poll(m, 1200);
    unsigned frozen = browser_media_position(m, 1200);
    browser_media_poll(m, 1300);
    if (strcmp(browser_media_status(m), "Buffering video; controls remain available") ||
        host_audio_pause_last != 1 || browser_media_position(m, 1300) != frozen) {
        printf("I386_AUDIO_HEADROOM low-buffer starvation not handled: status=%s pause=%d positions=%u/%u\n",
               browser_media_status(m), host_audio_pause_last, frozen,
               browser_media_position(m, 1300));
        errors++;
    }
    gated.pending = 0;
    browser_media_poll(m, 1400);
    browser_media_poll(m, 1500);
    if (strcmp(browser_media_status(m), "Playing") || host_audio_pause_last != 0 ||
        browser_media_position(m, 1500) <= frozen) {
        printf("I386_AUDIO_HEADROOM recovery failed: status=%s pause=%d position=%u frozen=%u\n",
               browser_media_status(m), host_audio_pause_last,
               browser_media_position(m, 1500), frozen);
        errors++;
    }
    printf("I386_AUDIO_HEADROOM reads=%u blocked=%u high-buffer=continuous low-buffer=paused/recovered errors=%u status=%s\n",
           gated.reads, gated.blocked, errors, errors ? "FAIL" : "PASS");
    browser_media_close(m);
    errors += check_lifetime(base_bytes, base_blocks, "audio-headroom playback close");
    host_audio_reset(); api->version = 20;
    return errors;
}

int main(void)
{
    unsigned base_bytes = host_alloc_live_bytes, base_blocks = host_alloc_live_blocks;
    unsigned errors = run_test(0);
    errors += check_lifetime(base_bytes, base_blocks, "memory playback close");
    errors += run_test(1);
    errors += check_lifetime(base_bytes, base_blocks, "range playback close");
    errors += run_test(2);
    errors += check_lifetime(base_bytes, base_blocks, "asynchronous range playback close");
    for (unsigned cycle = 0; cycle < 2 && !errors; cycle++) {
        errors += run_test((int)(cycle & 1));
        errors += check_lifetime(base_bytes, base_blocks, "repeated playback close");
    }
    if (!errors) errors += audio_headroom_test(base_bytes, base_blocks);
    if (!errors) errors += oom_open_test(base_bytes, base_blocks);
    printf("I386_LIFETIME peak=%u live=%u/%u corruptions=%u total-errors=%u status=%s\n",
           host_alloc_peak_bytes, host_alloc_live_bytes, host_alloc_live_blocks,
           host_alloc_corruptions, errors, errors ? "FAIL" : "PASS");
    return errors != 0;
}
