/* Deterministic API-v26 tests for the production streaming range cache.
 * The asynchronous transport is a controllable host fake; all slot, backoff,
 * read-ahead, validation and retry decisions below are the shipped C code. */
#include "picoapp.h"
#include "browser_range.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

picoapi_t *api;
static picoapi_t table;
static u32 now_ms, object_size;
static int sync_calls, async_calls, cancels, writes;
static int before_calls, after_calls;
static int active, active_handle, next_handle = 1, busy_polls;
static int pending_error;
static u32 active_start, active_cap;

static u32 fake_ms(void) { return now_ms; }
static void before(void) { before_calls++; }
static void after(void) { after_calls++; }
static int fake_write(const char *name, const char *data, u32 len)
{ (void)name; (void)data; (void)len; writes++; return -1; }
static unsigned char pattern(u32 at) { return (unsigned char)(at * 13u + 7u); }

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
{
    (void)url; (void)status; (void)status_max;
    sync_calls++;
    return fill_range(start, buf, cap, got, total);
}
static int fake_begin(const char *url, u32 start, u32 cap)
{
    (void)url;
    if (active || cap > 256 * 1024) return -12;
    active = 1; active_handle = next_handle++;
    active_start = start; active_cap = cap; busy_polls = 1;
    async_calls++;
    return active_handle;
}
static int fake_poll(int handle, char *buf, u32 cap, u32 *got,
                     u32 *total, char *status, int status_max)
{
    (void)status; (void)status_max;
    if (!active || handle != active_handle || cap != active_cap) return -1;
    if (busy_polls) { busy_polls--; return 1; }
    active = 0;
    if (pending_error) {
        int error = pending_error; pending_error = 0;
        *got = *total = 0; return error;
    }
    return fill_range(active_start, buf, cap, got, total);
}
static void fake_cancel(int handle)
{
    if (active && handle == active_handle) { active = 0; cancels++; }
}

static void require(int condition, const char *message)
{
    if (!condition) { fprintf(stderr, "FAIL: %s\n", message); exit(1); }
}
static void setup(media_range_t *r, u32 size, u32 chunk)
{
    memset(&table, 0, sizeof table); api = &table;
    table.version = 26; table.ms = fake_ms;
    table.net_range = fake_sync; table.net_range_begin = fake_begin;
    table.net_range_poll = fake_poll; table.net_range_cancel = fake_cancel;
    table.fs_write = fake_write;
    memset(r, 0, sizeof *r);
    now_ms = 1000; object_size = size;
    sync_calls = async_calls = cancels = writes = 0;
    before_calls = after_calls = 0;
    active = active_handle = busy_polls = pending_error = 0;
    require(browser_range_start(r, "https://media.test/video.mp4", chunk, before, after) == 0,
            "range start");
    require(browser_range_prime(r) == 0 && r->size == size, "synchronous prime");
    require(sync_calls == 1 && before_calls == 1 && after_calls == 1, "prime accounting");
    require(browser_range_stream(r) == 0 && r->async, "API-v26 streaming mode");
}
static void finish(media_range_t *r)
{
    browser_range_reset(r);
    require(!r->chunks && writes == 0, "reset lifetime and zero filesystem writes");
}
static void complete_one(media_range_t *r)
{
    require(r->njobs > 0, "job expected before completion");
    require(browser_range_poll(r) == 1 && r->njobs > 0, "first asynchronous poll is pending");
    (void)browser_range_poll(r);       /* completes, then may start read-ahead */
}
static void drain_prefetch(media_range_t *r)
{
    for (int guard = 0; guard < 64 && r->njobs; guard++) complete_one(r);
    require(!r->njobs, "bounded prefetch drained");
}

static void would_block_and_cross_chunk(void)
{
    media_range_t r; unsigned char out[8];
    setup(&r, 4096, 64);
    memset(out, 0, sizeof out);
    require(browser_range_read(60, out, sizeof out, &r) == 2,
            "cross-chunk read reports would-block, not corruption");
    require(sync_calls == 1 && async_calls == 1 && r.pending_reads == 1,
            "miss used one asynchronous request and no synchronous request");
    require(before_calls == 1 && after_calls == 1, "prefetch does not redraw from a worker");
    complete_one(&r);
    memset(out, 0, sizeof out);
    require(browser_range_read(60, out, sizeof out, &r) == 0, "retry of identical read completes");
    for (int i = 0; i < 8; i++) require(out[i] == pattern(60 + i), "cross-chunk bytes after wait");
    finish(&r);
    printf("ok: nonblocking cross-chunk retry preserves exact bytes\n");
}

static void transient_recovery(void)
{
    media_range_t r; unsigned char out[4];
    setup(&r, 4096, 64);
    pending_error = -7;
    require(browser_range_read(64, out, sizeof out, &r) == 2, "recovery read queued");
    complete_one(&r);
    require(!r.failed && r.retries == 1 && r.last_error == -7 && !r.njobs,
            "transient HTTP error is recoverable and quiescent during backoff");
    int calls = async_calls;
    require(browser_range_read(64, out, sizeof out, &r) == 2 && async_calls == calls,
            "retry honours backoff rather than spinning");
    require(browser_range_read(0, out, 1, &r) == 0 && out[0] == pattern(0),
            "valid older cache remains readable during recovery");
    now_ms = r.retry_at;
    (void)browser_range_poll(&r);
    require(r.njobs > 0 && async_calls == calls + 1, "retry starts at its deadline");
    complete_one(&r);
    require(browser_range_read(64, out, sizeof out, &r) == 0, "same read succeeds after retry");
    for (int i = 0; i < 4; i++) require(out[i] == pattern(64 + i), "recovered bytes");
    require(!r.failed && r.last_error == 0, "successful retry clears transient status");
    finish(&r);
    printf("ok: transient failure backs off, retains valid data and recovers without reload\n");
}

static void fatal_protocol_case(void)
{
    media_range_t r; unsigned char out[4];
    setup(&r, 4096, 64);
    pending_error = -41;
    require(browser_range_read(64, out, sizeof out, &r) == 2, "fatal-case request queued");
    complete_one(&r);
    require(r.failed == -41, "invalid/truncated range remains fatal");
    require(browser_range_read(64, out, sizeof out, &r) == 1, "fatal source never exposes stale bytes");
    finish(&r);
    printf("ok: protocol failure remains strict\n");
}

static void bounded_prefetch_case(void)
{
    media_range_t r;
    setup(&r, 64 * 64, 64);
    (void)browser_range_poll(&r);
    require(r.njobs > 0, "read-ahead starts without a demand miss");
    drain_prefetch(&r);
    require(async_calls == MEDIA_RANGE_PREFETCH, "exactly four chunks are read ahead");
    int valid = 0;
    for (int i = 0; i < MEDIA_RANGE_SLOTS; i++) if (r.slot[i].valid) valid++;
    require(valid == MEDIA_RANGE_PREFETCH + 1, "primed chunk plus four read-ahead chunks retained");
    finish(&r);
    printf("ok: read-ahead is bounded to four chunks inside the 2 MiB slot design\n");
}

static void demand_priority_case(void)
{
    media_range_t r; unsigned char out[4];
    setup(&r, 4096, 64);
    /* Move the sequential read-ahead window well ahead of the chunk that a
     * second media track is about to need. */
    require(browser_range_read(8 * 64, out, sizeof out, &r) == 2,
            "forward demand queued");
    complete_one(&r);
    require(active && active_start == 9 * 64, "forward read-ahead owns worker");
    require(browser_range_read(2 * 64, out, sizeof out, &r) == 2 && r.demand_pending,
            "off-order demand deferred behind active read-ahead");
    /* The demand read already polled the old job once, exactly as Browser's
     * media pass does.  The next poll completes it and chooses the successor. */
    (void)browser_range_poll(&r);
    require(active && active_start == 2 * 64 && !r.demand_pending,
            "deferred demand must precede another prefetch TLS transaction");
    complete_one(&r);
    require(browser_range_read(2 * 64, out, sizeof out, &r) == 0,
            "prioritized demand readable while later prefetch continues");
    for (int i = 0; i < 4; i++) require(out[i] == pattern(2 * 64 + i),
                                       "prioritized demand bytes");
    finish(&r);
    printf("ok: off-order demand preempts further read-ahead without corrupting the cache\n");
}

static void cancellation_case(void)
{
    media_range_t r; unsigned char out[4];
    setup(&r, 4096, 64);
    require(browser_range_read(64, out, sizeof out, &r) == 2 && active, "job active before close");
    browser_range_reset(&r);
    require(cancels == 1 && !active && !r.chunks && writes == 0,
            "close cancels ownership without waiting or writing a file");
    printf("ok: cancellation releases the application cache immediately\n");
}

int main(void)
{
    would_block_and_cross_chunk();
    transient_recovery();
    fatal_protocol_case();
    bounded_prefetch_case();
    demand_priority_case();
    cancellation_case();
    printf("PASS: API-v26 asynchronous range, recovery, prefetch and cancellation checks\n");
    return 0;
}
