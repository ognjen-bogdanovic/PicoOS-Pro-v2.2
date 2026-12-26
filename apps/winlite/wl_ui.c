/* wl_ui.c -- the screen WinLite draws on (its PicoOS window), the console
 * window for text programs, and keyboard/mouse input. */
#include "wl.h"

int wl_W = 640, wl_H = 480;
static u32 *scr;          /* 0x00RRGGBB composition buffer */
static int  cap_px;
static int  dirty = 1;
static u32  last_frame;
u8  wl_vk_down[256];
int wl_mouse_x, wl_mouse_y, wl_mouse_b;

void wl_ui_dirty(void) { dirty = 1; }

static void ensure_buffers(void)
{
    int w = 640, h = 480;
    api->gfx_size(&w, &h);
    if (w < 64) w = 64;
    if (h < 64) h = 64;
    if (w * h > cap_px) {
        if (scr) api->free(scr);
        cap_px = w * h;
        scr = api->malloc((u32)cap_px * 4);
    }
    if (w != wl_W || h != wl_H) { wl_W = w; wl_H = h; dirty = 1; }
}

void wl_ui_init(void)
{
    api->gfx_mode(1);
    api->cursor(0);
    ensure_buffers();
    wl_con_reset();
}

/* ---------------------------------------------------------- console -- */
#define CMAXW 132
#define CMAXH 50
static u16 cch[CMAXH][CMAXW];
static u8  cat[CMAXH][CMAXW];
static int ccols = 80, crows = 25, cx, cy, cattr = 7, con_on, con_title_set;
static char con_title[64] = "WinLite";
static const u32 cga[16] = { 0x000000, 0x000080, 0x008000, 0x008080, 0x800000, 0x800080, 0x808000, 0xC0C0C0,
                             0x808080, 0x0000FF, 0x00FF00, 0x00FFFF, 0xFF0000, 0xFF00FF, 0xFFFF00, 0xFFFFFF };
/* console input: a small queue of key events */
typedef struct { u16 vk, ch; u8 down; } kev_t;
static kev_t kq[64]; static int kq_h, kq_t;
static int pending_ext = -1;     /* second byte of an extended _getch key */

void wl_con_reset(void)
{
    for (int y = 0; y < CMAXH; y++) for (int x = 0; x < CMAXW; x++) { cch[y][x] = ' '; cat[y][x] = 7; }
    cx = cy = 0; cattr = 7; con_on = 0; kq_h = kq_t = 0; pending_ext = -1;
    wl_strcpy(con_title, "WinLite"); con_title_set = 0;
    ccols = 80; crows = 25;
}
void wl_con_show(int on) { con_on = on; dirty = 1; }
int  wl_con_visible(void) { return con_on; }
void wl_con_title(const char *t) { wl_strncpy0(con_title, t, sizeof con_title); con_title_set = 1; dirty = 1; }
void wl_con_attr(int a) { cattr = a & 0xFF; }
int  wl_con_get_attr(void) { return cattr; }
void wl_con_goto(int x, int y) { if (x >= 0 && x < ccols) cx = x; if (y >= 0 && y < crows) cy = y; dirty = 1; }
void wl_con_info(int *x, int *y, int *w, int *h) { *x = cx; *y = cy; *w = ccols; *h = crows; }
void wl_con_put_cell(int x, int y, int ch, int attr)
{
    if (x < 0 || y < 0 || x >= ccols || y >= crows) return;
    cch[y][x] = (u16)ch; cat[y][x] = (u8)attr; dirty = 1;
}
int wl_con_get_cell(int x, int y, int *attr)
{
    if (x < 0 || y < 0 || x >= ccols || y >= crows) { *attr = 7; return ' '; }
    *attr = cat[y][x];
    return cch[y][x];
}
void wl_con_fill(int ch, int attr, int x, int y, int n, int what)
{
    while (n-- > 0 && y < crows) {
        if (x >= 0 && y >= 0) { if (what & 1) cch[y][x] = (u16)ch; if (what & 2) cat[y][x] = (u8)attr; }
        if (++x >= ccols) { x = 0; y++; }
    }
    dirty = 1;
}
void wl_con_clear(void) { wl_con_fill(' ', cattr, 0, 0, ccols * crows, 3); cx = cy = 0; }
static void scroll(void)
{
    for (int y = 1; y < crows; y++) for (int x = 0; x < ccols; x++) { cch[y - 1][x] = cch[y][x]; cat[y - 1][x] = cat[y][x]; }
    for (int x = 0; x < ccols; x++) { cch[crows - 1][x] = ' '; cat[crows - 1][x] = (u8)cattr; }
}
static void newline(void) { cx = 0; if (++cy >= crows) { cy = crows - 1; scroll(); } }

/* a few VT100 sequences, for programs that colour their output that way */
static char esc[24]; static int esc_n = -1;
static void do_escape(char fin)
{
    int p[8] = { 0 }, np = 0;
    for (int i = 1; i < esc_n && np < 8; i++) {
        if (wl_isdigit((u8)esc[i])) p[np] = p[np] * 10 + esc[i] - '0';
        else if (esc[i] == ';') np++;
    }
    np++;
    static const u8 ansi2pc[8] = { 0, 4, 2, 6, 1, 5, 3, 7 };
    switch (fin) {
    case 'm':
        for (int i = 0; i < np; i++) {
            int v = p[i];
            if (v == 0) cattr = 7;
            else if (v == 1) cattr |= 8;
            else if (v >= 30 && v <= 37) cattr = (cattr & 0xF8) | ansi2pc[v - 30];
            else if (v >= 90 && v <= 97) cattr = (cattr & 0xF0) | 8 | ansi2pc[v - 90];
            else if (v >= 40 && v <= 47) cattr = (cattr & 0x8F) | (ansi2pc[v - 40] << 4);
            else if (v == 39) cattr = (cattr & 0xF0) | 7;
            else if (v == 49) cattr &= 0x0F;
        }
        break;
    case 'J': if (p[0] == 2) wl_con_clear(); break;
    case 'K': for (int x = cx; x < ccols; x++) { cch[cy][x] = ' '; cat[cy][x] = (u8)cattr; } break;
    case 'H': case 'f': wl_con_goto(p[1] ? p[1] - 1 : 0, p[0] ? p[0] - 1 : 0); break;
    case 'A': cy -= p[0] ? p[0] : 1; if (cy < 0) cy = 0; break;
    case 'B': cy += p[0] ? p[0] : 1; if (cy >= crows) cy = crows - 1; break;
    case 'C': cx += p[0] ? p[0] : 1; if (cx >= ccols) cx = ccols - 1; break;
    case 'D': cx -= p[0] ? p[0] : 1; if (cx < 0) cx = 0; break;
    }
}
void wl_con_write(const char *s, u32 n)
{
    if (!con_on) con_on = 1;
    for (u32 i = 0; i < n; i++) {
        char c = s[i];
        if (esc_n >= 0) {
            if (esc_n < 23) esc[esc_n++] = c;
            if (esc_n == 1 && c != '[') { esc_n = -1; continue; }
            if (esc_n > 1 && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) { do_escape(c); esc_n = -1; }
            continue;
        }
        switch (c) {
        case 27: esc_n = 0; break;
        case '\n': newline(); break;
        case '\r': cx = 0; break;
        case '\b': if (cx > 0) cx--; break;
        case '\t': do { cch[cy][cx] = ' '; cat[cy][cx] = (u8)cattr; cx++; } while (cx % 8 && cx < ccols); if (cx >= ccols) newline(); break;
        case 7: api->beep(800, 60); break;
        default:
            cch[cy][cx] = (u8)c; cat[cy][cx] = (u8)cattr;
            if (++cx >= ccols) newline();
        }
    }
    dirty = 1;
    u32 now = api->ms();
    if (now - last_frame > 40) wl_yield();
}

/* queue input for the console */
static void kq_push(int vk, int ch, int down)
{
    int nh = (kq_h + 1) % 64;
    if (nh == kq_t) return;
    kq[kq_h].vk = (u16)vk; kq[kq_h].ch = (u16)ch; kq[kq_h].down = (u8)down;
    kq_h = nh;
}
int wl_con_peek_event(int remove, u32 *vk, u32 *ch, u32 *down)
{
    if (kq_t == kq_h) return 0;
    *vk = kq[kq_t].vk; *ch = kq[kq_t].ch; *down = kq[kq_t].down;
    if (remove) kq_t = (kq_t + 1) % 64;
    return 1;
}
int wl_con_kbhit(void)
{
    if (pending_ext >= 0) return 1;
    while (kq_t != kq_h && !kq[kq_t].down) kq_t = (kq_t + 1) % 64;
    return kq_t != kq_h;
}
static int ext_scan(int vk)
{
    switch (vk) {
    case 0x26: return 72; case 0x28: return 80; case 0x25: return 75; case 0x27: return 77;
    case 0x24: return 71; case 0x23: return 79; case 0x21: return 73; case 0x22: return 81;
    case 0x2D: return 82; case 0x2E: return 83;
    }
    if (vk >= 0x70 && vk <= 0x79) return 59 + vk - 0x70;
    return 0;
}
int wl_con_getch(int echo)
{
    for (;;) {
        if (pending_ext >= 0) { int c = pending_ext; pending_ext = -1; return c; }
        if (wl_con_kbhit()) {
            kev_t e = kq[kq_t]; kq_t = (kq_t + 1) % 64;
            if (e.ch) { if (echo) { char c = (char)e.ch; wl_con_write(&c, 1); } return e.ch; }
            int sc = ext_scan(e.vk);
            if (sc) { pending_ext = sc; return e.vk >= 0x70 && e.vk <= 0x79 ? 0 : 0xE0; }
            continue;
        }
        wl_sleep(10);
    }
}
int wl_con_read(char *buf, int max, int mode)
{
    char line[512]; int n = 0;
    if (max <= 0) return 0;
    con_on = 1;
    for (;;) {
        int c = wl_con_getch(0);
        if (c == 0xE0 || c == 0) { wl_con_getch(0); continue; }
        if (c == '\r' || c == '\n') { wl_con_write("\r\n", 2); break; }
        if (c == 8) { if (n > 0) { n--; wl_con_write("\b \b", 3); } continue; }
        if (c == 27) { while (n > 0) { n--; wl_con_write("\b \b", 3); } continue; }
        if (c == 26) break;                 /* ^Z */
        if (c < 32 && c != 9) continue;
        if (n < (int)sizeof line - 3) { line[n++] = (char)c; char e = (char)c; wl_con_write(&e, 1); }
    }
    if (mode == 1) { line[n++] = '\r'; line[n++] = '\n'; }
    else line[n++] = '\n';
    if (n > max) n = max;
    memcpy(buf, line, (size_t)n);
    return n;
}
void wl_con_key(int k) { (void)k; }
int wl_con_pixel_w(void) { return ccols * 8; }
int wl_con_pixel_h(void) { return crows * 16 + 22; }

void wl_con_render(wl_surf_t *s, int ox, int oy)
{
    /* title bar */
    char t[96];
    wl_snprintf(t, sizeof t, "%s", con_title_set ? con_title : wl_proc.exe[0] ? wl_proc.exe : "WinLite");
    RECT clip = { 0, 0, s->w, s->h };
    wl_fill(s, &clip, ox, oy, ccols * 8, 22, 0x000080);
    wl_text(s, &clip, ox + 6, oy + 3, t, (int)wl_strlen(t), 0xFFFFFF, 1, 1);
    oy += 22;
    int blink = (api->ms() / 400) & 1;
    for (int y = 0; y < crows; y++)
        for (int x = 0; x < ccols; x++) {
            int a = cat[y][x];
            u32 fg = cga[a & 15], bg = cga[(a >> 4) & 15];
            const u8 *g = api->glyph_rows((u8)cch[y][x]);
            int px = ox + x * 8, py = oy + y * 16;
            if (px + 8 > s->w || py + 16 > s->h || px < 0 || py < 0) continue;
            int cur = (x == cx && y == cy && blink);
            for (int r = 0; r < 16; r++) {
                u32 *d = s->pix + (py + r) * s->stride + px;
                u8 bits = g ? g[r] : 0;
                if (cur && r >= 13) bits = 0xFF;
                for (int b = 0; b < 8; b++) d[b] = (bits & (0x80 >> b)) ? fg : bg;
            }
        }
}

/* ---------------------------------------------------------- drawing -- */
void wl_fill(wl_surf_t *s, RECT *clip, int x, int y, int w, int h, u32 px)
{
    int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (x0 < clip->left) x0 = clip->left;
    if (y0 < clip->top) y0 = clip->top;
    if (x1 > clip->right) x1 = clip->right;
    if (y1 > clip->bottom) y1 = clip->bottom;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > s->w) x1 = s->w;
    if (y1 > s->h) y1 = s->h;
    for (int yy = y0; yy < y1; yy++) {
        u32 *d = s->pix + yy * s->stride;
        for (int xx = x0; xx < x1; xx++) d[xx] = px;
    }
}
int wl_text_w(const char *t, int n, int sx) { (void)t; return n * 8 * sx; }
void wl_text(wl_surf_t *s, RECT *clip, int x, int y, const char *t, int n, u32 px, int sx, int sy)
{
    if (sx < 1) sx = 1;
    if (sy < 1) sy = 1;
    for (int i = 0; i < n; i++, x += 8 * sx) {
        const u8 *g = api->glyph_rows((u8)t[i]);
        if (!g) continue;
        for (int r = 0; r < 16 * sy; r++) {
            int yy = y + r;
            if (yy < clip->top || yy >= clip->bottom || yy < 0 || yy >= s->h) continue;
            u8 bits = g[r / sy];
            if (!bits) continue;
            u32 *d = s->pix + yy * s->stride;
            for (int b = 0; b < 8 * sx; b++) {
                int xx = x + b;
                if (xx < clip->left || xx >= clip->right || xx < 0 || xx >= s->w) continue;
                if (bits & (0x80 >> (b / sx))) d[xx] = px;
            }
        }
    }
}
void wl_frame3d(wl_surf_t *s, RECT *clip, int x, int y, int w, int h, int sunk)
{
    u32 a = sunk ? 0x808080 : 0xFFFFFF, b = sunk ? 0xFFFFFF : 0x404040, c = sunk ? 0x404040 : 0xDFDFDF, d = sunk ? 0xDFDFDF : 0x808080;
    wl_fill(s, clip, x, y, w, 1, a); wl_fill(s, clip, x, y, 1, h, a);
    wl_fill(s, clip, x, y + h - 1, w, 1, b); wl_fill(s, clip, x + w - 1, y, 1, h, b);
    wl_fill(s, clip, x + 1, y + 1, w - 2, 1, c); wl_fill(s, clip, x + 1, y + 1, 1, h - 2, c);
    wl_fill(s, clip, x + 1, y + h - 2, w - 2, 1, d); wl_fill(s, clip, x + w - 2, y + 1, 1, h - 2, d);
}

/* --------------------------------------------------------- present -- */
void wl_ui_frame(void)
{
    wl_fs_tick();
    u32 now = api->ms();
    int blink_due = con_on && (now / 400) != (last_frame / 400);
    if (!dirty && !blink_due) return;
    if (now - last_frame < 25 && !blink_due) return;
    ensure_buffers();
    last_frame = now;
    dirty = 0;
    wl_surf_t s = { scr, wl_W, wl_H, wl_W };
    RECT all = { 0, 0, wl_W, wl_H };
    wl_fill(&s, &all, 0, 0, wl_W, wl_H, con_on ? 0x000000 : 0x008080);
    if (con_on) {
        int cw = wl_con_pixel_w(), ch = wl_con_pixel_h();
        if (cw > wl_W) { ccols = wl_W / 8; cw = ccols * 8; if (cx >= ccols) cx = ccols - 1; }
        if (ch > wl_H) { crows = (wl_H - 22) / 16; ch = crows * 16 + 22; if (cy >= crows) cy = crows - 1; }
        wl_con_render(&s, (wl_W - cw) / 2, (wl_H - ch) / 2 > 0 ? (wl_H - ch) / 2 : 0);
    }
    wl_user_compose(&s);
    /* true colour: the 0x00RRGGBB buffer goes to PicoOS as it is (a window
     * becomes a 32-bit surface; a full-screen run goes to the framebuffer) */
    api->blit_rect32(scr, wl_W, wl_H, 0, 0, wl_W, wl_H);
}

/* ----------------------------------------------------------- input -- */
static const u8 sc2vk[0x59] = {
    0, 0x1B, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', 0xBD, 0xBB, 0x08, 0x09,
    'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', 0xDB, 0xDD, 0x0D, 0x11, 'A', 'S',
    'D', 'F', 'G', 'H', 'J', 'K', 'L', 0xBA, 0xDE, 0xC0, 0x10, 0xDC, 'Z', 'X', 'C', 'V',
    'B', 'N', 'M', 0xBC, 0xBE, 0xBF, 0x10, 0x6A, 0x12, 0x20, 0x14, 0x70, 0x71, 0x72, 0x73, 0x74,
    0x75, 0x76, 0x77, 0x78, 0x79, 0x90, 0x91, 0x67, 0x68, 0x69, 0x6D, 0x64, 0x65, 0x66, 0x6B, 0x61,
    0x62, 0x63, 0x60, 0x6E, 0, 0, 0, 0x7A, 0x7B
};
static const struct { u16 sc; u8 vk; } ext_keys[] = {
    { 0x148, 0x26 }, { 0x150, 0x28 }, { 0x14B, 0x25 }, { 0x14D, 0x27 }, { 0x147, 0x24 }, { 0x14F, 0x23 },
    { 0x149, 0x21 }, { 0x151, 0x22 }, { 0x152, 0x2D }, { 0x153, 0x2E }, { 0x11C, 0x0D }, { 0x11D, 0x11 },
    { 0x138, 0x12 }, { 0x135, 0x6F },
};
static u8 sc_prev[0x59], ext_prev[16];
static u32 vk_edge[256];      /* when each key last went down (ms) */

static int special_to_vk(int k)
{
    switch (k) {
    case KEY_UP: return 0x26; case KEY_DOWN: return 0x28; case KEY_LEFT: return 0x25; case KEY_RIGHT: return 0x27;
    case KEY_HOME: return 0x24; case KEY_END: return 0x23; case KEY_PGUP: return 0x21; case KEY_PGDN: return 0x22;
    case KEY_DEL: return 0x2E; case KEY_INS: return 0x2D;
    }
    if (k >= KEY_F1 && k <= KEY_F1 + 11) return 0x70 + k - KEY_F1;
    return 0;
}

void wl_ui_input(void)
{
    int gui = wl_user_has_windows();
    /* key state edges -> WM_KEYDOWN / WM_KEYUP */
    for (int sc = 1; sc < 0x59; sc++) {
        if (!sc2vk[sc]) continue;
        int d = api->keydown(sc) ? 1 : 0;
        if (d != sc_prev[sc]) {
            sc_prev[sc] = (u8)d;
            int vk = sc2vk[sc];
            wl_vk_down[vk] = (u8)d;
            if (d) vk_edge[vk] = api->ms() | 1;
            if (vk == 0x10) wl_vk_down[sc == 0x2A ? 0xA0 : 0xA1] = (u8)d;
            if (vk == 0x11) wl_vk_down[0xA2] = (u8)d;
            if (vk == 0x12) wl_vk_down[0xA4] = (u8)d;
            if (gui) wl_user_key(vk, d, 0);
            if (!gui && con_on && (vk == 0x10 || vk == 0x11 || vk == 0x12)) kq_push(vk, 0, d);
        }
    }
    for (int i = 0; i < (int)(sizeof ext_keys / sizeof ext_keys[0]); i++) {
        int d = api->keydown(ext_keys[i].sc) ? 1 : 0;
        if (d != ext_prev[i]) {
            ext_prev[i] = (u8)d;
            wl_vk_down[ext_keys[i].vk] = (u8)d;
            if (d) vk_edge[ext_keys[i].vk] = api->ms() | 1;
            if (gui) wl_user_key(ext_keys[i].vk, d, 0);
        }
    }
    /* typed characters -> WM_CHAR, or console input */
    for (int k; (k = api->poll()) != 0; ) {
        if (k < 0) break;
        int vk = special_to_vk(k);
        if (gui) {
            int ch = k == '\n' ? '\r' : k;
            int v = vk ? vk : ch >= 'a' && ch <= 'z' ? ch - 32 : ch == '\r' ? 0x0D : ch == 8 ? 0x08 : ch == 9 ? 0x09 : ch == 27 ? 0x1B : ch == ' ' ? 0x20 : (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') ? ch : 0;
            /* a key pressed and released between two scans of the key
             * state only shows up here: give the program the key events too */
            /* Ctrl+letter arrives as a control character (Ctrl+S = 19): the
             * program needs the letter key with Ctrl held for its shortcuts */
            int ctl_fake = 0;
            if (!v && ch >= 1 && ch <= 26 && ch != 8 && ch != 9 && ch != 13) {
                v = 'A' + ch - 1;
                if (!wl_vk_down[0x11]) { ctl_fake = 1; wl_vk_down[0x11] = wl_vk_down[0xA2] = 1; wl_user_key(0x11, 1, 0); }
            }
            int seen = v && (wl_vk_down[v] || (vk_edge[v] && api->ms() - vk_edge[v] < 200));
            if (v && !seen) wl_user_key(v, 1, 0);
            if (!vk) wl_user_key(0, 1, ch);
            if (v && !seen) wl_user_key(v, 0, 0);
            if (v) vk_edge[v] = 0;
            if (ctl_fake) { wl_user_key(0x11, 0, 0); wl_vk_down[0x11] = wl_vk_down[0xA2] = 0; }
        } else if (con_on) {
            if (vk) { kq_push(vk, 0, 1); kq_push(vk, 0, 0); }
            else {
                int ch = k == '\n' ? '\r' : k;
                int v = ch >= 'a' && ch <= 'z' ? ch - 32 : ch == '\r' ? 0x0D : ch == 8 ? 0x08 : ch == 27 ? 0x1B : ch;
                kq_push(v, ch, 1); kq_push(v, ch, 0);
            }
        }
    }
    /* mouse */
    int x = wl_mouse_x, y = wl_mouse_y, b = 0;
    if (api->mouse_px(&x, &y, &b)) {
        int wh = api->mouse_wheel ? api->mouse_wheel() : 0;
        if (x != wl_mouse_x || y != wl_mouse_y || b != wl_mouse_b || wh) {
            wl_mouse_x = x; wl_mouse_y = y; wl_mouse_b = b;
            wl_vk_down[1] = (u8)(b & 1); wl_vk_down[2] = (u8)((b >> 1) & 1); wl_vk_down[4] = (u8)((b >> 2) & 1);
            if (gui) wl_user_mouse(x, y, b, wh);
        }
    }
}
int wl_ui_closed(void) { return 0; }
void wl_con_write_str(const char *s) { wl_con_write(s, wl_strlen(s)); }
