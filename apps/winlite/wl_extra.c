/* wl_extra.c -- the second wave of Win32 functions, found by scanning the
 * imports of real programs (PuTTY, 7-Zip and its File Manager, the
 * Notepad++ installer and editor, Notepad2, NSIS plug-ins).  Written from
 * the documented behaviour; things PicoOS does not have (serial ports,
 * named pipes, certificates, printers) fail the documented way, so the
 * programs take their own "not available" path instead of stopping.
 *
 * Also here: the MSVC exception runtime that msvcrt.dll exports
 * (_except_handler3 for __try/__except and __CxxFrameHandler for C++
 * try/catch), used by every program that links msvcrt.dll dynamically.
 */
#include "wl.h"

#define A(n) static u32 WINAPI n
#define BI(dll, fn) wl_builtin(dll, fn)
typedef u32 (WINAPI *f1)(u32);
typedef u32 (WINAPI *f2)(u32, u32);
typedef u32 (WINAPI *f3)(u32, u32, u32);
typedef u32 (WINAPI *f4)(u32, u32, u32, u32);
typedef u32 (WINAPI *f5)(u32, u32, u32, u32, u32);
typedef u32 (WINAPI *f6)(u32, u32, u32, u32, u32, u32);
#define CALL1(d, n, a) ((f1)BI(d, n))((u32)(a))
#define CALL2(d, n, a, b) ((f2)BI(d, n))((u32)(a), (u32)(b))
#define CALL3(d, n, a, b, c) ((f3)BI(d, n))((u32)(a), (u32)(b), (u32)(c))
#define CALL4(d, n, a, b, c, e) ((f4)BI(d, n))((u32)(a), (u32)(b), (u32)(c), (u32)(e))
#define CALL5(d, n, a, b, c, e, f) ((f5)BI(d, n))((u32)(a), (u32)(b), (u32)(c), (u32)(e), (u32)(f))
#define CALL6(d, n, a, b, c, e, f, g) ((f6)BI(d, n))((u32)(a), (u32)(b), (u32)(c), (u32)(e), (u32)(f), (u32)(g))
#define K32 "kernel32.dll"
#define U32 "user32.dll"

A(x_Zero)(void) { return 0; }
A(x_Zero1)(u32 a) { (void)a; return 0; }
A(x_Zero2)(u32 a, u32 b) { (void)a; (void)b; return 0; }
A(x_Zero3)(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; return 0; }
A(x_Zero4)(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return 0; }
A(x_Zero5)(u32 a, u32 b, u32 c, u32 d, u32 e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 0; }
A(x_Zero6)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return 0; }
A(x_Zero7)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; return 0; }
A(x_Zero8)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; return 0; }
A(x_Zero11)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h, u32 i, u32 j, u32 k)
{ (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; return 0; }
A(x_One1)(u32 a) { (void)a; return 1; }
A(x_One2)(u32 a, u32 b) { (void)a; (void)b; return 1; }
A(x_One3)(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; return 1; }
A(x_One4)(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return 1; }
A(x_One5)(u32 a, u32 b, u32 c, u32 d, u32 e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 1; }
A(x_Inval7)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; wl_set_error(50); return 0xFFFFFFFF; }
A(x_Inval8)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; wl_set_error(50); return 0xFFFFFFFF; }
A(x_Inval3)(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; wl_set_error(50); return 0xFFFFFFFF; }
A(x_Inval2)(u32 a, u32 b) { (void)a; (void)b; wl_set_error(50); return 0xFFFFFFFF; }
A(x_Inval4)(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; wl_set_error(38); return 0xFFFFFFFF; }   /* ERROR_HANDLE_EOF: no streams */
A(x_Zero5b)(u32 a, u32 b, u32 c, u32 d, u32 e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 0; }
A(x_WSAfail9)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h, u32 i) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; return 0xFFFFFFFF; }
A(x_Unsup1)(u32 a) { (void)a; wl_set_error(50); return 0; }
A(x_Unsup2)(u32 a, u32 b) { (void)a; (void)b; wl_set_error(50); return 0; }
A(x_Unsup3)(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; wl_set_error(50); return 0; }
A(x_Unsup4)(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; wl_set_error(50); return 0; }
A(x_Unsup5)(u32 a, u32 b, u32 c, u32 d, u32 e) { (void)a; (void)b; (void)c; (void)d; (void)e; wl_set_error(50); return 0; }
A(x_Unsup8)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; wl_set_error(50); return 0; }
A(x_Unsup11)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h, u32 i, u32 j, u32 k)
{ (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; wl_set_error(50); return 0; }
A(x_Unsup7_dummy)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; wl_set_error(1332); return 0; }
A(x_Zero6_one)(u32 a, u32 b, u32 c, u32 d, WCHAR *e, u32 f) { (void)a; (void)b; (void)c; (void)d; if (e && f) e[0] = 0; return 1; }
A(x_Zero5_one)(u32 a, u32 b, u32 c, WCHAR *d, u32 e) { (void)a; (void)b; (void)c; if (d && e) d[0] = 0; return 1; }
A(x_TrustNoSig)(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; return 0x800B0100; }   /* TRUST_E_NOSIGNATURE */
A(x_Efail1)(u32 a) { (void)a; return 0x80004005; }
A(x_Efail2)(u32 a, u32 b) { (void)a; (void)b; return 0x80004005; }
A(x_Efail3)(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; return 0x80004005; }
A(x_Efail4)(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return 0x80004005; }
A(x_Efail5)(u32 a, u32 b, u32 c, u32 d, u32 e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 0x80004005; }
A(x_Efail6)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return 0x80004005; }
A(x_Efail7)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; return 0x80004005; }
A(x_Efail9)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h, u32 i) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; return 0x80004005; }

/* ------------------------------------------------------- wide helpers -- */
static WCHAR wlow(WCHAR c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static WCHAR wup(WCHAR c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
static WCHAR *wcpy(WCHAR *d, const WCHAR *s) { WCHAR *r = d; while ((*d++ = *s++)) ; return r; }
static int wcmp(const WCHAR *a, const WCHAR *b) { while (*a && *a == *b) a++, b++; return (int)*a - (int)*b; }
static int wicmp(const WCHAR *a, const WCHAR *b) { while (*a && wlow(*a) == wlow(*b)) a++, b++; return (int)wlow(*a) - (int)wlow(*b); }
static int wnicmp(const WCHAR *a, const WCHAR *b, int n) { for (; n > 0; n--, a++, b++) { int d = (int)wlow(*a) - (int)wlow(*b); if (d || !*a) return d; } return 0; }
static int wncmp(const WCHAR *a, const WCHAR *b, int n) { for (; n > 0; n--, a++, b++) { int d = (int)*a - (int)*b; if (d || !*a) return d; } return 0; }
static u32 wlen(const WCHAR *s) { return s ? (u32)wl_wcslen(s) : 0; }
static int is_sep(WCHAR c) { return c == '\\' || c == '/'; }
/* copy a string into a caller buffer the GetXxxW way: length without the
 * NUL on success, the size needed (with NUL) when it does not fit */
static u32 put_w(const WCHAR *s, WCHAR *b, u32 n)
{
    u32 l = wlen(s);
    if (!b || n <= l) return l + 1;
    wcpy(b, s);
    return l;
}

/* ============================================================ kernel32 */
A(k_GetDiskFreeSpaceW)(const WCHAR *r, u32 *a, u32 *b, u32 *c, u32 *d) { (void)r; return CALL5(K32, "GetDiskFreeSpaceA", 0, a, b, c, d); }
A(k_GetShortPathNameW)(const WCHAR *s, WCHAR *b, u32 n) { if (!s) { wl_set_error(87); return 0; } return put_w(s, b, n); }
A(k_GetLongPathNameW)(const WCHAR *s, WCHAR *b, u32 n) { if (!s) { wl_set_error(87); return 0; } return put_w(s, b, n); }
A(k_GetLogicalDriveStringsW)(u32 n, WCHAR *b) { if (n < 5 || !b) return 5; b[0] = 'C'; b[1] = ':'; b[2] = '\\'; b[3] = 0; b[4] = 0; return 4; }
A(k_GetVolumeInformationW)(const WCHAR *root, WCHAR *vol, u32 vn, u32 *ser, u32 *maxc, u32 *flags, WCHAR *fs, u32 fsn)
{
    (void)root;
    if (vol && vn) { const char *v = "PICOOS"; wl_a2w(v, -1, vol, (int)vn); }
    if (ser) *ser = 0x1CA05;
    if (maxc) *maxc = 255;
    if (flags) *flags = 3;
    if (fs && fsn) wl_a2w("FAT", -1, fs, (int)fsn);
    return 1;
}
A(k_GetCompressedFileSizeW)(const WCHAR *p, u32 *hi)
{
    char *a = wl_w2a_dup(p); u32 sz = 0; char n[WL_PATH];
    int ok = a && wl_map_path(a, n) && wl_file_exists(n, &sz);
    wl_free(a);
    if (hi) *hi = 0;
    if (!ok) { wl_set_error(2); return 0xFFFFFFFF; }
    return sz;
}
/* SearchPath: the folder given, else the program's folder; the answer
 * is a full "C:\..." name like GetFullPathName gives */
A(k_SearchPathW)(const WCHAR *path, const WCHAR *file, const WCHAR *ext, u32 n, WCHAR *buf, WCHAR **part)
{
    if (!file) { wl_set_error(87); return 0; }
    char name[WL_PATH + 40], dir[WL_PATH], m[WL_PATH];
    char *f = wl_w2a_dup(file);
    dir[0] = 0;
    if (path) { char *p = wl_w2a_dup(path); wl_strncpy0(dir, p, sizeof dir - 2); wl_free(p); char *s = wl_strchr(dir, ';'); if (s) *s = 0; }
    int has_dir = wl_strchr(f, '\\') || wl_strchr(f, '/') || wl_strchr(f, ':');
    name[0] = 0;
    if (dir[0] && !has_dir) { wl_strcpy(name, dir); u32 l = wl_strlen(name); if (l && name[l - 1] != '\\' && name[l - 1] != '/') wl_strcat(name, "\\"); }
    wl_strncpy0(name + wl_strlen(name), f, WL_PATH);
    wl_free(f);
    if (ext && !wl_strchr(name + wl_strlen(name) - (wl_strlen(name) > 4 ? 4 : wl_strlen(name)), '.')) {
        char *e = wl_w2a_dup(ext); if (wl_strlen(name) + wl_strlen(e) < sizeof name) wl_strcat(name, e); wl_free(e);
    }
    if (!wl_map_path(name, m) || !wl_file_exists(m, 0)) { wl_set_error(2); return 0; }
    WCHAR *wn = wl_a2w_dup(name);
    u32 r = CALL4(K32, "GetFullPathNameW", wn, n, buf, part);
    wl_free(wn);
    return r;
}
A(k_CopyFileExW)(const WCHAR *a, const WCHAR *b, u32 prog, u32 data, u32 *cancel, u32 flags)
{
    (void)prog; (void)data; (void)cancel;
    return CALL3(K32, "CopyFileW", a, b, flags & 1);
}
A(k_ReplaceFileW)(const WCHAR *replaced, const WCHAR *with, const WCHAR *backup, u32 fl, u32 x, u32 y)
{
    (void)fl; (void)x; (void)y;
    if (backup) CALL3(K32, "CopyFileW", replaced, backup, 0);
    return CALL3(K32, "MoveFileExW", with, replaced, 1 | 2);
}
A(k_DosDateTimeToFileTime)(u32 date, u32 time, u32 *ft)
{
    u16 st[8];
    st[0] = (u16)(1980 + ((date >> 9) & 0x7F)); st[1] = (u16)((date >> 5) & 15); st[2] = 0; st[3] = (u16)(date & 31);
    st[4] = (u16)((time >> 11) & 31); st[5] = (u16)((time >> 5) & 63); st[6] = (u16)((time & 31) * 2); st[7] = 0;
    return CALL2(K32, "SystemTimeToFileTime", st, ft);
}
A(k_FileTimeToDosDateTime)(const u32 *ft, u16 *date, u16 *time)
{
    u16 st[8];
    if (!CALL2(K32, "FileTimeToSystemTime", ft, st)) return 0;
    if (st[0] < 1980 || st[0] > 2107) { wl_set_error(87); return 0; }
    if (date) *date = (u16)(((st[0] - 1980) << 9) | (st[1] << 5) | st[3]);
    if (time) *time = (u16)((st[4] << 11) | (st[5] << 5) | (st[6] / 2));
    return 1;
}
A(k_SystemTimeToTzSpecificLocalTime)(void *tz, const u16 *in, u16 *out) { (void)tz; memcpy(out, in, 16); return 1; }
A(k_GetThreadTimes)(u32 h, u32 *a, u32 *b, u32 *c, u32 *d)
{
    (void)h;
    if (a) a[0] = a[1] = 0;
    if (b) b[0] = b[1] = 0;
    if (c) c[0] = c[1] = 0;
    if (d) { u64 v = (u64)api->ms() * 10000; d[0] = (u32)v; d[1] = (u32)(v >> 32); }
    return 1;
}
A(k_EnumSystemLocalesW)(u32 proc, u32 fl)
{
    (void)fl;
    static const WCHAR us[] = { '0', '0', '0', '0', '0', '4', '0', '9', 0 };
    if (proc) ((u32 (WINAPI *)(const WCHAR *))proc)(us);
    return 1;
}
A(k_GetStringTypeExA)(u32 lcid, u32 type, const char *s, int n, u16 *out)
{
    (void)lcid;
    if (!s || !out) { wl_set_error(87); return 0; }
    if (n < 0) n = (int)wl_strlen(s) + 1;
    for (int i = 0; i < n; i++) {
        u8 c = (u8)s[i]; u16 t = 0;
        if (type == 1) {
            if (c >= 'A' && c <= 'Z') t |= 1 | 0x100;
            if (c >= 'a' && c <= 'z') t |= 2 | 0x100;
            if (c >= '0' && c <= '9') t |= 4;
            if (c == ' ' || (c >= 9 && c <= 13)) t |= 8;
            if (c == ' ' || c == 9) t |= 0x40;
            if (c < 32 || c == 127) t |= 0x20;
            if ((c >= 33 && c <= 47) || (c >= 58 && c <= 64) || (c >= 91 && c <= 96) || (c >= 123 && c <= 126)) t |= 0x10;
            if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) t |= 0x80;
        } else if (type == 2) t = c >= 128 ? 0 : (c >= '0' && c <= '9') ? 3 : (c > 32 && c < 127) ? 1 : 10;
        out[i] = t;
    }
    return 1;
}
/* InitOnce: one thread at a time runs inside WinLite, so a three-state
 * flag is enough (0 new, 1 running, 2 done; the context sits above). */
A(k_InitOnceBeginInitialize)(u32 *once, u32 flags, u32 *pending, u32 *ctx)
{
    if ((*once & 3) == 2) { *pending = 0; if (ctx) *ctx = *once & ~3u; return 1; }
    if (flags & 2) { *pending = 1; return 1; }                  /* CHECK_ONLY */
    while ((*once & 3) == 1) wl_yield();
    if ((*once & 3) == 2) { *pending = 0; if (ctx) *ctx = *once & ~3u; return 1; }
    *once = 1; *pending = 1;
    return 1;
}
A(k_InitOnceComplete)(u32 *once, u32 flags, u32 ctx)
{
    if (flags & 4) { *once = 0; return 1; }                      /* INIT_FAILED */
    *once = (ctx & ~3u) | 2;
    return 1;
}
/* thread-pool work items: each submission runs on a WinLite thread */
typedef struct { u32 fn, ctx, pending; } tp_work_t;
static u32 WINAPI tp_entry(u32 p)
{
    tp_work_t *w = (tp_work_t *)p;
    ((void (WINAPI *)(u32, u32, u32))w->fn)(0, w->ctx, (u32)w);
    if (w->pending) w->pending--;
    return 0;
}
A(k_CreateThreadpoolWork)(u32 fn, u32 ctx, u32 env) { (void)env; tp_work_t *w = wl_alloc(sizeof *w); w->fn = fn; w->ctx = ctx; return (u32)w; }
A(k_SubmitThreadpoolWork)(tp_work_t *w)
{
    if (!w) return 0;
    w->pending++;
    u32 h = wl_create_thread((u32)tp_entry, (u32)w, 0, 0);
    if (h) wl_handle_close(h);
    return 0;
}
A(k_WaitForThreadpoolWorkCallbacks)(tp_work_t *w, u32 cancel) { (void)cancel; while (w && w->pending) wl_yield(); return 0; }
A(k_CloseThreadpoolWork)(tp_work_t *w) { (void)w; return 0; }   /* a running item may still use it */
A(k_GetApplicationRestartSettings)(u32 p, WCHAR *c, u32 *n, u32 *f) { (void)p; (void)c; (void)n; (void)f; return 0x80070490; }
/* aliases that need their own argument count (stdcall: the callee pops
 * the arguments, so a wrong count corrupts the caller's stack) */
A(x_FlashWindowEx)(void *info) { (void)info; return 0; }
A(x_ToAsciiEx)(u32 vk, u32 sc, const u8 *ks, u16 *out, u32 f, u32 hkl) { (void)hkl; return CALL5(U32, "ToAscii", vk, sc, ks, out, f); }
A(x_EnumDisplaySettingsExA)(const char *d, u32 mode, u8 *dm, u32 fl) { (void)fl; return CALL3(U32, "EnumDisplaySettingsA", d, mode, dm); }
A(x_SetSystemPaletteUse)(u32 hdc, u32 use) { (void)hdc; (void)use; return 1; }
A(x_AddFontResourceExA)(const char *f, u32 fl, void *r) { (void)f; (void)fl; (void)r; return 1; }
A(x_AddFontResourceExW)(const WCHAR *f, u32 fl, void *r) { (void)f; (void)fl; (void)r; return 1; }
A(x_EnumFontFamiliesExA)(u32 hdc, const u8 *lf, u32 fn, u32 lp, u32 fl)
{
    (void)fl;
    const char *face = lf && lf[28] ? (const char *)lf + 28 : 0;      /* LOGFONTA.lfFaceName */
    return CALL4("gdi32.dll", "EnumFontFamiliesA", hdc, face, fn, lp);
}
A(x_RegDeleteKeyExA)(u32 h, const char *sub, u32 sam, u32 res) { (void)sam; (void)res; return CALL2("advapi32.dll", "RegDeleteKeyA", h, sub); }
A(x_RegDeleteKeyExW)(u32 h, const WCHAR *sub, u32 sam, u32 res) { (void)sam; (void)res; return CALL2("advapi32.dll", "RegDeleteKeyW", h, sub); }
A(x_ReportEventA)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h, u32 i) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; return 1; }
A(x_CoInitializeSecurity)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h, u32 i) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; return 0; }
A(x_StackWalk64)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h, u32 i) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; return 0; }
A(x_DirectDrawEnumerateExA)(u32 cb, u32 ctx, u32 fl) { (void)cb; (void)ctx; (void)fl; return 0; }
A(x_DirectDrawEnumerateExW)(u32 cb, u32 ctx, u32 fl) { (void)cb; (void)ctx; (void)fl; return 0; }
/* interlocked singly linked lists (one CPU, no preemption inside) */
A(x_InitializeSListHead)(u32 *h) { h[0] = h[1] = 0; return 0; }
A(x_InterlockedPushEntrySList)(u32 *h, u32 *e) { u32 old = h[0]; e[0] = old; h[0] = (u32)e; h[1] = (h[1] & 0xFFFF0000u) | ((h[1] + 1) & 0xFFFF); h[1] += 0x10000; return old; }
A(x_InterlockedPopEntrySList)(u32 *h) { u32 *e = (u32 *)h[0]; if (!e) return 0; h[0] = e[0]; h[1] = (h[1] & 0xFFFF0000u) | ((h[1] - 1) & 0xFFFF); return (u32)e; }
A(x_InterlockedFlushSList)(u32 *h) { u32 e = h[0]; h[0] = 0; h[1] &= 0xFFFF0000u; return e; }
A(x_QueryDepthSList)(u32 *h) { return h[1] & 0xFFFF; }
A(x_GetPrivateProfileSectionNamesW)(WCHAR *buf, u32 n, const WCHAR *file) { return CALL6(K32, "GetPrivateProfileStringW", 0, 0, 0, buf, n, file); }
A(x_GetPrivateProfileSectionNamesA)(char *buf, u32 n, const char *file) { return CALL6(K32, "GetPrivateProfileStringA", 0, 0, 0, buf, n, file); }
/* private profile sections, on top of the key/value calls */
A(k_GetPrivateProfileSectionW)(const WCHAR *sec, WCHAR *out, u32 n, const WCHAR *file)
{
    if (!out || n < 2) return 0;
    char *s = wl_w2a_dup(sec), *f = file ? wl_w2a_dup(file) : 0;
    char *keys = wl_alloc(8192), *val = wl_alloc(1024);
    u32 kl = CALL6(K32, "GetPrivateProfileStringA", s, 0, "", keys, 8192, f ? f : "win.ini");
    u32 o = 0;
    for (char *k = keys; k < keys + kl && *k; k += wl_strlen(k) + 1) {
        CALL6(K32, "GetPrivateProfileStringA", s, k, "", val, 1024, f ? f : "win.ini");
        u32 need = (u32)(wl_strlen(k) + 1 + wl_strlen(val) + 1);
        if (o + need + 1 > n) break;
        o += (u32)wl_a2w(k, (int)wl_strlen(k), out + o, (int)(n - o)); out[o++] = '=';
        o += (u32)wl_a2w(val, (int)wl_strlen(val), out + o, (int)(n - o)); out[o++] = 0;
    }
    out[o] = 0;
    wl_free(keys); wl_free(val); wl_free(s); wl_free(f);
    return o ? o : 0;
}
A(k_WritePrivateProfileSectionW)(const WCHAR *sec, const WCHAR *data, const WCHAR *file)
{
    char *s = wl_w2a_dup(sec), *f = file ? wl_w2a_dup(file) : 0;
    const char *fn = f ? f : "win.ini";
    CALL4(K32, "WritePrivateProfileStringA", s, 0, 0, fn);         /* replace the section */
    for (const WCHAR *p = data; p && *p; p += wlen(p) + 1) {
        char *line = wl_w2a_dup(p), *eq = wl_strchr(line, '=');
        if (eq) { *eq = 0; CALL4(K32, "WritePrivateProfileStringA", s, line, eq + 1, fn); }
        wl_free(line);
    }
    wl_free(s); wl_free(f);
    return 1;
}

/* GetDateFormat / GetTimeFormat with the documented picture strings */
static const char *const mon_l[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
static const char *const day_l[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
static int fmt_dt(const u16 *st, const char *pic, char *o, int max, int is_time)
{
    int k = 0; char t[24];
    for (const char *p = pic; *p; ) {
        char c = *p; int r = 1;
        if (c == '\'') {                                        /* quoted text */
            p++;
            while (*p && !(*p == '\'' && p[1] != '\'')) { if (*p == '\'') p++; if (k < max - 1) o[k++] = *p; p++; }
            if (*p) p++;
            continue;
        }
        while (p[r] == c) r++;
        t[0] = 0;
        if (!is_time && c == 'd') {
            if (r == 1) wl_snprintf(t, sizeof t, "%u", st[3]);
            else if (r == 2) wl_snprintf(t, sizeof t, "%02u", st[3]);
            else if (r == 3) wl_snprintf(t, sizeof t, "%.3s", day_l[st[2] % 7]);
            else wl_strcpy(t, day_l[st[2] % 7]);
        } else if (!is_time && c == 'M') {
            u32 m = (st[1] + 11) % 12;
            if (r == 1) wl_snprintf(t, sizeof t, "%u", st[1]);
            else if (r == 2) wl_snprintf(t, sizeof t, "%02u", st[1]);
            else if (r == 3) wl_snprintf(t, sizeof t, "%.3s", mon_l[m]);
            else wl_strcpy(t, mon_l[m]);
        } else if (!is_time && c == 'y') {
            if (r <= 2) wl_snprintf(t, sizeof t, r == 1 ? "%u" : "%02u", st[0] % 100);
            else wl_snprintf(t, sizeof t, "%u", st[0]);
        } else if (!is_time && c == 'g') {
            wl_strcpy(t, "A.D.");
        } else if (is_time && (c == 'h' || c == 'H')) {
            u32 h = st[4]; if (c == 'h') { h %= 12; if (!h) h = 12; }
            wl_snprintf(t, sizeof t, r == 1 ? "%u" : "%02u", h);
        } else if (is_time && c == 'm') wl_snprintf(t, sizeof t, r == 1 ? "%u" : "%02u", st[5]);
        else if (is_time && c == 's') wl_snprintf(t, sizeof t, r == 1 ? "%u" : "%02u", st[6]);
        else if (is_time && c == 't') { wl_strcpy(t, st[4] < 12 ? "AM" : "PM"); if (r == 1) t[1] = 0; }
        else { for (int i = 0; i < r && i < 23; i++) t[i] = c; t[r < 23 ? r : 23] = 0; }
        for (char *q = t; *q && k < max - 1; q++) o[k++] = *q;
        p += r;
    }
    o[k] = 0;
    return k;
}
static u32 date_time(int is_time, u32 flags, const u16 *st, const char *pic, char *a, WCHAR *w, int n)
{
    u16 now[8];
    if (!st) { CALL1(K32, "GetLocalTime", now); st = now; }
    if (!pic) {
        if (is_time) pic = (flags & 2) ? "h:mm tt" : (flags & 8) ? "H:mm:ss" : "h:mm:ss tt";   /* NOSECONDS / 24H */
        else pic = (flags & 2) ? "dddd, MMMM d, yyyy" : "M/d/yyyy";                           /* LONGDATE */
        if (is_time && (flags & 2) && (flags & 8)) pic = "H:mm";
    }
    char o[160];
    int k = fmt_dt(st, pic, o, sizeof o, is_time);
    if (n == 0) return (u32)k + 1;
    if (k + 1 > n) { wl_set_error(122); return 0; }
    if (a) wl_strcpy(a, o);
    if (w) wl_a2w(o, -1, w, n);
    return (u32)k + 1;
}
A(k_GetDateFormatA)(u32 lcid, u32 fl, const u16 *st, const char *pic, char *o, int n) { (void)lcid; return date_time(0, fl, st, pic, o, 0, n); }
A(k_GetTimeFormatA)(u32 lcid, u32 fl, const u16 *st, const char *pic, char *o, int n) { (void)lcid; return date_time(1, fl, st, pic, o, 0, n); }
A(k_GetDateFormatW)(u32 lcid, u32 fl, const u16 *st, const WCHAR *pic, WCHAR *o, int n)
{ (void)lcid; char *p = pic ? wl_w2a_dup(pic) : 0; u32 r = date_time(0, fl, st, p, 0, o, n); wl_free(p); return r; }
A(k_GetTimeFormatW)(u32 lcid, u32 fl, const u16 *st, const WCHAR *pic, WCHAR *o, int n)
{ (void)lcid; char *p = pic ? wl_w2a_dup(pic) : 0; u32 r = date_time(1, fl, st, p, 0, o, n); wl_free(p); return r; }
A(k_GetDateFormatEx)(const WCHAR *loc, u32 fl, const u16 *st, const WCHAR *pic, WCHAR *o, int n, const WCHAR *cal)
{ (void)loc; (void)cal; return k_GetDateFormatW(0, fl, st, pic, o, n); }
A(k_GetTimeFormatEx)(const WCHAR *loc, u32 fl, const u16 *st, const WCHAR *pic, WCHAR *o, int n)
{ (void)loc; return k_GetTimeFormatW(0, fl, st, pic, o, n); }

/* ============================================================ advapi32 */
static u32 sid_len(const u8 *s) { return 8 + 4u * s[1]; }
A(a_CopySid)(u32 n, u8 *d, const u8 *s) { u32 l = sid_len(s); if (n < l) { wl_set_error(122); return 0; } memcpy(d, s, l); return 1; }
A(a_EqualSid)(const u8 *a, const u8 *b) { u32 l = sid_len(a); return l == sid_len(b) && !wl_memcmp(a, b, l); }
A(a_IsTextUnicode)(const u8 *b, int n, int *res)
{
    int odd0 = 0, even0 = 0, pairs = n / 2, r = 0;
    if (n >= 2 && b[0] == 0xFF && b[1] == 0xFE) r = 1;
    else {
        for (int i = 0; i + 1 < n; i += 2) { if (!b[i + 1]) odd0++; if (!b[i]) even0++; }
        r = pairs > 0 && odd0 * 2 > pairs && even0 * 8 < pairs;
    }
    if (res) *res = r ? 0x0008 : 0;
    return (u32)r;
}
A(a_RegEnumKeyW)(u32 h, u32 i, WCHAR *name, u32 n)
{
    u32 nl = n;
    return CALL4("advapi32.dll", "RegEnumKeyExW", h, i, name, &nl) ? CALL4("advapi32.dll", "RegEnumKeyExW", h, i, name, &nl) : 0;
}
A(a_RegGetValueW)(u32 h, const WCHAR *sub, const WCHAR *val, u32 flags, u32 *type, u8 *data, u32 *len)
{
    u32 k = h, r;
    if (sub && *sub) { r = CALL5("advapi32.dll", "RegOpenKeyExW", h, sub, 0, 0x20019, &k); if (r) return r; }
    u32 t = 0;
    r = CALL6("advapi32.dll", "RegQueryValueExW", k, val, 0, &t, data, len);
    if (k != h) CALL1("advapi32.dll", "RegCloseKey", k);
    if (r) return r;
    static const u32 bits[] = { 1, 2, 4, 8, 0x10, 0x20, 0x40, 0x80, 0, 0, 0, 0x40 };   /* RRF_RT_* by type */
    if (t < 12 && bits[t] && !(flags & bits[t]) && (flags & 0xFFFF) != 0xFFFF) return 0x8DB;  /* ERROR_UNSUPPORTED_TYPE */
    if (type) *type = t;
    return 0;
}
A(a_RegQueryInfoKeyW)(u32 h, WCHAR *cls, u32 *cl, u32 *r0, u32 *nsub, u32 *msub, u32 *mcls, u32 *nval, u32 *mval, u32 *mdata, u32 *sd, u32 *ft)
{
    typedef u32 (WINAPI *q12)(u32, char *, u32 *, u32 *, u32 *, u32 *, u32 *, u32 *, u32 *, u32 *, u32 *, u32 *);
    if (cls && cl && *cl) cls[0] = 0;
    if (cl) *cl = 0;
    return ((q12)BI("advapi32.dll", "RegQueryInfoKeyA"))(h, 0, 0, r0, nsub, msub, mcls, nval, mval, mdata, sd, ft);
}

/* ============================================================== user32 */
A(u_MessageBoxIndirectW)(const u32 *p) { return CALL4(U32, "MessageBoxW", p[1], p[3], p[4], p[5]); }
A(u_FindWindowExW)(u32 par, u32 after, const WCHAR *c, const WCHAR *t)
{
    char *a = (u32)c >= 0x10000 ? wl_w2a_dup(c) : (char *)c, *b = t ? wl_w2a_dup(t) : 0;
    u32 r = CALL4(U32, "FindWindowExA", par, after, a, b);
    if ((u32)c >= 0x10000) wl_free(a);
    wl_free(b);
    return r;
}
A(u_CharPrevExA)(u32 cp, const char *start, const char *cur, u32 fl) { (void)cp; (void)fl; return (u32)(cur > start ? cur - 1 : start); }
A(u_IsCharLowerW)(u32 c) { return c >= 'a' && c <= 'z'; }
A(u_IsCharUpperW)(u32 c) { return c >= 'A' && c <= 'Z'; }
/* MENUITEMINFO is the same in A and W except the text pointer */
A(u_InsertMenuItemW)(u32 m, u32 item, u32 bypos, const u32 *mi)
{
    u32 c[12]; u32 n = mi[0] < 48 ? mi[0] : 48;
    memset(c, 0, sizeof c); memcpy(c, mi, n);
    char *t = 0;
    int text = (c[1] & 0x40) || ((c[1] & 0x10) && !(c[2] & 0x904));   /* MIIM_STRING, or MIIM_TYPE with MFT_STRING */
    if (text && c[9] && c[9] >= 0x10000) { t = wl_w2a_dup((const WCHAR *)c[9]); c[9] = (u32)t; }
    u32 r = CALL4(U32, "InsertMenuItemA", m, item, bypos, c);
    wl_free(t);
    return r;
}
A(u_GetMenuItemInfoW)(u32 m, u32 item, u32 bypos, u32 *mi)
{
    u32 c[12]; u32 n = mi[0] < 48 ? mi[0] : 48;
    memset(c, 0, sizeof c); memcpy(c, mi, n);
    WCHAR *out = (WCHAR *)c[9]; u32 cch = c[10];
    char *t = 0;
    if ((c[1] & 0x50) && out && cch) { t = wl_alloc(cch * 2 + 2); c[9] = (u32)t; c[10] = cch * 2; }
    u32 r = CALL4(U32, "GetMenuItemInfoA", m, item, bypos, c);
    if (r) {
        u32 save9 = mi[9];
        memcpy(mi, c, n);
        mi[9] = save9;
        if (t) { int k = wl_a2w(t, -1, out, (int)cch); if (n > 40) mi[10] = k > 0 ? (u32)k - 1 : 0; }
        else if (n > 40 && (c[1] & 0x50)) mi[10] = c[10];
    }
    wl_free(t);
    return r;
}
A(u_GetMenuStringW)(u32 m, u32 id, WCHAR *out, int n, u32 fl)
{
    char b[256];
    int r = (int)CALL5(U32, "GetMenuStringA", m, id, b, sizeof b, fl);
    if (out && n > 0) { int k = wl_a2w(b, -1, out, n); return k > 0 ? (u32)k - 1 : 0; }
    return (u32)r;
}
/* comctl32 window subclassing (SetWindowSubclass & co.): every window in
 * the table gets one shared window procedure that runs its chain, newest
 * first; DefSubclassProc goes one step further down, then the original. */
typedef struct { u32 hwnd, orig, n, depth; u32 proc[8], id[8], ref[8]; } subcls_t;
static subcls_t subs[32];
void wl_extra_reset(void) { memset(subs, 0, sizeof subs); }
static subcls_t *sub_of(u32 h) { for (int i = 0; i < 32; i++) if (subs[i].hwnd == h && subs[i].n) return &subs[i]; return 0; }
typedef u32 (WINAPI *subproc_t)(u32, u32, u32, u32, u32, u32);
static u32 sub_call(subcls_t *s, int level, u32 h, u32 m, u32 wp, u32 lp)
{
    if (level < 0) return CALL5(U32, "CallWindowProcW", s->orig, h, m, wp, lp);
    u32 save = s->depth; s->depth = (u32)level;
    u32 r = ((subproc_t)s->proc[level])(h, m, wp, lp, s->id[level], s->ref[level]);
    if (sub_of(h) == s) s->depth = save;
    return r;
}
static u32 WINAPI sub_wndproc(u32 h, u32 m, u32 wp, u32 lp)
{
    subcls_t *s = sub_of(h);
    if (!s) return CALL4(U32, "DefWindowProcW", h, m, wp, lp);
    u32 r = sub_call(s, (int)s->n - 1, h, m, wp, lp);
    if (m == 0x82 && (s = sub_of(h))) { s->n = 0; s->hwnd = 0; }      /* WM_NCDESTROY */
    return r;
}
A(c_SetWindowSubclass)(u32 h, u32 proc, u32 id, u32 ref)
{
    subcls_t *s = sub_of(h);
    if (!s) {
        for (int i = 0; i < 32 && !s; i++) if (!subs[i].n) s = &subs[i];
        if (!s) return 0;
        memset(s, 0, sizeof *s);
        s->hwnd = h;
        s->orig = CALL2(U32, "GetWindowLongW", h, -4);
        s->n = 0;
    }
    for (u32 i = 0; i < s->n; i++) if (s->proc[i] == proc && s->id[i] == id) { s->ref[i] = ref; return 1; }
    if (s->n >= 8) return 0;
    s->proc[s->n] = proc; s->id[s->n] = id; s->ref[s->n] = ref; s->n++;
    if (s->n == 1) CALL3(U32, "SetWindowLongW", h, -4, (u32)sub_wndproc);
    return 1;
}
A(c_GetWindowSubclass)(u32 h, u32 proc, u32 id, u32 *ref)
{
    subcls_t *s = sub_of(h);
    if (s) for (u32 i = 0; i < s->n; i++) if (s->proc[i] == proc && s->id[i] == id) { if (ref) *ref = s->ref[i]; return 1; }
    return 0;
}
A(c_RemoveWindowSubclass)(u32 h, u32 proc, u32 id)
{
    subcls_t *s = sub_of(h);
    if (!s) return 0;
    for (u32 i = 0; i < s->n; i++) if (s->proc[i] == proc && s->id[i] == id) {
        for (u32 j = i; j + 1 < s->n; j++) { s->proc[j] = s->proc[j + 1]; s->id[j] = s->id[j + 1]; s->ref[j] = s->ref[j + 1]; }
        s->n--;
        if (s->depth > i && s->depth) s->depth--;
        if (!s->n) { CALL3(U32, "SetWindowLongW", h, -4, s->orig); s->hwnd = 0; }
        return 1;
    }
    return 0;
}
A(c_DefSubclassProc)(u32 h, u32 m, u32 wp, u32 lp)
{
    subcls_t *s = sub_of(h);
    if (!s) return CALL4(U32, "DefWindowProcW", h, m, wp, lp);
    return sub_call(s, (int)s->depth - 1, h, m, wp, lp);
}
A(c_LoadIconMetric)(u32 hi, const WCHAR *name, int metric, u32 *icon) { (void)metric; *icon = CALL2(U32, "LoadIconW", hi, name); return *icon ? 0 : 0x80004005; }
A(c_LoadIconWithScaleDown)(u32 hi, const WCHAR *name, int cx, int cy, u32 *icon)
{
    (void)cx; (void)cy;
    if (!icon) return 0x80070057;
    *icon = CALL2(U32, "LoadIconW", hi, name);
    return *icon ? 0 : 0x80004005;
}
A(c_CreateMappedBitmap)(u32 hi, u32 id, u32 fl, void *map, int n) { (void)fl; (void)map; (void)n; return CALL2(U32, "LoadBitmapW", hi, id); }
A(c_CreateStatusWindowW)(u32 style, const WCHAR *t, u32 par, u32 id)
{
    char *a = t ? wl_w2a_dup(t) : 0;
    u32 r = CALL4("comctl32.dll", "CreateStatusWindowA", style, a, par, id);
    wl_free(a);
    return r;
}

/* =============================================================== gdi32 */
A(g_GetCharacterPlacementW)(u32 dc, const WCHAR *s, int n, int max, u32 *res, u32 fl)
{
    (void)max; (void)fl;
    int size[2] = { 0, 0 };
    CALL4("gdi32.dll", "GetTextExtentPoint32W", dc, s, n, size);
    if (res) {
        u32 cnt = res[7] < (u32)n ? res[7] : (u32)n;                 /* nGlyphs */
        int *dx = (int *)res[4]; WCHAR *gl = (WCHAR *)res[6]; u32 *ord = (u32 *)res[2];
        for (u32 i = 0; i < cnt; i++) {
            if (dx) { int one[2] = { 0, 0 }; CALL4("gdi32.dll", "GetTextExtentPoint32W", dc, s + i, 1, one); dx[i] = one[0]; }
            if (gl) gl[i] = s[i];
            if (ord) ord[i] = i;
        }
        res[7] = cnt;
    }
    return MKLONG(size[0], size[1]);
}
A(g_StartDocW)(u32 dc, void *di) { (void)dc; (void)di; wl_set_error(1801); return 0xFFFFFFFF; }  /* no printer */

/* ============================================================== shlwapi */
static WCHAR *last_part(WCHAR *p) { WCHAR *b = p; for (; *p; p++) if (is_sep(*p) || *p == ':') b = p + 1; return b; }
A(w_PathAppendW)(WCHAR *p, const WCHAR *more)
{
    if (!p || !more) return 0;
    while (is_sep(*more)) more++;
    u32 l = wlen(p);
    if (l && !is_sep(p[l - 1]) && *more) { p[l++] = '\\'; p[l] = 0; }
    wcpy(p + l, more);
    return 1;
}
A(w_PathCombineW)(WCHAR *out, const WCHAR *dir, const WCHAR *file)
{
    WCHAR t[300]; t[0] = 0;
    if (file && (file[0] && (file[1] == ':' || is_sep(file[0])))) wcpy(t, file);
    else { if (dir) wcpy(t, dir); if (file && *file) w_PathAppendW(t, file); }
    wcpy(out, t);
    return (u32)out;
}
A(w_PathAddExtensionW)(WCHAR *p, const WCHAR *ext)
{
    WCHAR *b = last_part(p);
    for (WCHAR *q = b; *q; q++) if (*q == '.') return 0;
    if (!ext) { static const WCHAR exe[] = { '.', 'e', 'x', 'e', 0 }; ext = exe; }
    wcpy(p + wlen(p), ext);
    return 1;
}
A(w_PathRemoveExtensionW)(WCHAR *p) { WCHAR *b = last_part(p), *d = 0; for (; *b; b++) if (*b == '.') d = b; if (d) *d = 0; return 0; }
A(w_PathRenameExtensionW)(WCHAR *p, const WCHAR *ext) { w_PathRemoveExtensionW(p); wcpy(p + wlen(p), ext); return 1; }
A(w_PathStripPathW)(WCHAR *p) { WCHAR *b = last_part(p); if (b != p) wl_memmove(p, b, (wlen(b) + 1) * 2); return 0; }
A(w_PathIsRelativeW)(const WCHAR *p) { return !(p && p[0] && (is_sep(p[0]) || p[1] == ':')); }
A(w_PathIsRootW)(const WCHAR *p)
{
    if (!p) return 0;
    if (is_sep(p[0]) && !p[1]) return 1;
    return p[0] && p[1] == ':' && (!p[2] || (is_sep(p[2]) && !p[3]));
}
A(w_PathIsUNCW)(const WCHAR *p) { return p && is_sep(p[0]) && is_sep(p[1]); }
A(w_PathGetDriveNumberW)(const WCHAR *p) { if (p && p[0] && p[1] == ':') { WCHAR c = wup(p[0]); if (c >= 'A' && c <= 'Z') return c - 'A'; } return 0xFFFFFFFF; }
A(w_PathStripToRootW)(WCHAR *p) { if (p && p[0] && p[1] == ':') { if (is_sep(p[2])) p[3] = 0; else p[2] = 0; return 1; } return 0; }
A(w_PathIsDirectoryW)(const WCHAR *p)
{
    u32 a = CALL1(K32, "GetFileAttributesW", p);
    return a != 0xFFFFFFFF && (a & 0x10) ? 0x10 : 0;
}
A(w_PathIsPrefixW)(const WCHAR *pre, const WCHAR *p) { u32 l = wlen(pre); return l && !wnicmp(pre, p, (int)l) && (!p[l] || is_sep(p[l]) || is_sep(pre[l - 1])); }
A(w_PathCommonPrefixW)(const WCHAR *a, const WCHAR *b, WCHAR *out)
{
    u32 i = 0, last = 0;
    while (a[i] && b[i] && wlow(a[i]) == wlow(b[i])) { i++; if (is_sep(a[i]) || !a[i] || !b[i]) last = i; }
    if (out) { memcpy(out, a, last * 2); out[last] = 0; }
    return last;
}
A(w_PathQuoteSpacesW)(WCHAR *p)
{
    int sp = 0; for (WCHAR *q = p; *q; q++) if (*q == ' ') sp = 1;
    if (!sp) return 0;
    u32 l = wlen(p);
    wl_memmove(p + 1, p, (l + 1) * 2); p[0] = '"'; p[l + 1] = '"'; p[l + 2] = 0;
    return 1;
}
A(w_PathUnquoteSpacesW)(WCHAR *p) { u32 l = wlen(p); if (l >= 2 && p[0] == '"' && p[l - 1] == '"') { wl_memmove(p, p + 1, (l - 2) * 2); p[l - 2] = 0; return 1; } return 0; }
A(w_PathCanonicalizeW)(WCHAR *out, const WCHAR *in)
{
    WCHAR t[300]; u32 k = 0;
    for (u32 i = 0; in[i] && k < 298; ) {
        if (in[i] == '.' && (i == 0 || is_sep(in[i - 1]))) {
            if (!in[i + 1] || is_sep(in[i + 1])) { i += in[i + 1] ? 2 : 1; continue; }
            if (in[i + 1] == '.' && (!in[i + 2] || is_sep(in[i + 2]))) {
                if (k >= 2) { k--; while (k > 0 && !is_sep(t[k - 1])) k--; if (k && t[k - 1] == ':') { } }
                i += in[i + 2] ? 3 : 2; continue;
            }
        }
        t[k++] = in[i++];
    }
    t[k] = 0;
    if (k > 3 && is_sep(t[k - 1]) && in[wlen(in) - 1] != '\\') t[k - 1] = 0;
    wcpy(out, t);
    return 1;
}
A(w_PathMatchSpecW)(const WCHAR *file, const WCHAR *spec)
{
    char *f = wl_w2a_dup(file), *s = wl_w2a_dup(spec);
    int r = 0;
    for (char *p = s; p && *p && !r; ) {
        while (*p == ' ' || *p == ';') p++;
        char *e = wl_strchr(p, ';'); if (e) *e = 0;
        char low_f[300], low_p[300]; int i;
        for (i = 0; f[i] && i < 299; i++) low_f[i] = (char)wl_tolower((u8)f[i]); low_f[i] = 0;
        for (i = 0; p[i] && i < 299; i++) low_p[i] = (char)wl_tolower((u8)p[i]); low_p[i] = 0;
        if (*low_p && (wl_wildmatch(low_p, low_f) || !wl_strcmp(low_p, "*.*"))) r = 1;
        p = e ? e + 1 : 0;
    }
    wl_free(f); wl_free(s);
    return (u32)r;
}
A(w_PathCompactPathExW)(WCHAR *out, const WCHAR *src, u32 max, u32 fl)
{
    (void)fl;
    u32 l = wlen(src);
    if (l < max) { wcpy(out, src); return 1; }
    if (max < 5) { if (max) out[0] = 0; return 1; }
    u32 tail = max - 4;
    out[0] = '.'; out[1] = '.'; out[2] = '.';
    wcpy(out + 3, src + l - tail);
    return 1;
}
A(w_PathRelativePathToW)(WCHAR *out, const WCHAR *from, u32 fa, const WCHAR *to, u32 ta)
{
    WCHAR f[300]; wcpy(f, from);
    if (!(fa & 0x10)) { WCHAR *b = last_part(f); *b = 0; }
    u32 c = w_PathCommonPrefixW(f, to, 0);
    if (!c) return 0;
    (void)ta;
    out[0] = 0; u32 k = 0;
    for (u32 i = c; f[i]; i++) if (is_sep(f[i]) && f[i + 1]) { out[k++] = '.'; out[k++] = '.'; out[k++] = '\\'; }
    if (!k) { out[k++] = '.'; out[k++] = '\\'; }
    const WCHAR *rest = to + c; while (is_sep(*rest)) rest++;
    wcpy(out + k, rest);
    return 1;
}
A(w_PathUnExpandEnvStringsW)(const WCHAR *p, WCHAR *out, u32 n) { (void)p; (void)out; (void)n; return 0; }
A(w_StrCpyW)(WCHAR *d, const WCHAR *s) { return (u32)wcpy(d, s); }
A(w_StrCpyNW)(WCHAR *d, const WCHAR *s, int n) { int i = 0; if (n <= 0) return (u32)d; for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; return (u32)d; }
A(w_StrCatW)(WCHAR *d, const WCHAR *s) { wcpy(d + wlen(d), s); return (u32)d; }
A(w_StrNCatW)(WCHAR *d, const WCHAR *s, int n) { WCHAR *e = d + wlen(d); int i = 0; for (; i < n - 1 && s[i]; i++) e[i] = s[i]; e[i] = 0; return (u32)d; }
A(w_StrCatBuffW)(WCHAR *d, const WCHAR *s, int n) { int l = (int)wlen(d); if (l < n) w_StrCpyNW(d + l, s, n - l); return (u32)d; }
A(w_StrCatBuffA)(char *d, const char *s, int n) { int l = (int)wl_strlen(d); if (l < n) wl_strncpy0(d + l, s, (size_t)(n - l)); return (u32)d; }
A(w_StrCmpW)(const WCHAR *a, const WCHAR *b) { int r = wcmp(a, b); return (u32)(r < 0 ? -1 : r > 0); }
A(w_StrCmpNIW)(const WCHAR *a, const WCHAR *b, int n) { int r = wnicmp(a, b, n); return (u32)(r < 0 ? -1 : r > 0); }
A(w_StrCmpNA)(const char *a, const char *b, int n) { int r = wl_strncmp(a, b, (size_t)n); return (u32)(r < 0 ? -1 : r > 0); }
A(w_StrChrW)(const WCHAR *s, u32 c) { for (; *s; s++) if (*s == (WCHAR)c) return (u32)s; return 0; }
A(w_StrChrIW)(const WCHAR *s, u32 c) { for (; *s; s++) if (wlow(*s) == wlow((WCHAR)c)) return (u32)s; return 0; }
A(w_StrChrIA)(const char *s, u32 c) { for (; *s; s++) if (wl_tolower((u8)*s) == wl_tolower((int)(c & 0xFF))) return (u32)s; return 0; }
A(w_StrRChrW)(const WCHAR *s, const WCHAR *end, u32 c) { const WCHAR *r = 0; if (!end) end = s + wlen(s); for (; s < end; s++) if (*s == (WCHAR)c) r = s; return (u32)r; }
A(w_StrStrW)(const WCHAR *h, const WCHAR *n) { u32 l = wlen(n); for (; *h; h++) if (!wncmp(h, n, (int)l)) return (u32)h; return l ? 0 : (u32)h; }
A(w_StrStrIW)(const WCHAR *h, const WCHAR *n) { u32 l = wlen(n); for (; *h; h++) if (!wnicmp(h, n, (int)l)) return (u32)h; return l ? 0 : (u32)h; }
A(w_StrStrA)(const char *h, const char *n) { return (u32)wl_strstr(h, n); }
A(w_StrDupW)(const WCHAR *s) { u32 l = wlen(s); WCHAR *d = (WCHAR *)CALL2(K32, "LocalAlloc", 0, (l + 1) * 2); if (d) wcpy(d, s); return (u32)d; }
A(w_StrTrimW)(WCHAR *s, const WCHAR *set)
{
    u32 l = wlen(s), a = 0, b = l;
    while (a < b && w_StrChrW(set, s[a])) a++;
    while (b > a && w_StrChrW(set, s[b - 1])) b--;
    if (a == 0 && b == l) return 0;
    wl_memmove(s, s + a, (b - a) * 2); s[b - a] = 0;
    return 1;
}
A(w_StrTrimA)(char *s, const char *set)
{
    u32 l = (u32)wl_strlen(s), a = 0, b = l;
    while (a < b && wl_strchr(set, s[a])) a++;
    while (b > a && wl_strchr(set, s[b - 1])) b--;
    if (a == 0 && b == l) return 0;
    wl_memmove(s, s + a, b - a); s[b - a] = 0;
    return 1;
}
A(w_StrFormatByteSizeW)(u32 lo, u32 hi, WCHAR *out, u32 n)
{
    char b[32];
    u64 v = ((u64)hi << 32) | lo;
    if (v < 1024) wl_snprintf(b, sizeof b, "%u bytes", (u32)v);
    else if (v < 1024 * 1024) wl_snprintf(b, sizeof b, "%u.%u KB", (u32)(v / 1024), (u32)(v % 1024 * 10 / 1024));
    else if (v < 1024ull * 1024 * 1024) wl_snprintf(b, sizeof b, "%u.%u MB", (u32)(v >> 20), (u32)((v & 0xFFFFF) * 10 >> 20));
    else wl_snprintf(b, sizeof b, "%u.%u GB", (u32)(v >> 30), (u32)(((v >> 20) & 1023) * 10 >> 10));
    wl_a2w(b, -1, out, (int)n);
    return (u32)out;
}
A(w_StrRetToBufW)(u32 *sr, void *pidl, WCHAR *out, u32 n) { (void)pidl; if (n) out[0] = 0; if (sr && sr[0] == 0 && sr[1]) w_StrCpyNW(out, (const WCHAR *)sr[1], (int)n); return 0; }
A(w_UrlEscapeW)(const WCHAR *in, WCHAR *out, u32 *n, u32 fl)
{
    (void)fl;
    u32 k = 0; static const char hx[] = "0123456789ABCDEF";
    for (const WCHAR *p = in; *p; p++) {
        WCHAR c = *p;
        int keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c < 128 && wl_strchr("-_.~/:?=&#", (int)c));
        if (keep) { if (k + 1 < *n) out[k] = c; k++; }
        else { if (k + 3 < *n) { out[k] = '%'; out[k + 1] = hx[(c >> 4) & 15]; out[k + 2] = hx[c & 15]; } k += 3; }
    }
    if (k + 1 > *n) { *n = k + 1; return 0x80004003; }
    out[k] = 0; *n = k;
    return 0;
}
A(w_UrlUnescapeW)(WCHAR *in, WCHAR *out, u32 *n, u32 fl)
{
    WCHAR t[1024]; u32 k = 0;
    for (WCHAR *p = in; *p && k < 1023; p++) {
        int h1, h2;
        if (*p == '%' && p[1] && p[2]) {
            WCHAR a = wlow(p[1]), b = wlow(p[2]);
            h1 = a >= '0' && a <= '9' ? a - '0' : a >= 'a' && a <= 'f' ? a - 'a' + 10 : -1;
            h2 = b >= '0' && b <= '9' ? b - '0' : b >= 'a' && b <= 'f' ? b - 'a' + 10 : -1;
            if (h1 >= 0 && h2 >= 0) { t[k++] = (WCHAR)(h1 * 16 + h2); p += 2; continue; }
        }
        t[k++] = *p;
    }
    t[k] = 0;
    if ((fl & 0x00100000) || !out) { wcpy(in, t); return 0; }          /* URL_UNESCAPE_INPLACE */
    if (n && *n <= k) { *n = k + 1; return 0x80004003; }
    wcpy(out, t); if (n) *n = k;
    return 0;
}
A(w_AssocQueryStringW)(u32 f, u32 s, const WCHAR *a, const WCHAR *b, WCHAR *o, u32 *n) { (void)f; (void)s; (void)a; (void)b; (void)o; (void)n; return 0x80070483; }
/* colour helpers used for themed drawing */
static u32 hls2(u32 n1, u32 n2, u32 hue)
{
    hue %= 240;
    if (hue < 40) return n1 + ((n2 - n1) * hue + 20) / 40;
    if (hue < 120) return n2;
    if (hue < 160) return n1 + ((n2 - n1) * (160 - hue) + 20) / 40;
    return n1;
}
A(w_ColorHLSToRGB)(u32 h, u32 l, u32 s)
{
    u32 r, g, b;
    if (!s) r = g = b = l * 255 / 240;
    else {
        u32 m2 = l <= 120 ? (l * (240 + s) + 120) / 240 : l + s - (l * s + 120) / 240;
        u32 m1 = 2 * l - m2;
        r = (hls2(m1, m2, h + 80) * 255 + 120) / 240;
        g = (hls2(m1, m2, h) * 255 + 120) / 240;
        b = (hls2(m1, m2, h + 160) * 255 + 120) / 240;
    }
    return r | (g << 8) | (b << 16);
}
A(w_ColorRGBToHLS)(u32 c, u16 *ph, u16 *pl, u16 *ps)
{
    int r = c & 255, g = (c >> 8) & 255, b = (c >> 16) & 255;
    int mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
    int l = ((mx + mn) * 240 + 255) / 510, h = 160, s = 0;
    if (mx != mn) {
        int d = mx - mn;
        s = l <= 120 ? (d * 240 + (mx + mn) / 2) / (mx + mn) : (d * 240 + (510 - mx - mn) / 2) / (510 - mx - mn);
        int rd = ((mx - r) * 40 + d / 2) / d, gd = ((mx - g) * 40 + d / 2) / d, bd = ((mx - b) * 40 + d / 2) / d;
        h = r == mx ? bd - gd : g == mx ? 80 + rd - bd : 160 + gd - rd;
        if (h < 0) h += 240;
        if (h > 240) h -= 240;
    }
    if (ph) *ph = (u16)h;
    if (pl) *pl = (u16)l;
    if (ps) *ps = (u16)s;
    return 0;
}
A(w_ColorAdjustLuma)(u32 c, int n, u32 scale)
{
    u16 h, l, s;
    w_ColorRGBToHLS(c, &h, &l, &s);
    int nl = scale ? l + l * n / 1000 : l + n * 240 / 1000;
    if (nl < 0) nl = 0;
    if (nl > 240) nl = 240;
    return w_ColorHLSToRGB(h, (u32)nl, s);
}

/* ================================================================= ole */
static int hexv(WCHAR c) { c = wlow(c); return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }
static int parse_guid(const WCHAR *s, u8 *g)
{
    static const int pos[16] = { 7, 5, 3, 1, 12, 10, 17, 15, 20, 22, 25, 27, 29, 31, 33, 35 };
    if (!s || s[0] != '{' || wlen(s) != 38 || s[37] != '}') return 0;
    for (int i = 0; i < 16; i++) {
        int a = hexv(s[pos[i]]), b = hexv(s[pos[i] + 1]);
        if (a < 0 || b < 0) return 0;
        g[i] = (u8)(a * 16 + b);
    }
    return 1;
}
A(o_IIDFromString)(const WCHAR *s, u8 *g) { if (parse_guid(s, g)) return 0; memset(g, 0, 16); return 0x80070057; }
A(o_CLSIDFromString2)(const WCHAR *s, u8 *g) { if (parse_guid(s, g)) return 0; memset(g, 0, 16); return 0x800401F3; }
A(o_DoDragDrop)(void *d, void *s, u32 ok, u32 *eff) { (void)d; (void)s; (void)ok; if (eff) *eff = 0; return 0x00040101; }   /* DRAGDROP_S_CANCEL */
A(o_VariantCopy)(u16 *dst, const u16 *src)
{
    if (dst != src) CALL1("oleaut32.dll", "VariantClear", dst);
    memcpy(dst, src, 16);
    if (src[0] == 8 && *(const u32 *)(src + 4)) {                /* VT_BSTR: its own copy */
        const WCHAR *b = (const WCHAR *)*(const u32 *)(src + 4);
        *(u32 *)(dst + 4) = CALL2("oleaut32.dll", "SysAllocStringLen", b, ((const u32 *)b)[-1] / 2);
    }
    return 0;
}
A(o_ReleaseStgMedium)(u32 *m) { (void)m; return 0; }
A(s_SHCreateDirectory)(u32 h, const WCHAR *p) { return CALL3("shell32.dll", "SHCreateDirectoryExW", h, p, 0); }
A(s_SHGetDesktopFolder)(u32 *pp) { if (pp) *pp = 0; return 0x80004001; }
A(s_SHCreateItemFromParsingName)(const WCHAR *p, void *b, void *iid, u32 *pp)
{
    (void)b; (void)iid;
    if (!pp) return 0x80070057;
    *pp = 0;
    if (!p || !p[0]) return 0x80070057;
    char a[260]; wl_w2a(p, -1, a, 260); a[259] = 0;
    char nm[WL_PATH]; u32 sz;
    if (!wl_map_path(a, nm)) return 0x80070002;
    (void)sz;
    *pp = (u32)wl_shell_item_new(a);
    return *pp ? 0 : 0x8007000E;
}
A(n_IsNetworkAlive)(u32 *fl) { if (fl) *fl = 1; return 1; }

/* =============================================== dbghelp / misc crt */
A(x_ImageNtHeader)(u8 *base) { return base && base[0] == 'M' && base[1] == 'Z' ? (u32)(base + *(u32 *)(base + 0x3C)) : 0; }
static u32 adjust_fdiv;                       /* msvcrt data export: 0 = no Pentium FDIV fix */
static void c_type_info_dtor(void) { }         /* thiscall, nothing to free */
static void c_terminate(void) { wl_fatal("The program called terminate() after a C++ error."); }

/* ================================= MSVC structured exceptions (SEH) -- */
/* helpers in assembly: run a funclet with the frame's EBP, jump into a
 * frame, call a thiscall member */
u32  wl_call_ebp(u32 fn, u32 ebp);
void wl_jump_frame(u32 addr, u32 esp, u32 ebp) __attribute__((noreturn));
u32  wl_call_this0(u32 fn, u32 self);
u32  wl_call_this1(u32 fn, u32 self, u32 arg);
__asm__(".text\n"
        ".globl wl_call_ebp\nwl_call_ebp:\n"
        "  push %ebp\n  push %ebx\n  push %esi\n  push %edi\n"
        "  mov 20(%esp), %eax\n  mov 24(%esp), %ebp\n"
        "  call *%eax\n"
        "  pop %edi\n  pop %esi\n  pop %ebx\n  pop %ebp\n  ret\n"
        ".globl wl_jump_frame\nwl_jump_frame:\n"
        "  mov 4(%esp), %eax\n  mov 8(%esp), %ecx\n  mov 12(%esp), %ebp\n"
        "  mov %ecx, %esp\n  jmp *%eax\n"
        ".globl wl_call_this0\nwl_call_this0:\n"
        "  mov 4(%esp), %eax\n  mov 8(%esp), %ecx\n  call *%eax\n  ret\n"
        ".globl wl_call_this1\nwl_call_this1:\n"
        "  mov 4(%esp), %eax\n  mov 8(%esp), %ecx\n  push 12(%esp)\n  call *%eax\n  ret\n");

typedef u32 (WINAPI *unwind_fn)(u32 *target, u32 ip, u32 *rec, u32 rv);
static void global_unwind(u32 *frame, u32 *rec) { ((unwind_fn)BI(K32, "RtlUnwind"))(frame, 0, rec, 0); }

/* VC++ frame: [reg-8] saved esp, [reg-4] exception pointers, reg[0] next,
 * reg[1] handler, reg[2] scope table, reg[3] try level; EBP = reg+16.
 * Scope entries: { previous level, filter, handler }; no filter means a
 * __finally block. */
static void local_unwind2(u32 *reg, int stop)
{
    const u32 *scope = (const u32 *)reg[2];
    while ((int)reg[3] != -1 && (int)reg[3] != stop) {
        const u32 *e = scope + 3 * reg[3];
        reg[3] = e[0];
        if (!e[1]) wl_call_ebp(e[2], (u32)(reg + 4));
    }
}
static u32 xptrs[2];
static int c_except_handler3(u32 *rec, u32 *reg, u8 *ctx, void *disp)
{
    (void)disp;
    if (rec[1] & 6) { local_unwind2(reg, -1); return 1; }        /* unwinding */
    xptrs[0] = (u32)rec; xptrs[1] = (u32)ctx;
    reg[-1] = (u32)xptrs;
    const u32 *scope = (const u32 *)reg[2];
    int level = (int)reg[3];
    while (level != -1) {
        const u32 *e = scope + 3 * level;
        if (e[1]) {
            int r = (int)wl_call_ebp(e[1], (u32)(reg + 4));
            if (r < 0) return 0;                                  /* CONTINUE_EXECUTION */
            if (r > 0) {
                global_unwind(reg, rec);
                local_unwind2(reg, level);
                reg[3] = e[0];
                wl_jump_frame(e[2], reg[-2], (u32)(reg + 4));
            }
        }
        level = (int)e[0];
    }
    return 1;                                                     /* continue search */
}
static int c__local_unwind2(u32 *reg, int stop) { local_unwind2(reg, stop); return 0; }

/* ============================================= MSVC C++ exceptions -- */
/* C++ EH frame: [reg-4] saved esp, reg[0] next, reg[1] handler, reg[2]
 * state; EBP = reg+12.  The compiler's per-function stub loads EAX with
 * its FuncInfo and jumps to __CxxFrameHandler. */
typedef struct { u32 magic; int max_state; const int *unwind; u32 ntry; const u32 *trys; } funcinfo_t;
static u32 cur_obj, cur_info;                 /* the exception being handled (for "throw;") */

static void unwind_to(u32 *reg, const funcinfo_t *fi, int target)
{
    int st = (int)reg[2];
    while (st != target && st >= 0 && st < fi->max_state) {
        const int *u = fi->unwind + 2 * st;
        int next = u[0];
        reg[2] = (u32)next;
        if (u[1]) wl_call_ebp((u32)u[1], (u32)(reg + 3));
        st = next;
    }
    reg[2] = (u32)target;
}
static const char *type_name(u32 td) { return td ? (const char *)(td + 8) : ""; }
static u32 adjust_this(u32 obj, const int *pmd)
{
    u32 p = obj;
    if (pmd[1] >= 0) { p = obj + (u32)pmd[1]; p += (u32)*(const int *)(*(u32 *)p + (u32)pmd[2]); }
    return p + (u32)pmd[0];
}
/* does catch clause `h` take an exception thrown with ThrowInfo `ti`?
 * returns the CatchableType that matched (or 1 for catch(...)) */
static u32 match_catch(const u32 *h, u32 ti)
{
    u32 td = h[1];
    if (!td || !type_name(td)[0]) return 1;                      /* catch (...) */
    if (!ti) return 0;
    const u32 *cta = (const u32 *)((const u32 *)ti)[3];
    for (u32 i = 0; i < cta[0]; i++) {
        const u32 *ct = (const u32 *)cta[1 + i];
        if ((ct[0] & 2) && !(h[0] & 8)) continue;                 /* by reference only */
        if (ct[1] == td || !wl_strcmp(type_name(ct[1]), type_name(td))) return (u32)ct;
    }
    return 0;
}
__attribute__((used)) int wl_cxx_handler(const funcinfo_t *fi, u32 *rec, u32 *reg, u8 *ctx, void *disp)
{
    (void)ctx; (void)disp;
    if ((fi->magic & 0xFFFFFFF8u) != 0x19930520u) return 1;
    if (rec[1] & 6) {                                             /* unwinding: run destructors */
        if (fi->max_state) unwind_to(reg, fi, -1);
        return 1;
    }
    if (rec[0] != 0xE06D7363u || rec[4] < 3) return 1;            /* only C++ exceptions are caught */
    u32 obj = rec[6], ti = rec[7];
    if (!ti) { obj = cur_obj; ti = cur_info; rec[6] = obj; rec[7] = ti; }    /* rethrow */
    int st = (int)reg[2];
    for (u32 t = 0; t < fi->ntry; t++) {
        const u32 *tb = fi->trys + 5 * t;                         /* low, high, catchHigh, n, handlers */
        if (st < (int)tb[0] || st > (int)tb[1]) continue;
        const u32 *hs = (const u32 *)tb[4];
        for (u32 k = 0; k < tb[3]; k++) {
            const u32 *h = hs + 4 * k;                            /* adjectives, type, disp, address */
            u32 ct = match_catch(h, ti);
            if (!ct) continue;
            /* the catch object */
            if (ct != 1 && h[1] && h[2]) {
                u32 dst = (u32)(reg + 3) + h[2];
                const u32 *c = (const u32 *)ct;
                u32 src = adjust_this(obj, (const int *)(c + 2));
                if (h[0] & 8) *(u32 *)dst = src;
                else if ((c[0] & 1) || !c[6]) memcpy((void *)dst, (void *)src, c[5]);
                else wl_call_this1(c[6], dst, src);
            }
            global_unwind(reg, rec);
            unwind_to(reg, fi, (int)tb[0]);
            reg[2] = tb[1] + 1;
            u32 save_obj = cur_obj, save_info = cur_info;
            cur_obj = obj; cur_info = ti;
            u32 cont = wl_call_ebp(h[3], (u32)(reg + 3));
            /* the catch block finished: the exception object dies */
            if (ti && ((const u32 *)ti)[1] && obj) wl_call_this0(((const u32 *)ti)[1], obj);
            cur_obj = save_obj; cur_info = save_info;
            wl_jump_frame(cont, reg[-1], (u32)(reg + 3));
        }
    }
    return 1;
}
void wl_cxx_frame_handler(void);
__asm__(".text\n.globl wl_cxx_frame_handler\nwl_cxx_frame_handler:\n"
        "  push 16(%esp)\n  push 16(%esp)\n  push 16(%esp)\n  push 16(%esp)\n"
        "  push %eax\n  call wl_cxx_handler\n  add $20, %esp\n  ret\n");

#define E(n, f) { n, (void *)f }
/* --------------------------------------------- shell folders -- */
/* every CSIDL / KNOWNFOLDERID gets a real place on the stick */
static const char *csidl_path(int c)
{
    switch (c & 0xFF) {
    case 0x05: case 0x2E: return "C:\\Documents";                 /* Personal, Common Documents */
    case 0x0D: case 0x35: return "C:\\Music";
    case 0x27: case 0x36: return "C:\\Pictures";
    case 0x0E: case 0x37: return "C:\\Videos";
    case 0x00: case 0x10: case 0x19: return "C:\\WinLite\\Desktop";
    case 0x1A: case 0x1C: case 0x23: return "C:\\WinLite\\AppData";
    case 0x26: case 0x2A: return "C:\\Program Files";
    case 0x2B: case 0x2C: return "C:\\Program Files\\Common Files";
    case 0x24: return "C:\\Windows";
    case 0x25: case 0x29: return "C:\\Windows\\System32";
    case 0x14: return "C:\\Windows\\Fonts";
    case 0x02: case 0x17: return "C:\\WinLite\\Start Menu\\Programs";
    case 0x0B: case 0x16: return "C:\\WinLite\\Start Menu";
    case 0x07: case 0x18: return "C:\\WinLite\\Start Menu\\Programs\\Startup";
    case 0x08: return "C:\\WinLite\\Recent";
    case 0x06: return "C:\\WinLite\\Favorites";
    case 0x20: case 0x21: case 0x22: return "C:\\WinLite\\Temp";
    case 0x28: return "C:\\";                                     /* Profile */
    }
    return "C:\\WinLite";
}
static int known_csidl(const u32 *g)
{
    if (!g) return -1;
    switch (g[0]) {
    case 0x905E63B6: return 0x26; case 0x7C5A40EF: return 0x2A; case 0xFDD39AD0: return 0x05;
    case 0x3EB685DB: return 0x1A; case 0xF1B32785: return 0x1C; case 0x62AB5D82: return 0x23;
    case 0xB4BFCC3A: return 0x10; case 0xC4AA340D: return 0x19; case 0xA77F5D77: return 0x02;
    case 0x0139D44E: return 0x17; case 0x625B53C3: return 0x0B; case 0xA4115719: return 0x16;
    case 0x374DE290: return -2;   /* Downloads */
    case 0x4BD8D571: return 0x0D; case 0x33E28130: return 0x27; case 0x18989B1D: return 0x0E;
    case 0xF38BF404: return 0x24; case 0x1AC14E77: return 0x25; case 0xB97D20BB: return 0x07;
    case 0x6D809377: return 0x2B; case 0xDE974D24: return 0x2B;
    }
    return 0x1C;
}
static void csidl_create(const char *p)
{
    /* each level, so the installer's later checks see the folders */
    char b[260]; int l = (int)wl_strlen(p); if (l > 259) l = 259;
    for (int i = 3; i <= l; i++)
        if (i == l || p[i] == '\\') { memcpy(b, p, (size_t)i); b[i] = 0; CALL2("kernel32.dll", "CreateDirectoryA", b, 0); }
}
static const char *folder_for(int c)
{
    const char *p = c == -2 ? "C:\\Downloads" : csidl_path(c);
    if (c >= 0 && (c & 0x8000)) csidl_create(p);
    return p;
}
A(x_SHGetFolderPathA)(u32 h, int c, u32 tok, u32 f, char *p) { (void)h; (void)tok; (void)f; if (!p) return 0x80070057; wl_strcpy(p, folder_for(c)); return 0; }
A(x_SHGetFolderPathW)(u32 h, int c, u32 tok, u32 f, WCHAR *p) { (void)h; (void)tok; (void)f; if (!p) return 0x80070057; wl_a2w(folder_for(c), -1, p, 260); return 0; }
A(x_SHGetSpecialFolderPathA)(u32 h, char *p, int c, u32 cr) { (void)h; if (!p) return 0; wl_strcpy(p, folder_for(c | (cr ? 0x8000 : 0))); return 1; }
A(x_SHGetSpecialFolderPathW)(u32 h, WCHAR *p, int c, u32 cr) { (void)h; if (!p) return 0; wl_a2w(folder_for(c | (cr ? 0x8000 : 0)), -1, p, 260); return 1; }
A(x_SHGetKnownFolderPath)(const u32 *id, u32 f, u32 t, WCHAR **out)
{
    (void)t;
    int c = known_csidl(id);
    const char *p = folder_for(c < 0 ? c : (int)(c | ((f & 0x8000) ? 0x8000 : 0)));
    WCHAR *w = (WCHAR *)CALL1("ole32.dll", "CoTaskMemAlloc", 520);
    wl_a2w(p, -1, w, 260);
    if (out) *out = w;
    return 0;
}
/* an ITEMIDLIST of one item: { cb=6, 'WL', csidl } + the 0 terminator */
static void *make_pidl(int c)
{
    u16 *l = (u16 *)CALL1("ole32.dll", "CoTaskMemAlloc", 8);
    l[0] = 6; l[1] = 0x4C57; l[2] = (u16)c; l[3] = 0;
    return l;
}
static const char *pidl_path(const u16 *l)
{
    if (l && l[0] == 6 && l[1] == 0x4C57) return folder_for((short)l[2]);
    if (l && l[0] > 4 && l[1] == 0x4C58) return (const char *)(l + 2);         /* a file path pidl */
    return "C:\\WinLite";
}
A(x_SHCloneSpecialIDList)(u32 h, int c, u32 cr) { (void)h; folder_for(c | (cr ? 0x8000 : 0)); return (u32)make_pidl(c & 0xFF); }
A(x_SHGetSpecialFolderLocation)(u32 h, int c, void **out) { (void)h; if (!out) return 0x80070057; *out = make_pidl(c & 0xFF); return 0; }
A(x_SHGetFolderLocation)(u32 h, int c, u32 t, u32 r, void **out) { (void)h; (void)t; (void)r; if (!out) return 0x80070057; *out = make_pidl(c & 0xFF); return 0; }
A(x_SHGetKnownFolderIDList)(const u32 *id, u32 f, u32 t, void **out) { (void)f; (void)t; if (!out) return 0x80070057; *out = make_pidl(known_csidl(id) & 0xFF); return 0; }
A(x_SHGetPathFromIDListA)(const u16 *l, char *p) { if (!p) return 0; wl_strncpy0(p, pidl_path(l), 260); return 1; }
A(x_SHGetPathFromIDListW)(const u16 *l, WCHAR *p) { if (!p) return 0; wl_a2w(pidl_path(l), -1, p, 260); return 1; }
A(x_SHGetPathFromIDListEx)(const u16 *l, WCHAR *p, u32 n, u32 f) { (void)f; if (!p) return 0; wl_a2w(pidl_path(l), -1, p, (int)n); return 1; }
A(x_IsOS)(u32 os)
{
    switch (os) {
    case 1: case 7: case 13: case 18: case 19: case 25: case 37: return 1;   /* NT, 2000+, XP+, ... */
    }
    return 0;
}
A(x_IsUserAnAdmin)(void) { return 1; }

/* no printers: an empty, successful enumeration */
A(x_EnumPrinters)(u32 fl, void *nm, u32 lvl, void *buf, u32 cb, u32 *need, u32 *ret)
{ (void)fl; (void)nm; (void)lvl; (void)buf; (void)cb; if (need) *need = 0; if (ret) *ret = 0; return 1; }
const wl_export_t wl_exp_extra[] = {
    E("SHGetFolderPathA", x_SHGetFolderPathA), E("SHGetFolderPathW", x_SHGetFolderPathW),
    E("SHGetSpecialFolderPathA", x_SHGetSpecialFolderPathA), E("SHGetSpecialFolderPathW", x_SHGetSpecialFolderPathW),
    E("SHGetKnownFolderPath", x_SHGetKnownFolderPath), E("SHGetKnownFolderIDList", x_SHGetKnownFolderIDList),
    E("SHGetSpecialFolderLocation", x_SHGetSpecialFolderLocation), E("SHGetFolderLocation", x_SHGetFolderLocation),
    E("SHGetPathFromIDListA", x_SHGetPathFromIDListA), E("SHGetPathFromIDListW", x_SHGetPathFromIDListW),
    E("SHGetPathFromIDList", x_SHGetPathFromIDListA), E("SHGetPathFromIDListEx", x_SHGetPathFromIDListEx),
    E("shell32#89", x_SHCloneSpecialIDList), E("SHCloneSpecialIDList", x_SHCloneSpecialIDList),
    E("shell32#680", x_IsUserAnAdmin), E("IsUserAnAdmin", x_IsUserAnAdmin), E("shlwapi#437", x_IsOS), E("IsOS", x_IsOS),
    E("EnumPrintersA", x_EnumPrinters), E("EnumPrintersW", x_EnumPrinters),
    /* kernel32 */
    E("GetDiskFreeSpaceW", k_GetDiskFreeSpaceW), E("GetShortPathNameW", k_GetShortPathNameW), E("GetLongPathNameW", k_GetLongPathNameW),
    E("GetLogicalDriveStringsW", k_GetLogicalDriveStringsW), E("GetVolumeInformationW", k_GetVolumeInformationW),
    E("GetCompressedFileSizeW", k_GetCompressedFileSizeW), E("SearchPathW", k_SearchPathW), E("CopyFileExW", k_CopyFileExW),
    E("ReplaceFileW", k_ReplaceFileW), E("DosDateTimeToFileTime", k_DosDateTimeToFileTime), E("FileTimeToDosDateTime", k_FileTimeToDosDateTime),
    E("SystemTimeToTzSpecificLocalTime", k_SystemTimeToTzSpecificLocalTime), E("GetThreadTimes", k_GetThreadTimes),
    E("EnumSystemLocalesW", k_EnumSystemLocalesW), E("GetStringTypeExA", k_GetStringTypeExA),
    E("InitOnceBeginInitialize", k_InitOnceBeginInitialize), E("InitOnceComplete", k_InitOnceComplete),
    E("CreateThreadpoolWork", k_CreateThreadpoolWork), E("SubmitThreadpoolWork", k_SubmitThreadpoolWork),
    E("WaitForThreadpoolWorkCallbacks", k_WaitForThreadpoolWorkCallbacks), E("CloseThreadpoolWork", k_CloseThreadpoolWork),
    E("FreeLibraryWhenCallbackReturns", x_Zero2), E("GetApplicationRestartSettings", k_GetApplicationRestartSettings),
    E("RegisterApplicationRestart", x_Zero2), E("UnregisterApplicationRestart", x_Zero),
    E("FlashWindowEx", x_FlashWindowEx), E("ToAsciiEx", x_ToAsciiEx), E("EnumDisplaySettingsExA", x_EnumDisplaySettingsExA),
    E("SetSystemPaletteUse", x_SetSystemPaletteUse), E("AddFontResourceExA", x_AddFontResourceExA), E("AddFontResourceExW", x_AddFontResourceExW),
    E("EnumFontFamiliesExA", x_EnumFontFamiliesExA), E("RegDeleteKeyExA", x_RegDeleteKeyExA), E("RegDeleteKeyExW", x_RegDeleteKeyExW),
    E("ReportEventA", x_ReportEventA), E("ReportEventW", x_ReportEventA), E("CoInitializeSecurity", x_CoInitializeSecurity),
    E("StackWalk64", x_StackWalk64), E("StackWalk", x_StackWalk64), E("DirectDrawEnumerateExA", x_DirectDrawEnumerateExA), E("DirectDrawEnumerateExW", x_DirectDrawEnumerateExW),
    E("EventWriteTransfer", x_Zero7), E("SymFromAddr", x_Zero5b), E("SymGetLineFromAddr64", x_Zero5b), E("WSAIoctl", x_WSAfail9),
    E("InitializeSListHead", x_InitializeSListHead), E("InterlockedPushEntrySList", x_InterlockedPushEntrySList),
    E("InterlockedPopEntrySList", x_InterlockedPopEntrySList), E("InterlockedFlushSList", x_InterlockedFlushSList),
    E("RtlInitializeSListHead", x_InitializeSListHead), E("RtlInterlockedFlushSList", x_InterlockedFlushSList), E("QueryDepthSList", x_QueryDepthSList),
    E("GetPrivateProfileSectionNamesW", x_GetPrivateProfileSectionNamesW), E("GetPrivateProfileSectionNamesA", x_GetPrivateProfileSectionNamesA),
    E("GetPrivateProfileSectionW", k_GetPrivateProfileSectionW), E("WritePrivateProfileSectionW", k_WritePrivateProfileSectionW),
    E("GetDateFormatA", k_GetDateFormatA), E("GetDateFormatW", k_GetDateFormatW), E("GetTimeFormatA", k_GetTimeFormatA),
    E("GetTimeFormatW", k_GetTimeFormatW), E("GetDateFormatEx", k_GetDateFormatEx), E("GetTimeFormatEx", k_GetTimeFormatEx),
    E("CancelIo", x_One1), E("GetOverlappedResult", x_Unsup4), E("DeviceIoControl", x_Unsup8),
    E("GetCommState", x_Unsup2), E("SetCommState", x_Unsup2), E("SetCommTimeouts", x_Unsup2), E("SetCommBreak", x_Unsup1),
    E("ClearCommBreak", x_Unsup1), E("CreatePipe", x_Unsup4), E("CreateNamedPipeA", x_Inval8), E("CreateNamedPipeW", x_Inval8),
    E("ConnectNamedPipe", x_Unsup2), E("WaitNamedPipeA", x_Unsup2), E("WaitNamedPipeW", x_Unsup2),
    E("OpenEventW", x_Unsup3), E("OpenFileMappingW", x_Unsup3), E("OpenFileMappingA", x_Unsup3),
    E("CreateToolhelp32Snapshot", x_Inval2), E("Process32FirstW", x_Unsup2), E("Process32NextW", x_Unsup2),
    E("Process32First", x_Unsup2), E("Process32Next", x_Unsup2),
    E("FindFirstChangeNotificationW", x_Inval3), E("FindFirstChangeNotificationA", x_Inval3), E("FindNextChangeNotification", x_Unsup1),
    E("FindCloseChangeNotification", x_One1), E("ReadDirectoryChangesW", x_Unsup8), E("FindFirstStreamW", x_Inval4),
    E("GetFinalPathNameByHandleW", x_Unsup4), E("QueueUserAPC", x_Unsup3),
    /* advapi32 */
    E("CopySid", a_CopySid), E("EqualSid", a_EqualSid), E("SetSecurityDescriptorOwner", x_One3), E("IsTextUnicode", a_IsTextUnicode),
    E("RegEnumKeyW", a_RegEnumKeyW), E("RegGetValueW", a_RegGetValueW), E("RegQueryInfoKeyW", a_RegQueryInfoKeyW),
    E("CryptCreateHash", x_Unsup5), E("CryptHashData", x_Unsup4), E("CryptGetHashParam", x_Unsup5), E("CryptDestroyHash", x_One1),
    E("GetFileSecurityW", x_Unsup5), E("SetFileSecurityW", x_One3), E("LookupAccountNameW", x_Unsup7_dummy),
    E("LsaOpenPolicy", x_Efail4), E("LsaClose", x_Zero1), E("LsaAddAccountRights", x_Efail4),
    /* user32 */
    E("MessageBoxIndirectW", u_MessageBoxIndirectW), E("FindWindowExW", u_FindWindowExW), E("CharPrevExA", u_CharPrevExA),
    E("IsCharLowerW", u_IsCharLowerW), E("IsCharUpperW", u_IsCharUpperW), E("InsertMenuItemW", u_InsertMenuItemW),
    E("GetMenuItemInfoW", u_GetMenuItemInfoW), E("GetMenuStringW", u_GetMenuStringW), E("SetMenuItemBitmaps", x_One5),
    E("GetMenuBarInfo", x_Unsup4), E("ChangeClipboardChain", x_Zero2), E("SetClipboardViewer", x_Zero1),
    E("DrawAnimatedRects", x_One4), E("NotifyWinEvent", x_Zero4), E("mouse_event", x_Zero5),
    /* comctl32 */
    E("SetWindowSubclass", c_SetWindowSubclass), E("GetWindowSubclass", c_GetWindowSubclass), E("RemoveWindowSubclass", c_RemoveWindowSubclass),
    E("DefSubclassProc", c_DefSubclassProc), E("LoadIconMetric", c_LoadIconMetric), E("CreateMappedBitmap", c_CreateMappedBitmap),
    E("comctl32#410", c_SetWindowSubclass), E("comctl32#411", c_GetWindowSubclass), E("comctl32#412", c_RemoveWindowSubclass),
    E("comctl32#413", c_DefSubclassProc), E("comctl32#380", c_LoadIconMetric), E("comctl32#381", c_LoadIconWithScaleDown), E("LoadIconWithScaleDown", c_LoadIconWithScaleDown), E("comctl32#8", c_CreateMappedBitmap),
    E("CreateStatusWindowW", c_CreateStatusWindowW),
    E("ImageList_BeginDrag", x_Zero4), E("ImageList_DragEnter", x_Zero3), E("ImageList_DragMove", x_Zero2), E("ImageList_DragShowNolock", x_Zero1),
    E("ImageList_EndDrag", x_Zero), E("ImageList_GetIcon", x_Zero3), E("ImageList_GetImageInfo", x_Zero3),
    E("ImageList_SetIconSize", x_One3),
    /* comdlg32 */
    E("PageSetupDlgW", x_Zero1),
    /* gdi32 */
    E("DPtoLP", x_One3), E("StartDocW", g_StartDocW), E("EndDoc", x_Zero1), E("StartPage", x_Zero1), E("EndPage", x_Zero1),
    E("EnumFontFamiliesExW", x_One5), E("EnumFontsW", x_One4), E("GetCharABCWidthsFloatA", x_Zero4), E("GetCharABCWidthsFloatW", x_Zero4),
    E("GetCharacterPlacementW", g_GetCharacterPlacementW), E("GetOutlineTextMetricsA", x_Zero3), E("GetOutlineTextMetricsW", x_Zero3),
    E("TranslateCharsetInfo", x_Zero3), E("UpdateColors", x_One1),
    /* imm32 */
    E("ImmEscapeW", x_Zero4), E("ImmSetCandidateWindow", x_One2), E("ImmSetCompositionFontA", x_One2), E("ImmSetCompositionFontW", x_One2),
    E("ImmSetCompositionStringW", x_Zero6),
    /* shell32 */
    E("shell32#165", s_SHCreateDirectory), E("SHCreateDirectory", s_SHCreateDirectory), E("shell32#180", x_Zero5),
    E("DragQueryPoint", x_Zero2), E("ExtractIconExW", x_Zero5), E("ExtractIconExA", x_Zero5), E("SHAddToRecentDocs", x_Zero2),
    E("SHCreateItemFromParsingName", s_SHCreateItemFromParsingName), E("SHGetDataFromIDListW", x_Efail5), E("SHGetDesktopFolder", s_SHGetDesktopFolder),
    /* shlwapi */
    E("PathAppendW", w_PathAppendW), E("PathCombineW", w_PathCombineW), E("PathAddExtensionW", w_PathAddExtensionW),
    E("PathRemoveExtensionW", w_PathRemoveExtensionW), E("PathRenameExtensionW", w_PathRenameExtensionW), E("PathStripPathW", w_PathStripPathW),
    E("PathIsRelativeW", w_PathIsRelativeW), E("PathIsRootW", w_PathIsRootW), E("PathIsUNCW", w_PathIsUNCW),
    E("PathGetDriveNumberW", w_PathGetDriveNumberW), E("PathStripToRootW", w_PathStripToRootW), E("PathIsDirectoryW", w_PathIsDirectoryW),
    E("PathIsPrefixW", w_PathIsPrefixW), E("PathCommonPrefixW", w_PathCommonPrefixW), E("PathQuoteSpacesW", w_PathQuoteSpacesW),
    E("PathUnquoteSpacesW", w_PathUnquoteSpacesW), E("PathCanonicalizeW", w_PathCanonicalizeW), E("PathMatchSpecW", w_PathMatchSpecW),
    E("PathCompactPathExW", w_PathCompactPathExW), E("PathRelativePathToW", w_PathRelativePathToW),
    E("PathUnExpandEnvStringsW", w_PathUnExpandEnvStringsW), E("SHAutoComplete", x_Zero2),
    E("StrCpyW", w_StrCpyW), E("StrCpyNW", w_StrCpyNW), E("StrCatW", w_StrCatW), E("StrNCatW", w_StrNCatW), E("StrCatBuffW", w_StrCatBuffW),
    E("StrCatBuffA", w_StrCatBuffA), E("StrCmpW", w_StrCmpW), E("StrCmpNIW", w_StrCmpNIW), E("StrCmpNA", w_StrCmpNA),
    E("StrChrW", w_StrChrW), E("StrChrIW", w_StrChrIW), E("StrChrIA", w_StrChrIA), E("StrRChrW", w_StrRChrW),
    E("StrStrW", w_StrStrW), E("StrStrIW", w_StrStrIW), E("StrStrA", w_StrStrA), E("StrDupW", w_StrDupW),
    E("StrTrimW", w_StrTrimW), E("StrTrimA", w_StrTrimA), E("StrFormatByteSizeW", w_StrFormatByteSizeW), E("StrRetToBufW", w_StrRetToBufW),
    E("UrlEscapeW", w_UrlEscapeW), E("UrlUnescapeW", w_UrlUnescapeW), E("AssocQueryStringW", w_AssocQueryStringW),
    E("ColorHLSToRGB", w_ColorHLSToRGB), E("ColorRGBToHLS", w_ColorRGBToHLS), E("ColorAdjustLuma", w_ColorAdjustLuma),
    /* ole32 / oleaut32 */
    E("IIDFromString", o_IIDFromString), E("CLSIDFromString", o_CLSIDFromString2), E("CLSIDFromProgID", x_Efail2),
    E("DoDragDrop", o_DoDragDrop), E("ReleaseStgMedium", o_ReleaseStgMedium), E("VariantCopy", o_VariantCopy), E("oleaut32#10", o_VariantCopy),
    /* uxtheme: no themes, programs draw the classic way */
    E("DrawThemeBackground", x_Efail6), E("DrawThemeParentBackground", x_Efail3), E("DrawThemeTextEx", x_Efail9),
    E("GetThemeBackgroundContentRect", x_Efail6), E("GetThemeFont", x_Efail6), E("GetThemePartSize", x_Efail7),
    E("GetThemeTransitionDuration", x_Efail6), E("BeginBufferedAnimation", x_Zero8), E("EndBufferedAnimation", x_Efail2),
    E("BufferedPaintRenderAnimation", x_Zero2), E("BufferedPaintStopAllAnimations", x_Efail1),
    /* crypt32 / wintrust / wininet / sensapi: no certificates, no Windows network */
    E("CertCloseStore", x_One2), E("CertFindCertificateInStore", x_Zero6), E("CertGetCertificateContextProperty", x_Unsup4),
    E("CertGetNameStringW", x_Zero6_one), E("CertNameToStrW", x_Zero5_one), E("CryptMsgClose", x_One1), E("CryptMsgGetParam", x_Unsup5),
    E("CryptQueryObject", x_Unsup11), E("WinVerifyTrust", x_TrustNoSig), E("InternetCrackUrlW", x_Unsup4),
    E("IsNetworkAlive", n_IsNetworkAlive), E("IsDestinationReachableW", x_Zero2),
    /* dbghelp */
    E("ImageNtHeader", x_ImageNtHeader),
    /* msvcrt: exception runtime and C++ bits */
    E("_except_handler3", c_except_handler3), E("_local_unwind2", c__local_unwind2),
    E("__CxxFrameHandler", wl_cxx_frame_handler), E("__CxxFrameHandler2", wl_cxx_frame_handler), E("__CxxFrameHandler3", wl_cxx_frame_handler),
    E("_adjust_fdiv", &adjust_fdiv), E("??1type_info@@UAE@XZ", c_type_info_dtor), E("?terminate@@YAXXZ", c_terminate),
    { 0, 0 }
};
