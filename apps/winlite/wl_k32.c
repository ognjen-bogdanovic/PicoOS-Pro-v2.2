/* wl_k32.c -- WinLite's kernel32 (and the few ntdll entry points programs
 * import directly).  Every function is stdcall with the documented
 * argument list; ANSI and wide versions share one implementation. */
#include "wl.h"

#define A(n) static u32 WINAPI n
#define ERR_FILE_NOT_FOUND 2
#define ERR_INVALID_HANDLE 6
#define ERR_NO_MORE_FILES 18
#define ERR_INSUFFICIENT_BUFFER 122
#define ERR_INVALID_PARAMETER 87
#define ERR_CALL_NOT_IMPLEMENTED 120
#define ERR_ALREADY_EXISTS 183
#define ERR_FILE_EXISTS 80

extern u32 wl_new_event(int manual, int state);
extern int wl_set_event(u32 h, int st);
extern u32 wl_new_mutex(int own);
extern int wl_release_mutex(u32 h);
extern u32 wl_new_sema(s32 init, s32 max);
extern int wl_release_sema(u32 h, s32 n, s32 *prev);
extern int wl_resume_thread(u32 h);
extern u32 wl_thread_exit_code(u32 h);
extern u32 wl_file_size(wl_file_t *g);
extern void wl_file_set_size(wl_file_t *g, u32 n);
extern void wl_beep(u32 hz, u32 ms);

int digval_hex(int c);
/* convert a wide argument for the ANSI implementation (freed by caller) */
#define W2A(w) wl_w2a_dup((const WCHAR *)(w))
static u32 put_w(const char *a, WCHAR *w, u32 max)      /* returns chars w/o NUL */
{
    u32 n = (u32)wl_strlen(a);
    if (!w || max == 0) return n + 1;
    if (n + 1 > max) { wl_a2w(a, (int)max - 1, w, (int)max); w[max - 1] = 0; return n + 1; }
    wl_a2w(a, (int)n + 1, w, (int)max);
    return n;
}
static u32 put_a(const char *s, char *d, u32 max)
{
    u32 n = (u32)wl_strlen(s);
    if (!d || n + 1 > max) return n + 1;
    wl_strcpy(d, s);
    return n;
}

/* ------------------------------------------------------- process -- */
A(k_ExitProcess)(u32 c) { wl_exit_process(c); }
A(k_TerminateProcess)(u32 h, u32 c) { if (h == 0xFFFFFFFF) wl_exit_process(c); return 0; }
int wl_child_poll(wl_child_t *c)
{
    if (!c || c->done) return 1;
    char b[24];
    int n = api->fs_read(c->exitfile, b, sizeof b - 1);
    if (n > 0) {
        b[n] = 0; u32 v = 0;
        for (int i = 0; i < n && b[i] >= '0' && b[i] <= '9'; i++) v = v * 10 + (u32)(b[i] - '0');
        c->code = v; c->done = 1;
        api->fs_delete(c->exitfile);
        return 1;
    }
    /* the desktop never opened the window: its argument file is still there */
    if (c->argsfile[0] && api->ms() - c->started > 60000) {
        u32 sz;
        if (api->fsmap(c->argsfile, &sz)) { api->fs_delete(c->argsfile); c->code = 1; c->done = 1; return 1; }
        c->argsfile[0] = 0;
    }
    return 0;
}
A(k_GetExitCodeProcess)(u32 h, u32 *c)
{
    wl_child_t *ch = wl_handle_get(h, HT_PROCESS);
    if (c) *c = (ch && wl_child_poll(ch)) ? ch->code : (ch ? 259 : 0);
    return 1;
}
A(k_GetModuleHandleA)(const char *n) { u32 h = wl_module_handle(n); if (!h) wl_set_error(126); return h; }
A(k_GetModuleHandleW)(const WCHAR *n) { char *a = W2A(n); u32 h = k_GetModuleHandleA(a); wl_free(a); return h; }
A(k_GetModuleHandleExA)(u32 fl, const char *n, u32 *out)
{
    u32 h = 0;
    if (fl & 4) {               /* FROM_ADDRESS */
        for (wl_module_t *m = wl_modules; m; m = m->next)
            if ((u32)n >= (u32)m->base && (u32)n < (u32)m->base + m->size) h = (u32)m->base;
        if (!h && wl_main_module) h = (u32)wl_main_module->base;
    } else h = wl_module_handle(n);
    if (out) *out = h;
    return h != 0;
}
A(k_GetModuleHandleExW)(u32 fl, const WCHAR *n, u32 *out)
{
    if (fl & 4) return k_GetModuleHandleExA(fl, (const char *)n, out);
    char *a = W2A(n); u32 r = k_GetModuleHandleExA(fl, a, out); wl_free(a); return r;
}
A(k_GetModuleFileNameA)(u32 h, char *buf, u32 n)
{
    char t[WL_PATH + 32]; wl_module_filename(h, t, sizeof t);
    if (!n) { wl_set_error(122); return 0; }
    wl_strncpy0(buf, t, n);
    u32 l = (u32)wl_strlen(buf);
    wl_set_error(wl_strlen(t) >= n ? 122 : 0);      /* Windows reports success (0) or truncation */
    return l;
}
A(k_GetModuleFileNameW)(u32 h, WCHAR *buf, u32 n)
{
    char t[WL_PATH + 32]; wl_module_filename(h, t, sizeof t);
    if (!n) { wl_set_error(122); return 0; }
    put_w(t, buf, n);
    u32 l = (u32)wl_wcslen(buf);
    wl_set_error(wl_strlen(t) >= n ? 122 : 0);
    return l;
}
A(k_LoadLibraryA)(const char *n)
{
    wl_module_t *m = wl_load_library(n);
    if (!m) { wl_set_error(126); return 0; }
    if (m->is_dll && !m->builtin && m->entry && !m->attached) {
        m->attached = 1;
        ((BOOL (WINAPI *)(u32, u32, u32))m->entry)((u32)m->base, 1, 0);
    }
    return (u32)m->base;
}
A(k_LoadLibraryW)(const WCHAR *n) { char *a = W2A(n); u32 h = k_LoadLibraryA(a); wl_free(a); return h; }
A(k_LoadLibraryExA)(const char *n, u32 f, u32 fl) { (void)f; if (fl & 2) return wl_module_handle(n) ? wl_module_handle(n) : k_LoadLibraryA(n); return k_LoadLibraryA(n); }
A(k_LoadLibraryExW)(const WCHAR *n, u32 f, u32 fl) { char *a = W2A(n); u32 h = k_LoadLibraryExA(a, f, fl); wl_free(a); return h; }
A(k_FreeLibrary)(u32 h) { (void)h; return 1; }
extern void *wl_trace_wrap(const char *dll, const char *fn, void *target);
A(k_GetProcAddress)(u32 h, const char *n)
{
    void *f = wl_get_proc(h, n);
    if (!f) { wl_set_error(127); return 0; }
    char o[12];
    if ((u32)n < 0x10000) { wl_snprintf(o, sizeof o, "#%u", (u32)n); n = o; }
    return (u32)wl_trace_wrap("GPA", n, f);       /* (only when tracing) */
}
A(k_GetCommandLineA)(void) { return (u32)wl_proc.cmdline; }
A(k_GetCommandLineW)(void) { return (u32)wl_proc.wcmdline; }
A(k_GetStartupInfoA)(u32 *si) { memset(si, 0, 68); si[0] = 68; return 0; }
A(k_GetCurrentProcess)(void) { return 0xFFFFFFFF; }
u32 wl_pid = 0x42, wl_ppid = 0x40;
u32 wl_new_pid(void)
{
    for (;;) {
        u32 p = (0x100 + ((api->ms() * 2654435761u + (u32)api->rand()) % 0x3E00u)) & ~3u;
        if (p != wl_pid && p != wl_ppid) return p;
    }
}
A(k_GetCurrentProcessId)(void) { return wl_pid; }
A(k_GetCurrentThread)(void) { return 0xFFFFFFFE; }
A(k_GetCurrentThreadId)(void) { return wl_cur ? wl_cur->id : 1; }
/* The Windows version a program sees.  Like on real Windows: programs
 * whose manifest says they know Windows 10 (supportedOS
 * {8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}) get 10.0.19045 (22H2); older
 * programs keep seeing Windows 7 SP1, which is what they were tested on. */
static int knows_win10(void)
{
    int yes = 0;                       /* looked up each time: programs ask rarely */
    if (!wl_main_module) return 0;
    u32 sz = 0;
    const u8 *m = wl_find_resource((u32)wl_main_module->base, 24, 1, &sz);
    static const char id[] = "8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a";
    for (u32 i = 0; m && i + 36 <= sz && !yes; i++) {
        u32 k = 0;
        for (; k < 36; k++) { u8 c = m[i + k]; if (c >= 'A' && c <= 'F') c += 32; if (c != (u8)id[k]) break; }
        if (k == 36) yes = 1;
    }
    return yes;
}
static void ver_fill(u32 *v, int win10) { if (win10) { v[1] = 10; v[2] = 0; v[3] = 19045; } else { v[1] = 6; v[2] = 1; v[3] = 7601; } v[4] = 2; }
A(k_GetVersion)(void) { return knows_win10() ? 0x4A65000A : 0x1DB10106; }
A(k_GetVersionExA)(u32 *v)
{
    u32 sz = v[0];
    int w10 = knows_win10();
    ver_fill(v, w10);
    char *csd = (char *)(v + 5); memset(csd, 0, 128); if (!w10) wl_strcpy(csd, "Service Pack 1");
    if (sz >= 156) { u16 *x = (u16 *)((u8 *)v + 148); x[0] = w10 ? 0 : 1; x[1] = 0; x[2] = 0x100; ((u8 *)v)[154] = 1; }
    return 1;
}
A(k_GetVersionExW)(u32 *v)
{
    u32 sz = v[0];
    int w10 = knows_win10();
    ver_fill(v, w10);
    WCHAR *csd = (WCHAR *)(v + 5); memset(csd, 0, 256); if (!w10) put_w("Service Pack 1", csd, 128);
    if (sz >= 284) { u16 *x = (u16 *)((u8 *)v + 276); x[0] = w10 ? 0 : 1; x[1] = 0; x[2] = 0x100; ((u8 *)v)[282] = 1; }
    return 1;
}
A(k_VerifyVersionInfoA)(void *v, u32 m, u32 lo, u32 hi) { (void)v; (void)m; (void)lo; (void)hi; return 1; }
A(k_VerSetConditionMask)(u32 lo, u32 hi, u32 type, u32 cond) { (void)type; (void)cond; (void)hi; return lo; }
A(k_IsProcessorFeaturePresent)(u32 f) { return f == 0 || f == 2 || f == 3 || f == 6 || f == 7 || f == 10; }
A(k_IsDebuggerPresent)(void) { return 0; }
A(k_OutputDebugStringA)(const char *s) { (void)s; return 0; }
A(k_OutputDebugStringW)(const WCHAR *s) { (void)s; return 0; }
A(k_DebugBreak)(void) { wl_fatal("The program stopped at a debugger breakpoint."); }
A(k_SetUnhandledExceptionFilter)(u32 f) { u32 o = wl_proc.filter; wl_proc.filter = f; return o; }
A(k_UnhandledExceptionFilter)(void *p) { (void)p; return 1; }
A(k_GetLastError)(void) { return wl_get_error(); }
A(k_SetLastError)(u32 e) { wl_set_error(e); return 0; }
A(k_SetErrorMode)(u32 m) { (void)m; return 0; }
A(k_GetErrorMode)(void) { return 0; }
A(k_GetSystemInfo)(u32 *si)
{
    memset(si, 0, 36);
    si[1] = 4096; si[2] = 0x10000; si[3] = 0x7FFEFFFF; si[4] = 1; si[5] = 1;
    si[6] = 586; si[7] = 65536; ((u16 *)si)[16] = 6; ((u16 *)si)[17] = 0x0F00;
    return 0;
}
A(k_GlobalMemoryStatus)(u32 *ms)
{
    pico_mem_t m; api->meminfo(&m);
    ms[0] = 32; ms[1] = m.total ? (u32)((u64)m.used * 100 / m.total) : 50;
    ms[2] = m.total; ms[3] = m.free_bytes; ms[4] = m.total; ms[5] = m.free_bytes;
    ms[6] = 0x7FFE0000; ms[7] = m.free_bytes;
    return 0;
}
A(k_GlobalMemoryStatusEx)(u32 *ms)
{
    pico_mem_t m; api->meminfo(&m);
    ms[0] = 64; ms[1] = m.total ? (u32)((u64)m.used * 100 / m.total) : 50;
    ms[2] = m.total; ms[3] = 0; ms[4] = m.free_bytes; ms[5] = 0;
    ms[6] = m.total; ms[7] = 0; ms[8] = m.free_bytes; ms[9] = 0;
    ms[10] = 0x7FFE0000; ms[11] = 0; ms[12] = m.free_bytes; ms[13] = 0; ms[14] = 0; ms[15] = 0;
    return 1;
}

/* environment */
static char *env_find(const char *n)
{
    int l = (int)wl_strlen(n);
    for (int i = 0; wl_proc.envp[i]; i++)
        if (!wl_strnicmp(wl_proc.envp[i], n, (size_t)l) && wl_proc.envp[i][l] == '=') return wl_proc.envp[i] + l + 1;
    return 0;
}
A(k_GetEnvironmentVariableA)(const char *n, char *buf, u32 sz)
{
    char *v = env_find(n);
    if (!v) { wl_set_error(203); return 0; }
    return put_a(v, buf, sz);
}
A(k_GetEnvironmentVariableW)(const WCHAR *n, WCHAR *buf, u32 sz)
{
    char *a = W2A(n); char *v = env_find(a); wl_free(a);
    if (!v) { wl_set_error(203); return 0; }
    return put_w(v, buf, sz);
}
A(k_SetEnvironmentVariableA)(const char *n, const char *v)
{
    int l = (int)wl_strlen(n), i;
    for (i = 0; wl_proc.envp[i]; i++)
        if (!wl_strnicmp(wl_proc.envp[i], n, (size_t)l) && wl_proc.envp[i][l] == '=') break;
    if (!v) {
        if (wl_proc.envp[i]) for (; wl_proc.envp[i]; i++) { wl_proc.envp[i] = wl_proc.envp[i + 1]; wl_proc.wenvp[i] = wl_proc.wenvp[i + 1]; }
        return 1;
    }
    if (i >= 22) return 0;
    char *s = wl_alloc((u32)(l + wl_strlen(v) + 2));
    wl_strcpy(s, n); wl_strcat(s, "="); wl_strcat(s, v);
    if (!wl_proc.envp[i]) { wl_proc.envp[i + 1] = 0; wl_proc.wenvp[i + 1] = 0; }
    wl_proc.envp[i] = s; wl_proc.wenvp[i] = wl_a2w_dup(s);
    return 1;
}
A(k_SetEnvironmentVariableW)(const WCHAR *n, const WCHAR *v)
{
    char *a = W2A(n), *b = W2A(v); u32 r = k_SetEnvironmentVariableA(a, b); wl_free(a); wl_free(b); return r;
}
A(k_GetEnvironmentStringsA)(void)
{
    u32 n = 2;
    for (int i = 0; wl_proc.envp[i]; i++) n += (u32)wl_strlen(wl_proc.envp[i]) + 1;
    char *b = wl_alloc(n), *p = b;
    for (int i = 0; wl_proc.envp[i]; i++) { wl_strcpy(p, wl_proc.envp[i]); p += wl_strlen(p) + 1; }
    return (u32)b;
}
A(k_GetEnvironmentStringsW)(void)
{
    u32 n = 2;
    for (int i = 0; wl_proc.envp[i]; i++) n += (u32)wl_strlen(wl_proc.envp[i]) + 1;
    WCHAR *b = wl_alloc(n * 2), *p = b;
    for (int i = 0; wl_proc.envp[i]; i++) { int l = (int)wl_strlen(wl_proc.envp[i]) + 1; wl_a2w(wl_proc.envp[i], l, p, l); p += l; }
    return (u32)b;
}
A(k_FreeEnvironmentStrings)(void *p) { wl_free(p); return 1; }
A(k_ExpandEnvironmentStringsA)(const char *s, char *d, u32 n)
{
    char out[1024]; int o = 0;
    while (*s && o < 1000) {
        if (*s == '%') {
            const char *e = wl_strchr(s + 1, '%');
            if (e) {
                char nm[64]; wl_strncpy0(nm, s + 1, (size_t)(e - s) < 64 ? (size_t)(e - s) : 64);
                char *v = env_find(nm);
                if (v) { while (*v && o < 1000) out[o++] = *v++; s = e + 1; continue; }
            }
        }
        out[o++] = *s++;
    }
    out[o] = 0;
    return put_a(out, d, n) + (d && (u32)o + 1 <= n ? 1 : 0);
}
A(k_ExpandEnvironmentStringsW)(const WCHAR *s, WCHAR *d, u32 n)
{
    char *a = W2A(s); char out[1024]; k_ExpandEnvironmentStringsA(a, out, sizeof out); wl_free(a);
    u32 r = put_w(out, d, n);
    return d && r < n ? r + 1 : r;
}
A(k_GetComputerNameA)(char *b, u32 *n) { if (*n < 7) { *n = 7; return 0; } wl_strcpy(b, "PICOOS"); *n = 6; return 1; }
A(k_GetComputerNameW)(WCHAR *b, u32 *n) { if (*n < 7) { *n = 7; return 0; } put_w("PICOOS", b, 7); *n = 6; return 1; }
A(k_GetSystemDirectoryA)(char *b, u32 n) { return put_a("C:\\Windows\\System32", b, n); }
A(k_GetSystemDirectoryW)(WCHAR *b, u32 n) { return put_w("C:\\Windows\\System32", b, n); }
A(k_GetWindowsDirectoryA)(char *b, u32 n) { return put_a("C:\\Windows", b, n); }
A(k_GetWindowsDirectoryW)(WCHAR *b, u32 n) { return put_w("C:\\Windows", b, n); }
A(k_GetTempPathA)(u32 n, char *b) { return put_a("C:\\", b, n); }
A(k_GetTempPathW)(u32 n, WCHAR *b) { return put_w("C:\\", b, n); }
static void cur_dir(char *o)
{
    wl_strcpy(o, "C:\\"); wl_strcat(o, wl_cwd);
    for (char *q = o; *q; q++) if (*q == '/') *q = '\\';
    int l = (int)wl_strlen(o); if (l > 3 && o[l - 1] == '\\') o[l - 1] = 0;
}
A(k_GetCurrentDirectoryA)(u32 n, char *b) { char o[WL_PATH + 4]; cur_dir(o); return put_a(o, b, n); }
A(k_GetCurrentDirectoryW)(u32 n, WCHAR *b) { char o[WL_PATH + 4]; cur_dir(o); return put_w(o, b, n); }
A(k_SetCurrentDirectoryA)(const char *p) { (void)p; return 1; }
A(k_SetCurrentDirectoryW)(const WCHAR *p) { (void)p; return 1; }
static void full_path(const char *in, char *out)
{
    char n[WL_PATH];
    if (!wl_map_path(in, n)) { wl_strcpy(out, "C:\\"); return; }
    for (char *q = n; *q; q++) if (*q == '/') *q = '\\';
    wl_strcpy(out, "C:\\"); wl_strcat(out, n);
}
A(k_GetFullPathNameA)(const char *in, u32 n, char *b, char **fp)
{
    char t[WL_PATH + 8]; full_path(in, t);
    u32 r = put_a(t, b, n);
    if (fp && b && r < n) { char *f = b; for (char *q = b; *q; q++) if (*q == '\\') f = q + 1; *fp = f; }
    return r;
}
A(k_GetFullPathNameW)(const WCHAR *in, u32 n, WCHAR *b, WCHAR **fp)
{
    char *a = W2A(in); char t[WL_PATH + 8]; full_path(a, t); wl_free(a);
    u32 r = put_w(t, b, n);
    if (fp && b && r < n) *fp = b + 3;
    return r;
}
A(k_GetShortPathNameA)(const char *a, char *b, u32 n) { return put_a(a, b, n); }
A(k_GetLongPathNameA)(const char *a, char *b, u32 n) { return put_a(a, b, n); }
/* names handed out by GetTempFileName(...,0): Windows creates them as empty
 * files; here they stay virtual (no USB write) until the program writes one,
 * but DeleteFile/GetFileAttributes treat them as existing */
static char tmp_names[16][48];
int wl_tmp_virtual(const char *p, int remove)
{
    if (!p) return 0;
    for (int i = 0; i < 16; i++)
        if (tmp_names[i][0] && !wl_stricmp(tmp_names[i], p)) { if (remove) tmp_names[i][0] = 0; return 1; }
    return 0;
}
A(k_GetTempFileNameA)(const char *dir, const char *pre, u32 u, char *out)
{
    (void)dir; static u32 ctr; static int slot;
    int unique = !u;
    if (!ctr) ctr = (api->ms() & 0xFFF) + 1;
    for (int tries = 0; tries < 64; tries++) {
        if (unique) u = ctr++ & 0xFFFF;
        if (!u) continue;
        wl_snprintf(out, 260, "C:\\%.3s%X.tmp", pre ? pre : "tmp", u);
        if (!unique) return u;
        if (!wl_file_exists(out, 0) && !wl_tmp_virtual(out, 0)) break;
    }
    wl_strncpy0(tmp_names[slot], out, sizeof tmp_names[0]);
    slot = (slot + 1) & 15;
    return u;
}
A(k_GetTempFileNameW)(const WCHAR *dir, const WCHAR *pre, u32 u, WCHAR *out)
{
    char *p = W2A(pre); char t[64]; u32 r = k_GetTempFileNameA(0, p, u, t); wl_free(p); put_w(t, out, 260); (void)dir; return r;
}

/* ---------------------------------------------------- threads/sync -- */
A(k_CreateThread)(void *sa, u32 ss, u32 fn, u32 par, u32 fl, u32 *tid) { (void)sa; (void)ss; return wl_create_thread(fn, par, (fl & 4) != 0, tid); }
A(k_ExitThread)(u32 c) { wl_exit_thread(c); }
A(k_GetExitCodeThread)(u32 h, u32 *c) { *c = h == 0xFFFFFFFE ? 259 : wl_thread_exit_code(h); return 1; }
A(k_ResumeThread)(u32 h) { if (wl_handle_type(h) == HT_PROCESS) return 1; return (u32)wl_resume_thread(h); }   /* a child's main thread already runs */
A(k_SuspendThread)(u32 h) { (void)h; return 0; }
A(k_TerminateThread)(u32 h, u32 c) { (void)h; (void)c; return 0; }
A(k_SetThreadPriority)(u32 h, int p) { (void)h; (void)p; return 1; }
A(k_GetThreadPriority)(u32 h) { (void)h; return 0; }
A(k_SetPriorityClass)(u32 h, u32 p) { (void)h; (void)p; return 1; }
A(k_GetPriorityClass)(u32 h) { (void)h; return 0x20; }
A(k_GetProcessAffinityMask)(u32 h, u32 *a, u32 *b) { (void)h; *a = 1; *b = 1; return 1; }
A(k_SetThreadAffinityMask)(u32 h, u32 m) { (void)h; (void)m; return 1; }
A(k_SetProcessAffinityMask)(u32 h, u32 m) { (void)h; (void)m; return 1; }
A(k_Sleep)(u32 ms) { wl_sleep(ms); return 0; }
A(k_SleepEx)(u32 ms, u32 al) { (void)al; wl_sleep(ms); return 0; }
A(k_SwitchToThread)(void) { wl_yield(); return 1; }
A(k_WaitForSingleObject)(u32 h, u32 ms) { return wl_wait(h, ms); }
A(k_WaitForSingleObjectEx)(u32 h, u32 ms, u32 al) { (void)al; return wl_wait(h, ms); }
A(k_WaitForMultipleObjects)(u32 n, u32 *h, u32 all, u32 ms)
{
    u32 start = api->ms();
    for (;;) {
        u32 done = 0;
        for (u32 i = 0; i < n; i++) {
            if (wl_wait(h[i], 0) == 0) { if (!all) return i; done++; }
        }
        if (all && done == n) return 0;
        if (ms != 0xFFFFFFFF && api->ms() - start >= ms) return 0x102;
        wl_sleep(1);
    }
}
A(k_WaitForMultipleObjectsEx)(u32 n, u32 *h, u32 all, u32 ms, u32 al) { (void)al; return k_WaitForMultipleObjects(n, h, all, ms); }
A(k_CreateEventA)(void *sa, u32 man, u32 st, const char *n) { (void)sa; (void)n; return wl_new_event((int)man, (int)st); }
A(k_CreateEventW)(void *sa, u32 man, u32 st, const WCHAR *n) { (void)sa; (void)n; return wl_new_event((int)man, (int)st); }
A(k_CreateEventExA)(void *sa, const char *n, u32 fl, u32 acc) { (void)sa; (void)n; (void)acc; return wl_new_event(fl & 1, (fl & 2) != 0); }
A(k_CreateEventExW)(void *sa, const WCHAR *n, u32 fl, u32 acc) { (void)sa; (void)n; (void)acc; return wl_new_event(fl & 1, (fl & 2) != 0); }
A(k_SetEvent)(u32 h) { return (u32)wl_set_event(h, 1); }
A(k_ResetEvent)(u32 h) { return (u32)wl_set_event(h, 0); }
A(k_PulseEvent)(u32 h) { wl_set_event(h, 1); wl_yield(); return (u32)wl_set_event(h, 0); }
A(k_CreateMutexA)(void *sa, u32 own, const char *n) { (void)sa; (void)n; return wl_new_mutex((int)own); }
A(k_CreateMutexW)(void *sa, u32 own, const WCHAR *n) { (void)sa; (void)n; return wl_new_mutex((int)own); }
A(k_OpenMutexA)(u32 a, u32 i, const char *n) { (void)a; (void)i; (void)n; wl_set_error(ERR_FILE_NOT_FOUND); return 0; }
A(k_ReleaseMutex)(u32 h) { return (u32)wl_release_mutex(h); }
A(k_CreateSemaphoreA)(void *sa, s32 i, s32 m, const char *n) { (void)sa; (void)n; return wl_new_sema(i, m); }
A(k_CreateSemaphoreW)(void *sa, s32 i, s32 m, const WCHAR *n) { (void)sa; (void)n; return wl_new_sema(i, m); }
A(k_ReleaseSemaphore)(u32 h, s32 n, s32 *p) { return (u32)wl_release_sema(h, n, p); }
A(k_CloseHandle)(u32 h) { wl_handle_close(h); return 1; }
A(k_DuplicateHandle)(u32 sp, u32 sh, u32 tp, u32 *th, u32 acc, u32 inh, u32 opt) { (void)sp; (void)tp; (void)acc; (void)inh; (void)opt; *th = sh; return 1; }
typedef struct { u32 dbg; s32 lock, rec; u32 owner, sem, spin; } cs_t;
A(k_InitializeCriticalSection)(cs_t *c) { memset(c, 0, sizeof *c); c->lock = -1; return 0; }
A(k_InitializeCriticalSectionAndSpinCount)(cs_t *c, u32 s) { k_InitializeCriticalSection(c); c->spin = s; return 1; }
A(k_InitializeCriticalSectionEx)(cs_t *c, u32 s, u32 f) { (void)f; return k_InitializeCriticalSectionAndSpinCount(c, s); }
A(k_EnterCriticalSection)(cs_t *c)
{
    u32 me = wl_cur ? wl_cur->id : 1;
    while (c->rec > 0 && c->owner != me) wl_sleep(1);
    c->owner = me; c->rec++; c->lock++;
    return 0;
}
A(k_TryEnterCriticalSection)(cs_t *c)
{
    u32 me = wl_cur ? wl_cur->id : 1;
    if (c->rec > 0 && c->owner != me) return 0;
    c->owner = me; c->rec++; c->lock++;
    return 1;
}
A(k_LeaveCriticalSection)(cs_t *c) { if (c->rec > 0 && --c->rec == 0) c->owner = 0; c->lock--; return 0; }
A(k_DeleteCriticalSection)(cs_t *c) { (void)c; return 0; }
A(k_InterlockedIncrement)(s32 *p) { return (u32)++*p; }
A(k_InterlockedDecrement)(s32 *p) { return (u32)--*p; }
A(k_InterlockedExchange)(s32 *p, s32 v) { s32 o = *p; *p = v; return (u32)o; }
A(k_InterlockedExchangeAdd)(s32 *p, s32 v) { s32 o = *p; *p += v; return (u32)o; }
A(k_InterlockedCompareExchange)(s32 *p, s32 x, s32 c) { s32 o = *p; if (o == c) *p = x; return (u32)o; }
A(k_InitializeSListHead)(u32 *h) { h[0] = h[1] = 0; return 0; }
/* SRW locks and condition variables: cooperative threads make them simple */
A(k_InitializeSRWLock)(u32 *l) { *l = 0; return 0; }
A(k_AcquireSRWLockExclusive)(u32 *l) { while (*l) wl_sleep(1); *l = 1; return 0; }
A(k_ReleaseSRWLockExclusive)(u32 *l) { *l = 0; return 0; }
A(k_AcquireSRWLockShared)(u32 *l) { while (*l == 1) wl_sleep(1); if (!*l) *l = 2; return 0; }
A(k_ReleaseSRWLockShared)(u32 *l) { *l = 0; return 0; }
A(k_TryAcquireSRWLockExclusive)(u32 *l) { if (*l) return 0; *l = 1; return 1; }
A(k_InitializeConditionVariable)(u32 *c) { *c = 0; return 0; }
A(k_WakeConditionVariable)(u32 *c) { (*c)++; return 0; }
A(k_WakeAllConditionVariable)(u32 *c) { (*c)++; return 0; }
A(k_SleepConditionVariableCS)(u32 *c, cs_t *cs, u32 ms)
{
    u32 seen = *c, start = api->ms();
    k_LeaveCriticalSection(cs);
    while (*c == seen) { if (ms != 0xFFFFFFFF && api->ms() - start >= ms) { k_EnterCriticalSection(cs); wl_set_error(1460); return 0; } wl_sleep(1); }
    k_EnterCriticalSection(cs);
    return 1;
}
A(k_SleepConditionVariableSRW)(u32 *c, u32 *l, u32 ms, u32 f)
{
    u32 seen = *c, start = api->ms(); (void)f;
    *l = 0;
    while (*c == seen) { if (ms != 0xFFFFFFFF && api->ms() - start >= ms) { *l = 1; wl_set_error(1460); return 0; } wl_sleep(1); }
    *l = 1;
    return 1;
}
A(k_InitOnceExecuteOnce)(u32 *once, u32 fn, u32 par, u32 *ctx)
{
    if (*once == 2) return 1;
    *once = 2;
    return ((BOOL (WINAPI *)(u32 *, u32, u32 *))fn)(once, par, ctx);
}
/* TLS slots: like Windows, a new or freed slot reads 0 in every thread */
static u8 tls_used[64];
extern void wl_tls_clear_slot(u32 i);
void wl_tls_reset(void) { memset(tls_used, 0, sizeof tls_used); }
A(k_TlsAlloc)(void)
{
    for (int i = 0; i < 64; i++) if (!tls_used[i]) { tls_used[i] = 1; wl_tls_clear_slot((u32)i); wl_set_error(0); return (u32)i; }
    wl_set_error(8);
    return 0xFFFFFFFF;
}
A(k_TlsFree)(u32 i)
{
    if (i >= 64 || !tls_used[i]) { wl_set_error(87); return 0; }
    tls_used[i] = 0; wl_tls_clear_slot(i);
    return 1;
}
A(k_TlsGetValue)(u32 i) { wl_set_error(0); return i < 64 ? *(u32 *)(wl_teb() + 0xE10 + i * 4) : 0; }
A(k_TlsSetValue)(u32 i, u32 v) { if (i >= 64) return 0; *(u32 *)(wl_teb() + 0xE10 + i * 4) = v; return 1; }
A(k_FlsAlloc)(u32 cb) { (void)cb; return k_TlsAlloc(); }
A(k_EncodePointer)(u32 p) { return p; }

/* ----------------------------------------------------------- memory -- */
/* VirtualAlloc works like on Windows: reservations have a 64 KB
 * granularity, a wanted address is honoured when that part of the address
 * space is free (allocators such as Chromium's PartitionAlloc reserve,
 * release and re-reserve at an aligned address), released memory comes
 * back as zeros.  The address space is an arena taken from the PicoOS heap
 * when a program first asks; when it is full, blocks come from the heap. */
#define VA_UNIT 65536u
#define NVA 128
static struct { u8 *aligned; void *block; u32 size; } va[NVA];
static u8  *arena, *arena_block;
static u32  arena_units;
static u16 *arena_map;                 /* per 64 KB: 0 free, else allocation start index + 1 */
static int  arena_tried;
void wl_va_reset(void)                 /* a new program: the old blocks were freed with it */
{
    memset(va, 0, sizeof va);
    if (arena_block) api->free(arena_block);          /* not part of the program heap */
    arena = arena_block = 0; arena_map = 0; arena_units = 0; arena_tried = 0;
}
static void arena_init(void)
{
    if (arena_tried) return;
    arena_tried = 1;
    static const u32 mb[] = { 256, 192, 128, 96, 64, 32 };
    for (u32 i = 0; i < sizeof mb / sizeof mb[0]; i++) {
        u32 n = mb[i] << 20;
        u8 *b = api->malloc(n + VA_UNIT);
        if (!b) continue;
        u16 *m = wl_alloc((n / VA_UNIT) * 2);
        if (!m) { api->free(b); continue; }
        arena_block = b;
        arena = (u8 *)(((u32)b + VA_UNIT - 1) & ~(VA_UNIT - 1));
        arena_units = n / VA_UNIT;
        arena_map = m;
        memset(arena, 0, n);
        if (wl_proc.running) { char t[80]; wl_snprintf(t, sizeof t, "WL arena %u MB at %x\r\n", mb[i], (u32)arena); wl_trace_text(t); }
        return;
    }
}
static int in_arena(u32 a) { return arena && a >= (u32)arena && a < (u32)arena + arena_units * VA_UNIT; }
static u32 arena_take(u32 first, u32 units)
{
    for (u32 i = 0; i < units; i++) arena_map[first + i] = (u16)(first + 1);
    return (u32)arena + first * VA_UNIT;
}
A(k_VirtualAlloc)(u32 addr, u32 size, u32 type, u32 prot)
{
    (void)prot;
    if (!size) { wl_set_error(87); return 0; }
    arena_init();
    u32 units = (size + (addr & (VA_UNIT - 1)) + VA_UNIT - 1) / VA_UNIT;
    if (addr) {
        /* inside something already reserved: committing it */
        if (in_arena(addr)) {
            u32 u = (addr - (u32)arena) / VA_UNIT;
            if (arena_map[u]) {
                if (u + units > arena_units) { wl_set_error(487); return 0; }
                return (type & 0x2000) && !(type & 0x1000) ? 0 : addr & ~4095u;
            }
            if (type & 0x2000 || type & 0x1000) {         /* reserve at this address if it is free */
                if (u + units > arena_units) { wl_set_error(487); return 0; }
                for (u32 i = 0; i < units; i++) if (arena_map[u + i]) { wl_set_error(487); return 0; }
                return arena_take(u, units);
            }
        }
        for (int i = 0; i < NVA; i++)
            if (va[i].aligned && addr >= (u32)va[i].aligned && addr + size <= (u32)va[i].aligned + va[i].size) return addr & ~4095u;
        wl_set_error(487);                                /* ERROR_INVALID_ADDRESS: the caller lets us choose */
        return 0;
    }
    if (arena) {
        int top = (type & 0x100000) != 0;                 /* MEM_TOP_DOWN */
        u32 run = 0;
        if (!top) {
            for (u32 i = 0; i < arena_units; i++) {
                run = arena_map[i] ? 0 : run + 1;
                if (run == units) return arena_take(i + 1 - units, units);
            }
        } else {
            for (u32 i = arena_units; i-- > 0;) {
                run = arena_map[i] ? 0 : run + 1;
                if (run == units) return arena_take(i, units);
            }
        }
    }
    for (int i = 0; i < NVA; i++) if (!va[i].aligned) {
        void *b = wl_alloc(size + VA_UNIT);
        if (!b) { wl_set_error(8); return 0; }
        va[i].block = b; va[i].aligned = (u8 *)(((u32)b + VA_UNIT - 1) & ~(VA_UNIT - 1)); va[i].size = size;
        return (u32)va[i].aligned;
    }
    wl_set_error(8);
    return 0;
}
A(k_VirtualFree)(u32 addr, u32 size, u32 type)
{
    if (in_arena(addr)) {
        u32 u = (addr - (u32)arena) / VA_UNIT;
        if (!arena_map[u]) { wl_set_error(487); return 0; }
        if (type & 0x8000) {                              /* MEM_RELEASE: the whole reservation */
            u32 first = arena_map[u] - 1u;
            if ((u32)arena + first * VA_UNIT != addr || size) { wl_set_error(87); return 0; }
            u32 n = 0;
            while (first + n < arena_units && arena_map[first + n] == first + 1) n++;
            memset(arena + first * VA_UNIT, 0, n * VA_UNIT);
            for (u32 i = 0; i < n; i++) arena_map[first + i] = 0;
            return 1;
        }
        if (type & 0x4000) {                              /* MEM_DECOMMIT: the pages read as zeros again */
            u32 a = addr & ~4095u, end = size ? ((addr + size + 4095) & ~4095u) : 0;
            if (!size) {                                  /* the whole reservation from addr */
                u32 first = arena_map[u] - 1u, n = 0;
                while (first + n < arena_units && arena_map[first + n] == first + 1) n++;
                end = (u32)arena + (first + n) * VA_UNIT;
            }
            if (end > a) memset((void *)a, 0, end - a);
        }
        return 1;
    }
    if (!(type & 0x8000)) return 1;
    for (int i = 0; i < NVA; i++) if ((u32)va[i].aligned == addr) { wl_free(va[i].block); va[i].aligned = 0; return 1; }
    wl_set_error(487);
    return 0;
}
A(k_VirtualProtect)(u32 a, u32 s, u32 np, u32 *op) { (void)a; (void)s; (void)np; if (op) *op = 0x04; return 1; }
A(k_VirtualQuery)(u32 a, u32 *mbi, u32 len)
{
    if (len < 28) { wl_set_error(24); return 0; }
    mbi[0] = a & ~4095u; mbi[1] = a & ~4095u; mbi[2] = 0x40; mbi[3] = 4096;
    mbi[4] = 0x1000; mbi[5] = 0x40; mbi[6] = 0x20000;
    if (in_arena(a)) {
        u32 u = (a - (u32)arena) / VA_UNIT, v = arena_map[u], e = u;
        while (e < arena_units && arena_map[e] == v) e++;
        if (!v) { mbi[1] = 0; mbi[2] = 0; mbi[4] = 0x10000; mbi[5] = 1; mbi[6] = 0; }   /* MEM_FREE */
        else { mbi[1] = (u32)arena + (v - 1) * VA_UNIT; mbi[2] = 0x04; mbi[5] = 0x04; }
        mbi[3] = (u32)arena + e * VA_UNIT - mbi[0];
        return 28;
    }
    for (int i = 0; i < NVA; i++)
        if (va[i].aligned && a >= (u32)va[i].aligned && a < (u32)va[i].aligned + va[i].size) {
            mbi[1] = (u32)va[i].aligned; mbi[2] = 0x04; mbi[5] = 0x04;
            mbi[3] = ((u32)va[i].aligned + ((va[i].size + 4095) & ~4095u)) - mbi[0];
            return 28;
        }
    for (wl_module_t *m = wl_modules; m; m = m->next)
        if (!m->builtin && a >= (u32)m->base && a < (u32)m->base + m->size) { mbi[1] = (u32)m->base; mbi[6] = 0x1000000; }
    return 28;
}
A(k_HeapCreate)(u32 o, u32 i, u32 m) { (void)o; (void)i; (void)m; static u32 n; return 0x7FFE0010 + (n++ & 0xFF) * 16; }
A(k_HeapDestroy)(u32 h) { (void)h; return 1; }
A(k_GetProcessHeap)(void) { return 0x7FFE0000; }
A(k_GetProcessHeaps)(u32 n, u32 *h) { if (n) h[0] = 0x7FFE0000; return 1; }
A(k_HeapAlloc)(u32 h, u32 f, u32 n) { (void)h; (void)f; void *p = wl_alloc(n ? n : 1); if (!p) wl_set_error(8); return (u32)p; }
A(k_HeapReAlloc)(u32 h, u32 f, void *p, u32 n)
{
    (void)h;
    if (f & 0x10) return wl_size(p) >= n ? (u32)p : 0;   /* REALLOC_IN_PLACE_ONLY */
    u32 old = wl_size(p);
    u8 *q = wl_realloc(p, n ? n : 1);
    if (q && n > old && q == p) memset(q + old, 0, n - old);
    return (u32)q;
}
A(k_HeapFree)(u32 h, u32 f, void *p) { (void)h; (void)f; wl_free(p); return 1; }
A(k_HeapSize)(u32 h, u32 f, void *p) { (void)h; (void)f; return p ? wl_size(p) : 0xFFFFFFFF; }
A(k_HeapValidate)(u32 h, u32 f, void *p) { (void)h; (void)f; (void)p; return 1; }
A(k_HeapCompact)(u32 h, u32 f) { (void)h; (void)f; return 1 << 20; }
A(k_HeapSetInformation)(u32 h, u32 c, void *i, u32 l) { (void)h; (void)c; (void)i; (void)l; return 1; }
A(k_GlobalAlloc)(u32 f, u32 n) { (void)f; return (u32)wl_alloc(n ? n : 1); }
A(k_GlobalReAlloc)(void *p, u32 n, u32 f) { (void)f; return (u32)wl_realloc(p, n ? n : 1); }
A(k_GlobalFree)(void *p) { wl_free(p); return 0; }
A(k_GlobalLock)(u32 h) { return h; }
A(k_GlobalUnlock)(u32 h) { (void)h; return 1; }
A(k_GlobalSize)(void *p) { return wl_size(p); }
A(k_GlobalHandle)(u32 p) { return p; }
A(k_GlobalFlags)(u32 p) { (void)p; return 0; }
A(k_LocalAlloc)(u32 f, u32 n) { (void)f; return (u32)wl_alloc(n ? n : 1); }
A(k_LocalReAlloc)(void *p, u32 n, u32 f) { (void)f; return (u32)wl_realloc(p, n ? n : 1); }
A(k_IsBadPtr)(void *p, u32 n) { (void)n; return p == 0; }
A(k_RtlMoveMemory)(void *d, const void *s, u32 n) { wl_memmove(d, s, n); return 0; }
A(k_RtlZeroMemory)(void *d, u32 n) { memset(d, 0, n); return 0; }
A(k_RtlFillMemory)(void *d, u32 n, u32 c) { memset(d, (int)c, n); return 0; }

/* ------------------------------------------------------------ files -- */
#define STD_IN  0xFFFFFFF6u
#define STD_OUT 0xFFFFFFF5u
#define STD_ERR 0xFFFFFFF4u
A(k_GetStdHandle)(u32 n) { return n; }   /* -10/-11/-12 are our console handles */
A(k_SetStdHandle)(u32 n, u32 h) { (void)n; (void)h; return 1; }
static int is_dir_path(const char *p);
static int dir_known(const char *p);
static char made_dirs[32][WL_PATH];
A(k_CreateFileA)(const char *path, u32 acc, u32 share, void *sa, u32 disp, u32 attr, u32 tmpl)
{
    (void)share; (void)sa; (void)attr; (void)tmpl;
    if (!path) { wl_set_error(ERR_INVALID_PARAMETER); return 0xFFFFFFFF; }
    if (!wl_stricmp(path, "CONOUT$") || !wl_stricmp(path, "CON")) return STD_OUT;
    if (!wl_stricmp(path, "CONIN$")) return STD_IN;
    if (!wl_stricmp(path, "NUL")) return wl_handle_new(HT_STD, 0);
    if (wl_is_pipe_name(path)) return wl_pipe_open(path);           /* \\.\pipe\name */
    if (*path && !wl_file_exists(path, 0) && (is_dir_path(path) || dir_known(path))) {
        /* a folder: Windows opens it only with FILE_FLAG_BACKUP_SEMANTICS
         * (used for "is this folder writable" checks and directory times) */
        if (!(attr & 0x02000000u)) { wl_set_error(5); return 0xFFFFFFFF; }
        if (disp == 1) { wl_set_error(ERR_ALREADY_EXISTS); return 0xFFFFFFFF; }
        wl_set_error(0);
        return wl_handle_new(HT_STD, 0);
    }
    int write = (acc & 0x40000000u) || (acc & 0x10000000u) || (acc & 2) || (acc & 4);
    int exists = wl_file_exists(path, 0);
    int create = 0, trunc = 0;
    switch (disp) {
    case 1: if (exists) { wl_set_error(ERR_FILE_EXISTS); return 0xFFFFFFFF; } create = 1; break;  /* CREATE_NEW */
    case 2: create = 1; trunc = 1; break;                                                         /* CREATE_ALWAYS */
    case 3: if (!exists) { wl_set_error(ERR_FILE_NOT_FOUND); return 0xFFFFFFFF; } break;          /* OPEN_EXISTING */
    case 4: create = 1; break;                                                                    /* OPEN_ALWAYS */
    case 5: if (!exists) { wl_set_error(ERR_FILE_NOT_FOUND); return 0xFFFFFFFF; } trunc = 1; break;/* TRUNCATE_EXISTING */
    }
    wl_file_t *f = wl_file_open(path, write || create, create, trunc);
    if (!f) { wl_set_error(ERR_FILE_NOT_FOUND); return 0xFFFFFFFF; }
    /* FILE_APPEND_DATA without WRITE_DATA/GENERIC_WRITE: a log that other
     * programs (other WinLite windows) may append to at the same time */
    if ((acc & 4) && !(acc & 0x40000000u) && !(acc & 0x10000000u) && !(acc & 2)) f->append = 1;
    if (attr & 0x04000000u) wl_file_delete_on_close(f);      /* FILE_FLAG_DELETE_ON_CLOSE: a scratch file */
    else if (create && !exists) wl_file_flush(f);
    wl_set_error((disp == 2 || disp == 4) && exists ? ERR_ALREADY_EXISTS : 0);
    return wl_handle_new(HT_FILE, f);
}
A(k_CreateFileW)(const WCHAR *p, u32 a, u32 s, void *sa, u32 d, u32 at, u32 t) { char *x = W2A(p); u32 h = k_CreateFileA(x, a, s, sa, d, at, t); wl_free(x); return h; }
A(k_ReadFile)(u32 h, void *buf, u32 n, u32 *got, void *ov)
{
    (void)ov;
    if (got) *got = 0;
    if (h == STD_IN) {
        int r = wl_con_read(buf, (int)n, 1);
        if (got) *got = (u32)(r < 0 ? 0 : r);
        return 1;
    }
    if (wl_handle_type(h) == HT_PIPE) return (u32)wl_pipe_read(h, buf, n, got, ov);
    wl_file_t *f = wl_handle_get(h, HT_FILE);
    if (!f) { if (wl_handle_type(h) == HT_STD) return 1; wl_set_error(ERR_INVALID_HANDLE); return 0; }
    u32 *o = ov;
    if (o) f->pos = o[2];                       /* OVERLAPPED.Offset: reads at that position */
    int r = wl_file_read(f, buf, n);
    if (r < 0) return 0;
    if (got) *got = (u32)r;
    if (o) {                                    /* completes at once: result + event like a finished I/O */
        o[0] = r == 0 && n ? 0xC0000011u : 0; o[1] = (u32)r;
        if (o[4]) wl_set_event(o[4] & ~1u, 1);
        if (r == 0 && n) { wl_set_error(38); return 0; }       /* ERROR_HANDLE_EOF */
    }
    return 1;
}
A(k_WriteFile)(u32 h, const void *buf, u32 n, u32 *put, void *ov)
{
    (void)ov;
    if (put) *put = 0;
    if (h == STD_OUT || h == STD_ERR) { wl_con_write(buf, n); if (put) *put = n; return 1; }
    if (wl_handle_type(h) == HT_PIPE) return (u32)wl_pipe_write(h, buf, n, put, ov);
    wl_file_t *f = wl_handle_get(h, HT_FILE);
    if (!f) { if (wl_handle_type(h) == HT_STD) { if (put) *put = n; return 1; } wl_set_error(ERR_INVALID_HANDLE); return 0; }
    u32 *o = ov;
    if (o && o[2] != 0xFFFFFFFFu) f->pos = o[2];
    int r = wl_file_write(f, buf, n);
    if (r < 0) { wl_set_error(5); return 0; }
    if (put) *put = (u32)r;
    if (o) { o[0] = 0; o[1] = (u32)r; if (o[4]) wl_set_event(o[4] & ~1u, 1); }
    return 1;
}
A(k_SetFilePointer)(u32 h, s32 lo, s32 *hi, u32 how)
{
    wl_file_t *f = wl_handle_get(h, HT_FILE);
    if (!f) return 0xFFFFFFFF;
    s64 base = how == 0 ? 0 : how == 1 ? (s64)f->pos : (s64)wl_file_size(f);
    s64 off = hi ? ((s64)*hi << 32) | (u32)lo : lo;
    s64 np = base + off;
    if (np < 0) { wl_set_error(131); return 0xFFFFFFFF; }
    f->pos = (u32)np;
    if (hi) *hi = 0;
    return f->pos;
}
A(k_SetFilePointerEx)(u32 h, u32 lo, s32 hi, u32 *out, u32 how)
{
    s32 h2 = hi;
    u32 r = k_SetFilePointer(h, (s32)lo, &h2, how);
    if (r == 0xFFFFFFFF && wl_get_error()) return 0;
    if (out) { out[0] = r; out[1] = 0; }
    return 1;
}
A(k_GetFileSize)(u32 h, u32 *hi) { wl_file_t *f = wl_handle_get(h, HT_FILE); if (hi) *hi = 0; return f ? wl_file_size(f) : 0xFFFFFFFF; }
A(k_GetFileSizeEx)(u32 h, u32 *sz) { wl_file_t *f = wl_handle_get(h, HT_FILE); if (!f) return 0; sz[0] = wl_file_size(f); sz[1] = 0; return 1; }
A(k_SetEndOfFile)(u32 h) { wl_file_t *f = wl_handle_get(h, HT_FILE); if (!f) return 0; wl_file_set_size(f, f->pos); return 1; }
A(k_FlushFileBuffers)(u32 h) { wl_file_t *f = wl_handle_get(h, HT_FILE); if (f) wl_file_flush(f); return 1; }
A(k_GetFileType)(u32 h) { if (h == STD_IN || h == STD_OUT || h == STD_ERR) return 2; return wl_handle_type(h) == HT_FILE ? 1 : (wl_handle_type(h) == HT_STD ? 2 : 0); }
A(k_DeleteFileA)(const char *p) { int v = wl_tmp_virtual(p, 1); if (wl_file_delete(p) || v) return 1; wl_set_error(ERR_FILE_NOT_FOUND); return 0; }
A(k_DeleteFileW)(const WCHAR *p) { char *a = W2A(p); u32 r = k_DeleteFileA(a); wl_free(a); return r; }
/* MoveFileEx with Windows' error codes: installers (Chrome's updater) back
 * up files by moving them and treat ERROR_FILE_NOT_FOUND as "nothing there" */
static int move_one(const char *pa, const char *pb)
{
    if (wl_fs_rename(pa, pb) >= 0) return 1;
    u32 sz; u8 *d = wl_load_whole(pa, &sz);     /* fallback: copy + delete */
    if (!d) return 0;
    int ok = wl_fs_write(pb, (const char *)d, sz) >= 0;
    wl_free(d);
    if (ok) wl_fs_delete(pa);
    return ok;
}
A(k_MoveFileExA)(const char *a, const char *b, u32 f)
{
    if (!a) { wl_set_error(ERR_INVALID_PARAMETER); return 0; }
    if (!b) {                                       /* delete (at reboot: now) */
        if (wl_file_delete(a)) { wl_set_error(0); return 1; }
        wl_set_error(ERR_FILE_NOT_FOUND); return 0;
    }
    char na[WL_PATH], nb[WL_PATH];
    if (!wl_map_path(a, na) || !wl_map_path(b, nb)) { wl_set_error(3); return 0; }
    if (!wl_stricmp(na, nb)) { wl_set_error(0); return 1; }
    if (wl_file_exists(a, 0)) {
        if (wl_file_exists(b, 0)) {
            if (!(f & 1)) { wl_set_error(ERR_ALREADY_EXISTS); return 0; }   /* MOVEFILE_REPLACE_EXISTING */
            wl_fs_delete(nb);
        } else if (dir_known(b)) { wl_set_error(5); return 0; }
        if (!move_one(na, nb)) { wl_set_error(5); return 0; }
        wl_set_error(0);
        return 1;
    }
    if (dir_known(a)) {                             /* a folder: move everything in it */
        if (wl_file_exists(b, 0) || dir_known(b)) { wl_set_error(ERR_ALREADY_EXISTS); return 0; }
        int la = (int)wl_strlen(na), lb = (int)wl_strlen(nb);
        while (la && na[la - 1] == '/') na[--la] = 0;
        while (lb && nb[lb - 1] == '/') nb[--lb] = 0;
        char nm[WL_PATH], to[WL_PATH];
        for (int pass = 0; pass < 64; pass++) {
            int moved = 0;
            for (int i = 0; api->fs_name(i, nm, sizeof nm); i++) {
                if (wl_strnicmp(nm, na, (u32)la) || nm[la] != '/') continue;
                if ((u32)lb + wl_strlen(nm + la) + 1 > sizeof to) continue;
                wl_strcpy(to, nb); wl_strcpy(to + lb, nm + la);
                if (move_one(nm, to)) { moved = 1; break; }   /* the list changed: restart */
            }
            if (!moved) break;
        }
        for (int i = 0; i < 32; i++)                /* an empty folder made by CreateDirectory */
            if (made_dirs[i][0] && !wl_stricmp(made_dirs[i], na)) { wl_strcpy(made_dirs[i], nb); break; }
        wl_set_error(0);
        return 1;
    }
    wl_set_error(ERR_FILE_NOT_FOUND);
    return 0;
}
A(k_MoveFileA)(const char *a, const char *b) { return k_MoveFileExA(a, b, 2); }
A(k_MoveFileW)(const WCHAR *a, const WCHAR *b) { char *x = W2A(a), *y = W2A(b); u32 r = k_MoveFileExA(x, y, 2); wl_free(x); wl_free(y); return r; }
A(k_MoveFileExW)(const WCHAR *a, const WCHAR *b, u32 f) { char *x = W2A(a), *y = W2A(b); u32 r = k_MoveFileExA(x, y, f); wl_free(x); wl_free(y); return r; }
A(k_CopyFileA)(const char *a, const char *b, u32 fail)
{
    u32 sz; char nb[WL_PATH];
    if (fail && wl_file_exists(b, 0)) { wl_set_error(ERR_FILE_EXISTS); return 0; }
    u8 *d = wl_load_whole(a, &sz);
    if (!d || !wl_map_path(b, nb)) { wl_set_error(ERR_FILE_NOT_FOUND); return 0; }
    int ok = wl_fs_write(nb, (const char *)d, sz) >= 0;
    wl_free(d);
    return (u32)ok;
}
A(k_CopyFileW)(const WCHAR *a, const WCHAR *b, u32 f) { char *x = W2A(a), *y = W2A(b); u32 r = k_CopyFileA(x, y, f); wl_free(x); wl_free(y); return r; }
static int is_dir_path(const char *p)
{
    if (!p || !*p) return 1;
    int l = (int)wl_strlen(p);
    if (p[l - 1] == '\\' || p[l - 1] == '/' || !wl_strcmp(p, ".") || !wl_strcmp(p, "..")) return 1;
    if (l == 2 && p[1] == ':') return 1;
    static const char *const sysdirs[] = {
        "C:\\Windows", "C:\\Windows\\System32", "C:\\Windows\\SystemTemp", "C:\\Windows\\Temp",
        "C:\\Program Files", "C:\\Program Files (x86)", "C:\\Program Files\\Common Files",
        "C:\\ProgramData", "C:\\Users", "C:\\Users\\Public", 0 };
    for (int i = 0; sysdirs[i]; i++) if (!wl_stricmp(p, sysdirs[i])) return 1;
    return 0;
}
/* PicoOS has no directories, only names with '/' in them: a directory
 * "exists" when CreateDirectory made it or some file lives under it */
static int dir_known(const char *p)
{
    char n[WL_PATH];
    if (!p || !wl_map_path(p, n) || !n[0]) return 0;
    int l = (int)wl_strlen(n);
    while (l && n[l - 1] == '/') n[--l] = 0;
    for (int i = 0; i < 32; i++) if (made_dirs[i][0] && !wl_stricmp(made_dirs[i], n)) return 1;
    char nm[WL_PATH];
    for (int i = 0; api->fs_name(i, nm, sizeof nm); i++)
        if (!wl_strnicmp(nm, n, (u32)l) && nm[l] == '/') return 1;
    return 0;
}
A(k_GetFileAttributesA)(const char *p)
{
    if (is_dir_path(p) || dir_known(p)) return 0x10;
    if (wl_file_exists(p, 0)) return 0x20;
    wl_set_error(ERR_FILE_NOT_FOUND);
    return 0xFFFFFFFF;
}
A(k_GetFileAttributesW)(const WCHAR *p) { char *a = W2A(p); u32 r = k_GetFileAttributesA(a); wl_free(a); return r; }
static void file_time_now(u32 *ft);
static void stamp_of_path(const char *winpath, u32 size, u32 *ft);
static void stamp_get(const char *pico, u32 size, u32 *ft);
static void stamp_set(const char *pico, const u32 *ft);
A(k_GetFileAttributesExA)(const char *p, u32 lvl, u32 *d)
{
    (void)lvl;
    u32 sz = 0, at = k_GetFileAttributesA(p);
    if (at == 0xFFFFFFFF) return 0;
    wl_file_exists(p, &sz);
    memset(d, 0, 36);
    d[0] = at; stamp_of_path(p, sz, d + 1); d[3] = d[5] = d[1]; d[4] = d[6] = d[2];
    d[8] = sz;
    return 1;
}
A(k_GetFileAttributesExW)(const WCHAR *p, u32 l, u32 *d) { char *a = W2A(p); u32 r = k_GetFileAttributesExA(a, l, d); wl_free(a); return r; }
A(k_SetFileAttributesA)(const char *p, u32 a) { (void)p; (void)a; return 1; }
A(k_SetFileAttributesW)(const WCHAR *p, u32 a) { (void)p; (void)a; return 1; }
A(k_CreateDirectoryA)(const char *p, void *sa)
{
    (void)sa;
    if (is_dir_path(p) || dir_known(p) || wl_file_exists(p, 0)) { wl_set_error(ERR_ALREADY_EXISTS); return 0; }
    char n[WL_PATH];
    if (!wl_map_path(p, n)) { wl_set_error(3); return 0; }
    int l = (int)wl_strlen(n);
    while (l && n[l - 1] == '/') n[--l] = 0;
    static int next;
    int slot = -1;
    for (int i = 0; i < 32; i++) if (!made_dirs[i][0]) { slot = i; break; }
    if (slot < 0) { slot = next; next = (next + 1) & 31; }
    wl_strncpy0(made_dirs[slot], n, WL_PATH);
    return 1;
}
A(k_CreateDirectoryW)(const WCHAR *p, void *sa) { char *a = W2A(p); u32 r = k_CreateDirectoryA(a, sa); wl_free(a); return r; }
A(k_RemoveDirectoryA)(const char *p)
{
    char n[WL_PATH];
    if (!p || !wl_map_path(p, n)) return 0;
    int l = (int)wl_strlen(n);
    while (l && n[l - 1] == '/') n[--l] = 0;
    for (int i = 0; i < 32; i++) if (made_dirs[i][0] && !wl_stricmp(made_dirs[i], n)) { made_dirs[i][0] = 0; return 1; }
    if (dir_known(p)) { wl_set_error(145); return 0; }        /* ERROR_DIR_NOT_EMPTY */
    wl_set_error(ERR_FILE_NOT_FOUND); return 0;
}
A(k_RemoveDirectoryW)(const WCHAR *p) { char *a = W2A(p); u32 r = k_RemoveDirectoryA(a); wl_free(a); return r; }
A(k_GetFileTime)(u32 h, u32 *c, u32 *a, u32 *w)
{
    wl_file_t *f = wl_handle_get(h, HT_FILE);
    u32 ft[2]; if (f) stamp_get(f->name, wl_file_size(f), ft); else file_time_now(ft);
    if (c) { c[0] = ft[0]; c[1] = ft[1]; }
    if (a) { a[0] = ft[0]; a[1] = ft[1]; }
    if (w) { w[0] = ft[0]; w[1] = ft[1]; }
    return 1;
}
A(k_SetFileTime)(u32 h, void *c, void *a, void *w)
{
    (void)c; (void)a;
    wl_file_t *f = wl_handle_get(h, HT_FILE);
    if (f && w) stamp_set(f->name, (const u32 *)w);
    return 1;
}
A(k_GetFileInformationByHandle)(u32 h, u32 *d)
{
    wl_file_t *f = wl_handle_get(h, HT_FILE);
    if (!f) return 0;
    memset(d, 0, 52); d[0] = 0x20; stamp_get(f->name, wl_file_size(f), d + 1); d[3] = d[5] = d[1]; d[4] = d[6] = d[2];
    d[7] = 0x1234; d[9] = wl_file_size(f); d[10] = 1; d[12] = h;
    return 1;
}
A(k_GetDriveTypeA)(const char *p) { (void)p; return 3; }
A(k_GetDriveTypeW)(const WCHAR *p) { (void)p; return 3; }
A(k_GetLogicalDrives)(void) { return 4; }
A(k_GetLogicalDriveStringsA)(u32 n, char *b) { if (n < 5 || !b) return 5; memcpy(b, "C:\\\0\0", 5); return 4; }
A(k_GetDiskFreeSpaceA)(const char *r, u32 *spc, u32 *bps, u32 *fc, u32 *tc)
{
    (void)r;
    u32 fkb = 64u << 10, lkb = 0, tkb = 256u << 10;
    if (api->version >= 30 && api->storage) api->storage(&fkb, &lkb, &tkb);
    if (spc) *spc = 8; if (bps) *bps = 512;              /* 4 KB clusters */
    if (fc) *fc = fkb / 4; if (tc) *tc = tkb / 4;
    return 1;
}
A(k_GetDiskFreeSpaceExA)(const char *r, u32 *fa, u32 *tot, u32 *fr)
{
    (void)r;
    /* the stick's real space (KB -> bytes, as two 32-bit halves) */
    u32 fkb = 64u << 10, lkb = 0, tkb = 256u << 10;
    if (api->version >= 30 && api->storage) api->storage(&fkb, &lkb, &tkb);
    if (lkb && lkb < fkb) fkb = lkb;                 /* one file can use at most this */
    if (fa) { fa[0] = fkb << 10; fa[1] = fkb >> 22; }
    if (tot) { tot[0] = tkb << 10; tot[1] = tkb >> 22; }
    if (fr) { fr[0] = fkb << 10; fr[1] = fkb >> 22; }
    return 1;
}
A(k_GetDiskFreeSpaceExW)(const WCHAR *r, u32 *a, u32 *b, u32 *c) { (void)r; return k_GetDiskFreeSpaceExA(0, a, b, c); }
A(k_GetVolumeInformationA)(const char *r, char *nm, u32 nn, u32 *ser, u32 *ml, u32 *fl, char *fs, u32 fsn)
{
    (void)r;
    if (nm && nn) wl_strncpy0(nm, "PICOOS", nn);
    if (ser) *ser = 0x1234ABCD; if (ml) *ml = 31; if (fl) *fl = 3;
    if (fs && fsn) wl_strncpy0(fs, "PICOFS", fsn);
    return 1;
}

/* FindFirstFile: the handle carries the pattern and the scan position */
typedef struct { wl_dirent_t *e; int n, pos; char dir[WL_PATH]; } find_t;
static void fill_find(u32 *d, const wl_dirent_t *x, int wide, const char *dir)
{
    memset(d, 0, wide ? 592 : 320);
    char full[WL_PATH]; wl_snprintf(full, sizeof full, "%s%s", dir ? dir : "", x->name);
    d[0] = x->dir ? 0x10 : 0x20; stamp_get(full, x->dir ? 0 : x->size, d + 1); d[3] = d[5] = d[1]; d[4] = d[6] = d[2];
    d[8] = x->dir ? 0 : x->size;
    if (wide) put_w(x->name, (WCHAR *)(d + 11), 260); else wl_strncpy0((char *)(d + 11), x->name, 260);
}
static u32 find_first(const char *pat, u32 *d, int wide)
{
    if (!pat || !d) { wl_set_error(87); return 0xFFFFFFFF; }
    find_t *f = wl_alloc(sizeof *f);
    memset(f, 0, sizeof *f);
    f->n = wl_dir_list(pat, &f->e);
    if (!f->n) { if (f->e) wl_free(f->e); wl_free(f); wl_set_error(ERR_FILE_NOT_FOUND); return 0xFFFFFFFF; }
    if (wl_map_path(pat, f->dir)) { char *sl = wl_strrchr(f->dir, '/'); if (sl) sl[1] = 0; else f->dir[0] = 0; }
    fill_find(d, &f->e[f->pos++], wide, f->dir);
    return wl_handle_new(HT_FIND, f);
}
static u32 find_next(u32 h, u32 *d, int wide)
{
    find_t *f = wl_handle_get(h, HT_FIND);
    if (!f || f->pos >= f->n) { wl_set_error(ERR_NO_MORE_FILES); return 0; }
    fill_find(d, &f->e[f->pos++], wide, f->dir);
    return 1;
}
A(k_FindFirstFileA)(const char *p, u32 *d) { return find_first(p, d, 0); }
A(k_FindFirstFileW)(const WCHAR *p, u32 *d) { char *a = W2A(p); u32 r = find_first(a, d, 1); wl_free(a); return r; }
A(k_FindFirstFileExA)(const char *p, u32 l, u32 *d, u32 s, void *f, u32 fl) { (void)l; (void)s; (void)f; (void)fl; return find_first(p, d, 0); }
A(k_FindFirstFileExW)(const WCHAR *p, u32 l, u32 *d, u32 s, void *f, u32 fl) { (void)l; (void)s; (void)f; (void)fl; return k_FindFirstFileW(p, d); }
A(k_FindNextFileA)(u32 h, u32 *d) { return find_next(h, d, 0); }
A(k_FindNextFileW)(u32 h, u32 *d) { return find_next(h, d, 1); }
A(k_FindClose)(u32 h) { find_t *f = wl_handle_get(h, HT_FIND); wl_handle_close(h); if (f) { if (f->e) wl_free(f->e); wl_free(f); } return 1; }

/* ---------------------------------------------------------- console -- */
A(k_WriteConsoleA)(u32 h, const char *b, u32 n, u32 *w, void *r) { (void)h; (void)r; wl_con_write(b, n); if (w) *w = n; return 1; }
A(k_WriteConsoleW)(u32 h, const WCHAR *b, u32 n, u32 *w, void *r)
{
    (void)h; (void)r;
    char t[256];
    for (u32 i = 0; i < n; ) { u32 k = 0; while (k < sizeof t && i < n) t[k++] = b[i] < 256 ? (char)b[i++] : (i++, '?'); wl_con_write(t, k); }
    if (w) *w = n;
    return 1;
}
A(k_ReadConsoleA)(u32 h, char *b, u32 n, u32 *got, void *c) { (void)h; (void)c; int r = wl_con_read(b, (int)n, 1); if (got) *got = (u32)(r < 0 ? 0 : r); return 1; }
A(k_ReadConsoleW)(u32 h, WCHAR *b, u32 n, u32 *got, void *c)
{
    (void)h; (void)c;
    char t[512]; int r = wl_con_read(t, (int)(n < 512 ? n : 512), 1);
    if (r < 0) r = 0;
    wl_a2w(t, r, b, (int)n);
    if (got) *got = (u32)r;
    return 1;
}
extern int wl_con_peek_event(int remove, u32 *vk, u32 *ch, u32 *down);
static u32 console_events(u8 *rec, u32 n, u32 *got, int remove, int wide)
{
    u32 k = 0;
    while (k < n) {
        u32 vk, ch, down;
        if (!wl_con_peek_event(remove || k > 0 ? 1 : 0, &vk, &ch, &down)) break;
        u8 *r = rec + k * 20;
        memset(r, 0, 20);
        *(u16 *)r = 1;                   /* KEY_EVENT */
        *(u32 *)(r + 4) = down;
        *(u16 *)(r + 8) = 1;
        *(u16 *)(r + 10) = (u16)vk;
        *(u16 *)(r + 12) = 0;
        if (wide) *(u16 *)(r + 14) = (u16)ch; else r[14] = (u8)ch;
        k++;
        if (!remove) break;
    }
    if (got) *got = k;
    return 1;
}
A(k_ReadConsoleInputA)(u32 h, u8 *rec, u32 n, u32 *got)
{
    (void)h;
    while (!wl_con_kbhit()) wl_sleep(10);
    return console_events(rec, n, got, 1, 0);
}
A(k_ReadConsoleInputW)(u32 h, u8 *rec, u32 n, u32 *got) { (void)h; while (!wl_con_kbhit()) wl_sleep(10); return console_events(rec, n, got, 1, 1); }
A(k_PeekConsoleInputA)(u32 h, u8 *rec, u32 n, u32 *got) { (void)h; wl_yield(); return console_events(rec, n ? 1 : 0, got, 0, 0); }
A(k_PeekConsoleInputW)(u32 h, u8 *rec, u32 n, u32 *got) { (void)h; wl_yield(); return console_events(rec, n ? 1 : 0, got, 0, 1); }
A(k_GetNumberOfConsoleInputEvents)(u32 h, u32 *n) { (void)h; wl_yield(); *n = (u32)wl_con_kbhit(); return 1; }
A(k_FlushConsoleInputBuffer)(u32 h) { (void)h; while (wl_con_kbhit()) wl_con_getch(0); return 1; }
A(k_GetConsoleMode)(u32 h, u32 *m) { (void)h; *m = 7; return 1; }
A(k_SetConsoleMode)(u32 h, u32 m) { (void)h; (void)m; return 1; }
A(k_SetConsoleTitleA)(const char *t) { wl_con_title(t); return 1; }
A(k_SetConsoleTitleW)(const WCHAR *t) { char *a = W2A(t); wl_con_title(a); wl_free(a); return 1; }
A(k_GetConsoleTitleA)(char *b, u32 n) { return put_a("WinLite", b, n); }
A(k_GetConsoleTitleW)(WCHAR *b, u32 n) { return put_w("WinLite", b, n); }
A(k_SetConsoleTextAttribute)(u32 h, u32 a) { (void)h; wl_con_attr((int)a); return 1; }
A(k_GetConsoleScreenBufferInfo)(u32 h, u16 *b)
{
    (void)h;
    int x, y, w, hh; wl_con_info(&x, &y, &w, &hh);
    b[0] = (u16)w; b[1] = (u16)hh; b[2] = (u16)x; b[3] = (u16)y; b[4] = (u16)wl_con_get_attr();
    b[5] = 0; b[6] = 0; b[7] = (u16)(w - 1); b[8] = (u16)(hh - 1); b[9] = (u16)w; b[10] = (u16)hh;
    return 1;
}
A(k_GetConsoleScreenBufferInfoEx)(u32 h, u32 *b) { return k_GetConsoleScreenBufferInfo(h, (u16 *)(b + 1)); }
A(k_SetConsoleCursorPosition)(u32 h, u32 c) { (void)h; wl_con_goto((int)(c & 0xFFFF), (int)(c >> 16)); return 1; }
A(k_FillConsoleOutputCharacterA)(u32 h, u32 ch, u32 n, u32 c, u32 *w) { (void)h; wl_con_fill((int)(ch & 0xFF), 0, (int)(c & 0xFFFF), (int)(c >> 16), (int)n, 1); if (w) *w = n; return 1; }
A(k_FillConsoleOutputCharacterW)(u32 h, u32 ch, u32 n, u32 c, u32 *w) { return k_FillConsoleOutputCharacterA(h, ch & 0xFFFF, n, c, w); }
A(k_FillConsoleOutputAttribute)(u32 h, u32 a, u32 n, u32 c, u32 *w) { (void)h; wl_con_fill(0, (int)a, (int)(c & 0xFFFF), (int)(c >> 16), (int)n, 2); if (w) *w = n; return 1; }
A(k_WriteConsoleOutputCharacterA)(u32 h, const char *s, u32 n, u32 c, u32 *w)
{
    (void)h;
    int x = (int)(c & 0xFFFF), y = (int)(c >> 16), cw, ch, cx, cy, attr;
    wl_con_info(&cx, &cy, &cw, &ch);
    for (u32 i = 0; i < n; i++) { wl_con_get_cell(x, y, &attr); wl_con_put_cell(x, y, (u8)s[i], attr); if (++x >= cw) { x = 0; y++; } }
    if (w) *w = n;
    return 1;
}
A(k_WriteConsoleOutputAttribute)(u32 h, const u16 *a, u32 n, u32 c, u32 *w)
{
    (void)h;
    int x = (int)(c & 0xFFFF), y = (int)(c >> 16), cw, ch, cx, cy, attr;
    wl_con_info(&cx, &cy, &cw, &ch);
    for (u32 i = 0; i < n; i++) { int chr = wl_con_get_cell(x, y, &attr); wl_con_put_cell(x, y, chr, a[i]); if (++x >= cw) { x = 0; y++; } }
    if (w) *w = n;
    return 1;
}
static u32 write_output(const u16 *buf, u32 size, u32 coord, u16 *rect)
{
    int bw = (int)(size & 0xFFFF), bx = (int)(coord & 0xFFFF), by = (int)(coord >> 16);
    for (int y = (s16)rect[1]; y <= (s16)rect[3]; y++)
        for (int x = (s16)rect[0]; x <= (s16)rect[2]; x++) {
            const u16 *ci = buf + ((by + y - (s16)rect[1]) * bw + (bx + x - (s16)rect[0])) * 2;
            wl_con_put_cell(x, y, ci[0] & 0xFF, ci[1]);
        }
    return 1;
}
A(k_WriteConsoleOutputA)(u32 h, const u16 *b, u32 sz, u32 c, u16 *r) { (void)h; return write_output(b, sz, c, r); }
A(k_WriteConsoleOutputW)(u32 h, const u16 *b, u32 sz, u32 c, u16 *r) { (void)h; return write_output(b, sz, c, r); }
A(k_GetConsoleCursorInfo)(u32 h, u32 *c) { (void)h; c[0] = 25; c[1] = 1; return 1; }
A(k_SetConsoleCursorInfo)(u32 h, u32 *c) { (void)h; (void)c; return 1; }
A(k_AllocConsole)(void) { wl_con_show(1); return 1; }
A(k_FreeConsole)(void) { return 1; }
A(k_AttachConsole)(u32 p) { (void)p; wl_con_show(1); return 1; }
A(k_GetConsoleWindow)(void) { return 0; }
A(k_SetConsoleCtrlHandler)(u32 f, u32 a) { (void)f; (void)a; return 1; }
A(k_GetConsoleCP)(void) { return 437; }
A(k_SetConsoleCP)(u32 c) { (void)c; return 1; }
A(k_ScrollConsoleScreenBufferA)(u32 h, u16 *r, u16 *clip, u32 dest, u32 *fill)
{
    (void)h; (void)clip;
    int dx = (int)(dest & 0xFFFF), dy = (int)(dest >> 16), sx = (s16)r[0], sy = (s16)r[1], w = (s16)r[2] - sx + 1, hh = (s16)r[3] - sy + 1;
    if (w <= 0 || hh <= 0) return 1;
    static int ch[200 * 60], at[200 * 60];
    if (w > 200) w = 200;
    if (hh > 60) hh = 60;
    for (int y = 0; y < hh; y++) for (int x = 0; x < w; x++) { ch[y * w + x] = wl_con_get_cell(sx + x, sy + y, &at[y * w + x]); wl_con_put_cell(sx + x, sy + y, fill ? (u8)fill[0] : ' ', fill ? (int)(fill[0] >> 16) : 7); }
    for (int y = 0; y < hh; y++) for (int x = 0; x < w; x++) wl_con_put_cell(dx + x, dy + y, ch[y * w + x], at[y * w + x]);
    return 1;
}
A(k_SetConsoleScreenBufferSize)(u32 h, u32 c) { (void)h; (void)c; return 1; }
A(k_SetConsoleWindowInfo)(u32 h, u32 a, void *r) { (void)h; (void)a; (void)r; return 1; }
A(k_GetLargestConsoleWindowSize)(u32 h) { (void)h; return MKLONG(80, 25); }

/* ------------------------------------------------------------- time -- */
static const int mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
static int leap(int y) { return (y % 4 == 0 && y % 100) || y % 400 == 0; }
static u64 days_from_1601(int y, int m, int d)
{
    u64 days = 0;
    for (int yy = 1601; yy < y; yy++) days += leap(yy) ? 366 : 365;
    for (int mm = 1; mm < m; mm++) days += (u64)mdays[mm - 1] + (mm == 2 && leap(y));
    return days + (u64)(d - 1);
}
static void now_systime(u16 *st)
{
    int h, mi, s, y, mo, d;
    api->clock(&h, &mi, &s, &y, &mo, &d);
    if (y < 100) y += 2000;
    if (y < 1980 || mo < 1 || mo > 12) { y = 2026; mo = 1; d = 1; }
    u64 days = days_from_1601(y, mo, d);
    st[0] = (u16)y; st[1] = (u16)mo; st[2] = (u16)((days + 1) % 7); st[3] = (u16)d;
    st[4] = (u16)h; st[5] = (u16)mi; st[6] = (u16)s; st[7] = (u16)(api->ms() % 1000);
}
static u64 systime_to_ft(const u16 *st)
{
    u64 days = days_from_1601(st[0], st[1], st[3]);
    return ((((days * 24 + st[4]) * 60 + st[5]) * 60 + st[6]) * 1000 + st[7]) * 10000ull;
}
static void file_time_now(u32 *ft) { u16 st[8]; now_systime(st); u64 v = systime_to_ft(st); ft[0] = (u32)v; ft[1] = (u32)(v >> 32); }
/* File times.  PicoOS keeps no times, so a file gets a fixed time made from
 * its name and size, and "now" once WinLite writes it.  The time must stay
 * the same between calls: editors (Notepad++) compare it to notice files
 * changed by other programs. */
static struct { char name[WL_PATH]; u32 ft[2]; } stamps[128];
static int stamp_next;
static int stamp_find(const char *pico) { for (int i = 0; i < 128; i++) if (stamps[i].name[0] && !wl_stricmp(stamps[i].name, pico)) return i; return -1; }
static void stamp_set(const char *pico, const u32 *ft)
{
    int i = stamp_find(pico);
    if (i < 0) { i = stamp_next; stamp_next = (stamp_next + 1) & 127; wl_strncpy0(stamps[i].name, pico, WL_PATH); }
    stamps[i].ft[0] = ft[0]; stamps[i].ft[1] = ft[1];
}
void wl_stamp_touch(const char *pico) { u32 ft[2]; file_time_now(ft); stamp_set(pico, ft); }
static void stamp_get(const char *pico, u32 size, u32 *ft)
{
    int i = stamp_find(pico);
    if (i >= 0) { ft[0] = stamps[i].ft[0]; ft[1] = stamps[i].ft[1]; return; }
    u32 h = 2166136261u;
    for (const char *c = pico; *c; c++) { char ch = *c; if (ch >= 'A' && ch <= 'Z') ch += 32; h = (h ^ (u8)ch) * 16777619u; }
    u32 secs = (h & 0xFFFF) + (size & 0xFFFFF);              /* within ~13 days after the base */
    u64 v = 133485408000000000ull + (u64)secs * 10000000ull;  /* 2024-01-01 00:00 UTC */
    ft[0] = (u32)v; ft[1] = (u32)(v >> 32);
}
static void stamp_of_path(const char *winpath, u32 size, u32 *ft)
{
    char nm[WL_PATH];
    if (winpath && wl_map_path(winpath, nm)) stamp_get(nm, size, ft); else stamp_get(winpath ? winpath : "", size, ft);
}
A(k_GetTickCount)(void) { return api->ms(); }
A(k_GetTickCount64)(void) { return api->ms(); }
A(k_QueryPerformanceCounter)(u32 *c) { u64 v = (u64)api->ms() * 1000; c[0] = (u32)v; c[1] = (u32)(v >> 32); return 1; }
A(k_QueryPerformanceFrequency)(u32 *f) { f[0] = 1000000; f[1] = 0; return 1; }
A(k_GetSystemTime)(u16 *st) { now_systime(st); return 0; }
A(k_GetLocalTime)(u16 *st) { now_systime(st); return 0; }
A(k_SetLocalTime)(u16 *st) { (void)st; return 0; }
A(k_GetSystemTimeAsFileTime)(u32 *ft) { file_time_now(ft); return 0; }
A(k_FileTimeToSystemTime)(const u32 *ft, u16 *st)
{
    u64 v = ((u64)ft[1] << 32 | ft[0]) / 10000;
    st[7] = (u16)(v % 1000); v /= 1000;
    st[6] = (u16)(v % 60); v /= 60;
    st[5] = (u16)(v % 60); v /= 60;
    st[4] = (u16)(v % 24); v /= 24;
    st[2] = (u16)((v + 1) % 7);
    int y = 1601;
    while (v >= (u64)(leap(y) ? 366 : 365)) { v -= leap(y) ? 366 : 365; y++; }
    int m = 1;
    while (v >= (u64)(mdays[m - 1] + (m == 2 && leap(y)))) { v -= (u64)(mdays[m - 1] + (m == 2 && leap(y))); m++; }
    st[0] = (u16)y; st[1] = (u16)m; st[3] = (u16)(v + 1);
    return 1;
}
A(k_SystemTimeToFileTime)(const u16 *st, u32 *ft) { u64 v = systime_to_ft(st); ft[0] = (u32)v; ft[1] = (u32)(v >> 32); return 1; }
A(k_FileTimeCopy)(const u32 *a, u32 *b) { b[0] = a[0]; b[1] = a[1]; return 1; }
A(k_CompareFileTime)(const u32 *a, const u32 *b)
{
    u64 x = (u64)a[1] << 32 | a[0], y = (u64)b[1] << 32 | b[0];
    return x < y ? 0xFFFFFFFF : x > y;
}
A(k_GetTimeZoneInformation)(u8 *tz) { memset(tz, 0, 172); return 0; }
A(k_GetDynamicTimeZoneInformation)(u8 *tz) { memset(tz, 0, 432); return 0; }

/* ---------------------------------------------------------- strings -- */
A(k_MultiByteToWideChar)(u32 cp, u32 fl, const char *s, int n, WCHAR *d, int dn)
{
    (void)fl;
    if (n < 0) n = (int)wl_strlen(s) + 1;
    if (!dn) {
        if (cp != 65001) return (u32)n;
        int k = 0;
        for (int i = 0; i < n; i++) if (((u8)s[i] & 0xC0) != 0x80) k++;
        return (u32)k;
    }
    int k = 0;
    for (int i = 0; i < n && k < dn; ) {
        u32 c = (u8)s[i++];
        if (cp == 65001 && c >= 0xC0) {
            int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
            c &= 0x3F >> extra;
            while (extra-- && i < n) c = (c << 6) | ((u8)s[i++] & 0x3F);
            if (c > 0xFFFF) c = '?';
        }
        d[k++] = (WCHAR)c;
    }
    if (k >= dn && n > dn) { wl_set_error(ERR_INSUFFICIENT_BUFFER); return 0; }
    return (u32)k;
}
A(k_WideCharToMultiByte)(u32 cp, u32 fl, const WCHAR *s, int n, char *d, int dn, const char *def, u32 *used)
{
    (void)fl; (void)def;
    if (used) *used = 0;
    if (n < 0) n = (int)wl_wcslen(s) + 1;
    int k = 0;
    for (int i = 0; i < n; i++) {
        u32 c = s[i];
        char t[4]; int l = 1;
        if (cp == 65001 && c >= 0x80) {
            if (c < 0x800) { t[0] = (char)(0xC0 | c >> 6); t[1] = (char)(0x80 | (c & 0x3F)); l = 2; }
            else { t[0] = (char)(0xE0 | c >> 12); t[1] = (char)(0x80 | ((c >> 6) & 0x3F)); t[2] = (char)(0x80 | (c & 0x3F)); l = 3; }
        } else t[0] = c < 256 ? (char)c : '?';
        if (dn) {
            if (k + l > dn) { wl_set_error(ERR_INSUFFICIENT_BUFFER); return 0; }
            memcpy(d + k, t, (size_t)l);
        }
        k += l;
    }
    return (u32)k;
}
A(k_GetACP)(void) { return 1252; }
A(k_GetOEMCP)(void) { return 437; }
A(k_GetCPInfo)(u32 cp, u8 *i) { (void)cp; memset(i, 0, 20); *(u32 *)i = 1; i[4] = '?'; return 1; }
A(k_GetCPInfoExA)(u32 cp, u32 f, u8 *i) { (void)f; return k_GetCPInfo(cp, i); }
A(k_IsValidCodePage)(u32 cp) { (void)cp; return 1; }
A(k_IsDBCSLeadByte)(u32 c) { (void)c; return 0; }
A(k_IsDBCSLeadByteEx)(u32 cp, u32 c) { (void)cp; (void)c; return 0; }
A(k_lstrlenA)(const char *s) { return s ? (u32)wl_strlen(s) : 0; }
A(k_lstrlenW)(const WCHAR *s) { return s ? (u32)wl_wcslen(s) : 0; }
A(k_lstrcpyA)(char *d, const char *s) { return (u32)wl_strcpy(d, s); }
A(k_lstrcpyW)(WCHAR *d, const WCHAR *s) { WCHAR *r = d; while ((*d++ = *s++)) ; return (u32)r; }
A(k_lstrcpynA)(char *d, const char *s, int n) { return (u32)wl_strncpy0(d, s, (size_t)n); }
A(k_lstrcpynW)(WCHAR *d, const WCHAR *s, int n) { int i = 0; for (; i + 1 < n && s[i]; i++) d[i] = s[i]; if (n > 0) d[i] = 0; return (u32)d; }
A(k_lstrcatA)(char *d, const char *s) { return (u32)wl_strcat(d, s); }
A(k_lstrcatW)(WCHAR *d, const WCHAR *s) { k_lstrcpyW(d + wl_wcslen(d), s); return (u32)d; }
A(k_lstrcmpA)(const char *a, const char *b) { return (u32)wl_strcmp(a, b); }
A(k_lstrcmpiA)(const char *a, const char *b) { return (u32)wl_stricmp(a, b); }
static int wcmp(const WCHAR *a, const WCHAR *b, int icase, int n)
{
    for (int i = 0; n < 0 || i < n; i++) {
        int x = a[i], y = b[i];
        if (icase) { x = wl_tolower(x); y = wl_tolower(y); }
        if (x != y) return x - y;
        if (!x) break;
    }
    return 0;
}
A(k_lstrcmpW)(const WCHAR *a, const WCHAR *b) { return (u32)wcmp(a, b, 0, -1); }
A(k_lstrcmpiW)(const WCHAR *a, const WCHAR *b) { return (u32)wcmp(a, b, 1, -1); }
A(k_CompareStringA)(u32 lc, u32 fl, const char *a, int na, const char *b, int nb)
{
    (void)lc;
    if (na < 0) na = (int)wl_strlen(a);
    if (nb < 0) nb = (int)wl_strlen(b);
    int n = na < nb ? na : nb, r = (fl & 1) ? wl_strnicmp(a, b, (size_t)n) : wl_strncmp(a, b, (size_t)n);
    if (!r) r = na - nb;
    return r < 0 ? 1 : r > 0 ? 3 : 2;
}
A(k_CompareStringW)(u32 lc, u32 fl, const WCHAR *a, int na, const WCHAR *b, int nb)
{
    (void)lc;
    if (na < 0) na = (int)wl_wcslen(a);
    if (nb < 0) nb = (int)wl_wcslen(b);
    int n = na < nb ? na : nb, r = wcmp(a, b, fl & 1, n);
    if (!r) r = na - nb;
    return r < 0 ? 1 : r > 0 ? 3 : 2;
}
A(k_CompareStringEx)(const WCHAR *ln, u32 fl, const WCHAR *a, int na, const WCHAR *b, int nb, void *v, void *r, u32 h) { (void)ln; (void)v; (void)r; (void)h; return k_CompareStringW(0, fl, a, na, b, nb); }
A(k_CompareStringOrdinal)(const WCHAR *a, int na, const WCHAR *b, int nb, u32 ic) { return k_CompareStringW(0, ic, a, na, b, nb); }
A(k_GetStringTypeW)(u32 t, const WCHAR *s, int n, u16 *o)
{
    if (n < 0) n = (int)wl_wcslen(s) + 1;
    for (int i = 0; i < n; i++) {
        int c = s[i]; u16 v = 0;
        if (t == 1) {
            if (c >= 'A' && c <= 'Z') v |= 1 | 0x100; if (c >= 'a' && c <= 'z') v |= 2 | 0x100;
            if (c >= '0' && c <= '9') v |= 4; if (wl_isspace(c)) v |= 8;
            if (c > 32 && c < 127 && !wl_isalnum(c)) v |= 0x10; if (c < 32 || c == 127) v |= 0x20;
            if (c == ' ') v |= 0x40; if (digval_hex(c)) v |= 0x80;
        }
        o[i] = v;
    }
    return 1;
}
A(k_GetStringTypeA)(u32 lc, u32 t, const char *s, int n, u16 *o)
{
    (void)lc;
    if (n < 0) n = (int)wl_strlen(s) + 1;
    WCHAR *w = wl_alloc((u32)n * 2 + 2); wl_a2w(s, n, w, n);
    k_GetStringTypeW(t, w, n, o);
    wl_free(w);
    return 1;
}
A(k_GetStringTypeExW)(u32 lc, u32 t, const WCHAR *s, int n, u16 *o) { (void)lc; return k_GetStringTypeW(t, s, n, o); }
A(k_LCMapStringW)(u32 lc, u32 fl, const WCHAR *s, int n, WCHAR *d, int dn)
{
    (void)lc;
    if (n < 0) n = (int)wl_wcslen(s) + 1;
    if (!dn) return (u32)n;
    for (int i = 0; i < n && i < dn; i++) d[i] = (WCHAR)((fl & 0x200) ? wl_toupper(s[i]) : (fl & 0x100) ? wl_tolower(s[i]) : s[i]);
    return (u32)(n < dn ? n : dn);
}
A(k_LCMapStringA)(u32 lc, u32 fl, const char *s, int n, char *d, int dn)
{
    (void)lc;
    if (n < 0) n = (int)wl_strlen(s) + 1;
    if (!dn) return (u32)n;
    for (int i = 0; i < n && i < dn; i++) d[i] = (char)((fl & 0x200) ? wl_toupper((u8)s[i]) : (fl & 0x100) ? wl_tolower((u8)s[i]) : s[i]);
    return (u32)(n < dn ? n : dn);
}
A(k_LCMapStringEx)(const WCHAR *ln, u32 fl, const WCHAR *s, int n, WCHAR *d, int dn, void *a, void *b, u32 c) { (void)ln; (void)a; (void)b; (void)c; return k_LCMapStringW(0, fl, s, n, d, dn); }
static const char *locale_info(u32 t)
{
    switch (t & 0xFFFF) {
    case 0x0E: return "."; case 0x0F: return ","; case 0x10: return "3;0"; case 0x14: return "$";
    case 0x1D: return "/"; case 0x1E: return ":"; case 0x1F: return "M/d/yyyy"; case 0x20: return "dddd, MMMM d, yyyy";
    case 0x1003: return "h:mm:ss tt"; case 0x0B: return "1252"; case 0x0C: return "1"; case 0x1004: return "1252";
    case 0x59: return "en"; case 0x5A: return "US"; case 0x02: return "English (United States)"; case 0x01: return "0409";
    case 0x07: return "United States"; case 0x03: return "ENU"; case 0x5C: return "en-US";
    default: return "";
    }
}
A(k_GetLocaleInfoA)(u32 lc, u32 t, char *b, int n) { (void)lc; return put_a(locale_info(t), b, (u32)n) + (b && n ? 1 : 0); }
A(k_GetLocaleInfoW)(u32 lc, u32 t, WCHAR *b, int n) { (void)lc; u32 r = put_w(locale_info(t), b, (u32)n); return b && n && r < (u32)n ? r + 1 : r; }
A(k_GetLocaleInfoEx)(const WCHAR *ln, u32 t, WCHAR *b, int n) { (void)ln; return k_GetLocaleInfoW(0, t, b, n); }
A(k_GetUserDefaultLCID)(void) { return 0x409; }
A(k_GetUserDefaultLocaleName)(WCHAR *b, int n) { return put_w("en-US", b, (u32)n) + 1; }
A(k_IsValidLocale)(u32 l, u32 f) { (void)l; (void)f; return 1; }
A(k_IsValidLocaleName)(const WCHAR *n) { (void)n; return 1; }
A(k_LocaleNameToLCID)(const WCHAR *n, u32 f) { (void)n; (void)f; return 0x409; }
A(k_EnumSystemLocalesA)(u32 fn, u32 f) { (void)f; ((u32 (WINAPI *)(const char *))fn)("00000409"); return 1; }
A(k_FormatMessageA)(u32 fl, const void *src, u32 id, u32 lang, char *buf, u32 n, void *args)
{
    (void)lang; (void)args;
    char t[512];
    if (fl & 0x400) wl_strncpy0(t, src, sizeof t);
    else wl_snprintf(t, sizeof t, "Error %u.\r\n", id);
    u32 l = (u32)wl_strlen(t);
    if (fl & 0x100) { char *p = wl_alloc(l + 1); wl_strcpy(p, t); *(char **)buf = p; return l; }
    if (!n) return 0;
    wl_strncpy0(buf, t, n);
    return (u32)wl_strlen(buf);
}
A(k_FormatMessageW)(u32 fl, const void *src, u32 id, u32 lang, WCHAR *buf, u32 n, void *args)
{
    (void)lang; (void)args;
    char t[512];
    if (fl & 0x400) wl_w2a(src, -1, t, sizeof t); else wl_snprintf(t, sizeof t, "Error %u.\r\n", id);
    t[511] = 0;
    u32 l = (u32)wl_strlen(t);
    if (fl & 0x100) { WCHAR *p = wl_a2w_dup(t); *(WCHAR **)buf = p; return l; }
    if (!n) return 0;
    put_w(t, buf, n);
    return (u32)wl_wcslen(buf);
}
A(k_MulDiv)(s32 a, s32 b, s32 c) { if (!c) return 0xFFFFFFFF; s64 r = (s64)a * b; r += (r >= 0) == (c >= 0) ? c / 2 : -c / 2; return (u32)(s32)(r / c); }
A(k_Beep)(u32 hz, u32 ms) { api->beep(hz, ms); return 1; }

/* resources */
A(k_FindResourceA)(u32 h, const char *n, const char *t) { u32 sz; void *p = wl_find_resource(h, (u32)t, (u32)n, &sz); if (!p) { wl_set_error(1813); return 0; } u32 *r = wl_alloc(8); r[0] = (u32)p; r[1] = sz; return (u32)r; }
A(k_FindResourceW)(u32 h, const WCHAR *n, const WCHAR *t)
{
    char *a = (u32)n < 0x10000 ? (char *)n : W2A(n), *b = (u32)t < 0x10000 ? (char *)t : W2A(t);
    u32 r = k_FindResourceA(h, a, b);
    if ((u32)n >= 0x10000) wl_free(a);
    if ((u32)t >= 0x10000) wl_free(b);
    return r;
}
A(k_FindResourceExA)(u32 h, const char *t, const char *n, u32 l) { (void)l; return k_FindResourceA(h, n, t); }
A(k_FindResourceExW)(u32 h, const WCHAR *t, const WCHAR *n, u32 l) { (void)l; return k_FindResourceW(h, n, t); }
A(k_LoadResource)(u32 h, u32 *r) { (void)h; return r ? r[0] : 0; }
A(k_LockResource)(u32 p) { return p; }
A(k_SizeofResource)(u32 h, u32 *r) { (void)h; return r ? r[1] : 0; }
A(k_FreeResource)(u32 p) { (void)p; return 0; }

/* ini files (ANSI or UTF-16LE with BOM, as written by Unicode NSIS) */
static char *ini_load(const char *file, u32 *sz, int *utf16)
{
    char *d = (char *)wl_load_whole(file, sz);
    *utf16 = 0;
    if (d && *sz >= 2 && (u8)d[0] == 0xFF && (u8)d[1] == 0xFE) {
        u32 n = (*sz - 2) / 2;
        char *a = wl_alloc(n + 1);
        if (!a) { wl_free(d); return 0; }
        const u8 *w = (const u8 *)d + 2;
        u32 j = 0;
        for (u32 i = 0; i < n; i++) { u32 c = w[2 * i] | (w[2 * i + 1] << 8); if (!c) break; a[j++] = c < 256 ? (char)c : '?'; }
        a[j] = 0;
        wl_free(d); *sz = j; *utf16 = 1;
        return a;
    }
    if (d && *sz >= 3 && (u8)d[0] == 0xEF && (u8)d[1] == 0xBB && (u8)d[2] == 0xBF) { for (u32 i = 0; i + 3 < *sz; i++) d[i] = d[i + 3]; *sz -= 3; d[*sz] = 0; }
    return d;
}
static int ini_get(const char *file, const char *sec, const char *key, char *out, int max)
{
    u32 sz; int u16; char *d = ini_load(file, &sz, &u16);
    int found = 0, insec = 0, n = 0;
    if (!d) return 0;
    char *p = d;
    while (*p) {
        char *e = p; while (*e && *e != '\n') e++;
        char save = *e; *e = 0;
        char *l = p; while (wl_isspace((u8)*l)) l++;
        int ll = (int)wl_strlen(l); while (ll && wl_isspace((u8)l[ll - 1])) l[--ll] = 0;
        if (*l == '[') {
            char *r = wl_strchr(l, ']'); if (r) *r = 0;
            insec = sec ? !wl_stricmp(l + 1, sec) : 0;
            if (!sec && n + ll < max) { wl_strcpy(out + n, l + 1); n += (int)wl_strlen(l + 1) + 1; found = 1; }
        } else if (insec && *l && *l != ';') {
            char *eq = wl_strchr(l, '=');
            if (eq) {
                char *k = l, *ke = eq; while (ke > k && wl_isspace((u8)ke[-1])) ke--;
                char c = *ke; *ke = 0;
                if (!key) { if (n + (int)wl_strlen(k) + 2 < max) { wl_strcpy(out + n, k); n += (int)wl_strlen(k) + 1; found = 1; } }
                else if (!wl_stricmp(k, key)) { char *v = eq + 1; while (wl_isspace((u8)*v)) v++; wl_strncpy0(out, v, (size_t)max); found = 1; *ke = c; *e = save; break; }
                *ke = c;
            }
        }
        *e = save;
        p = *e ? e + 1 : e;
    }
    if (!key || !sec) { if (n < max) out[n] = 0; found = n ? n : -1; }
    wl_free(d);
    return found;
}
A(k_GetPrivateProfileStringA)(const char *sec, const char *key, const char *def, char *out, u32 n, const char *file)
{
    if (!n) return 0;
    int r = ini_get(file ? file : "win.ini", sec, key, out, (int)n);
    if (!key || !sec) { if (r > 0) return (u32)r - 1; out[0] = out[1] = 0; return 0; }
    if (!r) wl_strncpy0(out, def ? def : "", n);
    return (u32)wl_strlen(out);
}
A(k_GetPrivateProfileStringW)(const WCHAR *sec, const WCHAR *key, const WCHAR *def, WCHAR *out, u32 n, const WCHAR *file)
{
    char *s = W2A(sec), *k = W2A(key), *d = W2A(def), *f = W2A(file), t[1024];
    u32 r = k_GetPrivateProfileStringA(s, k, d, t, sizeof t, f);
    wl_free(s); wl_free(k); wl_free(d); wl_free(f);
    if (n) { u32 c = r + 1 < n ? r + 1 : n; wl_a2w(t, (int)c, out, (int)n); out[c - 1] = 0; }
    return r;
}
A(k_GetPrivateProfileIntA)(const char *sec, const char *key, int def, const char *file)
{
    char t[64];
    if (ini_get(file ? file : "win.ini", sec, key, t, 64) <= 0 || !t[0]) return (u32)def;
    return (u32)wl_strtol(t, 0, 10);
}
A(k_GetPrivateProfileIntW)(const WCHAR *sec, const WCHAR *key, int def, const WCHAR *file)
{
    char *s = W2A(sec), *k = W2A(key), *f = W2A(file);
    u32 r = k_GetPrivateProfileIntA(s, k, def, f);
    wl_free(s); wl_free(k); wl_free(f);
    return r;
}
A(k_WritePrivateProfileStringA)(const char *sec, const char *key, const char *val, const char *file)
{
    u32 sz = 0; int u16 = 0; char *d = ini_load(file ? file : "win.ini", &sz, &u16);
    if (!sec) { if (d) wl_free(d); return 1; }
    u32 cap = sz + wl_strlen(sec) + wl_strlen(key ? key : "") + wl_strlen(val ? val : "") + 16;
    char *o = wl_alloc(cap); u32 n = 0;
    int insec = 0, done = !key, sec_seen = 0;
    char *p = d ? d : "";
    #define EMIT(s) do { const char *_s = (s); while (*_s && n + 1 < cap) o[n++] = *_s++; } while (0)
    while (*p) {
        char *e = p; while (*e && *e != '\n') e++;
        char line[512]; u32 ll = (u32)(e - p); if (ll > 511) ll = 511; memcpy(line, p, ll); line[ll] = 0;
        if (ll && line[ll - 1] == '\r') line[--ll] = 0;
        char *l = line; while (wl_isspace((u8)*l)) l++;
        if (*l == '[') {
            if (insec && !done && val) { EMIT(key); EMIT("="); EMIT(val); EMIT("\r\n"); done = 1; }
            char nm[128]; wl_strncpy0(nm, l + 1, 128); char *r = wl_strchr(nm, ']'); if (r) *r = 0;
            insec = !wl_stricmp(nm, sec);
            if (insec) sec_seen = 1;
            if (!(insec && !key)) { EMIT(line); EMIT("\r\n"); }
        } else {
            char *eq = wl_strchr(l, '=');
            int match = 0;
            if (insec && eq && key) { char k[128]; u32 kl = (u32)(eq - l); if (kl > 127) kl = 127; memcpy(k, l, kl); k[kl] = 0; while (kl && wl_isspace((u8)k[kl - 1])) k[--kl] = 0; match = !wl_stricmp(k, key); }
            if (insec && !key) { }
            else if (match) { if (val) { EMIT(key); EMIT("="); EMIT(val); EMIT("\r\n"); } done = 1; }
            else if (*l) { EMIT(line); EMIT("\r\n"); }
        }
        p = *e ? e + 1 : e;
    }
    if (!done && val) {
        if (!sec_seen) { EMIT("["); EMIT(sec); EMIT("]\r\n"); }
        EMIT(key); EMIT("="); EMIT(val); EMIT("\r\n");
    }
    char nm[WL_PATH];
    if (wl_map_path(file ? file : "win.ini", nm)) {
        if (u16) {
            u8 *w = wl_alloc(2 * n + 2);
            if (w) { w[0] = 0xFF; w[1] = 0xFE; for (u32 i = 0; i < n; i++) { w[2 + 2 * i] = (u8)o[i]; w[3 + 2 * i] = 0; } wl_fs_write(nm, (const char *)w, 2 * n + 2); wl_free(w); }
        } else wl_fs_write(nm, o, n);
    }
    wl_free(o); if (d) wl_free(d);
    return 1;
}
A(k_WritePrivateProfileStringW)(const WCHAR *sec, const WCHAR *key, const WCHAR *val, const WCHAR *file)
{
    char *s = W2A(sec), *k = W2A(key), *v = W2A(val), *f = W2A(file);
    u32 r = k_WritePrivateProfileStringA(s, k, v, f);
    wl_free(s); wl_free(k); wl_free(v); wl_free(f);
    return r;
}
A(k_GetProfileIntA)(const char *s, const char *k, int d) { return k_GetPrivateProfileIntA(s, k, d, "win.ini"); }
A(k_GetProfileStringA)(const char *s, const char *k, const char *d, char *o, u32 n) { return k_GetPrivateProfileStringA(s, k, d, o, n, "win.ini"); }

/* ------------------------------------------------------ exceptions -- */
/* A software exception is dispatched along the SEH chain at fs:[0], the
 * way MSVC-built programs (and C++ throw) expect.  The handlers decide;
 * RtlUnwind calls the frames being left with the unwinding flag. */
typedef u32 (*seh_handler)(u32 *rec, u32 *frame, u8 *ctx, void *disp);
void wl_raise(u32 code, u32 flags, u32 nargs, const u32 *args)
{
    u32 rec[20]; static u8 ctx[720];
    memset(rec, 0, sizeof rec);
    rec[0] = code; rec[1] = flags; rec[3] = (u32)__builtin_return_address(0);
    if (nargs > 15) nargs = 15;
    rec[4] = nargs;
    for (u32 i = 0; i < nargs; i++) rec[5 + i] = args[i];
    memset(ctx, 0, sizeof ctx);
    *(u32 *)ctx = 0x10007;
    u32 *frame = *(u32 **)wl_teb();
    if (code == 0xE06D7363 && nargs >= 3 && args[2]) {     /* trace the C++ type being thrown */
        const char *tn = "?";
        u32 *ti = (u32 *)args[2];
        u32 *cta = (u32 *)ti[3];
        if (cta && cta[0] && cta[1] && ((u32 *)cta[1])[1]) tn = (const char *)(((u32 *)cta[1])[1] + 8);
        char tb[200];
        wl_snprintf(tb, sizeof tb, "WL throw %.80s obj=%x from %x esp=%x frame=%x\r\n", tn, args[1], (u32)__builtin_return_address(0), (u32)__builtin_frame_address(0), (u32)frame);
        wl_trace_text(tb);
        u32 *bp = (u32 *)__builtin_frame_address(0);
        for (int d = 0; d < 8 && bp && (u32)bp > 0x10000 && !((u32)bp & 3); d++) {
            wl_snprintf(tb, sizeof tb, "WL   bt %x\r\n", bp[1]); wl_trace_text(tb);
            u32 *nb = (u32 *)bp[0]; if (nb <= bp) break; bp = nb;
        }
    }
    while ((u32)frame != 0xFFFFFFFF && frame) {
        u32 r = ((seh_handler)frame[1])(rec, frame, ctx, 0);
        if (r == 0) return;                      /* ExceptionContinueExecution */
        frame = (u32 *)frame[0];
    }
    if (wl_proc.filter) {
        u32 ptrs[2] = { (u32)rec, (u32)ctx };
        u32 r = ((u32 (WINAPI *)(u32 *))wl_proc.filter)(ptrs);
        if (r == 0xFFFFFFFF) return;
    }
    char m[120];
    if (code == 0xE06D7363) wl_snprintf(m, sizeof m, "The program threw a C++ exception that nothing caught.");
    else wl_snprintf(m, sizeof m, "The program stopped with an unhandled exception (code %08X).", code);
    wl_fatal(m);
}
A(k_RaiseException)(u32 code, u32 fl, u32 n, const u32 *args) { wl_raise(code, fl, n, args); return 0; }
A(k_RtlUnwind)(u32 *target, u32 ip, u32 *rec, u32 rv)
{
    (void)ip; (void)rv;
    u32 local[20];
    if (!rec) { memset(local, 0, sizeof local); local[0] = 0xC0000027; rec = local; }
    rec[1] |= 2;                                     /* EXCEPTION_UNWINDING */
    if (!target) rec[1] |= 4;
    u32 **head = (u32 **)wl_teb();
    u32 *frame = *head;
    static u8 ctx[720];
    while ((u32)frame != 0xFFFFFFFF && frame && frame != target) {
        ((seh_handler)frame[1])(rec, frame, ctx, 0);
        frame = (u32 *)frame[0];
        *head = frame;
    }
    return 0;
}
A(k_RtlCaptureContext)(u8 *c) { memset(c, 0, 716); return 0; }
A(k_RtlCaptureStackBackTrace)(u32 a, u32 b, void *c, u32 *d) { (void)a; (void)b; (void)c; if (d) *d = 0; return 0; }
A(k_RtlGetVersion)(u32 *v) { ver_fill(v, 1); if (v[0] >= 284) { WCHAR *c = (WCHAR *)(v + 5); c[0] = 0; u16 *x = (u16 *)((u8 *)v + 276); x[0] = 0; x[1] = 0; x[2] = 0x100; ((u8 *)v)[282] = 1; } return 0; }   /* the true version, like Windows */
A(k_NtQuerySystemInformation)(u32 c, void *b, u32 l, u32 *r) { (void)c; (void)b; (void)l; if (r) *r = 0; return 0xC0000002; }
A(k_GetSystemTimes)(u32 *a, u32 *b, u32 *c) { if (a) a[0] = a[1] = 0; if (b) b[0] = b[1] = 0; if (c) c[0] = c[1] = 0; return 1; }
A(k_GetProcessTimes)(u32 h, u32 *a, u32 *b, u32 *c, u32 *d) { (void)h; file_time_now(a); b[0] = b[1] = 0; c[0] = c[1] = 0; u64 v = (u64)api->ms() * 10000; d[0] = (u32)v; d[1] = (u32)(v >> 32); return 1; }
A(k_CreateProcessA)(const char *app, char *cmd, void *a, void *b, u32 inh, u32 fl, void *env, const char *dir, void *si, u32 *pi)
{
    (void)a; (void)b; (void)inh; (void)fl; (void)env; (void)dir; (void)si;
    const char *c = cmd ? cmd : app;
    if (!c) return 0;
    wl_trace_text("WL CreateProcess "); wl_trace_text(c); wl_trace_text("\r\n");
    extern int wl_create_process(const char *app, const char *cmd, wl_child_t *child);
    wl_child_t *ch = wl_alloc(sizeof *ch);
    if (ch) memset(ch, 0, sizeof *ch);
    /* Chromium/crashpad crash reporters only watch the program for crashes
     * and talk to it through inherited handles, which a separate WinLite
     * window can't share: they are not started, and look like a reporter
     * that keeps running (WinLite reports crashes itself) */
    if (ch && (wl_strstr(c, "--crash-handler") || wl_strstr(c, "crashpad_handler") || wl_strstr(c, "--type=crashpad-handler"))) {
        wl_trace_text("WL (crash reporter not started)\r\n");
        wl_strcpy(ch->exitfile, "WinLite/never.exit");
        ch->pid = wl_new_pid();
        if (pi) { pi[0] = wl_handle_new(HT_PROCESS, ch); pi[1] = wl_handle_new(HT_PROCESS, ch); pi[2] = ch->pid; pi[3] = ch->pid + 4; }
        wl_set_error(0);
        return 1;
    }
    int e = wl_create_process(app, cmd, ch);
    if (e == -2) { wl_free(ch); wl_set_error(2); return 0; }          /* program not found */
    if (e > 0) { wl_free(ch); wl_set_error(e == 2 ? 2 : 8); return 0; }
    if (e == -1) {
        if (ch) { ch->done = 1; ch->code = 0; }
        int r = wl_shell(c);  /* batch files: the command interpreter */
        if (r == 9009) { wl_free(ch); wl_set_error(2); return 0; }
        if (ch) ch->code = (u32)r;
    }
    if (ch && !ch->pid) ch->pid = wl_new_pid();
    /* both handles wait for the child's end (its main thread ends with it) */
    if (pi) { pi[0] = wl_handle_new(HT_PROCESS, ch); pi[1] = wl_handle_new(HT_PROCESS, ch); pi[2] = ch ? ch->pid : wl_new_pid(); pi[3] = pi[2] + 4; }
    return 1;
}
A(k_CreateProcessW)(const WCHAR *app, WCHAR *cmd, void *a, void *b, u32 inh, u32 fl, void *env, const WCHAR *dir, void *si, u32 *pi)
{
    char *x = W2A(app), *y = W2A(cmd);
    u32 r = k_CreateProcessA(x, y, a, b, inh, fl, env, 0, si, pi);
    wl_free(x); wl_free(y); (void)dir;
    return r;
}
A(k_WinExec)(const char *c, u32 show) { (void)show; wl_shell(c); return 33; }
A(k_GetCurrentProcessorNumber)(void) { return 0; }
A(k_SetThreadStackGuarantee)(u32 *s) { (void)s; return 1; }
A(k_GetNumaHighestNodeNumber)(u32 *n) { *n = 0; return 1; }
A(k_QueryDepthSList)(void *h) { (void)h; return 0; }

/* File mappings: a copy of the file in memory (PicoOS has no paging).
 * A writable view of a real file is written back when it is unmapped. */
typedef struct { u8 *mem; u32 size; int writable; char file[WL_PATH]; } fmap_t;
#define NVIEWS 32
static struct { u8 *base; fmap_t *m; } views[NVIEWS];
void wl_views_reset(void) { memset(views, 0, sizeof views); }   /* a new program: the old views were freed with it */
extern u32 wl_file_size(wl_file_t *g);
A(k_CreateFileMappingA)(u32 f, void *sa, u32 p, u32 hi, u32 lo, const char *n)
{
    (void)sa; (void)hi; (void)n;
    fmap_t *m = wl_alloc(sizeof *m);
    if (!m) { wl_set_error(8); return 0; }
    wl_file_t *g = (f && f != 0xFFFFFFFF) ? wl_handle_get(f, HT_FILE) : 0;
    u32 prot = p & 0xFF;
    m->writable = prot == 0x04 || prot == 0x40;       /* PAGE_READWRITE, PAGE_EXECUTE_READWRITE */
    if (g) {
        u32 fsz = wl_file_size(g);
        m->size = lo ? lo : fsz;
        if (!m->size) { wl_free(m); wl_set_error(1006); return 0; }   /* ERROR_FILE_INVALID: empty file */
        m->mem = wl_alloc(m->size);
        if (!m->mem) { wl_free(m); wl_set_error(8); return 0; }
        u32 pos = g->pos; g->pos = 0;
        wl_file_read(g, m->mem, fsz < m->size ? fsz : m->size);
        g->pos = pos;
        wl_strncpy0(m->file, g->name, WL_PATH);
    } else {
        m->size = lo ? lo : 4096;
        m->mem = wl_alloc(m->size);
        if (!m->mem) { wl_free(m); wl_set_error(8); return 0; }
    }
    wl_set_error(0);
    return wl_handle_new(HT_MAP, m);
}
A(k_CreateFileMappingW)(u32 f, void *sa, u32 p, u32 hi, u32 lo, const WCHAR *n) { (void)n; return k_CreateFileMappingA(f, sa, p, hi, lo, 0); }
A(k_MapViewOfFile)(u32 h, u32 a, u32 hi, u32 lo, u32 n)
{
    (void)a; (void)hi; (void)n;
    fmap_t *m = wl_handle_get(h, HT_MAP);
    if (!m || lo >= m->size) { wl_set_error(m ? 8 : 6); return 0; }
    u8 *v = m->mem + lo;
    for (int i = 0; i < NVIEWS; i++) if (!views[i].base) { views[i].base = v; views[i].m = m; break; }
    return (u32)v;
}
A(k_MapViewOfFileEx)(u32 h, u32 a, u32 hi, u32 lo, u32 n, void *at) { (void)at; return k_MapViewOfFile(h, a, hi, lo, n); }
A(k_UnmapViewOfFile)(void *p)
{
    for (int i = 0; i < NVIEWS; i++) {
        if (views[i].base != p) continue;
        fmap_t *m = views[i].m;
        views[i].base = 0;
        if (m->writable && m->file[0]) {
            wl_file_t *g = wl_file_open(m->file, 1, 0, 0);
            if (g) { wl_file_write(g, m->mem, m->size); wl_file_release(g); }   /* a larger mapping grows the file */
        }
        return 1;
    }
    return 1;
}
A(k_FlushViewOfFile)(void *p, u32 n) { (void)p; (void)n; return 1; }
A(k_GetHandleInformation)(u32 h, u32 *f) { (void)h; *f = 0; return 1; }
A(k_SetHandleInformation)(u32 h, u32 m, u32 f) { (void)h; (void)m; (void)f; return 1; }
A(k_SetFileApisToOEM)(void) { return 0; }
A(k_AreFileApisANSI)(void) { return 1; }
A(k_GetSystemDefaultLangID)(void) { return 0x409; }
A(k_GetConsoleProcessList)(u32 *l, u32 n) { if (n) l[0] = 0x42; return 1; }
A(k_GetPhysicallyInstalledSystemMemory)(u32 *k) { pico_mem_t m; api->meminfo(&m); k[0] = m.total / 1024; k[1] = 0; return 1; }
A(k_SetConsoleOutputCP)(u32 c) { (void)c; return 1; }
A(k_Zero1)(u32 a) { (void)a; return 0; }
A(k_One2)(u32 a, u32 b) { (void)a; (void)b; return 1; }
A(k_One3)(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; return 1; }
A(k_Zero2)(u32 a, u32 b) { (void)a; (void)b; return 0; }
A(k_FreeLibraryAndExitThread)(u32 h, u32 c) { (void)h; wl_exit_thread(c); }
A(k_GetThreadId)(u32 h) { (void)h; return wl_cur ? wl_cur->id : 1; }
A(k_One1)(u32 a) { (void)a; return 1; }
A(k_Zero0)(void) { return 0; }

A(k_VirtualQueryEx)(u32 proc, u32 a, u32 *mbi, u32 len)
{
    if (proc != 0xFFFFFFFFu && proc != 0x42) { wl_set_error(5); return 0; }   /* only our own process */
    return k_VirtualQuery(a, mbi, len);
}
A(k_LockFile)(u32 a, u32 b, u32 c, u32 d, u32 e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 1; }
static int digval_hex_impl(int c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int digval_hex(int c) { return digval_hex_impl(c); }

#define E(n) { #n, (void *)k_##n }
#define EA(n, f) { n, (void *)f }
const wl_export_t wl_exp_k32[] = {
    E(ExitProcess), E(TerminateProcess), E(GetExitCodeProcess), E(GetModuleHandleA), E(GetModuleHandleW),
    E(GetModuleHandleExA), E(GetModuleHandleExW), E(GetModuleFileNameA), E(GetModuleFileNameW),
    E(LoadLibraryA), E(LoadLibraryW), E(LoadLibraryExA), E(LoadLibraryExW), E(FreeLibrary),
    E(FreeLibraryAndExitThread), E(GetProcAddress),
    E(GetCommandLineA), E(GetCommandLineW), E(GetStartupInfoA), EA("GetStartupInfoW", k_GetStartupInfoA),
    E(GetCurrentProcess), E(GetCurrentProcessId), E(GetCurrentThread), E(GetCurrentThreadId),
    E(GetVersion), E(GetVersionExA), E(GetVersionExW), E(VerifyVersionInfoA), EA("VerifyVersionInfoW", k_VerifyVersionInfoA),
    E(VerSetConditionMask), E(IsProcessorFeaturePresent), E(IsDebuggerPresent), E(OutputDebugStringA),
    E(OutputDebugStringW), E(DebugBreak), E(SetUnhandledExceptionFilter), E(UnhandledExceptionFilter),
    E(GetLastError), E(SetLastError), EA("RtlGetLastWin32Error", k_GetLastError), E(SetErrorMode), E(GetErrorMode),
    E(GetSystemInfo), EA("GetNativeSystemInfo", k_GetSystemInfo), E(GlobalMemoryStatus), E(GlobalMemoryStatusEx),
    E(GetEnvironmentVariableA), E(GetEnvironmentVariableW), E(SetEnvironmentVariableA), E(SetEnvironmentVariableW),
    E(GetEnvironmentStringsA), EA("GetEnvironmentStrings", k_GetEnvironmentStringsA), E(GetEnvironmentStringsW),
    EA("FreeEnvironmentStringsA", k_FreeEnvironmentStrings), EA("FreeEnvironmentStringsW", k_FreeEnvironmentStrings),
    E(ExpandEnvironmentStringsA), E(ExpandEnvironmentStringsW), E(GetComputerNameA), E(GetComputerNameW),
    E(GetSystemDirectoryA), E(GetSystemDirectoryW), E(GetWindowsDirectoryA), E(GetWindowsDirectoryW),
    EA("GetSystemWindowsDirectoryA", k_GetWindowsDirectoryA), EA("GetSystemWindowsDirectoryW", k_GetWindowsDirectoryW),
    E(GetTempPathA), E(GetTempPathW), E(GetCurrentDirectoryA), E(GetCurrentDirectoryW), E(SetCurrentDirectoryA),
    E(SetCurrentDirectoryW), E(GetFullPathNameA), E(GetFullPathNameW), E(GetShortPathNameA), E(GetLongPathNameA),
    E(GetTempFileNameA), E(GetTempFileNameW),
    E(CreateThread), E(ExitThread), E(GetExitCodeThread), E(ResumeThread), E(SuspendThread), E(TerminateThread),
    E(SetThreadPriority), E(GetThreadPriority), E(SetPriorityClass), E(GetPriorityClass), E(GetProcessAffinityMask),
    E(SetThreadAffinityMask), E(SetProcessAffinityMask), E(Sleep), E(SleepEx), E(SwitchToThread),
    E(WaitForSingleObject), E(WaitForSingleObjectEx), E(WaitForMultipleObjects), E(WaitForMultipleObjectsEx),
    E(CreateEventA), E(CreateEventW), E(CreateEventExA), E(CreateEventExW), E(SetEvent), E(ResetEvent), E(PulseEvent),
    E(CreateMutexA), E(CreateMutexW), E(OpenMutexA), EA("OpenEventA", k_OpenMutexA), E(ReleaseMutex),
    E(CreateSemaphoreA), E(CreateSemaphoreW), E(ReleaseSemaphore), E(CloseHandle), E(DuplicateHandle),
    E(InitializeCriticalSection), E(InitializeCriticalSectionAndSpinCount), E(InitializeCriticalSectionEx),
    E(EnterCriticalSection), E(TryEnterCriticalSection), E(LeaveCriticalSection), E(DeleteCriticalSection),
    EA("RtlInitializeCriticalSection", k_InitializeCriticalSection), EA("RtlEnterCriticalSection", k_EnterCriticalSection),
    EA("RtlLeaveCriticalSection", k_LeaveCriticalSection), EA("RtlDeleteCriticalSection", k_DeleteCriticalSection),
    E(InterlockedIncrement), E(InterlockedDecrement), E(InterlockedExchange), E(InterlockedExchangeAdd),
    E(InterlockedCompareExchange), E(InitializeSListHead), E(QueryDepthSList),
    E(InitializeSRWLock), E(AcquireSRWLockExclusive), E(ReleaseSRWLockExclusive), E(AcquireSRWLockShared),
    E(ReleaseSRWLockShared), E(TryAcquireSRWLockExclusive), E(InitializeConditionVariable), E(WakeConditionVariable),
    E(WakeAllConditionVariable), E(SleepConditionVariableCS), E(SleepConditionVariableSRW), E(InitOnceExecuteOnce),
    E(TlsAlloc), E(TlsFree), E(TlsGetValue), E(TlsSetValue), E(FlsAlloc), EA("FlsFree", k_TlsFree),
    EA("FlsGetValue", k_TlsGetValue), EA("FlsSetValue", k_TlsSetValue),
    E(EncodePointer), EA("DecodePointer", k_EncodePointer), EA("RtlEncodePointer", k_EncodePointer), EA("RtlDecodePointer", k_EncodePointer),
    E(VirtualAlloc), E(VirtualFree), E(VirtualProtect), E(VirtualQuery), E(HeapCreate), E(HeapDestroy),
    E(GetProcessHeap), E(GetProcessHeaps), E(HeapAlloc), E(HeapReAlloc), E(HeapFree), E(HeapSize), E(HeapValidate),
    E(HeapCompact), E(HeapSetInformation), EA("RtlAllocateHeap", k_HeapAlloc), EA("RtlFreeHeap", k_HeapFree),
    EA("RtlReAllocateHeap", k_HeapReAlloc), EA("RtlSizeHeap", k_HeapSize),
    E(GlobalAlloc), E(GlobalReAlloc), E(GlobalFree), E(GlobalLock), E(GlobalUnlock), E(GlobalSize), E(GlobalHandle), E(GlobalFlags),
    E(LocalAlloc), E(LocalReAlloc), EA("LocalFree", k_GlobalFree), EA("LocalLock", k_GlobalLock), EA("LocalUnlock", k_GlobalUnlock),
    EA("LocalSize", k_GlobalSize), EA("LocalHandle", k_GlobalHandle),
    EA("IsBadReadPtr", k_IsBadPtr), EA("IsBadWritePtr", k_IsBadPtr), EA("IsBadStringPtrA", k_IsBadPtr),
    E(RtlMoveMemory), E(RtlZeroMemory), E(RtlFillMemory), EA("RtlCopyMemory", k_RtlMoveMemory),
    E(GetStdHandle), E(SetStdHandle), E(CreateFileA), E(CreateFileW), E(ReadFile), E(WriteFile),
    E(SetFilePointer), E(SetFilePointerEx), E(GetFileSize), E(GetFileSizeEx), E(SetEndOfFile), E(FlushFileBuffers),
    E(GetFileType), E(DeleteFileA), E(DeleteFileW), E(MoveFileA), E(MoveFileW), E(MoveFileExA), E(MoveFileExW),
    E(CopyFileA), E(CopyFileW), E(GetFileAttributesA), E(GetFileAttributesW), E(GetFileAttributesExA),
    E(GetFileAttributesExW), E(SetFileAttributesA), E(SetFileAttributesW), E(CreateDirectoryA), E(CreateDirectoryW),
    E(RemoveDirectoryA), E(RemoveDirectoryW), E(GetFileTime), E(SetFileTime), E(GetFileInformationByHandle),
    E(GetDriveTypeA), E(GetDriveTypeW), E(GetLogicalDrives), E(GetLogicalDriveStringsA), E(GetDiskFreeSpaceA),
    E(GetDiskFreeSpaceExA), E(GetDiskFreeSpaceExW), E(GetVolumeInformationA),
    E(FindFirstFileA), E(FindFirstFileW), E(FindFirstFileExA), E(FindFirstFileExW), E(FindNextFileA), E(FindNextFileW), E(FindClose),
    E(WriteConsoleA), E(WriteConsoleW), E(ReadConsoleA), E(ReadConsoleW), E(ReadConsoleInputA), E(ReadConsoleInputW),
    E(PeekConsoleInputA), E(PeekConsoleInputW), E(GetNumberOfConsoleInputEvents), E(FlushConsoleInputBuffer),
    E(GetConsoleMode), E(SetConsoleMode), E(SetConsoleTitleA), E(SetConsoleTitleW), E(GetConsoleTitleA), E(GetConsoleTitleW),
    E(SetConsoleTextAttribute), E(GetConsoleScreenBufferInfo), E(GetConsoleScreenBufferInfoEx), E(SetConsoleCursorPosition),
    E(FillConsoleOutputCharacterA), E(FillConsoleOutputCharacterW), E(FillConsoleOutputAttribute),
    E(WriteConsoleOutputCharacterA), E(WriteConsoleOutputAttribute), E(WriteConsoleOutputA), E(WriteConsoleOutputW),
    E(GetConsoleCursorInfo), E(SetConsoleCursorInfo), E(AllocConsole), E(FreeConsole), E(AttachConsole),
    E(GetConsoleWindow), E(SetConsoleCtrlHandler), E(GetConsoleCP), EA("GetConsoleOutputCP", k_GetConsoleCP),
    E(SetConsoleCP), E(SetConsoleOutputCP), E(ScrollConsoleScreenBufferA), EA("ScrollConsoleScreenBufferW", k_ScrollConsoleScreenBufferA),
    E(SetConsoleScreenBufferSize), E(SetConsoleWindowInfo), E(GetLargestConsoleWindowSize), E(GetConsoleProcessList),
    E(GetTickCount), E(GetTickCount64), E(QueryPerformanceCounter), E(QueryPerformanceFrequency),
    E(GetSystemTime), E(GetLocalTime), E(SetLocalTime), EA("SetSystemTime", k_SetLocalTime), E(GetSystemTimeAsFileTime),
    EA("GetSystemTimePreciseAsFileTime", k_GetSystemTimeAsFileTime), E(FileTimeToSystemTime), E(SystemTimeToFileTime),
    EA("FileTimeToLocalFileTime", k_FileTimeCopy), EA("LocalFileTimeToFileTime", k_FileTimeCopy), E(CompareFileTime),
    E(GetTimeZoneInformation), E(GetDynamicTimeZoneInformation), E(GetSystemTimes), E(GetProcessTimes),
    E(MultiByteToWideChar), E(WideCharToMultiByte), E(GetACP), E(GetOEMCP), E(GetCPInfo), E(GetCPInfoExA), E(IsValidCodePage),
    E(IsDBCSLeadByte), E(IsDBCSLeadByteEx), E(lstrlenA), E(lstrlenW), EA("lstrlen", k_lstrlenA), E(lstrcpyA), E(lstrcpyW),
    EA("lstrcpy", k_lstrcpyA), E(lstrcpynA), E(lstrcpynW), E(lstrcatA), E(lstrcatW), EA("lstrcat", k_lstrcatA),
    E(lstrcmpA), E(lstrcmpW), EA("lstrcmp", k_lstrcmpA), E(lstrcmpiA), E(lstrcmpiW), EA("lstrcmpi", k_lstrcmpiA),
    E(CompareStringA), E(CompareStringW), E(CompareStringEx), E(CompareStringOrdinal), E(GetStringTypeA), E(GetStringTypeW),
    E(GetStringTypeExW), E(LCMapStringA), E(LCMapStringW), E(LCMapStringEx), E(GetLocaleInfoA), E(GetLocaleInfoW),
    E(GetLocaleInfoEx), E(GetUserDefaultLCID), EA("GetSystemDefaultLCID", k_GetUserDefaultLCID), EA("GetThreadLocale", k_GetUserDefaultLCID),
    EA("GetUserDefaultLangID", k_GetSystemDefaultLangID), E(GetSystemDefaultLangID), EA("GetUserDefaultUILanguage", k_GetSystemDefaultLangID),
    EA("GetSystemDefaultUILanguage", k_GetSystemDefaultLangID), E(GetUserDefaultLocaleName), E(IsValidLocale), E(IsValidLocaleName),
    E(LocaleNameToLCID), E(EnumSystemLocalesA), EA("SetThreadLocale", k_One1), E(FormatMessageA), E(FormatMessageW),
    E(MulDiv), E(Beep), E(FindResourceA), E(FindResourceW), E(FindResourceExA), E(FindResourceExW), E(LoadResource),
    E(LockResource), E(SizeofResource), E(FreeResource),
    E(GetPrivateProfileStringA), E(GetPrivateProfileStringW), E(GetPrivateProfileIntA), E(GetPrivateProfileIntW),
    E(WritePrivateProfileStringA), E(WritePrivateProfileStringW), E(GetProfileIntA), E(GetProfileStringA),
    E(RaiseException), E(RtlUnwind), E(RtlCaptureContext), E(RtlCaptureStackBackTrace), E(RtlGetVersion),
    E(NtQuerySystemInformation), E(CreateProcessA), E(CreateProcessW), E(WinExec), E(GetCurrentProcessorNumber),
    E(SetThreadStackGuarantee), E(GetNumaHighestNodeNumber), E(CreateFileMappingA), E(CreateFileMappingW),
    E(MapViewOfFile), E(MapViewOfFileEx), E(FlushViewOfFile), E(UnmapViewOfFile), E(GetHandleInformation), E(SetHandleInformation), E(SetFileApisToOEM),
    E(AreFileApisANSI), E(GetPhysicallyInstalledSystemMemory),
    EA("GlobalAddAtomA", k_One1), EA("GlobalDeleteAtom", k_Zero1), EA("AddAtomA", k_One1), EA("SetHandleCount", k_EncodePointer),
    EA("DisableThreadLibraryCalls", k_One1), EA("FlushInstructionCache", k_One3), E(GetThreadId),
    EA("ProcessIdToSessionId", k_Zero2), EA("WTSGetActiveConsoleSessionId", k_Zero0), EA("SetSearchPathMode", k_One1),
    EA("SetDllDirectoryA", k_One1), EA("SetDllDirectoryW", k_One1), EA("SetDefaultDllDirectories", k_One1),
    EA("FlushProcessWriteBuffers", k_Zero0), EA("SetEnvironmentStringsW", k_One1), EA("SetConsoleIcon", k_One1),
    EA("SetCurrentConsoleFontEx", k_One3), EA("GetCurrentConsoleFont", k_One3), EA("SetConsoleDisplayMode", k_One3),
    EA("VirtualQueryEx", k_VirtualQueryEx), EA("LockFile", k_LockFile), EA("UnlockFile", k_LockFile),
    { 0, 0 }
};
