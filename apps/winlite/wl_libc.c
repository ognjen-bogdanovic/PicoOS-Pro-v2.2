/* wl_libc.c -- the C library pieces WinLite itself and its msvcrt are made
 * of: strings, a printf and scanf engine, x87 maths, the tracked heap and
 * the few lines of assembly for stacks, jumps and the FS register. */
#include "wl.h"

/* ---------------------------------------------------------- strings -- */
void *wl_memmove(void *d, const void *s, size_t n)
{
    u8 *a = d; const u8 *b = s;
    if (a == b || !n) return d;
    if (a < b) { while (n--) *a++ = *b++; }
    else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
int wl_memcmp(const void *x, const void *y, size_t n)
{
    const u8 *a = x, *b = y;
    for (; n; n--, a++, b++) if (*a != *b) return *a - *b;
    return 0;
}
size_t wl_strlen(const char *s) { size_t n = 0; if (!s) return 0; while (s[n]) n++; return n; }
char *wl_strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) ; return r; }
char *wl_strncpy0(char *d, const char *s, size_t n)
{
    size_t i = 0;
    if (!n) return d;
    if (s) for (; i + 1 < n && s[i]; i++) d[i] = s[i];
    d[i] = 0;
    return d;
}
char *wl_strcat(char *d, const char *s) { wl_strcpy(d + wl_strlen(d), s); return d; }
int wl_strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (u8)*a - (u8)*b;
}
int wl_strncmp(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++) { if (*a != *b) return (u8)*a - (u8)*b; if (!*a) return 0; }
    return 0;
}
int wl_tolower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
int wl_toupper(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }
int wl_isspace(int c) { return c == ' ' || (c >= 9 && c <= 13); }
int wl_isdigit(int c) { return c >= '0' && c <= '9'; }
int wl_isalpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
int wl_isalnum(int c) { return wl_isalpha(c) || wl_isdigit(c); }
int wl_stricmp(const char *a, const char *b)
{
    while (*a && wl_tolower((u8)*a) == wl_tolower((u8)*b)) { a++; b++; }
    return wl_tolower((u8)*a) - wl_tolower((u8)*b);
}
int wl_strnicmp(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++) {
        int x = wl_tolower((u8)*a), y = wl_tolower((u8)*b);
        if (x != y) return x - y;
        if (!x) return 0;
    }
    return 0;
}
char *wl_strchr(const char *s, int c)
{
    for (;; s++) { if (*s == (char)c) return (char *)s; if (!*s) return 0; }
}
char *wl_strrchr(const char *s, int c)
{
    const char *r = 0;
    for (;; s++) { if (*s == (char)c) r = s; if (!*s) return (char *)r; }
}
char *wl_strstr(const char *h, const char *n)
{
    size_t l = wl_strlen(n);
    if (!l) return (char *)h;
    for (; *h; h++) if (!wl_strncmp(h, n, l)) return (char *)h;
    return 0;
}
char *wl_strdup(const char *s)
{
    if (!s) return 0;
    char *d = wl_alloc((u32)wl_strlen(s) + 1);
    if (d) wl_strcpy(d, s);
    return d;
}

static int digval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return 99;
}
static u64 parse_u64(const char *s, char **end, int base, int *neg)
{
    const char *p = s; u64 v = 0; int any = 0;
    while (wl_isspace((u8)*p)) p++;
    *neg = 0;
    if (*p == '-') { *neg = 1; p++; } else if (*p == '+') p++;
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && digval((u8)p[2]) < 16) { p += 2; base = 16; }
    else if (base == 0 && p[0] == '0') base = 8;
    else if (base == 0) base = 10;
    while (digval((u8)*p) < base) { v = v * (u32)base + (u32)digval((u8)*p); p++; any = 1; }
    if (end) *end = (char *)(any ? p : s);
    return v;
}
long wl_strtol(const char *s, char **end, int base)
{
    int neg; u64 v = parse_u64(s, end, base, &neg);
    if (!neg && v > 0x7FFFFFFFull) return 0x7FFFFFFF;
    if (neg && v > 0x80000000ull) return (long)0x80000000u;
    return neg ? -(long)v : (long)v;
}
unsigned long wl_strtoul(const char *s, char **end, int base)
{
    int neg; u64 v = parse_u64(s, end, base, &neg);
    if (v > 0xFFFFFFFFull) return 0xFFFFFFFFu;
    return neg ? (unsigned long)-(long)v : (unsigned long)v;
}
s64 wl_strtoll(const char *s, char **end, int base)
{
    int neg; u64 v = parse_u64(s, end, base, &neg);
    return neg ? -(s64)v : (s64)v;
}
static double pow10i(int e)
{
    double r = 1, b = 10;
    int n = e < 0 ? -e : e;
    while (n) { if (n & 1) r *= b; b *= b; n >>= 1; }
    return e < 0 ? 1 / r : r;
}
double wl_strtod(const char *s, char **end)
{
    const char *p = s; double v = 0; int neg = 0, any = 0, e = 0;
    while (wl_isspace((u8)*p)) p++;
    if (*p == '-') { neg = 1; p++; } else if (*p == '+') p++;
    if (!wl_strnicmp(p, "inf", 3)) { if (end) *end = (char *)p + 3; v = 1e308 * 10; return neg ? -v : v; }
    if (!wl_strnicmp(p, "nan", 3)) { if (end) *end = (char *)p + 3; v = 0; return v / v; }
    while (wl_isdigit((u8)*p)) { v = v * 10 + (*p++ - '0'); any = 1; }
    if (*p == '.') { p++; while (wl_isdigit((u8)*p)) { v = v * 10 + (*p++ - '0'); e--; any = 1; } }
    if (any && (*p == 'e' || *p == 'E')) {
        const char *q = p + 1; int en = 0, es = 1;
        if (*q == '-') { es = -1; q++; } else if (*q == '+') q++;
        if (wl_isdigit((u8)*q)) { while (wl_isdigit((u8)*q)) en = en * 10 + (*q++ - '0'); e += es * en; p = q; }
    }
    if (end) *end = (char *)(any ? p : s);
    v *= pow10i(e);
    return neg ? -v : v;
}

size_t wl_wcslen(const WCHAR *s) { size_t n = 0; if (!s) return 0; while (s[n]) n++; return n; }
int wl_w2a(const WCHAR *w, int wn, char *a, int max)
{
    int i = 0;
    if (wn < 0) wn = (int)wl_wcslen(w) + 1;
    for (; i < wn; i++) {
        if (a && i >= max) break;
        WCHAR c = w[i];
        if (a) a[i] = c < 256 ? (char)c : '?';
    }
    return i;
}
int wl_a2w(const char *a, int an, WCHAR *w, int max)
{
    int i = 0;
    if (an < 0) an = (int)wl_strlen(a) + 1;
    for (; i < an; i++) {
        if (w && i >= max) break;
        if (w) w[i] = (u8)a[i];
    }
    return i;
}
char *wl_w2a_dup(const WCHAR *w)
{
    if (!w) return 0;
    int n = (int)wl_wcslen(w) + 1;
    char *a = wl_alloc((u32)n);
    if (a) wl_w2a(w, n, a, n);
    return a;
}
WCHAR *wl_a2w_dup(const char *a)
{
    if (!a) return 0;
    int n = (int)wl_strlen(a) + 1;
    WCHAR *w = wl_alloc((u32)n * 2);
    if (w) wl_a2w(a, n, w, n);
    return w;
}

/* ------------------------------------------------------------ maths -- */
double wl_sqrt(double x) { double r; __asm__("fsqrt" : "=t"(r) : "0"(x)); return r; }
double wl_fabs(double x) { double r; __asm__("fabs" : "=t"(r) : "0"(x)); return r; }
static double rnd_mode(double x, u16 mode)
{
    u16 old, cw; double r;
    __asm__ volatile("fnstcw %0" : "=m"(old));
    cw = (u16)((old & ~0x0C00) | mode);
    __asm__ volatile("fldcw %0" :: "m"(cw));
    __asm__ volatile("frndint" : "=t"(r) : "0"(x));
    __asm__ volatile("fldcw %0" :: "m"(old));
    return r;
}
double wl_floor(double x) { return rnd_mode(x, 0x0400); }
double wl_ceil(double x)  { return rnd_mode(x, 0x0800); }
static double exp2_(double x)        /* 2^x for any x */
{
    double i = rnd_mode(x, 0), f = x - i, r;
    __asm__("f2xm1" : "=t"(r) : "0"(f));
    r += 1;
    __asm__("fscale" : "=t"(r) : "0"(r), "u"(i));
    return r;
}
double wl_log(double x)
{
    double r;
    __asm__("fldln2; fxch; fyl2x" : "=t"(r) : "0"(x) : "st(1)");
    return r;
}
double wl_exp(double x) { return exp2_(x * 1.4426950408889634); }
double wl_pow(double x, double y)
{
    if (y == 0) return 1;
    if (x == 0) return 0;
    if (x < 0) {
        double yi = wl_floor(y);
        if (yi != y) return 0.0 / 0.0;
        double r = exp2_(y * (wl_log(-x) * 1.4426950408889634));
        long long n = (long long)yi;
        return (n & 1) ? -r : r;
    }
    return exp2_(y * (wl_log(x) * 1.4426950408889634));
}
double wl_fmod(double x, double y)
{
    double r;
    __asm__("1: fprem; fnstsw %%ax; sahf; jp 1b" : "=t"(r) : "0"(x), "u"(y) : "ax", "cc");
    return r;
}
double wl_sin(double x) { double r; __asm__("fsin" : "=t"(r) : "0"(wl_fmod(x, 6.283185307179586))); return r; }
double wl_cos(double x) { double r; __asm__("fcos" : "=t"(r) : "0"(wl_fmod(x, 6.283185307179586))); return r; }
double wl_tan(double x) { double r; __asm__("fptan; fstp %%st(0)" : "=t"(r) : "0"(wl_fmod(x, 6.283185307179586))); return r; }
double wl_atan2(double y, double x)
{
    double r;
    __asm__("fpatan" : "=t"(r) : "0"(x), "u"(y) : "st(1)");
    return r;
}

/* ----------------------------------------------------------- printf -- */
typedef struct { char *b; size_t n, at; } sbuf_t;
static void sb_out(void *c, int ch)
{
    sbuf_t *s = c;
    if (s->at + 1 < s->n) s->b[s->at] = (char)ch;
    s->at++;
}

/* emit one converted field with padding */
static int field(wl_out_fn out, void *ctx, const char *pre, const char *body, int blen,
                 int width, int left, int zero)
{
    int plen = (int)wl_strlen(pre), pad = width - plen - blen, n = 0;
    if (pad < 0) pad = 0;
    if (!left && !zero) for (int i = 0; i < pad; i++, n++) out(ctx, ' ');
    for (int i = 0; i < plen; i++, n++) out(ctx, pre[i]);
    if (!left && zero) for (int i = 0; i < pad; i++, n++) out(ctx, '0');
    for (int i = 0; i < blen; i++, n++) out(ctx, (u8)body[i]);
    if (left) for (int i = 0; i < pad; i++, n++) out(ctx, ' ');
    return n;
}

static int fmt_double(char *o, double v, int prec, int conv, int alt)
{
    int n = 0, up = conv >= 'A' && conv <= 'Z';
    int c = conv | 32;
    if (v != v) { wl_strcpy(o, up ? "NAN" : "nan"); return 3; }
    if (v > 1.7976931348623157e308 || v < -1.7976931348623157e308) { wl_strcpy(o, up ? "INF" : "inf"); return 3; }
    if (prec < 0) prec = 6;
    if (prec > 17) prec = 17;
    int exp10 = 0;
    double a = v < 0 ? -v : v;
    if (a != 0) {
        while (a >= 10) { a /= 10; exp10++; }
        while (a < 1) { a *= 10; exp10--; }
    }
    if (c == 'g') {
        int P = prec ? prec : 1;
        /* rounding can push e.g. 9.9999 to 10 -- recompute after rounding */
        double r = a + 0.5 * pow10i(-(P - 1));
        int e2 = exp10; if (r >= 10) e2++;
        if (e2 < -4 || e2 >= P) { c = 'e'; prec = P - 1; }
        else { c = 'f'; prec = P - 1 - e2; }
        int len = fmt_double(o, v, prec, up ? c - 32 : c, alt);
        if (!alt && wl_strchr(o, '.')) {         /* strip trailing zeros */
            char *e = wl_strchr(o, 'e'); if (!e) e = wl_strchr(o, 'E');
            char tail[16] = ""; if (e) { wl_strcpy(tail, e); *e = 0; }
            int l = (int)wl_strlen(o);
            while (l > 0 && o[l - 1] == '0') o[--l] = 0;
            if (l > 0 && o[l - 1] == '.') o[--l] = 0;
            wl_strcat(o, tail);
            len = (int)wl_strlen(o);
        }
        return len;
    }
    if (c == 'e') {
        double m = v < 0 ? -v : v;
        if (m != 0) m = a;                           /* mantissa in [1,10) */
        u64 scale = (u64)pow10i(prec);
        u64 q = (u64)(m * (double)scale + 0.5);
        if (q >= 10 * scale) { q /= 10; exp10++; }
        if (v < 0) o[n++] = '-';
        u64 ip = q / scale, fp = q % scale;
        o[n++] = (char)('0' + (int)ip);
        if (prec || alt) o[n++] = '.';
        for (int i = prec - 1; i >= 0; i--) { o[n + i] = (char)('0' + (int)(fp % 10)); fp /= 10; }
        n += prec;
        o[n++] = up ? 'E' : 'e';
        o[n++] = exp10 < 0 ? '-' : '+';
        int ex = exp10 < 0 ? -exp10 : exp10;
        if (ex >= 100) o[n++] = (char)('0' + ex / 100);
        o[n++] = (char)('0' + ex / 10 % 10);
        o[n++] = (char)('0' + ex % 10);
        o[n] = 0;
        return n;
    }
    /* 'f' */
    a = v < 0 ? -v : v;
    if (a >= 1e18) return fmt_double(o, v, prec, up ? 'E' : 'e', alt);
    double scale = pow10i(prec);
    double whole = wl_floor(a);
    double frac = a - whole;
    u64 ip = (u64)whole, fp = (u64)(frac * scale + 0.5);
    if ((double)fp >= scale) { fp = 0; ip++; }
    if (v < 0) o[n++] = '-';
    char t[24]; int tl = 0;
    do { t[tl++] = (char)('0' + (int)(ip % 10)); ip /= 10; } while (ip);
    while (tl) o[n++] = t[--tl];
    if (prec || alt) o[n++] = '.';
    for (int i = prec - 1; i >= 0; i--) { o[n + i] = (char)('0' + (int)(fp % 10)); fp /= 10; }
    n += prec;
    o[n] = 0;
    return n;
}

#define FCH(i) (wide ? (int)((const WCHAR *)fmt)[i] : (int)(u8)((const char *)fmt)[i])
int wl_vformat(wl_out_fn out, void *ctx, const void *fmt, char *ap, int wide)
{
    int total = 0, i = 0;
    for (;;) {
        int c = FCH(i++);
        if (!c) break;
        if (c != '%') { out(ctx, c); total++; continue; }
        int left = 0, zero = 0, plus = 0, space = 0, alt = 0, width = 0, prec = -1, lng = 0, hshort = 0, wide_arg = wide;
        for (;; i++) {
            c = FCH(i);
            if (c == '-') left = 1; else if (c == '0') zero = 1; else if (c == '+') plus = 1;
            else if (c == ' ') space = 1; else if (c == '#') alt = 1; else break;
        }
        if (FCH(i) == '*') { width = *(int *)ap; ap += 4; i++; if (width < 0) { left = 1; width = -width; } }
        else while (FCH(i) >= '0' && FCH(i) <= '9') width = width * 10 + FCH(i++) - '0';
        if (FCH(i) == '.') {
            i++; prec = 0;
            if (FCH(i) == '*') { prec = *(int *)ap; ap += 4; i++; }
            else while (FCH(i) >= '0' && FCH(i) <= '9') prec = prec * 10 + FCH(i++) - '0';
        }
        for (;;) {
            c = FCH(i);
            if (c == 'l') { lng++; wide_arg = 1; i++; }
            else if (c == 'h') { hshort++; wide_arg = 0; i++; }
            else if (c == 'L' || c == 'q' || c == 'j') { lng = 2; i++; }
            else if (c == 'z' || c == 't') i++;
            else if (c == 'w') { wide_arg = 1; i++; }
            else if (c == 'I' && FCH(i + 1) == '6' && FCH(i + 2) == '4') { lng = 2; i += 3; }
            else if (c == 'I' && FCH(i + 1) == '3' && FCH(i + 2) == '2') { i += 3; }
            else if (c == 'I') i++;
            else break;
        }
        c = FCH(i++);
        if (!c) break;
        char buf[64], pre[4] = ""; int blen = 0;
        switch (c) {
        case 'd': case 'i': {
            s64 v;
            if (lng >= 2) { v = *(s64 *)ap; ap += 8; } else { v = *(s32 *)ap; ap += 4; }
            if (hshort == 1) v = (s16)v; else if (hshort >= 2) v = (s8)v;
            u64 u = v < 0 ? (u64)-v : (u64)v;
            if (v < 0) wl_strcpy(pre, "-"); else if (plus) wl_strcpy(pre, "+"); else if (space) wl_strcpy(pre, " ");
            char t[24]; int tl = 0;
            do { t[tl++] = (char)('0' + (int)(u % 10)); u /= 10; } while (u);
            while (tl < prec) t[tl++] = '0';
            if (prec == 0 && v == 0) tl = 0;
            while (tl) buf[blen++] = t[--tl];
            total += field(out, ctx, pre, buf, blen, width, left, zero && prec < 0);
            break; }
        case 'u': case 'x': case 'X': case 'o': case 'p': {
            u64 u; int base = c == 'o' ? 8 : (c == 'u' ? 10 : 16);
            if (c == 'p') { u = *(u32 *)ap; ap += 4; if (prec < 0) prec = 8; }
            else if (lng >= 2) { u = *(u64 *)ap; ap += 8; } else { u = *(u32 *)ap; ap += 4; }
            if (hshort == 1) u = (u16)u; else if (hshort >= 2) u = (u8)u;
            const char *dg = (c == 'X' || c == 'p') ? "0123456789ABCDEF" : "0123456789abcdef";
            if (alt && u && base == 16) wl_strcpy(pre, c == 'X' ? "0X" : "0x");
            char t[24]; int tl = 0;
            do { t[tl++] = dg[u % (u32)base]; u /= (u32)base; } while (u);
            if (alt && base == 8 && t[tl - 1] != '0') t[tl++] = '0';
            while (tl < prec) t[tl++] = '0';
            if (prec == 0 && t[0] == '0' && tl == 1) tl = 0;
            while (tl) buf[blen++] = t[--tl];
            total += field(out, ctx, pre, buf, blen, width, left, zero && prec < 0);
            break; }
        case 'c': case 'C': {
            int ch = *(int *)ap; ap += 4;
            buf[0] = (char)(ch < 256 ? ch : '?');
            total += field(out, ctx, "", buf, 1, width, left, 0);
            break; }
        case 's': case 'S': {
            const void *s = *(const void **)ap; ap += 4;
            int w = (c == 'S') ? !wide_arg : wide_arg;
            if (c == 's' && hshort) w = 0;
            if (!s) { s = "(null)"; w = 0; }
            int len = 0;
            if (w) { while (((const WCHAR *)s)[len] && (prec < 0 || len < prec)) len++; }
            else { while (((const char *)s)[len] && (prec < 0 || len < prec)) len++; }
            int pad = width - len;
            if (!left) while (pad-- > 0) { out(ctx, ' '); total++; }
            for (int k = 0; k < len; k++) { int ch = w ? ((const WCHAR *)s)[k] : (u8)((const char *)s)[k]; out(ctx, ch); }
            total += len;
            if (left) while (pad-- > 0) { out(ctx, ' '); total++; }
            break; }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': {
            double v;
            if (lng >= 2 && 0) { v = 0; } else { v = *(double *)ap; ap += 8; }
            char t[64];
            int tl = fmt_double(t, v, prec, c == 'a' ? 'e' : c == 'A' ? 'E' : c, alt);
            const char *body = t;
            if (t[0] == '-') { wl_strcpy(pre, "-"); body++; tl--; }
            else if (plus) wl_strcpy(pre, "+"); else if (space) wl_strcpy(pre, " ");
            total += field(out, ctx, pre, body, tl, width, left, zero);
            break; }
        case 'n': { int *p = *(int **)ap; ap += 4; if (p) *p = total; break; }
        case '%': out(ctx, '%'); total++; break;
        default: out(ctx, '%'); out(ctx, c); total += 2; break;
        }
    }
    return total;
}

int wl_vsnprintf(char *buf, size_t n, const char *fmt, char *ap)
{
    sbuf_t s = { buf, n, 0 };
    int r = wl_vformat(sb_out, &s, fmt, ap, 0);
    if (n) buf[s.at < n ? s.at : n - 1] = 0;
    return r;
}
int wl_snprintf(char *buf, size_t n, const char *fmt, ...)
{
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    int r = wl_vsnprintf(buf, n, fmt, (char *)ap);
    __builtin_va_end(ap);
    return r;
}
typedef struct { WCHAR *b; size_t n, at; } wbuf_t;
static void wb_out(void *c, int ch) { wbuf_t *s = c; if (s->at + 1 < s->n) s->b[s->at] = (WCHAR)ch; s->at++; }
int wl_vswprintf(WCHAR *buf, size_t n, const WCHAR *fmt, char *ap)
{
    wbuf_t s = { buf, n, 0 };
    int r = wl_vformat(wb_out, &s, fmt, ap, 1);
    if (n) buf[s.at < n ? s.at : n - 1] = 0;
    return r;
}

/* ------------------------------------------------------------ scanf -- */
int wl_vscan(wl_in_fn in, void *ctx, const char *fmt, char *ap)
{
    int got = 0, c = -1, consumed = 0;
    #define GETC() do { c = in(ctx, -1); if (c >= 0) consumed++; } while (0)
    #define UNGETC(x) do { if ((x) >= 0) { in(ctx, (x)); consumed--; } } while (0)
    while (*fmt) {
        if (wl_isspace((u8)*fmt)) {
            while (wl_isspace((u8)*fmt)) fmt++;
            do GETC(); while (c >= 0 && wl_isspace(c));
            UNGETC(c);
            continue;
        }
        if (*fmt != '%') {
            GETC();
            if (c != (u8)*fmt) { UNGETC(c); return got ? got : (c < 0 ? -1 : 0); }
            fmt++; continue;
        }
        fmt++;
        int skip = 0, width = 0, lng = 0, hshort = 0;
        if (*fmt == '*') { skip = 1; fmt++; }
        while (wl_isdigit((u8)*fmt)) width = width * 10 + *fmt++ - '0';
        for (;;) {
            if (*fmt == 'l') { lng++; fmt++; } else if (*fmt == 'h') { hshort++; fmt++; }
            else if (*fmt == 'L' || *fmt == 'q' || *fmt == 'j') { lng = 2; fmt++; }
            else if (*fmt == 'I' && fmt[1] == '6' && fmt[2] == '4') { lng = 2; fmt += 3; }
            else if (*fmt == 'z' || *fmt == 't') fmt++;
            else break;
        }
        int conv = *fmt++;
        if (!conv) break;
        if (conv == '%') { do GETC(); while (c >= 0 && wl_isspace(c)); if (c != '%') { UNGETC(c); return got; } continue; }
        if (conv == 'n') { if (!skip) { **(int **)ap = consumed; ap += 4; } continue; }
        if (conv != 'c' && conv != '[') { do GETC(); while (c >= 0 && wl_isspace(c)); UNGETC(c); }
        if (!width) width = conv == 'c' ? 1 : 0x7FFFFFFF;
        if (conv == 'c') {
            char *d = skip ? 0 : *(char **)ap;
            int k = 0;
            for (; k < width; k++) { GETC(); if (c < 0) break; if (d) d[k] = (char)c; }
            if (!k) return got ? got : -1;
            if (!skip) { ap += 4; got++; }
            continue;
        }
        if (conv == 's' || conv == '[') {
            u8 set[256]; int inv = 0;
            if (conv == '[') {
                memset(set, 0, sizeof set);
                if (*fmt == '^') { inv = 1; fmt++; }
                if (*fmt == ']') { set[']'] = 1; fmt++; }
                while (*fmt && *fmt != ']') {
                    if (fmt[1] == '-' && fmt[2] && fmt[2] != ']') { for (int x = (u8)fmt[0]; x <= (u8)fmt[2]; x++) set[x] = 1; fmt += 3; }
                    else set[(u8)*fmt++] = 1;
                }
                if (*fmt == ']') fmt++;
            }
            char *d = skip ? 0 : *(char **)ap;
            int k = 0;
            for (; k < width; k++) {
                GETC();
                if (c < 0) break;
                int ok = conv == 's' ? !wl_isspace(c) : (set[c] ^ inv);
                if (!ok) { UNGETC(c); break; }
                if (d) d[k] = (char)c;
            }
            if (!k) return got ? got : (c < 0 ? -1 : 0);
            if (d) { d[k] = 0; ap += 4; got++; }
            continue;
        }
        char num[80]; int k = 0;
        int isf = conv == 'f' || conv == 'e' || conv == 'g' || conv == 'E' || conv == 'G' || conv == 'a';
        while (k < 79 && k < width) {
            GETC();
            if (c < 0) break;
            int ok = 0;
            if (isf) ok = wl_isdigit(c) || c == '.' || c == '-' || c == '+' || c == 'e' || c == 'E';
            else if (conv == 'x' || conv == 'X' || conv == 'p') ok = digval(c) < 16 || c == 'x' || c == 'X' || c == '-' || c == '+';
            else if (conv == 'o') ok = digval(c) < 8 || c == '-' || c == '+';
            else ok = wl_isdigit(c) || c == '-' || c == '+' || (conv == 'i' && (digval(c) < 16 || c == 'x' || c == 'X'));
            if (ok && (c == '-' || c == '+') && k && !(isf && (num[k - 1] == 'e' || num[k - 1] == 'E'))) ok = 0;
            if (!ok) { UNGETC(c); break; }
            num[k++] = (char)c;
        }
        num[k] = 0;
        if (!k) return got ? got : (c < 0 ? -1 : 0);
        if (skip) continue;
        if (isf) {
            double v = wl_strtod(num, 0);
            if (lng) **(double **)ap = v; else **(float **)ap = (float)v;
        } else {
            int base = conv == 'x' || conv == 'X' || conv == 'p' ? 16 : conv == 'o' ? 8 : conv == 'i' ? 0 : 10;
            s64 v = wl_strtoll(num, 0, base);
            if (conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o') v = (s64)(u64)wl_strtoll(num, 0, base);
            if (lng >= 2) **(s64 **)ap = v;
            else if (hshort == 1) **(s16 **)ap = (s16)v;
            else if (hshort >= 2) **(s8 **)ap = (s8)v;
            else **(s32 **)ap = (s32)v;
        }
        ap += 4; got++;
    }
    return got;
    #undef GETC
    #undef UNGETC
}
typedef struct { const char *s; int at; } sscan_t;
static int ss_in(void *c, int un)
{
    sscan_t *t = c;
    if (un >= 0) { t->at--; return 0; }
    int ch = (u8)t->s[t->at];
    if (!ch) return -1;
    t->at++;
    return ch;
}
int wl_sscan(const char *s, const char *fmt, char *ap)
{
    sscan_t t = { s, 0 };
    return wl_vscan(ss_in, &t, fmt, ap);
}

/* ------------------------------------------------------------- heap -- */
/* the magic word leads; 16 guard bytes sit between it and the data, so a
 * program writing just before its buffer (s[len - 1] with len 0) doesn't
 * break the list */
typedef struct ablk { u32 magic; struct ablk *next, *prev; u32 size; u32 guard[4]; } ablk_t;
#define AMAGIC 0x574C4D42u
static ablk_t aroot = { 0, &aroot, &aroot, 0, { 0, 0, 0, 0 } };

void *wl_alloc(u32 n)
{
    ablk_t *b = api->malloc(sizeof(ablk_t) + n + 16);
    if (!b) return 0;
    b->size = n; b->magic = AMAGIC;
    b->next = aroot.next; b->prev = &aroot;
    aroot.next->prev = b; aroot.next = b;
    memset(b + 1, 0, n);
    return b + 1;
}
static ablk_t *blk(void *p)
{
    if (!p) return 0;
    ablk_t *b = (ablk_t *)p - 1;
    return b->magic == AMAGIC ? b : 0;
}
void wl_free(void *p)
{
    ablk_t *b = blk(p);
    if (!b) return;
    b->prev->next = b->next; b->next->prev = b->prev;
    b->magic = 0;
    api->free(b);
}
u32 wl_size(void *p) { ablk_t *b = blk(p); return b ? b->size : 0; }
void *wl_realloc(void *p, u32 n)
{
    if (!p) return wl_alloc(n);
    if (!n) { wl_free(p); return 0; }
    u32 old = wl_size(p);
    if (n <= old && n + 4096 > old) return p;
    void *q = wl_alloc(n);
    if (!q) return 0;
    memcpy(q, p, old < n ? old : n);
    wl_free(p);
    return q;
}
void wl_free_all(void)
{
    /* a block whose header the program overwrote can't be trusted: stop
     * there (leaking the rest) rather than loop forever on exit */
    while (aroot.next != &aroot) {
        ablk_t *b = aroot.next;
        if (b->magic != AMAGIC || !b->next || b->next->prev != b) {
            extern void wl_trace_text(const char *);
            char t[96]; wl_snprintf(t, sizeof t, "WL heap: bad block %x magic %x size %x\r\n", (u32)b, b->magic, b->size);
            wl_trace_text(t);
            aroot.next = aroot.prev = &aroot; break;
        }
        wl_free(b + 1);
    }
}

/* --------------------------------------------------------- assembly -- */
__asm__(
    ".text\n"
    ".globl wl_setjmp\n"
    "wl_setjmp:\n"
    "  movl 4(%esp), %eax\n"
    "  movl %ebx, 0(%eax)\n"
    "  movl %esi, 4(%eax)\n"
    "  movl %edi, 8(%eax)\n"
    "  movl %ebp, 12(%eax)\n"
    "  leal 4(%esp), %ecx\n"
    "  movl %ecx, 16(%eax)\n"
    "  movl (%esp), %ecx\n"
    "  movl %ecx, 20(%eax)\n"
    "  xorl %eax, %eax\n"
    "  ret\n"
    ".globl wl_longjmp\n"
    "wl_longjmp:\n"
    "  movl 4(%esp), %edx\n"
    "  movl 8(%esp), %eax\n"
    "  testl %eax, %eax\n"
    "  jnz 1f\n"
    "  incl %eax\n"
    "1:\n"
    "  movl 0(%edx), %ebx\n"
    "  movl 4(%edx), %esi\n"
    "  movl 8(%edx), %edi\n"
    "  movl 12(%edx), %ebp\n"
    "  movl 16(%edx), %esp\n"
    "  jmp *20(%edx)\n"
    /* u32 wl_call_on_stack(void *top, void *fn, u32 arg) */
    ".globl wl_call_on_stack\n"
    "wl_call_on_stack:\n"
    "  pushl %ebp\n"
    "  movl %esp, %ebp\n"
    "  pushl %ebx\n"
    "  pushl %esi\n"
    "  pushl %edi\n"
    "  movl 8(%ebp), %eax\n"
    "  movl 12(%ebp), %ecx\n"
    "  movl 16(%ebp), %edx\n"
    "  movl %eax, %esp\n"
    "  andl $-16, %esp\n"
    "  subl $12, %esp\n"
    "  pushl %edx\n"
    "  call *%ecx\n"
    "  leal -12(%ebp), %esp\n"
    "  popl %edi\n"
    "  popl %esi\n"
    "  popl %ebx\n"
    "  popl %ebp\n"
    "  ret\n"
    /* void wl_swap(u32 *save_esp, u32 new_esp) */
    ".globl wl_swap\n"
    "wl_swap:\n"
    "  movl 4(%esp), %eax\n"
    "  movl 8(%esp), %edx\n"
    "  pushl %ebp\n"
    "  pushl %ebx\n"
    "  pushl %esi\n"
    "  pushl %edi\n"
    "  movl %esp, (%eax)\n"
    "  movl %edx, %esp\n"
    "  popl %edi\n"
    "  popl %esi\n"
    "  popl %ebx\n"
    "  popl %ebp\n"
    "  ret\n"
    ".globl wl_load_fs\n"
    "wl_load_fs:\n"
    "  movl 4(%esp), %eax\n"
    "  movw %ax, %fs\n"
    "  ret\n"
);

/* libgcc in PicoOS has the divisions but not the unsigned 64-bit modulo */
u64 __udivdi3(u64 a, u64 b);
u64 __umoddi3(u64 a, u64 b);
u64 __umoddi3(u64 a, u64 b) { return a - __udivdi3(a, b) * b; }
