/* menu.c -- the PicoOS 2.2 desktop
 *
 * A light desktop built around the star wallpaper: a taskbar with a star
 * Start button and a search box, a Start menu with every program, desktop
 * icons, a clock widget, and real windows you can drag, minimise and close.
 *
 * NO FLICKER. Nothing here draws straight on the screen. Everything is drawn
 * into a memory buffer, and only the rectangle that actually changed is
 * copied to the screen (api->blit_rect). Moving the mouse repaints nothing
 * at all (the kernel draws the pointer); hovering a button repaints that
 * button; scrolling a list repaints that window.
 *
 * The colours are the desktop's own: it loads a private palette, so it does
 * not depend on the system palette and puts it back after every program.
 *
 * Keyboard: Windows/Super key or F1 opens Start, Esc closes things, F4
 * closes the front window. In Start: type to search, arrows + Enter.
 */
#include "picoapp.h"
#include "wallpaper.h"
#include "browser_palette.h"
#include "product_icons.h"
#include "menu_photo.h"

/* ---- the palette (indices into the 256-colour table loaded below) ---- */
enum {
    P_BLACK = 0, P_SHADOW = 1, P_WALL = 2, P_ACC = 3, P_ACCD = 4,
    P_GREEN = 5, P_RED = 6, P_ORANGE = 7, P_PURPLE = 8, P_CYAN = 9,
    P_TASK = 10, P_TASKH = 11, P_WIN = 12, P_BODY = 13, P_TITLE = 14,
    P_WHITE = 15,
    P_ALT = 32, P_HOVER = 33, P_BORDER = 34, P_TEXT = 35, P_MUTED = 36,
    P_DIM = 37, P_ONDARK = 38, P_TITLEIN = 39, P_ACCS = 40, P_ORANGEL = 41,
    P_TASKB = 42, P_RAMP = 64, P_CGA = 200
};

#define KEY_UP     0x81
#define KEY_DOWN   0x82
#ifndef KEY_LEFT
#define KEY_LEFT   0x83
#define KEY_RIGHT  0x84
#endif
#define KEY_PGUP   0x87
#define KEY_PGDN   0x88
#define KEY_F1     0x90
#define KEY_F4     0x93
#define KEY_SUPER  0x9A

#define NICON 40
#define BASE_ICON 8
#define TB_H     68              /* the strip the floating dock lives in */
#define TITLE_H  30
#define BTN_X0   222            /* first window button on the taskbar */
#define BTN_W    150

#define W_NONE  0
#define W_FILES 1
#define W_SYS   2
#define W_USB   3
#define W_NOTE  4
#define W_ABOUT 5
#define W_TASK  6
#define W_SETTINGS 7
#define W_CALC 8
#define W_APP  9              /* a program running inside a window */
#define W_NET  10             /* the network window */
#define W_WALLPAPER 11        /* visual wallpaper gallery */
#define W_ERROR 12            /* honest program-launch failure */
#define W_WIDGETS 13          /* Edit desktop: widgets */
#define W_DISPLAY 14          /* screen resolution */
#define W_COLORS 15           /* accent colour: millions of colours */
#define W_USERS 16            /* accounts: add / delete users, change passwords */
#define NWIN    15
#define KEY_F2  0x91
#define KEY_F3  0x92

typedef struct {
    int type, open, min;
    int x, y, w, h;
    int scroll, sel;
    char file[32];
    int sid;                       /* W_APP: the program's surface id    */
    int responsive;                /* opted into native window dimensions */
    int max, ox, oy, ow, oh;       /* maximised? and where to go back to */
} win_t;

static int  win_find(int type);
static int audio_api_ready(void);
static void net_btn_rect(win_t *x, int i, int *bx, int *by, int *bw, int *bh);
static void settings_volume_rect(win_t *x, int *bx, int *by, int *bw, int *bh);
static int settings_devices_y(win_t *x);
static void audio_popup_rect(int *px, int *py, int *pw, int *ph);
static void audio_popup_slider_rect(int *bx, int *by, int *bw, int *bh);

static win_t wins[NWIN];
static int   order[NWIN];          /* z-order, order[0] is the back */
static int   nord;

static int W, H;
static u32 *bb, *wp;               /* back buffer, rendered wallpaper: true colour 0x00RRGGBB */
/* Colours: a value < 256 is a desktop palette index (look32 turns it into
 * RGB), RGBC(0xRRGGBB) is an exact 24-bit colour.  Everything is blended in
 * real RGB, so gradients, glass and shadows have 16.7 million colours. */
static u32 look32[256];
static u32 look_app[256];          /* window pixels: CGA 0-15 moved up */
#define RGBC(v) ((int)(0x1000000u | ((u32)(v) & 0xFFFFFFu)))
static inline u32 CV(int c) { return (c & 0x1000000) ? ((u32)c & 0xFFFFFFu) : look32[c & 255]; }
static inline u32 mix32(u32 d, u32 s, int a)       /* a 0..256 of s over d */
{
    u32 rb = ((((s & 0xFF00FFu) * (u32)a) + ((d & 0xFF00FFu) * (u32)(256 - a))) >> 8) & 0xFF00FFu;
    u32 g  = ((((s & 0x00FF00u) * (u32)a) + ((d & 0x00FF00u) * (u32)(256 - a))) >> 8) & 0x00FF00u;
    return rb | g;
}
typedef struct { u32 to; int a; } tint_t;
static inline u32 tint32(u32 p, const tint_t *t) { return mix32(p, t->to, t->a); }
static u8  pal[768];

static int kx0, ky0, kx1, ky1;     /* clip rectangle while painting */
#define NDMG 8
static int dmg[NDMG][4];           /* damage: rectangles that must reach the screen */
static int ndmg;                   /* (x0, y0, x1, y1), several so far-apart changes stay small */

static int running = 1;
static int mx, my, mb, old_mb;
static int have_mouse;

/* The desktop pointer is painted into bb, never hidden/redrawn directly on
 * the visible framebuffer.  These are the same dimensions and colours as
 * the kernel cursor used by full-screen programs. */
static const char *const cursor_art[19] = {
    "O           ", "OO          ", "O#O         ", "O##O        ",
    "O###O       ", "O####O      ", "O#####O     ", "O######O    ",
    "O#######O   ", "O########O  ", "O######OOOOO", "O##O##O     ",
    "O#O O##O    ", "OO  O##O    ", "O    O##O   ", "     O##O   ",
    "      O##O  ", "      O##O  ", "       OO   "
};

/* Windows-style resize pointers, 17x17 with the hotspot in the middle */
static const char *const cur_we[17] = {
    "                 ",
    "                 ",
    "                 ",
    "    OOO   OOO    ",
    "   OO#O   O#OO   ",
    "  OO##O   O##OO  ",
    " OO###O   O###OO ",
    "OO####OOOOO####OO",
    "O###############O",
    "OO####OOOOO####OO",
    " OO###O   O###OO ",
    "  OO##O   O##OO  ",
    "   OO#O   O#OO   ",
    "    OOO   OOO    ",
    "                 ",
    "                 ",
    "                 "
};
static const char *const cur_ns[17] = {
    "       OOO       ",
    "      OO#OO      ",
    "     OO###OO     ",
    "    OO#####OO    ",
    "   OO#######OO   ",
    "   O#########O   ",
    "   OOOOO#OOOOO   ",
    "       O#O       ",
    "       O#O       ",
    "       O#O       ",
    "   OOOOO#OOOOO   ",
    "   O#########O   ",
    "   OO#######OO   ",
    "    OO#####OO    ",
    "     OO###OO     ",
    "      OO#OO      ",
    "       OOO       "
};
static const char *const cur_nwse[17] = {
    "OOOOOOOOO        ",
    "O#######O        ",
    "O######OO        ",
    "O#####OO         ",
    "O#####O          ",
    "O#####OO         ",
    "O##OOO#OO        ",
    "O#OO OO#OO       ",
    "OOO   OO#OO   OOO",
    "       OO#OO OO#O",
    "        OO#OOO##O",
    "         OO#####O",
    "          O#####O",
    "         OO#####O",
    "        OO######O",
    "        O#######O",
    "        OOOOOOOOO"
};
static const char *const cur_nesw[17] = {
    "        OOOOOOOOO",
    "        O#######O",
    "        OO######O",
    "         OO#####O",
    "          O#####O",
    "         OO#####O",
    "        OO#OOO##O",
    "       OO#OO OO#O",
    "OOO   OO#OO   OOO",
    "O#OO OO#OO       ",
    "O##OOO#OO        ",
    "O#####OO         ",
    "O#####O          ",
    "O#####OO         ",
    "O######OO        ",
    "O#######O        ",
    "OOOOOOOOO        "
};

#define RS_EDGE 7                  /* grab zone of a window border, pixels */
static int win_edges_at(int id, int x, int y);
static void app_resize(win_t *w);
static int start_open, power_open;
static int start_sel;
static char query[24];
static int  qlen;
static int  hover = -1;
static int  last_min = -1;
static int audio_popup, audio_slider_drag, audio_save_state;

/* A short, genuinely queued PCM test.  It is serviced a small chunk at a
 * time from the normal desktop loop; no sleep-for-one-second UI blockage. */
#define AUDIO_TEST_FRAMES 24000
/* One duplicate lookahead sample lets the streaming resamplers consume the
 * final real frame without reporting an extra frame to the user/test. */
static short audio_test_pcm[(AUDIO_TEST_FRAMES + 1) * 2];
static int audio_test_state, audio_test_pos, audio_test_generated;
static unsigned audio_test_finish, audio_test_progress;

/* Calculator state: kept inside the desktop shell so Calculator never leaves
 * the graphical desktop. */
static char calc_disp[32] = "0";
static long calc_acc;
static int calc_op;
static int calc_new = 1;

/* Task Manager history.  The graph uses a real bottom-origin 0..100 scale. */
#define GRAPH_N 60
static int ram_hist[GRAPH_N];
static int cpu_hist[GRAPH_N];
static int hist_n, hist_head;


static int  desk_sel = -1;
static int  last_click_id = -1;
static u32  last_click_t;
static int  drag = -1, drag_dx, drag_dy;
/* Resize edge bits: left=1, right=2, top=4, bottom=8. */
static int resize_id = -1, resize_edges, resize_mx, resize_my;
static int resize_x, resize_y, resize_w, resize_h;
static u32 resize_last_ms;
static int  icon_drag = -1, icon_dx, icon_dy, icon_down_x, icon_down_y, icon_moved;
static int  icon_x[NICON], icon_y[NICON];
static int  icon_count = BASE_ICON, icon_page, icon_save_warning;
static int  context_open, context_x, context_y;
#define WALL_COUNT 12           /* the generated gradient themes 0..11 */
#define WALL_PHOTO 12           /* built-in photo: El Capitan, Yosemite (default) */
#define WALL_ITEMS 13           /* everything in the gallery */
#define WALL_DOWNLOADED 99
static int  wall_theme = WALL_PHOTO;
static int  photo_pal;          /* photo colours loaded into the theme slots */
static int  wall_sel = 0;
static int  wall_before = 0;
static int  wall_save_state = 0;
static const char *const wall_names[WALL_ITEMS] = {
    "Cobalt", "Slate", "Midnight Teal", "Ember",
    "Pine", "Sunset", "Plum", "Brushed Steel",
    "Graphite", "Aurora", "Dune", "Horizon",
    "Yosemite"
};
/* gallery order: the photo first, then the gradient themes */
static int wall_at(int pos) { return pos == 0 ? WALL_PHOTO : pos - 1; }

static char prog[48][32];
static int  nprog;
static int  shown[48];
static int  nshown;

static int build_wallpaper(void) __attribute__((unused));
static void paint_context(void);
static void open_wallpaper_gallery(void);
/* desktop widgets (Settings > Edit desktop) */
#define NWID 5
#define WID_SIZES 4
enum { WG_CLOCK, WG_ANALOG, WG_CAL, WG_SYS, WG_NET };
typedef struct { int on, x, y, size; } widget_t;
static widget_t wid[NWID];
static int wid_drag = -1, wid_dx, wid_dy, wid_moved;
static int wid_rs = -1, wid_rs_mx, wid_rs_my, wid_rs_w0;
static int wid_save_state;
static int wid_z[NWID] = { 0, 1, 2, 3, 4 };    /* paint order, last = front */
static int wid_rect(int i, int *x, int *y, int *w, int *h);
static void wid_btn_rect(win_t *x, int i, int k, int *bx, int *by, int *bw, int *bh);
static void paint_widgets_win(win_t *x, int cx, int cy, int cw, int ch);
static void open_edit_desktop(void);
static void flush(void);
static void apply_wall_theme(int theme);
static void wall_render_custom(u32 *dst, int w, int h, int theme);
static void paint_wallpaper_gallery(win_t *x, int cx, int cy, int cw, int ch);
static void wall_button_rect(win_t *x, int apply, int *bx, int *by, int *bw, int *bh);

/* ---- tiny helpers (no libc here) ---- */

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void scpy(char *d, const char *s) { while ((*d++ = *s++)) ; }
static void scat(char *d, const char *s) { d += slen(d); scpy(d, s); }
static void num(char *d, int v) { char t[16]; app_itoa(v, t); scat(d, t); }
static int seq(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int contains(const char *hay, const char *needle)
{
    if (!*needle) return 1;
    for (int i = 0; hay[i]; i++) {
        int j = 0;
        while (needle[j] && hay[i + j] && lc(hay[i + j]) == lc(needle[j])) j++;
        if (!needle[j]) return 1;
    }
    return 0;
}
static int inside(int x, int y, int rx, int ry, int rw, int rh)
{
    return x >= rx && y >= ry && x < rx + rw && y < ry + rh;
}

/* ---- damage: remember what changed, send only that ---- */

static int touches(const int *r, int x0, int y0, int x1, int y1)
{
    return x0 <= r[2] && x1 >= r[0] && y0 <= r[3] && y1 >= r[1];
}

static void damage(int x, int y, int w, int h)
{
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > W) x1 = W;
    if (y1 > H) y1 = H;
    if (x >= x1 || y >= y1) return;
    for (int i = 0; i < ndmg; i++) {
        int *r = dmg[i];
        if (!touches(r, x, y, x1, y1)) continue;
        if (x < r[0]) r[0] = x;                         /* merge into this one */
        if (y < r[1]) r[1] = y;
        if (x1 > r[2]) r[2] = x1;
        if (y1 > r[3]) r[3] = y1;
        return;
    }
    if (ndmg == NDMG) {                                 /* full: fold into the first */
        int *r = dmg[0];
        if (x < r[0]) r[0] = x;
        if (y < r[1]) r[1] = y;
        if (x1 > r[2]) r[2] = x1;
        if (y1 > r[3]) r[3] = y1;
        return;
    }
    dmg[ndmg][0] = x; dmg[ndmg][1] = y; dmg[ndmg][2] = x1; dmg[ndmg][3] = y1;
    ndmg++;
}
static void damage_all(void) { damage(0, 0, W, H); }

/* Pointer size in HALF pixels per art pixel: 2 = 1x, 3 = 1.5x, 4 = 2x. A laptop's
 * full-HD screen used to get 2x, which is a very big arrow; 1.5x is large enough to
 * follow and small enough not to cover the icons. Change the 3 to 2 for the small
 * arrow everywhere, or to 4 for the old size. */
#ifndef CURSOR_BIG_HALVES
#define CURSOR_BIG_HALVES 3
#endif
#ifndef CURSOR_BIG_WIDTH
#define CURSOR_BIG_WIDTH 1800
#endif
static int cursor_half(void) { return W >= CURSOR_BIG_WIDTH ? CURSOR_BIG_HALVES : 2; }
/* whole pixels, rounded up: for the repaint rectangles, which must cover the pointer */
static int cursor_scale(void) { return (cursor_half() + 1) / 2; }
static void damage_cursor(int x, int y)
{
    /* covers the arrow (hotspot top-left) and the resize pointers (hotspot centre) */
    int sc = cursor_scale();
    damage(x - 9 * sc, y - 9 * sc, 22 * sc, 29 * sc);
}

static void damage_cursor_move(int oldx, int oldy, int newx, int newy)
{
    /* One first blit contains both the erased old pointer and the final new
     * one.  Later video/window rectangles repaint that same final pointer;
     * unlike a full-frame union this does not starve playback while dragging. */
    int sc = cursor_scale();
    int x0 = (oldx < newx ? oldx : newx) - 9 * sc;
    int y0 = (oldy < newy ? oldy : newy) - 9 * sc;
    int x1 = (oldx > newx ? oldx : newx) + 13 * sc;
    int y1 = (oldy > newy ? oldy : newy) + 20 * sc;
    damage(x0, y0, x1 - x0, y1 - y0);
}

/* ---- drawing into the back buffer, clipped to the dirty rectangle ---- */

static void R(int x, int y, int w, int h, int c)
{
    int x1 = x + w, y1 = y + h;
    if (x < kx0) x = kx0;
    if (y < ky0) y = ky0;
    if (x1 > kx1) x1 = kx1;
    if (y1 > ky1) y1 = ky1;
    if (x >= x1 || y >= y1) return;
    u32 v = CV(c);
    for (; y < y1; y++) {
        u32 *p = bb + y * W + x;
        for (int i = x; i < x1; i++) *p++ = v;
    }
}

static void T(int x, int y, const char *s, int fg)
{
    if (y + 16 <= ky0 || y >= ky1 || x >= kx1) return;
    u32 fv = CV(fg);
    for (; *s; s++, x += 8) {
        if (x + 8 <= kx0) continue;
        if (x >= kx1) break;
        const u8 *g = api->glyph_rows((u8)*s);
        for (int r = 0; r < 16; r++) {
            int yy = y + r;
            u8 b = g[r];
            if (!b || yy < ky0 || yy >= ky1) continue;
            u32 *row = bb + yy * W;
            for (int c = 0; c < 8; c++)
                if (b & (0x80 >> c)) {
                    int xx = x + c;
                    if (xx >= kx0 && xx < kx1) row[xx] = fv;
                }
        }
    }
}
static void TC(int x, int y, int w, const char *s, int fg)
{
    T(x + (w - slen(s) * 8) / 2, y, s, fg);
}
static void TW(int x, int y, int w, const char *s, int fg)   /* clipped to w pixels */
{
    char b[64];
    int n = w / 8, i = 0;
    if (n > 62) n = 62;
    while (s[i] && i < n) { b[i] = s[i]; i++; }
    b[i] = 0;
    T(x, y, b, fg);
}
/* big text: every pixel of the 8x16 glyph becomes a k x k block */
static void TB(int x, int y, const char *s, int fg, int k)
{
    for (; *s; s++, x += 8 * k) {
        const u8 *g = api->glyph_rows((u8)*s);
        for (int r = 0; r < 16; r++)
            for (int c = 0; c < 8; c++)
                if (g[r] & (0x80 >> c)) R(x + c * k, y + r * k, k, k, fg);
    }
}
static void frame(int x, int y, int w, int h, int c)
{
    R(x, y, w, 1, c); R(x, y + h - 1, w, 1, c);
    R(x, y, 1, h, c); R(x + w - 1, y, 1, h, c);
}

/* ======================================================================
 * Modern look: rounded corners, gradients, soft shadows, glass.
 *
 * The back buffer is still 8-bit, so everything here is built on a few
 * tables that are made once, right after the palette is final:
 *   - lut_dark / lut_lite / lut_acc map any palette index to "the same
 *     colour, a bit darker / lighter / bluer" (soft shadows and glass),
 *   - g_* are vertical gradients, one palette index per row,
 *   - covt holds the coverage of a rounded corner, for smooth edges.
 * Nothing in here allocates or draws at start-up.
 * ====================================================================== */
#define GN 32
static tint_t lut_dark[3][1];      /* ~9%, 17%, 26% darker            */
static tint_t lut_lite[3][1];      /* ~14%, 30%, 55% towards white    */
static tint_t lut_acc[2][1];       /* ~22%, 40% towards the accent    */
static int g_task[TB_H], g_title[TITLE_H], g_titlein[TITLE_H];
static int g_acc[GN], g_hov[GN], g_btn[GN], g_red[GN], g_menu[GN], g_bar[GN];
static int g_orb[GN], g_gl[GN], g_glf[GN], g_card[GN];
static int c_glass_line, c_bord_a, c_bord_i, c_orb_line, c_sep_a, c_sep_i;
static int c_hov_line, c_acc_line, c_gl_hi;
/* graphite taskbar: lines, highlight ring, readable light-grey ink */
static int c_tb_line, c_tb_hi, c_tb_ink, c_tb_dim, c_tb_mark, c_tb_dark;
#define RMAX 18
static u8 covt[RMAX + 1][RMAX][RMAX];
static u32 bl_key[512];
static u8 bl_val[512];
static int rr_mask = 15;           /* 1=TL 2=TR 4=BL 8=BR rounded     */

static int isqrt_i(unsigned n)
{
    unsigned r = 0, b = 1u << 30;
    while (b > n) b >>= 2;
    while (b) {
        if (n >= r + b) { n -= r + b; r = (r >> 1) + b; }
        else r >>= 1;
        b >>= 2;
    }
    return (int)r;
}

/* nearest palette entry; ui=1 keeps to the desktop's own and shared colours,
 * ui=0 may also pick wallpaper colours (needed to blend over a wallpaper) */
static int near_rgb(int r, int g, int b, int ui)
{
    int best = 0, bd = 0x7fffffff;
    for (int i = 0; i < 256; i++) {
        if (i >= P_CGA && i < P_CGA + 16) continue;
        if (ui && ((i >= 16 && i <= 31) || (i >= 43 && i <= 79))) continue;
        int dr = pal[i * 3] - r, dg = pal[i * 3 + 1] - g, db = pal[i * 3 + 2] - b;
        int d = 3 * dr * dr + 5 * dg * dg + 2 * db * db;
        {   /* keep blues blue: punish a candidate that is greyer than the target */
            int cmx = pal[i * 3], cmn = pal[i * 3];
            if (pal[i * 3 + 1] > cmx) cmx = pal[i * 3 + 1];
            if (pal[i * 3 + 2] > cmx) cmx = pal[i * 3 + 2];
            if (pal[i * 3 + 1] < cmn) cmn = pal[i * 3 + 1];
            if (pal[i * 3 + 2] < cmn) cmn = pal[i * 3 + 2];
            int tmx = r > g ? (r > b ? r : b) : (g > b ? g : b);
            int tmn = r < g ? (r < b ? r : b) : (g < b ? g : b);
            int dc = (cmx - cmn) - (tmx - tmn);
            d += dc < 0 ? 4 * dc * dc : dc * dc / 2;
        }
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}
static int near_hex(u32 c) { return RGBC(c); }      /* true colour: the exact colour */


static void grad_seg(int *t, int from, int to, u32 a, u32 b)
{
    int n = to - from;
    for (int i = 0; i < n; i++) {
        int k = n > 1 ? i * 256 / (n - 1) : 0;
        int r = (int)(((a >> 16) & 255) * (256 - k) + ((b >> 16) & 255) * k) >> 8;
        int g = (int)(((a >> 8) & 255) * (256 - k) + ((b >> 8) & 255) * k) >> 8;
        int bl = (int)((a & 255) * (256 - k) + (b & 255) * k) >> 8;
        t[from + i] = RGBC(((u32)r << 16) | ((u32)g << 8) | (u32)bl);
    }
}

static void lut_make(tint_t *lut, u32 toward, int a)   /* a: 0..256 towards 'toward' */
{
    lut->to = toward & 0xFFFFFFu;
    lut->a = a;
}

/* ---- accent colour ----------------------------------------------------
 * The desktop is true colour now, so the accent is no longer one of a few
 * palette slots: any of 16.7 million colours.  Picked in the Colours window,
 * saved in colors.cfg ("COLORS 1\n" RRGGBB tint).  Everything blue in the
 * shell (selection, buttons, focus lines, hover) follows it; with "tint" on
 * the title bars and the taskbar take a shade of it as well. */
static u32 acc_rgb = 0x1E90F0;
static int acc_tint = 0;

static u32 rgb_mix(u32 a, u32 b, int k)          /* k 0..256 of b over a */
{
    int r = (int)(((a >> 16) & 255) * (256 - k) + ((b >> 16) & 255) * k) >> 8;
    int g = (int)(((a >> 8) & 255) * (256 - k) + ((b >> 8) & 255) * k) >> 8;
    int l = (int)((a & 255) * (256 - k) + (b & 255) * k) >> 8;
    return ((u32)r << 16) | ((u32)g << 8) | (u32)l;
}
/* hue 0..1535 (6 x 256), saturation and value 0..255 */
static u32 hsv_rgb(int hue, int sat, int val)
{
    hue %= 1536; if (hue < 0) hue += 1536;
    int f = hue & 255, seg = hue >> 8, r, g, b;
    switch (seg) {
    case 0:  r = 255; g = f; b = 0; break;
    case 1:  r = 255 - f; g = 255; b = 0; break;
    case 2:  r = 0; g = 255; b = f; break;
    case 3:  r = 0; g = 255 - f; b = 255; break;
    case 4:  r = f; g = 0; b = 255; break;
    default: r = 255; g = 0; b = 255 - f; break;
    }
    r = 255 - ((255 - r) * sat >> 8); g = 255 - ((255 - g) * sat >> 8); b = 255 - ((255 - b) * sat >> 8);
    r = r * val >> 8; g = g * val >> 8; b = b * val >> 8;
    return ((u32)r << 16) | ((u32)g << 8) | (u32)b;
}
static int rgb_luma(u32 c) { return (int)((((c >> 16) & 255) * 77 + ((c >> 8) & 255) * 150 + (c & 255) * 29) >> 8); }

static void accent_apply(void)
{
    u32 a = acc_rgb, w = 0xFFFFFF, k = 0x000000;
    /* very light accents would make white text on buttons unreadable */
    if (rgb_luma(a) > 190) a = rgb_mix(a, k, 70);
    look32[P_ACC]  = a;
    look32[P_ACCD] = rgb_mix(a, k, 64);
    look32[P_ACCS] = rgb_mix(w, a, 72);
    look32[P_HOVER] = rgb_mix(w, a, 40);
    for (int i = 0; i < 16; i++) look32[P_RAMP + i] = rgb_mix(0xEAF3FF, a, i * 256 / 15);
    grad_seg(g_acc, 0, 14, rgb_mix(a, w, 80), rgb_mix(a, w, 30));
    grad_seg(g_acc, 14, GN, a, rgb_mix(a, k, 40));
    grad_seg(g_hov, 0, GN, rgb_mix(w, a, 14), rgb_mix(w, a, 42));
    for (int i = 0; i < 2; i++) lut_make(lut_acc[i], rgb_mix(a, w, 110), i ? 96 : 52);
    c_acc_line = RGBC(rgb_mix(a, k, 80));
    c_hov_line = RGBC(rgb_mix(w, a, 110));
    c_gl_hi    = RGBC(rgb_mix(w, a, 150));
    if (acc_tint) {
        u32 pale = rgb_mix(w, a, 40), mid = rgb_mix(w, a, 70), edge = rgb_mix(w, a, 110);
        grad_seg(g_title, 1, 14, rgb_mix(w, a, 14), pale);
        grad_seg(g_title, 14, TITLE_H - 1, pale, mid);
        grad_seg(g_title, TITLE_H - 1, TITLE_H, edge, edge);
        c_bord_a = RGBC(edge);
        u32 d1 = rgb_mix(a, k, 150), d2 = rgb_mix(a, k, 200);
        grad_seg(g_task, 0, 1, rgb_mix(a, w, 90), rgb_mix(a, w, 90));
        grad_seg(g_task, 1, 2, rgb_mix(a, k, 90), rgb_mix(a, k, 90));
        grad_seg(g_task, 2, 19, rgb_mix(a, k, 120), d1);
        grad_seg(g_task, 19, TB_H, d1, d2);
        grad_seg(g_orb, 0, 14, rgb_mix(a, w, 60), a);
        grad_seg(g_orb, 14, GN, rgb_mix(a, k, 60), rgb_mix(a, k, 120));
        grad_seg(g_gl, 0, 14, rgb_mix(a, k, 70), rgb_mix(a, k, 100));
        grad_seg(g_gl, 14, GN, rgb_mix(a, k, 120), rgb_mix(a, k, 140));
        grad_seg(g_glf, 0, 14, rgb_mix(a, k, 90), rgb_mix(a, k, 115));
        grad_seg(g_glf, 14, GN, rgb_mix(a, k, 135), rgb_mix(a, k, 160));
    }
}

static void colors_load(void)
{
    char cfg[32];
    int n = api->fs_read("colors.cfg", cfg, (u32)sizeof(cfg) - 1);
    if (n < 15) return;
    cfg[n] = 0;
    const char *magic = "COLORS 1\n";
    for (int j = 0; j < 9; j++) if (cfg[j] != magic[j]) return;
    u32 v = 0;
    for (int j = 9; j < 15; j++) {
        char c = cfg[j]; int d = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 :
                                c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (d < 0) return;
        v = (v << 4) | (u32)d;
    }
    acc_rgb = v;
    acc_tint = n > 16 && cfg[16] == '1';
}
static int colors_save(void)
{
    char cfg[20]; const char *hx = "0123456789ABCDEF";
    const char *magic = "COLORS 1\n";
    for (int j = 0; j < 9; j++) cfg[j] = magic[j];
    for (int j = 0; j < 6; j++) cfg[9 + j] = hx[(acc_rgb >> (20 - 4 * j)) & 15];
    cfg[15] = ' '; cfg[16] = acc_tint ? '1' : '0'; cfg[17] = '\n';
    return api->fs_write("colors.cfg", cfg, 18) == 18 ? 0 : -1;
}

static void build_look(void)
{
    for (int i = 0; i < 512; i++) bl_key[i] = 0;
    static const int da[3] = { 23, 44, 66 }, la[3] = { 36, 77, 140 }, aa[2] = { 52, 96 };
    for (int k = 0; k < 3; k++) lut_make(lut_dark[k], 0x000000, da[k]);
    for (int k = 0; k < 3; k++) lut_make(lut_lite[k], 0xFFFFFF, la[k]);
    for (int k = 0; k < 2; k++) lut_make(lut_acc[k], 0x9ECDFF, aa[k]);

    /* taskbar: dark glass with a sheen across the top half */
    /* taskbar: graphite (neutral grey) glass with a sheen across the top half */
    grad_seg(g_task, 0, 1, 0x9A9A9A, 0x9A9A9A);
    grad_seg(g_task, 1, 2, 0x606060, 0x606060);
    grad_seg(g_task, 2, 19, 0x585858, 0x444444);
    grad_seg(g_task, 19, TB_H, 0x383838, 0x262626);
    /* window title bars: pale glass */
    grad_seg(g_title, 0, 1, 0xFFFFFF, 0xFFFFFF);
    grad_seg(g_title, 1, 14, 0xF7FBFF, 0xE6F0FC);
    grad_seg(g_title, 14, TITLE_H - 1, 0xDCE9FA, 0xC9DDF5);
    grad_seg(g_title, TITLE_H - 1, TITLE_H, 0xB3C5DB, 0xB3C5DB);
    grad_seg(g_titlein, 0, 1, 0xFFFFFF, 0xFFFFFF);
    grad_seg(g_titlein, 1, 14, 0xF7F9FC, 0xEBF0F6);
    grad_seg(g_titlein, 14, TITLE_H - 1, 0xE4EAF2, 0xD9E2EE);
    grad_seg(g_titlein, TITLE_H - 1, TITLE_H, 0xC5D0DE, 0xC5D0DE);
    grad_seg(g_acc, 0, 14, 0x5FB0FC, 0x3A9CF5);
    grad_seg(g_acc, 14, GN, 0x2C8DEE, 0x2079E0);
    grad_seg(g_hov, 0, GN, 0xF1F8FF, 0xD8E8FC);
    grad_seg(g_btn, 0, GN, 0xFFFFFF, 0xE8EFF8);
    grad_seg(g_red, 0, 14, 0xF28D90, 0xE1565B);
    grad_seg(g_red, 14, GN, 0xD8383E, 0xC22A31);
    grad_seg(g_menu, 0, GN, 0xFFFFFF, 0xEEF4FC);
    grad_seg(g_bar, 0, GN, 0xF1F6FD, 0xE0EBF8);
    grad_seg(g_orb, 0, 14, 0xB4B4B4, 0x8A8A8A);    /* silver Start orb */
    grad_seg(g_orb, 14, GN, 0x6E6E6E, 0x4A4A4A);
    grad_seg(g_gl, 0, 14, 0x707070, 0x5E5E5E);     /* lighter glass: front taskbar button */
    grad_seg(g_gl, 14, GN, 0x525252, 0x444444);
    grad_seg(g_glf, 0, 14, 0x646464, 0x565656);    /* hover glass */
    grad_seg(g_glf, 14, GN, 0x4A4A4A, 0x3C3C3C);
    grad_seg(g_card, 0, GN, 0xFFFFFF, 0xF1F6FD);
    c_glass_line = near_hex(0x5C7DB0);
    c_bord_a = near_hex(0x7E9FCB);
    c_bord_i = near_hex(0xB1BECE);
    c_orb_line = near_hex(0x2A2A2A);
    c_tb_line = near_hex(0x7E7E7E);
    c_tb_hi = near_hex(0xB0B0B0);
    c_tb_ink = near_hex(0xF2F2F2);
    c_tb_dim = near_hex(0xC4C4C4);
    c_tb_mark = near_hex(0xE6E6E6);
    c_tb_dark = near_hex(0x262626);
    c_sep_a = near_hex(0xB3C5DB);
    c_sep_i = near_hex(0xC5D0DE);
    c_hov_line = near_hex(0xA8C9F0);
    c_acc_line = near_hex(0x1665C0);
    c_gl_hi = near_hex(0x8FB0DC);

    accent_apply();

    /* rounded-corner coverage, 0..256, for every radius up to RMAX */
    for (int r = 1; r <= RMAX; r++)
        for (int py = 0; py < r; py++)
            for (int px = 0; px < r; px++) {
                int dx = 2 * (r - px) - 1, dy = 2 * (r - py) - 1;
                int dd = isqrt_i((unsigned)((dx * dx + dy * dy) << 8));
                int cv = (r * 32 - dd + 16) * 8;
                covt[r][py][px] = (u8)(cv < 0 ? 0 : cv > 255 ? 255 : cv);
            }
}

static void putp(int x, int y, int c)
{
    if (x >= kx0 && x < kx1 && y >= ky0 && y < ky1) bb[y * W + x] = CV(c);
}
static void putl(int x, int y, int c, int lv)       /* partial coverage, lv 1..3 */
{
    if (x >= kx0 && x < kx1 && y >= ky0 && y < ky1) {
        u32 *p = bb + y * W + x;
        *p = mix32(*p, CV(c), lv * 64);
    }
}
static void putlut(int x, int y, const tint_t *lut)
{
    if (x >= kx0 && x < kx1 && y >= ky0 && y < ky1) {
        u32 *p = bb + y * W + x;
        *p = tint32(*p, lut);
    }
}

/* One rounded rectangle, solid (tb == 0 && lut == 0), as a vertical gradient
 * (tb), or as a translucent tint of what is already there (lut).  Corners
 * are smoothed against the existing pixels. */
static void rr_core(int x, int y, int w, int h, int r, const int *tb, int n, int c, const tint_t *lut)
{
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r > RMAX) r = RMAX;
    int mask = rr_mask;
    for (int j = 0; j < h; j++) {
        int yy = y + j;
        if (yy < ky0 || yy >= ky1) continue;
        int col = tb ? tb[(n > 1 && h > 1) ? j * (n - 1) / (h - 1) : 0] : c;
        int top = j < r, bot = j >= h - r;
        int dy = top ? j : (bot ? h - 1 - j : -1);
        int ml = top ? (mask & 1) : (mask & 4);
        int mr = top ? (mask & 2) : (mask & 8);
        if (r <= 0 || dy < 0 || (!ml && !mr)) {
            if (lut) { for (int xx = x; xx < x + w; xx++) putlut(xx, yy, lut); }
            else R(x, yy, w, 1, col);
            continue;
        }
        int x0 = ml ? x + r : x, x1 = mr ? x + w - r : x + w;
        if (lut) { for (int xx = x0; xx < x1; xx++) putlut(xx, yy, lut); }
        else R(x0, yy, x1 - x0, 1, col);
        for (int px = 0; px < r; px++) {
            int lv = (covt[r][dy][px] + 32) >> 6;
            if (lv <= 0) continue;
            if (ml) {
                if (lut) { if (lv >= 2) putlut(x + px, yy, lut); }
                else if (lv >= 4) putp(x + px, yy, col); else putl(x + px, yy, col, lv);
            }
            if (mr) {
                int xx = x + w - 1 - px;
                if (lut) { if (lv >= 2) putlut(xx, yy, lut); }
                else if (lv >= 4) putp(xx, yy, col); else putl(xx, yy, col, lv);
            }
        }
    }
}
static void rr(int x, int y, int w, int h, int r, int c) { rr_core(x, y, w, h, r, 0, 0, c, 0); }
static void rr_g(int x, int y, int w, int h, int r, const int *tb, int n) { rr_core(x, y, w, h, r, tb, n, 0, 0); }
static void rr_t(int x, int y, int w, int h, int r, const tint_t *lut) { rr_core(x, y, w, h, r, 0, 0, 0, lut); }

/* a 1-pixel outline that follows the rounded corners */
static void rr_ring(int x, int y, int w, int h, int r, int c)
{
    if (w <= 1 || h <= 1) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r > RMAX) r = RMAX;
    int mask = rr_mask;
    if (r <= 1) { frame(x, y, w, h, c); return; }
    for (int j = 0; j < h; j++) {
        int yy = y + j;
        if (yy < ky0 || yy >= ky1) continue;
        int top = j < r, bot = j >= h - r;
        int dy = top ? j : (bot ? h - 1 - j : -1);
        int ml = top ? (mask & 1) : (mask & 4);
        int mr = top ? (mask & 2) : (mask & 8);
        if (dy < 0) { putp(x, yy, c); putp(x + w - 1, yy, c); continue; }
        if (!ml) putp(x, yy, c);
        if (!mr) putp(x + w - 1, yy, c);
        if (dy == 0) {                                     /* straight top / bottom edge */
            int x0 = ml ? x + r : x, x1 = mr ? x + w - r : x + w;
            R(x0, yy, x1 - x0, 1, c);
        }
        for (int px = 0; px < r; px++) {
            int co = covt[r][dy][px];
            int ci = (px >= 1 && dy >= 1 && r > 1) ? covt[r - 1][dy - 1][px - 1] : 0;
            int cv = co - ci;
            if (cv <= 0) continue;
            int lv = (cv + 32) >> 6;
            if (lv <= 0) continue;
            if (ml) { if (lv >= 3) putp(x + px, yy, c); else putl(x + px, yy, c, lv + 1 > 3 ? 3 : lv + 1); }
            if (mr) { int xx = x + w - 1 - px; if (lv >= 3) putp(xx, yy, c); else putl(xx, yy, c, lv + 1 > 3 ? 3 : lv + 1); }
        }
    }
}


/* A soft drop shadow around a rounded rectangle: darkens the pixels already
 * there, so it works on any wallpaper and on other windows.  It stays inside
 * (x - 1 .. x + w + 7, y .. y + h + 8) so the damage rectangles cover it. */
static void shadow_rr(int x, int y, int w, int h, int r, int spread)
{
    int ox = 3, oy = 4;
    int sx0 = x + ox, sy0 = y + oy, sx1 = sx0 + w - 1, sy1 = sy0 + h - 1;
    int bx0 = x - spread + ox, by0 = y - spread + oy;
    int bx1 = x + w + spread + ox, by1 = y + h + spread + oy;
    if (bx0 < kx0) bx0 = kx0;
    if (by0 < ky0) by0 = ky0;
    if (bx1 > kx1) bx1 = kx1;
    if (by1 > ky1) by1 = ky1;
    for (int yy = by0; yy < by1; yy++) {
        int in_rows = yy >= y + r && yy < y + h - r;
        int s0 = in_rows ? x : x + r, s1 = in_rows ? x + w : x + w - r;
        if (yy < y || yy >= y + h) { s0 = 1 << 20; s1 = -(1 << 20); }
        int dy = yy < sy0 ? sy0 - yy : (yy > sy1 ? yy - sy1 : 0);
        u32 *row = bb + yy * W;
        for (int xx = bx0; xx < bx1; xx++) {
            if (xx >= s0 && xx < s1) { xx = s1 - 1; continue; }
            int dx = xx < sx0 ? sx0 - xx : (xx > sx1 ? xx - sx1 : 0);
            int d = dx > dy ? dx + dy / 2 : dy + dx / 2;
            if (d > spread) continue;
            int f = (spread + 1 - d) * 256 / (spread + 1);  /* smooth falloff */
            if (f <= 0) continue;
            row[xx] = mix32(row[xx], 0, f * f / 900);      /* up to ~28% darker */
        }
    }
}

/* the four corner blocks of a window, so its square painting can be rounded
 * afterwards without knowing what was behind it */
static void corners_save(int x, int y, int w, int h, int r, u32 sv[4][RMAX * RMAX])
{
    if (r <= 0) return;
    for (int k = 0; k < 4; k++) {
        int cx = (k & 1) ? x + w - r : x, cy = (k & 2) ? y + h - r : y;
        for (int j = 0; j < r; j++) for (int i = 0; i < r; i++) {
            int xx = cx + i, yy = cy + j;
            sv[k][j * r + i] = (xx >= 0 && xx < W && yy >= 0 && yy < H) ? bb[yy * W + xx] : 0;
        }
    }
}
static void corners_restore(int x, int y, int w, int h, int r, u32 sv[4][RMAX * RMAX])
{
    if (r <= 0) return;
    for (int k = 0; k < 4; k++) {
        int cx = (k & 1) ? x + w - r : x, cy = (k & 2) ? y + h - r : y;
        for (int j = 0; j < r; j++) for (int i = 0; i < r; i++) {
            int xx = cx + i, yy = cy + j;
            if (xx < kx0 || xx >= kx1 || yy < ky0 || yy >= ky1) continue;
            int px = (k & 1) ? r - 1 - i : i, py = (k & 2) ? r - 1 - j : j;
            int lv = (covt[r][py][px] + 32) >> 6;
            if (lv >= 4) continue;
            u32 *p = bb + yy * W + xx;
            u32 back = sv[k][j * r + i];
            int cov = covt[r][py][px];
            *p = cov <= 0 ? back : mix32(back, *p, cov);
        }
    }
}

static void card(int x, int y, int w, int h, int c)
{
    int r = 4;
    if (h < 16) r = 3;
    if (h < 9 || w < 9) r = 2;
    rr(x, y, w, h, r, c);
}
static void card_frame(int x, int y, int w, int h, int fill, int line)
{
    int r = 4;
    if (h < 16) r = 3;
    if (h < 9 || w < 9) r = 2;
    rr(x, y, w, h, r, line);
    if (fill == P_WIN && h >= 20 && h <= 60)
        rr_g(x + 1, y + 1, w - 2, h - 2, r - 1 > 0 ? r - 1 : 0, g_btn, GN);
    else
        rr(x + 1, y + 1, w - 2, h - 2, r - 1 > 0 ? r - 1 : 0, fill);
}

/* a glossy tile for the icons: shine over the top half, a touch of shade below */
static void tile(int x, int y, int w, int h, int r, int c)
{
    rr(x, y, w, h, r, c);
    rr_t(x + 1, y + 1, w - 2, h / 2 - 1, r > 1 ? r - 1 : 1, lut_lite[0]);
    rr_t(x + 1, y + h - h / 3, w - 2, h / 3 - 1, 2, lut_dark[0]);
}

/* a five-pointed star: the logo of this desktop */
static const short star_pt[10][2] = {
    {0, -1000}, {225, -309}, {951, -309}, {363, 118}, {588, 809},
    {0, 382}, {-588, 809}, {-363, 118}, {-951, -309}, {-225, -309}
};
static void star(int cx, int cy, int r, int c)
{
    for (int y = -r; y <= r; y++) {
        int xs[10], n = 0;
        int fy = y * 1000;
        for (int i = 0; i < 10; i++) {
            int j = (i + 1) % 10;
            int y0 = star_pt[i][1] * r, y1 = star_pt[j][1] * r;
            int x0 = star_pt[i][0] * r, x1 = star_pt[j][0] * r;
            if ((y0 <= fy && y1 > fy) || (y1 <= fy && y0 > fy))
                xs[n++] = (x0 + (x1 - x0) * (fy - y0) / (y1 - y0)) / 1000;
        }
        for (int a = 1; a < n; a++) {                       /* sort, n <= 10 */
            int v = xs[a], b = a - 1;
            while (b >= 0 && xs[b] > v) { xs[b + 1] = xs[b]; b--; }
            xs[b + 1] = v;
        }
        for (int a = 0; a + 1 < n; a += 2)
            R(cx + xs[a], cy + y, xs[a + 1] - xs[a] + 1, 1, c);
    }
}

#pragma GCC push_options
#pragma GCC optimize ("O2")
#include "aurora.h"
#pragma GCC pop_options

/* ---- icons, drawn from rectangles (no bitmaps to keep in step) ---- */

static void ic_pc(int x, int y)
{
    tile(x + 3, y + 5, 34, 24, 4, P_ACCD);
    rr_g(x + 6, y + 8, 28, 18, 2, g_hov, GN);
    R(x + 8, y + 10, 10, 3, P_WIN);
    R(x + 17, y + 29, 6, 4, P_ACCD);
    R(x + 10, y + 33, 20, 3, P_ACCD);
}
static void ic_folder(int x, int y)
{
    R(x + 4, y + 7, 15, 6, P_ORANGE);
    tile(x + 3, y + 11, 34, 24, 4, P_ORANGE);
    tile(x + 3, y + 16, 34, 19, 4, P_ORANGEL);
}
static void ic_usb(int x, int y)
{
    R(x + 19, y + 9, 3, 26, P_ACC);
    for (int k = 0; k < 6; k++) R(x + 20 - k, y + 3 + k, 2 * k + 1, 1, P_ACC);
    R(x + 10, y + 17, 10, 3, P_ACC);  R(x + 7, y + 13, 7, 7, P_ACC);
    R(x + 21, y + 24, 9, 3, P_ACC);   R(x + 28, y + 20, 7, 7, P_ACC);
    R(x + 16, y + 33, 9, 7, P_ACC);
}
static void ic_term(int x, int y)
{
    tile(x + 3, y + 5, 34, 30, 4, P_TASK);
    R(x + 5, y + 5, 30, 5, P_ACCD);
    T(x + 8, y + 15, ">_", P_GREEN);
}
static void ic_net(int x, int y)
{
    R(x + 20, y + 14, 2, 7, P_ACC);  R(x + 9, y + 21, 24, 2, P_ACC);
    R(x + 9, y + 21, 2, 6, P_ACC);   R(x + 31, y + 21, 2, 6, P_ACC);
    tile(x + 13, y + 3, 16, 12, 3, P_ACC);
    tile(x + 2, y + 27, 16, 12, 3, P_GREEN);
    tile(x + 24, y + 27, 16, 12, 3, P_GREEN);
}
static void ic_web(int x, int y)
{
    card_frame(x + 2, y + 4, 36, 32, P_WIN, P_ACC);
    R(x + 2, y + 4, 36, 8, P_ACC);
    R(x + 6, y + 7, 3, 3, P_WIN); R(x + 11, y + 7, 3, 3, P_WIN);
    R(x + 10, y + 22, 20, 2, P_ACC);              /* a tiny globe */
    R(x + 19, y + 15, 2, 19, P_ACC);
    R(x + 13, y + 16, 14, 2, P_ACC); R(x + 13, y + 30, 14, 2, P_ACC);
    R(x + 12, y + 17, 2, 14, P_ACC); R(x + 26, y + 17, 2, 14, P_ACC);
}
static void ic_apps(int x, int y)
{
    tile(x + 4, y + 4, 14, 14, 4, P_ACC);    tile(x + 22, y + 4, 14, 14, 4, P_GREEN);
    tile(x + 4, y + 22, 14, 14, 4, P_ORANGE); tile(x + 22, y + 22, 14, 14, 4, P_PURPLE);
}
static void ic_installer(int x, int y)
{
    /* Package card with a green download arrow and an open installation tray. */
    card_frame(x + 3, y + 3, 34, 34, P_WIN, P_BORDER);
    R(x + 7, y + 7, 26, 8, P_TASK);
    R(x + 11, y + 10, 3, 2, P_GREEN); R(x + 16, y + 10, 3, 2, P_GREEN);
    R(x + 18, y + 15, 4, 11, P_GREEN);
    R(x + 14, y + 21, 12, 4, P_GREEN); R(x + 16, y + 25, 8, 3, P_GREEN);
    R(x + 8, y + 28, 4, 5, P_ACCD); R(x + 28, y + 28, 4, 5, P_ACCD);
    R(x + 8, y + 31, 24, 4, P_ACCD);
}
static void ic_store(int x, int y)
{
    card_frame(x+3,y+7,34,29,P_WIN,P_ACC);
    R(x+3,y+7,34,8,P_ACC); R(x+9,y+4,22,4,P_ACCD);
    R(x+10,y+19,7,7,P_ACC); R(x+22,y+19,7,7,P_CYAN);
}
static void ic_mines(int x, int y)
{
    card_frame(x+3,y+3,34,34,P_ACCS,P_ACC);
    for(int j=0;j<3;j++) for(int i=0;i<3;i++) R(x+7+i*9,y+7+j*9,7,7,(i==1&&j==1)?P_RED:P_WIN);
}
static void ic_city(int x, int y)
{
    /* TinyTown: a skyline, deliberately unlike the generic Programs grid. */
    card_frame(x + 2, y + 3, 36, 34, P_CYAN, P_ACCD);
    R(x + 3, y + 28, 34, 8, P_GREEN);
    R(x + 5, y + 17, 8, 14, P_ACCD);
    R(x + 14, y + 9, 11, 22, P_ACC);
    R(x + 26, y + 14, 8, 17, P_PURPLE);
    R(x + 18, y + 5, 3, 5, P_ACCD);
    for (int wy = 0; wy < 3; wy++) {
        R(x + 7, y + 20 + wy * 4, 2, 2, P_ORANGEL);
        R(x + 17, y + 13 + wy * 5, 2, 2, P_WHITE);
        R(x + 22, y + 13 + wy * 5, 2, 2, P_WHITE);
        R(x + 28, y + 18 + wy * 4, 2, 2, P_ORANGEL);
    }
    R(x + 17, y + 26, 4, 5, P_TASK);
}
static void ic_file(int x, int y, int c)
{
    R(x, y, 12, 14, c);
    R(x + 8, y, 4, 4, P_WIN);
    R(x + 2, y + 6, 8, 2, P_WIN);
    R(x + 2, y + 10, 8, 2, P_WIN);
}

/* ---- programs ---- */

static int hidden_prog(const char *n)
{
    /* Infrastructure programs stay available to the loader without becoming
       launchable desktop icons. The installer is opened with a selected PKI. */
    return seq(n, "menu.pico") || seq(n, "classic.pico") ||
           seq(n, "web.pico") || seq(n, "hello.pico") ||
           seq(n, "installer.pico");
}

static void display_name(const char *file, char *out)
{
    int i = 0;
    while (file[i] && file[i] != '.' && i < 18) { out[i] = file[i]; i++; }
    out[i] = 0;
    int pk = product_kind(file);
    if (pk) { scpy(out, product_title(pk)); return; }
    if (seq(file, "gl3d.pico")) { scpy(out, "3D Studio"); return; }
    if (seq(file, "drive.pico")) { scpy(out, "Pico Drive"); return; }
    if (seq(file, "files.pico")) { scpy(out, "File Explorer"); return; }
    if (seq(file, "note.pico")) { scpy(out, "Notepad"); return; }
    if (out[0] >= 'a' && out[0] <= 'z') out[0] = (char)(out[0] - 32);
}

static int program_entry(int raw, char name[32], u32 *size)
{
    /* api v23 adds a 32-byte route; the old 16-byte ABI is untouched. */
    if (api->version >= 23 && api->programs_full)
        return api->programs_full(raw, name, size);
    return api->programs(raw, name, size);
}

static void load_programs(void)
{
    char n[32]; u32 sz; int raw = 0;
    nprog = 0;
    while (nprog < 48 && program_entry(raw, n, &sz)) {
        raw++;
        if (hidden_prog(n)) continue;
        scpy(prog[nprog], n);
        nprog++;
    }
}

static void filter_programs(void)
{
    nshown = 0;
    for (int i = 0; i < nprog; i++) {
        char d[20];
        display_name(prog[i], d);
        if (contains(d, query)) shown[nshown++] = i;
    }
    if (start_sel >= nshown) start_sel = nshown - 1;
    if (start_sel < 0) start_sel = 0;
}

static int prog_colour(int i)
{
    static const int pc[6] = { P_ACC, P_GREEN, P_ORANGE, P_PURPLE, P_CYAN, P_RED };
    int h = 0;
    for (const char *s = prog[i]; *s; s++) h = h * 31 + *s;
    if (h < 0) h = -h;
    return pc[h % 6];
}

/* ---- geometry shared by painting, hit testing and damage ---- */

static int tb_y(void) { return H - TB_H; }

/* ---- the start panel: a centred sheet of frosted glass with a grid of programs ---- */
#define SM_CELL_W 96
#define SM_CELL_H 94
#define SM_TOP    106        /* search bar and the section title */
#define SM_FOOT   68         /* user and power */
static int sm_w(void) { int w = W - 32; return w > 672 ? 672 : (w < 336 ? 336 : w); }
static int sm_cols(void) { int c = (sm_w() - 32) / SM_CELL_W; return c < 3 ? 3 : (c > 6 ? 6 : c); }
static int sm_hmax(void) { int h = H - TB_H - 24; return h > 640 ? 640 : h; }
static int sm_h(void)
{
    int cols = sm_cols(), rows = (nshown + cols - 1) / cols;
    if (rows < 2) rows = 2;
    int h = SM_TOP + SM_FOOT + rows * SM_CELL_H + 6;
    return h > sm_hmax() ? sm_hmax() : h;
}
static int sm_x(void) { return (W - sm_w()) / 2; }
/* start menu slide-up animation (about 160 ms, ease-out) */
#define SM_ANIM_MS 130
static int sm_anim;
static unsigned sm_t0;
static int sm_dy(void)
{
    if (!sm_anim) return 0;
    unsigned dt = api->ms() - sm_t0;
    if (dt >= SM_ANIM_MS) return 0;
    int q = 256 - (int)(dt * 256u / SM_ANIM_MS);
    return q * q / 256 * 26 / 256;               /* 26 px -> 0, ease-out */
}
static int sm_y(void) { return H - TB_H - sm_h() - 4 + sm_dy(); }
static int sm_rows(void) { int r = (sm_h() - SM_TOP - SM_FOOT) / SM_CELL_H; return r < 1 ? 1 : r; }
static int sm_first(void) { int r = sm_rows(), sr = start_sel / sm_cols(); return sr >= r ? sr - r + 1 : 0; }   /* first visible ROW */
static int sm_cell_x(int c) { return sm_x() + (sm_w() - sm_cols() * SM_CELL_W) / 2 + c * SM_CELL_W; }
static int sm_cell_y(int r) { return sm_y() + SM_TOP + r * SM_CELL_H; }

/* Keep the original desktop shortcuts visible and paginate installed icons.
 * The right-hand column is reserved for the clock and page controls. */
static int icon_page_size(void)
{
    int rows = (H - TB_H - 14) / 88;
    if (rows < 1) rows = 1;
    int cols = (W - 190 - 76 - 22) / 92 + 1;
    if (cols < 1) cols = 1;
    int slots = rows * cols - BASE_ICON;
    return slots > 0 ? slots : 1;
}
static int icon_pages(void)
{
    int n = icon_count - BASE_ICON, size = icon_page_size();
    return n > 0 ? (n + size - 1) / size : 1;
}
static int icon_visible(int i)
{
    return i < BASE_ICON || (i >= BASE_ICON + icon_page * icon_page_size() &&
           i < BASE_ICON + (icon_page + 1) * icon_page_size());
}
static void icon_page_step(int delta)
{
    int p = icon_page + delta;
    if (p < 0 || p >= icon_pages()) return;
    icon_page = p; desk_sel = -1; hover = -1; damage_all();
}
static void icon_pos(int i, int *x, int *y)
{
    if (icon_x[i] == 0 && icon_y[i] == 0) {
        int rows = (H - TB_H - 14) / 88;
        if (rows < 1) rows = 1;
        *x = 22 + (i / rows) * 92; *y = 14 + (i % rows) * 88;
    } else {
        *x = icon_x[i]; *y = icon_y[i];
    }
}
static char icon_extra[NICON - BASE_ICON][32];
static char icon_prog[NICON][32];
static const char *icon_name[NICON] = {
    "This PC", "Files", "USB", "Terminal", "Programs", "Network", "Browser", "Store"
};

/* ---- text files on the desktop ----
 * "New text file" and any root-level *.txt show up as a Note icon; double
 * click opens it in the Note editor (note.pico), which edits and saves it. */
#define TXT_SLOTS 6                       /* icon slots kept free for text files */
static char icon_txt[NICON];
static int txt_lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static int txt_ieq(const char *a, const char *b)
{
    while (*a && *b) { if (txt_lower((unsigned char)*a) != txt_lower((unsigned char)*b)) return 0; a++; b++; }
    return *a == *b;
}
static int txt_owned(const char *n);        /* menu_users.h: whose desktop file is it */
static int txt_pfx_len(const char *n);
static const char *u_txt_prefix(void);
static int txt_desktop_file(const char *n)
{
    int l = slen(n);
    if (l < 5 || l >= 32 || n[0] == '.') return 0;
    if (!txt_ieq(n + l - 4, ".txt")) return 0;
    for (int i = 0; i < l; i++) if (n[i] == '/' || n[i] == 0x5C) return 0;     /* root files only ('/' and backslash) */
    static const char *const sys[] = { "cpuinfo.txt", "gpuinfo.txt", "motd.txt", "display.txt", "readme.txt", 0 };
    for (int i = 0; sys[i]; i++) if (txt_ieq(n, sys[i])) return 0;
    return txt_owned(n);
}
static u32 txt_sig(void)                  /* changes whenever a desktop text file appears/disappears */
{
    char n[40]; u32 h = 5381;
    for (int i = 0; i < 512 && api->fs_name(i, n, sizeof n); i++) {
        if (!txt_desktop_file(n)) continue;
        for (const char *q = n; *q; q++) h = h * 33 + (unsigned char)*q;
        h = h * 33 + 1;
    }
    return h;
}

static void load_icons(void)
{
    for (int i = 0; i < NICON; i++) icon_txt[i] = 0;
    icon_count = BASE_ICON;
    for (int i = BASE_ICON; i < NICON; i++) {
        icon_name[i] = 0;
        icon_prog[i][0] = 0;
        icon_extra[i - BASE_ICON][0] = 0;
    }
    char name[32], marker[32], proof[4];
    u32 size;
    for (int raw = 0; icon_count < NICON - TXT_SLOTS && program_entry(raw, name, &size); raw++) {
        if (hidden_prog(name)) continue;
        int n = slen(name);
        if (n < 6 || n >= 32 || !seq(name + n - 5, ".pico")) continue;
        scpy(marker, name);
        scpy(marker + n - 5, ".icon");
        if (api->fs_read(marker, proof, sizeof proof) != 4) continue;
        if (!(proof[0] == 'P' && proof[1] == 'K' && proof[2] == 'I' && proof[3] == '1')) continue;
        int slot = icon_count++;
        display_name(name, icon_extra[slot - BASE_ICON]);
        icon_name[slot] = icon_extra[slot - BASE_ICON];
        scpy(icon_prog[slot], name);
    }
    char fn[40];
    for (int i = 0; icon_count < NICON && i < 512 && api->fs_name(i, fn, sizeof fn); i++) {
        if (!txt_desktop_file(fn)) continue;
        int slot = icon_count++;
        scpy(icon_prog[slot], fn);
        scpy(icon_extra[slot - BASE_ICON], fn + txt_pfx_len(fn));     /* label without the owner prefix */
        icon_extra[slot - BASE_ICON][slen(icon_extra[slot - BASE_ICON]) - 4] = 0;   /* ... and without ".txt" */
        icon_name[slot] = icon_extra[slot - BASE_ICON];
        icon_txt[slot] = 1;
    }
    if (icon_page >= icon_pages()) icon_page = icon_pages() - 1;
}

/* ---- the floating dock and the status pill ---- */
#define DK_BTN 46
#define DK_GAP 6
#define DK_PAD 10
#define DK_H   56
#define DK_PIN 4
#define TRAY_W 240
#define TRAY_H 44
static const int dock_pin_icon[DK_PIN] = { 1, 6, 3, 7 };       /* desktop icons: Files, Browser, Terminal, Store */
static int tray_x(void) { return W - 14 - TRAY_W; }
static int tray_y(void) { return H - 10 - DK_H + (DK_H - TRAY_H) / 2; }
static int dock_w(void)
{
    int n = 2 + DK_PIN + nord;
    return 2 * DK_PAD + n * DK_BTN + (n - 1) * DK_GAP + 12 + (nord ? 12 : 0);
}
static int dock_x(void)
{
    int x = (W - dock_w()) / 2;
    int lim = tray_x() - 12 - dock_w();
    if (x > lim) x = lim;
    return x < 8 ? 8 : x;
}
static int dock_y(void) { return H - 10 - DK_H; }
/* x of dock slot s: 0 start, 1 search, 2.. pinned programs, then the open windows */
static int dock_slot_x(int slot)
{
    int x = dock_x() + DK_PAD;
    for (int i = 0; i < slot; i++) {
        x += DK_BTN + DK_GAP;
        if (i == 1) x += 12;
        if (i == 1 + DK_PIN && nord) x += 12;
    }
    return x;
}
static int task_btn_w(void) { return DK_BTN; }
static int task_btn_x(int id)
{
    for (int i = 0; i < nord; i++) if (order[i] == id) return dock_slot_x(2 + DK_PIN + i);
    return -1;
}

/* the rectangle a hover highlight occupies, so only it is repainted */
static int users_hover_rect(int id, int *x, int *y, int *w, int *h);
static int hover_rect(int id, int *x, int *y, int *w, int *h)
{
    if (id >= 2000 && id < 2100) return users_hover_rect(id, x, y, w, h);
    if (id >= 3000) { damage_all(); return 0; }
    int sx = sm_x(), sw = sm_w(), by = sm_y() + sm_h() - SM_FOOT;
    if (id == 100) { *x = dock_slot_x(0) - 4; *y = dock_y(); *w = DK_BTN + 8; *h = DK_H; return 1; }
    if (id == 110) { *x = dock_slot_x(1) - 4; *y = dock_y(); *w = DK_BTN + 8; *h = DK_H; return 1; }
    if (id >= 700 && id < 700 + DK_PIN) { *x = dock_slot_x(2 + id - 700) - 4; *y = dock_y(); *w = DK_BTN + 8; *h = DK_H; return 1; }
    if (id >= 200 && id < 300) {
        int bx = task_btn_x(id - 200);
        if (bx < 0) return 0;
        *x = bx - 4; *y = dock_y(); *w = DK_BTN + 8; *h = DK_H; return 1;
    }
    if (id >= 300 && id < 399) {
        int cols = sm_cols(), k = id - 300, r = k / cols - sm_first();
        if (r < 0 || r >= sm_rows()) return 0;
        *x = sm_cell_x(k % cols); *y = sm_cell_y(r); *w = SM_CELL_W; *h = SM_CELL_H; return 1;
    }
    if (id == 420) { *x = sx + 16; *y = by + 8; *w = 220; *h = 52; return 1; }
    if (id == 400) { *x = sx + sw - 64; *y = by + 12; *w = 44; *h = 44; return 1; }
    if (id >= 410 && id <= 414) {
        /* The power menu has FIVE rows (Lock, Sign out, Shut down, Restart,
         * Terminal) and a soft shadow. The old rectangle only covered three
         * rows, so the blue highlight of the lower rows stayed behind when
         * the mouse left. Repaint the whole panel plus its shadow. */
        int pw = 180, ph = 5 * 40 + 14;
        int px = sx + sw - pw - 16, py = by - ph - 4;
        *x = px - 28; *y = py - 20; *w = pw + 56; *h = ph + 56; return 1;
    }
    if (id >= 500 && id < 500 + icon_count) {
        int ix, iy;
        icon_pos(id - 500, &ix, &iy);
        *x = ix - 8; *y = iy - 8; *w = 80; *h = 84; return 1;
    }
    if (id >= 1200 && id < 1208 && context_open) {
        /* The complete old and new context rows must be repainted.  Without
         * this case only the little cursor rectangle changed, leaving blue
         * hover trails across the otherwise white menu. */
        int px = context_x, py = context_y, pw = 190;
        if (px + pw > W) px = W - pw - 4;
        if (py + 250 > H - TB_H) py = H - TB_H - 250 - 4;
        *x = px + 5; *y = py + 5 + (id - 1200) * 30;
        *w = pw - 10; *h = 28; return 1;
    }
    if (id >= 1000 && id < 1100) {
        win_t *wn = &wins[id - 1000];
        *x = wn->x + wn->w - 30; *y = wn->y; *w = 30; *h = TITLE_H; return 1;
    }
    if (id >= 1100 && id < 1200) {
        win_t *wn = &wins[id - 1100];
        *x = wn->x + wn->w - 90; *y = wn->y; *w = 30; *h = TITLE_H; return 1;
    }
    if (id >= 1300 && id < 1400) {
        win_t *wn = &wins[id - 1300];
        *x = wn->x + wn->w - 60; *y = wn->y; *w = 30; *h = TITLE_H; return 1;
    }
    if (id >= 1400 && id < 1404) {
        int nw = win_find(W_NET), bw, bh;
        if (nw < 0) return 0;
        net_btn_rect(&wins[nw], id - 1400, x, y, &bw, &bh);
        *w = bw + 2; *h = bh + 2;
        return 1;
    }
    if (id == 1450) { *x = tray_x() + 48; *y = tray_y() - 2; *w = 42; *h = TRAY_H + 4; return 1; }
    if (id == 1451) { *x = tray_x() + 6; *y = tray_y() - 2; *w = 42; *h = TRAY_H + 4; return 1; }
    if (id == 1650 || id == 1651 || id == 1656 || (id >= 1700 && id < 1716)) {
        int nw = win_find(W_SETTINGS); if (nw < 0) return 0;
        win_t *wn = &wins[nw];
        if (id == 1650) { settings_volume_rect(wn, x, y, w, h); *w += 2; *h += 8; *y -= 3; return 1; }
        if (id == 1651) {
            settings_volume_rect(wn, x, y, w, h);
            *x = wn->x + wn->w - 113; *y -= 8; *w = 94; *h = 30; return 1;
        }
        if (id == 1656) {
            settings_volume_rect(wn, x, y, w, h);
            *x = wn->x + 18; *y += 32; *w = 118; *h = 30; return 1;
        }
        int row = id - 1700 - wn->scroll;
        if (row < 0) return 0;
        *x = wn->x + 19; *y = wn->y + TITLE_H + settings_devices_y(wn) + row * 34;
        *w = wn->w - 38; *h = 30; return 1;
    }
    if (id >= 1652 && id <= 1655) {
        int px, py, pw, ph; audio_popup_rect(&px, &py, &pw, &ph);
        if (id == 1652) { audio_popup_slider_rect(x, y, w, h); *y -= 3; *h += 8; return 1; }
        if (id == 1653) { *x = px + 18; *y = py + 96; *w = 92; *h = 28; return 1; }
        if (id == 1654) { *x = px + 122; *y = py + 96; *w = 160; *h = 28; return 1; }
        *x = px; *y = py; *w = pw; *h = ph; return 1;
    }
    if (id >= 2000 && id < 2200) {
        int wx, wy, ww, wh;
        if (!wid_rect(id % 100, &wx, &wy, &ww, &wh)) return 0;
        *x = wx - 4; *y = wy - 4; *w = ww + 12; *h = wh + 12; return 1;
    }
    if (id >= 2200 && id <= 2290) {
        int nw = win_find(W_WIDGETS), bw, bh;
        if (nw < 0) return 0;
        if (id == 2290) wid_btn_rect(&wins[nw], NWID, 0, x, y, &bw, &bh);
        else wid_btn_rect(&wins[nw], (id - 2200) / 4, (id - 2200) % 4, x, y, &bw, &bh);
        *w = bw + 2; *h = bh + 2; return 1;
    }
    if (id >= 1630 && id <= 1633) {
        int nw = win_find(W_SETTINGS); if (nw < 0) return 0;
        win_t *wn = &wins[nw]; int third = (wn->w - 2 - 36 - 18) / 4;
        *x = wn->x + 19 + (id - 1630) * (third + 6) - 1; *y = wn->y + TITLE_H + 105;
        *w = third + 3; *h = 45; return 1;
    }
    if (id >= 2600 && id < 2800) {
        int nw = win_find(W_COLORS); if (nw < 0) return 0;
        *x = wins[nw].x; *y = wins[nw].y; *w = wins[nw].w; *h = wins[nw].h; return 1;
    }
    if (id >= 2400 && id < 2600) {
        int nw = win_find(W_DISPLAY); if (nw < 0) return 0;
        *x = wins[nw].x; *y = wins[nw].y; *w = wins[nw].w; *h = wins[nw].h; return 1;
    }
    if (id >= 2300 && id <= 2320) {
        int nw = win_find(W_TASK); if (nw < 0) return 0;
        *x = wins[nw].x; *y = wins[nw].y; *w = wins[nw].w; *h = wins[nw].h; return 1;
    }
    if (id == 1620 || id == 1621) {
        int nw = win_find(W_WALLPAPER), bw, bh;
        if (nw < 0) return 0;
        wall_button_rect(&wins[nw], id == 1620, x, y, &bw, &bh);
        *w = bw; *h = bh;
        return 1;
    }
    return 0;
}

static void damage_hover(int id)
{
    int x, y, w, h;
    if (hover_rect(id, &x, &y, &w, &h)) damage(x, y, w, h);
}
static void damage_start(void) { int y0 = H - TB_H - sm_hmax() - 30; damage(sm_x() - 24, y0, sm_w() + 48, H - y0); }
static void damage_task(void)  { damage(0, tb_y(), W, TB_H); }
static void damage_win(int id)
{
    win_t *x = &wins[id];
    /* ax_shadow() paints up to 14 px sideways and 7+14 px downwards around
     * a window; the old 1/8 px margin left a ghost of the shadow behind
     * after closing/moving a window. Cover the whole shadow. */
    damage(x->x - 18, x->y - 18, x->w + 36, x->h + 44);
}

/* ---- windows ---- */

static int win_find(int type)
{
    for (int i = 0; i < NWIN; i++) if (wins[i].open && wins[i].type == type) return i;
    return -1;
}

static void bring_front(int id)
{
    int old_front = nord ? order[nord - 1] : -1;
    int p = -1;
    for (int i = 0; i < nord; i++) if (order[i] == id) p = i;
    if (p < 0) return;
    for (int i = p; i < nord - 1; i++) order[i] = order[i + 1];
    order[nord - 1] = id;
    /* Focus is painted state, not just an order[] change.  Repaint the old
     * front window even when the newly focused window does not overlap its
     * title bar; otherwise a later hover-only rectangle reveals a mixture
     * of stale active and current inactive colours. */
    if (old_front >= 0 && old_front != id) {
        damage_win(old_front);
        damage_task();
    }
}

/* ---- smooth window animation ----
 * One short "zoom" overlay (about 170 ms, ease-out) when a window opens or
 * closes: a translucent glass frame grows into / shrinks away from the
 * window rectangle. It is painted as the last layer of paint_all() and
 * driven by zoom_tick() from the main loop, so it needs no extra buffers
 * and costs nothing while idle. */
/* ---- smooth animations ----
 * The real pixels of a window (or the start / context menu) are copied into a
 * snapshot and that snapshot is scaled, moved and faded over the desktop for
 * ~200 ms with an ease-out curve, instead of a flat ghost frame:
 *   0 open     the window grows from 92% while it fades in (content kept live)
 *   1 close    the window shrinks to 92% while it fades out
 *   2 minimise the window flies into its dock button
 *   3 restore  the window flies out of its dock button
 *   4 morph    maximise / restore size: old size slides into the new one
 *   5 menu     start / context menu slides in and fades in
 * The element being animated is hidden from the normal paint while the
 * snapshot plays, so nothing flashes. Needs one extra W*H*4 buffer. */
static void paint_scene(void);
static int zoom_pending_open;      /* a new window was just created: play the open animation */
static u32 *zs_pix, *zbg_pix;           /* snapshot of the animated thing / the desktop behind it */
static int zbg_ok, zbg_x, zbg_y, zbg_w, zbg_h;
static int zs_x, zs_y, zs_w, zs_h, zs_ok;
static int zhide = -1;              /* -1 none, >=0 window id, -2 start menu, -3 context menu */
static int xmap_[4096];
static struct { int on, kind, r, live, hide, bghide; int x, y, w, h, tx, ty, tw, th, cx, cy, cw, ch; unsigned t0, dur; } zoom;

static void zoom_damage(void)
{
    int x0 = zoom.x < zoom.tx ? zoom.x : zoom.tx, y0 = zoom.y < zoom.ty ? zoom.y : zoom.ty;
    int x1 = zoom.x + zoom.w > zoom.tx + zoom.tw ? zoom.x + zoom.w : zoom.tx + zoom.tw;
    int y1 = zoom.y + zoom.h > zoom.ty + zoom.th ? zoom.y + zoom.h : zoom.ty + zoom.th;
    if (zoom.kind == 5) { y0 -= 40; y1 += 40; x1 = zoom.x + zoom.w; x0 = zoom.x; y0 = zoom.y - 40; y1 = zoom.y + zoom.h + 40; }
    damage(x0 - 24, y0 - 24, x1 - x0 + 48, y1 - y0 + 48);
}

/* copy what the desktop looks like in this rectangle (no pointer, nothing hidden) into the snapshot */
static void zoom_capture(int x, int y, int w, int h)
{
    if (!zs_pix) zs_pix = (u32 *)api->malloc((size_t)W * (size_t)H * 4);
    if (!zs_pix) { zs_ok = 0; return; }
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > W) x1 = W;
    if (y1 > H) y1 = H;
    if (x1 <= x || y1 <= y) { zs_ok = 0; return; }
    int s0 = kx0, s1 = ky0, s2 = kx1, s3 = ky1, sh = zhide;
    zhide = -1;
    kx0 = x; ky0 = y; kx1 = x1; ky1 = y1;
    paint_scene();
    kx0 = s0; ky0 = s1; kx1 = s2; ky1 = s3; zhide = sh;
    for (int j = y; j < y1; j++) {
        const u32 *src = bb + (size_t)j * W + x;
        u32 *dst = zs_pix + (size_t)(j - y) * (x1 - x);
        for (int i = 0; i < x1 - x; i++) dst[i] = src[i];
    }
    zs_x = x; zs_y = y; zs_w = x1 - x; zs_h = y1 - y; zs_ok = 1;
}

static void zoom_capture_bg(int bghide)
{
    /* the desktop behind the animation, without the animated thing and without the pointer:
     * every animation frame then starts from this copy instead of repainting the whole scene */
    zbg_ok = 0;
    int x0 = zoom.x < zoom.tx ? zoom.x : zoom.tx, y0 = zoom.y < zoom.ty ? zoom.y : zoom.ty;
    int x1 = zoom.x + zoom.w > zoom.tx + zoom.tw ? zoom.x + zoom.w : zoom.tx + zoom.tw;
    int y1 = zoom.y + zoom.h > zoom.ty + zoom.th ? zoom.y + zoom.h : zoom.ty + zoom.th;
    if (zoom.kind == 5) { x0 = zoom.x; x1 = zoom.x + zoom.w; y0 = zoom.y - 40; y1 = zoom.y + zoom.h + 40; }
    x0 -= 24; y0 -= 24; x1 += 24; y1 += 24;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > W) x1 = W;
    if (y1 > H) y1 = H;
    if (x1 <= x0 || y1 <= y0) return;
    if (!zbg_pix) zbg_pix = (u32 *)api->malloc((size_t)W * (size_t)H * 4);
    if (!zbg_pix) return;
    int s0 = kx0, s1 = ky0, s2 = kx1, s3 = ky1, sh = zhide;
    zhide = bghide;
    kx0 = x0; ky0 = y0; kx1 = x1; ky1 = y1;
    paint_scene();
    kx0 = s0; ky0 = s1; kx1 = s2; ky1 = s3; zhide = sh;
    for (int j = y0; j < y1; j++) {
        const u32 *src = bb + (size_t)j * W + x0;
        u32 *dst = zbg_pix + (size_t)(j - y0) * (x1 - x0);
        for (int i = 0; i < x1 - x0; i++) dst[i] = src[i];
    }
    zbg_x = x0; zbg_y = y0; zbg_w = x1 - x0; zbg_h = y1 - y0; zbg_ok = 1;
}

static int zoom_bghide = -1;
static void zoom_begin(int kind, int hide, int live, int r, const int *from, const int *to, const int *cap, unsigned dur)
{
    if (zoom.on) { zhide = -1; zoom_damage(); }
    zbg_ok = 0;
    zoom.on = 1; zoom.kind = kind; zoom.hide = hide; zoom.live = live; zoom.r = r;
    zoom.bghide = zoom_bghide;
    zoom.x = from[0]; zoom.y = from[1]; zoom.w = from[2]; zoom.h = from[3];
    zoom.tx = to[0]; zoom.ty = to[1]; zoom.tw = to[2]; zoom.th = to[3];
    zoom.cx = cap[0]; zoom.cy = cap[1]; zoom.cw = cap[2]; zoom.ch = cap[3];
    zoom.t0 = api->ms(); zoom.dur = dur;
    if (live) zoom_capture(zoom.cx, zoom.cy, zoom.cw, zoom.ch);
    if (!zs_ok) { zoom.on = 0; return; }
    zoom_capture_bg(zoom.bghide);
    zhide = hide;
}

/* where a window's button sits in the dock (or bottom centre as a fallback) */
static void zoom_dock_rect(int id, int *r)
{
    int bx = task_btn_x(id);
    if (bx < 0) bx = W / 2 - DK_BTN / 2;
    r[0] = bx; r[1] = dock_y() + (DK_H - DK_BTN) / 2; r[2] = DK_BTN; r[3] = DK_BTN;
}

/* kind 0 open / 3 restore: call AFTER the window is visible; 1 close / 2 minimise: call BEFORE it goes */
static void zoom_win(int kind, int id)
{
    win_t *x = &wins[id];
    int rc[4] = { x->x, x->y, x->w, x->h }, dk[4];
    int r = x->max ? 0 : 12;
    zoom_dock_rect(id, dk);
    zoom_bghide = id;                       /* the window itself is never part of the background copy */
    if (kind == 0) zoom_begin(0, id, 1, r, rc, rc, rc, 210);
    else if (kind == 1) { zoom_capture(rc[0], rc[1], rc[2], rc[3]); zoom_begin(1, -1, 0, r, rc, rc, rc, 170); }
    else if (kind == 2) { zoom_capture(rc[0], rc[1], rc[2], rc[3]); zoom_begin(2, -1, 0, r, rc, dk, rc, 230); }
    else {   /* restore: the program surface already holds its picture, so one snapshot is enough
              * (re-painting a heavy window such as 3D on every animation frame was the lag) */
        zoom_capture(rc[0], rc[1], rc[2], rc[3]);
        zoom_begin(3, id, 0, r, dk, rc, rc, 230);
    }
}
/* maximise / restore size: snapshot the old look first, play it after the change */
static int zold[4];
static void zoom_morph_before(int id) { win_t *x = &wins[id]; zold[0] = x->x; zold[1] = x->y; zold[2] = x->w; zold[3] = x->h; zoom_capture(x->x, x->y, x->w, x->h); }
static void zoom_morph_after(int id)
{
    win_t *x = &wins[id]; int nw[4] = { x->x, x->y, x->w, x->h };
    zoom_bghide = -1;
    zoom_begin(4, -1, 0, 12, zold, nw, nw, 230);
}
/* start / context menu: slide in `dy` pixels while fading in */
static void zoom_menu(int hide, int x, int y, int w, int h, int r, int dy)
{
    int rc[4] = { x, y, w, h }, to[4] = { dy, 0, w, h };
    zoom_capture(x, y, w, h);
    zoom_bghide = hide;
    zoom_begin(5, hide, 0, r, rc, to, rc, 160);
}

static int zoom_p(void)                    /* 0..256, ease-out cubic */
{
    unsigned dt = api->ms() - zoom.t0;
    if (dt >= zoom.dur) return 256;
    int t = (int)(dt * 256u / zoom.dur), u = 256 - t;
    return 256 - u * u / 256 * u / 256;
}

static void zoom_tick(void)
{
    if (!zoom.on) return;
    int p = zoom_p();
    if (zoom.live && p < 256) {                  /* a brand-new program is still drawing its first frames */
        static unsigned last_cap;
        unsigned nowc = api->ms();
        if (nowc - last_cap >= 70) { last_cap = nowc; zoom_capture(zoom.cx, zoom.cy, zoom.cw, zoom.ch); }
    }
    zoom_damage();
    if (p >= 256) { zoom.on = 0; zbg_ok = 0; zhide = -1; zoom_damage(); }       /* final clean frame */
}

static int isqrt_(int v) { int r = 0; while ((r + 1) * (r + 1) <= v) r++; return r; }

__attribute__((optimize("O2"))) static void draw_snap(int dx, int dy, int dw, int dh, int a, int r)
{
    if (dw < 4 || dh < 4 || dw > 4096 || a <= 0) return;
    int cx0 = dx > kx0 ? dx : kx0, cx1 = dx + dw < kx1 ? dx + dw : kx1;
    int cy0 = dy > ky0 ? dy : ky0, cy1 = dy + dh < ky1 ? dy + dh : ky1;
    if (cx1 <= cx0 || cy1 <= cy0) return;
    for (int i = cx0; i < cx1; i++) xmap_[i - cx0] = (i - dx) * zs_w / dw;
    if (r > dw / 2) r = dw / 2;
    if (r > dh / 2) r = dh / 2;
    for (int y = cy0; y < cy1; y++) {
        const u32 *src = zs_pix + (size_t)((y - dy) * zs_h / dh) * zs_w;
        u32 *dst = bb + (size_t)y * W;
        int k = y - dy, k2 = dy + dh - 1 - y, m = k < k2 ? k : k2, inset = 0;
        if (r > 0 && m < r) { int t = 2 * (r - m) - 1, v = 4 * r * r - t * t; inset = r - isqrt_(v < 0 ? 0 : v) / 2; }
        int xa = dx + inset > cx0 ? dx + inset : cx0, xb = dx + dw - inset < cx1 ? dx + dw - inset : cx1;
        if (a >= 256) { for (int x = xa; x < xb; x++) dst[x] = src[xmap_[x - cx0]]; continue; }
        for (int x = xa; x < xb; x++) {
            u32 sc = src[xmap_[x - cx0]], d = dst[x];
            u32 rb = d & 0xFF00FF, g = d & 0x00FF00;
            rb += (((sc & 0xFF00FF) - rb) * (u32)a) >> 8;
            g  += (((sc & 0x00FF00) - g) * (u32)a) >> 8;
            dst[x] = (rb & 0xFF00FF) | (g & 0x00FF00);
        }
    }
}

static void paint_zoom(void)
{
    if (!zoom.on || !zs_ok) return;
    int p = zoom_p();
    if (p >= 256) return;
    int x, y, w, h, a;
    switch (zoom.kind) {
    case 0: { int sc = 236 + 20 * p / 256; w = zoom.w * sc / 256; h = zoom.h * sc / 256;
              x = zoom.x + (zoom.w - w) / 2; y = zoom.y + (zoom.h - h) / 2; a = p; break; }
    case 1: { int sc = 256 - 20 * p / 256; w = zoom.w * sc / 256; h = zoom.h * sc / 256;
              x = zoom.x + (zoom.w - w) / 2; y = zoom.y + (zoom.h - h) / 2; a = 256 - p; break; }
    case 5: x = zoom.x; y = zoom.y + zoom.tx * (256 - p) / 256; w = zoom.w; h = zoom.h; a = p; break;
    default:
        x = zoom.x + (zoom.tx - zoom.x) * p / 256; y = zoom.y + (zoom.ty - zoom.y) * p / 256;
        w = zoom.w + (zoom.tw - zoom.w) * p / 256; h = zoom.h + (zoom.th - zoom.h) * p / 256;
        a = zoom.kind == 2 ? 256 - 190 * p / 256 : zoom.kind == 3 ? 66 + 190 * p / 256 : 256 - p;
    }
    draw_snap(x, y, w, h, a, zoom.r);
}

static void win_close(int id)
{
    if (wins[id].open && !wins[id].min) zoom_win(1, id);
    damage_win(id);
    if (wins[id].type == W_WALLPAPER && wall_theme != wall_before)
        apply_wall_theme(wall_before);                       /* close = cancel preview */
    if (wins[id].type == W_WIDGETS) damage_all();           /* drop the edit outlines */
    if (wins[id].type == W_APP) api->win_close(wins[id].sid);   /* stops the program */
    wins[id].open = 0;
    int p = 0;
    for (int i = 0; i < nord; i++) if (order[i] != id) order[p++] = order[i];
    nord = p;
    damage_task();
}

static int win_open(int type, int w, int h, const char *file)
{
    /* A newly created window is appended before bring_front() runs, so keep
     * the actual previous front window here as well.  Otherwise opening a
     * second window leaves the first title bar painted active. */
    int previous_front = nord ? order[nord - 1] : -1;
    int id = (type == W_NOTE) ? -1 : win_find(type);
    if (id < 0) {
        for (int i = 0; i < NWIN; i++) if (!wins[i].open) { id = i; break; }
        if (id < 0) { id = order[0]; damage_win(id); }
        else order[nord++] = id;
        win_t *x = &wins[id];
        x->type = type; x->open = 1; x->min = 0; x->max = 0;
        if (w > W - 40) w = W - 40;
        if (h > H - TB_H - 30) h = H - TB_H - 30;
        x->w = w; x->h = h;
        int n = nord - 1;
        x->x = 130 + n * 34; x->y = 30 + n * 30;
        if (x->x + w > W) x->x = W - w - 10;
        if (x->y + h > H - TB_H) x->y = H - TB_H - h - 6;
        if (x->x < 4) x->x = 4;
        if (x->y < 4) x->y = 4;
        x->scroll = 0; x->sel = 0;
        x->file[0] = 0;
        zoom_pending_open = 1;
    }
    wins[id].min = 0;
    if (file) scpy(wins[id].file, file);
    bring_front(id);
    if (previous_front >= 0 && previous_front != id) {
        damage_win(previous_front);
        damage_task();
    }
    if (start_open || power_open) { start_open = power_open = 0; damage_start(); }
    damage_win(id);
    damage_task();
    if (zoom_pending_open) { zoom_pending_open = 0; zoom_win(0, id); }
    return id;
}

static void win_max(int id)
{
    win_t *x = &wins[id];
    zoom_morph_before(id);
    damage_win(id);
    if (!x->max) {
        x->ox = x->x; x->oy = x->y; x->ow = x->w; x->oh = x->h;
        x->x = 0; x->y = 0; x->w = W; x->h = H - TB_H;
        x->max = 1;
    } else {
        x->x = x->ox; x->y = x->oy; x->w = x->ow; x->h = x->oh;
        x->max = 0;
    }
    x->min = 0;
    if (x->type == W_APP && x->responsive) app_resize(x);
    bring_front(id);
    zoom_morph_after(id);
    damage_win(id);
    damage_all();
    damage_task();
}

/* An installed program may ship "<name>.resize" (any content) to ask for a
 * genuinely resizable window, so no program name is built in here. */
static int resize_marker(const char *file)
{
    char m[40]; int i = 0;
    while (file[i] && file[i] != '.' && i < 24) { m[i] = file[i]; i++; }
    m[i] = 0;
    scat(m, ".resize");
    char b[4];
    return api->fs_read(m, b, sizeof b) >= 0;
}

/* Start a program inside a window of its own. Returns the window id. */
static int app_open_arg(const char *file, const char *arg)
{
    int id = -1;
    for (int i = 0; i < NWIN; i++) if (!wins[i].open) { id = i; break; }
    if (id < 0) return -1;

    int sw = 640, sh = 480;
    if (sw > W - 40) sw = W - 40;
    if (sh > H - TB_H - TITLE_H - 24) sh = H - TB_H - TITLE_H - 24;
    if (seq(file, "files.pico")) {                    /* the file manager too */
        sw = 860; sh = 560;
        if (sw > W - 40) sw = W - 40;
        if (sh > H - TB_H - TITLE_H - 24) sh = H - TB_H - TITLE_H - 24;
    }
    if (seq(file, "winlite.pico")) {                  /* Windows programs: installers are ~500x390 dialog units */
        sw = 800; sh = 600;
        if (sw > W - 40) sw = W - 40;
        if (sh > H - TB_H - TITLE_H - 24) sh = H - TB_H - TITLE_H - 24;
    }
    if (contains(file, "browser")) {                 /* a browser wants room */
        sw = 900; sh = 640;
        if (sw > W - 40) sw = W - 40;
        if (sh > H - TB_H - TITLE_H - 24) sh = H - TB_H - TITLE_H - 24;
    }
    sw &= ~7; sh &= ~15;
    int sid;
    int responsive = api->version >= 28 && api->win_spawn_resizable && api->win_info_stride && api->win_resize &&
                     (seq(file, "note.pico") || seq(file, "browser.pico") || seq(file, "files.pico") ||
                      seq(file, "gl3d.pico") || seq(file, "drive.pico") ||
                      seq(file, "stars.pico") || seq(file, "pong.pico") || seq(file, "installer.pico") || seq(file, "store.pico") || seq(file, "mines.pico") || seq(file, "slides.pico") || seq(file, "recipes.pico") || seq(file, "flight.pico") || seq(file, "clock.pico") || seq(file, "cards.pico") || seq(file, "calendar.pico") || seq(file, "sheet.pico") || seq(file, "pinball.pico") || seq(file, "weather.pico") || seq(file, "music.pico") || seq(file, "photos.pico") || seq(file, "dungeon.pico") || seq(file, "bowling.pico") || seq(file, "tower.pico") || seq(file, "builder.pico") || seq(file, "deepsea.pico") || seq(file, "farm.pico") || seq(file, "delivery.pico") || seq(file, "translate.pico") || seq(file, "rider.pico") || resize_marker(file));
    char *args[2]; args[0] = (char *)file; args[1] = (char *)arg;
    if (responsive) {
        int maxw = W < 2048 ? W : 2048, maxh = H < 1536 ? H : 1536;
        sid = api->win_spawn_resizable(file, arg ? 2 : 0, arg ? args : 0, sw, sh, maxw, maxh);
    } else if (arg) {
        if (api->version < 25 || !api->win_spawn_args) return -2;
        sid = api->win_spawn_args(file, 2, args, sw, sh);
    } else sid = api->win_spawn(file, sw, sh);
    if (sid < 0) return -2;

    win_t *x = &wins[id];
    for (unsigned i = 0; i < sizeof *x; i++) ((u8 *)x)[i] = 0;
    scpy(x->file, file);
    order[nord++] = id;
    x->type = W_APP; x->open = 1; x->sid = sid; x->responsive = responsive;
    x->w = sw + 2; x->h = sh + TITLE_H + 1;
    int n = nord - 1;
    x->x = 60 + (n % 6) * 34; x->y = 16 + (n % 6) * 28;
    if (x->x + x->w > W) x->x = W - x->w;
    if (x->y + x->h > H - TB_H) x->y = H - TB_H - x->h;
    if (x->x < 0) x->x = 0;
    if (x->y < 0) x->y = 0;
    display_name(file, x->file);
    start_open = power_open = 0;
    bring_front(id);
    damage_all();
    return id;
}

static int app_open(const char *file) { return app_open_arg(file, 0); }

static const char *win_title(win_t *x)
{
    switch (x->type) {
    case W_FILES: return "Files";
    case W_SYS:   return "This PC";
    case W_USB:   return "USB Devices";
    case W_NOTE:  return x->file[0] ? x->file : "Viewer";
    case W_ABOUT: return "About PicoOS";
    case W_USERS: return "Accounts";
    case W_TASK: return "Task Manager";
    case W_SETTINGS: return "Desktop Settings";
    case W_WALLPAPER: return "Choose Wallpaper";
    case W_ERROR: return "Could not start app";
    case W_WIDGETS: return "Edit Desktop";
    case W_DISPLAY: return "Display";
    case W_COLORS: return "Colours";
    case W_CALC: return "Calculator";
    case W_APP:  return x->file;
    case W_NET:  return "Network";
    }
    return "";
}

/* ---- which Aurora icon belongs to what ---- */

static int prog_icon_kind(const char *f)
{
    if (contains(f, "calc")) return AX_CALC;
    if (contains(f, "taskmgr")) return AX_TASK;
    if (contains(f, "note")) return AX_NOTE;
    if (contains(f, "draw")) return AX_DRAW;
    if (contains(f, "drive")) return AX_DRIVE;
    if (contains(f, "file")) return AX_FOLDER;
    if (contains(f, "gl3d") || contains(f, "3d")) return AX_CUBE;
    if (contains(f, "make")) return AX_MAKE;
    if (contains(f, "netinfo")) return AX_INFO;
    if (seq(f, "cc.pico") || seq(f, "Cc")) return AX_CODE;
    if (contains(f, "store")) return AX_STORE;
    if (contains(f, "browser")) return AX_BROWSER;
    if (contains(f, "primes")) return AX_CALC;
    if (contains(f, "pong") || contains(f, "snake") || contains(f, "tetris") || contains(f, "stars") ||
        contains(f, "primes") || contains(f, "mines") || contains(f, "tiny")) return AX_GAME;
    if (contains(f, "installer")) return AX_APPS;
    return AX_NONE;
}

/* any program, any size: its own glyph, a product picture, or a coloured letter */
static void prog_icon(const char *file, int x, int y, int sz)
{
    int pk = product_kind(file);
    if (pk) { product_icon(pk, x, y, sz, R, T); return; }
    int k = prog_icon_kind(file);
    if (k == AX_GAME) {                                   /* every game its own colour */
        static const int pick[6] = { 3, 4, 0, 2, 1, 5 };
        int hh = 0;
        for (const char *p = file; *p; p++) hh = hh * 31 + *p;
        ax_icon(k, x, y, sz, pick[(hh < 0 ? -hh : hh) % 6]);
        return;
    }
    if (k) { ax_icon(k, x, y, sz, -1); return; }
    char c = file[0];
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    int h = 0;
    for (const char *p = file; *p; p++) h = h * 31 + *p;
    ax_icon_letter(c, x, y, sz, h);
}

static int win_icon_kind(win_t *x)
{
    switch (x->type) {
    case W_FILES: return AX_FOLDER;   case W_SYS: return AX_PC;       case W_USB: return AX_USB;
    case W_NOTE: return AX_NOTE;      case W_ABOUT: return AX_INFO;   case W_USERS: return AX_USER;   case W_TASK: return AX_TASK;
    case W_SETTINGS: return AX_GEAR;  case W_CALC: return AX_CALC;    case W_NET: return AX_NET;
    case W_WALLPAPER: return AX_PHOTO; case W_ERROR: return AX_WARN;  case W_WIDGETS: return AX_CLOCK;
    case W_DISPLAY: return AX_PC;     case W_COLORS: return AX_DRAW;
    }
    return AX_NONE;
}

/* a window's icon: its program's, or the built-in window's own */
static void win_icon(win_t *x, int px, int py, int sz)
{
    int k = win_icon_kind(x);
    if (k) ax_icon(k, px, py, sz, -1);
    else prog_icon(x->file, px, py, sz);
}

/* "File Explorer" -> "File" / "Explorer": at most n characters a line, break at a space */
static void ax_split(const char *label, char *l1, char *l2, int n)
{
    int a = 0, q = 0;
    while (label[a] && a < n) { l1[a] = label[a]; a++; }
    l1[a] = 0;
    if (label[a]) {
        int cut = a;
        while (cut > 0 && l1[cut - 1] != ' ') cut--;
        if (cut > 0) { a = cut; l1[cut - 1] = 0; }
        while (label[a] == ' ') a++;
        while (label[a] && q < n) l2[q++] = label[a++];
    }
    l2[q] = 0;
}

/* ---- window contents ---- */

static char note_buf[3072];
static int  note_len, note_lines;

static void note_load(win_t *x)
{
    int got = api->fs_read(x->file, note_buf, (int)sizeof(note_buf) - 1);
    if (got < 0) got = 0;
    note_buf[got] = 0;
    note_len = got;
    note_lines = 1;
    for (int i = 0; i < got; i++) if (note_buf[i] == '\n') note_lines++;
}

static int file_entry(int i, char name[32], u32 *size)
{
    char short_name[16];
    u32 ignored;
    if (!api->files(i, short_name, size ? size : &ignored)) return 0;
    if (api->fs_name) return api->fs_name(i, name, 32);
    scpy(name, short_name);
    return 1;
}

static int count_files(void)
{
    char n[32]; u32 s; int i = 0;
    while (file_entry(i, n, &s)) i++;
    return i;
}

static int pki_file_name(const char *n)
{
    int len = (int)slen(n);
    return len > 4 && seq(n + len - 4, ".pki");
}

static int image_file_name(const char *n)
{
    int len = (int)slen(n); if (len < 4) return 0;
    char ext[6]; int start = len >= 5 && n[len - 5] == '.' ? len - 4 : len - 3;
    int count = len - start; if (count > 5) return 0;
    for (int i = 0; i < count; i++) { char c = n[start + i]; if (c >= 'A' && c <= 'Z') c += 32; ext[i] = c; }
    ext[count] = 0;
    return seq(ext, "png") || seq(ext, "jpg") || seq(ext, "jpeg");
}

/* "Open with": an installed program registers a file type by shipping
 * "<ext>.open" containing its program name (e.g. "txt.open" holding
 * "note.pico").  Returns 1 when a handler took the file. */
static int open_with_handler(const char *n)
{
    int len = (int)slen(n), dot = -1;
    for (int i = len - 1; i > 0; i--) if (n[i] == '.') { dot = i; break; }
    if (dot < 0 || len - dot - 1 < 1 || len - dot - 1 > 8) return 0;
    char h[16]; int k = 0;
    for (int i = dot + 1; i < len; i++) { char c = n[i]; if (c >= 'A' && c <= 'Z') c += 32; h[k++] = c; }
    h[k] = 0;
    scat(h, ".open");
    char prog[32];
    int got = api->fs_read(h, prog, sizeof prog - 1);
    if (got <= 0) return 0;
    prog[got] = 0;
    for (int i = 0; i < got; i++) if (prog[i] == '\r' || prog[i] == '\n' || prog[i] == ' ') { prog[i] = 0; break; }
    if (!prog[0]) return 0;
    if (app_open_arg(prog, n) < 0) win_open(W_ERROR, 560, 220, prog);
    return 1;
}

static int open_image_file(const char *name)
{
    char arg[160]; arg[0] = 0; scat(arg, "file:"); scat(arg, name);
    return app_open_arg("browser.pico", arg);
}

static void fmt_size(u32 s, char *out)
{
    out[0] = 0;
    if (s >= 1024 * 1024) { num(out, (int)(s / (1024 * 1024))); scat(out, " MB"); }
    else if (s >= 1024)   { num(out, (int)(s / 1024)); scat(out, " KB"); }
    else                  { num(out, (int)s); scat(out, " B"); }
}

static void paint_files(win_t *x, int cx, int cy, int cw, int ch)
{
    R(cx, cy, cw, ch, P_BODY);
    for (int j = 0; j < 26; j++) R(cx, cy + j, cw, 1, g_hov[j * (GN - 1) / 25]);
    R(cx, cy + 25, cw, 1, P_BORDER);
    T(cx + 34, cy + 5, "Name", P_MUTED);
    T(cx + cw - 90, cy + 5, "Size", P_MUTED);
    int rows = (ch - 26) / 24;
    int total = count_files();
    if (x->scroll > total - rows) x->scroll = total - rows;
    if (x->scroll < 0) x->scroll = 0;
    if (x->sel >= total) x->sel = total - 1;
    if (x->sel < 0) x->sel = 0;
    for (int r = 0; r < rows; r++) {
        int idx = x->scroll + r;
        char n[32]; u32 s;
        if (!file_entry(idx, n, &s)) break;
        int ry = cy + 26 + r * 24;
        int sel = idx == x->sel;
        R(cx, ry, cw, 24, r & 1 ? P_ALT : P_BODY);
        if (sel) rr_g(cx + 4, ry + 1, cw - 14, 22, 6, g_acc, GN);
        ic_file(cx + 12, ry + 5, sel ? P_WIN : (pki_file_name(n) ? P_ACCD : P_ACC));
        if (pki_file_name(n)) {       /* a small package arrow, not an app grid */
            R(cx + 17, ry + 10, 2, 5, P_GREEN);
            R(cx + 15, ry + 13, 6, 2, P_GREEN);
            R(cx + 14, ry + 17, 8, 2, P_ACCD);
        }
        TW(cx + 34, ry + 4, cw - 140, n, sel ? P_WHITE : P_TEXT);
        char z[16]; fmt_size(s, z);
        T(cx + cw - 90, ry + 4, z, sel ? P_WHITE : P_MUTED);
    }
    if (total > rows) {                                     /* scrollbar */
        int bh = (ch - 26) * rows / total;
        if (bh < 16) bh = 16;
        int by = cy + 26 + (ch - 26 - bh) * x->scroll / (total - rows);
        R(cx + cw - 6, cy + 26, 5, ch - 26, P_ALT);
        R(cx + cw - 6, by, 5, bh, P_DIM);
    }
}

static void paint_note(win_t *x, int cx, int cy, int cw, int ch)
{
    R(cx, cy, cw, ch, P_WIN);
    note_load(x);
    int cols = (cw - 24) / 8;
    int rows = (ch - 12) / 16;
    if (cols > 100) cols = 100;
    int line = 0, col = 0;
    int maxs = note_lines - rows;
    if (maxs < 0) maxs = 0;
    if (x->scroll > maxs) x->scroll = maxs;
    if (x->scroll < 0) x->scroll = 0;
    char b[104];
    int bl = 0;
    for (int i = 0; i <= note_len; i++) {
        char c = note_buf[i];
        if (c == '\r') continue;
        if (c == '\n' || c == 0 || col >= cols) {
            b[bl] = 0;
            if (line >= x->scroll && line - x->scroll < rows)
                T(cx + 12, cy + 6 + (line - x->scroll) * 16, b, P_TEXT);
            line++; bl = 0; col = 0;
            if (c == 0) break;
            if (c == '\n') continue;
        }
        if (c < 32) c = ' ';
        b[bl++] = c; col++;
    }
}

static void bar(int x, int y, int w, int pct, int c)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    R(x, y, w, 10, P_ALT);
    R(x, y, w * pct / 100, 10, c);
}

static void paint_sys(win_t *x, int cx, int cy, int cw, int ch)
{
    (void)x;
    R(cx, cy, cw, ch, P_BODY);
    char s[96], cpu[128];
    int y = cy + 14;
    ic_pc(cx + 14, y);
    T(cx + 70, y + 2, "PicoOS Pro v2.2", P_TEXT);
    s[0] = 0; num(s, W); scat(s, "x"); num(s, H); scat(s, " screen");
    T(cx + 70, y + 22, s, P_MUTED);
    y += 64;

    if (api->version >= 34 && api->cpu_info) {
        /* the processor driver: name, cores + clocks, live GHz/heat, features */
        static char ci[400];
        api->cpu_info(ci, (int)sizeof ci);
        char *ln[5] = { ci, 0, 0, 0, 0 };
        for (int i = 0, k = 1; ci[i]; i++)
            if (ci[i] == '\n') { ci[i] = 0; if (k < 5 && ci[i + 1]) ln[k++] = ci + i + 1; }
        T(cx + 16, y, "Processor", P_DIM);
        TW(cx + 16, y + 18, cw - 32, ln[0][0] ? ln[0] : "unknown", P_TEXT);
        for (int k = 1; k < 5; k++) if (ln[k]) TW(cx + 16, y + 18 + 17 * k, cw - 32, ln[k], P_MUTED);
        y += 112;
    } else {
    int got = api->fs_read("cpuinfo.txt", cpu, 127);
    if (got < 0) got = 0;
    cpu[got] = 0;
    int e = 0;
    while (cpu[e] && cpu[e] != '\n') e++;
    cpu[e] = 0;
    T(cx + 16, y, "Processor", P_DIM);
    TW(cx + 16, y + 18, cw - 32, cpu[0] ? cpu : "unknown", P_TEXT);
    y += 52;
    }

    /* gpuinfo.txt (kernel gpu.c): card, how the picture is made, HDMI/DP sound */
    char gpu[260];
    int gg = api->fs_read("gpuinfo.txt", gpu, 259);
    if (gg > 0) {
        gpu[gg] = 0;
        char *ln[3] = { gpu, 0, 0 };
        for (int i = 0, k = 1; i < gg; i++)
            if (gpu[i] == '\n') { gpu[i] = 0; if (k < 3 && i + 1 < gg) ln[k++] = gpu + i + 1; }
        T(cx + 16, y, "Graphics", P_DIM);
        TW(cx + 16, y + 18, cw - 32, ln[0], P_TEXT);
        if (ln[1]) TW(cx + 16, y + 36, cw - 32, ln[1], P_MUTED);
        if (ln[2]) TW(cx + 16, y + 54, cw - 32, ln[2], P_MUTED);
        y += 80;
    }

    pico_mem_t m;
    api->meminfo(&m);
    T(cx + 16, y, "Memory", P_DIM);
    s[0] = 0; num(s, (int)(m.used / 1024)); scat(s, " KB of "); num(s, (int)(m.total / 1024)); scat(s, " KB used");
    T(cx + 16, y + 18, s, P_TEXT);
    int pct = m.total ? (int)(m.used / (m.total / 100 + 1)) : 0;
    bar(cx + 16, y + 42, cw - 32, pct, pct > 80 ? P_RED : P_ACC);
    y += 70;

    u32 sec = api->ms() / 1000;
    s[0] = 0;
    num(s, (int)(sec / 3600)); scat(s, "h "); num(s, (int)((sec / 60) % 60)); scat(s, "m ");
    num(s, (int)(sec % 60)); scat(s, "s");
    T(cx + 16, y, "Uptime", P_DIM);
    T(cx + 16, y + 18, s, P_TEXT);
    s[0] = 0; num(s, nprog); scat(s, " programs, "); num(s, count_files()); scat(s, " files");
    T(cx + cw / 2, y + 18, s, P_MUTED);
    y += 50;

    api->net_status(s, (int)sizeof s);
    T(cx + 16, y, "Network", P_DIM);
    TW(cx + 16, y + 18, cw - 32, s[0] ? s : "no network card", P_TEXT);
}

static void paint_usb(win_t *x, int cx, int cy, int cw, int ch)
{
    (void)x;
    R(cx, cy, cw, ch, P_BODY);
    char s[96];
    int y = cy + 14;
    T(cx + 16, y, "Controllers and devices", P_DIM);
    api->usb_info(s, (int)sizeof s);
    TW(cx + 16, y + 20, cw - 32, s, P_TEXT);
    y += 52;

    int pm = api->usb_mouse_present();
    R(cx + 16, y, 10, 10, pm ? P_GREEN : P_DIM);
    s[0] = 0;
    if (pm) { num(s, pm); scat(s, pm == 1 ? " USB mouse connected" : " USB mice connected"); }
    else scat(s, have_mouse ? "PS/2 mouse (no USB mouse)" : "no mouse detected");
    T(cx + 34, y - 3, s, P_TEXT);
    s[0] = 0; scat(s, "pointer "); num(s, mx); scat(s, ", "); num(s, my);
    T(cx + 34, y + 17, s, P_MUTED);
    y += 48;

    T(cx + 16, y, "Attached", P_DIM);
    y += 22;
    char l[80];
    int any = 0;
    for (int i = 0; i < 8 && api->usb_line(i, l, (int)sizeof l); i++) {
        any = 1;
        R(cx + 16, y + 2, 8, 8, P_ACC);
        TW(cx + 32, y - 3, cw - 48, l, P_TEXT);
        y += 22;
    }
    if (!any) T(cx + 16, y, "nothing found on any USB port", P_MUTED);
}

static void tm_init(void);
static int tm_have_tsc = -1;                   /* -1 not probed yet */
static char tm_cpu_name[49];
static void paint_about(win_t *x, int cx, int cy, int cw, int ch)
{
    (void)x;
    R(cx, cy, cw, ch, P_BODY);
    tm_init();
    int compact = ch < 360;
    int top = compact ? 34 : 50;
    star(cx + 54, cy + top, compact ? 26 : 34, P_ACC);
    star(cx + 20, cy + top - 26, 8, P_ACCS);
    TB(cx + 104, cy + top - 22, "PicoOS Pro v2.2", P_TEXT, 2);
    T(cx + 106, cy + top + 14, "A small graphical operating system", P_MUTED);
    int y = cy + top + (compact ? 40 : 52);
    R(cx + 16, y - 10, cw - 32, 1, P_BORDER);
    char s[96];
    struct { const char *k; } rows[6] = { {"Display"}, {"Processor"}, {"Memory"}, {"Up time"}, {"Network"}, {"Programs"} };
    for (int i = 0; i < 6; i++) {
        s[0] = 0;
        if (i == 0) {
            int gw = W, gh = H; api->gfx_size(&gw, &gh);
            num(s, gw); scat(s, " x "); num(s, gh); scat(s, " pixels, 256 colours");
        } else if (i == 1) scat(s, tm_cpu_name[0] ? tm_cpu_name : "unknown");
        else if (i == 2) {
            pico_mem_t m; api->meminfo(&m);
            num(s, (int)(m.total >> 20)); scat(s, " MB ("); num(s, (int)(m.used >> 20)); scat(s, " MB in use)");
        } else if (i == 3) {
            u32 sec = api->ms() / 1000;
            num(s, (int)(sec / 3600)); scat(s, "h "); num(s, (int)((sec / 60) % 60)); scat(s, "m ");
            num(s, (int)(sec % 60)); scat(s, "s");
        } else if (i == 4) {
            char n[64]; n[0] = 0; api->net_status(n, (int)sizeof n);
            scat(s, n[0] ? n : "no network card");
        } else {
            num(s, nprog); scat(s, " installed");
        }
        int ry = y + i * (compact ? 22 : 26);
        T(cx + 18, ry, rows[i].k, P_DIM);
        TW(cx + 120, ry, cw - 136, s, P_TEXT);
    }
    int fy = cy + ch - (compact ? 26 : 34);
    R(cx + 16, fy - 8, cw - 32, 1, P_BORDER);
    TC(cx, fy, cw, "Free and open source (MIT licence)", P_MUTED);
}

static void paint_launch_error(win_t *x, int cx, int cy, int cw, int ch)
{
    (void)ch;
    R(cx, cy, cw, ch, P_BODY);
    TC(cx, cy + 34, cw, "PicoOS could not start this program.", P_RED);
    TC(cx, cy + 70, cw, x->file, P_TEXT);
    TC(cx, cy + 108, cw, "The executable may be missing, invalid, or too large for free memory.", P_MUTED);
    TC(cx, cy + 132, cw, "Reinstall its .pki package from Files, or close another app and try again.", P_MUTED);
}



static long calc_value(void)
{
    long v = 0; int i = 0;
    int neg = 0;
    if (calc_disp[0] == '-') { neg = 1; i = 1; }
    while (calc_disp[i] >= '0' && calc_disp[i] <= '9') { v = v * 10 + (calc_disp[i] - '0'); i++; }
    return neg ? -v : v;
}
static void calc_set(long v)
{
    char t[24]; app_itoa((int)v, t); scpy(calc_disp, t);
    calc_new = 0;
}
static void calc_push_digit(int d)
{
    int n = slen(calc_disp);
    if (calc_new || seq(calc_disp, "0")) { calc_disp[0] = (char)('0' + d); calc_disp[1] = 0; calc_new = 0; return; }
    if (n < 20) { calc_disp[n] = (char)('0' + d); calc_disp[n + 1] = 0; }
}
static void calc_apply(void)
{
    long b = calc_value(), r = b;
    switch (calc_op) {
    case 1: r = calc_acc + b; break;
    case 2: r = calc_acc - b; break;
    case 3: r = calc_acc * b; break;
    case 4: r = b ? calc_acc / b : 0; break;
    }
    calc_set(r); calc_acc = r; calc_op = 0;
}
static void calc_operator(int op)
{
    if (calc_op) calc_apply(); else calc_acc = calc_value();
    calc_op = op; calc_new = 1;
}
static void calc_button(int id)
{
    if (id >= 0 && id <= 9) calc_push_digit(id);
    else if (id == 10) { calc_disp[0] = '0'; calc_disp[1] = 0; calc_acc = 0; calc_op = 0; calc_new = 1; }
    else if (id == 11) { int n = slen(calc_disp); if (n > 1) calc_disp[n-1] = 0; else { calc_disp[0]='0'; calc_disp[1]=0; } }
    else if (id >= 20 && id <= 23) calc_operator(id - 19);
    else if (id == 24) { if (calc_op) calc_apply(); else calc_set(calc_value()); calc_new = 1; }
}
static int calc_hit(int x, int y, int cx, int cy, int cw, int ch)
{
    int bw = 52, bh = 40, gap = 7, sx = cx + 18, sy = cy + 74;
    static const int ids[20] = { 7,8,9,20, 4,5,6,21, 1,2,3,22, 0,11,10,23, 24,24,24,24 };
    for (int r=0;r<5;r++) for(int c=0;c<4;c++) {
        int bx=sx+c*(bw+gap), by=sy+r*(bh+gap), ww=bw;
        if (r==4 && c==0) ww=bw*3+gap*2;
        if (r==4 && c>0) continue;
        if (inside(x,y,bx,by,ww,bh)) return ids[r*4+c];
    }
    (void)cw; (void)ch; return -1;
}
static void paint_calc(win_t *x, int cx, int cy, int cw, int ch)
{
    (void)x; R(cx,cy,cw,ch,P_BODY);
    R(cx+14,cy+14,cw-28,42,P_TITLEIN); card_frame(cx+14,cy+14,cw-28,42,P_TITLEIN,P_BORDER);
    TW(cx+24,cy+24,cw-48,calc_disp,P_TEXT);
    int bw=52,bh=40,gap=7,sx=cx+18,sy=cy+74;
    static const char *lab[25]={"0","1","2","3","4","5","6","7","8","9","C","DEL","+","-","*","/","="};
    static const int ids[20]={7,8,9,20,4,5,6,21,1,2,3,22,0,11,10,23,24,24,24,24};
    for(int r=0;r<5;r++) for(int c=0;c<4;c++) {
        if(r==4 && c>0) continue;
        int id=ids[r*4+c], bx=sx+c*(bw+gap), by=sy+r*(bh+gap), ww=(r==4&&c==0)?bw*3+gap*2:bw;
        int col=(id>=20||id==24)?P_ACCS:P_WIN;
        card_frame(bx,by,ww,bh,col,P_BORDER);
        const char *z="";
        if(id<=9) z=lab[id]; else if(id==10) z="C"; else if(id==11) z="DEL"; else if(id==20) z="+"; else if(id==21) z="-"; else if(id==22) z="*"; else if(id==23) z="/"; else if(id==24) z="=";
        TC(bx,by+12,ww,z,P_TEXT);
    }
}
/* ---- Task Manager: honest CPU accounting -------------------------------
 * The kernel bills a 10 ms timer tick to whichever task is running when the
 * tick fires.  Two things made that read "100%" on real PCs:
 *   1. the desktop sleeps with sleep(1), which always wakes it right after a
 *      tick, so a loop that needs 11 ms on a big framebuffer is billed every
 *      single tick (phase locking);
 *   2. the kernel "network" task polls the network card in a task_yield()
 *      loop.  It is never parked, so it soaks up every tick nobody else
 *      wants -- but it hands the CPU over the moment another task is ready.
 * So: the desktop's own load is measured with the CPU time-stamp counter
 * (exact busy time between waking up and going back to sleep), programs use
 * their scheduler ticks, and yield-polling kernel services are listed but
 * reported separately instead of being counted as load. */
#define TM_N 16
typedef struct { int pid, used; u32 last_ticks; int pct; } tm_proc_t;
static tm_proc_t tm_proc[TM_N];
static unsigned long long tm_wake, tm_busy, tm_win0;
static u32 tm_last_ms, tm_last_ticks, tm_samples;
static int tm_load = -1, tm_poll = 0, tm_menu = -1;
static int tm_sel_pid = -1;
static int tm_probe_tsc(void)
{
    u32 a, b;
    __asm__ volatile("pushfl; popl %0; movl %0, %1; xorl $0x200000, %0; pushl %0; popfl;"
                     "pushfl; popl %0; pushl %1; popfl" : "=&r"(a), "=&r"(b) :: "cc");
    if (!((a ^ b) & 0x200000)) { scpy(tm_cpu_name, "i386/i486 (no CPUID)"); return 0; }
    u32 r[4], v[4];
    __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(0));
    {   /* vendor string first, brand string if the CPU has one */
        char *p = tm_cpu_name; u32 w[3] = { r[1], r[3], r[2] };
        for (int i = 0; i < 12; i++) p[i] = (char)(w[i / 4] >> ((i & 3) * 8));
        p[12] = 0;
    }
    __asm__ volatile("cpuid" : "=a"(v[0]), "=b"(v[1]), "=c"(v[2]), "=d"(v[3]) : "a"(0x80000000u));
    if (v[0] >= 0x80000004u) {
        char brand[49]; int n = 0;
        for (u32 leaf = 0x80000002u; leaf <= 0x80000004u; leaf++) {
            u32 q[4];
            __asm__ volatile("cpuid" : "=a"(q[0]), "=b"(q[1]), "=c"(q[2]), "=d"(q[3]) : "a"(leaf));
            for (int i = 0; i < 16; i++) brand[n++] = (char)(q[i / 4] >> ((i & 3) * 8));
        }
        brand[48] = 0;
        int s = 0, o = 0;
        while (brand[s] == ' ') s++;
        for (; brand[s] && o < 48; s++) {
            if (brand[s] == ' ' && o && tm_cpu_name[o - 1] == ' ') continue;
            tm_cpu_name[o++] = brand[s];
        }
        while (o && tm_cpu_name[o - 1] == ' ') o--;
        tm_cpu_name[o] = 0;
        if (!o) scpy(tm_cpu_name, "x86 CPU");
    }
    if (!r[0]) return 0;
    u32 e[4];
    __asm__ volatile("cpuid" : "=a"(e[0]), "=b"(e[1]), "=c"(e[2]), "=d"(e[3]) : "a"(1));
    return (e[3] >> 4) & 1;
}
static unsigned long long tm_rdtsc(void)
{
    u32 lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((unsigned long long)hi << 32) | lo;
}
static void tm_init(void)
{
    if (tm_have_tsc >= 0) return;
    tm_have_tsc = tm_probe_tsc();
    if (tm_have_tsc) tm_win0 = tm_wake = tm_rdtsc();
}
/* called by the main loop right before / right after api->sleep(1) */
static void tm_before_sleep(void)
{
    tm_init();
    if (tm_have_tsc > 0) tm_busy += tm_rdtsc() - tm_wake;
}
static void tm_after_sleep(void) { if (tm_have_tsc > 0) tm_wake = tm_rdtsc(); }

static int tm_is_desktop(const pico_task_t *t) { return contains(t->name, "menu"); }
static int tm_is_service(const pico_task_t *t) { return !t->is_program && !seq(t->name, "shell"); }
static tm_proc_t *tm_slot(int pid)
{
    for (int i = 0; i < TM_N; i++) if (tm_proc[i].used && tm_proc[i].pid == pid) return &tm_proc[i];
    for (int i = 0; i < TM_N; i++) if (!tm_proc[i].used) {
        tm_proc[i].used = 1; tm_proc[i].pid = pid; tm_proc[i].last_ticks = 0; tm_proc[i].pct = -1;
        return &tm_proc[i];
    }
    return 0;
}
static int tm_pct_of(int pid) { for (int i = 0; i < TM_N; i++) if (tm_proc[i].used && tm_proc[i].pid == pid) return tm_proc[i].pct; return -1; }

/* one sample per second; cheap enough to call from every loop iteration */
static void task_hist_update(void)
{
    u32 now = api->ms(), ticks = api->ticks();
    tm_init();
    if (tm_last_ms && now - tm_last_ms < 1000) return;
    u32 dt = ticks - tm_last_ticks;
    int first = !tm_last_ms;
    tm_last_ms = now; tm_last_ticks = ticks;

    int menu_tsc = -1;
    if (tm_have_tsc > 0) {
        unsigned long long t = tm_rdtsc(), total = t - tm_win0, busy = tm_busy;
        while (total >> 24) { total >>= 1; busy >>= 1; }
        if (total) { menu_tsc = (int)(((u32)busy * 100u + (u32)total / 2) / (u32)total); if (menu_tsc > 100) menu_tsc = 100; }
        tm_win0 = t; tm_busy = 0;
        /* we are inside the busy part of a loop: restart the busy span here */
        tm_wake = t;
    }

    for (int i = 0; i < TM_N; i++) tm_proc[i].used = tm_proc[i].used ? 2 : 0;
    int load = 0, poll = 0; pico_task_t tk;
    for (int i = 0; i < 32 && api->tasks(i, &tk); i++) {
        tm_proc_t *p = tm_slot(tk.pid);
        if (!p) continue;
        int fresh = p->used == 1 && p->pct < 0 && !p->last_ticks;
        p->used = 1;
        int pct = -1;
        if (!first && !fresh && dt && tk.cpu_ticks >= p->last_ticks)
            pct = (int)((tk.cpu_ticks - p->last_ticks) * 100u / dt);
        p->last_ticks = tk.cpu_ticks;
        if (tm_is_desktop(&tk) && menu_tsc >= 0) pct = menu_tsc;
        if (pct > 100) pct = 100;
        p->pct = pct;
        if (pct < 0) continue;
        if (tm_is_service(&tk)) poll += pct; else load += pct;
        if (tm_is_desktop(&tk)) tm_menu = pct;
    }
    for (int i = 0; i < TM_N; i++) if (tm_proc[i].used == 2) tm_proc[i].used = 0;
    if (first) return;
    if (load > 100) load = 100;
    if (poll > 100 - load) poll = 100 - load;
    tm_load = load; tm_poll = poll; tm_samples++;

    pico_mem_t m; api->meminfo(&m);
    int ram = (m.total >> 10) ? (int)(((m.used >> 10) * 100) / (m.total >> 10)) : 0;
    ram_hist[hist_head] = ram; cpu_hist[hist_head] = load;
    hist_head = (hist_head + 1) % GRAPH_N; if (hist_n < GRAPH_N) hist_n++;
}

static void graph_line(int x,int y,int w,int h,const int *a,int n,int head,int col)
{
    if (n < 2) return;
    int px = x + (w - 1) * (GRAPH_N - n) / (GRAPH_N - 1), py = y + h - (a[(head - n + GRAPH_N) % GRAPH_N] * h / 100);
    for (int i = 1; i < n; i++) {
        int v = a[(head - n + i + GRAPH_N) % GRAPH_N];
        int nx = x + (w - 1) * (GRAPH_N - n + i) / (GRAPH_N - 1), ny = y + h - (v * h / 100);
        int dx = nx - px, dy = ny - py, adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
        int steps = adx > ady ? adx : ady; if (steps < 1) steps = 1;
        for (int q = 0; q <= steps; q++) R(px + dx * q / steps, py + dy * q / steps - 1, 2, 2, col);
        px = nx; py = ny;
    }
}

/* layout shared by painting and hit testing */
typedef struct { int cardy, cardh, gy, gh, thy, ry, rowh, rows, by, cw, ch; } tm_geo_t;
static void tm_geom(win_t *x, tm_geo_t *g)
{
    g->cw = x->w - 2; g->ch = x->h - TITLE_H - 1;
    int compact = g->ch < 440;
    g->cardy = 12; g->cardh = compact ? 50 : 62;
    g->gy = g->cardy + g->cardh + (compact ? 26 : 32);
    g->gh = compact ? 50 : (g->ch >= 500 ? 112 : 84);
    g->thy = g->gy + g->gh + 12;
    g->ry = g->thy + 24; g->rowh = 24;
    g->by = g->ch - 40;
    g->rows = (g->by - 6 - g->ry) / g->rowh;
    if (g->rows < 0) g->rows = 0;
    if (g->rows > TM_N) g->rows = TM_N;
}
static int tm_window_for(const char *task)
{
    for (int i = 0; i < NWIN; i++) {
        if (!wins[i].open || wins[i].type != W_APP) continue;
        const char *f = wins[i].file; int n = 0;
        while (f[n] && task[n] && f[n] == task[n]) n++;
        if (n >= 3 && (!task[n] || task[n] == '.') && (!f[n] || f[n] == '.')) return i;
    }
    return -1;
}
static int tm_hit(win_t *x, int px, int py)
{
    tm_geo_t g; tm_geom(x, &g);
    int cx = x->x + 1, cy = x->y + TITLE_H;
    if (inside(px, py, cx + g.cw - 132, cy + g.by + 6, 116, 28)) return 2320;
    for (int i = 0; i < g.rows; i++)
        if (inside(px, py, cx + 14, cy + g.ry + i * g.rowh, g.cw - 28, g.rowh - 1)) return 2300 + i;
    return -1;
}
static void tm_hms(char *s, u32 sec)
{
    u32 h = sec / 3600, m = (sec / 60) % 60, q = sec % 60;
    if (h) { num(s, (int)h); scat(s, ":"); }
    if (h && m < 10) scat(s, "0");
    num(s, (int)m); scat(s, ":"); if (q < 10) scat(s, "0"); num(s, (int)q);
}
static void tm_card(int x, int y, int w, int h, const char *label, const char *value, const char *sub, int col)
{
    card_frame(x, y, w, h, P_WIN, P_BORDER);
    R(x + 1, y + 1, 4, h - 2, col);
    T(x + 14, y + 6, label, P_MUTED);
    TW(x + 14, y + 24, w - 20, value, P_TEXT);
    TW(x + 15, y + 24, w - 21, value, P_TEXT);         /* faux bold */
    if (sub && h > 56) TW(x + 14, y + 42, w - 20, sub, P_DIM);
}

static void paint_taskmgr(win_t *x, int cx, int cy, int cw, int ch)
{
    task_hist_update();
    tm_geo_t g; tm_geom(x, &g);
    R(cx, cy, cw, ch, P_BODY);
    char s[96], sub[64]; pico_mem_t mi; api->meminfo(&mi);
    int nproc = 0; pico_task_t t;
    for (int i = 0; i < 32 && api->tasks(i, &t); i++) nproc++;

    /* cards */
    int gap = 10, n = cw >= 520 ? 4 : 3, wcard = (cw - 28 - gap * (n - 1)) / n;
    s[0] = 0; if (tm_load < 0) scat(s, "..."); else { num(s, tm_load); scat(s, "%"); }
    sub[0] = 0; num(sub, tm_load < 0 ? 100 : 100 - tm_load); scat(sub, "% idle");
    tm_card(cx + 14, cy + g.cardy, wcard, g.cardh, "CPU load", s, sub, P_ORANGE);
    s[0] = 0; num(s, (int)(mi.used >> 20)); scat(s, " / "); num(s, (int)(mi.total >> 20)); scat(s, " MB");
    sub[0] = 0; num(sub, (mi.total >> 10) ? (int)(((mi.used >> 10) * 100) / (mi.total >> 10)) : 0); scat(sub, "% in use");
    tm_card(cx + 14 + (wcard + gap), cy + g.cardy, wcard, g.cardh, "Memory", s, sub, P_ACC);
    s[0] = 0; tm_hms(s, api->ms() / 1000);
    tm_card(cx + 14 + (wcard + gap) * 2, cy + g.cardy, wcard, g.cardh, "Up time", s, "since boot", P_GREEN);
    if (n == 4) {
        s[0] = 0; num(s, nproc);
        tm_card(cx + 14 + (wcard + gap) * 3, cy + g.cardy, wcard, g.cardh, "Processes", s, "running tasks", P_PURPLE);
    }

    /* graph */
    int gx = cx + 14, gw = cw - 28, gy = cy + g.gy, gh = g.gh;
    T(gx, gy - 22, "Last 60 seconds", P_TEXT);
    R(gx + gw - 196, gy - 16, 14, 4, P_ORANGE); T(gx + gw - 176, gy - 22, "CPU", P_MUTED);
    R(gx + gw - 128, gy - 16, 14, 4, P_ACC); T(gx + gw - 108, gy - 22, "Memory", P_MUTED);
    card_frame(gx, gy, gw, gh, P_WIN, P_BORDER);
    for (int i = 1; i < 4; i++) R(gx + 1, gy + gh * i / 4, gw - 2, 1, P_ALT);
    for (int i = 1; i < 6; i++) R(gx + gw * i / 6, gy + 1, 1, gh - 2, P_ALT);
    graph_line(gx + 3, gy + 3, gw - 6, gh - 6, ram_hist, hist_n, hist_head, P_ACC);
    graph_line(gx + 3, gy + 3, gw - 6, gh - 6, cpu_hist, hist_n, hist_head, P_ORANGE);

    /* process table */
    int tx = cx + 14, tw = cw - 28;
    int c_pid = tx + tw - 330, c_st = tx + tw - 270, c_cpu = tx + tw - 160, c_mem = tx + tw - 86;
    if (tw < 460) { c_pid = tx + tw - 300; c_st = tx + tw - 250; c_cpu = tx + tw - 150; c_mem = tx + tw - 80; }
    R(tx, cy + g.thy, tw, 22, P_ALT);
    T(tx + 10, cy + g.thy + 3, "Name", P_MUTED); T(c_pid, cy + g.thy + 3, "PID", P_MUTED);
    T(c_st, cy + g.thy + 3, "Status", P_MUTED); T(c_cpu, cy + g.thy + 3, "CPU", P_MUTED);
    T(c_mem, cy + g.thy + 3, "Stack", P_MUTED);
    int sel_ok = 0, shown = 0, any_poll = 0;
    for (int i = 0; i < g.rows && api->tasks(i, &t); i++) {
        shown++; if (tm_is_service(&t)) any_poll = 1;
        int yy = cy + g.ry + i * g.rowh, sel = t.pid == tm_sel_pid;
        int hov = hover == 2300 + i;
        R(tx, yy, tw, g.rowh - 1, sel ? P_ACCS : (hov ? P_HOVER : P_WIN));
        if (sel) { R(tx, yy, 3, g.rowh - 1, P_ACC); sel_ok = tm_window_for(t.name) >= 0; }
        int svc = tm_is_service(&t);
        /* tiny kind icon: program = blue, kernel = grey */
        R(tx + 10, yy + 6, 10, 10, svc || !t.is_program ? P_DIM : (tm_is_desktop(&t) ? P_GREEN : P_ACC));
        TW(tx + 28, yy + 4, c_pid - tx - 34, t.name, P_TEXT);
        s[0] = 0; num(s, t.pid); T(c_pid, yy + 4, s, P_MUTED);
        const char *st = svc ? "Polling" : (t.waiting ? "Waiting" : "Running");
        if (tm_is_desktop(&t)) st = "Running";
        T(c_st, yy + 4, st, svc ? P_DIM : (t.waiting ? P_MUTED : P_GREEN));
        int pc = tm_pct_of(t.pid);
        s[0] = 0;
        if (pc < 0) scat(s, "-"); else { num(s, pc); scat(s, "%"); }
        {   /* small bar behind the number */
            int bwid = 60, fillw = pc > 0 ? (pc * bwid + 99) / 100 : 0;
            R(c_cpu, yy + 18, bwid, 2, P_ALT);
            if (fillw) R(c_cpu, yy + 18, fillw, 2, svc ? P_DIM : P_ORANGE);
        }
        T(c_cpu, yy + 2, s, svc ? P_DIM : P_TEXT);
        s[0] = 0;
        if (t.stack_size) { num(s, (int)((t.stack_used + 1023) >> 10)); scat(s, "/"); num(s, (int)(t.stack_size >> 10)); scat(s, "K"); }
        else scat(s, "-");
        TW(c_mem, yy + 4, tx + tw - c_mem - 4, s, P_MUTED);
    }

    /* footer */
    int fy = cy + g.by;
    if (any_poll && cy + g.ry + shown * g.rowh + 8 < fy - 24)
        T(cx + 14, fy - 24, "Polling = driver loop that yields the CPU at once (counted as idle)", P_DIM);
    R(cx, fy, cw, 1, P_BORDER);
    TW(cx + 14, fy + 12, cw - 170, tm_cpu_name[0] ? tm_cpu_name : "CPU", P_DIM);
    card_frame(cx + cw - 132, fy + 6, 116, 28, sel_ok ? (hover == 2320 ? P_HOVER : P_WIN) : P_ALT, sel_ok ? P_RED : P_BORDER);
    TC(cx + cw - 132, fy + 12, 116, "End task", sel_ok ? P_RED : P_DIM);
}

static void settings_volume_rect(win_t *x, int *bx, int *by, int *bw, int *bh)
{
    *bx = x->x + 19; *bw = x->w - 148; *bh = 14;
    *by = x->y + TITLE_H + x->h - TITLE_H - 1 - 92;
}

static int settings_devices_y(win_t *x)
{
    /* At 640x480 the client is only 379 pixels high.  Keep the useful
     * wallpaper chooser, but move sound up instead of hiding it entirely. */
    return x->h - TITLE_H - 1 < 500 ? 190 : 342;
}

static void paint_volume_slider_ex(int bx, int by, int bw, int bh, int hover_id, int dark)
{
    int volume = audio_api_ready() ? api->audio_volume(-1) : 0;
    int muted = audio_api_ready() ? api->audio_mute(-1) : 1;
    int cy = by + bh / 2;
    u32 acc = muted ? 0x8A93A5 : (u32)acc_rgb;
    ax_rr(bx, cy - 3, bw, 6, 3, dark ? 0xFFFFFF : 0x000000, dark ? 46 : 36);         /* track */
    int fw = bw * volume / 100;
    if (fw > 0) ax_rr(bx, cy - 3, fw < 6 ? 6 : fw, 6, 3, acc, 255);                  /* the filled part */
    int kx = bx + 8 + (bw - 16) * volume / 100;                                        /* round knob */
    ax_disc(kx * 16, (cy + 1) * 16, 11 * 16, 0x000000, 40);
    ax_disc(kx * 16, cy * 16, 10 * 16, 0xFFFFFF, 255);
    if (hover == hover_id) ax_ring(kx * 16, cy * 16, 10 * 16, 32, acc, 255, 0);
}
static void paint_volume_slider(int bx, int by, int bw, int bh, int hover_id)
{
    paint_volume_slider_ex(bx, by, bw, bh, hover_id, 0);
}

/* ---- the Colours window: any accent colour ---------------------------- */
#define COL_N 60
static u32 col_base = 0x1E90F0;     /* the colour the shade strip runs through */
static int col_saved = 0;           /* 1 saved, -1 failed, 0 nothing yet */

static u32 col_swatch(int i)
{
    static const u32 extra[12] = { 0x3C3C3C, 0x5A5A5A, 0x52677F, 0x7A8899, 0x8B5A2B, 0x6B7D2A,
                                   0x0F7C7C, 0x1F3A93, 0x8C1C3A, 0xC9A227, 0xD94F8A, 0x2BB673 };
    int row = i / 12, h = (i % 12) * 128;
    switch (row) {
    case 0:  return hsv_rgb(h, 230, 235);      /* vivid  */
    case 1:  return hsv_rgb(h, 240, 150);      /* deep   */
    case 2:  return hsv_rgb(h, 120, 240);      /* pastel */
    case 3:  return hsv_rgb(h, 130, 170);      /* muted  */
    default: return extra[i % 12];             /* earthy, greys, specials */
    }
}

static void col_geo(win_t *x, int *gx, int *gy, int *sw, int *sh, int *stripw)
{
    int cw = x->w - 2;
    *stripw = cw - 36;
    *sw = (*stripw - 11 * 6) / 12;
    *sh = 28;
    *gx = x->x + 1 + 18;
    *gy = x->y + TITLE_H + 120;
}

static void paint_colors(win_t *x, int cx, int cy, int cw, int ch)
{
    int gx, gy, sw, sh, stw;
    col_geo(x, &gx, &gy, &sw, &sh, &stw);
    R(cx, cy, cw, ch, P_BODY);
    T(cx + 18, cy + 16, "Accent colour", P_TEXT);
    T(cx + 18, cy + 38, "Any of 16.7 million colours. The desktop changes at once.", P_MUTED);
    /* preview: a button, a selected row, a focus ring */
    rr_g(cx + 18, cy + 66, 120, 34, 6, g_acc, GN);
    rr_ring(cx + 18, cy + 66, 120, 34, 6, c_acc_line);
    TC(cx + 18, cy + 75, 120, "Button", P_WHITE);
    rr(cx + 150, cy + 66, 150, 34, 6, P_ACCS);
    T(cx + 162, cy + 75, "Selected", P_ACCD);
    rr_g(cx + 312, cy + 66, 120, 34, 6, g_hov, GN);
    rr_ring(cx + 312, cy + 66, 120, 34, 6, c_hov_line);
    TC(cx + 312, cy + 75, 120, "Hover", P_TEXT);
    {
        char hx[8]; const char *d = "0123456789ABCDEF"; hx[0] = '#';
        for (int j = 0; j < 6; j++) hx[1 + j] = d[(acc_rgb >> (20 - 4 * j)) & 15];
        hx[7] = 0;
        T(cx + 446, cy + 75, hx, P_MUTED);
    }
    for (int i = 0; i < COL_N; i++) {
        int sx = gx + (i % 12) * (sw + 6), sy = gy + (i / 12) * (sh + 6);
        u32 c = col_swatch(i);
        int on = c == acc_rgb;
        if (on || hover == 2600 + i) rr(sx - 3, sy - 3, sw + 6, sh + 6, 6, on ? P_TEXT : P_BORDER);
        rr(sx, sy, sw, sh, 5, RGBC(c));
    }
    int hy = gy + 5 * (sh + 6) + 14;
    T(cx + 18, hy, "Every hue", P_MUTED);
    for (int i = 0; i < stw; i++) R(gx + i, hy + 20, 1, 26, RGBC(hsv_rgb(i * 1536 / stw, 225, 235)));
    frame(gx - 1, hy + 19, stw + 2, 28, hover == 2700 ? P_ACC : P_BORDER);
    int sy2 = hy + 60;
    T(cx + 18, sy2, "Darker  -  lighter", P_MUTED);
    for (int i = 0; i < stw; i++) {
        int k = i * 512 / stw;
        u32 c = k < 256 ? rgb_mix(0x000000, col_base, k) : rgb_mix(col_base, 0xFFFFFF, k - 256);
        R(gx + i, sy2 + 20, 1, 26, RGBC(c));
    }
    frame(gx - 1, sy2 + 19, stw + 2, 28, hover == 2701 ? P_ACC : P_BORDER);
    int ty = sy2 + 62;
    card_frame(cx + 18, ty, 22, 22, acc_tint ? P_ACC : P_WIN, hover == 2702 ? P_ACC : P_BORDER);
    if (acc_tint) T(cx + 25, ty + 3, "x", P_WHITE);
    T(cx + 50, ty + 3, "Also colour the title bars and the taskbar", hover == 2702 ? P_ACCD : P_TEXT);
    int by = cy + ch - 46;
    card_frame(cx + 18, by, 150, 30, hover == 2703 ? P_HOVER : P_WIN, P_BORDER);
    TC(cx + 18, by + 7, 150, "Default blue", P_TEXT);
    if (col_saved > 0) T(cx + 184, by + 7, "Saved in colors.cfg.", P_GREEN);
    else if (col_saved < 0) T(cx + 184, by + 7, "Applied (could not save on the stick).", P_ORANGE);
}

static int col_hit(win_t *x, int px, int py)
{
    int gx, gy, sw, sh, stw;
    col_geo(x, &gx, &gy, &sw, &sh, &stw);
    for (int i = 0; i < COL_N; i++)
        if (inside(px, py, gx + (i % 12) * (sw + 6) - 2, gy + (i / 12) * (sh + 6) - 2, sw + 4, sh + 4)) return 2600 + i;
    int hy = gy + 5 * (sh + 6) + 14, sy2 = hy + 60, ty = sy2 + 62;
    if (inside(px, py, gx, hy + 20, stw, 26)) return 2700;
    if (inside(px, py, gx, sy2 + 20, stw, 26)) return 2701;
    if (inside(px, py, gx, ty, 420, 24)) return 2702;
    if (inside(px, py, x->x + 19, x->y + x->h - 47, 150, 30)) return 2703;
    return -1;
}

static void col_set(u32 c)
{
    acc_rgb = c & 0xFFFFFF;
    build_look();
    col_saved = colors_save() == 0 ? 1 : -1;
    damage_all();
}

static void col_click(int hv, int px)
{
    int id = win_find(W_COLORS);
    if (id < 0) return;
    int gx, gy, sw, sh, stw;
    col_geo(&wins[id], &gx, &gy, &sw, &sh, &stw);
    int t = px - gx; if (t < 0) t = 0; if (t >= stw) t = stw - 1;
    if (hv >= 2600 && hv < 2600 + COL_N) { col_base = col_swatch(hv - 2600); col_set(col_base); }
    else if (hv == 2700) { col_base = hsv_rgb(t * 1536 / stw, 225, 235); col_set(col_base); }
    else if (hv == 2701) {
        int k = t * 512 / stw;
        col_set(k < 256 ? rgb_mix(0x000000, col_base, k) : rgb_mix(col_base, 0xFFFFFF, k - 256));
    }
    else if (hv == 2702) { acc_tint = !acc_tint; col_set(acc_rgb); }
    else if (hv == 2703) { acc_tint = 0; col_base = 0x1E90F0; col_set(col_base); }
}

static void open_colors(void)
{
    col_base = acc_rgb;
    col_saved = 0;
    win_open(W_COLORS, 600, 600, 0);
}

static void paint_settings(win_t *x, int cx, int cy, int cw, int ch)
{
    R(cx, cy, cw, ch, P_BODY);
    T(cx + 18, cy + 18, "Desktop settings", P_TEXT);
    card_frame(cx + cw - 140, cy + 10, 122, 32, P_WIN, P_ACC);
    TC(cx + cw - 140, cy + 18, 122, "Wi-Fi...", P_ACC);
    T(cx + 18, cy + 52, "Wallpaper", P_MUTED);
    T(cx + 18, cy + 76, wall_theme == WALL_DOWNLOADED ? "Downloaded image" : wall_names[wall_theme], P_TEXT);
    {   /* three buttons: wallpaper gallery, widget editor, resolution */
        static const char *lab[4] = { "Wallpaper...", "Edit desktop...", "Display...", "Colours..." };
        int third = (cw - 36 - 18) / 4;
        for (int k = 0; k < 4; k++) {
            card_frame(cx + 18 + k * (third + 6), cy + 106, third, 42, hover == 1630 + k ? P_ACCS : P_WIN, P_ACC);
            TC(cx + 18 + k * (third + 6), cy + 119, third, lab[k], P_ACC);
        }
    }
    int compact = ch < 500;
    if (!compact) {
        T(cx + 18, cy + 166, "The gallery has the Yosemite photo and 12 themes.", P_MUTED);
        T(cx + 18, cy + 190, "Your choice is saved when USB persistence is available.", P_MUTED);
        T(cx + 18, cy + 226, "Desktop", P_MUTED);
        T(cx + 18, cy + 248, "Drag icons to reposition them.", P_TEXT);
        T(cx + 18, cy + 270, "Right-click the background; Edit desktop adds widgets.", P_TEXT);
    }

    int sound_y = compact ? 166 : 310;
    int devices_y = settings_devices_y(x);
    T(cx + 18, cy + sound_y, "Sound output", P_TEXT);
    int count = audio_api_ready() ? api->audio_count() : 0;
    int selected = audio_api_ready() ? api->audio_select(-1) : -1;
    int bx, by, bw, bh;
    settings_volume_rect(x, &bx, &by, &bw, &bh);
    int rows = compact ? (by - 25 - (cy + devices_y)) / 34 :
                         (by - 50 - (cy + devices_y)) / 34;
    if (rows < 1) rows = 1;
    if (compact && rows > 2) rows = 2;
    if (x->scroll < 0) x->scroll = 0;
    if (x->scroll > count - rows) x->scroll = count > rows ? count - rows : 0;
    if (!audio_api_ready()) {
        T(cx + 18, cy + devices_y, "This kernel does not expose audio controls.", P_ORANGE);
    } else if (!count) {
        T(cx + 18, cy + devices_y, "No supported PCM output was found.", P_ORANGE);
        T(cx + 18, cy + devices_y + 22, "AC'97 and discovered HDA DAC-to-pin routes are supported.", P_MUTED);
    } else {
        for (int row = 0; row < rows && x->scroll + row < count; row++) {
            int i = x->scroll + row, yy = cy + devices_y + row * 34;
            char name[64]; name[0] = 0;
            api->audio_name(i, name, sizeof(name));
            card_frame(cx + 18, yy, cw - 36, 30,
                       i == selected ? P_ACCS : (hover == 1700 + i ? P_HOVER : P_WIN),
                       i == selected ? P_ACC : P_BORDER);
            TW(cx + 30, yy + 7, cw - 124, name, i == selected ? P_ACCD : P_TEXT);
            if (i == selected) TC(cx + cw - 92, yy + 7, 62, "In use", P_ACCD);
        }
        if (count > rows) {
            char more[32]; more[0] = 0; num(more, x->scroll + 1); scat(more, "-");
            num(more, x->scroll + rows > count ? count : x->scroll + rows);
            scat(more, " of "); num(more, count); scat(more, " (scroll)");
            if (compact) T(cx + 180, cy + sound_y, more, P_MUTED);
            else T(cx + 20, by - 45, more, P_MUTED);
        }
    }
    char label[48]; label[0] = 0; scat(label, "Volume ");
    num(label, audio_api_ready() ? api->audio_volume(-1) : 0); scat(label, "%");
    T(cx + 18, by - 25, label, P_TEXT);
    paint_volume_slider(bx, by, bw, bh, 1650);
    int muted = audio_api_ready() ? api->audio_mute(-1) : 0;
    card_frame(cx + cw - 112, by - 8, 94, 30, hover == 1651 ? P_HOVER : P_WIN, P_BORDER);
    TC(cx + cw - 112, by - 1, 94, muted ? "Unmute" : "Mute", muted ? P_ORANGE : P_TEXT);
    int testing = audio_test_state == 1 || audio_test_state == 2;
    card_frame(cx + 18, by + 32, 118, 30, hover == 1656 ? P_HOVER : P_WIN,
               testing ? P_ACC : P_BORDER);
    TC(cx + 18, by + 39, 118, testing ? "Playing..." : "Test sound", testing ? P_ACC : P_TEXT);
    if (audio_test_state == 1) TW(cx + 148, by + 39, cw - 166, "Queueing stereo PCM; the desktop remains responsive.", P_MUTED);
    else if (audio_test_state == 2) TW(cx + 148, by + 39, cw - 166, "PCM queued; waiting for playback to finish...", P_MUTED);
    else if (audio_test_state == 3) TW(cx + 148, by + 39, cw - 166, "PCM sent. No sound? Try outputs; check monitor volume.", P_GREEN);
    else if (audio_test_state == -1) TW(cx + 148, by + 39, cw - 166, "No usable PCM output is available.", P_ORANGE);
    else if (audio_test_state == -2) TW(cx + 148, by + 39, cw - 166, "Audio is busy. Pause Browser video or close its audio app, then retry.", P_ORANGE);
    else if (audio_test_state == -3) TW(cx + 148, by + 39, cw - 166, "The PCM driver rejected the test. Try another output.", P_ORANGE);
    else if (audio_test_state == -4) TW(cx + 148, by + 39, cw - 166, "Sound is muted. Press Unmute, then retry.", P_ORANGE);
    else if (audio_test_state == -5) TW(cx + 148, by + 39, cw - 166, "Volume is zero. Raise the volume, then retry.", P_ORANGE);
    if (audio_save_state > 0) T(cx + 18, cy + ch - 25, "Audio settings saved in audio.cfg.", P_GREEN);
    else if (audio_save_state == -2) T(cx + 18, cy + ch - 25, "Close audio playback before changing output.", P_ORANGE);
    else if (audio_save_state < 0) T(cx + 18, cy + ch - 25, "Changed, but audio.cfg could not be saved.", P_ORANGE);
    else T(cx + 18, cy + ch - 25, "Select a real output route; scroll for more devices.", P_MUTED);
}

/* ---- the Display window: screen resolution (api v32) ----
 *
 * "Auto" is the screen's own resolution (EDID), and the default.  Below it
 * every mode the video card offers, and each landscape mode once more
 * turned upright (portrait, e.g. 1080 x 1920) for a screen standing on its
 * side.  The firmware sets the mode before PicoOS runs, so a new choice
 * means a restart; after it the desktop asks to keep the choice and goes
 * back to Auto by itself when nobody answers (a screen that cannot show
 * the mode stays black, and its owner cannot click anything). */
#define DSP_MAXI 100
static int dsp_n, dsp_w[DSP_MAXI], dsp_h[DSP_MAXI], dsp_r[DSP_MAXI];  /* physical w,h + turn */
static int dsp_sel = -1, dsp_flip;          /* flip: portrait turned the other way (r3) */
static int dsp_info[8];
static int dsp_trial;                       /* asking "keep this?" after a restart */
static unsigned dsp_deadline;
static char dsp_msg[96];
static int  dsp_msg_col = P_MUTED;
#define DSP_TRIAL_MS 20000

static int dsp_ready(void) { return api->version >= 32 && api->display_info; }

static void dsp_build(void)
{
    int w, h;
    dsp_n = 0;
    if (!dsp_ready()) return;
    api->display_info(dsp_info);
    dsp_w[dsp_n] = 0; dsp_h[dsp_n] = 0; dsp_r[dsp_n] = 0; dsp_n++;      /* Auto */
    for (int i = 0; dsp_n < DSP_MAXI && api->display_mode(i, &w, &h); i++) {
        dsp_w[dsp_n] = w; dsp_h[dsp_n] = h; dsp_r[dsp_n] = 0; dsp_n++;
    }
    int land = dsp_n;
    for (int i = 1; i < land && dsp_n < DSP_MAXI; i++) if (dsp_w[i] > dsp_h[i] && dsp_h[i] >= 640) {
        dsp_w[dsp_n] = dsp_w[i]; dsp_h[dsp_n] = dsp_h[i]; dsp_r[dsp_n] = 1; dsp_n++;
    }
}

static void dsp_select_saved(void)
{
    int sw = dsp_info[4], sh = dsp_info[5], sr = dsp_info[6];
    dsp_sel = 0; dsp_flip = (sr == 3);
    for (int i = 0; i < dsp_n; i++)
        if (dsp_w[i] == sw && dsp_h[i] == sh && (dsp_r[i] ? (sr & 1) : !(sr & 1))) { dsp_sel = i; break; }
}

static void dsp_label(int i, char *s)
{
    s[0] = 0;
    if (i == 0) {
        scat(s, "Auto - the screen's own resolution");
        if (dsp_info[2]) { scat(s, " ("); num(s, dsp_info[2]); scat(s, " x "); num(s, dsp_info[3]); scat(s, ")"); }
        return;
    }
    if (dsp_r[i]) { num(s, dsp_h[i]); scat(s, " x "); num(s, dsp_w[i]); scat(s, "  portrait (screen turned)"); }
    else {
        num(s, dsp_w[i]); scat(s, " x "); num(s, dsp_h[i]);
        if (dsp_w[i] == dsp_info[2] && dsp_h[i] == dsp_info[3]) scat(s, "  - native");
    }
}

/* the list area inside the window */
static void dsp_list_geo(win_t *x, int *ly, int *rows)
{
    int ch = x->h - TITLE_H - 1;
    int top = dsp_trial ? 160 : 92;
    *ly = x->y + TITLE_H + top;
    *rows = (ch - top - 100) / 30;
    if (*rows < 2) *rows = 2;
}

static void dsp_btn_rect(win_t *x, int k, int *bx, int *by, int *bw, int *bh)
{
    int cx = x->x + 1, cy = x->y + TITLE_H, cw = x->w - 2, ch = x->h - TITLE_H - 1;
    *bh = 34; *by = cy + ch - 46;
    if (k == 0) { *bx = cx + cw - 214; *bw = 196; }           /* Apply and restart */
    else if (k == 1) { *bx = cx + 18; *bw = 190; }            /* Turn the other way */
    else if (k == 2) { *bx = cx + 18; *by = cy + 116; *bw = 150; *bh = 34; }   /* Keep */
    else if (k == 3) { *bx = cx + 180; *by = cy + 116; *bw = 170; *bh = 34; } /* Go back */
    else {                                                     /* list Up / Down */
        int ly, rows; dsp_list_geo(x, &ly, &rows);
        *by = ly + rows * 30 + 1; *bh = 24; *bw = 70;
        *bx = cx + cw - 18 - (k == 4 ? 2 * 70 + 8 : 70);
    }
}

static void paint_display(win_t *x, int cx, int cy, int cw, int ch)
{
    char s[96];
    R(cx, cy, cw, ch, P_BODY);
    if (!dsp_ready()) { T(cx + 18, cy + 18, "This kernel has no resolution settings.", P_ORANGE); return; }
    if (!dsp_n) dsp_build();
    T(cx + 18, cy + 14, "Screen resolution", P_TEXT);
    s[0] = 0; scat(s, "Now: "); num(s, dsp_info[0]); scat(s, " x "); num(s, dsp_info[1]);
    scat(s, "    Screen's own: ");
    if (dsp_info[2]) { num(s, dsp_info[2]); scat(s, " x "); num(s, dsp_info[3]); }
    else scat(s, "unknown");
    TW(cx + 18, cy + 40, cw - 36, s, P_MUTED);
    s[0] = 0; scat(s, "Saved: ");
    if (!dsp_info[4]) scat(s, "Auto");
    else if (dsp_info[6] & 1) { num(s, dsp_info[5]); scat(s, " x "); num(s, dsp_info[4]); scat(s, " portrait"); }
    else { num(s, dsp_info[4]); scat(s, " x "); num(s, dsp_info[5]); }
    if (dsp_info[6] == 2) scat(s, " upside down");
    TW(cx + 18, cy + 62, cw - 36, s, P_MUTED);

    if (dsp_trial) {
        int left = (int)(dsp_deadline - api->ms()) / 1000 + 1;
        if (left < 0) left = 0;
        card_frame(cx + 12, cy + 84, cw - 24, 68, P_ACCS, P_ACC);
        s[0] = 0; scat(s, "Keep this resolution?  Going back to Auto in "); num(s, left); scat(s, " s");
        TW(cx + 22, cy + 90, cw - 44, s, P_ACCD);
        int bx, by, bw, bh;
        dsp_btn_rect(x, 2, &bx, &by, &bw, &bh);
        by -= 4;
        card_frame(bx, by, bw, bh - 4, hover == 2402 ? P_HOVER : P_WIN, P_ACC);
        TC(bx, by + 7, bw, "Keep", P_ACC);
        dsp_btn_rect(x, 3, &bx, &by, &bw, &bh);
        by -= 4;
        card_frame(bx, by, bw, bh - 4, hover == 2403 ? P_HOVER : P_WIN, P_BORDER);
        TC(bx, by + 7, bw, "Go back now", P_TEXT);
    }

    int ly, rows;
    dsp_list_geo(x, &ly, &rows);
    if (x->scroll > dsp_n - rows) x->scroll = dsp_n - rows;
    if (x->scroll < 0) x->scroll = 0;
    for (int r = 0; r < rows && x->scroll + r < dsp_n; r++) {
        int i = x->scroll + r, yy = ly + r * 30;
        int sel = i == dsp_sel;
        card_frame(cx + 18, yy, cw - 36, 27, sel ? P_ACCS : (hover == 2500 + r ? P_HOVER : P_WIN),
                   sel ? P_ACC : P_BORDER);
        dsp_label(i, s);
        int now = i > 0 && ((dsp_r[i] ? dsp_h[i] : dsp_w[i]) == dsp_info[0]) &&
                  ((dsp_r[i] ? dsp_w[i] : dsp_h[i]) == dsp_info[1]);
        TW(cx + 30, yy + 6, cw - 130, s, sel ? P_ACCD : P_TEXT);
        if (now) TC(cx + cw - 96, yy + 6, 70, "in use", sel ? P_ACCD : P_GREEN);
    }
    if (dsp_n > rows) {
        s[0] = 0; num(s, x->scroll + 1); scat(s, "-");
        num(s, x->scroll + rows > dsp_n ? dsp_n : x->scroll + rows);
        scat(s, " of "); num(s, dsp_n);
        T(cx + 20, ly + rows * 30 + 6, s, P_MUTED);
        int ux, uy, uw, uh;
        dsp_btn_rect(x, 4, &ux, &uy, &uw, &uh);
        card_frame(ux, uy, uw, uh, hover == 2404 ? P_HOVER : P_WIN, P_BORDER);
        TC(ux, uy + 4, uw, "Up", x->scroll > 0 ? P_TEXT : P_DIM);
        dsp_btn_rect(x, 5, &ux, &uy, &uw, &uh);
        card_frame(ux, uy, uw, uh, hover == 2405 ? P_HOVER : P_WIN, P_BORDER);
        TC(ux, uy + 4, uw, "Down", x->scroll + rows < dsp_n ? P_TEXT : P_DIM);
    }

    TW(cx + 18, cy + ch - 72, cw - 36, dsp_msg[0] ? dsp_msg :
       "Pick a resolution; PicoOS restarts to switch.", dsp_msg[0] ? dsp_msg_col : P_MUTED);
    int bx, by, bw, bh;
    if (dsp_sel > 0 && dsp_r[dsp_sel]) {
        dsp_btn_rect(x, 1, &bx, &by, &bw, &bh);
        card_frame(bx, by, bw, bh, hover == 2401 ? P_HOVER : P_WIN, P_BORDER);
        TC(bx, by + 9, bw, dsp_flip ? "Turned left (click)" : "Turned right (click)", P_TEXT);
    }
    dsp_btn_rect(x, 0, &bx, &by, &bw, &bh);
    card_frame(bx, by, bw, bh, hover == 2400 ? P_ACCS : P_WIN, P_ACC);
    TC(bx, by + 9, bw, "Apply and restart", P_ACC);
}

static int dsp_hit(win_t *x, int px, int py)
{
    int bx, by, bw, bh, ly, rows;
    if (!dsp_ready()) return -1;
    dsp_btn_rect(x, 0, &bx, &by, &bw, &bh);
    if (inside(px, py, bx, by, bw, bh)) return 2400;
    if (dsp_sel > 0 && dsp_r[dsp_sel]) {
        dsp_btn_rect(x, 1, &bx, &by, &bw, &bh);
        if (inside(px, py, bx, by, bw, bh)) return 2401;
    }
    if (dsp_trial) {
        dsp_btn_rect(x, 2, &bx, &by, &bw, &bh);
        if (inside(px, py, bx, by - 4, bw, bh - 4)) return 2402;
        dsp_btn_rect(x, 3, &bx, &by, &bw, &bh);
        if (inside(px, py, bx, by - 4, bw, bh - 4)) return 2403;
    }
    dsp_list_geo(x, &ly, &rows);
    for (int r = 0; r < rows && x->scroll + r < dsp_n; r++)
        if (inside(px, py, x->x + 19, ly + r * 30, x->w - 38, 27)) return 2500 + r;
    if (dsp_n > rows) {
        dsp_btn_rect(x, 4, &bx, &by, &bw, &bh);
        if (inside(px, py, bx, by, bw, bh)) return 2404;
        dsp_btn_rect(x, 5, &bx, &by, &bw, &bh);
        if (inside(px, py, bx, by, bw, bh)) return 2405;
    }
    return -1;
}

static void open_display(void)
{
    dsp_build();
    if (!dsp_trial) dsp_select_saved();
    int id = win_open(W_DISPLAY, 560, 760, 0);
    /* show the chosen row */
    if (id >= 0) {
        int ly, rows; dsp_list_geo(&wins[id], &ly, &rows);
        if (dsp_sel >= rows) wins[id].scroll = dsp_sel - rows + 1;
    }
}

static void dsp_keep(void)
{
    if (api->display_set(dsp_info[4], dsp_info[5], dsp_info[6], 0) >= 0) {
        scpy(dsp_msg, "Kept. This resolution is used from now on.");
        dsp_msg_col = P_GREEN;
    } else {
        scpy(dsp_msg, "Could not save the choice on the stick.");
        dsp_msg_col = P_ORANGE;
    }
    dsp_trial = 0;
    api->display_info(dsp_info);
    int id = win_find(W_DISPLAY); if (id >= 0) damage_win(id);
}

static void dsp_revert(void)
{
    dsp_trial = 0;
    api->display_set(0, 0, 0, 0);
    api->power(1);                          /* restart in Auto */
}

static void dsp_click(int hv)
{
    int id = win_find(W_DISPLAY);
    if (id < 0) return;
    win_t *x = &wins[id];
    if (hv >= 2500 && hv < 2600) {
        int i = x->scroll + hv - 2500;
        if (i >= 0 && i < dsp_n) { dsp_sel = i; dsp_msg[0] = 0; }
    } else if (hv == 2404 || hv == 2405) {
        int ly, rows; dsp_list_geo(x, &ly, &rows);
        x->scroll += hv == 2404 ? -(rows - 1) : rows - 1;   /* clamped when painted */
    } else if (hv == 2401) {
        dsp_flip = !dsp_flip;
    } else if (hv == 2402) {
        dsp_keep(); return;
    } else if (hv == 2403) {
        dsp_revert(); return;
    } else if (hv == 2400 && dsp_sel >= 0 && dsp_sel < dsp_n) {
        int rot = dsp_r[dsp_sel] ? (dsp_flip ? 3 : 1) : 0;
        int w = dsp_w[dsp_sel], h = dsp_h[dsp_sel];
        int r = api->display_set(w, h, rot, dsp_sel > 0 || rot);
        if (r == 0) {
            scpy(dsp_msg, "Saved. Restarting...");
            dsp_msg_col = P_GREEN;
            damage_win(id); flush();
            api->sleep(400);
            api->power(1);
            return;
        }
        if (r == 1) {
            scpy(dsp_msg, "Saved in USB storage (no display.txt): BIOS boots only. Restart to switch.");
            dsp_msg_col = P_ORANGE;
        } else if (r == -2) {
            scpy(dsp_msg, "display.txt on the stick is too small. Write a new PicoOS image.");
            dsp_msg_col = P_ORANGE;
        } else {
            scpy(dsp_msg, "Could not save: the boot stick is read-only or missing.");
            dsp_msg_col = P_ORANGE;
        }
        api->display_info(dsp_info);
    }
    damage_win(id);
}

/* called every frame: the countdown after a restart with a new choice */
static void dsp_service(void)
{
    if (!dsp_trial) return;
    int id = win_find(W_DISPLAY);
    if (id < 0) { dsp_keep(); return; }     /* closed it: evidently it shows fine */
    unsigned now = api->ms();
    if ((int)(now - dsp_deadline) >= 0) { dsp_revert(); return; }
    static unsigned last;
    if (now / 1000 != last / 1000) { last = now; damage_win(id); }
}

static void dsp_startup(void)
{
    if (!dsp_ready()) return;
    dsp_build();
    if (!dsp_info[7]) return;
    dsp_trial = 1;
    dsp_deadline = api->ms() + DSP_TRIAL_MS;
    dsp_select_saved();
    open_display();
}

/* ---- the network window: connect, test, browse ---- */

static char net_msg1[64], net_msg2[64];
static int  net_col = P_MUTED;
static int  net_busy, net_test;

static void net_btn_rect(win_t *x, int i, int *bx, int *by, int *bw, int *bh)
{
    int cx = x->x + 1, cy = x->y + TITLE_H, cw = x->w - 2;
    *bx = cx + 18; *bw = cw - 36; *bh = 36;
    *by = cy + 244 + i * 44;
}

static int  wf_page, wf_count, wf_busy, wf_len;   /* page: 0 off, 1 list, 2 password */
static char wf_list[1700], wf_name[33], wf_pass[64], wf_msg[72];
#define WF_ROWS 8

static const char *wf_item(int i, char *out)
{
    const char *p = wf_list;
    while (i-- > 0) { while (*p && *p != '\n') p++; if (*p) p++; }
    int n = 0;
    while (p[n] && p[n] != '\n' && n < 32) { out[n] = p[n]; n++; }
    out[n] = 0;
    return out;
}

/* rows 0..7, then 8 = back, 9 = scan again / connect */
static void wf_rect(win_t *x, int i, int *bx, int *by, int *bw, int *bh)
{
    int cx = x->x + 1, cy = x->y + TITLE_H, cw = x->w - 2;
    *bx = cx + 18; *bw = cw - 36; *bh = 30; *by = cy + 48 + i * 34;
    if (i >= WF_ROWS) {
        *bw = (cw - 44) / 2; *bx = cx + 18 + (i - WF_ROWS) * (*bw + 8);
        *by = cy + 48 + WF_ROWS * 34 + 8;
    }
}

static void paint_wifi(win_t *x, int cx, int cy)
{
    char name[33], stars[64];
    int bx, by, bw, bh;
    T(cx + 18, cy + 16, wf_page == 1 ? "Choose a Wi-Fi network" : wf_name, P_TEXT);
    if (wf_page == 1)
        for (int i = 0; i < wf_count && i < WF_ROWS; i++) {
            wf_rect(x, i, &bx, &by, &bw, &bh);
            card_frame(bx, by, bw, bh, P_WIN, P_BORDER);
            T(bx + 10, by + 7, wf_item(i, name), P_TEXT);
        }
    else {
        T(cx + 18, cy + 60, "Type the password, then press Enter", P_MUTED);
        int n = wf_len > 40 ? 40 : wf_len;
        for (int i = 0; i < n; i++) stars[i] = '*';
        stars[n] = '_'; stars[n + 1] = 0;
        wf_rect(x, 1, &bx, &by, &bw, &bh);
        card_frame(bx, by, bw, bh, P_WIN, P_ACC);
        T(bx + 10, by + 7, stars, P_TEXT);
    }
    for (int i = WF_ROWS; i < WF_ROWS + 2; i++) {
        wf_rect(x, i, &bx, &by, &bw, &bh);
        card_frame(bx, by, bw, bh, P_WIN, P_ACC);
        TC(bx, by + 7, bw, i == WF_ROWS ? "Back" : wf_page == 1 ? "Scan again" : "Connect", P_ACC);
    }
    T(cx + 18, cy + 48 + WF_ROWS * 34 + 48, wf_msg, P_MUTED);
}

static void wf_say(const char *m)
{
    int i = 0;
    for (; m[i] && i < 71; i++) wf_msg[i] = m[i];
    wf_msg[i] = 0;
}

/* called from the main loop while the kernel works in the background */
static int wf_sent;

static void wf_run(void)
{
    static char out[1700];
    int r;
    out[0] = 0;
    if (!wf_sent) {
        r = api->wifi(wf_busy == 1 ? 0 : 1, wf_name, wf_pass, out, sizeof out);
        wf_sent = 1;
        if (wf_busy == 2) { for (int i = 0; i < 64; i++) wf_pass[i] = 0; wf_len = 0; }
    } else r = api->wifi(2, "", "", out, sizeof out);
    if (r == -2) {                              /* still working */
        int same = 1;
        for (int i = 0; i < 70 && (out[i] || wf_msg[i]); i++) if (out[i] != wf_msg[i]) { same = 0; break; }
        if (out[0] && !same) { wf_say(out); damage_all(); }
        return;
    }
    wf_sent = 0;
    if (wf_busy == 1) {
        for (int i = 0; i < (int)sizeof wf_list - 1; i++) wf_list[i] = out[i];
        wf_count = r > 0 ? r : 0;
        wf_say(r < 0 ? "No supported Wi-Fi chip found" :
               r ? "Click your network" : "No networks found, scan again");
    } else {
        wf_say(r < 0 && !out[0] ? "Could not connect" : out);
        if (!r) {
            wf_page = 0;
            for (int i = 0; i < 63 && (net_msg1[i] = out[i]) != 0; i++) ;
            net_col = P_GREEN;
        }
    }
    wf_busy = 0;
    damage_all();
}

static void wf_start(int what)
{
    wf_busy = what;
    wf_say(what == 1 ? "Scanning, please wait..." : "Connecting, please wait...");
    damage_all();
}

static void wf_open(void)
{
    win_open(W_NET, 460, 520, 0);
    wf_page = 1;
    wf_count = 0;
    wf_start(1);
}

static void wf_click(int i)
{
    if (wf_busy) return;
    if (i == WF_ROWS) { wf_page = wf_page == 2 ? 1 : 0; wf_say(""); }
    else if (i == WF_ROWS + 1) {
        if (wf_page == 1) wf_start(1);
        else wf_start(2);
    } else if (wf_page == 1 && i < wf_count) {
        wf_item(i, wf_name);
        wf_len = 0; wf_pass[0] = 0; wf_page = 2; wf_say("");
    }
    damage_all();
}

static int wf_key(int k)
{
    if (wf_page != 2 || wf_busy) return 0;
    if (k == '\n' || k == '\r') wf_start(2);
    else if (k == 27) wf_page = 1;
    else if (k == '\b') { if (wf_len) wf_pass[--wf_len] = 0; }
    else if (k >= 32 && k < 127 && wf_len < 63) { wf_pass[wf_len++] = k; wf_pass[wf_len] = 0; }
    else return 0;
    damage_all();
    return 1;
}

static void paint_net(win_t *x, int cx, int cy, int cw, int ch)
{
    char st[96];
    R(cx, cy, cw, ch, P_BODY);
    if (wf_page) { paint_wifi(x, cx, cy); return; }
    int have = api->net_status(st, sizeof st);
    int up = have == 0 && !contains(st, "no address");

    card(cx + 18, cy + 18, 16, 16, up ? P_GREEN : (have == 0 ? P_ORANGE : P_DIM));
    T(cx + 44, cy + 16, "Network", P_TEXT);
    if (have < 0) {
        T(cx + 44, cy + 38, "No network card found", P_ORANGE);
        T(cx + 18, cy + 66, "Supported: Intel e1000 family, Realtek 8139/8168.", P_MUTED);
        T(cx + 18, cy + 86, "In QEMU start with:  -nic user,model=e1000", P_MUTED);
    } else {
        T(cx + 44, cy + 38, st, up ? P_TEXT : P_ORANGE);
        T(cx + 18, cy + 66, up ? "Connected. Open the browser or test the link." :
                                  "Press Connect to get an address.", P_MUTED);
        char det[512];
        if (api->net_detail(det, sizeof det) == 0) {
            int ly = cy + 92, st0 = 0;
            for (int i = 0;; i++) {
                if (det[i] == '\n' || det[i] == 0) {
                    char line[72]; int l = i - st0;
                    if (l > 70) l = 70;
                    for (int k = 0; k < l; k++) line[k] = det[st0 + k];
                    line[l] = 0;
                    T(cx + 18, ly, line, P_DIM);
                    ly += 18; st0 = i + 1;
                    if (!det[i]) break;
                }
            }
        }
    }

    static const char *label[4] = { "Connect  (get an address)", "Test connection", "Open Web Browser", "Wi-Fi networks..." };
    for (int i = 0; i < 4; i++) {
        int bx, by, bw, bh;
        net_btn_rect(x, i, &bx, &by, &bw, &bh);
        int on = hover == 1400 + i;
        card_frame(bx, by, bw, bh, on ? P_HOVER : P_WIN, i == 2 ? P_ACC : P_BORDER);
        TC(bx, by + 10, bw, label[i], i == 2 ? P_ACC : P_TEXT);
    }
    int by3, d1, d2, d3;
    net_btn_rect(x, 3, &d1, &by3, &d2, &d3);
    T(cx + 18, by3 + 50, net_msg1, net_col);
    T(cx + 18, by3 + 70, net_msg2, P_MUTED);
}

/* ---- program windows: copy the program's surface into the back buffer ---- */

/* Scale the fixed application surface to the client rectangle. Input and
 * dirty rectangles use exactly the same mapping, including after resizing. */
/* surface + depth together (kernel v37); older kernels: always 8-bit */
static int app_info(win_t *x, u8 **pix, int *sw, int *sh, int *stride, int *bpp)
{
    *bpp = 1;
    if (api->version >= 37 && api->win_info32) return api->win_info32(x->sid, pix, sw, sh, stride, bpp);
    if (x->responsive) return api->win_info_stride(x->sid, pix, sw, sh, stride);
    int r = api->win_info(x->sid, pix, sw, sh); *stride = *sw; return r;
}

static int app_rect(win_t *x, int *ox, int *oy, int *dw, int *dh, int *sw, int *sh)
{
    u8 *pix; int w = 0, h = 0;
    if (api->win_info(x->sid, &pix, &w, &h) < 0 || w <= 0 || h <= 0) return 0;
    *ox = x->x + 1; *oy = x->y + TITLE_H;
    *dw = x->w - 2; *dh = x->h - TITLE_H - 1;
    *sw = w; *sh = h;
    /* A responsive program draws at the real window size: show its pixels
     * 1:1 (clipped) while a resize is catching up, never stretched. */
    if (x->responsive) { if (*dw <= 0 || *dh <= 0) return 0; *dw = w; *dh = h; }
    return *dw > 0 && *dh > 0;
}

/* The colour a program's background most likely has: the most common of a
 * few samples just inside its right edge (left of any scroll bar). */
static int app_fill_colour(const u8 *pix, int sw, int sh, int stride, int bpp)
{
    if (sw <= 0 || sh <= 0) return 15;
    if (bpp == 4) {          /* true colour: return the colour itself (RGBC) */
        const u32 *p = (const u32 *)pix;
        int col = sw > 40 ? sw - 24 : sw - 1;
        u32 v[9], best = p[0]; int bestn = 0;
        for (int k = 0; k < 9; k++) v[k] = p[(sh * (k + 1) / 10) * stride + col];
        for (int a = 0; a < 9; a++) {
            int n = 0;
            for (int b = 0; b < 9; b++) n += v[b] == v[a];
            if (n > bestn) { bestn = n; best = v[a]; }
        }
        return RGBC(best);
    }
    int col = sw > 40 ? sw - 24 : sw - 1, best = pix[0], bestn = 0;
    u8 v[9];
    for (int k = 0; k < 9; k++) v[k] = pix[(sh * (k + 1) / 10) * stride + col];
    for (int a = 0; a < 9; a++) {
        int n = 0;
        for (int b = 0; b < 9; b++) n += v[b] == v[a];
        if (n > bestn) { bestn = n; best = v[a]; }
    }
    return best;
}

/* Resize a responsive program's surface.  The kernel keeps the old pixels,
 * so freshly exposed parts would show black (or stale junk) until the
 * program repaints: paint them in its background colour first. */
static void app_resize(win_t *w)
{
    u8 *pix; int sw, sh, stride, bpp;
    int nw = w->w - 2, nh = w->h - TITLE_H - 1;
    if (app_info(w, &pix, &sw, &sh, &stride, &bpp) < 0) return;
    if (nw == sw && nh == sh) return;
    int fill = app_fill_colour(pix, sw, sh, stride, bpp);
    if (api->win_resize(w->sid, nw, nh) != 0) return;
    /* the program may have switched depth in between: look again */
    if (app_info(w, &pix, &sw, &sh, &stride, &bpp) < 0) return;
    for (int y = 0; y < nh; y++) {
        int from = y < sh ? sw : 0;
        if (bpp == 4) {
            u32 *row = (u32 *)pix + y * stride, v = (fill & 0x1000000) ? CV(fill) : look_app[fill & 255];
            for (int x = from; x < nw; x++) row[x] = v;
        } else {
            u8 *row = pix + y * stride;
            for (int x = from; x < nw; x++) row[x] = (u8)fill;
        }
    }
}

static int app_lut[2048];
__attribute__((optimize("O2"))) static void paint_app(win_t *x, int cx, int cy, int cw, int ch)
{
    u8 *pix; int sw, sh, ox, oy, dw, dh, stride, bpp;
    if (app_info(x, &pix, &sw, &sh, &stride, &bpp) < 0) { R(cx, cy, cw, ch, P_BLACK); return; }
    if (x->responsive) {
        /* only the strips the surface does not cover yet */
        int f = app_fill_colour(pix, sw, sh, stride, bpp);
        if (!(f & 0x1000000)) f = RGBC(look_app[f & 255]);
        if (cw > sw) R(cx + sw, cy, cw - sw, ch, f);
        if (ch > sh) R(cx, cy + sh, sw < cw ? sw : cw, ch - sh, f);
    } else {
        int bx, by, bw, bh, bsw, bsh;
        int cov = app_rect(x, &bx, &by, &bw, &bh, &bsw, &bsh) &&
                  kx0 >= bx && ky0 >= by && kx1 <= bx + bw && ky1 <= by + bh;
        if (!cov) R(cx, cy, cw, ch, P_BLACK);      /* only if the clip touches the borders */
    }
    if (!app_rect(x, &ox, &oy, &dw, &dh, &sw, &sh)) return;

    int x0 = ox > kx0 ? ox : kx0, x1 = ox + dw < kx1 ? ox + dw : kx1;
    int y0 = oy > ky0 ? oy : ky0, y1 = oy + dh < ky1 ? oy + dh : ky1;
    if (x0 < cx) x0 = cx;
    if (y0 < cy) y0 = cy;
    if (x1 > cx + cw) x1 = cx + cw;
    if (y1 > cy + ch) y1 = cy + ch;
    if (x0 >= x1 || y0 >= y1) return;

    /* Native-size surfaces are overwhelmingly common. Avoid a division for
     * every pixel, which makes live dragging painfully slow at high resolution. */
    if (bpp == 4) {                       /* a true-colour program: straight copy */
        const u32 *p32 = (const u32 *)pix;
        if (dw == sw && dh == sh) {
            for (int y = y0; y < y1; y++) {
                const u32 *src = p32 + (y - oy) * stride + (x0 - ox);
                u32 *dst = bb + y * W + x0;
                int n = x1 - x0;
                __asm__ volatile("cld; rep movsl" : "+S"(src), "+D"(dst), "+c"(n) : : "memory");
            }
        } else {
            int n = x1 - x0; if (n > 2048) n = 2048;
            for (int i = 0; i < n; i++) app_lut[i] = (x0 + i - ox) * sw / dw;
            for (int y = y0; y < y1; y++) {
                const u32 *src = p32 + ((y - oy) * sh / dh) * stride;
                u32 *dst = bb + y * W + x0;
                for (int i = 0; i < n; i++) dst[i] = src[app_lut[i]];
            }
        }
        return;
    }
    if (dw == sw && dh == sh) {
        for (int y = y0; y < y1; y++) {
            const u8 *src = pix + (y - oy) * stride + (x0 - ox);
            u32 *dst = bb + y * W + x0;
            for (int px = x0; px < x1; px++) *dst++ = look_app[*src++];
        }
    } else {
        /* scaled: one division per column (table) and per row, not per pixel */
        int n = x1 - x0; if (n > 2048) n = 2048;
        for (int i = 0; i < n; i++) app_lut[i] = (x0 + i - ox) * sw / dw;
        for (int y = y0; y < y1; y++) {
            const u8 *src = pix + ((y - oy) * sh / dh) * stride;
            u32 *dst = bb + y * W + x0;
            for (int i = 0; i < n; i++) dst[i] = look_app[src[app_lut[i]]];
        }
    }
}

static void caption_x(int bx, int by, int kind, int c)   /* the close cross */
{
    (void)kind;
    for (int i = 0; i < 10; i++) {
        R(bx + i, by + i, 2, 2, c);
        R(bx + 9 - i, by + i, 2, 2, c);
    }
}

#include "menu_users.h"

static void paint_window(int id, int active)
{
    win_t *x = &wins[id];
    int r = x->max ? 0 : 12;
    if (x->type == W_APP) {
        /* Fast path: the dirty rectangle is inside the program's own pixels
         * (clear of the rounded bottom corners), so shadow, frame, title bar
         * and the background fill would all be painted over. Copy only the
         * program surface. */
        int fx = x->x + 1, fy = x->y + TITLE_H, fw = x->w - 2, fh = x->h - TITLE_H - 1 - (x->max ? 0 : r);
        if (kx0 >= fx && ky0 >= fy && kx1 <= fx + fw && ky1 <= fy + fh) {
            paint_app(x, x->x + 1, x->y + TITLE_H, x->w - 2, x->h - TITLE_H - 1);
            return;
        }
    }
    u32 sv[4][RMAX * RMAX];
    if (!x->max) ax_shadow(x->x, x->y, x->w, x->h, r, active ? 14 : 9, active ? 7 : 4, active ? 120 : 70);
    corners_save(x->x, x->y, x->w, x->h, r, sv);
    R(x->x, x->y, x->w, x->h, P_WIN);
    {   /* pale glass title bar */
        const int *g = active ? g_title : g_titlein;
        for (int j = 0; j < TITLE_H; j++) R(x->x + 1, x->y + j, x->w - 2, 1, g[j]);
        R(x->x, x->y, 1, TITLE_H, active ? c_bord_a : c_bord_i);
        R(x->x + x->w - 1, x->y, 1, TITLE_H, active ? c_bord_a : c_bord_i);
    }
    win_icon(x, x->x + 10, x->y + 6, 18);
    TW(x->x + 36, x->y + 7, x->w - 146, win_title(x), active ? P_TEXT : P_MUTED);
    {   /* title bar buttons: smooth, round hover discs, a red close */
        u32 ink = look32[active ? P_TEXT : P_MUTED], inkh = look32[P_ACCD];
        int by = x->y + TITLE_H / 2;
        {   /* minimise */
            int hv2 = hover == 1100 + id, bx = x->x + x->w - 75;
            if (hv2) ax_rr(bx - 13, by - 13, 26, 26, 13, 0x000000, 28);
            ax_seg((bx - 5) * 16, (by + 3) * 16, (bx + 5) * 16, (by + 3) * 16, 28, hv2 ? inkh : ink, 255);
        }
        {   /* maximise / restore */
            int hv2 = hover == 1300 + id, bx = x->x + x->w - 45;
            u32 c = hv2 ? inkh : ink;
            if (hv2) ax_rr(bx - 13, by - 13, 26, 26, 13, 0x000000, 28);
            if (!x->max) { ax_outline(bx - 5, by - 5, 11, 11, 3, c, 255); ax_outline(bx - 5, by - 5, 11, 11, 3, c, 255); }
            else { ax_outline(bx - 2, by - 6, 9, 9, 2, c, 255); ax_outline(bx - 6, by - 2, 9, 9, 2, c, 255); }
        }
        {   /* close */
            int hv2 = hover == 1000 + id, bx = x->x + x->w - 15;
            if (hv2) ax_rr(bx - 13, by - 13, 26, 26, 13, 0xE5484D, 255);
            u32 c = hv2 ? 0xFFFFFF : ink;
            ax_seg((bx - 4) * 16, (by - 4) * 16, (bx + 4) * 16, (by + 4) * 16, 28, c, 255);
            ax_seg((bx + 4) * 16, (by - 4) * 16, (bx - 4) * 16, (by + 4) * 16, 28, c, 255);
        }
    }
    int cx = x->x + 1, cy = x->y + TITLE_H, cw = x->w - 2, ch = x->h - TITLE_H - 1;
    /* Prevent controls in small built-in windows painting over neighbours. */
    int clipx0 = kx0, clipy0 = ky0, clipx1 = kx1, clipy1 = ky1;
    if (kx0 < cx) kx0 = cx;
    if (ky0 < cy) ky0 = cy;
    if (kx1 > cx + cw) kx1 = cx + cw;
    if (ky1 > cy + ch) ky1 = cy + ch;
    switch (x->type) {
    case W_FILES: paint_files(x, cx, cy, cw, ch); break;
    case W_NOTE:  paint_note(x, cx, cy, cw, ch); break;
    case W_SYS:   paint_sys(x, cx, cy, cw, ch); break;
    case W_USB:   paint_usb(x, cx, cy, cw, ch); break;
    case W_ABOUT: paint_about(x, cx, cy, cw, ch); break;
    case W_USERS: paint_users(x, cx, cy, cw, ch); break;
    case W_TASK: paint_taskmgr(x, cx, cy, cw, ch); break;
    case W_CALC: paint_calc(x, cx, cy, cw, ch); break;
    case W_SETTINGS: paint_settings(x, cx, cy, cw, ch); break;
    case W_DISPLAY: paint_display(x, cx, cy, cw, ch); break;
    case W_COLORS: paint_colors(x, cx, cy, cw, ch); break;
    case W_WALLPAPER: paint_wallpaper_gallery(x, cx, cy, cw, ch); break;
    case W_ERROR: paint_launch_error(x, cx, cy, cw, ch); break;
    case W_WIDGETS: paint_widgets_win(x, cx, cy, cw, ch); break;
    case W_APP:   paint_app(x, cx, cy, cw, ch); break;
    case W_NET:   paint_net(x, cx, cy, cw, ch); break;
    }
    kx0 = clipx0; ky0 = clipy0; kx1 = clipx1; ky1 = clipy1;
    corners_restore(x->x, x->y, x->w, x->h, r, sv);
    rr_ring(x->x, x->y, x->w, x->h, r, active ? c_bord_a : c_bord_i);
}

/* ---- desktop: wallpaper, icons, clock widget ---- */

static void paint_wallpaper(void)
{
    for (int y = ky0; y < ky1; y++) {
        u32 *d = bb + y * W + kx0, *s = wp + y * W + kx0;
        for (int i = kx0; i < kx1; i++) *d++ = *s++;
    }
}

#define ICON_DMG_W 88     /* x - 8 .. x + 80: highlight, label and shadow */
#define ICON_DMG_H 96     /* y - 8 .. y + 88: two label lines and shadow */
static void paint_icons(void)
{
    for (int i = 0; i < icon_count; i++) {
        if (!icon_visible(i)) continue;
        int x, y;
        icon_pos(i, &x, &y);
        if (!(x - 8 < kx1 && x - 8 + ICON_DMG_W > kx0 && y - 8 < ky1 && y - 8 + ICON_DMG_H > ky0)) continue;
        if (i == desk_sel) { ax_rr(x - 6, y - 6, 76, 82, 14, acc_rgb, 84); ax_outline(x - 6, y - 6, 76, 82, 14, 0xFFFFFF, 120); }
        else if (hover == 500 + i) { ax_rr(x - 6, y - 6, 76, 82, 14, 0xFFFFFF, 44); ax_outline(x - 6, y - 6, 76, 82, 14, 0xFFFFFF, 70); }
        {
            int ix = x + 8, iy = y + 1, is = 48;
            switch (i) {
            case 0: ax_icon(AX_PC, ix, iy, is, -1); break;
            case 1: ax_icon(AX_FOLDER, ix, iy, is, -1); break;
            case 2: ax_icon(AX_USB, ix, iy, is, -1); break;
            case 3: ax_icon(AX_TERM, ix, iy, is, -1); break;
            case 4: ax_icon(AX_APPS, ix, iy, is, -1); break;
            case 5: ax_icon(AX_NET, ix, iy, is, -1); break;
            case 6: ax_icon(AX_BROWSER, ix, iy, is, -1); break;
            case 7: ax_icon(AX_STORE, ix, iy, is, -1); break;
            default:
                if (i >= BASE_ICON && icon_txt[i]) ax_icon(AX_NOTE, ix, iy, is, -1);
                else if (i >= BASE_ICON && seq(icon_prog[i], "TinyTown.pico")) ax_icon(AX_PHOTO, ix, iy, is, 5);
                else if (i >= BASE_ICON) prog_icon(icon_prog[i], ix, iy, is);
                else ax_icon(AX_APPS, ix, iy, is, -1);
                break;
            }
        }
        {
            char l1[11], l2[11];
            ax_split(icon_name[i], l1, l2, 9);
            ax_text_cs(x - 6, 76, y + 54, l1, 0xFFFFFF);
            if (l2[0]) ax_text_cs(x - 6, 76, y + 70, l2, 0xFFFFFF);
        }
    }
    if (icon_save_warning) {
        R(8,H-TB_H-26,330,22,P_TASK);
        T(14,H-TB_H-23,"Icon positions not saved to USB.",P_ORANGEL);
    }
    if (icon_pages() > 1) {
        int x = W - 152, y = 130;
        card_frame(x, y, 136, 32, P_WIN, P_BORDER);
        T(x + 8, y + 8, "<", P_ACC);
        char b[24]; b[0] = 0; num(b, icon_page + 1); scat(b, " / "); num(b, icon_pages());
        TC(x + 25, y + 8, 80, b, P_TEXT);
        T(x + 115, y + 8, ">", P_ACC);
    }
}

static const char *const mon_name[12] = { "Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec" };
static const char *const day_name[7] = { "Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday" };

/* ---- desktop widgets: Settings > Edit desktop ----------------------------
 * Nothing is on the desktop by default.  The Edit desktop window adds or
 * removes widgets and changes their size; while it is open the widgets can
 * be dragged around and resized with the handle in their bottom-right
 * corner.  The layout is kept in widgets.cfg when USB persistence works. */
static const char *const wid_name[NWID] = {
    "Digital clock", "Analog clock", "Calendar", "System monitor", "Network status"
};
static const char *const wid_size_name[WID_SIZES + 1] = { "", "Small", "Medium", "Large", "Extra large" };

static int wid_editing(void) { return win_find(W_WIDGETS) >= 0; }
static int wid_txt(int s) { return s >= 3 ? 2 : 1; }          /* small-text scale */

static void wid_dims(int t, int s, int *w, int *h)
{
    int c = wid_txt(s);
    switch (t) {
    case WG_CLOCK: { int k = s + 1; *w = 5 * 8 * k + 48; *h = 16 * k + 16 * c + 44; break; }
    case WG_ANALOG: *w = *h = 70 + s * 40; break;
    case WG_CAL: {
        static const int cwid[5] = { 0, 22, 30, 40, 50 }, rh[5] = { 0, 18, 22, 36, 42 };
        *w = cwid[s] * 7 + 24; *h = 22 + 16 * c + 8 + 7 * rh[s]; break;
    }
    case WG_SYS: *w = 140 + 50 * s; *h = 22 + 16 * c + 2 * (16 * c + 8 * c + 16); break;
    default:     *w = 160 + 60 * s; *h = 24 + 3 * (16 * c + 8); break;
    }
}

static int wid_rect(int i, int *x, int *y, int *w, int *h)
{
    if (i < 0 || i >= NWID || !wid[i].on) return 0;
    wid_dims(i, wid[i].size, w, h);
    *x = wid[i].x; *y = wid[i].y;
    return 1;
}

static void damage_widget(int i)
{
    int x, y, w, h;
    if (wid_rect(i, &x, &y, &w, &h)) damage(x - 18, y - 18, w + 36, h + 44);
}
static void damage_widgets(void) { for (int i = 0; i < NWID; i++) damage_widget(i); }

static void wid_clamp(int i)
{
    int w, h;
    wid_dims(i, wid[i].size, &w, &h);
    int maxx = W - w - 4, maxy = H - TB_H - h - 4;
    if (maxx < 4) maxx = 4; if (maxy < 4) maxy = 4;
    if (wid[i].x > maxx) wid[i].x = maxx;
    if (wid[i].y > maxy) wid[i].y = maxy;
    if (wid[i].x < 4) wid[i].x = 4;
    if (wid[i].y < 4) wid[i].y = 4;
}

/* a new widget gets the free spot nearest the top-right corner that covers
 * neither another widget nor a desktop icon (icons are ignored on screens
 * too small for that) */
static int wid_spot_free(int i, int x, int y, int w, int h, int icons)
{
    for (int j = 0; j < NWID; j++) {
        int ox, oy, ow, oh;
        if (j == i || !wid_rect(j, &ox, &oy, &ow, &oh)) continue;
        if (x < ox + ow + 12 && ox < x + w + 12 && y < oy + oh + 12 && oy < y + h + 12) return 0;
    }
    for (int k = 0; icons && k < icon_count; k++) {
        int ix, iy;
        icon_pos(k, &ix, &iy);
        if (x < ix + 80 && ix - 12 < x + w && y < iy + 84 && iy - 12 < y + h) return 0;
    }
    return 1;
}
static void wid_place(int i)
{
    int w, h;
    wid_dims(i, wid[i].size, &w, &h);
    for (int icons = 1; icons >= 0; icons--)
        for (int x = W - w - 16; x >= 4; x -= 16)
            for (int y = 16; y + h <= H - TB_H - 4; y += 8)
                if (wid_spot_free(i, x, y, w, h, icons)) { wid[i].x = x; wid[i].y = y; return; }
    wid[i].x = W - w - 16; wid[i].y = 16;
    wid_clamp(i);
}

/* after a widget grew, move the widgets it now covers out of the way */
static void wid_resolve(int i)
{
    int x, y, w, h;
    if (!wid_rect(i, &x, &y, &w, &h)) return;
    for (int j = 0; j < NWID; j++) {
        int ox, oy, ow, oh;
        if (j == i || !wid_rect(j, &ox, &oy, &ow, &oh)) continue;
        if (x < ox + ow && ox < x + w && y < oy + oh && oy < y + h) {
            damage_widget(j); wid_place(j); damage_widget(j);
        }
    }
}

static int wid_save(void)
{
    char cfg[160], check[160];
    char status[64];
    if (!api->persistence || api->persistence(status, sizeof status) <= 0) return -1;
    cfg[0] = 0; scat(cfg, "WIDGETS 1\n");
    for (int i = 0; i < NWID; i++) {
        num(cfg, wid[i].on); scat(cfg, " "); num(cfg, wid[i].x); scat(cfg, " ");
        num(cfg, wid[i].y); scat(cfg, " "); num(cfg, wid[i].size); scat(cfg, "\n");
    }
    int n = slen(cfg);
    if (api->fs_write("widgets.cfg", cfg, (u32)n) != n) return -1;
    if (api->fs_read("widgets.cfg", check, (u32)sizeof check) != n) return -1;
    for (int i = 0; i < n; i++) if (check[i] != cfg[i]) return -1;
    return 0;
}
static void wid_commit(void)
{
    wid_save_state = wid_save() == 0 ? 1 : -1;
    int id = win_find(W_WIDGETS);
    if (id >= 0) damage_win(id);
}

static int wid_int(const char *s, int n, int *at, int *v)
{
    int x = 0, d = 0;
    while (*at < n && (s[*at] == ' ' || s[*at] == '\n')) (*at)++;
    while (*at < n && s[*at] >= '0' && s[*at] <= '9' && d < 6) { x = x * 10 + s[(*at)++] - '0'; d++; }
    if (!d) return -1;
    *v = x; return 0;
}
static void wid_load(void)
{
    for (int i = 0; i < NWID; i++) { wid[i].on = 0; wid[i].size = 2; wid_place(i); }
    char cfg[160];
    int n = api->fs_read("widgets.cfg", cfg, (u32)sizeof cfg);
    static const char magic[] = "WIDGETS 1\n";
    if (n < 10 || n >= (int)sizeof cfg) return;
    for (int i = 0; i < 10; i++) if (cfg[i] != magic[i]) return;
    int at = 10;
    widget_t tmp[NWID];
    for (int i = 0; i < NWID; i++) {
        if (wid_int(cfg, n, &at, &tmp[i].on) || wid_int(cfg, n, &at, &tmp[i].x) ||
            wid_int(cfg, n, &at, &tmp[i].y) || wid_int(cfg, n, &at, &tmp[i].size)) return;
        if (tmp[i].on > 1 || tmp[i].size < 1 || tmp[i].size > WID_SIZES) return;
    }
    for (int i = 0; i < NWID; i++) { wid[i] = tmp[i]; wid_clamp(i); }
}

/* sin(i * 6 degrees) * 1024 for one quadrant; i = 0 is twelve o'clock */
static int sin60(int i)
{
    static const short q[16] = { 0, 107, 213, 316, 416, 512, 602, 685, 761, 828, 887, 935, 974, 1002, 1018, 1024 };
    i %= 60; if (i < 0) i += 60;
    if (i <= 15) return q[i];
    if (i <= 30) return q[30 - i];
    if (i <= 45) return -q[i - 30];
    return -q[60 - i];
}
static void thick_line(int x0, int y0, int x1, int y1, int t, int col)
{
    int dx = x1 - x0, dy = y1 - y0;
    int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    int steps = ax > ay ? ax : ay;
    if (steps < 1) steps = 1;
    for (int q = 0; q <= steps; q++)
        R(x0 + dx * q / steps - t / 2, y0 + dy * q / steps - t / 2, t, t, col);
}
static void disc(int cx, int cy, int r, int col)
{
    for (int yy = -r; yy <= r; yy++) {
        int hw = isqrt_i((unsigned)(r * r - yy * yy));
        R(cx - hw, cy + yy, 2 * hw + 1, 1, col);
    }
}

static void disc_lut(int cx, int cy, int r, const tint_t *lut)
{
    for (int yy = -r; yy <= r; yy++) {
        int py = cy + yy;
        if (py < ky0 || py >= ky1) continue;
        int hw = isqrt_i((unsigned)(r * r - yy * yy));
        int x0 = cx - hw, x1 = cx + hw + 1;
        if (x0 < kx0) x0 = kx0; if (x1 > kx1) x1 = kx1;
        for (int px = x0; px < x1; px++) bb[py * W + px] = tint32(bb[py * W + px], lut);
    }
}
static int day_of_week(int y, int mo, int d)              /* 0 = Sunday */
{
    static const int tt[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    int mi = mo >= 1 && mo <= 12 ? mo - 1 : 0;
    int yy = mo < 3 ? y - 1 : y;
    return (yy + yy / 4 - yy / 100 + yy / 400 + tt[mi] + d) % 7;
}
static int days_in_month(int y, int mo)
{
    static const int dm[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (mo == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return mo >= 1 && mo <= 12 ? dm[mo - 1] : 30;
}
static void TBC(int x, int y, int w, const char *s, int fg, int k)   /* centred big text */
{
    TB(x + (w - slen(s) * 8 * k) / 2, y, s, fg, k);
}
static void TBW(int x, int y, int w, const char *s, int fg, int k)   /* clipped big text */
{
    char b[48]; int n = w / (8 * k), i = 0;
    if (n > 46) n = 46;
    while (s[i] && i < n) { b[i] = s[i]; i++; }
    b[i] = 0;
    TB(x, y, b, fg, k);
}

static void paint_one_widget(int i)
{
    int x, y, w, h;
    if (!wid_rect(i, &x, &y, &w, &h)) return;
    if (!(x - 4 < kx1 && x + w + 8 > kx0 && y - 4 < ky1 && y + h + 8 > ky0)) return;
    int s = wid[i].size, c = wid_txt(s);
    int hh, mm, ss, yr, mo, d;
    api->clock(&hh, &mm, &ss, &yr, &mo, &d);
    int mi = mo >= 1 && mo <= 12 ? mo - 1 : 0;
    if (i != WG_ANALOG) {
        shadow_rr(x, y, w, h, 10, 4);
        rr_g(x, y, w, h, 10, g_card, GN);
        rr_ring(x, y, w, h, 10, c_bord_i);
        R(x + 12, y + 1, w - 24, 1, P_WHITE);
    }
    char line[48]; line[0] = 0;
    switch (i) {
    case WG_CLOCK: {
        int k = s + 1;
        star(x + 14, y + 14, 6, P_ACC);
        char t[8];
        t[0] = (char)('0' + hh / 10); t[1] = (char)('0' + hh % 10); t[2] = ':';
        t[3] = (char)('0' + mm / 10); t[4] = (char)('0' + mm % 10); t[5] = 0;
        TBC(x, y + 18, w, t, P_TEXT, k);
        scat(line, day_name[day_of_week(yr, mo, d)]); scat(line, " "); num(line, d);
        scat(line, " "); scat(line, mon_name[mi]);
        if (slen(line) * 8 * c > w - 8) { line[0] = 0; num(line, d); scat(line, " "); scat(line, mon_name[mi]); }
        TBC(x, y + 18 + 16 * k + 10, w, line, P_MUTED, c);
        break;
    }
    case WG_ANALOG: {
        int r = w / 2 - 4, cx = x + w / 2, cy = y + h / 2;
        disc_lut(cx + 2, cy + 4, r + 1, lut_dark[1]);                 /* soft drop shadow */
        disc(cx, cy, r, c_bord_i);
        disc(cx, cy, r - 2, P_WIN);
        for (int p = 0; p < 60; p += 5) {
            int big = p % 15 == 0, len = big ? r / 6 : r / 10, t = big ? 3 + s / 2 : 2;
            int ox = cx + (r - 6) * sin60(p) / 1024, oy = cy - (r - 6) * sin60(p + 15) / 1024;
            int ix = cx + (r - 6 - len) * sin60(p) / 1024, iy = cy - (r - 6 - len) * sin60(p + 15) / 1024;
            thick_line(ix, iy, ox, oy, t, big ? P_TEXT : P_DIM);
        }
        int hp = (hh % 12) * 5 + mm / 12;
        int hl = r * 5 / 10, ml = r * 8 / 10, ht = 3 + s, mt = 2 + s / 2;
        thick_line(cx, cy, cx + hl * sin60(hp) / 1024, cy - hl * sin60(hp + 15) / 1024, ht, P_TEXT);
        thick_line(cx, cy, cx + ml * sin60(mm) / 1024, cy - ml * sin60(mm + 15) / 1024, mt, P_TEXT);
        disc(cx, cy, 3 + s, P_ACC);
        break;
    }
    case WG_CAL: {
        static const int cwid[5] = { 0, 22, 30, 40, 50 }, rh[5] = { 0, 18, 22, 36, 42 };
        int cw = cwid[s], r = rh[s];
        scat(line, mon_name[mi]); scat(line, " "); num(line, yr);
        TBC(x, y + 12, w, line, P_TEXT, c);
        static const char *const wk = "MTWTFSS";
        int gy = y + 12 + 16 * c + 8, gx = x + 12;
        for (int k = 0; k < 7; k++) {
            char b[2]; b[0] = wk[k]; b[1] = 0;
            TBC(gx + k * cw, gy + (r - 16 * c) / 2, cw, b, k >= 5 ? P_ACC : P_MUTED, c);
        }
        int first = (day_of_week(yr, mo, 1) + 6) % 7;                 /* Monday first */
        int n = days_in_month(yr, mo);
        for (int dd = 1; dd <= n; dd++) {
            int cell = first + dd - 1, col = cell % 7, row = cell / 7;
            int cx0 = gx + col * cw, cy0 = gy + r + row * r;
            char b[4]; b[0] = 0; num(b, dd);
            if (dd == d) {
                int rr0 = (r < cw ? r : cw) - 2, rad = rr0 / 2 > RMAX ? RMAX : rr0 / 2;
                rr(cx0 + (cw - rr0) / 2, cy0 + 1, rr0, r - 2, rad, P_ACC);
                TBC(cx0, cy0 + (r - 16 * c) / 2, cw, b, P_WHITE, c);
            } else TBC(cx0, cy0 + (r - 16 * c) / 2, cw, b, col >= 5 ? P_ACCD : P_TEXT, c);
        }
        break;
    }
    case WG_SYS: {
        pico_mem_t m; api->meminfo(&m);
        u32 mb_used = m.used >> 20, mb_total = m.total >> 20;
        int ram = m.total ? (int)((m.used >> 10) * 100 / ((m.total >> 10) ? (m.total >> 10) : 1)) : 0;
        int cpu = hist_n ? cpu_hist[(hist_head - 1 + GRAPH_N) % GRAPH_N] : 0;
        TB(x + 14, y + 12, "System", P_TEXT, c);
        int yy = y + 12 + 16 * c + 10;
        for (int k = 0; k < 2; k++) {
            int v = k ? ram : cpu;
            if (v < 0) v = 0; if (v > 100) v = 100;
            line[0] = 0;
            if (k) { scat(line, "Memory "); num(line, (int)mb_used); scat(line, " / "); num(line, (int)mb_total); scat(line, " MB"); }
            else { scat(line, "CPU "); num(line, v); scat(line, "%"); }
            if (slen(line) * 8 * c > w - 28 && k) { line[0] = 0; scat(line, "Memory "); num(line, v); scat(line, "%"); }
            TB(x + 14, yy, line, P_MUTED, c);
            int bw = w - 28, bh = 8 * c;
            rr(x + 14, yy + 16 * c + 4, bw, bh, bh / 2, P_ALT);
            if (v || (k && m.used)) rr(x + 14, yy + 16 * c + 4, bw * v / 100 < bh ? bh : bw * v / 100, bh, bh / 2,
                      v > 85 ? P_RED : k ? P_PURPLE : P_GREEN);
            yy += 16 * c + 8 * c + 16;
        }
        break;
    }
    case WG_NET: {
        char st[64]; st[0] = 0;
        int have = api->net_status(st, sizeof st);
        int up = have == 0 && !contains(st, "no address");
        int col = up ? P_GREEN : (have == 0 ? P_ORANGE : P_DIM);
        rr(x + 14, y + 14 + 4 * c, 8 * c, 8 * c, 4 * c, col);
        TB(x + 14 + 14 * c, y + 12, "Network", P_TEXT, c);
        TBW(x + 14, y + 12 + 16 * c + 10, w - 28, up ? "Connected" : have == 0 ? "No address yet" : "No network", up ? P_GREEN : P_MUTED, c);
        TBW(x + 14, y + 12 + 2 * (16 * c + 8) + 2, w - 28, have == 0 ? st : "Check the cable", P_MUTED, c);
        break;
    }
    }
    if (wid_editing()) {                      /* edit mode: outline and resize handle */
        rr_ring(x - 3, y - 3, w + 6, h + 6, 12, P_ACC);
        rr_ring(x - 2, y - 2, w + 4, h + 4, 11, P_ACC);
        int hx = x + w - 14, hy = y + h - 14;
        rr(hx, hy, 16, 16, 4, P_ACC);
        R(hx + 4, hy + 10, 8, 2, P_WHITE); R(hx + 10, hy + 4, 2, 8, P_WHITE);
    }
}
static void paint_widgets(void) { for (int i = 0; i < NWID; i++) paint_one_widget(wid_z[i]); }
static void wid_raise(int w)
{
    int j = 0;
    for (int i = 0; i < NWID; i++) if (wid_z[i] != w) wid_z[j++] = wid_z[i];
    wid_z[NWID - 1] = w;
    damage_widget(w);
}

/* hit test on the desktop (edit mode only): 2100+i resize handle, 2000+i move */
static int wid_hit(int px, int py)
{
    if (!wid_editing()) return -1;
    for (int zi = NWID - 1; zi >= 0; zi--) {
        int i = wid_z[zi], x, y, w, h;
        if (!wid_rect(i, &x, &y, &w, &h)) continue;
        if (inside(px, py, x + w - 18, y + h - 18, 24, 24)) return 2100 + i;
        if (inside(px, py, x, y, w, h)) return 2000 + i;
    }
    return -1;
}

/* the Edit desktop window: k = 0 add/remove, 1 smaller, 2 bigger; i = NWID: Done */
static void wid_btn_rect(win_t *x, int i, int k, int *bx, int *by, int *bw, int *bh)
{
    int cx = x->x + 1, cy = x->y + TITLE_H, cw = x->w - 2, ch = x->h - TITLE_H - 1;
    if (i >= NWID) { *bx = cx + cw - 124; *by = cy + ch - 44; *bw = 108; *bh = 30; return; }
    int ry = cy + 66 + i * 46, addx = cx + cw - 124, plusx = addx - 42, minusx = plusx - 140;
    *by = ry + 6; *bh = 28;
    if (k == 0) { *bx = addx; *bw = 108; }
    else if (k == 1) { *bx = minusx; *bw = 32; }
    else { *bx = plusx; *bw = 32; }
}
static int wid_win_hit(win_t *x, int px, int py)
{
    int bx, by, bw, bh;
    for (int i = 0; i < NWID; i++)
        for (int k = 0; k < 3; k++) {
            wid_btn_rect(x, i, k, &bx, &by, &bw, &bh);
            if (inside(px, py, bx, by, bw, bh)) return 2200 + i * 4 + k;
        }
    wid_btn_rect(x, NWID, 0, &bx, &by, &bw, &bh);
    if (inside(px, py, bx, by, bw, bh)) return 2290;
    return -1;
}

static void paint_widgets_win(win_t *x, int cx, int cy, int cw, int ch)
{
    R(cx, cy, cw, ch, P_BODY);
    T(cx + 16, cy + 12, "Add widgets to your desktop and choose their size.", P_TEXT);
    T(cx + 16, cy + 32, W < 1000 ? "Minimise this window, then drag widgets or their blue corner."
                                 : "Drag a widget to move it; drag its blue corner to resize.", P_MUTED);
    for (int i = 0; i < NWID; i++) {
        int ry = cy + 66 + i * 46, bx, by, bw, bh;
        card_frame(cx + 12, ry, cw - 24, 40, wid[i].on ? P_ACCS : P_WIN, wid[i].on ? P_ACC : P_BORDER);
        T(cx + 24, ry + 12, wid_name[i], P_TEXT);
        wid_btn_rect(x, i, 1, &bx, &by, &bw, &bh);
        card_frame(bx, by, bw, bh, hover == 2201 + i * 4 ? P_HOVER : P_WIN, P_BORDER);
        TC(bx, by + 6, bw, "-", wid[i].size > 1 ? P_TEXT : P_DIM);
        TC(bx + bw, by + 6, 108, wid_size_name[wid[i].size], P_TEXT);
        wid_btn_rect(x, i, 2, &bx, &by, &bw, &bh);
        card_frame(bx, by, bw, bh, hover == 2202 + i * 4 ? P_HOVER : P_WIN, P_BORDER);
        TC(bx, by + 6, bw, "+", wid[i].size < WID_SIZES ? P_TEXT : P_DIM);
        wid_btn_rect(x, i, 0, &bx, &by, &bw, &bh);
        if (wid[i].on) {
            card_frame(bx, by, bw, bh, hover == 2200 + i * 4 ? P_HOVER : P_WIN, P_RED);
            TC(bx, by + 6, bw, "Remove", P_RED);
        } else {
            card_frame(bx, by, bw, bh, hover == 2200 + i * 4 ? P_ACCS : P_WIN, P_ACC);
            TC(bx, by + 6, bw, "Add", P_ACCD);
        }
    }
    int bx, by, bw, bh;
    wid_btn_rect(x, NWID, 0, &bx, &by, &bw, &bh);
    card_frame(bx, by, bw, bh, hover == 2290 ? P_ACCS : P_WIN, P_ACC);
    TC(bx, by + 7, bw, "Done", P_ACCD);
    if (wid_save_state > 0) T(cx + 16, cy + ch - 37, "Saved in widgets.cfg.", P_GREEN);
    else if (wid_save_state < 0) T(cx + 16, cy + ch - 37, "Not saved (no USB storage).", P_ORANGE);
    else T(cx + 16, cy + ch - 37, "Changes are saved on USB storage.", P_MUTED);
}

static void open_edit_desktop(void)
{
    wid_save_state = 0;
    int h = 66 + NWID * 46 + 60 + TITLE_H + 1;
    win_open(W_WIDGETS, 600, h, 0);
    damage_all();
}

static void wid_action(int hv)
{
    if (hv == 2290) { int id = win_find(W_WIDGETS); if (id >= 0) win_close(id); damage_all(); return; }
    int i = (hv - 2200) / 4, k = (hv - 2200) % 4;
    if (i < 0 || i >= NWID) return;
    damage_widget(i);
    if (k == 0) {
        wid[i].on = !wid[i].on;
        if (wid[i].on) { wid_place(i); wid_raise(i); }
    } else {
        int ns = wid[i].size + (k == 1 ? -1 : 1);
        if (ns < 1 || ns > WID_SIZES) return;
        int ow, oh, nw, nh;
        wid_dims(i, wid[i].size, &ow, &oh);
        wid_dims(i, ns, &nw, &nh);
        if (wid[i].x + ow >= W - 40) wid[i].x += ow - nw;     /* right column: keep the right edge */
        wid[i].size = ns;
        wid_clamp(i);
        if (wid[i].on) wid_resolve(i);
    }
    damage_widget(i);
    wid_commit();
}

/* ---- taskbar ---- */

static void audio_popup_rect(int *px, int *py, int *pw, int *ph)
{
    *pw = 300; *ph = 140; *px = W - 14 - 300; *py = tray_y() - 140 - 10;
}
static void audio_popup_slider_rect(int *bx, int *by, int *bw, int *bh)
{
    int px, py, pw, ph; audio_popup_rect(&px, &py, &pw, &ph);
    *bx = px + 18; *by = py + 64; *bw = pw - 36; *bh = 14;
}
static void damage_audio_popup(void)
{
    int px, py, pw, ph; audio_popup_rect(&px, &py, &pw, &ph);
    damage(px - 2, py - 2, pw + 10, ph + 10);
}

static void paint_audio_popup(void)
{
    int px, py, pw, ph; audio_popup_rect(&px, &py, &pw, &ph);
    ax_shadow(px, py, pw, ph, 18, 12, 6, 110);
    ax_glass(px, py, pw, ph, 18, UI_GLASS, 190, 56);
    char name[64]; name[0] = 0;
    int selected = audio_api_ready() ? api->audio_select(-1) : -1;
    if (selected < 0 || !api->audio_name(selected, name, sizeof(name)))
        scpy(name, "No supported PCM output");
    int maxc = (pw - 36) / 8;
    if (ax_len(name) > maxc) { name[maxc - 1] = '.'; name[maxc] = 0; }
    ax_text(px + 18, py + 14, name, UI_INK, 255);
    char label[40]; label[0] = 0; scat(label, "Volume ");
    num(label, audio_api_ready() ? api->audio_volume(-1) : 0); scat(label, "%");
    ax_text(px + 18, py + 38, label, UI_DIM, 255);
    int bx, by, bw, bh; audio_popup_slider_rect(&bx, &by, &bw, &bh);
    paint_volume_slider_ex(bx, by, bw, bh, 1652, 1);
    int muted = audio_api_ready() ? api->audio_mute(-1) : 0;
    ax_rr(px + 18, py + 96, 92, 30, 15, muted ? 0xFFA23B : 0xFFFFFF, muted ? 70 : (hover == 1653 ? 64 : 34));
    ax_text_c(px + 18, 92, py + 103, muted ? "Unmute" : "Mute", muted ? 0xFFA23B : UI_INK, 255);
    ax_rr(px + 122, py + 96, 160, 30, 15, acc_rgb, hover == 1654 ? 230 : 150);
    ax_text_c(px + 122, 160, py + 103, "Output settings", 0xFFFFFF, 255);
}

static void paint_taskbar(void)
{
    int dx = dock_x(), dy = dock_y(), dw = dock_w();
    int by = dy + (DK_H - DK_BTN) / 2;
    int acc = (int)acc_rgb;

    /* the dock: a floating pill of frosted glass */
    ax_shadow(dx, dy, dw, DK_H, 22, 10, 6, 96);
    ax_glass(dx, dy, dw, DK_H, 22, UI_GLASS, 150, 48);

    {   /* start: four colourful tiles */
        int bx = dock_slot_x(0);
        if (start_open) { ax_rr(bx, by, DK_BTN, DK_BTN, 15, acc_rgb, 130); ax_outline(bx, by, DK_BTN, DK_BTN, 15, 0xFFFFFF, 70); }
        else if (hover == 100) ax_rr(bx, by, DK_BTN, DK_BTN, 15, 0xFFFFFF, 42);
        int lx = bx + 11, ly = by + 11, q = 11, g = 2;
        ax_rrx(lx, ly, q, q, 3, 0x8AD6FF, 0x3B8BFF, 255, 255);
        ax_rrx(lx + q + g, ly, q, q, 3, 0x9CF5C8, 0x2FBF78, 255, 255);
        ax_rrx(lx, ly + q + g, q, q, 3, 0xFFDC8A, 0xFF9A3C, 255, 255);
        ax_rrx(lx + q + g, ly + q + g, q, q, 3, 0xFFA8BA, 0xE2486E, 255, 255);
    }
    {   /* search */
        int bx = dock_slot_x(1);
        if (hover == 110) ax_rr(bx, by, DK_BTN, DK_BTN, 15, 0xFFFFFF, 42);
        ax_ring((bx + 21) * 16, (by + 21) * 16, 7 * 16, 36, UI_INK, 255, 0);
        ax_seg((bx + 26) * 16 + 8, (by + 26) * 16 + 8, (bx + 32) * 16, (by + 32) * 16, 44, UI_INK, 255);
    }
    ax_rr(dock_slot_x(2) - 9, dy + 13, 2, DK_H - 26, 1, 0xFFFFFF, 52);          /* separator */

    {   /* pinned programs */
        static const int kinds[DK_PIN] = { AX_FOLDER, AX_BROWSER, AX_TERM, AX_STORE };
        for (int k = 0; k < DK_PIN; k++) {
            int bx = dock_slot_x(2 + k);
            if (hover == 700 + k) ax_rr(bx, by, DK_BTN, DK_BTN, 15, 0xFFFFFF, 42);
            ax_icon(kinds[k], bx + 5, by + 4, 36, -1);
        }
    }

    if (nord) ax_rr(dock_slot_x(2 + DK_PIN) - 9, dy + 13, 2, DK_H - 26, 1, 0xFFFFFF, 52);
    for (int i = 0; i < nord; i++) {                                             /* open windows */
        win_t *x = &wins[order[i]];
        int bx = dock_slot_x(2 + DK_PIN + i);
        int front = (i == nord - 1) && !x->min;
        if (front) { ax_rr(bx, by, DK_BTN, DK_BTN, 15, acc_rgb, 96); ax_outline(bx, by, DK_BTN, DK_BTN, 15, 0xFFFFFF, 64); }
        else if (hover == 200 + order[i]) ax_rr(bx, by, DK_BTN, DK_BTN, 15, 0xFFFFFF, 42);
        win_icon(x, bx + 5, by + 4, 36);
        if (x->min) ax_rr(bx + 5, by + 4, 36, 36, 10, 0x0C1019, 120);             /* minimised: dimmed */
        if (front) ax_rr(bx + DK_BTN / 2 - 8, by + DK_BTN - 5, 16, 3, 1, 0xFFFFFF, 255);
        else ax_disc((bx + DK_BTN / 2) * 16, (by + DK_BTN - 4) * 16, 36, UI_INK, x->min ? 110 : 200);
    }
    (void)acc;

    /* the status pill on the right */
    int tx = tray_x(), ty = tray_y();
    ax_shadow(tx, ty, TRAY_W, TRAY_H, 18, 8, 5, 84);
    ax_glass(tx, ty, TRAY_W, TRAY_H, 18, UI_GLASS, 150, 48);
    int cy = ty + TRAY_H / 2;

    {   /* speaker: click for a real volume slider and output settings */
        int muted = audio_api_ready() ? api->audio_mute(-1) : 1;
        int volume = audio_api_ready() ? api->audio_volume(-1) : 0;
        u32 ink = audio_api_ready() && api->audio_count() ? UI_INK : UI_DIM;
        if (hover == 1451 || audio_popup) ax_rr(tx + 6, ty + 4, 42, TRAY_H - 8, 13, 0xFFFFFF, 40);
        int sx = tx + 17;
        ax_rr(sx, cy - 5, 5, 10, 1, ink, 255);
        ax_tri((sx + 4) * 16, (cy - 5) * 16, (sx + 12) * 16, (cy - 10) * 16, (sx + 12) * 16, (cy + 10) * 16, ink, 255);
        ax_tri((sx + 4) * 16, (cy - 5) * 16, (sx + 12) * 16, (cy + 10) * 16, (sx + 4) * 16, (cy + 5) * 16, ink, 255);
        if (muted || !volume) {
            ax_seg((sx + 16) * 16, (cy - 4) * 16, (sx + 23) * 16, (cy + 4) * 16, 36, 0xFFA23B, 255);
            ax_seg((sx + 23) * 16, (cy - 4) * 16, (sx + 16) * 16, (cy + 4) * 16, 36, 0xFFA23B, 255);
        } else {
            ax_ring((sx + 11) * 16, cy * 16, 6 * 16, 28, ink, 255, 16);
            if (volume > 50) ax_ring((sx + 11) * 16, cy * 16, 11 * 16, 28, ink, 255, 16);
        }
    }
    {   /* network: green when we have an address */
        char tmp[64];
        int have = api->net_status(tmp, sizeof tmp);
        int up = have == 0 && !contains(tmp, "no address");
        u32 col = up ? 0x4ADE80 : (have == 0 ? 0xFFA23B : UI_DIM);
        int nx = tx + 69;
        if (hover == 1450) ax_rr(tx + 48, ty + 4, 42, TRAY_H - 8, 13, 0xFFFFFF, 40);
        ax_disc(nx * 16, (cy + 8) * 16, 30, col, 255);
        ax_ring(nx * 16, (cy + 8) * 16, 7 * 16, 30, col, 255, 2);
        ax_ring(nx * 16, (cy + 8) * 16, 12 * 16, 30, col, 255, 2);
        ax_ring(nx * 16, (cy + 8) * 16, 17 * 16, 30, col, 255, 2);
    }
    {   /* the USB mouse */
        int um = api->usb_mouse_present();
        u32 col = um ? 0x4ADE80 : UI_DIM;
        int mx0 = tx + 104;
        ax_rr(mx0, cy - 9, 12, 18, 6, col, 255);
        ax_rr(mx0 + 5, cy - 7, 2, 6, 1, UI_GLASS, 200);
        ax_text(mx0 + 18, cy - 8, um ? "USB" : "---", um ? UI_INK : UI_DIM, 255);
    }
    int hh, mm, ss;
    api->rtc(&hh, &mm, &ss);
    char t[8];
    t[0] = (char)('0' + hh / 10); t[1] = (char)('0' + hh % 10); t[2] = ':';
    t[3] = (char)('0' + mm / 10); t[4] = (char)('0' + mm % 10); t[5] = 0;
    ax_rr(tx + TRAY_W - 72, ty + 11, 1, TRAY_H - 22, 0, 0xFFFFFF, 46);
    ax_text(tx + TRAY_W - 58, cy - 8, t, 0xFFFFFF, 255);
}

/* ---- start menu ---- */

static void paint_start(void)
{
    int x = sm_x(), y = sm_y(), w = sm_w(), h = sm_h();
    if (!sm_anim) ax_shadow(x, y, w, h, 26, 16, 8, 120);   /* the soft shadow is the costly part: appears when the slide ends */
    ax_glass(x, y, w, h, 26, UI_GLASS, 178, 56);

    /* search field: a soft pill */
    int fx = x + 22, fy = y + 22, fw = w - 44, fh = 44;
    ax_rr(fx, fy, fw, fh, 22, 0xFFFFFF, 30);
    ax_outline(fx, fy, fw, fh, 22, 0xFFFFFF, qlen ? 120 : 52);
    ax_ring((fx + 24) * 16, (fy + 21) * 16, 6 * 16, 32, UI_DIM, 255, 0);
    ax_seg((fx + 28) * 16 + 8, (fy + 25) * 16 + 8, (fx + 33) * 16, (fy + 30) * 16, 36, UI_DIM, 255);
    if (qlen) ax_text(fx + 46, fy + 14, query, 0xFFFFFF, 255);
    else ax_text(fx + 46, fy + 14, "Type to search programs", UI_DIM, 255);
    ax_rr(fx + 46 + qlen * 8, fy + 12, 2, 20, 1, acc_rgb, 255);

    ax_text(x + 30, y + 78, qlen ? "Results" : "All programs", UI_DIM, 255);
    {   char cnt[12]; cnt[0] = 0; num(cnt, nshown);
        ax_text(x + w - 30 - ax_len(cnt) * 8, y + 78, cnt, UI_DIM, 255); }

    int rows = sm_rows(), first = sm_first(), cols = sm_cols();
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            int k = (first + r) * cols + c;
            if (k >= nshown) break;
            int i = shown[k];
            int cx = sm_cell_x(c), cy = sm_cell_y(r);
            int sel = (k == start_sel), hv = hover == 300 + k;
            if (sel) { ax_rr(cx + 2, cy + 1, SM_CELL_W - 4, SM_CELL_H - 2, 16, acc_rgb, 110);
                       ax_outline(cx + 2, cy + 1, SM_CELL_W - 4, SM_CELL_H - 2, 16, 0xFFFFFF, 130); }
            else if (hv) ax_rr(cx + 2, cy + 1, SM_CELL_W - 4, SM_CELL_H - 2, 16, 0xFFFFFF, 34);
            prog_icon(prog[i], cx + (SM_CELL_W - 48) / 2, cy + 8, 48);
            char d[20], l1[12], l2[12];
            display_name(prog[i], d);
            ax_split(d, l1, l2, 11);
            ax_text_c(cx, SM_CELL_W, cy + 59, l1, 0xFFFFFF, 255);
            if (l2[0]) ax_text_c(cx, SM_CELL_W, cy + 75, l2, 0xFFFFFF, 255);
        }
    }
    if (!nshown) ax_text(x + 30, sm_cell_y(0) + 12, "No program matches", UI_DIM, 255);
    if (nshown > rows * cols) {                                   /* scrollbar */
        int total = (nshown + cols - 1) / cols;
        int th = rows * SM_CELL_H, bh = th * rows / total;
        if (bh < 24) bh = 24;
        int by2 = sm_cell_y(0) + (th - bh) * first / (total - rows);
        ax_rr(x + w - 12, sm_cell_y(0), 4, th, 2, 0xFFFFFF, 28);
        ax_rr(x + w - 12, by2, 4, bh, 2, 0xFFFFFF, 130);
    }

    /* footer: user on the left, power on the right */
    int by = y + h - SM_FOOT;
    ax_rr(x + 22, by, w - 44, 1, 0, 0xFFFFFF, 40);
    if (hover == 420) ax_rr(x + 16, by + 8, 220, 52, 16, 0xFFFFFF, 34);
    if (u_cur >= 0) u_avatar(x + 26, by + 16, 36, u_cur); else ax_icon(AX_USER, x + 26, by + 16, 36, 7);
    ax_text(x + 72, by + 26, u_cur >= 0 ? udb.u[u_cur].name : "Guest", 0xFFFFFF, 255);
    {
        int pbx = x + w - 64, pby = by + 12;
        if (power_open) ax_rr(pbx, pby, 44, 44, 22, 0xE5484D, 230);
        else ax_rr(pbx, pby, 44, 44, 22, 0xFFFFFF, hover == 400 ? 60 : 30);
        ax_ring((pbx + 22) * 16, (pby + 23) * 16, 8 * 16, 36, 0xFFFFFF, 255, 0);
        ax_rr(pbx + 18, pby + 12, 8, 7, 0, power_open ? 0xE5484D : 0x232A38, 255);     /* the gap */
        ax_seg((pbx + 22) * 16, (pby + 12) * 16, (pbx + 22) * 16, (pby + 23) * 16, 36, 0xFFFFFF, 255);
    }

    if (power_open) {
        int pw = 180, ph = 5 * 40 + 14;
        int px = x + w - pw - 16, py = by - ph - 4;
        ax_shadow(px, py, pw, ph, 16, 8, 4, 100);
        ax_glass(px, py, pw, ph, 16, UI_GLASS, 215, 60);
        static const char *pl[5] = { "Lock", "Sign out", "Shut down", "Restart", "Terminal" };
        for (int i = 0; i < 5; i++) {
            int iy = py + 7 + i * 40, hv = hover == 410 + i;
            if (hv) ax_rr(px + 7, iy, pw - 14, 36, 11, i == 2 ? 0xE5484D : (u32)acc_rgb, 220);
            ax_text(px + 24, iy + 10, pl[i], 0xFFFFFF, 255);
        }
    }
}

/* ---- repaint: draw the damaged part into the buffer, send it ---- */

static int cursor_kind(void)
{
    int e = 0;
    if (resize_id >= 0) e = resize_edges;
    else if (hover >= 1800 && hover < 1800 + NWIN && !(mb & 1)) e = win_edges_at(hover - 1800, mx, my);
    if (!e) return 0;
    if ((e & 5) == 5 || (e & 10) == 10) return 3;      /* top-left / bottom-right */
    if ((e & 6) == 6 || (e & 9) == 9) return 4;        /* top-right / bottom-left */
    return (e & 3) ? 1 : 2;
}

static void paint_cursor(void)
{
    if (!have_mouse) return;
    int h = cursor_half();                         /* art pixel -> h/2 screen pixels */
    int kind = cursor_kind();
    if (kind) {
        const char *const *art = kind == 1 ? cur_we : kind == 2 ? cur_ns : kind == 3 ? cur_nwse : cur_nesw;
        for (int y = 0; y < 17; y++)
            for (int x = 0; x < 17; x++) {
                char c = art[y][x];
                if (c == ' ') continue;
                int x0 = ((x - 8) * h) >> 1, x1 = ((x - 7) * h) >> 1;     /* floor, also for negatives */
                int y0 = ((y - 8) * h) >> 1, y1 = ((y - 7) * h) >> 1;
                R(mx + x0, my + y0, x1 - x0, y1 - y0, c == '#' ? P_WHITE : P_BLACK);
            }
        return;
    }
    for (int y = 0; y < 19; y++) {
        for (int x = 0; x < 12; x++) {
            char c = cursor_art[y][x];
            if (c == ' ') continue;
            int x0 = (x * h) >> 1, x1 = ((x + 1) * h) >> 1;
            int y0 = (y * h) >> 1, y1 = ((y + 1) * h) >> 1;
            R(mx + x0, my + y0, x1 - x0, y1 - y0, c == '#' ? P_WHITE : P_BLACK);
        }
    }
}

static void paint_scene_impl(int allow_cull)
{
    if (u_locked) { paint_login(); return; }     /* the login screen covers everything */
    /* Occlusion: when the dirty rectangle lies inside the opaque pixels of a
     * program window (a game, 3D, Files...), everything below that window is
     * invisible. Skip the wallpaper, widgets, icons and the windows
     * underneath: repainting them for every program frame is what made the
     * mouse lag and the frame rate drop. A program redraws its whole
     * surface, so its dirty rectangle reaches the rounded bottom corners; that
     * thin strip (14 rows) is painted the slow way, the rest the fast way. */
    int first = 0, culled = 0;
    for (int i = nord - 1; allow_cull && i >= 0 && !culled; i--) {
        win_t *x = &wins[order[i]];
        if (!x->open || x->min || x->type != W_APP || order[i] == zhide) continue;
        int ox, oy, dw, dh, sw, sh;
        if (!app_rect(x, &ox, &oy, &dw, &dh, &sw, &sh)) continue;
        if (x->responsive) { if (dw > sw) dw = sw; if (dh > sh) dh = sh; }
        if (kx0 < ox || kx1 > ox + dw || ky0 < oy || ky1 > oy + dh) continue;
        int sy = oy + dh - 14;
        if (ky1 <= sy) { first = i; culled = 1; }
        else if (ky0 < sy) {                       /* split: body fast, corner strip slow */
            int y1 = ky1;
            ky1 = sy;  paint_scene_impl(1);
            ky0 = sy;  ky1 = y1; paint_scene_impl(0);
            ky0 = sy - 0;                          /* (caller restores the real clip) */
            return;
        }
    }
    if (!culled) {
        paint_wallpaper();
        paint_widgets();
        paint_icons();
    }
    for (int i = first; i < nord; i++) {
        win_t *x = &wins[order[i]];
        if (x->open && !x->min && order[i] != zhide) paint_window(order[i], i == nord - 1);
    }
    paint_taskbar();
    if (audio_popup) paint_audio_popup();
    if (start_open && zhide != -2) paint_start();
    if (context_open && zhide != -3) paint_context();
}

static void paint_scene(void)
{
    int s0 = kx0, s1 = ky0, s2 = kx1, s3 = ky1;
    paint_scene_impl(1);
    kx0 = s0; ky0 = s1; kx1 = s2; ky1 = s3;       /* the split above narrows the clip */
}

static void paint_all(void)
{
    if (zoom.on && zbg_ok && kx0 >= zbg_x && ky0 >= zbg_y && kx1 <= zbg_x + zbg_w && ky1 <= zbg_y + zbg_h) {
        for (int y = ky0; y < ky1; y++) {          /* the desktop as it was when the animation began */
            const u32 *src = zbg_pix + (size_t)(y - zbg_y) * zbg_w + (kx0 - zbg_x);
            u32 *dst = bb + (size_t)y * W + kx0;
            int n = kx1 - kx0;
            __asm__ volatile("cld; rep movsl" : "+S"(src), "+D"(dst), "+c"(n) : : "memory");
        }
    } else
        paint_scene();
    paint_zoom();                   /* window / menu animation */
    paint_cursor();                 /* final layer in the same buffered blit */
}

static void flush(void)
{
    if (!ndmg) return;
    int n = ndmg;
    ndmg = 0;                                   /* painting must not add damage */
    for (int i = 0; i < n; i++) {
        kx0 = dmg[i][0]; ky0 = dmg[i][1]; kx1 = dmg[i][2]; ky1 = dmg[i][3];
        paint_all();
        api->blit_rect32(bb, W, H, kx0, ky0, kx1 - kx0, ky1 - ky0);
    }
    /* No direct cursor_at(mx,my,1): pointer pixels already went out with
     * the damaged rectangle, so there is no visible erase-before-redraw. */
}

/* ---- wallpaper and palette ---- */

static void set_col(int i, u32 rgb)
{
    pal[i * 3] = (u8)(rgb >> 16);
    pal[i * 3 + 1] = (u8)(rgb >> 8);
    pal[i * 3 + 2] = (u8)rgb;
}

/* Wallpaper colours.  Ten muted gradients of five stops each live in palette
 * slots the desktop does not otherwise use (43..79 and 16..28); the browser
 * owns 80..199 and 216..255.  Sunset and Graphite keep their original stops. */
static const u32 wall_cols[10][5] = {
    { 0x060D1F, 0x0B1C3D, 0x123163, 0x1B4A8F, 0x2A6CC0 },   /* Cobalt */
    { 0x0F141B, 0x1A2230, 0x273245, 0x3A4860, 0x56667F },   /* Slate */
    { 0x040F12, 0x08242B, 0x0D3D47, 0x13616B, 0x1F8A8A },   /* Midnight Teal */
    { 0x0F0808, 0x2A1210, 0x4D1D14, 0x7A2F1C, 0xB0502A },   /* Ember */
    { 0x07120D, 0x0F2419, 0x183A2A, 0x25583F, 0x3A7A58 },   /* Pine */
    { 0x120B1A, 0x2A1A3C, 0x44285E, 0x65408A, 0x8A60AA },   /* Plum */
    { 0x14171B, 0x242A31, 0x39424C, 0x566370, 0x7D8B99 },   /* Brushed Steel */
    { 0x04070E, 0x08182A, 0x0C3238, 0x146651, 0x2AA07A },   /* Aurora */
    { 0x1C1712, 0x3A2F23, 0x62503A, 0x94795A, 0xC2A47C },   /* Dune */
    { 0x070C18, 0x13213A, 0x2F4A6E, 0x6C8FB0, 0xB5CBD8 }    /* Horizon */
};
static int wall_rank(int theme)
{
    static const signed char rank[WALL_COUNT] = { 0, 1, 2, 3, 4, -1, 5, 6, -1, 7, 8, 9 };
    return theme >= 0 && theme < WALL_COUNT ? rank[theme] : -1;
}
static u8 wall_slot(int n) { return (u8)(n < 37 ? 43 + n : 16 + (n - 37)); }

static void load_palette(void)
{
    for (int i = 0; i < 768; i++) pal[i] = 0;
    set_col(P_BLACK, 0x000000);  set_col(P_WHITE, 0xFFFFFF);
    set_col(P_SHADOW, 0xC3D2E4); set_col(P_WALL, 0xEAF3FF);
    set_col(P_ACC, 0x1E90F0);    set_col(P_ACCD, 0x0F6FC8);
    set_col(P_GREEN, 0x2EBD6B);  set_col(P_RED, 0xE5484D);
    set_col(P_ORANGE, 0xF59E2B); set_col(P_PURPLE, 0x9B7BF0);
    set_col(P_CYAN, 0x2DC7D6);
    set_col(P_TASK, 0x10294A);   set_col(P_TASKH, 0x23497A);
    set_col(P_TASKB, 0x1B3A63);
    set_col(P_WIN, 0xFFFFFF);    set_col(P_BODY, 0xF5F9FE);
    set_col(P_TITLE, 0xDCEAFB);  set_col(P_TITLEIN, 0xD5E2F2);
    set_col(P_ALT, 0xEBF1F9);    set_col(P_HOVER, 0xD7E7FB);
    set_col(P_BORDER, 0xB3C5DB); set_col(P_TEXT, 0x14304F);
    set_col(P_MUTED, 0x58708C);  set_col(P_DIM, 0x8DA1B9);
    set_col(P_ONDARK, 0xF4F8FD); set_col(P_ACCS, 0xBFDDFB);
    set_col(P_ORANGEL, 0xFFC95E);
    for (int i = 0; i < 16; i++) {                      /* background -> blue */
        u32 a = 0xEAF3FF, b = 0x1298FD;
        u32 r = (((a >> 16) & 255) * (15 - i) + ((b >> 16) & 255) * i) / 15;
        u32 g = (((a >> 8) & 255) * (15 - i) + ((b >> 8) & 255) * i) / 15;
        u32 bl = ((a & 255) * (15 - i) + (b & 255) * i) / 15;
        set_col(P_RAMP + i, (r << 16) | (g << 8) | bl);
    }
    {   /* the 16 classic VGA colours, for programs running in windows */
        static const u32 cga[16] = {
            0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
            0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF };
        for (int i = 0; i < 16; i++) set_col(P_CGA + i, cga[i]);
    }
    for (int t = 0; t < 10; t++)
        for (int k = 0; k < 5; k++) set_col(wall_slot(t * 5 + k), wall_cols[t][k]);
    if (photo_pal) {   /* the photo wallpaper borrows the gradient-theme slots */
        const unsigned char *pc = photo_wall_colors();
        for (int i = 0; i < photo_wall_ncolors(); i++) {
            int sl = photo_wall_slot(i);
            pal[sl * 3] = pc[i * 3]; pal[sl * 3 + 1] = pc[i * 3 + 1]; pal[sl * 3 + 2] = pc[i * 3 + 2];
        }
    }
    /* Browser/video colours must be exactly the same in a desktop window
     * and in fullscreen mode; the lookup table is built from this palette. */
    browser_shared_palette(pal);
    for (int i = 0; i < 256; i++) look32[i] = ((u32)pal[i * 3] << 16) | ((u32)pal[i * 3 + 1] << 8) | pal[i * 3 + 2];
    for (int i = 0; i < 256; i++) look_app[i] = look32[i < 16 ? P_CGA + i : i];
    build_look();
    api->setpal(pal);
}

static int build_wallpaper(void)
{
    int n = WP_W * WP_H;
    u8 *lv = (u8 *)api->malloc((size_t)n);
    int area = H - TB_H;
    int gw = W * 46 / 100;
    int gh = gw * WP_H / WP_W;
    if (gh > area * 82 / 100) { gh = area * 82 / 100; gw = gh * WP_W / WP_H; }
    int *xt = (int *)api->malloc((size_t)gw * sizeof(int));
    for (int i = 0; i < W * H; i++) wp[i] = look32[P_WALL];
    if (!lv || !xt) { if (lv) api->free(lv); if (xt) api->free(xt); return 0; }

    int k = 0;
    for (u32 i = 0; i + 1 < sizeof wp_rle; i += 2) {
        u8 v = wp_rle[i], c = wp_rle[i + 1];
        while (c-- && k < n) lv[k++] = v;
    }
    for (int x = 0; x < gw; x++) xt[x] = (int)(((long)x * (WP_W - 1) * 256) / gw);

    int gx = (W - gw) / 2, gy = (area - gh) / 2;
    for (int y = 0; y < gh; y++) {
        int fy = (int)(((long)y * (WP_H - 1) * 256) / gh);
        int y0 = fy >> 8, wy = fy & 255;
        int y1 = y0 + 1 < WP_H ? y0 + 1 : y0;
        u32 *dst = wp + (gy + y) * W + gx;
        for (int x = 0; x < gw; x++) {
            int x0 = xt[x] >> 8, wx = xt[x] & 255;
            int x1 = x0 + 1 < WP_W ? x0 + 1 : x0;
            int a = lv[y0 * WP_W + x0], b = lv[y0 * WP_W + x1];
            int c = lv[y1 * WP_W + x0], d = lv[y1 * WP_W + x1];
            int top = a * (256 - wx) + b * wx;
            int bot = c * (256 - wx) + d * wx;
            int v = (top * (256 - wy) + bot * wy) >> 12;      /* 0..240 */
            int l = (v + 8) >> 4;
            if (l > 15) l = 15;
            dst[x] = look32[P_RAMP + l];
        }
    }
    api->free(lv);
    api->free(xt);
    return 1;
}

/* ---- actions ---- */

static void reenter_graphics(void)
{
    api->gfx_mode(1);
    api->cursor_at(0, 0, 0);       /* desktop uses only back-buffer cursor */
    api->gfx_size(&W, &H);
    load_palette();
    damage_all();
    old_mb = 1;                      /* ignore the click that is still held */
}

static int run_fullscreen(const char *name)
{
    start_open = power_open = 0;
    api->cursor_at(0, 0, 0);
    api->gfx_mode(0);
    api->clear();
    api->setcolor(15, 1);
    api->puts("Starting "); api->puts(name); api->puts("...\n");
    int r = api->run(name, 0, 0);
    reenter_graphics();
    return r;
}

static void launch_app(const char *name)
{
    int r;
    if (contains(name, "doom") || contains(name, "quake") || contains(name, "classic")) r = run_fullscreen(name);
    else if (app_open(name) >= 0) return;
    else r = run_fullscreen(name);
    if (r < 0) win_open(W_ERROR, 560, 220, name);
}

static void open_terminal(void)
{
    start_open = power_open = 0;
    api->cursor_at(0, 0, 0);
    api->gfx_mode(0);
    api->shell();
    reenter_graphics();
}

static void open_start(void)
{
    start_open = !start_open;
    power_open = 0;
    qlen = 0; query[0] = 0;
    start_sel = 0;
    sm_anim = 0;
    if (start_open) { load_programs(); filter_programs(); zoom_menu(-2, sm_x(), sm_y(), sm_w(), sm_h(), 26, 30); }
    else if (zhide == -2) { zoom.on = 0; zhide = -1; }
    damage_start();
    damage(0, tb_y(), W, TB_H);
}

static void launch_shown(int k)
{
    if (k < 0 || k >= nshown) return;
    char name[32];
    scpy(name, prog[shown[k]]);
    if (contains(name, "calculator")) { win_open(W_CALC, 300, 350, 0); return; }
    if (contains(name, "taskmgr")) { win_open(W_TASK, 640, 500, 0); return; }
    /* Windowed first, fullscreen where appropriate; a real loader failure is
     * shown instead of silently doing nothing. */
    launch_app(name);
}


static void icon_defaults(void)
{
    int rows = (H - TB_H - 14) / 88;
    if (rows < 1) rows = 1;
    for (int i = 0; i < NICON; i++) {
        int slot = i < BASE_ICON ? i : BASE_ICON + (i - BASE_ICON) % icon_page_size();
        icon_x[i] = 22 + (slot / rows) * 92;
        icon_y[i] = 14 + (slot % rows) * 88;
    }
}

/* Persist positions by stable shortcut identity, not enumeration slot: installed
 * programs can appear in a different order after a reboot or installation. */
typedef struct { char name[32]; int x,y; } IconRecord;
typedef struct { char magic[4]; int count; IconRecord item[NICON]; } IconLayout;
static IconLayout icon_layout, icon_verify;
static void icon_key(int i, char *key)
{
    if (i < BASE_ICON) { key[0]='#'; key[1]=(char)('0'+i); key[2]=0; }
    else scpy(key,icon_prog[i]);
}
static void icon_clamp(int *x,int *y)
{
    int maxx=W-82,maxy=H-TB_H-82;
    if(maxx<8)maxx=8; if(maxy<8)maxy=8;
    if(*x<8)*x=8; if(*x>maxx)*x=maxx;
    if(*y<8)*y=8; if(*y>maxy)*y=maxy;
}
static int icon_layout_save(void)
{
    char status[128];
    /* No verified USB storage (ISO/CD boot): positions simply stay in memory
     * for this session. That is not an error, so return 1 instead of -1. */
    int usb = api->persistence && api->persistence(status,sizeof status)>0;
    icon_layout.magic[0]='I';icon_layout.magic[1]='C';icon_layout.magic[2]='N';icon_layout.magic[3]='1';
    icon_layout.count=icon_count;
    for(int i=0;i<NICON;i++) {
        for(int j=0;j<32;j++)icon_layout.item[i].name[j]=0;
        icon_layout.item[i].x=icon_layout.item[i].y=0;
        if(i<icon_count){icon_key(i,icon_layout.item[i].name);icon_layout.item[i].x=icon_x[i];icon_layout.item[i].y=icon_y[i];}
    }
    if(!usb) return 1;
    if(api->fs_write(u_icon_file(),(const char*)&icon_layout,sizeof icon_layout)!=(int)sizeof icon_layout)return -1;
    if(api->fs_read(u_icon_file(),(char*)&icon_verify,sizeof icon_verify)!=(int)sizeof icon_verify)return -1;
    const unsigned char *a=(const unsigned char*)&icon_layout,*b=(const unsigned char*)&icon_verify;
    for(unsigned i=0;i<sizeof icon_layout;i++)if(a[i]!=b[i])return -1;
    return 0;
}
static void icon_layout_load(void)
{
    if(api->fs_read(u_icon_file(),(char*)&icon_layout,sizeof icon_layout)!=(int)sizeof icon_layout)return;
    if(icon_layout.magic[0]!='I'||icon_layout.magic[1]!='C'||icon_layout.magic[2]!='N'||icon_layout.magic[3]!='1'||icon_layout.count<0||icon_layout.count>NICON)return;
    for(int j=0;j<icon_layout.count;j++){
        IconRecord *r=&icon_layout.item[j]; int terminated=0;
        for(int k=0;k<32;k++)if(!r->name[k]){terminated=1;break;}
        if(!terminated || r->x<0 || r->x>8192 || r->y<0 || r->y>8192)continue;
        for(int i=0;i<icon_count;i++){char key[32];icon_key(i,key);if(seq(key,r->name)){
            icon_x[i]=r->x;icon_y[i]=r->y;icon_clamp(&icon_x[i],&icon_y[i]);break;
        }}
    }
}

static int build_downloaded_wallpaper(void)
{
    unsigned char header[8];
    if (api->fs_read("wallpaper.img", (char *)header, 8) != 8 ||
        header[0] != 'P' || header[1] != 'W' || header[2] != 'L' || header[3] != '1') return -1;
    int sw = header[4] | (header[5] << 8), sh = header[6] | (header[7] << 8);
    if (sw < 1 || sh < 1 || sw > 512 || sh > 384) return -1;
    unsigned size = 8u + (unsigned)sw * (unsigned)sh;
    unsigned char *pwl = (unsigned char *)api->malloc(size);
    if (!pwl) return -1;
    int got = api->fs_read("wallpaper.img", (char *)pwl, size), mismatch = 0;
    for (int i = 0; i < 8; i++) if (pwl[i] != header[i]) mismatch = 1;
    if (got != (int)size || mismatch) { api->free(pwl); return -1; }
    int ah = H;
    wpb_dirty = 1;
    for (int i = 0; i < W * ah; i++) wp[i] = look32[P_TASK];
    int dw, dh;
    if (W * sh >= ah * sw) { dw = W; dh = sh * dw / sw; }
    else { dh = ah; dw = sw * dh / sh; }
    if (dw < W) dw = W; if (dh < ah) dh = ah;
    int ox = (dw - W) / 2, oy = (dh - ah) / 2;
    for (int y = 0; y < ah; y++) for (int x = 0; x < W; x++) {
        int sx = (x + ox) * sw / dw, sy = (y + oy) * sh / dh;
        if (sx >= sw) sx = sw - 1; if (sy >= sh) sy = sh - 1;
        wp[y * W + x] = look32[pwl[8 + sy * sw + sx]];
    }
    api->free(pwl); return 0;
}

static void set_photo_pal(int on)
{
    if (photo_pal == on) return;
    photo_pal = on;
    load_palette();
}

static void apply_wall_theme(int theme)
{
    wpb_dirty = 1;                 /* the frosted glass shows a blurred copy of this */
    if (theme == WALL_DOWNLOADED) {
        set_photo_pal(0);
        if (build_downloaded_wallpaper() == 0) { wall_theme = theme; damage_all(); return; }
        theme = WALL_PHOTO;
    }
    if (theme == WALL_PHOTO) {
        set_photo_pal(1);
        if (photo_wall_render32(wp, W, H) == 0) { wall_theme = theme; damage_all(); return; }
        theme = 0;                    /* not enough memory: fall back to Cobalt */
    }
    set_photo_pal(0);
    if (theme < 0 || theme >= WALL_COUNT) theme = 0;
    wall_theme = theme;
    wall_render_custom(wp, W, H, theme);
    damage_all();
}

static int load_wall_theme(void)
{
    char cfg[16];
    int n = api->fs_read("wallpaper.cfg", cfg, (u32)sizeof(cfg));
    if (n < 14) return -1;
    const char *magic = "WALLPAPER 1\n";
    for (int j = 0; j < 12; j++) if (cfg[j] != magic[j]) return -1;
    int v = 0, i = 12;
    if (cfg[i] < '0' || cfg[i] > '9') return -1;
    while (i < n && cfg[i] >= '0' && cfg[i] <= '9') {
        v = v * 10 + cfg[i++] - '0';
        if (v > 99) return -1;
    }
    if (i != n - 1 || cfg[i] != '\n' || v < 0 || (v >= WALL_ITEMS && v != WALL_DOWNLOADED)) return -1;
    return v;
}

static int save_wall_theme(void)
{
    char cfg[16], check[16];
    cfg[0] = 0;
    scat(cfg, "WALLPAPER 1\n");
    num(cfg, wall_theme);
    scat(cfg, "\n");
    int n = slen(cfg);
    if (api->fs_write("wallpaper.cfg", cfg, (u32)n) < 0) return -1;
    int got = api->fs_read("wallpaper.cfg", check, (u32)sizeof(check));
    if (got != n) return -1;
    for (int i = 0; i < n; i++) if (check[i] != cfg[i]) return -1;
    return 0;
}

static int audio_api_ready(void)
{
    return api->version >= 24 && api->audio_count && api->audio_name &&
           api->audio_select && api->audio_volume && api->audio_mute;
}

static int audio_cfg_int(const char *cfg, int n, int *at, int *value, int maximum)
{
    int v = 0, digits = 0;
    while (*at < n && cfg[*at] >= '0' && cfg[*at] <= '9') {
        v = v * 10 + cfg[(*at)++] - '0'; digits++;
        if (v > maximum) return -1;
    }
    if (!digits || *at >= n || cfg[(*at)++] != '\n') return -1;
    *value = v; return 0;
}

static void load_audio_settings(void)
{
    if (!audio_api_ready()) return;
    char cfg[160];
    int n = api->fs_read("audio.cfg", cfg, (u32)sizeof(cfg));
    if (n < 14 || n >= (int)sizeof(cfg)) return;
    static const char magic[] = "AUDIO 1\n";
    for (int i = 0; i < 8; i++) if (cfg[i] != magic[i]) return;
    int at = 8, volume, muted;
    if (audio_cfg_int(cfg, n, &at, &volume, 100) < 0 ||
        audio_cfg_int(cfg, n, &at, &muted, 1) < 0 || at >= n) return;
    char name[64]; int len = n - at;
    if (cfg[n - 1] != '\n') return;
    len--;
    if (len <= 0 || len >= (int)sizeof(name)) return;
    for (int i = 0; i < len; i++) name[i] = cfg[at + i];
    name[len] = 0;
    api->audio_volume(volume); api->audio_mute(muted);
    int count = api->audio_count();
    for (int i = 0; i < count; i++) {
        char candidate[64];
        if (api->audio_name(i, candidate, sizeof(candidate)) && seq(candidate, name)) {
            api->audio_select(i); break;
        }
    }
}

static int save_audio_settings(void)
{
    if (!audio_api_ready()) return -1;
    char cfg[160], check[160], name[64];
    int selected = api->audio_select(-1);
    if (selected < 0 || !api->audio_name(selected, name, sizeof(name))) return -1;
    cfg[0] = 0; scat(cfg, "AUDIO 1\n"); num(cfg, api->audio_volume(-1));
    scat(cfg, "\n"); num(cfg, api->audio_mute(-1)); scat(cfg, "\n");
    scat(cfg, name); scat(cfg, "\n");
    int n = slen(cfg);
    if (api->fs_write("audio.cfg", cfg, (u32)n) < 0) return -1;
    int got = api->fs_read("audio.cfg", check, (u32)sizeof(check));
    if (got != n) return -1;
    for (int i = 0; i < n; i++) if (check[i] != cfg[i]) return -1;
    return 0;
}

static void open_wallpaper_gallery(void)
{
    wall_before = wall_theme;
    wall_sel = wall_theme >= 0 && wall_theme < WALL_ITEMS ? wall_theme : WALL_PHOTO;
    wall_save_state = 0;
    win_open(W_WALLPAPER, 680, 530, 0);
    damage_all();
}

static void wall_thumb_rect(win_t *x, int i, int *bx, int *by, int *bw, int *bh)
{
    int cx = x->x + 1, cy = x->y + TITLE_H;
    int cw = x->w - 2, ch = x->h - TITLE_H - 1;
    int cellw = cw / 4, cellh = (ch - 98) / 4;
    if (cellh < 58) cellh = 58;
    *bx = cx + (i % 4) * cellw + 8;
    *by = cy + 50 + (i / 4) * cellh;
    *bw = cellw - 16;
    *bh = cellh - 22;
}

static void wall_button_rect(win_t *x, int apply, int *bx, int *by, int *bw, int *bh)
{
    *bw = 104; *bh = 30;
    *bx = x->x + x->w - (apply ? 224 : 114);
    *by = x->y + x->h - 40;
}

static void paint_wallpaper_gallery(win_t *x, int cx, int cy, int cw, int ch)
{
    R(cx, cy, cw, ch, P_BODY);
    T(cx + 16, cy + 12, "Choose a wallpaper", P_TEXT);
    T(cx + 16, cy + 29, "Click a thumbnail to preview it immediately.", P_MUTED);
    int thumb_cellh = (ch - 98) / 4;
    if (thumb_cellh < 58) thumb_cellh = 58;
    u32 *thumb = (u32 *)api->malloc((size_t)(cw / 4 + 1) * (size_t)(thumb_cellh + 1) * 4);
    for (int pos = 0; pos < WALL_ITEMS; pos++) {
        int i = wall_at(pos);
        int bx, by, bw, bh;
        wall_thumb_rect(x, pos, &bx, &by, &bw, &bh);
        if (bw < 8 || bh < 8) continue;
        int selected = i == wall_sel;
        card_frame(bx - 3, by - 3, bw + 6, bh + 22,
                   selected ? P_ACCS : P_WIN, selected ? P_ACC : P_BORDER);
        int have = 0;
        if (thumb && i == WALL_PHOTO) have = photo_wall_thumb32(thumb, bw, bh) == 0;
        else if (thumb) { wall_render_custom(thumb, bw, bh, i); have = 1; }
        if (have) {
            for (int yy = 0; yy < bh; yy++) {
                if (by + yy < ky0 || by + yy >= ky1) continue;
                int x0 = bx > kx0 ? bx : kx0;
                int x1 = bx + bw < kx1 ? bx + bw : kx1;
                for (int xx = x0; xx < x1; xx++) bb[(by + yy) * W + xx] = thumb[yy * bw + xx - bx];
            }
        }
        TC(bx, by + bh + 4, bw, wall_names[i], selected ? P_ACCD : P_TEXT);
    }
    if (thumb) api->free(thumb);
    int bx, by, bw, bh;
    wall_button_rect(x, 1, &bx, &by, &bw, &bh);
    card_frame(bx, by, bw, bh, hover == 1620 ? P_ACCS : P_WIN, P_ACC);
    TC(bx, by + 7, bw, "Apply", P_ACCD);
    wall_button_rect(x, 0, &bx, &by, &bw, &bh);
    card_frame(bx, by, bw, bh, hover == 1621 ? P_HOVER : P_WIN, P_BORDER);
    TC(bx, by + 7, bw, "Cancel", P_TEXT);
    if (wall_save_state > 0)
        T(cx + 16, cy + ch - 28, "Applied and saved in wallpaper.cfg.", P_GREEN);
    else if (wall_save_state < 0)
        T(cx + 16, cy + ch - 28, "Applied; the setting could not be saved.", P_ORANGE);
    else
        T(cx + 16, cy + ch - 28, "Apply saves. Cancel restores the preview.", P_MUTED);
}

static int wall_tri(int x, int period, int amp)
{
    int p = x % period;
    if (p < 0) p += period;
    if (p > period / 2) p = period - p;
    return p * amp / (period / 2);
}

static void wall_render_custom(u32 *dst, int w, int h, int theme)
{
    static const u8 old_stops[2][6] = {
        { P_TASK, P_PURPLE, P_CGA + 5, P_ORANGE, P_ORANGE, P_ORANGEL },   /* Sunset (no sun) */
        { P_BLACK, P_TASK, P_TASKH, P_MUTED, P_DIM, P_BORDER }            /* Graphite */
    };
    static const u8 bay[4][4] = { {8, 136, 40, 168}, {200, 72, 232, 104}, {56, 184, 24, 152}, {248, 120, 216, 88} };
    if (theme < 0 || theme >= WALL_COUNT || w <= 0 || h <= 0) return;
    int rank = wall_rank(theme);
    int ns = rank < 0 ? 6 : 5;
    u32 st[6];
    (void)bay;
    for (int k = 0; k < ns; k++)
        st[k] = rank < 0 ? look32[old_stops[theme == 8][k]] : wall_cols[rank][k];
    int horizon = h * 3 / 5;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int yy = y;
            if (theme == 9) yy = y + wall_tri(x, 230, h / 5) + wall_tri(x + 70, 97, h / 16) - h / 8;
            else if (theme == 10) yy = y + wall_tri(x, 380, h / 9) - h / 18;
            else if (theme == 11 && y > horizon)
                yy = horizon - (y - horizon) * horizon / (h - horizon > 0 ? h - horizon : 1);
            if (theme <= 8) {   /* a soft glow rising from the bottom centre */
                int dx = x - w / 2; if (dx < 0) dx = -dx;
                int dy = y - h * 9 / 10; if (dy < 0) dy = -dy;
                int dd = dx > dy ? dx + dy / 2 : dy + dx / 2;
                int rad = w * 6 / 10;
                if (dd < rad) yy += (rad - dd) * (h / 4) / rad;
            }
            if (yy < 0) yy = 0;
            if (yy > h - 1) yy = h - 1;
            int pos = h == 1 ? 0 : yy * (ns - 1) * 256 / (h - 1);
            int base = pos >> 8, frac = pos & 255;
            if (base >= ns - 1) { base = ns - 1; frac = 0; }
            int s = base;
            u32 c = s < ns - 1 ? mix32(st[s], st[s + 1], frac) : st[s];   /* smooth, no banding */
            if (theme == 7 && y % 3 == 0) c = mix32(c, 0xFFFFFF, 10);      /* Brushed Steel grain */
            else if (theme == 8 && (x % 64 == 0 || y % 64 == 0)) c = look32[P_TASKH];
            else if (theme == 11 && y == horizon) c = st[4];
            dst[y * w + x] = c;
        }
    }
}

/* context menu: slides in 10 px and the soft shadow joins when it has settled */
#define CTX_ANIM_MS 110
static int ctx_anim;
static unsigned ctx_t0;
static int ctx_dy(void)
{
    if (!ctx_anim) return 0;
    unsigned dt = api->ms() - ctx_t0;
    if (dt >= CTX_ANIM_MS) return 0;
    int q = 256 - (int)(dt * 256u / CTX_ANIM_MS);
    return -(q * q / 256 * 10 / 256);
}
static void damage_context(void)
{
    int w = 190, h = 250, x = context_x, y = context_y;
    if (x + w > W) x = W - w - 4;
    if (y + h > H - TB_H) y = H - TB_H - h - 4;
    damage(x - 24, y - 24, w + 48, h + 56);
}
static void paint_context(void)
{
    if (!context_open) return;
    int w = 190, h = 250;                    /* the hit test in context_click() uses these numbers */
    int x = context_x, y = context_y;
    if (x + w > W) x = W - w - 4;
    if (y + h > H - TB_H) y = H - TB_H - h - 4;
    y += ctx_dy();
    if (!ctx_anim) ax_shadow(x, y, w, h, 16, 12, 6, 110);
    ax_glass(x, y, w, h, 16, UI_GLASS, 196, 56);
    static const char *items[8] = {
        "New text file", "Change wallpaper", "Arrange icons",
        "Refresh desktop", "Desktop settings", "Edit desktop",
        "Display resolution", "Colours"
    };
    for (int i = 0; i < 8; i++) {
        int yy = y + 5 + i * 30;
        int hv = hover == 1200 + i;
        if (hv) ax_rr(x + 5, yy, w - 10, 28, 10, acc_rgb, 215);
        ax_text(x + 18, yy + 6, items[i], hv ? 0xFFFFFF : UI_INK, 255);
    }
}

static void context_open_at(int x, int y)
{
    context_open = 1;
    context_x = x; context_y = y;
    start_open = power_open = 0;
    ctx_anim = 0;
    {   int cw = 190, ch = 250, cx = x, cy = y;
        if (cx + cw > W) cx = W - cw - 4;
        if (cy + ch > H - TB_H) cy = H - TB_H - ch - 4;
        damage_all();
        zoom_menu(-3, cx, cy, cw, ch, 16, -12);
    }
}

/* Rebuild the icon list (a text file was created/deleted) and keep every
 * icon where the user put it. */
static void reload_icons(void)
{
    char keys[NICON][32]; int xs[NICON], ys[NICON], n = icon_count;
    for (int i = 0; i < n; i++) { icon_key(i, keys[i]); xs[i] = icon_x[i]; ys[i] = icon_y[i]; }
    load_icons();
    for (int i = BASE_ICON; i < NICON; i++) { icon_x[i] = 0; icon_y[i] = 0; }
    for (int i = BASE_ICON; i < icon_count; i++) {
        char k[32]; icon_key(i, k);
        for (int j = BASE_ICON; j < n; j++) if (seq(k, keys[j])) { icon_x[i] = xs[j]; icon_y[i] = ys[j]; break; }
    }
    damage_all();
}

/* "New Text File.txt", then "New Text File (2).txt", ... until free */
static void new_text_file(void)
{
    char name[32], probe[4];
    scpy(name, u_txt_prefix()); scat(name, "New Text File.txt");
    for (int k = 2; k < 100 && api->fs_read(name, probe, 1) >= 0; k++) {
        char num[4]; int nl = 0;
        if (k >= 10) num[nl++] = (char)('0' + k / 10);
        num[nl++] = (char)('0' + k % 10); num[nl] = 0;
        scpy(name, u_txt_prefix()); scat(name, "New Text File (");
        scat(name, num); scat(name, ").txt");
    }
    api->fs_write(name, "\n", 1);
    reload_icons();
    icon_save_warning = icon_layout_save() < 0 ? 1 : 0;
}

static void context_click(int x, int y)
{
    int w = 190, h = 250;
    int px = context_x, py = context_y;
    if (px + w > W) px = W - w - 4;
    if (py + h > H - TB_H) py = H - TB_H - h - 4;
    for (int i = 0; i < 8; i++) {
        if (!inside(x, y, px + 5, py + 5 + i * 30, w - 10, 28)) continue;
        if (i == 0) {
            new_text_file();
        } else if (i == 1) {
            open_wallpaper_gallery();
        } else if (i == 2) {
            icon_defaults();
            icon_save_warning = icon_layout_save() < 0 ? 1 : 0;
            damage_all();
        } else if (i == 3) {
            reload_icons();
        } else if (i == 4) {
            /* Keep this deliberately lightweight: the settings entry is
               the discoverable place for desktop preferences. */
            win_open(W_SETTINGS, 620, 650, 0);
        } else if (i == 5) {
            context_open = 0;
            open_edit_desktop();
            return;
        } else if (i == 7) {
            context_open = 0;
            open_colors();
        } else if (i == 6) {
            context_open = 0;
            open_display();
            damage_all();
            return;
        }
        context_open = 0;
        damage_all();
        return;
    }
    context_open = 0;
    damage_all();
}

static void desk_open(int i)
{
    switch (i) {
    case 0: win_open(W_SYS, 460, 540, 0); break;
    case 1:                                   /* the real file manager */
        if (app_open("files.pico") < 0) win_open(W_FILES, 480, 380, 0);
        break;
    case 2: win_open(W_USB, 520, 360, 0); break;
    case 3: open_terminal(); break;
    case 4: open_start(); break;
    case 5: win_open(W_NET, 460, 520, 0); break;
    case 6: launch_app("browser.pico"); break;
    case 7: launch_app("store.pico"); break;
    default:
        if (i >= BASE_ICON && i < icon_count && icon_txt[i]) {
            if (app_open_arg("note.pico", icon_prog[i]) < 0) win_open(W_ERROR, 560, 220, "note.pico");
        } else if (i >= BASE_ICON && i < icon_count && icon_prog[i][0])
            launch_app(icon_prog[i]);
        break;
    }
}

static void power_action(int i)
{
    if (i == 0) session_lock();
    else if (i == 1) session_signout();
    else if (i == 2) api->power(0);
    else if (i == 3) api->power(1);
    else open_terminal();
}

/* ---- hit testing ---- */

static int hit_hover(int x, int y)
{
    if (u_locked) return login_hit(x, y);
    if (audio_popup) {
        int px, py, pw, ph, bx, by, bw, bh;
        audio_popup_rect(&px, &py, &pw, &ph);
        audio_popup_slider_rect(&bx, &by, &bw, &bh);
        if (inside(x, y, bx - 4, by - 8, bw + 8, bh + 16)) return 1652;
        if (inside(x, y, px + 18, py + 96, 92, 28)) return 1653;
        if (inside(x, y, px + 122, py + 96, 160, 28)) return 1654;
        if (inside(x, y, px, py, pw, ph)) return 1655;
    }
    if (context_open) {
        int px = context_x, py = context_y, w = 190;
        if (px + w > W) px = W - w - 4;
        if (py + 250 > H - TB_H) py = H - TB_H - 250 - 4;
        for (int i = 0; i < 8; i++)
            if (inside(x, y, px + 5, py + 5 + i * 30, w - 10, 28)) return 1200 + i;
        return 1199;
    }
    if (start_open) {
        int sx = sm_x(), sy = sm_y(), h = sm_h(), sw = sm_w();
        int by = sy + h - SM_FOOT;
        if (power_open) {
            int pw = 180, ph = 5 * 40 + 14;
            int px = sx + sw - pw - 16, py = by - ph - 4;
            for (int i = 0; i < 5; i++)
                if (inside(x, y, px + 7, py + 7 + i * 40, pw - 14, 36)) return 410 + i;
        }
        if (inside(x, y, sx + sw - 64, by + 12, 44, 44)) return 400;
        if (inside(x, y, sx + 16, by + 8, 220, 52)) return 420;
        int rows = sm_rows(), first = sm_first(), cols = sm_cols();
        for (int r = 0; r < rows; r++)
            for (int c = 0; c < cols; c++) {
                int k = (first + r) * cols + c;
                if (k >= nshown) break;
                if (inside(x, y, sm_cell_x(c) + 4, sm_cell_y(r) + 2, SM_CELL_W - 8, SM_CELL_H - 4))
                    return k < 98 ? 300 + k : 399;
            }
        if (inside(x, y, sx, sy, sw, h)) return 399;
    }
    /* the floating dock and the status pill; the rest of the strip is plain desktop */
    if (y >= dock_y() - 4) {
        if (inside(x, y, dock_x(), dock_y(), dock_w(), DK_H)) {
            for (int sl = 0; sl < 2 + DK_PIN + nord; sl++) {
                if (!inside(x, y, dock_slot_x(sl) - 3, dock_y(), DK_BTN + 6, DK_H)) continue;
                if (sl == 0) return 100;
                if (sl == 1) return 110;
                if (sl < 2 + DK_PIN) return 700 + (sl - 2);
                return 200 + order[sl - 2 - DK_PIN];
            }
            return 150;
        }
        if (inside(x, y, tray_x(), tray_y(), TRAY_W, TRAY_H)) {
            if (x >= tray_x() + 6 && x < tray_x() + 48) return 1451;
            if (x >= tray_x() + 48 && x < tray_x() + 90) return 1450;
            return 150;
        }
    }
    for (int i = nord - 1; i >= 0; i--) {
        win_t *w = &wins[order[i]];
        if (!w->open || w->min) continue;
        if (inside(x, y, w->x, w->y, w->w, w->h)) {
            if (!w->max && win_edges_at(order[i], x, y))
                return 1800 + order[i];
            if (inside(x, y, w->x + w->w - 30, w->y, 30, TITLE_H)) return 1000 + order[i];
            if (inside(x, y, w->x + w->w - 60, w->y, 30, TITLE_H)) return 1300 + order[i];
            if (inside(x, y, w->x + w->w - 90, w->y, 30, TITLE_H)) return 1100 + order[i];
            if (w->type == W_USERS) { int uh = users_hit(w, x, y); if (uh >= 0) return uh; }
            if (w->type == W_NET) {
                for (int k = 0; k < (wf_page ? WF_ROWS + 2 : 4); k++) {
                    int bx, by, bw, bh;
                    if (wf_page) {
                        wf_rect(w, k, &bx, &by, &bw, &bh);
                        if (inside(x, y, bx, by, bw, bh)) return 1410 + k;
                        continue;
                    }
                    net_btn_rect(w, k, &bx, &by, &bw, &bh);
                    if (inside(x, y, bx, by, bw, bh)) return 1400 + k;
                }
            }
            if (w->type == W_WALLPAPER) {
                for (int k = 0; k < WALL_ITEMS; k++) {
                    int bx, by, bw, bh;
                    wall_thumb_rect(w, k, &bx, &by, &bw, &bh);
                    if (inside(x, y, bx - 3, by - 3, bw + 6, bh + 22)) return 1600 + k;
                }
                int bx, by, bw, bh;
                wall_button_rect(w, 1, &bx, &by, &bw, &bh);
                if (inside(x, y, bx, by, bw, bh)) return 1620;
                wall_button_rect(w, 0, &bx, &by, &bw, &bh);
                if (inside(x, y, bx, by, bw, bh)) return 1621;
            }
            if (w->type == W_TASK) {
                int k = tm_hit(w, x, y);
                if (k >= 0) return k;
            }
            if (w->type == W_WIDGETS) {
                int k = wid_win_hit(w, x, y);
                if (k >= 0) return k;
            }
            if (w->type == W_DISPLAY) {
                int k = dsp_hit(w, x, y);
                if (k >= 0) return k;
            }
            if (w->type == W_COLORS) {
                int k = col_hit(w, x, y);
                if (k >= 0) return k;
            }
            if (w->type == W_SETTINGS) {
                if (inside(x, y, w->x + w->w - 141, w->y + TITLE_H + 10, 122, 32)) return 1640;
                {
                    int third = (w->w - 2 - 36 - 18) / 4;
                    for (int k = 0; k < 4; k++)
                        if (inside(x, y, w->x + 19 + k * (third + 6), w->y + TITLE_H + 106, third, 42)) return 1630 + k;
                }
                if (audio_api_ready()) {
                    int bx, by, bw, bh; settings_volume_rect(w, &bx, &by, &bw, &bh);
                    if (inside(x, y, bx - 4, by - 8, bw + 8, bh + 16)) return 1650;
                    if (inside(x, y, w->x + w->w - 113, by - 8, 94, 30)) return 1651;
                    if (inside(x, y, w->x + 18, by + 32, 118, 30)) return 1656;
                    int count = api->audio_count();
                    for (int k = 0; k < count; k++) {
                        int yy = w->y + TITLE_H + settings_devices_y(w) + (k - w->scroll) * 34;
                        if (k >= w->scroll && inside(x, y, w->x + 19, yy, w->w - 38, 30)) return 1700 + k;
                    }
                }
            }
            return 600 + order[i];
        }
    }
    {
        int k = wid_hit(x, y);
        if (k >= 0) return k;
    }
    if (icon_pages() > 1) {
        if (inside(x, y, W - 152, 130, 36, 32)) return 1900;
        if (inside(x, y, W - 52, 130, 36, 32)) return 1901;
    }
    for (int i = 0; i < icon_count; i++) {
        if (!icon_visible(i)) continue;
        int ix, iy;
        icon_pos(i, &ix, &iy);
        if (inside(x, y, ix - 6, iy - 6, 76, 80)) return 500 + i;
    }
    return -1;
}

static void select_icon(int i)
{
    if (desk_sel == i) return;
    if (desk_sel >= 0) damage_hover(500 + desk_sel);
    desk_sel = i;
    if (i >= 0) damage_hover(500 + i);
}

static void net_say(const char *a, const char *b, int col)
{
    scpy(net_msg1, a);
    scpy(net_msg2, b);
    net_col = col;
    int id = win_find(W_NET);
    if (id >= 0) damage_win(id);
    damage_task();
}

static void net_finish(int r)
{
    int was_test = net_test;
    net_busy = 0;
    net_test = 0;
    if (r < 0) {
        char st[96];
        int have = api->net_status(st, sizeof st);
        int up = have == 0 && !contains(st, "no address");
        if (was_test && up) {
            if (r == -5) {
                char detail[64]; u32 got = 0, ms = 0;
                if (api->net_test_info(&got, &ms, detail, sizeof detail) == 0 && detail[0])
                    net_say("No usable gateway route for the real web test.", detail, P_ORANGE);
                else
                    net_say("No usable gateway route for the real web test.",
                            "The route was kept; HTTP was attempted and did not connect.", P_ORANGE);
                return;
            }
            if (r == -2) {
                char detail[64]; u32 got = 0, ms = 0;
                if (api->net_test_info(&got, &ms, detail, sizeof detail) == 0 && detail[0]) {
                    if (contains(detail, "Numeric IP also fails"))
                        net_say("Network stopped answering (not only DNS).",
                                "Even a plain IP address can't connect. Try the test again.", P_ORANGE);
                    else
                        net_say("Connected, but name lookup (DNS) failed.", detail, P_ORANGE);
                    return;
                }
            }
            net_say(r == -2 ? "Connected, but name lookup (DNS) failed." :
                    r == -3 ? "Connected, but the website did not answer." : "The test download failed.",
                    r == -2 ? "No usable answer from the available DNS servers." :
                              "Try again; compare the RX, TX and TCP counters below.", P_ORANGE);
        } else if (r == -2) {
            net_say("No carrier from the network card.", "Check the cable and the router port.", P_ORANGE);
        } else if (r == -3) {
            net_say("No DHCP answer or learned gateway.", "Cable link can be OK; see RX/DHCP counters.", P_ORANGE);
        } else if (r == -4) {
            net_say("Gateway found, no free address confirmed.", "See the ARP and IPv4 counters below.", P_ORANGE);
        } else if (r == -10 || r == -12) {
            net_say("Could not start the network task.", "Close a program and try again.", P_ORANGE);
        } else {
            net_say("No address from DHCP or fallback.", "See TX, RX and DHCP counters below.", P_ORANGE);
        }
        return;
    }
    if (!was_test) {
        net_say("Connected.", "Press Open Web Browser to start.", P_GREEN);
        return;
    }
    u32 got = 0, dt = 0;
    char status[40], a[64], b[64];
    if (api->net_test_info(&got, &dt, status, sizeof status) < 0) {
        net_say("The test result is not available.", "Please run Test connection again.", P_ORANGE);
        return;
    }
    a[0] = 0; scat(a, status);
    b[0] = 0; num(b, (int)got); scat(b, " bytes in "); num(b, (int)dt); scat(b, " ms. The internet works.");
    net_say(a, b, P_GREEN);
}

/* Called from the desktop event loop, never from inside a click handler. */
static void net_service(void)
{
    if (!net_busy) return;
    int r = api->net_poll();
    if (r != 1) net_finish(r);
}

/* 0 = connect, 1 = connect and test, 2 = browser */
static void net_action(int i)
{
    char st[96];
    if (i == 2) {
        if (net_busy) {
            net_say("The network operation is still running.", "The desktop is available; open the browser afterwards.", P_MUTED);
            return;
        }
        launch_app("browser.pico");
        return;
    }
    if (api->net_status(st, sizeof st) < 0) {
        net_say("No network card found.", "There is nothing to connect with yet.", P_ORANGE);
        return;
    }
    if (net_busy) {
        net_say("The network operation is still running.", "The mouse and desktop remain available.", P_MUTED);
        return;
    }
    net_test = i;
    net_say(i ? "Testing in the background..." : "Connecting in the background...",
            i ? "Fetching http://example.com/ without blocking." :
                "Trying DHCP; the mouse and desktop remain available.", P_MUTED);
    int r = api->net_start(i);
    if (r == 1) { net_busy = 1; return; }
    if (r < 0) {
        net_test = 0;
        net_say("Could not start the network task.", "Close a program and try again.", P_ORANGE);
        return;
    }
    net_finish(0);
}

static void audio_damage_controls(void)
{
    damage_task();
    if (audio_popup) damage_audio_popup();
    int id = win_find(W_SETTINGS); if (id >= 0) damage_win(id);
}

static void audio_volume_at(int x, int bx, int bw)
{
    if (!audio_api_ready() || bw <= 1) return;
    int v = ((x - bx) * 100 + (bw - 1) / 2) / (bw - 1);
    if (v < 0) v = 0; else if (v > 100) v = 100;
    api->audio_volume(v); audio_save_state = 0;
    audio_damage_controls();
}

static void audio_commit(void)
{
    audio_save_state = save_audio_settings() == 0 ? 1 : -1;
    audio_damage_controls();
}

static void audio_test_generate(void)
{
    if (audio_test_generated) return;
    for (int i = 0; i < AUDIO_TEST_FRAMES; i++) {
        int half = i >= AUDIO_TEST_FRAMES / 2;
        int j = i - half * (AUDIO_TEST_FRAMES / 2);
        int freq = half ? 880 : 660;
        unsigned phase = ((unsigned)j * (unsigned)freq * 256u / 48000u) & 255u;
        int tri = phase < 128 ? (int)phase : 256 - (int)phase;
        int sample = (tri - 64) * 12000 / 64;
        int edge = j < 240 ? j : (AUDIO_TEST_FRAMES / 2 - 1 - j);
        if (edge > 240) edge = 240;
        if (edge < 0) edge = 0;
        sample = sample * edge / 240;       /* click-free 5 ms edges */
        audio_test_pcm[i * 2] = audio_test_pcm[i * 2 + 1] = (short)sample;
    }
    audio_test_pcm[AUDIO_TEST_FRAMES * 2] = audio_test_pcm[(AUDIO_TEST_FRAMES - 1) * 2];
    audio_test_pcm[AUDIO_TEST_FRAMES * 2 + 1] = audio_test_pcm[(AUDIO_TEST_FRAMES - 1) * 2 + 1];
    audio_test_generated = 1;
}

static void audio_test_start(void)
{
    if (audio_test_state == 1 || audio_test_state == 2) return;
    audio_test_state = 0; audio_test_pos = 0;
    if (!audio_api_ready() || api->version < 20 || !api->audio_open ||
        !api->audio_write || !api->audio_close || api->audio_count() < 1) {
        audio_test_state = -1;
    } else if (api->audio_mute(-1)) {
        audio_test_state = -4;
    } else if (api->audio_volume(-1) <= 0) {
        audio_test_state = -5;
    } else if (api->audio_open(48000, 2) < 0) {
        audio_test_state = -2;             /* another app owns the PCM engine */
    } else {
        audio_test_generate();
        audio_test_state = 1;
        audio_test_progress = api->ms();
    }
    audio_damage_controls();
}

static void audio_test_service(void)
{
    if (audio_test_state != 1 && audio_test_state != 2) return;
    unsigned now = api->ms();
    if (audio_test_state == 2) {
        if ((int)(now - audio_test_finish) >= 0) {
            api->audio_close();
            audio_test_state = 3;
            audio_damage_controls();
        }
        return;
    }
    /* Up to four small writes (about one 2,048-frame DMA buffer) per GUI turn
     * keep real AC'97 ahead of playback without monopolising the desktop. */
    int progressed = 0;
    for (int budget = 0; budget < 4 && audio_test_pos < AUDIO_TEST_FRAMES; budget++) {
        int left = AUDIO_TEST_FRAMES - audio_test_pos;
        int chunk = left > 512 ? 512 : left;
        int wrote = api->audio_write(audio_test_pcm + audio_test_pos * 2, chunk);
        /* AC'97/HDA retain one boundary frame for interpolation. At the logical
         * end only, offer its duplicate lookahead value; accept at most the one
         * real remaining frame, so the queued-frame count stays exactly 24,000. */
        if (!wrote && left == 1)
            wrote = api->audio_write(audio_test_pcm + audio_test_pos * 2, 2);
        if (wrote < 0 || wrote > chunk) {
            api->audio_close(); audio_test_state = -3; audio_damage_controls(); return;
        }
        if (wrote > 0) {
            audio_test_pos += wrote;
            audio_test_progress = now;
            progressed = 1;
        } else break;                    /* full ring: try again next GUI turn */
    }
    if (audio_test_pos == AUDIO_TEST_FRAMES) {
        audio_test_state = 2;
        audio_test_finish = now + 1200;    /* let already queued DMA drain */
        audio_damage_controls();
    } else if (!progressed && now - audio_test_progress > 3000) {
        api->audio_close(); audio_test_state = -2; audio_damage_controls();
    }
}

/* which borders a point grabs: 1 left, 2 right, 4 top, 8 bottom.  Near a
 * corner the zone grows along the edge, like Windows, so diagonal resizing
 * does not need pixel-perfect aim. */
static int win_edges_at(int id, int x, int y)
{
    win_t *w = &wins[id];
    if (w->max || !inside(x, y, w->x, w->y, w->w, w->h)) return 0;
    int e = (x < w->x + RS_EDGE ? 1 : 0) | (x >= w->x + w->w - RS_EDGE ? 2 : 0) |
            (y < w->y + RS_EDGE ? 4 : 0) | (y >= w->y + w->h - RS_EDGE ? 8 : 0);
    if (!e) return 0;
    if (e & 3) { if (y < w->y + 16) e |= 4; if (y >= w->y + w->h - 16) e |= 8; }
    if (e & 12) { if (x < w->x + 16) e |= 1; if (x >= w->x + w->w - 16) e |= 2; }
    return e;
}

static void click(int x, int y)
{
    if (u_locked) { login_click(x, y); return; }
    if (context_open) { context_click(x, y); return; }
    int hv = hit_hover(x, y);
    if (hv >= 2000 && hv < 2100) {                      /* the Accounts window */
        int uw = win_find(W_USERS);
        if (uw >= 0 && (nord == 0 || order[nord - 1] != uw)) { bring_front(uw); damage_all(); }
        users_action(hv); return;
    }
    if (hv == 1900 || hv == 1901) { icon_page_step(hv == 1900 ? -1 : 1); return; }
    if (audio_popup && hv != 1451 && (hv < 1652 || hv > 1655)) {
        audio_popup = 0; damage_audio_popup(); damage_task();
    }
    if (hv == 1650 || hv == 1652) {
        int bx, by, bw, bh;
        if (hv == 1650) {
            int id = win_find(W_SETTINGS); if (id < 0) return;
            settings_volume_rect(&wins[id], &bx, &by, &bw, &bh);
            audio_slider_drag = 1;
        } else {
            audio_popup_slider_rect(&bx, &by, &bw, &bh); audio_slider_drag = 2;
        }
        audio_volume_at(x, bx, bw); return;
    }
    if (hv == 1656) { audio_test_start(); return; }
    if (hv == 1651 || hv == 1653) {
        if (audio_api_ready()) api->audio_mute(!api->audio_mute(-1));
        audio_commit(); return;
    }
    if (hv == 1654) {
        audio_popup = 0; damage_audio_popup();
        win_open(W_SETTINGS, 620, 650, 0); return;
    }
    if (hv == 1655) return;
    if (hv >= 1700 && hv < 1716) {
        if (audio_api_ready()) {
            if (api->audio_select(hv - 1700) == 0) audio_commit();
            else { audio_save_state = -2; audio_damage_controls(); }
        }
        return;
    }

    if (start_open) {
        if (hv == 400) { power_open = !power_open; damage_start(); return; }
        if (hv == 420) { users_open(); return; }
        if (hv >= 410 && hv <= 414) { power_action(hv - 410); return; }
        if (hv >= 300 && hv < 399) { launch_shown(hv - 300); return; }
        if (hv == 399) { if (power_open) { power_open = 0; damage_start(); } return; }
        if (hv == 100 || hv == 110) { open_start(); return; }
        start_open = power_open = 0;                 /* a click anywhere else */
        damage_start();
        damage(0, tb_y(), W, TB_H);
    }

    if (hv == 100 || hv == 110) { open_start(); return; }
    if (hv >= 700 && hv < 700 + DK_PIN) { desk_open(dock_pin_icon[hv - 700]); return; }
    if (hv >= 200 && hv < 300) {
        int id = hv - 200;
        win_t *w = &wins[id];
        if (nord && order[nord - 1] == id && !w->min) {
            zoom_win(2, id);
            w->min = 1;
        } else {
            int was_min = w->min;
            w->min = 0; bring_front(id);
            if (was_min) zoom_win(3, id);
        }
        damage_win(id);
        damage_task();
        return;
    }
    if (hv >= 1800 && hv < 1800 + NWIN) {
        int id = hv - 1800; win_t *w = &wins[id];
        bring_front(id); damage_win(id); damage_task();
        resize_edges = win_edges_at(id, x, y);
        resize_id = id; resize_mx = x; resize_my = y;
        resize_x = w->x; resize_y = w->y; resize_w = w->w; resize_h = w->h;
        return;
    }
    if (hv >= 1000 && hv < 1100) { win_close(hv - 1000); return; }
    if (hv >= 1100 && hv < 1200) {
        int id = hv - 1100; win_t *w = &wins[id];
        zoom_win(2, id);
        w->min = 1; damage_win(id); damage_task(); return;
    }
    if (hv >= 1300 && hv < 1400) { win_max(hv - 1300); return; }
    if (hv >= 1410 && hv < 1420) { wf_click(hv - 1410); return; }
    if (hv == 1403) { wf_open(); return; }
    if (hv == 1640) { wf_open(); return; }
    if (hv >= 1400 && hv < 1403) {
        int nw = win_find(W_NET);
        if (nw >= 0) bring_front(nw);
        net_action(hv - 1400);
        return;
    }
    if (hv == 1450) { if (audio_popup) { audio_popup = 0; damage_audio_popup(); } win_open(W_NET, 460, 520, 0); return; }
    if (hv == 1451) {
        audio_popup = !audio_popup;
        damage_audio_popup(); damage_task(); return;
    }
    if (hv >= 1600 && hv < 1600 + WALL_ITEMS) {
        int id = win_find(W_WALLPAPER);
        wall_sel = wall_at(hv - 1600);
        apply_wall_theme(wall_sel);       /* live preview; not saved yet */
        if (id >= 0) damage_win(id);
        return;
    }
    if (hv == 1620) {
        int id = win_find(W_WALLPAPER);
        wall_save_state = save_wall_theme() == 0 ? 1 : -1;
        if (wall_save_state > 0) {
            wall_before = wall_theme;     /* closing must not undo an applied choice */
            if (id >= 0) win_close(id);
        } else if (id >= 0) damage_win(id);
        damage_all();
        return;
    }
    if (hv == 1621) {
        int id = win_find(W_WALLPAPER);
        apply_wall_theme(wall_before);
        if (id >= 0) win_close(id);
        damage_all();
        return;
    }
    if (hv >= 2300 && hv < 2300 + TM_N) {
        pico_task_t t; int tw = win_find(W_TASK);
        if (api->tasks(hv - 2300, &t)) tm_sel_pid = (tm_sel_pid == t.pid) ? -1 : t.pid;
        if (tw >= 0) damage_win(tw);
        return;
    }
    if (hv == 2320) {
        pico_task_t t; int tw = win_find(W_TASK);
        for (int i = 0; i < 32 && api->tasks(i, &t); i++) if (t.pid == tm_sel_pid) {
            int w = tm_window_for(t.name);
            if (w >= 0) { win_close(w); tm_sel_pid = -1; }
            break;
        }
        if (tw >= 0) damage_win(tw);
        return;
    }
    if (hv >= 2400 && hv < 2600) { dsp_click(hv); return; }
    if (hv == 1632) { open_display(); return; }
    if (hv == 1633) { open_colors(); return; }
    if (hv >= 2600 && hv < 2800) { col_click(hv, x); return; }
    if (hv == 1630) { open_wallpaper_gallery(); return; }
    if (hv == 1631) { int sw = win_find(W_SETTINGS); if (sw >= 0) win_close(sw); open_edit_desktop(); return; }
    if (hv >= 2200 && hv <= 2290) { wid_action(hv); return; }
    if (hv >= 2100 && hv < 2100 + NWID) {
        int wx, wy, ww, wh; wid_rect(hv - 2100, &wx, &wy, &ww, &wh);
        wid_raise(hv - 2100);
        wid_rs = hv - 2100; wid_rs_mx = x; wid_rs_my = y; wid_rs_w0 = ww; wid_moved = 0;
        select_icon(-1); return;
    }
    if (hv >= 2000 && hv < 2000 + NWID) {
        wid_raise(hv - 2000);
        wid_drag = hv - 2000; wid_dx = x - wid[wid_drag].x; wid_dy = y - wid[wid_drag].y; wid_moved = 0;
        select_icon(-1); return;
    }
    if (hv >= 600 && hv < 700) {
        int id = hv - 600;
        win_t *w = &wins[id];
        if (order[nord - 1] != id) { bring_front(id); damage_win(id); damage_task(); }
        if (y < w->y + TITLE_H) {
            if (w->max) return;                       /* a maximised window stays put */
            drag = id; drag_dx = x - w->x; drag_dy = y - w->y;
            return;
        }
        if (w->type == W_CALC) {
            int idb = calc_hit(x, y, w->x + 1, w->y + TITLE_H, w->w - 2, w->h - TITLE_H - 1);
            if (idb >= 0) { calc_button(idb); damage_win(id); }
            return;
        }
        if (w->type == W_FILES) {
            int row = (y - (w->y + TITLE_H + 26)) / 24;
            if (y >= w->y + TITLE_H + 26 && row >= 0) {
                int idx = w->scroll + row;
                char n[32]; u32 s;
                if (file_entry(idx, n, &s)) {
                    u32 now = api->ticks();
                    if (idx == w->sel && last_click_id == 7000 + id && now - last_click_t < 45) {
                        if (pki_file_name(n)) {
                            pki_info_t pi;
                            api->pki_open(n, &pi);  /* failure is drawn by the wizard */
                            if (app_open("installer.pico") < 0) api->pki_close();
                        } else if (image_file_name(n)) {
                            if (open_image_file(n) < 0) win_open(W_ERROR, 560, 220, "browser.pico");
                        } else if (open_with_handler(n)) {
                        } else {
                            win_open(W_NOTE, 520, 360, n);
                        }
                    }
                    if (idx != w->sel) { w->sel = idx; damage_win(id); }
                    last_click_id = 7000 + id;
                    last_click_t = now;
                }
            }
        }
        return;
    }
    if (hv >= 500 && hv < 500 + icon_count) {
        int i = hv - 500;
        u32 now = api->ticks();
        if (desk_sel == i && last_click_id == hv && now - last_click_t < 45) desk_open(i);
        int ix, iy; icon_pos(i, &ix, &iy);
        icon_drag = i; icon_dx = x - ix; icon_dy = y - iy;
        icon_down_x = x; icon_down_y = y; icon_moved = 0;
        select_icon(i);
        last_click_id = hv;
        last_click_t = now;
        return;
    }
    select_icon(-1);
}

/* ---- keyboard ---- */

static void key(int k)
{
    if (u_locked) { login_key(k); return; }
    if (context_open) {
        if (k == 27) { context_open = 0; damage_all(); }
        return;
    }
    if (k == KEY_SUPER || k == KEY_F1) { open_start(); return; }
    if (users_key(k)) return;                     /* a form in the Accounts window has the keyboard */

    if (start_open) {
        if (k == 27) {
            if (power_open) { power_open = 0; damage_start(); }
            else open_start();
        } else if (k == KEY_UP)   { if (start_sel - sm_cols() >= 0) { start_sel -= sm_cols(); damage_start(); } }
        else if (k == KEY_DOWN)   { int n = start_sel + sm_cols(); if (n > nshown - 1) n = nshown - 1; if (n != start_sel && n >= 0) { start_sel = n; damage_start(); } }
        else if (k == KEY_LEFT)   { if (start_sel > 0) { start_sel--; damage_start(); } }
        else if (k == KEY_RIGHT)  { if (start_sel < nshown - 1) { start_sel++; damage_start(); } }
        else if (k == '\n' || k == '\r') launch_shown(start_sel);
        else if (k == '\b') { if (qlen) query[--qlen] = 0; filter_programs(); damage_start(); }
        else if (k == 22 && api->version >= 33 && api->clip_text) {      /* Ctrl+V */
            char t[64];
            if (api->clip_text(t, sizeof t) > 0)
                for (int i = 0; t[i] && t[i] != '\n' && qlen < 20; i++)
                    if (t[i] >= 32 && t[i] < 127) { query[qlen++] = t[i]; query[qlen] = 0; }
            filter_programs(); damage_start();
        }
        else if ((k == 3 || k == 24) && api->version >= 33 && api->clip_set && qlen) {   /* Ctrl+C / Ctrl+X */
            api->clip_set(CLIP_TEXT, query, qlen);
            if (k == 24) { qlen = 0; query[0] = 0; filter_programs(); }
            damage_start();
        }
        else if (k >= 32 && k < 127 && qlen < 20) {
            query[qlen++] = (char)k; query[qlen] = 0;
            filter_programs();
            damage_start();
        }
        return;
    }

    if (!nord && (k == KEY_PGUP || k == KEY_PGDN)) {
        icon_page_step(k == KEY_PGUP ? -1 : 1); return;
    }
    if (k == KEY_F2 && nord > 1) {                       /* next window */
        int id = order[0];
        bring_front(id);
        wins[id].min = 0;
        damage_all();
        return;
    }
    if (k == KEY_F3 && nord) { win_max(order[nord - 1]); return; }
    if (nord && wins[order[nord - 1]].open && !wins[order[nord - 1]].min
        && wins[order[nord - 1]].type == W_APP) {
        int id = order[nord - 1];
        if (k == KEY_F4) { win_close(id); return; }
        api->win_key(wins[id].sid, k);                   /* everything else is the program's */
        return;
    }
    if (nord && wins[order[nord - 1]].type == W_NET && !wins[order[nord - 1]].min && wf_key(k)) return;
    if ((k == 27 || k == KEY_F4) && nord) { win_close(order[nord - 1]); return; }
    if (nord) {
        int id = order[nord - 1];
        win_t *w = &wins[id];
        if (w->min) return;
        if (k == KEY_UP) {
            if (w->type == W_FILES) { if (w->sel > 0) w->sel--; if (w->sel < w->scroll) w->scroll = w->sel; }
            else if (w->scroll > 0) w->scroll--;
            damage_win(id);
        }
        if (k == KEY_DOWN) {
            if (w->type == W_FILES) {
                w->sel++;
                int rows = (w->h - TITLE_H - 27) / 24;
                if (w->sel >= w->scroll + rows) w->scroll = w->sel - rows + 1;
            } else w->scroll++;
            damage_win(id);
        }
        if (k == KEY_PGUP) { w->scroll -= 8; damage_win(id); }
        if (k == KEY_PGDN) { w->scroll += 8; damage_win(id); }
        if (w->type == W_CALC) {
            if (k >= '0' && k <= '9') { calc_push_digit(k - '0'); damage_win(id); }
            else if (k == '+') { calc_operator(1); damage_win(id); }
            else if (k == '-') { calc_operator(2); damage_win(id); }
            else if (k == '*') { calc_operator(3); damage_win(id); }
            else if (k == '/') { calc_operator(4); damage_win(id); }
            else if (k == '\n' || k == '\r' || k == '=') { calc_button(24); damage_win(id); }
            else if (k == 'c' || k == 'C') { calc_button(10); damage_win(id); }
            else if (k == '\b') { calc_button(11); damage_win(id); }
        }
        if (w->type == W_FILES && (k == '\n' || k == '\r')) {
            char n[32]; u32 s;
            if (file_entry(w->sel, n, &s)) {
                if (pki_file_name(n)) {
                    pki_info_t pi;
                    api->pki_open(n, &pi);
                    if (app_open("installer.pico") < 0) api->pki_close();
                } else if (image_file_name(n)) {
                    if (open_image_file(n) < 0) win_open(W_ERROR, 560, 220, "browser.pico");
                } else if (open_with_handler(n)) {
                } else {
                    win_open(W_NOTE, 520, 360, n);
                }
            }
        }
    }
}

/* ---- program windows: feed them input, collect their pixels ---- */

static int app_wheel;

static void app_service(void)
{
    audio_test_service();
    for (int id = 0; id < NWIN; id++) {
        win_t *x = &wins[id];
        if (!x->open || x->type != W_APP) continue;

        u8 *pix; int sw, sh, ox, oy, dw, dh;
        if (api->win_info(x->sid, &pix, &sw, &sh) <= 0) {   /* the program ended */
            int was_installer = seq(x->file, "Installer");
            win_close(id);
            if (was_installer) {
                load_programs();
                load_icons();
                icon_defaults(); icon_layout_load();
                damage_all();
            }
            continue;
        }
        if (!app_rect(x, &ox, &oy, &dw, &dh, &sw, &sh)) continue;

        int top = nord && order[nord - 1] == id && !x->min && !start_open && !context_open;
        int rx = -32768, ry = -32768, b = 0, wh = 0;
        if (top && have_mouse) {
            int inside = mx >= ox && my >= oy && mx < ox + dw && my < oy + dh &&
                         mx < x->x + x->w - 1 && my < x->y + x->h - 1;
            rx = (mx - ox) * sw / dw;
            ry = (my - oy) * sh / dh;
            if (mx < ox) rx = -1;
            if (my < oy) ry = -1;
            /* Pointer outside the program: always the same "not here" value.
             * Programs (Files, 3D Studio...) redraw whenever the pointer
             * position they receive changes, so tracking the mouse across the
             * whole desktop made them repaint on every single mouse move. */
            if (!inside || u_locked) { rx = -1; ry = -1; }
            if (inside && !u_locked && resize_id < 0 && drag < 0) { b = mb; wh = app_wheel; }
        }
        api->win_input(x->sid, top, rx, ry, b, wh);

        int r[4];
        if (api->win_dirty(x->sid, r) && !x->min) {
            int dx0 = ox + r[0] * dw / sw;
            int dy0 = oy + r[1] * dh / sh;
            int dx1 = ox + (r[2] * dw + sw - 1) / sw;
            int dy1 = oy + (r[3] * dh + sh - 1) / sh;
            damage(dx0, dy0, dx1 - dx0, dy1 - dy0);
        }
    }
    app_wheel = 0;
}

/* ---- main ---- */

int app_main(int argc, char **argv)
{
    (void)argc; (void)argv;
    if (!api->gfx_mode(1)) {
        api->puts("PicoOS desktop needs a VGA or firmware framebuffer.\n");
        return 1;
    }
    api->gfx_size(&W, &H);
    if (!api->gfx256() || W < 640 || H < 400) {
        /* 16-colour fallback: the classic menu works on anything */
        api->gfx_mode(0);
        return api->run("classic.pico", 0, 0);
    }
    bb = (u32 *)api->malloc((size_t)W * (size_t)H * 4);
    wp = (u32 *)api->malloc((size_t)W * (size_t)H * 4);
    if (!bb || !wp) {
        api->gfx_mode(0);
        return api->run("classic.pico", 0, 0);
    }
    api->cursor(0);
    api->cursor_at(0, 0, 0);       /* no direct hide/show pointer on desktop */
    /* Windows still open from a desktop that was stopped have no owner any
     * more and would keep the window slots: close them first. */
    for (int i = 0; i < 8; i++) api->win_close(i);
    colors_load();
    load_palette();
    {
        int saved_theme = load_wall_theme();
        apply_wall_theme(saved_theme >= 0 ? saved_theme : WALL_PHOTO);
    }
    load_audio_settings();
    load_programs();
    load_icons();
    icon_defaults();
    icon_layout_load();
    wid_load();
    users_boot();                      /* accounts: show the login screen (or go straight in) */

    mx = W / 2; my = H / 2;
    dsp_startup();                    /* a new resolution on trial: ask to keep it */
    damage_all();
    flush();

    int tick = 0;
    while (running) {
        int b = 0, px = mx, py = my;
        int oldx = mx, oldy = my, old_have = have_mouse;
        have_mouse = (api->version >= 23 && api->mouse_px_raw)
                   ? api->mouse_px_raw(&px, &py, &b)
                   : api->mouse_px(&px, &py, &b);
        if (have_mouse) {
            int moved = (px != mx || py != my);
            if (old_have && moved) {
                damage_cursor_move(oldx, oldy, px, py);
            } else if (!old_have) {
                damage_cursor(px, py);
            }
            mx = px; my = py; mb = b;
            int hv = hit_hover(mx, my);
            if (hv != hover) {
                int old = hover;
                hover = hv;
                damage_hover(old);        /* only the two buttons that change */
                damage_hover(hv);
            }
            if ((mb & 2) && !(old_mb & 2) && !u_locked && !start_open && my < tb_y() && hit_hover(mx, my) == -1)
                context_open_at(mx, my);
            if ((mb & 1) && !(old_mb & 1)) click(mx, my);
            if (!(mb & 1)) {
                if (audio_slider_drag) { audio_slider_drag = 0; audio_commit(); }
                if (resize_id >= 0) {
                    win_t *rw = &wins[resize_id];
                    if (rw->type == W_APP && rw->responsive) app_resize(rw);
                }
                /* A final full repaint clears any stale desktop regions after
                 * moving or resizing, including on unusual display drivers. */
                if (drag >= 0 || resize_id >= 0 || icon_moved) damage_all();
                if (icon_drag >= 0 && icon_moved) { icon_save_warning = icon_layout_save() < 0 ? 1 : 0; last_click_id = -1; }
                drag = -1; icon_drag = -1; icon_moved = 0; resize_id = -1;
                if (wid_rs >= 0 && wid_moved) wid_resolve(wid_rs);
                if ((wid_drag >= 0 || wid_rs >= 0) && wid_moved) { wid_commit(); damage_all(); }
                wid_drag = -1; wid_rs = -1; wid_moved = 0;
            }
            if (audio_slider_drag && moved) {
                int bx, by, bw, bh;
                if (audio_slider_drag == 1) {
                    int id = win_find(W_SETTINGS);
                    if (id >= 0) { settings_volume_rect(&wins[id], &bx, &by, &bw, &bh); audio_volume_at(mx, bx, bw); }
                } else {
                    audio_popup_slider_rect(&bx, &by, &bw, &bh); audio_volume_at(mx, bx, bw);
                }
            }
            if (resize_id >= 0 && moved) {
                win_t *w = &wins[resize_id];
                int l = resize_x, t = resize_y, r = l + resize_w, bottom = t + resize_h;
                int dx = mx - resize_mx, dy = my - resize_my;
                int minw = w->type == W_APP ? (w->responsive ? 340 : 220) : 340;
                int minh = w->type == W_APP ? 150 : 240;
                if (w->type == W_APP && seq(w->file, "Installer")) {
                    minw = 460; minh = 400;
                    if (minw > W) minw = W;
                    if (minh > H - TB_H) minh = H - TB_H;
                }
                damage_win(resize_id);
                if (resize_edges & 1) { l += dx; if (l < 0) l = 0; if (l > r - minw) l = r - minw; }
                if (resize_edges & 2) { r += dx; if (r > W) r = W; if (r < l + minw) r = l + minw; }
                if (resize_edges & 4) { t += dy; if (t < 0) t = 0; if (t > bottom - minh) t = bottom - minh; }
                if (resize_edges & 8) { bottom += dy; if (bottom > H - TB_H) bottom = H - TB_H; if (bottom < t + minh) bottom = t + minh; }
                w->x = l; w->y = t; w->w = r - l; w->h = bottom - t;
                if (w->type == W_APP && w->responsive && api->ms() - resize_last_ms >= 60) {
                    app_resize(w);
                    resize_last_ms = api->ms();
                }
                damage_win(resize_id);
            } else if (drag >= 0 && moved) {
                win_t *w = &wins[drag];
                int old_wx = w->x, old_wy = w->y;
                w->x = mx - drag_dx;
                w->y = my - drag_dy;
                if (w->y < 0) w->y = 0;
                if (w->y > H - TB_H - TITLE_H) w->y = H - TB_H - TITLE_H;
                if (w->x < -w->w + 80) w->x = -w->w + 80;
                if (w->x > W - 80) w->x = W - 80;
                /* Present old and new window bounds together, so even a
                 * fast pointer jump is repainted in the same screen update. */
                int left = old_wx < w->x ? old_wx : w->x;
                int top = old_wy < w->y ? old_wy : w->y;
                int right = old_wx > w->x ? old_wx : w->x;
                int bottom = old_wy > w->y ? old_wy : w->y;
                damage(left - 18, top - 18, right - left + w->w + 36,
                       bottom - top + w->h + 44);
            } else if (wid_drag >= 0 && moved) {
                damage_widget(wid_drag);
                wid[wid_drag].x = mx - wid_dx; wid[wid_drag].y = my - wid_dy;
                wid_clamp(wid_drag); wid_moved = 1;
                damage_widget(wid_drag);
            } else if (wid_rs >= 0 && moved) {
                /* the size snaps to the nearest of the four steps */
                int want = wid_rs_w0 + (mx - wid_rs_mx), best = wid[wid_rs].size, bd = 1 << 30;
                for (int sz = 1; sz <= WID_SIZES; sz++) {
                    int ww, wh; wid_dims(wid_rs, sz, &ww, &wh);
                    int dd = ww - want; if (dd < 0) dd = -dd;
                    if (dd < bd) { bd = dd; best = sz; }
                }
                if (best != wid[wid_rs].size) {
                    damage_widget(wid_rs);
                    wid[wid_rs].size = best; wid_clamp(wid_rs); wid_moved = 1;
                    damage_widget(wid_rs);
                    int id = win_find(W_WIDGETS); if (id >= 0) damage_win(id);
                }
            } else if (icon_drag >= 0 && moved && !start_open &&
                       (icon_moved || mx-icon_down_x > 3 || icon_down_x-mx > 3 || my-icon_down_y > 3 || icon_down_y-my > 3)) {
                icon_moved = 1; last_click_id = -1;
                int ox = icon_x[icon_drag], oy = icon_y[icon_drag];
                icon_x[icon_drag] = mx - icon_dx;
                icon_y[icon_drag] = my - icon_dy;
                if (icon_x[icon_drag] < 8) icon_x[icon_drag] = 8;
                if (icon_y[icon_drag] < 8) icon_y[icon_drag] = 8;
                if (icon_x[icon_drag] > W - 82) icon_x[icon_drag] = W - 82;
                if (icon_y[icon_drag] > H - TB_H - 82) icon_y[icon_drag] = H - TB_H - 82;
                /* an icon with a two-line label reaches y + 83 (second line
                 * plus its shadow): repaint all of it, or the old label
                 * stays behind when the icon moves up */
                damage(ox - 8, oy - 8, ICON_DMG_W, ICON_DMG_H);
                damage(icon_x[icon_drag] - 8, icon_y[icon_drag] - 8, ICON_DMG_W, ICON_DMG_H);
            }
            int wh = api->mouse_wheel();
            if (wh) {
                int target = (hover >= 600 && hover < 700) ? hover - 600 : -1;
                if (start_open && hover >= 300 && hover < 400) {
                    start_sel -= wh * sm_cols();
                    if (start_sel < 0) start_sel = 0;
                    if (start_sel > nshown - 1) start_sel = nshown - 1;
                    damage_start();
                } else if (target >= 0 && wins[target].type == W_APP) {
                    app_wheel += wh;
                } else if (target >= 0) {
                    wins[target].scroll -= wh * 3;
                    damage_win(target);
                }
            }
            old_mb = mb;
        } else if (old_have) {
            damage_cursor(oldx, oldy);   /* pointer device disappeared */
        }

        {
            int hh, mm, ss;
            api->rtc(&hh, &mm, &ss);
            if (mm != last_min) {                 /* the clocks tick once a minute */
                last_min = mm;
                damage(tray_x() + TRAY_W - 80, tray_y() - 8, 90, TRAY_H + 16);     /* the clock in the status pill */
                damage_widgets();
            }
            tick++;
        }
        dsp_service();
        {   /* one honest sample per second; repaint the Task Manager when it changes */
            u32 before = tm_samples;
            task_hist_update();
            if (tm_samples != before) { int tm = win_find(W_TASK); if (tm >= 0 && !wins[tm].min) damage_win(tm); }
        }
        if ((tick % 100) == 0) { damage_widget(WG_SYS); damage_widget(WG_NET); }

        /* the system and USB windows show live numbers: refresh them now and then */
        if ((tick % 100) == 0) {
            int s = win_find(W_SYS), u = win_find(W_USB);
            if (s >= 0 && !wins[s].min) damage_win(s);
            if (u >= 0 && !wins[u].min) damage_win(u);
            int nw = win_find(W_NET);
            if (nw >= 0 && !wins[nw].min) damage_win(nw);
            damage_task();
        }

        /* A windowed installer cannot make a surface visible by spawning it
         * directly: this desktop owns the visible window list.  Consume its
         * bounded request through the same app_open() path as an icon. */
        if (api->win_launch) {
            const char *launch = api->win_launch(NULL);
            if (launch) {
                if (seq(launch, "@wallpaper")) {
                    int saved_theme = load_wall_theme();
                    apply_wall_theme(saved_theme >= 0 ? saved_theme : WALL_PHOTO);
                } else {
                    load_programs();
                    load_icons();
                    icon_defaults(); icon_layout_load();
                    damage_all();
                    /* "program\x01argument": a program opened with a file */
                    char prog[64]; int k = 0;
                    while (launch[k] && launch[k] != 1 && k < 63) { prog[k] = launch[k]; k++; }
                    prog[k] = 0;
                    if (launch[k] == 1) {
                        if (app_open_arg(prog, launch + k + 1) < 0) win_open(W_ERROR, 560, 220, prog);
                    } else if (*launch && app_open(launch) < 0)
                        win_open(W_ERROR, 560, 220, launch);
                }
            }
        }

        net_service();
        app_service();
        zoom_tick();
        {   /* a text file was created / deleted / renamed by another program */
            static u32 txt_t0, txt_last; u32 nowt = api->ms();
            if (nowt - txt_t0 > 1000) {
                txt_t0 = nowt;
                u32 sg = txt_sig();
                if (txt_last && sg != txt_last) reload_icons();
                txt_last = sg ? sg : 1;
            }
        }
        if (ctx_anim) {                      /* context menu slide */
            if (!context_open) ctx_anim = 0;
            else {
                damage_context();
                if (api->ms() - ctx_t0 >= CTX_ANIM_MS) { ctx_anim = 0; damage_context(); }
            }
        }
        if (sm_anim) {                       /* start menu slide */
            damage_start();
            if (api->ms() - sm_t0 >= SM_ANIM_MS) { sm_anim = 0; damage_start(); }   /* final clean frame, with shadow */
        }
        flush();
        if (wf_busy) wf_run();

        {
            int k, guard = 0;
            while ((k = api->poll()) != 0 && guard++ < 16) {
                key(k);
                if (!running) break;
            }
        }
        /* Match GL3D's 1 ms input cadence.  Raw pixel polling also services
           USB input, so long desktop sleeps directly make the pointer lag. */
        tm_before_sleep();
        api->sleep(1);
        tm_after_sleep();
    }
    api->cursor_at(0, 0, 0);
    api->cursor(1);
    api->gfx_mode(0);
    return 0;
}
