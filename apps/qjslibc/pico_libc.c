/* pico_libc.c -- small freestanding C runtime for the PicoOS browser's
 * QuickJS engine.  It uses only the public application API; there is no
 * hosted libc, operating-system syscall layer, locale or thread dependency.
 * Mathematical functions are separate, MIT-licensed musl sources. */
#include "picoapp.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <errno.h>
#include <malloc.h>
#include <time.h>
#include <sys/time.h>
#include <fenv.h>
#include <math.h>

int errno;
struct PFILE { int console; };
static struct PFILE out_file = { 1 }, err_file = { 2 };
FILE *stdout = &out_file, *stderr = &err_file, *stdin = NULL;

/* ---------------------------------------------------------------- memory -- */
void *malloc(size_t n)
{
#ifdef PICO_MALLOC_TRACE
    extern void *host_malloc_caller;
    host_malloc_caller = __builtin_return_address(0); /* i386 leak test only */
#endif
    size_t *p = (size_t *)api->malloc(n + sizeof(size_t));
    if (!p) { errno = ENOMEM; return NULL; }
    *p = n;
    return p + 1;
}
void free(void *p) { if (p) api->free((size_t *)p - 1); }
size_t malloc_usable_size(void *p) { return p ? *((size_t *)p - 1) : 0; }
void *calloc(size_t n, size_t size)
{
    if (size && n > (size_t)-1 / size) { errno = ENOMEM; return NULL; }
    size_t total = n * size;
    void *p = malloc(total ? total : 1);
    if (p && total) memset(p, 0, total);
    return p;
}
void *realloc(void *p, size_t n)
{
    if (!p) return malloc(n);
    if (!n) { free(p); return NULL; }
    size_t old = malloc_usable_size(p);
    void *q = malloc(n);
    if (!q) return NULL;
    memcpy(q, p, old < n ? old : n);
    free(p);
    return q;
}
void *aligned_alloc(size_t alignment, size_t n)
{
    if (alignment < sizeof(void *) || (alignment & (alignment - 1)) != 0) {
        errno = EINVAL;
        return NULL;
    }
    if (n > (size_t)-1 - alignment - sizeof(void *)) {
        errno = ENOMEM;
        return NULL;
    }
    void *raw = malloc(n + alignment - 1 + sizeof(void *));
    if (!raw) return NULL;
    uintptr_t p = ((uintptr_t)raw + sizeof(void *) + alignment - 1) &
                  ~((uintptr_t)alignment - 1);
    ((void **)p)[-1] = raw;
    return (void *)p;
}
void aligned_free(void *p)
{
    if (p) free(((void **)p)[-1]);
}

/* ---------------------------------------------------------------- string -- */
void *memmove(void *d, const void *s, size_t n)
{
    unsigned char *dd = (unsigned char *)d;
    const unsigned char *ss = (const unsigned char *)s;
    if (dd == ss || !n) return d;
    if (dd < ss) {
        size_t words = n >> 2, rest = n & 3;   /* forward: rep movs is safe */
        __asm__ volatile("cld; rep movsl" : "+D"(dd), "+S"(ss), "+c"(words) : : "memory");
        __asm__ volatile("rep movsb" : "+D"(dd), "+S"(ss), "+c"(rest) : : "memory");
    }
    else { dd += n; ss += n; while (n--) *--dd = *--ss; }
    return d;
}
int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *p = (const unsigned char *)a, *q = (const unsigned char *)b;
    while (n--) { if (*p != *q) return *p - *q; p++; q++; }
    return 0;
}
void *memchr(const void *s, int c, size_t n)
{
    const unsigned char *p = (const unsigned char *)s;
    while (n--) { if (*p == (unsigned char)c) return (void *)p; p++; }
    return NULL;
}
size_t strlen(const char *s) { const char *p = s; while (*p) p++; return (size_t)(p - s); }
char *strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) {} return r; }
char *strncpy(char *d, const char *s, size_t n)
{
    char *r = d;
    while (n && *s) { *d++ = *s++; n--; }
    while (n--) *d++ = 0;
    return r;
}
char *strcat(char *d, const char *s) { strcpy(d + strlen(d), s); return d; }
char *strncat(char *d, const char *s, size_t n)
{
    char *p = d + strlen(d);
    while (n-- && *s) *p++ = *s++;
    *p = 0; return d;
}
int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}
int strncmp(const char *a, const char *b, size_t n)
{
    if (!n) return 0;
    while (--n && *a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}
char *strchr(const char *s, int c)
{
    while (*s != (char)c) { if (!*s) return NULL; s++; }
    return (char *)s;
}
char *strrchr(const char *s, int c)
{
    const char *last = NULL;
    do { if (*s == (char)c) last = s; } while (*s++);
    return (char *)last;
}
char *strstr(const char *h, const char *n)
{
    size_t len = strlen(n);
    if (!len) return (char *)h;
    for (; *h; h++) if (*h == *n && !strncmp(h, n, len)) return (char *)h;
    return NULL;
}
char *strdup(const char *s)
{
    size_t n = strlen(s) + 1; char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n); return p;
}
size_t strspn(const char *s, const char *acc)
{
    size_t n = 0; while (s[n] && strchr(acc, s[n])) n++; return n;
}
size_t strcspn(const char *s, const char *rej)
{
    size_t n = 0; while (s[n] && !strchr(rej, s[n])) n++; return n;
}
char *strerror(int e)
{
    switch (e) {
    case 0: return "No error"; case ENOMEM: return "Out of memory";
    case EINVAL: return "Invalid argument"; case ERANGE: return "Result out of range";
    default: return "PicoOS runtime error";
    }
}
int strcasecmp(const char *a, const char *b)
{
    while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}
int strncasecmp(const char *a, const char *b, size_t n)
{
    if (!n) return 0;
    while (--n && *a && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

/* ----------------------------------------------------------------- ctype -- */
int isalpha(int c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
int isdigit(int c) { return c >= '0' && c <= '9'; }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int isspace(int c) { return c == ' ' || (c >= 9 && c <= 13); }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isprint(int c) { return c >= 32 && c < 127; }
int isgraph(int c) { return c > 32 && c < 127; }
int iscntrl(int c) { return (c >= 0 && c < 32) || c == 127; }
int ispunct(int c) { return isgraph(c) && !isalnum(c); }
int toupper(int c) { return islower(c) ? c - 32 : c; }
int tolower(int c) { return isupper(c) ? c + 32 : c; }

/* -------------------------------------------------------------- numbers --- */
static int digit_value(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return 99;
}
unsigned long long strtoull(const char *s, char **end, int base)
{
    while (isspace((unsigned char)*s)) s++;
    int neg = 0;
    if (*s == '+' || *s == '-') { neg = *s == '-'; s++; }
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
    else if (base == 0) base = s[0] == '0' ? 8 : 10;
    if (base < 2 || base > 36) { if (end) *end = (char *)s; return 0; }
    const char *start = s;
    unsigned long long v = 0;
    for (;;) {
        int d = digit_value((unsigned char)*s);
        if (d >= base) break;
        unsigned long long nv = v * (unsigned)base + (unsigned)d;
        if (nv < v) errno = ERANGE;
        v = nv; s++;
    }
    if (end) *end = (char *)(s == start ? start : s);
    return neg ? (unsigned long long)(-(long long)v) : v;
}
long long strtoll(const char *s, char **end, int base) { return (long long)strtoull(s, end, base); }
unsigned long strtoul(const char *s, char **end, int base) { return (unsigned long)strtoull(s, end, base); }
long strtol(const char *s, char **end, int base) { return (long)strtoll(s, end, base); }
int atoi(const char *s) { return (int)strtol(s, NULL, 10); }
long atol(const char *s) { return strtol(s, NULL, 10); }
double strtod(const char *s, char **end)
{
    while (isspace((unsigned char)*s)) s++;
    const char *start = s;
    int neg = 0; if (*s == '+' || *s == '-') { neg = *s == '-'; s++; }
    double v = 0; int any = 0;
    while (isdigit((unsigned char)*s)) { any = 1; v = v * 10.0 + (*s++ - '0'); }
    if (*s == '.') {
        double place = 0.1; s++;
        while (isdigit((unsigned char)*s)) { any = 1; v += (*s++ - '0') * place; place *= 0.1; }
    }
    if (any && (*s == 'e' || *s == 'E')) {
        const char *ep = s++; int eneg = 0;
        if (*s == '+' || *s == '-') { eneg = *s == '-'; s++; }
        if (isdigit((unsigned char)*s)) {
            int e = 0; while (isdigit((unsigned char)*s)) { if (e < 10000) e = e * 10 + (*s - '0'); s++; }
            double scale = 1.0; for (int i = 0; i < e && i < 400; i++) scale *= 10.0;
            v = eneg ? v / scale : v * scale;
        } else s = ep;
    }
    if (end) *end = (char *)(any ? s : start);
    return neg ? -v : v;
}
double atof(const char *s) { return strtod(s, NULL); }
int abs(int x) { return x < 0 ? -x : x; }
long labs(long x) { return x < 0 ? -x : x; }
int rand(void) { return (int)(api->rand() & 0x7fffffffu); }
void srand(unsigned seed) { (void)seed; }

/* A compact heapsort keeps QuickJS's array sorting O(n log n). */
static void bytes_swap(unsigned char *a, unsigned char *b, size_t n)
{
    while (n--) { unsigned char t = *a; *a++ = *b; *b++ = t; }
}
static void heap_sift(unsigned char *base, size_t root, size_t count, size_t size,
                      int (*cmp)(const void *, const void *))
{
    for (;;) {
        size_t child = root * 2 + 1;
        if (child >= count) return;
        if (child + 1 < count && cmp(base + child * size, base + (child + 1) * size) < 0) child++;
        if (cmp(base + root * size, base + child * size) >= 0) return;
        bytes_swap(base + root * size, base + child * size, size);
        root = child;
    }
}
void qsort(void *ptr, size_t n, size_t size, int (*cmp)(const void *, const void *))
{
    unsigned char *base = (unsigned char *)ptr;
    if (!base || n < 2 || !size) return;
    for (size_t i = n / 2; i-- > 0;) heap_sift(base, i, n, size, cmp);
    for (size_t end = n; end-- > 1;) {
        bytes_swap(base, base + end * size, size);
        heap_sift(base, 0, end, size, cmp);
    }
}

/* --------------------------------------------------------------- printf --- */
typedef struct { char *buf; size_t cap, len; int bounded; } emit_t;
static void emit_ch(emit_t *e, char c)
{
    if (!e->bounded || (e->cap && e->len + 1 < e->cap)) e->buf[e->len] = c;
    e->len++;
}
static void emit_pad(emit_t *e, char c, int n) { while (n-- > 0) emit_ch(e, c); }
static int u64_text(unsigned long long v, int base, int upper, char *tmp)
{
    const char *dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    int n = 0; do { tmp[n++] = dig[v % (unsigned)base]; v /= (unsigned)base; } while (v);
    return n;
}
static int pico_vformat(emit_t *e, const char *f, va_list ap)
{
    while (*f) {
        if (*f != '%') { emit_ch(e, *f++); continue; }
        f++;
        int left = 0, plus = 0, space = 0, zero = 0, alt = 0;
        for (;; f++) {
            if (*f == '-') left = 1; else if (*f == '+') plus = 1;
            else if (*f == ' ') space = 1; else if (*f == '0') zero = 1;
            else if (*f == '#') alt = 1; else break;
        }
        int width = -1, prec = -1;
        if (*f == '*') { width = va_arg(ap, int); f++; if (width < 0) { left = 1; width = -width; } }
        else { while (isdigit((unsigned char)*f)) { if (width < 0) width = 0; width = width * 10 + (*f++ - '0'); } }
        if (*f == '.') {
            f++; prec = 0;
            if (*f == '*') { prec = va_arg(ap, int); f++; }
            else while (isdigit((unsigned char)*f)) prec = prec * 10 + (*f++ - '0');
        }
        int len_ll = 0, len_l = 0, len_z = 0, len_j = 0;
        if (*f == 'h') { f++; if (*f == 'h') f++; }
        else if (*f == 'l') { f++; len_l = 1; if (*f == 'l') { f++; len_ll = 1; } }
        else if (*f == 'z') { f++; len_z = 1; }
        else if (*f == 'j') { f++; len_j = 1; }
        else if (*f == 't' || *f == 'L') f++;
        int spec = *f ? *f++ : 0;
        char tmp[32]; int n = 0;
        if (spec == 'd' || spec == 'i' || spec == 'u' || spec == 'o' || spec == 'x' || spec == 'X') {
            int sign = spec == 'd' || spec == 'i';
            unsigned long long uv;
            int neg = 0;
            if (sign) {
                long long sv;
                if (len_ll || len_j) sv = va_arg(ap, long long);
                else if (len_l) sv = va_arg(ap, long);
                else if (len_z) sv = (long)va_arg(ap, size_t);
                else sv = va_arg(ap, int);
                neg = sv < 0; uv = neg ? (unsigned long long)(-(sv + 1)) + 1 : (unsigned long long)sv;
            } else {
                if (len_ll || len_j) uv = va_arg(ap, unsigned long long);
                else if (len_l) uv = va_arg(ap, unsigned long);
                else if (len_z) uv = va_arg(ap, size_t);
                else uv = va_arg(ap, unsigned);
            }
            int base = spec == 'o' ? 8 : (spec == 'x' || spec == 'X' ? 16 : 10);
            n = u64_text(uv, base, spec == 'X', tmp);
            int digits = prec > n ? prec : n;
            int signch = sign ? (neg ? '-' : (plus ? '+' : (space ? ' ' : 0))) : 0;
            int prefix = alt && uv && base == 16 ? 2 : (alt && uv && base == 8 ? 1 : 0);
            int total = digits + prefix + (signch != 0);
            int pad = width > total ? width - total : 0;
            if (!left && !(zero && prec < 0)) emit_pad(e, ' ', pad);
            if (signch) emit_ch(e, (char)signch);
            if (prefix == 2) { emit_ch(e, '0'); emit_ch(e, spec == 'X' ? 'X' : 'x'); }
            if (!left && zero && prec < 0) emit_pad(e, '0', pad);
            if (prefix == 1) emit_ch(e, '0');
            emit_pad(e, '0', digits - n);
            for (int i = n; i-- > 0;) emit_ch(e, tmp[i]);
            if (left) emit_pad(e, ' ', pad);
            continue;
        }
        if (spec == 's') {
            const char *s = va_arg(ap, const char *); if (!s) s = "(null)";
            size_t sl = strlen(s); if (prec >= 0 && (size_t)prec < sl) sl = (size_t)prec;
            int pad = width > (int)sl ? width - (int)sl : 0;
            if (!left) emit_pad(e, ' ', pad);
            for (size_t i = 0; i < sl; i++) emit_ch(e, s[i]);
            if (left) emit_pad(e, ' ', pad);
            continue;
        }
        if (spec == 'c') {
            char c = (char)va_arg(ap, int); int pad = width > 1 ? width - 1 : 0;
            if (!left) emit_pad(e, ' ', pad); emit_ch(e, c); if (left) emit_pad(e, ' ', pad); continue;
        }
        if (spec == 'p') {
            uintptr_t p = (uintptr_t)va_arg(ap, void *); n = u64_text(p, 16, 0, tmp);
            emit_ch(e, '0'); emit_ch(e, 'x'); for (int i = n; i-- > 0;) emit_ch(e, tmp[i]); continue;
        }
        if (spec == 'f' || spec == 'F' || spec == 'e' || spec == 'E' || spec == 'g' || spec == 'G') {
            double v = va_arg(ap, double); if (prec < 0 || prec > 12) prec = 6;
            if (isnan(v)) { for (const char *p = "nan"; *p; p++) emit_ch(e, *p); continue; }
            int neg = signbit(v); if (neg) v = -v;
            if (isinf(v)) { if (neg) emit_ch(e, '-'); for (const char *p = "inf"; *p; p++) emit_ch(e, *p); continue; }
            if (neg) emit_ch(e, '-');
            /* Only diagnostics use libc floating formats; JS number conversion
             * is performed by QuickJS's own correctly-rounded dtoa. */
            if (v > 1e18) { for (const char *p = "1e+18"; *p; p++) emit_ch(e, *p); continue; }
            unsigned long long ip = (unsigned long long)v;
            double frac = v - (double)ip;
            n = u64_text(ip, 10, 0, tmp); for (int i = n; i-- > 0;) emit_ch(e, tmp[i]);
            if (prec) {
                emit_ch(e, '.');
                for (int i = 0; i < prec; i++) { frac *= 10.0; int d = (int)frac; emit_ch(e, (char)('0' + d)); frac -= d; }
            }
            continue;
        }
        if (spec == 'n') { int *p = va_arg(ap, int *); if (p) *p = (int)e->len; continue; }
        if (spec == '%') { emit_ch(e, '%'); continue; }
        if (!spec) break;
        emit_ch(e, '%'); emit_ch(e, (char)spec);
    }
    return (int)e->len;
}
int vsnprintf(char *s, size_t n, const char *fmt, va_list ap)
{
    emit_t e = { s, n, 0, 1 }; int len = pico_vformat(&e, fmt, ap);
    if (n) s[e.len < n ? e.len : n - 1] = 0;
    return len;
}
int snprintf(char *s, size_t n, const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt); int r = vsnprintf(s, n, fmt, ap); va_end(ap); return r;
}
int vsprintf(char *s, const char *fmt, va_list ap)
{
    emit_t e = { s, 0, 0, 0 }; int len = pico_vformat(&e, fmt, ap); s[len] = 0; return len;
}
int sprintf(char *s, const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt); int r = vsprintf(s, fmt, ap); va_end(ap); return r;
}
int vfprintf(FILE *f, const char *fmt, va_list ap)
{
    (void)f; char buf[1024]; int n = vsnprintf(buf, sizeof buf, fmt, ap); api->puts(buf); return n;
}
int fprintf(FILE *f, const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt); int n = vfprintf(f, fmt, ap); va_end(ap); return n;
}
int printf(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt); int n = vfprintf(stdout, fmt, ap); va_end(ap); return n;
}
int fputc(int c, FILE *f) { (void)f; api->putc((char)c); return (unsigned char)c; }
int putc(int c, FILE *f) { return fputc(c, f); }
int putchar(int c) { return fputc(c, stdout); }
int fputs(const char *s, FILE *f) { (void)f; api->puts(s); return (int)strlen(s); }
int puts(const char *s) { api->puts(s); api->puts("\n"); return (int)strlen(s) + 1; }
size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *f)
{
    (void)f; const char *s = (const char *)ptr; size_t total = size * nmemb;
    for (size_t i = 0; i < total; i++) api->putc(s[i]); return nmemb;
}
int fflush(FILE *f) { (void)f; return 0; }

/* ------------------------------------------------------------------ time -- */
static long long days_from_civil(int y, unsigned m, unsigned d)
{
    y -= m <= 2; int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? (unsigned)-3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (long long)era * 146097 + (long long)doe - 719468;
}
static void civil_from_days(long long z, int *y, unsigned *m, unsigned *d)
{
    z += 719468; long long era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int yy = (int)yoe + (int)era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp + (mp < 10 ? 3 : (unsigned)-9);
    yy += *m <= 2; *y = yy;
}
int clock_gettime(int clock_id, struct timespec *out)
{
    (void)clock_id;
    if (!out) return -1;
    u32 ms = api->ms();
    out->tv_sec = (time_t)(ms / 1000u);
    out->tv_nsec = (long)((ms % 1000u) * 1000000u);
    return 0;
}
int gettimeofday(struct timeval *tv, void *tz)
{
    (void)tz; if (!tv) return -1;
    int hour, min, sec, year, month, day;
    api->clock(&hour, &min, &sec, &year, &month, &day);
    long long days = days_from_civil(year, (unsigned)month, (unsigned)day);
    tv->tv_sec = (time_t)(days * 86400 + hour * 3600 + min * 60 + sec);
    tv->tv_usec = (suseconds_t)((api->ms() % 1000u) * 1000u);
    return 0;
}
time_t time(time_t *out)
{
    struct timeval tv; gettimeofday(&tv, NULL); if (out) *out = tv.tv_sec; return tv.tv_sec;
}
struct tm *gmtime_r(const time_t *t, struct tm *out)
{
    if (!t || !out) return NULL;
    long long sec = *t, days = sec / 86400, rem = sec % 86400;
    if (rem < 0) { rem += 86400; days--; }
    int y; unsigned m, d; civil_from_days(days, &y, &m, &d);
    out->tm_year = y - 1900; out->tm_mon = (int)m - 1; out->tm_mday = (int)d;
    out->tm_hour = (int)(rem / 3600); out->tm_min = (int)((rem / 60) % 60); out->tm_sec = (int)(rem % 60);
    long long wd = (days + 4) % 7; if (wd < 0) wd += 7; out->tm_wday = (int)wd;
    out->tm_yday = (int)(days - days_from_civil(y, 1, 1)); out->tm_isdst = 0;
    out->tm_gmtoff = 0;
    return out;
}
struct tm *localtime_r(const time_t *t, struct tm *out) { return gmtime_r(t, out); }
struct tm *gmtime(const time_t *t) { static struct tm tm; return gmtime_r(t, &tm); }
struct tm *localtime(const time_t *t) { static struct tm tm; return localtime_r(t, &tm); }
time_t mktime(struct tm *tm)
{
    if (!tm) return (time_t)-1;
    int y = tm->tm_year + 1900, m = tm->tm_mon + 1;
    while (m < 1) { m += 12; y--; } while (m > 12) { m -= 12; y++; }
    return (time_t)(days_from_civil(y, (unsigned)m, (unsigned)tm->tm_mday) * 86400 +
                    tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec);
}

/* --------------------------------------------------------------- process -- */
void exit(int code) { api->exit(code); for (;;) {} }
void abort(void) { api->puts("QuickJS runtime aborted\n"); api->exit(1); for (;;) {} }
int atexit(void (*fn)(void)) { (void)fn; return 0; }
char *getenv(const char *name) { (void)name; return NULL; }
int system(const char *cmd) { (void)cmd; return -1; }
int fegetround(void) { return FE_TONEAREST; }
int fesetround(int mode) { return mode == FE_TONEAREST ? 0 : -1; }
long lrint(double x)
{
    long out;
    __asm__ volatile ("fistpl %0" : "=m" (out) : "t" (x) : "st");
    return out;
}
long double sqrtl(long double x)
{
    __asm__ volatile ("fsqrt" : "=t" (x) : "0" (x));
    return x;
}
