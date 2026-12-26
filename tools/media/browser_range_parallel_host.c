/* Host test for the v2.2 update-4 streaming cache: two kernel range jobs in
 * flight, a memory-sized cache (8..48 slots), long read-ahead, resume
 * hysteresis (browser_range_ready) and eviction that never throws away the
 * read-ahead window.  The transport is a fake with two workers whose jobs
 * finish in an order chosen by the test. */
#include "picoapp.h"
#include "browser_range.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

picoapi_t *api;
static picoapi_t table;
static u32 now_ms, object_size, free_mb;
static int async_calls, cancels;
#define WORKERS 4
typedef struct { int handle, busy, polls; u32 start, cap; } fake_job_t;
static fake_job_t job[WORKERS];
static int worker_limit = 2, next_handle = 1;

static u32 fake_ms(void) { return now_ms; }
static unsigned char pattern(u32 at) { return (unsigned char)(at * 29u + 3u); }
static void fake_meminfo(pico_mem_t *m)
{ m->total = 512u << 20; m->free_bytes = free_mb << 20; m->used = m->total - m->free_bytes; }

static int fill_range(u32 start, char *buf, u32 cap, u32 *got, u32 *total)
{
    if (start >= object_size) return -41;
    u32 want = object_size - start;
    if (want > cap) want = cap;
    for (u32 i = 0; i < want; i++) buf[i] = (char)pattern(start + i);
    *got = want; *total = object_size;
    return 0;
}
static int fake_sync(const char *url, u32 start, char *buf, u32 cap, u32 *got,
                     u32 *total, char *status, int status_max)
{ (void)url; (void)status; (void)status_max; return fill_range(start, buf, cap, got, total); }
static int fake_begin(const char *url, u32 start, u32 cap)
{
    (void)url;
    int n = 0;
    for (int i = 0; i < WORKERS; i++) n += job[i].busy;
    if (n >= worker_limit) return -12;
    for (int i = 0; i < WORKERS; i++) if (!job[i].busy) {
        job[i].busy = 1; job[i].handle = next_handle++; job[i].start = start;
        job[i].cap = cap; job[i].polls = 1000000;   /* finished by the test */
        async_calls++;
        return job[i].handle;
    }
    return -12;
}
static fake_job_t *find(int handle)
{
    for (int i = 0; i < WORKERS; i++) if (job[i].busy && job[i].handle == handle) return &job[i];
    return 0;
}
static int fake_poll(int handle, char *buf, u32 cap, u32 *got,
                     u32 *total, char *status, int status_max)
{
    (void)status; (void)status_max;
    fake_job_t *j = find(handle);
    if (!j || cap != j->cap) return -1;
    if (j->polls) { j->polls--; return 1; }
    j->busy = 0;
    return fill_range(j->start, buf, cap, got, total);
}
static void fake_cancel(int handle)
{ fake_job_t *j = find(handle); if (j) { j->busy = 0; cancels++; } }

static int active_jobs(void) { int n = 0; for (int i = 0; i < WORKERS; i++) n += job[i].busy; return n; }
static void finish_all(void) { for (int i = 0; i < WORKERS; i++) if (job[i].busy) job[i].polls = 0; }
static int finish_start(u32 start)
{
    for (int i = 0; i < WORKERS; i++) if (job[i].busy && job[i].start == start) { job[i].polls = 0; return 1; }
    return 0;
}

static void require(int condition, const char *message)
{
    if (!condition) { fprintf(stderr, "FAIL: %s\n", message); exit(1); }
}
static void setup(media_range_t *r, u32 size, u32 chunk, u32 mb, int meminfo)
{
    memset(&table, 0, sizeof table); api = &table;
    table.version = 26; table.ms = fake_ms;
    table.net_range = fake_sync; table.net_range_begin = fake_begin;
    table.net_range_poll = fake_poll; table.net_range_cancel = fake_cancel;
    if (meminfo) table.meminfo = fake_meminfo;
    memset(job, 0, sizeof job);
    free_mb = mb; now_ms = 1000; object_size = size; async_calls = cancels = 0;
    worker_limit = 2;
    require(browser_range_start(r, "https://media.test/v.mp4", chunk, 0, 0) == 0, "start");
    require(browser_range_prime(r) == 0, "prime");
    require(browser_range_stream(r) == 0 && r->async, "stream");
}

static void sizing_case(void)
{
    media_range_t r;
    setup(&r, 64 * 1024, 64, 0, 0);
    require(r.nslots == MEDIA_RANGE_SLOTS && r.prefetch == MEDIA_RANGE_PREFETCH,
            "without meminfo the classic 8-slot / 4-chunk design is kept");
    browser_range_reset(&r);
    setup(&r, 64 * 1024, 64, 40, 1);
    require(r.nslots == 8, "low memory keeps 8 slots");
    browser_range_reset(&r);
    setup(&r, 64 * 1024, 64, 70, 1);
    require(r.nslots == 16 && r.prefetch == 12, "medium memory: 16 slots");
    browser_range_reset(&r);
    setup(&r, 64 * 1024, 64, 300, 1);
    require(r.nslots == MEDIA_RANGE_SLOTS_MAX && r.prefetch == MEDIA_RANGE_SLOTS_MAX - 4,
            "plenty of memory: 48 slots, 44 chunks of read-ahead");
    browser_range_reset(&r);
    printf("ok: cache size follows free memory (8/16/32/48 slots)\n");
}

static void parallel_case(void)
{
    media_range_t r; unsigned char out[8];
    setup(&r, 4096, 64, 300, 1);
    (void)browser_range_poll(&r);
    require(r.njobs == 2 && active_jobs() == 2, "two range jobs run concurrently");
    require(job[0].start != job[1].start, "two different chunks requested");
    /* The second job finishes first: out-of-order completion must be fine. */
    require(finish_start(128), "job for chunk 2 exists");
    require(browser_range_poll(&r) == 0, "completion reported");
    require(r.njobs == 2, "freed worker immediately refilled with read-ahead");
    require(browser_range_read(128, out, 8, &r) == 0, "out-of-order chunk readable");
    for (int i = 0; i < 8; i++) require(out[i] == pattern(128 + i), "bytes of chunk 2");
    /* A demand miss far away waits for a worker and then goes first. */
    require(browser_range_read(40 * 64, out, 8, &r) == 2 && r.demand_pending,
            "demand deferred while both workers busy");
    finish_all();
    (void)browser_range_poll(&r);
    int found = 0;
    for (int i = 0; i < WORKERS; i++) if (job[i].busy && job[i].start == 40 * 64) found = 1;
    require(found && !r.demand_pending, "deferred demand served before read-ahead");
    for (int guard = 0; guard < 200 && r.njobs; guard++) { finish_all(); (void)browser_range_poll(&r); }
    require(browser_range_read(40 * 64, out, 8, &r) == 0 && out[0] == pattern(40 * 64), "demand bytes");
    browser_range_reset(&r);
    printf("ok: two concurrent jobs, out-of-order completion, demand priority\n");
}

static void busy_kernel_case(void)
{
    media_range_t r;
    setup(&r, 4096, 64, 300, 1);
    worker_limit = 1;           /* another tab/app owns the other kernel workers */
    (void)browser_range_poll(&r);
    require(r.njobs == 1 && r.retries == 0, "kernel busy is a wait, not a failure/backoff");
    finish_all(); (void)browser_range_poll(&r);
    require(r.njobs == 1 && r.retries == 0 && !r.failed, "keeps streaming with one worker");
    browser_range_reset(&r);
    require(cancels == 1, "reset cancels the outstanding job");
    printf("ok: a busy kernel worker pool degrades to one job without backoff\n");
}

static void readahead_and_eviction_case(void)
{
    media_range_t r; unsigned char out[4];
    u32 chunk = 64, size = 200 * 64;
    setup(&r, size, chunk, 300, 1);
    for (int guard = 0; guard < 400; guard++) {
        (void)browser_range_poll(&r);
        if (!r.njobs) break;
        finish_all();
    }
    require(browser_range_ahead(&r) == (u32)(r.prefetch + 1) * chunk,
            "read-ahead fills the whole window (44 chunks + current)");
    /* Play sequentially through the file; the window must slide forward and
     * every read must hit the cache once the read-ahead has caught up. */
    int misses = 0;
    for (u32 at = 0; at < size; at += 16) {
        int rc = browser_range_read(at, out, 4, &r);
        if (rc == 2) {
            misses++;
            for (int guard = 0; guard < 8 && rc == 2; guard++) {
                finish_all(); (void)browser_range_poll(&r);
                rc = browser_range_read(at, out, 4, &r);
            }
        }
        require(rc == 0 && out[0] == pattern(at), "sequential bytes exact");
        finish_all(); (void)browser_range_poll(&r);
    }
    require(misses == 0, "sequential playback never misses with the prefetch window");
    browser_range_reset(&r);
    printf("ok: sliding 44-chunk read-ahead, no misses, exact bytes through 200 chunks\n");
}

static void ready_case(void)
{
    media_range_t r; unsigned char out[4];
    setup(&r, 20 * 64, 64, 300, 1);
    require(browser_range_read(10 * 64, out, 4, &r) == 2, "jump causes a stall");
    require(!browser_range_ready(&r), "not ready right after a stall");
    require(finish_start(10 * 64), "demand job running");
    (void)browser_range_poll(&r);
    require(!browser_range_ready(&r), "one chunk is not enough to resume");
    finish_all(); (void)browser_range_poll(&r);
    require(browser_range_ready(&r), "two contiguous chunks: resume");
    require(browser_range_read(19 * 64 + 10, out, 4, &r) == 2 || browser_range_ready(&r), "tail");
    for (int guard = 0; guard < 50 && r.njobs; guard++) { finish_all(); (void)browser_range_poll(&r); }
    require(browser_range_read(19 * 64 + 10, out, 4, &r) == 0, "last chunk read");
    require(browser_range_ready(&r), "last chunk cached counts as ready (EOF)");
    browser_range_reset(&r);
    printf("ok: resume hysteresis needs 2 chunks ahead or the end of file\n");
}

int main(void)
{
    sizing_case();
    parallel_case();
    busy_kernel_case();
    readahead_and_eviction_case();
    ready_case();
    printf("PASS: parallel range jobs, memory-sized cache, read-ahead and resume checks\n");
    return 0;
}
