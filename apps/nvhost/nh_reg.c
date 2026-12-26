/* nh_reg.c -- an in-memory registry and the Zw* object functions.
 *
 * Keys are kept by full lower-case path.  Opening a key that does not
 * exist creates it (an installed Windows always has the service and device
 * keys a driver looks at); a value that was never written is reported as
 * missing, which makes the driver fall back to its defaults.  Every key and
 * value the driver touches is logged, so the next round knows exactly what
 * an installation would have provided.
 */
#include "nh_nt.h"

typedef struct { const char *mod, *name; void *fn; } nt_export_t;
#define EXP(m, f) { m, #f, (void *)f }

typedef struct regval { struct regval *next; char name[64]; u32 type, len; u8 *data; } regval_t;
typedef struct regkey { struct regkey *next; char path[200]; regval_t *vals; } regkey_t;
static regkey_t *keys;

#define REG_NONE 0
#define REG_SZ 1
#define REG_EXPAND_SZ 2
#define REG_BINARY 3
#define REG_DWORD 4
#define REG_MULTI_SZ 7
#define REG_QWORD 11

static void canon(const char *in, char *out, u32 cap)
{
    u32 j = 0;
    for (u32 i = 0; in[i] && j + 1 < cap; i++) {
        char c = in[i];
        if (c == '/') c = '\\';
        if (c >= 'A' && c <= 'Z') c += 32;
        if (c == '\\' && j && out[j - 1] == '\\') continue;
        out[j++] = c;
    }
    while (j && out[j - 1] == '\\') j--;
    out[j] = 0;
    /* CurrentControlSet is ControlSet001 */
    const char *ccs = "\\registry\\machine\\system\\currentcontrolset";
    u32 l = nh_strlen(ccs);
    if (!nh_strnicmp(out, ccs, l)) {
        char t[256]; nh_snprintf(t, sizeof t, "\\registry\\machine\\system\\controlset001%s", out + l);
        nh_strcpy0(out, t, cap);
    }
}

void *reg_open(const char *path, int create)
{
    char c[200]; canon(path, c, sizeof c);
    for (regkey_t *k = keys; k; k = k->next) if (!nh_strcmp(k->path, c)) return k;
    if (!create) return NULL;
    regkey_t *k = nh_zalloc(sizeof *k);
    if (!k) return NULL;
    nh_strcpy0(k->path, c, sizeof k->path);
    k->next = keys; keys = k;
    return k;
}
const char *reg_path(void *key) { return key ? ((regkey_t *)key)->path : ""; }

static regval_t *find_val(regkey_t *k, const char *name)
{
    for (regval_t *v = k->vals; v; v = v->next) if (!nh_stricmp(v->name, name)) return v;
    return NULL;
}
int reg_get(void *key, const char *name, u32 *type, const u8 **data, u32 *len)
{
    regval_t *v = key ? find_val(key, name) : NULL;
    if (!v) return 0;
    *type = v->type; *data = v->data; *len = v->len;
    return 1;
}
int reg_put(void *key, const char *name, u32 type, const void *data, u32 len)
{
    regkey_t *k = key;
    regval_t *v = find_val(k, name);
    if (!v) { v = nh_zalloc(sizeof *v); if (!v) return 0; nh_strcpy0(v->name, name, sizeof v->name); v->next = k->vals; k->vals = v; }
    if (v->data) plat_free(v->data);
    v->data = plat_alloc(len + 2);
    if (!v->data) return 0;
    nh_memcpy(v->data, data, len); v->data[len] = 0; v->data[len + 1] = 0;
    v->type = type; v->len = len;
    return 1;
}
int reg_del(void *key, const char *name)
{
    regkey_t *k = key;
    for (regval_t **pp = &k->vals; *pp; pp = &(*pp)->next)
        if (!nh_stricmp((*pp)->name, name)) { *pp = (*pp)->next; return 1; }
    return 0;
}

void nh_reg_set_dword(const char *path, const char *value, u32 v) { reg_put(reg_open(path, 1), value, REG_DWORD, &v, 4); }
void nh_reg_set_bin(const char *path, const char *value, const void *d, u32 n) { reg_put(reg_open(path, 1), value, REG_BINARY, d, n); }
void nh_reg_set_sz(const char *path, const char *value, const char *s)
{
    u32 n = nh_strlen(s);
    wchar *w = plat_alloc(n * 2 + 2);
    if (!w) return;
    for (u32 i = 0; i <= n; i++) w[i] = (u8)s[i];
    reg_put(reg_open(path, 1), value, REG_SZ, w, n * 2 + 2);
    plat_free(w);
}

void reg_rel_path(u32 rel, const wchar *path, char *out, u32 cap)
{
    char p[200];
    if (rel & 0x40000000u) {   /* RTL_REGISTRY_HANDLE */
        nh_strcpy0(out, reg_path(h_get((u32)path, H_KEY)), cap);
        return;
    }
    nh_w2a(p, path, nh_wcslen(path), sizeof p);
    switch (rel & 0xFFFF) {
    case 1: nh_snprintf(out, cap, "\\Registry\\Machine\\System\\CurrentControlSet\\Services\\%s", p); break;
    case 2: nh_snprintf(out, cap, "\\Registry\\Machine\\System\\CurrentControlSet\\Control\\%s", p); break;
    case 3: nh_snprintf(out, cap, "\\Registry\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion\\%s", p); break;
    case 4: nh_snprintf(out, cap, "\\Registry\\Machine\\Hardware\\DeviceMap\\%s", p); break;
    case 5: nh_snprintf(out, cap, "\\Registry\\User\\.Default\\%s", p); break;
    default: nh_strcpy0(out, p, cap); break;
    }
}

void reg_dump(void)
{
    char line[300];
    for (regkey_t *k = keys; k; k = k->next) {
        if (!k->vals) continue;
        nh_log("  [%s]", k->path);
        for (regval_t *v = k->vals; v; v = v->next) {
            if (v->type == REG_DWORD) nh_snprintf(line, sizeof line, "    %s = dword:%08x", v->name, *(u32 *)v->data);
            else if (v->type == REG_SZ || v->type == REG_EXPAND_SZ) { char s[160]; nh_w2a(s, (wchar *)v->data, v->len / 2, sizeof s); nh_snprintf(line, sizeof line, "    %s = \"%s\"", v->name, s); }
            else nh_snprintf(line, sizeof line, "    %s = type %u, %u bytes", v->name, v->type, v->len);
            nh_log("%s", line);
        }
    }
}

/* ---- Zw key functions -------------------------------------------------- */
static NTSTATUS NTAPI ZwOpenKey(u32 *h, u32 acc, OBJECT_ATTRIBUTES *oa)
{
    (void)acc;
    char p[256]; oa_path(oa, p, sizeof p);
    void *k = reg_open(p, 1);
    if (!k) return STATUS_INSUFFICIENT_RESOURCES;
    nh_log("  registry open %s", ((regkey_t *)k)->path);
    *h = h_new(H_KEY, k);
    return *h ? 0 : STATUS_INSUFFICIENT_RESOURCES;
}
static NTSTATUS NTAPI ZwCreateKey(u32 *h, u32 acc, OBJECT_ATTRIBUTES *oa, u32 ti, UNICODE_STRING *cls, u32 opt, u32 *disp)
{
    (void)ti; (void)cls; (void)opt;
    char p[256]; oa_path(oa, p, sizeof p);
    int existed = reg_open(p, 0) != NULL;
    NTSTATUS s = ZwOpenKey(h, acc, oa);
    if (disp) *disp = existed ? 2 : 1;
    return s;
}
static NTSTATUS NTAPI ZwClose(u32 h)
{
    int t = h_type(h);
    if (t == H_FREE) return 0;
    if (t == H_THREAD || t == H_KEY || t == H_EVENT || t == H_FILE || t == H_SECTION || t == H_LINK || t == H_PROCESS || t == H_TOKEN || t == H_DEVICE) h_close(h);
    return 0;
}
static void vname(UNICODE_STRING *u, char *out, u32 cap) { us_to_a(u, out, cap); }

static NTSTATUS NTAPI ZwQueryValueKey(u32 h, UNICODE_STRING *name, u32 cls, u8 *buf, u32 len, u32 *res)
{
    regkey_t *k = h_get(h, H_KEY);
    char n[64]; vname(name, n, sizeof n);
    if (!k) return STATUS_INVALID_PARAMETER;
    u32 type, dlen; const u8 *data;
    if (!reg_get(k, n, &type, &data, &dlen)) {
        nh_log("  registry %s \\ %s : not set", k->path, n);
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }
    u32 nl = nh_strlen(n) * 2, need;
    if (cls == 2) {                     /* KeyValuePartialInformation */
        need = 12 + dlen;
        if (res) *res = need;
        if (len < 12) return STATUS_BUFFER_TOO_SMALL;
        FIELD(buf, 0, u32) = 0; FIELD(buf, 4, u32) = type; FIELD(buf, 8, u32) = dlen;
        if (len < need) { return STATUS_BUFFER_OVERFLOW; }
        nh_memcpy(buf + 12, data, dlen);
        return 0;
    }
    if (cls == 1) {                     /* KeyValueFullInformation */
        u32 doff = (20 + nl + 3) & ~3u;
        need = doff + dlen;
        if (res) *res = need;
        if (len < 20) return STATUS_BUFFER_TOO_SMALL;
        FIELD(buf, 0, u32) = 0; FIELD(buf, 4, u32) = type; FIELD(buf, 8, u32) = doff; FIELD(buf, 12, u32) = dlen; FIELD(buf, 16, u32) = nl;
        if (len < need) return STATUS_BUFFER_OVERFLOW;
        for (u32 i = 0; i < nl / 2; i++) ((wchar *)(buf + 20))[i] = (u8)n[i];
        nh_memcpy(buf + doff, data, dlen);
        return 0;
    }
    if (cls == 0) {                     /* KeyValueBasicInformation */
        need = 12 + nl;
        if (res) *res = need;
        if (len < 12) return STATUS_BUFFER_TOO_SMALL;
        FIELD(buf, 0, u32) = 0; FIELD(buf, 4, u32) = type; FIELD(buf, 8, u32) = nl;
        if (len < need) return STATUS_BUFFER_OVERFLOW;
        for (u32 i = 0; i < nl / 2; i++) ((wchar *)(buf + 12))[i] = (u8)n[i];
        return 0;
    }
    return STATUS_INVALID_PARAMETER;
}
static NTSTATUS NTAPI ZwSetValueKey(u32 h, UNICODE_STRING *name, u32 ti, u32 type, void *data, u32 n)
{
    (void)ti;
    regkey_t *k = h_get(h, H_KEY);
    char nm[64]; vname(name, nm, sizeof nm);
    if (!k) return STATUS_INVALID_PARAMETER;
    nh_log("  registry set %s \\ %s (type %u, %u bytes)", k->path, nm, type, n);
    return reg_put(k, nm, type, data, n) ? 0 : STATUS_NO_MEMORY;
}
static NTSTATUS NTAPI ZwDeleteValueKey(u32 h, UNICODE_STRING *name)
{
    regkey_t *k = h_get(h, H_KEY);
    char nm[64]; vname(name, nm, sizeof nm);
    if (!k) return STATUS_INVALID_PARAMETER;
    return reg_del(k, nm) ? 0 : STATUS_OBJECT_NAME_NOT_FOUND;
}
static NTSTATUS NTAPI ZwQueryKey(u32 h, u32 cls, u8 *buf, u32 len, u32 *res)
{
    regkey_t *k = h_get(h, H_KEY);
    if (!k) return STATUS_INVALID_PARAMETER;
    const char *full = k->path, *last = full;
    for (const char *p = full; *p; p++) if (*p == '\\') last = p + 1;
    const char *nm = cls == 3 ? full : last;
    u32 nl = nh_strlen(nm) * 2, hdr = cls == 3 ? 4 : cls == 0 ? 16 : 44, need = hdr + nl;
    if (res) *res = need;
    if (len < need) return len < hdr ? STATUS_BUFFER_TOO_SMALL : STATUS_BUFFER_OVERFLOW;
    nh_memset(buf, 0, hdr);
    if (cls == 3) FIELD(buf, 0, u32) = nl;
    else if (cls == 0) FIELD(buf, 12, u32) = nl;
    else {
        u32 nv = 0; for (regval_t *v = k->vals; v; v = v->next) nv++;
        FIELD(buf, 12, u32) = 44; FIELD(buf, 28, u32) = 0; FIELD(buf, 32, u32) = nv;
        FIELD(buf, 36, u32) = 128; FIELD(buf, 40, u32) = 4096;
        nl = 0; need = hdr;
    }
    for (u32 i = 0; i < nl / 2; i++) ((wchar *)(buf + hdr))[i] = (u8)nm[i];
    return 0;
}

/* RtlQueryRegistryValues: the table walk */
typedef struct { void *routine; u32 flags; wchar *name; void *ectx; u32 dtype; void *ddata; u32 dlen; } QTABLE;
static NTSTATUS direct_store(void *ectx, u32 type, const u8 *data, u32 len)
{
    if (type == REG_SZ || type == REG_EXPAND_SZ || type == REG_MULTI_SZ) {
        UNICODE_STRING *u = ectx;
        u32 n = len;
        if (!u->Buffer) {
            u->Buffer = nt_pool_alloc(n + 2, 0x56676552u);
            if (!u->Buffer) return STATUS_NO_MEMORY;
            u->MaximumLength = (u16)(n + 2);
        }
        if (n > u->MaximumLength) n = u->MaximumLength;
        nh_memcpy(u->Buffer, data, n);
        u->Length = (u16)n;
        while (u->Length >= 2 && !u->Buffer[u->Length / 2 - 1]) u->Length -= 2;
        return 0;
    }
    if (len <= 4 && type != REG_BINARY) { nh_memcpy(ectx, data, len); return 0; }
    /* larger data: the first ULONG of the buffer says how big it is */
    s32 cap = *(s32 *)ectx;
    if (cap < 0) { if ((u32)-cap < len) return STATUS_BUFFER_TOO_SMALL; nh_memcpy(ectx, data, len); return 0; }
    if ((u32)cap < len + 8) return STATUS_BUFFER_TOO_SMALL;
    FIELD(ectx, 0, u32) = len; FIELD(ectx, 4, u32) = type;
    nh_memcpy((u8 *)ectx + 8, data, len);
    return 0;
}
static NTSTATUS NTAPI RtlQueryRegistryValues(u32 rel, const wchar *path, QTABLE *t, void *ctx, void *env)
{
    (void)env;
    char p[256]; reg_rel_path(rel, path, p, sizeof p);
    regkey_t *k = reg_open(p, 1);
    regkey_t *top = k;
    for (; t->routine || t->name || (t->flags & 0x21); t++) {
        if (t->flags & 0x1) {             /* SUBKEY */
            char sub[64]; nh_w2a(sub, t->name, nh_wcslen(t->name), sizeof sub);
            char q[256]; nh_snprintf(q, sizeof q, "%s\\%s", top->path, sub);
            k = reg_open(q, 1);
            continue;
        }
        if (t->flags & 0x2) k = top;      /* TOPKEY */
        if (!t->name) {
            if (t->routine && !(t->flags & 0x8)) {
                /* "call for every value": enumerate them */
                for (regval_t *v = k->vals; v; v = v->next) {
                    wchar wn[64]; u32 i = 0; for (; v->name[i] && i < 63; i++) wn[i] = (u8)v->name[i]; wn[i] = 0;
                    NTSTATUS (NTAPI *fn)(wchar *, u32, void *, u32, void *, void *) = t->routine;
                    NTSTATUS s = fn(wn, v->type, v->data, v->len, ctx, t->ectx);
                    if (s) return s;
                }
            } else if (t->routine) {
                NTSTATUS (NTAPI *fn)(wchar *, u32, void *, u32, void *, void *) = t->routine;
                fn(NULL, REG_NONE, NULL, 0, ctx, t->ectx);
            }
            continue;
        }
        char n[64]; nh_w2a(n, t->name, nh_wcslen(t->name), sizeof n);
        u32 type, len; const u8 *data;
        int have = reg_get(k, n, &type, &data, &len);
        if (!have) {
            nh_log("  registry %s \\ %s : not set%s", k->path, n, (t->flags & 4) ? " (required)" : "");
            if (t->flags & 0x4) return STATUS_OBJECT_NAME_NOT_FOUND;
            if (t->dtype == REG_NONE) continue;
            type = t->dtype; data = t->ddata; len = t->dlen;
            if (!len && (type == REG_SZ || type == REG_EXPAND_SZ) && data) len = (nh_wcslen((const wchar *)data) + 1) * 2;
            else if (!len && type == REG_DWORD) len = 4;
        }
        if (t->flags & 0x20) {
            NTSTATUS s = direct_store(t->ectx, type, data, len);
            if (s) return s;
        } else if (t->routine) {
            NTSTATUS (NTAPI *fn)(wchar *, u32, void *, u32, void *, void *) = t->routine;
            NTSTATUS s = fn(t->name, type, (void *)data, len, ctx, t->ectx);
            if (s) return s;
        }
    }
    return 0;
}
static NTSTATUS NTAPI RtlWriteRegistryValue(u32 rel, const wchar *path, const wchar *name, u32 type, void *data, u32 len)
{
    char p[256]; reg_rel_path(rel, path, p, sizeof p);
    char n[64]; nh_w2a(n, name, nh_wcslen(name), sizeof n);
    regkey_t *k = reg_open(p, 1);
    nh_log("  registry write %s \\ %s (type %u)", k->path, n, type);
    return reg_put(k, n, type, data, len) ? 0 : STATUS_NO_MEMORY;
}
static NTSTATUS NTAPI RtlCreateRegistryKey(u32 rel, wchar *path)
{
    char p[256]; reg_rel_path(rel, path, p, sizeof p);
    return reg_open(p, 1) ? 0 : STATUS_NO_MEMORY;
}

/* ---- files: there is no Windows file system; report what was wanted ---- */
static NTSTATUS NTAPI ZwCreateFile(u32 *h, u32 acc, OBJECT_ATTRIBUTES *oa, IO_STATUS_BLOCK *io, void *alloc, u32 attr, u32 share, u32 disp, u32 opt, void *ea, u32 eal)
{
    (void)h; (void)acc; (void)alloc; (void)attr; (void)share; (void)opt; (void)ea; (void)eal;
    char p[256]; oa_path(oa, p, sizeof p);
    nh_log("  file open refused: %s (disposition %u)", p, disp);
    if (io) { io->Status = STATUS_OBJECT_NAME_NOT_FOUND; io->Information = 0; }
    return STATUS_OBJECT_NAME_NOT_FOUND;
}
static NTSTATUS NTAPI ZwOpenFile(u32 *h, u32 acc, OBJECT_ATTRIBUTES *oa, IO_STATUS_BLOCK *io, u32 share, u32 opt)
{ return ZwCreateFile(h, acc, oa, io, 0, 0, share, 1, opt, 0, 0); }
static NTSTATUS NTAPI ZwWriteFile(u32 h, u32 ev, void *apc, void *actx, IO_STATUS_BLOCK *io, void *buf, u32 len, void *off, u32 *key)
{ (void)h; (void)ev; (void)apc; (void)actx; (void)buf; (void)off; (void)key; if (io) { io->Status = 0; io->Information = len; } return 0; }
static NTSTATUS NTAPI ZwQueryInformationFile(u32 h, IO_STATUS_BLOCK *io, void *buf, u32 len, u32 cls)
{ (void)h; (void)io; (void)buf; (void)len; (void)cls; return STATUS_INVALID_PARAMETER; }
static NTSTATUS NTAPI ZwDeviceIoControlFile(u32 h, u32 ev, void *apc, void *actx, IO_STATUS_BLOCK *io, u32 code, void *in, u32 inl, void *out, u32 outl)
{
    (void)h; (void)ev; (void)apc; (void)actx; (void)in; (void)inl; (void)out; (void)outl;
    nh_log("  ZwDeviceIoControlFile(0x%x) refused", code);
    if (io) io->Status = STATUS_NOT_SUPPORTED;
    return STATUS_NOT_SUPPORTED;
}

/* sections: only \Device\PhysicalMemory, which is the identity here */
static NTSTATUS NTAPI ZwOpenSection(u32 *h, u32 acc, OBJECT_ATTRIBUTES *oa)
{
    (void)acc;
    char p[128]; oa_path(oa, p, sizeof p);
    if (!nh_stricmp(p, "\\Device\\PhysicalMemory")) { *h = h_new(H_SECTION, (void *)1); return 0; }
    nh_log("  section open refused: %s", p);
    return STATUS_OBJECT_NAME_NOT_FOUND;
}
static NTSTATUS NTAPI ZwCreateSection(u32 *h, u32 acc, OBJECT_ATTRIBUTES *oa, void *max, u32 prot, u32 attr, u32 file)
{ (void)h; (void)acc; (void)oa; (void)max; (void)prot; (void)attr; (void)file; nh_log("  ZwCreateSection refused"); return STATUS_NOT_SUPPORTED; }
static NTSTATUS NTAPI ZwMapViewOfSection(u32 sec, u32 proc, void **base, u32 zb, u32 commit, s64 *off, u32 *view, u32 inh, u32 at, u32 prot)
{
    (void)proc; (void)zb; (void)commit; (void)inh; (void)at; (void)prot;
    if (h_type(sec) != H_SECTION) return STATUS_INVALID_PARAMETER;
    u64 phys = off ? (u64)*off : 0;
    void *v = plat_map_phys(phys, view ? *view : 4096);
    nh_log("  map physical memory %llx (+%x) -> %p", phys, view ? *view : 0, v);
    if (!v) return STATUS_INVALID_PARAMETER;
    *base = v;
    return 0;
}
static NTSTATUS NTAPI ZwUnmapViewOfSection(u32 proc, void *base) { (void)proc; (void)base; return 0; }

static NTSTATUS NTAPI ZwOpenSymbolicLinkObject(u32 *h, u32 acc, OBJECT_ATTRIBUTES *oa)
{ (void)h; (void)acc; char p[128]; oa_path(oa, p, sizeof p); nh_log("  symbolic link open refused: %s", p); return STATUS_OBJECT_NAME_NOT_FOUND; }
static NTSTATUS NTAPI ZwQuerySymbolicLinkObject(u32 h, UNICODE_STRING *t, u32 *rl) { (void)h; (void)t; (void)rl; return STATUS_INVALID_PARAMETER; }
static NTSTATUS NTAPI ZwLoadDriver(UNICODE_STRING *s)
{
    char p[160]; us_to_a(s, p, sizeof p);
    u32 l = nh_strlen(p);
    if (l >= 7 && !nh_stricmp(p + l - 7, "DXGKrnl")) { nh_log("  ZwLoadDriver(DXGKrnl): the graphics kernel is NVHost itself, already running"); return 0xC000010Eu; }
    nh_log("  ZwLoadDriver(%s) refused", p);
    return STATUS_NOT_SUPPORTED;
}
static NTSTATUS NTAPI ZwUnloadDriver(UNICODE_STRING *s) { (void)s; return STATUS_NOT_SUPPORTED; }
static NTSTATUS NTAPI ZwOpenProcess(u32 *h, u32 acc, OBJECT_ATTRIBUTES *oa, void *cid) { (void)acc; (void)oa; (void)cid; *h = h_new(H_PROCESS, nt_fake_process()); return 0; }
static NTSTATUS NTAPI ZwQueryInformationProcess(u32 h, u32 cls, void *buf, u32 len, u32 *rl) { (void)h; (void)buf; (void)len; if (rl) *rl = 0; nh_log("  ZwQueryInformationProcess(class %u) refused", cls); return STATUS_INVALID_PARAMETER; }
static NTSTATUS NTAPI ZwQueryInformationToken(u32 h, u32 cls, void *buf, u32 len, u32 *rl) { (void)h; (void)buf; (void)len; if (rl) *rl = 0; nh_log("  ZwQueryInformationToken(class %u) refused", cls); return STATUS_INVALID_PARAMETER; }
static NTSTATUS NTAPI ZwPowerInformation(u32 lvl, void *in, u32 inl, void *out, u32 outl) { (void)in; (void)inl; (void)out; (void)outl; nh_log("  ZwPowerInformation(%u) refused", lvl); return STATUS_NOT_SUPPORTED; }

extern nh_image_t nh_driver_image;
static NTSTATUS NTAPI ZwQuerySystemInformation(u32 cls, u8 *buf, u32 len, u32 *rl)
{
    if (cls == 0) {                       /* SystemBasicInformation */
        if (rl) *rl = 44;
        if (len < 44) return 0xC0000004u;
        nh_memset(buf, 0, 44);
        FIELD(buf, 4, u32) = 156250; FIELD(buf, 8, u32) = 4096; FIELD(buf, 12, u32) = 0x40000;
        FIELD(buf, 16, u32) = 1; FIELD(buf, 20, u32) = 0x7FFFF; FIELD(buf, 24, u32) = 0x10000;
        FIELD(buf, 28, u32) = 0x10000; FIELD(buf, 32, u32) = 0x7FFEFFFF; FIELD(buf, 36, u32) = 1; buf[40] = 1;
        return 0;
    }
    if (cls == 11) {                      /* SystemModuleInformation */
        static const char *const names[] = { "\\SystemRoot\\system32\\ntoskrnl.exe", "\\SystemRoot\\system32\\hal.dll",
            "\\SystemRoot\\System32\\drivers\\dxgkrnl.sys", "\\SystemRoot\\System32\\DriverStore\\FileRepository\\nv_dispi.inf_x86\\nvlddmkm.sys" };
        u32 n = 4, need = 4 + n * 284;
        if (rl) *rl = need;
        if (len < need) return 0xC0000004u;
        nh_memset(buf, 0, need);
        FIELD(buf, 0, u32) = n;
        for (u32 i = 0; i < n; i++) {
            u8 *m = buf + 4 + i * 284;
            u32 base = i == 3 ? (u32)nh_driver_image.base : 0x00100000u * (i + 1);
            FIELD(m, 8, u32) = base; FIELD(m, 12, u32) = i == 3 ? nh_driver_image.size : 0x100000;
            FIELD(m, 20, u16) = (u16)i; FIELD(m, 22, u16) = (u16)i; FIELD(m, 24, u16) = 1;
            nh_strcpy0((char *)m + 28, names[i], 256);
            const char *nm = names[i], *last = nm; for (; *nm; nm++) if (*nm == '\\') last = nm + 1;
            FIELD(m, 26, u16) = (u16)(last - names[i]);
        }
        return 0;
    }
    if (rl) *rl = 0;
    nh_log("  ZwQuerySystemInformation(class %u) not provided", cls);
    return 0xC0000003u;   /* STATUS_INVALID_INFO_CLASS */
}

const nt_export_t nt_exports_reg[] = {
    EXP("nt", ZwOpenKey), EXP("nt", ZwCreateKey), EXP("nt", ZwClose), EXP("nt", ZwQueryValueKey), EXP("nt", ZwSetValueKey),
    EXP("nt", ZwDeleteValueKey), EXP("nt", ZwQueryKey), EXP("nt", RtlQueryRegistryValues), EXP("nt", RtlWriteRegistryValue),
    EXP("nt", RtlCreateRegistryKey), EXP("nt", ZwCreateFile), EXP("nt", ZwOpenFile), EXP("nt", ZwWriteFile),
    EXP("nt", ZwQueryInformationFile), EXP("nt", ZwDeviceIoControlFile), EXP("nt", ZwOpenSection), EXP("nt", ZwCreateSection),
    EXP("nt", ZwMapViewOfSection), EXP("nt", ZwUnmapViewOfSection), EXP("nt", ZwOpenSymbolicLinkObject),
    EXP("nt", ZwQuerySymbolicLinkObject), EXP("nt", ZwLoadDriver), EXP("nt", ZwUnloadDriver), EXP("nt", ZwOpenProcess),
    EXP("nt", ZwQueryInformationProcess), EXP("nt", ZwQueryInformationToken), EXP("nt", ZwPowerInformation),
    EXP("nt", ZwQuerySystemInformation),
    { 0, 0, 0 }
};
