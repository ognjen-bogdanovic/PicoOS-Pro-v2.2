/* nh_lib.c -- the little library NVHost needs (no libc anywhere). */
#include "nh.h"

void nh_memset(void *d, int c, u32 n) { u8 *p = d; while (n--) *p++ = (u8)c; }
void nh_memcpy(void *d, const void *s, u32 n)
{
    u8 *a = d; const u8 *b = s;
    if (!(((u32)a | (u32)b | n) & 3)) {
        u32 *x = (u32 *)a; const u32 *y = (const u32 *)b;
        for (n >>= 2; n; n--) *x++ = *y++;
        return;
    }
    while (n--) *a++ = *b++;
}
void nh_memmove(void *d, const void *s, u32 n)
{
    u8 *a = d; const u8 *b = s;
    if (a == b || !n) return;
    if (a < b || a >= b + n) { while (n--) *a++ = *b++; return; }
    a += n; b += n; while (n--) *--a = *--b;
}
int nh_memcmp(const void *a, const void *b, u32 n)
{
    const u8 *x = a, *y = b;
    for (; n; n--, x++, y++) if (*x != *y) return *x < *y ? -1 : 1;
    return 0;
}
u32 nh_strlen(const char *s) { u32 n = 0; while (s && s[n]) n++; return n; }
int nh_strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (u8)*a - (u8)*b;
}
static int lc(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
int nh_stricmp(const char *a, const char *b)
{
    while (*a && lc(*a) == lc(*b)) { a++; b++; }
    return lc((u8)*a) - lc((u8)*b);
}
int nh_strnicmp(const char *a, const char *b, u32 n)
{
    for (; n; n--, a++, b++) {
        if (lc(*a) != lc(*b)) return lc((u8)*a) - lc((u8)*b);
        if (!*a) return 0;
    }
    return 0;
}
void nh_strcpy0(char *d, const char *s, u32 cap)
{
    u32 i = 0;
    if (!cap) return;
    while (s && s[i] && i + 1 < cap) { d[i] = s[i]; i++; }
    d[i] = 0;
}
u32 nh_wcslen(const wchar *s) { u32 n = 0; while (s && s[n]) n++; return n; }
void nh_w2a(char *d, const wchar *s, u32 nchars, u32 cap)
{
    u32 i = 0;
    if (!cap) return;
    for (; s && i < nchars && i + 1 < cap; i++) d[i] = s[i] < 128 ? (char)s[i] : '?';
    d[i] = 0;
}

/* ---- formatting: %d %u %x %X %s %c %p %S(wide) %Z(UNICODE_STRING*) %ll* */
static void put(char *b, u32 cap, u32 *n, char c) { if (*n + 1 < cap) b[*n] = c; (*n)++; }

int nh_wide_default;   /* set while formatting for _snwprintf: %s is wide */
int nh_vsnprintf(char *buf, u32 cap, const char *f, __builtin_va_list ap)
{
    u32 n = 0;
    for (; *f; f++) {
        if (*f != '%') { put(buf, cap, &n, *f); continue; }
        f++;
        int zero = 0, width = 0, ll = 0, left = 0, wide = 0, narrow = 0;
        if (*f == '-') { left = 1; f++; }
        if (*f == '0') { zero = 1; f++; }
        if (*f == '*') { width = __builtin_va_arg(ap, int); f++; }
        while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        if (*f == '.') { f++; if (*f == '*') { (void)__builtin_va_arg(ap, int); f++; } while (*f >= '0' && *f <= '9') f++; }
        while (*f == 'l' || *f == 'h' || *f == 'z' || *f == 'w' || *f == 'I') {
            if (*f == 'l' && f[1] == 'l') { ll = 1; f++; }
            if (*f == 'I' && f[1] == '6' && f[2] == '4') { ll = 1; f += 2; }
            if (*f == 'w' || *f == 'l') wide = 1;
            if (*f == 'h') narrow = 1;
            f++;
        }
        char tmp[40]; int t = 0; const char *s = 0;
        switch (*f) {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'p': {
            u64 v; int neg = 0;
            if (ll) v = __builtin_va_arg(ap, u64);
            else if (*f == 'd' || *f == 'i') { s32 x = __builtin_va_arg(ap, s32); if (x < 0) { neg = 1; v = (u32)-x; } else v = (u32)x; }
            else v = __builtin_va_arg(ap, u32);
            if (ll && (*f == 'd' || *f == 'i') && (s64)v < 0) { neg = 1; v = (u64)-(s64)v; }
            u32 base = (*f == 'x' || *f == 'X' || *f == 'p') ? 16 : 10;
            if (*f == 'p') { zero = 1; width = 8; }
            const char *dig = *f == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            /* no 64-bit division: split the work */
            if (base == 16) { do { tmp[t++] = dig[v & 15]; v >>= 4; } while (v); }
            else {
                u32 hi = (u32)(v >> 32), lo = (u32)v;
                if (!hi) { do { tmp[t++] = dig[lo % 10]; lo /= 10; } while (lo); }
                else {
                    /* long division by 10 on 16-bit limbs */
                    u32 limb[4] = { hi >> 16, hi & 0xffff, lo >> 16, lo & 0xffff };
                    int nz = 1;
                    while (nz) {
                        u32 r = 0; nz = 0;
                        for (int i = 0; i < 4; i++) { u32 cur = (r << 16) | limb[i]; limb[i] = cur / 10; r = cur % 10; if (limb[i]) nz = 1; }
                        tmp[t++] = dig[r];
                    }
                }
            }
            if (neg) tmp[t++] = '-';
            while (t < width && t < 38) tmp[t++] = zero ? '0' : ' ';
            if (neg && zero) { /* move the sign to the front */
                for (int i = 0; i < t; i++) if (tmp[i] == '-') tmp[i] = '0';
                tmp[t - 1] = '-';
            }
            while (t) put(buf, cap, &n, tmp[--t]);
            continue; }
        case 'c': put(buf, cap, &n, (char)__builtin_va_arg(ap, int)); continue;
        case 's': if (wide || (nh_wide_default && !narrow)) goto widestr;
            s = __builtin_va_arg(ap, const char *); if (!s) s = "(null)"; break;
        case 'S': if (!wide && (nh_wide_default || narrow)) { s = __builtin_va_arg(ap, const char *); if (!s) s = "(null)"; break; }
        widestr: { const wchar *w = __builtin_va_arg(ap, const wchar *);
            if (!w) { s = "(null)"; break; }
            for (; *w; w++) put(buf, cap, &n, *w < 128 ? (char)*w : '?');
            continue; }
        case 'Z': { const u16 *us = __builtin_va_arg(ap, const u16 *);
            if (!us) { s = "(null)"; break; }
            const wchar *w = *(const wchar **)(us + 2);
            for (u32 i = 0; w && i < us[0] / 2u; i++) put(buf, cap, &n, w[i] < 128 ? (char)w[i] : '?');
            continue; }
        case '%': put(buf, cap, &n, '%'); continue;
        default: put(buf, cap, &n, '%'); put(buf, cap, &n, *f); continue;
        }
        u32 l = nh_strlen(s);
        if (!left) while ((int)l < width--) put(buf, cap, &n, ' ');
        while (*s) put(buf, cap, &n, *s++);
        if (left) while ((int)l < width--) put(buf, cap, &n, ' ');
    }
    if (cap) buf[n < cap ? n : cap - 1] = 0;
    return (int)n;
}

int nh_snprintf(char *buf, u32 cap, const char *fmt, ...)
{
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    int r = nh_vsnprintf(buf, cap, fmt, ap);
    __builtin_va_end(ap);
    return r;
}

char *nh_logbuf; u32 nh_loglen, nh_logcap;
int nh_verbose;

void nh_log(const char *fmt, ...)
{
    char line[512];
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    nh_vsnprintf(line, sizeof line, fmt, ap);
    __builtin_va_end(ap);
    u32 l = nh_strlen(line);
    if (!nh_logbuf) { nh_logcap = 2u << 20; nh_logbuf = plat_alloc(nh_logcap); nh_loglen = 0; }
    if (nh_logbuf && nh_loglen + l + 2 < nh_logcap) {
        nh_memcpy(nh_logbuf + nh_loglen, line, l);
        nh_loglen += l;
        nh_logbuf[nh_loglen++] = '\n';
        nh_logbuf[nh_loglen] = 0;
    }
    plat_out(line);
}

void *nh_zalloc(u32 n)
{
    void *p = plat_alloc(n ? n : 1);
    if (p) nh_memset(p, 0, n);
    return p;
}

/* aligned blocks keep the real pointer just in front of the aligned one */
void *nh_alloc_aligned(u32 n, u32 align)
{
    if (align < 16) align = 16;
    u8 *raw = plat_alloc(n + align + 16);
    if (!raw) return NULL;
    u32 a = ((u32)raw + 16 + align - 1) & ~(align - 1);
    ((u32 *)a)[-1] = (u32)raw;
    ((u32 *)a)[-2] = 0x4E48414Cu;           /* "NHAL" */
    nh_memset((void *)a, 0, n);
    return (void *)a;
}
void nh_free_aligned(void *p)
{
    if (!p) return;
    if (((u32 *)p)[-2] != 0x4E48414Cu) { nh_log("  [warn] free of a foreign block %p", p); return; }
    ((u32 *)p)[-2] = 0;
    plat_free((void *)((u32 *)p)[-1]);
}

/* ---- setjmp/longjmp ------------------------------------------------------ */
__asm__(
    ".text\n.globl nh_setjmp\nnh_setjmp:\n"
    "  movl 4(%esp), %eax\n"
    "  movl %ebx, 0(%eax)\n  movl %esi, 4(%eax)\n  movl %edi, 8(%eax)\n"
    "  movl %ebp, 12(%eax)\n  leal 4(%esp), %ecx\n  movl %ecx, 16(%eax)\n"
    "  movl (%esp), %ecx\n  movl %ecx, 20(%eax)\n  xorl %eax, %eax\n  ret\n"
    ".globl nh_longjmp\nnh_longjmp:\n"
    "  movl 4(%esp), %edx\n  movl 8(%esp), %eax\n  testl %eax, %eax\n  jnz 1f\n  incl %eax\n1:\n"
    "  movl 0(%edx), %ebx\n  movl 4(%edx), %esi\n  movl 8(%edx), %edi\n"
    "  movl 12(%edx), %ebp\n  movl 16(%edx), %esp\n  jmp *20(%edx)\n");

nh_jmp_t *nh_abort_point;
char nh_abort_reason[160];

void nh_abort(const char *why)
{
    nh_strcpy0(nh_abort_reason, why, sizeof nh_abort_reason);
    nh_log("!! stop: %s", why);
    if (nh_abort_point) nh_longjmp(nh_abort_point, 1);
    for (;;) plat_relax();
}

u64 nh_div64(u64 n, u32 d)
{
    if (!d) return 0;
    if (!(n >> 32)) return (u32)n / d;
    u64 q = 0, r = 0;
    for (int i = 63; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1);
        if (r >= d) { r -= d; q |= 1ull << i; }
    }
    return q;
}
