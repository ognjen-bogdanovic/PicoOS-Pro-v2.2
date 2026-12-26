/* wl_misc.c -- the smaller system DLLs WinLite provides: advapi32 (a
 * registry kept in a file), winmm (waveOut and PlaySound on the PicoOS
 * PCM output, timers, joystick), shell32, shlwapi, ole32/oleaut32,
 * comctl32, comdlg32 (open/save dialogs), version, imm32, winsock (no
 * network: calls fail cleanly), DirectX entry points (report "no
 * device" so programs fall back), and a few more. */
#include "wl.h"

#define A(n) static u32 WINAPI n
extern int wl_set_event(u32 h, int st);

/* ===================================================== registry ===== */
typedef struct rval { char key[128]; char name[64]; u32 type, size; u8 *data; struct rval *next; } rval_t;
typedef struct { char path[128]; } rkey_t;
static rval_t *rvals;
static char rkeys[64][128]; static int nrkeys;
static int reg_loaded, reg_dirty;
#define REGFILE "winlite.reg"

static const char *root_name(u32 h)
{
    switch (h) {
    case 0x80000000: return "HKCR"; case 0x80000001: return "HKCU"; case 0x80000002: return "HKLM";
    case 0x80000003: return "HKU"; case 0x80000005: return "HKCC";
    }
    return 0;
}
static void reg_load(void)
{
    if (reg_loaded) return;
    reg_loaded = 1;
    u32 sz;
    u8 *f = wl_load_whole(REGFILE, &sz);
    if (!f) return;
    /* records: key\0 name\0 type(4) size(4) data ; a record with an empty name is a bare key */
    u32 p = 0;
    while (p + 10 < sz) {
        const char *k = (const char *)f + p; p += wl_strlen(k) + 1;
        if (p >= sz) break;
        const char *n = (const char *)f + p; p += wl_strlen(n) + 1;
        if (p + 8 > sz) break;
        u32 t = *(u32 *)(f + p), s = *(u32 *)(f + p + 4); p += 8;
        if (p + s > sz) break;
        if (!*n && t == 0xFFFFFFFF) { if (nrkeys < 64) wl_strncpy0(rkeys[nrkeys++], k, 128); }
        else {
            rval_t *v = api->malloc(sizeof *v);
            memset(v, 0, sizeof *v);
            wl_strncpy0(v->key, k, 128); wl_strncpy0(v->name, n, 64);
            v->type = t; v->size = s; v->data = api->malloc(s + 2);
            memcpy(v->data, f + p, s); v->data[s] = v->data[s + 1] = 0;
            v->next = rvals; rvals = v;
        }
        p += s;
    }
    wl_free(f);
}
static void reg_save(void)
{
    if (!reg_dirty) return;
    reg_dirty = 0;
    u32 total = 0;
    for (rval_t *v = rvals; v; v = v->next) total += wl_strlen(v->key) + wl_strlen(v->name) + 10 + v->size;
    for (int i = 0; i < nrkeys; i++) total += wl_strlen(rkeys[i]) + 10;
    u8 *b = wl_alloc(total + 16), *p = b;
    for (int i = 0; i < nrkeys; i++) { u32 l = wl_strlen(rkeys[i]) + 1; memcpy(p, rkeys[i], l); p += l; *p++ = 0; *(u32 *)p = 0xFFFFFFFF; *(u32 *)(p + 4) = 0; p += 8; }
    for (rval_t *v = rvals; v; v = v->next) {
        u32 l = wl_strlen(v->key) + 1; memcpy(p, v->key, l); p += l;
        l = wl_strlen(v->name) + 1; memcpy(p, v->name, l); p += l;
        *(u32 *)p = v->type; *(u32 *)(p + 4) = v->size; p += 8;
        memcpy(p, v->data, v->size); p += v->size;
    }
    wl_file_t *f = wl_file_open(REGFILE, 1, 1, 1);
    if (f) { wl_file_write(f, b, (u32)(p - b)); wl_file_flush(f); wl_file_release(f); }
    wl_free(b);
}
void wl_reg_reset(void) { reg_save(); }
static int key_exists(const char *k)
{
    for (int i = 0; i < nrkeys; i++) if (!wl_stricmp(rkeys[i], k)) return 1;
    size_t n = wl_strlen(k);
    for (rval_t *v = rvals; v; v = v->next) if (!wl_strnicmp(v->key, k, n) && (v->key[n] == 0 || v->key[n] == '\\')) return 1;
    for (int i = 0; i < nrkeys; i++) if (!wl_strnicmp(rkeys[i], k, n) && rkeys[i][n] == '\\') return 1;
    return 0;
}
static int key_path(u32 h, const char *sub, char out[128])
{
    const char *r = root_name(h);
    const char *base;
    if (r) base = r;
    else { rkey_t *k = wl_handle_get(h, HT_KEY); if (!k) return 0; base = k->path; }
    if (sub && *sub) wl_snprintf(out, 128, "%s\\%s", base, sub); else wl_strncpy0(out, base, 128);
    size_t n = wl_strlen(out);
    while (n && out[n - 1] == '\\') out[--n] = 0;
    return 1;
}
static u32 open_key(u32 h, const char *sub, u32 *res, int create)
{
    reg_load();
    char p[128];
    if (!key_path(h, sub, p)) return 6;
    int exists = !wl_strchr(p, '\\') || key_exists(p);
    /* Software\Microsoft\... and other system keys "exist" so lookups just find no values */
    if (!exists && (wl_strstr(p, "Microsoft") || wl_strstr(p, "SOFTWARE\\Classes") || wl_strstr(p, "System\\"))) exists = 1;
    if (!exists && !create) return 2;
    if (!exists && nrkeys < 64) { wl_strncpy0(rkeys[nrkeys++], p, 128); reg_dirty = 1; }
    rkey_t *k = wl_alloc(sizeof *k);
    wl_strcpy(k->path, p);
    *res = wl_handle_new(HT_KEY, k);
    return 0;
}
static rval_t *find_val(const char *k, const char *n)
{
    for (rval_t *v = rvals; v; v = v->next) if (!wl_stricmp(v->key, k) && !wl_stricmp(v->name, n ? n : "")) return v;
    return 0;
}
A(a_RegOpenKeyExA)(u32 h, const char *s, u32 o, u32 sam, u32 *r) { (void)o; (void)sam; return open_key(h, s, r, 0); }
A(a_RegOpenKeyA)(u32 h, const char *s, u32 *r) { return open_key(h, s, r, 0); }
A(a_RegCreateKeyExA)(u32 h, const char *s, u32 r0, char *cls, u32 opt, u32 sam, void *sa, u32 *r, u32 *disp)
{
    (void)r0; (void)cls; (void)opt; (void)sam; (void)sa;
    char p[128]; key_path(h, s, p);
    reg_load();
    int ex = key_exists(p);
    u32 e = open_key(h, s, r, 1);
    if (disp) *disp = ex ? 2 : 1;
    return e;
}
A(a_RegCreateKeyA)(u32 h, const char *s, u32 *r) { return open_key(h, s, r, 1); }
A(a_RegCloseKey)(u32 h) { if (!root_name(h)) wl_handle_close(h); reg_save(); return 0; }
A(a_RegFlushKey)(u32 h) { (void)h; reg_save(); return 0; }
A(a_RegQueryValueExA)(u32 h, const char *n, u32 *r0, u32 *type, u8 *data, u32 *size)
{
    (void)r0;
    char p[128];
    reg_load();
    if (!key_path(h, 0, p)) return 6;
    rval_t *v = find_val(p, n);
    if (!v) return 2;
    if (type) *type = v->type;
    if (!data) { if (size) *size = v->size; return 0; }
    if (!size) return 87;
    if (*size < v->size) { *size = v->size; return 234; }
    memcpy(data, v->data, v->size);
    *size = v->size;
    return 0;
}
A(a_RegSetValueExA)(u32 h, const char *n, u32 r0, u32 type, const u8 *data, u32 size)
{
    (void)r0;
    char p[128];
    reg_load();
    if (!key_path(h, 0, p)) return 6;
    if ((type == 1 || type == 2) && data && size == 0) size = wl_strlen((const char *)data) + 1;
    rval_t *v = find_val(p, n);
    if (!v) {
        v = api->malloc(sizeof *v); memset(v, 0, sizeof *v);
        wl_strcpy(v->key, p); wl_strncpy0(v->name, n ? n : "", 64);
        v->next = rvals; rvals = v;
    } else api->free(v->data);
    v->type = type; v->size = size; v->data = api->malloc(size + 2);
    if (data) memcpy(v->data, data, size);
    v->data[size] = v->data[size + 1] = 0;
    reg_dirty = 1;
    return 0;
}
A(a_RegDeleteValueA)(u32 h, const char *n)
{
    char p[128];
    reg_load();
    if (!key_path(h, 0, p)) return 6;
    for (rval_t **pp = &rvals; *pp; pp = &(*pp)->next)
        if (!wl_stricmp((*pp)->key, p) && !wl_stricmp((*pp)->name, n ? n : "")) { rval_t *v = *pp; *pp = v->next; api->free(v->data); api->free(v); reg_dirty = 1; return 0; }
    return 2;
}
A(a_RegDeleteKeyA)(u32 h, const char *s)
{
    char p[128];
    reg_load();
    if (!key_path(h, s, p)) return 6;
    size_t n = wl_strlen(p);
    for (rval_t **pp = &rvals; *pp; ) {
        if (!wl_strnicmp((*pp)->key, p, n) && ((*pp)->key[n] == 0 || (*pp)->key[n] == '\\')) { rval_t *v = *pp; *pp = v->next; api->free(v->data); api->free(v); }
        else pp = &(*pp)->next;
    }
    for (int i = 0; i < nrkeys; i++) if (!wl_strnicmp(rkeys[i], p, n) && (rkeys[i][n] == 0 || rkeys[i][n] == '\\')) { wl_strcpy(rkeys[i], rkeys[--nrkeys]); i--; }
    reg_dirty = 1;
    return 0;
}
A(a_RegEnumValueA)(u32 h, u32 idx, char *name, u32 *nl, u32 *r0, u32 *type, u8 *data, u32 *dl)
{
    (void)r0;
    char p[128];
    reg_load();
    if (!key_path(h, 0, p)) return 6;
    u32 i = 0;
    for (rval_t *v = rvals; v; v = v->next) if (!wl_stricmp(v->key, p)) {
        if (i++ != idx) continue;
        if (name && nl) { wl_strncpy0(name, v->name, *nl); *nl = wl_strlen(name); }
        if (type) *type = v->type;
        if (data && dl) { u32 n = v->size < *dl ? v->size : *dl; memcpy(data, v->data, n); }
        if (dl) *dl = v->size;
        return 0;
    }
    return 259;
}
A(a_RegEnumKeyExA)(u32 h, u32 idx, char *name, u32 *nl, u32 *r0, char *cls, u32 *cl, void *ft)
{
    (void)r0; (void)cls; (void)cl; (void)ft;
    char p[128];
    reg_load();
    if (!key_path(h, 0, p)) return 6;
    size_t n = wl_strlen(p);
    char seen[16][64]; int ns = 0;
    for (int i = 0; i < nrkeys; i++) {
        if (wl_strnicmp(rkeys[i], p, n) || rkeys[i][n] != '\\') continue;
        char sub[64]; wl_strncpy0(sub, rkeys[i] + n + 1, 64);
        char *bs = wl_strchr(sub, '\\'); if (bs) *bs = 0;
        int dup = 0;
        for (int k = 0; k < ns; k++) if (!wl_stricmp(seen[k], sub)) dup = 1;
        if (dup) continue;
        if ((u32)ns == idx) { wl_strncpy0(name, sub, *nl); *nl = wl_strlen(name); return 0; }
        if (ns < 16) wl_strcpy(seen[ns++], sub);
    }
    return 259;
}
A(a_RegEnumKeyA)(u32 h, u32 idx, char *name, u32 n) { u32 nl = n; return a_RegEnumKeyExA(h, idx, name, &nl, 0, 0, 0, 0); }
A(a_RegQueryInfoKeyA)(u32 h, char *c, u32 *cl, u32 *r0, u32 *subkeys, u32 *maxsub, u32 *maxcls, u32 *values, u32 *maxvn, u32 *maxvl, u32 *sd, void *ft)
{
    (void)c; (void)cl; (void)r0; (void)maxcls; (void)sd; (void)ft;
    char p[128];
    reg_load();
    if (!key_path(h, 0, p)) return 6;
    u32 nv = 0, mvn = 0, mvl = 0;
    for (rval_t *v = rvals; v; v = v->next) if (!wl_stricmp(v->key, p)) { nv++; if (wl_strlen(v->name) > mvn) mvn = wl_strlen(v->name); if (v->size > mvl) mvl = v->size; }
    u32 ns = 0; char tmp[64];
    while (1) { u32 nl = 64; if (a_RegEnumKeyExA(h, ns, tmp, &nl, 0, 0, 0, 0)) break; ns++; }
    if (subkeys) *subkeys = ns;
    if (maxsub) *maxsub = 63;
    if (values) *values = nv;
    if (maxvn) *maxvn = mvn;
    if (maxvl) *maxvl = mvl;
    return 0;
}
A(a_RegQueryValueA)(u32 h, const char *s, char *d, s32 *n)
{
    u32 k; if (open_key(h, s, &k, 0)) return 2;
    u32 sz = n ? (u32)*n : 0;
    u32 r = a_RegQueryValueExA(k, "", 0, 0, (u8 *)d, &sz);
    if (n) *n = (s32)sz;
    a_RegCloseKey(k);
    return r;
}
A(a_RegSetValueA)(u32 h, const char *s, u32 t, const char *d, u32 n)
{
    u32 k; if (open_key(h, s, &k, 1)) return 2;
    (void)n;
    u32 r = a_RegSetValueExA(k, "", 0, t, (const u8 *)d, wl_strlen(d) + 1);
    a_RegCloseKey(k);
    return r;
}
/* wide registry: names and string data converted */
#define WDUP(x) ((x) ? wl_w2a_dup(x) : 0)
A(a_RegOpenKeyExW)(u32 h, const WCHAR *s, u32 o, u32 sam, u32 *r) { char *a = WDUP(s); u32 e = a_RegOpenKeyExA(h, a, o, sam, r); wl_free(a); return e; }
A(a_RegOpenKeyW)(u32 h, const WCHAR *s, u32 *r) { char *a = WDUP(s); u32 e = open_key(h, a, r, 0); wl_free(a); return e; }
A(a_RegCreateKeyExW)(u32 h, const WCHAR *s, u32 r0, WCHAR *cls, u32 opt, u32 sam, void *sa, u32 *r, u32 *disp) { (void)cls; char *a = WDUP(s); u32 e = a_RegCreateKeyExA(h, a, r0, 0, opt, sam, sa, r, disp); wl_free(a); return e; }
A(a_RegCreateKeyW)(u32 h, const WCHAR *s, u32 *r) { char *a = WDUP(s); u32 e = open_key(h, a, r, 1); wl_free(a); return e; }
A(a_RegQueryValueExW)(u32 h, const WCHAR *n, u32 *r0, u32 *type, u8 *data, u32 *size)
{
    char *a = WDUP(n);
    u32 t = 0, sz = 0;
    u32 e = a_RegQueryValueExA(h, a, r0, &t, 0, &sz);
    if (e) { wl_free(a); return e; }
    if (type) *type = t;
    if (t == 1 || t == 2 || t == 7) {
        u8 *tmp = wl_alloc(sz + 2);
        a_RegQueryValueExA(h, a, 0, 0, tmp, &sz);
        u32 need = (sz + 1) * 2;
        if (!data) { if (size) *size = need; }
        else if (!size || *size < need) { if (size) *size = need; e = 234; }
        else { int k = wl_a2w((const char *)tmp, (int)sz, (WCHAR *)data, (int)(*size / 2)); ((WCHAR *)data)[k] = 0; *size = (u32)k * 2 + (tmp[sz ? sz - 1 : 0] ? 2 : 0); if (*size < 2) *size = 2; }
        wl_free(tmp);
    } else e = a_RegQueryValueExA(h, a, r0, type, data, size);
    wl_free(a);
    return e;
}
A(a_RegSetValueExW)(u32 h, const WCHAR *n, u32 r0, u32 type, const u8 *data, u32 size)
{
    char *a = WDUP(n);
    u32 e;
    if ((type == 1 || type == 2) && data) { char *s = wl_w2a_dup((const WCHAR *)data); e = a_RegSetValueExA(h, a, r0, type, (const u8 *)s, wl_strlen(s) + 1); wl_free(s); }
    else e = a_RegSetValueExA(h, a, r0, type, data, size);
    wl_free(a);
    return e;
}
A(a_RegDeleteValueW)(u32 h, const WCHAR *n) { char *a = WDUP(n); u32 e = a_RegDeleteValueA(h, a); wl_free(a); return e; }
A(a_RegDeleteKeyW)(u32 h, const WCHAR *s) { char *a = WDUP(s); u32 e = a_RegDeleteKeyA(h, a); wl_free(a); return e; }
A(a_RegEnumValueW)(u32 h, u32 idx, WCHAR *name, u32 *nl, u32 *r0, u32 *type, u8 *data, u32 *dl)
{
    char n[64]; u32 l = 64;
    u32 e = a_RegEnumValueA(h, idx, n, &l, r0, type, data, dl);
    if (!e && name && nl) { int k = wl_a2w(n, -1, name, (int)*nl); *nl = (u32)(k > 0 ? k - 1 : 0); }
    return e;
}
A(a_RegEnumKeyExW)(u32 h, u32 idx, WCHAR *name, u32 *nl, u32 *r0, WCHAR *cls, u32 *cl, void *ft)
{
    (void)cls; (void)cl;
    char n[64]; u32 l = 64;
    u32 e = a_RegEnumKeyExA(h, idx, n, &l, r0, 0, 0, ft);
    if (!e && name && nl) { int k = wl_a2w(n, -1, name, (int)*nl); *nl = (u32)(k > 0 ? k - 1 : 0); }
    return e;
}
A(a_RegGetValueA)(u32 h, const char *s, const char *v, u32 f, u32 *t, void *d, u32 *n)
{
    (void)f;
    u32 k; if (open_key(h, s, &k, 0)) return 2;
    u32 r = a_RegQueryValueExA(k, v, 0, t, d, n);
    a_RegCloseKey(k);
    return r;
}
A(a_RegNotifyChangeKeyValue)(u32 h, u32 a, u32 b, u32 c, u32 d) { (void)h; (void)a; (void)b; (void)c; (void)d; return 0; }
A(a_RegOpenCurrentUser)(u32 sam, u32 *r) { (void)sam; *r = 0x80000001; return 0; }
A(a_RegOverridePredefKey)(u32 h, u32 n) { (void)h; (void)n; return 0; }

A(a_GetUserNameA)(char *b, u32 *n) { if (!n || *n < 5) { if (n) *n = 5; wl_set_error(122); return 0; } wl_strcpy(b, "user"); *n = 5; return 1; }
A(a_GetUserNameW)(WCHAR *b, u32 *n) { if (!n || *n < 5) { if (n) *n = 5; wl_set_error(122); return 0; } wl_a2w("user", -1, b, 5); *n = 5; return 1; }
A(a_One)(void) { return 1; }
A(a_Zero)(void) { return 0; }
A(a_One1)(u32 a) { (void)a; return 1; }
A(a_One2)(u32 a, u32 b) { (void)a; (void)b; return 1; }
A(a_One3)(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; return 1; }
A(a_One4)(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return 1; }
A(a_One5)(u32 a, u32 b, u32 c, u32 d, u32 e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 1; }
A(a_One6)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return 1; }
A(a_Zero1)(u32 a) { (void)a; return 0; }
A(a_Zero2)(u32 a, u32 b) { (void)a; (void)b; return 0; }
A(a_Zero3)(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; return 0; }
A(a_Zero4)(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return 0; }
A(a_Zero5)(u32 a, u32 b, u32 c, u32 d, u32 e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 0; }
A(a_Zero6)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return 0; }
A(a_Zero7)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; return 0; }
A(a_OpenProcessToken)(u32 p, u32 a, u32 *t) { (void)p; (void)a; *t = 0x7801; return 1; }
A(a_GetTokenInformation)(u32 t, u32 c, void *i, u32 n, u32 *r) { (void)t; if (r) *r = 4; if (c == 20 && i && n >= 4) { *(u32 *)i = 0; return 1; } wl_set_error(1); return 0; }
A(a_CryptGenRandom)(u32 h, u32 n, u8 *b) { (void)h; for (u32 i = 0; i < n; i++) b[i] = (u8)api->rand(); return 1; }
A(a_SystemFunction036)(u8 *b, u32 n) { for (u32 i = 0; i < n; i++) b[i] = (u8)api->rand(); return 1; }
A(a_CryptAcquireContextA)(u32 *h, const char *c, const char *p, u32 t, u32 f) { (void)c; (void)p; (void)t; (void)f; *h = 0x7802; return 1; }
A(a_LookupPrivilegeValueA)(const char *s, const char *n, u32 *l) { (void)s; (void)n; l[0] = 20; l[1] = 0; return 1; }
A(a_AllocateAndInitializeSid)(void *a, u32 n, u32 s0, u32 s1, u32 s2, u32 s3, u32 s4, u32 s5, u32 s6, u32 s7, void **sid)
{ (void)a; (void)n; (void)s0; (void)s1; (void)s2; (void)s3; (void)s4; (void)s5; (void)s6; (void)s7; *sid = wl_alloc(16); return 1; }
A(a_FreeSid)(void *s) { wl_free(s); return 0; }
A(a_CheckTokenMembership)(u32 t, void *s, u32 *m) { (void)t; (void)s; *m = 1; return 1; }

/* ====================================================== winmm ===== */
typedef struct { u8 *data; u32 len; u32 flags; u32 user; u32 loops; u32 next; u32 reserved; } WAVEHDR;
static struct {
    int open, ch, bits, rate, pcm_ok;
    u32 cb, inst, flags, handle;
    WAVEHDR *q[64]; int qn; u32 qpos;
    u32 played_bytes;
    int paused;
    int in_pump;
} wo;
static struct { short *pcm; u32 frames, pos; int ch; int active; } snd;
static short conv[4096];

static void wo_callback(UINT msg, u32 p1)
{
    u32 kind = wo.flags & 0x70000;
    if (kind == 0x30000 && wo.cb) {                          /* CALLBACK_FUNCTION */
        typedef void (WINAPI *cb_t)(u32, UINT, u32, u32, u32);
        ((cb_t)wo.cb)(wo.handle, msg, wo.inst, p1, 0);
    } else if (kind == 0x10000 && wo.cb) {                   /* CALLBACK_WINDOW */
        typedef u32 (WINAPI *pm_t)(u32, UINT, u32, u32);
        static pm_t pm; if (!pm) pm = (pm_t)wl_builtin("user32.dll", "PostMessageA");
        pm(wo.cb, msg + 0x3BB - 0x3BB + (msg == 0x3BD ? 0 : 0), wo.handle, p1);
    } else if (kind == 0x50000 && wo.cb) wl_set_event(wo.cb, 1);   /* CALLBACK_EVENT */
}
/* feed the PicoOS PCM output; called from waveOut calls and from the
 * main loop (wl_yield) */
void wl_audio_pump(void)
{
    if (wo.in_pump) return;
    wo.in_pump = 1;
    if (wo.open && wo.pcm_ok && !wo.paused) {
        int guard = 0;
        while (wo.qn && guard++ < 16) {
            if (api->audio_buffered_ms && api->audio_buffered_ms() > 120) break;
            WAVEHDR *h = wo.q[0];
            u32 bps = (u32)(wo.bits / 8 * wo.ch);
            u32 left = h->len - wo.qpos;
            u32 frames = left / bps;
            if (frames > 4096 / (u32)wo.ch) frames = 4096 / (u32)wo.ch;
            if (frames) {
                const u8 *src = h->data + wo.qpos;
                for (u32 i = 0; i < frames * (u32)wo.ch; i++)
                    conv[i] = wo.bits == 8 ? (short)((src[i] - 128) << 8) : ((const short *)src)[i];
                int w = api->audio_write(conv, (int)frames);
                if (w <= 0) break;
                wo.qpos += (u32)w * bps;
                wo.played_bytes += (u32)w * bps;
            }
            if (wo.qpos + bps > h->len) {
                h->flags = (h->flags | 1) & ~0x10u;          /* WHDR_DONE, not INQUEUE */
                for (int i = 1; i < wo.qn; i++) wo.q[i - 1] = wo.q[i];
                wo.qn--; wo.qpos = 0;
                wo_callback(0x3BD, (u32)h);                  /* WOM_DONE */
            }
        }
    } else if (wo.open && !wo.pcm_ok) {
        /* no PCM output: complete buffers in real time so programs keep going */
        static u32 last;
        u32 now = api->ms();
        if (wo.qn && now - last >= 20) {
            last = now;
            WAVEHDR *h = wo.q[0];
            u32 bytes = (u32)(wo.rate * wo.ch * (wo.bits / 8)) / 50;
            wo.qpos += bytes;
            wo.played_bytes += bytes;
            if (wo.qpos >= h->len) {
                h->flags = (h->flags | 1) & ~0x10u;
                for (int i = 1; i < wo.qn; i++) wo.q[i - 1] = wo.q[i];
                wo.qn--; wo.qpos = 0;
                wo_callback(0x3BD, (u32)h);
            }
        }
    }
    if (snd.active && !wo.open && api->audio_write) {
        int guard = 0;
        while (snd.pos < snd.frames && guard++ < 8) {
            if (api->audio_buffered_ms && api->audio_buffered_ms() > 150) break;
            u32 n = snd.frames - snd.pos; if (n > 2048) n = 2048;
            int w = api->audio_write(snd.pcm + snd.pos * (u32)snd.ch, (int)n);
            if (w <= 0) break;
            snd.pos += (u32)w;
        }
        if (snd.pos >= snd.frames) { snd.active = 0; }
    }
    wo.in_pump = 0;
}
void wl_audio_reset(void)
{
    if ((wo.open && wo.pcm_ok) || snd.pcm) { if (api->audio_close) api->audio_close(); }
    if (snd.pcm) api->free(snd.pcm);
    memset(&wo, 0, sizeof wo);
    memset(&snd, 0, sizeof snd);
}
A(m_waveOutGetNumDevs)(void) { return 1; }
A(m_waveOutGetDevCapsA)(u32 id, u8 *c, u32 n)
{
    (void)id;
    if (!c || n < 52) return 11;
    memset(c, 0, n);
    *(u16 *)c = 1; *(u16 *)(c + 2) = 1; *(u32 *)(c + 4) = 0x100;
    wl_strcpy((char *)c + 8, "PicoOS Audio");
    *(u32 *)(c + 40) = 0xFFF; *(u16 *)(c + 44) = 2; *(u32 *)(c + 48) = 0x2C;
    return 0;
}
A(m_waveOutGetDevCapsW)(u32 id, u8 *c, u32 n)
{
    (void)id;
    if (!c || n < 84) return 11;
    memset(c, 0, n);
    *(u16 *)c = 1; *(u16 *)(c + 2) = 1; *(u32 *)(c + 4) = 0x100;
    wl_a2w("PicoOS Audio", -1, (WCHAR *)(c + 8), 32);
    *(u32 *)(c + 72) = 0xFFF; *(u16 *)(c + 76) = 2; *(u32 *)(c + 80) = 0x2C;
    return 0;
}
A(m_waveOutOpen)(u32 *ph, u32 id, const u16 *fmt, u32 cb, u32 inst, u32 flags)
{
    (void)id;
    if (!fmt || fmt[0] != 1) return 32;                      /* WAVERR_BADFORMAT: PCM only */
    int ch = fmt[1], rate = (int)*(const u32 *)(fmt + 2), bits = fmt[7];
    if (ch < 1 || ch > 2 || (bits != 8 && bits != 16)) return 32;
    if (flags & 1) return 0;                                 /* WAVE_FORMAT_QUERY */
    if (wo.open) return 4;                                   /* MMSYSERR_ALLOCATED */
    memset(&wo, 0, sizeof wo);
    wo.open = 1; wo.ch = ch; wo.bits = bits; wo.rate = rate; wo.cb = cb; wo.inst = inst; wo.flags = flags;
    if (snd.active) { snd.active = 0; if (api->audio_close) api->audio_close(); }
    wo.pcm_ok = api->audio_open && api->audio_open(rate, ch) >= 0;
    wo.handle = 0x7A00;
    if (ph) *ph = wo.handle;
    wo_callback(0x3BB, 0);                                   /* WOM_OPEN */
    return 0;
}
A(m_waveOutClose)(u32 h)
{
    (void)h;
    if (!wo.open) return 5;
    if (wo.pcm_ok && api->audio_close) api->audio_close();
    wo.open = 0;
    wo_callback(0x3BC, 0);                                   /* WOM_CLOSE */
    return 0;
}
A(m_waveOutPrepareHeader)(u32 h, WAVEHDR *w, u32 n) { (void)h; (void)n; w->flags |= 2; w->flags &= ~1u; return 0; }
A(m_waveOutUnprepareHeader)(u32 h, WAVEHDR *w, u32 n) { (void)h; (void)n; if (w->flags & 0x10) return 33; w->flags &= ~2u; return 0; }
A(m_waveOutWrite)(u32 h, WAVEHDR *w, u32 n)
{
    (void)h; (void)n;
    if (!wo.open) return 5;
    if (wo.qn >= 64) return 11;
    w->flags = (w->flags & ~1u) | 0x10;
    wo.q[wo.qn++] = w;
    wl_audio_pump();
    return 0;
}
A(m_waveOutReset)(u32 h)
{
    (void)h;
    while (wo.qn) {
        WAVEHDR *w = wo.q[0];
        w->flags = (w->flags | 1) & ~0x10u;
        for (int i = 1; i < wo.qn; i++) wo.q[i - 1] = wo.q[i];
        wo.qn--;
        wo_callback(0x3BD, (u32)w);
    }
    wo.qpos = 0;
    return 0;
}
A(m_waveOutPause)(u32 h) { (void)h; wo.paused = 1; if (wo.pcm_ok && api->audio_pause) api->audio_pause(1); return 0; }
A(m_waveOutRestart)(u32 h) { (void)h; wo.paused = 0; if (wo.pcm_ok && api->audio_pause) api->audio_pause(0); return 0; }
A(m_waveOutGetPosition)(u32 h, u32 *mmt, u32 n)
{
    (void)h; (void)n;
    u32 bytes = wo.played_bytes;
    if (wo.pcm_ok && api->audio_buffered_ms) { u32 b = (u32)api->audio_buffered_ms() * (u32)wo.rate / 1000 * (u32)(wo.ch * wo.bits / 8); bytes = bytes > b ? bytes - b : 0; }
    u32 bps = (u32)(wo.ch * wo.bits / 8);
    if (mmt[0] == 2) mmt[1] = bps ? bytes / bps : 0;         /* TIME_SAMPLES */
    else if (mmt[0] == 1) mmt[1] = wo.rate ? (u32)((u64)bytes * 1000 / ((u64)wo.rate * bps)) : 0;   /* TIME_MS */
    else { mmt[0] = 4; mmt[1] = bytes; }                     /* TIME_BYTES */
    return 0;
}
A(m_waveOutSetVolume)(u32 h, u32 v) { (void)h; if (api->audio_volume) api->audio_volume((int)((v & 0xFFFF) * 100 / 0xFFFF)); return 0; }
A(m_waveOutGetVolume)(u32 h, u32 *v) { (void)h; if (v) *v = 0xFFFFFFFF; return 0; }
A(m_waveOutBreakLoop)(u32 h) { (void)h; return 0; }
A(m_waveOutGetID)(u32 h, u32 *id) { (void)h; if (id) *id = 0; return 0; }
A(m_waveOutMessage)(u32 h, u32 m, u32 a, u32 b) { (void)h; (void)m; (void)a; (void)b; return 8; }
A(m_waveOutGetErrorTextA)(u32 e, char *b, u32 n) { wl_snprintf(b, n, "Wave output error %u", e); return 0; }

/* PlaySound: PCM .wav files and resources */
static int play_wav(const u8 *w, u32 n)
{
    if (n < 44 || wl_memcmp(w, "RIFF", 4) || wl_memcmp(w + 8, "WAVE", 4)) return 0;
    u32 p = 12, ch = 0, rate = 0, bits = 0;
    const u8 *data = 0; u32 dlen = 0;
    while (p + 8 <= n) {
        u32 cl = *(const u32 *)(w + p + 4);
        if (!wl_memcmp(w + p, "fmt ", 4) && cl >= 16) { if (*(const u16 *)(w + p + 8) != 1) return 0; ch = *(const u16 *)(w + p + 10); rate = *(const u32 *)(w + p + 12); bits = *(const u16 *)(w + p + 22); }
        else if (!wl_memcmp(w + p, "data", 4)) { data = w + p + 8; dlen = cl; if (p + 8 + dlen > n) dlen = n - p - 8; break; }
        p += 8 + cl + (cl & 1);
    }
    if (!data || !ch || ch > 2 || (bits != 8 && bits != 16) || wo.open || !api->audio_open) return 0;
    if (snd.pcm) { api->free(snd.pcm); snd.pcm = 0; }
    u32 frames = dlen / (ch * bits / 8);
    snd.pcm = api->malloc(frames * ch * 2 + 4);
    if (!snd.pcm) return 0;
    for (u32 i = 0; i < frames * ch; i++) snd.pcm[i] = bits == 8 ? (short)((data[i] - 128) << 8) : ((const short *)data)[i];
    if (api->audio_close) api->audio_close();
    if (api->audio_open((int)rate, (int)ch) < 0) { api->free(snd.pcm); snd.pcm = 0; return 0; }
    snd.frames = frames; snd.pos = 0; snd.ch = (int)ch; snd.active = 1;
    wl_audio_pump();
    return 1;
}
static u32 play_sound(const char *name, u32 hmod, u32 flags)
{
    if (!name) { snd.active = 0; return 1; }
    u32 n; const u8 *w = 0; u8 *own = 0;
    if (flags & 0x40004) {                                   /* SND_RESOURCE */
        w = wl_find_resource(hmod, (u32)"WAVE", (u32)name, &n);
    } else if (flags & 4) w = (const u8 *)name, n = 1 << 24; /* SND_MEMORY */
    else if (!(flags & 0x10000)) {                           /* not SND_ALIAS */
        own = wl_load_whole(name, &n);
        if (!own) {
            char tmp[64]; wl_snprintf(tmp, 64, "%s.wav", name);
            own = wl_load_whole(tmp, &n);
        }
        w = own;
    }
    int ok = w ? play_wav(w, (flags & 4) ? *(const u32 *)(w + 4) + 8 : n) : 0;
    wl_free(own);
    if (!ok && !(flags & 2)) api->beep(880, 60);              /* not SND_NODEFAULT */
    if (ok && !(flags & 1)) while (snd.active) wl_sleep(10); /* synchronous */
    return (u32)ok;
}
A(m_PlaySoundA)(const char *n, u32 h, u32 f) { return play_sound(n, h, f); }
A(m_PlaySoundW)(const WCHAR *n, u32 h, u32 f)
{
    if (!n || (u32)n < 0x10000 || (f & 4)) return play_sound((const char *)n, h, f);
    char *a = wl_w2a_dup(n); u32 r = play_sound(a, h, f); wl_free(a); return r;
}
A(m_sndPlaySoundA)(const char *n, u32 f) { return play_sound(n, 0, f & 0xFF); }
A(m_sndPlaySoundW)(const WCHAR *n, u32 f) { return m_PlaySoundW(n, 0, f & 0xFF); }
A(m_timeGetTime)(void) { return api->ms(); }
A(m_timeGetDevCaps)(u32 *tc, u32 n) { (void)n; tc[0] = 1; tc[1] = 1000000; return 0; }
A(m_timeGetSystemTime)(u32 *mmt, u32 n) { (void)n; mmt[0] = 1; mmt[1] = api->ms(); return 0; }
/* timeSetEvent: a WinLite thread calls the callback */
typedef struct { u32 used, id, delay, cb, user, flags; } mmtimer_t;
static mmtimer_t mmt[8];
static u32 WINAPI mmtimer_thread(u32 arg)
{
    mmtimer_t *t = &mmt[arg];
    typedef void (WINAPI *tcb)(u32, u32, u32, u32, u32);
    u32 next = api->ms() + t->delay;
    while (t->used) {
        u32 now = api->ms();
        if ((s32)(now - next) >= 0) {
            if (t->flags & 0x10) wl_set_event(t->cb, 1); else ((tcb)t->cb)(t->id, 0, t->user, 0, 0);
            if (!(t->flags & 1)) { t->used = 0; break; }   /* TIME_ONESHOT */
            next += t->delay;
            if ((s32)(now - next) > 200) next = now + t->delay;
        }
        wl_sleep(1);
    }
    return 0;
}
A(m_timeSetEvent)(u32 delay, u32 res, u32 cb, u32 user, u32 flags)
{
    (void)res;
    for (int i = 0; i < 8; i++) if (!mmt[i].used) {
        mmt[i].used = 1; mmt[i].id = 0x100 + (u32)i; mmt[i].delay = delay ? delay : 1; mmt[i].cb = cb; mmt[i].user = user; mmt[i].flags = flags;
        u32 tid;
        if (!wl_create_thread((u32)mmtimer_thread, (u32)i, 0, &tid)) { mmt[i].used = 0; return 0; }
        return mmt[i].id;
    }
    return 0;
}
A(m_timeKillEvent)(u32 id) { if (id >= 0x100 && id < 0x108) { mmt[id - 0x100].used = 0; return 0; } return 97; }
A(m_joyGetNumDevs)(void) { return 0; }
A(m_joyGetPos)(u32 id, void *p) { (void)id; (void)p; return 167; }      /* JOYERR_UNPLUGGED */
A(m_joyGetPosEx)(u32 id, void *p) { (void)id; (void)p; return 167; }
A(m_joyGetDevCapsA)(u32 id, void *p, u32 n) { (void)id; (void)p; (void)n; return 167; }
A(m_mciSendStringA)(const char *c, char *r, u32 n, u32 h) { (void)c; (void)h; if (r && n) r[0] = 0; return 263; }   /* MCIERR_INVALID_DEVICE_NAME */
A(m_mciSendCommandA)(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return 263; }
A(m_mciGetErrorStringA)(u32 e, char *b, u32 n) { wl_snprintf(b, n, "MCI is not available in WinLite (%u)", e); return 1; }
A(m_midiOutGetNumDevs)(void) { return 0; }
A(m_midiOutOpen)(u32 *h, u32 id, u32 cb, u32 inst, u32 f) { (void)h; (void)id; (void)cb; (void)inst; (void)f; return 2; }   /* MMSYSERR_BADDEVICEID */
A(m_waveInGetNumDevs)(void) { return 0; }
A(m_mixerGetNumDevs)(void) { return 0; }
A(m_auxGetNumDevs)(void) { return 0; }
A(m_mmioOpenA)(char *f, void *i, u32 fl) { (void)f; (void)i; (void)fl; return 0; }

/* ===================================================== shell32 ===== */
static u32 shell_exec(const char *op, const char *file, const char *par)
{
    if (op && *op && wl_stricmp(op, "open") && wl_stricmp(op, "runas") && wl_stricmp(op, "explore")) return 31;
    int e = wl_open_file(file, par);
    if (!e) return 42;
    wl_set_error((u32)e);
    return e == 2 ? 2 : e == 8 ? 8 : 31;
}
A(s_ShellExecuteA)(u32 h, const char *op, const char *file, const char *par, const char *dir, int show)
{
    (void)h; (void)dir; (void)show;
    return shell_exec(op, file, par);
}
A(s_ShellExecuteW)(u32 h, const WCHAR *op, const WCHAR *file, const WCHAR *par, const WCHAR *dir, int show)
{
    (void)h; (void)dir; (void)show;
    char *o = op ? wl_w2a_dup(op) : 0, *f = file ? wl_w2a_dup(file) : 0, *p = par ? wl_w2a_dup(par) : 0;
    u32 r = shell_exec(o, f, p);
    wl_free(o); wl_free(f); wl_free(p);
    return r;
}
/* SHELLEXECUTEINFO: [3] verb, [4] file, [5] parameters, [8] hInstApp, [14] hProcess */
static u32 shell_exec_ex(u32 *sei, int wide)
{
    if (!sei) { wl_set_error(87); return 0; }
    char *o = 0, *f = 0, *p = 0;
    if (wide) { o = sei[3] ? wl_w2a_dup((const WCHAR *)sei[3]) : 0; f = sei[4] ? wl_w2a_dup((const WCHAR *)sei[4]) : 0; p = sei[5] ? wl_w2a_dup((const WCHAR *)sei[5]) : 0; }
    u32 r = shell_exec(wide ? o : (const char *)sei[3], wide ? f : (const char *)sei[4], wide ? p : (const char *)sei[5]);
    if (wide) { wl_free(o); wl_free(f); wl_free(p); }
    sei[8] = r;
    if (sei[0] >= 60 && (sei[1] & 0x40)) sei[14] = r > 32 ? wl_handle_new(HT_PROCESS, 0) : 0;   /* SEE_MASK_NOCLOSEPROCESS */
    return r > 32;
}
A(s_ShellExecuteExA)(u32 *sei) { return shell_exec_ex(sei, 0); }
A(s_ShellExecuteExW)(u32 *sei) { return shell_exec_ex(sei, 1); }
static void folder(char *out)
{
    wl_strcpy(out, "C:\\WinLite");
}
A(s_SHGetFolderPathA)(u32 h, int csidl, u32 tok, u32 f, char *p) { (void)h; (void)csidl; (void)tok; (void)f; folder(p); return 0; }
A(s_SHGetFolderPathW)(u32 h, int csidl, u32 tok, u32 f, WCHAR *p) { (void)h; (void)csidl; (void)tok; (void)f; char b[64]; folder(b); wl_a2w(b, -1, p, 260); return 0; }
A(s_SHGetSpecialFolderPathA)(u32 h, char *p, int csidl, u32 c) { (void)h; (void)csidl; (void)c; folder(p); return 1; }
A(s_SHGetSpecialFolderPathW)(u32 h, WCHAR *p, int csidl, u32 c) { (void)h; (void)csidl; (void)c; char b[64]; folder(b); wl_a2w(b, -1, p, 260); return 1; }
A(s_SHGetKnownFolderPath)(void *id, u32 f, u32 t, WCHAR **out)
{
    (void)id; (void)f; (void)t;
    WCHAR *w = wl_alloc(64 * 2); char b[64]; folder(b); wl_a2w(b, -1, w, 64);
    *out = w;
    return 0;
}
A(s_SHGetFolderLocation)(u32 h, int c, u32 t, u32 r, void **p) { (void)h; (void)c; (void)t; (void)r; *p = 0; return 0x80004005; }
A(s_SHGetPathFromIDListA)(void *l, char *p) { (void)l; folder(p); return 1; }
A(s_SHCreateDirectoryExA)(u32 h, const char *p, void *sa) { (void)h; (void)p; (void)sa; return 0; }
A(s_SHFileOperationA)(void *op) { (void)op; return 0x402; }
A(s_SHBrowseForFolderA)(void *bi) { (void)bi; return 0; }
A(s_SHGetFileInfoA)(const char *p, u32 a, void *i, u32 n, u32 f) { (void)p; (void)a; (void)f; if (i) memset(i, 0, n); return 0; }
A(s_ExtractIconA)(u32 h, const char *f, u32 i) { (void)h; (void)f; (void)i; return 0; }
A(s_DragAcceptFiles)(u32 h, u32 a) { (void)h; (void)a; return 0; }
A(s_DragQueryFileA)(u32 h, u32 i, char *b, u32 n) { (void)h; (void)i; if (b && n) b[0] = 0; return 0; }
A(s_DragFinish)(u32 h) { (void)h; return 0; }
A(s_Shell_NotifyIconA)(u32 m, void *d) { (void)m; (void)d; return 1; }
A(s_ShellAboutA)(u32 h, const char *app, const char *other, u32 icon)
{
    (void)icon;
    char b[300];
    wl_snprintf(b, sizeof b, "%s\n\nWinLite - a small Windows compatibility layer for PicoOS.\n%s", app ? app : "", other ? other : "");
    typedef u32 (WINAPI *mb_t)(u32, const char *, const char *, u32);
    mb_t mb = (mb_t)wl_builtin("user32.dll", "MessageBoxA");
    mb(h, b, "About", 0x40);
    return 1;
}
A(s_CommandLineToArgvW)(const WCHAR *cl, int *argc)
{
    /* one block: pointer array then the strings */
    int n = 0, len = (int)wl_wcslen(cl);
    WCHAR **out = wl_alloc((u32)(40 * 4 + (len + 41) * 2));
    WCHAR *d = (WCHAR *)(out + 40);
    const WCHAR *s = cl;
    while (*s && n < 39) {
        while (*s == ' ' || *s == '\t') s++;
        if (!*s) break;
        out[n++] = d;
        int q = 0;
        while (*s && (q || (*s != ' ' && *s != '\t'))) { if (*s == '"') { q = !q; s++; continue; } *d++ = *s++; }
        *d++ = 0;
    }
    out[n] = 0;
    if (argc) *argc = n;
    return (u32)out;
}
A(s_SHAppBarMessage)(u32 m, void *d) { (void)m; (void)d; return 0; }
A(s_SHChangeNotify)(u32 a, u32 b, void *c, void *d) { (void)a; (void)b; (void)c; (void)d; return 0; }
A(s_SHGetMalloc)(void **p) { *p = 0; return 0x80004001; }
A(s_IsUserAnAdmin)(void) { return 0; }

/* ===================================================== shlwapi ===== */
A(w_PathFileExistsA)(const char *p) { u32 sz; return wl_file_exists(p, &sz); }
A(w_PathFileExistsW)(const WCHAR *p) { char *a = wl_w2a_dup(p); u32 sz; u32 r = (u32)wl_file_exists(a, &sz); wl_free(a); return r; }
A(w_PathFindFileNameA)(const char *p) { const char *r = p; for (const char *s = p; *s; s++) if ((*s == '\\' || *s == '/' || *s == ':') && s[1]) r = s + 1; return (u32)r; }
A(w_PathFindFileNameW)(const WCHAR *p) { const WCHAR *r = p; for (const WCHAR *s = p; *s; s++) if ((*s == '\\' || *s == '/' || *s == ':') && s[1]) r = s + 1; return (u32)r; }
A(w_PathFindExtensionA)(const char *p) { const char *dot = 0, *s = p; for (; *s; s++) { if (*s == '.') dot = s; if (*s == '\\' || *s == '/' || *s == ' ') dot = 0; } return (u32)(dot ? dot : s); }
A(w_PathFindExtensionW)(const WCHAR *p) { const WCHAR *dot = 0, *s = p; for (; *s; s++) { if (*s == '.') dot = s; if (*s == '\\' || *s == '/' || *s == ' ') dot = 0; } return (u32)(dot ? dot : s); }
A(w_PathRemoveFileSpecA)(char *p) { char *b = wl_strrchr(p, '\\'); if (!b) b = wl_strrchr(p, '/'); if (b) { if (b == p || b[-1] == ':') b[1] = 0; else *b = 0; return 1; } if (*p) { *p = 0; return 1; } return 0; }
A(w_PathRemoveFileSpecW)(WCHAR *p) { WCHAR *b = 0; for (WCHAR *s = p; *s; s++) if (*s == '\\' || *s == '/') b = s; if (b) { *b = 0; return 1; } if (*p) { *p = 0; return 1; } return 0; }
A(w_PathAddBackslashA)(char *p) { size_t n = wl_strlen(p); if (n && p[n - 1] != '\\') { p[n] = '\\'; p[n + 1] = 0; n++; } return (u32)(p + n); }
A(w_PathAppendA)(char *p, const char *m) { size_t n = wl_strlen(p); if (n && p[n - 1] != '\\' && *m != '\\') wl_strcat(p, "\\"); while (*m == '\\' && n) m++; wl_strcat(p, m); return 1; }
A(w_PathCombineA)(char *d, const char *a, const char *b)
{
    char t[260];
    if (b && (b[0] == '\\' || (b[0] && b[1] == ':'))) wl_strncpy0(t, b, 260);
    else { wl_strncpy0(t, a ? a : "", 260); if (b && *b) w_PathAppendA(t, b); }
    wl_strcpy(d, t);
    return (u32)d;
}
A(w_PathIsRelativeA)(const char *p) { return !(p[0] == '\\' || (p[0] && p[1] == ':')); }
A(w_PathIsDirectoryA)(const char *p) { (void)p; size_t n = wl_strlen(p); return n <= 3 || p[n - 1] == '\\'; }
A(w_PathRemoveExtensionA)(char *p) { char *e = (char *)w_PathFindExtensionA(p); *e = 0; return 0; }
A(w_PathStripPathA)(char *p) { char *f = (char *)w_PathFindFileNameA(p); if (f != p) wl_memmove(p, f, wl_strlen(f) + 1); return 0; }
A(w_PathRenameExtensionA)(char *p, const char *e) { char *x = (char *)w_PathFindExtensionA(p); wl_strcpy(x, e); return 1; }
A(w_PathQuoteSpacesA)(char *p) { if (wl_strchr(p, ' ')) { size_t n = wl_strlen(p); wl_memmove(p + 1, p, n + 1); p[0] = '"'; p[n + 1] = '"'; p[n + 2] = 0; } return 1; }
A(w_PathUnquoteSpacesA)(char *p) { size_t n = wl_strlen(p); if (n >= 2 && p[0] == '"' && p[n - 1] == '"') { wl_memmove(p, p + 1, n - 2); p[n - 2] = 0; } return 0; }
A(w_StrStrIA)(const char *h, const char *n) { size_t l = wl_strlen(n); for (; *h; h++) if (!wl_strnicmp(h, n, l)) return (u32)h; return 0; }
A(w_StrCmpIA)(const char *a, const char *b) { return (u32)wl_stricmp(a, b); }
A(w_StrCmpNIA)(const char *a, const char *b, int n) { return (u32)wl_strnicmp(a, b, (size_t)n); }
A(w_StrCmpIW)(const WCHAR *a, const WCHAR *b) { for (;; a++, b++) { int x = wl_tolower(*a), y = wl_tolower(*b); if (x != y || !x) return (u32)(x - y); } }
A(w_StrToIntA)(const char *s) { return (u32)wl_strtol(s, 0, 10); }
A(w_StrChrA)(const char *s, u32 c) { return (u32)wl_strchr(s, (int)c); }
A(w_StrRChrA)(const char *s, const char *e, u32 c) { (void)e; return (u32)wl_strrchr(s, (int)c); }
A(w_StrDupA)(const char *s) { return (u32)wl_strdup(s); }
static int __attribute__((cdecl)) w_wnsprintfA(char *b, int n, const char *f, ...)
{
    __builtin_va_list ap; __builtin_va_start(ap, f);
    int r = wl_vsnprintf(b, (size_t)n, f, (char *)ap);
    __builtin_va_end(ap);
    return r;
}
A(w_wvnsprintfA)(char *b, int n, const char *f, char *ap) { return (u32)wl_vsnprintf(b, (size_t)n, f, ap); }
A(w_SHDeleteKeyA)(u32 h, const char *s) { return a_RegDeleteKeyA(h, s); }
A(w_SHGetValueA)(u32 h, const char *s, const char *v, u32 *t, void *d, u32 *n) { return a_RegGetValueA(h, s, v, 0, t, d, n); }
A(w_SHSetValueA)(u32 h, const char *s, const char *v, u32 t, const void *d, u32 n)
{
    u32 k; if (open_key(h, s, &k, 1)) return 2;
    u32 r = a_RegSetValueExA(k, v, 0, t, d, n);
    a_RegCloseKey(k);
    return r;
}

/* =================================================== ole32/oleaut32 ===== */
A(o_CoInitialize)(void *r) { (void)r; return 0; }
A(o_CoInitializeEx)(void *r, u32 f) { (void)r; (void)f; return 0; }
A(o_CoUninitialize)(void) { return 0; }
static u32 com_create_file_dialog(const void *clsid, const void *iid, void **out);
/* CLSID_GlobalOptions / IGlobalOptions: programs switch off COM's own
 * exception catching with it (Chromium CHECKs that this works) */
static u32 go_vals[8];
A(go_QueryInterface)(void *t, const u8 *iid, void **out)
{
    static const u8 unk[16] = { 0,0,0,0, 0,0, 0,0, 0xC0,0,0,0,0,0,0,0x46 };
    static const u8 igo[16] = { 0x5B,0x01,0,0, 0,0, 0,0, 0xC0,0,0,0,0,0,0,0x46 };
    if (!out) return 0x80004003;
    if (iid && (!wl_memcmp(iid, unk, 16) || !wl_memcmp(iid, igo, 16))) { *out = t; return 0; }
    *out = 0; return 0x80004002;
}
A(go_AddRef)(void *t) { (void)t; return 1; }
A(go_Release)(void *t) { (void)t; return 1; }
A(go_Set)(void *t, u32 prop, u32 v) { (void)t; if (prop < 8) go_vals[prop] = v; return 0; }
A(go_Query)(void *t, u32 prop, u32 *v) { (void)t; if (!v) return 0x80004003; *v = prop < 8 ? go_vals[prop] : 0; return 0; }
static const void *go_vt[5] = { (void *)go_QueryInterface, (void *)go_AddRef, (void *)go_Release, (void *)go_Set, (void *)go_Query };
static const void *go_obj = go_vt;

A(o_CoCreateInstance)(void *c, void *o, u32 ctx, void *i, void **out)
{
    (void)o; (void)ctx;
    if (!out) return 0x80070057;
    *out = 0;
    static const u8 clsid_go[16] = { 0x4B,0x03,0,0, 0,0, 0,0, 0xC0,0,0,0,0,0,0,0x46 };
    if (c && !wl_memcmp(c, clsid_go, 16)) return go_QueryInterface((void *)&go_obj, i, out);
    return com_create_file_dialog(c, i, out);
}
A(o_CoTaskMemAlloc)(u32 n) { return (u32)wl_alloc(n ? n : 1); }
A(o_CoTaskMemRealloc)(void *p, u32 n) { return (u32)wl_realloc(p, n); }
A(o_CoTaskMemFree)(void *p) { wl_free(p); return 0; }
A(o_CoCreateGuid)(u8 *g) { for (int i = 0; i < 16; i++) g[i] = (u8)api->rand(); g[7] = (u8)((g[7] & 0x0F) | 0x40); g[8] = (u8)((g[8] & 0x3F) | 0x80); return 0; }
A(o_StringFromGUID2)(const u8 *g, WCHAR *out, int n)
{
    char b[40];
    wl_snprintf(b, 40, "{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", *(const u32 *)g, *(const u16 *)(g + 4), *(const u16 *)(g + 6),
                g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
    if (n < 39) return 0;
    return (u32)wl_a2w(b, -1, out, n);
}
A(o_CLSIDFromString)(const WCHAR *s, u8 *g) { (void)s; memset(g, 0, 16); return 0x800401F3; }
A(o_CoGetMalloc)(u32 c, void **p) { (void)c; *p = 0; return 0x80004001; }
A(o_PropVariantClear)(void *p) { if (p) memset(p, 0, 16); return 0; }
A(o_CoRegisterClassObject)(void *a, void *b, u32 c, u32 d, u32 *e) { (void)a; (void)b; (void)c; (void)d; if (e) *e = 1; return 0; }
A(o_RegisterDragDrop)(u32 h, void *t) { (void)h; (void)t; return 0; }
A(o_RevokeDragDrop)(u32 h) { (void)h; return 0; }
A(o_OleInitialize)(void *r) { (void)r; return 0; }
static WCHAR *bstr_alloc(const WCHAR *s, u32 chars)
{
    u32 *b = wl_alloc(4 + chars * 2 + 2);
    b[0] = chars * 2;
    WCHAR *w = (WCHAR *)(b + 1);
    if (s) memcpy(w, s, chars * 2);
    w[chars] = 0;
    return w;
}
A(o_SysAllocString)(const WCHAR *s) { return s ? (u32)bstr_alloc(s, (u32)wl_wcslen(s)) : 0; }
A(o_SysAllocStringLen)(const WCHAR *s, u32 n) { return (u32)bstr_alloc(s, n); }
A(o_SysAllocStringByteLen)(const char *s, u32 n) { u32 *b = wl_alloc(4 + n + 2); b[0] = n; if (s) memcpy(b + 1, s, n); return (u32)(b + 1); }
A(o_SysFreeString)(WCHAR *s) { if (s) wl_free((u32 *)s - 1); return 0; }
A(o_SysStringLen)(const WCHAR *s) { return s ? ((const u32 *)s)[-1] / 2 : 0; }
A(o_SysStringByteLen)(const WCHAR *s) { return s ? ((const u32 *)s)[-1] : 0; }
A(o_SysReAllocString)(WCHAR **p, const WCHAR *s) { WCHAR *n = (WCHAR *)o_SysAllocString(s); o_SysFreeString(*p); *p = n; return 1; }
A(o_VariantInit)(u16 *v) { memset(v, 0, 16); return 0; }
A(o_VariantClear)(u16 *v) { if (v[0] == 8) o_SysFreeString(*(WCHAR **)(v + 4)); memset(v, 0, 16); return 0; }

/* ===================================================== comctl32 ===== */
A(c_InitCommonControls)(void) { return 0; }
A(c_InitCommonControlsEx)(void *p) { (void)p; return 1; }
/* image lists: images kept as 0xAARRGGBB (alpha 0 = transparent) in one strip */
typedef struct { int used, cx, cy, n, cap; u32 *px; } il_t;
#define NIL 64
static il_t ils[NIL];
void wl_misc_reset(void) { memset(ils, 0, sizeof ils); memset(mmt, 0, sizeof mmt); }
static il_t *il_of(u32 h) { u32 i = h - 0x7D00; return i < NIL && ils[i].used ? &ils[i] : 0; }
static int il_grow(il_t *l, int more)
{
    if (l->n + more <= l->cap) return 1;
    int nc = l->cap ? l->cap * 2 : 8; while (nc < l->n + more) nc *= 2;
    u32 *np = wl_alloc((u32)nc * (u32)l->cx * (u32)l->cy * 4);
    if (!np) return 0;
    if (l->px) { memcpy(np, l->px, (u32)l->n * (u32)l->cx * (u32)l->cy * 4); wl_free(l->px); }
    l->px = np; l->cap = nc;
    return 1;
}
/* mode 0: bitmap's own alpha (32 bpp) or opaque; 1: colour key; 2: mask bitmap */
static int il_add(il_t *l, u32 hbm, int mode, u32 key, u32 hmask)
{
    int w, h, st, bpp;
    const u32 *p = wl_bitmap_pixels(hbm, &w, &h, &st, &bpp);
    if (!p || w <= 0 || h <= 0) return -1;
    int cnt = w / l->cx; if (cnt < 1) cnt = 1;
    if (!il_grow(l, cnt)) return -1;
    int mw = 0, mh = 0, mst = 0, mbpp = 0;
    const u32 *mp = mode == 2 && hmask ? wl_bitmap_pixels(hmask, &mw, &mh, &mst, &mbpp) : 0;
    int alpha = 0;
    if (bpp == 32) for (int y = 0; y < h && !alpha; y++) for (int x = 0; x < w; x++) if (p[y * st + x] >> 24) { alpha = 1; break; }
    if (mode == 1 && key == 0xFF000000u) key = p[0] & 0xFFFFFF;                 /* CLR_DEFAULT: top-left pixel */
    else if (mode == 1) key = ((key & 0xFF) << 16) | (key & 0xFF00) | ((key >> 16) & 0xFF);   /* COLORREF -> RGB */
    int first = l->n;
    for (int k = 0; k < cnt; k++) {
        u32 *d = l->px + (u32)(l->n + k) * (u32)l->cx * (u32)l->cy;
        for (int y = 0; y < l->cy; y++) for (int x = 0; x < l->cx; x++) {
            int sx = k * l->cx + x;
            u32 v = 0;
            if (sx < w && y < h) {
                u32 c = p[y * st + sx];
                int op = 1;
                if (alpha) op = (c >> 24) >= 0x80;
                else if (mode == 1) op = (c & 0xFFFFFF) != key;
                else if (mp && sx < mw && y < mh) op = (mp[y * mst + sx] & 0xFFFFFF) == 0;   /* mask: black = opaque */
                v = op ? (0xFF000000u | (c & 0xFFFFFF)) : 0;
            }
            d[y * l->cx + x] = v;
        }
    }
    l->n += cnt;
    return first;
}
int wl_il_has(u32 h, int i)
{
    il_t *l = il_of(h);
    if (!l || i < 0 || i >= l->n) return 0;
    const u32 *p = l->px + (u32)i * (u32)l->cx * (u32)l->cy;
    for (int k = 0; k < l->cx * l->cy; k++) if (p[k] >> 24) return 1;
    return 0;
}
int wl_il_info(u32 h, int *cx, int *cy) { il_t *l = il_of(h); if (!l) return -1; *cx = l->cx; *cy = l->cy; return l->n; }
int wl_il_draw(u32 h, int i, wl_surf_t *s, const RECT *c, int x, int y, int disabled)
{
    il_t *l = il_of(h);
    if (!l || i < 0 || i >= l->n) return 0;
    const u32 *src = l->px + (u32)i * (u32)l->cx * (u32)l->cy;
    int any = 0;
    for (int yy = 0; yy < l->cy; yy++) {
        int ty = y + yy; if (ty < c->top || ty >= c->bottom || ty < 0 || ty >= s->h) continue;
        for (int xx = 0; xx < l->cx; xx++) {
            int tx = x + xx; if (tx < c->left || tx >= c->right || tx < 0 || tx >= s->w) continue;
            u32 v = src[yy * l->cx + xx];
            if (!(v >> 24)) continue;
            v &= 0xFFFFFF;
            if (disabled) { u32 g = (((v >> 16) & 0xFF) + ((v >> 8) & 0xFF) + (v & 0xFF)) / 3; g = 0x80 + g / 2; v = (g << 16) | (g << 8) | g; }
            s->pix[ty * s->stride + tx] = v; any = 1;
        }
    }
    return any || 1;
}
A(c_ImageList_Create)(int cx, int cy, u32 f, int n, int g)
{
    (void)f; (void)n; (void)g;
    if (cx <= 0 || cy <= 0 || cx > 256 || cy > 256) return 0;
    for (int i = 1; i < NIL; i++) if (!ils[i].used) { memset(&ils[i], 0, sizeof ils[i]); ils[i].used = 1; ils[i].cx = cx; ils[i].cy = cy; return 0x7D00 + (u32)i; }
    return 0;
}
A(c_ImageList_Destroy)(u32 h) { il_t *l = il_of(h); if (!l) return 0; wl_free(l->px); memset(l, 0, sizeof *l); return 1; }
A(c_ImageList_Add)(u32 h, u32 a, u32 b) { il_t *l = il_of(h); return l ? (u32)il_add(l, a, b ? 2 : 0, 0, b) : (u32)-1; }
A(c_ImageList_AddMasked)(u32 h, u32 a, u32 c) { il_t *l = il_of(h); return l ? (u32)il_add(l, a, 1, c, 0) : (u32)-1; }
/* icons are not drawn yet: an empty slot keeps the indexes right */
A(c_ImageList_ReplaceIcon)(u32 h, int i, u32 ic)
{
    (void)ic;
    il_t *l = il_of(h);
    if (!l) return (u32)-1;
    if (i >= 0 && i < l->n) { memset(l->px + (u32)i * (u32)l->cx * (u32)l->cy, 0, (u32)l->cx * (u32)l->cy * 4); return (u32)i; }
    if (!il_grow(l, 1)) return (u32)-1;
    memset(l->px + (u32)l->n * (u32)l->cx * (u32)l->cy, 0, (u32)l->cx * (u32)l->cy * 4);
    return (u32)l->n++;
}
A(c_ImageList_Draw)(u32 h, int i, u32 dc, int x, int y, u32 f)
{
    (void)f;
    wl_surf_t s; int ox, oy; RECT c;
    if (!wl_gdi_surface_of_dc(dc, &s, &ox, &oy, &c)) return 0;
    wl_il_draw(h, i, &s, &c, x + ox, y + oy, 0);
    wl_ui_dirty();
    return 1;
}
A(c_ImageList_GetImageCount)(u32 h) { il_t *l = il_of(h); return l ? (u32)l->n : 0; }
A(c_ImageList_SetBkColor)(u32 h, u32 c) { (void)h; (void)c; return 0xFFFFFFFF; }
A(c_ImageList_GetIconSize)(u32 h, int *cx, int *cy) { il_t *l = il_of(h); if (!l) return 0; if (cx) *cx = l->cx; if (cy) *cy = l->cy; return 1; }
A(c_ImageList_DrawEx)(u32 h, int i, u32 dc, int x, int y, int dx, int dy, u32 bk, u32 fg, u32 f) { (void)dx; (void)dy; (void)bk; (void)fg; return c_ImageList_Draw(h, i, dc, x, y, f); }
A(c_ImageList_Remove)(u32 h, int i)
{
    il_t *l = il_of(h);
    if (!l) return 0;
    if (i < 0) { l->n = 0; return 1; }
    if (i >= l->n) return 0;
    u32 sz = (u32)l->cx * (u32)l->cy;
    for (int k = i; k < l->n - 1; k++) memcpy(l->px + (u32)k * sz, l->px + (u32)(k + 1) * sz, sz * 4);
    l->n--;
    return 1;
}
A(c_ImageList_SetImageCount)(u32 h, u32 n)
{
    il_t *l = il_of(h);
    if (!l) return 0;
    if ((int)n > l->n) { if (!il_grow(l, (int)n - l->n)) return 0; memset(l->px + (u32)l->n * (u32)l->cx * (u32)l->cy, 0, ((u32)n - (u32)l->n) * (u32)l->cx * (u32)l->cy * 4); }
    l->n = (int)n;
    return 1;
}
A(c_PropertySheetA)(void *p) { (void)p; return (u32)-1; }
A(c_CreateToolbarEx)(u32 h, u32 s, u32 id, int n, u32 hi, u32 bid, void *b, int nb, int dx, int dy, int bx, int by, u32 sz)
{
    (void)n; (void)hi; (void)bid; (void)bx; (void)by; (void)sz;
    typedef u32 (WINAPI *cw_t)(u32, const char *, const char *, u32, int, int, int, int, u32, u32, u32, u32);
    typedef u32 (WINAPI *sm_t)(u32, u32, u32, u32);
    cw_t cw = (cw_t)wl_builtin("user32.dll", "CreateWindowExA");
    sm_t sm = (sm_t)wl_builtin("user32.dll", "SendMessageA");
    u32 tb = cw(0, "ToolbarWindow32", 0, s | 0x40000000, 0, 0, 100, 30, h, id, 0, 0);
    if (!tb) return 0;
    sm(tb, 0x41E, 20, 0);                                    /* TB_BUTTONSTRUCTSIZE */
    if (dx > 0 && dy > 0) sm(tb, 0x41F, 0, MKLONG(dx, dy));  /* TB_SETBUTTONSIZE */
    if (b && nb > 0) sm(tb, 0x414, (u32)nb, (u32)b);         /* TB_ADDBUTTONSA */
    sm(tb, 0x421, 0, 0);                                     /* TB_AUTOSIZE */
    return tb;
}
A(c_CreateStatusWindowA)(u32 style, const char *t, u32 parent, u32 id)
{
    typedef u32 (WINAPI *cw_t)(u32, const char *, const char *, u32, int, int, int, int, u32, u32, u32, u32);
    cw_t cw = (cw_t)wl_builtin("user32.dll", "CreateWindowExA");
    return cw(0, "msctls_statusbar32", t, style | 0x40000000, 0, 0, 0, 0, parent, id, 0, 0);
}
A(c_DestroyPropertySheetPage)(u32 h) { (void)h; return 1; }
A(c_DPA_Create)(int n) { (void)n; return 0; }
A(c_TaskDialogIndirect)(void *c, int *b, int *r, int *v) { (void)c; if (b) *b = 1; if (r) *r = 0; if (v) *v = 0; return 0x80004001; }

/* ===================================================== comdlg32 ===== */
typedef u32 (WINAPI *dbip_t)(u32, const u8 *, u32, u32, u32);
typedef u32 (WINAPI *sdim_t)(u32, int, UINT, WPARAM, LPARAM);
typedef u32 (WINAPI *gdit_t)(u32, int, char *, int);
typedef u32 (WINAPI *sdit_t)(u32, int, const char *);
typedef u32 (WINAPI *ed_t)(u32, u32);
typedef u32 (WINAPI *swt_t)(u32, const char *);
static struct { u32 *ofn; int save; char pattern[64]; char result[260]; } fd;
static void fd_fill(u32 dlg)
{
    sdim_t sd = (sdim_t)wl_builtin("user32.dll", "SendDlgItemMessageA");
    sd(dlg, 101, 0x184, 0, 0);
    int cur = 0; char name[32]; u32 size;
    char pats[64]; wl_strcpy(pats, fd.pattern);
    while (wl_dir_entry(&cur, "*", name, &size)) {
        int ok = 0;
        char *p = pats;
        while (*p && !ok) {
            char one[32]; int n = 0;
            while (*p && *p != ';' && n < 31) one[n++] = *p++;
            one[n] = 0;
            if (*p == ';') p++;
            while (one[0] == ' ') wl_memmove(one, one + 1, wl_strlen(one));
            if (wl_wildmatch(one, name)) ok = 1;
        }
        if (ok) sd(dlg, 101, 0x180, 0, (LPARAM)name);
    }
}
static LRESULT WINAPI fd_proc(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    (void)lp;
    sdim_t sd = (sdim_t)wl_builtin("user32.dll", "SendDlgItemMessageA");
    gdit_t gt = (gdit_t)wl_builtin("user32.dll", "GetDlgItemTextA");
    sdit_t st = (sdit_t)wl_builtin("user32.dll", "SetDlgItemTextA");
    ed_t ed = (ed_t)wl_builtin("user32.dll", "EndDialog");
    if (m == 0x110) {
        fd_fill(h);
        const char *init = (const char *)fd.ofn[7];
        if (init && *init) { const char *b = wl_strrchr(init, '\\'); st(h, 100, b ? b + 1 : init); }
        return 1;
    }
    if (m == 0x111) {
        int id = (int)(wp & 0xFFFF), code = (int)(wp >> 16);
        if (id == 101 && (code == 1 || code == 2)) {
            int sel = (int)sd(h, 101, 0x188, 0, 0);
            if (sel >= 0) { char b[64]; sd(h, 101, 0x189, (WPARAM)sel, (LPARAM)b); st(h, 100, b); }
            if (code == 2) m = 0x111, wp = 1;
            else return 1;
            id = 1;
        }
        if (id == 1) {
            char b[200]; gt(h, 100, b, 200);
            if (!b[0]) return 1;
            const char *def = (const char *)fd.ofn[15];
            if (def && *def && !wl_strchr(b, '.')) { wl_strcat(b, "."); wl_strcat(b, def); }
            u32 sz;
            if (!fd.save && (fd.ofn[13] & 0x1000) && !wl_file_exists(b, &sz)) { api->beep(400, 60); return 1; }   /* OFN_FILEMUSTEXIST */
            if (b[0] == '\\' || b[0] == '/' || (b[0] && b[1] == ':')) wl_strncpy0(fd.result, b, sizeof fd.result);
            else {                                          /* relative: the folder the list shows */
                typedef u32 (WINAPI *gcd_t)(u32, char *);
                gcd_t gcd = (gcd_t)wl_builtin("kernel32.dll", "GetCurrentDirectoryA");
                char d[200] = "C:\\";
                if (gcd) gcd(sizeof d, d);
                int dl = (int)wl_strlen(d);
                wl_snprintf(fd.result, sizeof fd.result, dl && d[dl - 1] == '\\' ? "%s%s" : "%s\\%s", d, b);
            }
            ed(h, 1);
            return 1;
        }
        if (id == 2) { ed(h, 0); return 1; }
    }
    return 0;
}
static u32 file_dialog(u32 *ofn, int save, int wide)
{
    fd.ofn = ofn; fd.save = save; fd.result[0] = 0;
    /* the filter's current pattern */
    wl_strcpy(fd.pattern, "*");
    if (ofn[3]) {
        int idx = ofn[6] ? (int)ofn[6] : 1;
        char flt[512]; int k = 0;
        if (wide) { const WCHAR *w = (const WCHAR *)ofn[3]; while (k < 510 && (w[0] || w[1])) flt[k++] = (char)*w++; flt[k++] = 0; flt[k] = 0; }
        else { const char *a = (const char *)ofn[3]; while (k < 510 && (a[0] || a[1])) flt[k++] = *a++; flt[k++] = 0; flt[k] = 0; }
        const char *p = flt;
        for (int i = 1; *p; i++) {
            const char *desc = p; p += wl_strlen(p) + 1;
            const char *pat = p; p += wl_strlen(p) + 1;
            (void)desc;
            if (i == idx) { wl_strncpy0(fd.pattern, pat, 64); break; }
        }
    }
    char title[64];
    if (ofn[12]) { if (wide) wl_w2a((const WCHAR *)ofn[12], -1, title, 64); else wl_strncpy0(title, (const char *)ofn[12], 64); title[63] = 0; }
    else wl_strcpy(title, save ? "Save As" : "Open");
    u32 saved7 = ofn[7];
    char init[64] = "";
    if (wide && ofn[7]) { wl_w2a((const WCHAR *)ofn[7], -1, init, 64); init[63] = 0; ofn[7] = (u32)init; }
    /* DLGTEMPLATE: 260 x 170 du */
    u16 *t = wl_alloc(4096), *p = t;
    *(u32 *)p = 0x80000000u | 0x00C00000u | 0x00080000u | 0x80 | 0x10000000u; p += 2; *(u32 *)p = 0; p += 2;
    *p++ = 5; *p++ = 0; *p++ = 0; *p++ = 220; *p++ = 150; *p++ = 0; *p++ = 0;
    p += wl_a2w(title, -1, p, 64);
    #define ITEM(style, x, y, w, h, id, cls, txt) do { p = (u16 *)(((u32)p + 3) & ~3u); \
        *(u32 *)p = (style) | 0x40000000u | 0x10000000u; p += 2; *(u32 *)p = 0; p += 2; \
        *p++ = (x); *p++ = (y); *p++ = (w); *p++ = (h); *p++ = (id); *p++ = 0xFFFF; *p++ = (cls); \
        p += wl_a2w(txt, -1, p, 64); *p++ = 0; } while (0)
    ITEM(0, 8, 6, 60, 10, 0xFFFF, 0x82, "File name:");
    ITEM(0x00800000u | 0x10000 | 0x80, 8, 18, 204, 12, 100, 0x81, "");
    ITEM(0x00800000u | 0x10000 | 1 | 0x00200000u, 8, 36, 204, 80, 101, 0x83, "");
    ITEM(0x10000 | 1, 100, 124, 52, 16, 1, 0x80, save ? "Save" : "Open");
    ITEM(0x10000, 160, 124, 52, 16, 2, 0x80, "Cancel");
    #undef ITEM
    dbip_t db = (dbip_t)wl_builtin("user32.dll", "DialogBoxIndirectParamA");
    u32 r = db(0, (const u8 *)t, ofn[1], (u32)fd_proc, 0);
    wl_free(t);
    ofn[7] = saved7;
    if (r != 1 || !fd.result[0]) return 0;
    u32 max = ofn[8];
    if (wide) wl_a2w(fd.result, -1, (WCHAR *)ofn[7], (int)max);
    else wl_strncpy0((char *)ofn[7], fd.result, max);
    u16 off = 3, ext = 0;
    const char *dot = wl_strrchr(fd.result, '.');
    if (dot) ext = (u16)(dot - fd.result + 1);
    ((u16 *)&ofn[14])[0] = off; ((u16 *)&ofn[14])[1] = ext;
    if (ofn[9] && ofn[10]) { if (wide) wl_a2w(fd.result + 3, -1, (WCHAR *)ofn[9], (int)ofn[10]); else wl_strncpy0((char *)ofn[9], fd.result + 3, ofn[10]); }
    return 1;
}

/* ------------------------------------------------ IFileDialog (Vista) -- */
/* CLSID_FileOpenDialog / CLSID_FileSaveDialog: what newer programs
 * (Notepad++, Paint.NET...) use instead of GetOpenFileName.  The COM
 * object keeps the settings and Show() runs WinLite's own file dialog. */
#define HR_OK 0u
#define HR_NOINTERFACE 0x80004002u
#define HR_NOTIMPL 0x80004001u
#define HR_FAIL 0x80004005u
static const u8 G_IUnknown[16]     = {0,0,0,0, 0,0, 0,0, 0xC0,0,0,0,0,0,0,0x46};
static const u8 G_IModalWindow[16] = {0x57,0x16,0xdb,0xb4, 0xd7,0x70, 0x5e,0x48, 0x8e,0x3e,0x6f,0xcb,0x5a,0x5c,0x18,0x02};
static const u8 G_IFileDialog[16]  = {0x36,0x51,0xf8,0x42, 0x7e,0xdb, 0x9c,0x43, 0x85,0xf1,0xe4,0x07,0x5d,0x13,0x5f,0xc8};
static const u8 G_IFileOpen[16]    = {0x88,0x72,0x7c,0xd5, 0xad,0xd4, 0x68,0x47, 0xbe,0x02,0x9d,0x96,0x95,0x32,0xd9,0x60};
static const u8 G_IFileSave[16]    = {0x23,0xcd,0xbc,0x84, 0xde,0x5f, 0xdb,0x4c, 0xae,0xa4,0xaf,0x64,0xb8,0x3d,0x78,0xab};
static const u8 G_ICustomize[16]   = {0x1a,0xd2,0xfd,0xe6, 0x3f,0x16, 0x75,0x49, 0x9c,0x8c,0xa6,0x9f,0x1b,0xa3,0x70,0x34};
static const u8 G_IShellItem[16]   = {0x1e,0x6d,0x82,0x43, 0x18,0xe7, 0xee,0x42, 0xbc,0x55,0xa1,0xe2,0x61,0xc3,0x7b,0xfe};
static const u8 G_ClsOpen[16]      = {0x9c,0x5a,0x1c,0xdc, 0x8a,0xe8, 0xde,0x4d, 0xa5,0xa1,0x60,0xf8,0x2a,0x20,0xae,0xf7};
static const u8 G_ClsSave[16]      = {0xf3,0xe2,0xb4,0xc0, 0x21,0xba, 0x73,0x47, 0x8d,0xba,0x33,0x5e,0xc9,0x46,0xeb,0x8b};
static int guid_eq(const void *a, const u8 *b) { if (!a) return 0; const u8 *x = a; for (int i = 0; i < 16; i++) if (x[i] != b[i]) return 0; return 1; }

/* stdcall stubs by argument count (the interface pointer counts) */
static u32 WINAPI cs_ok1(u32 a) { (void)a; return 0; }
static u32 WINAPI cs_ok2(u32 a, u32 b) { (void)a; (void)b; return 0; }
static u32 WINAPI cs_ok3(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; return 0; }
static u32 WINAPI cs_ok4(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return 0; }
static u32 WINAPI cs_ni2(u32 a, u32 b) { (void)a; (void)b; return HR_NOTIMPL; }
static u32 WINAPI cs_ni3(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; return HR_NOTIMPL; }
static u32 WINAPI cs_ni4(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return HR_NOTIMPL; }
static u32 WINAPI cs_ni5(u32 a, u32 b, u32 c, u32 d, u32 e) { (void)a; (void)b; (void)c; (void)d; (void)e; return HR_NOTIMPL; }
static u32 WINAPI cs_out0_3(u32 a, u32 b, u32 *c) { (void)a; (void)b; if (c) *c = 0; return 0; }   /* (this, x, T *out) -> 0 */
static u32 WINAPI cs_out0_4(u32 a, u32 b, u32 c, u32 *d) { (void)a; (void)b; (void)c; if (d) *d = 0; return 0; }

static WCHAR *com_wdup(const char *s)
{
    WCHAR *w = (WCHAR *)o_CoTaskMemAlloc((u32)(wl_strlen(s) + 1) * 2);
    if (w) wl_a2w(s, -1, w, (int)wl_strlen(s) + 1);
    return w;
}

/* IShellItem: a file system path */
typedef struct { const void *vt; u32 refs; char path[260]; } shitem_t;
static const void *shitem_vt[8];
static u32 WINAPI si_QI(shitem_t *t, const void *iid, void **out)
{
    if (guid_eq(iid, G_IUnknown) || guid_eq(iid, G_IShellItem)) { t->refs++; *out = t; return 0; }
    *out = 0; return HR_NOINTERFACE;
}
static u32 WINAPI si_AddRef(shitem_t *t) { return ++t->refs; }
static u32 WINAPI si_Release(shitem_t *t) { u32 r = --t->refs; if (!r) wl_free(t); return r; }
void *wl_shell_item_new(const char *path);
static u32 WINAPI si_GetParent(shitem_t *t, void **out)
{
    char p[260]; wl_strncpy0(p, t->path, 260);
    char *s = wl_strrchr(p, '\\');
    if (!s || s == p) { *out = 0; return HR_FAIL; }
    if (s == p + 2 && p[1] == ':') s[1] = 0; else *s = 0;
    *out = wl_shell_item_new(p);
    return *out ? 0 : HR_FAIL;
}
static u32 WINAPI si_GetDisplayName(shitem_t *t, u32 sigdn, WCHAR **out)
{
    const char *s = t->path;
    if (sigdn == 0) { const char *b = wl_strrchr(s, '\\'); if (b && b[1]) s = b + 1; }   /* SIGDN_NORMALDISPLAY */
    *out = com_wdup(s);
    return *out ? 0 : 0x8007000E;
}
static u32 WINAPI si_GetAttributes(shitem_t *t, u32 mask, u32 *attrs)
{
    u32 sz, a = 0x40000000u;                                 /* SFGAO_FILESYSTEM */
    char nm[WL_PATH];
    if (wl_map_path(t->path, nm) && !wl_file_exists(t->path, &sz)) a |= 0x20000000u;   /* a folder: SFGAO_FOLDER */
    if (attrs) *attrs = a & mask;
    return (a & mask) == mask ? 0 : 1;                       /* S_FALSE when not all asked bits are set */
}
static u32 WINAPI si_Compare(shitem_t *t, shitem_t *o, u32 hint, int *ord) { (void)hint; *ord = o ? wl_stricmp(t->path, o->path) : 1; return *ord ? 1 : 0; }
void *wl_shell_item_new(const char *path)
{
    if (!shitem_vt[0]) {
        shitem_vt[0] = si_QI; shitem_vt[1] = si_AddRef; shitem_vt[2] = si_Release; shitem_vt[3] = cs_ni5;
        shitem_vt[4] = si_GetParent; shitem_vt[5] = si_GetDisplayName; shitem_vt[6] = si_GetAttributes; shitem_vt[7] = si_Compare;
    }
    shitem_t *t = wl_alloc(sizeof *t);
    if (!t) return 0;
    t->vt = shitem_vt; t->refs = 1; wl_strncpy0(t->path, path, 260);
    return t;
}

/* IShellItemArray with one item */
typedef struct { const void *vt; u32 refs; void *item; } sharr_t;
static const void *sharr_vt[10];
static u32 WINAPI sa_QI(sharr_t *t, const void *iid, void **out) { (void)iid; t->refs++; *out = t; return 0; }
static u32 WINAPI sa_AddRef(sharr_t *t) { return ++t->refs; }
static u32 WINAPI sa_Release(sharr_t *t) { u32 r = --t->refs; if (!r) { si_Release((shitem_t *)t->item); wl_free(t); } return r; }
static u32 WINAPI sa_GetCount(sharr_t *t, u32 *n) { (void)t; *n = 1; return 0; }
static u32 WINAPI sa_GetItemAt(sharr_t *t, u32 i, void **out) { if (i) { *out = 0; return 0x80070057; } si_AddRef((shitem_t *)t->item); *out = t->item; return 0; }

/* the dialog object: IFileDialog + IFileOpenDialog / IFileSaveDialog, and IFileDialogCustomize */
typedef struct {
    const void *vt; const void *cvt;                         /* main vtable, then IFileDialogCustomize */
    u32 refs; int save;
    u32 options, type_index, ntypes;
    WCHAR *filter;                                           /* "name\0spec\0...\0\0" */
    char title[64], name[260], defext[16], result[260];
    u32 check_id[4], check_val[4]; int nchecks;
} fdlg_t;
static const void *fdlg_vt[32], *fdcust_vt[30];
#define FD_OF_CUST(p) ((fdlg_t *)((u8 *)(p) - 4))
static u32 WINAPI fdl_QI(fdlg_t *t, const void *iid, void **out)
{
    if (guid_eq(iid, G_IUnknown) || guid_eq(iid, G_IModalWindow) || guid_eq(iid, G_IFileDialog) ||
        (guid_eq(iid, G_IFileOpen) && !t->save) || (guid_eq(iid, G_IFileSave) && t->save)) { t->refs++; *out = t; return 0; }
    if (guid_eq(iid, G_ICustomize)) { t->refs++; *out = &t->cvt; return 0; }
    *out = 0; return HR_NOINTERFACE;
}
static u32 WINAPI fdl_AddRef(fdlg_t *t) { return ++t->refs; }
static u32 WINAPI fdl_Release(fdlg_t *t) { u32 r = --t->refs; if (!r) { wl_free(t->filter); wl_free(t); } return r; }
static u32 WINAPI fdl_Show(fdlg_t *t, u32 owner)
{
    u32 ofn[22]; WCHAR file[260];
    memset(ofn, 0, sizeof ofn);
    wl_a2w(t->name, -1, file, 260);
    ofn[0] = 88; ofn[1] = owner; ofn[3] = (u32)t->filter; ofn[6] = t->type_index ? t->type_index : 1;
    ofn[7] = (u32)file; ofn[8] = 260;
    WCHAR wt[64]; if (t->title[0]) { wl_a2w(t->title, -1, wt, 64); ofn[12] = (u32)wt; }
    ofn[13] = (!t->save && (t->options & 0x1000)) ? 0x1000 : 0;
    WCHAR wd[16]; if (t->defext[0]) { wl_a2w(t->defext, -1, wd, 16); ofn[15] = (u32)wd; }
    if (!file_dialog(ofn, t->save, 1)) return 0x800704C7;   /* HRESULT_FROM_WIN32(ERROR_CANCELLED) */
    wl_w2a(file, -1, t->result, 260); t->result[259] = 0;
    return 0;
}
static u32 WINAPI fdl_SetFileTypes(fdlg_t *t, u32 n, const u32 *spec)
{
    u32 len = 2;
    for (u32 i = 0; i < n; i++) for (int k = 0; k < 2; k++) { const WCHAR *s = (const WCHAR *)spec[2 * i + k]; while (s && *s) { s++; len++; } len++; }
    wl_free(t->filter);
    t->filter = wl_alloc(len * 2);
    WCHAR *o = t->filter;
    for (u32 i = 0; i < n; i++) for (int k = 0; k < 2; k++) { const WCHAR *s = (const WCHAR *)spec[2 * i + k]; while (s && *s) *o++ = *s++; *o++ = 0; }
    *o = 0;
    t->ntypes = n;
    return 0;
}
static u32 WINAPI fdl_SetFileTypeIndex(fdlg_t *t, u32 i) { t->type_index = i; return 0; }
static u32 WINAPI fdl_GetFileTypeIndex(fdlg_t *t, u32 *i) { *i = t->type_index ? t->type_index : 1; return 0; }
static u32 WINAPI fdl_Advise(fdlg_t *t, void *ev, u32 *cookie) { (void)t; (void)ev; *cookie = 1; return 0; }
static u32 WINAPI fdl_SetOptions(fdlg_t *t, u32 o) { t->options = o; return 0; }
static u32 WINAPI fdl_GetOptions(fdlg_t *t, u32 *o) { *o = t->options; return 0; }
static u32 WINAPI fdl_GetFolder(fdlg_t *t, void **out) { (void)t; *out = wl_shell_item_new("C:\\"); return *out ? 0 : HR_FAIL; }
static u32 WINAPI fdl_GetCurrentSelection(fdlg_t *t, void **out) { if (!t->result[0]) { *out = 0; return HR_FAIL; } *out = wl_shell_item_new(t->result); return 0; }
static u32 WINAPI fdl_SetFileName(fdlg_t *t, const WCHAR *n) { if (n) wl_w2a(n, -1, t->name, 260); else t->name[0] = 0; t->name[259] = 0; return 0; }
static u32 WINAPI fdl_GetFileName(fdlg_t *t, WCHAR **out)
{
    const char *s = t->result[0] ? t->result : t->name;
    const char *b = wl_strrchr(s, '\\'); if (b) s = b + 1;
    *out = com_wdup(s); return *out ? 0 : 0x8007000E;
}
static u32 WINAPI fdl_SetTitle(fdlg_t *t, const WCHAR *n) { if (n) { wl_w2a(n, -1, t->title, 64); t->title[63] = 0; } return 0; }
static u32 WINAPI fdl_GetResult(fdlg_t *t, void **out) { if (!t->result[0]) { *out = 0; return 0x8000FFFF; } *out = wl_shell_item_new(t->result); return *out ? 0 : HR_FAIL; }
static u32 WINAPI fdl_SetDefaultExtension(fdlg_t *t, const WCHAR *e) { if (e) { wl_w2a(e, -1, t->defext, 16); t->defext[15] = 0; } else t->defext[0] = 0; return 0; }
static u32 WINAPI fdl_GetResults(fdlg_t *t, void **out)
{
    if (!t->result[0]) { *out = 0; return 0x8000FFFF; }
    if (!sharr_vt[0]) {
        sharr_vt[0] = sa_QI; sharr_vt[1] = sa_AddRef; sharr_vt[2] = sa_Release; sharr_vt[3] = cs_ni5; sharr_vt[4] = cs_ni4;
        sharr_vt[5] = cs_ni4; sharr_vt[6] = cs_ni4; sharr_vt[7] = sa_GetCount; sharr_vt[8] = sa_GetItemAt; sharr_vt[9] = cs_ni2;
    }
    sharr_t *a = wl_alloc(sizeof *a);
    a->vt = sharr_vt; a->refs = 1; a->item = wl_shell_item_new(t->result);
    *out = a; return 0;
}
/* IFileDialogCustomize: check buttons are remembered, the rest is accepted */
static u32 WINAPI fdc_QI(void *c, const void *iid, void **out) { return fdl_QI(FD_OF_CUST(c), iid, out); }
static u32 WINAPI fdc_AddRef(void *c) { return fdl_AddRef(FD_OF_CUST(c)); }
static u32 WINAPI fdc_Release(void *c) { return fdl_Release(FD_OF_CUST(c)); }
static u32 WINAPI fdc_AddCheckButton(void *c, u32 id, const WCHAR *l, u32 v)
{
    (void)l; fdlg_t *t = FD_OF_CUST(c);
    if (t->nchecks < 4) { t->check_id[t->nchecks] = id; t->check_val[t->nchecks++] = v; }
    return 0;
}
static u32 WINAPI fdc_GetCheckButtonState(void *c, u32 id, u32 *v)
{
    fdlg_t *t = FD_OF_CUST(c); *v = 0;
    for (int i = 0; i < t->nchecks; i++) if (t->check_id[i] == id) *v = t->check_val[i];
    return 0;
}
static u32 WINAPI fdc_SetCheckButtonState(void *c, u32 id, u32 v)
{
    fdlg_t *t = FD_OF_CUST(c);
    for (int i = 0; i < t->nchecks; i++) if (t->check_id[i] == id) t->check_val[i] = v;
    return 0;
}
static void *file_dialog_new(int save)
{
    if (!fdlg_vt[0]) {
        const void *v[32] = {
            fdl_QI, fdl_AddRef, fdl_Release, fdl_Show,
            fdl_SetFileTypes, fdl_SetFileTypeIndex, fdl_GetFileTypeIndex, fdl_Advise, cs_ok2 /* Unadvise */,
            fdl_SetOptions, fdl_GetOptions, cs_ok2 /* SetDefaultFolder */, cs_ok2 /* SetFolder */, fdl_GetFolder,
            fdl_GetCurrentSelection, fdl_SetFileName, fdl_GetFileName, fdl_SetTitle, cs_ok2 /* SetOkButtonLabel */,
            cs_ok2 /* SetFileNameLabel */, fdl_GetResult, cs_ok3 /* AddPlace */, fdl_SetDefaultExtension, cs_ok2 /* Close */,
            cs_ok2 /* SetClientGuid */, cs_ok1 /* ClearClientData */, cs_ok2 /* SetFilter */,
            0, 0, 0, 0, 0 };
        for (int i = 0; i < 32; i++) fdlg_vt[i] = v[i];
        const void *c[30] = {
            fdc_QI, fdc_AddRef, fdc_Release,
            cs_ok2 /* EnableOpenDropDown */, cs_ok3 /* AddMenu */, cs_ok3 /* AddPushButton */, cs_ok2 /* AddComboBox */,
            cs_ok2 /* AddRadioButtonList */, fdc_AddCheckButton, cs_ok3 /* AddEditBox */, cs_ok2 /* AddSeparator */,
            cs_ok3 /* AddText */, cs_ok3 /* SetControlLabel */, cs_out0_3 /* GetControlState */, cs_ok3 /* SetControlState */,
            cs_ni3 /* GetEditBoxText */, cs_ok3 /* SetEditBoxText */, fdc_GetCheckButtonState, fdc_SetCheckButtonState,
            cs_ok4 /* AddControlItem */, cs_ok3 /* RemoveControlItem */, cs_ok2 /* RemoveAllControlItems */,
            cs_out0_4 /* GetControlItemState */, cs_ok4 /* SetControlItemState */, cs_out0_3 /* GetSelectedControlItem */,
            cs_ok3 /* SetSelectedControlItem */, cs_ok3 /* StartVisualGroup */, cs_ok1 /* EndVisualGroup */,
            cs_ok2 /* MakeProminent */, cs_ok4 /* SetControlItemText */ };
        for (int i = 0; i < 30; i++) fdcust_vt[i] = c[i];
    }
    fdlg_t *t = wl_alloc(sizeof *t);
    if (!t) return 0;
    t->vt = fdlg_vt; t->cvt = fdcust_vt; t->refs = 1; t->save = save;
    return t;
}
static void *file_dialog_vt(int save)
{
    /* the open and save dialogs differ only after slot 26 */
    static const void *vt_open[32], *vt_save[32];
    const void **v = save ? vt_save : vt_open;
    if (!v[0]) {
        for (int i = 0; i < 27; i++) v[i] = fdlg_vt[i];
        if (save) { v[27] = cs_ok2; v[28] = cs_ok2; v[29] = cs_ok3; v[30] = cs_ni2; v[31] = cs_ni5; }   /* SetSaveAsItem, SetProperties, SetCollectedProperties, GetProperties, ApplyProperties */
        else { v[27] = fdl_GetResults; v[28] = fdl_GetResults; }                                        /* GetResults, GetSelectedItems */
    }
    return v;
}
static u32 com_create_file_dialog(const void *clsid, const void *iid, void **out)
{
    int save = guid_eq(clsid, G_ClsSave);
    if (!save && !guid_eq(clsid, G_ClsOpen)) return 0x80040154;   /* REGDB_E_CLASSNOTREG */
    fdlg_t *t = file_dialog_new(save);
    if (!t) return 0x8007000E;
    t->vt = file_dialog_vt(save);
    u32 r = fdl_QI(t, iid, out);
    fdl_Release(t);
    return r;
}

A(d_GetOpenFileNameA)(u32 *o) { return file_dialog(o, 0, 0); }
A(d_GetOpenFileNameW)(u32 *o) { return file_dialog(o, 0, 1); }
A(d_GetSaveFileNameA)(u32 *o) { return file_dialog(o, 1, 0); }
A(d_GetSaveFileNameW)(u32 *o) { return file_dialog(o, 1, 1); }
A(d_CommDlgExtendedError)(void) { return 0; }
A(d_GetFileTitleA)(const char *f, char *b, u16 n) { const char *s = wl_strrchr(f, '\\'); wl_strncpy0(b, s ? s + 1 : f, n); return 0; }

/* ============================================== version / imm32 ===== */
A(v_GetFileVersionInfoSizeA)(const char *f, u32 *h) { (void)f; if (h) *h = 0; wl_set_error(1813); return 0; }
A(v_GetFileVersionInfoA)(const char *f, u32 h, u32 n, void *d) { (void)f; (void)h; (void)n; (void)d; return 0; }
A(v_VerQueryValueA)(const void *b, const char *s, void **p, u32 *n) { (void)b; (void)s; if (p) *p = 0; if (n) *n = 0; return 0; }

/* ======================================================= winsock ===== */
static int wsa_error = 10050;
A(n_WSAStartup)(u32 v, u8 *d)
{
    if (d) { memset(d, 0, 400); *(u16 *)d = (u16)v; *(u16 *)(d + 2) = 0x0202; wl_strcpy((char *)d + 4, "WinLite Sockets (no network)"); *(u16 *)(d + 390) = 64; }
    return 0;
}
A(n_WSACleanup)(void) { return 0; }
A(n_WSAGetLastError)(void) { return (u32)wsa_error; }
A(n_WSASetLastError)(int e) { wsa_error = e; return 0; }
A(n_socket)(int a, int t, int p) { (void)a; (void)t; (void)p; wsa_error = 10050; return 0xFFFFFFFF; }
A(n_closesocket)(u32 s) { (void)s; return 0; }
A(n_fail2)(u32 a, u32 b) { (void)a; (void)b; wsa_error = 10050; return 0xFFFFFFFF; }
A(n_fail3)(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; wsa_error = 10050; return 0xFFFFFFFF; }
A(n_fail4)(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; wsa_error = 10050; return 0xFFFFFFFF; }
A(n_fail5)(u32 a, u32 b, u32 c, u32 d, u32 e) { (void)a; (void)b; (void)c; (void)d; (void)e; wsa_error = 10050; return 0xFFFFFFFF; }
A(n_fail6)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; wsa_error = 10050; return 0xFFFFFFFF; }
A(n_htons)(u32 v) { return ((v & 0xFF) << 8) | ((v >> 8) & 0xFF); }
A(n_htonl)(u32 v) { return (v >> 24) | ((v >> 8) & 0xFF00) | ((v << 8) & 0xFF0000) | (v << 24); }
A(n_inet_addr)(const char *s)
{
    u32 a[4] = { 0 }; int k = 0;
    for (; *s && k < 4; s++) { if (*s == '.') k++; else if (*s >= '0' && *s <= '9') a[k] = a[k] * 10 + (u32)(*s - '0'); else return 0xFFFFFFFF; }
    if (k != 3) return 0xFFFFFFFF;
    return a[0] | a[1] << 8 | a[2] << 16 | a[3] << 24;
}
A(n_inet_ntoa)(u32 a) { static char b[16]; wl_snprintf(b, 16, "%u.%u.%u.%u", a & 255, (a >> 8) & 255, (a >> 16) & 255, a >> 24); return (u32)b; }
A(n_gethostname)(char *b, int n) { wl_strncpy0(b, "winlite", (size_t)n); return 0; }
A(n_gethostbyname)(const char *n) { (void)n; wsa_error = 11001; return 0; }
A(n_getaddrinfo)(const char *n, const char *s, void *h, void **r) { (void)n; (void)s; (void)h; if (r) *r = 0; return 11001; }
A(n_freeaddrinfo)(void *a) { (void)a; return 0; }

/* ============================================== DirectX and input ===== */
A(x_DirectSoundCreate)(void *g, void **o, void *u) { (void)g; (void)u; if (o) *o = 0; return 0x88780078; }        /* DSERR_NODRIVER */
A(x_DirectSoundEnumerateA)(u32 cb, u32 ctx) { (void)cb; (void)ctx; return 0; }
A(x_DirectDrawCreate)(void *g, void **o, void *u) { (void)g; (void)u; if (o) *o = 0; return 0x887600FA; }         /* DDERR_NODIRECTDRAWHW */
A(x_DirectDrawCreateEx)(void *g, void **o, void *i, void *u) { (void)g; (void)i; (void)u; if (o) *o = 0; return 0x887600FA; }
A(x_DirectDrawEnumerateA)(u32 cb, u32 ctx) { (void)cb; (void)ctx; return 0; }
A(x_Direct3DCreate8)(u32 v) { (void)v; return 0; }
A(x_DirectInputCreateA)(u32 hi, u32 v, void **o, void *u) { (void)hi; (void)v; (void)u; if (o) *o = 0; return 0x80040154; }
A(x_DirectInput8Create)(u32 hi, u32 v, void *r, void **o, void *u) { (void)hi; (void)v; (void)r; (void)u; if (o) *o = 0; return 0x80040154; }
A(x_XInputGetState)(u32 i, void *s) { (void)i; (void)s; return 1167; }
A(x_XInputSetState)(u32 i, void *s) { (void)i; (void)s; return 1167; }
A(x_XInputGetCapabilities)(u32 i, u32 f, void *c) { (void)i; (void)f; (void)c; return 1167; }
A(x_XInputEnable)(u32 e) { (void)e; return 0; }
A(x_DwmIsCompositionEnabled)(u32 *e) { if (e) *e = 0; return 0; }
A(x_ENotImpl1)(u32 a) { (void)a; return 0x80004001; }
A(x_ENotImpl2)(u32 a, u32 b) { (void)a; (void)b; return 0x80004001; }
A(x_ENotImpl4)(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return 0x80004001; }
A(x_GetDpiForMonitor)(u32 m, u32 t, u32 *x, u32 *y) { (void)m; (void)t; if (x) *x = 96; if (y) *y = 96; return 0; }
A(x_SetupDiGetClassDevsA)(void *g, const char *e, u32 h, u32 f) { (void)g; (void)e; (void)h; (void)f; return 0xFFFFFFFF; }
A(x_BCryptGenRandom)(u32 a, u8 *b, u32 n, u32 f) { (void)a; (void)f; for (u32 i = 0; i < n; i++) b[i] = (u8)api->rand(); return 0; }
A(x_UuidCreate)(u8 *g) { return o_CoCreateGuid(g) ? 1 : 0; }
A(x_GetModuleFileNameExA)(u32 p, u32 m, char *b, u32 n) { (void)p; return (u32)wl_module_filename(m, b, (int)n); }
A(x_GetProcessMemoryInfo)(u32 p, u32 *c, u32 n) { (void)p; memset(c, 0, n); c[0] = n; c[2] = c[3] = 8 << 20; return 1; }
A(x_EnumProcesses)(u32 *p, u32 n, u32 *got) { if (n >= 4) p[0] = 0x100; *got = 4; return 1; }
A(x_EnumProcessModules)(u32 p, u32 *m, u32 n, u32 *got) { (void)p; if (n >= 4 && wl_main_module) m[0] = (u32)wl_main_module->base; *got = 4; return 1; }
A(x_UnDecorateSymbolName)(const char *s, char *o, u32 n, u32 f) { (void)f; wl_strncpy0(o, s, n); return wl_strlen(o); }

#define E(p, n) { #n, (void *)p##_##n }
#define EA(n, f) { n, (void *)f }
const wl_export_t wl_exp_misc[] = {
    /* advapi32 */
    E(a, RegOpenKeyExA), E(a, RegOpenKeyA), E(a, RegCreateKeyExA), E(a, RegCreateKeyA), E(a, RegCloseKey), E(a, RegFlushKey),
    E(a, RegQueryValueExA), E(a, RegSetValueExA), E(a, RegDeleteValueA), E(a, RegDeleteKeyA), E(a, RegEnumValueA), E(a, RegEnumKeyExA),
    E(a, RegEnumKeyA), E(a, RegQueryInfoKeyA), E(a, RegQueryValueA), E(a, RegSetValueA), E(a, RegOpenKeyExW), E(a, RegOpenKeyW),
    E(a, RegCreateKeyExW), E(a, RegCreateKeyW), E(a, RegQueryValueExW), E(a, RegSetValueExW), E(a, RegDeleteValueW), E(a, RegDeleteKeyW),
    E(a, RegEnumValueW), E(a, RegEnumKeyExW), E(a, RegGetValueA), E(a, RegNotifyChangeKeyValue), E(a, RegOpenCurrentUser), E(a, RegOverridePredefKey),
    EA("RegDeleteTreeA", a_RegDeleteKeyA), EA("RegDeleteKeyExA", a_RegDeleteKeyA),
    E(a, GetUserNameA), E(a, GetUserNameW), E(a, OpenProcessToken), EA("OpenThreadToken", a_Zero4), E(a, GetTokenInformation),
    E(a, CryptGenRandom), E(a, SystemFunction036), E(a, CryptAcquireContextA), EA("CryptAcquireContextW", a_CryptAcquireContextA),
    EA("CryptReleaseContext", a_One2), E(a, LookupPrivilegeValueA), EA("LookupPrivilegeValueW", a_LookupPrivilegeValueA),
    EA("AdjustTokenPrivileges", a_One6), E(a, AllocateAndInitializeSid), E(a, FreeSid), E(a, CheckTokenMembership),
    EA("InitializeSecurityDescriptor", a_One2), EA("SetSecurityDescriptorDacl", a_One4), EA("RegisterEventSourceA", a_One2),
    EA("DeregisterEventSource", a_One1), EA("ReportEventA", a_One), EA("IsValidSid", a_One1), EA("GetLengthSid", a_One1),
    EA("OpenSCManagerA", a_Zero3), EA("OpenSCManagerW", a_Zero3), EA("CloseServiceHandle", a_One1), EA("EventRegister", a_Zero4),
    EA("EventUnregister", a_Zero2), EA("EventWriteTransfer", a_Zero5), EA("EventSetInformation", a_Zero5),
    /* winmm */
    E(m, waveOutGetNumDevs), E(m, waveOutGetDevCapsA), E(m, waveOutGetDevCapsW), E(m, waveOutOpen), E(m, waveOutClose),
    E(m, waveOutPrepareHeader), E(m, waveOutUnprepareHeader), E(m, waveOutWrite), E(m, waveOutReset), E(m, waveOutPause),
    E(m, waveOutRestart), E(m, waveOutGetPosition), E(m, waveOutSetVolume), E(m, waveOutGetVolume), E(m, waveOutBreakLoop),
    E(m, waveOutGetID), E(m, waveOutMessage), E(m, waveOutGetErrorTextA),
    E(m, PlaySoundA), E(m, PlaySoundW), EA("PlaySound", m_PlaySoundA), E(m, sndPlaySoundA), E(m, sndPlaySoundW),
    E(m, timeGetTime), E(m, timeGetDevCaps), E(m, timeGetSystemTime), EA("timeBeginPeriod", a_Zero1), EA("timeEndPeriod", a_Zero1),
    E(m, timeSetEvent), E(m, timeKillEvent), E(m, joyGetNumDevs), E(m, joyGetPos), E(m, joyGetPosEx), E(m, joyGetDevCapsA),
    EA("joyGetDevCapsW", m_joyGetDevCapsA), E(m, mciSendStringA), EA("mciSendStringW", m_mciSendStringA), E(m, mciSendCommandA),
    EA("mciSendCommandW", m_mciSendCommandA), E(m, mciGetErrorStringA), E(m, midiOutGetNumDevs), E(m, midiOutOpen), E(m, waveInGetNumDevs),
    E(m, mixerGetNumDevs), E(m, auxGetNumDevs), E(m, mmioOpenA), EA("mmioClose", a_Zero2),
    /* shell32 */
    E(s, ShellExecuteA), E(s, ShellExecuteW), E(s, ShellExecuteExA), E(s, ShellExecuteExW), E(s, SHGetFolderPathA),
    E(s, SHGetFolderPathW), E(s, SHGetSpecialFolderPathA), E(s, SHGetSpecialFolderPathW), E(s, SHGetKnownFolderPath), E(s, SHGetFolderLocation),
    EA("SHGetSpecialFolderLocation", a_Zero3), E(s, SHGetPathFromIDListA), EA("SHGetPathFromIDListW", s_SHGetPathFromIDListA), E(s, SHCreateDirectoryExA),
    EA("SHCreateDirectoryExW", s_SHCreateDirectoryExA), E(s, SHFileOperationA), EA("SHFileOperationW", s_SHFileOperationA), E(s, SHBrowseForFolderA),
    EA("SHBrowseForFolderW", s_SHBrowseForFolderA), E(s, SHGetFileInfoA), EA("SHGetFileInfoW", s_SHGetFileInfoA), E(s, ExtractIconA), EA("ExtractIconW", s_ExtractIconA),
    E(s, DragAcceptFiles), E(s, DragQueryFileA), EA("DragQueryFileW", s_DragQueryFileA), E(s, DragFinish), E(s, Shell_NotifyIconA),
    EA("Shell_NotifyIconW", s_Shell_NotifyIconA), E(s, ShellAboutA), E(s, CommandLineToArgvW), E(s, SHAppBarMessage), E(s, SHChangeNotify),
    E(s, SHGetMalloc), E(s, IsUserAnAdmin), EA("ILFree", o_CoTaskMemFree),
    /* shlwapi */
    E(w, PathFileExistsA), E(w, PathFileExistsW), E(w, PathFindFileNameA), E(w, PathFindFileNameW), E(w, PathFindExtensionA),
    E(w, PathFindExtensionW), E(w, PathRemoveFileSpecA), E(w, PathRemoveFileSpecW), E(w, PathAddBackslashA), E(w, PathAppendA),
    E(w, PathCombineA), E(w, PathIsRelativeA), E(w, PathIsDirectoryA), E(w, PathRemoveExtensionA), E(w, PathStripPathA),
    E(w, PathRenameExtensionA), E(w, PathQuoteSpacesA), E(w, PathUnquoteSpacesA), E(w, StrStrIA), E(w, StrCmpIA), E(w, StrCmpNIA),
    E(w, StrCmpIW), E(w, StrToIntA), E(w, StrChrA), E(w, StrRChrA), E(w, StrDupA), E(w, wnsprintfA), E(w, wvnsprintfA),
    E(w, SHDeleteKeyA), E(w, SHGetValueA), E(w, SHSetValueA),
    /* ole32 / oleaut32 */
    E(o, CoInitialize), E(o, CoInitializeEx), E(o, CoUninitialize), E(o, CoCreateInstance), E(o, CoTaskMemAlloc), E(o, CoTaskMemRealloc),
    E(o, CoTaskMemFree), E(o, CoCreateGuid), E(o, StringFromGUID2), E(o, CLSIDFromString), E(o, CoGetMalloc), E(o, PropVariantClear),
    E(o, CoRegisterClassObject), EA("CoRevokeClassObject", a_Zero1), E(o, RegisterDragDrop), E(o, RevokeDragDrop), E(o, OleInitialize),
    EA("OleUninitialize", a_Zero), EA("CoFreeUnusedLibraries", a_Zero), EA("CoInitializeSecurity", a_Zero),
    E(o, SysAllocString), E(o, SysAllocStringLen), E(o, SysAllocStringByteLen), E(o, SysFreeString), E(o, SysStringLen), E(o, SysStringByteLen),
    E(o, SysReAllocString), E(o, VariantInit), E(o, VariantClear),
    EA("oleaut32#2", o_SysAllocString), EA("oleaut32#3", o_SysReAllocString), EA("oleaut32#4", o_SysAllocStringLen),
    EA("oleaut32#6", o_SysFreeString), EA("oleaut32#7", o_SysStringLen), EA("oleaut32#8", o_VariantInit), EA("oleaut32#9", o_VariantClear),
    EA("oleaut32#149", o_SysStringByteLen), EA("oleaut32#150", o_SysAllocStringByteLen),
    /* comctl32 */
    E(c, InitCommonControls), E(c, InitCommonControlsEx), EA("comctl32#17", c_InitCommonControls), E(c, ImageList_Create),
    E(c, ImageList_Destroy), E(c, ImageList_Add), E(c, ImageList_AddMasked), E(c, ImageList_ReplaceIcon), E(c, ImageList_Draw),
    E(c, ImageList_GetImageCount), E(c, ImageList_SetBkColor), E(c, ImageList_GetIconSize), E(c, ImageList_DrawEx), E(c, ImageList_Remove), E(c, ImageList_SetImageCount), E(c, PropertySheetA), EA("PropertySheetW", c_PropertySheetA),
    E(c, CreateToolbarEx), E(c, CreateStatusWindowA), E(c, DestroyPropertySheetPage), E(c, DPA_Create), E(c, TaskDialogIndirect),
    EA("comctl32#236", c_DPA_Create),
    /* comdlg32 */
    E(d, GetOpenFileNameA), E(d, GetOpenFileNameW), E(d, GetSaveFileNameA), E(d, GetSaveFileNameW), E(d, CommDlgExtendedError),
    E(d, GetFileTitleA), EA("ChooseColorA", a_Zero1), EA("ChooseColorW", a_Zero1), EA("ChooseFontA", a_Zero1), EA("ChooseFontW", a_Zero1),
    EA("PrintDlgA", a_Zero1), EA("PrintDlgW", a_Zero1), EA("PageSetupDlgA", a_Zero1), EA("FindTextA", a_Zero1), EA("ReplaceTextA", a_Zero1),
    /* version */
    E(v, GetFileVersionInfoSizeA), EA("GetFileVersionInfoSizeW", v_GetFileVersionInfoSizeA), E(v, GetFileVersionInfoA),
    EA("GetFileVersionInfoW", v_GetFileVersionInfoA), E(v, VerQueryValueA), EA("VerQueryValueW", v_VerQueryValueA),
    /* imm32 */
    EA("ImmGetContext", a_Zero1), EA("ImmReleaseContext", a_One2), EA("ImmAssociateContext", a_Zero2), EA("ImmAssociateContextEx", a_One3),
    EA("ImmDisableIME", a_One1), EA("ImmGetOpenStatus", a_Zero1), EA("ImmSetOpenStatus", a_One2), EA("ImmGetCompositionStringW", a_Zero4),
    EA("ImmGetCompositionStringA", a_Zero4), EA("ImmSetCompositionWindow", a_One2), EA("ImmIsIME", a_Zero1), EA("ImmNotifyIME", a_One4),
    EA("ImmGetConversionStatus", a_Zero3), EA("ImmSetConversionStatus", a_One3), EA("ImmGetDefaultIMEWnd", a_Zero1),
    /* winsock: names and the classic ordinals of wsock32 and ws2_32 */
    E(n, WSAStartup), E(n, WSACleanup), E(n, WSAGetLastError), E(n, WSASetLastError), E(n, socket), E(n, closesocket),
    EA("connect", n_fail3), EA("bind", n_fail3), EA("listen", n_fail2), EA("accept", n_fail3), EA("send", n_fail4), EA("recv", n_fail4),
    EA("sendto", n_fail6), EA("recvfrom", n_fail6), EA("select", n_fail5), EA("setsockopt", n_fail5), EA("getsockopt", n_fail5),
    EA("ioctlsocket", n_fail3), EA("shutdown", n_fail2), E(n, htons), E(n, htonl), EA("ntohs", n_htons), EA("ntohl", n_htonl),
    E(n, inet_addr), E(n, inet_ntoa), E(n, gethostname), E(n, gethostbyname), E(n, getaddrinfo), E(n, freeaddrinfo),
    EA("WSASocketA", n_fail6), EA("WSASocketW", n_fail6), EA("WSAIoctl", n_fail6), EA("getpeername", n_fail3), EA("getsockname", n_fail3),
    EA("__WSAFDIsSet", a_Zero2), EA("WSAAsyncSelect", n_fail4),
    EA("wsock32#1", n_fail3), EA("wsock32#2", n_fail3), EA("wsock32#3", n_closesocket), EA("wsock32#4", n_fail3), EA("wsock32#8", n_htonl),
    EA("wsock32#9", n_htons), EA("wsock32#10", n_inet_addr), EA("wsock32#11", n_inet_ntoa), EA("wsock32#12", n_fail3), EA("wsock32#13", n_fail2),
    EA("wsock32#14", n_htonl), EA("wsock32#15", n_htons), EA("wsock32#16", n_fail4), EA("wsock32#17", n_fail6), EA("wsock32#18", n_fail5),
    EA("wsock32#19", n_fail4), EA("wsock32#20", n_fail6), EA("wsock32#21", n_fail5), EA("wsock32#23", n_socket), EA("wsock32#52", n_gethostbyname),
    EA("wsock32#57", n_gethostname), EA("wsock32#111", n_WSAGetLastError), EA("wsock32#115", n_WSAStartup), EA("wsock32#116", n_WSACleanup),
    EA("ws2_32#1", n_fail3), EA("ws2_32#2", n_fail3), EA("ws2_32#3", n_closesocket), EA("ws2_32#4", n_fail3), EA("ws2_32#8", n_htonl),
    EA("ws2_32#9", n_htons), EA("ws2_32#10", n_inet_addr), EA("ws2_32#11", n_inet_ntoa), EA("ws2_32#12", n_fail3), EA("ws2_32#13", n_fail2),
    EA("ws2_32#14", n_htonl), EA("ws2_32#15", n_htons), EA("ws2_32#16", n_fail4), EA("ws2_32#17", n_fail6), EA("ws2_32#18", n_fail5),
    EA("ws2_32#19", n_fail4), EA("ws2_32#20", n_fail6), EA("ws2_32#21", n_fail5), EA("ws2_32#23", n_socket), EA("ws2_32#52", n_gethostbyname),
    EA("ws2_32#57", n_gethostname), EA("ws2_32#111", n_WSAGetLastError), EA("ws2_32#115", n_WSAStartup), EA("ws2_32#116", n_WSACleanup),
    /* DirectX, input, shell helpers */
    E(x, DirectSoundCreate), EA("DirectSoundCreate8", x_DirectSoundCreate), E(x, DirectSoundEnumerateA), EA("dsound#1", x_DirectSoundCreate),
    EA("dsound#2", x_DirectSoundEnumerateA), EA("dsound#11", x_DirectSoundCreate),
    E(x, DirectDrawCreate), E(x, DirectDrawCreateEx), E(x, DirectDrawEnumerateA), EA("DirectDrawEnumerateExA", x_DirectSoundEnumerateA),
    E(x, Direct3DCreate8), EA("Direct3DCreate9", x_Direct3DCreate8), EA("Direct3DCreate9Ex", x_ENotImpl2),
    E(x, DirectInputCreateA), EA("DirectInputCreateW", x_DirectInputCreateA), EA("DirectInputCreateEx", x_DirectInput8Create), E(x, DirectInput8Create),
    E(x, XInputGetState), E(x, XInputSetState), E(x, XInputGetCapabilities), E(x, XInputEnable), EA("xinput1_3#2", x_XInputGetState),
    EA("IsThemeActive", a_Zero), EA("IsAppThemed", a_Zero), EA("SetWindowTheme", a_Zero3), EA("OpenThemeData", a_Zero2), EA("CloseThemeData", a_Zero1),
    EA("EnableThemeDialogTexture", a_Zero2), E(x, DwmIsCompositionEnabled), EA("DwmSetWindowAttribute", x_ENotImpl4), EA("DwmGetWindowAttribute", x_ENotImpl4),
    EA("DwmExtendFrameIntoClientArea", x_ENotImpl2), EA("DwmFlush", a_Zero), EA("DwmEnableComposition", a_Zero1),
    EA("SetProcessDpiAwareness", a_Zero1), E(x, GetDpiForMonitor), EA("GetProcessDpiAwareness", x_ENotImpl2),
    EA("EnumPrintersA", a_Zero7), EA("EnumPrintersW", a_Zero7), EA("OpenPrinterW", a_Zero3), EA("GetDefaultPrinterW", a_Zero2), EA("OpenPrinterA", a_Zero3), EA("ClosePrinter", a_One1), EA("GetDefaultPrinterA", a_Zero2),
    E(x, SetupDiGetClassDevsA), EA("SetupDiGetClassDevsW", x_SetupDiGetClassDevsA), EA("SetupDiDestroyDeviceInfoList", a_One1), EA("SetupDiEnumDeviceInfo", a_Zero3),
    EA("SetupDiEnumDeviceInterfaces", a_Zero5),
    E(x, GetModuleFileNameExA), EA("K32GetModuleFileNameExA", x_GetModuleFileNameExA), E(x, GetProcessMemoryInfo), EA("K32GetProcessMemoryInfo", x_GetProcessMemoryInfo),
    E(x, EnumProcesses), EA("K32EnumProcesses", x_EnumProcesses), E(x, EnumProcessModules), EA("K32EnumProcessModules", x_EnumProcessModules),
    EA("GetModuleBaseNameA", x_GetModuleFileNameExA), EA("K32GetModuleBaseNameA", x_GetModuleFileNameExA),
    EA("SymInitialize", a_One3), EA("SymCleanup", a_One1), EA("SymSetOptions", a_Zero1), EA("SymGetOptions", a_Zero), EA("SymFromAddr", a_Zero4),
    EA("MiniDumpWriteDump", a_Zero7), EA("StackWalk64", a_Zero), E(x, UnDecorateSymbolName), EA("SymGetLineFromAddr64", a_Zero4),
    EA("GetUserNameExA", a_Zero3), EA("GetUserNameExW", a_Zero3), E(x, BCryptGenRandom), EA("BCryptOpenAlgorithmProvider", a_Zero4),
    EA("BCryptCloseAlgorithmProvider", a_Zero2), EA("CryptProtectData", a_Zero7), E(x, UuidCreate), EA("UuidCreateSequential", x_UuidCreate),
    EA("RpcStringFreeA", a_Zero1), EA("UuidToStringA", a_One2),
    { 0, 0 }
};
