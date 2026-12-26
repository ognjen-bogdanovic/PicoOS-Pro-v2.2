/* Round 6 host test: runs the real freestanding i386 media objects
 * (browser_media.o, browser_frag.o, edge264 SSE2/SSE4.2, libxaac) on an
 * x86-64 Linux host through a tiny syscall shim.  Not part of PicoOS.
 *
 *   r6_media_host prog FILE.mp4               progressive MP4
 *   r6_media_host dash V.mp4 VINIT A.mp4 AINIT  DASH video + audio
 *   r6_media_host frag FILE INIT                fragment index only
 */
#include "picoapp.h"
#include <stdint.h>
#include "browser_media.h"
#include "browser_frag.h"

static long sc1(long n, long a) { long r; __asm__ volatile("int $0x80" : "=a"(r) : "0"(n), "b"(a) : "memory"); return r; }
static long sc3(long n, long a, long b, long c) { long r; __asm__ volatile("int $0x80" : "=a"(r) : "0"(n), "b"(a), "c"(b), "d"(c) : "memory"); return r; }
static long sc6(long n, long a, long b, long c, long d, long e, long f)
{
    long r;
    __asm__ volatile("push %%ebp; mov %7, %%ebp; int $0x80; pop %%ebp"
                     : "=a"(r) : "0"(n), "b"(a), "c"(b), "d"(c), "S"(d), "D"(e), "m"(f) : "memory");
    return r;
}
static void out(const char *s) { unsigned n = 0; while (s[n]) n++; sc3(4, 1, (long)s, n); }
static void outn(long long v) { char b[24]; int i = 23; b[i] = 0; int neg = v < 0; if (neg) v = -v; do { b[--i] = '0' + v % 10; v /= 10; } while (v); if (neg) b[--i] = '-'; out(b + i); }

void *memset(void *d, int c, size_t n)
{
    unsigned char *p = d; unsigned v = (unsigned char)c; v |= v << 8; v |= v << 16;
    size_t w = n >> 2, r = n & 3;
    __asm__ volatile("cld; rep stosl" : "+D"(p), "+c"(w) : "a"(v) : "memory");
    __asm__ volatile("rep stosb" : "+D"(p), "+c"(r) : "a"(v) : "memory");
    return d;
}
void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *a = d; const unsigned char *b = s;
    size_t w = n >> 2, r = n & 3;
    __asm__ volatile("cld; rep movsl" : "+D"(a), "+S"(b), "+c"(w) : : "memory");
    __asm__ volatile("rep movsb" : "+D"(a), "+S"(b), "+c"(r) : : "memory");
    return d;
}

/* mmap-backed allocator: header holds the mapping size */
static void *h_malloc(size_t n)
{
    size_t total = (n + 16 + 4095) & ~4095u;
    long p = sc6(192, 0, (long)total, 3, 0x22, -1, 0);
    if (p < 0 && p > -4096) return 0;
    *(size_t *)p = total;
    return (char *)p + 16;
}
static void h_free(void *p) { if (p) { char *b = (char *)p - 16; sc3(91, (long)b, *(size_t *)b, 0); } }
static void h_putc(char c) { sc3(4, 2, (long)&c, 1); }
static void h_puts(const char *s) { unsigned n = 0; while (s[n]) n++; sc3(4, 2, (long)s, n); }
static void h_exit(int code) { sc1(1, code); for (;;) {} }
static u32 h_rand(void) { static u32 x = 1234567; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x; }
static u32 host_us(void)
{
    struct { int sec, nsec; } ts;
    sc3(265, 1, (long)&ts, 0);
    return (u32)ts.sec * 1000000u + (u32)ts.nsec / 1000u;
}
static u32 vclock;                     /* virtual milliseconds */
static u32 h_ms(void) { return vclock; }
static void h_clock(int *h, int *m, int *s, int *y, int *mo, int *d) { *h = 12; *m = 0; *s = 0; *y = 2026; *mo = 11; *d = 26; }
static unsigned audio_frames, audio_opens;
static int h_audio_open(int rate, int ch) { (void)rate; (void)ch; audio_opens++; return 0; }
static int h_audio_write(const short *pcm, int frames) { (void)pcm; if (frames > 0) audio_frames += frames; return frames; }
static int h_audio_buffered_ms(void) { return 300; }
static void h_audio_pause(int p) { (void)p; }
static void h_audio_close(void) {}
static void h_meminfo(pico_mem_t *m) { m->free_bytes = 512u << 20; m->total = 1024u << 20; }

static picoapi_t table = {
    .version = 38, .size = sizeof(picoapi_t),
    .putc = h_putc, .puts = h_puts, .malloc = h_malloc, .free = h_free,
    .rand = h_rand, .exit = h_exit, .ms = h_ms, .clock = h_clock,
    .audio_open = h_audio_open, .audio_write = h_audio_write,
    .audio_pause = h_audio_pause, .audio_close = h_audio_close,
    .audio_buffered_ms = h_audio_buffered_ms, .meminfo = h_meminfo,
};
picoapi_t *api = &table;

typedef struct { unsigned char *data; unsigned size; } file_t;
static int load(const char *path, file_t *f)
{
    long fd = sc3(5, (long)path, 0, 0);
    if (fd < 0) return -1;
    long size = sc3(19, fd, 0, 2); sc3(19, fd, 0, 0);
    f->data = h_malloc((size_t)size + 16); f->size = (unsigned)size;
    long got = 0;
    while (got < size) { long r = sc3(3, fd, (long)(f->data + got), size - got); if (r <= 0) return -1; got += r; }
    sc1(6, fd);
    return 0;
}
static int file_read(long long off, void *buf, size_t n, void *tok)
{
    file_t *f = tok;
    if (off < 0 || (unsigned long long)off + n > f->size) return 1;
    memcpy(buf, f->data + off, n);
    return 0;
}
static unsigned atou(const char *s) { unsigned v = 0; while (*s >= '0' && *s <= '9') v = v * 10 + (unsigned)(*s++ - '0'); return v; }

static unsigned *fb;
static void bench_render(browser_media_t *m, const char *what, int w, int h)
{
    u32 t0 = host_us();
    for (int i = 0; i < 20; i++) browser_media_render(m, fb, 1920, 0, 0, w, h);
    u32 dt = host_us() - t0;
    out("  render "); out(what); out(" "); outn(w); out("x"); outn(h); out(": ");
    outn(dt / 20); out(" us/frame\n");
}

/* Play `seconds` of virtual time in 4 ms steps; report decode capacity. */
static void play(browser_media_t *m, unsigned seconds, const char *label)
{
    browser_media_stats_t st0, st;
    browser_media_stats(m, &st0);
    u32 busy = 0, start = vclock;
    while (vclock - start < seconds * 1000u) {
        u32 t0 = host_us();
        browser_media_poll(m, vclock);
        busy += host_us() - t0;
        vclock += 4;
        if (browser_media_finished(m, vclock)) break;
    }
    browser_media_stats(m, &st);
    out(label); out(": pos "); outn(browser_media_position(m, vclock)); out(" ms, ");
    outn(st.width); out("x"); outn(st.height);
    out(", presented +"); outn(st.presented - st0.presented);
    out(", dropped +"); outn(st.dropped - st0.dropped);
    out(", catch-up seeks +"); outn(st.seeks - st0.seeks);
    out(", host CPU "); outn(busy / 1000); out(" ms for "); outn(vclock - start); out(" ms of video (");
    outn((long long)busy / 10 / (vclock - start)); out("% load), audio frames "); outn(audio_frames); out("\n");
    if (browser_media_status(m)) { out("  status: "); out(browser_media_status(m)); out("\n"); }
}

int main(int argc, char **argv);
int main(int argc, char **argv)
{
    char err[160]; err[0] = 0;
    fb = h_malloc(1920 * 1088 * 4);
    if (argc >= 4 && argv[1][0] == 'f') {
        file_t f; if (load(argv[2], &f)) { out("load failed\n"); return 1; }
        unsigned init = atou(argv[3]);
        if (argc >= 5) { unsigned fake = atou(argv[4]); unsigned char *nd = h_malloc(fake); memcpy(nd, f.data, f.size); f.data = nd; f.size = fake; }
        frag_track_t t;
        if (frag_init(&t, f.data, init, f.size, "vide") && frag_init(&t, f.data, init, f.size, "soun")) { out("frag_init failed\n"); return 1; }
        out("segments "); outn(t.nseg); out(", timescale "); outn(t.timescale); out(", total "); outn(t.total);
        out(", first seg @"); outn(t.seg[0].offset); out(" size "); outn(t.seg[0].size); out("\n");
        int n = 0; frag_sample_t s; int64_t dts; int r;
        while ((r = frag_peek(&t, file_read, &f, &s, &dts)) == 0 && n < 100000) {
            if (n < 3 || (s.sync && n < 400)) { out("  sample "); outn(n); out(" off "); outn(s.offset); out(" size "); outn(s.size); out(" dts "); outn(dts); out(" cts "); outn(s.cts); out(s.sync ? " SYNC\n" : "\n"); }
            frag_next(&t); n++;
        }
        out("samples read "); outn(n); out(", end code "); outn(r); out("\n");
        return 0;
    }
    browser_media_t *m = 0;
    file_t v, a;
    if (argc >= 3 && argv[1][0] == 'p') {
        if (load(argv[2], &v)) { out("load failed\n"); return 1; }
        m = browser_media_open_reader(file_read, &v, v.size, vclock, err, sizeof err);
    } else if (argc >= 6 && argv[1][0] == 'd') {
        if (load(argv[2], &v) || load(argv[4], &a)) { out("load failed\n"); return 1; }
        m = browser_media_open_dash(file_read, &v, v.size, atou(argv[3]), file_read, &a, a.size, atou(argv[5]),
                                    vclock, err, sizeof err);
    } else { out("usage\n"); return 2; }
    if (!m) { out("open failed: "); out(err); out("\n"); return 1; }
    out("opened, duration "); outn(browser_media_duration(m)); out(" ms\n");
    play(m, 6, "play 0-6s");
    bench_render(m, "fit", 1920, 1080);
    {   /* dump the 1920x1080 render as a PPM for inspection */
        long fd = sc3(5, (long)"/tmp/r6_frame.ppm", 0x241, 0644);
        const char *hdr = "P6\n1920 1080\n255\n"; unsigned hl = 0; while (hdr[hl]) hl++;
        sc3(4, fd, (long)hdr, hl);
        static unsigned char row[1920 * 3];
        for (int yy = 0; yy < 1080; yy++) {
            for (int xx = 0; xx < 1920; xx++) { unsigned px = fb[yy * 1920 + xx]; row[xx*3] = px >> 16; row[xx*3+1] = px >> 8; row[xx*3+2] = px; }
            sc3(4, fd, (long)row, sizeof row);
        }
        sc1(6, fd);
    }
    bench_render(m, "fit", 854, 480);
    bench_render(m, "fit", 1280, 720);
    if (browser_media_seek(m, 20000, vclock)) out("SEEK FAILED\n");
    play(m, 5, "after seek to 20s");
    if (browser_media_seek(m, 3000, vclock)) out("SEEK FAILED\n");
    play(m, 3, "after seek back to 3s");
    play(m, 200, "to the end");
    out(browser_media_finished(m, vclock) ? "FINISHED\n" : "NOT FINISHED\n");
    { browser_media_stats_t st; browser_media_stats(m, &st); out("queued "); outn(st.queued); out(" buffering "); outn(st.buffering); out("\n"); }
    browser_media_close(m);
    return 0;
}
