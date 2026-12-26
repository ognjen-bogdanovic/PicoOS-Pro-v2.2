/* files.c -- File Explorer for PicoOS, written from scratch.
 *
 * A real file manager in a desktop window:
 *   - a sidebar with Home, This PC, Downloads, Documents, Pictures, Music
 *     and Videos; back / forward / up and a clickable address bar;
 *   - folders: PicoOS keeps one flat list of files, a "/" in a name is a
 *     folder ("Documents/plan.txt"); an empty folder keeps a hidden
 *     ".folder" marker so it survives a reboot;
 *   - right-click menus: open, open with Notepad, extract a .zip, cut, copy,
 *     paste, rename, delete, properties, new folder, new text file;
 *   - ZIP extraction with its own streaming inflate (any size: big files go
 *     straight to the stick through the kernel's file handles);
 *   - copying works for files of any size (big ones are streamed).
 * The PicoOS system files (programs, settings, the account list ...) are not
 * in Home: they live in C:\System, behind a warning.  Every account has its own
 * folder C:\Users\<name>; a standard user cannot see or change another user's
 * files, an administrator can.  (This is enforced by the File Explorer; PicoOS
 * has no kernel file permissions.)
 */
#include "picoapp.h"

/* ------------------------------------------------------------ helpers -- */
static int slen(const char *s) { int n = 0; while (s && s[n]) n++; return n; }
static void scpy(char *d, const char *s, int max) { int i = 0; if (max <= 0) return; for (; s && s[i] && i < max - 1; i++) d[i] = s[i]; d[i] = 0; }
static void scat(char *d, const char *s, int max) { int n = slen(d); scpy(d + n, s, max - n); }
static int seq(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int ieq(const char *a, const char *b) { while (*a && lower(*a) == lower(*b)) a++, b++; return lower(*a) == lower(*b); }
static int icmp(const char *a, const char *b) { while (*a && lower(*a) == lower(*b)) a++, b++; return lower(*a) - lower(*b); }
static int starts(const char *s, const char *p) { while (*p) if (*s++ != *p++) return 0; return 1; }
static void mset(void *d, int c, u32 n) { u8 *p = d; while (n--) *p++ = (u8)c; }
static void mcpy(void *d, const void *s, u32 n) { u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; }
static void utoa_(u32 v, char *b) { char t[12]; int n = 0; do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v); int i = 0; while (n) b[i++] = t[--n]; b[i] = 0; }
static void fmt_size(u32 v, char *out)
{
    char t[12];
    if (v >= 1024u * 1024u * 1024u) { u32 w = v / (1024u * 1024u * 1024u), f = (v % (1024u * 1024u * 1024u)) / (1024u * 1024u * 103u); if (f > 9) f = 9; utoa_(w, out); scat(out, ".", 16); utoa_(f, t); scat(out, t, 16); scat(out, " GB", 16); }
    else if (v >= 1024u * 1024u) { u32 w = v / (1024u * 1024u), f = (v % (1024u * 1024u)) * 10u / (1024u * 1024u); utoa_(w, out); scat(out, ".", 16); utoa_(f, t); scat(out, t, 16); scat(out, " MB", 16); }
    else if (v >= 1024) { utoa_((v + 1023) / 1024, out); scat(out, " KB", 16); }
    else { utoa_(v, out); scat(out, " bytes", 16); }
}
static void fmt_kb(u32 kb, char *out)
{
    char t[12];
    if (kb >= 1024u * 1024u) { u32 w = kb / (1024u * 1024u), f = (kb % (1024u * 1024u)) * 10u / (1024u * 1024u); utoa_(w, out); scat(out, ".", 16); utoa_(f, t); scat(out, t, 16); scat(out, " GB", 16); }
    else if (kb >= 1024) { u32 w = kb / 1024u, f = (kb % 1024u) * 10u / 1024u; utoa_(w, out); scat(out, ".", 16); utoa_(f, t); scat(out, t, 16); scat(out, " MB", 16); }
    else { utoa_(kb, out); scat(out, " KB", 16); }
}
/* part * w / whole without 64-bit division */
static int scale(u32 part, u32 whole, int w)
{
    while (whole > 0xFFFFu) { whole >>= 1; part >>= 1; }
    if (!whole) return 0;
    if (part > whole) part = whole;
    return (int)(part * (u32)w / whole);
}
static const char *base_of(const char *p) { const char *b = p; for (; *p; p++) if (*p == '/') b = p + 1; return b; }
static const char *ext_of(const char *n)
{
    const char *b = base_of(n), *d = 0;
    for (const char *p = b; *p; p++) if (*p == '.') d = p;
    return d && d != b ? d + 1 : "";
}

/* ------------------------------------------------------------ drawing -- */
/* Colours: a window's pixels 0..15 are the 16 classic VGA colours, 32..41
 * the desktop's own light theme, 80..199 a colour cube, 176..199 greys. */
#define CUBE(r, g, b) (80 + ((r) * 6 + (g)) * 4 + (b))
enum {
    C_BLACK = 0, C_WHITE = 15, C_WIN = 15,
    C_ACC = CUBE(0, 3, 3), C_ACCD = CUBE(0, 2, 2), C_GREEN = CUBE(0, 4, 1), C_RED = CUBE(3, 1, 1),
    C_ORANGE = CUBE(3, 3, 0), C_PURPLE = CUBE(2, 2, 3), C_CYAN = CUBE(0, 4, 3), C_NAVY = CUBE(0, 1, 1),
    C_ALT = 32, C_BODY = 32, C_HOVER = 33, C_TITLE = 33, C_BORDER = 34, C_TEXT = 35, C_MUTED = 36,
    C_DIM = 37, C_SEL = 40, C_FOLDER = 41
};
#define GREY(n) (176 + (n))
static u8 *fb; static int FW, FH, fcap;
static void rect(int x, int y, int w, int h, int c)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > FW) w = FW - x;
    if (y + h > FH) h = FH - y;
    if (w <= 0 || h <= 0) return;
    for (int j = 0; j < h; j++) { u8 *p = fb + (y + j) * FW + x; for (int i = 0; i < w; i++) p[i] = (u8)c; }
}
static void frame(int x, int y, int w, int h, int c) { rect(x, y, w, 1, c); rect(x, y + h - 1, w, 1, c); rect(x, y, 1, h, c); rect(x + w - 1, y, 1, h, c); }
static void rframe(int x, int y, int w, int h, int c)       /* rounded corners */
{ rect(x + 2, y, w - 4, 1, c); rect(x + 2, y + h - 1, w - 4, 1, c); rect(x, y + 2, 1, h - 4, c); rect(x + w - 1, y + 2, 1, h - 4, c);
  rect(x + 1, y + 1, 1, 1, c); rect(x + w - 2, y + 1, 1, 1, c); rect(x + 1, y + h - 2, 1, 1, c); rect(x + w - 2, y + h - 2, 1, 1, c); }
static void rbox(int x, int y, int w, int h, int c)
{ rect(x + 2, y, w - 4, h, c); rect(x, y + 2, w, h - 4, c); rect(x + 1, y + 1, w - 2, h - 2, c); }
static int text(int x, int y, const char *s, int fg)
{
    int x0 = x;
    for (; s && *s; s++) {
        if (x + 8 > FW) break;
        if (x >= 0 && y >= 0 && y + 16 <= FH) {
            const u8 *g = api->glyph_rows((u8)*s);
            for (int r = 0; r < 16; r++) {
                u8 b = g[r], *d = fb + (y + r) * FW + x;
                for (int k = 0; k < 8; k++) if (b & (0x80 >> k)) d[k] = (u8)fg;
            }
        }
        x += 8;
    }
    return x - x0;
}
static void text_fit(int x, int y, const char *s, int fg, int maxw)
{
    int n = slen(s), fit = maxw / 8;
    if (fit <= 0) return;
    if (n <= fit) { text(x, y, s, fg); return; }
    char t[200]; if (fit > 190) fit = 190;
    if (fit < 4) { scpy(t, s, fit + 1); text(x, y, t, fg); return; }
    scpy(t, s, fit - 2); scat(t, "...", 200);
    text(x, y, t, fg);
}
static void tri_down(int cx, int y, int w, int c) { for (int i = 0; i < (w + 1) / 2; i++) rect(cx - (w / 2) + i, y + i, w - 2 * i, 1, c); }
static void tri_right(int x, int cy, int h, int c) { for (int i = 0; i < (h + 1) / 2; i++) rect(x + i, cy - (h / 2) + i, 1, h - 2 * i, c); }

/* ------------------------------------------------------------- icons -- */
enum { K_FOLDER, K_FILE, K_TEXT, K_IMAGE, K_MUSIC, K_VIDEO, K_ZIP, K_EXE, K_BAT, K_PKI, K_PICO, K_PDF, K_WEB,
       K_HOME, K_PC, K_DOWN, K_DOCS, K_PICS, K_MUS, K_VID, K_DRIVE };
static int has_ext(const char *n, const char *list)          /* "png jpg jpeg" */
{
    const char *e = ext_of(n);
    if (!*e) return 0;
    while (*list) {
        int k = 0;
        while (list[k] && list[k] != ' ') k++;
        int i = 0;
        while (i < k && e[i] && lower(e[i]) == list[i]) i++;
        if (i == k && !e[i]) return 1;
        list += k; while (*list == ' ') list++;
    }
    return 0;
}
static int kind_of(const char *n)
{
    if (has_ext(n, "txt md log ini cfg c h cpp py js css csv json xml nfo me")) return K_TEXT;
    if (has_ext(n, "png jpg jpeg bmp gif")) return K_IMAGE;
    if (has_ext(n, "wav mp3 ogg flac aac m4a mid")) return K_MUSIC;
    if (has_ext(n, "mp4 avi mkv webm mov")) return K_VIDEO;
    if (has_ext(n, "zip")) return K_ZIP;
    if (has_ext(n, "exe dll com msi scr")) return K_EXE;
    if (has_ext(n, "bat cmd")) return K_BAT;
    if (has_ext(n, "pki")) return K_PKI;
    if (has_ext(n, "pico")) return K_PICO;
    if (has_ext(n, "pdf")) return K_PDF;
    if (has_ext(n, "html htm")) return K_WEB;
    return K_FILE;
}
static const char *type_name(const char *n, int folder)
{
    if (folder) return "File folder";
    switch (kind_of(n)) {
    case K_TEXT: return has_ext(n, "txt") ? "Text Document" : "Text file";
    case K_IMAGE: return has_ext(n, "png") ? "PNG image" : has_ext(n, "jpg jpeg") ? "JPEG image" : "Image";
    case K_MUSIC: return "Audio file";
    case K_VIDEO: return "Video file";
    case K_ZIP: return "ZIP archive";
    case K_EXE: return has_ext(n, "dll") ? "Windows library" : "Windows program";
    case K_BAT: return "Windows batch file";
    case K_PKI: return "PicoOS package";
    case K_PICO: return "PicoOS program";
    case K_PDF: return "PDF document";
    case K_WEB: return "Web page";
    }
    return "File";
}
static void page(int x, int y, int s, int body)
{
    int w = s * 3 / 4, ox = x + (s - w) / 2, f = s / 4;
    rect(ox, y, w - f, s, C_WHITE); rect(ox, y + f, w, s - f, C_WHITE);
    rect(ox, y, 1, s, body); rect(ox, y + s - 1, w, 1, body); rect(ox + w - 1, y + f, 1, s - f, body);
    rect(ox, y, w - f, 1, body);
    for (int i = 0; i < f; i++) rect(ox + w - f + i, y + i, 1, 1, body);   /* folded corner */
    rect(ox + w - f, y + f - 1, f, 1, body); rect(ox + w - f, y, 1, f, body);
}
static void icon(int k, int x, int y, int s)
{
    int u = s / 16 > 0 ? s / 16 : 1;
    int w = s * 3 / 4, ox = x + (s - w) / 2;
    switch (k) {
    case K_FOLDER: case K_HOME:
        rect(x + u, y + 3 * u, s * 2 / 5, 2 * u, C_ORANGE);
        rbox(x, y + 4 * u, s, s - 6 * u, C_FOLDER);
        rect(x, y + 4 * u, s, u, C_ORANGE);
        if (k == K_HOME) {                                     /* a house on it */
            int cx = x + s / 2, hy = y + 7 * u;
            for (int i = 0; i < 3 * u; i++) rect(cx - i, hy + i, 2 * i + 1, 1, C_ACCD);
            rect(cx - 2 * u, hy + 3 * u, 4 * u + 1, 3 * u, C_ACCD);
        }
        return;
    case K_PC: case K_DRIVE:
        if (k == K_PC) {
            rbox(x, y + u, s, s * 2 / 3, C_NAVY); rect(x + u, y + 2 * u, s - 2 * u, s * 2 / 3 - 2 * u, C_ACC);
            rect(x + s / 2 - u, y + s * 2 / 3 + u, 2 * u, 2 * u, C_DIM); rect(x + s / 4, y + s * 2 / 3 + 3 * u, s / 2, u + 1, C_DIM);
        } else {
            rbox(x, y + s / 4, s, s / 2, GREY(9)); rect(x + u, y + s / 4 + u, s - 2 * u, s / 2 - 2 * u, GREY(14));
            rect(x + s - 5 * u, y + s / 2 - u, 3 * u, 2 * u, C_GREEN);
        }
        return;
    case K_DOWN:
        rect(x + s / 2 - u, y + u, 2 * u + 1, s / 2, C_ACC);
        tri_down(x + s / 2, y + s / 2, s / 2 + 2 * u + 1, C_ACC);
        rect(x + 2 * u, y + s - 3 * u, s - 4 * u, 2 * u, C_ACCD);
        return;
    case K_DOCS: page(x, y, s, C_ACCD); for (int i = 0; i < 4; i++) rect(ox + 3 * u, y + 6 * u + i * 2 * u, w - 6 * u, u, C_ACC); return;
    case K_PICS: case K_IMAGE:
        page(x, y, s, k == K_PICS ? C_CYAN : GREY(12));
        rect(ox + 2 * u, y + 5 * u, w - 4 * u, s - 8 * u, C_SEL);
        for (int i = 0; i < 4 * u; i++) rect(ox + 2 * u + i, y + s - 3 * u - i, w - 4 * u - 2 * i > 0 ? (w - 4 * u) / 2 : 1, 1, C_GREEN);
        rect(ox + w - 5 * u, y + 6 * u, 2 * u, 2 * u, C_ORANGE);
        return;
    case K_MUS: case K_MUSIC:
        if (k == K_MUSIC) page(x, y, s, GREY(12));
        rect(x + s / 2, y + 3 * u, u + 1, s - 7 * u, C_PURPLE);
        rect(x + s / 2, y + 3 * u, 4 * u, 2 * u, C_PURPLE);
        rbox(x + s / 2 - 3 * u, y + s - 6 * u, 4 * u, 3 * u, C_PURPLE);
        return;
    case K_VID: case K_VIDEO:
        if (k == K_VIDEO) page(x, y, s, GREY(12));
        rbox(x + 2 * u, y + 4 * u, s - 4 * u, s - 8 * u, k == K_VID ? C_RED : GREY(6));
        tri_right(x + s / 2 - 2 * u, y + s / 2, 6 * u + 1, C_WHITE);
        return;
    case K_ZIP:
        page(x, y, s, C_ORANGE);
        for (int i = 0; i < s - 4 * u; i += 2 * u) rect(ox + w / 2 - u + ((i / (2 * u)) & 1) * u, y + 2 * u + i, u + 1, u, C_BLACK);
        rect(ox + w / 2 - 2 * u, y + s / 2, 4 * u, 3 * u, C_ORANGE);
        return;
    case K_EXE: case K_BAT:
        rbox(x + u, y + 2 * u, s - 2 * u, s - 4 * u, k == K_EXE ? C_ACCD : GREY(5));
        rect(x + 2 * u, y + 5 * u, s - 4 * u, s - 8 * u, C_WHITE);
        if (k == K_BAT) { rect(x + 3 * u, y + 7 * u, 3 * u, u, GREY(5)); rect(x + 3 * u, y + 9 * u, 6 * u, u, GREY(5)); }
        else { rect(x + 3 * u, y + 7 * u, s / 3, s / 4, C_SEL); }
        return;
    case K_PKI:
        rbox(x + 2 * u, y + 4 * u, s - 4 * u, s - 6 * u, C_GREEN);
        rect(x + 2 * u, y + 4 * u, s - 4 * u, 3 * u, GREY(16));
        rect(x + s / 2 - u, y + 2 * u, 2 * u, 6 * u, C_ORANGE);
        return;
    case K_PICO:
        for (int r = 0; r < 2; r++) for (int c = 0; c < 2; c++)
            rbox(x + 2 * u + c * (s / 2 - u), y + 2 * u + r * (s / 2 - u), s / 2 - 3 * u, s / 2 - 3 * u, r == c ? C_ACC : C_GREEN);
        return;
    case K_PDF: page(x, y, s, C_RED); rect(ox + 2 * u, y + s / 2, w - 4 * u, 3 * u, C_RED); return;
    case K_WEB: page(x, y, s, C_ACC); rbox(ox + 3 * u, y + 6 * u, w - 6 * u, w - 6 * u, C_CYAN); return;
    case K_TEXT: page(x, y, s, GREY(12)); for (int i = 0; i < 4; i++) rect(ox + 3 * u, y + 6 * u + i * 2 * u, w - 6 * u - (i & 1) * 2 * u, u, GREY(10)); return;
    default: page(x, y, s, GREY(12)); return;
    }
}

/* -------------------------------------------------------------- model -- */
#define PATHMAX 128
#define MAXE 320
typedef struct { char name[PATHMAX]; char path[PATHMAX]; u32 size; int folder, kind, items; } ent_t;
static ent_t E[MAXE];
static int ne;
static char cwd[PATHMAX];            /* the real folder shown: "" = the top of the disk, else "Users/Ann/Documents/" */
enum { V_FILES, V_PC, V_C, V_SYS };  /* a folder, This PC, the C: disk, C:\System */
static int vmode;
#define view_pc  (vmode == V_PC)
#define view_c   (vmode == V_C)
#define view_sys (vmode == V_SYS)
static int sel = -1, top;
static char hist[16][PATHMAX]; static int hist_v[16], nhist, hpos;   /* back / forward */

static const char *const places[] = { "Home", "This PC", "Downloads", "Documents", "Pictures", "Music", "Videos", "Local Disk C:" };
static const int place_icon[] = { K_HOME, K_PC, K_DOWN, K_DOCS, K_PICS, K_MUS, K_VID, K_DRIVE };
#define NSTD    7                    /* Home .. Videos: the standard folders are 2 .. NSTD-1 */
#define NPLACES 8
#define PL_C    7

/* ---- who is signed in -------------------------------------------------
 * The desktop writes the signed-in account into "session.usr":
 *   G                      no accounts / guest: everything is allowed (as before)
 *   U <id> <admin> <name>  an account
 *   L                      nobody (locked): nothing of anybody's is reachable */
static int s_guest = 1, s_admin = 1;
static char s_name[24], home[PATHMAX];       /* home: "" for a guest, else "Users/<name>/" */
static int has_slash(const char *n) { for (; *n; n++) if (*n == '/') return 1; return 0; }
static void session_load(void)
{
    char b[48]; int n = api->fs_read("session.usr", b, 47);
    s_guest = 1; s_admin = 1; s_name[0] = 0; home[0] = 0;
    if (n <= 0) return;                      /* an older desktop: no accounts to protect */
    b[n] = 0;
    if (b[0] == 'U' && b[1] == ' ') {
        int i = 2; while (b[i] >= '0' && b[i] <= '9') i++;     /* the id */
        if (b[i] != ' ') return;
        int adm = b[i + 1] == '1';
        const char *nm = b + i + 3;
        if (b[i + 2] != ' ' || !*nm) return;
        s_guest = 0; s_admin = adm; scpy(s_name, nm, sizeof s_name);
    } else if (b[0] == 'L') {
        s_guest = 0; s_admin = 0; scpy(s_name, "?locked?", sizeof s_name);
    } else return;
    scpy(home, "Users/", PATHMAX); scat(home, s_name, PATHMAX); scat(home, "/", PATHMAX);
    if (!s_admin || b[0] == 'U') {
        char m[PATHMAX]; scpy(m, home, PATHMAX); scat(m, ".folder", PATHMAX);
        if (b[0] == 'U' && api->fs_size(m, 0) < 0) api->fs_write(m, "", 0);   /* every account has a home folder */
    }
}
static int own_path(const char *p) { return s_guest || s_admin || starts(p, home); }
static int is_std_folder(const char *path)       /* "Documents", "Users/Ann/Documents" */
{
    const char *r = path;
    if (starts(path, "Users/")) { r = path + 6; while (*r && *r != '/') r++; if (*r == '/') r++; else return 0; }
    for (int i = 2; i < NSTD; i++) if (seq(r, places[i])) return 1;
    return 0;
}
static int is_protected_folder(const char *p)    /* "Users", "Users/Ann" and the System page */
{
    if (seq(p, "::system") || seq(p, "Users")) return 1;
    if (starts(p, "Users/")) { const char *r = p + 6; while (*r && *r != '/') r++; if (!*r) return 1; }
    return 0;
}
/* a loose file in the top of the disk that PicoOS itself owns */
static int sys_name(const char *n)
{
    if (has_slash(n) || n[0] == '.') return 0;
    if (has_ext(n, "pico resize icon open cfg lst icn hi pki db usr")) return 1;
    static const char *const names[] = { "wallpaper.img", "DRAW.PIC", "cpuinfo.txt", "gpuinfo.txt", "motd.txt", "display.txt", "readme.txt", "CC.C", 0 };
    for (int i = 0; names[i]; i++) if (ieq(n, names[i])) return 1;
    return 0;
}
static int is_sysfile(const char *p) { return sys_name(p); }
static int can_change(const char *p)             /* may this session cut / rename / delete p? */
{
    if (is_sysfile(p)) return s_guest || s_admin;
    return own_path(p);
}
static int locked_ent(const void *ep);           /* defined after ent_t */
static int dest_ok(void)                         /* may the folder on screen get new files? */
{
    if (vmode != V_FILES) return 0;
    if (s_guest) return 1;
    if (!cwd[0] || seq(cwd, "Users/")) return 0;
    return own_path(cwd);
}
static int at_home(void) { return vmode == V_FILES && seq(cwd, home); }

static int hidden_name(const char *n)
{
    return base_of(n)[0] == '.';
}
static int file_at(int i, char *name, u32 *size)
{
    char sh[16];
    if (!api->files(i, sh, size)) return 0;
    if (!api->fs_name(i, name, PATHMAX)) scpy(name, sh, PATHMAX);
    return 1;
}
static int exists_file(const char *p) { return api->fs_size(p, 0) >= 0; }
static int exists_folder(const char *p)          /* p without the slash */
{
    char n[PATHMAX]; u32 sz; int l = slen(p);
    for (int i = 0; file_at(i, n, &sz); i++) if (starts(n, p) && n[l] == '/') return 1;
    return 0;
}
static int exists_any(const char *p) { return exists_file(p) || exists_folder(p) || (at_home() && is_std_folder(p)); }

static ent_t *add_ent(const char *name, const char *path, int folder, u32 size)
{
    if (ne >= MAXE) return 0;
    ent_t *e = &E[ne++];
    scpy(e->name, name, PATHMAX); scpy(e->path, path, PATHMAX);
    e->folder = folder; e->size = size; e->items = 0;
    e->kind = folder ? K_FOLDER : kind_of(name);
    return e;
}
static int locked_ent(const void *ep)          /* no cut / rename / delete at all for it */
{
    const ent_t *e = ep;
    if (!e) return 1;
    if (e->folder && (is_std_folder(e->path) || is_protected_folder(e->path))) return 1;
    return !can_change(e->path);
}
static const char *why_locked(const ent_t *e)
{
    if (e->folder && is_std_folder(e->path)) return "Standard folders cannot be changed";
    if (e->folder && is_protected_folder(e->path)) return "PicoOS manages this folder - it cannot be changed";
    if (is_sysfile(e->path) && !(s_guest || s_admin)) return "Only an administrator can change system files";
    return "You can only change your own files";
}
static void sort_ents(void)
{
    for (int i = 1; i < ne; i++) {                 /* folders first, then by name */
        ent_t t = E[i]; int j = i - 1;
        while (j >= 0 && ((t.folder && !E[j].folder) || (t.folder == E[j].folder && icmp(t.name, E[j].name) < 0))) { E[j + 1] = E[j]; j--; }
        E[j + 1] = t;
    }
}
static void load_dir(void)
{
    char keep[PATHMAX] = "";
    if (sel >= 0 && sel < ne) scpy(keep, E[sel].path, PATHMAX);
    ne = 0;
    session_load();
    if (view_pc) { sel = -1; return; }
    char n[PATHMAX]; u32 sz;
    if (view_sys) {                                 /* C:\System: the loose files PicoOS owns */
        for (int i = 0; file_at(i, n, &sz); i++) if (sys_name(n)) add_ent(n, n, 0, sz);
        sort_ents();
        sel = -1;
        if (keep[0]) for (int i = 0; i < ne; i++) if (seq(E[i].path, keep)) sel = i;
        if (top > ne) top = 0;
        return;
    }
    int cl = slen(cwd);
    if (view_c) {
        ent_t *sy = add_ent("System", "::system", 1, 0);
        if (sy) for (int i = 0; file_at(i, n, &sz); i++) if (sys_name(n)) { sy->items++; sy->size += sz; }
    } else if (at_home()) {
        for (int i = 2; i < NSTD; i++) { char p[PATHMAX]; scpy(p, home, PATHMAX); scat(p, places[i], PATHMAX); add_ent(places[i], p, 1, 0); }
    }
    for (int i = 0; file_at(i, n, &sz); i++) {
        if (!starts(n, cwd)) continue;
        if (!own_path(n)) continue;                 /* somebody else's files do not exist for you */
        if (sys_name(n)) continue;                  /* those are in C:\System */
        const char *rest = n + cl;
        if (!*rest) continue;
        int sl = 0; while (rest[sl] && rest[sl] != '/') sl++;
        if (rest[sl] == '/') {                       /* something in a subfolder */
            char seg[PATHMAX]; scpy(seg, rest, sl + 1 < PATHMAX ? sl + 1 : PATHMAX);
            char path[PATHMAX]; scpy(path, cwd, PATHMAX); scat(path, seg, PATHMAX);
            ent_t *f = 0;
            for (int k = 0; k < ne; k++) if (E[k].folder && seq(E[k].path, path)) { f = &E[k]; break; }
            if (!f) f = add_ent(seg, path, 1, 0);
            if (f && !seq(base_of(rest), ".folder")) { f->items++; f->size += sz; }
            continue;
        }
        if (hidden_name(rest)) continue;
        add_ent(rest, n, 0, sz);
    }
    sort_ents();
    sel = -1;
    if (keep[0]) for (int i = 0; i < ne; i++) if (seq(E[i].path, keep)) sel = i;
    if (top > ne) top = 0;
}

/* ----------------------------------------------------------- status -- */
static char note[160]; static u32 note_t;
static void set_note(const char *s) { scpy(note, s, sizeof note); note_t = api->ms(); }

/* ------------------------------------------------------- navigation -- */
static void go(const char *dir, int v, int remember)
{
    scpy(cwd, dir, PATHMAX); vmode = v; top = 0; sel = -1;
    if (remember) {
        if (hpos < nhist - 1) nhist = hpos + 1;
        if (nhist == 16) { for (int i = 1; i < 16; i++) { scpy(hist[i - 1], hist[i], PATHMAX); hist_v[i - 1] = hist_v[i]; } nhist--; }
        scpy(hist[nhist], dir, PATHMAX); hist_v[nhist] = v; hpos = nhist; nhist++;
    }
    load_dir();
}
static void go_home(void) { session_load(); go(home, V_FILES, 1); }
static void go_folder(const char *path)            /* "Documents/Work" */
{
    char d[PATHMAX]; scpy(d, path, PATHMAX - 1); scat(d, "/", PATHMAX);
    go(d, 0, 1);
}
static void go_up(void)
{
    if (view_sys) { go("", V_C, 1); return; }
    if (view_c) { go("", V_PC, 1); return; }
    if (view_pc) { go_home(); return; }
    int l = slen(cwd);
    if (!l) return;
    int i = l - 2; while (i >= 0 && cwd[i] != '/') i--;
    char d[PATHMAX]; scpy(d, cwd, i + 2 > 0 ? i + 2 : 1);
    if (i < 0) d[0] = 0;
    if (!d[0] && !s_guest) go("", V_C, 1);          /* the top of the disk */
    else go(d, V_FILES, 1);
}
static void go_back(void) { if (hpos > 0) { hpos--; scpy(cwd, hist[hpos], PATHMAX); vmode = hist_v[hpos]; top = 0; sel = -1; load_dir(); } }
static void go_fwd(void) { if (hpos < nhist - 1) { hpos++; scpy(cwd, hist[hpos], PATHMAX); vmode = hist_v[hpos]; top = 0; sel = -1; load_dir(); } }

/* -------------------------------------------------------- launching -- */
static int launch(const char *prog, const char *arg)
{
    char s[300]; scpy(s, prog, sizeof s);
    if (arg) { int n = slen(s); s[n] = 1; s[n + 1] = 0; scat(s, arg, sizeof s); }
    if (!api->win_launch || !api->win_launch(s)) { set_note("Could not start the program - try again in a moment."); return -1; }
    return 0;
}
/* an installed program registers a type with "<ext>.open" holding its name */
static int handler_for(const char *name, char *prog)
{
    const char *e = ext_of(name);
    if (!*e || slen(e) > 8) return 0;
    char h[24]; int k = 0;
    for (; e[k]; k++) h[k] = (char)lower(e[k]);
    h[k] = 0; scat(h, ".open", sizeof h);
    int got = api->fs_read(h, prog, 31);
    if (got <= 0) return 0;
    prog[got] = 0;
    for (int i = 0; i < got; i++) if (prog[i] == '\r' || prog[i] == '\n' || prog[i] == ' ') { prog[i] = 0; break; }
    return prog[0] != 0;
}
static void open_notepad(ent_t *e) { if (launch("note.pico", e->path) == 0) set_note("Opened in Notepad"); }
static void ask_extract(ent_t *e);
static void ask_system_warning(void);
static void show_info(const char *title, const char *l1, const char *l2, const char *l3);
static void open_ent(ent_t *e)
{
    if (!e) return;
    if (e->folder && seq(e->path, "::system")) { ask_system_warning(); return; }
    if (e->folder) { go_folder(e->path); return; }
    char prog[32];
    if (handler_for(e->name, prog)) { launch(prog, e->path); return; }
    switch (e->kind) {
    case K_TEXT: case K_BAT: open_notepad(e); return;
    case K_ZIP: ask_extract(e); return;
    case K_IMAGE: case K_WEB: {
        char a[PATHMAX + 8]; scpy(a, "file:", sizeof a); scat(a, e->path, sizeof a);
        launch("browser.pico", a); return; }
    case K_PKI: {
        pki_info_t info;
        if (api->pki_open(e->path, &info) < 0) { show_info("Cannot install", e->name, api->pki_error ? api->pki_error() : "Invalid package", ""); return; }
        if (launch("installer.pico", 0) < 0) api->pki_close();
        return; }
    case K_PICO: launch(e->path, 0); return;
    case K_EXE:
        show_info("Windows program", e->name, "Install WinLite from the Store to run Windows programs.", ""); return;
    }
    show_info("No app for this file", e->name, "No installed program opens this type.", "Right-click it and choose Open with Notepad to look inside.");
}

/* -------------------------------------------------------- dialogs -- */
enum { D_NONE, D_INPUT, D_CONFIRM, D_INFO, D_PROPS };
enum { A_NONE, A_NEWFOLDER, A_NEWTEXT, A_RENAME, A_DELETE, A_EXTRACT, A_OPENSYS, A_DELSYS };
static int dlg, dlg_act;
static int dlg_warn;                 /* a warning: red button, Enter does not confirm */
static const char *dlg_okl = "OK";
static char dlg_title[64], dlg_l[4][160];
static char inp[PATHMAX]; static int ilen, icur, isel;   /* isel: chars 0..isel selected */
static char dlg_target[PATHMAX]; static int dlg_target_folder;
static void show_info(const char *title, const char *l1, const char *l2, const char *l3)
{
    dlg = D_INFO; scpy(dlg_title, title, 64);
    scpy(dlg_l[0], l1, 160); scpy(dlg_l[1], l2, 160); scpy(dlg_l[2], l3, 160); dlg_l[3][0] = 0;
}
static void ask_input(int act, const char *title, const char *prompt, const char *initial)
{
    dlg = D_INPUT; dlg_act = act; scpy(dlg_title, title, 64); scpy(dlg_l[0], prompt, 160);
    scpy(inp, initial, PATHMAX); ilen = slen(inp); icur = ilen; isel = ilen;
    if (act == A_RENAME || act == A_NEWTEXT) {     /* select the name, not the extension */
        int d = -1; for (int i = ilen - 1; i > 0; i--) if (inp[i] == '.') { d = i; break; }
        if (d > 0 && !dlg_target_folder) { icur = d; isel = d; }
    }
}
static void ask_confirm(int act, const char *title, const char *l1, const char *l2)
{
    dlg = D_CONFIRM; dlg_act = act; scpy(dlg_title, title, 64);
    scpy(dlg_l[0], l1, 160); scpy(dlg_l[1], l2, 160); dlg_l[2][0] = dlg_l[3][0] = 0;
    dlg_warn = 0; dlg_okl = "Delete";
}
static void ask_warning(int act, const char *title, const char *l1, const char *l2, const char *l3)
{
    dlg = D_CONFIRM; dlg_act = act; scpy(dlg_title, title, 64);
    scpy(dlg_l[0], l1, 160); scpy(dlg_l[1], l2, 160); scpy(dlg_l[2], l3, 160); dlg_l[3][0] = 0;
    dlg_warn = 1; dlg_okl = "OK";
}
static void ask_system_warning(void)
{
    ask_warning(A_OPENSYS, "Warning - System folder", "These are the files PicoOS needs to run.",
                "Changing or deleting them can break PicoOS.", "Only continue if you know what you are doing.");
}

/* ----------------------------------------------- progress (blocking) -- */
static int prog_cancel;
static u32 prog_last;
static void draw(void);
static void progress(const char *what, const char *name, u32 done, u32 total)
{
    u32 now = api->ms();
    if (now - prog_last < 120 && done < total) return;
    prog_last = now;
    for (int k; (k = api->poll()) > 0; ) if (k == 27) prog_cancel = 1;
    draw();
    int w = 420 < FW - 20 ? 420 : FW - 20, h = 120, x = (FW - w) / 2, y = (FH - h) / 2;
    rect(x + 3, y + 3, w, h, GREY(12));
    rect(x, y, w, h, C_WIN); frame(x, y, w, h, C_BORDER);
    rect(x, y, w, 30, C_TITLE); text(x + 12, y + 7, what, C_TEXT);
    text_fit(x + 16, y + 42, name, C_TEXT, w - 32);
    rect(x + 16, y + 68, w - 32, 12, C_ALT); frame(x + 16, y + 68, w - 32, 12, C_BORDER);
    if (total) rect(x + 17, y + 69, scale(done, total, w - 34), 10, C_ACC);
    char a[16], b[16], t[64]; fmt_size(done, a); fmt_size(total, b);
    scpy(t, a, 64); scat(t, " of ", 64); scat(t, b, 64); scat(t, "   (Esc cancels)", 64);
    text(x + 16, y + 90, t, C_MUTED);
    api->blit(fb, FW, FH);
}

/* ------------------------------------------------------ file actions -- */
static void join(char *out, const char *dir, const char *name) { scpy(out, dir, PATHMAX); scat(out, name, PATHMAX); }
static int name_ok(const char *n)
{
    if (!n[0] || seq(n, ".") || seq(n, "..")) return 0;
    for (const char *p = n; *p; p++) if (*p < 32 || *p == '/' || *p == '\\' || *p == ':' || *p == '*' || *p == '?' || *p == '"' || *p == '<' || *p == '>' || *p == '|') return 0;
    return 1;
}
/* "name.txt" -> "name (2).txt" until it is free in dir */
static void free_name(const char *dir, const char *name, char *out, const char *tag)
{
    char base[PATHMAX], ext[24] = "";
    scpy(base, name, PATHMAX);
    int d = -1; for (int i = slen(base) - 1; i > 0; i--) if (base[i] == '.') { d = i; break; }
    if (d > 0 && slen(base + d) < 16) { scpy(ext, base + d, 24); base[d] = 0; }
    join(out, dir, name);
    if (!exists_any(out)) return;
    for (int k = 1; k < 500; k++) {
        char t[PATHMAX], num[8]; utoa_((u32)(tag ? k : k + 1), num);
        scpy(t, base, PATHMAX);
        if (tag && k == 1) scat(t, tag, PATHMAX);
        else { if (tag) scat(t, tag, PATHMAX); scat(t, " (", PATHMAX); scat(t, num, PATHMAX); scat(t, ")", PATHMAX); }
        scat(t, ext, PATHMAX);
        join(out, dir, t);
        if (slen(out) >= PATHMAX - 2) continue;
        if (!exists_any(out)) return;
    }
}

static void new_folder(const char *nm)
{
    char p[PATHMAX], m[PATHMAX];
    if (!dest_ok()) { show_info("New folder", "You can only create things in your own folders.", "", ""); return; }
    if (!name_ok(nm)) { show_info("New folder", "A name cannot contain \\ / : * ? \" < > |", "", ""); return; }
    join(p, cwd, nm);
    if (slen(p) > PATHMAX - 12) { show_info("New folder", "That name is too long here.", "", ""); return; }
    if (exists_any(p)) { show_info("New folder", "Something with that name is already here.", nm, ""); return; }
    scpy(m, p, PATHMAX); scat(m, "/.folder", PATHMAX);
    if (api->fs_write(m, "", 0) < 0) { show_info("New folder", "Could not create the folder.", "Is the USB storage full?", ""); return; }
    load_dir();
    for (int i = 0; i < ne; i++) if (seq(E[i].path, p)) sel = i;
    set_note("Folder created");
}
static void new_text(const char *nm)
{
    char n[PATHMAX], p[PATHMAX];
    if (!dest_ok()) { show_info("New text file", "You can only create things in your own folders.", "", ""); return; }
    if (!name_ok(nm)) { show_info("New text file", "A name cannot contain \\ / : * ? \" < > |", "", ""); return; }
    scpy(n, nm, PATHMAX);
    if (!*ext_of(n)) scat(n, ".txt", PATHMAX);
    join(p, cwd, n);
    if (slen(p) >= PATHMAX - 1) { show_info("New text file", "That name is too long here.", "", ""); return; }
    if (exists_any(p)) { show_info("New text file", "Something with that name is already here.", n, ""); return; }
    if (api->fs_write(p, "", 0) < 0) { show_info("New text file", "Could not create the file.", "Is the USB storage full?", ""); return; }
    load_dir();
    for (int i = 0; i < ne; i++) if (seq(E[i].path, p)) sel = i;
    set_note("Text file created - double-click it to write in it");
}
/* every file inside folder p ("Music/Old") */
static int collect(const char *p, char (*out)[PATHMAX], int max)
{
    char n[PATHMAX]; u32 sz; int c = 0, l = slen(p);
    for (int i = 0; file_at(i, n, &sz); i++) if (starts(n, p) && n[l] == '/' && c < max) scpy(out[c++], n, PATHMAX);
    return c;
}
static char (*list)[PATHMAX];          /* scratch for folder operations */
#define LISTMAX 256
static int ensure_list(void) { if (!list) list = api->malloc(LISTMAX * PATHMAX); return list != 0; }

static void do_rename(const char *nm)
{
    char np[PATHMAX], dir[PATHMAX];
    if (!can_change(dlg_target)) { show_info("Rename", "You are not allowed to change this.", "", ""); return; }
    if (!name_ok(nm)) { show_info("Rename", "A name cannot contain \\ / : * ? \" < > |", "", ""); return; }
    const char *b = base_of(dlg_target);
    scpy(dir, dlg_target, (int)(b - dlg_target) + 1);
    join(np, dir, nm);
    if (seq(np, dlg_target)) return;
    if (exists_any(np) && !ieq(np, dlg_target)) { show_info("Rename", "Something with that name is already here.", nm, ""); return; }
    if (!api->fs_rename) { show_info("Rename", "This PicoOS is too old to rename files.", "", ""); return; }
    if (!dlg_target_folder) {
        if (api->fs_rename(dlg_target, np) < 0) { show_info("Rename", "Could not rename the file.", "", ""); return; }
    } else {
        if (!ensure_list()) return;
        int c = collect(dlg_target, list, LISTMAX), l = slen(dlg_target), bad = 0;
        if (slen(np) + 2 > PATHMAX) { show_info("Rename", "That name is too long.", "", ""); return; }
        api->fs_batch(1);
        for (int i = 0; i < c; i++) {
            char t[PATHMAX]; scpy(t, np, PATHMAX); scat(t, list[i] + l, PATHMAX);
            if (slen(np) + slen(list[i] + l) >= PATHMAX || api->fs_rename(list[i], t) < 0) bad++;
        }
        api->fs_batch(0);
        if (bad) show_info("Rename", "Some files could not be moved", "(names would become too long).", "");
    }
    load_dir();
    for (int i = 0; i < ne; i++) if (seq(E[i].path, np)) sel = i;
    set_note("Renamed");
}
static void do_delete(void)
{
    if (!can_change(dlg_target) || (dlg_target_folder && is_protected_folder(dlg_target))) { show_info("Delete", "You are not allowed to delete this.", "", ""); return; }
    if (!dlg_target_folder) {
        if (api->fs_delete(dlg_target) < 0) { show_info("Delete", "Could not delete the file.", "", ""); return; }
    } else {
        if (!ensure_list()) return;
        api->fs_batch(1);
        for (int round = 0; round < 64; round++) {      /* > LISTMAX files: again */
            int c = collect(dlg_target, list, LISTMAX);
            if (!c) break;
            for (int i = 0; i < c; i++) api->fs_delete(list[i]);
        }
        api->fs_batch(0);
    }
    load_dir();
    set_note("Deleted");
}

/* copy one file of any size; 0 ok */
static int copy_file(const char *src, const char *dst, u32 *done, u32 total)
{
    u32 size = 0;
    if (api->fs_size(src, &size) < 0) return -1;
    if (size <= 4u * 1024u * 1024u) {
        char *b = api->malloc(size + 1);
        if (!b) return -2;
        int r = size ? api->fs_read_at(src, 0, b, size) : 0;
        if (r != (int)size) { api->free(b); return -3; }
        r = api->fs_write(dst, b, size);
        api->free(b);
        *done += size;
        return r == (int)size ? 0 : -4;
    }
    int h = api->file_create(dst, size);
    if (h < 0) return -5;
    char *b = api->malloc(256 * 1024);
    if (!b) { api->file_abort(h); return -2; }
    for (u32 off = 0; off < size; ) {
        u32 n = size - off > 256u * 1024u ? 256u * 1024u : size - off;
        if (api->fs_read_at(src, off, b, n) != (int)n || api->file_write(h, off, b, n) < 0) { api->free(b); api->file_abort(h); return -3; }
        off += n; *done += n;
        progress("Copying", base_of(dst), *done, total);
        if (prog_cancel) { api->free(b); api->file_abort(h); return -9; }
    }
    api->free(b);
    return api->file_finish(h, size) < 0 ? -4 : 0;
}

/* the clipboard: one file or folder */
static char clip[PATHMAX]; static int clip_folder, clip_cut;
static int has_kclip(void) { return api->version >= 33 && api->clip_set && api->clip_get; }
/* The machine-wide clipboard (api v33) is the real one: a file copied in
 * another File Explorer window, or text copied in the browser, replaces
 * what this window remembered. */
static void clip_pull(void)
{
    if (!has_kclip()) return;
    static char t[PATHMAX + 4];
    int type = 0, n = api->clip_get(&type, t, sizeof t);
    if (n < 3 || type != CLIP_FILE) { clip[0] = 0; return; }
    clip_cut = t[0] == 'x'; clip_folder = t[1] == 'd';
    scpy(clip, t + 2, PATHMAX);
}
static void clip_push(void)
{
    if (!has_kclip()) return;
    if (!clip[0]) { api->clip_set(0, 0, 0); return; }
    static char t[PATHMAX + 4];
    t[0] = clip_cut ? 'x' : 'c'; t[1] = clip_folder ? 'd' : 'f';
    scpy(t + 2, clip, PATHMAX);
    api->clip_set(CLIP_FILE, t, slen(t));
}
static void set_clip(ent_t *e, int cut)
{
    if (!e) return;
    scpy(clip, e->path, PATHMAX); clip_folder = e->folder; clip_cut = cut;
    clip_push();
    set_note(cut ? "Cut - now open a folder and choose Paste" : "Copied - now open a folder and choose Paste");
}
static void paste(void)
{
    clip_pull();
    if (!clip[0] && has_kclip()) {
        int type = 0; api->clip_get(&type, 0, 0);
        if (type == CLIP_TEXT) set_note("The clipboard holds text, not a file");
    }
    if (!clip[0]) return;
    if (!dest_ok()) { set_note("You cannot paste into this folder"); return; }
    if (!own_path(clip)) { clip[0] = 0; clip_push(); set_note("That file is not yours"); return; }
    if (clip_cut && !can_change(clip)) { set_note("You are not allowed to move that"); return; }
    if (clip_folder) {
        char me[PATHMAX]; scpy(me, clip, PATHMAX); scat(me, "/", PATHMAX);
        if (starts(cwd, me) || (clip_cut && seq(cwd, me))) { show_info("Paste", "A folder cannot be put inside itself.", "", ""); return; }
    }
    char dst[PATHMAX];
    const char *nm = base_of(clip);
    {   /* cutting into the same folder changes nothing */
        char here[PATHMAX]; join(here, cwd, nm);
        if (clip_cut && seq(here, clip)) { clip[0] = 0; clip_push(); return; }
    }
    free_name(cwd, nm, dst, clip_cut ? 0 : " - Copy");
    prog_cancel = 0;
    int bad = 0;
    if (!clip_folder) {
        if (clip_cut) { if (!api->fs_rename || api->fs_rename(clip, dst) < 0) bad = 1; }
        else { u32 sz = 0, done = 0; api->fs_size(clip, &sz); if (copy_file(clip, dst, &done, sz) < 0) bad = 1; }
    } else {
        if (!ensure_list()) return;
        int c = collect(clip, list, LISTMAX), l = slen(clip);
        u32 total = 0, done = 0;
        for (int i = 0; i < c; i++) { u32 s = 0; api->fs_size(list[i], &s); total += s; }
        api->fs_batch(1);
        for (int i = 0; i < c && !prog_cancel; i++) {
            char t[PATHMAX];
            if (slen(dst) + slen(list[i] + l) >= PATHMAX) { bad++; continue; }
            scpy(t, dst, PATHMAX); scat(t, list[i] + l, PATHMAX);
            progress(clip_cut ? "Moving" : "Copying", base_of(t), done, total);
            if (clip_cut) { if (api->fs_rename(list[i], t) < 0) bad++; }
            else if (copy_file(list[i], t, &done, total) < 0) bad++;
        }
        api->fs_batch(0);
    }
    if (clip_cut && !bad) { clip[0] = 0; clip_push(); }
    load_dir();
    for (int i = 0; i < ne; i++) if (seq(E[i].path, dst)) sel = i;
    if (prog_cancel) set_note("Cancelled");
    else if (bad) show_info("Paste", "Not everything could be copied.", "Is the USB storage full?", "");
    else set_note(clip_folder ? "Folder pasted" : "File pasted");
}

/* ---------------------------------------------------------- inflate -- */
/* A streaming inflate (RFC 1951) after the classic "puff" design: input is
 * pulled from the zip on the stick, output goes through a 64 KB window and
 * is flushed to the destination in pieces, so any size works. */
#define INBUF (64u * 1024u)
#define WIN   65536u
static struct {
    const char *path; u32 pos, end;
    u8 *buf; u32 blen, bpos;
    u32 bitbuf; int bitcnt; int err;
} in;
static struct {
    u8 *win; u32 op, flushed, total, crc;
    int h; char *mem; u32 memcap;     /* file handle, or a memory buffer */
    int err;
} out;
static u32 crc_tab[256];
static void crc_init(void)
{
    for (u32 i = 0; i < 256; i++) { u32 c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; crc_tab[i] = c; }
}
static u32 crc_upd(u32 c, const u8 *p, u32 n) { c = ~c; while (n--) c = crc_tab[(c ^ *p++) & 255] ^ (c >> 8); return ~c; }
static int in_byte(void)
{
    if (in.bpos >= in.blen) {
        u32 n = in.end - in.pos;
        if (!n || in.err) { in.err = 1; return 0; }
        if (n > INBUF) n = INBUF;
        if (api->fs_read_at(in.path, in.pos, (char *)in.buf, n) != (int)n) { in.err = 1; return 0; }
        in.pos += n; in.blen = n; in.bpos = 0;
    }
    return in.buf[in.bpos++];
}
static u32 in_bits(int n)
{
    while (in.bitcnt < n) { in.bitbuf |= (u32)in_byte() << in.bitcnt; in.bitcnt += 8; }
    u32 v = in.bitbuf & ((1u << n) - 1u);
    in.bitbuf >>= n; in.bitcnt -= n;
    return v;
}
static void out_flush(void)
{
    while (out.flushed < out.op && !out.err) {
        u32 s = out.flushed & (WIN - 1), n = out.op - out.flushed;
        if (n > WIN - s) n = WIN - s;
        const u8 *p = out.win + s;
        out.crc = crc_upd(out.crc, p, n);
        if (out.mem) {
            if (out.flushed + n > out.memcap) { out.err = 1; return; }
            mcpy(out.mem + out.flushed, p, n);
        } else if (api->file_write(out.h, out.flushed, p, n) < 0) { out.err = 1; return; }
        out.flushed += n;
    }
}
static void out_byte(u8 b)
{
    out.win[out.op & (WIN - 1)] = b; out.op++;
    if (out.op - out.flushed >= 32768u) out_flush();
}
typedef struct { short count[16]; short symbol[320]; } huff_t;
static u32 prog_mark, prog_base, prog_total; static const char *prog_name = "";
static int decode(const huff_t *h)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        code |= (int)in_bits(1);
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count; first += count; first <<= 1; code <<= 1;
        if (in.err) return -1;
    }
    return -10;
}
static int construct(huff_t *h, const short *length, int n)
{
    short offs[16];
    for (int len = 0; len < 16; len++) h->count[len] = 0;
    for (int s = 0; s < n; s++) h->count[length[s]]++;
    if (h->count[0] == n) return 0;
    int left = 1;
    for (int len = 1; len < 16; len++) { left <<= 1; left -= h->count[len]; if (left < 0) return left; }
    offs[1] = 0;
    for (int len = 1; len < 15; len++) offs[len + 1] = (short)(offs[len] + h->count[len]);
    for (int s = 0; s < n; s++) if (length[s]) h->symbol[offs[length[s]]++] = (short)s;
    return left;
}
static const short lbase[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
static const short lext[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
static const short dbase[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
static const short dext[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
static int codes(const huff_t *lc, const huff_t *dc)
{
    for (;;) {
        int sym = decode(lc);
        if (sym < 0 || in.err) return -1;
        if (sym < 256) out_byte((u8)sym);
        else if (sym == 256) return 0;
        else {
            sym -= 257;
            if (sym >= 29) return -2;
            u32 len = (u32)lbase[sym] + in_bits(lext[sym]);
            int ds = decode(dc);
            if (ds < 0 || ds >= 30) return -3;
            u32 dist = (u32)dbase[ds] + in_bits(dext[ds]);
            if (dist > out.op || dist > 32768u) return -4;
            while (len--) out_byte(out.win[(out.op - dist) & (WIN - 1)]);
        }
        if (out.err) return -5;
        if (out.op - prog_mark >= 1048576u) { prog_mark = out.op; progress("Extracting", prog_name, prog_base + out.op, prog_total); if (prog_cancel) return -9; }
    }
}
static huff_t *hl, *hd;
static int inflate_stream(void)
{
    int last;
    do {
        last = (int)in_bits(1);
        int type = (int)in_bits(2);
        if (type == 0) {                                   /* stored */
            in.bitbuf = 0; in.bitcnt = 0;
            u32 len = (u32)in_byte(); len |= (u32)in_byte() << 8;
            u32 nlen = (u32)in_byte(); nlen |= (u32)in_byte() << 8;
            if (len != (~nlen & 0xFFFF)) return -1;
            while (len-- && !in.err && !out.err) out_byte((u8)in_byte());
        } else if (type == 1) {                            /* fixed codes */
            static short ln[320];
            int s = 0;
            for (; s < 144; s++) ln[s] = 8;
            for (; s < 256; s++) ln[s] = 9;
            for (; s < 280; s++) ln[s] = 7;
            for (; s < 288; s++) ln[s] = 8;
            construct(hl, ln, 288);
            for (s = 0; s < 30; s++) ln[s] = 5;
            construct(hd, ln, 30);
            int r = codes(hl, hd); if (r) return r;
        } else if (type == 2) {                            /* dynamic codes */
            static const short order[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
            short lengths[320];
            int nlen = (int)in_bits(5) + 257, ndist = (int)in_bits(5) + 1, ncode = (int)in_bits(4) + 4;
            if (nlen > 286 || ndist > 30) return -1;
            int i = 0;
            for (; i < ncode; i++) lengths[order[i]] = (short)in_bits(3);
            for (; i < 19; i++) lengths[order[i]] = 0;
            if (construct(hl, lengths, 19) != 0) return -1;
            i = 0;
            while (i < nlen + ndist) {
                int sym = decode(hl), len = 0;
                if (sym < 0) return -1;
                if (sym < 16) lengths[i++] = (short)sym;
                else {
                    int rep;
                    if (sym == 16) { if (!i) return -1; len = lengths[i - 1]; rep = 3 + (int)in_bits(2); }
                    else if (sym == 17) rep = 3 + (int)in_bits(3);
                    else rep = 11 + (int)in_bits(7);
                    if (i + rep > nlen + ndist) return -1;
                    while (rep--) lengths[i++] = (short)len;
                }
            }
            if (lengths[256] == 0) return -1;
            int e = construct(hl, lengths, nlen);
            if (e < 0 || (e > 0 && nlen - hl->count[0] != 1)) return -1;
            e = construct(hd, lengths + nlen, ndist);
            if (e < 0 || (e > 0 && ndist - hd->count[0] != 1)) return -1;
            int r = codes(hl, hd); if (r) return r;
        } else return -1;
        if (in.err) return -1;
    } while (!last);
    return 0;
}

/* -------------------------------------------------------------- zip -- */
static u32 rd16(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8); }
static u32 rd32(const u8 *p) { return rd16(p) | (rd16(p + 2) << 16); }
static char zip_path[PATHMAX];
/* make a zip entry name safe: "a\\b/../c" -> "a/b/c", no leading "/" */
static int safe_entry(const char *in_, int n, char *o, int max)
{
    int k = 0, segstart = 0;
    for (int i = 0; i < n; i++) {
        char c = in_[i];
        if (c == '\\') c = '/';
        if (c == '/') {
            int sl = k - segstart;
            if (sl == 0) continue;                                         /* "//" or leading */
            if ((sl == 1 && o[segstart] == '.') || (sl == 2 && o[segstart] == '.' && o[segstart + 1] == '.')) { k = segstart; continue; }
            if (k >= max - 1) return 0;
            o[k++] = '/'; segstart = k; continue;
        }
        if ((u8)c < 32 || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
        if (k >= max - 1) return 0;
        o[k++] = c;
    }
    int sl = k - segstart;
    if ((sl == 1 && o[segstart] == '.') || (sl == 2 && o[segstart] == '.' && o[segstart + 1] == '.')) k = segstart;
    o[k] = 0;
    return 1;
}
static void extract_zip(const char *zp, const char *destdir)    /* destdir with "/" */
{
    u32 zsize = 0;
    if (api->fs_size(zp, &zsize) < 0 || zsize < 22) { show_info("Extract", "This is not a ZIP file.", "", ""); return; }
    u32 tail = zsize < 65558u ? zsize : 65558u;
    u8 *t = api->malloc(tail);
    if (!t) { show_info("Extract", "Not enough memory.", "", ""); return; }
    if (api->fs_read_at(zp, zsize - tail, (char *)t, tail) != (int)tail) { api->free(t); show_info("Extract", "Could not read the ZIP file.", "", ""); return; }
    int eo = -1;
    for (int i = (int)tail - 22; i >= 0; i--) if (t[i] == 'P' && t[i + 1] == 'K' && t[i + 2] == 5 && t[i + 3] == 6) { eo = i; break; }
    if (eo < 0) { api->free(t); show_info("Extract", "This is not a ZIP file (or it is damaged).", "", ""); return; }
    u32 count = rd16(t + eo + 10), cdsize = rd32(t + eo + 12), cdoff = rd32(t + eo + 16);
    api->free(t);
    if (cdoff == 0xFFFFFFFFu || count == 0xFFFF) { show_info("Extract", "ZIP64 archives are not supported.", "", ""); return; }
    if (cdoff > zsize || cdsize > zsize - cdoff || cdsize > 16u * 1024u * 1024u) { show_info("Extract", "The ZIP directory is damaged.", "", ""); return; }
    u8 *cd = api->malloc(cdsize + 1);
    if (!cd) { show_info("Extract", "Not enough memory for the ZIP directory.", "", ""); return; }
    if (api->fs_read_at(zp, cdoff, (char *)cd, cdsize) != (int)cdsize) { api->free(cd); show_info("Extract", "Could not read the ZIP file.", "", ""); return; }
    if (!in.buf) in.buf = api->malloc(INBUF);
    if (!out.win) out.win = api->malloc(WIN);
    if (!hl) hl = api->malloc(sizeof(huff_t));
    if (!hd) hd = api->malloc(sizeof(huff_t));
    if (!in.buf || !out.win || !hl || !hd) { api->free(cd); show_info("Extract", "Not enough memory.", "", ""); return; }
    crc_init();
    /* the folder itself, so it shows even for an empty archive */
    { char m[PATHMAX]; scpy(m, destdir, PATHMAX); scat(m, ".folder", PATHMAX); if (!exists_file(m)) api->fs_write(m, "", 0); }
    u32 total = 0;
    { u32 p = 0; for (u32 i = 0; i < count && p + 46 <= cdsize; i++) { total += rd32(cd + p + 24); p += 46 + rd16(cd + p + 28) + rd16(cd + p + 30) + rd16(cd + p + 32); } }
    int ok = 0, bad = 0, skipped = 0;
    u32 done = 0;
    prog_cancel = 0;
    api->fs_batch(1);
    u32 p = 0;
    for (u32 i = 0; i < count && !prog_cancel; i++) {
        if (p + 46 > cdsize || rd32(cd + p) != 0x02014b50u) { bad++; break; }
        u32 flags = rd16(cd + p + 8), method = rd16(cd + p + 10), crc = rd32(cd + p + 16);
        u32 csize = rd32(cd + p + 20), usize = rd32(cd + p + 24);
        u32 nlen = rd16(cd + p + 28), xlen = rd16(cd + p + 30), clen = rd16(cd + p + 32), lho = rd32(cd + p + 42);
        if (p + 46 + nlen > cdsize) { bad++; break; }
        const char *nm = (const char *)cd + p + 46;
        p += 46 + nlen + xlen + clen;
        char rel[PATHMAX], dst[PATHMAX];
        int isdir = nlen && (nm[nlen - 1] == '/' || nm[nlen - 1] == '\\');
        if (!safe_entry(nm, (int)nlen, rel, PATHMAX) || !rel[0]) { if (!isdir) skipped++; continue; }
        if (slen(destdir) + slen(rel) + (isdir ? 9 : 0) >= PATHMAX) { skipped++; continue; }
        join(dst, destdir, rel);
        if (isdir) { scat(dst, "/.folder", PATHMAX); if (!exists_file(dst)) api->fs_write(dst, "", 0); continue; }
        if ((flags & 1) || (method != 0 && method != 8)) { skipped++; continue; }   /* encrypted / unknown */
        u8 lh[30];
        if (api->fs_read_at(zp, lho, (char *)lh, 30) != 30 || rd32(lh) != 0x04034b50u) { bad++; continue; }
        u32 dataoff = lho + 30 + rd16(lh + 26) + rd16(lh + 28);
        if (dataoff > zsize || csize > zsize - dataoff) { bad++; continue; }
        if (exists_file(dst)) api->fs_delete(dst);
        progress("Extracting", rel, done, total);
        /* output: memory for small files, a stick file handle for big ones */
        { u8 *w = out.win; mset(&out, 0, sizeof out); out.win = w; }
        out.total = usize;
        int h = 0;
        if (usize <= 4u * 1024u * 1024u) { out.mem = api->malloc(usize + 1); out.memcap = usize; if (!out.mem) { bad++; continue; } }
        else { h = api->file_create(dst, usize); if (h < 0) { bad++; continue; } out.h = h; }
        { u8 *b = in.buf; mset(&in, 0, sizeof in); in.buf = b; }
        in.path = zp; in.pos = dataoff; in.end = dataoff + csize;
        prog_mark = 0; prog_base = done; prog_total = total; prog_name = rel;
        int r = 0;
        if (method == 0) {
            for (u32 k = 0; k < csize && !in.err && !out.err; k++) {
                out_byte((u8)in_byte());
                if ((k & 0xFFFFF) == 0 && k) { progress("Extracting", rel, done + k, total); if (prog_cancel) { r = -9; break; } }
            }
        } else r = inflate_stream();
        out_flush();
        int good = r == 0 && !in.err && !out.err && out.op == usize && out.crc == crc;
        if (out.mem) {
            if (good && api->fs_write(dst, out.mem, usize) != (int)usize) good = 0;
            api->free(out.mem); out.mem = 0;
        } else {
            if (good) { if (api->file_finish(h, usize) < 0) good = 0; }
            else api->file_abort(h);
        }
        if (good) ok++; else { bad++; if (exists_file(dst)) api->fs_delete(dst); }
        done += usize;
    }
    api->fs_batch(0);
    api->free(cd);
    load_dir();
    char a[16], l1[160], l2[160];
    utoa_((u32)ok, a); scpy(l1, a, 160); scat(l1, ok == 1 ? " file extracted to " : " files extracted to ", 160);
    { char d[PATHMAX]; scpy(d, destdir, PATHMAX); d[slen(d) - 1] = 0; scat(l1, base_of(d), 160); }
    l2[0] = 0;
    if (bad || skipped) {
        utoa_((u32)(bad + skipped), a); scpy(l2, a, 160);
        scat(l2, prog_cancel ? " not done (cancelled)" : " could not be extracted (damaged, encrypted or too long a name)", 160);
    }
    if (bad || skipped || prog_cancel) show_info("Extract", l1, l2, "");
    else set_note(l1);
}
static void ask_extract(ent_t *e)
{
    if (!dest_ok()) { set_note("Open one of your own folders to extract here"); return; }
    scpy(zip_path, e->path, PATHMAX);
    char nm[PATHMAX]; scpy(nm, e->name, PATHMAX);
    int l = slen(nm); if (l > 4 && ieq(nm + l - 4, ".zip")) nm[l - 4] = 0;
    char dst[PATHMAX]; free_name(cwd, nm, dst, 0);
    dlg_target_folder = 1;
    ask_input(A_EXTRACT, "Extract ZIP", "Extract all files to the folder:", base_of(dst));
}

/* ------------------------------------------------------ properties -- */
static void props(ent_t *e)
{
    if (!e) {
        dlg = D_PROPS; scpy(dlg_title, "Properties", 64);
        scpy(dlg_l[0], view_pc ? "This PC" : view_c ? "Local Disk (C:)" : view_sys ? "C:\\System" : at_home() ? "Home" : cwd, 160);
        char a[16]; utoa_((u32)ne, a); scpy(dlg_l[1], a, 160); scat(dlg_l[1], " items", 160);
        dlg_l[2][0] = dlg_l[3][0] = 0; return;
    }
    dlg = D_PROPS; scpy(dlg_title, "Properties", 64);
    scpy(dlg_l[0], e->name, 160);
    scpy(dlg_l[1], "Type:      ", 160); scat(dlg_l[1], type_name(e->name, e->folder), 160);
    char a[16], b[16];
    fmt_size(e->size, a);
    scpy(dlg_l[2], "Size:      ", 160); scat(dlg_l[2], a, 160);
    if (e->folder) { utoa_((u32)e->items, b); scat(dlg_l[2], "  (", 160); scat(dlg_l[2], b, 160); scat(dlg_l[2], " files)", 160); }
    scpy(dlg_l[3], "Location:  ", 160);
    if (seq(e->path, "::system") || is_sysfile(e->path)) scat(dlg_l[3], "C:\\System", 160);
    else {
        scat(dlg_l[3], "C:\\", 160);
        char t[PATHMAX]; scpy(t, e->path, PATHMAX);
        int k = slen(t); while (k > 0 && t[k - 1] != '/') k--;       /* the folder it is in */
        if (k > 0) { t[k - 1] = 0; for (int i = 0; t[i]; i++) if (t[i] == '/') t[i] = '\\'; scat(dlg_l[3], t, 160); }
    }
    if (!e->folder && api->fs_size(e->path, 0) == 1) scat(dlg_l[3], "   (big storage on the USB stick)", 160);
}

/* ---------------------------------------------------- context menu -- */
enum { M_OPEN = 1, M_NOTEPAD, M_EXTRACT, M_CUT, M_COPY, M_PASTE, M_RENAME, M_DELETE, M_PROPS,
       M_NEWFOLDER, M_NEWTEXT, M_REFRESH, M_INSTALL, M_RUN };
static int menu_on, menu_x, menu_y, menu_n, menu_hot = -1;
static int menu_id[16]; static const char *menu_lbl[16];
static void menu_add(int id, const char *l) { if (menu_n < 16) { menu_id[menu_n] = id; menu_lbl[menu_n] = l; menu_n++; } }
#define MENU_W 210
#define MENU_ROW 26
static void menu_open(int x, int y)
{
    menu_n = 0; menu_hot = -1;
    ent_t *e = sel >= 0 && sel < ne ? &E[sel] : 0;
    if (view_pc || (!e && (view_c || view_sys))) { menu_add(M_REFRESH, "Refresh"); }
    else if (e) {
        if (e->folder) menu_add(M_OPEN, "Open");
        else if (e->kind == K_PKI) menu_add(M_INSTALL, "Install");
        else if (e->kind == K_EXE || e->kind == K_PICO) menu_add(M_RUN, "Run");
        else menu_add(M_OPEN, "Open");
        if (!e->folder) menu_add(M_NOTEPAD, "Open with Notepad");
        if (e->kind == K_ZIP) menu_add(M_EXTRACT, "Extract all...");
        menu_add(0, 0);
        int lk = locked_ent(e);
        if (!lk && !view_sys) menu_add(M_CUT, "Cut");
        if (!e->folder || !seq(e->path, "::system")) menu_add(M_COPY, "Copy");
        if (!lk && !view_sys) menu_add(M_RENAME, "Rename");
        if (!lk) menu_add(M_DELETE, "Delete");
        menu_add(0, 0);
        menu_add(M_PROPS, "Properties");
    } else {
        if (dest_ok()) {
            menu_add(M_NEWFOLDER, "New folder");
            menu_add(M_NEWTEXT, "New text file");
            menu_add(0, 0);
            if (clip[0]) menu_add(M_PASTE, "Paste");
        }
        menu_add(M_REFRESH, "Refresh");
        menu_add(M_PROPS, "Properties");
    }
    int h = 0; for (int i = 0; i < menu_n; i++) h += menu_id[i] ? MENU_ROW : 9;
    h += 8;
    if (x + MENU_W > FW) x = FW - MENU_W - 2;
    if (y + h > FH) y = FH - h - 2;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    menu_x = x; menu_y = y; menu_on = 1;
}
static int menu_hit(int mx, int my)
{
    int y = menu_y + 4;
    for (int i = 0; i < menu_n; i++) {
        int rh = menu_id[i] ? MENU_ROW : 9;
        if (menu_id[i] && mx >= menu_x && mx < menu_x + MENU_W && my >= y && my < y + rh) return i;
        y += rh;
    }
    return -1;
}
static void action(int id)
{
    ent_t *e = sel >= 0 && sel < ne ? &E[sel] : 0;
    switch (id) {
    case M_OPEN: case M_INSTALL: case M_RUN: open_ent(e); break;
    case M_NOTEPAD: if (e && !e->folder) open_notepad(e); break;
    case M_EXTRACT: if (e) ask_extract(e); break;
    case M_CUT:
        if (!e) break;
        if (view_sys) { set_note("System files cannot be moved"); break; }
        if (locked_ent(e)) { set_note(why_locked(e)); break; }
        set_clip(e, 1); break;
    case M_COPY: if (e && !(e->folder && seq(e->path, "::system"))) set_clip(e, 0); break;
    case M_PASTE: paste(); break;
    case M_RENAME:
        if (!e) break;
        if (view_sys) { set_note("System files cannot be renamed"); break; }
        if (locked_ent(e)) { set_note(why_locked(e)); break; }
        scpy(dlg_target, e->path, PATHMAX); dlg_target_folder = e->folder;
        ask_input(A_RENAME, "Rename", "New name:", e->name); break;
    case M_DELETE: {
        if (!e) break;
        if (locked_ent(e)) { set_note(why_locked(e)); break; }
        scpy(dlg_target, e->path, PATHMAX); dlg_target_folder = e->folder;
        char l[160]; scpy(l, e->folder ? "Delete the folder \"" : "Delete \"", 160); scat(l, e->name, 160); scat(l, "\"?", 160);
        ask_confirm(A_DELETE, is_sysfile(e->path) ? "Delete system file" : "Delete", l,
                    is_sysfile(e->path) ? "This is a PicoOS system file. This cannot be undone." :
                    e->folder ? "Everything inside it is deleted too. This cannot be undone." : "This cannot be undone.");
        break; }
    case M_PROPS: props(e); break;
    case M_NEWFOLDER: { if (!dest_ok()) { set_note("Open one of your own folders first"); break; } char d[PATHMAX]; free_name(cwd, "New folder", d, 0); ask_input(A_NEWFOLDER, "New folder", "Name of the new folder:", base_of(d)); break; }
    case M_NEWTEXT: { if (!dest_ok()) { set_note("Open one of your own folders first"); break; } char d[PATHMAX]; free_name(cwd, "New Text Document.txt", d, 0); dlg_target_folder = 0; ask_input(A_NEWTEXT, "New text file", "Name of the new text file:", base_of(d)); break; }
    case M_REFRESH: load_dir(); set_note("Refreshed"); break;
    }
}
static void dlg_ok(void)
{
    int act = dlg_act, d = dlg;
    dlg = D_NONE;
    if (d == D_INPUT) {
        char v[PATHMAX]; scpy(v, inp, PATHMAX);
        int l = slen(v); while (l && v[l - 1] == ' ') v[--l] = 0;
        char *s = v; while (*s == ' ') s++;
        if (!*s) return;
        if (act == A_NEWFOLDER) new_folder(s);
        else if (act == A_NEWTEXT) new_text(s);
        else if (act == A_RENAME) do_rename(s);
        else if (act == A_EXTRACT) {
            if (!name_ok(s)) { show_info("Extract", "A name cannot contain \\ / : * ? \" < > |", "", ""); return; }
            char dst[PATHMAX]; join(dst, cwd, s); scat(dst, "/", PATHMAX);
            extract_zip(zip_path, dst);
            char f[PATHMAX]; join(f, cwd, s);
            for (int i = 0; i < ne; i++) if (seq(E[i].path, f)) sel = i;
        }
    } else if (d == D_CONFIRM) {
        if (act == A_DELETE) {
            if (is_sysfile(dlg_target)) {               /* one more warning for a system file */
                char l[160]; scpy(l, "Deleting \"", 160); scat(l, base_of(dlg_target), 160); scat(l, "\" can break PicoOS.", 160);
                const char *w = has_ext(dlg_target, "db") ? "It removes every user account." :
                                has_ext(dlg_target, "pico") ? "It removes a program PicoOS needs." : "PicoOS may stop working or start wrongly.";
                ask_warning(A_DELSYS, "Warning - System file", l, w, "Are you really sure?");
            } else do_delete();
        }
        else if (act == A_DELSYS) do_delete();
        else if (act == A_OPENSYS) go("", V_SYS, 1);
    }
}

/* ---------------------------------------------------------- layout -- */
#define TOOL_H 40
#define CMD_H 36
#define SIDE_W 168
#define HEAD_H 26
#define ROW_H 26
#define STATUS_H 24
static int mx = -1, my = -1, mb;
typedef struct { int x, y, w, h; } box_t;
static int in_box(box_t b, int x, int y) { return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h; }
static box_t b_back, b_fwd, b_up, b_addr, b_new_f, b_new_t, b_cut, b_copy, b_paste, b_ren, b_del, b_ext, b_props;
static box_t list_box;
static int list_rows(void) { return (list_box.h - HEAD_H) / ROW_H; }
static int place_hit(int x, int y)
{
    if (x >= SIDE_W) return -1;
    int y0 = TOOL_H + CMD_H + 10;
    for (int i = 0; i < NPLACES; i++) {
        int yy = y0 + i * 34 + (i >= 2 ? 10 : 0) + (i >= 1 ? 4 : 0);
        if (y >= yy && y < yy + 30 && x >= 6 && x < SIDE_W - 6) return i;
    }
    return -1;
}
static int place_now(void)
{
    if (view_pc) return 1;
    if (view_c || view_sys) return PL_C;
    if (!starts(cwd, home)) return PL_C;            /* somewhere on the disk outside your Home */
    if (seq(cwd, home)) return 0;
    int hl = slen(home);
    for (int i = 2; i < NSTD; i++) { int l = slen(places[i]); if (starts(cwd + hl, places[i]) && cwd[hl + l] == '/' && !cwd[hl + l + 1]) return i; }
    return -1;
}
static void tool_btn(box_t b, int enabled, int kind)
{
    int hot = enabled && in_box(b, mx, my);
    if (hot) rbox(b.x, b.y, b.w, b.h, C_HOVER);
    int c = enabled ? C_TEXT : C_DIM, cx = b.x + b.w / 2, cy = b.y + b.h / 2;
    if (kind == 0) { rect(cx - 6, cy - 1, 13, 2, c); for (int i = 0; i < 6; i++) rect(cx - 6 + i, cy - i - 1, 1, 2 * i + 2, c); }
    if (kind == 1) { rect(cx - 6, cy - 1, 13, 2, c); for (int i = 0; i < 6; i++) rect(cx + 6 - i, cy - i - 1, 1, 2 * i + 2, c); }
    if (kind == 2) { rect(cx - 1, cy - 6, 2, 13, c); for (int i = 0; i < 6; i++) rect(cx - i - 1, cy - 6 + i, 2 * i + 2, 1, c); }
}
static void cmd_btn(box_t *b, int x, int y, const char *label, int enabled, int ic)
{
    int w = slen(label) * 8 + (ic >= 0 ? 32 : 16);
    b->x = x; b->y = y; b->w = w; b->h = CMD_H - 8;
    int hot = enabled && in_box(*b, mx, my);
    if (hot) rbox(b->x, b->y, b->w, b->h, C_HOVER);
    int tx = x + 8;
    if (ic >= 0) { icon(ic, x + 6, y + 6, 16); tx = x + 26; }
    text(tx, y + 6, label, enabled ? C_TEXT : C_DIM);
}
static void draw_pc(int x0, int y0, int w, int h)
{
    (void)h;
    int y = y0 + 14;
    text(x0 + 18, y, "Devices and drives", C_MUTED); y += 26;
    u32 fr = 0, lg = 0, tot = 0;
    int k = api->storage ? api->storage(&fr, &lg, &tot) : 0;
    int cw = w - 36 < 420 ? w - 36 : 420;
    rbox(x0 + 18, y, cw, 72, C_WIN); rframe(x0 + 18, y, cw, 72, C_BORDER);
    icon(K_DRIVE, x0 + 30, y + 14, 44);
    if (in_box((box_t){ x0 + 18, y, cw, 72 }, mx, my)) rframe(x0 + 18, y, cw, 72, C_ACC);
    text(x0 + 88, y + 10, k ? "Local Disk (C:)" : "Local Disk (C:) - memory only", C_TEXT);
    if (k && tot) {
        int bw = cw - 88 - 16;
        u32 used = tot > fr ? tot - fr : 0;
        rect(x0 + 88, y + 32, bw, 12, C_ALT); frame(x0 + 88, y + 32, bw, 12, C_BORDER);
        int fillw = scale(used, tot, bw - 2);
        rect(x0 + 89, y + 33, fillw, 10, used * 10 > tot * 9 ? C_RED : C_ACC);
        char a[16], b[16], t[64]; fmt_kb(fr, a); fmt_kb(tot, b);
        scpy(t, a, 64); scat(t, " free of ", 64); scat(t, b, 64);
        text(x0 + 88, y + 50, t, C_MUTED);
    } else if (k) text(x0 + 88, y + 34, "Only the 64 MB file list (no free space on the stick)", C_MUTED);
    else text(x0 + 88, y + 34, "Files are kept in memory until restart", C_MUTED);
    y += 96;
    text(x0 + 18, y, "Folders", C_MUTED); y += 26;
    int tx = x0 + 18, tw = 150;
    for (int i = 2; i < NSTD; i++) {
        box_t b = { tx, y, tw, 64 };
        if (in_box(b, mx, my)) rbox(b.x, b.y, b.w, b.h, C_HOVER);
        icon(place_icon[i], tx + 10, y + 14, 36);
        text(tx + 56, y + 24, places[i], C_TEXT);
        tx += tw + 10;
        if (tx + tw > x0 + w) { tx = x0 + 18; y += 72; }
    }
}
static int pc_folder_hit(int x, int y)
{
    int x0 = list_box.x, y0 = list_box.y, w = list_box.w;
    int yy = y0 + 14 + 26 + 96 + 26, tx = x0 + 18, tw = 150;
    { int cw = w - 36 < 420 ? w - 36 : 420; box_t c = { x0 + 18, y0 + 14 + 26, cw, 72 }; if (in_box(c, x, y)) return 100; }
    for (int i = 2; i < NSTD; i++) {
        box_t b = { tx, yy, tw, 64 };
        if (in_box(b, x, y)) return i;
        tx += tw + 10;
        if (tx + tw > x0 + w) { tx = x0 + 18; yy += 72; }
    }
    return -1;
}
static int dlg_h(void) { return dlg == D_PROPS || (dlg == D_CONFIRM && dlg_l[2][0]) ? 170 : 150; }
static void draw_dialog(void)
{
    int w = 460 < FW - 20 ? 460 : FW - 20, h = dlg_h();
    int x = (FW - w) / 2, y = (FH - h) / 2;
    rect(x + 4, y + 4, w, h, GREY(10));
    rect(x, y, w, h, C_WIN); frame(x, y, w, h, C_BORDER);
    rect(x + 1, y + 1, w - 2, 30, C_TITLE); text(x + 12, y + 8, dlg_title, C_TEXT);
    int ty = y + 42;
    if (dlg == D_INPUT) {
        text_fit(x + 16, ty, dlg_l[0], C_TEXT, w - 32);
        rect(x + 16, ty + 22, w - 32, 26, C_WHITE); frame(x + 16, ty + 22, w - 32, 26, C_ACC);
        int fit = (w - 44) / 8, st = icur > fit ? icur - fit : 0;
        char t[PATHMAX]; scpy(t, inp + st, fit + 1);
        if (isel > st) { int a = 0, b = isel - st; if (b > fit) b = fit; rect(x + 22 + a * 8, ty + 26, (b - a) * 8, 18, C_SEL); }
        text(x + 22, ty + 27, t, C_TEXT);
        rect(x + 22 + (icur - st) * 8, ty + 26, 2, 18, C_ACCD);
    } else {
        for (int i = 0; i < 4; i++) if (dlg_l[i][0]) text_fit(x + 16, ty + i * 22, dlg_l[i], i == 0 ? C_TEXT : C_MUTED, w - 32);
    }
    box_t ok = { x + w - 196, y + h - 40, 84, 28 }, cancel = { x + w - 100, y + h - 40, 84, 28 };
    if (dlg == D_INFO || dlg == D_PROPS) ok.x = x + w - 100;
    rbox(ok.x, ok.y, ok.w, ok.h, dlg == D_CONFIRM && dlg_warn ? (in_box(ok, mx, my) ? C_RED : C_ORANGE) : in_box(ok, mx, my) ? C_ACCD : C_ACC);
    const char *ol = dlg == D_CONFIRM ? dlg_okl : dlg == D_INPUT ? "OK" : "Close";
    text(ok.x + (ok.w - slen(ol) * 8) / 2, ok.y + 6, ol, C_WHITE);
    if (dlg == D_INPUT || dlg == D_CONFIRM) {
        rbox(cancel.x, cancel.y, cancel.w, cancel.h, in_box(cancel, mx, my) ? C_HOVER : C_ALT);
        rframe(cancel.x, cancel.y, cancel.w, cancel.h, C_BORDER);
        text(cancel.x + 14, cancel.y + 6, "Cancel", C_TEXT);
    }
}
static int dialog_click(int px, int py)
{
    int w = 460 < FW - 20 ? 460 : FW - 20, h = dlg_h();
    int x = (FW - w) / 2, y = (FH - h) / 2;
    box_t ok = { x + w - 196, y + h - 40, 84, 28 }, cancel = { x + w - 100, y + h - 40, 84, 28 };
    if (dlg == D_INFO || dlg == D_PROPS) { ok.x = x + w - 100; if (in_box(ok, px, py)) dlg = D_NONE; return 1; }
    if (in_box(ok, px, py)) { dlg_ok(); return 1; }
    if (in_box(cancel, px, py)) { dlg = D_NONE; return 1; }
    return 1;
}

static void draw(void)
{
    rect(0, 0, FW, FH, C_WIN);
    /* --- toolbar: back, forward, up, address --- */
    rect(0, 0, FW, TOOL_H, C_BODY);
    b_back = (box_t){ 6, 6, 30, 28 }; b_fwd = (box_t){ 38, 6, 30, 28 }; b_up = (box_t){ 70, 6, 30, 28 };
    tool_btn(b_back, hpos > 0, 0); tool_btn(b_fwd, hpos < nhist - 1, 1); tool_btn(b_up, vmode != V_FILES || cwd[0], 2);
    b_addr = (box_t){ 108, 6, FW - 116, 28 };
    rbox(b_addr.x, b_addr.y, b_addr.w, b_addr.h, C_WHITE); rframe(b_addr.x, b_addr.y, b_addr.w, b_addr.h, C_BORDER);
    {
        int pn = place_now();
        icon(view_pc ? K_PC : (view_c || view_sys || pn == PL_C) ? K_DRIVE : pn >= 2 ? place_icon[pn] : K_HOME, b_addr.x + 6, b_addr.y + 6, 16);
        char a[PATHMAX + 60];
        int inhome = vmode == V_FILES && starts(cwd, home);
        scpy(a, view_pc ? "This PC" : (view_c || view_sys) ? "This PC  >  Local Disk (C:)" : inhome ? "Home" : "This PC  >  Local Disk (C:)", sizeof a);
        if (view_sys) scat(a, "  >  System", sizeof a);
        const char *rest = vmode == V_FILES ? (inhome ? cwd + slen(home) : cwd) : "";
        for (int i = 0; rest[i]; ) {
            int j = i; while (rest[j] && rest[j] != '/') j++;
            scat(a, "  >  ", sizeof a);
            char seg[PATHMAX]; scpy(seg, rest + i, j - i + 1); scat(a, seg, sizeof a);
            i = rest[j] ? j + 1 : j;
        }
        text_fit(b_addr.x + 28, b_addr.y + 6, a, C_TEXT, b_addr.w - 36);
    }
    rect(0, TOOL_H - 1, FW, 1, C_BORDER);
    /* --- command bar --- */
    ent_t *e = sel >= 0 && sel < ne ? &E[sel] : 0;
    int lk = e ? locked_ent(e) : 1;
    int can_new = dest_ok();
    int cy = TOOL_H + 4, cx = 8;
    b_new_f.w = b_new_t.w = b_cut.w = b_copy.w = b_paste.w = b_ren.w = b_del.w = b_ext.w = b_props.w = 0;
    cmd_btn(&b_new_f, cx, cy, "New folder", can_new, K_FOLDER); cx += b_new_f.w + 2;
    if (cx + 140 < FW) { cmd_btn(&b_new_t, cx, cy, "New file", can_new, K_TEXT); cx += b_new_t.w + 6; }
    rect(cx, cy + 4, 1, CMD_H - 16, C_BORDER); cx += 8;
    if (cx + 60 < FW) { cmd_btn(&b_cut, cx, cy, "Cut", e && !lk && !view_sys, -1); cx += b_cut.w; }
    if (cx + 60 < FW) { cmd_btn(&b_copy, cx, cy, "Copy", e && !(e->folder && seq(e->path, "::system")), -1); cx += b_copy.w; }
    if (cx + 60 < FW) { cmd_btn(&b_paste, cx, cy, "Paste", clip[0] && can_new, -1); cx += b_paste.w; }
    if (cx + 80 < FW) { cmd_btn(&b_ren, cx, cy, "Rename", e && !lk && !view_sys, -1); cx += b_ren.w; }
    if (cx + 80 < FW) { cmd_btn(&b_del, cx, cy, "Delete", e && !lk, -1); cx += b_del.w; }
    if (e && e->kind == K_ZIP && cx + 110 < FW) { cmd_btn(&b_ext, cx, cy, "Extract all", 1, K_ZIP); cx += b_ext.w; }
    if (cx + 110 < FW) { cmd_btn(&b_props, cx, cy, "Properties", 1, -1); cx += b_props.w; }
    rect(0, TOOL_H + CMD_H - 1, FW, 1, C_BORDER);
    /* --- sidebar --- */
    int body_y = TOOL_H + CMD_H, body_h = FH - body_y - STATUS_H;
    rect(0, body_y, SIDE_W, body_h, C_BODY);
    rect(SIDE_W - 1, body_y, 1, body_h, C_BORDER);
    int pn = place_now();
    for (int i = 0; i < NPLACES; i++) {
        int yy = body_y + 10 + i * 34 + (i >= 2 ? 10 : 0) + (i >= 1 ? 4 : 0);
        if (i == 2) rect(12, yy - 8, SIDE_W - 24, 1, C_BORDER);
        int hot = place_hit(mx, my) == i;
        if (i == pn) rbox(6, yy, SIDE_W - 12, 30, C_SEL);
        else if (hot) rbox(6, yy, SIDE_W - 12, 30, C_HOVER);
        if (i == pn) rect(6, yy + 7, 3, 16, C_ACC);
        icon(place_icon[i], 16, yy + 6, 18);
        text(42, yy + 7, places[i], C_TEXT);
    }
    /* --- the list --- */
    list_box = (box_t){ SIDE_W, body_y, FW - SIDE_W, body_h };
    if (view_pc) draw_pc(list_box.x, list_box.y, list_box.w, list_box.h);
    else {
        int lx = list_box.x, ly = list_box.y, lw = list_box.w;
        int col_size = lx + lw - 100, col_type = lx + lw - 260;
        int namew = col_type - lx - 50;
        if (lw < 420) { col_type = -1; namew = col_size - lx - 50; }
        rect(lx, ly, lw, HEAD_H, C_WIN);
        text(lx + 40, ly + 5, "Name", C_MUTED);
        if (col_type > 0) text(col_type, ly + 5, "Type", C_MUTED);
        text(col_size, ly + 5, "Size", C_MUTED);
        rect(lx + 8, ly + HEAD_H - 1, lw - 16, 1, C_BORDER);
        int rows = list_rows();
        if (top > ne - rows) top = ne - rows;
        if (top < 0) top = 0;
        for (int r = 0; r < rows && top + r < ne; r++) {
            int i = top + r, ry = ly + HEAD_H + r * ROW_H;
            ent_t *x = &E[i];
            int hot = mx >= lx && mx < lx + lw - 8 && my >= ry && my < ry + ROW_H && !menu_on && !dlg;
            if (i == sel) rbox(lx + 4, ry + 1, lw - 14, ROW_H - 2, C_SEL);
            else if (hot) rbox(lx + 4, ry + 1, lw - 14, ROW_H - 2, C_HOVER);
            icon(x->kind, lx + 14, ry + 4, 18);
            char nm[PATHMAX];
            scpy(nm, x->name, PATHMAX);
            text_fit(lx + 40, ry + 5, nm, (clip[0] && clip_cut && seq(clip, x->path)) ? C_DIM : C_TEXT, namew);
            if (col_type > 0) text_fit(col_type, ry + 5, type_name(x->name, x->folder), C_MUTED, col_size - col_type - 8);
            char sz[24];
            if (x->folder) { utoa_((u32)x->items, sz); scat(sz, x->items == 1 ? " item" : " items", 24); }
            else fmt_size(x->size, sz);
            text(col_size, ry + 5, sz, C_MUTED);
        }
        if (!ne) {
            text(lx + 40, ly + HEAD_H + 20, "This folder is empty.", C_MUTED);
            if (dest_ok()) text(lx + 40, ly + HEAD_H + 42, "Right-click for a new folder or text file.", C_DIM);
        }
        if (ne > rows && rows > 0) {                          /* scroll bar */
            int th = list_box.h - HEAD_H, bh = th * rows / ne; if (bh < 20) bh = 20;
            int by = ly + HEAD_H + (th - bh) * top / (ne - rows);
            rect(lx + lw - 7, ly + HEAD_H, 5, th, C_ALT); rbox(lx + lw - 7, by, 5, bh, C_DIM);
        }
    }
    /* --- status bar --- */
    int sy = FH - STATUS_H;
    rect(0, sy, FW, STATUS_H, C_BODY); rect(0, sy, FW, 1, C_BORDER);
    char st[200];
    if (note[0] && api->ms() - note_t < 4000) scpy(st, note, sizeof st);
    else if (view_pc) scpy(st, "This PC", sizeof st);
    else {
        char a[16]; utoa_((u32)ne, a); scpy(st, a, sizeof st); scat(st, ne == 1 ? " item" : " items", sizeof st);
        if (e) { scat(st, "   |   ", sizeof st); scat(st, e->name, sizeof st); if (!e->folder) { char z[16]; fmt_size(e->size, z); scat(st, "  ", sizeof st); scat(st, z, sizeof st); } }
    }
    text_fit(10, sy + 4, st, C_MUTED, FW - 230);
    {
        u32 fr = 0, lg = 0, tot = 0;
        if (api->storage && api->storage(&fr, &lg, &tot)) {
            char a[16], t[48]; fmt_kb(fr, a); scpy(t, a, 48); scat(t, " free on USB", 48);
            text(FW - slen(t) * 8 - 10, sy + 4, t, C_MUTED);
        }
    }
    /* --- the context menu --- */
    if (menu_on) {
        int h = 8; for (int i = 0; i < menu_n; i++) h += menu_id[i] ? MENU_ROW : 9;
        rect(menu_x + 3, menu_y + 3, MENU_W, h, GREY(13));
        rect(menu_x, menu_y, MENU_W, h, C_WIN); frame(menu_x, menu_y, MENU_W, h, C_BORDER);
        int y = menu_y + 4;
        menu_hot = menu_hit(mx, my);
        for (int i = 0; i < menu_n; i++) {
            if (!menu_id[i]) { rect(menu_x + 10, y + 4, MENU_W - 20, 1, C_BORDER); y += 9; continue; }
            if (i == menu_hot) rbox(menu_x + 4, y, MENU_W - 8, MENU_ROW, C_SEL);
            text(menu_x + 16, y + 5, menu_lbl[i], C_TEXT);
            y += MENU_ROW;
        }
    }
    if (dlg) draw_dialog();
}

/* ----------------------------------------------------------- input -- */
static int row_at(int x, int y)
{
    if (view_pc || x < list_box.x || x >= list_box.x + list_box.w - 8) return -2;
    if (y < list_box.y + HEAD_H || y >= list_box.y + list_box.h) return -2;
    int i = top + (y - list_box.y - HEAD_H) / ROW_H;
    return i < ne ? i : -1;
}
static u32 last_click_t; static int last_click_row = -9;
static void click(int x, int y)
{
    if (dlg) { dialog_click(x, y); return; }
    if (menu_on) {
        int i = menu_hit(x, y);
        menu_on = 0;
        if (i >= 0) action(menu_id[i]);
        return;
    }
    if (in_box(b_back, x, y)) { go_back(); return; }
    if (in_box(b_fwd, x, y)) { go_fwd(); return; }
    if (in_box(b_up, x, y)) { go_up(); return; }
    if (b_new_f.w && in_box(b_new_f, x, y)) { action(M_NEWFOLDER); return; }
    if (b_new_t.w && in_box(b_new_t, x, y)) { action(M_NEWTEXT); return; }
    if (b_cut.w && in_box(b_cut, x, y)) { action(M_CUT); return; }
    if (b_copy.w && in_box(b_copy, x, y)) { action(M_COPY); return; }
    if (b_paste.w && in_box(b_paste, x, y)) { action(M_PASTE); return; }
    if (b_ren.w && in_box(b_ren, x, y)) { action(M_RENAME); return; }
    if (b_del.w && in_box(b_del, x, y)) { action(M_DELETE); return; }
    if (b_ext.w && in_box(b_ext, x, y)) { action(M_EXTRACT); return; }
    if (b_props.w && in_box(b_props, x, y)) { action(M_PROPS); return; }
    int p = place_hit(x, y);
    if (p >= 0 && y > TOOL_H + CMD_H) {
        if (p == 0) go_home();
        else if (p == 1) go("", V_PC, 1);
        else if (p == PL_C) go("", V_C, 1);
        else { char d[PATHMAX]; scpy(d, home, PATHMAX); scat(d, places[p], PATHMAX); go_folder(d); }
        return;
    }
    if (view_pc) {
        int f = pc_folder_hit(x, y);
        if (f == 100) go("", V_C, 1);
        else if (f >= 0) { char d[PATHMAX]; scpy(d, home, PATHMAX); scat(d, places[f], PATHMAX); go_folder(d); }
        return;
    }
    int r = row_at(x, y);
    if (r == -2) return;
    u32 now = api->ms();
    if (r >= 0 && r == last_click_row && now - last_click_t < 500) { last_click_row = -9; sel = r; open_ent(&E[r]); return; }
    last_click_row = r; last_click_t = now;
    sel = r;
}
static void right_click(int x, int y)
{
    if (dlg) return;
    clip_pull();
    if (menu_on) { menu_on = 0; }
    if (!view_pc) {
        int r = row_at(x, y);
        if (r == -2) return;
        sel = r;
    }
    menu_open(x, y);
}
static void key(int k)
{
    if (dlg == D_INPUT) {
        if (k == 27) { dlg = D_NONE; return; }
        if (k == '\n' || k == '\r') { dlg_ok(); return; }
        if (isel && (k == 8 || k == KEY_DEL || (k >= 32 && k < 127))) {   /* replace the selection */
            int n = isel; for (int i = 0; i + n <= ilen; i++) inp[i] = inp[i + n];
            ilen -= n; icur = 0; isel = 0;
            if (k == 8 || k == KEY_DEL) return;
        }
        if (k == KEY_LEFT || k == KEY_RIGHT || k == KEY_HOME || k == KEY_END) isel = 0;
        if (k == 1) { isel = ilen; icur = ilen; return; }          /* Ctrl+A */
        if ((k == 3 || k == 24) && has_kclip()) {                  /* Ctrl+C / Ctrl+X */
            int n = isel ? isel : ilen;
            if (n) api->clip_set(CLIP_TEXT, inp, n);
            if (k == 24 && n) { for (int i = 0; i + n <= ilen; i++) inp[i] = inp[i + n]; ilen -= n; icur = 0; isel = 0; }
            return;
        }
        if (k == 22 && has_kclip()) {                              /* Ctrl+V */
            static char t[PATHMAX];
            if (api->clip_text(t, sizeof t) > 0) {
                if (isel) { int n = isel; for (int i = 0; i + n <= ilen; i++) inp[i] = inp[i + n]; ilen -= n; icur = 0; isel = 0; }
                for (int j = 0; t[j] && t[j] != '\n' && t[j] != '\r' && ilen < PATHMAX - 20; j++) {
                    if (t[j] < 32 || t[j] >= 127) continue;
                    for (int i = ilen; i >= icur; i--) inp[i + 1] = inp[i];
                    inp[icur++] = t[j]; ilen++;
                }
            }
            return;
        }
        if (k == 8) { if (icur > 0) { for (int i = icur - 1; i < ilen; i++) inp[i] = inp[i + 1]; icur--; ilen--; } return; }
        if (k == KEY_DEL) { if (icur < ilen) { for (int i = icur; i < ilen; i++) inp[i] = inp[i + 1]; ilen--; } return; }
        if (k == KEY_LEFT) { if (icur > 0) icur--; return; }
        if (k == KEY_RIGHT) { if (icur < ilen) icur++; return; }
        if (k == KEY_HOME) { icur = 0; return; }
        if (k == KEY_END) { icur = ilen; return; }
        if (k >= 32 && k < 127 && ilen < PATHMAX - 20) {
            for (int i = ilen; i >= icur; i--) inp[i + 1] = inp[i];
            inp[icur++] = (char)k; ilen++;
        }
        return;
    }
    if (dlg) { if (k == 27 || k == '\n' || k == '\r') { if (dlg == D_CONFIRM && k != 27 && !dlg_warn) dlg_ok(); else if (k == 27 || dlg != D_CONFIRM) dlg = D_NONE; } return; }
    if (menu_on) { if (k == 27) menu_on = 0; return; }
    int rows = list_rows();
    switch (k) {
    case KEY_UP: if (sel > 0) sel--; else if (ne) sel = 0; break;
    case KEY_DOWN: if (sel < ne - 1) sel++; break;
    case KEY_PGUP: sel -= rows; if (sel < 0) sel = ne ? 0 : -1; break;
    case KEY_PGDN: sel += rows; if (sel >= ne) sel = ne - 1; break;
    case KEY_HOME: sel = ne ? 0 : -1; break;
    case KEY_END: sel = ne - 1; break;
    case '\n': case '\r': if (sel >= 0 && sel < ne) open_ent(&E[sel]); break;
    case 8: go_up(); break;
    case KEY_DEL: action(M_DELETE); break;
    case KEY_F2: action(M_RENAME); break;
    case KEY_F5: load_dir(); break;
    case 3: action(M_COPY); break;       /* Ctrl+C */
    case 24: action(M_CUT); break;       /* Ctrl+X */
    case 22: action(M_PASTE); break;     /* Ctrl+V */
    case 14: action(M_NEWFOLDER); break; /* Ctrl+N */
    }
    if (sel >= 0) { if (sel < top) top = sel; if (sel >= top + rows) top = sel - rows + 1; }
}

int app_main(int argc, char **argv)
{
    if (api->version < 31 || !api->fs_rename) {
        api->puts("File Explorer needs PicoOS kernel api 31.\n");
        return 1;
    }
    if (!api->gfx_mode(1)) return 1;
    api->cursor(0);
    go_home();
    /* "files.pico Documents" opens a folder of yours, "files.pico ::pc" This PC */
    if (argc >= 2 && argv[1] && argv[1][0]) {
        if (seq(argv[1], "::pc")) go("", V_PC, 1);
        else if (seq(argv[1], "::c")) go("", V_C, 1);
        else {
            char d[PATHMAX];
            if (!has_slash(argv[1]) && is_std_folder(argv[1])) { scpy(d, home, PATHMAX); scat(d, argv[1], PATHMAX); }
            else scpy(d, argv[1], PATHMAX);
            char dd[PATHMAX]; scpy(dd, d, PATHMAX); scat(dd, "/", PATHMAX);
            if (own_path(dd)) go_folder(d);
        }
    }
    int prev_b = 0, dirty = 1, hard = 1, omx = -1, omy = -1;   /* hard: more than a pointer move changed */
    u32 last_draw = 0, last_load = api->ms();
    for (;;) {
        int w = 640, h = 480;
        api->gfx_size(&w, &h);
        if (w < 320) w = 320;
        if (h < 240) h = 240;
        if (w * h > fcap) { if (fb) api->free(fb); fcap = w * h; fb = api->malloc((u32)fcap); if (!fb) return 1; }
        if (w != FW || h != FH) dirty = hard = 1;
        FW = w; FH = h;
        int x = mx, y = my, b = 0;
        if (api->mouse_px(&x, &y, &b)) { mx = x; my = y; mb = b; }
        if (mx != omx || my != omy) { dirty = 1; omx = mx; omy = my; }
        if ((mb & 1) && !(prev_b & 1)) { click(mx, my); dirty = hard = 1; }
        if ((mb & 2) && !(prev_b & 2)) { right_click(mx, my); dirty = hard = 1; }
        prev_b = mb;
        int wh = api->mouse_wheel ? api->mouse_wheel() : 0;
        if (wh && !dlg) { top += wh > 0 ? -3 : 3; if (top < 0) top = 0; menu_on = 0; dirty = hard = 1; }
        for (int k, n = 0; n < 32 && (k = api->poll()) > 0; n++) { key(k); dirty = hard = 1; }
        u32 now = api->ms();
        /* other programs (a download finishing) change the files: look again */
        if (!dlg && !menu_on && now - last_load > 2000) {
            int old = ne; load_dir(); last_load = now;
            { char was = clip[0]; clip_pull(); if (was != clip[0]) dirty = 1; }
            if (old != ne) dirty = hard = 1;
        }
        if (note[0] && now - note_t > 4000 && now - note_t < 4200) dirty = hard = 1;
        /* a pure pointer move only changes a hover highlight: draw it at most
         * every 40 ms. Real changes (clicks, keys, scrolling) keep the 16 ms rate. */
        if (dirty && now - last_draw >= (hard ? 16u : 40u)) {
            draw(); api->blit(fb, FW, FH);
            last_draw = now; dirty = hard = 0;
        }
        api->sleep(15);
    }
    return 0;
}
