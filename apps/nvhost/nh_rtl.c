/* nh_rtl.c -- run-time library functions: strings, bitmaps, versions,
 * security descriptors (accepted and ignored: PicoOS has one user) and
 * the few C library functions a driver links against the kernel for. */
#include "nh_nt.h"

typedef struct { const char *mod, *name; void *fn; } nt_export_t;
#define EXP(m, f) { m, #f, (void *)f }
#define EXPD(m, n, v) { m, n, (void *)(v) }

/* ---- unicode / ansi strings ----------------------------------------------- */
static void NTAPI RtlInitUnicodeString(UNICODE_STRING *u, const wchar *s)
{
    u32 n = nh_wcslen(s);
    if (n > 32766) n = 32766;
    u->Buffer = (wchar *)s; u->Length = (u16)(n * 2); u->MaximumLength = s ? (u16)(n * 2 + 2) : 0;
}
static void NTAPI RtlInitAnsiString(ANSI_STRING *a, const char *s)
{
    u32 n = nh_strlen(s);
    if (n > 65534) n = 65534;
    a->Buffer = (char *)s; a->Length = (u16)n; a->MaximumLength = s ? (u16)(n + 1) : 0;
}
static u32 NTAPI RtlCreateUnicodeString(UNICODE_STRING *u, const wchar *s)
{
    u32 n = nh_wcslen(s);
    wchar *b = nt_pool_alloc(n * 2 + 2, 0x53747352u);
    if (!b) return 0;
    nh_memcpy(b, s, n * 2 + 2);
    u->Buffer = b; u->Length = (u16)(n * 2); u->MaximumLength = (u16)(n * 2 + 2);
    return 1;
}
static void NTAPI RtlFreeUnicodeString(UNICODE_STRING *u) { if (u && u->Buffer) nt_pool_free(u->Buffer); if (u) { u->Buffer = 0; u->Length = u->MaximumLength = 0; } }
static void NTAPI RtlFreeAnsiString(ANSI_STRING *a) { if (a && a->Buffer) nt_pool_free(a->Buffer); if (a) { a->Buffer = 0; a->Length = a->MaximumLength = 0; } }
static void NTAPI RtlCopyUnicodeString(UNICODE_STRING *d, const UNICODE_STRING *s)
{
    if (!s || !s->Buffer) { d->Length = 0; return; }
    u32 n = s->Length < d->MaximumLength ? s->Length : d->MaximumLength;
    nh_memmove(d->Buffer, s->Buffer, n);
    d->Length = (u16)n;
    if (n + 2 <= d->MaximumLength) d->Buffer[n / 2] = 0;
}
static NTSTATUS NTAPI RtlAppendUnicodeStringToString(UNICODE_STRING *d, const UNICODE_STRING *s)
{
    if (!s || !s->Length) return 0;
    if ((u32)d->Length + s->Length > d->MaximumLength) return STATUS_BUFFER_TOO_SMALL;
    nh_memmove((u8 *)d->Buffer + d->Length, s->Buffer, s->Length);
    d->Length = (u16)(d->Length + s->Length);
    if ((u32)d->Length + 2 <= d->MaximumLength) d->Buffer[d->Length / 2] = 0;
    return 0;
}
static NTSTATUS NTAPI RtlAppendUnicodeToString(UNICODE_STRING *d, const wchar *s)
{
    UNICODE_STRING t; RtlInitUnicodeString(&t, s);
    return RtlAppendUnicodeStringToString(d, &t);
}
static wchar up(wchar c) { return c >= 'a' && c <= 'z' ? (wchar)(c - 32) : c; }
static s32 NTAPI RtlCompareUnicodeString(const UNICODE_STRING *a, const UNICODE_STRING *b, u32 ci)
{
    u32 na = a->Length / 2, nb = b->Length / 2, n = na < nb ? na : nb;
    for (u32 i = 0; i < n; i++) {
        wchar x = a->Buffer[i], y = b->Buffer[i];
        if (ci & 0xFF) { x = up(x); y = up(y); }
        if (x != y) return (s32)x - (s32)y;
    }
    return (s32)na - (s32)nb;
}
static u32 NTAPI RtlEqualUnicodeString(const UNICODE_STRING *a, const UNICODE_STRING *b, u32 ci)
{ return a->Length == b->Length && !RtlCompareUnicodeString(a, b, ci); }
static wchar NTAPI RtlUpcaseUnicodeChar(u32 c) { return up((wchar)c); }
static wchar NTAPI RtlAnsiCharToUnicodeChar(u8 **p) { wchar c = **p; (*p)++; return c; }
static NTSTATUS NTAPI RtlAnsiStringToUnicodeString(UNICODE_STRING *d, const ANSI_STRING *s, u32 alloc)
{
    u32 n = s->Length;
    if (alloc & 0xFF) {
        d->Buffer = nt_pool_alloc(n * 2 + 2, 0x53747352u);
        if (!d->Buffer) return STATUS_NO_MEMORY;
        d->MaximumLength = (u16)(n * 2 + 2);
    } else if (n * 2 > d->MaximumLength) return STATUS_BUFFER_OVERFLOW;
    for (u32 i = 0; i < n; i++) d->Buffer[i] = (u8)s->Buffer[i];
    d->Length = (u16)(n * 2);
    if (n * 2 + 2 <= d->MaximumLength) d->Buffer[n] = 0;
    return 0;
}
static NTSTATUS NTAPI RtlUnicodeStringToAnsiString(ANSI_STRING *d, const UNICODE_STRING *s, u32 alloc)
{
    u32 n = s->Length / 2;
    if (alloc & 0xFF) {
        d->Buffer = nt_pool_alloc(n + 1, 0x53747352u);
        if (!d->Buffer) return STATUS_NO_MEMORY;
        d->MaximumLength = (u16)(n + 1);
    } else if (n > d->MaximumLength) return STATUS_BUFFER_OVERFLOW;
    for (u32 i = 0; i < n; i++) d->Buffer[i] = s->Buffer[i] < 256 ? (char)s->Buffer[i] : '?';
    d->Length = (u16)n;
    if (n < d->MaximumLength) d->Buffer[n] = 0;
    return 0;
}
static NTSTATUS NTAPI RtlUnicodeStringToInteger(const UNICODE_STRING *s, u32 base, u32 *v)
{
    u32 i = 0, n = s->Length / 2, r = 0; int neg = 0;
    while (i < n && s->Buffer[i] == ' ') i++;
    if (i < n && (s->Buffer[i] == '-' || s->Buffer[i] == '+')) neg = s->Buffer[i++] == '-';
    if (!base) {
        base = 10;
        if (i + 1 < n && s->Buffer[i] == '0') {
            wchar c = s->Buffer[i + 1];
            if (c == 'x') { base = 16; i += 2; } else if (c == 'o') { base = 8; i += 2; } else if (c == 'b') { base = 2; i += 2; }
        }
    }
    for (; i < n; i++) {
        wchar c = up(s->Buffer[i]);
        u32 d = c >= '0' && c <= '9' ? (u32)(c - '0') : c >= 'A' && c <= 'F' ? (u32)(c - 'A' + 10) : 99;
        if (d >= base) break;
        r = r * base + d;
    }
    *v = neg ? (u32)-(s32)r : r;
    return 0;
}
static NTSTATUS NTAPI RtlMultiByteToUnicodeN(wchar *d, u32 max, u32 *got, const char *s, u32 n)
{
    u32 k = 0;
    for (; k < n && (k + 1) * 2 <= max; k++) d[k] = (u8)s[k];
    if (got) *got = k * 2;
    return 0;
}
static NTSTATUS NTAPI RtlUnicodeToMultiByteN(char *d, u32 max, u32 *got, const wchar *s, u32 nbytes)
{
    u32 k = 0;
    for (; k < nbytes / 2 && k < max; k++) d[k] = s[k] < 256 ? (char)s[k] : '?';
    if (got) *got = k;
    return 0;
}
static NTSTATUS NTAPI RtlUnicodeToMultiByteSize(u32 *got, const wchar *s, u32 nbytes) { (void)s; *got = nbytes / 2; return 0; }

/* ---- memory ------------------------------------------------------------ */
static u32 NTAPI RtlCompareMemory(const u8 *a, const u8 *b, u32 n) { u32 i = 0; while (i < n && a[i] == b[i]) i++; return i; }
static void NTAPI RtlFillMemoryUlong(u32 *d, u32 n, u32 pat) { for (u32 i = 0; i < n / 4; i++) d[i] = pat; }
static void NTAPI RtlZeroMemory(void *d, u32 n) { nh_memset(d, 0, n); }

/* ---- bitmaps (RTL_BITMAP: SizeOfBitMap, Buffer) ---------------------------- */
typedef struct { u32 size; u32 *buf; } BITMAP;
static int bt(BITMAP *b, u32 i) { return (b->buf[i >> 5] >> (i & 31)) & 1; }
static void bs(BITMAP *b, u32 i) { b->buf[i >> 5] |= 1u << (i & 31); }
static void bc(BITMAP *b, u32 i) { b->buf[i >> 5] &= ~(1u << (i & 31)); }
static void NTAPI RtlInitializeBitMap(BITMAP *b, u32 *buf, u32 size) { b->size = size; b->buf = buf; }
static void NTAPI RtlClearAllBits(BITMAP *b) { nh_memset(b->buf, 0, ((b->size + 31) / 32) * 4); }
static void NTAPI RtlSetBit(BITMAP *b, u32 i) { if (i < b->size) bs(b, i); }
static void NTAPI RtlClearBit(BITMAP *b, u32 i) { if (i < b->size) bc(b, i); }
static u32 NTAPI RtlTestBit(BITMAP *b, u32 i) { return i < b->size ? (u32)bt(b, i) : 0; }
static void NTAPI RtlSetBits(BITMAP *b, u32 s, u32 n) { for (u32 i = s; i < s + n && i < b->size; i++) bs(b, i); }
static void NTAPI RtlClearBits(BITMAP *b, u32 s, u32 n) { for (u32 i = s; i < s + n && i < b->size; i++) bc(b, i); }
static u32 NTAPI RtlAreBitsSet(BITMAP *b, u32 s, u32 n) { if (s + n > b->size) return 0; for (u32 i = s; i < s + n; i++) if (!bt(b, i)) return 0; return 1; }
static u32 NTAPI RtlAreBitsClear(BITMAP *b, u32 s, u32 n) { if (s + n > b->size) return 0; for (u32 i = s; i < s + n; i++) if (bt(b, i)) return 0; return 1; }
static u32 find_run(BITMAP *b, u32 n, u32 hint, int want)
{
    if (!n || n > b->size) return 0xFFFFFFFFu;
    if (hint >= b->size) hint = 0;
    for (u32 pass = 0; pass < 2; pass++) {
        u32 from = pass ? 0 : hint;
        for (u32 i = from; i + n <= b->size; i++) {
            u32 k = 0;
            while (k < n && bt(b, i + k) == want) k++;
            if (k == n) return i;
            i += k;
        }
    }
    return 0xFFFFFFFFu;
}
static u32 NTAPI RtlFindClearBits(BITMAP *b, u32 n, u32 hint) { return find_run(b, n, hint, 0); }
static u32 NTAPI RtlFindSetBits(BITMAP *b, u32 n, u32 hint) { return find_run(b, n, hint, 1); }
static u32 NTAPI RtlFindClearBitsAndSet(BITMAP *b, u32 n, u32 hint)
{ u32 i = find_run(b, n, hint, 0); if (i != 0xFFFFFFFFu) RtlSetBits(b, i, n); return i; }
static u32 NTAPI RtlFindNextForwardRunClear(BITMAP *b, u32 from, u32 *start)
{
    u32 i = from;
    while (i < b->size && bt(b, i)) i++;
    *start = i;
    u32 k = 0;
    while (i + k < b->size && !bt(b, i + k)) k++;
    return k;
}

/* ---- versions -------------------------------------------------------------- */
static NTSTATUS NTAPI RtlGetVersion(u8 *v)
{
    u32 sz = FIELD(v, 0, u32);
    nh_memset(v + 4, 0, sz > 4 ? (sz < 0x11C ? sz - 4 : 0x118) : 0);
    FIELD(v, 4, u32) = 10; FIELD(v, 8, u32) = 0; FIELD(v, 0xC, u32) = 16299; FIELD(v, 0x10, u32) = 2;
    if (sz >= 0x11C) { FIELD(v, 0x118, u16) = 0x100; /* suite: single user */ FIELD(v, 0x11A, u8) = 1; /* workstation */ }
    return 0;
}

/* ---- security: one user, everything allowed -------------------------------- */
static u8 sid_system[12] = { 1, 1, 0, 0, 0, 0, 0, 5, 18, 0, 0, 0 };   /* S-1-5-18 */
static NTSTATUS NTAPI RtlCreateSecurityDescriptor(u8 *sd, u32 rev) { nh_memset(sd, 0, 20); sd[0] = (u8)rev; return 0; }
static NTSTATUS NTAPI RtlSetDaclSecurityDescriptor(u8 *sd, u32 present, void *acl, u32 def)
{ FIELD(sd, 2, u16) |= (present & 0xFF) ? 4 : 0; (void)def; FIELD(sd, 16, void *) = acl; return 0; }
static NTSTATUS NTAPI RtlGetDaclSecurityDescriptor(u8 *sd, u8 *present, void **acl, u8 *def) { (void)sd; *present = 0; *acl = 0; if (def) *def = 0; return 0; }
static NTSTATUS NTAPI RtlGetSaclSecurityDescriptor(u8 *sd, u8 *present, void **acl, u8 *def) { (void)sd; *present = 0; *acl = 0; if (def) *def = 0; return 0; }
static NTSTATUS NTAPI RtlGetOwnerSecurityDescriptor(u8 *sd, void **sid, u8 *def) { (void)sd; *sid = sid_system; if (def) *def = 0; return 0; }
static NTSTATUS NTAPI RtlGetGroupSecurityDescriptor(u8 *sd, void **sid, u8 *def) { (void)sd; *sid = sid_system; if (def) *def = 0; return 0; }
static u32 NTAPI RtlLengthSecurityDescriptor(u8 *sd) { (void)sd; return 20; }
static NTSTATUS NTAPI RtlAbsoluteToSelfRelativeSD(u8 *a, u8 *s, u32 *len)
{ if (*len < 20) { *len = 20; return STATUS_BUFFER_TOO_SMALL; } nh_memcpy(s, a, 20); FIELD(s, 2, u16) |= 0x8000; return 0; }
static NTSTATUS NTAPI RtlAddAccessAllowedAce(u8 *acl, u32 rev, u32 mask, u8 *sid) { (void)acl; (void)rev; (void)mask; (void)sid; return 0; }
static u32 NTAPI RtlLengthSid(u8 *sid) { return 8u + 4u * sid[1]; }
static u32 NTAPI RtlValidSid(u8 *sid) { return sid && sid[0] == 1 && sid[1] <= 15; }
static u32 NTAPI RtlEqualSid(u8 *a, u8 *b) { u32 n = RtlLengthSid(a); return n == RtlLengthSid(b) && !nh_memcmp(a, b, n); }
static NTSTATUS NTAPI RtlConvertSidToUnicodeString(UNICODE_STRING *u, u8 *sid, u32 alloc)
{
    char b[96]; u32 auth = sid[7] | (sid[6] << 8) | (sid[5] << 16) | ((u32)sid[4] << 24);
    int n = nh_snprintf(b, sizeof b, "S-%u-%u", sid[0], auth);
    for (int i = 0; i < sid[1]; i++) n += nh_snprintf(b + n, sizeof b - (u32)n, "-%u", FIELD(sid, 8 + 4 * i, u32));
    if (alloc & 0xFF) return us_set_a(u, b) ? 0 : STATUS_NO_MEMORY;
    u32 l = nh_strlen(b);
    if (l * 2 + 2 > u->MaximumLength) return STATUS_BUFFER_OVERFLOW;
    for (u32 i = 0; i <= l; i++) u->Buffer[i] = (u8)b[i];
    u->Length = (u16)(l * 2);
    return 0;
}
static NTSTATUS NTAPI SeCaptureSecurityDescriptor(u8 *in, u32 mode, u32 pool, u32 force, u8 **out)
{ (void)mode; (void)pool; (void)force; u8 *c = nt_pool_alloc(20, 0x63655353u); if (!c) return STATUS_NO_MEMORY; nh_memcpy(c, in, 20); *out = c; return 0; }
static u32 NTAPI SeTokenIsAdmin(void *tok) { (void)tok; return 1; }
static u8 SeExportsData[0x200];
static void *SeExportsPtr = SeExportsData;
static NTSTATUS NTAPI ZwSetSecurityObject(u32 h, u32 info, void *sd) { (void)h; (void)info; (void)sd; return 0; }

/* ---- exceptions: none are dispatched; reaching these ends the run ------- */
static void NTAPI RtlRaiseException(u32 *rec)
{
    char m[96]; nh_snprintf(m, sizeof m, "driver raised exception 0x%x at %p", rec ? rec[0] : 0, rec ? (void *)rec[3] : 0);
    nh_abort(m);
}
static void NTAPI RtlUnwind(void *frame, void *ip, void *rec, void *val) { (void)frame; (void)ip; (void)rec; (void)val; nh_abort("RtlUnwind (exception unwinding) is not supported"); }
static u32 NTAPI RtlCaptureStackBackTrace(u32 skip, u32 n, void **bt, u32 *hash) { (void)skip; (void)n; (void)bt; if (hash) *hash = 0; return 0; }

/* ---- C library ------------------------------------------------------------- */
extern int nh_wide_default;
static int CDECL _snwprintf(wchar *buf, u32 count, const wchar *fmt, ...)
{
    char f[256], o[512];
    u32 i = 0;
    for (; fmt[i] && i + 1 < sizeof f; i++) f[i] = fmt[i] < 128 ? (char)fmt[i] : '?';
    f[i] = 0;
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    nh_wide_default = 1;
    int n = nh_vsnprintf(o, sizeof o, f, ap);
    nh_wide_default = 0;
    __builtin_va_end(ap);
    if ((u32)n >= sizeof o) n = sizeof o - 1;
    if ((u32)n > count) { for (u32 k = 0; k < count; k++) buf[k] = (u8)o[k]; return -1; }
    for (int k = 0; k < n; k++) buf[k] = (u8)o[k];
    if ((u32)n < count) buf[n] = 0;
    return n;
}
static int CDECL strncpy_s(char *d, u32 dsz, const char *s, u32 count)
{
    if (!d || !dsz) return 22;
    u32 i = 0;
    while (i < count && s[i] && i + 1 < dsz) { d[i] = s[i]; i++; }
    d[i] = 0;
    return (i < count && s[i] && count != 0xFFFFFFFFu) ? 80 : 0;
}
static wchar *CDECL wcschr(const wchar *s, wchar c) { for (;; s++) { if (*s == c) return (wchar *)s; if (!*s) return 0; } }
static int CDECL wcscpy_s(wchar *d, u32 n, const wchar *s)
{
    u32 l = nh_wcslen(s);
    if (!d || l + 1 > n) { if (d && n) d[0] = 0; return 34; }
    nh_memcpy(d, s, (l + 1) * 2);
    return 0;
}
static int CDECL wcsncpy_s(wchar *d, u32 n, const wchar *s, u32 count)
{
    if (!d || !n) return 22;
    u32 i = 0;
    while (i < count && s[i] && i + 1 < n) { d[i] = s[i]; i++; }
    d[i] = 0;
    return 0;
}
static int CDECL wcsncat_s(wchar *d, u32 n, const wchar *s, u32 count)
{
    u32 l = nh_wcslen(d), i = 0;
    while (i < count && s[i] && l + i + 1 < n) { d[l + i] = s[i]; i++; }
    d[l + i] = 0;
    return 0;
}

const nt_export_t nt_exports_rtl[] = {
    EXP("nt", RtlInitUnicodeString), EXP("nt", RtlInitAnsiString), EXP("nt", RtlCreateUnicodeString),
    EXP("nt", RtlFreeUnicodeString), EXP("nt", RtlFreeAnsiString), EXP("nt", RtlCopyUnicodeString),
    EXP("nt", RtlAppendUnicodeStringToString), EXP("nt", RtlAppendUnicodeToString), EXP("nt", RtlCompareUnicodeString),
    EXP("nt", RtlEqualUnicodeString), EXP("nt", RtlUpcaseUnicodeChar), EXP("nt", RtlAnsiCharToUnicodeChar),
    EXP("nt", RtlAnsiStringToUnicodeString), EXP("nt", RtlUnicodeStringToAnsiString), EXP("nt", RtlUnicodeStringToInteger),
    EXP("nt", RtlMultiByteToUnicodeN), EXP("nt", RtlUnicodeToMultiByteN), EXP("nt", RtlUnicodeToMultiByteSize),
    EXP("nt", RtlCompareMemory), EXP("nt", RtlFillMemoryUlong), EXP("nt", RtlZeroMemory),
    EXP("nt", RtlInitializeBitMap), EXP("nt", RtlClearAllBits), EXP("nt", RtlSetBit), EXP("nt", RtlClearBit),
    EXP("nt", RtlTestBit), EXP("nt", RtlSetBits), EXP("nt", RtlClearBits), EXP("nt", RtlAreBitsSet), EXP("nt", RtlAreBitsClear),
    EXP("nt", RtlFindClearBits), EXP("nt", RtlFindSetBits), EXP("nt", RtlFindClearBitsAndSet), EXP("nt", RtlFindNextForwardRunClear),
    EXP("nt", RtlGetVersion),
    EXP("nt", RtlCreateSecurityDescriptor), EXP("nt", RtlSetDaclSecurityDescriptor), EXP("nt", RtlGetDaclSecurityDescriptor),
    EXP("nt", RtlGetSaclSecurityDescriptor), EXP("nt", RtlGetOwnerSecurityDescriptor), EXP("nt", RtlGetGroupSecurityDescriptor),
    EXP("nt", RtlLengthSecurityDescriptor), EXP("nt", RtlAbsoluteToSelfRelativeSD), EXP("nt", RtlAddAccessAllowedAce),
    EXP("nt", RtlLengthSid), EXP("nt", RtlValidSid), EXP("nt", RtlEqualSid), EXP("nt", RtlConvertSidToUnicodeString),
    EXP("nt", SeCaptureSecurityDescriptor), EXP("nt", SeTokenIsAdmin), EXPD("nt", "SeExports", &SeExportsPtr),
    EXP("nt", ZwSetSecurityObject),
    EXP("nt", RtlRaiseException), EXP("nt", RtlUnwind), EXP("nt", RtlCaptureStackBackTrace),
    EXP("nt", _snwprintf), EXP("nt", strncpy_s), EXP("nt", wcschr), EXP("nt", wcscpy_s), EXP("nt", wcsncpy_s), EXP("nt", wcsncat_s),
    { 0, 0, 0 }
};

void nt_rtl_init(void)
{
    /* SE_EXPORTS: privilege LUIDs first, then SID pointers */
    for (int i = 0; i < 23; i++) FIELD(SeExportsData, i * 8, u32) = (u32)(i + 2);
    for (u32 o = 0xB8; o + 4 <= sizeof SeExportsData; o += 4) FIELD(SeExportsData, o, void *) = sid_system;
}
