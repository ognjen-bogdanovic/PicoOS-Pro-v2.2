#ifndef PICO_BROWSER_RANGE_H
#define PICO_BROWSER_RANGE_H

#define MEDIA_URL_MAX 2200
#define MEDIA_RANGE_CHUNK (256 * 1024)
/* The cache always has at least 8 slots (2 MiB).  When the machine has
 * memory to spare it grows to 48 slots (12 MiB, roughly a minute of 360p
 * video), so a slow or bursty connection is absorbed by read-ahead instead
 * of interrupting playback. */
#define MEDIA_RANGE_SLOTS 8
#define MEDIA_RANGE_SLOTS_MAX 48
/* Read-ahead distance with the minimum cache; a bigger cache reads further
 * ahead (slots - 4 chunks). */
#define MEDIA_RANGE_PREFETCH 4
/* Two requests may be in flight at once: while one is in its TLS handshake
 * the other is already transferring, which roughly doubles the sustained
 * rate of the one-request-per-chunk kernel API. */
#define MEDIA_RANGE_JOBS 2
/* After a stall, playback resumes only once this many chunks ahead of the
 * play position are cached (or the end of the file is), so one network
 * hiccup gives one short pause instead of a burst of tiny stutters. */
#define MEDIA_RANGE_RESUME_CHUNKS 2

/* loading reserves a victim while its kernel-owned asynchronous job runs. */
typedef struct { u32 start, len, age; int valid, loading; } media_range_slot_t;
typedef struct { int handle, slot; u32 start; } media_range_job_t;
typedef void (*browser_range_notify_t)(void);
typedef struct {
    char url[MEDIA_URL_MAX];
    u8 *chunks;
    media_range_slot_t slot[MEDIA_RANGE_SLOTS_MAX];
    int nslots, prefetch;
    u32 size, clock, chunk_size;
    int size_known, failed;
    /* Round 6: the server refused the range starting here (e.g. YouTube
     * without a PO token stops serving part-way): everything before it can
     * still be played.  0 = no such limit. */
    u32 fail_from;
    browser_range_notify_t before, after;

    /* Streaming is enabled only after MP4/AAC/H.264 initialization.  The
     * demuxer can then continue to use the original blocking open contract,
     * while playback receives 2 (would-block) instead of freezing the UI. */
    int streaming, async;
    media_range_job_t jobs[MEDIA_RANGE_JOBS];
    int njobs;
    /* A demand miss that found no free worker must be first in line when a
     * job finishes.  Without this explicit priority, each poll can start
     * another read-ahead request and starve an off-order audio/video read
     * for several complete TLS transactions. */
    int demand_pending;
    u32 demand_start;
    u32 play_head, prefetch_cursor;
    u32 retry_start, retry_at, retry_delay;
    int last_error;
    u32 retries, pending_reads, async_fetches, sync_fetches;
} media_range_t;

/* Start/reset own only the bounded chunk allocation, never a file. */
int  browser_range_start(media_range_t *r, const char *url, u32 chunk_size,
                         browser_range_notify_t before, browser_range_notify_t after);
void browser_range_reset(media_range_t *r);
/* Fetch the first chunk and discover the remote object size (startup only). */
int  browser_range_prime(media_range_t *r);
/* Enable asynchronous prefetch/recovery after metadata and codec setup.
 * Returns 0 for nonblocking mode, 1 for the older-kernel synchronous fallback. */
int  browser_range_stream(media_range_t *r);
/* Collect finished jobs and start new ones: deferred demand first, then
 * bounded read-ahead.  0 = something completed or idle, 1 = still pending,
 * -1 = the source failed. */
int  browser_range_poll(media_range_t *r);
/* 0 = complete, 1 = fatal source error, 2 = temporarily buffering. */
int  browser_range_read(long long offset, void *buffer, size_t size, void *token);
/* 1 when enough data ahead of the play position is cached to resume after a
 * stall (MEDIA_RANGE_RESUME_CHUNKS, or everything up to the end). */
int  browser_range_ready(void *token);
/* Bytes cached contiguously from the play position (for the stats overlay). */
u32  browser_range_ahead(media_range_t *r);

#endif
