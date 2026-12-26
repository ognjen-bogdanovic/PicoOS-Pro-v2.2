/* Native fault-injection tests for the exact production byte-range cache. */
#include "picoapp.h"
#include "browser_range.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

picoapi_t *api;
static picoapi_t table;
static int calls, fail_at = -1, short_at = -1, change_at = -1;
static int before_calls, after_calls, filesystem_writes;
static u32 object_size = 200;

static int fake_write(const char *name, const char *data, u32 len)
{
    (void)name; (void)data; (void)len;
    filesystem_writes++;
    return -1;
}

static void before(void) { before_calls++; }
static void after(void) { after_calls++; }

static int fake_range(const char *url, u32 start, char *buf, u32 cap, u32 *got,
                      u32 *total, char *status, int status_max)
{
    (void)url;
    int call = calls++;
    u32 size = object_size + (call == change_at ? 1 : 0);
    if (status && status_max > 0) {
        snprintf(status, (size_t)status_max, "fake range call %d", call);
    }
    if (call == fail_at) return -7;
    if (start >= size) return -41;
    u32 want = size - start;
    if (want > cap) want = cap;
    for (u32 i = 0; i < want; i++) buf[i] = (char)((start + i) * 13 + 7);
    if (call == short_at) want--;
    *got = want;
    *total = size;
    return 0;
}

static void setup(media_range_t *r)
{
    memset(r, 0, sizeof *r);
    calls = before_calls = after_calls = 0;
    fail_at = short_at = change_at = -1;
    object_size = 200;
    if (browser_range_start(r, "https://media.test/video.mp4", 16, before, after) != 0)
        { fprintf(stderr, "FAIL: range start\n"); exit(1); }
}

static void require(int condition, const char *message)
{
    if (!condition) { fprintf(stderr, "FAIL: %s\n", message); exit(1); }
}

static void finish(media_range_t *r)
{
    require(before_calls == after_calls, "network notification imbalance");
    require(filesystem_writes == 0, "progressive media created a filesystem write");
    browser_range_reset(r);
    require(r->chunks == 0, "range cache allocation was not released");
}

static void success_case(void)
{
    media_range_t r; unsigned char out[32];
    setup(&r);
    require(browser_range_prime(&r) == 0 && r.size == object_size, "prime/size");
    require(browser_range_read(14, out, 20, &r) == 0, "cross-chunk read");
    for (int i = 0; i < 20; i++)
        require(out[i] == (unsigned char)((14 + i) * 13 + 7), "cross-chunk data");
    require(browser_range_read(60, out, 10, &r) == 0, "unaligned read");
    for (int i = 0; i < 10; i++)
        require(out[i] == (unsigned char)((60 + i) * 13 + 7), "unaligned data");
    require(browser_range_read(200, out, 0, &r) == 0, "EOF empty read");
    require(browser_range_read(199, out, 2, &r) == 1, "read past EOF rejected");
    require(browser_range_read(-1, out, 1, &r) == 1, "negative offset rejected");
    printf("ok: valid unaligned/cross-chunk reads and EOF boundaries\n");
    finish(&r);
}

static void network_failure_case(void)
{
    media_range_t r; unsigned char out[8];
    setup(&r);
    require(browser_range_prime(&r) == 0, "prime before network failure");
    fail_at = 1;
    require(browser_range_read(20, out, 4, &r) == 1 && r.failed == -7,
            "network error was not propagated");
    int stopped = calls;
    require(browser_range_read(0, out, 1, &r) == 1 && calls == stopped,
            "failed source returned stale data or retried silently");
    printf("ok: network failure is sticky and never exposes stale bytes\n");
    finish(&r);
}

static void truncation_case(void)
{
    media_range_t r; unsigned char out[8];
    setup(&r);
    require(browser_range_prime(&r) == 0, "prime before truncation");
    short_at = 1;
    require(browser_range_read(20, out, 4, &r) == 1 && r.failed == -41,
            "short chunk was accepted");
    printf("ok: truncated 206 body is rejected\n");
    finish(&r);
}

static void changing_size_case(void)
{
    media_range_t r; unsigned char out[8];
    setup(&r);
    require(browser_range_prime(&r) == 0, "prime before size change");
    change_at = 1;
    require(browser_range_read(20, out, 4, &r) == 1 && r.failed == -41,
            "changing remote object size was accepted");
    printf("ok: changing remote object size is rejected\n");
    finish(&r);
}

static void prime_truncation_case(void)
{
    media_range_t r;
    setup(&r);
    short_at = 0;
    require(browser_range_prime(&r) < 0 && r.failed == -41,
            "truncated first chunk was accepted");
    printf("ok: truncated initial buffer is rejected\n");
    finish(&r);
}

int main(void)
{
    memset(&table, 0, sizeof table);
    api = &table;
    api->net_range = fake_range;
    api->fs_write = fake_write;
    success_case();
    network_failure_case();
    truncation_case();
    changing_size_case();
    prime_truncation_case();
    printf("PASS: production range-cache fault injection; zero filesystem writes\n");
    return 0;
}
