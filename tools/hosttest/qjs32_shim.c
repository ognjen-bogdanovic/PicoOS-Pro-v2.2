/* Linux i386 syscall adapter used ONLY to execute the actual freestanding
 * PicoOS QuickJS objects on an x86-64 host.  It is not part of the OS image. */
#include "picoapp.h"
#include <stdint.h>

static long sc1(long n, long a)
{
    long r; __asm__ volatile ("int $0x80" : "=a" (r) : "0" (n), "b" (a) : "memory"); return r;
}
static long sc2(long n, long a, long b)
{
    long r; __asm__ volatile ("int $0x80" : "=a" (r) : "0" (n), "b" (a), "c" (b) : "memory"); return r;
}
static long sc3(long n, long a, long b, long c)
{
    long r; __asm__ volatile ("int $0x80" : "=a" (r) : "0" (n), "b" (a), "c" (b), "d" (c) : "memory"); return r;
}
static void write_text(int fd, const char *s)
{
    unsigned n = 0; while (s[n]) n++; if (n) sc3(4, fd, (long)s, n);
}

/* Real lifetime checking for the freestanding i386 tests.  Every allocation
 * is an independent old-mmap region and free genuinely unmaps it.  This is
 * deliberately not a speed allocator: stale pointers, leaks and overwrite
 * canaries must be visible instead of disappearing into a process arena. */
typedef struct host_alloc_header {
    u32 magic, map_bytes, payload_bytes, pad;
    struct host_alloc_header *next, *prev;
    u32 serial, reserved;
} host_alloc_header;
unsigned host_alloc_live_bytes, host_alloc_live_blocks, host_alloc_peak_bytes;
unsigned host_alloc_corruptions, host_alloc_failures;
static long host_alloc_countdown = -1;
static host_alloc_header *host_alloc_live;
static u32 host_alloc_serial;
void *host_malloc_caller;
int host_alloc_trace;
#define HOST_ALLOC_MAGIC 0x704f4d31u
#define HOST_ALLOC_CANARY 0xc33ca55au

void host_alloc_fail_after(long allocations)
{
    host_alloc_countdown = allocations;
}

static void write_hex(u32 v);

static void *h_malloc(size_t n)
{
    if (host_alloc_countdown >= 0 && host_alloc_countdown-- == 0) {
        host_alloc_failures++;
        if (host_alloc_trace) write_text(2, "  INJECTED ALLOCATION FAILURE\n");
        return NULL;
    }
    if (!n) n = 1;
    if (n > 0x7ffff000u) return NULL;
    u32 map_bytes = ((u32)n + sizeof(host_alloc_header) + 4u + 4095u) & ~4095u;
    struct { void *addr; u32 len, prot, flags, fd, off; } args = {
        0, map_bytes, 3u, 0x22u, (u32)-1, 0
    }; /* PROT_READ|WRITE, MAP_PRIVATE|ANONYMOUS; i386 old_mmap */
    long got = sc1(90, (long)&args);
    if (got < 0 && got >= -4095) return NULL;
    host_alloc_header *h = (host_alloc_header *)got;
    h->magic = HOST_ALLOC_MAGIC; h->map_bytes = map_bytes;
    h->payload_bytes = (u32)n;
    h->pad = (u32)host_malloc_caller;
    host_malloc_caller = 0;
    if (!h->pad) h->pad = (u32)__builtin_return_address(0);
    h->serial = ++host_alloc_serial; h->reserved = 0;
    h->prev = 0; h->next = host_alloc_live;
    if (host_alloc_live) host_alloc_live->prev = h;
    host_alloc_live = h;
    *(u32 *)((unsigned char *)(h + 1) + n) = HOST_ALLOC_CANARY;
    host_alloc_live_bytes += (u32)n; host_alloc_live_blocks++;
    if (host_alloc_live_bytes > host_alloc_peak_bytes) host_alloc_peak_bytes = host_alloc_live_bytes;
    if (host_alloc_trace) {
        write_text(2, "  ALLOC serial="); write_hex(h->serial);
        write_text(2, " size="); write_hex(h->payload_bytes);
        write_text(2, " caller="); write_hex(h->pad); write_text(2, "\n");
    }
    return h + 1;
}

static void write_hex(u32 v)
{
    char b[11]; const char *d = "0123456789abcdef";
    b[0] = '0'; b[1] = 'x'; b[10] = 0;
    for (int i = 0; i < 8; i++) b[2 + i] = d[(v >> (28 - i * 4)) & 15];
    write_text(2, b);
}

static void h_free(void *p)
{
    if (!p) return;
    host_alloc_header *h = (host_alloc_header *)p - 1;
    if (h->magic != HOST_ALLOC_MAGIC ||
        *(u32 *)((unsigned char *)p + h->payload_bytes) != HOST_ALLOC_CANARY) {
        host_alloc_corruptions++;
        write_text(2, "HOST ALLOCATOR CANARY FAILURE size=");
        write_hex(h->payload_bytes); write_text(2, " caller=");
        write_hex(h->pad); write_text(2, " magic="); write_hex(h->magic);
        write_text(2, " tail="); write_hex(*(u32 *)((unsigned char *)p + h->payload_bytes));
        write_text(2, "\n");
        return;
    }
    if (host_alloc_trace) {
        write_text(2, "  FREE serial="); write_hex(h->serial);
        write_text(2, " size="); write_hex(h->payload_bytes); write_text(2, "\n");
    }
    if (h->prev) h->prev->next = h->next; else host_alloc_live = h->next;
    if (h->next) h->next->prev = h->prev;
    host_alloc_live_bytes -= h->payload_bytes; host_alloc_live_blocks--;
    h->magic = 0;
    sc2(91, (long)h, h->map_bytes); /* munmap */
}

void host_alloc_dump(void)
{
    write_text(2, "HOST LIVE ALLOCATIONS\n");
    for (host_alloc_header *h = host_alloc_live; h; h = h->next) {
        write_text(2, "  serial="); write_hex(h->serial);
        write_text(2, " size="); write_hex(h->payload_bytes);
        write_text(2, " caller="); write_hex(h->pad);
        write_text(2, " raw="); write_hex((u32)(h + 1)); write_text(2, "\n");
    }
}
static void h_putc(char c) { sc3(4, 2, (long)&c, 1); }
static void h_puts(const char *s) { if (s) write_text(2, s); }
static void h_exit(int code) { sc1(1, code); for (;;) {} }
static u32 h_rand(void)
{
    static u32 x = 0x12345678; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x;
}
static u32 h_ms(void)
{
    struct { int sec, nsec; } ts;
    if (sc3(263, 0, (long)&ts, 0) == 0) /* clock_gettime */
        return (u32)ts.sec * 1000u + (u32)ts.nsec / 1000000u;
    static u32 fallback; return ++fallback;
}
static void h_clock(int *hour, int *min, int *sec, int *year, int *month, int *day)
{
    *hour = 12; *min = 34; *sec = 56; *year = 2026; *month = 10; *day = 24;
}
unsigned host_audio_frames, host_audio_rate, host_audio_channels, host_audio_crc = 0xffffffffu;
unsigned host_audio_wrap_test, host_audio_wrap_ok, host_audio_wrap_rejects, host_audio_flushes;
unsigned host_audio_pause_calls;
int host_audio_pause_last = -1, host_audio_buffer_ms;
void host_audio_reset(void)
{
    host_audio_frames = host_audio_rate = host_audio_channels = 0;
    host_audio_wrap_test = host_audio_wrap_ok = host_audio_wrap_rejects = host_audio_flushes = 0;
    host_audio_pause_calls = 0; host_audio_pause_last = -1; host_audio_buffer_ms = 0;
    host_audio_crc = 0xffffffffu;
}
static int h_audio_open(int rate, int channels)
{
    if (rate <= 0 || channels < 1 || channels > 2) return -1;
    host_audio_rate = (unsigned)rate; host_audio_channels = (unsigned)channels;
    return 0;
}
static int h_audio_write(const short *pcm, int frames)
{
    if (frames < 0 || !host_audio_channels) return -1;
    if (!frames && !pcm) { host_audio_flushes++; return 0; }
    /* At 88,200 stereo frames the Browser's two-second circular buffer has
     * exactly one contiguous frame left. A real interpolating resampler
     * cannot consume that frame alone; require the wrapped neighbour. */
    if (host_audio_wrap_test && !host_audio_wrap_ok) {
        /* Retain one interpolation boundary on every ordinary call, exactly
         * like the real resampler. At the ring end a joined pair completes
         * the test; afterwards the sink returns to its usual accept-all mode
         * so the independent full-stream PCM CRC remains comparable. */
        if (frames < 2) {
            if (host_audio_frames % 88200u == 88199u) host_audio_wrap_rejects++;
            return 0;
        }
        if (host_audio_frames % 88200u == 88199u) host_audio_wrap_ok = 1;
        else frames--;
    }
    const unsigned char *p = (const unsigned char *)pcm;
    unsigned bytes = (unsigned)frames * host_audio_channels * 2;
    for (unsigned i = 0; i < bytes; i++) {
        host_audio_crc ^= p[i];
        for (int b = 0; b < 8; b++) host_audio_crc = (host_audio_crc >> 1) ^ (0xedb88320u & (unsigned)-(int)(host_audio_crc & 1));
    }
    host_audio_frames += (unsigned)frames;
    return frames;
}
static int h_audio_buffered_ms(void) { return host_audio_buffer_ms; }
static void h_audio_pause(int paused) { host_audio_pause_calls++; host_audio_pause_last = !!paused; }
static void h_audio_close(void) {}

static picoapi_t table = {
    .version = 20, .size = sizeof(picoapi_t),
    .putc = h_putc, .puts = h_puts, .malloc = h_malloc, .free = h_free,
    .rand = h_rand, .exit = h_exit, .ms = h_ms, .clock = h_clock,
    .audio_open = h_audio_open, .audio_write = h_audio_write,
    .audio_pause = h_audio_pause, .audio_close = h_audio_close,
    .audio_buffered_ms = h_audio_buffered_ms
};
picoapi_t *api = &table;

/* crt0.s supplies these two symbols in a real .pico program. */
void *memset(void *d, int c, size_t n)
{
    unsigned char *p = (unsigned char *)d; while (n--) *p++ = (unsigned char)c; return d;
}
void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *p = (unsigned char *)d; const unsigned char *q = (const unsigned char *)s;
    while (n--) *p++ = *q++; return d;
}
