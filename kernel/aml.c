#include <aml.h>

#define MAXDEPTH 12

typedef struct { const u8 *base, *end; aml_dev_t *dev; int *n; int max; } ctx_t;

static aml_dev_t devs[AML_MAXDEV];
static int       ndevs;

/* ---- what the scanner could not read (for `touchpad acpi`) ---------------
 * A real DSDT is tens of thousands of bytes of AML. When the walker meets an
 * opcode it does not know it gives up on that scope; these notes say where. */
#define AML_MAXSTOP 10
static struct { u32 off; u8 op, op2; u8 tbl; char path[30]; } stops[AML_MAXSTOP];
static int nstops, cur_tbl;
static struct { char sig[5]; u32 len; int ndev; } tbls[70];
static int ntbls;

static void note_stop(const void *cv, const u8 *p, const char *cur);

/* ---- names ------------------------------------------------------------- */

static int is_seg(const u8 *p)
{
    for (int i = 0; i < 4; i++) {
        u8 c = p[i];
        if (!((c >= 'A' && c <= 'Z') || c == '_' || (i && c >= '0' && c <= '9'))) return 0;
    }
    return 1;
}

/* Parse a NameString at p. Appends the resolved absolute path to out (size
 * of 44). Returns the number of bytes used, or 0 when this is not a name. */
static int name_resolve(const u8 *p, const u8 *end, const char *cur, char *out)
{
    const u8 *s = p;
    char tmp[44]; int tl;
    int root = 0, up = 0;

    if (s < end && *s == '\\') { root = 1; s++; }
    else while (s < end && *s == '^') { up++; s++; }
    int nseg = 0;
    if (s >= end) return 0;
    if (*s == 0x00) { s++; }
    else if (*s == 0x2E) { nseg = 2; s++; }
    else if (*s == 0x2F) { if (s + 1 >= end) return 0; nseg = s[1]; s += 2; }
    else if (is_seg(s)) nseg = 1;
    else return 0;
    if (nseg < 0 || nseg > 8 || s + nseg * 4 > end) return 0;

    /* start from the scope we are in, or from the root */
    tl = 0;
    if (!root) {
        while (cur[tl] && tl < 43) { tmp[tl] = cur[tl]; tl++; }
        while (up--) {                                  /* ^ : one level up */
            while (tl > 1 && tmp[tl - 1] != '.') tl--;
            if (tl > 1) tl--;
        }
    } else { tmp[tl++] = '\\'; }
    for (int i = 0; i < nseg; i++) {
        if (tl > 1 && tmp[tl - 1] != '\\' && tl < 43) tmp[tl++] = '.';
        else if (tl == 0 && tl < 43) tmp[tl++] = '\\';
        int L = 4;
        while (L > 1 && s[i * 4 + L - 1] == '_') L--;
        for (int k = 0; k < L && tl < 43; k++) tmp[tl++] = (char)s[i * 4 + k];
    }
    tmp[tl] = 0;
    for (int i = 0; i <= tl; i++) out[i] = tmp[i];
    return (int)(s + nseg * 4 - p);
}

/* package length: returns total length of the package (incl. the length
 * bytes), sets *hdr to the number of length bytes. 0 = invalid. */
static u32 pkglen(const u8 *p, const u8 *end, int *hdr)
{
    if (p >= end) return 0;
    int cnt = p[0] >> 6;
    if (p + 1 + cnt > end) return 0;
    u32 len;
    if (cnt == 0) len = p[0] & 0x3F;
    else { len = p[0] & 0x0F; for (int i = 0; i < cnt; i++) len |= (u32)p[1 + i] << (4 + 8 * i); }
    if (len < (u32)(1 + cnt) || p + len > end) return 0;
    *hdr = 1 + cnt;
    return len;
}

/* ---- constants ----------------------------------------------------------- */

/* An AML integer constant. Returns bytes used (0 if p is not one). */
static int aml_int(const u8 *p, const u8 *end, u32 *v)
{
    if (p >= end) return 0;
    switch (p[0]) {
    case 0x00: *v = 0; return 1;
    case 0x01: *v = 1; return 1;
    case 0xFF: *v = 0xFFFFFFFFu; return 1;
    case 0x0A: if (p + 2 > end) return 0; *v = p[1]; return 2;
    case 0x0B: if (p + 3 > end) return 0; *v = p[1] | (u32)p[2] << 8; return 3;
    case 0x0C: if (p + 5 > end) return 0; *v = p[1] | (u32)p[2] << 8 | (u32)p[3] << 16 | (u32)p[4] << 24; return 5;
    case 0x0E: if (p + 9 > end) return 0; *v = p[1] | (u32)p[2] << 8 | (u32)p[3] << 16 | (u32)p[4] << 24; return 9;
    }
    return 0;
}

/* "PNP0C50" from the compressed EISA id the compiler writes for _HID */
static void eisa(u32 v, char *out)
{
    u8 b0 = v & 0xFF, b1 = (v >> 8) & 0xFF, b2 = (v >> 16) & 0xFF, b3 = (v >> 24) & 0xFF;
    static const char hx[] = "0123456789ABCDEF";
    out[0] = (char)(((b0 >> 2) & 0x1F) + 0x40);
    out[1] = (char)((((b0 & 3) << 3) | (b1 >> 5)) + 0x40);
    out[2] = (char)((b1 & 0x1F) + 0x40);
    out[3] = hx[b2 >> 4]; out[4] = hx[b2 & 15]; out[5] = hx[b3 >> 4]; out[6] = hx[b3 & 15];
    out[7] = 0;
}

/* An id: EISA integer, or string. Returns bytes used (0 if neither). */
static int aml_id(const u8 *p, const u8 *end, char *out /* 10 */)
{
    if (p >= end) return 0;
    if (p[0] == 0x0C && p + 5 <= end) {
        u32 v = p[1] | (u32)p[2] << 8 | (u32)p[3] << 16 | (u32)p[4] << 24;
        eisa(v, out);
        return 5;
    }
    if (p[0] == 0x0D) {
        int i = 1, k = 0;
        while (p + i < end && p[i]) { if (k < 9) out[k++] = (char)p[i]; i++; }
        out[k] = 0;
        return p + i < end ? i + 1 : 0;
    }
    return 0;
}

static int is_hid_i2c(const char *s)
{
    return !strcmp(s, "PNP0C50") || !strcmp(s, "ACPI0C50");
}

/* ---- the data describing a device, found by shape ------------------------
 * The I2C connection, the memory range and the _DSM answer can sit in a
 * Name(), in a Method()'s local buffer or in a Field; instead of following
 * the AML, look for the resource descriptors themselves. They are
 * self-describing and long enough that a false match is not realistic. */
static void scan_bytes(const u8 *a, const u8 *b, aml_dev_t *d)
{
    static const u8 dsm_uuid[16] = { 0xF7,0xF6,0xDF,0x3C,0x67,0x42,0x55,0x45,0xAD,0x05,0xB3,0x0A,0x3D,0x89,0x38,0xDE };
    for (const u8 *p = a; p + 12 <= b; p++) {
        if (p[0] == 0x8E && !d->has_i2c && p + 18 <= b) {
            u32 dlen = p[10] | (u32)p[11] << 8;
            if (p[3] == 1 && p[5] == 1 && dlen >= 6 && dlen <= 64 && p + 12 + dlen < b) {
                const u8 *src = p + 12 + dlen;
                int ok = (*src == '\\' || (*src >= 'A' && *src <= 'Z'));
                int k = 0; while (ok && src + k < b && src[k] && k < 43) k++;
                if (ok && src + k < b && src[k] == 0 && k > 0) {
                    d->i2c_speed = p[12] | (u32)p[13] << 8 | (u32)p[14] << 16 | (u32)p[15] << 24;
                    d->i2c_addr  = (u16)(p[16] | p[17] << 8);
                    memcpy(d->i2c_src, src, (size_t)k); d->i2c_src[k] = 0;
                    d->has_i2c = 1;
                }
            }
        }
        if (p[0] == 0x86 && p[1] == 9 && p[2] == 0 && !d->mem_base && p + 12 <= b) {          /* Memory32Fixed */
            d->mem_base = p[4] | (u32)p[5] << 8 | (u32)p[6] << 16 | (u32)p[7] << 24;
            d->mem_len  = p[8] | (u32)p[9] << 8 | (u32)p[10] << 16 | (u32)p[11] << 24;
        }
        if (p[0] == 0x87 && p[1] == 23 && p[2] == 0 && p[3] == 0 && !d->mem_base && p + 26 <= b) {   /* DWordMemory */
            d->mem_base = p[10] | (u32)p[11] << 8 | (u32)p[12] << 16 | (u32)p[13] << 24;
            d->mem_len  = p[22] | (u32)p[23] << 8 | (u32)p[24] << 16 | (u32)p[25] << 24;
        }
        if (!d->has_hid_reg && p + 16 <= b && !memcmp(p, dsm_uuid, 16)) {
            /* the first "Return <integer>" after the HID-I2C UUID is function 1: the register */
            for (const u8 *q = p + 16; q + 2 < b && q < p + 200; q++) {
                u32 v;
                if (*q == 0xA4 && aml_int(q + 1, b, &v) && v < 0x10000) {
                    d->hid_reg = (u16)v; d->has_hid_reg = 1; break;
                }
            }
        }
    }
}

/* Name(FMCN, Package(){ hcnt, lcnt, sda }) */
static void take_counts(const u8 *p, const u8 *end, u16 *dst, u8 *flag)
{
    int hdr; u32 len;
    if (p >= end || *p != 0x12) return;
    len = pkglen(p + 1, end, &hdr);
    if (!len) return;
    const u8 *q = p + 1 + hdr, *pe = p + 1 + len;
    if (q >= pe || *q < 2) return;
    q++;
    u32 v[3] = { 0, 0, 0 };
    for (int i = 0; i < 3 && q < pe; i++) {
        int u = aml_int(q, pe, &v[i]);
        if (!u) return;
        q += u;
    }
    if (!v[0] || !v[1] || v[0] > 0xFFFF || v[1] > 0xFFFF) return;
    dst[0] = (u16)v[0]; dst[1] = (u16)v[1]; dst[2] = (u16)v[2]; *flag = 1;
}

static aml_dev_t *dev_for(ctx_t *c, const char *path, int create)
{
    for (int i = 0; i < *c->n; i++)
        if (aml_path_eq(c->dev[i].path, path)) return &c->dev[i];
    if (!create) return NULL;
    aml_dev_t *d;
    if (*c->n < c->max) d = &c->dev[(*c->n)++];
    else {
        /* full: reuse a record that holds nothing and is not an ancestor of
         * the path being added (ancestors are still being walked) */
        d = NULL;
        for (int i = 0; i < c->max && !d; i++) {
            aml_dev_t *r = &c->dev[i];
            if (r->hid[0] || r->cid[0] || r->has_adr || r->has_i2c || r->mem_base || r->has_ss || r->has_fm) continue;
            int L = 0; while (r->path[L]) L++;
            if (!strncmp(path, r->path, (size_t)L) && (path[L] == '.' || path[L] == 0)) continue;
            d = r;
        }
        if (!d) return NULL;
    }
    memset(d, 0, sizeof *d);
    for (int i = 0; i < 43 && path[i]; i++) d->path[i] = path[i];
    return d;
}

int aml_path_eq(const char *a, const char *b)
{
    /* segments are compared without their '_' padding, so "_SB_" == "_SB" */
    while (*a || *b) {
        while (*a == '_' && (a[1] == '.' || a[1] == 0 || a[1] == '_')) a++;
        while (*b == '_' && (b[1] == '.' || b[1] == 0 || b[1] == '_')) b++;
        if (*a != *b) return 0;
        if (!*a) break;
        a++; b++;
    }
    return 1;
}

/* ---- the walker ---------------------------------------------------------- */

static void walk(ctx_t *c, const u8 *p, const u8 *end, const char *cur, int depth)
{
    char path[44];
    if (depth > MAXDEPTH) return;

    while (p < end) {
        const u8 *t0 = p;
        int hdr, u;
        u32 len;
        aml_dev_t *d;

        switch (p[0]) {
        case 0x00: case 0xA3: p++; continue;                /* ZeroOp / NoOp */

        case 0x10:                                          /* Scope(name){...} */
            len = pkglen(p + 1, end, &hdr);
            if (!len) { note_stop(c, p, cur); p++; continue; }
            u = name_resolve(p + 1 + hdr, p + 1 + len, cur, path);
            if (!u) { p += 1 + len; continue; }
            if (path[1]) dev_for(c, path, 1);               /* a Scope may add data to a device from another table */
            walk(c, p + 1 + hdr + u, p + 1 + len, path, depth + 1);
            p += 1 + len;
            continue;

        case 0x5B:
            if (p + 2 > end) { note_stop(c, p, cur); p++; continue; }
            switch (p[1]) {
            case 0x82:                                      /* Device(name){...} */
                len = pkglen(p + 2, end, &hdr);
                if (!len) { note_stop(c, p, cur); p++; continue; }
                u = name_resolve(p + 2 + hdr, p + 2 + len, cur, path);
                if (!u) { p += 2 + len; continue; }
                dev_for(c, path, 1);
                walk(c, p + 2 + hdr + u, p + 2 + len, path, depth + 1);
                p += 2 + len;
                continue;
            case 0x80:                                      /* OpRegion(name, space, offset, length) */
            {   u32 v; const u8 *q = p + 2;
                u = name_resolve(q, end, cur, path); if (!u) { note_stop(c, p, cur); p++; continue; }
                q += u + 1;
                for (int arg = 0; arg < 2; arg++) {          /* offset and length: a number, or the NAME of one */
                    char tmp[44];
                    if (!(u = aml_int(q, end, &v)) && !(u = name_resolve(q, end, "", tmp))) { note_stop(c, p, cur); p++; goto next_op; }
                    q += u;
                }
                p = q; continue;
            }
            case 0x81: case 0x86: case 0x87: case 0x83: case 0x84: case 0x85:
                len = pkglen(p + 2, end, &hdr);
                if (!len) { note_stop(c, p, cur); p++; continue; }
                if (cur[0] && (d = dev_for(c, cur, 0))) scan_bytes(p, p + 2 + len, d);
                p += 2 + len; continue;
            case 0x01:                                      /* Mutex(name, flags) */
                u = name_resolve(p + 2, end, cur, path); if (!u) { note_stop(c, p, cur); p++; continue; }
                p += 2 + u + 1; continue;
            case 0x02:                                      /* Event(name) */
                u = name_resolve(p + 2, end, cur, path); if (!u) { note_stop(c, p, cur); p++; continue; }
                p += 2 + u; continue;
            default: note_stop(c, p, cur); p++; continue;
            }

        case 0x08:                                          /* Name(name, data) */
        {   const u8 *q = p + 1, *data;
            char nm[44];
            u = name_resolve(q, end, "", nm); if (!u) { note_stop(c, p, cur); p++; continue; }
            data = q + u;
            if (data >= end) { note_stop(c, p, cur); p++; continue; }
            d = dev_for(c, cur, 0);
            /* the last segment of the name, e.g. "_HID" */
            const char *seg = nm; for (const char *s = nm; *s; s++) if (*s == '.' || *s == '\\') seg = s + 1;
            if (d) {
                if (!strcmp(seg, "_HID")) { aml_id(data, end, d->hid); }
                else if (!strcmp(seg, "_CID")) {
                    if (!aml_id(data, end, d->cid) && *data == 0x12) {
                        int h2; u32 l2 = pkglen(data + 1, end, &h2);
                        if (l2) { const u8 *e = data + 1 + h2 + 1; aml_id(e, data + 1 + l2, d->cid); }
                    }
                }
                else if (!strcmp(seg, "_ADR")) { u32 v; if (aml_int(data, end, &v)) { d->adr = v; d->has_adr = 1; } }
                else if (!strcmp(seg, "SSCN")) take_counts(data, end, d->ss, &d->has_ss);
                else if (!strcmp(seg, "FMCN")) take_counts(data, end, d->fm, &d->has_fm);
                if (is_hid_i2c(d->hid) || is_hid_i2c(d->cid)) d->is_i2chid = 1;
            }
            /* skip the data object */
            switch (*data) {
            case 0x11: case 0x12: case 0x13:
                len = pkglen(data + 1, end, &hdr); if (!len) { note_stop(c, p, cur); p++; continue; }
                if (d) scan_bytes(data, data + 1 + len, d);
                p = data + 1 + len; break;
            case 0x0D: { const u8 *s = data + 1; while (s < end && *s) s++; if (s >= end) { note_stop(c, p, cur); p++; continue; } p = s + 1; break; }
            default:
                u = aml_int(data, end, &(u32){0});
                if (!u) {                                   /* a reference to another name, or something we do not know */
                    char tmp[44]; u = name_resolve(data, end, "", tmp);
                    if (!u) { note_stop(c, p, cur); p++; continue; }
                }
                p = data + u;
            }
            if (d && (is_hid_i2c(d->hid) || is_hid_i2c(d->cid))) d->is_i2chid = 1;
            continue;
        }

        case 0x14:                                          /* Method(name, flags){...}: not run, only searched */
            len = pkglen(p + 1, end, &hdr);
            if (!len) { note_stop(c, p, cur); p++; continue; }
            if ((d = dev_for(c, cur, 0))) scan_bytes(p, p + 1 + len, d);
            p += 1 + len; continue;

        case 0x06: {                                        /* Alias(source, alias) */
            char tmp[44];
            u = name_resolve(p + 1, end, cur, tmp); if (!u) { note_stop(c, p, cur); p++; continue; }
            int u2 = name_resolve(p + 1 + u, end, cur, tmp); if (!u2) { note_stop(c, p, cur); p++; continue; }
            p += 1 + u + u2; continue;
        }
        case 0x15: {                                        /* External(name, type, argc) */
            char tmp[44];
            u = name_resolve(p + 1, end, cur, tmp); if (!u) { note_stop(c, p, cur); p++; continue; }
            p += 1 + u + 2; continue;
        }
        case 0xA0: case 0xA1: case 0xA2:                    /* If/Else/While at namespace level: not followed */
            len = pkglen(p + 1, end, &hdr);
            if (!len) { note_stop(c, p, cur); p++; continue; }
            p += 1 + len; continue;
        default:
            note_stop(c, p, cur);
            p++;                                            /* something we do not understand: step over it, keep reading */
            continue;
        }
        (void)t0;
    next_op: ;
    }
}

static void note_stop(const void *cv, const u8 *p, const char *cur)
{
    const ctx_t *c = cv;
    if (nstops >= AML_MAXSTOP) return;
    stops[nstops].off = (u32)(p - c->base);
    stops[nstops].op = p[0];
    stops[nstops].op2 = (p + 1 < c->end) ? p[1] : 0;
    stops[nstops].tbl = (u8)cur_tbl;
    int i = 0; for (; cur[i] && i < 29; i++) stops[nstops].path[i] = cur[i];
    stops[nstops].path[i] = 0;
    nstops++;
}

void aml_parse(const u8 *tbl, u32 len, aml_dev_t *out, int *n, int max)
{
    if (!tbl || len < 36 + 2) return;
    ctx_t c = { tbl, tbl + len, out, n, max };
    walk(&c, tbl + 36, tbl + len, "\\", 0);
    /* a second pass settles the flags that depend on order (_CID after _HID...) */
    for (int i = 0; i < *n; i++)
        if (is_hid_i2c(out[i].hid) || is_hid_i2c(out[i].cid)) out[i].is_i2chid = 1;
}

const aml_dev_t *aml_scan(int *n)
{
    u32 len;
    const u8 *t;
    ndevs = 0; nstops = 0; ntbls = 0;
    if ((t = acpi_table_nth("DSDT", 0, &len))) {
        cur_tbl = ntbls;
        aml_parse(t, len, devs, &ndevs, AML_MAXDEV);
        memcpy(tbls[ntbls].sig, "DSDT", 5); tbls[ntbls].len = len; tbls[ntbls].ndev = ndevs; ntbls++;
    }
    for (int i = 0; i < 64 && ntbls < 70; i++) {
        if (!(t = acpi_table_nth("SSDT", i, &len))) break;
        cur_tbl = ntbls;
        aml_parse(t, len, devs, &ndevs, AML_MAXDEV);
        memcpy(tbls[ntbls].sig, "SSDT", 5); tbls[ntbls].len = len; tbls[ntbls].ndev = ndevs; ntbls++;
    }
    *n = ndevs;
    return devs;
}

static void dcat(char *dst, size_t cap, const char *s) { strncat(dst, s, cap); }
static void dnum(char *dst, size_t cap, u32 v, int base, int pad)
{
    char t[12]; utoa(v, t, base);
    for (int i = (int)strlen(t); i < pad; i++) dcat(dst, cap, "0");
    dcat(dst, cap, t);
}

/* Print what the scanner saw. One screen's worth. */
void aml_diag(void (*out)(const char *line))
{
    char l[100];
    int n;
    aml_scan(&n);
    int prev = 0;
    for (int i = 0; i < ntbls; i++) {
        l[0] = 0; dcat(l, sizeof l, "table "); dcat(l, sizeof l, tbls[i].sig); dcat(l, sizeof l, " ");
        dnum(l, sizeof l, tbls[i].len, 10, 0); dcat(l, sizeof l, " bytes, ");
        dnum(l, sizeof l, (u32)(tbls[i].ndev - prev), 10, 0); dcat(l, sizeof l, " new devices");
        prev = tbls[i].ndev; out(l);
    }
    for (int i = 0; i < nstops; i++) {
        l[0] = 0; dcat(l, sizeof l, "  gave up in table "); dnum(l, sizeof l, stops[i].tbl, 10, 0);
        dcat(l, sizeof l, " at 0x"); dnum(l, sizeof l, stops[i].off, 16, 0);
        dcat(l, sizeof l, ": opcode "); dnum(l, sizeof l, stops[i].op, 16, 2); dcat(l, sizeof l, " ");
        dnum(l, sizeof l, stops[i].op2, 16, 2); dcat(l, sizeof l, " in "); dcat(l, sizeof l, stops[i].path);
        out(l);
    }
    /* the interesting devices first: touchpad candidates, then I2C controllers, then the rest */
    int shown = 0;
    for (int pass = 0; pass < 3; pass++)
        for (int i = 0; i < ndevs && shown < 30; i++) {
            const aml_dev_t *d = &devs[i];
            int is_ctl = 0; for (const char *q = d->path; *q; q++) if (q[0] == 'I' && q[1] == '2' && q[2] == 'C') { is_ctl = 1; break; }
            int want = pass == 0 ? (d->is_i2chid || d->has_i2c) : pass == 1 ? (!d->is_i2chid && !d->has_i2c && is_ctl)
                                                                         : (!d->is_i2chid && !d->has_i2c && !is_ctl && (d->hid[0] || d->cid[0]));
            if (!want) continue;
            if (pass == 2 && shown >= 24) continue;
            l[0] = 0; dcat(l, sizeof l, d->path); dcat(l, sizeof l, "  ");
            dcat(l, sizeof l, d->hid[0] ? d->hid : "-");
            if (d->cid[0]) { dcat(l, sizeof l, "/"); dcat(l, sizeof l, d->cid); }
            if (d->has_adr) { dcat(l, sizeof l, " adr="); dnum(l, sizeof l, d->adr, 16, 0); }
            if (d->mem_base) { dcat(l, sizeof l, " mem="); dnum(l, sizeof l, d->mem_base, 16, 0); }
            if (d->has_i2c) { dcat(l, sizeof l, " i2c@"); dnum(l, sizeof l, d->i2c_addr, 16, 0); dcat(l, sizeof l, " on "); dcat(l, sizeof l, d->i2c_src); }
            out(l); shown++;
        }
    { char t[12]; l[0] = 0; dcat(l, sizeof l, "devices read: "); dnum(l, sizeof l, (u32)ndevs, 10, 0); out(l); (void)t; }
}
