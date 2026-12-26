/* wl_more.c -- the third wave of Win32 functions, found by scanning the
 * imports of Google's Chrome installer (an updater built from Chromium):
 * processor/process information, I/O completion ports, thread-pool waits,
 * address waits, resource enumeration, WinHTTP on top of the PicoOS
 * network stack, terminal-services sessions, user environments, the
 * oleaut32 SAFEARRAY functions and a few ntdll queries.
 *
 * Written from the documented behaviour.  Things PicoOS has no equivalent
 * for (job objects, named pipes, other processes' memory) succeed where
 * Windows would let an ordinary program carry on, and fail the documented
 * way otherwise.
 */
#include "wl.h"

#define A(n) static u32 WINAPI n
#define BI(dll, fn) wl_builtin(dll, fn)
typedef u32 (WINAPI *f0)(void);
typedef u32 (WINAPI *f1)(u32);
typedef u32 (WINAPI *f2)(u32, u32);
typedef u32 (WINAPI *f4)(u32, u32, u32, u32);
typedef u32 (WINAPI *f6)(u32, u32, u32, u32, u32, u32);
#define K32 "kernel32.dll"

enum { HT_PORT = 40, HT_WAITREG, HT_HTTP };

/* ------------------------------------------------- process / system -- */
A(m_IsWow64Process)(u32 h, u32 *b) { (void)h; if (b) *b = 0; return 1; }
A(m_IsWow64Process2)(u32 h, u16 *pm, u16 *nm) { (void)h; if (pm) *pm = 0; if (nm) *nm = 0x14C; return 1; }
A(m_GetProcessId)(u32 h)
{
    if (h == 0xFFFFFFFF || h == 0) return wl_pid;
    wl_child_t *c = wl_handle_get(h, HT_PROCESS);
    return c && c->pid ? c->pid : (c ? 0x200 + (h & 0xFFF) : wl_pid);
}
A(m_QueryFullProcessImageNameW)(u32 h, u32 fl, WCHAR *buf, u32 *n)
{
    (void)h; (void)fl;
    if (!buf || !n) { wl_set_error(87); return 0; }
    u32 r = ((f4)BI(K32, "GetModuleFileNameW"))(0, (u32)buf, *n, 0);
    if (!r || r >= *n) { wl_set_error(122); return 0; }
    *n = r;
    return 1;
}
A(m_QueryFullProcessImageNameA)(u32 h, u32 fl, char *buf, u32 *n)
{
    (void)h; (void)fl;
    if (!buf || !n) { wl_set_error(87); return 0; }
    u32 r = ((f4)BI(K32, "GetModuleFileNameA"))(0, (u32)buf, *n, 0);
    if (!r || r >= *n) { wl_set_error(122); return 0; }
    *n = r;
    return 1;
}
A(m_K32GetModuleInformation)(u32 p, u32 hmod, u32 *mi, u32 cb)
{
    (void)p;
    wl_module_t *m = wl_module_of(hmod);
    if (!m || !mi || cb < 12) { wl_set_error(87); return 0; }
    mi[0] = (u32)m->base; mi[1] = m->size; mi[2] = m->entry ? (u32)m->base + m->entry : 0;
    return 1;
}
/* SYSTEM_LOGICAL_PROCESSOR_INFORMATION (24 bytes on x86): one entry per
 * core, plus the package.  WinLite runs a program on one core. */
A(m_GetLogicalProcessorInformation)(u32 *buf, u32 *len)
{
    if (!len) { wl_set_error(87); return 0; }
    u32 need = 2 * 24;
    if (!buf || *len < need) { *len = need; wl_set_error(122); return 0; }
    memset(buf, 0, need);
    buf[0] = 1; buf[1] = 0; ((u8 *)buf)[8] = 0;   /* RelationProcessorCore */
    buf[6] = 1; buf[7] = 3;                        /* RelationProcessorPackage */
    *len = need;
    return 1;
}
/* SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX: Relationship(4) Size(4) then a
 * PROCESSOR_RELATIONSHIP: Flags(1) EfficiencyClass(1) Reserved(20)
 * GroupCount(2) GROUP_AFFINITY{Mask(4) Group(2) Reserved(6)} */
A(m_GetLogicalProcessorInformationEx)(u32 rel, u8 *buf, u32 *len)
{
    if (!len) { wl_set_error(87); return 0; }
    u32 one = 8 + 24 + 12;
    int core = rel == 0 || rel == 0xFFFF, pkg = rel == 3 || rel == 0xFFFF;
    u32 need = (u32)(core + pkg) * one;
    if (!need) { *len = 0; return 1; }
    if (!buf || *len < need) { *len = need; wl_set_error(122); return 0; }
    memset(buf, 0, need);
    u8 *p = buf;
    if (core) { *(u32 *)p = 0; *(u32 *)(p + 4) = one; *(u16 *)(p + 30) = 1; *(u32 *)(p + 32) = 1; p += one; }
    if (pkg) { *(u32 *)p = 3; *(u32 *)(p + 4) = one; *(u16 *)(p + 30) = 1; *(u32 *)(p + 32) = 1; }
    *len = need;
    return 1;
}
A(m_GetCurrentThreadStackLimits)(u32 *lo, u32 *hi)
{
    u8 *t = wl_teb();
    if (lo) *lo = t ? *(u32 *)(t + 8) : 0;
    if (hi) *hi = t ? *(u32 *)(t + 4) : 0;
    return 0;
}
A(m_GetProductInfo)(u32 a, u32 b, u32 c, u32 d, u32 *t) { (void)a; (void)b; (void)c; (void)d; if (t) *t = 0x30; return 1; }
static u32 ui_langs(u32 *num, WCHAR *buf, u32 *len)
{
    if (!len) { wl_set_error(87); return 0; }
    if (num) *num = 1;
    if (!buf) { *len = 7; return 1; }
    if (*len < 7) { *len = 7; wl_set_error(122); return 0; }
    wl_a2w("en-US", -1, buf, 6); buf[6] = 0;
    *len = 7;
    return 1;
}
A(m_GetUserPreferredUILanguages)(u32 fl, u32 *num, WCHAR *buf, u32 *len) { (void)fl; return ui_langs(num, buf, len); }
A(m_GetThreadPreferredUILanguages)(u32 fl, u32 *num, WCHAR *buf, u32 *len) { (void)fl; return ui_langs(num, buf, len); }
A(m_TzSpecificLocalTimeToSystemTime)(void *tz, const u16 *lt, u16 *st)
{ (void)tz; if (!lt || !st) { wl_set_error(87); return 0; } memcpy(st, lt, 16); return 1; }   /* PicoOS keeps UTC */
A(m_QueryThreadCycleTime)(u32 h, u32 *c)
{
    (void)h;
    if (!c) { wl_set_error(87); return 0; }
    u32 lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    c[0] = lo; c[1] = hi;
    return 1;
}
A(m_One2)(u32 a, u32 b) { (void)a; (void)b; return 1; }
A(m_One3)(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; return 1; }
A(m_One4)(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return 1; }
A(m_Zero1)(u32 a) { (void)a; return 0; }
A(m_Zero)(void) { return 0; }
A(m_GetProcessInformation)(u32 h, u32 cls, void *b, u32 n) { (void)h; (void)cls; (void)b; (void)n; wl_set_error(87); return 0; }
A(m_GetProcessMitigationPolicy)(u32 h, u32 pol, void *b, u32 n) { (void)h; (void)pol; if (b) memset(b, 0, n); return 1; }
A(m_ReadProcessMemory)(u32 h, const void *a, void *b, u32 n, u32 *got)
{
    (void)h;                                         /* WinLite runs one process: its own memory */
    if (!a || !b) { wl_set_error(299); return 0; }
    memcpy(b, a, n);
    if (got) *got = n;
    return 1;
}
/* PROC_THREAD_ATTRIBUTE_LIST: opaque; programs only size, fill and pass it */
A(m_InitializeProcThreadAttributeList)(void *l, u32 n, u32 fl, u32 *size)
{
    (void)fl;
    if (!size) { wl_set_error(87); return 0; }
    u32 need = 16 + n * 16;
    if (!l || *size < need) { *size = need; wl_set_error(122); return 0; }
    memset(l, 0, need);
    return 1;
}
A(m_UpdateProcThreadAttribute)(void *l, u32 fl, u32 attr, void *v, u32 n, void *pv, void *rs)
{ (void)l; (void)fl; (void)attr; (void)v; (void)n; (void)pv; (void)rs; return 1; }
A(m_DeleteProcThreadAttributeList)(void *l) { (void)l; return 0; }
A(m_GetGuiResources)(u32 h, u32 fl) { (void)h; (void)fl; return 16; }

/* ------------------------------------------------------ file handles -- */
A(m_GetFileInformationByHandleEx)(u32 h, u32 cls, u32 *b, u32 n)
{
    if (!b) { wl_set_error(87); return 0; }
    u32 hi = 0, lo = ((f2)BI(K32, "GetFileSize"))(h, (u32)&hi);
    if (lo == 0xFFFFFFFF) { wl_set_error(6); return 0; }
    if (cls == 0) {                                   /* FileBasicInfo: 4 times + attributes */
        if (n < 40) { wl_set_error(24); return 0; }
        memset(b, 0, 40);
        ((f4)BI(K32, "GetFileTime"))(h, (u32)(b + 0), (u32)(b + 2), (u32)(b + 4));
        b[6] = b[4]; b[7] = b[5];
        b[8] = 0x80;                                  /* FILE_ATTRIBUTE_NORMAL */
        return 1;
    }
    if (cls == 1) {                                   /* FileStandardInfo */
        if (n < 24) { wl_set_error(24); return 0; }
        memset(b, 0, 24);
        b[0] = (lo + 4095) & ~4095u; b[2] = lo; b[4] = 1;
        return 1;
    }
    if (cls == 6) { if (n < 16) { wl_set_error(24); return 0; } memset(b, 0, 16); return 1; }   /* FileAttributeTagInfo */
    wl_set_error(87);
    return 0;
}
A(m_SetFileInformationByHandle)(u32 h, u32 cls, u32 *b, u32 n)
{
    (void)n;
    if (cls == 5 && b) {                               /* FileEndOfFileInfo */
        typedef u32 (WINAPI *sp)(u32, u32, u32 *, u32);
        ((sp)BI(K32, "SetFilePointer"))(h, b[0], 0, 0);
        return ((f1)BI(K32, "SetEndOfFile"))(h);
    }
    return 1;                                          /* times, disposition: accepted */
}
A(m_CancelIoEx)(u32 h, void *ov) { (void)h; (void)ov; wl_set_error(1168); return 0; }   /* nothing pending */
A(m_PeekNamedPipe)(u32 h, void *b, u32 n, u32 *r, u32 *av, u32 *left)
{ (void)h; (void)b; (void)n; if (r) *r = 0; if (av) *av = 0; if (left) *left = 0; wl_set_error(6); return 0; }
A(m_NoPipe2)(u32 h, u32 *id) { (void)h; if (id) *id = 0; wl_set_error(50); return 0; }

/* ---------------------------------------------------- resources -- */
static WCHAR res_name_buf[8][130];
A(m_EnumResourceNamesW)(u32 hmod, const WCHAR *type, u32 cb, u32 param)
{
    wl_module_t *m = wl_module_of(hmod);
    if (!m || m->builtin || !m->res_rva) { wl_set_error(1812); return 0; }
    u8 *root = m->base + m->res_rva;
    u16 nn = *(u16 *)(root + 12), ni = *(u16 *)(root + 14);
    u8 *e = root + 16, *tdir = 0;
    for (u32 i = 0; i < (u32)nn + ni; i++, e += 8) {
        u32 id = *(u32 *)e, off = *(u32 *)(e + 4);
        int match;
        if ((u32)type < 0x10000) match = !(id & 0x80000000u) && (id & 0xFFFF) == (u32)type;
        else {
            if (!(id & 0x80000000u)) continue;
            u16 *s = (u16 *)(root + (id & 0x7FFFFFFF));
            match = 1;
            u32 l = s[0], k = 0;
            for (; k < l; k++) { WCHAR a = s[1 + k], b = type[k]; if (a >= 'a' && a <= 'z') a -= 32; if (b >= 'a' && b <= 'z') b -= 32; if (a != b) { match = 0; break; } }
            if (match && type[l]) match = 0;
        }
        if (match && (off & 0x80000000u)) { tdir = root + (off & 0x7FFFFFFF); break; }
    }
    if (!tdir) { wl_set_error(1813); return 0; }
    nn = *(u16 *)(tdir + 12); ni = *(u16 *)(tdir + 14);
    e = tdir + 16;
    typedef u32 (WINAPI *enumcb)(u32, const WCHAR *, const WCHAR *, u32);
    for (u32 i = 0; i < (u32)nn + ni; i++, e += 8) {
        u32 id = *(u32 *)e;
        const WCHAR *name;
        if (id & 0x80000000u) {
            u16 *s = (u16 *)(root + (id & 0x7FFFFFFF));
            WCHAR *d = res_name_buf[i & 7];
            u32 l = s[0] < 129 ? s[0] : 129;
            for (u32 k = 0; k < l; k++) d[k] = s[1 + k];
            d[l] = 0;
            name = d;
        } else name = (const WCHAR *)(id & 0xFFFF);
        if (!((enumcb)cb)((u32)m->base, type, name, param)) break;
    }
    return 1;
}

/* ----------------------------------------------- completion ports -- */
typedef struct { u32 bytes, key, ov; } pkt_t;
typedef struct { pkt_t q[256]; volatile u32 head, tail; } port_t;
A(m_CreateIoCompletionPort)(u32 file, u32 existing, u32 key, u32 threads)
{
    (void)key; (void)threads;
    if (existing) return existing;                     /* associating a file: nothing to do */
    if (file != 0xFFFFFFFF && file) { wl_set_error(87); return 0; }
    port_t *p = wl_alloc(sizeof *p);
    return wl_handle_new(HT_PORT, p);
}
A(m_PostQueuedCompletionStatus)(u32 h, u32 bytes, u32 key, u32 ov)
{
    port_t *p = wl_handle_get(h, HT_PORT);
    if (!p) { wl_set_error(6); return 0; }
    if (p->tail - p->head >= 256) { wl_set_error(8); return 0; }
    pkt_t *k = &p->q[p->tail & 255];
    k->bytes = bytes; k->key = key; k->ov = ov;
    p->tail++;
    
    return 1;
}
A(m_GetQueuedCompletionStatus)(u32 h, u32 *bytes, u32 *key, u32 *ov, u32 ms)
{
    port_t *p = wl_handle_get(h, HT_PORT);
    if (!p) { wl_set_error(6); return 0; }
    u32 t0 = api->ms();
    while (p->head == p->tail) {
        if (ms != 0xFFFFFFFF && api->ms() - t0 >= ms) {
            if (ov) *ov = 0;
            wl_set_error(258);                          /* WAIT_TIMEOUT */
            return 0;
        }
        wl_sleep(1);
    }
    pkt_t *k = &p->q[p->head & 255];
    if (bytes) *bytes = k->bytes;
    if (key) *key = k->key;
    if (ov) *ov = k->ov;
    p->head++;
    return 1;
}

/* ----------------------------------------- thread-pool object waits -- */
typedef struct { u32 obj, cb, ctx, ms, flags; volatile u32 cancel, done; } waitreg_t;
static u32 WINAPI wait_thread(u32 arg)
{
    waitreg_t *w = (waitreg_t *)arg;
    typedef void (WINAPI *wcb)(u32, u32);
    for (;;) {
        u32 r = wl_wait(w->obj, w->ms);
        if (w->cancel) break;
        ((wcb)w->cb)(w->ctx, r == 0x102);              /* TimerOrWaitFired */
        if ((w->flags & 8) || r != 0x102) break;        /* WT_EXECUTEONLYONCE, or signalled */
    }
    w->done = 1;
    return 0;
}
A(m_RegisterWaitForSingleObject)(u32 *out, u32 obj, u32 cb, u32 ctx, u32 ms, u32 fl)
{
    if (!out || !cb) { wl_set_error(87); return 0; }
    waitreg_t *w = wl_alloc(sizeof *w);
    w->obj = obj; w->cb = cb; w->ctx = ctx; w->ms = ms; w->flags = fl | 8;
    u32 tid;
    u32 th = wl_create_thread((u32)wait_thread, (u32)w, 0, &tid);
    if (!th) { wl_free(w); wl_set_error(8); return 0; }
    *out = wl_handle_new(HT_WAITREG, w);
    return 1;
}
A(m_UnregisterWaitEx)(u32 h, u32 ev)
{
    waitreg_t *w = wl_handle_get(h, HT_WAITREG);
    if (!w) { wl_set_error(6); return 0; }
    w->cancel = 1;
    if (ev == 0xFFFFFFFF) { u32 t0 = api->ms(); while (!w->done && api->ms() - t0 < 2000) wl_sleep(1); }
    wl_handle_close(h);
    return 1;
}
A(m_UnregisterWait)(u32 h) { return m_UnregisterWaitEx(h, 0); }

/* ---------------------------------------------------- address waits -- */
A(m_WaitOnAddress)(volatile void *addr, const void *cmp, u32 n, u32 ms)
{
    u32 t0 = api->ms();
    for (;;) {
        int same = 1;
        for (u32 i = 0; i < n; i++) if (((volatile u8 *)addr)[i] != ((const u8 *)cmp)[i]) { same = 0; break; }
        if (!same) return 1;
        if (ms != 0xFFFFFFFF && api->ms() - t0 >= ms) { wl_set_error(1460); return 0; }
        wl_sleep(1);
    }
}
A(m_WakeByAddress)(void *a) { (void)a; return 0; }

/* ----------------------------------------------------------- ntdll -- */
A(m_NtQueryInformationProcess)(u32 h, u32 cls, u32 *b, u32 n, u32 *ret)
{
    (void)h;
    if (cls == 0) {                                    /* ProcessBasicInformation */
        if (n < 24) return 0xC0000004;
        memset(b, 0, 24);
        u8 *t = wl_teb();
        b[0] = 0x103; b[1] = t ? *(u32 *)(t + 0x30) : (u32)wl_proc.peb; b[2] = 1; b[3] = 8;
        b[4] = ((f0)BI(K32, "GetCurrentProcessId"))();
        b[5] = wl_ppid;                                /* the starting WinLite program, else the desktop (never 0) */
        if (ret) *ret = 24;
        return 0;
    }
    if (cls == 7 || cls == 0x1E || cls == 0x1F) {      /* debug port / object / flags: no debugger */
        if (n < 4) return 0xC0000004;
        b[0] = cls == 0x1F ? 1 : 0;
        if (ret) *ret = 4;
        return cls == 0x1E ? 0xC0000353 : 0;
    }
    return 0xC0000003;                                 /* STATUS_INVALID_INFO_CLASS */
}
A(m_NtQueryObject)(u32 h, u32 cls, void *b, u32 n, u32 *ret) { (void)h; (void)cls; (void)b; (void)n; if (ret) *ret = 0; return 0xC0000002; }
A(m_NtDeleteKey)(u32 h) { (void)h; return 0xC0000022; }

/* ------------------------------------------------------- COM extras -- */
static u32 com_refs;
A(m_CoAddRefServerProcess)(void) { return ++com_refs; }
A(m_CoReleaseServerProcess)(void) { return com_refs ? --com_refs : 0; }
A(m_CoRegisterInitializeSpy)(void *s, u32 *cookie) { (void)s; if (cookie) { cookie[0] = 1; cookie[1] = 0; } return 0; }
A(m_CoRevokeInitializeSpy)(u32 lo, u32 hi) { (void)lo; (void)hi; return 0; }
A(m_CoSetProxyBlanket)(void *p, u32 a, u32 b, void *c, u32 d, u32 e, void *f, u32 g) { (void)p; (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; return 0; }
A(m_CoGetCallContext)(void *iid, void **out) { (void)iid; if (out) *out = 0; return 0x80010117; }   /* RPC_E_CALL_COMPLETE */
A(m_RoInitialize)(u32 t) { (void)t; return 1; }                                                  /* S_FALSE: already */
A(m_RoUninitialize)(void) { return 0; }

/* ---------------------------------------------------- SAFEARRAY -- */
/* SAFEARRAY: cDims(2) fFeatures(2) cbElements(4) cLocks(4) pvData(4)
 * then cDims x {cElements(4) lLbound(4)} (the last dimension first).
 * With FADF_HAVEVARTYPE (0x80) the VARTYPE sits 4 bytes before it. */
static u32 vt_size(u32 vt)
{
    switch (vt & 0xFFF) {
    case 16: case 17: return 1;
    case 2: case 18: case 11: return 2;
    case 5: case 6: case 7: case 20: case 21: return 8;
    case 12: return 16;
    default: return 4;
    }
}
static u8 *sa_new(u32 vt, u32 dims, const u32 *bounds)
{
    u32 hdr = 16 + 8 * dims;
    u8 *raw = wl_alloc(16 + hdr);
    u8 *sa = raw + 16;
    *(u32 *)(sa - 4) = vt;
    *(u16 *)sa = (u16)dims;
    u16 feat = 0x80;
    if ((vt & 0xFFF) == 8) feat |= 0x100;         /* FADF_BSTR */
    if ((vt & 0xFFF) == 13) feat |= 0x200;        /* FADF_UNKNOWN */
    if ((vt & 0xFFF) == 9) feat |= 0x400;         /* FADF_DISPATCH */
    if ((vt & 0xFFF) == 12) feat |= 0x800;        /* FADF_VARIANT */
    *(u16 *)(sa + 2) = feat;
    u32 es = vt_size(vt), total = 1;
    *(u32 *)(sa + 4) = es;
    for (u32 i = 0; i < dims; i++) {
        /* bounds[] is in the caller's order: store it reversed */
        u32 *dst = (u32 *)(sa + 16 + 8 * (dims - 1 - i));
        dst[0] = bounds[2 * i]; dst[1] = bounds[2 * i + 1];
        total *= bounds[2 * i];
    }
    u32 bytes = total * es;
    *(u32 *)(sa + 12) = (u32)wl_alloc(bytes ? bytes : 1);
    return sa;
}
A(o_SafeArrayCreate)(u32 vt, u32 dims, const u32 *b) { return dims && b ? (u32)sa_new(vt, dims, b) : 0; }
A(o_SafeArrayCreateVector)(u32 vt, s32 lb, u32 n) { u32 b[2] = { n, (u32)lb }; return (u32)sa_new(vt, 1, b); }
A(o_SafeArrayDestroy)(u8 *sa)
{
    if (!sa) return 0;
    if (*(u32 *)(sa + 8)) return 0x8002000D;           /* DISP_E_ARRAYISLOCKED */
    u16 feat = *(u16 *)(sa + 2);
    u32 n = 1, dims = *(u16 *)sa;
    for (u32 i = 0; i < dims; i++) n *= *(u32 *)(sa + 16 + 8 * i);
    u32 *data = (u32 *)*(u32 *)(sa + 12);
    if (data && (feat & 0x100)) { typedef u32 (WINAPI *fr)(u32); fr f = (fr)BI("oleaut32.dll", "SysFreeString"); for (u32 i = 0; i < n; i++) if (data[i]) f(data[i]); }
    if (data && (feat & 0x600)) for (u32 i = 0; i < n; i++) if (data[i]) { u32 *vtbl = *(u32 **)data[i]; ((f1)vtbl[2])(data[i]); }
    if (data && (feat & 0x800)) { typedef u32 (WINAPI *vc)(u32); vc f = (vc)BI("oleaut32.dll", "VariantClear"); for (u32 i = 0; i < n; i++) f((u32)(data + 4 * i)); }
    wl_free(data);
    if (feat & 0x80) wl_free(sa - 16);
    return 0;
}
A(o_SafeArrayGetDim)(u8 *sa) { return sa ? *(u16 *)sa : 0; }
static u32 sa_bound(u8 *sa, u32 dim, s32 *out, int upper)
{
    if (!sa || !out) return 0x80070057;
    u32 dims = *(u16 *)sa;
    if (dim < 1 || dim > dims) return 0x8002000B;      /* DISP_E_BADINDEX */
    u32 *b = (u32 *)(sa + 16 + 8 * (dims - dim));
    *out = upper ? (s32)b[1] + (s32)b[0] - 1 : (s32)b[1];
    return 0;
}
A(o_SafeArrayGetUBound)(u8 *sa, u32 dim, s32 *out) { return sa_bound(sa, dim, out, 1); }
A(o_SafeArrayGetLBound)(u8 *sa, u32 dim, s32 *out) { return sa_bound(sa, dim, out, 0); }
A(o_SafeArrayAccessData)(u8 *sa, void **out)
{
    if (!sa || !out) return 0x80070057;
    (*(u32 *)(sa + 8))++;
    *out = (void *)*(u32 *)(sa + 12);
    return 0;
}
A(o_SafeArrayUnaccessData)(u8 *sa) { if (!sa) return 0x80070057; if (*(u32 *)(sa + 8)) (*(u32 *)(sa + 8))--; return 0; }
A(o_SafeArrayGetVartype)(u8 *sa, u16 *vt)
{
    if (!sa || !vt) return 0x80070057;
    u16 feat = *(u16 *)(sa + 2);
    if (feat & 0x80) { *vt = (u16)*(u32 *)(sa - 4); return 0; }
    *vt = feat & 0x100 ? 8 : feat & 0x200 ? 13 : feat & 0x400 ? 9 : feat & 0x800 ? 12 : 0;
    return *vt ? 0 : 0x80070057;
}
A(o_LoadTypeLib)(const WCHAR *f, void **out) { (void)f; if (out) *out = 0; return 0x80029C4A; }   /* TYPE_E_CANTLOADLIBRARY */
A(o_LoadTypeLibEx)(const WCHAR *f, u32 k, void **out) { (void)f; (void)k; if (out) *out = 0; return 0x80029C4A; }
A(o_SystemTimeToVariantTime)(const u16 *st, double *out)
{
    if (!st || !out) return 0;
    /* days since 30 Dec 1899 (OLE automation date) */
    s32 y = st[0], m = st[1], d = st[3];
    if (m < 3) { y--; m += 12; }
    s32 days = 365 * y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + d - 307;   /* days since 1 Mar 0000 */
    s32 base = 693959;                                  /* the same count for 30 Dec 1899 */
    *out = (double)(days - base) + (st[4] * 3600.0 + st[5] * 60.0 + st[6]) / 86400.0;
    return 1;
}

/* --------------------------------------------------- terminal sessions -- */
A(t_WTSEnumerateSessionsW)(u32 srv, u32 res, u32 ver, u32 **out, u32 *n)
{
    (void)srv; (void)res; (void)ver;
    if (!out || !n) { wl_set_error(87); return 0; }
    u32 *s = wl_alloc(12 + 16);
    WCHAR *name = (WCHAR *)(s + 3);
    wl_a2w("Console", -1, name, 8);
    s[0] = 1; s[1] = (u32)name; s[2] = 0;              /* WTSActive */
    *out = s; *n = 1;
    return 1;
}
A(t_WTSQuerySessionInformationW)(u32 srv, u32 sid, u32 cls, void **out, u32 *bytes)
{
    (void)srv; (void)sid;
    if (!out) { wl_set_error(87); return 0; }
    if (cls == 4 || cls == 8 || cls == 16) {           /* SessionId, ConnectState, ClientProtocolType */
        u32 *v = wl_alloc(4); *v = cls == 4 ? 1 : 0;
        *out = v; if (bytes) *bytes = 4;
        return 1;
    }
    const char *s = cls == 5 ? "pico" : cls == 7 ? "PICOOS" : cls == 6 ? "Console" : "";
    u32 l = (u32)wl_strlen(s) + 1;
    WCHAR *w = wl_alloc(l * 2); wl_a2w(s, -1, w, (int)l);
    *out = w; if (bytes) *bytes = l * 2;
    return 1;
}
A(t_WTSFreeMemory)(void *p) { wl_free(p); return 0; }

/* --------------------------------------------------------- userenv -- */
A(u_CreateEnvironmentBlock)(void **out, u32 tok, u32 inh)
{
    (void)tok; (void)inh;
    if (!out) { wl_set_error(87); return 0; }
    WCHAR *e = (WCHAR *)((f0)BI(K32, "GetEnvironmentStringsW"))();
    u32 n = 0;
    if (e) while (e[n] || e[n + 1]) n++;
    WCHAR *b = wl_alloc((n + 2) * 2);
    if (e) memcpy(b, e, n * 2);
    *out = b;
    return 1;
}
A(u_DestroyEnvironmentBlock)(void *p) { wl_free(p); return 1; }
A(u_EnterCriticalPolicySection)(u32 m) { (void)m; return 0x7805; }
A(u_LeaveCriticalPolicySection)(u32 h) { (void)h; return 1; }

/* --------------------------------------------------------- dbghelp -- */
A(d_SymGetSearchPathW)(u32 p, WCHAR *b, u32 n) { (void)p; if (b && n) b[0] = 0; return 1; }
A(d_SymSetSearchPathW)(u32 p, const WCHAR *s) { (void)p; (void)s; return 1; }
A(d_SymGetModuleInfo64)(u32 p, u32 lo, u32 hi, void *info) { (void)p; (void)lo; (void)hi; (void)info; wl_set_error(126); return 0; }

/* ------------------------------------------------------------ WinHTTP -- */
/* Requests run on the PicoOS HTTP(S) client (api->net_get / net_post)
 * when the response is wanted; the whole body is kept in memory.
 * Asynchronous sessions get their status callbacks right away, from the
 * call that completed the step. */
typedef struct http_h {
    int kind;                                          /* 0 session, 1 connection, 2 request */
    struct http_h *parent;
    u32 flags, cb, mask, ctx;
    char host[200]; u32 port;
    char verb[12], path[1600];
    int secure;
    char ctype[100];
    u8 *body; u32 body_len;
    u8 *resp; u32 resp_len, read_pos;
    int status;
    char status_line[256];
} http_h;
static http_h *hh(u32 h, int kind)
{
    http_h *p = wl_handle_get(h, HT_HTTP);
    return p && (kind < 0 || p->kind == kind) ? p : 0;
}
static http_h *http_session(http_h *p) { while (p && p->kind) p = p->parent; return p; }
static void http_notify(u32 h, http_h *r, u32 status, void *info, u32 len)
{
    http_h *s = http_session(r);
    u32 cb = r->cb ? r->cb : s ? s->cb : 0, mask = r->cb ? r->mask : s ? s->mask : 0;
    if (!s || !(s->flags & 0x10000000) || !cb || !(mask & status)) return;
    typedef void (WINAPI *hcb)(u32, u32, u32, void *, u32);
    ((hcb)cb)(h, r->ctx, status, info, len);
}
static void w2a_n(const WCHAR *w, char *a, int max) { if (w) wl_w2a(w, -1, a, max); else a[0] = 0; }
A(h_WinHttpOpen)(const WCHAR *agent, u32 access, const WCHAR *proxy, const WCHAR *bypass, u32 flags)
{
    (void)agent; (void)access; (void)proxy; (void)bypass;
    http_h *p = wl_alloc(sizeof *p);
    p->kind = 0; p->flags = flags;
    return wl_handle_new(HT_HTTP, p);
}
A(h_WinHttpConnect)(u32 s, const WCHAR *host, u32 port, u32 res)
{
    (void)res;
    http_h *ps = hh(s, 0);
    if (!ps || !host) { wl_set_error(12018); return 0; }
    http_h *p = wl_alloc(sizeof *p);
    p->kind = 1; p->parent = ps; p->port = port;
    w2a_n(host, p->host, sizeof p->host);
    return wl_handle_new(HT_HTTP, p);
}
A(h_WinHttpOpenRequest)(u32 c, const WCHAR *verb, const WCHAR *path, const WCHAR *ver, const WCHAR *ref, const WCHAR **acc, u32 flags)
{
    (void)ver; (void)ref; (void)acc;
    http_h *pc = hh(c, 1);
    if (!pc) { wl_set_error(12018); return 0; }
    http_h *p = wl_alloc(sizeof *p);
    p->kind = 2; p->parent = pc; p->flags = flags;
    p->secure = (flags & 0x800000) || pc->port == 443;
    if (verb) w2a_n(verb, p->verb, sizeof p->verb); else wl_strcpy(p->verb, "GET");
    if (path) w2a_n(path, p->path, sizeof p->path); else wl_strcpy(p->path, "/");
    return wl_handle_new(HT_HTTP, p);
}
static void http_take_headers(http_h *r, const WCHAR *h, u32 len)
{
    if (!h) return;
    char t[600]; int k = 0;
    for (u32 i = 0; (len == 0xFFFFFFFF ? h[i] != 0 : i < len) && k < 599; i++) t[k++] = (char)h[i];
    t[k] = 0;
    for (char *p = t; *p; p++)
        if (!wl_strncmp(p, "Content-Type:", 13) || !wl_strncmp(p, "content-type:", 13)) {
            p += 13; while (*p == ' ') p++;
            int j = 0; while (*p && *p != '\r' && *p != '\n' && j < 99) r->ctype[j++] = *p++;
            r->ctype[j] = 0;
            break;
        }
}
A(h_WinHttpAddRequestHeaders)(u32 h, const WCHAR *hdr, u32 len, u32 mod)
{
    (void)mod;
    http_h *r = hh(h, 2);
    if (!r) { wl_set_error(6); return 0; }
    http_take_headers(r, hdr, len);
    return 1;
}
A(h_WinHttpSendRequest)(u32 h, const WCHAR *hdr, u32 hlen, const void *opt, u32 olen, u32 total, u32 ctx)
{
    (void)total;
    http_h *r = hh(h, 2);
    if (!r) { wl_set_error(6); return 0; }
    r->ctx = ctx;
    http_take_headers(r, hdr, hlen);
    if (opt && olen) { r->body = wl_alloc(olen); memcpy(r->body, opt, olen); r->body_len = olen; }
    http_notify(h, r, 0x400000, 0, 0);                 /* SENDREQUEST_COMPLETE */
    return 1;
}
A(h_WinHttpWriteData)(u32 h, const void *b, u32 n, u32 *wr)
{
    http_h *r = hh(h, 2);
    if (!r) { wl_set_error(6); return 0; }
    u8 *nb = wl_alloc(r->body_len + n + 1);
    if (r->body) { memcpy(nb, r->body, r->body_len); wl_free(r->body); }
    memcpy(nb + r->body_len, b, n);
    r->body = nb; r->body_len += n;
    if (wr) *wr = n;
    u32 nn = n;
    http_notify(h, r, 0x100000, &nn, 4);               /* WRITE_COMPLETE */
    return 1;
}
#define HTTP_MAX (8u << 20)
A(h_WinHttpReceiveResponse)(u32 h, void *res)
{
    (void)res;
    http_h *r = hh(h, 2);
    if (!r) { wl_set_error(6); return 0; }
    http_h *c = r->parent;
    char url[2000];
    int dport = r->secure ? 443 : 80;
    if (c->port && (int)c->port != dport)
        wl_snprintf(url, sizeof url, "%s://%s:%u%s", r->secure ? "https" : "http", c->host, c->port, r->path);
    else
        wl_snprintf(url, sizeof url, "%s://%s%s", r->secure ? "https" : "http", c->host, r->path);
    if (api->net_up && api->net_up() < 0) { wl_set_error(12007); return 0; }   /* NAME_NOT_RESOLVED */
    if (!r->resp) r->resp = wl_alloc(HTTP_MAX + 1);
    u32 got = 0;
    int rc;
    r->status_line[0] = 0;
    if (!wl_strcmp(r->verb, "POST") || r->body_len)
        rc = api->net_post ? api->net_post(url, (const char *)(r->body ? r->body : (u8 *)""), r->body_len,
                                           r->ctype[0] ? r->ctype : "application/octet-stream",
                                           (char *)r->resp, HTTP_MAX, &got, r->status_line, sizeof r->status_line) : -1;
    else
        rc = api->net_get(url, (char *)r->resp, HTTP_MAX, &got, r->status_line, sizeof r->status_line);
    if (rc < 0 && !r->status_line[0]) {
        wl_set_error(rc == -2 ? 12007 : rc == -20 ? 12029 : 12002);
        if (r->flags || http_session(r)) {
            u32 err[2] = { 4, wl_get_error() };        /* API_RECEIVE_RESPONSE */
            http_notify(h, r, 0x2000000, err, 8);       /* REQUEST_ERROR */
        }
        return 0;
    }
    /* "HTTP/1.1 200 OK" -> 200 */
    const char *p = r->status_line;
    while (*p && *p != ' ') p++;
    r->status = (int)wl_strtol(p, 0, 10);
    if (!r->status) r->status = rc < 0 ? 500 : 200;
    { char *nl = r->status_line; while (*nl && *nl != '\n' && *nl != '\r') nl++; *nl = 0; }
    r->resp_len = got; r->read_pos = 0;
    http_notify(h, r, 0x20000, 0, 0);                  /* HEADERS_AVAILABLE */
    return 1;
}
static u32 put_hdr(const char *s, void *buf, u32 *len, int wide)
{
    u32 l = (u32)wl_strlen(s);
    u32 need = wide ? (l + 1) * 2 : l + 1;
    if (!buf || *len < need) { *len = need; wl_set_error(122); return 0; }
    if (wide) wl_a2w(s, -1, buf, (int)l + 1); else wl_strcpy(buf, s);
    *len = wide ? l * 2 : l;
    return 1;
}
A(h_WinHttpQueryHeaders)(u32 h, u32 level, const WCHAR *name, void *buf, u32 *len, u32 *idx)
{
    (void)name; (void)idx;
    http_h *r = hh(h, 2);
    if (!r || !len) { wl_set_error(6); return 0; }
    u32 info = level & 0xFFFF;
    char t[700];
    if (level & 0x20000000) {                          /* WINHTTP_QUERY_FLAG_NUMBER */
        u32 v = info == 19 ? (u32)r->status : info == 5 ? r->resp_len : 0;
        if (info != 19 && info != 5) { wl_set_error(12150); return 0; }
        if (!buf || *len < 4) { *len = 4; wl_set_error(122); return 0; }
        *(u32 *)buf = v; *len = 4;
        return 1;
    }
    switch (info) {
    case 19: wl_snprintf(t, sizeof t, "%d", r->status); break;                      /* STATUS_CODE */
    case 20: { const char *p = r->status_line; while (*p && *p != ' ') p++; if (*p) p++; while (*p && *p != ' ') p++; if (*p) p++; wl_strncpy0(t, p, sizeof t); } break;
    case 18: wl_strcpy(t, "HTTP/1.1"); break;                                      /* VERSION */
    case 5:  wl_snprintf(t, sizeof t, "%u", r->resp_len); break;                    /* CONTENT_LENGTH */
    case 1:  wl_strcpy(t, "application/octet-stream"); break;                      /* CONTENT_TYPE */
    case 21: case 22:                                                               /* RAW_HEADERS(_CRLF) */
        wl_snprintf(t, sizeof t, "%s\r\nContent-Length: %u\r\n\r\n", r->status_line, r->resp_len);
        if (info == 21) for (char *q = t; *q; q++) if (*q == '\r' || *q == '\n') *q = 0;
        break;
    default: wl_set_error(12150); return 0;                                        /* HEADER_NOT_FOUND */
    }
    return put_hdr(t, buf, len, 1);
}
A(h_WinHttpQueryDataAvailable)(u32 h, u32 *avail)
{
    http_h *r = hh(h, 2);
    if (!r) { wl_set_error(6); return 0; }
    u32 n = r->resp_len - r->read_pos;
    if (avail) *avail = n;
    http_notify(h, r, 0x40000, &n, 4);                 /* DATA_AVAILABLE */
    return 1;
}
A(h_WinHttpReadData)(u32 h, void *buf, u32 n, u32 *got)
{
    http_h *r = hh(h, 2);
    if (!r) { wl_set_error(6); return 0; }
    u32 left = r->resp_len - r->read_pos;
    if (n > left) n = left;
    if (n) memcpy(buf, r->resp + r->read_pos, n);
    r->read_pos += n;
    if (got) *got = n;
    http_notify(h, r, 0x80000, buf, n);                /* READ_COMPLETE */
    return 1;
}
A(h_WinHttpCloseHandle)(u32 h)
{
    http_h *r = hh(h, -1);
    if (!r) { wl_set_error(6); return 0; }
    http_notify(h, r, 0x800, &h, 4);                   /* HANDLE_CLOSING */
    if (r->resp) wl_free(r->resp);
    if (r->body) wl_free(r->body);
    wl_handle_close(h);
    wl_free(r);
    return 1;
}
A(h_WinHttpSetOption)(u32 h, u32 opt, void *b, u32 n)
{
    (void)n;
    http_h *r = hh(h, -1);
    if (r && opt == 45 && b) r->ctx = *(u32 *)b;      /* WINHTTP_OPTION_CONTEXT_VALUE */
    return 1;
}
A(h_WinHttpQueryOption)(u32 h, u32 opt, void *b, u32 *n)
{
    http_h *r = hh(h, -1);
    if (!r || !n) { wl_set_error(6); return 0; }
    if (*n < 4 || !b) { *n = 4; wl_set_error(122); return 0; }
    *(u32 *)b = opt == 45 ? r->ctx : 0; *n = 4;
    return 1;
}
A(h_WinHttpSetStatusCallback)(u32 h, u32 cb, u32 mask, u32 res)
{
    (void)res;
    http_h *r = hh(h, -1);
    if (!r) { wl_set_error(6); return 0xFFFFFFFF; }
    u32 old = r->cb;
    r->cb = cb; r->mask = mask;
    return old;
}
A(h_WinHttpSetTimeouts)(u32 h, u32 a, u32 b, u32 c, u32 d) { (void)h; (void)a; (void)b; (void)c; (void)d; return 1; }
A(h_WinHttpGetProxyForUrl)(u32 s, const WCHAR *u, void *o, void *i) { (void)s; (void)u; (void)o; (void)i; wl_set_error(12180); return 0; }
A(h_WinHttpGetIEProxyConfigForCurrentUser)(u32 *c)
{
    if (!c) { wl_set_error(87); return 0; }
    c[0] = 1; c[1] = 0; c[2] = 0; c[3] = 0;           /* auto-detect, no proxy */
    return 1;
}
A(h_WinHttpGetDefaultProxyConfiguration)(u32 *c) { if (c) { c[0] = 1; c[1] = 0; c[2] = 0; } return 1; }   /* NO_PROXY */
A(h_WinHttpCheckPlatform)(void) { return 1; }
A(h_WinHttpCrackUrl)(const WCHAR *url, u32 len, u32 fl, u32 *uc)
{
    (void)fl;
    /* URL_COMPONENTS: size, scheme ptr/len, nScheme, host ptr/len, port,
     * user ptr/len, pass ptr/len, path ptr/len, extra ptr/len */
    if (!url || !uc) { wl_set_error(87); return 0; }
    u32 n = len ? len : (u32)wl_wcslen(url), i = 0;
    while (i < n && url[i] != ':') i++;
    if (i + 2 >= n || url[i + 1] != '/' || url[i + 2] != '/') { wl_set_error(12006); return 0; }
    int https = i == 5;
    if (uc[2]) uc[1] = (u32)url; uc[2] = i;
    uc[3] = https ? 2 : 1;
    u32 hs = i + 3, he = hs;
    while (he < n && url[he] != '/' && url[he] != ':' && url[he] != '?') he++;
    if (uc[5]) uc[4] = (u32)(url + hs); uc[5] = he - hs;
    u32 port = https ? 443 : 80, pe = he;
    if (he < n && url[he] == ':') { port = 0; pe = he + 1; while (pe < n && url[pe] >= '0' && url[pe] <= '9') port = port * 10 + (url[pe++] - '0'); }
    uc[6] = port;
    uc[7] = 0; uc[8] = 0; uc[9] = 0; uc[10] = 0;
    u32 ps = pe, qs = ps;
    while (qs < n && url[qs] != '?' && url[qs] != '#') qs++;
    if (uc[12]) uc[11] = (u32)(url + ps); uc[12] = qs - ps;
    if (uc[14]) uc[13] = (u32)(url + qs); uc[14] = n - qs;
    return 1;
}

#define E(n, f) { n, (void *)f }
/* ole32: keeps the MTA alive; nothing to track here */
A(m_CoIncrementMTAUsage)(u32 *cookie) { if (cookie) *cookie = 0x4D544131; return 0; }
A(m_CoDecrementMTAUsage)(u32 cookie) { (void)cookie; return 0; }
/* oleaut32 #424 OleLoadPicturePath: no OLE picture objects -> E_NOTIMPL, callers fall back */
A(m_OleLoadPicturePath)(void *a, void *b, u32 c, u32 d, void *e, void **out) { (void)a; (void)b; (void)c; (void)d; (void)e; if (out) *out = 0; return 0x80004001u; }
/* vectored exception handlers live in wl_fault.c */
extern u32 wl_veh_add(u32 first, u32 fn);
extern u32 wl_veh_remove(u32 h);
A(m_AddVectoredExceptionHandler)(u32 first, u32 fn) { return wl_veh_add(first, fn); }
A(m_RemoveVectoredExceptionHandler)(u32 h) { return wl_veh_remove(h); }
A(m_AddVectoredContinueHandler)(u32 first, u32 fn) { (void)first; (void)fn; return 0x7EC0; }
A(m_RemoveVectoredContinueHandler)(u32 h) { (void)h; return 1; }
/* one process, no services, no pipe servers: answer like Windows does for those cases */
A(m_GetThreadContext)(u32 th, u32 *ctx) { (void)th; (void)ctx; wl_set_error(5); return 0; }
A(m_SetThreadContext)(u32 th, u32 *ctx) { (void)th; (void)ctx; wl_set_error(5); return 0; }
A(m_K32QueryWorkingSetEx)(u32 p, u32 *buf, u32 n) { (void)p; for (u32 i = 0; i + 8 <= n; i += 8) buf[i / 4 + 1] = 0x8001; return 1; }   /* each page: valid, shared count 0 */
A(m_LockFileEx)(u32 h, u32 f, u32 r, u32 lo, u32 hi, void *ov) { (void)h; (void)f; (void)r; (void)lo; (void)hi; (void)ov; return 1; }
A(m_UnlockFileEx)(u32 h, u32 r, u32 lo, u32 hi, void *ov) { (void)h; (void)r; (void)lo; (void)hi; (void)ov; return 1; }
A(m_SetProcessShutdownParameters)(u32 lvl, u32 f) { (void)lvl; (void)f; return 1; }
A(m_SetNamedPipeHandleState)(u32 h, u32 *m, u32 *c, u32 *t) { (void)h; (void)m; (void)c; (void)t; return 1; }
A(m_DisconnectNamedPipe)(u32 h) { (void)h; wl_set_error(1); return 0; }
A(m_TransactNamedPipe)(u32 h, void *i, u32 il, void *o, u32 ol, u32 *got, void *ov) { (void)h; (void)i; (void)il; (void)o; (void)ol; (void)ov; if (got) *got = 0; wl_set_error(233); return 0; }   /* ERROR_PIPE_NOT_CONNECTED */
A(m_ImpersonateNamedPipeClient)(u32 h) { (void)h; wl_set_error(5); return 0; }
A(m_MakeAbsoluteSD)(void *a, void *b, u32 *bl, void *d, u32 *dl, void *s, u32 *sl, void *o, u32 *ol, void *g, u32 *gl) { (void)a; (void)b; (void)bl; (void)d; (void)dl; (void)s; (void)sl; (void)o; (void)ol; (void)g; (void)gl; wl_set_error(1); return 0; }
A(m_RegisterServiceCtrlHandlerW)(const WCHAR *n, u32 fn) { (void)n; (void)fn; wl_set_error(1063); return 0; }   /* not started as a service */
A(m_RegisterServiceCtrlHandlerExW)(const WCHAR *n, u32 fn, void *c) { (void)n; (void)fn; (void)c; wl_set_error(1063); return 0; }
A(m_SetServiceStatus)(u32 h, void *st) { (void)h; (void)st; return 1; }
A(m_FrameRgn)(u32 dc, u32 rgn, u32 br, int w, int h) { (void)dc; (void)rgn; (void)br; (void)w; (void)h; return 1; }
A(m_RtlGetLastNtStatus)(void) { u32 e = wl_get_error(); return e == 0 ? 0 : e == 2 ? 0xC0000034u : e == 5 ? 0xC0000022u : 0xC0000001u; }
A(m_OpenProcess)(u32 acc, u32 inh, u32 pid)
{
    (void)acc; (void)inh;
    if (pid == ((f0)BI(K32, "GetCurrentProcessId"))()) return wl_handle_new(HT_PROCESS, 0);
    wl_set_error(87);                                  /* no such process (as Windows answers) */
    return 0;
}
const wl_export_t wl_exp_more[] = {
    E("OpenProcess", m_OpenProcess),
    E("AddVectoredExceptionHandler", m_AddVectoredExceptionHandler), E("RemoveVectoredExceptionHandler", m_RemoveVectoredExceptionHandler),
    E("AddVectoredContinueHandler", m_AddVectoredContinueHandler), E("RemoveVectoredContinueHandler", m_RemoveVectoredContinueHandler),
    E("GetThreadContext", m_GetThreadContext), E("SetThreadContext", m_SetThreadContext), E("K32QueryWorkingSetEx", m_K32QueryWorkingSetEx),
    E("QueryWorkingSetEx", m_K32QueryWorkingSetEx), E("LockFileEx", m_LockFileEx), E("UnlockFileEx", m_UnlockFileEx),
    E("SetProcessShutdownParameters", m_SetProcessShutdownParameters), E("SetNamedPipeHandleState", m_SetNamedPipeHandleState),
    E("DisconnectNamedPipe", m_DisconnectNamedPipe), E("TransactNamedPipe", m_TransactNamedPipe),
    E("ImpersonateNamedPipeClient", m_ImpersonateNamedPipeClient), E("MakeAbsoluteSD", m_MakeAbsoluteSD),
    E("RegisterServiceCtrlHandlerW", m_RegisterServiceCtrlHandlerW), E("RegisterServiceCtrlHandlerExW", m_RegisterServiceCtrlHandlerExW),
    E("SetServiceStatus", m_SetServiceStatus), E("FrameRgn", m_FrameRgn), E("RtlGetLastNtStatus", m_RtlGetLastNtStatus),
    E("CoIncrementMTAUsage", m_CoIncrementMTAUsage), E("CoDecrementMTAUsage", m_CoDecrementMTAUsage),
    E("OleLoadPicturePath", m_OleLoadPicturePath), E("oleaut32#424", m_OleLoadPicturePath),
    /* kernel32 */
    E("IsWow64Process", m_IsWow64Process), E("IsWow64Process2", m_IsWow64Process2), E("GetProcessId", m_GetProcessId),
    E("QueryFullProcessImageNameW", m_QueryFullProcessImageNameW), E("QueryFullProcessImageNameA", m_QueryFullProcessImageNameA),
    E("K32GetModuleInformation", m_K32GetModuleInformation), E("GetModuleInformation", m_K32GetModuleInformation),
    E("GetLogicalProcessorInformation", m_GetLogicalProcessorInformation),
    E("GetLogicalProcessorInformationEx", m_GetLogicalProcessorInformationEx),
    E("GetCurrentThreadStackLimits", m_GetCurrentThreadStackLimits), E("GetProductInfo", m_GetProductInfo),
    E("GetUserPreferredUILanguages", m_GetUserPreferredUILanguages), E("GetThreadPreferredUILanguages", m_GetThreadPreferredUILanguages),
    E("GetProcessPreferredUILanguages", m_GetUserPreferredUILanguages), E("GetSystemPreferredUILanguages", m_GetUserPreferredUILanguages),
    E("TzSpecificLocalTimeToSystemTime", m_TzSpecificLocalTimeToSystemTime), E("QueryThreadCycleTime", m_QueryThreadCycleTime),
    E("SetProcessWorkingSetSize", m_One3), E("SetThreadInformation", m_One4), E("SetProcessInformation", m_One4),
    E("GetProcessInformation", m_GetProcessInformation), E("GetProcessMitigationPolicy", m_GetProcessMitigationPolicy),
    E("SetProcessMitigationPolicy", m_One3), E("AssignProcessToJobObject", m_One2), E("SetInformationJobObject", m_One4),
    E("ReadProcessMemory", m_ReadProcessMemory),
    E("InitializeProcThreadAttributeList", m_InitializeProcThreadAttributeList),
    E("UpdateProcThreadAttribute", m_UpdateProcThreadAttribute), E("DeleteProcThreadAttributeList", m_DeleteProcThreadAttributeList),
    E("GetFileInformationByHandleEx", m_GetFileInformationByHandleEx), E("SetFileInformationByHandle", m_SetFileInformationByHandle),
    E("CancelIoEx", m_CancelIoEx), E("PeekNamedPipe", m_PeekNamedPipe),
    E("GetNamedPipeClientProcessId", m_NoPipe2), E("GetNamedPipeServerProcessId", m_NoPipe2),
    E("EnumResourceNamesW", m_EnumResourceNamesW),
    E("CreateIoCompletionPort", m_CreateIoCompletionPort), E("PostQueuedCompletionStatus", m_PostQueuedCompletionStatus),
    E("GetQueuedCompletionStatus", m_GetQueuedCompletionStatus),
    E("RegisterWaitForSingleObject", m_RegisterWaitForSingleObject), E("UnregisterWaitEx", m_UnregisterWaitEx),
    E("UnregisterWait", m_UnregisterWait),
    E("WaitOnAddress", m_WaitOnAddress), E("WakeByAddressAll", m_WakeByAddress), E("WakeByAddressSingle", m_WakeByAddress),
    /* ntdll */
    E("NtQueryInformationProcess", m_NtQueryInformationProcess), E("ZwQueryInformationProcess", m_NtQueryInformationProcess),
    E("NtQueryObject", m_NtQueryObject), E("NtDeleteKey", m_NtDeleteKey),
    /* user32 */
    E("GetGuiResources", m_GetGuiResources),
    /* ole32 / combase */
    E("CoAddRefServerProcess", m_CoAddRefServerProcess), E("CoReleaseServerProcess", m_CoReleaseServerProcess),
    E("CoResumeClassObjects", m_Zero), E("CoSuspendClassObjects", m_Zero),
    E("CoRegisterInitializeSpy", m_CoRegisterInitializeSpy), E("CoRevokeInitializeSpy", m_CoRevokeInitializeSpy),
    E("CoSetProxyBlanket", m_CoSetProxyBlanket), E("CoGetCallContext", m_CoGetCallContext),
    E("RoInitialize", m_RoInitialize), E("RoUninitialize", m_RoUninitialize),
    /* oleaut32 */
    E("SafeArrayCreate", o_SafeArrayCreate), E("oleaut32#15", o_SafeArrayCreate),
    E("SafeArrayDestroy", o_SafeArrayDestroy), E("oleaut32#16", o_SafeArrayDestroy),
    E("SafeArrayGetDim", o_SafeArrayGetDim), E("oleaut32#17", o_SafeArrayGetDim),
    E("SafeArrayGetUBound", o_SafeArrayGetUBound), E("oleaut32#19", o_SafeArrayGetUBound),
    E("SafeArrayGetLBound", o_SafeArrayGetLBound), E("oleaut32#20", o_SafeArrayGetLBound),
    E("SafeArrayAccessData", o_SafeArrayAccessData), E("oleaut32#23", o_SafeArrayAccessData),
    E("SafeArrayUnaccessData", o_SafeArrayUnaccessData), E("oleaut32#24", o_SafeArrayUnaccessData),
    E("SafeArrayGetVartype", o_SafeArrayGetVartype), E("oleaut32#77", o_SafeArrayGetVartype),
    E("LoadTypeLib", o_LoadTypeLib), E("oleaut32#161", o_LoadTypeLib),
    E("LoadTypeLibEx", o_LoadTypeLibEx), E("oleaut32#183", o_LoadTypeLibEx),
    E("SystemTimeToVariantTime", o_SystemTimeToVariantTime), E("oleaut32#184", o_SystemTimeToVariantTime),
    E("SafeArrayCreateVector", o_SafeArrayCreateVector), E("oleaut32#411", o_SafeArrayCreateVector),
    /* wtsapi32 */
    E("WTSEnumerateSessionsW", t_WTSEnumerateSessionsW), E("WTSQuerySessionInformationW", t_WTSQuerySessionInformationW),
    E("WTSFreeMemory", t_WTSFreeMemory),
    /* userenv */
    E("CreateEnvironmentBlock", u_CreateEnvironmentBlock), E("DestroyEnvironmentBlock", u_DestroyEnvironmentBlock),
    E("EnterCriticalPolicySection", u_EnterCriticalPolicySection), E("LeaveCriticalPolicySection", u_LeaveCriticalPolicySection),
    /* dbghelp */
    E("SymGetSearchPathW", d_SymGetSearchPathW), E("SymSetSearchPathW", d_SymSetSearchPathW),
    E("SymGetModuleInfo64", d_SymGetModuleInfo64),
    /* winhttp */
    E("WinHttpOpen", h_WinHttpOpen), E("WinHttpConnect", h_WinHttpConnect), E("WinHttpOpenRequest", h_WinHttpOpenRequest),
    E("WinHttpAddRequestHeaders", h_WinHttpAddRequestHeaders), E("WinHttpSendRequest", h_WinHttpSendRequest),
    E("WinHttpWriteData", h_WinHttpWriteData), E("WinHttpReceiveResponse", h_WinHttpReceiveResponse),
    E("WinHttpQueryHeaders", h_WinHttpQueryHeaders), E("WinHttpQueryDataAvailable", h_WinHttpQueryDataAvailable),
    E("WinHttpReadData", h_WinHttpReadData), E("WinHttpCloseHandle", h_WinHttpCloseHandle),
    E("WinHttpSetOption", h_WinHttpSetOption), E("WinHttpQueryOption", h_WinHttpQueryOption),
    E("WinHttpSetStatusCallback", h_WinHttpSetStatusCallback), E("WinHttpSetTimeouts", h_WinHttpSetTimeouts),
    E("WinHttpGetProxyForUrl", h_WinHttpGetProxyForUrl),
    E("WinHttpGetIEProxyConfigForCurrentUser", h_WinHttpGetIEProxyConfigForCurrentUser),
    E("WinHttpGetDefaultProxyConfiguration", h_WinHttpGetDefaultProxyConfiguration),
    E("WinHttpCheckPlatform", h_WinHttpCheckPlatform), E("WinHttpCrackUrl", h_WinHttpCrackUrl),
    { 0, 0 }
};
