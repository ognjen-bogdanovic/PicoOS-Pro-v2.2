/* wl_pe.c -- the PE loader, the process and its (cooperative) threads,
 * the handle table and the files layer. */
#include "wl.h"

wl_proc_t    wl_proc;
wl_module_t *wl_modules, *wl_main_module;
wl_thread_t *wl_cur;
char         wl_last_error_text[160];
static wl_thread_t *threads;
static u32   next_tid = 0x100;
static wl_jmp exit_jmp;

#define RD16(p) (*(const u16 *)(p))
#define RD32(p) (*(const u32 *)(p))

/* ---------------------------------------------------------- handles -- */
#define NH 1024
static struct { int type; void *obj; u32 by; } htab[NH];
static u32 last_guest_ra;          /* trace only: who created a handle */
u32 wl_handle_new(int type, void *obj)
{
    for (int i = 1; i < NH; i++)
        if (htab[i].type == HT_FREE) { htab[i].type = type; htab[i].obj = obj; htab[i].by = last_guest_ra; return (u32)i * 4 + 0x1000; }
    return 0;
}
static int hidx(u32 h)
{
    if (h < 0x1004 || (h & 3)) return -1;
    u32 i = (h - 0x1000) / 4;
    return i < NH ? (int)i : -1;
}
void *wl_handle_get(u32 h, int type)
{
    int i = hidx(h);
    if (i < 0 || htab[i].type != type) return 0;
    return htab[i].obj;
}
int wl_handle_type(u32 h)
{
    if (h >= 0xFFFFFFF4u && h <= 0xFFFFFFF6u) return HT_STD;
    int i = hidx(h);
    return i < 0 ? HT_FREE : htab[i].type;
}
void wl_handle_close(u32 h)
{
    int i = hidx(h);
    if (i < 0 || htab[i].type == HT_FREE) return;
    if (htab[i].type == HT_FILE) wl_file_release(htab[i].obj);
    if (htab[i].type == HT_PIPE) wl_pipe_close(htab[i].obj);
    htab[i].type = HT_FREE; htab[i].obj = 0;
}
void wl_handles_reset(void)
{
    for (int i = 0; i < NH; i++) {
        if (htab[i].type == HT_FILE) wl_file_release(htab[i].obj);
        htab[i].type = HT_FREE; htab[i].obj = 0;
    }
}

/* ------------------------------------------------------------ files -- */
/* PicoOS has one flat directory, so a Windows path maps to its last
 * component; an existing file is matched without regard to case. */
char wl_cwd[WL_PATH];
/* Windows path -> PicoOS name.  "C:\x\y.txt" and "\x\y.txt" start at the
 * top of the stick, "y.txt" and "..\y.txt" at the program's own folder
 * (wl_cwd).  An existing file is matched without regard to case. */
static int resolve(const char *path, char *out, int dir_only)
{
    char t[WL_PATH * 2]; int n = 0;
    const char *p = path;
    if (p[0] && p[1] == ':') p += 2;                    /* drive letter */
    if (*p == '\\' || *p == '/') { while (*p == '\\' || *p == '/') p++; }
    else { for (int i = 0; wl_cwd[i] && n < WL_PATH - 1; i++) t[n++] = wl_cwd[i]; }
    for (; *p && n < (int)sizeof t - 1; p++) t[n++] = *p == '\\' ? '/' : *p;
    t[n] = 0;
    /* fold "." and ".." */
    char o[WL_PATH]; int k = 0, i = 0;
    while (t[i]) {
        int j = i; while (t[j] && t[j] != '/') j++;
        int l = j - i;
        if (l == 0 || (l == 1 && t[i] == '.')) { }
        else if (l == 2 && t[i] == '.' && t[i + 1] == '.') {
            if (k) { k--; while (k > 0 && o[k - 1] != '/') k--; }
        } else {
            if (k + l + 1 >= WL_PATH) return 0;
            for (int q = 0; q < l; q++) o[k++] = t[i + q];
            if (t[j] == '/') o[k++] = '/';
        }
        i = t[j] ? j + 1 : j;
    }
    o[k] = 0;
    if (dir_only) { while (k > 0 && o[k - 1] != '/') k--; o[k] = 0; }
    else if (!k || o[k - 1] == '/') return 0;
    wl_strncpy0(out, o, WL_PATH);
    return 1;
}
int wl_map_path(const char *path, char out[WL_PATH])
{
    if (!path) return 0;
    char n[WL_PATH];
    if (!resolve(path, n, 0)) return 0;
    char nm[WL_PATH];
    for (int i = 0; api->fs_name(i, nm, sizeof nm); i++)
        if (!wl_stricmp(nm, n)) { wl_strncpy0(out, nm, WL_PATH); return 1; }
    /* an already mapped name ("Downloads/x.exe") passed in again */
    if (wl_cwd[0] && path[0] != '\\' && path[0] != '/' && !(path[0] && path[1] == ':')) {
        char raw[WL_PATH]; wl_strncpy0(raw, path, WL_PATH);
        for (char *q = raw; *q; q++) if (*q == '\\') *q = '/';
        for (int i = 0; api->fs_name(i, nm, sizeof nm); i++)
            if (!wl_stricmp(nm, raw)) { wl_strncpy0(out, nm, WL_PATH); return 1; }
    }
    wl_strncpy0(out, n, WL_PATH);
    return 1;
}
int wl_file_exists(const char *path, u32 *size)
{
    char n[WL_PATH];
    if (!wl_map_path(path, n)) return 0;
    u32 sz = 0;
    if (!api->fsmap(n, &sz)) {
        char nm[WL_PATH];
        for (int i = 0; api->fs_name(i, nm, sizeof nm); i++) {
            if (wl_strcmp(nm, n)) continue;
            api->files(i, 0, &sz);
            if (size) *size = sz;
            return 1;
        }
        return 0;
    }
    if (size) *size = sz;
    return 1;
}
u8 *wl_load_whole(const char *path, u32 *size)
{
    char n[WL_PATH]; u32 sz;
    if (!wl_map_path(path, n) || !wl_file_exists(n, &sz)) return 0;
    u8 *b = wl_alloc(sz + 1);
    if (!b) return 0;
    const char *m = api->fsmap(n, 0);
    if (m) memcpy(b, m, sz);
    else { int r = api->fs_read(n, (char *)b, sz); if (r < 0) { wl_free(b); return 0; } sz = (u32)r; }
    b[sz] = 0;
    if (size) *size = sz;
    return b;
}
/* Every fs_write on its own is a full, verified USB commit (about a
 * second).  An installer writes hundreds of files, so WinLite groups its
 * writes: one commit at most every two seconds, and a final one when the
 * program ends (wl_fs_settle).  If another program holds the batch the
 * writes simply go through one by one. */
static int fsb_open;
static u32 fsb_since;
static void fsb_begin(void)
{
    if (fsb_open || !api->fs_batch) return;
    if (api->fs_batch(1) == 0) { fsb_open = 1; fsb_since = api->ms(); }
}
void wl_fs_settle(void)
{
    if (!fsb_open) return;
    fsb_open = 0;
    api->fs_batch(0);
}
void wl_fs_tick(void)
{
    if (fsb_open && api->ms() - fsb_since > 2000) wl_fs_settle();
}
int wl_fs_write(const char *name, const char *d, u32 n)
{
    wl_fs_tick();
    fsb_begin();
    wl_stamp_touch(name);
    return api->fs_write(name, d, n);
}
int wl_fs_rename(const char *from, const char *to)
{
    if (!api->fs_rename) return -1;
    wl_fs_tick();
    fsb_begin();
    wl_stamp_touch(to);
    return api->fs_rename(from, to);
}
int wl_fs_delete(const char *name)
{
    wl_fs_tick();
    fsb_begin();
    return api->fs_delete(name);
}
static wl_file_t *open_files[64];
wl_file_t *wl_file_open(const char *path, int write, int create, int trunc)
{
    char n[WL_PATH];
    if (!wl_map_path(path, n)) return 0;
    for (int i = 0; i < 64; i++) {           /* share one buffer per file */
        wl_file_t *f = open_files[i];
        if (f && !wl_strcmp(f->name, n)) {
            wl_file_t *g = wl_alloc(sizeof *g);
            *g = *f;                          /* (same data, own position) */
            g->refs = -1 - i;
            f->refs++;
            g->pos = 0;
            if (trunc) { f->size = 0; f->dirty = 1; }
            g->writable = write;
            return g;
        }
    }
    u32 sz = 0;
    int exists = wl_file_exists(n, &sz);
    if (!exists && !create) return 0;
    int slot = -1;
    for (int i = 0; i < 64; i++) if (!open_files[i]) { slot = i; break; }
    if (slot < 0) return 0;
    wl_file_t *f = wl_alloc(sizeof *f);
    wl_strcpy(f->name, n);
    f->cap = (exists && !trunc ? sz : 0) + 4096;
    f->data = wl_alloc(f->cap);
    if (exists && !trunc) { u8 *d = wl_load_whole(n, &sz); if (d) { memcpy(f->data, d, sz); wl_free(d); } f->size = sz; }
    f->writable = write;
    f->dirty = !exists || trunc;
    f->refs = 1;
    open_files[slot] = f;
    wl_file_t *g = wl_alloc(sizeof *g);
    *g = *f; g->refs = -1 - slot;
    return g;
}
static wl_file_t *shared(wl_file_t *g) { return g && g->refs < 0 ? open_files[-1 - g->refs] : 0; }
int wl_file_read(wl_file_t *g, void *buf, u32 n)
{
    wl_file_t *f = shared(g);
    if (!f) return -1;
    if (g->pos >= f->size) return 0;
    if (n > f->size - g->pos) n = f->size - g->pos;
    memcpy(buf, f->data + g->pos, n);
    g->pos += n;
    return (int)n;
}
int wl_file_write(wl_file_t *g, const void *buf, u32 n)
{
    wl_file_t *f = shared(g);
    if (!f || !g->writable) return -1;
    if (g->append) {
        /* pick up what other programs appended meanwhile, add ours, save */
        u32 sz = 0;
        if (!f->dirty && wl_file_exists(f->name, &sz) && sz != f->size) {
            u8 *d = wl_load_whole(f->name, &sz);
            if (d) {
                if (sz + n + 4096 > f->cap) { u8 *nd = wl_realloc(f->data, sz + n + 4096); if (!nd) { wl_free(d); return -1; } f->data = nd; f->cap = sz + n + 4096; }
                memcpy(f->data, d, sz); f->size = sz; wl_free(d);
            }
        }
        g->pos = f->size;
    }
    u32 end = g->pos + n;
    if (end > f->cap) {
        u32 nc = end + end / 2 + 4096;
        u8 *d = wl_realloc(f->data, nc);
        if (!d) return -1;
        memset(d + f->cap, 0, nc - f->cap);
        f->data = d; f->cap = nc;
    }
    memcpy(f->data + g->pos, buf, n);
    g->pos = end;
    if (end > f->size) f->size = end;
    f->dirty = 1;
    if (g->append) wl_file_flush(g);
    return (int)n;
}
u32 wl_file_size(wl_file_t *g) { wl_file_t *f = shared(g); return f ? f->size : 0; }
void wl_file_set_size(wl_file_t *g, u32 n)
{
    wl_file_t *f = shared(g);
    if (!f) return;
    if (n > f->cap) { u32 p = g->pos; g->pos = n; wl_file_write(g, "", 0); g->pos = p; }
    if (n > f->size) memset(f->data + f->size, 0, n - f->size);
    f->size = n; f->dirty = 1;
}
void wl_file_flush(wl_file_t *g)
{
    wl_file_t *f = shared(g);
    if (!f || !f->dirty) return;
    wl_fs_write(f->name, (const char *)f->data, f->size);
    f->dirty = 0;
}
void wl_file_delete_on_close(wl_file_t *g)
{
    wl_file_t *f = shared(g);
    if (f) f->del_on_close = 1;
}
void wl_file_release(wl_file_t *g)
{
    wl_file_t *f = shared(g);
    if (!f) return;
    int slot = -1 - g->refs;
    if (f->del_on_close) f->dirty = 0;          /* it is about to go: no point saving it */
    else wl_file_flush(g);
    wl_free(g);
    if (--f->refs <= 0) {
        char nm[WL_PATH]; int del = f->del_on_close;
        wl_strcpy(nm, f->name);
        wl_free(f->data); wl_free(f); open_files[slot] = 0;
        if (del) wl_file_delete(nm);
    }
}
static void files_reset(void)
{
    for (int i = 0; i < 64; i++) {
        wl_file_t *f = open_files[i];
        if (!f) continue;
        if (f->del_on_close) wl_file_delete(f->name);
        else if (f->dirty) wl_fs_write(f->name, (const char *)f->data, f->size);
        open_files[i] = 0;
    }
}
int wl_file_delete(const char *path)
{
    char n[WL_PATH];
    if (!wl_map_path(path, n) || !wl_file_exists(n, 0)) return 0;
    return wl_fs_delete(n) >= 0;
}
int wl_file_rename(const char *a, const char *b)
{
    u32 sz; char nb[WL_PATH];
    u8 *d = wl_load_whole(a, &sz);
    if (!d || !wl_map_path(b, nb)) return 0;
    int ok = wl_fs_write(nb, (const char *)d, sz) >= 0;
    wl_free(d);
    if (ok) wl_file_delete(a);
    return ok;
}
int wl_wildmatch(const char *p, const char *s)
{
    if (!wl_strcmp(p, "*.*") || !wl_strcmp(p, "*")) return 1;
    while (*p) {
        if (*p == '*') {
            p++;
            if (!*p) return 1;
            for (; *s; s++) if (wl_wildmatch(p, s)) return 1;
            return !wl_strcmp(p, ".*") || !wl_strcmp(p, ".");
        }
        if (!*s) return !wl_strcmp(p, ".*");
        if (*p != '?' && wl_tolower((u8)*p) != wl_tolower((u8)*s)) return 0;
        p++; s++;
    }
    return !*s;
}
/* A directory listing taken at once: FindFirstFile walks this snapshot,
 * so a program deleting the files it finds does not skip any.  Folders
 * are implicit in PicoOS names ("dir/file"), so they are derived here. */
int wl_dir_list(const char *pattern, wl_dirent_t **out)
{
    *out = 0;
    const char *b = pattern;
    for (const char *p = pattern; *p; p++) if (*p == '\\' || *p == '/' || *p == ':') b = p + 1;
    if (!*b) b = "*";
    char dir[WL_PATH];
    if (!resolve(pattern, dir, 1)) return 0;
    int dl = (int)wl_strlen(dir), n = 0, cap = 0;
    wl_dirent_t *e = 0;
    char nm[WL_PATH];
    for (int i = 0; api->fs_name(i, nm, sizeof nm); i++) {
        if (!nm[0] || wl_strnicmp(nm, dir, (u32)dl)) continue;
        char comp[WL_PATH]; int k = 0, isdir = 0;
        const char *r = nm + dl;
        while (r[k] && r[k] != '/' && k < WL_PATH - 1) { comp[k] = r[k]; k++; }
        comp[k] = 0;
        if (r[k] == '/') isdir = 1;
        if (!comp[0] || !wl_wildmatch(b, comp)) continue;
        int dup = 0;
        if (isdir) for (int j = 0; j < n; j++) if (e[j].dir && !wl_stricmp(e[j].name, comp)) { dup = 1; break; }
        if (dup) continue;
        if (n == cap) {
            int nc = cap ? cap * 2 : 32;
            wl_dirent_t *x = wl_alloc((u32)nc * sizeof *x);
            if (!x) break;
            if (e) { memcpy(x, e, (u32)n * sizeof *x); wl_free(e); }
            e = x; cap = nc;
        }
        wl_strncpy0(e[n].name, comp, sizeof e[n].name);
        e[n].dir = (u8)isdir;
        e[n].size = 0;
        if (!isdir) api->files(i, 0, &e[n].size);
        n++;
    }
    *out = e;
    return n;
}
int wl_dir_entry(int *cursor, const char *pattern, char name[32], u32 *size)
{
    const char *b = pattern;
    for (const char *p = pattern; *p; p++) if (*p == '\\' || *p == '/' || *p == ':') b = p + 1;
    if (!*b) b = "*";
    char dir[WL_PATH];
    if (!resolve(pattern, dir, 1)) return 0;
    int dl = (int)wl_strlen(dir);
    char nm[WL_PATH];
    while (*cursor < 1024) {
        int i = (*cursor)++;
        if (!api->fs_name(i, nm, sizeof nm)) return 0;
        if (!nm[0] || wl_strncmp(nm, dir, dl) || wl_strchr(nm + dl, '/')) continue;
        if (!wl_wildmatch(b, nm + dl)) continue;
        wl_strncpy0(name, nm + dl, 32);
        u32 sz = 0; api->files(i, 0, &sz);
        if (size) *size = sz;
        return 1;
    }
    return 0;
}

/* ---------------------------------------------------- missing stubs -- */
static char *miss_name[256];
static int   nmiss;
static u8   *miss_code;
void wl_missing_called(u32 idx)
{
    char m[200];
    wl_snprintf(m, sizeof m, "This program called %s, which WinLite does not provide yet.",
                idx < (u32)nmiss ? miss_name[idx] : "an unknown function");
    wl_fatal(m);
}
__asm__(".text\n.globl wl_missing_entry\nwl_missing_entry:\n  call wl_missing_called\n  hlt\n");
extern void wl_missing_entry(void);
static void *missing_stub(const char *dll, const char *fn)
{
    if (!miss_code) miss_code = wl_alloc(256 * 10);
    if (nmiss >= 256) return (void *)wl_missing_entry;
    char t[80];
    wl_snprintf(t, sizeof t, "%s!%s", dll, fn);
    miss_name[nmiss] = wl_strdup(t);
    if (wl_strlen(wl_proc.missing) + wl_strlen(t) + 3 < sizeof wl_proc.missing) {
        if (wl_proc.missing[0]) wl_strcat(wl_proc.missing, ", ");
        wl_strcat(wl_proc.missing, t);
    }
    u8 *c = miss_code + nmiss * 10;
    c[0] = 0x68; *(u32 *)(c + 1) = (u32)nmiss;
    c[5] = 0xE9; *(u32 *)(c + 6) = (u32)wl_missing_entry - (u32)(c + 10);
    nmiss++;
    return c;
}

/* --------------------------------------------------------- tracing -- */
/* With a file "winlite.trace" on the disk every imported call of the
 * program is written to the serial port (COM1): the name, the first three
 * arguments and the caller.  It is how a program that hangs or misbehaves
 * gets diagnosed; normally it is off and costs nothing. */
static int   trace_on, trace_calls;
static u32   trace_from;               /* "late N": print calls only N seconds after the start */
static u32   trace_n;
static u8   *trace_code;
static void *trace_target[2048];
static char *trace_name[2048];
static int   ntrace;
static inline void com1(char c)
{
    while (!(({ u8 v; __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"((u16)0x3FD)); v; }) & 0x20)) ;
    __asm__ volatile("outb %0, %1" : : "a"(c), "Nd"((u16)0x3F8));
}
void wl_trace_text(const char *t) { if (trace_on) for (; *t; t++) com1(*t); }
__attribute__((used)) void *wl_trace_log(u32 idx, u32 *sp)
{
    if (trace_n < 3000000 && (!trace_from || api->ms() >= trace_from)) {
        trace_n++;
        last_guest_ra = sp[0];
        char b[160];
        wl_snprintf(b, sizeof b, "WL %s(%x,%x,%x) <- %x", trace_name[idx], sp[1], sp[2], sp[3], sp[0]);
        wl_trace_text(b);
        const char *nm = trace_name[idx];
        int ai = wl_strstr(nm, "GetProcAddress") ? 2 : (wl_strstr(nm, "Library") || wl_strstr(nm, "CreateFile") || wl_strstr(nm, "GetModuleHandle") || wl_strstr(nm, "FindFirstFile") || wl_strstr(nm, "Attributes") || wl_strstr(nm, "!Path") || wl_strstr(nm, "CopyFile") || wl_strstr(nm, "MoveFile") || wl_strstr(nm, "CreateDirectory") || wl_strstr(nm, "DeleteFile") || wl_strstr(nm, "fopen")) ? 1 : 0;
        if (ai && sp[ai] >= 0x10000 && sp[ai] < 0xF0000000) {
            int l = (int)wl_strlen(nm), wide = nm[l - 1] == 'W';
            char q[100]; int k = 0;
            for (int i = 0; i < 90; i++) {
                u32 ch = wide ? ((const u16 *)sp[ai])[i] : ((const u8 *)sp[ai])[i];
                if (!ch) break;
                q[k++] = ch >= 32 && ch < 127 ? (char)ch : '?';
            }
            q[k] = 0;
            wl_trace_text(" \""); wl_trace_text(q); wl_trace_text("\"");
            if ((wl_strstr(nm, "CopyFile") || wl_strstr(nm, "MoveFile")) && sp[2] >= 0x10000 && sp[2] < 0xF0000000) {
                k = 0;
                for (int i = 0; i < 90; i++) { u32 ch = wide ? ((const u16 *)sp[2])[i] : ((const u8 *)sp[2])[i]; if (!ch) break; q[k++] = ch >= 32 && ch < 127 ? (char)ch : '?'; }
                q[k] = 0;
                wl_trace_text(" -> \""); wl_trace_text(q); wl_trace_text("\"");
            }
        }
        if (wl_strstr(nm, "PrivateProfile")) {
            int l = (int)wl_strlen(nm), wide = nm[l - 1] == 'W';
            int fi = wl_strstr(nm, "Int") ? 4 : wl_strstr(nm, "Section") ? 4 : wl_strstr(nm, "Write") ? 4 : 6;
            int idx[3] = { 1, 2, fi };
            for (int a = 0; a < 3; a++) {
                u32 v = sp[idx[a]];
                char q[80]; int k = 0;
                if (v >= 0x10000 && v < 0xF0000000)
                    for (int i = 0; i < 70; i++) { u32 ch = wide ? ((const u16 *)v)[i] : ((const u8 *)v)[i]; if (!ch) break; q[k++] = ch >= 32 && ch < 127 ? (char)ch : '?'; }
                q[k] = 0;
                wl_trace_text(" ["); wl_trace_text(q); wl_trace_text("]");
            }
        }
        wl_trace_text("\r\n");
    }
    return trace_target[idx];
}
/* pushal; push esp+32 (the original stack: return address, arguments);
 * push idx; call; the result replaces idx; popal; ret jumps to it */
__asm__(".text\n.globl wl_trace_entry\nwl_trace_entry:\n"
        "  pushal\n  lea 36(%esp), %eax\n  push %eax\n  push 36(%esp)\n"
        "  call wl_trace_log\n  add $8, %esp\n  mov %eax, 32(%esp)\n  popal\n  ret\n");
extern void wl_trace_entry(void);
static void *trace_wrap(const char *dll, const char *fn, void *target);
void *wl_trace_wrap(const char *dll, const char *fn, void *target) { return trace_wrap(dll, fn, target); }
static void *trace_wrap(const char *dll, const char *fn, void *target)
{
    extern char _text_end[];
    /* data exports (_iob, __mb_cur_max, _environ...) are not functions: never wrap them */
    if ((u32)target >= (u32)_text_end) return target;
    if (!trace_on || !trace_calls || !target || ntrace >= 2048) return target;
    if (!trace_code) trace_code = wl_alloc(2048 * 10);
    char t[80];
    wl_snprintf(t, sizeof t, "%s!%s", dll, fn);
    trace_name[ntrace] = wl_strdup(t);
    trace_target[ntrace] = target;
    u8 *c = trace_code + ntrace * 10;
    c[0] = 0x68; *(u32 *)(c + 1) = (u32)ntrace;
    c[5] = 0xE9; *(u32 *)(c + 6) = (u32)wl_trace_entry - (u32)(c + 10);
    ntrace++;
    return c;
}

/* ------------------------------------------------------ built-in DLLs -- */
static const char *family_of(const char *dll, const wl_export_t **t)
{
    char n[40]; int i = 0;
    for (; dll[i] && i < 39; i++) n[i] = (char)wl_tolower((u8)dll[i]);
    n[i] = 0;
    if (i > 4 && (!wl_strcmp(n + i - 4, ".dll") || !wl_strcmp(n + i - 4, ".drv"))) n[i - 4] = 0;
    *t = 0;
    if (!wl_strcmp(n, "spoolss")) wl_strcpy(n, "winspool");
    if (!wl_strcmp(n, "kernel32") || !wl_strcmp(n, "kernelbase") || !wl_strcmp(n, "ntdll") ||
        !wl_strncmp(n, "api-ms-win-core", 15)) { *t = wl_exp_k32; return "kernel32"; }
    if (!wl_strcmp(n, "msvcrt") || !wl_strncmp(n, "msvcr", 5) || !wl_strcmp(n, "ucrtbase") ||
        !wl_strncmp(n, "api-ms-win-crt", 14) || !wl_strncmp(n, "vcruntime", 9) || !wl_strcmp(n, "crtdll"))
        { *t = wl_exp_crt; return "msvcrt"; }
    if (!wl_strcmp(n, "user32")) { *t = wl_exp_user; return "user32"; }
    if (!wl_strcmp(n, "gdi32") || !wl_strcmp(n, "msimg32")) { *t = wl_exp_gdi; return "gdi32"; }
    static const char *misc[] = { "advapi32", "shell32", "winmm", "ole32", "oleaut32", "comctl32",
        "comdlg32", "shlwapi", "version", "imm32", "ws2_32", "wsock32", "uxtheme", "dwmapi",
        "shcore", "winspool", "setupapi", "psapi", "dbghelp", "secur32", "crypt32", "bcrypt", "rpcrt4",
        "dsound", "ddraw", "d3d8", "d3d9", "dinput", "dinput8", "xinput1_3", "xinput1_4", "xinput9_1_0", "msacm32",
        "sensapi", "wininet", "wintrust", "msvfw32", "avifil32", "olepro32", "mpr", "netapi32", "iphlpapi", "userenv", "powrprof", "shfolder", "msftedit", "riched20", "riched32", "comctl32",
        "bcryptprimitives", "cryptbase", "winhttp", "wtsapi32", "combase", 0 };
    for (int k = 0; misc[k]; k++) if (!wl_strcmp(n, misc[k])) { *t = wl_exp_misc; return misc[k]; }
    return 0;
}
static void *table_find(const wl_export_t *t, const char *name)
{
    for (; t->name; t++) if (!wl_strcmp(t->name, name)) return t->fn;
    return 0;
}
void *wl_builtin(const char *dll, const char *name)
{
    const wl_export_t *t;
    family_of(dll, &t);
    void *f = table_find(wl_exp_pipe, name);        /* pipes (wl_pipe.c) */
    if (!f) f = table_find(wl_exp_sec, name);       /* security model (wl_sec.c) */
    if (f) return f;
    f = table_find(wl_exp_more, name);              /* third wave (wl_more.c) */
    if (f) return f;
    f = table_find(wl_exp_extra, name);             /* newer, more complete versions first */
    if (f) return f;
    f = t ? table_find(t, name) : 0;
    if (f) return f;
    const wl_export_t *all[] = { wl_exp_k32, wl_exp_crt, wl_exp_user, wl_exp_gdi, wl_exp_misc };
    for (int i = 0; i < 5; i++) if ((f = table_find(all[i], name))) return f;
    return 0;
}

/* ----------------------------------------------------------- modules -- */
static void lower_name(char *d, const char *s)
{
    const char *b = s;
    for (const char *p = s; *p; p++) if (*p == '\\' || *p == '/' || *p == ':') b = p + 1;
    int i = 0;
    for (; b[i] && i < 31; i++) d[i] = (char)wl_tolower((u8)b[i]);
    d[i] = 0;
    if (!wl_strchr(d, '.') && i < 27) wl_strcat(d, ".dll");
}
wl_module_t *wl_module_of(u32 h)
{
    if (!h) return wl_main_module;
    for (wl_module_t *m = wl_modules; m; m = m->next) if ((u32)m->base == h) return m;
    return 0;
}
u32 wl_module_handle(const char *name)
{
    if (!name) return wl_main_module ? (u32)wl_main_module->base : 0;
    char n[32]; lower_name(n, name);
    for (wl_module_t *m = wl_modules; m; m = m->next) if (!wl_strcmp(m->name, n)) return (u32)m->base;
    const wl_export_t *t;
    if (family_of(n, &t)) { wl_module_t *m = wl_load_library(n); return m ? (u32)m->base : 0; }
    return 0;
}
int wl_module_filename(u32 h, char *buf, int max)
{
    wl_module_t *m = wl_module_of(h);
    if (!m) return 0;
    if (m->builtin || !m->path[0]) {
        wl_snprintf(buf, (size_t)max, m->builtin ? "C:\\Windows\\System32\\%s" : "C:\\%s", m->name);
        return (int)wl_strlen(buf);
    }
    /* the real place: "Program Files/Notepad++/notepad++.exe" -> C:\Program Files\... */
    wl_snprintf(buf, (size_t)max, "C:\\%s", m->path);
    for (char *q = buf; *q; q++) if (*q == '/') *q = '\\';
    return (int)wl_strlen(buf);
}

static void *export_by(wl_module_t *m, const char *name, u32 ord);
static void *resolve_forward(const char *fwd)
{
    char dll[40]; int i = 0;
    while (fwd[i] && fwd[i] != '.' && i < 30) { dll[i] = fwd[i]; i++; }
    dll[i] = 0;
    if (fwd[i] != '.') return 0;
    wl_module_t *m = wl_load_library(dll);
    if (!m) return 0;
    const char *f = fwd + i + 1;
    if (*f == '#') return export_by(m, 0, (u32)wl_strtoul(f + 1, 0, 10));
    return export_by(m, f, 0);
}
static void *export_by(wl_module_t *m, const char *name, u32 ord)
{
    if (m->builtin) {
        if (name) return wl_builtin(m->name, name);
        const wl_export_t *tt; const char *fam = family_of(m->name, &tt);
        char on[40];
        wl_snprintf(on, sizeof on, "%s#%u", fam ? fam : m->name, ord);
        return wl_builtin(m->name, on);
    }
    if (!m->exp_rva) return 0;
    u8 *b = m->base, *e = b + m->exp_rva;
    u32 obase = RD32(e + 16), nfun = RD32(e + 20), nnam = RD32(e + 24);
    u32 *funcs = (u32 *)(b + RD32(e + 28)), *names = (u32 *)(b + RD32(e + 32));
    u16 *ords = (u16 *)(b + RD32(e + 36));
    u32 idx = 0xFFFFFFFF;
    if (name) {
        u32 lo = 0, hi = nnam;
        while (lo < hi) {                       /* names are sorted */
            u32 mid = (lo + hi) / 2;
            int c = wl_strcmp((const char *)b + names[mid], name);
            if (!c) { idx = ords[mid]; break; }
            if (c < 0) lo = mid + 1; else hi = mid;
        }
        if (idx == 0xFFFFFFFF)
            for (u32 k = 0; k < nnam; k++) if (!wl_strcmp((const char *)b + names[k], name)) { idx = ords[k]; break; }
    } else idx = ord - obase;
    if (idx >= nfun || !funcs[idx]) return 0;
    u32 rva = funcs[idx];
    if (rva >= m->exp_rva && rva < m->exp_rva + m->exp_size) return resolve_forward((const char *)b + rva);
    return b + rva;
}
void *wl_get_proc(u32 h, const char *name)
{
    wl_module_t *m = wl_module_of(h);
    if (!m) return 0;
    if ((u32)name < 0x10000) return export_by(m, 0, (u32)name);
    return export_by(m, name, 0);
}

static wl_module_t *load_pe(const char *path, const char *lname, int is_dll);

wl_module_t *wl_load_library(const char *name)
{
    char n[32]; lower_name(n, name);
    for (wl_module_t *m = wl_modules; m; m = m->next) if (!wl_strcmp(m->name, n)) { m->refs++; return m; }
    const wl_export_t *t;
    const char *fam = family_of(n, &t);
    if (fam) {                    /* system DLLs are always WinLite's own */
        wl_module_t *m = wl_alloc(sizeof *m);
        wl_strcpy(m->name, n);
        m->base = wl_alloc(64);   /* a unique, harmless handle value */
        m->base[0] = 'M'; m->base[1] = 'Z';
        m->builtin = t; m->is_dll = 1; m->refs = 1; m->attached = 1;
        m->next = wl_modules; wl_modules = m;
        return m;
    }
    /* a DLL on disk: the path as given ("C:\\nsu1.tmp\\System.dll"), else
     * the bare name next to the program / in the current folder */
    char full[WL_PATH];
    if (wl_map_path(name, full) && wl_file_exists(full, 0)) return load_pe(full, n, 1);
    if (!wl_file_exists(n, 0)) return 0;
    return load_pe(n, n, 1);
}

static int load_imports(wl_module_t *m, u8 *b, u32 rva)
{
    if (!rva) return 1;
    for (u8 *d = b + rva; RD32(d + 12); d += 20) {
        const char *dll = (const char *)b + RD32(d + 12);
        u32 ilt = RD32(d), iat = RD32(d + 16);
        u32 *src = (u32 *)(b + (ilt ? ilt : iat)), *dst = (u32 *)(b + iat);
        wl_module_t *dm = wl_load_library(dll);
        if (!dm) {
            /* an unknown DLL that is not on disk: every import becomes a
             * stub naming it, so the program runs until it really needs it */
        }
        for (; *src; src++, dst++) {
            void *f = 0;
            char ordn[16];
            const char *fn;
            if (*src & 0x80000000u) {
                u32 o = *src & 0xFFFF;
                if (dm && !dm->builtin) f = export_by(dm, 0, o);
                else {
                    /* built-in DLLs list their ordinal-only exports as "dll#n" */
                    const wl_export_t *tt; const char *fam = family_of(dll, &tt);
                    char on[40];
                    if (fam) { wl_snprintf(on, sizeof on, "%s#%u", fam, o); f = wl_builtin(dll, on); }
                }
                wl_snprintf(ordn, sizeof ordn, "#%u", o);
                fn = ordn;
            } else {
                fn = (const char *)b + *src + 2;
                if (dm && !dm->builtin) f = export_by(dm, fn, 0);
                else f = wl_builtin(dll, fn);
            }
            *dst = (u32)(f ? ((trace_calls == 2 && !m->is_dll) ? f : trace_wrap(dll, fn, f)) : missing_stub(dll, fn));
        }
    }
    (void)m;
    return 1;
}

static void *find_res_dir(u8 *root, u8 *dir, u32 id)
{
    u16 nn = RD16(dir + 12), ni = RD16(dir + 14);
    u8 *e = dir + 16;
    for (u32 i = 0; i < (u32)nn + ni; i++, e += 8) {
        u32 nm = RD32(e), off = RD32(e + 4);
        int match;
        if (id < 0x10000) match = !(nm & 0x80000000u) && nm == id;
        else if (nm & 0x80000000u) {          /* name: compare without case */
            const u16 *s = (const u16 *)(root + (nm & 0x7FFFFFFF));
            const char *q = (const char *)id;
            u32 l = s[0], k = 0;
            match = wl_strlen(q) == l;
            for (; match && k < l; k++) if (wl_toupper(s[1 + k]) != wl_toupper((u8)q[k])) match = 0;
        } else match = 0;
        if (match) return root + (off & 0x7FFFFFFF);
        if (id == 0xFFFFFFFFu) return root + (off & 0x7FFFFFFF);
    }
    if (id != 0xFFFFFFFFu && (nn + ni) && 0) return 0;
    return 0;
}
void *wl_find_resource(u32 h, u32 type, u32 name, u32 *size)
{
    wl_module_t *m = wl_module_of(h);
    if (!m || m->builtin || !m->res_rva) return 0;
    u8 *root = m->base + m->res_rva;
    char tb[64], nb[64];
    if (type >= 0x10000) { wl_strncpy0(tb, (const char *)type, 64); if (tb[0] == '#') type = wl_strtoul(tb + 1, 0, 10); else type = (u32)tb; }
    if (name >= 0x10000) { wl_strncpy0(nb, (const char *)name, 64); if (nb[0] == '#') name = wl_strtoul(nb + 1, 0, 10); else name = (u32)nb; }
    u8 *d1 = find_res_dir(root, root, type);
    if (!d1) return 0;
    u8 *d2 = find_res_dir(root, d1, name);
    if (!d2) return 0;
    u8 *leaf = find_res_dir(root, d2, 0xFFFFFFFFu);   /* any language */
    if (!leaf) return 0;
    if (size) *size = RD32(leaf + 4);
    return m->base + RD32(leaf);
}

static u32 next_tls;                 /* implicit TLS (__declspec(thread)) index per module, per program */
static wl_module_t *load_pe(const char *path, const char *lname, int is_dll)
{
    u32 fsz;
    u8 *f = wl_load_whole(path, &fsz);
    if (!f) { wl_snprintf(wl_last_error_text, sizeof wl_last_error_text, "cannot read %s", path); return 0; }
    u32 pe = fsz > 0x40 ? RD32(f + 0x3C) : 0;
    if (fsz < 0x40 || f[0] != 'M' || f[1] != 'Z' || pe + 0xF8 > fsz || RD32(f + pe) != 0x4550) {
        wl_snprintf(wl_last_error_text, sizeof wl_last_error_text, "%s is not a Windows program", path);
        wl_free(f); return 0;
    }
    u8 *fh = f + pe + 4, *oh = fh + 20;
    if (RD16(fh) != 0x14C || RD16(oh) != 0x10B) {
        wl_snprintf(wl_last_error_text, sizeof wl_last_error_text,
                    RD16(oh) == 0x20B ? "%s is a 64-bit program; WinLite runs 32-bit (x86) programs" :
                                        "%s is not a 32-bit x86 program", path);
        wl_free(f); return 0;
    }
    u32 nsec = RD16(fh + 2), optsz = RD16(fh + 16), chars = RD16(fh + 18);
    u32 base = RD32(oh + 28), isize = RD32(oh + 56), hsize = RD32(oh + 60);
    u32 ndir = RD32(oh + 92);
    u8 *dirs = oh + 96;
    #define DIR_RVA(i) ((u32)(i) < ndir ? RD32(dirs + (i) * 8) : 0)
    #define DIR_SZ(i)  ((u32)(i) < ndir ? RD32(dirs + (i) * 8 + 4) : 0)
    int relocatable = DIR_RVA(5) && DIR_SZ(5) && !(chars & 1);
    u8 *mem = api->mem_at ? api->mem_at(base, isize) : 0;
    /* a program started by another WinLite program: the parent window may
     * still be closing and holding the same fixed address for a moment */
    for (int tries = 0; !mem && !relocatable && api->mem_at && tries < 60; tries++) {
        api->sleep(100);
        mem = api->mem_at(base, isize);
    }
    void *block = 0;
    if (!mem) {
        if (!relocatable) {
            wl_snprintf(wl_last_error_text, sizeof wl_last_error_text,
                        "%s has no relocation table and must load at %x, but that memory is not free (close other programs, or this PC keeps it for itself)", path, base);
            wl_free(f); return 0;
        }
        block = wl_alloc(isize + 65536);
        if (!block) { wl_snprintf(wl_last_error_text, sizeof wl_last_error_text, "out of memory loading %s", path); wl_free(f); return 0; }
        mem = (u8 *)(((u32)block + 65535) & ~65535u);
    } else memset(mem, 0, isize);
    memcpy(mem, f, hsize < fsz ? hsize : fsz);
    u8 *sec = oh + optsz;
    for (u32 i = 0; i < nsec; i++, sec += 40) {
        u32 vsz = RD32(sec + 8), va = RD32(sec + 12), rsz = RD32(sec + 16), rp = RD32(sec + 20);
        if (rsz > vsz && vsz) rsz = vsz;
        if (va + rsz > isize) rsz = va < isize ? isize - va : 0;
        if (rp + rsz > fsz) rsz = rp < fsz ? fsz - rp : 0;
        memcpy(mem + va, f + rp, rsz);
    }
    wl_free(f);
    if (trace_on) { char b[200]; wl_snprintf(b, sizeof b, "WL load %s at %x size %x\r\n", path, (u32)mem, isize); wl_trace_text(b); }
    oh = mem + pe + 24;
    dirs = oh + 96;
    u32 delta = (u32)mem - base;
    if (delta && DIR_RVA(5)) {
        u8 *r = mem + DIR_RVA(5), *end = r + DIR_SZ(5);
        while (r < end) {
            u32 page = RD32(r), bsz = RD32(r + 4);
            if (bsz < 8) break;
            for (u32 k = 8; k < bsz; k += 2) {
                u16 e = RD16(r + k);
                if ((e >> 12) == 3) *(u32 *)(mem + page + (e & 0xFFF)) += delta;
                else if ((e >> 12) == 2) *(u16 *)(mem + page + (e & 0xFFF)) += (u16)(delta >> 16);
                else if ((e >> 12) == 1) *(u16 *)(mem + page + (e & 0xFFF)) += (u16)delta;
            }
            r += bsz;
        }
        *(u32 *)(oh + 28) = (u32)mem;
    }
    wl_module_t *m = wl_alloc(sizeof *m);
    wl_strcpy(m->name, lname);
    if (!wl_map_path(path, m->path)) wl_strncpy0(m->path, lname, WL_PATH);
    m->base = mem; m->size = isize; m->is_dll = is_dll; m->refs = 1;
    m->entry = RD32(oh + 16) ? (u32)mem + RD32(oh + 16) : 0;
    m->exp_rva = DIR_RVA(0); m->exp_size = DIR_SZ(0);
    m->res_rva = DIR_RVA(2); m->res_size = DIR_SZ(2);
    m->stack = RD32(oh + 72); m->subsystem = RD16(oh + 68);
    if (DIR_RVA(9)) {
        u8 *t = mem + DIR_RVA(9);
        m->tls_start = RD32(t); m->tls_end = RD32(t + 4);
        m->tls_index = next_tls++;
        if (RD32(t + 8)) *(u32 *)RD32(t + 8) = m->tls_index;
        m->tls_callbacks = RD32(t + 12);
        m->tls_zero = RD32(t + 16);
    } else m->tls_index = 0xFFFFFFFF;
    m->next = wl_modules; wl_modules = m;
    (void)block;
    if (!load_imports(m, mem, DIR_RVA(1))) return 0;
    return m;
}

/* ------------------------------------------------------- threads/TEB -- */
static u8 *main_teb; static u32 main_sel;
static u8 *teb_pool[8]; static u32 sel_pool[8]; static int pool_used[8];
/* A PicoOS task owns ONE thread-segment descriptor: every tls_segment()
 * call re-points that same selector.  So each switch to a WinLite thread
 * aims it at that thread's TEB again and reloads FS (which refreshes the
 * cached base); before, all threads ended up sharing the newest TEB. */
static void fs_to(u8 *teb, u32 sel)
{
    u32 s = (teb && api->tls_segment) ? (u32)api->tls_segment((u32)teb) : 0;
    if (s) main_sel = s; else s = sel;
    if (s) wl_load_fs(s);
}

static void tls_setup(u8 *teb)
{
    u32 *arr = wl_alloc(64 * 4);
    *(u32 *)(teb + 0x2C) = (u32)arr;
    for (wl_module_t *m = wl_modules; m; m = m->next) {
        if (m->tls_index >= 64 || !m->tls_end) continue;
        u32 n = m->tls_end - m->tls_start;
        u8 *blk = wl_alloc(n + m->tls_zero + 16);
        memcpy(blk, (void *)m->tls_start, n);
        arr[m->tls_index] = (u32)blk;
    }
    if (trace_on) { char b[120]; wl_snprintf(b, sizeof b, "WL tls teb %x arr %x [0]=%x\r\n", (u32)teb, (u32)arr, arr ? arr[0] : 0); wl_trace_text(b); }
}
void wl_tls_clear_slot(u32 i)
{
    if (i >= 64) return;
    for (wl_thread_t *t = threads; t; t = t->next) if (t->teb) *(u32 *)(t->teb + 0xE10 + i * 4) = 0;
    if (main_teb) *(u32 *)(main_teb + 0xE10 + i * 4) = 0;
}
static void teb_init(u8 *teb, wl_thread_t *t)
{
    memset(teb, 0, 4096);
    *(u32 *)(teb + 0x00) = 0xFFFFFFFF;                 /* SEH chain end */
    *(u32 *)(teb + 0x04) = (u32)t->stack + wl_size(t->stack);
    *(u32 *)(teb + 0x08) = (u32)t->stack;
    *(u32 *)(teb + 0x18) = (u32)teb;
    *(u32 *)(teb + 0x20) = 0x42;
    *(u32 *)(teb + 0x24) = t->id;
    *(u32 *)(teb + 0x30) = (u32)wl_proc.peb;
    tls_setup(teb);
}
u8 *wl_teb(void) { return wl_cur ? wl_cur->teb : main_teb; }
void wl_set_error(u32 e) { u8 *t = wl_teb(); if (t) *(u32 *)(t + 0x34) = e; }
u32 wl_get_error(void) { u8 *t = wl_teb(); return t ? *(u32 *)(t + 0x34) : 0; }

typedef u32 (WINAPI *thread_fn)(u32);
typedef BOOL (WINAPI *dllmain_fn)(u32, u32, u32);
typedef void (WINAPI *tls_cb_fn)(u32, u32, u32);

static void run_tls_callbacks(u32 reason)
{
    for (wl_module_t *m = wl_modules; m; m = m->next) {
        if (!m->tls_callbacks) continue;
        for (u32 *cb = (u32 *)m->tls_callbacks; *cb; cb++) ((tls_cb_fn)*cb)((u32)m->base, reason, 0);
    }
}

static void thread_tramp(void)
{
    wl_thread_t *t = wl_cur;
    run_tls_callbacks(2);
    for (wl_module_t *m = wl_modules; m; m = m->next)
        if (m->is_dll && !m->builtin && m->entry) ((dllmain_fn)m->entry)((u32)m->base, 2, 0);
    u32 r = ((thread_fn)t->entry)(t->param);
    wl_exit_thread(r);
}

u32 wl_create_thread(u32 entry, u32 param, int suspended, u32 *tid)
{
    wl_thread_t *t = wl_alloc(sizeof *t);
    t->id = next_tid += 4;
    t->entry = entry; t->param = param;
    t->stack = wl_alloc(256 * 1024);
    int slot = -1;
    for (int i = 0; i < 8; i++) if (!pool_used[i]) { slot = i; break; }
    if (slot >= 0) {
        if (!teb_pool[slot]) {
            teb_pool[slot] = api->malloc(4096 + 16);
            sel_pool[slot] = api->tls_segment ? (u32)api->tls_segment((u32)teb_pool[slot]) : 0;
            fs_to(wl_cur ? wl_cur->teb : main_teb, main_sel);   /* the creator keeps its own TEB */
        }
        if (!sel_pool[slot]) slot = -1;
    }
    if (slot < 0) { t->teb = main_teb; t->sel = main_sel; }
    else { pool_used[slot] = 1; t->teb = teb_pool[slot]; t->sel = sel_pool[slot]; teb_init(t->teb, t); }
    u32 *sp = (u32 *)(t->stack + 256 * 1024 - 64);
    *--sp = 0;                     /* return address of thread_tramp */
    *--sp = (u32)thread_tramp;
    *--sp = 0; *--sp = 0; *--sp = 0; *--sp = 0;   /* ebp ebx esi edi */
    t->esp = (u32)sp;
    t->state = suspended ? 3 : 1;
    t->handle = wl_handle_new(HT_THREAD, t);
    wl_thread_t **pp = &threads;
    while (*pp) pp = &(*pp)->next;
    *pp = t;
    if (tid) *tid = t->id;
    return t->handle;
}

static int signaled(void *obj);
static int runnable(wl_thread_t *t, u32 now)
{
    if (t->state != 1) return 0;
    if (t->wake && (s32)(now - t->wake) < 0) {
        if (t->waiting && signaled(t->waiting)) return 1;
        return 0;
    }
    return 1;
}

static u32 last_ui;
void wl_yield(void)
{
    u32 now = api->ms();
    if (now - last_ui >= 15 || now < last_ui) { last_ui = now; wl_ui_input(); wl_ui_frame(); wl_audio_pump(); }
    {   /* trace only: every 30 s, where each thread is (for hangs) */
        static u32 last_dump;
        if (trace_on && now - last_dump > 30000) {
            last_dump = now;
            { char b[80]; wl_snprintf(b, sizeof b, "WL threads of %s (pid %u, current %u):\r\n", wl_proc.exe, wl_pid, wl_cur ? wl_cur->id : 0); wl_trace_text(b); }
            for (wl_thread_t *x = threads; x; x = x->next) {
                char b[200]; u32 *sp = (u32 *)(x == wl_cur ? 0 : x->esp);
                u32 lo = x->stack ? (u32)x->stack : 0, hi = lo + wl_size(x->stack);
                char ra[120]; int k = 0; ra[0] = 0;
                if (sp && lo) for (int i = 0; i < 400 && k < 100 && (u32)(sp + i) < hi; i++) {
                    u32 v = sp[i];
                    if (wl_main_module && v > (u32)wl_main_module->base && v < (u32)wl_main_module->base + wl_main_module->size)
                        k += wl_snprintf(ra + k, sizeof ra - k, " +%x", v - (u32)wl_main_module->base);
                }
                int hi2 = x->waiting ? hidx((u32)x->waiting) : -1;
                u32 by = hi2 >= 0 ? htab[hi2].by : 0;
                if (by && wl_main_module && by > (u32)wl_main_module->base) by -= (u32)wl_main_module->base;
                wl_snprintf(b, sizeof b, "WL thread %u st=%d wake=%d wait=%x(type %d, made at +%x)%s:%s\r\n", x->id, x->state,
                            x->wake ? (int)(x->wake - now) : 0, (u32)x->waiting, hi2 >= 0 ? htab[hi2].type : -1, by, x == wl_cur ? " (running)" : "", ra);
                wl_trace_text(b);
            }
        }
    }
    if (!wl_cur || !threads || !threads->next) return;
    wl_thread_t *t = wl_cur->next ? wl_cur->next : threads;
    for (wl_thread_t *s = t; ; ) {
        if (runnable(s, now)) { t = s; break; }
        s = s->next ? s->next : threads;
        if (s == t) { t = runnable(wl_cur, now) ? wl_cur : 0; break; }
    }
    if (!t || t == wl_cur) return;
    wl_thread_t *old = wl_cur;
    wl_cur = t;
    fs_to(t->teb, t->sel);
    wl_swap(&old->esp, t->esp);
}

void wl_sleep(u32 ms)
{
    u32 end = api->ms() + ms;
    if (wl_cur) wl_cur->wake = end;
    do {
        wl_yield();
        u32 now = api->ms();
        if ((s32)(now - end) >= 0) break;
        /* nothing else to run: give the CPU back to PicoOS */
        api->sleep((s32)(end - now) > 10 ? 10 : (end - now));
    } while (1);
    if (wl_cur) wl_cur->wake = 0;
}

void wl_exit_thread(u32 code)
{
    wl_thread_t *t = wl_cur;
    if (t == threads) wl_exit_process(code);      /* the main thread */
    t->state = 2; t->exit_code = code;
    for (int i = 0; i < 8; i++) if (teb_pool[i] == t->teb) pool_used[i] = 0;
    for (;;) { wl_yield(); api->sleep(1); }
}

/* ------------------------------------------------------- waiting -- */
typedef struct { int manual, state; } wl_event_t;
typedef struct { u32 owner, count; } wl_mutex_t;
typedef struct { s32 count, max; } wl_sema_t;
static int signaled_h(u32 h)
{
    int ty = wl_handle_type(h);
    void *o = wl_handle_get(h, ty);
    if (ty == HT_EVENT) return ((wl_event_t *)o)->state;
    if (ty == HT_MUTEX) { wl_mutex_t *m = o; return !m->count || m->owner == wl_cur->id; }
    if (ty == HT_SEMA) return ((wl_sema_t *)o)->count > 0;
    if (ty == HT_THREAD) return ((wl_thread_t *)o)->state == 2;
    if (ty == HT_PROCESS) return wl_child_poll((wl_child_t *)o);
    return 1;
}
static int signaled(void *obj) { return signaled_h((u32)obj); }
static void consume(u32 h)
{
    int ty = wl_handle_type(h);
    void *o = wl_handle_get(h, ty);
    if (ty == HT_EVENT && !((wl_event_t *)o)->manual) ((wl_event_t *)o)->state = 0;
    if (ty == HT_MUTEX) { wl_mutex_t *m = o; m->owner = wl_cur->id; m->count++; }
    if (ty == HT_SEMA) ((wl_sema_t *)o)->count--;
}
u32 wl_wait(u32 h, u32 ms)
{
    u32 start = api->ms();
    for (;;) {
        if (signaled_h(h)) { consume(h); return 0; }
        if (ms != 0xFFFFFFFF && api->ms() - start >= ms) return 0x102;
        if (wl_cur) { wl_cur->waiting = (void *)h; wl_cur->wake = api->ms() + 20; }
        wl_yield();
        if (wl_cur) { wl_cur->waiting = 0; wl_cur->wake = 0; }
        if (!threads || !threads->next || wl_cur == threads) api->sleep(1);
    }
}
u32 wl_new_event(int manual, int state) { wl_event_t *e = wl_alloc(sizeof *e); e->manual = manual; e->state = state; return wl_handle_new(HT_EVENT, e); }
int wl_set_event(u32 h, int st) { wl_event_t *e = wl_handle_get(h, HT_EVENT); if (!e) return 0; e->state = st; return 1; }
u32 wl_new_mutex(int own) { wl_mutex_t *m = wl_alloc(sizeof *m); if (own) { m->owner = wl_cur ? wl_cur->id : 0; m->count = 1; } return wl_handle_new(HT_MUTEX, m); }
int wl_release_mutex(u32 h) { wl_mutex_t *m = wl_handle_get(h, HT_MUTEX); if (!m || !m->count) return 0; m->count--; return 1; }
u32 wl_new_sema(s32 init, s32 max) { wl_sema_t *s = wl_alloc(sizeof *s); s->count = init; s->max = max; return wl_handle_new(HT_SEMA, s); }
int wl_release_sema(u32 h, s32 n, s32 *prev) { wl_sema_t *s = wl_handle_get(h, HT_SEMA); if (!s) return 0; if (prev) *prev = s->count; s->count += n; if (s->count > s->max) s->count = s->max; return 1; }
int wl_resume_thread(u32 h) { wl_thread_t *t = wl_handle_get(h, HT_THREAD); if (!t) return -1; if (t->state == 3) { t->state = 1; return 1; } return 0; }
u32 wl_thread_exit_code(u32 h) { wl_thread_t *t = wl_handle_get(h, HT_THREAD); return !t ? 0 : t->state == 2 ? t->exit_code : 259; }

/* ---------------------------------------------------------- process -- */
void wl_exit_process(u32 code)
{
    wl_proc.exit_code = code;
    wl_longjmp(exit_jmp, 1);
}
void wl_fatal(const char *what)
{
    wl_strncpy0(wl_last_error_text, what, sizeof wl_last_error_text);
    wl_trace_text("WL fatal: "); wl_trace_text(what); wl_trace_text("\r\n");
    wl_proc.exit_code = 0xC0000135;
    wl_longjmp(exit_jmp, 2);
}

static void build_args(const char *exe, const char *args)
{
    wl_proc_t *p = &wl_proc;
    /* like Windows: a program name with spaces is quoted, otherwise
     * "putty (1).exe" would hand the program "(1).exe" as its first argument */
    int sp = 0; for (const char *c = exe; *c; c++) if (*c == ' ' || *c == '\t') sp = 1;
    if (sp && exe[0] != '"')
        wl_snprintf(p->cmdline, sizeof p->cmdline, args && *args ? "\"%s\" %s" : "\"%s\"", exe, args);
    else
        wl_snprintf(p->cmdline, sizeof p->cmdline, args && *args ? "%s %s" : "%s", exe, args);
    wl_a2w(p->cmdline, -1, p->wcmdline, (int)(sizeof p->wcmdline / sizeof p->wcmdline[0]));
    char *buf = wl_strdup(p->cmdline), *s = buf;
    p->argc = 0;
    while (*s && p->argc < 39) {
        while (*s == ' ' || *s == '\t') s++;
        if (!*s) break;
        char *d = s, *start = s; int q = 0;
        while (*s && (q || (*s != ' ' && *s != '\t'))) {
            if (*s == '"') { q = !q; s++; continue; }
            *d++ = *s++;
        }
        if (*s) s++;
        *d = 0;
        p->argv[p->argc] = wl_strdup(start);
        p->wargv[p->argc] = wl_a2w_dup(start);
        p->argc++;
    }
    p->argv[p->argc] = 0; p->wargv[p->argc] = 0;
    static const char *env[] = { "PATH=C:\\Windows\\System32;C:\\", "SYSTEMROOT=C:\\Windows", "WINDIR=C:\\Windows",
        "TEMP=C:\\", "TMP=C:\\", "USERNAME=pico", "USERPROFILE=C:\\", "COMPUTERNAME=PICOOS",
        "OS=Windows_NT", "PROCESSOR_ARCHITECTURE=x86", "NUMBER_OF_PROCESSORS=1", "COMSPEC=C:\\Windows\\System32\\cmd.exe",
        "HOMEDRIVE=C:", "HOMEPATH=\\", "APPDATA=C:\\", "LOCALAPPDATA=C:\\", "PROGRAMFILES=C:\\", 0 };
    int i = 0;
    for (; env[i]; i++) { p->envp[i] = wl_strdup(env[i]); p->wenvp[i] = wl_a2w_dup(env[i]); }
    p->envp[i] = 0; p->wenvp[i] = 0;
}

static void main_thread(u32 unused)
{
    (void)unused;
    fs_to(main_teb, main_sel);
    run_tls_callbacks(1);
    /* DLLs in dependency order: the list is newest first, so walk it backwards */
    wl_module_t *order[64]; int n = 0;
    for (wl_module_t *m = wl_modules; m && n < 64; m = m->next) order[n++] = m;
    for (int i = n - 1; i >= 0; i--) {
        wl_module_t *m = order[i];
        if (m->is_dll && !m->builtin && m->entry && !m->attached) {
            m->attached = 1;
            if (!((dllmain_fn)m->entry)((u32)m->base, 1, 0)) {
                char e[80]; wl_snprintf(e, sizeof e, "%s failed to initialise", m->name);
                wl_fatal(e);
            }
        }
    }
    u32 r = ((u32 (*)(void))wl_main_module->entry)();
    wl_exit_process(r);
}

static void process_cleanup(void)
{
    files_reset();
    wl_fs_settle();
    wl_handles_reset();
    { extern void wl_va_reset(void); wl_va_reset(); }
    { extern void wl_veh_reset(void); wl_veh_reset(); }
    { extern void wl_pipe_reset(void); wl_pipe_reset(); }
    { extern void wl_tls_reset(void); wl_tls_reset(); }
    next_tls = 0;
    { extern void wl_views_reset(void), wl_misc_reset(void), wl_extra_reset(void); wl_views_reset(); wl_misc_reset(); wl_extra_reset(); }
    wl_user_reset();
    wl_audio_reset();
    wl_reg_reset();
    wl_modules = 0; wl_main_module = 0; threads = 0; wl_cur = 0; nmiss = 0; miss_code = 0;
    ntrace = 0; trace_code = 0; trace_n = 0;
    for (int i = 0; i < 8; i++) pool_used[i] = 0;
    /* everything the program allocated, freed or not */
    wl_free_all();
}

static u8 *placed[16]; static int nplaced;
int wl_run_exe(const char *path, const char *args)
{
    char lname[32]; lower_name(lname, path);
    memset(&wl_proc, 0, sizeof wl_proc);
    wl_last_error_text[0] = 0;
    wl_proc.peb = wl_alloc(4096);
    wl_proc.params = wl_alloc(1024);
    build_args(lname, args);
    wl_strncpy0(wl_proc.exe, lname, sizeof wl_proc.exe);
    { extern void wl_crt_reset(void); wl_crt_reset(); }
    wl_gdi_reset();
    wl_proc.running = 1;
    if (!main_teb) {
        main_teb = api->malloc(4096 + 16);
        main_sel = api->tls_segment ? (u32)api->tls_segment((u32)main_teb) : 0;
    }
    int rc = wl_setjmp(exit_jmp);
    if (rc == 0) {
        if (!main_sel) wl_fatal("This PicoOS is too old for WinLite (it needs kernel api 29).");
        { u32 tsz; trace_on = api->fs_size && api->fs_size("winlite.trace", &tsz) >= 0;
          /* "modules" in the file: only program/DLL load addresses, no call log */
          char tm[12] = ""; if (trace_on) api->fs_read("winlite.trace", tm, 11);
          trace_calls = trace_on && wl_strncmp(tm, "modules", 7) != 0;
          if (trace_on && !wl_strncmp(tm, "dlls", 4)) trace_calls = 2;    /* only calls made by DLLs */
          trace_from = 0;
          if (trace_on && !wl_strncmp(tm, "late ", 5)) trace_from = api->ms() + 1000u * (u32)wl_strtol(tm + 5, 0, 10); }
        if (trace_on) { char b[200]; wl_snprintf(b, sizeof b, "WL start %s\r\n", path); wl_trace_text(b); }
        wl_module_t *m = load_pe(path, lname, 0);
        if (!m) wl_fatal(wl_last_error_text[0] ? wl_last_error_text : "cannot load the program");
        wl_main_module = m;
        for (wl_module_t *x = wl_modules; x; x = x->next)
            if (!x->builtin && x->base >= (u8 *)0x00400000 && wl_size(x->base) == 0 && nplaced < 16) placed[nplaced++] = x->base;
        *(u32 *)(wl_proc.peb + 0x08) = (u32)m->base;
        *(u32 *)(wl_proc.peb + 0x10) = (u32)wl_proc.params;
        *(u32 *)(wl_proc.peb + 0x18) = 0x7FFE0000;      /* process heap pseudo handle */
        wl_proc.gui = m->subsystem == 2;
        if (!wl_proc.gui) wl_con_show(1);
        wl_thread_t *t = wl_alloc(sizeof *t);
        u32 ss = m->stack < 256 * 1024 ? 256 * 1024 : m->stack > 4 * 1024 * 1024 ? 4 * 1024 * 1024 : m->stack;
        t->stack = wl_alloc(ss);
        if (!t->stack) wl_fatal("out of memory for the program stack");
        t->id = next_tid += 4; t->state = 1;
        t->handle = wl_handle_new(HT_THREAD, t);
        t->teb = main_teb; t->sel = main_sel;
        threads = t; wl_cur = t;
        teb_init(main_teb, t);
        wl_call_on_stack(t->stack + ss - 16, (void *)main_thread, 0);
        wl_proc.exit_code = 0;
    }
    wl_load_fs(0x10);
    wl_proc.running = 0;
    for (int i = 0; i < nplaced; i++) api->free(placed[i]);
    nplaced = 0;
    process_cleanup();
    return rc == 2 ? -1 : (int)wl_proc.exit_code;
}

int wl_run_program(const char *path, const char *args)
{
    const char *dot = wl_strrchr(path, '.');
    if (dot && (!wl_stricmp(dot, ".bat") || !wl_stricmp(dot, ".cmd"))) { int r = wl_run_batch(path, args); wl_fs_settle(); return r; }
    return wl_run_exe(path, args);
}
