/* Native host timing fixture: real browser_media + minimp4 + edge264.
 * The MP4 is intentionally video-only; this test does not claim A/V sync. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "picoapp.h"

static u32 host_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (u32)(ts.tv_sec * 1000u + (unsigned)ts.tv_nsec / 1000000u);
}
static picoapi_t host_api = { .ms = host_ms, .malloc = malloc, .free = free };
picoapi_t *api = &host_api;

#include "../../apps/browser_media.c"

/* The repeated fixture has no audio track. Keep all other production code. */
int media_aac_asc(const unsigned char *asc, unsigned bytes, unsigned *f, unsigned *c)
{ (void)asc; (void)bytes; (void)f; (void)c; return -1; }
void media_aac_adts(unsigned char h[7], unsigned n, unsigned f, unsigned c)
{ (void)h; (void)n; (void)f; (void)c; }
int media_aac_init(media_aac_t *a, const unsigned char *c, unsigned n, int raw)
{ (void)a; (void)c; (void)n; (void)raw; return -1; }
int media_aac_decode(media_aac_t *a, const unsigned char *f, unsigned n,
                     const short **out, unsigned *out_n)
{ (void)a; (void)f; (void)n; (void)out; (void)out_n; return -1; }
int media_aac_flush(media_aac_t *a, const short **out, unsigned *out_n)
{ (void)a; (void)out; (void)out_n; return -1; }
void media_aac_close(media_aac_t *a) { (void)a; }

static unsigned char *load(const char *path, unsigned *size)
{
    FILE *f = fopen(path, "rb");
    unsigned char *p;
    long n;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); n = ftell(f); rewind(f);
    if (n <= 0 || (unsigned long)n > 0xfffffffful) { fclose(f); return NULL; }
    p = malloc((size_t)n);
    if (!p || fread(p, 1, (size_t)n, f) != (size_t)n) { free(p); fclose(f); return NULL; }
    fclose(f); *size = (unsigned)n; return p;
}

static unsigned current_pts_ms(browser_media_t *m)
{
    return m->current >= 0 ? units_ms(m, m->slots[m->current].pts) : 0;
}

int main(int argc, char **argv)
{
    unsigned char *data;
    unsigned bytes, duration, step, polls = 0, max_q = 0, max_late = 0;
    unsigned at_duration = 0, duration_presented = 0, duration_pts = 0;
    unsigned duration_index = 0, duration_q = 0, max_poll_ms = 0, clock0;
    unsigned errors = 0, sample_count, finished, final_position;
    const char *mode;
    browser_media_t *m;
    char error[256];
    u32 wall0, open_ms, wall_end;
    if (argc != 4) { fprintf(stderr, "usage: browser_timing_host file.mp4 step_ms normal|slow\n"); return 2; }
    mode = argv[3];
    if (strcmp(mode, "normal") && strcmp(mode, "slow")) return 2;
    step = (unsigned)strtoul(argv[2], NULL, 10);
    if (!step || step > 5000) return 2;
    data = load(argv[1], &bytes); if (!data) return 2;
    wall0 = host_ms();
    m = browser_media_open(data, bytes, 0, error, sizeof(error));
    open_ms = host_ms() - wall0;
    if (!m) { fprintf(stderr, "open failed: %s\n", error); return 1; }
    if (m->have_audio || m->vtrack >= m->mp4.track_count) {
        fprintf(stderr, "fixture must contain exactly the real video path\n"); return 1;
    }
    duration = browser_media_duration(m);
    clock0 = m->start_ms;
    sample_count = m->mp4.track[m->vtrack].sample_count;
    printf("open_ms=%u duration_ms=%u samples=%u sync_samples=%u step_ms=%u\n",
           open_ms, duration, sample_count,
           m->mp4.track[m->vtrack].sync_sample_count, step);
    MP4D_track_t *tr = &m->mp4.track[m->vtrack];
    for (unsigned i = 0; i < tr->sync_sample_count; i++) {
        unsigned sync = tr->sync_sample[i] - 1;
        if (MP4D_next_sync_sample(&m->mp4, m->vtrack, sync) != (int)sync) errors++;
        if (i + 1 < tr->sync_sample_count &&
            MP4D_next_sync_sample(&m->mp4, m->vtrack, sync + 1) !=
                (int)(tr->sync_sample[i + 1] - 1)) errors++;
    }
    if (MP4D_next_sync_sample(&m->mp4, m->vtrack, sample_count) != -1) errors++;
    if (browser_media_position(m, clock0 - 1) != 0) errors++;
    browser_media_poll(m, clock0 - 1); /* must not turn pre-start into EOS */
    if (m->seeks || browser_media_finished(m, clock0 - 1)) errors++;
    while (polls < 200000) {
        unsigned now = clock0 + polls * step;
        unsigned before = host_ms(), elapsed, late;
        browser_media_poll(m, now);
        elapsed = host_ms() - before;
        if (elapsed > max_poll_ms) max_poll_ms = elapsed;
        if (m->qcount > max_q) max_q = m->qcount;
        if (m->current >= 0 && browser_media_position(m, now) > current_pts_ms(m)) {
            late = browser_media_position(m, now) - current_pts_ms(m);
            if (late > max_late) max_late = late;
        }
        if (!at_duration && browser_media_position(m, now) >= duration) {
            at_duration = now - clock0;
            duration_presented = browser_media_presented(m);
            duration_pts = current_pts_ms(m);
            duration_index = m->video_index;
            duration_q = m->qcount;
        }
        if (browser_media_finished(m, now)) { polls++; break; }
        polls++;
    }
    wall_end = host_ms() - wall0;
    unsigned final_now = clock0 + polls * step;
    finished = browser_media_finished(m, final_now);
    final_position = browser_media_position(m, final_now);
    if (!finished || final_position != duration || !at_duration || m->failed ||
        browser_media_presented(m) + m->dropped != sample_count || max_q > VIDEO_QUEUE)
        errors++;
    if (polls * step > duration + 2 * step) errors++;
    if (!strcmp(mode, "normal")) {
        if (m->seeks || m->dropped || browser_media_presented(m) != sample_count) errors++;
    } else {
        if (!m->seeks || !m->dropped || max_late >= 10000) errors++;
    }
    printf("finished=%u simulated_now_ms=%u position_ms=%u presented=%u dropped=%u seeks=%u decoded_samples=%u qcount=%u start_ms=%u\n",
           finished, polls * step, final_position, browser_media_presented(m),
           m->dropped, m->seeks, m->video_index, m->qcount, m->start_ms);
    printf("at_duration_now=%u at_duration_pts=%u at_duration_presented=%u at_duration_decoded=%u at_duration_q=%u\n",
           at_duration, duration_pts, duration_presented, duration_index, duration_q);
    printf("max_queue=%u max_pts_lateness_ms=%u wall_ms=%u max_poll_ms=%u av_sync_covered=0 mode=%s errors=%u status=%s\n",
           max_q, max_late, wall_end, max_poll_ms, mode, errors, errors ? "FAIL" : "PASS");
    browser_media_close(m); free(data);
    return errors != 0;
}
