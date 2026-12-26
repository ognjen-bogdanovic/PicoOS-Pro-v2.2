/* Bounded HTTP byte-range source for progressive MP4 playback.
 *
 * Startup deliberately keeps the original synchronous reader contract: an
 * MP4 parser must never mistake a partial metadata read for valid input.
 * After codecs are initialized, API v26 moves requests to kernel-owned
 * workers.  The cache has 8..48 slots of 256 KiB (2..12 MiB, chosen from the
 * free memory); up to two requests are in flight and the read-ahead window
 * is the cache size minus four chunks.  A cache miss returns 2 (would-block),
 * so video decode and UI input are not imprisoned by TLS.  Transient
 * failures retry with bounded backoff.  Invalid/ignored/truncated 206
 * responses remain fatal and stale or partial bytes are never exposed. */
#include "picoapp.h"
#include "browser_range.h"
#include <stdlib.h>
#include <string.h>

#define RANGE_ASYNC_CAP (1024 * 1024)
#define RANGE_RETRY_FIRST_MS 250
#define RANGE_RETRY_MAX_MS 2000
#define RANGE_KERNEL_BUSY (-12)      /* all kernel range workers in use */

static int text_copy(char *dst, const char *src, int max)
{
    int i = 0;
    if (max <= 0) return -1;
    while (src[i] && i < max - 1) { dst[i] = src[i]; i++; }
    dst[i] = 0;
    return src[i] ? -1 : 0;
}

static u32 range_now(void) { return api && api->ms ? api->ms() : 0; }

static int range_async_capable(media_range_t *r)
{
    return api && api->version >= 26 && api->net_range_begin &&
           api->net_range_poll && api->net_range_cancel &&
           r->chunk_size <= RANGE_ASYNC_CAP;
}

void browser_range_reset(media_range_t *r)
{
    if (!r) return;
    for (int i = 0; i < r->njobs; i++)
        if (r->jobs[i].handle > 0 && api && api->net_range_cancel)
            api->net_range_cancel(r->jobs[i].handle);
    if (r->chunks) free(r->chunks);
    memset(r, 0, sizeof *r);
}

/* How many slots this machine can afford.  The minimum (2 MiB) is what the
 * player always had; extra memory buys a longer read-ahead. */
static int range_wanted_slots(u32 chunk_size)
{
    if (!api || !api->meminfo) return MEDIA_RANGE_SLOTS;
    pico_mem_t m; memset(&m, 0, sizeof m);
    api->meminfo(&m);
    u32 mb = m.free_bytes >> 20, budget;
    if (mb >= 160) budget = 12u << 20;
    else if (mb >= 96) budget = 8u << 20;
    else if (mb >= 56) budget = 4u << 20;
    else return MEDIA_RANGE_SLOTS;
    int n = (int)(budget / chunk_size);              /* round 6: by bytes, not slots */
    if (n > MEDIA_RANGE_SLOTS_MAX) n = MEDIA_RANGE_SLOTS_MAX;
    if (n < MEDIA_RANGE_SLOTS) n = MEDIA_RANGE_SLOTS;
    return n;
}

int browser_range_start(media_range_t *r, const char *url, u32 chunk_size,
                        browser_range_notify_t before, browser_range_notify_t after)
{
    if (!r || !url || !api || !api->net_range || !chunk_size ||
        chunk_size > 4 * 1024 * 1024) return -1;
    memset(r, 0, sizeof *r);
    if (text_copy(r->url, url, sizeof r->url) < 0) return -1;
    r->chunk_size = chunk_size;
    r->before = before; r->after = after;
    int n = chunk_size <= RANGE_ASYNC_CAP ? range_wanted_slots(chunk_size) : MEDIA_RANGE_SLOTS;
    while (n >= MEDIA_RANGE_SLOTS) {
        r->chunks = (u8 *)malloc((size_t)chunk_size * (size_t)n);
        if (r->chunks) break;
        n = n > MEDIA_RANGE_SLOTS ? n / 2 : 0;
        if (n && n < MEDIA_RANGE_SLOTS) n = MEDIA_RANGE_SLOTS;
    }
    if (!r->chunks) return -1;
    r->nslots = n;
    r->prefetch = n - 4 > MEDIA_RANGE_PREFETCH ? n - 4 : MEDIA_RANGE_PREFETCH;
    return 0;
}

static int range_slot(media_range_t *r, u32 start)
{
    for (int i = 0; i < r->nslots; i++)
        if (r->slot[i].valid && r->slot[i].start == start) return i;
    return -1;
}

static int range_loading(media_range_t *r, u32 start)
{
    for (int i = 0; i < r->njobs; i++) if (r->jobs[i].start == start) return 1;
    return 0;
}

/* Loading slots are never victims: their asynchronous poll destination must
 * remain stable until the kernel job has been collected or cancelled.
 * Preference: an empty slot, then the least recently used chunk behind the
 * play position, then the chunk farthest ahead (it is needed last), and only
 * then the least recently used chunk overall. */
static int range_victim(media_range_t *r, u32 start)
{
    u32 base = r->play_head / r->chunk_size * r->chunk_size;
    int empty = -1, behind = -1, ahead = -1, oldest = -1;
    for (int i = 0; i < r->nslots; i++) {
        media_range_slot_t *s = &r->slot[i];
        if (s->loading) continue;
        if (!s->valid) { if (empty < 0) empty = i; continue; }
        if (oldest < 0 || s->age < r->slot[oldest].age) oldest = i;
        if (s->start < base) {
            if (behind < 0 || s->age < r->slot[behind].age) behind = i;
        } else if (s->start > start) {
            if (ahead < 0 || s->start > r->slot[ahead].start) ahead = i;
        }
    }
    int victim = empty >= 0 ? empty : behind >= 0 ? behind : ahead >= 0 ? ahead : oldest;
    if (victim < 0) return -1;
    media_range_slot_t *slot = &r->slot[victim];
    slot->valid = 0; slot->loading = 1; slot->len = 0; slot->start = start;
    return victim;
}

static int range_validate(media_range_t *r, u32 start, u32 got, u32 total)
{
    if (!total) { r->failed = -41; return -1; }
    if (!r->size_known) { r->size = total; r->size_known = 1; }
    if (total != r->size || start >= total) { r->failed = -41; return -1; }
    u32 expected = total - start;
    if (expected > r->chunk_size) expected = r->chunk_size;
    if (got != expected) { r->failed = -41; return -1; }
    return 0;
}

/* Synchronous startup/older-kernel path.  Its historical sticky-error
 * behaviour is intentionally unchanged; the recovery contract applies to
 * streaming mode, where a failure cannot abort a codec operation halfway. */
static int range_fetch_sync(media_range_t *r, u32 start)
{
    if (!r || !r->chunks || r->failed) return -1;
    start = start / r->chunk_size * r->chunk_size;
    int existing = range_slot(r, start);
    if (existing >= 0) return existing;
    int victim = range_victim(r, start);
    if (victim < 0) return -1;
    media_range_slot_t *slot = &r->slot[victim];
    u32 got = 0, total = 0;
    char status[96]; status[0] = 0;
    if (r->before) r->before();
    int rc = api->net_range(r->url, start, (char *)r->chunks + victim * r->chunk_size,
                            r->chunk_size, &got, &total, status, sizeof status);
    if (r->after) r->after();
    r->sync_fetches++;
    slot->loading = 0;
    if (rc < 0) { r->failed = rc; return -1; }
    if (range_validate(r, start, got, total) < 0) return -1;
    slot->start = start; slot->len = got; slot->age = ++r->clock; slot->valid = 1;
    return victim;
}

int browser_range_prime(media_range_t *r)
{
    return range_fetch_sync(r, 0);
}

static void range_retry(media_range_t *r, u32 start, int error)
{
    if (r->retry_delay && r->retry_start == start) {
        if (r->retry_delay < RANGE_RETRY_MAX_MS) {
            r->retry_delay *= 2;
            if (r->retry_delay > RANGE_RETRY_MAX_MS) r->retry_delay = RANGE_RETRY_MAX_MS;
        }
    } else r->retry_delay = RANGE_RETRY_FIRST_MS;
    r->retry_start = start;
    r->retry_at = range_now() + r->retry_delay;
    r->last_error = error;
    r->retries++;
}

static int range_fatal_http(int error) { return error == -40 || error == -41; }

/* Start one request.  0 = bytes already cached, 1 = pending/backoff/busy,
 * -1 = fatal.  A transient submission failure is treated exactly like a
 * failed network transaction and never marks the whole source permanently
 * failed; "all kernel workers busy" simply waits for the next poll. */
static int range_request_async(media_range_t *r, u32 start)
{
    if (r->failed) return -1;
    if (r->fail_from && start >= r->fail_from) return -1;
    if (range_slot(r, start) >= 0) return 0;
    if (range_loading(r, start)) return 1;
    if (r->njobs >= MEDIA_RANGE_JOBS) return 1;
    if (start == r->retry_start && r->retry_delay &&
        (int)(range_now() - r->retry_at) < 0) return 1;
    int victim = range_victim(r, start);
    if (victim < 0) return 1;
    int handle = api->net_range_begin(r->url, start, r->chunk_size);
    if (handle < 0) {
        r->slot[victim].loading = 0;
        if (handle != RANGE_KERNEL_BUSY || !r->njobs) range_retry(r, start, handle);
        return 1;
    }
    media_range_job_t *j = &r->jobs[r->njobs++];
    j->handle = handle; j->slot = victim; j->start = start;
    r->async_fetches++;
    return 1;
}

/* Mark a demand miss even when read-ahead currently owns every worker.  The
 * mark is cleared once the requested chunk is cached or its job is in
 * flight; browser_range_poll() services it before any more read-ahead. */
static int range_demand_async(media_range_t *r, u32 start)
{
    r->demand_pending = 1;
    r->demand_start = start;
    int rc = range_request_async(r, start);
    if (rc == 0 || range_loading(r, start)) r->demand_pending = 0;
    return rc;
}

/* Collect finished jobs.  The kernel copies a complete result into the
 * reserved slot before task reaping releases its own result buffer.
 * Returns 1 if jobs are still pending and none finished, 0 otherwise,
 * -1 if a job failed. */
static int range_collect(media_range_t *r)
{
    int finished = 0, failed = 0;
    for (int i = 0; i < r->njobs;) {
        media_range_job_t *j = &r->jobs[i];
        int victim = j->slot;
        if (victim < 0 || victim >= r->nslots || !r->slot[victim].loading) {
            r->failed = -41; return -1;
        }
        u32 got = 0, total = 0;
        char status[96]; status[0] = 0;
        int rc = api->net_range_poll(j->handle, (char *)r->chunks + victim * r->chunk_size,
                                     r->chunk_size, &got, &total, status, sizeof status);
        if (rc == 1) { i++; continue; }
        u32 start = j->start;
        for (int k = i; k + 1 < r->njobs; k++) r->jobs[k] = r->jobs[k + 1];
        r->njobs--;
        memset(&r->jobs[r->njobs], 0, sizeof r->jobs[r->njobs]);
        r->slot[victim].loading = 0;
        finished = 1;
        if (rc < 0) {
            if (range_fatal_http(rc)) {
                if (start > 0 && r->streaming) {
                    /* refused part-way: keep what is cached, stop there */
                    if (!r->fail_from || start < r->fail_from) r->fail_from = start;
                    failed = 1;
                    continue;
                }
                r->failed = rc; return -1;
            }
            range_retry(r, start, rc);
            failed = 1;
            continue;
        }
        if (range_validate(r, start, got, total) < 0) return -1;
        media_range_slot_t *slot = &r->slot[victim];
        slot->start = start; slot->len = got; slot->age = ++r->clock; slot->valid = 1;
        if (r->retry_start == start || !r->retry_delay) {
            r->retry_delay = r->retry_at = 0; r->last_error = 0;
        }
    }
    if (failed) return -1;
    if (finished) return 0;
    return r->njobs ? 1 : 0;
}

int browser_range_stream(media_range_t *r)
{
    if (!r || !r->chunks || r->failed || !r->size_known) return -1;
    r->streaming = 1;
    r->async = range_async_capable(r);
    r->play_head = r->prefetch_cursor = 0;
    r->demand_pending = 0; r->demand_start = 0;
    r->retry_delay = r->retry_at = 0; r->last_error = 0;
    return r->async ? 0 : 1;
}

static u32 range_final_chunk(media_range_t *r)
{
    return r->size ? (r->size - 1) / r->chunk_size * r->chunk_size : 0;
}

/* Issue one read-ahead request for the first missing chunk in the window.
 * Returns 1 when a new job was started. */
static int range_prefetch_one(media_range_t *r)
{
    if (!r->streaming || !r->async || r->failed || r->njobs >= MEDIA_RANGE_JOBS) return 0;
    u32 base = r->play_head / r->chunk_size * r->chunk_size;
    u32 span = (u32)r->prefetch * r->chunk_size, limit;
    limit = base > 0xffffffffu - span ? 0xffffffffu : base + span;
    if (r->size_known && limit > range_final_chunk(r)) limit = range_final_chunk(r);
    if (r->fail_from && limit >= r->fail_from) limit = r->fail_from - 1;
    for (u32 start = base; start <= limit; ) {
        if (range_slot(r, start) < 0 && !range_loading(r, start)) {
            int before = r->njobs;
            (void)range_request_async(r, start);
            r->prefetch_cursor = start;
            return r->njobs > before;
        }
        if (r->chunk_size > 0xffffffffu - start) break;
        start += r->chunk_size;
    }
    r->prefetch_cursor = limit;
    return 0;
}

int browser_range_poll(media_range_t *r)
{
    if (!r || !r->chunks) return -1;
    int collected = range_collect(r);
    if (r->failed) return -1;
    if (r->async && r->demand_pending && r->njobs < MEDIA_RANGE_JOBS) {
        u32 start = r->demand_start;
        int rc = range_request_async(r, start);
        if (rc == 0 || range_loading(r, start)) r->demand_pending = 0;
    }
    /* Never let read-ahead jump ahead of a deferred demand, including while
     * that demand is in bounded retry backoff. */
    if (r->async && !r->demand_pending)
        while (r->njobs < MEDIA_RANGE_JOBS && range_prefetch_one(r)) { }
    return collected < 0 ? 0 : collected;
}

int browser_range_read(long long offset, void *buffer, size_t size, void *token)
{
    media_range_t *r = token;
    if (!r || offset < 0 || !r->size_known || (unsigned long long)offset > r->size ||
        size > r->size - (u32)offset) return 1;
    u8 *out = buffer;
    while (size) {
        u32 at = (u32)offset;
        u32 base = at / r->chunk_size * r->chunk_size;
        if (base > r->play_head) r->play_head = base;
        if (r->async) (void)range_collect(r);
        if (r->failed) return 1;
        if (r->fail_from && base >= r->fail_from && range_slot(r, base) < 0) return 1;
        int slot = range_slot(r, base);
        if (slot < 0) {
            if (r->streaming && r->async) {
                if (!range_loading(r, base)) (void)range_demand_async(r, base);
                r->pending_reads++;
                return 2;
            }
            slot = range_fetch_sync(r, base);
            if (slot < 0) return 1;
        }
        u32 within = at - base;
        if (within >= r->slot[slot].len) return 1;
        u32 take = r->slot[slot].len - within;
        if (take > size) take = (u32)size;
        memcpy(out, r->chunks + slot * r->chunk_size + within, take);
        r->slot[slot].age = ++r->clock;
        out += take; offset += take; size -= take;
    }
    return 0;
}

u32 browser_range_ahead(media_range_t *r)
{
    if (!r || !r->chunks || !r->size_known) return 0;
    u32 total = 0;
    for (u32 start = r->play_head / r->chunk_size * r->chunk_size; start < r->size; ) {
        int s = range_slot(r, start);
        if (s < 0) break;
        total += r->slot[s].len;
        if (r->chunk_size > 0xffffffffu - start) break;
        start += r->chunk_size;
    }
    return total;
}

int browser_range_ready(void *token)
{
    media_range_t *r = token;
    if (!r || !r->streaming || !r->async) return 1;
    if (r->failed) return 1;                  /* let the reader report it */
    u32 start = r->play_head / r->chunk_size * r->chunk_size;
    if (r->fail_from && start >= r->fail_from) return 1;
    for (int k = 0; k < MEDIA_RANGE_RESUME_CHUNKS; k++) {
        if (start >= r->size) return 1;       /* the end of the file is cached */
        if (range_slot(r, start) < 0) return 0;
        if (r->chunk_size > 0xffffffffu - start) return 1;
        start += r->chunk_size;
    }
    return 1;
}
