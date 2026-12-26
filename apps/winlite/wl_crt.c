/* wl_crt.c -- WinLite's C runtime: msvcrt.dll for MinGW and old MSVC
 * programs and the ucrtbase / api-ms-win-crt-* entry points newer ones
 * use.  All cdecl. */
#include "wl.h"

typedef struct { char *ptr; int cnt; char *base; int flag; int file; int charbuf; int bufsiz; char *tmp; } crt_FILE;
#define NFILE 64
static crt_FILE iob[NFILE];
static struct { int used, fd, unget, eof, err; } fx[NFILE];

/* low-level descriptors: 0..2 console, others wl_file handles */
#define NFD 64
static wl_file_t *fds[NFD];
static int fd_used[NFD];

static int   crt_errno, mb_cur_max = 1, crt_fmode, crt_commode;
static char *acmdln, **environ_v, **initenv_v;
static WCHAR *wcmdln, **wenviron_v;
static int   argc_v; static char **argv_v; static WCHAR **wargv_v;
static u32   rand_state = 1;
static u32   atexit_fn[64]; static int natexit;

#define C static
/* ------------------------------------------------------ console io -- */
static char inbuf[512]; static int in_len, in_pos;
static int con_getc(void)
{
    if (in_pos >= in_len) {
        in_len = wl_con_read(inbuf, sizeof inbuf - 1, 2);
        in_pos = 0;
        if (in_len <= 0) { in_len = 0; return -1; }
    }
    return (u8)inbuf[in_pos++];
}

static crt_FILE *fp_of(int fd) { (void)fd; return 0; }
static int fidx(crt_FILE *f) { int i = (int)(f - iob); return (i >= 0 && i < NFILE) ? i : -1; }

/* buffered character sink for printf family */
typedef struct { crt_FILE *f; char buf[256]; int n, total; } fout_t;
C int crt_fwrite_raw(crt_FILE *f, const void *b, u32 n);
static void fo_flush(fout_t *o) { if (o->n) crt_fwrite_raw(o->f, o->buf, (u32)o->n); o->n = 0; }
static void fo_put(void *c, int ch)
{
    fout_t *o = c;
    o->buf[o->n++] = (char)ch;
    if (o->n == (int)sizeof o->buf) fo_flush(o);
}

C int crt_fwrite_raw(crt_FILE *f, const void *b, u32 n)
{
    int i = fidx(f);
    if (i < 0) return -1;
    int fd = fx[i].fd;
    if (fd == 1 || fd == 2) { wl_con_write(b, n); return (int)n; }
    if (fd > 2 && fd < NFD && fds[fd]) { int r = wl_file_write(fds[fd], b, n); if (r < 0) fx[i].err = 1; return r; }
    return -1;
}
C int crt_getc(crt_FILE *f)
{
    int i = fidx(f);
    if (i < 0) return -1;
    if (fx[i].unget >= 0) { int c = fx[i].unget; fx[i].unget = -1; return c; }
    int fd = fx[i].fd;
    if (fd == 0) { int c = con_getc(); if (c < 0) fx[i].eof = 1; return c; }
    if (fd > 2 && fd < NFD && fds[fd]) {
        u8 c;
        if (wl_file_read(fds[fd], &c, 1) == 1) return c;
        fx[i].eof = 1;
    }
    return -1;
}

static int vfp(crt_FILE *f, const char *fmt, char *ap)
{
    fout_t o; o.f = f; o.n = 0;
    int r = wl_vformat(fo_put, &o, fmt, ap, 0);
    fo_flush(&o);
    return r;
}
static int vfwp(crt_FILE *f, const WCHAR *fmt, char *ap)
{
    fout_t o; o.f = f; o.n = 0;
    int r = wl_vformat(fo_put, &o, fmt, ap, 1);
    fo_flush(&o);
    return r;
}
#define STDOUT (&iob[1])
#define STDIN  (&iob[0])
#define VA_START(last) __builtin_va_list ap; __builtin_va_start(ap, last)
C int c_printf(const char *f, ...) { VA_START(f); int r = vfp(STDOUT, f, (char *)ap); __builtin_va_end(ap); return r; }
C int c_fprintf(crt_FILE *fp, const char *f, ...) { VA_START(f); int r = vfp(fp, f, (char *)ap); __builtin_va_end(ap); return r; }
C int c_vprintf(const char *f, char *ap) { return vfp(STDOUT, f, ap); }
C int c_vfprintf(crt_FILE *fp, const char *f, char *ap) { return vfp(fp, f, ap); }
C int c_sprintf(char *b, const char *f, ...) { VA_START(f); int r = wl_vsnprintf(b, 0x7FFFFFFF, f, (char *)ap); __builtin_va_end(ap); return r; }
C int c_vsprintf(char *b, const char *f, char *ap) { return wl_vsnprintf(b, 0x7FFFFFFF, f, ap); }
C int c_snprintf(char *b, size_t n, const char *f, ...) { VA_START(f); int r = wl_vsnprintf(b, n, f, (char *)ap); __builtin_va_end(ap); return r; }
C int c_vsnprintf(char *b, size_t n, const char *f, char *ap) { return wl_vsnprintf(b, n, f, ap); }
/* the MS flavour: -1 and no terminator when it does not fit */
C int c__vsnprintf(char *b, size_t n, const char *f, char *ap)
{
    char t[2]; int r = wl_vsnprintf(n ? b : t, n ? n : 1, f, ap);
    if ((size_t)r >= n) { if (n) { char *tmp = wl_alloc((u32)r + 1); wl_vsnprintf(tmp, (size_t)r + 1, f, ap); memcpy(b, tmp, n); wl_free(tmp); } return -1; }
    return r;
}
C int c__snprintf(char *b, size_t n, const char *f, ...) { VA_START(f); int r = c__vsnprintf(b, n, f, (char *)ap); __builtin_va_end(ap); return r; }
C int c__scprintf(const char *f, ...) { VA_START(f); char t[2]; int r = wl_vsnprintf(t, 1, f, (char *)ap); __builtin_va_end(ap); return r; }
C int c__vscprintf(const char *f, char *ap) { char t[2]; return wl_vsnprintf(t, 1, f, ap); }
C int c_wprintf(const WCHAR *f, ...) { VA_START(f); int r = vfwp(STDOUT, f, (char *)ap); __builtin_va_end(ap); return r; }
C int c_fwprintf(crt_FILE *fp, const WCHAR *f, ...) { VA_START(f); int r = vfwp(fp, f, (char *)ap); __builtin_va_end(ap); return r; }
C int c_vwprintf(const WCHAR *f, char *ap) { return vfwp(STDOUT, f, ap); }
C int c_vfwprintf(crt_FILE *fp, const WCHAR *f, char *ap) { return vfwp(fp, f, ap); }
C int c_swprintf(WCHAR *b, const WCHAR *f, ...) { VA_START(f); int r = wl_vswprintf(b, 0x7FFFFFF, f, (char *)ap); __builtin_va_end(ap); return r; }
C int c__snwprintf(WCHAR *b, size_t n, const WCHAR *f, ...) { VA_START(f); int r = wl_vswprintf(b, n, f, (char *)ap); __builtin_va_end(ap); return (size_t)r >= n ? -1 : r; }
C int c__vsnwprintf(WCHAR *b, size_t n, const WCHAR *f, char *ap) { int r = wl_vswprintf(b, n, f, ap); return (size_t)r >= n ? -1 : r; }
C int c_vswprintf(WCHAR *b, size_t n, const WCHAR *f, char *ap) { return wl_vswprintf(b, n, f, ap); }

typedef struct { crt_FILE *f; } fin_t;
static int fin(void *c, int un)
{
    fin_t *t = c;
    int i = fidx(t->f);
    if (un >= 0) { if (i >= 0) fx[i].unget = un; return 0; }
    return crt_getc(t->f);
}
C int c_vfscanf(crt_FILE *f, const char *fmt, char *ap) { fin_t t = { f }; return wl_vscan(fin, &t, fmt, ap); }
C int c_scanf(const char *fmt, ...) { VA_START(fmt); int r = c_vfscanf(STDIN, fmt, (char *)ap); __builtin_va_end(ap); return r; }
C int c_fscanf(crt_FILE *f, const char *fmt, ...) { VA_START(fmt); int r = c_vfscanf(f, fmt, (char *)ap); __builtin_va_end(ap); return r; }
C int c_sscanf(const char *s, const char *fmt, ...) { VA_START(fmt); int r = wl_sscan(s, fmt, (char *)ap); __builtin_va_end(ap); return r; }
C int c_vsscanf(const char *s, const char *fmt, char *ap) { return wl_sscan(s, fmt, ap); }

C int c_fputc(int c, crt_FILE *f) { char ch = (char)c; return crt_fwrite_raw(f, &ch, 1) == 1 ? (u8)c : -1; }
C int c_putchar(int c) { return c_fputc(c, STDOUT); }
C int c_fputs(const char *s, crt_FILE *f) { return crt_fwrite_raw(f, s, (u32)wl_strlen(s)) < 0 ? -1 : 0; }
C int c_puts(const char *s) { c_fputs(s, STDOUT); return c_putchar('\n'); }
C int c_fputws(const WCHAR *s, crt_FILE *f) { while (*s) c_fputc(*s < 256 ? *s : '?', f), s++; return 0; }
C int c_fputwc(int c, crt_FILE *f) { return c_fputc(c < 256 ? c : '?', f) < 0 ? 0xFFFF : c; }
C int c__putws(const WCHAR *s) { c_fputws(s, STDOUT); return c_putchar('\n'); }
C size_t c_fwrite(const void *b, size_t sz, size_t n, crt_FILE *f)
{
    if (!sz || !n) return 0;
    int r = crt_fwrite_raw(f, b, (u32)(sz * n));
    return r < 0 ? 0 : (size_t)r / sz;
}
C size_t c_fread(void *b, size_t sz, size_t n, crt_FILE *f)
{
    int i = fidx(f);
    if (i < 0 || !sz) return 0;
    u8 *d = b; size_t want = sz * n, got = 0;
    if (want && fx[i].unget >= 0) { d[got++] = (u8)fx[i].unget; fx[i].unget = -1; }
    int fd = fx[i].fd;
    if (fd == 0) { while (got < want) { int c = con_getc(); if (c < 0) break; d[got++] = (u8)c; } }
    else if (fd > 2 && fds[fd]) { int r = wl_file_read(fds[fd], d + got, (u32)(want - got)); if (r > 0) got += (size_t)r; }
    if (got < want) fx[i].eof = 1;
    return got / sz;
}
C int c_fgetc(crt_FILE *f) { return crt_getc(f); }
C int c_getchar(void) { return crt_getc(STDIN); }
C int c_ungetc(int c, crt_FILE *f) { int i = fidx(f); if (i < 0 || c < 0) return -1; fx[i].unget = c & 0xFF; fx[i].eof = 0; return c; }
C char *c_fgets(char *b, int n, crt_FILE *f)
{
    int k = 0;
    while (k < n - 1) {
        int c = crt_getc(f);
        if (c < 0) break;
        b[k++] = (char)c;
        if (c == '\n') break;
    }
    if (!k) return 0;
    b[k] = 0;
    return b;
}
C WCHAR *c_fgetws(WCHAR *b, int n, crt_FILE *f)
{
    char *t = wl_alloc((u32)n + 1);
    char *r = c_fgets(t, n, f);
    if (r) wl_a2w(t, -1, b, n);
    wl_free(t);
    return r ? b : 0;
}
C char *c_gets(char *b) { char *r = c_fgets(b, 0x7FFF, STDIN); if (r) { int l = (int)wl_strlen(b); if (l && b[l - 1] == '\n') b[l - 1] = 0; } return r; }
C int c_feof(crt_FILE *f) { int i = fidx(f); return i >= 0 && fx[i].eof; }
C int c_ferror(crt_FILE *f) { int i = fidx(f); return i >= 0 && fx[i].err; }
C void c_clearerr(crt_FILE *f) { int i = fidx(f); if (i >= 0) fx[i].eof = fx[i].err = 0; }
C int c_fflush(crt_FILE *f) { if (f) { int i = fidx(f); if (i >= 0 && fx[i].fd > 2 && fds[fx[i].fd]) wl_file_flush(fds[fx[i].fd]); } return 0; }
C int c_setvbuf(crt_FILE *f, char *b, int m, size_t s) { (void)f; (void)b; (void)m; (void)s; return 0; }
C void c_setbuf(crt_FILE *f, char *b) { (void)f; (void)b; }

/* descriptors */
C int c__open(const char *path, int fl, ...)
{
    int wr = (fl & 3) != 0, cr = (fl & 0x100) != 0, tr = (fl & 0x200) != 0, ex = (fl & 0x400) != 0;
    if (ex && cr && wl_file_exists(path, 0)) { crt_errno = 17; return -1; }
    wl_file_t *f = wl_file_open(path, wr, cr, tr);
    if (!f) { crt_errno = 2; return -1; }
    if (cr) wl_file_flush(f);
    for (int i = 3; i < NFD; i++) if (!fd_used[i]) {
        fd_used[i] = 1; fds[i] = f;
        if (fl & 8) f->pos = f->size;          /* O_APPEND */
        return i;
    }
    wl_file_release(f);
    crt_errno = 24;
    return -1;
}
C int c__wopen(const WCHAR *p, int fl, int m) { char *a = wl_w2a_dup(p); int r = c__open(a, fl, m); wl_free(a); return r; }
C int c__close(int fd) { if (fd > 2 && fd < NFD && fds[fd]) { wl_file_release(fds[fd]); fds[fd] = 0; fd_used[fd] = 0; return 0; } return fd >= 0 && fd <= 2 ? 0 : -1; }
C int c__read(int fd, void *b, u32 n)
{
    if (fd == 0) { int k = 0; u8 *d = b; while ((u32)k < n) { int c = con_getc(); if (c < 0) break; d[k++] = (u8)c; if (c == '\n') break; } return k; }
    if (fd > 2 && fd < NFD && fds[fd]) return wl_file_read(fds[fd], b, n);
    crt_errno = 9; return -1;
}
C int c__write(int fd, const void *b, u32 n)
{
    if (fd == 1 || fd == 2) { wl_con_write(b, n); return (int)n; }
    if (fd > 2 && fd < NFD && fds[fd]) return wl_file_write(fds[fd], b, n);
    crt_errno = 9; return -1;
}
extern u32 wl_file_size(wl_file_t *g);
C long c__lseek(int fd, long off, int how)
{
    if (fd <= 2 || fd >= NFD || !fds[fd]) { crt_errno = 9; return -1; }
    wl_file_t *f = fds[fd];
    long base = how == 0 ? 0 : how == 1 ? (long)f->pos : (long)wl_file_size(f);
    if (base + off < 0) { crt_errno = 22; return -1; }
    f->pos = (u32)(base + off);
    return (long)f->pos;
}
C s64 c__lseeki64(int fd, s64 off, int how) { return c__lseek(fd, (long)off, how); }
C long c__filelength(int fd) { return (fd > 2 && fd < NFD && fds[fd]) ? (long)wl_file_size(fds[fd]) : -1; }
C int c__eof(int fd) { return (fd > 2 && fd < NFD && fds[fd]) ? fds[fd]->pos >= wl_file_size(fds[fd]) : 0; }
C int c__isatty(int fd) { return fd >= 0 && fd <= 2; }
C int c__setmode(int fd, int m) { (void)fd; (void)m; return 0x4000; }
C int c__fileno(crt_FILE *f) { int i = fidx(f); return i >= 0 ? fx[i].fd : -1; }
C int c__dup(int fd) { return fd; }
C int c__dup2(int a, int b) { (void)a; (void)b; return 0; }
C int c__access(const char *p, int m) { (void)m; return wl_file_exists(p, 0) || !wl_strcmp(p, ".") ? 0 : (crt_errno = 2, -1); }
C int c__waccess(const WCHAR *p, int m) { char *a = wl_w2a_dup(p); int r = c__access(a, m); wl_free(a); return r; }
C int c__unlink(const char *p) { return wl_file_delete(p) ? 0 : (crt_errno = 2, -1); }
C int c__wunlink(const WCHAR *p) { char *a = wl_w2a_dup(p); int r = c__unlink(a); wl_free(a); return r; }
C int c_rename(const char *a, const char *b) { return wl_file_rename(a, b) ? 0 : -1; }
C int c__mkdir(const char *p) { (void)p; return 0; }
C int c__rmdir(const char *p) { (void)p; return -1; }
C int c__chdir(const char *p) { (void)p; return 0; }
C char *c__getcwd(char *b, int n) { if (!b) b = wl_alloc((u32)(n > 4 ? n : 4)); wl_strncpy0(b, "C:\\", (size_t)n); return b; }
C int c__stat(const char *p, u32 *st)
{
    u32 sz;
    memset(st, 0, 36);
    if (!wl_file_exists(p, &sz)) {
        if (!wl_strcmp(p, ".") || !wl_strcmp(p, "C:\\") || !wl_strcmp(p, "C:")) { ((u16 *)st)[3] = 0x4000 | 0755; return 0; }
        crt_errno = 2; return -1;
    }
    ((u16 *)st)[3] = 0x8000 | 0666;     /* st_mode */
    st[5] = sz;                         /* st_size (after dev,ino,mode,nlink,uid,gid,rdev) */
    return 0;
}
C int c__fstat(int fd, u32 *st)
{
    memset(st, 0, 36);
    if (fd <= 2) { ((u16 *)st)[3] = 0x2000; return 0; }
    if (fd >= NFD || !fds[fd]) { crt_errno = 9; return -1; }
    ((u16 *)st)[3] = 0x8000 | 0666;
    st[5] = wl_file_size(fds[fd]);
    return 0;
}

static crt_FILE *new_stream(int fd)
{
    for (int i = 3; i < NFILE; i++) if (!fx[i].used) {
        memset(&iob[i], 0, sizeof iob[i]);
        fx[i].used = 1; fx[i].fd = fd; fx[i].unget = -1; fx[i].eof = fx[i].err = 0;
        iob[i].file = fd; iob[i].flag = 1;
        return &iob[i];
    }
    return 0;
}
C crt_FILE *c_fopen(const char *path, const char *mode)
{
    int fl = 0;
    if (mode[0] == 'r') fl = wl_strchr(mode, '+') ? 2 : 0;
    else if (mode[0] == 'w') fl = (wl_strchr(mode, '+') ? 2 : 1) | 0x100 | 0x200;
    else if (mode[0] == 'a') fl = (wl_strchr(mode, '+') ? 2 : 1) | 0x100 | 8;
    if (!path || !*path) { crt_errno = 2; return 0; }
    int fd = c__open(path, fl);
    if (fd < 0) return 0;
    crt_FILE *f = new_stream(fd);
    if (!f) c__close(fd);
    return f;
}
C crt_FILE *c__wfopen(const WCHAR *p, const WCHAR *m) { char *a = wl_w2a_dup(p), *b = wl_w2a_dup(m); crt_FILE *f = c_fopen(a, b); wl_free(a); wl_free(b); return f; }
C int c_fopen_s(crt_FILE **out, const char *p, const char *m) { *out = c_fopen(p, m); return *out ? 0 : crt_errno; }
C crt_FILE *c__fdopen(int fd, const char *m) { (void)m; return new_stream(fd); }
C int c_fclose(crt_FILE *f)
{
    int i = fidx(f);
    if (i < 3) return 0;
    c__close(fx[i].fd);
    fx[i].used = 0;
    return 0;
}
C crt_FILE *c_freopen(const char *p, const char *m, crt_FILE *f) { int i = fidx(f); if (i >= 3) c_fclose(f); return c_fopen(p, m); }
C int c_fseek(crt_FILE *f, long off, int how) { int i = fidx(f); if (i < 0) return -1; fx[i].unget = -1; fx[i].eof = 0; return c__lseek(fx[i].fd, off, how) < 0 ? -1 : 0; }
C long c_ftell(crt_FILE *f) { int i = fidx(f); if (i < 0) return -1; long p = c__lseek(fx[i].fd, 0, 1); return fx[i].unget >= 0 ? p - 1 : p; }
C int c__fseeki64(crt_FILE *f, s64 off, int how) { return c_fseek(f, (long)off, how); }
C s64 c__ftelli64(crt_FILE *f) { return c_ftell(f); }
C void c_rewind(crt_FILE *f) { c_fseek(f, 0, 0); c_clearerr(f); }
C int c_fgetpos(crt_FILE *f, s64 *p) { *p = c_ftell(f); return 0; }
C int c_fsetpos(crt_FILE *f, const s64 *p) { return c_fseek(f, (long)*p, 0); }
C crt_FILE *c_tmpfile(void) { static int n; char nm[32]; wl_snprintf(nm, 32, "tmp%d.tmp", n++); return c_fopen(nm, "w+b"); }
C int c__filbuf(crt_FILE *f) { return crt_getc(f); }
C int c__flsbuf(int c, crt_FILE *f) { return c_fputc(c, f); }
C crt_FILE *c___iob_func(void) { return iob; }
C crt_FILE *c___acrt_iob_func(unsigned i) { return &iob[i < 3 ? i : 0]; }
C void c_perror(const char *s) { char t[160]; wl_snprintf(t, sizeof t, "%s%serror %d\n", s ? s : "", s ? ": " : "", crt_errno); wl_con_write(t, (u32)wl_strlen(t)); }

/* conio */
C int c__getch(void) { return wl_con_getch(0); }
C int c__getche(void) { return wl_con_getch(1); }
C int c__kbhit(void) { wl_yield(); return wl_con_kbhit(); }
C int c__putch(int c) { char ch = (char)c; wl_con_write(&ch, 1); return c; }
C int c__cputs(const char *s) { wl_con_write(s, (u32)wl_strlen(s)); return 0; }
C int c__cprintf(const char *f, ...) { VA_START(f); int r = vfp(STDOUT, f, (char *)ap); __builtin_va_end(ap); return r; }

/* ucrt printf/scanf entry points: options are a 64-bit value */
C int c___stdio_common_vfprintf(u32 olo, u32 ohi, crt_FILE *f, const char *fmt, void *loc, char *ap) { (void)olo; (void)ohi; (void)loc; return vfp(f, fmt, ap); }
C int c___stdio_common_vfwprintf(u32 olo, u32 ohi, crt_FILE *f, const WCHAR *fmt, void *loc, char *ap) { (void)olo; (void)ohi; (void)loc; return vfwp(f, fmt, ap); }
C int c___stdio_common_vsprintf(u32 olo, u32 ohi, char *b, size_t n, const char *fmt, void *loc, char *ap)
{
    (void)ohi; (void)loc;
    char t[2];
    int r = wl_vsnprintf(b ? b : t, b ? n : 1, fmt, ap);
    if (b && (size_t)r >= n && !(olo & 2)) return -1;
    return r;
}
C int c___stdio_common_vsnprintf_s(u32 olo, u32 ohi, char *b, size_t n, size_t cnt, const char *fmt, void *loc, char *ap)
{
    (void)olo; (void)ohi; (void)loc;
    size_t lim = cnt < n ? cnt + 1 : n;
    int r = wl_vsnprintf(b, lim, fmt, ap);
    return (size_t)r >= lim ? -1 : r;
}
C int c___stdio_common_vsprintf_s(u32 olo, u32 ohi, char *b, size_t n, const char *fmt, void *loc, char *ap) { (void)olo; (void)ohi; (void)loc; int r = wl_vsnprintf(b, n, fmt, ap); return (size_t)r >= n ? -1 : r; }
C int c___stdio_common_vswprintf(u32 olo, u32 ohi, WCHAR *b, size_t n, const WCHAR *fmt, void *loc, char *ap)
{
    (void)ohi; (void)loc;
    WCHAR t[2];
    int r = wl_vswprintf(b ? b : t, b ? n : 1, fmt, ap);
    if (b && (size_t)r >= n && !(olo & 2)) return -1;
    return r;
}
C int c___stdio_common_vfscanf(u32 olo, u32 ohi, crt_FILE *f, const char *fmt, void *loc, char *ap) { (void)olo; (void)ohi; (void)loc; return c_vfscanf(f, fmt, ap); }
C int c___stdio_common_vsscanf(u32 olo, u32 ohi, const char *s, size_t n, const char *fmt, void *loc, char *ap) { (void)olo; (void)ohi; (void)loc; (void)n; return wl_sscan(s, fmt, ap); }

/* ---------------------------------------------------------- strings -- */
C size_t c_strlen(const char *s) { return wl_strlen(s); }
C char *c_strcpy(char *d, const char *s) { return wl_strcpy(d, s); }
C char *c_strncpy(char *d, const char *s, size_t n) { size_t i = 0; for (; i < n && s[i]; i++) d[i] = s[i]; for (; i < n; i++) d[i] = 0; return d; }
C char *c_strcat(char *d, const char *s) { return wl_strcat(d, s); }
C char *c_strncat(char *d, const char *s, size_t n) { char *e = d + wl_strlen(d); size_t i = 0; for (; i < n && s[i]; i++) e[i] = s[i]; e[i] = 0; return d; }
C int c_strcmp(const char *a, const char *b) { return wl_strcmp(a, b); }
C int c_strncmp(const char *a, const char *b, size_t n) { return wl_strncmp(a, b, n); }
C int c__stricmp(const char *a, const char *b) { return wl_stricmp(a, b); }
C int c__strnicmp(const char *a, const char *b, size_t n) { return wl_strnicmp(a, b, n); }
C char *c_strchr(const char *s, int c) { return wl_strchr(s, c); }
C char *c_strrchr(const char *s, int c) { return wl_strrchr(s, c); }
C char *c_strstr(const char *h, const char *n) { return wl_strstr(h, n); }
C char *c__strdup(const char *s) { return wl_strdup(s); }
C size_t c_strspn(const char *s, const char *a) { size_t n = 0; while (s[n] && wl_strchr(a, s[n])) n++; return n; }
C size_t c_strcspn(const char *s, const char *a) { size_t n = 0; while (s[n] && !wl_strchr(a, s[n])) n++; return n; }
C char *c_strpbrk(const char *s, const char *a) { for (; *s; s++) if (wl_strchr(a, *s)) return (char *)s; return 0; }
C char *c_strtok(char *s, const char *d)
{
    static char *save;
    if (!s) s = save;
    if (!s) return 0;
    s += c_strspn(s, d);
    if (!*s) { save = 0; return 0; }
    char *e = s + c_strcspn(s, d);
    if (*e) { *e = 0; save = e + 1; } else save = 0;
    return s;
}
C char *c_strtok_s(char *s, const char *d, char **ctx)
{
    if (!s) s = *ctx;
    if (!s) return 0;
    s += c_strspn(s, d);
    if (!*s) { *ctx = 0; return 0; }
    char *e = s + c_strcspn(s, d);
    if (*e) { *e = 0; *ctx = e + 1; } else *ctx = 0;
    return s;
}
C char *c__strlwr(char *s) { for (char *p = s; *p; p++) *p = (char)wl_tolower((u8)*p); return s; }
C char *c__strupr(char *s) { for (char *p = s; *p; p++) *p = (char)wl_toupper((u8)*p); return s; }
C char *c__strrev(char *s) { int l = (int)wl_strlen(s); for (int i = 0; i < l / 2; i++) { char t = s[i]; s[i] = s[l - 1 - i]; s[l - 1 - i] = t; } return s; }
C char *c_strerror(int e) { static char t[40]; wl_snprintf(t, sizeof t, e == 2 ? "No such file or directory" : e == 12 ? "Not enough space" : "Error %d", e); return t; }
C int c_memcmp(const void *a, const void *b, size_t n) { return wl_memcmp(a, b, n); }
C void *c_memchr(const void *s, int c, size_t n) { const u8 *p = s; for (; n; n--, p++) if (*p == (u8)c) return (void *)p; return 0; }
C void *c_memmove(void *d, const void *s, size_t n) { return wl_memmove(d, s, n); }
C void *c_memcpy(void *d, const void *s, size_t n) { return wl_memmove(d, s, n); }
C void *c_memset(void *d, int c, size_t n) { return memset(d, c, n); }
C int c_memcpy_s(void *d, size_t dn, const void *s, size_t n) { if (n > dn) return 34; wl_memmove(d, s, n); return 0; }
C int c_strcpy_s(char *d, size_t n, const char *s) { if (wl_strlen(s) + 1 > n) { if (n) d[0] = 0; return 34; } wl_strcpy(d, s); return 0; }
C int c_strcat_s(char *d, size_t n, const char *s) { if (wl_strlen(d) + wl_strlen(s) + 1 > n) return 34; wl_strcat(d, s); return 0; }
C int c_strncpy_s(char *d, size_t n, const char *s, size_t c) { size_t l = wl_strlen(s); if (l > c) l = c; if (l + 1 > n) { if (n) d[0] = 0; return 34; } memcpy(d, s, l); d[l] = 0; return 0; }
C int c_strcoll(const char *a, const char *b) { return wl_strcmp(a, b); }
C size_t c_strxfrm(char *d, const char *s, size_t n) { size_t l = wl_strlen(s); if (n) wl_strncpy0(d, s, n); return l; }
C size_t c_strnlen(const char *s, size_t n) { size_t i = 0; while (i < n && s[i]) i++; return i; }
C size_t c_wcslen(const WCHAR *s) { return wl_wcslen(s); }
C WCHAR *c_wcscpy(WCHAR *d, const WCHAR *s) { WCHAR *r = d; while ((*d++ = *s++)) ; return r; }
C WCHAR *c_wcsncpy(WCHAR *d, const WCHAR *s, size_t n) { size_t i = 0; for (; i < n && s[i]; i++) d[i] = s[i]; for (; i < n; i++) d[i] = 0; return d; }
C WCHAR *c_wcscat(WCHAR *d, const WCHAR *s) { c_wcscpy(d + wl_wcslen(d), s); return d; }
C int c_wcscmp(const WCHAR *a, const WCHAR *b) { while (*a && *a == *b) { a++; b++; } return (int)*a - (int)*b; }
C int c_wcsncmp(const WCHAR *a, const WCHAR *b, size_t n) { for (; n; n--, a++, b++) { if (*a != *b) return (int)*a - (int)*b; if (!*a) return 0; } return 0; }
C int c__wcsicmp(const WCHAR *a, const WCHAR *b) { while (*a && wl_tolower(*a) == wl_tolower(*b)) { a++; b++; } return wl_tolower(*a) - wl_tolower(*b); }
C int c__wcsnicmp(const WCHAR *a, const WCHAR *b, size_t n) { for (; n; n--, a++, b++) { int x = wl_tolower(*a), y = wl_tolower(*b); if (x != y) return x - y; if (!x) return 0; } return 0; }
C WCHAR *c_wcschr(const WCHAR *s, int c) { for (;; s++) { if (*s == (WCHAR)c) return (WCHAR *)s; if (!*s) return 0; } }
C WCHAR *c_wcsrchr(const WCHAR *s, int c) { const WCHAR *r = 0; for (;; s++) { if (*s == (WCHAR)c) r = s; if (!*s) return (WCHAR *)r; } }
C WCHAR *c_wcsstr(const WCHAR *h, const WCHAR *n) { size_t l = wl_wcslen(n); for (; *h; h++) if (!c_wcsncmp(h, n, l)) return (WCHAR *)h; return l ? 0 : (WCHAR *)h; }
C WCHAR *c__wcsdup(const WCHAR *s) { WCHAR *d = wl_alloc((u32)(wl_wcslen(s) + 1) * 2); return c_wcscpy(d, s); }
C size_t c_wcstombs(char *d, const WCHAR *s, size_t n) { size_t l = wl_wcslen(s); if (!d) return l; size_t i = 0; for (; i < n && i <= l; i++) d[i] = s[i] < 256 ? (char)s[i] : '?'; return i > l ? l : i; }
C size_t c_mbstowcs(WCHAR *d, const char *s, size_t n) { size_t l = wl_strlen(s); if (!d) return l; size_t i = 0; for (; i < n && i <= l; i++) d[i] = (u8)s[i]; return i > l ? l : i; }
C int c_mbtowc(WCHAR *d, const char *s, size_t n) { if (!s) return 0; if (!n) return -1; if (d) *d = (u8)*s; return *s ? 1 : 0; }
C int c_wctomb(char *d, WCHAR c) { if (!d) return 0; *d = c < 256 ? (char)c : '?'; return 1; }
C int c_mblen(const char *s, size_t n) { if (!s) return 0; if (!n) return -1; return *s ? 1 : 0; }
C long c_wcstol(const WCHAR *s, WCHAR **e, int b) { char t[64]; wl_w2a(s, -1, t, 63); t[63] = 0; char *te; long r = wl_strtol(t, &te, b); if (e) *e = (WCHAR *)s + (te - t); return r; }
C unsigned long c_wcstoul(const WCHAR *s, WCHAR **e, int b) { char t[64]; wl_w2a(s, -1, t, 63); t[63] = 0; char *te; unsigned long r = wl_strtoul(t, &te, b); if (e) *e = (WCHAR *)s + (te - t); return r; }
C double c_wcstod(const WCHAR *s, WCHAR **e) { char t[64]; wl_w2a(s, -1, t, 63); t[63] = 0; char *te; double r = wl_strtod(t, &te); if (e) *e = (WCHAR *)s + (te - t); return r; }
C int c__wtoi(const WCHAR *s) { return (int)c_wcstol(s, 0, 10); }

/* ctype */
static u16 ctab[257];
static u16 *pctype = ctab + 1;
static void ctype_init(void)
{
    for (int c = 0; c < 256; c++) {
        u16 v = 0;
        if (c >= 'A' && c <= 'Z') v |= 0x101;
        if (c >= 'a' && c <= 'z') v |= 0x102;
        if (c >= '0' && c <= '9') v |= 4;
        if (c == ' ' || (c >= 9 && c <= 13)) v |= 8;
        if (c > 32 && c < 127 && !(v & 0x107)) v |= 0x10;
        if (c < 32 || c == 127) v |= 0x20;
        if (c == ' ' || c == 9) v |= 0x40;
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) v |= 0x80;
        ctab[c + 1] = v;
    }
}
#define CT(c) ((unsigned)(c) < 256 ? pctype[c] : 0)
C int c_isalpha(int c) { return CT(c) & 0x103; }
C int c_isdigit(int c) { return CT(c) & 4; }
C int c_isalnum(int c) { return CT(c) & 0x107; }
C int c_isspace(int c) { return CT(c) & 8; }
C int c_isupper(int c) { return CT(c) & 1; }
C int c_islower(int c) { return CT(c) & 2; }
C int c_isxdigit(int c) { return CT(c) & 0x80; }
C int c_ispunct(int c) { return CT(c) & 0x10; }
C int c_iscntrl(int c) { return CT(c) & 0x20; }
C int c_isprint(int c) { return c >= 32 && c < 127; }
C int c_isgraph(int c) { return c > 32 && c < 127; }
C int c_isblank(int c) { return c == ' ' || c == '\t'; }
C int c_toupper(int c) { return wl_toupper(c); }
C int c_tolower(int c) { return wl_tolower(c); }
C int c__isctype(int c, int m) { return CT(c) & m; }
C int c___isascii(int c) { return (unsigned)c < 128; }
C int c_iswctype(int c, int m) { return c < 256 ? CT(c) & m : 0; }
C int c_iswalpha(int c) { return c < 256 ? c_isalpha(c) : 1; }
C int c_iswdigit(int c) { return c < 256 && c_isdigit(c); }
C int c_iswspace(int c) { return c < 256 && c_isspace(c); }
C int c_iswalnum(int c) { return c < 256 ? c_isalnum(c) : 1; }
C int c_iswupper(int c) { return c < 256 && c_isupper(c); }
C int c_iswlower(int c) { return c < 256 && c_islower(c); }
C int c_iswxdigit(int c) { return c < 256 && c_isxdigit(c); }
C int c_iswpunct(int c) { return c < 256 && c_ispunct(c); }
C int c_iswprint(int c) { return c >= 32 && c != 127; }
C u16 *c___pctype_func(void) { return pctype; }
C int *c___p___mb_cur_max(void) { return &mb_cur_max; }
C int c____mb_cur_max_func(void) { return 1; }
C u32 c____lc_codepage_func(void) { return 1252; }
C int c__ismbblead(u32 c) { (void)c; return 0; }
C int c__ismbbtrail(u32 c) { (void)c; return 0; }

/* ---------------------------------------------------------- stdlib -- */
C void *c_malloc(size_t n) { void *p = wl_alloc(n ? (u32)n : 1); if (!p) crt_errno = 12; return p; }
C void *c_calloc(size_t a, size_t b)
{
    if (a && b > 0xFFFFFFFFu / a) { crt_errno = 12; return 0; }
    u32 n = (u32)(a * b);
    void *p = wl_alloc(n ? n : 1);
    if (!p) crt_errno = 12;
    return p;
}
C void *c_realloc(void *p, size_t n) { return wl_realloc(p, (u32)n); }
C void c_free(void *p) { wl_free(p); }
C size_t c__msize(void *p) { return wl_size(p); }
C void *c__expand(void *p, size_t n) { return wl_size(p) >= n ? p : 0; }
C void *c__recalloc(void *p, size_t a, size_t b) { u32 old = wl_size(p); u8 *q = wl_realloc(p, (u32)(a * b)); if (q && a * b > old) memset(q + old, 0, a * b - old); return q; }
C void *c__aligned_malloc(size_t n, size_t al)
{
    if (al < 4) al = 4;
    u8 *b = wl_alloc((u32)(n + al + 4));
    if (!b) return 0;
    u8 *p = (u8 *)(((u32)b + 4 + al - 1) & ~(al - 1));
    ((u32 *)p)[-1] = (u32)b;
    return p;
}
C void c__aligned_free(void *p) { if (p) wl_free((void *)((u32 *)p)[-1]); }
C void *c__aligned_realloc(void *p, size_t n, size_t al)
{
    void *q = c__aligned_malloc(n, al);
    if (p && q) { u8 *b = (u8 *)((u32 *)p)[-1]; u32 avail = wl_size(b) - (u32)((u8 *)p - b); memcpy(q, p, avail < n ? avail : n); c__aligned_free(p); }
    return q;
}
C int c_atoi(const char *s) { return (int)wl_strtol(s, 0, 10); }
C long c_atol(const char *s) { return wl_strtol(s, 0, 10); }
C s64 c__atoi64(const char *s) { return wl_strtoll(s, 0, 10); }
C double c_atof(const char *s) { return wl_strtod(s, 0); }
C long c_strtol(const char *s, char **e, int b) { return wl_strtol(s, e, b); }
C unsigned long c_strtoul(const char *s, char **e, int b) { return wl_strtoul(s, e, b); }
C s64 c_strtoll(const char *s, char **e, int b) { return wl_strtoll(s, e, b); }
C double c_strtod(const char *s, char **e) { return wl_strtod(s, e); }
C float c_strtof(const char *s, char **e) { return (float)wl_strtod(s, e); }
static char *utoa_b(u64 v, char *buf, int base, int neg)
{
    char t[72]; int n = 0;
    do { int d = (int)(v % (u32)base); t[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v /= (u32)base; } while (v);
    char *p = buf;
    if (neg) *p++ = '-';
    while (n) *p++ = t[--n];
    *p = 0;
    return buf;
}
C char *c__itoa(int v, char *b, int base) { return utoa_b(base == 10 && v < 0 ? (u64)-(s64)v : (u32)v, b, base, base == 10 && v < 0); }
C char *c__ultoa(unsigned long v, char *b, int base) { return utoa_b(v, b, base, 0); }
C char *c__i64toa(s64 v, char *b, int base) { return utoa_b(base == 10 && v < 0 ? (u64)-v : (u64)v, b, base, base == 10 && v < 0); }
C char *c__ui64toa(u64 v, char *b, int base) { return utoa_b(v, b, base, 0); }
C int c__itoa_s(int v, char *b, size_t n, int base) { char t[40]; c__itoa(v, t, base); if (wl_strlen(t) + 1 > n) return 34; wl_strcpy(b, t); return 0; }
C WCHAR *c__itow(int v, WCHAR *b, int base) { char t[40]; c__itoa(v, t, base); wl_a2w(t, -1, b, 40); return b; }
C int c_abs(int v) { return v < 0 ? -v : v; }
C s64 c__abs64(s64 v) { return v < 0 ? -v : v; }
C s64 c_div(int a, int b) { u32 q = (u32)(a / b), r = (u32)(a % b); return (s64)(((u64)r << 32) | q); }
C int c_rand(void) { rand_state = rand_state * 214013u + 2531011u; return (int)((rand_state >> 16) & 0x7FFF); }
C void c_srand(unsigned s) { rand_state = s; }
C int c_rand_s(u32 *v) { *v = api->rand(); return 0; }
static void qs(u8 *b, size_t n, size_t sz, int (*cmp)(const void *, const void *), u8 *tmp)
{
    while (n > 1) {
        if (n < 8) {                 /* insertion sort for small runs */
            for (size_t i = 1; i < n; i++)
                for (size_t j = i; j > 0 && cmp(b + (j - 1) * sz, b + j * sz) > 0; j--) {
                    memcpy(tmp, b + j * sz, sz); memcpy(b + j * sz, b + (j - 1) * sz, sz); memcpy(b + (j - 1) * sz, tmp, sz);
                }
            return;
        }
        size_t m = n / 2;
        memcpy(tmp, b + m * sz, sz); memcpy(b + m * sz, b + (n - 1) * sz, sz); memcpy(b + (n - 1) * sz, tmp, sz);
        u8 *piv = b + (n - 1) * sz;
        size_t s = 0;
        for (size_t i = 0; i + 1 < n; i++)
            if (cmp(b + i * sz, piv) < 0) {
                if (i != s) { memcpy(tmp, b + i * sz, sz); memcpy(b + i * sz, b + s * sz, sz); memcpy(b + s * sz, tmp, sz); }
                s++;
            }
        memcpy(tmp, b + s * sz, sz); memcpy(b + s * sz, piv, sz); memcpy(piv, tmp, sz);
        if (s < n - s - 1) { qs(b, s, sz, cmp, tmp); b += (s + 1) * sz; n -= s + 1; }
        else { qs(b + (s + 1) * sz, n - s - 1, sz, cmp, tmp); n = s; }
    }
}
C void c_qsort(void *b, size_t n, size_t sz, int (*cmp)(const void *, const void *))
{
    u8 *tmp = wl_alloc((u32)sz);
    qs(b, n, sz, cmp, tmp);
    wl_free(tmp);
}
C void *c_bsearch(const void *k, const void *b, size_t n, size_t sz, int (*cmp)(const void *, const void *))
{
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        int c = cmp(k, (const u8 *)b + m * sz);
        if (!c) return (u8 *)b + m * sz;
        if (c < 0) hi = m; else lo = m + 1;
    }
    return 0;
}
C char *c_getenv(const char *n)
{
    int l = (int)wl_strlen(n);
    for (int i = 0; wl_proc.envp[i]; i++)
        if (!wl_strnicmp(wl_proc.envp[i], n, (size_t)l) && wl_proc.envp[i][l] == '=') return wl_proc.envp[i] + l + 1;
    return 0;
}
C WCHAR *c__wgetenv(const WCHAR *n)
{
    char *a = wl_w2a_dup(n); int l = (int)wl_strlen(a);
    for (int i = 0; wl_proc.envp[i]; i++)
        if (!wl_strnicmp(wl_proc.envp[i], a, (size_t)l) && wl_proc.envp[i][l] == '=') { wl_free(a); return wl_proc.wenvp[i] + l + 1; }
    wl_free(a);
    return 0;
}
C int c__putenv(const char *s) { (void)s; return 0; }
C int c_system(const char *c) { if (!c) return 1; return wl_shell(c); }
C int c__wsystem(const WCHAR *c) { char *a = wl_w2a_dup(c); int r = c_system(a); wl_free(a); return r; }
C void c__sleep(u32 ms) { wl_sleep(ms); }
C int c_getpid(void) { return 0x42; }

/* exit */
static void run_atexit(void)
{
    while (natexit > 0) { u32 f = atexit_fn[--natexit]; ((void (*)(void))f)(); }
}
C void c_exit(int c) { run_atexit(); wl_exit_process((u32)c); }
C void c__exit(int c) { wl_exit_process((u32)c); }
C void c__cexit(void) { run_atexit(); }
C void c__c_exit(void) { }
C void c_abort(void) { wl_fatal("The program called abort()."); }
C void c__amsg_exit(int n) { char m[64]; wl_snprintf(m, 64, "C runtime error R60%02d", n); wl_fatal(m); }
C void c__assert(const char *e, const char *f, unsigned l)
{
    char m[200]; wl_snprintf(m, sizeof m, "Assertion failed: %s (%s, line %u)", e, f, l);
    wl_fatal(m);
}
C void c__wassert(const WCHAR *e, const WCHAR *f, unsigned l) { char *a = wl_w2a_dup(e), *b = wl_w2a_dup(f); c__assert(a, b, l); }
C int c_atexit(u32 f) { if (natexit >= 64) return -1; atexit_fn[natexit++] = f; return 0; }
C u32 c__onexit(u32 f) { return c_atexit(f) ? 0 : f; }
C u32 c___dllonexit(u32 f, u32 **b, u32 **e) { (void)b; (void)e; return c__onexit(f); }
C int c__crt_atexit(u32 f) { return c_atexit(f); }
C int c__register_onexit_function(u32 *t, u32 f) { (void)t; return c_atexit(f); }
C int c__initialize_onexit_table(u32 *t) { if (t) t[0] = t[1] = t[2] = 0; return 0; }
C int c__execute_onexit_table(u32 *t) { (void)t; return 0; }
C void c__initterm(u32 *b, u32 *e) { for (; b < e; b++) if (*b) ((void (*)(void))*b)(); }
C int c__initterm_e(u32 *b, u32 *e) { for (; b < e; b++) if (*b) { int r = ((int (*)(void))*b)(); if (r) return r; } return 0; }
C void c__lock(int n) { (void)n; }
C void c__unlock(int n) { (void)n; }
C void c___set_app_type(int t) { (void)t; }
C void c___setusermatherr(u32 f) { (void)f; }
C int c__XcptFilter(u32 c, void *p) { (void)c; (void)p; return 0; }
C u32 c__controlfp(u32 n, u32 m) { (void)n; (void)m; return 0x9001F; }
C int c__controlfp_s(u32 *cur, u32 n, u32 m) { (void)n; (void)m; if (cur) *cur = 0x9001F; return 0; }
C u32 c__control87(u32 n, u32 m) { (void)n; (void)m; return 0x9001F; }
C u32 c__clearfp(void) { __asm__ volatile("fnclex"); return 0; }
C u32 c__statusfp(void) { return 0; }
C void c__fpreset(void) { __asm__ volatile("fninit"); }
C int c__set_error_mode(int m) { (void)m; return 0; }
C void c___lconv_init(void) { }
C int c__configthreadlocale(int f) { (void)f; return 1; }
C int *c__errno(void) { return &crt_errno; }
C u32 *c___doserrno(void) { static u32 d; return &d; }
C u32 c_signal(int s, u32 h) { (void)s; (void)h; return 0; }
C int c_raise(int s) { if (s == 22 || s == 2) wl_fatal("The program raised a fatal signal."); return 0; }
C int c__set_new_mode(int m) { (void)m; return 0; }
C int c__query_new_mode(void) { return 0; }
C void c__set_app_type(int t) { (void)t; }
C int c__set_fmode(int m) { crt_fmode = m; return 0; }
C int c__get_fmode(int *m) { *m = crt_fmode; return 0; }
C u32 c__set_invalid_parameter_handler(u32 h) { (void)h; return 0; }
C void c__invalid_parameter_noinfo(void) { }
C void c__invalid_parameter_noinfo_noreturn(void) { wl_fatal("The program passed an invalid parameter to the C runtime."); }
C int c__seh_filter_exe(u32 c, void *p) { (void)c; (void)p; return 0; }
C int c__seh_filter_dll(u32 c, void *p) { (void)c; (void)p; return 0; }
C void c__register_thread_local_exe_atexit_callback(u32 f) { (void)f; }
C void c_terminate(void) { wl_fatal("The program called terminate()."); }
C u32 c__set_purecall_handler(u32 h) { (void)h; return 0; }
C void c__purecall(void) { wl_fatal("Pure virtual function call."); }
C int c__crt_debugger_hook(int n) { (void)n; return 0; }
C int c__resetstkoflw(void) { return 1; }
C int c__heapchk(void) { return -2; }
C int c__heapmin(void) { return 0; }
C int c__getdrive(void) { return 3; }
C u32 c___threadid(void) { return wl_cur ? wl_cur->id : 1; }
C u32 c___threadhandle(void) { return 0xFFFFFFFE; }
C char *c_setlocale(int c, const char *l) { (void)c; (void)l; return "C"; }
C WCHAR *c__wsetlocale(int c, const WCHAR *l) { static WCHAR cl[2] = { 'C', 0 }; (void)c; (void)l; return cl; }
C void *c_localeconv(void)
{
    static char dot[] = ".", empty[] = "";
    static char *lc[20];
    lc[0] = dot; for (int i = 1; i < 10; i++) lc[i] = empty;
    for (int i = 10; i < 20; i++) lc[i] = (char *)0x7F7F7F7F;
    return lc;
}
C void *c__create_locale(int c, const char *l) { (void)c; (void)l; return wl_alloc(16); }
C void c__free_locale(void *l) { wl_free(l); }

/* argv/environment */
static void args_init(void)
{
    argc_v = wl_proc.argc; argv_v = wl_proc.argv; wargv_v = wl_proc.wargv;
    environ_v = wl_proc.envp; initenv_v = wl_proc.envp; wenviron_v = wl_proc.wenvp;
    acmdln = wl_proc.cmdline; wcmdln = wl_proc.wcmdline;
}
C int c___getmainargs(int *ac, char ***av, char ***ev, int glob, void *si) { (void)glob; (void)si; args_init(); *ac = argc_v; *av = argv_v; *ev = environ_v; return 0; }
C int c___wgetmainargs(int *ac, WCHAR ***av, WCHAR ***ev, int glob, void *si) { (void)glob; (void)si; args_init(); *ac = argc_v; *av = wargv_v; *ev = wenviron_v; return 0; }
C char **c___p__acmdln(void) { args_init(); return &acmdln; }
C WCHAR **c___p__wcmdln(void) { args_init(); return &wcmdln; }
C int *c___p__commode(void) { return &crt_commode; }
C int *c___p__fmode(void) { return &crt_fmode; }
C int *c___p___argc(void) { args_init(); return &argc_v; }
C char ***c___p___argv(void) { args_init(); return &argv_v; }
C WCHAR ***c___p___wargv(void) { args_init(); return &wargv_v; }
C char ***c___p__environ(void) { args_init(); return &environ_v; }
C WCHAR ***c___p__wenviron(void) { args_init(); return &wenviron_v; }
C char ***c___p___initenv(void) { args_init(); return &initenv_v; }
C int c__configure_narrow_argv(int m) { (void)m; args_init(); return 0; }
C int c__initialize_narrow_environment(void) { args_init(); return 0; }
C char **c__get_initial_narrow_environment(void) { args_init(); return environ_v; }
C WCHAR **c__get_initial_wide_environment(void) { args_init(); return wenviron_v; }
C char *c__get_narrow_winmain_command_line(void)
{
    args_init();
    char *p = acmdln; int q = 0;
    while (*p && (q || (*p != ' ' && *p != '\t'))) { if (*p == '"') q = !q; p++; }
    while (*p == ' ' || *p == '\t') p++;
    return p;
}
C WCHAR *c__get_wide_winmain_command_line(void) { char *p = c__get_narrow_winmain_command_line(); return wcmdln + (p - acmdln); }

/* threads */
typedef struct { u32 fn, arg; } bt_t;
static u32 WINAPI bt_tramp(u32 p) { bt_t *b = (bt_t *)p; ((void (*)(u32))b->fn)(b->arg); return 0; }
C u32 c__beginthread(u32 fn, u32 ss, u32 arg) { (void)ss; bt_t *b = wl_alloc(sizeof *b); b->fn = fn; b->arg = arg; return wl_create_thread((u32)bt_tramp, (u32)b, 0, 0); }
C u32 c__beginthreadex(void *sec, u32 ss, u32 fn, u32 arg, u32 fl, u32 *tid) { (void)sec; (void)ss; return wl_create_thread(fn, arg, (fl & 4) != 0, tid); }
C void c__endthread(void) { wl_exit_thread(0); }
C void c__endthreadex(u32 c) { wl_exit_thread(c); }

/* ------------------------------------------------------------- maths -- */
C double c_sqrt(double x) { return wl_sqrt(x); }
C double c_pow(double x, double y) { return wl_pow(x, y); }
C double c_floor(double x) { return wl_floor(x); }
C double c_ceil(double x) { return wl_ceil(x); }
C double c_fabs(double x) { return wl_fabs(x); }
C double c_sin(double x) { return wl_sin(x); }
C double c_cos(double x) { return wl_cos(x); }
C double c_tan(double x) { return wl_tan(x); }
C double c_atan2(double y, double x) { return wl_atan2(y, x); }
C double c_atan(double x) { return wl_atan2(x, 1.0); }
C double c_asin(double x) { return wl_atan2(x, wl_sqrt(1 - x * x)); }
C double c_acos(double x) { return wl_atan2(wl_sqrt(1 - x * x), x); }
C double c_exp(double x) { return wl_exp(x); }
C double c_log(double x) { return wl_log(x); }
C double c_log10(double x) { return wl_log(x) * 0.43429448190325176; }
C double c_log2(double x) { return wl_log(x) * 1.4426950408889634; }
C double c_fmod(double x, double y) { return wl_fmod(x, y); }
C double c_sinh(double x) { double e = wl_exp(x); return (e - 1 / e) / 2; }
C double c_cosh(double x) { double e = wl_exp(x); return (e + 1 / e) / 2; }
C double c_tanh(double x) { double e = wl_exp(2 * x); return (e - 1) / (e + 1); }
C double c__hypot(double x, double y) { return wl_sqrt(x * x + y * y); }
C double c_modf(double x, double *ip) { double i = x < 0 ? wl_ceil(x) : wl_floor(x); *ip = i; return x - i; }
C double c_ldexp(double x, int e) { return x * wl_pow(2.0, e); }
C double c_frexp(double x, int *e)
{
    *e = 0;
    if (x == 0) return 0;
    double a = x < 0 ? -x : x;
    while (a >= 1) { a /= 2; (*e)++; }
    while (a < 0.5) { a *= 2; (*e)--; }
    return x < 0 ? -a : a;
}
C double c_round(double x) { return x < 0 ? -wl_floor(-x + 0.5) : wl_floor(x + 0.5); }
C double c_trunc(double x) { return x < 0 ? wl_ceil(x) : wl_floor(x); }
C long c_lround(double x) { return (long)c_round(x); }
C double c_fmin(double a, double b) { return a < b ? a : b; }
C double c_fmax(double a, double b) { return a > b ? a : b; }
C float c_sqrtf(float x) { return (float)wl_sqrt(x); }
C float c_sinf(float x) { return (float)wl_sin(x); }
C float c_cosf(float x) { return (float)wl_cos(x); }
C float c_tanf(float x) { return (float)wl_tan(x); }
C float c_powf(float x, float y) { return (float)wl_pow(x, y); }
C float c_floorf(float x) { return (float)wl_floor(x); }
C float c_ceilf(float x) { return (float)wl_ceil(x); }
C float c_fabsf(float x) { return x < 0 ? -x : x; }
C float c_atan2f(float y, float x) { return (float)wl_atan2(y, x); }
C float c_fmodf(float x, float y) { return (float)wl_fmod(x, y); }
C float c_expf(float x) { return (float)wl_exp(x); }
C float c_logf(float x) { return (float)wl_log(x); }
C float c_roundf(float x) { return (float)c_round(x); }
C int c__isnan(double x) { return x != x; }
C int c__finite(double x) { return x == x && x - x == 0; }
C double c__copysign(double x, double y) { double a = x < 0 ? -x : x; return y < 0 ? -a : a; }
C double c__chgsign(double x) { return -x; }
/* the MSVC "intrinsic" maths take their argument(s) on the x87 stack */
__asm__(
    ".text\n"
    "c__CIsqrt: fsqrt\n ret\n"
    "c__CIsin: fsin\n ret\n"
    "c__CIcos: fcos\n ret\n"
    "c__CItan: fptan\n fstp %st(0)\n ret\n"
    "c__CIatan: fld1\n fpatan\n ret\n"
    "c__CIatan2: fpatan\n ret\n"
    "c__CIlog: fldln2\n fxch\n fyl2x\n ret\n"
    "c__CIlog10: fldlg2\n fxch\n fyl2x\n ret\n"
    "c__CIfmod: fxch\n1: fprem\n fnstsw %ax\n sahf\n jp 1b\n fstp %st(1)\n ret\n"
    /* _ftol: truncate st(0) to a 64-bit integer in edx:eax */
    "c__ftol:\n"
    "  subl $12, %esp\n"
    "  fnstcw 8(%esp)\n"
    "  movw 8(%esp), %ax\n"
    "  orw $0x0C00, %ax\n"
    "  movw %ax, 10(%esp)\n"
    "  fldcw 10(%esp)\n"
    "  fistpll (%esp)\n"
    "  fldcw 8(%esp)\n"
    "  movl (%esp), %eax\n"
    "  movl 4(%esp), %edx\n"
    "  addl $12, %esp\n"
    "  ret\n"
    "c__CIexp_pow_helper: ret\n"
);
extern char c__CIsqrt[], c__CIsin[], c__CIcos[], c__CItan[], c__CIatan[], c__CIatan2[], c__CIlog[], c__CIlog10[], c__CIfmod[], c__ftol[];
__attribute__((used)) double ci_pow_impl(double x, double y) { return wl_pow(x, y); }
__attribute__((used)) double ci_exp_impl(double x) { return wl_exp(x); }
/* _CIpow / _CIexp: arguments on the FPU stack; spill them and call C */
__asm__(
    ".text\n"
    "c__CIpow:\n"
    "  subl $16, %esp\n"
    "  fstpl 8(%esp)\n"      /* y = st0 */
    "  fstpl (%esp)\n"       /* x */
    "  call ci_pow_impl\n"
    "  addl $16, %esp\n"
    "  ret\n"
    "c__CIexp:\n"
    "  subl $8, %esp\n"
    "  fstpl (%esp)\n"
    "  call ci_exp_impl\n"
    "  addl $8, %esp\n"
    "  ret\n"
);
extern char c__CIpow[], c__CIexp[];
static void *keep_ci[] = { (void *)ci_pow_impl, (void *)ci_exp_impl };

/* MSVC 64-bit integer helpers (stdcall-like: callee pops 16 bytes) */
__attribute__((used)) s64 alldiv(s64 a, s64 b) { return b ? a / b : 0; }
__attribute__((used)) u64 aulldiv(u64 a, u64 b) { return b ? a / b : 0; }
__attribute__((used)) s64 allrem(s64 a, s64 b) { return b ? a % b : 0; }
__attribute__((used)) u64 aullrem(u64 a, u64 b) { return b ? a % b : 0; }
__attribute__((used)) s64 allmul(s64 a, s64 b) { return a * b; }
__asm__(
    ".text\n"
    "c__alldiv: pushl 16(%esp)\n pushl 16(%esp)\n pushl 16(%esp)\n pushl 16(%esp)\n call alldiv\n addl $16, %esp\n ret $16\n"
    "c__aulldiv: pushl 16(%esp)\n pushl 16(%esp)\n pushl 16(%esp)\n pushl 16(%esp)\n call aulldiv\n addl $16, %esp\n ret $16\n"
    "c__allrem: pushl 16(%esp)\n pushl 16(%esp)\n pushl 16(%esp)\n pushl 16(%esp)\n call allrem\n addl $16, %esp\n ret $16\n"
    "c__aullrem: pushl 16(%esp)\n pushl 16(%esp)\n pushl 16(%esp)\n pushl 16(%esp)\n call aullrem\n addl $16, %esp\n ret $16\n"
    "c__allmul: pushl 16(%esp)\n pushl 16(%esp)\n pushl 16(%esp)\n pushl 16(%esp)\n call allmul\n addl $16, %esp\n ret $16\n"
    /* shifts: value in edx:eax, count in cl */
    "c__allshl: shldl %cl, %eax, %edx\n shll %cl, %eax\n testb $32, %cl\n jz 1f\n movl %eax, %edx\n xorl %eax, %eax\n1: ret\n"
    "c__allshr: shrdl %cl, %edx, %eax\n sarl %cl, %edx\n testb $32, %cl\n jz 1f\n movl %edx, %eax\n sarl $31, %edx\n1: ret\n"
    "c__aullshr: shrdl %cl, %edx, %eax\n shrl %cl, %edx\n testb $32, %cl\n jz 1f\n movl %edx, %eax\n xorl %edx, %edx\n1: ret\n"
);
extern char c__alldiv[], c__aulldiv[], c__allrem[], c__aullrem[], c__allmul[], c__allshl[], c__allshr[], c__aullshr[];
static void *keep_ll[] = { (void *)alldiv, (void *)aulldiv, (void *)allrem, (void *)aullrem, (void *)allmul };

/* setjmp/longjmp keep their state in the program's own jmp_buf */
__asm__(
    ".text\n"
    "c__setjmp:\n"
    "  movl 4(%esp), %eax\n"
    "  movl %ebp, 0(%eax)\n"
    "  movl %ebx, 4(%eax)\n"
    "  movl %edi, 8(%eax)\n"
    "  movl %esi, 12(%eax)\n"
    "  leal 4(%esp), %ecx\n"
    "  movl %ecx, 16(%eax)\n"
    "  movl (%esp), %ecx\n"
    "  movl %ecx, 20(%eax)\n"
    "  movl %fs:0, %ecx\n"
    "  movl %ecx, 24(%eax)\n"
    "  xorl %eax, %eax\n"
    "  ret\n"
    "c_longjmp:\n"
    "  movl 4(%esp), %edx\n"
    "  movl 8(%esp), %eax\n"
    "  testl %eax, %eax\n"
    "  jnz 1f\n"
    "  incl %eax\n"
    "1:\n"
    "  movl 24(%edx), %ecx\n"
    "  movl %ecx, %fs:0\n"
    "  movl 0(%edx), %ebp\n"
    "  movl 4(%edx), %ebx\n"
    "  movl 8(%edx), %edi\n"
    "  movl 12(%edx), %esi\n"
    "  movl 16(%edx), %esp\n"
    "  jmp *20(%edx)\n"
);
extern char c__setjmp[], c_longjmp[];

/* -------------------------------------------------------------- time -- */
typedef struct { int sec, min, hour, mday, mon, year, wday, yday, isdst; } crt_tm;
static int lp(int y) { return (y % 4 == 0 && y % 100) || y % 400 == 0; }
static const int md[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
static u32 now_unix(void)
{
    int h, mi, s, y, mo, d;
    api->clock(&h, &mi, &s, &y, &mo, &d);
    if (y < 100) y += 2000;
    if (y < 1980 || mo < 1 || mo > 12) { y = 2026; mo = 1; d = 1; }
    u32 days = 0;
    for (int yy = 1970; yy < y; yy++) days += lp(yy) ? 366 : 365;
    for (int m = 1; m < mo; m++) days += (u32)md[m - 1] + (m == 2 && lp(y));
    days += (u32)d - 1;
    return ((days * 24 + (u32)h) * 60 + (u32)mi) * 60 + (u32)s;
}
C u32 c_time(u32 *t) { u32 v = now_unix(); if (t) *t = v; return v; }
C s64 c__time64(s64 *t) { s64 v = now_unix(); if (t) *t = v; return v; }
C u32 c_clock(void) { return api->ms(); }
static crt_tm tmv;
static crt_tm *tm_of(u32 t)
{
    u32 days = t / 86400, rem = t % 86400;
    tmv.hour = (int)(rem / 3600); tmv.min = (int)(rem / 60 % 60); tmv.sec = (int)(rem % 60);
    tmv.wday = (int)((days + 4) % 7);
    int y = 1970;
    while (days >= (u32)(lp(y) ? 366 : 365)) { days -= lp(y) ? 366 : 365; y++; }
    tmv.yday = (int)days;
    int m = 0;
    while (days >= (u32)(md[m] + (m == 1 && lp(y)))) { days -= (u32)(md[m] + (m == 1 && lp(y))); m++; }
    tmv.year = y - 1900; tmv.mon = m; tmv.mday = (int)days + 1; tmv.isdst = 0;
    return &tmv;
}
C crt_tm *c_localtime(const u32 *t) { return tm_of(*t); }
C crt_tm *c__localtime64(const s64 *t) { return tm_of((u32)*t); }
C int c__localtime64_s(crt_tm *o, const s64 *t) { *o = *tm_of((u32)*t); return 0; }
C int c__localtime32_s(crt_tm *o, const u32 *t) { *o = *tm_of(*t); return 0; }
C u32 c_mktime(crt_tm *tm)
{
    int y = tm->year + 1900;
    u32 days = 0;
    for (int yy = 1970; yy < y; yy++) days += lp(yy) ? 366 : 365;
    for (int m = 0; m < tm->mon && m < 12; m++) days += (u32)md[m] + (m == 1 && lp(y));
    days += (u32)tm->mday - 1;
    u32 t = ((days * 24 + (u32)tm->hour) * 60 + (u32)tm->min) * 60 + (u32)tm->sec;
    *tm = *tm_of(t);
    return t;
}
C s64 c__mktime64(crt_tm *tm) { return c_mktime(tm); }
C double c_difftime(u32 a, u32 b) { return (double)a - (double)b; }
C double c__difftime64(s64 a, s64 b) { return (double)(a - b); }
static const char *wdn[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
static const char *mn[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
C size_t c_strftime(char *o, size_t n, const char *f, const crt_tm *t)
{
    size_t k = 0;
    char tmp[64];
    for (; *f && k + 1 < n; f++) {
        if (*f != '%') { o[k++] = *f; continue; }
        f++;
        if (*f == '#') f++;
        tmp[0] = 0;
        switch (*f) {
        case 'Y': wl_snprintf(tmp, 64, "%d", t->year + 1900); break;
        case 'y': wl_snprintf(tmp, 64, "%02d", t->year % 100); break;
        case 'm': wl_snprintf(tmp, 64, "%02d", t->mon + 1); break;
        case 'd': wl_snprintf(tmp, 64, "%02d", t->mday); break;
        case 'H': wl_snprintf(tmp, 64, "%02d", t->hour); break;
        case 'I': wl_snprintf(tmp, 64, "%02d", t->hour % 12 ? t->hour % 12 : 12); break;
        case 'M': wl_snprintf(tmp, 64, "%02d", t->min); break;
        case 'S': wl_snprintf(tmp, 64, "%02d", t->sec); break;
        case 'p': wl_strcpy(tmp, t->hour < 12 ? "AM" : "PM"); break;
        case 'A': wl_strcpy(tmp, wdn[t->wday % 7]); break;
        case 'a': wl_strncpy0(tmp, wdn[t->wday % 7], 4); break;
        case 'B': wl_strcpy(tmp, mn[t->mon % 12]); break;
        case 'b': case 'h': wl_strncpy0(tmp, mn[t->mon % 12], 4); break;
        case 'j': wl_snprintf(tmp, 64, "%03d", t->yday + 1); break;
        case 'c': wl_snprintf(tmp, 64, "%02d/%02d/%02d %02d:%02d:%02d", t->mon + 1, t->mday, t->year % 100, t->hour, t->min, t->sec); break;
        case 'x': wl_snprintf(tmp, 64, "%02d/%02d/%02d", t->mon + 1, t->mday, t->year % 100); break;
        case 'X': case 'T': wl_snprintf(tmp, 64, "%02d:%02d:%02d", t->hour, t->min, t->sec); break;
        case 'w': wl_snprintf(tmp, 64, "%d", t->wday); break;
        case 'Z': case 'z': break;
        case '%': wl_strcpy(tmp, "%"); break;
        default: break;
        }
        for (char *p = tmp; *p && k + 1 < n; p++) o[k++] = *p;
    }
    o[k] = 0;
    return k;
}
C char *c_asctime(const crt_tm *t)
{
    static char b[32];
    wl_snprintf(b, 32, "%.3s %.3s %2d %02d:%02d:%02d %d\n", wdn[t->wday % 7], mn[t->mon % 12], t->mday, t->hour, t->min, t->sec, t->year + 1900);
    return b;
}
C char *c_ctime(const u32 *t) { return c_asctime(tm_of(*t)); }
C char *c__ctime64(const s64 *t) { return c_asctime(tm_of((u32)*t)); }
C void c__ftime(u32 *tb) { tb[0] = now_unix(); ((u16 *)tb)[2] = (u16)(api->ms() % 1000); ((u16 *)tb)[3] = 0; ((u16 *)tb)[4] = 0; }
C char *c__strdate(char *b) { crt_tm *t = tm_of(now_unix()); wl_snprintf(b, 9, "%02d/%02d/%02d", t->mon + 1, t->mday, t->year % 100); return b; }
C char *c__strtime(char *b) { crt_tm *t = tm_of(now_unix()); wl_snprintf(b, 9, "%02d:%02d:%02d", t->hour, t->min, t->sec); return b; }

/* ------------------------------------------------------- C++ (MSVC) -- */
C void *c_operator_new(size_t n) { return wl_alloc(n ? (u32)n : 1); }
C void c_operator_delete(void *p) { wl_free(p); }
C void c__CxxThrowException(void *obj, void *info)
{
    u32 args[3] = { 0x19930520, (u32)obj, (u32)info };
    wl_raise(0xE06D7363, 1, 3, args);
}

void wl_crt_reset(void)
{
    memset(iob, 0, sizeof iob);
    memset(fx, 0, sizeof fx);
    for (int i = 0; i < 3; i++) { fx[i].used = 1; fx[i].fd = i; fx[i].unget = -1; iob[i].file = i; iob[i].flag = i ? 2 : 1; }
    for (int i = 0; i < NFD; i++) { fds[i] = 0; fd_used[i] = i < 3; }
    in_len = in_pos = 0;
    natexit = 0; crt_errno = 0; rand_state = 1;
    ctype_init();
    args_init();
    (void)keep_ci; (void)keep_ll; (void)fp_of;
}

#define E(n) { #n, (void *)c_##n }
#define EA(n, f) { n, (void *)f }
const wl_export_t wl_exp_crt[] = {
    /* data */
    EA("_iob", iob), EA("__mb_cur_max", &mb_cur_max), EA("_pctype", &pctype), EA("_ctype", ctab),
    EA("__initenv", &initenv_v), EA("_environ", &environ_v), EA("_wenviron", &wenviron_v), EA("_acmdln", &acmdln),
    EA("_wcmdln", &wcmdln), EA("_fmode", &crt_fmode), EA("_commode", &crt_commode), EA("__argc", &argc_v),
    EA("__argv", &argv_v), EA("__wargv", &wargv_v),
    /* stdio */
    E(printf), E(fprintf), E(vprintf), E(vfprintf), E(sprintf), E(vsprintf), E(snprintf), E(vsnprintf),
    E(_vsnprintf), E(_snprintf), E(_scprintf), E(_vscprintf), E(wprintf), E(fwprintf), E(vwprintf), E(vfwprintf),
    E(swprintf), EA("_swprintf", c_swprintf), E(_snwprintf), E(_vsnwprintf), E(vswprintf), EA("_vswprintf", c_vswprintf),
    E(scanf), E(fscanf), E(sscanf), E(vsscanf), E(vfscanf), E(fputc), EA("putc", c_fputc), E(putchar), E(fputs), E(puts),
    E(fputws), E(fputwc), EA("putwc", c_fputwc), E(_putws), E(fwrite), E(fread), E(fgetc), EA("getc", c_fgetc), E(getchar),
    EA("_fgetchar", c_getchar), EA("_fputchar", c_putchar), E(ungetc), E(fgets), E(fgetws), E(gets), E(feof), E(ferror),
    E(clearerr), E(fflush), E(setvbuf), E(setbuf), E(_open), E(_wopen), EA("open", c__open), E(_close), EA("close", c__close),
    E(_read), EA("read", c__read), E(_write), EA("write", c__write), E(_lseek), EA("lseek", c__lseek), E(_lseeki64),
    E(_filelength), E(_eof), E(_isatty), EA("isatty", c__isatty), E(_setmode), E(_fileno), EA("fileno", c__fileno),
    E(_dup), E(_dup2), E(_access), EA("access", c__access), E(_waccess), E(_unlink), EA("unlink", c__unlink),
    EA("remove", c__unlink), E(_wunlink), EA("_wremove", c__wunlink), E(rename), E(_mkdir), EA("mkdir", c__mkdir), E(_rmdir),
    E(_chdir), E(_getcwd), EA("getcwd", c__getcwd), E(_stat), EA("_stat32", c__stat), EA("stat", c__stat), EA("_stati64", c__stat),
    E(_fstat), EA("_fstat32", c__fstat), EA("fstat", c__fstat), EA("_fstati64", c__fstat), E(fopen), E(_wfopen), E(fopen_s), E(_fdopen),
    E(fclose), E(freopen), E(fseek), E(ftell), E(_fseeki64), E(_ftelli64), E(rewind), E(fgetpos), E(fsetpos), E(tmpfile),
    E(_filbuf), E(_flsbuf), E(__iob_func), E(__acrt_iob_func), E(perror),
    E(_getch), E(_getche), E(_kbhit), E(_putch), E(_cputs), E(_cprintf), EA("getch", c__getch), EA("kbhit", c__kbhit),
    EA("_getwch", c__getch), EA("putch", c__putch),
    E(__stdio_common_vfprintf), E(__stdio_common_vfwprintf), E(__stdio_common_vsprintf), E(__stdio_common_vsnprintf_s),
    E(__stdio_common_vsprintf_s), E(__stdio_common_vswprintf), E(__stdio_common_vfscanf), E(__stdio_common_vsscanf),
    /* strings */
    E(strlen), E(strcpy), E(strncpy), E(strcat), E(strncat), E(strcmp), E(strncmp), E(_stricmp), EA("_strcmpi", c__stricmp),
    EA("stricmp", c__stricmp), EA("strcmpi", c__stricmp), EA("_stricoll", c__stricmp), E(_strnicmp), EA("strnicmp", c__strnicmp),
    E(strchr), E(strrchr), E(strstr), E(_strdup), EA("strdup", c__strdup), E(strspn), E(strcspn), E(strpbrk), E(strtok),
    E(strtok_s), E(_strlwr), EA("strlwr", c__strlwr), E(_strupr), EA("strupr", c__strupr), E(_strrev), E(strerror),
    E(memcmp), E(memchr), E(memmove), E(memcpy), E(memset), E(memcpy_s), EA("memmove_s", c_memcpy_s), E(strcpy_s),
    E(strcat_s), E(strncpy_s), E(strcoll), E(strxfrm), E(strnlen), E(wcslen), E(wcscpy), E(wcsncpy), E(wcscat), E(wcscmp),
    E(wcsncmp), E(_wcsicmp), E(_wcsnicmp), E(wcschr), E(wcsrchr), E(wcsstr), E(_wcsdup), E(wcstombs), E(mbstowcs),
    E(mbtowc), E(wctomb), E(mblen), E(wcstol), E(wcstoul), E(wcstod), E(_wtoi), EA("_wtol", c__wtoi),
    /* ctype */
    E(isalpha), E(isdigit), E(isalnum), E(isspace), E(isupper), E(islower), E(isxdigit), E(ispunct), E(iscntrl),
    E(isprint), E(isgraph), E(isblank), E(toupper), E(tolower), EA("_toupper", c_toupper), EA("_tolower", c_tolower),
    E(_isctype), E(__isascii), EA("isascii", c___isascii), E(iswctype), EA("is_wctype", c_iswctype), E(iswalpha), E(iswdigit),
    E(iswspace), E(iswalnum), E(iswupper), E(iswlower), E(iswxdigit), E(iswpunct), E(iswprint),
    EA("towupper", c_toupper), EA("towlower", c_tolower), E(__pctype_func), E(__p___mb_cur_max), E(___mb_cur_max_func),
    E(___lc_codepage_func), E(_ismbblead), E(_ismbbtrail),
    /* stdlib */
    E(malloc), E(calloc), E(realloc), E(free), E(_msize), E(_expand), E(_recalloc), E(_aligned_malloc), E(_aligned_free),
    E(_aligned_realloc), E(atoi), E(atol), EA("atoll", c__atoi64), E(_atoi64), E(atof), E(strtol), E(strtoul), E(strtoll),
    EA("strtoull", c_strtoll), EA("_strtoi64", c_strtoll), EA("_strtoui64", c_strtoll), E(strtod), E(strtof),
    E(_itoa), EA("itoa", c__itoa), EA("_ltoa", c__itoa), EA("ltoa", c__itoa), E(_ultoa), E(_i64toa), E(_ui64toa), E(_itoa_s),
    E(_itow), E(abs), EA("labs", c_abs), E(_abs64), EA("llabs", c__abs64), E(div), EA("ldiv", c_div), E(rand), E(srand), E(rand_s),
    E(qsort), E(bsearch), E(getenv), E(_wgetenv), E(_putenv), EA("putenv", c__putenv), E(system), E(_wsystem), E(_sleep),
    E(getpid), EA("_getpid", c_getpid),
    E(exit), E(_exit), EA("_Exit", c__exit), EA("quick_exit", c__exit), E(_cexit), E(_c_exit), E(abort), E(_amsg_exit),
    E(_assert), E(_wassert), E(atexit), E(_onexit), E(__dllonexit), E(_crt_atexit), EA("_crt_at_quick_exit", c__crt_atexit),
    E(_register_onexit_function), E(_initialize_onexit_table), E(_execute_onexit_table), E(_initterm), E(_initterm_e),
    E(_lock), E(_unlock), E(__set_app_type), E(__setusermatherr), EA("_setusermatherr", c___setusermatherr), E(_XcptFilter),
    E(_controlfp), E(_controlfp_s), E(_control87), E(_clearfp), E(_statusfp), E(_fpreset), E(_set_error_mode), E(__lconv_init),
    E(_configthreadlocale), E(_errno), E(__doserrno), E(signal), E(raise), E(_set_new_mode), E(_query_new_mode),
    E(_set_app_type), E(_set_fmode), E(_get_fmode), E(_set_invalid_parameter_handler), EA("_set_thread_local_invalid_parameter_handler", c__set_invalid_parameter_handler),
    E(_invalid_parameter_noinfo), E(_invalid_parameter_noinfo_noreturn), E(_seh_filter_exe), E(_seh_filter_dll),
    E(_register_thread_local_exe_atexit_callback), E(terminate), E(_set_purecall_handler), E(_purecall), E(_crt_debugger_hook),
    E(_resetstkoflw), E(_heapchk), E(_heapmin), E(_getdrive), E(__threadid), E(__threadhandle), E(setlocale), E(_wsetlocale),
    E(localeconv), E(_create_locale), E(_free_locale),
    E(__getmainargs), E(__wgetmainargs), E(__p__acmdln), E(__p__wcmdln), E(__p__commode), E(__p__fmode), E(__p___argc),
    E(__p___argv), E(__p___wargv), E(__p__environ), E(__p__wenviron), E(__p___initenv), E(_configure_narrow_argv),
    EA("_configure_wide_argv", c__configure_narrow_argv), E(_initialize_narrow_environment),
    EA("_initialize_wide_environment", c__initialize_narrow_environment), E(_get_initial_narrow_environment),
    E(_get_initial_wide_environment), E(_get_narrow_winmain_command_line), E(_get_wide_winmain_command_line),
    E(_beginthread), E(_beginthreadex), E(_endthread), E(_endthreadex),
    /* maths */
    E(sqrt), E(pow), E(floor), E(ceil), E(fabs), E(sin), E(cos), E(tan), E(atan2), E(atan), E(asin), E(acos), E(exp),
    E(log), E(log10), E(log2), E(fmod), E(sinh), E(cosh), E(tanh), E(_hypot), EA("hypot", c__hypot), E(modf), E(ldexp),
    E(frexp), E(round), E(trunc), E(lround), E(fmin), E(fmax), E(sqrtf), E(sinf), E(cosf), E(tanf), E(powf), E(floorf),
    E(ceilf), E(fabsf), E(atan2f), E(fmodf), E(expf), E(logf), E(roundf), E(_isnan), E(_finite), E(_copysign), E(_chgsign),
    EA("_CIsqrt", c__CIsqrt), EA("_CIsin", c__CIsin), EA("_CIcos", c__CIcos), EA("_CItan", c__CItan),
    EA("_CIatan", c__CIatan), EA("_CIatan2", c__CIatan2), EA("_CIlog", c__CIlog), EA("_CIlog10", c__CIlog10),
    EA("_CIfmod", c__CIfmod), EA("_CIpow", c__CIpow), EA("_CIexp", c__CIexp), EA("_ftol", c__ftol), EA("_ftol2", c__ftol),
    EA("_ftol2_sse", c__ftol), EA("_alldiv", c__alldiv), EA("_aulldiv", c__aulldiv), EA("_allrem", c__allrem),
    EA("_aullrem", c__aullrem), EA("_allmul", c__allmul), EA("_allshl", c__allshl), EA("_allshr", c__allshr),
    EA("_aullshr", c__aullshr),
    EA("_setjmp", c__setjmp), EA("_setjmp3", c__setjmp), EA("setjmp", c__setjmp), EA("longjmp", c_longjmp),
    /* time */
    E(time), EA("_time32", c_time), E(_time64), E(clock), E(localtime), EA("_localtime32", c_localtime), E(_localtime64),
    E(_localtime64_s), E(_localtime32_s), EA("gmtime", c_localtime), EA("_gmtime32", c_localtime), EA("_gmtime64", c__localtime64),
    E(mktime), EA("_mktime32", c_mktime), E(_mktime64), E(difftime), EA("_difftime32", c_difftime), E(_difftime64),
    E(strftime), E(asctime), E(ctime), EA("_ctime32", c_ctime), E(_ctime64), E(_ftime), EA("_ftime32", c__ftime),
    EA("_ftime64", c__ftime), E(_strdate), E(_strtime),
    /* C++ */
    EA("??2@YAPAXI@Z", c_operator_new), EA("??3@YAXPAX@Z", c_operator_delete), EA("??_U@YAPAXI@Z", c_operator_new),
    EA("??_V@YAXPAX@Z", c_operator_delete), E(_CxxThrowException),
    { 0, 0 }
};
