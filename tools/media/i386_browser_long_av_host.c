/* Full-length i386 H.264/AAC timing test with a clocked 44.1 kHz PCM sink. */
#include <stdint.h>
#include <stdio.h>
#include "picoapp.h"
#include "browser_media.h"

extern const unsigned char test_long_mp4[], test_video_crc32[];
extern const unsigned int test_long_mp4_size, test_video_crc32_size;
extern unsigned host_alloc_live_bytes, host_alloc_live_blocks, host_alloc_peak_bytes;
extern unsigned host_alloc_corruptions;

#define CLOCK0 1000u
#ifdef LONG_AV_SLOW
#define STEP_MS 150u
#define TEST_NAME "LONG_AV_SLOW"
#define VIDEO_LATE_COVERED 0
#else
#define STEP_MS 33u
#define TEST_NAME "LONG_AV"
#define VIDEO_LATE_COVERED 1
#endif
#define DEVICE_FRAMES 8192u
#define EXPECTED_VIDEO 1136u
#define EXPECTED_AUDIO (3264u * 1024u)

static unsigned sim_now = CLOCK0;
static unsigned sink_rate, sink_channels, sink_last_now, sink_backlog;
static unsigned sink_accepted, sink_played, sink_underruns, sink_underrun_events;
static unsigned sink_flushes, sink_crc = 0xffffffffu;
static unsigned long long sink_fraction;

static u32 sim_ms(void) { return sim_now; }
static unsigned crc_update(unsigned crc, const unsigned char *p, unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xedb88320u & (unsigned)-(int)(crc & 1));
    }
    return crc;
}
static void sink_advance(void)
{
    if (!sink_rate || sim_now == sink_last_now) return;
    unsigned elapsed = sim_now - sink_last_now;
    sink_last_now = sim_now;
    sink_fraction += (unsigned long long)elapsed * sink_rate;
    unsigned demand = (unsigned)(sink_fraction / 1000);
    sink_fraction %= 1000;
    /* The test clock can extend a few milliseconds beyond the stream. After
     * the one real EOS flush, silence beyond the final PCM frame is normal. */
    if (sink_flushes && demand > sink_backlog) demand = sink_backlog;
    unsigned played = demand < sink_backlog ? demand : sink_backlog;
    sink_backlog -= played; sink_played += played;
    if (played != demand) {
        sink_underruns += demand - played;
        sink_underrun_events++;
    }
}
static int sink_open(int rate, int channels)
{
    if (rate != 44100 || channels != 2) return -1;
    sink_rate = (unsigned)rate; sink_channels = (unsigned)channels;
    sink_last_now = sim_now; sink_backlog = 0; sink_fraction = 0;
    sink_accepted = sink_played = sink_underruns = sink_underrun_events = 0;
    sink_flushes = 0; sink_crc = 0xffffffffu;
    return 0;
}
static int sink_write(const short *pcm, int frames)
{
    if (frames < 0 || (frames > 0 && !pcm) || !sink_channels) return -1;
    sink_advance();
    if (!frames && !pcm) { sink_flushes++; return 0; }
    unsigned room = DEVICE_FRAMES - sink_backlog;
    unsigned accepted = (unsigned)frames < room ? (unsigned)frames : room;
    if (accepted) {
        sink_crc = crc_update(sink_crc, (const unsigned char *)pcm,
                              accepted * sink_channels * 2);
        sink_backlog += accepted; sink_accepted += accepted;
    }
    return (int)accepted;
}
static void sink_pause(int paused) { (void)paused; }
static void sink_close(void) {}
static unsigned expected_crc(unsigned index)
{
    unsigned i = (index % 284u) * 4u;
    return (unsigned)test_video_crc32[i] | ((unsigned)test_video_crc32[i + 1] << 8) |
           ((unsigned)test_video_crc32[i + 2] << 16) | ((unsigned)test_video_crc32[i + 3] << 24);
}

int main(void)
{
    unsigned base_bytes = host_alloc_live_bytes, base_blocks = host_alloc_live_blocks;
    unsigned errors = 0, seen = 0, elapsed = 0, max_av_lag = 0, max_video_late = 0;
    char error[128];
    api->ms = sim_ms; api->audio_open = sink_open; api->audio_write = sink_write;
    api->audio_pause = sink_pause; api->audio_close = sink_close;
    browser_media_t *m = browser_media_open(test_long_mp4, test_long_mp4_size,
                                            CLOCK0, error, sizeof error);
    if (!m) { printf("LONG_AV open failed: %s\n", error); return 1; }
    if (!browser_media_audio(m) || browser_media_duration(m) != 75789) {
        printf("LONG_AV bad open audio=%d duration=%u\n",
               browser_media_audio(m), browser_media_duration(m));
        errors++;
    }
    for (elapsed = 0; elapsed <= 80000; elapsed += STEP_MS) {
        sim_now = CLOCK0 + elapsed;
        browser_media_poll(m, sim_now); /* also prime the clocked device at t=0 */
        sink_advance();
        while (seen < browser_media_presented(m)) {
            int w = 0, h = 0, bytes = 0;
            const unsigned char *yuv = browser_media_yuv(m, &w, &h, &bytes);
            if (!yuv || w != 320 || h != 240 || bytes != 115200) {
                printf("LONG_AV bad frame %u\n", seen); errors++;
            } else {
#ifndef LONG_AV_SLOW
                unsigned crc = crc_update(0xffffffffu, yuv, (unsigned)bytes) ^ 0xffffffffu;
                if (seen >= EXPECTED_VIDEO || crc != expected_crc(seen)) {
                    if (errors < 8) printf("LONG_AV video CRC mismatch %u got=%x\n", seen, crc);
                    errors++;
                }
#endif
            }
            seen++;
        }
        unsigned position = browser_media_position(m, sim_now);
        unsigned audio_ms = (unsigned)((unsigned long long)sink_played * 1000 / sink_rate);
        if (position > audio_ms && position - audio_ms > max_av_lag)
            max_av_lag = position - audio_ms;
#ifndef LONG_AV_SLOW
        if (seen) {
            unsigned video_ms = (seen - 1) * 1000 / 15;
            if (position > video_ms && position - video_ms > max_video_late)
                max_video_late = position - video_ms;
        }
#endif
        if (browser_media_finished(m, sim_now)) break;
    }
    unsigned duration = browser_media_duration(m);
    unsigned position = browser_media_position(m, sim_now);
    int finished = browser_media_finished(m, sim_now);
    if (!finished || elapsed > duration + 2 * STEP_MS ||
        sink_accepted != EXPECTED_AUDIO || sink_played != EXPECTED_AUDIO ||
        sink_backlog || sink_underruns || sink_flushes != 1 ||
        (sink_crc ^ 0xffffffffu) != 0x520725f7u || max_av_lag > 50) errors++;
#ifdef LONG_AV_SLOW
    if (!seen || seen >= EXPECTED_VIDEO) errors++;
#else
    if (seen != EXPECTED_VIDEO || max_video_late > 150) errors++;
#endif
    printf("%s video=%u/%u duration=%u position=%u elapsed=%u finished=%d audio=%u played=%u backlog=%u underruns=%u/%u flushes=%u max-audio-clock-lag=%u max-video-late=%u video-lateness-covered=%u pcm-crc=%x errors=%u status=%s\n",
           TEST_NAME, seen, EXPECTED_VIDEO, duration, position, elapsed, finished,
           sink_accepted, sink_played, sink_backlog, sink_underruns,
           sink_underrun_events, sink_flushes, max_av_lag, max_video_late,
           VIDEO_LATE_COVERED, sink_crc ^ 0xffffffffu, errors, errors ? "FAIL" : "PASS");
    browser_media_close(m);
    if (host_alloc_live_bytes != base_bytes || host_alloc_live_blocks != base_blocks ||
        host_alloc_corruptions) {
        printf("LONG_AV lifetime FAIL live=%u/%u expected=%u/%u corruptions=%u\n",
               host_alloc_live_bytes, host_alloc_live_blocks, base_bytes,
               base_blocks, host_alloc_corruptions);
        errors++;
    }
    printf("LONG_AV lifetime peak=%u live=%u/%u total-errors=%u status=%s\n",
           host_alloc_peak_bytes, host_alloc_live_bytes, host_alloc_live_blocks,
           errors, errors ? "FAIL" : "PASS");
    return errors != 0;
}
