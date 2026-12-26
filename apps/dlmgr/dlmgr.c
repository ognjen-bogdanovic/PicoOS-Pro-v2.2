/* dlmgr.c -- Download Manager for PicoOS, written from scratch.
 *
 * A queue of downloads in the spirit of the big desktop download managers:
 *   - segmented downloads: every file is fetched in pieces (the first
 *     256 KB tells the size, then 8 MB pieces), two at a time, streamed by
 *     the kernel straight into the file on the USB stick - no size limit
 *     except the free space (and 4 GB per file);
 *   - real pause and resume: finished pieces are kept, only the missing
 *     ones are fetched again;
 *   - automatic retries with back-off for pieces that fail;
 *   - a link grabber: "Import" collects every http(s) link from a text file;
 *   - speed, ETA, a parallel-download limit and a list kept across reboots;
 *   - servers without range support fall back to one streamed download.
 * Finished files are saved to the stick and survive a reboot.
 */
#include "picoapp.h"

/* ------------------------------------------------------------ helpers -- */
static int slen(const char *s) { int n = 0; while (s && s[n]) n++; return n; }
static void scpy(char *d, const char *s, int max) { int i = 0; if (max <= 0) return; for (; s && s[i] && i < max - 1; i++) d[i] = s[i]; d[i] = 0; }
static void scat(char *d, const char *s, int max) { int n = slen(d); scpy(d + n, s, max - n); }
static int sncmp_i(const char *a, const char *b, int n)
{
    for (int i = 0; i < n; i++) {
        int x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y || !x) return x - y;
    }
    return 0;
}
static int seq(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static void mset(void *d, int c, u32 n) { u8 *p = d; while (n--) *p++ = (u8)c; }
static void mcpy(void *d, const void *s, u32 n) { u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; }
static void utoa_(u32 v, char *b) { char t[12]; int n = 0; do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v); int i = 0; while (n) b[i++] = t[--n]; b[i] = 0; }
static void fmt_kb(u32 kb, char *out);
static void fmt_bytes(u32 v, char *out)
{
    char t[16];
    if (v >= 1024u * 1024u * 1024u) { fmt_kb(v / 1024u, out); return; }
    if (v >= 1024 * 1024) {
        u32 whole = v / (1024 * 1024), frac = (v % (1024 * 1024)) * 10 / (1024 * 1024);
        utoa_(whole, out); scat(out, ".", 16); utoa_(frac, t); scat(out, t, 16); scat(out, " MB", 16);
    } else if (v >= 1024) { utoa_(v / 1024, out); scat(out, " KB", 16); }
    else { utoa_(v, out); scat(out, " B", 16); }
}
static void fmt_kb(u32 kb, char *out)
{
    char t[16];
    if (kb >= 1024u * 1024u) {
        u32 whole = kb / (1024u * 1024u), frac = (kb % (1024u * 1024u)) * 10u / (1024u * 1024u);
        utoa_(whole, out); scat(out, ".", 16); utoa_(frac, t); scat(out, t, 16); scat(out, " GB", 16);
    } else if (kb >= 1024u) {
        u32 whole = kb / 1024u, frac = (kb % 1024u) * 10u / 1024u;
        utoa_(whole, out); scat(out, ".", 16); utoa_(frac, t); scat(out, t, 16); scat(out, " MB", 16);
    } else { utoa_(kb, out); scat(out, " KB", 16); }
}
static void fmt_time(u32 s, char *out)
{
    char t[12];
    out[0] = 0;
    if (s >= 3600) { utoa_(s / 3600, out); scat(out, "h ", 16); s %= 3600; utoa_(s / 60, t); scat(out, t, 16); scat(out, "m", 16); return; }
    utoa_(s / 60, out); scat(out, ":", 16);
    utoa_(s % 60, t); if (s % 60 < 10) scat(out, "0", 16); scat(out, t, 16);
}

/* ------------------------------------------------------------ drawing -- */
static u8 *fb; static int FW, FH, fcap;
#define CUBE(r, g, b) (80 + ((r) * 6 + (g)) * 4 + (b))
#define GREY(n) (176 + (n))            /* 0..23 dark -> light */
enum {
    C_BG = GREY(22), C_PANEL = 15, C_LINE = GREY(17), C_TEXT = 0, C_DIM = GREY(9),
    C_HEAD = CUBE(0, 1, 2), C_ACC = CUBE(0, 3, 3), C_ACC2 = CUBE(0, 2, 3), C_OK = CUBE(0, 4, 1),
    C_BAD = CUBE(5, 0, 0), C_WARN = CUBE(5, 3, 0), C_SEL = CUBE(3, 4, 3), C_BAR = GREY(19), C_WHITE = 15
};
static void rect(int x, int y, int w, int h, int c)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > FW) w = FW - x;
    if (y + h > FH) h = FH - y;
    if (w <= 0 || h <= 0) return;
    for (int j = 0; j < h; j++) mset(fb + (y + j) * FW + x, c, (u32)w);
}
static void frame(int x, int y, int w, int h, int c) { rect(x, y, w, 1, c); rect(x, y + h - 1, w, 1, c); rect(x, y, 1, h, c); rect(x + w - 1, y, 1, h, c); }
static int text(int x, int y, const char *s, int fg, int maxw)
{
    int x0 = x;
    for (; *s; s++) {
        if (maxw > 0 && x - x0 + 8 > maxw) break;
        const u8 *g = api->glyph_rows((u8)*s);
        if (g && x >= 0 && x + 8 <= FW)
            for (int r = 0; r < 16; r++) {
                if (y + r < 0 || y + r >= FH) continue;
                u8 b = g[r], *d = fb + (y + r) * FW + x;
                for (int k = 0; k < 8; k++) if (b & (0x80 >> k)) d[k] = (u8)fg;
            }
        x += 8;
    }
    return x - x0;
}
static void text_fit(int x, int y, const char *s, int fg, int maxw)
{
    int n = slen(s), fit = maxw / 8;
    if (n <= fit) { text(x, y, s, fg, 0); return; }
    if (fit < 4) return;
    char t[160]; int h = (fit - 3) / 2;
    scpy(t, s, h + 1); scat(t, "...", 160); scat(t, s + n - (fit - 3 - h), 160);
    text(x, y, t, fg, 0);
}
typedef struct { int x, y, w, h; } box_t;
static int inside(box_t b, int x, int y) { return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h; }
static int mx, my, mb;
static void button(box_t b, const char *label, int enabled, int primary)
{
    int hot = enabled && inside(b, mx, my);
    int bg = !enabled ? GREY(19) : primary ? (hot ? C_ACC : C_ACC2) : (hot ? GREY(20) : C_PANEL);
    rect(b.x, b.y, b.w, b.h, bg);
    frame(b.x, b.y, b.w, b.h, primary && enabled ? C_HEAD : C_LINE);
    int tw = slen(label) * 8;
    text(b.x + (b.w - tw) / 2, b.y + (b.h - 16) / 2, label, !enabled ? GREY(13) : primary ? C_WHITE : C_TEXT, 0);
}

/* ---------------------------------------------------------- downloads -- */
#define CHUNK (256u * 1024u)                  /* piece 0: tells the size     */
#define PIECE (8u * 1024u * 1024u)            /* every later piece           */
#define MAXFILE 0xFFFFFFFFu                   /* 4 GB: sizes are 32-bit      */
#define MAXD 24
#define MAXJOBS 3
#define SEGS 2
enum { S_QUEUED, S_ACTIVE, S_PAUSED, S_DONE, S_FAILED };
static const char *state_name[] = { "Queued", "Downloading", "Paused", "Finished", "Failed" };
enum { J_RANGE, J_FETCH };
typedef struct { int handle, kind; u32 chunk, got; } job_t;
typedef struct {
    int used, state, named;     /* named: the user chose the file name */
    char url[2048];
    char name[128];             /* "Downloads/file.ext"                    */
    char srv[96];               /* the name the server gave (if any)      */
    char msg[64];
    u32 total, got, done_bytes;
    int fh;                     /* file handle on the stick (0 = none)    */
    int plain;                  /* server without ranges: one stream      */
    u8 *chunks;                 /* 0 missing, 1 loading, 2 done           */
    u32 nchunks;
    job_t jobs[SEGS]; int njobs;
    u8 *first;                  /* piece 0 before the size is known */
    int tries; u32 retry_at;
    u32 speed, win_bytes, win_start;
    u32 started;
} dl_t;
static dl_t D[MAXD];
static int nd, sel = -1, top;
static int max_parallel = 2;
static char input[2048]; static int ilen, icur;
static char note[96]; static u32 note_t;
static int list_dirty;

static void set_note(const char *s) { scpy(note, s, sizeof note); note_t = api->ms(); }

static u32 piece_start(u32 c) { return c == 0 ? 0 : CHUNK + (c - 1) * PIECE; }
static u32 piece_len(dl_t *d, u32 c)
{
    u32 st = piece_start(c), n = c == 0 ? CHUNK : PIECE;
    return st >= d->total ? 0 : (d->total - st < n ? d->total - st : n);
}

/* free space on the stick in KB; 0 = no USB storage */
static int usb_space(u32 *free_kb, u32 *largest_kb)
{
    u32 f = 0, l = 0, t = 0;
    int k = api->storage(&f, &l, &t);
    *free_kb = f; *largest_kb = l;
    return k;
}
static void space_msg(char *m, u32 need)
{
    char a[16], b[16];
    u32 fr = 0, lg = 0;
    usb_space(&fr, &lg);
    fmt_bytes(need, a); fmt_kb(lg, b);
    scpy(m, "No room on USB: ", 64); scat(m, a, 64);
    scat(m, " needed, ", 64); scat(m, b, 64); scat(m, " free", 64);
}
static int jobs_running(void) { int n = 0; for (int i = 0; i < nd; i++) n += D[i].njobs; return n; }
static int active_count(void) { int n = 0; for (int i = 0; i < nd; i++) if (D[i].state == S_ACTIVE) n++; return n; }

static void cancel_job(job_t *j)
{
    if (j->kind == J_RANGE) api->net_range_cancel(j->handle);
    else api->net_fetch_cancel(j->handle);
}
static void free_data(dl_t *d)
{
    for (int i = 0; i < d->njobs; i++) cancel_job(&d->jobs[i]);
    d->njobs = 0;
    if (d->fh) api->file_abort(d->fh);
    d->fh = 0;
    if (d->chunks) api->free(d->chunks);
    if (d->first) api->free(d->first);
    d->chunks = d->first = 0;
    d->plain = 0; d->done_bytes = 0;
}
static int name_taken(const char *n, dl_t *self)
{
    if (api->fs_size(n, 0) >= 0) return 1;
    for (int i = 0; i < nd; i++) if (&D[i] != self && D[i].used && seq(D[i].name, n)) return 1;
    return 0;
}
#define DLDIR "Downloads/"
#define NAMEMAX 128
/* the file part of a path, for showing */
static const char *base_of(const char *n) { const char *b = n; for (; *n; n++) if (*n == '/') b = n + 1; return b; }
/* keep a name safe for the file system; keeps the extension when cut */
static void clean_name(const char *in, char *out, int max)
{
    char t[NAMEMAX]; int n = 0;
    for (const char *q = in; *q && n < NAMEMAX - 1; q++) {
        char c = *q;
        if (c == '%' && q[1] && q[2]) {
            int h = 0;
            for (int k = 1; k <= 2; k++) { char x = q[k]; h = h * 16 + (x >= '0' && x <= '9' ? x - '0' : x >= 'a' && x <= 'f' ? x - 'a' + 10 : x >= 'A' && x <= 'F' ? x - 'A' + 10 : 0); }
            c = (char)h; q += 2;
        }
        if (c == '+') c = ' ';
        if (c < 32 || c > 126 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') continue;
        if (c == ' ' && (n == 0 || t[n - 1] == ' ')) continue;
        t[n++] = c;
    }
    while (n && (t[n - 1] == ' ' || t[n - 1] == '.')) n--;
    t[n] = 0;
    if (n >= max) {                          /* too long: keep the extension */
        int dot = -1; for (int i = n - 1; i > 0 && i > n - 12; i--) if (t[i] == '.') { dot = i; break; }
        int el = dot > 0 ? n - dot : 0;
        int keep = max - 1 - el;
        if (keep < 1) keep = 1;
        char r[NAMEMAX]; scpy(r, t, keep + 1); if (el) scat(r, t + dot, NAMEMAX);
        scpy(out, r, max); return;
    }
    scpy(out, t, max);
}
static void name_from_url(const char *u, char *out)
{
    const char *s = u, *last = 0, *q, *query = 0;
    if (!sncmp_i(s, "https://", 8)) s += 8; else if (!sncmp_i(s, "http://", 7)) s += 7;
    for (q = s; *q && *q != '?' && *q != '#'; q++) if (*q == '/') last = q + 1;
    if (*q == '?') query = q + 1;
    char seg[NAMEMAX] = "";
    if (last) { int n = 0; for (q = last; *q && *q != '?' && *q != '#' && n < NAMEMAX - 1; q++) seg[n++] = *q; seg[n] = 0; }
    /* ?filename=x or ?file=x beats a script name like download.php */
    if (query) {
        for (q = query; *q; q++) if ((q == query || q[-1] == '&') && (!sncmp_i(q, "filename=", 9) || !sncmp_i(q, "file=", 5))) {
            const char *v = q + (q[4] == '=' ? 5 : 9); int n = 0;
            while (v[n] && v[n] != '&' && n < NAMEMAX - 1) { seg[n] = v[n]; n++; }
            seg[n] = 0; break;
        }
    }
    char t[NAMEMAX];
    clean_name(seg, t, NAMEMAX - 12);
    if (!t[0] || seq(t, "uc") || seq(t, "download")) {
        /* Google Drive style links: the server tells the real name later */
        const char *id = 0;
        for (q = u; *q; q++) if ((q == u || q[-1] == '?' || q[-1] == '&') && !sncmp_i(q, "id=", 3)) { id = q + 3; break; }
        scpy(t, "download", NAMEMAX);
        if (id) { scat(t, "-", NAMEMAX); int k = slen(t); for (int i = 0; id[i] && id[i] != '&' && i < 10; i++) t[k++] = id[i]; t[k] = 0; }
        scat(t, ".bin", NAMEMAX);
    }
    scpy(out, DLDIR, NAMEMAX); scat(out, t, NAMEMAX);
}
static void unique_name(dl_t *d)
{
    char base[NAMEMAX], ext[16] = "", t[NAMEMAX];
    scpy(base, d->name, NAMEMAX);
    int dot = -1; for (int i = slen(base) - 1; i > 0 && base[i] != '/'; i--) if (base[i] == '.') { dot = i; break; }
    if (dot > 0 && slen(base + dot) < 12) { scpy(ext, base + dot, 16); base[dot] = 0; }
    if (!name_taken(d->name, d)) return;
    for (int k = 1; k < 1000; k++) {
        char num[8]; utoa_((u32)k, num);
        scpy(t, base, NAMEMAX - 1 - slen(ext) - slen(num) - 3);
        scat(t, " (", NAMEMAX); scat(t, num, NAMEMAX); scat(t, ")", NAMEMAX); scat(t, ext, NAMEMAX);
        if (!name_taken(t, d)) { scpy(d->name, t, NAMEMAX); return; }
    }
}
/* "HTTP/1.1 200 OK\nfilename=x.exe": remember the name the server gave */
static void take_server_name(dl_t *d, const char *status)
{
    for (const char *p = status; *p; p++)
        if (*p == '\n' && !sncmp_i(p + 1, "filename=", 9)) {
            char t[NAMEMAX]; clean_name(p + 10, t, 96);
            if (t[0]) scpy(d->srv, t, sizeof d->srv);
            return;
        }
}
/* use the server's name for a file that was named after a link */
static void apply_server_name(dl_t *d)
{
    if (!d->srv[0] || d->named) return;
    char n[NAMEMAX]; scpy(n, DLDIR, NAMEMAX); scat(n, d->srv, NAMEMAX);
    if (seq(n, d->name)) return;
    scpy(d->name, n, NAMEMAX);
}

/* the list survives a reboot: state|name|url per line */
#define LISTFILE "dlmgr.lst"
static void save_list(void)
{
    u32 cap = 64 + (u32)nd * 600, n = 0;
    char *b = api->malloc(cap);
    if (!b) return;
    for (int i = 0; i < nd; i++) {
        dl_t *d = &D[i];
        char st = d->state == S_DONE ? 'D' : d->state == S_FAILED ? 'F' : 'P';
        b[n++] = st; b[n++] = '|';
        for (int k = 0; d->name[k]; k++) b[n++] = d->name[k];
        b[n++] = '|';
        char sz[12]; utoa_(d->total, sz); for (int k = 0; sz[k]; k++) b[n++] = sz[k];
        b[n++] = '|';
        for (int k = 0; d->url[k]; k++) b[n++] = d->url[k];
        b[n++] = '\n';
    }
    if (n == 0) { if (api->fs_delete) api->fs_delete(LISTFILE); }
    else api->fs_write(LISTFILE, b, n);
    api->free(b);
    list_dirty = 0;
}
static int add_url(const char *u, const char *name, int st, u32 total);
static void load_list(void)
{
    u32 sz = 0;
    const char *m = api->fsmap(LISTFILE, &sz);
    char *b = 0;
    if (!m) {
        b = api->malloc(32 * 1024);
        if (!b) return;
        int n = api->fs_read(LISTFILE, b, 32 * 1024 - 1);
        if (n <= 0) { api->free(b); return; }
        sz = (u32)n; m = b;
    }
    u32 p = 0;
    while (p < sz) {
        static char line[2300]; int n = 0;
        while (p < sz && m[p] != '\n') { if (n < 2299) line[n++] = m[p]; p++; }
        p++;
        line[n] = 0;
        if (n < 5 || line[1] != '|') continue;
        char *nm = line + 2, *bar = nm; while (*bar && *bar != '|') bar++;
        if (!*bar) continue;
        *bar = 0;
        char *szs = bar + 1, *bar2 = szs; while (*bar2 && *bar2 != '|') bar2++;
        if (!*bar2) continue;
        *bar2 = 0;
        u32 tot = (u32)api_atoi(szs);
        int st = line[0] == 'D' ? S_DONE : line[0] == 'F' ? S_FAILED : S_PAUSED;
        add_url(bar2 + 1, nm, st, tot);
    }
    if (b) api->free(b);
    list_dirty = 0;
}

/* Google Drive answers .exe files and big files with a "can't scan this
 * file for viruses" web page instead of the file. Any Drive share link is
 * therefore rewritten to the direct download address that skips that page
 * (confirm=t), which also sends the real file name and supports ranges. */
static int idchar(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'; }
static int drive_link(const char *u, char *out)
{
    const char *h = u;
    if (!sncmp_i(h, "https://", 8)) h += 8; else if (!sncmp_i(h, "http://", 7)) h += 7; else return 0;
    if (sncmp_i(h, "drive.google.com/", 17) && sncmp_i(h, "docs.google.com/", 16) &&
        sncmp_i(h, "drive.usercontent.google.com/", 29)) return 0;
    const char *id = 0;
    for (const char *q = h; *q; q++) {
        if ((q[0] == '?' || q[0] == '&') && q[1] == 'i' && q[2] == 'd' && q[3] == '=') { id = q + 4; break; }
        if (!sncmp_i(q, "/file/d/", 8)) { id = q + 8; break; }
    }
    if (!id) return 0;
    int n = 0; while (idchar(id[n])) n++;
    if (n < 10 || n > 80) return 0;
    scpy(out, "https://drive.usercontent.google.com/download?id=", 160);
    int l = slen(out); for (int i = 0; i < n; i++) out[l + i] = id[i]; out[l + n] = 0;
    scat(out, "&export=download&confirm=t", 160);
    return 1;
}

/* Share pages of other file hosts, turned into their direct download:
 *   Dropbox  ...?dl=0           -> ...?dl=1 (the file instead of a preview)
 *   GitHub   github.com/u/r/blob/... -> github.com/u/r/raw/...       */
static int share_link(const char *u, char *out)
{
    const char *h = u;
    if (!sncmp_i(h, "https://", 8)) h += 8; else if (!sncmp_i(h, "http://", 7)) h += 7; else return 0;
    int n = slen(u);
    if (n >= 2000) return 0;
    if (!sncmp_i(h, "www.dropbox.com/", 16) || !sncmp_i(h, "dropbox.com/", 12)) {
        scpy(out, u, 2048);
        for (char *q = out; *q; q++)
            if ((q[0] == '?' || q[0] == '&') && !sncmp_i(q + 1, "dl=0", 4)) { q[4] = '1'; return 1; }
        for (const char *q = out; *q; q++) if ((q[0] == '?' || q[0] == '&') && !sncmp_i(q + 1, "dl=1", 4)) return 0;
        int has_q = 0; for (const char *q = out; *q; q++) if (*q == '?') has_q = 1;
        scat(out, has_q ? "&dl=1" : "?dl=1", 2048);
        return 1;
    }
    if (!sncmp_i(h, "github.com/", 11)) {
        const char *b = 0; int slashes = 0;
        for (const char *q = h + 11; *q; q++) {
            if (*q == '/') { slashes++; if (slashes == 2) { if (!sncmp_i(q, "/blob/", 6)) b = q; break; } }
        }
        if (!b) return 0;
        int pre = (int)(b - u);
        for (int i = 0; i < pre; i++) out[i] = u[i];
        out[pre] = 0; scat(out, "/raw/", 2048); scat(out, b + 6, 2048);
        return 1;
    }
    return 0;
}

static int add_url(const char *u, const char *name, int st, u32 total)
{
    while (*u == ' ') u++;
    static char fixed[2048];
    if (sncmp_i(u, "http://", 7) && sncmp_i(u, "https://", 8)) {
        int dot = 0, bad = 0; for (const char *q = u; *q && *q != '/'; q++) { if (*q == '.') dot = 1; if (*q == ':' && !(q[1] >= '0' && q[1] <= '9')) bad = 1; if (*q == ' ') bad = 1; }
        if (!dot || bad || slen(u) > 2000) { set_note("That is not a web link (it must look like https://site.com/file)."); return -1; }
        scpy(fixed, "https://", sizeof fixed); scat(fixed, u, sizeof fixed); u = fixed;
    }
    char gd[160];
    if (drive_link(u, gd)) u = gd;
    static char sl[2048];
    if (share_link(u, sl)) u = sl;
    if (slen(u) >= 2047) { set_note("That link is too long."); return -1; }
    for (int i = 0; i < nd; i++) if (seq(D[i].url, u) && D[i].state != S_DONE) { set_note("That link is already in the list."); return -1; }
    if (nd >= MAXD) {
        /* make room by forgetting the oldest finished entry */
        int f = -1; for (int i = 0; i < nd; i++) if (D[i].state == S_DONE) { f = i; break; }
        if (f < 0) { set_note("The list is full. Remove some downloads first."); return -1; }
        free_data(&D[f]);
        for (int i = f; i + 1 < nd; i++) D[i] = D[i + 1];
        nd--;
        mset(&D[nd], 0, sizeof D[nd]);
    }
    dl_t *d = &D[nd++];
    mset(d, 0, sizeof *d);
    d->used = 1; d->state = st; d->total = total;
    if (st == S_DONE) d->got = total;
    scpy(d->url, u, sizeof d->url);
    if (name && *name) {
        char t[NAMEMAX]; clean_name(base_of(name), t, NAMEMAX - 12);
        if (name != base_of(name)) scpy(d->name, name, NAMEMAX);   /* from the saved list */
        else { scpy(d->name, DLDIR, NAMEMAX); scat(d->name, t, NAMEMAX); d->named = st == S_QUEUED; }
    } else name_from_url(u, d->name);
    if (st == S_QUEUED) unique_name(d);
    scpy(d->msg, st == S_PAUSED ? "Resume to continue" : "", sizeof d->msg);
    list_dirty = 1;
    return nd - 1;
}

static void fail(dl_t *d, const char *why)
{
    free_data(d);
    d->state = S_FAILED;
    scpy(d->msg, why, sizeof d->msg);
    list_dirty = 1;
}
static void http_error(int rc, char *out)
{
    const char *s;
    switch (rc) {
    case -40: s = "The server does not allow resuming"; break;
    case -41: s = "The server sent an unexpected size"; break;
    case -42: s = "The connection broke off"; break;
    case -43: s = "No room on USB"; break;
    case -46: s = "Could not write to the USB stick"; break;
    case -5: s = "Out of memory"; break;
    case -12: s = "Network busy"; break;
    case -20: s = "No internet: no network address (cable? DHCP?)"; break;
    case -21: s = "That link is not valid"; break;
    case -22: s = "Too many redirects"; break;
    case -23: s = "The server did not answer properly"; break;
    case -2: s = "Website not found (DNS failed)"; break;
    case -3: s = "Could not connect to the server"; break;
    case -4: s = "The connection was closed while sending"; break;
    case -10: s = "Secure connection (HTTPS) failed"; break;
    case -45: s = "Cancelled"; break;
    default: s = 0;
    }
    if (s) { scpy(out, s, 64); return; }
    char n[12]; utoa_((u32)(rc < 0 ? -rc : rc), n);
    scpy(out, "Network error ", 64); if (rc < 0) scat(out, "-", 64); scat(out, n, 64);
}

/* A link that answers with a web page (a "click here to download" page,
 * a login page, a virus-scan warning) instead of the file itself. */
static int lower_c(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static int starts_ci(const char *p, int n, const char *w)
{
    int i = 0;
    for (; w[i]; i++) if (i >= n || lower_c((u8)p[i]) != w[i]) return 0;
    return 1;
}
static int looks_html(const char *p, int n)
{
    int i = 0;
    if (n >= 3 && (u8)p[0] == 0xEF && (u8)p[1] == 0xBB && (u8)p[2] == 0xBF) i = 3;
    while (i < n && (p[i] == ' ' || p[i] == '\t' || p[i] == '\r' || p[i] == '\n')) i++;
    return starts_ci(p + i, n - i, "<!doctype html") || starts_ci(p + i, n - i, "<html") ||
           starts_ci(p + i, n - i, "<head") || starts_ci(p + i, n - i, "<!-- ");
}
static int wants_html(const char *name)
{
    const char *dot = 0;
    for (const char *q = name; *q; q++) if (*q == '.') dot = q;
    return dot && (!sncmp_i(dot, ".htm", 4) || !sncmp_i(dot, ".xhtml", 6));
}
static const char *WEBPAGE_MSG = "Link gives a web page, not a file";
static void webpage_note(void)
{
    set_note("That link opens a web page. Use the direct download link of the file.");
}

static void finish(dl_t *d)
{
    int r = api->file_finish(d->fh, d->total);
    d->fh = 0;                       /* finished or dropped by the kernel */
    if (r < 0) {
        fail(d, r == -3 ? "USB storage is full - nothing was saved" : "Could not save the file");
        return;
    }
    /* a one-stream download learns the real name only at the end */
    if (d->srv[0] && !d->named && api->version >= 31 && api->fs_rename) {
        char old[NAMEMAX]; scpy(old, d->name, NAMEMAX);
        apply_server_name(d);
        if (!seq(old, d->name)) { unique_name(d); if (api->fs_rename(old, d->name) < 0) scpy(d->name, old, NAMEMAX); }
    }
    free_data(d);
    if (d->plain && !wants_html(d->name) && api->fs_read_at) {
        char head[64]; int n = api->fs_read_at(d->name, 0, head, sizeof head);
        if (n > 0 && looks_html(head, n)) {
            if (api->fs_delete) api->fs_delete(d->name);
            d->state = S_FAILED; scpy(d->msg, WEBPAGE_MSG, sizeof d->msg);
            list_dirty = 1; webpage_note();
            return;
        }
    }
    d->state = S_DONE;
    d->got = d->total;
    scpy(d->msg, "Saved in Downloads as ", 64); scat(d->msg, base_of(d->name), 64);
    list_dirty = 1;
    char n[96]; scpy(n, "Finished: ", 96); scat(n, base_of(d->name), 96); scat(n, " (in Downloads)", 96); set_note(n);
    api->beep(880, 40);
}

/* the stick gets a file of exactly `total` bytes, reserved before any of
 * the remaining data arrives */
static int open_file(dl_t *d, u32 total)
{
    unique_name(d);
    int h = api->file_create(d->name, total);
    if (h == -2) { char m[64]; space_msg(m, total); fail(d, m); return -1; }
    if (h == -4) { fail(d, "USB storage unavailable - nothing would be saved"); return -1; }
    if (h < 0) { fail(d, "Could not create the file on USB"); return -1; }
    d->fh = h;
    return 0;
}

/* servers without byte ranges: the whole file in one kernel stream */
static void plain_download(dl_t *d)
{
    free_data(d);
    if (open_file(d, 0) < 0) return;
    d->plain = 1;
    int h = api->net_fetch_begin(d->url, 0, 0, d->fh, 0);
    if (h < 0) { if (h == -12) { d->retry_at = api->ms() + 1000; return; } fail(d, "Could not start the download"); return; }
    d->jobs[0].handle = h; d->jobs[0].kind = J_FETCH; d->jobs[0].chunk = 0; d->jobs[0].got = 0;
    d->njobs = 1;
    scpy(d->msg, "No resume support - one piece", 64);
}

static void start_piece(dl_t *d, u32 c)
{
    int h;
    job_t *j = &d->jobs[d->njobs];
    if (c == 0 && !d->fh) {
        h = api->net_range_begin(d->url, 0, CHUNK);
        j->kind = J_RANGE;
    } else {
        h = api->net_fetch_begin(d->url, piece_start(c), piece_len(d, c), d->fh, piece_start(c));
        j->kind = J_FETCH;
    }
    if (h < 0) return;              /* busy: try again on the next round */
    if (d->chunks) d->chunks[c] = 1;
    j->handle = h; j->chunk = c; j->got = 0;
    d->njobs++;
}

static void piece_failed(dl_t *d, int rc, u32 now)
{
    if (rc == -43) { char m[64]; space_msg(m, d->total); fail(d, m); return; }
    if (rc == -46) { fail(d, "Could not write to the USB stick"); return; }
    if (++d->tries > 6) { char m[64]; http_error(rc, m); fail(d, m); return; }
    d->retry_at = now + (u32)(500u << (d->tries < 4 ? d->tries : 4));
    http_error(rc, d->msg); scat(d->msg, " - retrying", 64);
}

static void service(dl_t *d)
{
    u32 now = api->ms();
    u32 inflight = 0;
    for (int i = 0; i < d->njobs; ) {
        job_t *j = &d->jobs[i];
        u32 got = 0, total = 0; char status[256]; status[0] = 0;
        int rc;
        if (j->kind == J_RANGE) {
            if (!d->first) d->first = api->malloc(CHUNK + 16);
            if (!d->first) { fail(d, "Out of memory"); return; }
            rc = api->net_range_poll(j->handle, (char *)d->first, CHUNK, &got, &total, status, sizeof status);
        } else {
            rc = api->net_fetch_poll(j->handle, &got, &total, status, sizeof status);
            if (got > j->got) { d->win_bytes += got - j->got; j->got = got; }
            if (d->plain && total && !d->total) d->total = total;
        }
        if (rc == 1) { inflight += j->got; i++; continue; }
        if (rc == 0) take_server_name(d, status);
        job_t done = *j;
        for (int k = i; k + 1 < d->njobs; k++) d->jobs[k] = d->jobs[k + 1];
        d->njobs--;
        u32 c = done.chunk;
        if (rc < 0) {
            if (d->chunks && c < d->nchunks) d->chunks[c] = 0;
            if (rc == -40 && !d->fh && c == 0) { plain_download(d); return; }
            if (d->plain) {
                if (rc == -44 && status[0]) { char m[64]; scpy(m, "Server: ", 64); scat(m, status, 64); fail(d, m); return; }
                if (rc == -43 || rc == -46 || ++d->tries > 3) { char m[64]; if (rc == -43) space_msg(m, total ? total : got); else http_error(rc, m); fail(d, m); return; }
                /* start the stream again from the beginning */
                api->file_abort(d->fh); d->fh = 0; d->plain = 0; d->total = 0; d->got = 0;
                d->retry_at = now + 1000u;
                http_error(rc, d->msg); scat(d->msg, " - retrying", 64);
                return;
            }
            piece_failed(d, rc, now);
            if (d->state != S_ACTIVE) return;
            continue;
        }
        d->tries = 0;
        if (d->plain) {
            d->total = got;
            d->got = d->done_bytes = got;
            finish(d);
            return;
        }
        if (done.kind == J_RANGE) {
            /* the first answer tells the size */
            if (!total) { fail(d, "The server did not report a size"); return; }
            apply_server_name(d);
            if (!wants_html(d->name) && looks_html((const char *)d->first, (int)(got < 64 ? got : 64))) {
                fail(d, WEBPAGE_MSG); webpage_note(); return;
            }
            if (open_file(d, total) < 0) return;
            d->total = total;
            d->nchunks = total > CHUNK ? 1 + (total - CHUNK + PIECE - 1) / PIECE : 1;
            d->chunks = api->malloc(d->nchunks + 1);
            if (!d->chunks) { fail(d, "Out of memory"); return; }
            mset(d->chunks, 0, d->nchunks + 1);
            if (api->file_write(d->fh, 0, d->first, got) < 0) { fail(d, "Could not write to the USB stick"); return; }
            api->free(d->first); d->first = 0;
            d->win_bytes += got;
        }
        if (c < d->nchunks && d->chunks[c] != 2) { d->chunks[c] = 2; d->done_bytes += piece_len(d, c); }
        d->msg[0] = 0;
    }
    if (d->state != S_ACTIVE) return;
    d->got = d->done_bytes + inflight;
    if (d->total && d->got > d->total) d->got = d->total;
    /* speed over a 2 second window */
    if (!d->win_start) d->win_start = now;
    if (now - d->win_start >= 2000) {
        u32 sp = (u32)((unsigned long long)d->win_bytes * 1000 / (now - d->win_start));
        d->speed = d->speed ? (d->speed + sp) / 2 : sp;
        d->win_bytes = 0; d->win_start = now;
    }
    if (d->plain) return;           /* the one stream does everything */
    /* done? */
    if (d->chunks && d->done_bytes >= d->total) {
        int all = 1; for (u32 c = 0; c < d->nchunks; c++) if (d->chunks[c] != 2) { all = 0; break; }
        if (all && !d->njobs) { finish(d); return; }
    }
    /* ask for more pieces */
    if (d->retry_at && (s32)(now - d->retry_at) < 0) return;
    d->retry_at = 0;
    if (!d->chunks) { if (!d->njobs && jobs_running() < MAXJOBS) start_piece(d, 0); return; }
    for (u32 c = 0; c < d->nchunks && d->njobs < SEGS && jobs_running() < MAXJOBS; c++)
        if (d->chunks[c] == 0) start_piece(d, c);
}

static void pause_dl(dl_t *d)
{
    if (d->state != S_ACTIVE && d->state != S_QUEUED) return;
    for (int i = 0; i < d->njobs; i++) { cancel_job(&d->jobs[i]); if (d->chunks) d->chunks[d->jobs[i].chunk] = 0; }
    d->njobs = 0;
    if (d->plain) {                 /* a single stream cannot continue later */
        if (d->fh) api->file_abort(d->fh);
        d->fh = 0; d->plain = 0; d->total = 0;
    }
    d->got = d->done_bytes;
    d->state = S_PAUSED; d->speed = 0;
    scpy(d->msg, d->chunks ? "Paused - finished pieces are kept" : "Paused", 64);
}
static void resume_dl(dl_t *d)
{
    if (d->state == S_PAUSED || d->state == S_FAILED) {
        if (d->state == S_FAILED) { free_data(d); d->got = 0; d->total = 0; d->nchunks = 0; }
        else if (!d->fh) { free_data(d); d->got = 0; d->nchunks = 0; }
        d->state = S_QUEUED; d->tries = 0; d->retry_at = 0; d->msg[0] = 0;
        list_dirty = 1;
    }
}
static void remove_dl(int i)
{
    if (i < 0 || i >= nd) return;
    free_data(&D[i]);
    for (int k = i; k + 1 < nd; k++) D[k] = D[k + 1];
    nd--;
    mset(&D[nd], 0, sizeof D[nd]);
    if (sel >= nd) sel = nd - 1;
    list_dirty = 1;
}

static void scheduler(void)
{
    /* start queued downloads up to the parallel limit, oldest first */
    for (int i = 0; i < nd && active_count() < max_parallel; i++)
        if (D[i].state == S_QUEUED) { D[i].state = S_ACTIVE; D[i].started = api->ms(); D[i].win_start = 0; D[i].win_bytes = 0; }
    for (int i = 0; i < nd; i++) if (D[i].state == S_ACTIVE || D[i].njobs) service(&D[i]);
}

/* link grabber: every http(s) link in a text file */
static void import_links(void)
{
    static const char *names[] = { "links.txt", "urls.txt", "downloads.txt", 0 };
    int added = 0, files = 0;
    char *buf = api->malloc(256 * 1024);
    if (!buf) return;
    for (int f = 0; names[f]; f++) {
        int n = api->fs_read(names[f], buf, 256 * 1024 - 1);
        if (n <= 0) continue;
        files++;
        buf[n] = 0;
        for (int i = 0; i < n; i++) {
            if (sncmp_i(buf + i, "http://", 7) && sncmp_i(buf + i, "https://", 8)) continue;
            static char u[2048]; int k = 0;
            while (i < n && k < 2047 && buf[i] > ' ' && buf[i] != '"' && buf[i] != '\'' && buf[i] != '<' && buf[i] != '>') u[k++] = buf[i++];
            u[k] = 0;
            int dup = 0; for (int j = 0; j < nd; j++) if (seq(D[j].url, u)) dup = 1;
            if (!dup && add_url(u, 0, S_QUEUED, 0) >= 0) added++;
        }
    }
    api->free(buf);
    char m[96];
    if (!files) scpy(m, "Put links in links.txt (one per line), then press Import.", 96);
    else { char t[12]; utoa_((u32)added, t); scpy(m, "Link grabber: ", 96); scat(m, t, 96); scat(m, added == 1 ? " new link added." : " new links added.", 96); }
    set_note(m);
}

static void add_from_input(void)
{
    static char u[2048]; char nm[NAMEMAX] = "";
    scpy(u, input, sizeof u);
    /* "test": a few links that are known to work, so nothing long has to be
     * typed by hand (PicoOS has no clipboard to paste from) */
    if (!sncmp_i(u, "test", 4) && (!u[4] || u[4] == ' ')) {
        static const char *ex[] = {
            "https://drive.usercontent.google.com/download?id=1YwyVvJY2dVzDiY73EfkXa53S-l9uIDFk&export=download&confirm=t",
            "https://the.earth.li/~sgtatham/putty/latest/w32/putty.exe",
            "https://www.7-zip.org/a/7z1900.exe",
            "https://github.com/notepad-plus-plus/notepad-plus-plus/releases/download/v8.6.9/npp.8.6.9.Installer.exe", 0 };
        int added = 0;
        for (int k = 0; ex[k]; k++) {
            int dup = 0; for (int j = 0; j < nd; j++) if (seq(D[j].url, ex[k])) dup = 1;
            if (!dup && add_url(ex[k], 0, S_QUEUED, 0) >= 0) added++;
        }
        ilen = icur = 0; input[0] = 0;
        set_note(added ? "Example links added: snake, putty, 7-Zip, Notepad++" : "The example links are already in the list.");
        return;
    }
    /* "URL name" picks the file name */
    char *sp = u; while (*sp && *sp != ' ') sp++;
    if (*sp) { *sp++ = 0; while (*sp == ' ') sp++; scpy(nm, sp, NAMEMAX); }
    if (!u[0]) { set_note("Type or paste a link first."); return; }
    int i = add_url(u, nm, S_QUEUED, 0);
    if (i >= 0) { ilen = icur = 0; input[0] = 0; sel = i; set_note("Added to the queue."); }
}

/* --------------------------------------------------------------- UI -- */
static box_t b_add, b_import, b_pause, b_remove, b_retry, b_clear, b_par, b_input;
#define ROWH 46
static int list_y, list_h;

static void draw(void)
{
    rect(0, 0, FW, FH, C_BG);
    /* header */
    rect(0, 0, FW, 40, C_HEAD);
    u32 total_speed = 0; int act = 0, done = 0;
    for (int i = 0; i < nd; i++) { if (D[i].state == S_ACTIVE) { act++; total_speed += D[i].speed; } if (D[i].state == S_DONE) done++; }
    char s[96], t[24];
    utoa_((u32)act, s); scat(s, " active", 96);
    if (total_speed) { scat(s, "  ", 96); fmt_bytes(total_speed, t); scat(s, t, 96); scat(s, "/s", 96); }
    scat(s, "  |  ", 96); utoa_((u32)done, t); scat(s, t, 96); scat(s, " finished", 96);
    {   static u32 fr_cache, fr_at; static int fr_ok;
        if (!fr_at || api->ms() - fr_at > 2000) { u32 lg; fr_ok = usb_space(&fr_cache, &lg); fr_at = api->ms() | 1; }
        scat(s, "  |  ", 96);
        if (fr_ok) { fmt_kb(fr_cache, t); scat(s, t, 96); scat(s, " free on USB", 96); }
        else scat(s, "no USB storage", 96); }
    /* the title only when the status line leaves room for it */
    int sx = FW - 14 - slen(s) * 8;
    if (sx >= 14 + 21 * 8 + 16) text(14, 12, "Download Manager v4", C_WHITE, 0);
    else if (sx < 8) sx = 8;
    text(sx, 12, s, GREY(20), 0);

    /* link input */
    int y = 52;
    text(14, y + 6, "Link:", C_TEXT, 0);
    b_input = (box_t){ 62, y, FW - 62 - 200, 28 };
    rect(b_input.x, b_input.y, b_input.w, b_input.h, C_PANEL);
    frame(b_input.x, b_input.y, b_input.w, b_input.h, C_ACC2);
    {
        int vis = (b_input.w - 12) / 8;
        int from = icur > vis - 1 ? icur - vis + 1 : 0;
        char v[160]; int k = 0;
        for (int i = from; i < ilen && k < vis && k < 159; i++) v[k++] = input[i];
        v[k] = 0;
        if (!ilen) text(b_input.x + 6, y + 6, "https://example.com/file.zip   (optional: a space and a file name)", GREY(14), b_input.w - 12);
        else text(b_input.x + 6, y + 6, v, C_TEXT, 0);
        if ((api->ms() / 500) & 1) rect(b_input.x + 6 + (icur - from) * 8, y + 5, 2, 18, C_TEXT);
    }
    b_add = (box_t){ FW - 190, y, 84, 28 };
    b_import = (box_t){ FW - 100, y, 86, 28 };
    button(b_add, "Add", ilen > 0, 1);
    button(b_import, "Import", 1, 0);

    /* list */
    list_y = 94; list_h = FH - list_y - 76;
    rect(10, list_y, FW - 20, list_h, C_PANEL);
    frame(10, list_y, FW - 20, list_h, C_LINE);
    int rows = list_h / ROWH;
    if (sel >= 0 && sel < top) top = sel;
    if (sel >= top + rows) top = sel - rows + 1;
    if (top > nd - rows) top = nd - rows;
    if (top < 0) top = 0;
    if (!nd) {
        text(30, list_y + 24, "No downloads yet.", C_DIM, 0);
        text(30, list_y + 48, "Copy a link anywhere (Ctrl+C) and press Ctrl+V here, or type it", C_DIM, FW - 60);
        text(30, list_y + 66, "and press Enter. Links in links.txt: press Import.", C_DIM, FW - 60);
        text(30, list_y + 102, "To try it: type  test  and press Enter for tested example links.", C_DIM, FW - 60);
    }
    for (int r = 0; r < rows && top + r < nd; r++) {
        int i = top + r;
        dl_t *d = &D[i];
        int ry = list_y + 1 + r * ROWH;
        if (i == sel) rect(11, ry, FW - 22, ROWH, C_SEL);
        rect(11, ry + ROWH - 1, FW - 22, 1, GREY(20));
        /* name + state */
        int sc = d->state == S_DONE ? C_OK : d->state == S_FAILED ? C_BAD : d->state == S_PAUSED ? C_WARN : d->state == S_ACTIVE ? C_ACC2 : C_DIM;
        const char *stn = state_name[d->state];
        text_fit(20, ry + 4, base_of(d->name), C_TEXT, FW - 60 - slen(stn) * 8 - 24);
        text(FW - 24 - slen(stn) * 8, ry + 4, stn, sc, 0);
        /* progress bar */
        int bx = 20, bw = 180, by = ry + 26;
        rect(bx, by, bw, 12, C_BAR);
        if (d->total) {
            if (d->chunks && d->state != S_DONE) {
                /* segments: one colour per finished, loading, missing piece */
                for (u32 c = 0; c < d->nchunks; c++) {
                    int x0 = bx + (int)((unsigned long long)c * (u32)bw / d->nchunks);
                    int x1 = bx + (int)((unsigned long long)(c + 1) * (u32)bw / d->nchunks);
                    if (x1 <= x0) x1 = x0 + 1;
                    if (d->chunks[c] == 2) rect(x0, by, x1 - x0, 12, C_OK);
                    else if (d->chunks[c] == 1) rect(x0, by, x1 - x0, 12, C_ACC);
                }
            } else if (d->state != S_FAILED) {
                int f = (int)((unsigned long long)d->got * (u32)bw / d->total);
                rect(bx, by, f, 12, d->state == S_DONE ? C_OK : C_ACC2);
            }
        }
        frame(bx, by, bw, 12, GREY(14));
        /* details */
        char line[128] = "", a[16], b2[16];
        if (d->state == S_DONE) { fmt_bytes(d->total, a); scpy(line, a, 128); if (d->msg[0]) { scat(line, "  -  ", 128); scat(line, d->msg, 128); } }
        else if (d->state == S_FAILED && d->msg[0]) scpy(line, d->msg, 128);   /* the reason is what matters */
        else {
            fmt_bytes(d->got, a); scpy(line, a, 128);
            if (d->total) { fmt_bytes(d->total, b2); scat(line, " of ", 128); scat(line, b2, 128);
                char pc[8]; utoa_((u32)((unsigned long long)d->got * 100 / d->total), pc); scat(line, " (", 128); scat(line, pc, 128); scat(line, "%)", 128); }
            if (d->state == S_ACTIVE && d->speed) {
                fmt_bytes(d->speed, a); scat(line, "  ", 128); scat(line, a, 128); scat(line, "/s", 128);
                if (d->total > d->got) { char e[16]; fmt_time((d->total - d->got) / d->speed, e); scat(line, "  ETA ", 128); scat(line, e, 128); }
                if (d->njobs > 1) { char n[4]; utoa_((u32)d->njobs, n); scat(line, "  ", 128); scat(line, n, 128); scat(line, " pieces", 128); }
            } else if (d->state == S_ACTIVE && !d->total) scat(line, "  connecting...", 128);
            if (d->msg[0]) { scat(line, "  ", 128); scat(line, d->msg, 128); }
        }
        text_fit(bx + bw + 12, ry + 24, line, d->state == S_FAILED ? C_BAD : C_DIM, FW - (bx + bw + 12) - 24);
    }
    if (nd > rows) {
        int th = list_h * rows / nd; if (th < 16) th = 16;
        int ty = list_y + (list_h - th) * top / (nd - rows);
        rect(FW - 16, list_y + 1, 5, list_h - 2, GREY(20));
        rect(FW - 16, ty, 5, th, GREY(12));
    }

    /* toolbar */
    int ty = FH - 70;
    dl_t *d = sel >= 0 && sel < nd ? &D[sel] : 0;
    int can_pause = d && (d->state == S_ACTIVE || d->state == S_QUEUED);
    int can_resume = d && (d->state == S_PAUSED);
    b_pause = (box_t){ 10, ty, 104, 28 };
    b_retry = (box_t){ 120, ty, 96, 28 };
    b_remove = (box_t){ 222, ty, 96, 28 };
    b_clear = (box_t){ 324, ty, 140, 28 };
    b_par = (box_t){ FW - 150, ty, 140, 28 };
    button(b_pause, can_resume ? "Resume" : "Pause", can_pause || can_resume, 0);
    button(b_retry, "Retry", d && d->state == S_FAILED, 0);
    button(b_remove, "Remove", d != 0, 0);
    button(b_clear, "Clear finished", done > 0, 0);
    char par[24] = "Parallel: "; char pn[4]; utoa_((u32)max_parallel, pn); scat(par, pn, 24);
    button(b_par, par, 1, 0);
    /* status line */
    const char *hint = "Ctrl+V pastes a link  |  Enter adds  |  Ctrl+C copies  |  Space pause/resume  |  Del removes";
    if (note[0] && api->ms() - note_t < 6000) text_fit(12, FH - 30, note, C_HEAD, FW - 24);
    else text_fit(12, FH - 30, hint, C_DIM, FW - 24);
}

static void click(int x, int y)
{
    if (inside(b_add, x, y)) { add_from_input(); return; }
    if (inside(b_import, x, y)) { import_links(); return; }
    dl_t *d = sel >= 0 && sel < nd ? &D[sel] : 0;
    if (inside(b_pause, x, y) && d) { if (d->state == S_PAUSED) resume_dl(d); else pause_dl(d); return; }
    if (inside(b_retry, x, y) && d && d->state == S_FAILED) { resume_dl(d); return; }
    if (inside(b_remove, x, y) && d) { remove_dl(sel); return; }
    if (inside(b_clear, x, y)) { for (int i = nd - 1; i >= 0; i--) if (D[i].state == S_DONE) remove_dl(i); return; }
    if (inside(b_par, x, y)) { max_parallel = max_parallel % 3 + 1; return; }
    if (y >= list_y && y < list_y + list_h && x >= 10 && x < FW - 10) {
        int r = (y - list_y - 1) / ROWH;
        if (top + r < nd) sel = top + r;
    }
}

/* ---- the clipboard (PicoOS api v33): Ctrl+V pastes links ---- */
static int has_clip(void) { return api->version >= 33 && api->clip_set && api->clip_text; }

static void paste_clip(void)
{
    if (!has_clip()) { set_note("Paste needs the newest PicoOS ISO (api 33)."); return; }
    static char t[8192];
    int n = api->clip_text(t, sizeof t);
    if (n <= 0) { set_note("The clipboard is empty - copy a link first (Ctrl+C)."); return; }
    /* several links (one per line): add them all straight away */
    int links = 0;
    for (int i = 0; i < n; i++) if ((i == 0 || t[i - 1] == '\n') && !sncmp_i(t + i, "http", 4)) links++;
    if (links > 1) {
        int added = 0;
        static char u[2048];
        for (int i = 0; i < n; ) {
            while (i < n && (t[i] == ' ' || t[i] == '\r' || t[i] == '\n' || t[i] == '\t')) i++;
            int k = 0;
            while (i < n && t[i] != '\r' && t[i] != '\n' && k < 2047) u[k++] = t[i++];
            while (k && (u[k - 1] == ' ' || u[k - 1] == '\t')) k--;
            u[k] = 0;
            if (!sncmp_i(u, "http", 4)) {
                int dup = 0; for (int j = 0; j < nd; j++) if (seq(D[j].url, u)) dup = 1;
                if (!dup && add_url(u, 0, S_QUEUED, 0) >= 0) added++;
            }
            while (i < n && t[i] != '\n') i++;
        }
        char m[64], c[12]; utoa_((u32)added, c);
        scpy(m, c, 64); scat(m, added == 1 ? " link pasted and added." : " links pasted and added.", 64);
        set_note(m);
        return;
    }
    /* one link or some text: into the link box at the cursor */
    int put = 0;
    for (int i = 0; i < n && t[i] != '\n' && t[i] != '\r'; i++) {
        char c = t[i];
        if (c == ' ' && !put) continue;               /* leading spaces */
        if ((u8)c < 32 || (u8)c >= 127 || ilen >= (int)sizeof input - 1) continue;
        for (int j = ilen; j > icur; j--) input[j] = input[j - 1];
        input[icur++] = c; ilen++; input[ilen] = 0; put++;
    }
    while (ilen && input[ilen - 1] == ' ') { input[--ilen] = 0; if (icur > ilen) icur = ilen; }
    set_note(put ? "Pasted - press Enter to download." : "Nothing to paste.");
}

static void copy_clip(int cut)
{
    if (!has_clip()) { set_note("Copy needs the newest PicoOS ISO (api 33)."); return; }
    dl_t *d = sel >= 0 && sel < nd ? &D[sel] : 0;
    if (ilen) {
        api->clip_set(CLIP_TEXT, input, ilen);
        if (cut) { ilen = icur = 0; input[0] = 0; set_note("Cut."); }
        else set_note("Link box copied.");
    } else if (d && !cut) {
        api->clip_set(CLIP_TEXT, d->url, slen(d->url));
        set_note("Download link copied - Ctrl+V pastes it anywhere.");
    }
}

static void key(int k)
{
    dl_t *d = sel >= 0 && sel < nd ? &D[sel] : 0;
    if (k == 22) { paste_clip(); return; }                 /* Ctrl+V */
    if (k == 3)  { copy_clip(0); return; }                 /* Ctrl+C */
    if (k == 24) { copy_clip(1); return; }                 /* Ctrl+X */
    if (k == 1)  { icur = ilen; return; }                  /* Ctrl+A */
    if (k == '\n' || k == '\r') { if (ilen) add_from_input(); else if (d) { if (d->state == S_PAUSED || d->state == S_FAILED) resume_dl(d); } return; }
    if (k == 8) { if (icur > 0) { for (int i = icur - 1; i < ilen; i++) input[i] = input[i + 1]; icur--; ilen--; } return; }
    if (k == KEY_DEL) { if (icur < ilen) { for (int i = icur; i < ilen; i++) input[i] = input[i + 1]; ilen--; } else if (!ilen && d) remove_dl(sel); return; }
    if (k == KEY_LEFT) { if (icur > 0) icur--; return; }
    if (k == KEY_RIGHT) { if (icur < ilen) icur++; return; }
    if (k == KEY_HOME) { icur = 0; return; }
    if (k == KEY_END) { icur = ilen; return; }
    if (k == KEY_UP) { if (sel > 0) sel--; else if (nd) sel = 0; return; }
    if (k == KEY_DOWN) { if (sel < nd - 1) sel++; return; }
    if (k == ' ' && !ilen && d) { if (d->state == S_PAUSED) resume_dl(d); else pause_dl(d); return; }
    if (k >= 32 && k < 127 && ilen < (int)sizeof input - 1) {
        for (int i = ilen; i > icur; i--) input[i] = input[i - 1];
        input[icur++] = (char)k; ilen++; input[ilen] = 0;
    }
}

int app_main(int argc, char **argv)
{
    if (api->version < 30 || !api->net_fetch_begin) {
        api->puts("Download Manager needs a newer PicoOS (kernel api 30).\n");
        api->puts("Download the latest PicoOS ISO and write it to your stick.\n");
        return 1;
    }
    if (!api->gfx_mode(1)) return 1;
    api->cursor(0);
    load_list();
    if (nd) sel = 0;
    /* started with a link (or a text file of links) as the argument */
    if (argc >= 2 && argv[1]) {
        if (!sncmp_i(argv[1], "http", 4)) { int i = add_url(argv[1], argc >= 3 ? argv[2] : 0, S_QUEUED, 0); if (i >= 0) sel = i; }
    }
    int prev_b = 0, running = 1;
    u32 last_draw = 0, last_save = 0;
    while (running) {
        int w = 640, h = 480;
        api->gfx_size(&w, &h);
        if (w < 320) w = 320;
        if (h < 240) h = 240;
        if (w * h > fcap) { if (fb) api->free(fb); fcap = w * h; fb = api->malloc((u32)fcap); if (!fb) return 1; }
        FW = w; FH = h;
        int x = mx, y = my, b = 0;
        if (api->mouse_px(&x, &y, &b)) { mx = x; my = y; mb = b; }
        if ((mb & 1) && !(prev_b & 1)) click(mx, my);
        if ((mb & 2) && !(prev_b & 2)) {          /* right click: paste in the box, copy a row */
            if (inside(b_input, mx, my)) paste_clip();
            else if (mx >= 10 && mx < FW - 10 && my >= list_y && my < list_y + list_h) {
                int r = (my - list_y - 1) / ROWH;
                if (top + r < nd) {
                    sel = top + r;
                    if (has_clip()) {
                        api->clip_set(CLIP_TEXT, D[sel].url, slen(D[sel].url));
                        set_note("Download link copied - Ctrl+V pastes it anywhere.");
                    }
                }
            }
        }
        int wh = api->mouse_wheel ? api->mouse_wheel() : 0;
        if (wh) { top += wh > 0 ? -1 : 1; if (top < 0) top = 0; }
        prev_b = mb;
        for (int k; (k = api->poll()) > 0; ) {
            if (k == 27) { running = 0; break; }
            key(k);
        }
        scheduler();
        u32 now = api->ms();
        /* write the list on changes, at most once a second */
        if (list_dirty && now - last_save >= 1000) { save_list(); last_save = now; }
        if (now - last_draw >= 50) {
            last_draw = now;
            draw();
            api->blit(fb, FW, FH);
        }
        api->sleep(15);
    }
    for (int i = 0; i < nd; i++) if (D[i].state == S_ACTIVE || D[i].state == S_QUEUED) pause_dl(&D[i]);
    save_list();
    for (int i = 0; i < nd; i++) free_data(&D[i]);
    api->cursor(1);
    return 0;
}
