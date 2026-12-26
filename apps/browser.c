/* browser.c -- a graphical web browser for PicoOS
 *
 * Address bar, back / forward / reload, clickable links, headings in big
 * type, a scrollbar and the mouse wheel. It draws into its own off-screen
 * picture and hands the whole thing to the window in one go, so it never
 * flickers, and it runs fine while the rest of the desktop keeps working.
 *
 * What it reads: HTML (headings, paragraphs, lists, links, bold, code,
 * preformatted text, simple tables and real PNG/JPEG images), a bounded
 * subset of CSS (tag/class/id colour, background, size/alignment) and GET forms.
 * QuickJS executes real ECMAScript against a mutable DOM; inline and external
 * scripts, events, timers and javascript: links update the rendered page.
 * Back/Forward uses a four-page memory cache instead of refetching.
 *
 * https works, but the kernel does not check certificates: the padlock is
 * amber on purpose ("encrypted, identity not verified").
 *
 * Keys:  L or F6 = address bar    Backspace = back    R or F5 = reload
 *        arrows / PgUp / PgDn / Home / End / Space scroll    Esc = quit
 */

#include "picoapp.h"
#include "browser_dom.h"
#include "browser_js.h"
#include "browser_media.h"
#include "browser_range.h"
#include "browser_sites.h"
#include "browser_palette.h"
#include "browser_image.h"
#include "browser_color.h"
#include "browser_download.h"
#include "browser_viewer.h"
#include "pico_cpu.h"
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------ colours -- */
/* 0..15 are the classic VGA colours; 216..255 are five hues in eight
 * shades (the desktop palette has them, and we load them ourselves when
 * running full screen). */
#define WHITE   15
#define HGREY(s) (216 + 32 + (s))
#define HBLUE(s) (216 + 16 + (s))
#define HRED(s)  (216 + 0 + (s))
#define HGREEN(s) (216 + 8 + (s))
#define HYEL(s)  (216 + 24 + (s))

#define C_TEXT   HGREY(0)
#define C_LINK   HBLUE(7)
#define C_HEAD   HBLUE(2)
#define C_CODE   HRED(5)
#define C_MUTED  HGREY(4)
#define C_BAR    HGREY(7)
#define C_EDGE   HGREY(5)
#define C_HOVER  HGREY(6)

/* ------------------------------------------------------------ helpers -- */
static int  s_len(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void s_cpy(char *d, const char *s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void s_cat(char *d, const char *s, int max) { int l = s_len(d); s_cpy(d + l, s, max - l); }
static int  s_ncmp(const char *a, const char *b, int n)
{
    for (int i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return x < y ? -1 : 1;
        if (!x) return 0;
    }
    return 0;
}
static char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

/* ------------------------------------------------------------- screen -- */
static int PW, PH;                 /* the window's picture */
static u32 *fb;                     /* the page, 0x00RRGGBB: true colour */
/* A colour is either a palette number (the browser's UI colours, 0..255) or
 * an exact CSS colour with bit 24 set; CV() turns both into 0x00RRGGBB. */
#define RGBC(v) ((int)(0x1000000u | ((u32)(v) & 0xFFFFFFu)))
static u32 blook[256];
static inline u32 CV(int c) { return (c & 0x1000000) ? ((u32)c & 0xFFFFFFu) : blook[c & 255]; }
static int cx0, cy0, cx1, cy1;     /* clip rectangle */

#define TAB_H    34               /* the tab strip */
#define BAR_H    44               /* back/forward/reload/home + omnibox */
#define TOOL_H   (TAB_H + BAR_H)
#define STAT_H   22
#define GREY(i)  (176 + (i))      /* smooth neutral ramp: i * 255 / 23 */
#define C_STRIP  GREY(20)
#define C_OMNI   GREY(22)
#define C_ICON   GREY(8)
#define C_ICONH  GREY(21)
#define C_SEPAR  GREY(18)
#define SB_W     14

static void clip_all(void) { cx0 = 0; cy0 = 0; cx1 = PW; cy1 = PH; }

static void fill(int x, int y, int w, int h, int c)
{
    int x1 = x + w, y1 = y + h;
    if (x < cx0) x = cx0;
    if (y < cy0) y = cy0;
    if (x1 > cx1) x1 = cx1;
    if (y1 > cy1) y1 = cy1;
    if (x >= x1 || y >= y1) return;
    u32 v = CV(c);
    for (int j = y; j < y1; j++) {
        u32 *row = fb + j * PW;
        for (int i = x; i < x1; i++) row[i] = v;
    }
}

static void frame(int x, int y, int w, int h, int c)
{
    fill(x, y, w, 1, c); fill(x, y + h - 1, w, 1, c);
    fill(x, y, 1, h, c); fill(x + w - 1, y, 1, h, c);
}

#include "browser_font.h"
static void glyph(int x, int y, int ch, int scale, int c)
{
    /* bytes 0x80..0xFF use the browser's own Latin-1 + symbol glyphs */
    const u8 *g = (ch & 255) >= 128 ? ext_font[(ch & 255) - 128] : api->glyph_rows(ch & 255);
    if (!g) return;
    for (int r = 0; r < 16; r++) {
        u8 bits = g[r];
        if (!bits) continue;
        int py = y + r * scale;
        if (py + scale <= cy0 || py >= cy1) continue;
        for (int b = 0; b < 8; b++) {
            if (bits & (0x80 >> b)) fill(x + b * scale, py, scale, scale, c);
        }
    }
}

static void text(int x, int y, const char *s, int n, int scale, int c, int bold)
{
    for (int i = 0; i < n; i++) {
        int gx = x + i * 8 * scale;
        if (gx + 8 * scale < cx0 || gx >= cx1) continue;
        glyph(gx, y, (u8)s[i], scale, c);
        if (bold) glyph(gx + 1, y, (u8)s[i], scale, c);
    }
}

/* ---------------------------------------------------------- the page -- */

#define MAXITEM  7000
#define POOL_MAX (160 * 1024)
/* Large real pages (not media) are bounded independently of RAM size.  The
 * former 2 MiB cap rejected current YouTube Home/search responses before
 * their genuine data could be transformed.  Playback still uses ranges. */
#define PAGE_MAX (8 * 1024 * 1024)
#define SITE_PAGE_CAP (512 * 1024)
#define PKI_DOWNLOAD_CAP (1024 * 1024)
#define MAXLINK  600
#define URLMAX   1024
#define CACHE_N  8                /* tabs switch through this cache too */
static int cache_cap = 128 * 1024;

#define F_BOLD   1
#define F_LINK   2
#define F_CODE   4
#define F_HEAD   8
#define F_RULE   16
#define F_BULLET 32
#define F_MUTED  64
#define F_ITAL   128
#define F_COLOR  256
#define F_BGCOL  512
#define F_BOX    1024
#define F_INPUT  2048
#define F_BUTTON 4096
#define F_BORDER 8192
#define F_IMAGE  16384

typedef struct {
    int y;
    short x, w, h;
    u8 scale, len;
    u16 flags, link;
    int fg, bg;
    int off;
    short image;                 /* image-cache index + 1, zero for text */
} item_t;

static item_t *items;
static int nitems;
static char *pool;
static int pool_n;
static int link_off[MAXLINK];
static dom_node *link_nodes[MAXLINK];
static int nlinks;
static dom_node *layout_current_node;
static dom_node **layout_dom_nodes;
static int layout_dom_count, layout_dom_pos;
static int content_h, main_y;
static int float_active, float_wrap, float_bottom, float_original_right, layout_unordered;
#define MAXANCHOR 256
static char anchor_name[MAXANCHOR][64];
static int anchor_y[MAXANCHOR], anchor_count;
static char *page;
static char title[100];

#define MAXIMAGES 64
#define IMAGE_DOWNLOAD_CAP (768 * 1024)
#define IMAGE_PIXEL_BUDGET (768 * 1024)
typedef struct {
    char src[URLMAX];
    u32 *pixels;                 /* 0x00RRGGBB */
    short w, h;
    short state;                 /* 0 queued, 1 decoded, -1 unavailable */
    u32 bytes;
} web_image_t;
static web_image_t web_images[MAXIMAGES];
static int web_image_count;
static u32 web_image_bytes;

#define MAXFORM 16
#define MAXCTRL 64
typedef struct { char action[URLMAX]; u8 method_get; } form_t;
typedef struct {
    char name[48], value[96], label[48];
    u8 form, type;                 /* 0 text, 1 hidden, 2 submit */
} ctrl_t;
static form_t forms[MAXFORM];
static ctrl_t ctrls[MAXCTRL];
static dom_node *form_nodes[MAXFORM + 1];
static dom_node *ctrl_nodes[MAXCTRL + 1];
static int nforms, nctrls;

/* layout state */
static struct {
    int x, y, left, right, lineh, pend;
    int scale, bold_n, code_n, ital_n, head, pre, indent, link, in_title, skip_space;
    int pending_space, base_left;
    int fg, bg, border, align, hidden;
    u16 css_flags;
    int form, in_button;
    char button_label[48];
    int list_depth, list_num[8];
    char word[130];
    int wn;
} L;

static int cur_flags(void)
{
    int f = 0;
    if (L.bold_n || L.head) f |= F_BOLD;
    if (L.code_n || L.pre) f |= F_CODE;
    if (L.ital_n) f |= F_ITAL;
    if (L.link) f |= F_LINK;
    if (L.head) f |= F_HEAD;
    f |= L.css_flags & (F_COLOR | F_BGCOL);
    return f;
}

static void add_item(int x, int y, int w, int scale, int flags, int link, const char *s, int n)
{
    if (L.hidden || nitems >= MAXITEM || pool_n + n + 1 > POOL_MAX) return;
    item_t *it = &items[nitems++];
    it->x = (short)x; it->y = y; it->w = (short)w; it->h = (short)(16 * scale); it->scale = (u8)scale;
    it->flags = (u16)flags; it->len = (u8)n; it->link = (u16)link; it->off = pool_n;
    it->image = 0; it->fg = L.fg; it->bg = L.bg;
    for (int i = 0; i < n; i++) pool[pool_n++] = s[i];
    pool[pool_n++] = 0;
}

static void add_box(int x, int y, int w, int h, int fg, int bg, u16 flags)
{
    if (L.hidden || nitems >= MAXITEM || h <= 0 || w <= 0) return;
    item_t *it = &items[nitems++];
    it->x = (short)x; it->y = y; it->w = (short)w; it->h = (short)h;
    it->scale = 1; it->len = 0; it->link = 0; it->off = 0;
    it->fg = fg; it->bg = bg; it->flags = F_BOX | flags; it->image = 0;
}

static void end_line(void)
{
    if (float_wrap && L.y >= float_bottom) {
        L.right = float_original_right; float_wrap = 0;
    }
    if (L.lineh && L.align) {
        int lo = L.right, hi = L.left;
        for (int i = 0; i < nitems; i++) {
            item_t *it = &items[i];
            if (it->y != L.y || (it->flags & F_BOX)) continue;
            if (it->x < lo) lo = it->x;
            if (it->x + it->w > hi) hi = it->x + it->w;
        }
        if (hi > lo) {
            int delta = L.align == 2 ? L.right - hi : L.left + ((L.right - L.left) - (hi - lo)) / 2 - lo;
            for (int i = 0; i < nitems; i++)
                if (items[i].y == L.y && !(items[i].flags & F_BOX)) items[i].x = (short)(items[i].x + delta);
        }
    }
    if (L.lineh) { L.y += L.lineh; L.lineh = 0; }
    L.x = L.left;
}

static void block(int px)
{
    end_line();
    if (px > L.pend) L.pend = px;
}

static void start_line_if_needed(int h)
{
    if (!L.lineh && L.pend) { if (L.y > 0) L.y += L.pend; L.pend = 0; }
    if (h > L.lineh) L.lineh = h;
}

static void flush_word(void)
{
    if (!L.wn) return;
    int sc = L.scale, cw = 8 * sc;
    int n = L.wn, off = 0;
    while (n > 0) {
        int take = n;
        int w = take * cw;
        if (!L.pre) {
            if (L.pending_space && L.lineh && L.x > L.left) {
                if (L.x + cw + w > L.right) end_line(); else L.x += cw;
            } else if (L.lineh && L.x > L.left && L.x + w > L.right) {
                end_line();
            }
            int room = (L.right - L.left) / cw;                  /* a word longer than a line is cut */
            if (take > room && room > 4) { take = room; w = take * cw; }
        }
        start_line_if_needed(16 * sc + 4);
        add_item(L.x, L.y, w, sc, cur_flags(), L.link, L.word + off, take);
        L.x += w;
        L.pending_space = 0;
        off += take; n -= take;
        if (n > 0) end_line();
    }
    L.wn = 0;
}

static void put_ch(int c)
{
    if (L.in_title) { int l = s_len(title); if (l < (int)sizeof title - 1 && !(c == ' ' && !l)) { title[l] = (char)c; title[l + 1] = 0; } return; }
    if (L.in_button) {
        int l = s_len(L.button_label);
        if (c == '\n' || c == '\r' || c == '\t') c = ' ';
        if (l < (int)sizeof L.button_label - 1 && !(c == ' ' && (!l || L.button_label[l - 1] == ' '))) {
            L.button_label[l] = (char)c; L.button_label[l + 1] = 0;
        }
        return;
    }
    if (L.hidden) return;
    if (L.pre) {
        if (c == '\n') { flush_word(); if (!L.lineh) start_line_if_needed(16 * L.scale + 4); end_line(); return; }
        if (c == '\r') return;
        if (c == '\t') { for (int i = 0; i < 4; i++) put_ch(' '); return; }
        if (L.wn < 120) L.word[L.wn++] = (char)c; else { flush_word(); L.word[L.wn++] = (char)c; }
        return;
    }
    if (c == ' ' || c == '\n' || c == '\t' || c == '\r') { flush_word(); L.pending_space = 1; return; }
    if (L.wn >= 120) flush_word();
    L.word[L.wn++] = (char)c;
}

/* code points the font cannot show become something sensible */
/* The console font is plain ASCII, so accented letters are shown without
 * their accents (e acute -> e) and a few symbols as short words. */
static const char *const LATIN1[95] = {
    "!",
    "c",
    "GBP",
    "$",
    "JPY",
    "|",
    "S",
    "\"",
    "(c)",
    "a",
    "<<",
    "-",
    "",
    "(R)",
    "-",
    "o",
    "+/-",
    "2",
    "3",
    "'",
    "u",
    "P",
    ".",
    ",",
    "1",
    "o",
    ">>",
    "1/4",
    "1/2",
    "3/4",
    "?",
    "A",
    "A",
    "A",
    "A",
    "A",
    "A",
    "AE",
    "C",
    "E",
    "E",
    "E",
    "E",
    "I",
    "I",
    "I",
    "I",
    "D",
    "N",
    "O",
    "O",
    "O",
    "O",
    "O",
    "x",
    "O",
    "U",
    "U",
    "U",
    "U",
    "Y",
    "Th",
    "ss",
    "a",
    "a",
    "a",
    "a",
    "a",
    "a",
    "ae",
    "c",
    "e",
    "e",
    "e",
    "e",
    "i",
    "i",
    "i",
    "i",
    "d",
    "n",
    "o",
    "o",
    "o",
    "o",
    "o",
    "/",
    "o",
    "u",
    "u",
    "u",
    "u",
    "y",
    "th",
    "y"
};

static void put_cp(int cp)
{
    if (cp < 0x80) { put_ch(cp); return; }
    if (cp >= 0xA1 && cp <= 0xFF) { put_ch(cp); return; }      /* real Latin-1 glyph */
    for (int i = 0; i < 32; i++) if (ext_symbol_cp[i] == cp) { put_ch(0x80 + i); return; }
    if (cp >= 0x100 && cp < 0x250) { put_ch((u8)latin_ext_base[cp - 0x100]); return; }
    if (cp >= 0x80 && cp < 0xA0) return;                       /* C1 controls */
    (void)LATIN1;
    switch (cp) {
    case 0xA0: case 0x2009: case 0x200A: case 0x2002: case 0x2003: put_ch(' '); break;
    case 0x2018: case 0x2019: case 0x201A: put_ch('\''); break;
    case 0x201C: case 0x201D: case 0x201E: put_ch('"'); break;
    case 0x2013: case 0x2010: case 0x2011: put_ch('-'); break;
    case 0x2032: put_ch('\''); break;
    case 0x25B8: case 0x25BA: put_ch(0x8E); break;
    case 0x2714: case 0x2705: put_ch(0x89); break;
    case 0x2716: case 0x274C: case 0x00D7: put_ch(0xD7); break;
    case 0x2764: put_ch(0x9A); break;
    case 0x02BB: case 0x02BC: case 0x02B9: put_ch('\''); break;
    case 0x0251: put_ch('a'); break;
    case 0x0254: put_ch('o'); break;
    case 0x025B: put_ch('e'); break;
    case 0x0283: put_ch('s'); break;
    case 0x0292: put_ch('z'); break;
    case 0x03B8: put_ch('t'); put_ch('h'); break;
    case 0x02D0: put_ch(':'); break;
    case 0x02CC: put_ch(','); break;
    case 0x2022: case 0x25CF: case 0x25AA: put_ch('*'); break;
    case 0x2026: put_ch('.'); put_ch('.'); put_ch('.'); break;
    case 0x20AC: put_ch('E'); put_ch('U'); put_ch('R'); break;
    case 0x2122: put_ch('T'); put_ch('M'); break;
    case 0x2192: put_ch('-'); put_ch('>'); break;
    case 0x2190: put_ch('<'); put_ch('-'); break;
    case 0x200B: case 0x200C: case 0x200D: case 0xFEFF: case 0xAD: break;
    default: put_ch('?'); break;
    }
}

static int ent_cp(const char *s, int left, int *adv)
{
    *adv = 0;
    if (left < 3 || s[0] != '&') return -1;
    if (s[1] == '#') {
        int i = 2, v = 0, n = 0, hex = 0;
        if (s[i] == 'x' || s[i] == 'X') { hex = 1; i++; }
        while (i < left && n < 7) {
            char c = s[i]; int d;
            if (c >= '0' && c <= '9') d = c - '0';
            else if (hex && c >= 'a' && c <= 'f') d = c - 'a' + 10;
            else if (hex && c >= 'A' && c <= 'F') d = c - 'A' + 10;
            else break;
            v = v * (hex ? 16 : 10) + d; i++; n++;
        }
        if (n && i < left && s[i] == ';') { *adv = i + 1; return v; }
        return -1;
    }
    static const struct { const char *n; int cp; } ent[] = {
        { "amp;", '&' }, { "lt;", '<' }, { "gt;", '>' }, { "quot;", '"' }, { "apos;", '\'' },
        { "nbsp;", ' ' }, { "copy;", 0xA9 }, { "reg;", 0xAE }, { "hellip;", 0x2026 },
        { "mdash;", 0x2014 }, { "ndash;", 0x2013 }, { "lsquo;", 0x2018 }, { "rsquo;", 0x2019 },
        { "ldquo;", 0x201C }, { "rdquo;", 0x201D }, { "laquo;", 0xAB }, { "raquo;", 0xBB },
        { "bull;", 0x2022 }, { "middot;", 0xB7 }, { "times;", 0xD7 }, { "deg;", 0xB0 },
        { "plusmn;", 0xB1 }, { "euro;", 0x20AC }, { "pound;", 0xA3 }, { "yen;", 0xA5 },
        { "sect;", 0xA7 }, { "para;", 0xB6 }, { "trade;", 0x2122 }, { "rarr;", 0x2192 },
        { "larr;", 0x2190 }, { "eacute;", 0xE9 }, { "egrave;", 0xE8 }, { "agrave;", 0xE0 },
        { "uuml;", 0xFC }, { "ouml;", 0xF6 }, { "auml;", 0xE4 }, { "szlig;", 0xDF },
        { "ccedil;", 0xE7 }, { "ntilde;", 0xF1 }, { "iexcl;", 0xA1 }, { "frac12;", 0xBD },
    };
    for (unsigned i = 0; i < sizeof ent / sizeof ent[0]; i++) {
        int l = s_len(ent[i].n);
        if (left - 1 >= l && s_ncmp(s + 1, ent[i].n, l) == 0) { *adv = 1 + l; return ent[i].cp; }
    }
    return -1;
}

/* the text of one stretch between tags */
static void feed_text(const char *s, int n)
{
    for (int i = 0; i < n;) {
        u8 c = (u8)s[i];
        if (c == '&') {
            int adv; int cp = ent_cp(s + i, n - i, &adv);
            if (cp >= 0) { put_cp(cp); i += adv; continue; }
        }
        if (c < 0x80) { put_ch(c); i++; continue; }
        int cp = 0, need = 0;
        if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; need = 1; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; need = 2; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; need = 3; }
        else { put_ch('?'); i++; continue; }
        i++;
        while (need-- > 0 && i < n && ((u8)s[i] & 0xC0) == 0x80) cp = (cp << 6) | ((u8)s[i++] & 0x3F);
        put_cp(cp);
    }
}

/* ---- tags ---- */

static const char *find_attr(const char *a, const char *end, const char *key, int *vlen)
{
    int kl = s_len(key);
    const char *p = a;
    while (p < end) {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == '/')) p++;
        const char *name = p;
        while (p < end && *p != '=' && *p != ' ' && *p != '>' && *p != '\t' && *p != '\n' && *p != '/') p++;
        int nl = (int)(p - name);
        while (p < end && (*p == ' ' || *p == '\t')) p++;
        const char *val = p; int vl = 0;
        if (p < end && *p == '=') {
            p++;
            while (p < end && (*p == ' ' || *p == '\t')) p++;
            if (p < end && (*p == '"' || *p == '\'')) {
                char q = *p++; val = p;
                while (p < end && *p != q) p++;
                vl = (int)(p - val);
                if (p < end) p++;
            } else {
                val = p;
                while (p < end && *p != ' ' && *p != '>' && *p != '\t' && *p != '\n') p++;
                vl = (int)(p - val);
            }
            if (nl == kl && s_ncmp(name, key, kl) == 0) { *vlen = vl; return val; }
        } else if (nl == kl && s_ncmp(name, key, kl) == 0) { *vlen = 0; return val; }
        if (p == name) p++;
    }
    return 0;
}

static void restyle(void) { /* flags are derived on demand from the counters */ }

static void set_indent(int d)
{
    end_line();
    L.indent += d;
    if (L.indent < 0) L.indent = 0;
    L.left = L.base_left + L.indent;
    L.x = L.left;
}

static int name_is(const char *n, int nl, const char *w) { return nl == s_len(w) && s_ncmp(n, w, nl) == 0; }

static int ctrl_add(int type, const char *name, int name_len, const char *value, int value_len, const char *label)
{
    if (!L.form || nctrls >= MAXCTRL) return 0;
    int id = ++nctrls;
    ctrl_nodes[id] = layout_current_node;
    ctrl_t *c = &ctrls[id - 1];
    c->form = (u8)L.form; c->type = (u8)type;
    c->name[0] = c->value[0] = c->label[0] = 0;
    if (name) for (int i = 0; i < name_len && i < (int)sizeof c->name - 1; i++) { c->name[i] = name[i]; c->name[i + 1] = 0; }
    if (value) for (int i = 0; i < value_len && i < (int)sizeof c->value - 1; i++) { c->value[i] = value[i]; c->value[i + 1] = 0; }
    s_cpy(c->label, label, sizeof c->label);
    return id;
}

static void ctrl_item(int id)
{
    if (!id || L.hidden) return;
    ctrl_t *c = &ctrls[id - 1];
    if (c->type == 1) return;
    int is_button = c->type == 2;
    int w = is_button ? s_len(c->label) * 8 + 24 : 240;
    if (!is_button && w > L.right - L.left) w = L.right - L.left;
    if (L.lineh && L.x > L.left && L.x + w > L.right) end_line();
    start_line_if_needed(32);
    if (L.pending_space && L.x > L.left) L.x += 8;
    int before = nitems;
    add_item(L.x, L.y, w, 1, (is_button ? F_BUTTON | F_BOLD : F_INPUT) | (L.css_flags & (F_COLOR | F_BGCOL)), id,
             is_button ? c->label : "", is_button ? s_len(c->label) : 0);
    if (nitems > before) items[before].h = 28;
    L.x += w + 8;
    L.pending_space = 0;
}

static int attr_pixels(const char *attrs, const char *end, const char *name)
{
    int n = 0; const char *v = find_attr(attrs, end, name, &n);
    if (!v || n <= 0) return 0;
    int value = 0, digits = 0;
    for (int i = 0; i < n && v[i] >= '0' && v[i] <= '9'; i++) {
        if (value < 4096) value = value * 10 + v[i] - '0';
        digits++;
    }
    if (!digits || (digits < n && v[digits] == '%')) return 0;
    return value > 4096 ? 4096 : value;
}

static int image_slot(const char *src, int src_len, int w, int h)
{
    if (!src || src_len <= 0 || src_len >= URLMAX || w < 24 || h < 24) return -1;
    char decoded[URLMAX]; int dn = 0;
    for (int i = 0; i < src_len && dn < URLMAX - 1;) {
        if (src[i] == '&') {
            int adv = 0, cp = ent_cp(src + i, src_len - i, &adv);
            if (cp >= 0 && cp < 128) { decoded[dn++] = (char)cp; i += adv; continue; }
        }
        decoded[dn++] = src[i++];
    }
    decoded[dn] = 0; src = decoded; src_len = dn;
    for (int i = 0; i < web_image_count; i++)
        if ((int)s_len(web_images[i].src) == src_len && s_ncmp(web_images[i].src, src, src_len) == 0)
            return i;
    if (web_image_count >= MAXIMAGES) return -1;
    int id = web_image_count++;
    web_image_t *im = &web_images[id];
    for (int i = 0; i < src_len; i++) im->src[i] = src[i];
    im->src[src_len] = 0; im->w = (short)w; im->h = (short)h;
    im->pixels = NULL; im->state = 0; im->bytes = 0;
    return id;
}

static void do_tag(const char *n, int nl, int closing, const char *attrs, const char *end)
{
    (void)restyle;
    if (!closing) {
        if (name_is(n, nl, "main") && main_y < 0) main_y = L.y;
        int id_len = 0; const char *id = find_attr(attrs, end, "id", &id_len);
        if (id && id_len > 0 && id_len < (int)sizeof anchor_name[0] && anchor_count < MAXANCHOR) {
            int a = anchor_count++;
            for (int i = 0; i < id_len; i++) anchor_name[a][i] = id[i];
            anchor_name[a][id_len] = 0; anchor_y[a] = L.y;
        }
    }
    if (name_is(n, nl, "form")) {
        flush_word(); block(4);
        if (closing) { L.form = 0; return; }
        L.form = 0;
        if (nforms >= MAXFORM) return;
        int id = ++nforms;
        form_nodes[id] = layout_current_node;
        L.form = id;
        forms[id - 1].action[0] = 0;
        forms[id - 1].method_get = 1;
        int vl;
        const char *a = find_attr(attrs, end, "action", &vl);
        if (a) for (int i = 0; i < vl && i < URLMAX - 1; i++) { forms[id - 1].action[i] = a[i]; forms[id - 1].action[i + 1] = 0; }
        const char *m = find_attr(attrs, end, "method", &vl);
        if (m && vl == 4 && s_ncmp(m, "post", 4) == 0) forms[id - 1].method_get = 0;
        return;
    }
    if (name_is(n, nl, "button")) {
        flush_word();
        if (!closing) { L.in_button = 1; L.button_label[0] = 0; }
        else {
            L.in_button = 0;
            int l = s_len(L.button_label);
            while (l > 0 && L.button_label[l - 1] == ' ') L.button_label[--l] = 0;
            int id = ctrl_add(2, NULL, 0, NULL, 0, L.button_label[0] ? L.button_label : "Submit");
            ctrl_item(id);
        }
        return;
    }
    if (nl == 2 && n[0] == 'h' && n[1] >= '1' && n[1] <= '6') {
        int lv = n[1] - '0';
        if (!closing) {
            block(lv <= 2 ? 14 : 10);
            L.head = 1;
            L.scale = lv <= 2 ? 2 : 1;
        } else {
            flush_word(); block(8);
            L.head = 0; L.scale = 1;
        }
        return;
    }
    if (name_is(n, nl, "p") || name_is(n, nl, "div") || name_is(n, nl, "section") || name_is(n, nl, "article") ||
        name_is(n, nl, "header") || name_is(n, nl, "footer") || name_is(n, nl, "main") || name_is(n, nl, "nav") ||
        name_is(n, nl, "aside") || name_is(n, nl, "form") || name_is(n, nl, "figure") || name_is(n, nl, "fieldset") ||
        name_is(n, nl, "address") || name_is(n, nl, "details") || name_is(n, nl, "summary")) {
        flush_word(); block(name_is(n, nl, "p") ? 8 : 2);
        return;
    }
    if (name_is(n, nl, "br")) { flush_word(); if (!L.lineh) start_line_if_needed(16 * L.scale + 4); end_line(); return; }
    if (name_is(n, nl, "hr")) {
        flush_word(); block(6);
        start_line_if_needed(8);
        add_item(L.left, L.y + 3, L.right - L.left, 1, F_RULE, 0, "", 0);
        end_line(); block(6);
        return;
    }
    if (name_is(n, nl, "ul") || name_is(n, nl, "ol")) {
        flush_word();
        if (!closing) { block(4); if (L.list_depth < 7) L.list_num[++L.list_depth] = name_is(n, nl, "ol") ? 1 : 0; set_indent(24); }
        else { if (L.list_depth > 0) L.list_depth--; set_indent(-24); block(6); }
        return;
    }
    if (name_is(n, nl, "li")) {
        if (closing) { flush_word(); return; }
        flush_word(); end_line();
        start_line_if_needed(16 + 4);
        if (L.list_depth && L.list_num[L.list_depth] > 0) {
            char num[12]; app_itoa(L.list_num[L.list_depth]++, num);
            int l = s_len(num); num[l] = '.'; num[l + 1] = 0;
            add_item(L.left - (l + 1) * 8 - 4, L.y, (l + 1) * 8, 1, 0, 0, num, l + 1);
        } else {
            add_item(L.left - 14, L.y + 6, 5, 1, F_BULLET, 0, "", 0);
        }
        return;
    }
    if (name_is(n, nl, "dt")) { flush_word(); block(4); return; }
    if (name_is(n, nl, "dd")) { flush_word(); if (!closing) set_indent(24); else set_indent(-24); return; }
    if (name_is(n, nl, "blockquote")) { flush_word(); block(6); set_indent(closing ? -28 : 28); block(6); return; }
    if (name_is(n, nl, "pre")) {
        flush_word(); block(8);
        L.pre += closing ? -1 : 1;
        if (L.pre < 0) L.pre = 0;
        return;
    }
    if (name_is(n, nl, "b") || name_is(n, nl, "strong") || name_is(n, nl, "th")) {
        flush_word();
        L.bold_n += closing ? -1 : 1; if (L.bold_n < 0) L.bold_n = 0;
        if (name_is(n, nl, "th") && !closing) L.x += 8;
        return;
    }
    if (name_is(n, nl, "i") || name_is(n, nl, "em") || name_is(n, nl, "cite") || name_is(n, nl, "var") || name_is(n, nl, "dfn")) {
        flush_word(); L.ital_n += closing ? -1 : 1; if (L.ital_n < 0) L.ital_n = 0; return;
    }
    if (name_is(n, nl, "code") || name_is(n, nl, "kbd") || name_is(n, nl, "tt") || name_is(n, nl, "samp")) {
        flush_word(); L.code_n += closing ? -1 : 1; if (L.code_n < 0) L.code_n = 0; return;
    }
    if (name_is(n, nl, "a")) {
        flush_word();
        if (closing) { L.link = 0; return; }
        int vl;
        const char *h = find_attr(attrs, end, "href", &vl);
        if (h && vl > 0 && nlinks < MAXLINK - 1 && pool_n + vl + 1 < POOL_MAX) {
            link_off[++nlinks] = pool_n;
            link_nodes[nlinks] = layout_current_node;
            for (int i = 0; i < vl; i++) pool[pool_n++] = h[i];
            pool[pool_n++] = 0;
            L.link = nlinks;
        } else L.link = 0;
        return;
    }
    if (name_is(n, nl, "input")) {
        if (closing) return;
        flush_word();
        int tl = 0, nl2 = 0, vl2 = 0;
        const char *type = find_attr(attrs, end, "type", &tl);
        const char *name = find_attr(attrs, end, "name", &nl2);
        const char *value = find_attr(attrs, end, "value", &vl2);
        int kind = 0;
        if (type && tl == 6 && s_ncmp(type, "hidden", 6) == 0) kind = 1;
        if (type && tl == 6 && s_ncmp(type, "submit", 6) == 0) kind = 2;
        int id = ctrl_add(kind, name, nl2, value, vl2, kind == 2 ? "Submit" : "");
        if (id && kind == 2 && value && vl2) {
            ctrl_t *c = &ctrls[id - 1];
            for (int i = 0; i < vl2 && i < (int)sizeof c->label - 1; i++) { c->label[i] = value[i]; c->label[i + 1] = 0; }
        }
        ctrl_item(id);
        return;
    }
    if (name_is(n, nl, "img")) {
        if (closing) return;
        int alt_len = 0, src_len = 0;
        const char *alt = find_attr(attrs, end, "alt", &alt_len);
        const char *src = find_attr(attrs, end, "src", &src_len);
        int w = attr_pixels(attrs, end, "width"), h = attr_pixels(attrs, end, "height");
        if (!w && !h) { w = 160; h = 120; }
        else if (!w) w = h * 4 / 3;
        else if (!h) h = w * 3 / 4;
        if (w > 512) w = 512;
        if (h > 384) h = 384;
        if (w > L.right - L.left) w = L.right - L.left;
        if (w < 1 || h < 1) return;
        flush_word();
        if (L.lineh && L.x > L.left && L.x + w > L.right) end_line();
        start_line_if_needed(h + 4);
        if (L.pending_space && L.x > L.left && L.x + 8 + w <= L.right) L.x += 8;
        char tmp[60]; int tn = 0;
        if (alt && alt_len > 0) { for (int i = 0; i < alt_len && tn < 58; i++) tmp[tn++] = alt[i]; }
        else { const char *s = "Image"; while (*s) tmp[tn++] = *s++; }
        int before = nitems;
        add_item(L.x, L.y, w, 1, F_IMAGE | F_MUTED | (L.link ? F_LINK : 0), L.link, tmp, tn);
        if (nitems > before) {
            items[before].h = (short)h;
            int id = image_slot(src, src_len, w, h);
            items[before].image = (short)(id + 1);
        }
        L.x += w + 8; L.pending_space = 0;
        return;
    }
    if (name_is(n, nl, "tr")) { flush_word(); end_line(); return; }
    if (name_is(n, nl, "td")) { flush_word(); if (!closing) L.x += 16; return; }
    if (name_is(n, nl, "table")) { flush_word(); block(6); return; }
    if (name_is(n, nl, "title")) { L.in_title = !closing; if (!closing) title[0] = 0; return; }
}

static int is_skip_tag(const char *n, int nl)
{
    return name_is(n, nl, "script") || name_is(n, nl, "style") || name_is(n, nl, "noscript") ||
           name_is(n, nl, "template") || name_is(n, nl, "svg") || name_is(n, nl, "iframe") ||
           name_is(n, nl, "object") || name_is(n, nl, "select") || name_is(n, nl, "textarea");
}

/* ------------------------------------------------------- a small CSS layer --
 * Tag, .class and #id rules from inline <style> blocks, plus style="...".
 * Properties that need a full cascade/layout engine are deliberately ignored.
 * Colours are quantised to the palette shared with the desktop. */

#define S_FG     1
#define S_BG     2
#define S_SCALE  4
#define S_ALIGN  8
#define S_HIDE   16
#define S_BOLD   32
#define S_BORDER 64
#define S_ITAL   128
#define S_FLOAT  256
#define S_SPACE  512
#define S_FLEX   1024
#define S_WIDTH  2048
#define CSS_MAX  6144

typedef struct {
    u16 set;
    int fg, bg, border;
    u8 scale, align, hidden, bold, ital, floating;
    u8 flex;            /* 1: a flex row, 2: a grid */
    u16 width;          /* pixels, or 0x8000 | percent */
    u8 space, sp[8];    /* pixels: margin top,right,bottom,left, then padding;
                         * space has one bit for each that was given */
} style_t;
typedef struct { char sel[80]; style_t st; u8 kk; u32 key; } css_rule_t;  /* kk: 0 any, 1 class, 2 id, 3 tag */
static css_rule_t css[CSS_MAX];
static int ncss;
static int page_bg;
static char *external_css;
static int external_css_len, external_css_skipped, external_css_links;

static int span_is(const char *s, int n, const char *w)
{
    return n == s_len(w) && s_ncmp(s, w, n) == 0;
}

static void trim_span(const char **s, int *n)
{
    while (*n > 0 && (**s == ' ' || **s == '\t' || **s == '\r' || **s == '\n')) { (*s)++; (*n)--; }
    while (*n > 0 && ((*s)[*n - 1] == ' ' || (*s)[*n - 1] == '\t' || (*s)[*n - 1] == '\r' || (*s)[*n - 1] == '\n')) (*n)--;
}

static int palette_rgb(int r, int g, int b)
{
    /* exact: 16.7 million colours instead of the nearest of 256 */
    r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
    return RGBC(((u32)r << 16) | ((u32)g << 8) | (u32)b);
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* ---- custom properties (--name: value) and var() ----
 * One flat table for the page: the first definition wins (the default, light
 * theme comes first), blocks for dark themes are skipped. */
#define VAR_MAX 4096                    /* a power of two */
static struct { u32 key; const char *val; int len; } cssv[VAR_MAX];
static char cssv_pool[128 * 1024];
static int cssv_used;

static void vars_reset(void)
{
    for (int i = 0; i < VAR_MAX; i++) cssv[i].key = 0;
    cssv_used = 0;
}

static u32 var_key(const char *s, int n)
{
    u32 h = 2166136261u;
    for (int i = 0; i < n; i++) h = (h ^ (u8)s[i]) * 16777619u;
    return h ? h : 1;
}

static void var_add(const char *name, int nn, const char *val, int vn)
{
    u32 k = var_key(name, nn), at = k & (VAR_MAX - 1);
    if (vn <= 0 || vn > 96 || cssv_used + vn > (int)sizeof cssv_pool) return;
    for (int i = 0; i < 16; i++, at = (at + 1) & (VAR_MAX - 1)) {
        if (cssv[at].key == k) return;
        if (cssv[at].key) continue;
        for (int j = 0; j < vn; j++) cssv_pool[cssv_used + j] = val[j];
        cssv[at].key = k; cssv[at].val = cssv_pool + cssv_used; cssv[at].len = vn;
        cssv_used += vn;
        return;
    }
}

static void vars_collect(const char *s, int n)
{
    int sel = 0, dark = 0, depth = 0;
    for (int i = 0; i < n; i++) {
        if (s[i] == '{') {
            for (int j = sel; j + 4 <= i; j++)
                if (s[j] == 'd' && s[j+1] == 'a' && s[j+2] == 'r' && s[j+3] == 'k' && !dark) dark = depth + 1;
            depth++; sel = i + 1;
        } else if (s[i] == '}') {
            if (dark == depth) dark = 0;
            if (depth) depth--;
            sel = i + 1;
        } else if (s[i] == ';') sel = i + 1;
        else if (depth && !dark && s[i] == '-' && i + 2 < n && s[i+1] == '-' &&
                 (s[i-1] == '{' || s[i-1] == ';' || s[i-1] == ' ' || s[i-1] == '\n' || s[i-1] == '\t')) {
            int c = i; while (c < n && s[c] != ':' && s[c] != ';' && s[c] != '}' && s[c] != ')') c++;
            if (c >= n || s[c] != ':') continue;
            int e = c + 1; while (e < n && s[e] != ';' && s[e] != '}') e++;
            const char *v = s + c + 1; int vn = e - c - 1, nn = c - i;
            while (vn && (*v == ' ' || *v == '\n' || *v == '\t')) v++, vn--;
            while (vn && (v[vn-1] == ' ' || v[vn-1] == '\n' || v[vn-1] == '\t')) vn--;
            var_add(s + i, nn, v, vn);
            i = e - 1;
        }
    }
}

/* put *s,*n to the value behind the first var() in it, or to its fallback */
static void var_resolve(const char **s, int *n)
{
    for (int depth = 0; depth < 5; depth++) {
        const char *v = *s; int len = *n, i = 0;
        while (i + 4 < len && !(v[i] == 'v' && v[i+1] == 'a' && v[i+2] == 'r' && v[i+3] == '(')) i++;
        if (i + 4 >= len) return;
        int a = i + 4; while (a < len && v[a] == ' ') a++;
        int b = a; while (b < len && v[b] != ',' && v[b] != ')' && v[b] != ' ') b++;
        u32 k = var_key(v + a, b - a), at = k & (VAR_MAX - 1);
        int found = 0;
        for (int j = 0; j < 16 && cssv[at].key; j++, at = (at + 1) & (VAR_MAX - 1))
            if (cssv[at].key == k) { *s = cssv[at].val; *n = cssv[at].len; found = 1; break; }
        if (found) continue;
        while (b < len && v[b] != ',' && v[b] != ')') b++;
        if (b >= len || v[b] != ',') return;
        int e = len; while (e > b && v[e-1] != ')') e--;
        if (e - 1 <= b + 1) return;
        *s = v + b + 1; *n = e - 1 - b - 1;
        while (*n && **s == ' ') (*s)++, (*n)--;
    }
}

static int hsl_channel(int p, int q, int h)     /* all in 0..1000, hue 0..360 */
{
    h = (h % 360 + 360) % 360;
    int v = h < 60 ? p + (q - p) * h / 60 : h < 180 ? q : h < 240 ? p + (q - p) * (240 - h) / 60 : p;
    return v * 255 / 1000;
}

static int css_color(const char *s, int n)
{
    trim_span(&s, &n);
    for (int i = 0; i < n; i++) if (s[i] == '!') { n = i; break; }
    trim_span(&s, &n);
    if (n >= 4 && s[0] == '#') {
        int v[6], count = n >= 7 ? 6 : 3;
        for (int i = 0; i < count; i++) { v[i] = hex_digit(s[i + 1]); if (v[i] < 0) return -1; }
        if (count == 3) return palette_rgb(v[0] * 17, v[1] * 17, v[2] * 17);
        return palette_rgb(v[0] * 16 + v[1], v[2] * 16 + v[3], v[4] * 16 + v[5]);
    }
    static const struct { const char *name; u8 r, g, b; } named[] = {
        {"black",0,0,0},{"white",255,255,255},{"red",255,0,0},{"green",0,128,0},
        {"lime",0,255,0},{"blue",0,0,255},{"navy",0,0,128},{"yellow",255,255,0},
        {"orange",255,165,0},{"purple",128,0,128},{"pink",255,192,203},{"cyan",0,255,255},
        {"teal",0,128,128},{"gray",128,128,128},{"grey",128,128,128},{"silver",192,192,192},
        {"maroon",128,0,0},{"olive",128,128,0},{"aqua",0,255,255},{"fuchsia",255,0,255}
    };
    for (unsigned i = 0; i < sizeof named / sizeof named[0]; i++)
        if (span_is(s, n, named[i].name)) return palette_rgb(named[i].r, named[i].g, named[i].b);
    if (n > 11 && s_ncmp(s, "light-dark(", 11) == 0) {      /* the light-scheme colour */
        int e = 11, depth = 0;
        while (e < n && !(depth == 0 && s[e] == ',')) { if (s[e] == '(') depth++; else if (s[e] == ')') { if (!depth) break; depth--; } e++; }
        return css_color(s + 11, e - 11);
    }
    if (n > 3 && s[0] == 'v' && s_ncmp(s, "var(", 4) == 0) {  /* var(--x, fallback): the fallback */
        for (int i = 4; i < n; i++) if (s[i] == ',') { int e = n; while (e > i && s[e - 1] != ')') e--; return css_color(s + i + 1, e - 1 - i - 1); }
        return -1;
    }
    if (n > 4 && s_ncmp(s, "hsl", 3) == 0) {
        int v[3] = {0,0,0}, at = 0;
        for (int i = 3; i < n && at < 3; i++) {
            if (s[i] < '0' || s[i] > '9') continue;
            int x = 0; while (i < n && s[i] >= '0' && s[i] <= '9') x = x * 10 + s[i++] - '0';
            if (i < n && s[i] == '.') { i++; while (i < n && s[i] >= '0' && s[i] <= '9') i++; }
            v[at++] = x;
        }
        if (at < 3 || v[1] > 100 || v[2] > 100) return -1;
        int sat = v[1] * 10, l = v[2] * 10;
        int q = l < 500 ? l * (1000 + sat) / 1000 : l + sat - l * sat / 1000, p = 2 * l - q;
        return palette_rgb(hsl_channel(p, q, v[0] + 120), hsl_channel(p, q, v[0]),
                           hsl_channel(p, q, v[0] - 120));
    }
    int rgba = n > 5 && s_ncmp(s, "rgba(", 5) == 0;
    if (rgba || (n > 4 && s_ncmp(s, "rgb(", 4) == 0)) {
        int v[3] = {0,0,0}, at = 0;
        for (int i = rgba ? 5 : 4; i < n && at < 3;) {
            while (i < n && (s[i] == ' ' || s[i] == ',' || s[i] == '/')) i++;
            int value = 0, digits = 0;
            while (i < n && s[i] >= '0' && s[i] <= '9') { value = value * 10 + s[i++] - '0'; digits++; }
            if (!digits) break;
            v[at++] = value > 255 ? 255 : value;
            while (i < n && s[i] != ',' && s[i] != ')' && s[i] != ' ') i++;
            if (i < n && s[i] == ',') i++;
        }
        if (at == 3) return palette_rgb(v[0], v[1], v[2]);
    }
    return -1;
}

static int span_number(const char *s, int n)
{
    int v = 0, any = 0;
    for (int i = 0; i < n; i++) {
        if (s[i] >= '0' && s[i] <= '9') { v = v * 10 + s[i] - '0'; any = 1; }
        else if (any) break;
    }
    return any ? v : -1;
}

static int css_font_pixels(const char *s, int n)
{
    trim_span(&s, &n);
    for (int i = 0; i < n; i++) if (s[i] == '!') { n = i; break; }
    trim_span(&s, &n);
    int i = 0, whole = 0, any = 0;
    while (i < n && s[i] >= '0' && s[i] <= '9') { whole = whole * 10 + s[i++] - '0'; any = 1; }
    int milli = whole * 1000, place = 100;
    if (i < n && s[i] == '.') {
        i++;
        while (i < n && s[i] >= '0' && s[i] <= '9' && place) {
            milli += (s[i++] - '0') * place; place /= 10; any = 1;
        }
    }
    if (!any) return -1;
    while (i < n && (s[i] == ' ' || s[i] == '\t')) i++;
    if (i < n && s[i] == '%') return (16 * milli + 50000) / 100000;
    if (i + 3 <= n && s_ncmp(s + i, "rem", 3) == 0) return (16 * milli + 500) / 1000;
    if (i + 2 <= n && s_ncmp(s + i, "em", 2) == 0) return (16 * milli + 500) / 1000;
    if (i == n || (i + 2 <= n && s_ncmp(s + i, "px", 2) == 0)) return (milli + 500) / 1000;
    return -1;
}

/* "12px", "1.5em", "0 auto": one length in pixels (auto and % count as 0) */
static int css_length(const char *v, int n, int *at)
{
    while (*at < n && v[*at] == ' ') (*at)++;
    if (*at >= n) return -1;
    int whole = 0, frac = 0, div = 1, neg = v[*at] == '-';
    if (neg) (*at)++;
    while (*at < n && v[*at] >= '0' && v[*at] <= '9') { if (whole < 1000) whole = whole * 10 + v[*at] - '0'; (*at)++; }
    if (*at < n && v[*at] == '.') {
        (*at)++;
        while (*at < n && v[*at] >= '0' && v[*at] <= '9') { if (div < 100) { frac = frac * 10 + v[*at] - '0'; div *= 10; } (*at)++; }
    }
    int rem = *at + 1 < n && (v[*at] == 'e' || v[*at] == 'r');
    int pc = *at < n && v[*at] == '%';
    while (*at < n && v[*at] != ' ') (*at)++;
    int px = rem ? whole * 16 + frac * 16 / div : whole;
    return neg || pc ? 0 : px > 64 ? 64 : px;
}

static void css_space(style_t *st, int base, int side, const char *v, int n)
{
    int got[4], count = 0, at = 0;
    while (count < 4 && (got[count] = css_length(v, n, &at)) >= 0) count++;
    if (!count) return;
    for (int i = 0; i < 4; i++) {
        if (side >= 0 && i != side) continue;
        int k = side >= 0 ? 0 : i < count ? i : i == 3 && count > 1 ? 1 : 0;
        st->sp[base + i] = got[k];
        st->space |= 1 << (base + i);
    }
    st->set |= S_SPACE;
}

static void css_declaration(style_t *st, const char *s, int n)
{
    int colon = -1;
    for (int i = 0; i < n; i++) if (s[i] == ':') { colon = i; break; }
    if (colon < 0) return;
    const char *key = s, *val = s + colon + 1;
    int kn = colon, vn = n - colon - 1;
    trim_span(&key, &kn); trim_span(&val, &vn);
    if (kn > 1 && key[0] == '-' && key[1] == '-') return;       /* collected already */
    if (!span_is(key, kn, "border")) var_resolve(&val, &vn);
    int c;
    if (span_is(key, kn, "color")) {
        if ((c = css_color(val, vn)) >= 0) { st->set |= S_FG; st->fg = c; }
    } else if (span_is(key, kn, "background") || span_is(key, kn, "background-color")) {
        if ((c = css_color(val, vn)) >= 0) { st->set |= S_BG; st->bg = c; }
    } else if (span_is(key, kn, "border") || span_is(key, kn, "border-color")) {
        var_resolve(&val, &vn);
        const char *hash = NULL;
        for (int i = 0; i < vn; i++) if (val[i] == '#') { hash = val + i; break; }
        if (hash) { c = css_color(hash, vn - (int)(hash - val)); if (c >= 0) { st->set |= S_BORDER; st->border = c; } }
        else if ((c = css_color(val, vn)) >= 0) { st->set |= S_BORDER; st->border = c; }
    } else if (span_is(key, kn, "display") && vn >= 4 &&
               (!s_ncmp(val, "flex", 4) || !s_ncmp(val, "grid", 4) || (vn >= 11 && !s_ncmp(val, "inline-flex", 11)))) {
        st->set |= S_FLEX; st->flex = val[0] == 'g' ? 2 : 1;
    } else if (span_is(key, kn, "flex-direction") && vn >= 6 && !s_ncmp(val, "column", 6)) {
        st->set |= S_FLEX; st->flex = 0;
    } else if (span_is(key, kn, "width") || span_is(key, kn, "flex-basis")) {
        int i = 0, x = 0;
        while (i < vn && val[i] >= '0' && val[i] <= '9' && x < 5000) x = x * 10 + val[i++] - '0';
        if (i < vn && val[i] == '.') { i++; while (i < vn && val[i] >= '0' && val[i] <= '9') i++; }
        if (x && i + 1 < vn && val[i] == 'p' && val[i+1] == 'x') { st->set |= S_WIDTH; st->width = x; }
        else if (x && x <= 100 && i < vn && val[i] == '%') { st->set |= S_WIDTH; st->width = 0x8000 | x; }
    } else if (span_is(key, kn, "margin")) css_space(st, 0, -1, val, vn);
    else if (span_is(key, kn, "margin-top")) css_space(st, 0, 0, val, vn);
    else if (span_is(key, kn, "margin-bottom")) css_space(st, 0, 2, val, vn);
    else if (span_is(key, kn, "margin-left")) css_space(st, 0, 3, val, vn);
    else if (span_is(key, kn, "padding")) css_space(st, 4, -1, val, vn);
    else if (span_is(key, kn, "padding-top")) css_space(st, 4, 0, val, vn);
    else if (span_is(key, kn, "padding-bottom")) css_space(st, 4, 2, val, vn);
    else if (span_is(key, kn, "padding-left")) css_space(st, 4, 3, val, vn);
    else if (span_is(key, kn, "font-size")) {
        int px = css_font_pixels(val, vn);
        if (span_is(val, vn, "large")) px = 24;
        if (span_is(val, vn, "x-large")) px = 32;
        if (px > 0) { st->set |= S_SCALE; st->scale = (u8)(px >= 28 ? 3 : px >= 20 ? 2 : 1); }
    } else if (span_is(key, kn, "text-align")) {
        st->set |= S_ALIGN;
        st->align = (u8)(span_is(val, vn, "center") ? 1 : span_is(val, vn, "right") ? 2 : 0);
    } else if (span_is(key, kn, "float")) {
        if (span_is(val, vn, "right")) { st->set |= S_FLOAT; st->floating = 1; }
        else if (span_is(val, vn, "left")) { st->set |= S_FLOAT; st->floating = 2; }
        else if (span_is(val, vn, "none")) { st->set |= S_FLOAT; st->floating = 0; }
    } else if ((span_is(key, kn, "display") && span_is(val, vn, "none")) ||
               (span_is(key, kn, "visibility") && span_is(val, vn, "hidden"))) {
        st->set |= S_HIDE; st->hidden = 1;
    } else if (span_is(key, kn, "font-weight")) {
        st->set |= S_BOLD; st->bold = (u8)(span_is(val, vn, "bold") || span_number(val, vn) >= 600);
    } else if (span_is(key, kn, "font-style")) {
        st->set |= S_ITAL; st->ital = (u8)span_is(val, vn, "italic");
    }
}

static void css_declarations(style_t *st, const char *s, int n)
{
    int start = 0;
    for (int i = 0; i <= n; i++) {
        if (i != n && s[i] != ';') continue;
        css_declaration(st, s + start, i - start);
        start = i + 1;
    }
}

static u32 css_hash(const char *s, int n)
{
    u32 h = 5381;
    for (int i = 0; i < n; i++) h = h * 33 + (u8)s[i];
    return h ? h : 1;
}
/* Compound selectors (div.box#main), descendant (nav li) and child (ul > li)
 * combinators are supported.  Selectors needing state this engine does not
 * track (:hover, [attr], +, ~) are skipped rather than applied wrongly.
 * The selector is normalised into out: single spaces, no spaces around >. */
static int selector_norm(const char *s, int n, char *out, int max)
{
    int o = 0, compounds = 1, pending = 0;
    for (int i = 0; i < n; i++) {
        char c = s[i];
        if (c == '+' || c == '~' || c == ':' || c == '[' || c == ']' || c == '(' || c == ')' ||
            c == '@' || c == '"' || c == '\'' || c == '\\' || c == '|' || c == '%') return 0;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { if (o) pending = 1; continue; }
        if (c == '>') {
            if (!o || out[o - 1] == '>') return 0;
            pending = 0; out[o++] = '>'; compounds++;
            if (o >= max - 1) return 0;
            continue;
        }
        if (pending && o && out[o - 1] != '>') { out[o++] = ' '; compounds++; }
        pending = 0;
        if (o >= max - 1) return 0;
        out[o++] = c;
    }
    if (!o || out[o - 1] == '>' || compounds > 6) return 0;
    out[o] = 0;
    return o;
}
static void css_rule_key(css_rule_t *r)
{
    const char *s = r->sel; int e = s_len(s), b = e;
    while (b > 0 && s[b - 1] != ' ' && s[b - 1] != '>') b--;
    r->kk = 0; r->key = 0;
    for (int i = b; i < e; i++) if (s[i] == '#') {
        int j = i + 1; while (j < e && s[j] != '.' && s[j] != '#') j++;
        r->kk = 2; r->key = css_hash(s + i + 1, j - i - 1); return;
    }
    for (int i = b; i < e; i++) if (s[i] == '.') {
        int j = i + 1; while (j < e && s[j] != '.' && s[j] != '#') j++;
        r->kk = 1; r->key = 1u << (css_hash(s + i + 1, j - i - 1) & 31); return;
    }
    if (e > b && !(e - b == 1 && s[b] == '*')) { r->kk = 3; r->key = css_hash(s + b, e - b); }
}

static int css_media_ok(const char *s, int n)
{
    int min_width = -1, max_width = -1;
    for (int i = 0; i < n; i++) {
        if (i + 5 <= n && s_ncmp(s + i, "print", 5) == 0) return 0;
        int is_min = i + 9 <= n && s_ncmp(s + i, "min-width", 9) == 0;
        int is_max = i + 9 <= n && s_ncmp(s + i, "max-width", 9) == 0;
        if (!is_min && !is_max) continue;
        int j = i + 9; while (j < n && s[j] != ':') j++;
        if (j < n) j++;
        while (j < n && (s[j] == ' ' || s[j] == '\t')) j++;
        int value = 0, digits = 0;
        while (j < n && s[j] >= '0' && s[j] <= '9') { value = value * 10 + s[j++] - '0'; digits = 1; }
        if (digits) { if (is_min) min_width = value; else max_width = value; }
    }
    if (min_width >= 0 && PW < min_width) return 0;
    if (max_width >= 0 && PW > max_width) return 0;
    return 1;
}

static int css_media_depth;
static void css_feed(const char *s, int n)
{
    int p = 0;
    while (p < n && ncss < CSS_MAX) {
        while (p < n && (s[p] == ' ' || s[p] == '\t' || s[p] == '\r' || s[p] == '\n' || s[p] == '}')) p++;
        if (p + 1 < n && s[p] == '/' && s[p + 1] == '*') {
            p += 2; while (p + 1 < n && !(s[p] == '*' && s[p + 1] == '/')) p++; p += 2; continue;
        }
        int ss = p;
        while (p < n && s[p] != '{') p++;
        if (p >= n) break;
        int se = p++, ds = p, depth = 1;
        while (p < n && depth) {
            if (s[p] == '{') depth++;
            else if (s[p] == '}') depth--;
            if (depth) p++;
        }
        int de = p; if (p < n) p++;
        const char *whole = s + ss; int whole_n = se - ss; trim_span(&whole, &whole_n);
        if (whole_n >= 6 && s_ncmp(whole, "@media", 6) == 0) {
            if (css_media_depth < 4 && css_media_ok(whole + 6, whole_n - 6)) {
                css_media_depth++; css_feed(s + ds, de - ds); css_media_depth--;
            }
            continue;
        }
        if (whole_n && whole[0] == '@') continue;
        int part = ss, parentheses = 0, brackets = 0;
        for (int i = ss; i <= se && ncss < CSS_MAX; i++) {
            if (i < se) {
                if (s[i] == '(') parentheses++;
                else if (s[i] == ')' && parentheses > 0) parentheses--;
                else if (s[i] == '[') brackets++;
                else if (s[i] == ']' && brackets > 0) brackets--;
            }
            if (i != se && (s[i] != ',' || parentheses || brackets)) continue;
            const char *sel = s + part; int sn = i - part;
            trim_span(&sel, &sn);
            css_rule_t *r = &css[ncss];
            if (selector_norm(sel, sn, r->sel, (int)sizeof r->sel)) {
                for (unsigned k = 0; k < sizeof r->st; k++) ((u8 *)&r->st)[k] = 0;
                css_declarations(&r->st, s + ds, de - ds);
                if (r->st.set) { css_rule_key(r); ncss++; }
            }
            part = i + 1;
        }
    }
}

static void apply_style(const style_t *st)
{
    if (st->set & S_FG) { L.fg = st->fg; L.css_flags |= F_COLOR; }
    if (st->set & S_BG) { L.bg = st->bg; L.css_flags |= F_BGCOL; }
    if (st->set & S_BORDER) { L.border = st->border; L.css_flags |= F_BORDER; }
    if (st->set & S_SCALE) L.scale = st->scale;
    if (st->set & S_ALIGN) L.align = st->align;
    if (st->set & S_HIDE) L.hidden = st->hidden;
    if (st->set & S_BOLD) L.bold_n = st->bold;
    if (st->set & S_ITAL) L.ital_n = st->ital;
}

typedef struct {
    int base_left, left, right, x, y, lineh, pend, indent, pending_space;
} flow_pos_t;
typedef struct {
    char tag[16];
    dom_node *dom;
    int scale, bold_n, ital_n, head, link;
    int fg, bg, border, align, hidden;
    u16 css_flags;
    int box, x, y, w, box_fg, box_bg;
    u16 box_flags;
    int floating, float_left;
    u8 in_l, in_r, pad_b, mar_b;
    u8 flex, cell;                  /* a row of columns / one of its columns */
    short fl, fr, fx, fy, fmax, left_kids, colw, cw;
    flow_pos_t outer;
    flow_pos_t flow;
    char cls[96], idv[32];          /* for CSS selector matching */
    u32 bloom, tag_hash, id_hash;
} style_frame_t;
static style_frame_t style_stack[64];
static int style_sp;

static const char *layout_end;  /* one past the page being laid out */
static int void_tag(const char *n, int nl);

static int flex_child_tag(const char *n, int nl)
{
    return name_is(n, nl, "div") || name_is(n, nl, "section") || name_is(n, nl, "nav") ||
           name_is(n, nl, "ul") || name_is(n, nl, "li") || name_is(n, nl, "article") ||
           name_is(n, nl, "aside") || name_is(n, nl, "main") || name_is(n, nl, "header") ||
           name_is(n, nl, "figure") || name_is(n, nl, "form");
}

/* how many columns will this row have? look ahead for its direct children */
static int flex_count(const char *p)
{
    int depth = 0, count = 0;
    const char *stop = layout_end;
    if (stop - p > 200000) stop = p + 200000;
    while (p < stop) {
        if (*p++ != '<' || p >= stop || *p == '!') continue;
        if (*p == '/') { if (--depth < 0) break; continue; }
        const char *n = p; int nl = 0;
        while (p < stop && ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-')) p++, nl++;
        if (!nl) continue;
        char q = 0;
        while (p < stop && (q || *p != '>')) { if (q) { if (*p == q) q = 0; } else if (*p == '"' || *p == '\'') q = *p; p++; }
        if (name_is(n, nl, "script") || name_is(n, nl, "style")) {
            while (p + 1 < stop && !(p[0] == '<' && p[1] == '/')) p++;
            while (p < stop && *p != '>') p++;
            continue;
        }
        if (void_tag(n, nl) || (p < stop && p[-1] == '/')) continue;
        if (!depth && flex_child_tag(n, nl)) count++;
        depth++;
    }
    return count;
}

/* put the next child of a flex row into its column */
static void cell_open(style_frame_t *row, style_frame_t *f, int width)
{
    int avail = row->fr - row->fl, w;
    if (width & 0x8000) w = avail * (width & 0x7FFF) / 100;
    else if (width) w = width;
    else if (row->colw) w = row->colw;
    else w = (row->fr - row->fx - 12 * (row->left_kids - 1)) / (row->left_kids > 0 ? row->left_kids : 1);
    if (!width && !row->colw && w < 120) {          /* too narrow: wrap in equal columns */
        int cols = (avail + 12) / 192;
        row->colw = w = cols > 1 ? (avail - 12 * (cols - 1)) / cols : avail;
    }
    if (w > avail) w = avail;
    if (w < 40) w = 40;
    if (row->fx + w > row->fr && row->fx > row->fl) { row->fx = row->fl; row->fy = row->fmax + 12; }
    f->cell = 1; f->cw = w;
    f->outer.base_left = L.base_left; f->outer.left = L.left; f->outer.right = L.right;
    f->outer.indent = L.indent;
    L.base_left = L.left = L.x = row->fx; L.right = row->fx + w;
    L.y = row->fy; L.lineh = 0; L.pend = 0; L.indent = 0; L.pending_space = 0;
    if (row->left_kids > 0) row->left_kids--;
}

static void cell_close(style_frame_t *row, style_frame_t *f)
{
    end_line();
    if (L.y > row->fmax) row->fmax = L.y;
    row->fx += f->cw + 12;
    L.base_left = f->outer.base_left; L.left = f->outer.left; L.right = f->outer.right;
    L.indent = f->outer.indent; L.x = L.left; L.y = row->fmax; L.lineh = 0; L.pend = 0;
    L.pending_space = 0;
}

static void frame_identity(style_frame_t *f, const char *attrs, const char *end)
{
    int vl, n = 0;
    const char *v = find_attr(attrs, end, "class", &vl);
    f->bloom = 0;
    if (v) for (int i = 0; i < vl && n < (int)sizeof f->cls - 1; i++) f->cls[n++] = v[i];
    f->cls[n] = 0;
    for (int i = 0, st = 0; i <= n; i++) {
        if (i < n && f->cls[i] != ' ' && f->cls[i] != '\t' && f->cls[i] != '\n') continue;
        if (i > st) f->bloom |= 1u << (css_hash(f->cls + st, i - st) & 31);
        st = i + 1;
    }
    n = 0; v = find_attr(attrs, end, "id", &vl);
    if (v) for (int i = 0; i < vl && n < (int)sizeof f->idv - 1; i++) f->idv[n++] = v[i];
    f->idv[n] = 0;
    f->id_hash = n ? css_hash(f->idv, n) : 0;
    f->tag_hash = css_hash(f->tag, s_len(f->tag));
}
static int frame_has_class(const style_frame_t *f, const char *w, int wn)
{
    for (int i = 0, st = 0; ; i++) {
        char c = f->cls[i];
        if (c && c != ' ' && c != '\t' && c != '\n') continue;
        if (i - st == wn && s_ncmp(f->cls + st, w, wn) == 0) return 1;
        if (!c) return 0;
        st = i + 1;
    }
}
static int compound_match(const char *c, int cn, const style_frame_t *f)
{
    int i = 0;
    if (i < cn && c[i] != '.' && c[i] != '#') {
        int b = i; while (i < cn && c[i] != '.' && c[i] != '#') i++;
        if (!(i - b == 1 && c[b] == '*')) {
            if (s_len(f->tag) != i - b) return 0;
            for (int k = 0; k < i - b; k++) if (lc(c[b + k]) != f->tag[k]) return 0;
        }
    }
    while (i < cn) {
        char kind = c[i++]; int b = i;
        while (i < cn && c[i] != '.' && c[i] != '#') i++;
        if (i == b) return 0;
        if (kind == '.') { if (!frame_has_class(f, c + b, i - b)) return 0; }
        else if (!(s_len(f->idv) == i - b && s_ncmp(f->idv, c + b, i - b) == 0)) return 0;
    }
    return 1;
}
/* Right to left against the open-element stack; the current element is the
 * top frame.  Descendant steps take the nearest matching ancestor. */
static int css_match_stack(const css_rule_t *r)
{
    int fi = style_sp - 1;
    if (fi < 0) return 0;
    const style_frame_t *top = &style_stack[fi];
    if (r->kk == 1 && !(top->bloom & r->key)) return 0;
    if (r->kk == 2 && top->id_hash != r->key) return 0;
    if (r->kk == 3 && top->tag_hash != r->key) return 0;
    const char *sel = r->sel;
    int e = s_len(sel), first = 1; char comb = 0;
    for (;;) {
        int b = e; while (b > 0 && sel[b - 1] != ' ' && sel[b - 1] != '>') b--;
        if (first) { if (!compound_match(sel + b, e - b, &style_stack[fi])) return 0; first = 0; }
        else if (comb == '>') { if (--fi < 0 || !compound_match(sel + b, e - b, &style_stack[fi])) return 0; }
        else {
            fi--;
            while (fi >= 0 && !compound_match(sel + b, e - b, &style_stack[fi])) fi--;
            if (fi < 0) return 0;
        }
        if (b == 0) return 1;
        comb = sel[b - 1]; e = b - 1;
    }
}

static int void_tag(const char *n, int nl)
{
    return name_is(n,nl,"br") || name_is(n,nl,"hr") || name_is(n,nl,"img") || name_is(n,nl,"input") ||
           name_is(n,nl,"meta") || name_is(n,nl,"link") || name_is(n,nl,"source") || name_is(n,nl,"track") || name_is(n,nl,"wbr") ||
           name_is(n,nl,"embed") || name_is(n,nl,"param") || name_is(n,nl,"area") || name_is(n,nl,"base") || name_is(n,nl,"col");
}

static int box_tag(const char *n, int nl)
{
    return (nl == 2 && n[0] == 'h' && n[1] >= '1' && n[1] <= '6') ||
           name_is(n,nl,"body") || name_is(n,nl,"div") || name_is(n,nl,"p") || name_is(n,nl,"section") ||
           name_is(n,nl,"article") || name_is(n,nl,"header") || name_is(n,nl,"footer") || name_is(n,nl,"main") ||
           name_is(n,nl,"nav") || name_is(n,nl,"aside") || name_is(n,nl,"form") || name_is(n,nl,"blockquote") ||
           name_is(n,nl,"ul") || name_is(n,nl,"ol") || name_is(n,nl,"li") || name_is(n,nl,"table") ||
           name_is(n,nl,"tr") || name_is(n,nl,"td") || name_is(n,nl,"th") || name_is(n,nl,"pre");
}

static void open_tag(const char *n, int nl, const char *attrs, const char *end)
{
    layout_current_node = NULL;
    if (layout_dom_nodes && layout_dom_pos < layout_dom_count)
        layout_current_node = layout_dom_nodes[layout_dom_pos++];
    while (layout_current_node && !span_is(n, nl, layout_current_node->tag) && layout_dom_pos < layout_dom_count)
        layout_current_node = layout_dom_nodes[layout_dom_pos++];
    int hidden_len = 0;
    int hidden = find_attr(attrs, end, "hidden", &hidden_len) != NULL;
    if (void_tag(n, nl) || style_sp >= (int)(sizeof style_stack / sizeof style_stack[0])) {
        int old_hidden = L.hidden;
        if (hidden) L.hidden = 1;
        do_tag(n, nl, 0, attrs, end);
        L.hidden = old_hidden;
        layout_current_node = NULL;
        return;
    }
    style_frame_t *f = &style_stack[style_sp++];
    for (unsigned i = 0; i < sizeof *f; i++) ((u8 *)f)[i] = 0;
    f->dom = layout_current_node;
    for (int i = 0; i < nl && i < 15; i++) f->tag[i] = n[i];
    f->tag[nl < 15 ? nl : 15] = 0;
    f->scale = L.scale; f->bold_n = L.bold_n; f->ital_n = L.ital_n; f->head = L.head; f->link = L.link;
    f->fg = L.fg; f->bg = L.bg; f->border = L.border; f->align = L.align; f->hidden = L.hidden; f->css_flags = L.css_flags;
    frame_identity(f, attrs, end);

    if (hidden) L.hidden = 1;
    do_tag(n, nl, 0, attrs, end);
    style_t own;
    for (unsigned i = 0; i < sizeof own; i++) ((u8 *)&own)[i] = 0;
    u8 sp[8] = { 0 };
    int flex = 0, width = 0;
    for (int i = 0; i < ncss; i++) if (css_match_stack(&css[i])) {
        apply_style(&css[i].st); own.set |= css[i].st.set;
        for (int k = 0; k < 8; k++) if (css[i].st.space & (1 << k)) sp[k] = css[i].st.sp[k];
        if (css[i].st.set & S_FLEX) flex = css[i].st.flex;
        if (css[i].st.set & S_WIDTH) width = css[i].st.width;
        if (css[i].st.set & S_FLOAT) own.floating = css[i].st.floating;
    }
    int sl;
    const char *inline_style = find_attr(attrs, end, "style", &sl);
    if (inline_style) {
        style_t in;
        for (unsigned i = 0; i < sizeof in; i++) ((u8 *)&in)[i] = 0;
        css_declarations(&in, inline_style, sl);
        apply_style(&in); own.set |= in.set;
        for (int k = 0; k < 8; k++) if (in.space & (1 << k)) sp[k] = in.sp[k];
        if (in.set & S_FLEX) flex = in.flex;
        if (in.set & S_WIDTH) width = in.width;
        if (in.set & S_FLOAT) own.floating = in.floating;
    }
    if ((own.set & S_FLOAT) && own.floating == 1 && !L.hidden &&
        !float_active && !float_wrap &&
        (name_is(n, nl, "table") || name_is(n, nl, "figure") || name_is(n, nl, "div"))) {
        int available = L.right - L.left, fw = available * 2 / 5;
        if (fw > 320) fw = 320;
        if (fw >= 160 && available - fw >= 220) {
            f->floating = 1; f->float_left = L.right - fw;
            f->flow.base_left = L.base_left; f->flow.left = L.left; f->flow.right = L.right;
            f->flow.x = L.x; f->flow.y = L.y; f->flow.lineh = L.lineh; f->flow.pend = L.pend;
            f->flow.indent = L.indent; f->flow.pending_space = L.pending_space;
            float_active = 1; layout_unordered = 1;
            L.base_left = L.left = L.x = f->float_left;
            L.indent = 0; L.lineh = 0; L.pend = 0; L.pending_space = 0;
        }
    }
    style_frame_t *up = style_sp > 1 ? &style_stack[style_sp - 2] : 0;
    if (up && up->flex && !L.hidden && !f->floating && flex_child_tag(n, nl)) {
        end_line();
        cell_open(up, f, width);
    }
    int spaced = (own.set & S_SPACE) && !f->floating && !L.hidden && !name_is(n, nl, "body") &&
        (box_tag(n, nl) || name_is(n, nl, "p") || name_is(n, nl, "ul") || name_is(n, nl, "li") ||
         name_is(n, nl, "h1") || name_is(n, nl, "h2") || name_is(n, nl, "h3"));
    if (spaced) {
        end_line();
        if (sp[0] > L.pend) L.pend = sp[0];
        if (L.right - L.left - sp[3] - sp[1] >= (f->cell ? 60 : 200)) {
            set_indent(sp[3]); L.right -= sp[1];
            f->in_l = sp[3]; f->in_r = sp[1];
        }
        f->mar_b = sp[2];
    }
    if (name_is(n, nl, "body") && (own.set & S_BG)) page_bg = L.bg;
    if (box_tag(n, nl) && (own.set & (S_BG | S_BORDER))) {
        f->box = 1;
        f->x = L.left - 6; if (f->x < 0) f->x = 0;
        f->y = L.y + ((L.pend && L.y > 0) ? L.pend : 0);
        if (name_is(n, nl, "body")) f->y = 0;
        f->w = L.right - L.left + 12;
        f->box_fg = L.border; f->box_bg = L.bg;
        f->box_flags = ((own.set & S_BG) ? F_BGCOL : 0) | ((own.set & S_BORDER) ? F_BORDER : 0);
    }
    if (spaced) {
        L.pend += sp[4];
        if (L.right - L.left - sp[7] - sp[5] >= (f->cell ? 60 : 200)) {
            set_indent(sp[7]); L.right -= sp[5];
            f->in_l += sp[7]; f->in_r += sp[5];
        }
        f->pad_b = sp[6];
    }
    if (flex && !L.hidden && !f->floating && style_sp < 24 && L.right - L.left >= 300) {
        int kids = flex_count(end);
        if (kids > 1) {
            end_line();
            if (L.pend && L.y > 0) L.y += L.pend;
            L.pend = 0;
            f->flex = 1; f->left_kids = kids > 200 ? 200 : kids;
            f->fl = f->fx = L.left; f->fr = L.right; f->fy = f->fmax = L.y; f->colw = 0;
            if (flex == 2) {                        /* a grid: equal columns */
                int cols = (f->fr - f->fl + 12) / 192;
                if (cols > kids) cols = kids;
                if (cols < 1) cols = 1;
                f->colw = (f->fr - f->fl - 12 * (cols - 1)) / cols;
            }
            layout_unordered = 1;
        }
    }
}

static void close_tag(const char *n, int nl, const char *attrs, const char *end)
{
    layout_current_node = NULL;
    if (style_sp > 0 && span_is(n, nl, style_stack[style_sp - 1].tag))
        layout_current_node = style_stack[style_sp - 1].dom;
    do_tag(n, nl, 1, attrs, end);
    if (style_sp <= 0) return;
    style_frame_t *f = &style_stack[style_sp - 1];
    if (!span_is(n, nl, f->tag)) return;
    if (f->flex) {
        end_line();
        if (f->fmax > L.y) L.y = f->fmax;
    }
    if (f->pad_b || f->mar_b || f->in_l || f->in_r) end_line();
    if (f->box) {
        int bottom = L.y + L.lineh + 4 + f->pad_b;
        if (bottom <= f->y) bottom = f->y + 4;
        add_box(f->x, f->y, f->w, bottom - f->y, f->box_fg, f->box_bg, f->box_flags);
    }
    if (f->pad_b) L.y += f->pad_b;
    if (f->in_l) set_indent(-f->in_l);
    L.right += f->in_r;
    if (f->mar_b > L.pend) L.pend = f->mar_b;
    L.scale = f->scale; L.bold_n = f->bold_n; L.ital_n = f->ital_n; L.head = f->head; L.link = f->link;
    L.fg = f->fg; L.bg = f->bg; L.border = f->border; L.align = f->align; L.hidden = f->hidden; L.css_flags = f->css_flags;
    if (f->floating) {
        float_bottom = L.y + L.lineh + 4;
        float_original_right = f->flow.right;
        L.base_left = f->flow.base_left; L.left = f->flow.left; L.right = f->float_left - 12;
        L.x = f->flow.x; L.y = f->flow.y; L.lineh = f->flow.lineh; L.pend = f->flow.pend;
        L.indent = f->flow.indent; L.pending_space = f->flow.pending_space;
        float_active = 0; float_wrap = 1;
    }
    if (f->cell && style_sp > 1) cell_close(&style_stack[style_sp - 2], f);
    style_sp--;
    layout_current_node = NULL;
}

static void layout(const char *html, int len, int force_text)
{
    nitems = 0; pool_n = 0; nlinks = 0; title[0] = 0;
    layout_end = html + len;
    anchor_count = 0; main_y = -1;
    for (int i = 0; i < MAXLINK; i++) link_nodes[i] = NULL;
    for (int i = 0; i <= MAXCTRL; i++) ctrl_nodes[i] = NULL;
    for (int i = 0; i <= MAXFORM; i++) form_nodes[i] = NULL;
    layout_dom_pos = 0; layout_current_node = NULL;
    ncss = 0; style_sp = 0; page_bg = WHITE; nforms = 0; nctrls = 0;
    float_active = float_wrap = 0; float_bottom = 0; layout_unordered = 0;
    vars_reset();
    if (external_css && external_css_len > 0) {
        vars_collect(external_css, external_css_len);
        css_feed(external_css, external_css_len);
    }
    L.base_left = 14; L.left = 14; L.right = PW - SB_W - 12;
    {   /* a wide window: one readable, centred column like other browsers'
         * typical page width, instead of lines across the whole screen */
        int avail = PW - SB_W, col = 1080;
        if (!force_text && avail > col + 120) { int lm = (avail - col) / 2; L.base_left = L.left = lm; L.right = lm + col; }
    }
    L.x = L.left; L.y = 8; L.lineh = 0; L.pend = 0;
    L.scale = 1; L.bold_n = L.code_n = L.ital_n = L.head = L.pre = L.indent = L.link = L.in_title = 0;
    L.fg = L.bg = L.border = L.align = L.hidden = 0; L.css_flags = 0;
    L.form = L.in_button = 0; L.button_label[0] = 0;
    L.pending_space = 0; L.list_depth = 0; L.wn = 0;

    if (force_text) { L.pre = 1; L.code_n = 1; }

    int i = 0;
    while (i < len) {
        if (html[i] != '<' || force_text) {
            int j = i;
            while (j < len && (force_text || html[j] != '<')) j++;
            feed_text(html + i, j - i);
            i = j;
            continue;
        }
        /* a tag, a comment, a doctype */
        if (i + 3 < len && html[i + 1] == '!' && html[i + 2] == '-' && html[i + 3] == '-') {
            int j = i + 4;
            while (j + 2 < len && !(html[j] == '-' && html[j + 1] == '-' && html[j + 2] == '>')) j++;
            i = j + 3;
            continue;
        }
        if (i + 1 < len && (html[i + 1] == '!' || html[i + 1] == '?')) {
            while (i < len && html[i] != '>') i++;
            i++;
            continue;
        }
        int j = i + 1, closing = 0;
        if (j < len && html[j] == '/') { closing = 1; j++; }
        int ns = j;
        while (j < len && ((html[j] >= 'a' && html[j] <= 'z') || (html[j] >= 'A' && html[j] <= 'Z') || (html[j] >= '0' && html[j] <= '9'))) j++;
        int nl = j - ns;
        if (nl == 0) { feed_text("<", 1); i++; continue; }
        /* find the end of the tag, honouring quotes */
        int k = j; char q = 0;
        while (k < len) {
            if (q) { if (html[k] == q) q = 0; }
            else if (html[k] == '"' || html[k] == '\'') q = html[k];
            else if (html[k] == '>') break;
            k++;
        }
        char name[16]; int ncp = nl < 15 ? nl : 15;
        for (int m = 0; m < ncp; m++) name[m] = lc(html[ns + m]);
        name[ncp] = 0;
        if (!closing && is_skip_tag(name, ncp)) {
            /* Skip non-document content. A style block is still useful to
             * the small CSS layer before its rules are discarded. */
            int content = k < len ? k + 1 : len;
            int m = content;
            while (m + 2 + ncp < len) {
                if (html[m] == '<' && html[m + 1] == '/' && s_ncmp(html + m + 2, name, ncp) == 0) break;
                m++;
            }
            if (name_is(name, ncp, "style") && m >= content) {
                vars_collect(html + content, m - content);
                css_feed(html + content, m - content);
            }
            while (m < len && html[m] != '>') m++;
            i = m + 1;
            continue;
        }
        if (closing) close_tag(name, ncp, html + j, html + (k < len ? k : len));
        else open_tag(name, ncp, html + j, html + (k < len ? k : len));
        i = k + 1;
    }
    flush_word();
    end_line();
    content_h = L.y + 24;
    if (float_bottom + 24 > content_h) content_h = float_bottom + 24;
}

/* ------------------------------------------------------ DOM <-> layout -- */
static dom_doc *page_dom;
static void set_status(const char *s);
static int need_draw;
static u32 toast_until;

static int layout_node_count(dom_node *node)
{
    if (node->type == 1 && is_skip_tag(node->tag, s_len(node->tag))) return 0;
    int count = node->type == 1 ? 1 : 0;
    for (dom_node *n = node->first; n; n = n->next) count += layout_node_count(n);
    return count;
}
static void layout_node_fill(dom_node *node, int *at)
{
    if (node->type == 1 && is_skip_tag(node->tag, s_len(node->tag))) return;
    if (node->type == 1) layout_dom_nodes[(*at)++] = node;
    for (dom_node *n = node->first; n; n = n->next) layout_node_fill(n, at);
}
typedef struct { int seen; char target[64]; } skip_scan_t;
static void skip_link_scan(dom_node *n, skip_scan_t *scan)
{
    if (!n || scan->target[0] || scan->seen >= 8) return;
    if (n->type == 1 && dom_tag_is(n, "a")) {
        scan->seen++;
        char *text = dom_text_content(n);
        char *start = text;
        while (start && (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n')) start++;
        if (start) {
            int len = s_len(start);
            while (len > 0 && (start[len - 1] == ' ' || start[len - 1] == '\t' || start[len - 1] == '\r' || start[len - 1] == '\n')) start[--len] = 0;
            const char *href = dom_attr_get(n, "href");
            int skip = !strcmp(start, "Jump to content") || !strcmp(start, "Skip to content") ||
                       !strcmp(start, "Skip to main content");
            if (skip && href && href[0] == '#' && s_len(href + 1) < (int)sizeof scan->target)
                s_cpy(scan->target, href + 1, sizeof scan->target);
        }
        free(text);
    }
    for (dom_node *child = n->first; child && !scan->target[0] && scan->seen < 8; child = child->next)
        skip_link_scan(child, scan);
}

static void apply_skip_link(void)
{
    if (!page_dom) return;
    skip_scan_t scan; scan.seen = 0; scan.target[0] = 0;
    skip_link_scan(page_dom->root, &scan);
    if (!scan.target[0]) return;
    for (int i = 0; i < anchor_count; i++) if (!strcmp(anchor_name[i], scan.target)) {
        main_y = anchor_y[i]; return;
    }
}

static void render_dom(void)
{
    if (!page_dom) return;
    size_t len = 0;
    char *html = dom_serialize(page_dom, &len);
    if (!html) { set_status("Out of memory while rendering the page"); return; }
    int count = layout_node_count(page_dom->root);
    layout_dom_nodes = count ? (dom_node **)malloc((size_t)count * sizeof(dom_node *)) : NULL;
    layout_dom_count = layout_dom_nodes ? count : 0;
    if (layout_dom_nodes) { int at = 0; layout_node_fill(page_dom->root, &at); }
    layout(html, (int)len, 0);
    apply_skip_link();
    free(html);
    free(layout_dom_nodes);
    layout_dom_nodes = NULL;
    layout_dom_count = layout_dom_pos = 0;
    layout_current_node = NULL;
    need_draw = 1;
}

/* ------------------------------------------------------ urls & history -- */

#define HIST 24
static char cur_url[URLMAX];
static char hist_url[HIST][URLMAX];
static int  hist_scroll[HIST], hist_n, hist_pos = -1;
static int  scroll;
static char status[120];
static int  page_secure;

/* Back/Forward should not have to cross the network again.  Four bounded
 * copies are enough for ordinary reading; oversized pages simply bypass
 * the cache instead of evicting everything else. */
static struct {
    char url[URLMAX];
    char *data;
    int len, used;
    u32 age;
} cache[CACHE_N];
static char *cache_mem;
static u32 cache_clock;
static int cache_hits;

static int str_eq(const char *a, const char *b)
{
    int i = 0;
    while (a[i] && a[i] == b[i]) i++;
    return a[i] == b[i];
}

static int cache_find(const char *url)
{
    for (int i = 0; i < CACHE_N; i++) {
        if (!cache[i].used || !cache[i].data || !str_eq(cache[i].url, url)) continue;
        cache[i].age = ++cache_clock;
        cache_hits++;
        return i;
    }
    return -1;
}

static void cache_store(const char *url, const char *data, int len)
{
    if (!cache_mem || len <= 0 || len > cache_cap) return;
    int slot = -1;
    for (int i = 0; i < CACHE_N; i++) if (cache[i].used && str_eq(cache[i].url, url)) { slot = i; break; }
    if (slot < 0) for (int i = 0; i < CACHE_N; i++) if (!cache[i].used) { slot = i; break; }
    if (slot < 0) {
        slot = 0;
        for (int i = 1; i < CACHE_N; i++) if (cache[i].age < cache[slot].age) slot = i;
    }
    for (int i = 0; i < len; i++) cache[slot].data[i] = data[i];
    cache[slot].data[len] = 0;
    s_cpy(cache[slot].url, url, URLMAX);
    cache[slot].len = len;
    cache[slot].age = ++cache_clock;
    cache[slot].used = 1;
}

static int has_prefix(const char *s, const char *p) { return s_ncmp(s, p, s_len(p)) == 0; }

/* scheme://host[:port] of an address */
static int origin_len(const char *u)
{
    int i = 0;
    while (u[i] && !(u[i] == ':' && u[i + 1] == '/' && u[i + 2] == '/')) i++;
    if (!u[i]) return 0;
    i += 3;
    while (u[i] && u[i] != '/' && u[i] != '?' && u[i] != '#') i++;
    return i;
}

static void strip_frag(char *s) { for (int i = 0; s[i]; i++) if (s[i] == '#') { s[i] = 0; return; } }

static void resolve(const char *base, const char *href, char *out, int max)
{
    out[0] = 0;
    if (!href[0]) { s_cpy(out, base, max); return; }
    if (has_prefix(href, "http://") || has_prefix(href, "https://")) { s_cpy(out, href, max); strip_frag(out); return; }
    if (has_prefix(href, "mailto:") || has_prefix(href, "javascript:") || has_prefix(href, "tel:") || href[0] == '#') return;
    int ol = origin_len(base);
    if (!ol) { s_cpy(out, href, max); return; }
    if (href[0] == '/' && href[1] == '/') {
        int sl = 0; while (base[sl] && base[sl] != ':') sl++;
        for (int i = 0; i <= sl && i < max - 1; i++) out[i] = base[i];
        out[sl + 1] = 0;
        s_cat(out, href, max); strip_frag(out); return;
    }
    char origin[URLMAX];
    for (int i = 0; i < ol && i < URLMAX - 1; i++) origin[i] = base[i];
    origin[ol < URLMAX - 1 ? ol : URLMAX - 1] = 0;
    if (href[0] == '/') { s_cpy(out, origin, max); s_cat(out, href, max); strip_frag(out); return; }
    if (href[0] == '?') {
        s_cpy(out, base, max);
        for (int i = 0; out[i]; i++) if (out[i] == '?' || out[i] == '#') { out[i] = 0; break; }
        s_cat(out, href, max); strip_frag(out); return;
    }
    /* relative to the directory of the current page */
    char dir[URLMAX];
    s_cpy(dir, base + ol, sizeof dir);
    for (int i = 0; dir[i]; i++) if (dir[i] == '?' || dir[i] == '#') { dir[i] = 0; break; }
    int last = -1;
    for (int i = 0; dir[i]; i++) if (dir[i] == '/') last = i;
    if (last >= 0) dir[last + 1] = 0; else { dir[0] = '/'; dir[1] = 0; }
    s_cpy(out, origin, max); s_cat(out, dir, max); s_cat(out, href, max);
    strip_frag(out);
}

static void url_encode(const char *s, char *out, int max)
{
    static const char hx[] = "0123456789ABCDEF";
    int o = 0;
    for (int i = 0; s[i] && o < max - 4; i++) {
        u8 c = (u8)s[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') out[o++] = (char)c;
        else if (c == ' ') out[o++] = '+';
        else { out[o++] = '%'; out[o++] = hx[c >> 4]; out[o++] = hx[c & 15]; }
    }
    out[o] = 0;
}

/* what was typed -> an address */
static void typed_to_url(const char *t, char *out, int max)
{
    while (*t == ' ') t++;
    int has_dot = 0, has_space = 0;
    for (int i = 0; t[i]; i++) { if (t[i] == '.') has_dot = 1; if (t[i] == ' ') has_space = 1; }
    /* Files launches Browser with an explicit local file: URL. Never turn it
     * into https://file:... merely because the image name contains a dot. */
    if (has_prefix(t, "http://") || has_prefix(t, "https://") || has_prefix(t, "file:") || has_prefix(t, "about:") || has_prefix(t, "dash:"))
        s_cpy(out, t, max);
    else if (!has_space && (has_dot || has_prefix(t, "localhost"))) { s_cpy(out, "https://", max); s_cat(out, t, max); }
    else {                                              /* a search */
        char q[240];
        url_encode(t, q, sizeof q);
        s_cpy(out, "https://html.duckduckgo.com/html?q=", max);
        s_cat(out, q, max);
    }
}

/* ---------------------------------------------------------- the screen -- */

static char addr[URLMAX];           /* what the address bar shows or is being typed */
static int  addr_focus, addr_sel;
static int  ntp_mode, ntp_focus;   /* the New Tab page, and its search box has the caret */

/* Tabs.  The active tab lives in the ordinary globals (cur_url, history,
 * scroll); the others are parked here and come back through the cache. */
#define MAXTAB 6
typedef struct {
    char url[URLMAX];
    char title[64];
    char hist[HIST][URLMAX];
    int  hist_scroll[HIST], hist_n, hist_pos, scroll;
} tab_t;
static tab_t tabs[MAXTAB];
static int ntabs = 1, cur_tab;
static int  input_focus, hover_ctrl;
static int  hover_link, hover_what; /* hover_what: toolbar button under the pointer */
static int  loading;
static int  dragging, drag_dy;
static int  mx, my, mb, pmb;

static void clear_images(void)
{
    for (int i = 0; i < web_image_count; i++) free(web_images[i].pixels);
    memset(web_images, 0, sizeof web_images);
    web_image_count = 0; web_image_bytes = 0;
}

static int image_near_viewport(int id)
{
    int y0 = scroll - 80, y1 = scroll + PH - TOOL_H - STAT_H + 180;
    for (int i = 0; i < nitems; i++) {
        item_t *it = &items[i];
        if (it->image == id + 1 && it->y + it->h >= y0 && it->y <= y1) return 1;
    }
    return 0;
}

/* One bounded synchronous fetch per UI iteration.  Offscreen bitmaps are
 * evicted before new ones are decoded; URLs/placeholders stay in the page. */
static int service_images(void)
{
    if (loading || !api->net_get) return 0;
    for (int id = 0; id < web_image_count; id++) {
        web_image_t *im = &web_images[id];
        if (im->state || !image_near_viewport(id)) continue;
        char full[URLMAX]; resolve(cur_url, im->src, full, sizeof full);
        strip_frag(full);
        if (!full[0] || !(has_prefix(full, "http://") || has_prefix(full, "https://"))) {
            im->state = -1; continue;
        }
        u32 needed = (u32)im->w * (u32)im->h;
        if (needed > IMAGE_PIXEL_BUDGET) { im->state = -1; continue; }
        for (int j = 0; j < web_image_count && web_image_bytes + needed > IMAGE_PIXEL_BUDGET; j++) {
            web_image_t *old = &web_images[j];
            if (old->state != 1 || image_near_viewport(j)) continue;
            free(old->pixels); old->pixels = NULL; web_image_bytes -= old->bytes;
            old->bytes = 0; old->state = 0;
        }
        if (web_image_bytes + needed > IMAGE_PIXEL_BUDGET) { im->state = -1; continue; }
        char *buf = (char *)malloc(IMAGE_DOWNLOAD_CAP);
        if (!buf) { im->state = -1; set_status("Not enough memory to load this image"); return 1; }
        u32 got = 0; char st[64]; st[0] = 0;
        loading = 1; set_status("Loading a colour image...");
        int r = api->net_get(full, buf, IMAGE_DOWNLOAD_CAP - 1, &got, st, sizeof st);
        loading = 0;
        if (r < 0 || got < 8) {
            free(buf); im->state = -1; set_status("Image unavailable; alternative text retained"); return 1;
        }
        unsigned char *rgb = NULL; int dw = 0, dh = 0;
        r = browser_image_decode(buf, (int)got, im->w, im->h, &rgb, &dw, &dh);
        free(buf);
        if (r < 0 || !rgb || dw != im->w || dh != im->h) {
            free(rgb); im->state = -1; set_status("Unsupported image; alternative text retained"); return 1;
        }
        u32 *pixels = (u32 *)malloc(needed * 4u);          /* 32-bit pixels */
        if (!pixels) {
            free(rgb); im->state = -1; set_status("Not enough memory for the image cache"); return 1;
        }
        browser_rgb_to32(rgb, im->w * im->h, pixels);
        free(rgb);
        im->pixels = pixels; im->bytes = needed; im->state = 1; web_image_bytes += needed;
        set_status("Colour image loaded");
        return 1;
    }
    return 0;
}

static const char *START_PAGE =
    "<html><head><title>PicoOS Web 2.2</title><style>"
    "body{background:#f4f7fb;color:#17233b}"
    "h1,h2{color:#174a9c}"
    ".card{background:#ffffff;border:1px solid #8fa8c8}"
    ".note{color:#65718a}"
    "</style></head><body>"
    "<h1>PicoOS Web 2.2</h1>"
    "<p class=note>A small graphical browser written from scratch: tabs, a search-or-address bar, CSS selectors, images, forms and JavaScript.</p>"
    "<p>Type an address or search above, use the form below, or click a link.</p>"
    "<div class=card>"
    "<h2>Search the web</h2>"
    "<form action=\"https://html.duckduckgo.com/html\" method=get>"
    "<input type=text name=q value=\"\">"
    "<input type=submit value=Search>"
    "</form>"
    "<p class=note>The search is a real GET form, rendered on this start page by the new layout engine.</p>"
    "</div>"
    "<h2>Try these</h2>"
    "<ul>"
    "<li><a href=\"https://example.com/\">example.com</a> - the smallest page on the web</li>"
    "<li><a href=\"https://en.wikipedia.org/wiki/Yosemite_National_Park\">Wikipedia</a> - Yosemite National Park</li>"
    "<li><a href=\"https://text.npr.org/\">text.npr.org</a> - news with no clutter</li>"
    "<li><a href=\"https://news.ycombinator.com/\">Hacker News</a></li>"
    "<li><a href=\"https://html.duckduckgo.com/html\">DuckDuckGo</a> - real static search results</li>"
    "<li><a href=\"http://info.cern.ch/\">info.cern.ch</a> - the first website ever made</li>"
    "<li><a href=\"https://www.youtube.com/\">YouTube Home</a> - search real videos and channels</li>"
    "<li><a href=\"https://www.youtube.com/watch?v=jNQXAC9IVRw\">YouTube: Me at the zoo</a> - real MP4 video and audio</li>"
    "</ul>"
    "<h2>New in this version</h2>"
    "<ul>"
    "<li>Real ECMAScript with a mutable DOM, events and timers (QuickJS).</li>"
    "<li>Inline CSS colours, backgrounds, borders, font sizes and alignment.</li>"
    "<li>Text fields and submit buttons for ordinary GET forms.</li>"
    "<li>Tabs: Ctrl+T new tab, Ctrl+W close, Tab switches, middle-click opens a link in a new tab.</li>"
    "<li>CSS selectors such as div.box, nav li and ul &gt; li; accented letters such as &eacute; &uuml; &ccedil;.</li>"
    "<li>Back and Forward use an eight-page cache; Reload still fetches a fresh copy.</li>"
    "<li>Home, Back, Forward and Reload are one click away.</li>"
    "<li>Real YouTube search/results with working watch links, plus H.264/AAC playback.</li>"
    "<li>DuckDuckGo result cards and validated .pki downloads that never auto-install.</li>"
    "<li>Faster response buffering, a larger TCP receive window and 1 ms mouse polling.</li>"
    "</ul>"
    "<div class=card><h2>Live JavaScript check</h2>"
    "<p id=js-status>JavaScript has not run yet.</p>"
    "<p><a id=js-demo href=\"javascript:void(0)\" onclick=\"document.getElementById('js-status').textContent='JS_CLICK_OK: the click handler changed this DOM text.';event.preventDefault()\">Run the DOM click test</a></p></div>"
    "<script>const engine='QuickJS';document.getElementById('js-status').textContent='JS_DOM_OK: '+engine+' executed this script and updated the DOM.';</script>"
    "<p class=note>Real PNG and JPEG images load near the viewport in a bounded cache; SVG and external CSS are not implemented yet. Video needs a compatible direct MP4. HTTPS encrypts, but the amber padlock means identity is not verified.</p>"
    "<p>Keys: <b>L</b> address bar, <b>Backspace</b> back, <b>R</b> reload, arrows and Page Up / Down scroll.</p>"
    "</body></html>";

static void clear_page_dom(void)
{
    browser_js_reset(NULL, NULL);
    clear_images();
    free(external_css); external_css = NULL; external_css_len = 0;
    external_css_skipped = external_css_links = 0;
    if (page_dom) dom_free(page_dom);
    page_dom = NULL;
}

static void script_status(const char *s)
{
    set_status(s);
    need_draw = 1;
}
static u32 script_now(void) { return api->ms(); }
static char *script_load(const char *src, size_t *len_out)
{
    char full[URLMAX];
    resolve(cur_url, src, full, sizeof full);
    strip_frag(full);
    if (!full[0]) return NULL;
    const u32 cap = 512 * 1024;
    char *buf = (char *)malloc(cap);
    if (!buf) return NULL;
    u32 got = 0;
    char st[64];
    int r = api->net_get(full, buf, cap - 1, &got, st, sizeof st);
    if (r < 0) { free(buf); return NULL; }
    buf[got] = 0;
    *len_out = got;
    return buf;
}

#define EXTERNAL_CSS_FILE_CAP (2 * 1024 * 1024)
#define EXTERNAL_CSS_TOTAL_CAP (4 * 1024 * 1024)
/* Sites reuse one big stylesheet on every page: keep the last few. */
#define CSS_CACHE_N 4
static struct { char url[URLMAX]; char *data; u32 len, age; } css_cache[CSS_CACHE_N];
static u32 css_cache_clock;
static int css_cache_get(const char *url, char *buf, u32 cap, u32 *got)
{
    for (int i = 0; i < CSS_CACHE_N; i++)
        if (css_cache[i].data && str_eq(css_cache[i].url, url) && css_cache[i].len < cap) {
            memcpy(buf, css_cache[i].data, css_cache[i].len); *got = css_cache[i].len;
            css_cache[i].age = ++css_cache_clock; return 1;
        }
    return 0;
}
static void css_cache_put(const char *url, const char *buf, u32 len)
{
    int slot = 0;
    for (int i = 0; i < CSS_CACHE_N; i++) {
        if (!css_cache[i].data) { slot = i; break; }
        if (css_cache[i].age < css_cache[slot].age) slot = i;
    }
    char *copy = (char *)malloc(len + 1);
    if (!copy) return;
    memcpy(copy, buf, len); copy[len] = 0;
    free(css_cache[slot].data);
    css_cache[slot].data = copy; css_cache[slot].len = len; css_cache[slot].age = ++css_cache_clock;
    s_cpy(css_cache[slot].url, url, URLMAX);
}
static __attribute__((noinline)) void external_css_fetch(const char *href)
{
    external_css_links++;
    char full[URLMAX]; resolve(cur_url, href, full, sizeof full);
    strip_frag(full);
    char *buf = (char *)malloc(EXTERNAL_CSS_FILE_CAP);
    if (!buf) { external_css_skipped++; return; }
    u32 got = 0; char st[64]; st[0] = 0;
    int r = -1;
    if (full[0] && css_cache_get(full, buf, EXTERNAL_CSS_FILE_CAP - 1, &got)) r = 0;
    else if (full[0]) {
        r = api->net_get(full, buf, EXTERNAL_CSS_FILE_CAP - 1, &got, st, sizeof st);
        if (r >= 0 && got && got < EXTERNAL_CSS_FILE_CAP - 1) css_cache_put(full, buf, got);
    }
    if (r < 0 || !got || got > EXTERNAL_CSS_TOTAL_CAP - external_css_len) external_css_skipped++;
    else {
        char *grown = (char *)realloc(external_css, (size_t)external_css_len + got + 2);
        if (!grown) external_css_skipped++;
        else {
            external_css = grown;
            memcpy(external_css + external_css_len, buf, got);
            external_css_len += (int)got;
            external_css[external_css_len++] = '\n'; external_css[external_css_len] = 0;
        }
    }
    free(buf);
}
static void external_css_walk(dom_node *n)
{
    if (!n || external_css_links >= 4 || !api->net_get) return;
    if (n->type == 1 && dom_tag_is(n, "link")) {
        const char *rel = dom_attr_get(n, "rel"), *href = dom_attr_get(n, "href");
        if (rel && strstr(rel, "stylesheet") && href && href[0]) external_css_fetch(href);
    }
    for (dom_node *child = n->first; child && external_css_links < 4; child = child->next)
        external_css_walk(child);
}

static void show_html(const char *html, int len, int force_text)
{
    clear_page_dom();
    if (force_text) { layout(html, len, 1); return; }
    page_dom = dom_parse(html, (size_t)len);
    if (!page_dom) {
        layout(html, len, 0);
        set_status("Not enough memory for the DOM; showing static HTML");
        return;
    }
    browser_js_reset(page_dom, cur_url);
    external_css_walk(page_dom->root);
    render_dom();
    browser_js_run_scripts();
    if (browser_js_take_dirty()) render_dom();
}

static void load_html_string(const char *html, int is_start)
{
    show_html(html, s_len(html), 0);
    page_secure = 0;
    scroll = 0;
    (void)is_start;
}

static void set_status(const char *s) { s_cpy(status, s, sizeof status); }

/* The bounded 8 MiB response buffer is required for HTML/YouTube/JSON, but
 * must not starve the simultaneous 2 MiB Range cache and H.264/AAC decoders
 * in a 32 MiB guest.  Playback releases it; every non-media entry acquires it
 * explicitly again.  No response bound is reduced by this lifetime fix. */
static int page_acquire(void)
{
    if (!page) page = (char *)api->malloc(PAGE_MAX);
    return page != NULL;
}
static void page_release(void)
{
    api->free(page); page = NULL;
}
static void page_memory_failure(void)
{
    clear_page_dom(); nitems = 0; content_h = 0; scroll = 0;
    set_status("Not enough memory for the bounded 8 MiB page buffer");
    need_draw = 1;
}

static void error_page(const char *url, int r)
{
    if (!page_acquire()) { page_memory_failure(); return; }
    char *m = page;
    m[0] = 0;
    s_cat(m, "<h2>This page could not be loaded</h2><p>", PAGE_MAX);
    s_cat(m, url, PAGE_MAX);
    s_cat(m, "</p><hr><p>", PAGE_MAX);
    if (r == -1) s_cat(m, "There is no network connection yet. Open the <b>Network</b> window on the desktop and press <b>Connect</b>, then try again.", PAGE_MAX);
    else if (r == -2) s_cat(m, "The address could not be found (the name lookup failed). Check the spelling, or the network connection.", PAGE_MAX);
    else if (r == -3) s_cat(m, "Could not connect to the server. It may be down, or blocked.", PAGE_MAX);
    else if (r == -4) s_cat(m, "The connection broke while sending the request.", PAGE_MAX);
    else if (r == -10) { s_cat(m, "The secure connection failed: ", PAGE_MAX); s_cat(m, api->tls_error ? api->tls_error() : "unknown", PAGE_MAX); s_cat(m, ". Some servers only speak newer TLS than this browser; try the http:// version if there is one.", PAGE_MAX); }
    else if (r == -20) s_cat(m, "The response exceeded the bounded 8 MiB page buffer. It was not partially rendered.", PAGE_MAX);
    else if (r == -21) s_cat(m, "The server's current page data could not be read safely. No partial or invented results are shown; try Reload.", PAGE_MAX);
    else if (r == -30) s_cat(m, "Verified USB persistence is required before downloading a package. Connect the PicoOS USB drive and try again.", PAGE_MAX);
    else if (r == -31) s_cat(m, "The downloaded package could not be saved to persistent storage. Nothing was installed.", PAGE_MAX);
    else if (r == -32) {
        s_cat(m, "The download was not a valid PKI package and was removed. Nothing was installed.", PAGE_MAX);
        if (api->pki_error && api->pki_error()[0]) { s_cat(m, " ", PAGE_MAX); s_cat(m, api->pki_error(), PAGE_MAX); }
    }
    else if (r == -33) s_cat(m, "The package is empty or exceeds the 1 MiB download limit. Nothing was saved or installed.", PAGE_MAX);
    else if (r == -35) s_cat(m, "The download was not a valid PKI package and could not be removed. Do not open it in Files; nothing was installed.", PAGE_MAX);
    else if (r == -42) s_cat(m, "The server response was interrupted or incomplete. No partial page was cached or rendered; try Reload.", PAGE_MAX);
    else if (r == -23) s_cat(m, "The server did not send a valid answer (no complete HTTP header).", PAGE_MAX);
    else if (r == -44) s_cat(m, "The server refused the request (see the status line above).", PAGE_MAX);
    else {
        char num[16]; int k = 0; u32 v = (u32)(-r); char t[12]; int tn = 0;
        do { t[tn++] = (char)('0' + v % 10); v /= 10; } while (v && tn < 11);
        num[k++] = '-'; while (tn) num[k++] = t[--tn]; num[k] = 0;
        s_cat(m, "Something went wrong while loading the page (error ", PAGE_MAX); s_cat(m, num, PAGE_MAX); s_cat(m, ").", PAGE_MAX);
    }
    s_cat(m, "</p>", PAGE_MAX);
    show_html(m, s_len(m), 0);
}

static void draw(void);
static void present(void);
static int need_draw;              /* a load finished: the screen must be redrawn */

static void display_page(u32 got, const char *st, int cached)
{
    page[got < PAGE_MAX ? got : PAGE_MAX - 1] = 0;

    /* HTML or plain text? Look for a tag near the top. */
    int is_html = 0;
    for (u32 i = 0; i < got && i < 2000; i++)
        if (page[i] == '<' && ((page[i + 1] >= 'a' && page[i + 1] <= 'z') || (page[i + 1] >= 'A' && page[i + 1] <= 'Z') || page[i + 1] == '!')) { is_html = 1; break; }
    show_html(page, (int)got, !is_html);
    scroll = main_y > 0 ? main_y : 0;
    int max = content_h - (PH - TOOL_H - STAT_H); if (max < 0) max = 0;
    if (scroll > max) scroll = max;
    need_draw = 1;

    char b[120]; b[0] = 0;
    if (cached) s_cat(b, "Cached (no network)", sizeof b);
    else s_cat(b, st[0] ? st : "Done", sizeof b);
    s_cat(b, "  -  ", sizeof b);
    char n[16]; app_itoa((int)got, n);
    s_cat(b, n, sizeof b); s_cat(b, " bytes", sizeof b);
    set_status(b);
}

/* -------------------------------------------------------- video playback -- */
#define MEDIA_CTRL_H 36

static browser_media_t *media;
static media_range_t media_net;
static media_range_t media_anet;      /* round 6: DASH audio stream */
static int media_dash;                /* playing separate HD video + audio streams */
static int media_mode, media_paused;
static u32 media_last_draw;
/* "Stats for nerds" overlay (key I) and its once-per-second measurements. */
static int media_stats_on;
static u32 mst_t0, mst_presented0, mst_fetch0;
static unsigned mst_fps10, mst_kbps;
static void media_stats_reset(void)
{
    mst_t0 = api->ms(); mst_presented0 = 0; mst_fetch0 = media_net.async_fetches;
    mst_fps10 = 0; mst_kbps = 0;
}
static void media_stats_tick(u32 now)
{
    u32 dt = now - mst_t0;
    if (!media || dt < 1000) return;
    unsigned presented = browser_media_presented(media);
    mst_fps10 = (unsigned)((presented - mst_presented0) * 10000u / dt);
    u32 fetched = media_net.async_fetches - mst_fetch0;
    mst_kbps = (unsigned)((unsigned long long)fetched * media_net.chunk_size / dt); /* bytes/ms = KB/s */
    mst_presented0 = presented; mst_fetch0 = media_net.async_fetches; mst_t0 = now;
}
static browser_viewer_t viewer;
static int viewer_mode;

static void media_before_range(void)
{
    loading = 1; set_status("Buffering video..."); need_draw = 1; draw(); present();
}
static void media_after_range(void)
{
    loading = 0;
    if (media) set_status(browser_media_status(media));
    need_draw = 1;
}

static void media_stop(void)
{
    if (media) browser_media_close(media);
    media = NULL;
    browser_range_reset(&media_net);
    browser_range_reset(&media_anet);
    media_dash = 0;
    media_mode = media_paused = 0; media_last_draw = 0;
}

static const char *s_find(const char *hay, const char *needle)
{
    int n = s_len(needle);
    if (!n) return hay;
    for (const char *p = hay; *p; p++) if (s_ncmp(p, needle, n) == 0) return p;
    return NULL;
}

/* YouTube may return either compact or pretty-printed JSON. Remove only
 * formatting whitespace outside strings; string contents and escape sequences
 * remain byte-for-byte intact for json_string_after below. */
static void json_compact(char *text)
{
    char *read = text, *write = text;
    int in_string = 0, escaped = 0;
    for (;;) {
        char c = *read++;
        if (!c) break;
        if (in_string) {
            *write++ = c;
            if (escaped) escaped = 0;
            else if (c == '\\') escaped = 1;
            else if (c == '"') in_string = 0;
        } else if (c == '"') {
            in_string = 1; *write++ = c;
        } else if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
            *write++ = c;
        }
    }
    *write = 0;
}

/* Decode one JSON string value, including the \u0026 used by some YouTube
 * responses.  This is extraction from the bounded player response, not a
 * pretend JSON parser or a hardcoded media URL. */
static int json_string_after(const char *from, const char *key, char *out, int max)
{
    char pattern[40];
    pattern[0] = 0;
    s_cat(pattern, "\"", sizeof pattern); s_cat(pattern, key, sizeof pattern);
    s_cat(pattern, "\":\"", sizeof pattern);
    const char *p = from ? s_find(from, pattern) : NULL;
    if (!p || max <= 0) return 0;
    p += s_len(pattern);
    int n = 0;
    while (*p && *p != '"' && n < max - 1) {
        int c = (u8)*p++;
        if (c == '\\') {
            c = (u8)*p++;
            if (!c) break;
            if (c == 'u') {
                int value = 0;
                for (int i = 0; i < 4; i++) {
                    int h = hex_digit(p[i]); if (h < 0) return 0;
                    value = value * 16 + h;
                }
                p += 4; c = value < 128 ? value : '?';
            } else if (c == 'n') c = '\n';
            else if (c == 'r') c = '\r';
            else if (c == 't') c = '\t';
        }
        out[n++] = (char)c;
    }
    out[n] = 0;
    return *p == '"' && n > 0;
}

static int youtube_id(const char *url, char *id, int max)
{
    const char *p = s_find(url, "youtu.be/");
    if (p) p += 9;
    else {
        p = s_find(url, "watch?v=");
        if (p) p += 8;
        else {
            p = s_find(url, "/shorts/");
            if (p) p += 8;
            else { p = s_find(url, "/embed/"); if (p) p += 7; }
        }
    }
    if (!p) return 0;
    int n = 0;
    while (p[n] && p[n] != '&' && p[n] != '#' && p[n] != '/' && p[n] != '?' && n < max - 1 && n < 15) {
        id[n] = p[n]; n++;
    }
    id[n] = 0;
    return n >= 6;
}

static int looks_like_mp4(const char *url)
{
    for (int i = 0; url[i] && url[i] != '#' && url[i] != '?'; i++)
        if (url[i] == '.' && s_ncmp(url + i + 1, "mp4", 3) == 0 &&
            (!url[i + 4] || url[i + 4] == '?' || url[i + 4] == '#')) return 1;
    return 0;
}

static void video_message(const char *url, const char *message)
{
    media_stop();
    if (!page_acquire()) { page_memory_failure(); s_cpy(title, "Video unavailable", sizeof title); return; }
    page[0] = 0;
    s_cat(page, "<h2>Video cannot be played</h2><p>", PAGE_MAX);
    s_cat(page, message, PAGE_MAX);
    s_cat(page, "</p><hr><p>", PAGE_MAX); s_cat(page, url, PAGE_MAX); s_cat(page, "</p>", PAGE_MAX);
    show_html(page, s_len(page), 0);
    set_status("Video unavailable"); scroll = 0; need_draw = 1;
}

static int open_mp4(const char *url, const char *name)
{
    media_stop();
    char request[MEDIA_URL_MAX]; s_cpy(request, url, sizeof request);
    strip_frag(request);
    if (!api->net_range) {
        video_message(url, "This kernel does not provide byte-range playback. No download was created.");
        return -1;
    }
    /* YouTube has copied the stream URL/title out of the JSON by this point;
     * direct MP4 navigation never needs the HTML buffer either. */
    page_release();
    if (browser_range_start(&media_net, request, MEDIA_RANGE_CHUNK,
                            media_before_range, media_after_range) < 0) {
        video_message(url, "There is not enough free memory for the playback cache. No download was created.");
        return -1;
    }
    loading = 1; set_status("Buffering video metadata..."); draw(); present();
    int r = browser_range_prime(&media_net); /* first chunk also discovers object size */
    loading = 0;
    if (r < 0) {
        int failure = media_net.failed;
        if (failure == -40)
            video_message(url, "This video server does not support byte-range playback. No download was created.");
        else if (failure == -41)
            video_message(url, "The server returned an invalid or incomplete video range. No download was created.");
        else
            video_message(url, "The video could not be buffered. Check the network and try again. No download was created.");
        return failure ? failure : -1;
    }
    char error[128];
    media = browser_media_open_reader(browser_range_read, &media_net, media_net.size,
                                      api->ms(), error, sizeof error);
    if (!media) { video_message(url, error); return -1; }
    /* Metadata and codec setup above are synchronous by design.  Only the
     * steady-state sample reader becomes nonblocking and prefetched. */
    (void)browser_range_stream(&media_net);
    /* After a stall, resume only once two chunks are buffered ahead. */
    browser_media_set_ready(media, browser_range_ready);
    media_stats_reset();
    media_mode = 1; media_paused = 0;
    clear_page_dom(); nitems = 0; content_h = 0; scroll = 0;
    s_cpy(title, name && name[0] ? name : "MP4 video", sizeof title);
    set_status(browser_media_status(media));
    media_last_draw = api->ms(); need_draw = 1;
    return 0;
}

/* Round 6: HD playback from two byte-range streams (fragmented MP4 video
 * and audio, e.g. YouTube 720p/1080p). */
#define MEDIA_DASH_CHUNK (512 * 1024)
static int open_dash(const char *vurl, unsigned vinit, const char *aurl, unsigned ainit, const char *name)
{
    media_stop();
    if (!api->net_range) return -1;
    page_release();
    if (browser_range_start(&media_net, vurl, MEDIA_DASH_CHUNK, media_before_range, media_after_range) < 0 ||
        browser_range_start(&media_anet, aurl, MEDIA_RANGE_CHUNK, media_before_range, media_after_range) < 0) {
        media_stop(); return -1;
    }
    loading = 1; set_status("Buffering HD video..."); draw(); present();
    int r = browser_range_prime(&media_net);
    if (r >= 0) r = browser_range_prime(&media_anet);
    loading = 0;
    if (r < 0) { media_stop(); return -1; }
    char error[128];
    media = browser_media_open_dash(browser_range_read, &media_net, media_net.size, vinit,
                                    browser_range_read, &media_anet, media_anet.size, ainit,
                                    api->ms(), error, sizeof error);
    if (!media) { set_status(error); media_stop(); return -1; }
    (void)browser_range_stream(&media_net);
    (void)browser_range_stream(&media_anet);
    browser_media_set_ready(media, browser_range_ready);
    media_dash = 1;
    media_stats_reset();
    media_mode = 1; media_paused = 0;
    clear_page_dom(); nitems = 0; content_h = 0; scroll = 0;
    s_cpy(title, name && name[0] ? name : "HD video", sizeof title);
    set_status(browser_media_status(media));
    media_last_draw = api->ms(); need_draw = 1;
    return 0;
}

/* Jump in the playing video (seek bar, arrow keys, number keys). */
static void media_seek_to(unsigned ms)
{
    if (!media) return;
    if (browser_media_seek(media, ms, api->ms()) == 0) {
        if (media_paused) { media_paused = 0; browser_media_pause(media, 0, api->ms()); }
        set_status(browser_media_status(media));
    }
    need_draw = 1;
}
static void media_seek_by(int delta_ms)
{
    if (!media) return;
    long long p = (long long)browser_media_position(media, api->ms()) + delta_ms;
    if (p < 0) p = 0;
    media_seek_to((unsigned)p);
}

/* the native YouTube results / watch view (browser_youtube.h) needs these */
static void rfill(int x, int y, int w, int h, int r, int c);
static void rbox(int x, int y, int w, int h, int r, int fillc, int line);
static void search_icon(int x, int y, int c);
static void navigate(const char *url, int push);
static void time_text(char *out, unsigned ms);
static void open_in_new_tab(const char *url);
static void media_toggle(void);
static int  view_h(void);
static int  max_scroll(void);
static void clamp_scroll(void);
static int  in_rect(int x, int y, int w, int h);
static void draw_media_page(void);
static void media_draw_stats(int x, int y, int w, int h);
/* Width in pixels of the buffered-ahead part of a progress bar. */
static int media_buffer_px(int bar_w, unsigned duration)
{
    if (!media || !duration || !media_net.size || bar_w <= 0) return 0;
    unsigned long long ahead = browser_range_ahead(&media_net);
    return (int)(ahead * (unsigned long long)bar_w / media_net.size);
}
static void media_draw_stats(int x, int y, int w, int h);
static int yt_quality;               /* 0 = automatic, else the maximum height */
static char yt_cur_id[16];
static unsigned yt_resume_ms;        /* where the next open should continue  */
static int yt_force_progressive;     /* HD failed for this video: use itag 18 */
static int yt_playing_height;        /* height of what is playing now        */
static int fetch_youtube(const char *url, const char *id);
static int media_bar_w(void);
static void media_bar_click(void);
#include "browser_youtube.h"

/* ---- Round 6: YouTube HD (DASH) ------------------------------------------
 * The ANDROID player client gives a progressive 360p MP4 (itag 18) that
 * plays everywhere.  For 480p/720p/1080p YouTube serves separate H.264
 * video and AAC audio streams; the ANDROID client returns them with
 * direct URLs.  If YouTube refuses them (bot check, or a 403 part-way
 * through a stream) the Browser falls back to 360p at the same position. */
static int yt_target_height(void)
{
    if (yt_quality) return yt_quality;
    int level = pico_simd_level();
    return level >= 2 ? 720 : level >= 1 ? 480 : 360;
}
static int yt_number(const char *p)
{
    int v = 0;
    while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
    return v;
}
/* Within one compacted JSON format object [p, end): the indexRange end + 1 */
static unsigned yt_index_end(const char *p)
{
    const char *r = s_find(p, "\"indexRange\":{");
    if (!r) return 0;
    const char *e = s_find(r, "\"end\":\"");
    if (!e) return 0;
    return (unsigned)yt_number(e + 7) + 1;
}
static int yt_pick_dash(char *json, int max_h, char *vurl, unsigned *vinit, char *aurl, unsigned *ainit)
{
    char *af = (char *)s_find(json, "\"adaptiveFormats\"");
    if (!af) return 0;
    char *best = 0, *audio = 0; int best_h = 0, best_a = 0;
    for (char *p = (char *)s_find(af, "{\"itag\":"); p; ) {
        char *end = (char *)s_find(p + 8, "{\"itag\":");
        if (!end) end = p + s_len(p);
        char save = *end; *end = 0;
        int itag = yt_number(p + 8);
        if (!s_find(p, "\"signatureCipher\"") && s_find(p, "\"url\":\"") && yt_index_end(p) > 0) {
            if (s_find(p, "video/mp4") && s_find(p, "avc1")) {
                const char *hp = s_find(p, "\"height\":");
                int h = hp ? yt_number(hp + 9) : 0;
                if (h > best_h && h <= max_h) { best_h = h; best = p; }
            } else if (itag == 140) {
                const char *id = s_find(p, "\"audioTrack\":{");
                int a = !id ? 1 : s_find(p, "original") ? 4
                      : (s_find(p, "\"id\":\"en.") || s_find(p, "\"id\":\"en-")) ? 3
                      : s_find(p, "\"audioIsDefault\":true") ? 2 : 1;
                if (a > best_a) { best_a = a; audio = p; }
            }
        }
        *end = save;
        p = *end ? end : 0;
    }
    if (!best || !audio || best_h <= 0) return 0;
    for (int k = 0; k < 2; k++) {
        char *p = k ? audio : best;
        char *end = (char *)s_find(p + 8, "{\"itag\":");
        if (!end) end = p + s_len(p);
        char save = *end; *end = 0;
        int ok = json_string_after(p, "url", k ? aurl : vurl, MEDIA_URL_MAX);
        if (k) *ainit = yt_index_end(p); else *vinit = yt_index_end(p);
        *end = save;
        if (!ok) return 0;
    }
    return best_h;
}
static int yt_player_request(const char *id, int vr, u32 *got, char *st, int stmax)
{
    char body[512]; body[0] = 0;
    if (vr) s_cat(body, "{\"context\":{\"client\":{\"clientName\":\"ANDROID_VR\",\"clientVersion\":\"1.62.27\",\"deviceMake\":\"Oculus\",\"deviceModel\":\"Quest 3\",\"androidSdkVersion\":32,\"osName\":\"Android\",\"osVersion\":\"12L\",\"hl\":\"en\",\"gl\":\"US\"}},\"videoId\":\"", sizeof body);
    else s_cat(body, "{\"context\":{\"client\":{\"clientName\":\"ANDROID\",\"clientVersion\":\"20.10.38\",\"androidSdkVersion\":30,\"hl\":\"en\",\"gl\":\"US\"}},\"videoId\":\"", sizeof body);
    s_cat(body, id, sizeof body);
    s_cat(body, "\",\"contentCheckOk\":true,\"racyCheckOk\":true}", sizeof body);
    *got = 0;
    return api->net_post("https://www.youtube.com/youtubei/v1/player", body, (u32)s_len(body),
                         "application/json", page, PAGE_MAX - 1, got, st, stmax);
}
static void yt_after_open(int keep_full, unsigned resume)
{
    yt_mode = 2; yt_full = keep_full; yt_lscroll = 0; yt_qfocus = 0; content_h = 0; scroll = 0;
    if (resume > 1000 && media) browser_media_seek(media, resume, api->ms());
}
static int fetch_youtube_progressive(const char *url, const char *id, int keep_full, unsigned resume);
static int fetch_youtube(const char *url, const char *id)
{
    int keep_full = yt_mode == 2 && yt_full && yt_cur_id[0] && !s_ncmp(yt_cur_id, id, 16);
    unsigned resume = 0;
    if (yt_cur_id[0] && !s_ncmp(yt_cur_id, id, 16)) resume = yt_resume_ms;
    else yt_force_progressive = 0;
    yt_resume_ms = 0;
    s_cpy(yt_cur_id, id, sizeof yt_cur_id);
    int want = yt_target_height();
    if (yt_force_progressive) want = 360;       /* reconnecting after a stop */
    if (pico_simd_level() >= 1 && api->net_post && api->net_range) {
        media_stop();
        if (!page_acquire()) { error_page(url, -21); set_status("YouTube page buffer unavailable"); return -21; }
        loading = 1; set_status("Requesting YouTube HD streams..."); draw(); present();
        u32 got = 0; char st[96]; st[0] = 0;
        int r = yt_player_request(id, 0, &got, st, sizeof st);
        loading = 0;
        static char vurl[MEDIA_URL_MAX], aurl[MEDIA_URL_MAX];
        unsigned vinit = 0, ainit = 0;
        int h = 0;
        if (r >= 0 && got && got < PAGE_MAX - 1) {
            page[got] = 0;
            json_compact(page);
            const char *play = s_find(page, "\"playabilityStatus\"");
            const char *ok = play ? s_find(play, "\"status\":\"OK\"") : NULL;
            const char *stream = s_find(page, "\"streamingData\"");
            if (ok && stream && ok < stream) h = yt_pick_dash(page, want, vurl, &vinit, aurl, &ainit);
        }
        if (h > 0) {
            static char raw_title[200]; raw_title[0] = 0;
            const char *details = s_find(page, "\"videoDetails\"");
            if (details) json_string_after(details, "title", raw_title, sizeof raw_title);
            yt_set_details(id, page);
            yt_fetch_related(raw_title);
            yt_preload_thumbs(6);
            char name[100]; s_cpy(name, yt_w_title[0] ? yt_w_title : "YouTube video", sizeof name);
            if (open_dash(vurl, vinit, aurl, ainit, name) == 0) {
                yt_playing_height = h;
                yt_after_open(keep_full, resume);
                return 0;
            }
        }
        /* HD not offered or refused: the progressive stream below */
    }
    return fetch_youtube_progressive(url, id, keep_full, resume);
}

static int fetch_youtube_progressive(const char *url, const char *id, int keep_full, unsigned resume)
{
    media_stop();
    if (!api->net_post) { video_message(url, "This kernel does not provide the POST API required by YouTube."); return -1; }
    if (!page_acquire()) { error_page(url, -21); set_status("YouTube page buffer unavailable"); return -21; }
    loading = 1; set_status("Requesting a compatible YouTube MP4..."); draw(); present();
    u32 got = 0; char st[96]; st[0] = 0;
    int r = yt_player_request(id, 0, &got, st, sizeof st);
    loading = 0;
    if (r < 0) { error_page(url, r); set_status("YouTube request failed"); return r; }
    if (got >= PAGE_MAX - 1) { video_message(url, "The YouTube player response exceeded the bounded response buffer."); return -1; }
    page[got] = 0;
    json_compact(page);
    const char *play = s_find(page, "\"playabilityStatus\"");
    const char *stream = s_find(page, "\"streamingData\"");
    const char *ok = play ? s_find(play, "\"status\":\"OK\"") : NULL;
    if (!play || !ok || (stream && ok > stream)) {
        char reason[100];
        if (play && json_string_after(play, "reason", reason, sizeof reason)) {
            video_message(url, reason);
        } else {
            char state[40], diagnostic[160]; diagnostic[0] = 0;
            if (!got) video_message(url, "YouTube returned an empty player response. Check the connection and try again.");
            else if (page[0] != '{') {
                s_cat(diagnostic, "YouTube returned non-JSON data (", sizeof diagnostic);
                s_cat(diagnostic, st[0] ? st : "no HTTP status", sizeof diagnostic);
                s_cat(diagnostic, ").", sizeof diagnostic); video_message(url, diagnostic);
            } else if (play && json_string_after(play, "status", state, sizeof state)) video_message(url, state);
            else {
                s_cat(diagnostic, "The YouTube JSON had no usable playability status (", sizeof diagnostic);
                s_cat(diagnostic, st[0] ? st : "no HTTP status", sizeof diagnostic);
                s_cat(diagnostic, ").", sizeof diagnostic); video_message(url, diagnostic);
            }
        }
        return -1;
    }
    const char *formats = stream ? s_find(stream, "\"formats\"") : NULL;
    const char *itag = formats ? s_find(formats, "\"itag\":18") : NULL;
    const char *adaptive = formats ? s_find(formats, "\"adaptiveFormats\"") : NULL;
    char media_url[MEDIA_URL_MAX];
    if (!itag || (adaptive && itag > adaptive) || !json_string_after(itag, "url", media_url, sizeof media_url)) {
        video_message(url, "YouTube offered no direct progressive H.264/AAC MP4 (itag 18) without a cipher for this video.");
        return -1;
    }
    char name[100];
    const char *details = s_find(page, "\"videoDetails\"");
    static char raw_title[200]; raw_title[0] = 0;
    if (details) json_string_after(details, "title", raw_title, sizeof raw_title);
    yt_set_details(id, page);                     /* title, channel, views, description */
    yt_fetch_related(raw_title);                  /* Up next (reuses the page buffer) */
    yt_preload_thumbs(6);
    s_cpy(name, yt_w_title[0] ? yt_w_title : "YouTube video", sizeof name);
    int pr = open_mp4(media_url, name);
    if (pr == 0) { yt_playing_height = 360; yt_after_open(keep_full, resume); }
    return pr;
}

static int looks_like_pki(const char *url)
{
    const char *end = url; while (*end && *end != '?' && *end != '#') end++;
    return end - url > 4 && !s_ncmp(end - 4, ".pki", 4);
}

static void download_base_name(const char *url, char out[32])
{
    const char *end = url; while (*end && *end != '?' && *end != '#') end++;
    const char *start = end; while (start > url && start[-1] != '/') start--;
    int n = 0;
    while (start + n < end && n < 27) {
        char c = start[n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_')) c = '_';
        out[n++] = c;
    }
    out[n] = 0;
    if (n <= 4 || s_ncmp(out + n - 4, ".pki", 4)) s_cpy(out, "download.pki", 32);
}

static void unique_download_name(const char *base, char out[32])
{
    for (int attempt = 1; attempt < 100; attempt++) {
        if (attempt == 1) s_cpy(out, base, 32);
        else {
            char suffix[8]; app_itoa(attempt, suffix);
            int n = s_len(base), stem = n - 4, at = 0;
            if (stem > 24) stem = 24;
            for (int i = 0; i < stem && at < 27; i++) out[at++] = base[i];
            out[at++] = '-';
            for (int i = 0; suffix[i] && at < 28; i++) out[at++] = suffix[i];
            s_cpy(out + at, ".pki", 32 - at);
        }
        char probe;
        if (api->fs_read && api->fs_read(out, &probe, 1) < 0) return;
    }
    s_cpy(out, "download.pki", 32);
}

static void html_cat(char *out, const char *s, int max)
{
    for (int i = 0; s[i]; i++) {
        if (s[i] == '&') s_cat(out, "&amp;", max);
        else if (s[i] == '<') s_cat(out, "&lt;", max);
        else if (s[i] == '>') s_cat(out, "&gt;", max);
        else if (s[i] == '"') s_cat(out, "&quot;", max);
        else { char t[2]; t[0] = s[i]; t[1] = 0; s_cat(out, t, max); }
    }
}

static int fetch_pki(const char *url)
{
    char ps[96]; ps[0] = 0;
    /* no USB storage: the package is kept in RAM for this session only */
    int ram_only = !api->persistence || api->persistence(ps, sizeof ps) <= 0;
    loading = 1; set_status("Downloading package..."); draw(); present();
    u32 got = 0; char st[64]; st[0] = 0;
    char request[URLMAX]; s_cpy(request, url, sizeof request); strip_frag(request);
    int r = api->net_get(request, page, PKI_DOWNLOAD_CAP, &got, st, sizeof st);
    loading = 0; need_draw = 1;
    if (r < 0) { error_page(url, r); set_status("Download failed"); return r; }
    if (!got || got >= PKI_DOWNLOAD_CAP) {
        error_page(url, -33); set_status("Invalid package size"); return -33;
    }
    char base[32], name[32];
    download_base_name(url, base); unique_download_name(base, name);
    if (!api->fs_write || api->fs_write(name, page, got) != (int)got) {
        if (api->fs_delete) api->fs_delete(name);
        error_page(url, -31); set_status("Package save failed"); return -31;
    }
    pki_info_t info;
    if (!api->pki_open || api->pki_open(name, &info) < 0) {
        int removed = api->fs_delete && api->fs_delete(name) == 0;
        error_page(url, removed ? -32 : -35);
        set_status(removed ? "Invalid PKI removed" : "Invalid PKI - removal failed"); return -1;
    }
    char package_title[96]; s_cpy(package_title, info.title, sizeof package_title);
    if (api->pki_close) api->pki_close();

    char *m = page; m[0] = 0;
    s_cat(m, "<html><head><title>Package downloaded</title><style>body{background:#f4f7fb;color:#17233b}.card{background:#ffffff;border:1px solid #8fa8c8}.note{color:#65718a}</style></head><body>", PAGE_MAX);
    s_cat(m, "<h1>Package downloaded</h1><div class=card><h2>", PAGE_MAX);
    html_cat(m, package_title, PAGE_MAX);
    s_cat(m, "</h2><p><b>", PAGE_MAX); html_cat(m, name, PAGE_MAX);
    char bytes[24]; app_itoa((int)got, bytes);
    s_cat(m, "</b> - ", PAGE_MAX); s_cat(m, bytes, PAGE_MAX); s_cat(m, " bytes, saved and verified.</p>", PAGE_MAX);
    if (ram_only) s_cat(m, "<p class=note>No USB storage found: this package and anything you install from it only last until shutdown.</p>", PAGE_MAX);
    s_cat(m, "<p><b>Nothing has been installed yet.</b></p><h3><a href=\"pki:", PAGE_MAX);
    html_cat(m, name, PAGE_MAX); s_cat(m, "\">Open installer</a></h3>", PAGE_MAX);
    s_cat(m, "<p>You can also open <b>Files</b> on the desktop and double-click this .pki package. Installation starts only after your choices in the graphical wizard.</p></div>", PAGE_MAX);
    s_cat(m, "<p><a href=\"about:home\">Browser Home</a></p></body></html>", PAGE_MAX);
    int len = s_len(m); cache_store(url, m, len);
    display_page((u32)len, st, 0);
    set_status("Package downloaded and verified - nothing installed");
    return 0;
}

static int image_extension(const char *url)
{
    const char *end = url; while (*end && *end != '?' && *end != '#') end++;
    int n = (int)(end - url);
    if (n < 4 || end[-4] != '.') return 0;
    char a = end[-3], b = end[-2], c = end[-1];
    if (a >= 'A' && a <= 'Z') a += 32; if (b >= 'A' && b <= 'Z') b += 32; if (c >= 'A' && c <= 'Z') c += 32;
    if (a == 'p' && b == 'n' && c == 'g') return 1;
    if (a == 'j' && b == 'p' && c == 'g') return 1;
    if (n >= 5 && end[-5] == '.') {
        char d = end[-4]; if (d >= 'A' && d <= 'Z') d += 32;
        if (d == 'j' && a == 'p' && b == 'e' && c == 'g') return 1;
    }
    return 0;
}

static void image_message(const char *url, const char *message)
{
    browser_viewer_close(&viewer); viewer_mode = 0;
    if (!page_acquire()) { page_memory_failure(); s_cpy(title, "Image unavailable", sizeof title); return; }
    page[0] = 0; s_cat(page, "<h2>Image cannot be opened</h2><p>", PAGE_MAX);
    s_cat(page, message, PAGE_MAX); s_cat(page, "</p><hr><p>", PAGE_MAX);
    s_cat(page, url, PAGE_MAX); s_cat(page, "</p>", PAGE_MAX);
    show_html(page, s_len(page), 0); set_status("Image unavailable"); scroll = 0; need_draw = 1;
}

static int open_image(const char *url, const char *local_name)
{
    media_stop();
    clear_page_dom(); clear_images(); nitems = 0; content_h = 0; scroll = 0;
    page_release();
    if (!local_name) { loading = 1; set_status("Downloading image..."); draw(); present(); }
    int r = local_name ? browser_viewer_open_file(&viewer, local_name, PW, PH - TOOL_H - STAT_H - 40) :
                         browser_viewer_open_url(&viewer, url, PW, PH - TOOL_H - STAT_H - 40);
    loading = 0;
    if (r < 0 || !viewer.active) { image_message(url, viewer.status); return r < 0 ? r : -1; }
    viewer_mode = 1; s_cpy(title, viewer.name, sizeof title);
    set_status(viewer.status); need_draw = 1; return 0;
}

/* Fetch + lay out. Back/Forward can use the bounded page cache; Reload
 * deliberately bypasses it. Returns 0 on success. */
/* the page being loaded turns out to live at another address (a search
 * that moved to another engine): the address bar and history follow */
static void redirect_current(const char *to)
{
    s_cpy(cur_url, to, URLMAX);
    if (hist_pos >= 0 && hist_pos < HIST) s_cpy(hist_url[hist_pos], to, URLMAX);
    s_cpy(addr, to, sizeof addr);
}
/* the decoded q= of a search address */
static void query_words(const char *url, char *out, int max)
{
    out[0] = 0;
    const char *p = url; while (*p && *p != '?') p++;
    while (*p) {
        p++;
        if (p[0] == 'q' && p[1] == '=') {
            p += 2; int o = 0;
            while (*p && *p != '&' && *p != '#' && o < max - 1) {
                char c = *p++;
                if (c == '+') c = ' ';
                else if (c == '%' && p[0] && p[1]) {
                    int h = 0;
                    for (int k = 0; k < 2; k++) { char d = p[k]; h = h * 16 + (d >= '0' && d <= '9' ? d - '0' : d >= 'a' && d <= 'f' ? d - 'a' + 10 : d >= 'A' && d <= 'F' ? d - 'A' + 10 : 0); }
                    c = (char)h; p += 2;
                }
                if ((u8)c >= 32) out[o++] = c;
            }
            out[o] = 0;
            return;
        }
        while (*p && *p != '&') p++;
    }
}
static int fetch(const char *url, int use_cache)
{
    input_focus = 0; hover_ctrl = 0; hover_link = 0;
    viewer_mode = 0; browser_viewer_close(&viewer);
    yt_mode = 0; yt_full = 0; yt_qfocus = 0; ntp_mode = 0;
    s_cpy(addr, url, sizeof addr);
    page_secure = has_prefix(url, "https://");
    char video_id[16];
    if (youtube_id(url, video_id, sizeof video_id)) return fetch_youtube(url, video_id);
    if (!s_ncmp(url, "dash:", 5)) {
        /* dash:VIDEO_URL|VIDEO_INIT_BYTES|AUDIO_URL|AUDIO_INIT_BYTES - play a
         * fragmented MP4 video + audio pair directly (HD test streams). */
        static char f[4][MEDIA_URL_MAX];
        const char *p = url + 5;
        for (int i = 0; i < 4; i++) {
            int n = 0;
            while (*p && *p != '|' && n < MEDIA_URL_MAX - 1) f[i][n++] = *p++;
            f[i][n] = 0;
            if (*p == '|') p++;
        }
        if (open_dash(f[0], (unsigned)yt_number(f[1]), f[2], (unsigned)yt_number(f[3]), "DASH video") == 0) return 0;
        video_message(url, "The DASH streams could not be opened.");
        return -1;
    }
    if (looks_like_mp4(url)) return open_mp4(url, "MP4 video");
    media_stop();
    if (has_prefix(url, "file:")) return open_image(url, url + 5);
    if (image_extension(url) && (has_prefix(url, "http://") || has_prefix(url, "https://")))
        return open_image(url, NULL);
    ntp_mode = 0;
    if (str_eq(url, "about:home") || str_eq(url, "about:newtab") || str_eq(url, "about:blank")) {
        clear_page_dom(); clear_images();
        nitems = 0; nlinks = 0; nctrls = 0; nforms = 0; content_h = 0; scroll = 0; main_y = 0;
        page_bg = WHITE; page_secure = 0; addr[0] = 0;
        s_cpy(title, "New Tab", sizeof title);
        ntp_mode = 1;
        set_status("Ready");
        need_draw = 1;
        return 0;
    }
    if (str_eq(url, "about:picoos")) {
        load_html_string(START_PAGE, 1);
        set_status("About PicoOS Web");
        need_draw = 1;
        return 0;
    }
    {   /* Google search needs JavaScript: show the same words with a
         * search engine that answers in plain HTML */
        char words[240];
        if (browser_site_search_words(url, words, sizeof words)) {
            static char su[URLMAX]; char q[480];
            url_encode(words, q, sizeof q);
            s_cpy(su, "https://html.duckduckgo.com/html?q=", sizeof su); s_cat(su, q, sizeof su);
            redirect_current(su);
            return fetch(su, use_cache);
        }
    }
    if (!page_acquire()) { error_page(url, -21); set_status("Page buffer unavailable"); return -21; }
    if (use_cache) {
        int ci = cache_find(url);
        if (ci >= 0) {
            int n = cache[ci].len;
            for (int i = 0; i < n; i++) page[i] = cache[ci].data[i];
            page[n] = 0;
            page_secure = has_prefix(url, "https://");
            if (n >= 5 && !s_ncmp(page, "PYT1\n", 5)) { yt_enter_results(page, n, url); return 0; }
            display_page((u32)n, "", 1);
            return 0;
        }
    }

    if (looks_like_pki(url)) return fetch_pki(url);

    loading = 1;
    set_status("Loading...");
    draw(); present();

    static char rewritten[URLMAX + 128];      /* static: keeps the 32 KiB task stack free */
    const char *request_url = url;
    if (browser_site_rewrite(url, rewritten, sizeof rewritten)) request_url = rewritten;
    static char request_clean[URLMAX + 128]; s_cpy(request_clean, request_url, sizeof request_clean);
    strip_frag(request_clean); request_url = request_clean;
    u32 got = 0;
    char st[64];
    st[0] = 0;
    int r = api->net_get(request_url, page, PAGE_MAX - 1, &got, st, sizeof st);
    loading = 0;
    need_draw = 1;
    page_secure = has_prefix(url, "https://");
    if (r < 0) {
        error_page(url, r);
        set_status("Failed");
        scroll = 0;
        return r;
    }
    if (got >= PAGE_MAX - 1) {
        error_page(url, -20); set_status("Response too large"); return -20;
    }
    page[got] = 0;

    int transformed = 0, site_results = 0;
    if (browser_site_is_youtube(url) || browser_site_is_duckduckgo(url) || browser_site_is_bing(url)) {
        char *clean = (char *)api->malloc(SITE_PAGE_CAP);
        if (!clean) { error_page(url, -21); set_status("Page conversion failed"); return -21; }
        u32 clean_len = 0;
        transformed = browser_site_transform(url, page, got, clean, SITE_PAGE_CAP,
                                             &clean_len, &site_results);
        if (transformed < 0) {
            api->free(clean); error_page(url, -21);
            set_status("Unsupported page data"); return -21;
        }
        if (transformed > 0) {
            memcpy(page, clean, clean_len); page[clean_len] = 0; got = clean_len;
        }
        api->free(clean);
    }
    {   /* DuckDuckGo answers some networks with a bot check (or nothing
         * readable): ask Bing for the same words instead of giving up */
        if (transformed > 0 && site_results == 0 && browser_site_is_duckduckgo(url)) {
            char words[240];
            query_words(url, words, sizeof words);
            if (words[0]) {
                static char bu[URLMAX]; char q[480];
                url_encode(words, q, sizeof q);
                s_cpy(bu, "https://www.bing.com/search?q=", sizeof bu); s_cat(bu, q, sizeof bu);
                set_status("DuckDuckGo gave no results - asking Bing...");
                redirect_current(bu);
                return fetch(bu, 0);
            }
        }
    }
    {   /* YouTube sometimes answers with an empty layout variant: ask once more */
        static int yt_retry;
        if (transformed > 0 && site_results == 0 && browser_site_is_youtube(url) && !yt_retry) {
            yt_retry = 1; int rr = fetch(url, 0); yt_retry = 0; return rr;
        }
    }
    cache_store(url, page, (int)got);
    if (transformed > 0 && got >= 5 && !s_ncmp(page, "PYT1\n", 5)) {
        yt_enter_results(page, (int)got, url);
        return 0;
    }
    display_page(got, st, 0);
    if (transformed > 0 && site_results > 0) {
        char b[96], n[16]; s_cpy(b, st[0] ? st : "Loaded", sizeof b);
        app_itoa(site_results, n); s_cat(b, " - ", sizeof b); s_cat(b, n, sizeof b);
        s_cat(b, browser_site_is_youtube(url) ? " real video results" : browser_site_is_bing(url) ? " web results (Bing)" : " web results (DuckDuckGo)", sizeof b);
        set_status(b);
    }
    return 0;
}

static const char *dl_name;
static int dl_progress(void *ctx, unsigned got, unsigned total)
{
    (void)ctx;
    char m[160]; m[0] = 0;
    s_cat(m, "Downloading ", sizeof m); s_cat(m, dl_name ? dl_name : "file", sizeof m); s_cat(m, ": ", sizeof m);
    char n[16]; int k; unsigned v;
    v = got / 1048576; k = 0; { char t[12]; int tn = 0; do { t[tn++] = (char)('0' + v % 10); v /= 10; } while (v); while (tn) n[k++] = t[--tn]; } n[k] = 0;
    s_cat(m, n, sizeof m);
    if (total) {
        s_cat(m, " of ", sizeof m);
        v = total / 1048576; k = 0; { char t[12]; int tn = 0; do { t[tn++] = (char)('0' + v % 10); v /= 10; } while (v); while (tn) n[k++] = t[--tn]; } n[k] = 0;
        s_cat(m, n, sizeof m);
    }
    s_cat(m, " MB  (Esc cancels)", sizeof m);
    set_status(m); draw(); present();
    int key;
    while ((key = api->poll())) if (key == 27) return 1;
    return 0;
}
static void stream_download(const char *url)
{
    const char *b = url, *e = url;
    while (*e && *e != '?' && *e != '#') { if (*e == '/') b = e + 1; e++; }
    static char nm[64]; int i = 0; while (b + i < e && i < 63) { nm[i] = b[i]; i++; } nm[i] = 0;
    dl_name = nm;
    loading = 1; set_status("Starting the download..."); draw(); present();
    char saved[128];
    int r = browser_download_stream(url, saved, sizeof saved, dl_progress, 0);
    loading = 0;
    if (r < 0) set_status(browser_download_error(r));
    else { s_cpy(status, "Saved: ", sizeof status); s_cat(status, saved, sizeof status); s_cat(status, "  (File Explorer - Downloads)", sizeof status); }
    need_draw = 1;
}

static void navigate(const char *url, int push)
{
    if (browser_download_is_file(url) && !looks_like_pki(url)) { stream_download(url); return; }
    if (push) {
        if (hist_pos >= 0) hist_scroll[hist_pos] = scroll;
        hist_pos++;
        if (hist_pos >= HIST) {                       /* drop the oldest */
            for (int i = 1; i < HIST; i++) { s_cpy(hist_url[i - 1], hist_url[i], URLMAX); hist_scroll[i - 1] = hist_scroll[i]; }
            hist_pos = HIST - 1;
        }
        s_cpy(hist_url[hist_pos], url, URLMAX);
        hist_n = hist_pos + 1;
    }
    s_cpy(cur_url, url, URLMAX);
    fetch(url, 1);
}

static void go_typed(void)
{
    static char url[URLMAX];
    ntp_focus = 0;
    { int i = 0; while (addr[i] == ' ') i++; if (!addr[i]) { addr_focus = 0; return; } }
    typed_to_url(addr, url, sizeof url);
    navigate(url, 1);
    /* a bare domain that has no https: try plain http */
    if (has_prefix(url, "https://") && has_prefix(status, "Failed") && !has_prefix(addr, "https://")) {
        static char alt[URLMAX];
        s_cpy(alt, "http://", sizeof alt);
        s_cat(alt, url + 8, sizeof alt);
        s_cpy(hist_url[hist_pos], alt, URLMAX);
        s_cpy(cur_url, alt, URLMAX);
        fetch(alt, 1);
    }
    addr_focus = 0;
}

static void go_back(void)
{
    if (hist_pos <= 0) return;
    hist_scroll[hist_pos] = scroll;
    hist_pos--;
    s_cpy(cur_url, hist_url[hist_pos], URLMAX);
    int s = hist_scroll[hist_pos];
    fetch(cur_url, 1);
    scroll = s;
}
static void go_forward(void)
{
    if (hist_pos + 1 >= hist_n) return;
    hist_scroll[hist_pos] = scroll;
    hist_pos++;
    s_cpy(cur_url, hist_url[hist_pos], URLMAX);
    int s = hist_scroll[hist_pos];
    fetch(cur_url, 1);
    scroll = s;
}
static void reload(void) { if (cur_url[0]) { int s = scroll; fetch(cur_url, 0); scroll = s; } }

static void clamp_scroll(void);
static void sync_control_values(void)
{
    if (!page_dom) return;
    for (int i = 1; i <= nctrls; i++)
        if (ctrl_nodes[i] && ctrls[i - 1].type != 2)
            dom_attr_set(ctrl_nodes[i], "value", ctrls[i - 1].value);
}
static int service_navigation(void)
{
    char target[URLMAX], full[URLMAX];
    if (!browser_js_take_navigation(target, sizeof target)) return 0;
    resolve(cur_url, target, full, sizeof full);
    if (full[0]) navigate(full, 1);
    return 1;
}
static void service_js(void)
{
    if (!page_dom) return;
    browser_js_poll();
    if (service_navigation()) return;
    sync_control_values();
    if (browser_js_take_dirty()) {
        browser_js_run_scripts();
        if (service_navigation()) return;
        (void)browser_js_take_dirty();
        render_dom();
        clamp_scroll();
    }
}

/* ------------------------------------------------------------- drawing -- */

static int view_h(void) { return PH - TOOL_H - STAT_H; }
static int max_scroll(void) { int m = content_h - view_h(); return m > 0 ? m : 0; }
static void clamp_scroll(void) { if (scroll > max_scroll()) scroll = max_scroll(); if (scroll < 0) scroll = 0; }

static int isqrt_i(int v) { int r = 0; while ((r + 1) * (r + 1) <= v) r++; return r; }
/* filled rounded rectangle; r is clamped to half the smaller side */
static void rfill(int x, int y, int w, int h, int r, int c)
{
    if (w <= 0 || h <= 0) return;
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    for (int j = 0; j < h; j++) {
        int in = 0, d = -1;
        if (j < r) d = r - j; else if (j >= h - r) d = j - (h - r) + 1;
        if (d > 0) { int dy2 = (2 * d - 1) * (2 * d - 1); in = r - isqrt_i((4 * r * r - dy2) / 4); }
        fill(x + in, y + j, w - 2 * in, 1, c);
    }
}
static void rbox(int x, int y, int w, int h, int r, int fillc, int line)
{
    rfill(x, y, w, h, r, line);
    rfill(x + 1, y + 1, w - 2, h - 2, r > 1 ? r - 1 : 0, fillc);
}

/* little shapes for the toolbar buttons */
static void arrow(int x, int y, int dir, int c)           /* dir: -1 left, +1 right */
{
    fill(x + 6, y + 13, 16, 3, c);
    for (int k = 0; k < 7; k++) {
        int px = dir < 0 ? x + 6 + k : x + 22 - k;
        fill(px, y + 14 - k, 1, 2 * k + 1, c);
    }
}
static void reload_icon(int x, int y, int c)
{
    for (int j = -9; j <= 9; j++)
        for (int i = -9; i <= 9; i++) {
            int d = i * i + j * j;
            if (d >= 36 && d <= 90 && !(i > 0 && j < 0 && j > -5)) fill(x + 14 + i, y + 14 + j, 1, 1, c);
        }
    for (int k = 0; k < 5; k++) fill(x + 14 + 4 + k, y + 14 - 9 + k - 1, 1, 6 - k, c);   /* arrow head */
    fill(x + 20, y + 5, 6, 2, c);
}
static void lock_icon(int x, int y, int c)
{
    fill(x + 1, y + 6, 10, 8, c);
    fill(x + 3, y + 1, 2, 5, c); fill(x + 7, y + 1, 2, 5, c); fill(x + 3, y + 1, 6, 2, c);
}
static void home_icon(int x, int y, int c)
{
    for (int k = 0; k < 9; k++) {
        fill(x + 13 - k, y + 4 + k, 2 * k + 3, 1, c);
    }
    fill(x + 7, y + 13, 15, 11, c);
    fill(x + 12, y + 17, 5, 7, WHITE);
}
static void save_icon(int x, int y, int c)          /* download: arrow into a tray */
{
    fill(x + 13, y + 5, 3, 11, c);
    for (int k = 0; k < 6; k++) fill(x + 9 + k, y + 11 + k, 11 - 2 * k, 1, c);
    fill(x + 7, y + 20, 2, 4, c); fill(x + 20, y + 20, 2, 4, c); fill(x + 7, y + 23, 15, 2, c);
}
static void close_icon(int x, int y, int c)          /* 8x8 cross */
{
    for (int k = 0; k < 8; k++) { fill(x + k, y + k, 2, 1, c); fill(x + 7 - k, y + k, 2, 1, c); }
}
static void search_icon(int x, int y, int c)         /* magnifier, ~14x14 */
{
    for (int j = -5; j <= 5; j++) for (int i = -5; i <= 5; i++) {
        int d = i * i + j * j;
        if (d >= 14 && d <= 30) fill(x + 6 + i, y + 6 + j, 1, 1, c);
    }
    for (int k = 0; k < 5; k++) fill(x + 10 + k, y + 10 + k, 2, 2, c);
}

static int bx_back(void)  { return 8; }
static int bx_fwd(void)   { return 40; }
static int bx_reload(void){ return 72; }
static int bx_home(void)  { return 104; }
static int bx_save(void)  { return PW - 40; }
static int address_x(void){ return 142; }
static int address_w(void){ return PW - 48 - address_x(); }
#define BTN_Y (TAB_H + 8)
static int tab_w(void) { int w = (PW - 56) / (ntabs ? ntabs : 1); if (w > 230) w = 230; if (w < 64) w = 64; return w; }
static int tab_x(int i) { return 8 + i * tab_w(); }
static int save_enabled(void)
{
    if (media_mode || yt_mode) return 0;
    if (viewer_mode) return viewer.active && !viewer.saved;
    return has_prefix(cur_url, "http://") || has_prefix(cur_url, "https://");
}

static void button(int x, int what, int enabled)
{
    int hov = hover_what == what && enabled;
    if (hov) rfill(x, BTN_Y, 28, 28, 14, C_ICONH);
    int c = enabled ? C_ICON : GREY(16);
    if (what == 1) arrow(x, BTN_Y, -1, c);
    else if (what == 2) arrow(x, BTN_Y, 1, c);
    else if (what == 3) reload_icon(x, BTN_Y, loading ? GREY(14) : c);
    else if (what == 9) save_icon(x, BTN_Y, c);
    else home_icon(x, BTN_Y, c);
    if (what == 6 && hov) fill(x + 12, BTN_Y + 17, 5, 7, C_ICONH);
}

/* ---- the New Tab page: logo, search box, shortcut tiles ---- */
#define NTP_TILES 8
static const struct { const char *label, *url; char letter; u8 col; } ntp_tiles[NTP_TILES] = {
    { "Wikipedia",   "https://en.wikipedia.org/wiki/Main_Page", 'W', GREY(6) },
    { "DuckDuckGo",  "https://html.duckduckgo.com/html",       'D', HRED(5) },
    { "Hacker News", "https://news.ycombinator.com/",          'Y', HYEL(5) },
    { "NPR News",    "https://text.npr.org/",                  'N', HBLUE(5) },
    { "YouTube",     "https://www.youtube.com/",               0x8E, HRED(6) },
    { "First site",  "http://info.cern.ch/",                   'C', HBLUE(4) },
    { "example.com", "https://example.com/",                   'E', HGREEN(4) },
    { "About",       "about:picoos",                           'P', GREY(10) },
};
typedef struct { int hero_y, hero_h, logo_y, box_x, box_y, box_w, box_h, tiles_y, cols, tile_w, tile_h, tiles_x; } ntp_geo_t;
static void ntp_geom(ntp_geo_t *g)
{
    int vh = PH - TOOL_H - STAT_H;
    g->hero_y = TOOL_H;
    g->hero_h = vh * 38 / 100;
    if (g->hero_h < 150) g->hero_h = 150;
    if (g->hero_h > 250) g->hero_h = 250;
    g->logo_y = g->hero_y + (g->hero_h - 26 - 52 - 26) / 2;
    if (g->logo_y < g->hero_y + 10) g->logo_y = g->hero_y + 10;
    g->box_h = 52;
    g->box_w = PW - 48 < 640 ? PW - 48 : 640;
    g->box_x = (PW - g->box_w) / 2;
    g->box_y = g->hero_y + g->hero_h - g->box_h / 2;
    g->tile_w = 120; g->tile_h = 116;
    g->cols = (PW - 32) / g->tile_w >= NTP_TILES ? NTP_TILES : 4;
    if ((PW - 32) / g->tile_w < 4) g->cols = (PW - 32) / g->tile_w > 0 ? (PW - 32) / g->tile_w : 1;
    g->tiles_x = (PW - g->cols * g->tile_w) / 2;
    g->tiles_y = g->box_y + g->box_h + 52;
}
static void ntp_tile_rect(const ntp_geo_t *g, int i, int *x, int *y)
{
    *x = g->tiles_x + (i % g->cols) * g->tile_w;
    *y = g->tiles_y + (i / g->cols) * g->tile_h;
}
/* the PicoOS Web mark: a five-pointed star (even-odd fill, size ~2r) */
static void ntp_star(int cx, int cy, int r, int c)
{
    static const short v[20] = {    /* unit star, x1000: outer/inner alternating */
        0, -1000, 247, -340, 951, -309, 400, 130, 588, 809,
        0, 420, -588, 809, -400, 130, -951, -309, -247, -340 };
    for (int y = -r; y <= r; y++) for (int x = -r; x <= r; x++) {
        int px = x * 1000 / r, py = y * 1000 / r, in = 0;
        for (int i = 0, j = 9; i < 10; j = i++) {
            int xi = v[2 * i], yi = v[2 * i + 1], xj = v[2 * j], yj = v[2 * j + 1];
            if ((yi > py) != (yj > py) && px < xi + (xj - xi) * (py - yi) / (yj - yi)) in = !in;
        }
        if (in) fill(cx + x, cy + y, 1, 1, c);
    }
}
static int ntp_drawn_min = -1;
static void draw_ntp(void)
{
    ntp_geo_t g; ntp_geom(&g);
    int bottom = PH - STAT_H;
    fill(0, TOOL_H, PW, bottom - TOOL_H, GREY(22));
    /* hero band: deep blue, ordered-dithered vertical gradient */
    for (int y = 0; y < g.hero_h; y++) {
        int t = y * 3 * 4 / g.hero_h;              /* 0..11: 3 shades x 4 dither steps */
        int base = t / 4, frac = t % 4;
        u32 *row = fb + (g.hero_y + y) * PW;
        (void)base; (void)frac;
        /* a smooth true-colour gradient: no dithering needed any more */
        u32 a = blook[HBLUE(1)], b = blook[HBLUE(4)];
        int k = y * 256 / (g.hero_h > 1 ? g.hero_h - 1 : 1);
        u32 c = ((((a >> 16) & 255) * (256 - k) + ((b >> 16) & 255) * k) >> 8 << 16) |
                ((((a >> 8) & 255) * (256 - k) + ((b >> 8) & 255) * k) >> 8 << 8) |
                (((a & 255) * (256 - k) + (b & 255) * k) >> 8);
        for (int x = 0; x < PW; x++) row[x] = c;
    }
    fill(0, g.hero_y + g.hero_h, PW, 1, HBLUE(3));
    /* clock and greeting */
    int hh = 0, mi = 0, se = 0, yy = 2026, mo = 1, dd = 1;
    if (api->clock) api->clock(&hh, &mi, &se, &yy, &mo, &dd);
    else if (api->rtc) api->rtc(&hh, &mi, &se);
    ntp_drawn_min = mi;
    {
        char clk[6]; clk[0] = (char)('0' + hh / 10); clk[1] = (char)('0' + hh % 10); clk[2] = ':';
        clk[3] = (char)('0' + mi / 10); clk[4] = (char)('0' + mi % 10); clk[5] = 0;
        if (PW >= 520) text(PW - 24 - 5 * 16, g.hero_y + 16, clk, 5, 2, WHITE, 1);
    }
    /* logo: gold star + white wordmark */
    {
        const char *wm = "PicoOS"; int wl = 6, sc = PW >= 480 ? 3 : 2;
        int ww = wl * 8 * sc, sr = 8 * sc + 2;
        int total = 2 * sr + 16 + ww + 10 + 3 * 16;
        int x0 = (PW - total) / 2, ly = g.logo_y;
        ntp_star(x0 + sr, ly + 8 * sc, sr + 2, HBLUE(0));        /* soft outline */
        ntp_star(x0 + sr, ly + 8 * sc, sr, HYEL(7));
        int tx = x0 + 2 * sr + 16;
        text(tx, ly, wm, wl, sc, WHITE, 1);
        text(tx + ww + 10, ly + 16 * sc - 30, "Web", 3, 2, HGREY(6), 0);
        static const char *wd[7] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
        static const char *mn[12] = { "January", "February", "March", "April", "May", "June", "July",
                                      "August", "September", "October", "November", "December" };
        static const int tt[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
        int y2 = mo < 3 ? yy - 1 : yy;
        int w = (y2 + y2 / 4 - y2 / 100 + y2 / 400 + tt[(mo + 11) % 12] + dd) % 7;
        char gl[96]; gl[0] = 0;
        s_cat(gl, hh < 12 ? "Good morning" : hh < 18 ? "Good afternoon" : "Good evening", sizeof gl);
        if (mo >= 1 && mo <= 12) {
            char dn[8]; app_itoa(dd, dn);
            s_cat(gl, "  \x81  ", sizeof gl); s_cat(gl, wd[w < 0 ? 0 : w], sizeof gl); s_cat(gl, ", ", sizeof gl);
            s_cat(gl, dn, sizeof gl); s_cat(gl, " ", sizeof gl); s_cat(gl, mn[mo - 1], sizeof gl);
        }
        int n = s_len(gl), maxc = (PW - 16) / 8; if (n > maxc) n = maxc;
        text((PW - n * 8) / 2, ly + 16 * sc + 14, gl, n, 1, HGREY(6), 0);
    }
    /* search box: a white pill straddling the hero edge, with an accent button */
    int focus = ntp_focus && addr_focus, hov = hover_what == 60;
    rfill(g.box_x + 1, g.box_y + 3, g.box_w, g.box_h, g.box_h / 2, (focus || hov) ? GREY(15) : GREY(18));  /* shadow */
    rbox(g.box_x, g.box_y, g.box_w, g.box_h, g.box_h / 2, WHITE, focus ? HBLUE(6) : GREY(20));
    {
        int bs = g.box_h - 12, bxx = g.box_x + g.box_w - bs - 6;
        rfill(bxx, g.box_y + 6, bs, bs, bs / 2, hov || focus ? HBLUE(6) : HBLUE(5));
        search_icon(bxx + bs / 2 - 7, g.box_y + 6 + bs / 2 - 7, WHITE);
        int tx = g.box_x + 26, maxc = (bxx - 12 - tx) / 8, ty = g.box_y + (g.box_h - 16) / 2;
        if (focus && addr[0]) {
            int l = s_len(addr), start = l > maxc ? l - maxc : 0;
            text(tx, ty, addr + start, l - start, 1, C_TEXT, 0);
            if (((api->ms() / 500) & 1) == 0) fill(tx + (l - start) * 8, ty - 2, 2, 20, C_TEXT);
        } else {
            const char *ph = "Search with DuckDuckGo or type a web address";
            int n = s_len(ph); if (n > maxc) n = maxc;
            if (n > 0) text(tx, ty, ph, n, 1, GREY(11), 0);
            if (focus && ((api->ms() / 500) & 1) == 0) fill(tx, ty - 2, 2, 20, C_TEXT);
        }
    }
    /* shortcut cards */
    if (g.tiles_y - 26 + 16 < bottom) text(g.tiles_x + 8, g.tiles_y - 26, "Shortcuts", 9, 1, GREY(9), 1);
    for (int i = 0; i < NTP_TILES; i++) {
        int x, y; ntp_tile_rect(&g, i, &x, &y);
        if (y + g.tile_h > bottom) break;
        int on = hover_what == 50 + i;
        int kx = x + 6, kw = g.tile_w - 12, kh = g.tile_h - 12;
        rfill(kx, y + 2, kw, kh, 14, on ? GREY(17) : GREY(20));            /* shadow */
        rbox(kx, y, kw, kh, 14, WHITE, on ? HBLUE(6) : GREY(20));
        int cx = x + g.tile_w / 2;
        rfill(cx - 23, y + 14, 46, 46, 13, ntp_tiles[i].col);
        char l1 = ntp_tiles[i].letter;
        text(cx - 8, y + 21, &l1, 1, 2, WHITE, 1);
        int n = s_len(ntp_tiles[i].label); if (n > 13) n = 13;
        text(cx - n * 4, y + 74, ntp_tiles[i].label, n, 1, on ? HBLUE(4) : C_TEXT, on);
    }
    {
        const char *hint = "Ctrl+T new tab   Ctrl+W close tab   Tab next tab   Ctrl+L address bar";
        int n = s_len(hint), maxc = (PW - 16) / 8; if (n > maxc) n = maxc;
        int y = PH - STAT_H - 26;
        if (y > g.tiles_y + ((NTP_TILES + g.cols - 1) / g.cols) * g.tile_h)
            text((PW - n * 8) / 2, y, hint, n, 1, GREY(13), 0);
    }
}

/* ---- the tab strip ---- */
static const char *tab_label(int i)
{
    if (i == cur_tab) {
        if (loading) return "Loading...";
        if (ntp_mode) return "New Tab";
        if (title[0]) return title;
        return cur_url[0] ? cur_url : "New Tab";
    }
    return tabs[i].title[0] ? tabs[i].title : (tabs[i].url[0] ? tabs[i].url : "New Tab");
}
static void draw_tabs(void)
{
    fill(0, 0, PW, TAB_H, C_STRIP);
    int tw = tab_w();
    for (int i = 0; i < ntabs; i++) {
        int x = tab_x(i), act = i == cur_tab, hov = hover_what == 20 + i || hover_what == 30 + i;
        if (act) {
            rfill(x, 6, tw, TAB_H - 6 + 8, 8, WHITE);           /* runs into the toolbar */
            fill(x - 6, TAB_H - 6, 6, 6, WHITE); fill(x + tw, TAB_H - 6, 6, 6, WHITE);
            rfill(x - 12, TAB_H - 12, 12, 12, 6, C_STRIP); rfill(x + tw, TAB_H - 12, 12, 12, 6, C_STRIP);
            fill(x - 6, TAB_H - 12, 6, 6, C_STRIP); fill(x + tw, TAB_H - 12, 6, 6, C_STRIP);
        } else {
            if (hov) rfill(x + 2, 8, tw - 4, TAB_H - 12, 8, GREY(21));
            if (i + 1 != cur_tab && i + 1 < ntabs && !hov) fill(x + tw - 1, 13, 1, 16, C_SEPAR);
        }
        /* favicon dot: secure/blue, page/grey, new tab/outline */
        int fx = x + 12, fy = 13;
        int fav = act ? (ntp_mode ? GREY(14) : (page_secure ? HBLUE(6) : GREY(10))) :
                        (has_prefix(tabs[i].url, "https://") ? HBLUE(6) : GREY(10));
        rfill(fx, fy, 14, 14, 7, fav);
        int maxc = (tw - 58) / 8, n = s_len(tab_label(i));
        if (n > maxc) n = maxc > 0 ? maxc : 0;
        text(x + 32, 12, tab_label(i), n, 1, act ? C_TEXT : GREY(5), 0);
        if (act || hov || tw >= 120) {
            int cx = x + tw - 24, chov = hover_what == 30 + i;
            if (chov) rfill(cx, 11, 18, 18, 9, act ? GREY(20) : GREY(19));
            close_icon(cx + 5, 16, act || chov ? C_ICON : GREY(10));
        }
    }
    int px = tab_x(ntabs) + 6;
    if (ntabs < MAXTAB) {
        if (hover_what == 40) rfill(px, 9, 26, 24, 12, GREY(21));
        fill(px + 7, 20, 12, 2, C_ICON); fill(px + 12, 15, 2, 12, C_ICON);
    }
}

static void time_text(char *out, unsigned ms)
{
    unsigned seconds = ms / 1000, minutes = seconds / 60; seconds %= 60;
    out[0] = (char)('0' + (minutes / 10) % 10); out[1] = (char)('0' + minutes % 10); out[2] = ':';
    out[3] = (char)('0' + seconds / 10); out[4] = (char)('0' + seconds % 10); out[5] = 0;
}

/* the seek bar of the plain player / full-screen YouTube bar */
static int media_bar_w(void) { int pw = PW - 284; return pw < 40 ? 40 : pw; }
static void media_bar_click(void)
{
    if (!media) return;
    unsigned d = browser_media_duration(media);
    int x = mx - 152, w = media_bar_w();
    if (x < 0) x = 0;
    if (x > w) x = w;
    media_seek_to((unsigned)((unsigned long long)d * (unsigned)x / (unsigned)w));
}

static void draw_media_page(void)
{
    int ch = view_h() - MEDIA_CTRL_H;
    if (ch < 1) ch = 1;
    if (media) browser_media_render(media, fb, PW, 0, TOOL_H, PW, ch);
    else fill(0, TOOL_H, PW, ch, 0);
    media_draw_stats(0, TOOL_H, PW, ch);
    int y = TOOL_H + ch;
    fill(0, y, PW, MEDIA_CTRL_H, C_BAR);
    fill(8, y + 5, 72, 25, hover_what == 7 ? HBLUE(5) : HBLUE(6));
    text(media_paused ? 26 : 20, y + 10, media_paused ? "Play" : "Pause", media_paused ? 4 : 5, 1, WHITE, 1);
    fill(88, y + 5, 56, 25, hover_what == 8 ? HRED(4) : HRED(5));
    text(98, y + 10, "Stop", 4, 1, WHITE, 1);
    int px = 152, pw = media_bar_w();
    fill(px, y + 12, pw, 10, hover_what == 130 ? HGREY(6) : HGREY(5));
    unsigned duration = media ? browser_media_duration(media) : 0;
    unsigned position = media ? browser_media_position(media, api->ms()) : 0;
    int done = duration ? (int)((unsigned long long)pw * position / duration) : 0;
    if (done > pw) done = pw;
    int buf = done + media_buffer_px(pw, duration);
    if (buf > pw) buf = pw;
    if (buf > done) fill(px + done, y + 12, buf - done, 10, HGREY(3));
    fill(px, y + 12, done, 10, HBLUE(4));
    char a[6], b[6], line[20]; time_text(a, position); time_text(b, duration);
    line[0] = 0; s_cat(line, a, sizeof line); s_cat(line, " / ", sizeof line); s_cat(line, b, sizeof line);
    text(PW - 116, y + 9, line, 13, 1, C_TEXT, 0);
}

/* Text helpers for the stats overlay (no printf in the freestanding libc). */
static void st_num(char *b, int max, unsigned v)
{
    char n[16]; app_itoa((int)v, n); s_cat(b, n, max);
}
static void st_dec1(char *b, int max, unsigned tenths)
{
    st_num(b, max, tenths / 10); s_cat(b, ".", max); st_num(b, max, tenths % 10);
}

/* "Stats for nerds": toggled with I while a video plays. */
static void media_draw_stats(int x, int y, int w, int h)
{
    if (!media_stats_on || !media) return;
    browser_media_stats_t st; browser_media_stats(media, &st);
    char l[8][64]; int n = 0;
    for (int i = 0; i < 8; i++) l[i][0] = 0;
    int dw = w, dh = st.width ? w * st.height / st.width : h;
    if (dh > h) { dh = h; dw = st.height ? h * st.width / st.height : w; }
    s_cat(l[n], "Video     ", 64); st_num(l[n], 64, (unsigned)st.width); s_cat(l[n], "x", 64);
    st_num(l[n], 64, (unsigned)st.height); s_cat(l[n], " -> ", 64); st_num(l[n], 64, (unsigned)dw);
    s_cat(l[n], "x", 64); st_num(l[n], 64, (unsigned)dh); s_cat(l[n], " H.264", 64); n++;
    s_cat(l[n], "Frames    ", 64); st_dec1(l[n], 64, mst_fps10); s_cat(l[n], " fps, ", 64);
    st_num(l[n], 64, st.presented); s_cat(l[n], " shown, ", 64);
    st_num(l[n], 64, st.dropped); s_cat(l[n], " dropped", 64); n++;
    s_cat(l[n], "Decoded   ", 64); st_num(l[n], 64, st.queued); s_cat(l[n], " frames queued, ", 64);
    st_num(l[n], 64, st.seeks); s_cat(l[n], " catch-ups", 64); n++;
    unsigned ahead = browser_range_ahead(&media_net);
    unsigned dur = browser_media_duration(media);
    s_cat(l[n], "Buffer    ", 64);
    if (dur && media_net.size) {
        unsigned long long tenths = (unsigned long long)ahead * dur / media_net.size / 100;
        st_dec1(l[n], 64, (unsigned)tenths); s_cat(l[n], " s ahead (", 64);
    } else s_cat(l[n], "(", 64);
    st_dec1(l[n], 64, (unsigned)((unsigned long long)ahead * 10 / (1024 * 1024)));
    s_cat(l[n], " MB)", 64); n++;
    s_cat(l[n], "Network   ", 64); st_num(l[n], 64, mst_kbps); s_cat(l[n], " KB/s, ", 64);
    st_num(l[n], 64, (unsigned)media_net.njobs); s_cat(l[n], "/", 64); st_num(l[n], 64, MEDIA_RANGE_JOBS);
    s_cat(l[n], " jobs, ", 64); st_num(l[n], 64, media_net.retries); s_cat(l[n], " retries", 64); n++;
    s_cat(l[n], "Cache     ", 64); st_num(l[n], 64, (unsigned)media_net.nslots); s_cat(l[n], " x ", 64);
    st_num(l[n], 64, media_net.chunk_size / 1024); s_cat(l[n], " KB, read-ahead ", 64);
    st_num(l[n], 64, (unsigned)media_net.prefetch); s_cat(l[n], " chunks", 64); n++;
    s_cat(l[n], "Stalls    ", 64); st_num(l[n], 64, st.buffer_events);
    s_cat(l[n], st.buffering ? "  (buffering now)" : "", 64); n++;
    s_cat(l[n], "Audio     ", 64);
    if (st.audio) { st_dec1(l[n], 64, st.audio_ms / 100); s_cat(l[n], " s PCM ready", 64); }
    else s_cat(l[n], "no PCM device", 64);
    n++;
    int bw = 0;
    for (int i = 0; i < n; i++) { int t = s_len(l[i]) * 8; if (t > bw) bw = t; }
    bw += 20;
    int bh = 26 + n * 17;
    if (bw > w - 16) bw = w - 16;
    if (bh > h - 16) return;
    int bx = x + 8, by = y + 8;
    clip_all();
    rfill(bx, by, bw, bh, 6, GREY(2));
    text(bx + 10, by + 6, "Stats for nerds   (I to close)", 30 * 8 < bw - 20 ? 30 : (bw - 20) / 8, 1, WHITE, 1);
    for (int i = 0; i < n; i++) {
        int c = s_len(l[i]), maxc = (bw - 20) / 8; if (c > maxc) c = maxc;
        text(bx + 10, by + 24 + i * 17, l[i], c, 1, GREY(20), 0);
    }
}

/* While a video plays only the video and its control bar change.  Repaint
 * and blit just that rectangle instead of the whole browser window, which
 * at 1920x1080 is several times cheaper. */
static void media_redraw_partial(void)
{
    clip_all();
    if (yt_mode == 2 && !yt_full) {
        yt_watch_t w; yt_watch_geom(&w);
        if (media) browser_media_render(media, fb, PW, w.lx, w.vy, w.lw, w.vh);
        else fill(w.lx, w.vy, w.lw, w.vh, 0);
        if (media && media_paused) {
            int cxm = w.lx + w.lw / 2, cym = w.vy + w.vh / 2;
            rfill(cxm - 34, cym - 24, 68, 48, 12, HRED(6));
            yt_play_mark(cxm - 8, cym - 12, 24, WHITE);
        }
        media_draw_stats(w.lx, w.vy, w.lw, w.vh);
        /* the scrub knob may stick out 5 px on either side of the bar */
        fill(w.lx - 6, w.cy, 6, 8, WHITE); fill(w.lx + w.lw, w.cy, 6, 8, WHITE);
        yt_draw_controls(&w);
        api->blit_rect32(fb, PW, PH, w.lx - 6, w.vy, w.lw + 12, w.vh + YT_CTRL_H);
    } else if (yt_mode == 2 || (media_mode && !yt_mode)) {
        draw_media_page();
        api->blit_rect32(fb, PW, PH, 0, TOOL_H, PW, view_h());
    } else { draw(); present(); }
}

#define VIEWER_CTRL_H 40
static void draw_viewer_page(void)
{
    int ch = view_h() - VIEWER_CTRL_H; if (ch < 1) ch = 1;
    browser_viewer_render(&viewer, fb, PW, 0, TOOL_H, PW, ch);
    int y = TOOL_H + ch;
    fill(0, y, PW, VIEWER_CTRL_H, C_BAR);
    fill(8, y + 6, 110, 27, viewer.saved ? HGREY(5) : hover_what == 10 ? HBLUE(5) : HBLUE(6));
    text(21, y + 12, viewer.saved ? "Saved" : "Save image", viewer.saved ? 5 : 10, 1, WHITE, 1);
    fill(126, y + 6, 132, 27, hover_what == 11 ? HGREEN(4) : HGREEN(5));
    text(137, y + 12, "Set wallpaper", 13, 1, WHITE, 1);
    int room = (PW - 278) / 8, n = s_len(viewer.name); if (n > room) n = room;
    if (n > 0) text(270, y + 12, viewer.name, n, 1, C_TEXT, 0);
}

static void draw(void)
{
    clip_all();
    fill(0, 0, PW, PH, WHITE);

    /* ---- page ---- */
    cx0 = 0; cy0 = TOOL_H; cx1 = PW - SB_W; cy1 = PH - STAT_H;
    fill(0, TOOL_H, PW - SB_W, view_h(), page_bg);
    int top = TOOL_H - scroll;

    /* Viewer/media controls occupy the full surface, not the HTML page clip.
     * Reset here and again before chrome so their toolbar/status cannot be
     * clipped away after a successful image or video navigation. */
    if (viewer_mode || media_mode || ntp_mode || yt_mode) clip_all();
    if (yt_mode) {
        yt_draw();
    } else if (ntp_mode) {
        draw_ntp();
    } else if (viewer_mode) {
        draw_viewer_page();
    } else if (media_mode) {
        draw_media_page();
    } else {
    /* Outer boxes are appended after their children. Reverse order paints
     * the outer background first and nested cards on top of it. */
    for (int i = nitems - 1; i >= 0; i--) {
        item_t *it = &items[i];
        if (!(it->flags & F_BOX)) continue;
        int y = it->y + top;
        if (y + it->h < cy0 || y > cy1) continue;
        if (it->flags & F_BGCOL) fill(it->x, y, it->w, it->h, it->bg);
        if (it->flags & F_BORDER) frame(it->x, y, it->w, it->h, it->fg);
    }

    for (int i = 0; i < nitems; i++) {
        item_t *it = &items[i];
        if (it->flags & F_BOX) continue;
        int y = it->y + top;
        int h = it->h;
        if (y + h < cy0) continue;
        if (y > cy1) { if (!layout_unordered && it->y > scroll + view_h() + 200) break; continue; }
        if (it->flags & F_RULE) { fill(it->x, y, it->w, 1, HGREY(5)); fill(it->x, y + 1, it->w, 1, HGREY(7)); continue; }
        if (it->flags & F_BULLET) { fill(it->x, y, 5, 5, C_TEXT); continue; }
        if (it->flags & F_IMAGE) {
            web_image_t *im = it->image > 0 && it->image <= web_image_count ? &web_images[it->image - 1] : NULL;
            if (im && im->state == 1 && im->pixels) {
                int x0 = it->x > cx0 ? it->x : cx0, x1 = it->x + it->w;
                int y0 = y > cy0 ? y : cy0, y1 = y + it->h;
                if (x1 > cx1) x1 = cx1; if (y1 > cy1) y1 = cy1;
                for (int py = y0; py < y1; py++)
                    for (int px = x0; px < x1; px++)
                        fb[py * PW + px] = im->pixels[(py - y) * im->w + px - it->x];
            } else {
                fill(it->x, y, it->w, it->h, HGREY(7));
                int shown = it->len, room = (it->w - 8) / 8;
                if (shown > room) shown = room;
                if (shown > 0 && it->h >= 24) text(it->x + 4, y + 5, pool + it->off, shown, 1, C_MUTED, 0);
            }
            frame(it->x, y, it->w, it->h,
                  it->link && hover_link == it->link ? HBLUE(4) : C_EDGE);
            continue;
        }
        if (it->flags & (F_INPUT | F_BUTTON)) {
            int id = it->link;
            if (id <= 0 || id > nctrls) continue;
            ctrl_t *c = &ctrls[id - 1];
            int is_button = (it->flags & F_BUTTON) != 0;
            int bg = (it->flags & F_BGCOL) ? it->bg : is_button ? (hover_ctrl == id ? HBLUE(5) : HBLUE(6)) : WHITE;
            int fg = (it->flags & F_COLOR) ? it->fg : is_button ? WHITE : C_TEXT;
            fill(it->x, y, it->w, 28, bg);
            frame(it->x, y, it->w, 28, !is_button && input_focus == id ? HBLUE(7) : is_button ? HBLUE(3) : C_EDGE);
            if (is_button) {
                int n = it->len, tx = it->x + 12;
                if (n * 8 < it->w - 16) tx = it->x + (it->w - n * 8) / 2;
                text(tx, y + 6, pool + it->off, n, 1, fg, 1);
            } else {
                int maxc = (it->w - 16) / 8, n = s_len(c->value), start = 0;
                if (input_focus == id && n > maxc) start = n - maxc;
                int shown = n - start; if (shown > maxc) shown = maxc;
                text(it->x + 8, y + 6, c->value + start, shown, 1, fg, 0);
                if (input_focus == id && ((api->ms() / 500) & 1) == 0)
                    fill(it->x + 8 + shown * 8, y + 5, 2, 18, fg);
            }
            continue;
        }
        if (it->flags & F_BGCOL) fill(it->x - 2, y - 1, it->w + 4, h + 2, it->bg);
        int c = C_TEXT;
        if (it->flags & F_CODE) c = C_CODE;
        if (it->flags & F_ITAL) c = HGREY(3);
        if (it->flags & F_HEAD) c = C_HEAD;
        if (it->flags & F_MUTED) c = C_MUTED;
        if (it->flags & F_LINK) c = (hover_link && it->link == hover_link) ? HBLUE(4) : C_LINK;
        if (it->flags & F_COLOR) c = it->fg;
        text(it->x, y, pool + it->off, it->len, it->scale, c, (it->flags & F_BOLD) != 0);
        if (it->flags & F_LINK) {
            int uw = it->w;
            if (i + 1 < nitems && items[i + 1].link == it->link && items[i + 1].y == it->y && (items[i + 1].flags & F_LINK))
                uw = items[i + 1].x - it->x;                    /* carry the line over the space */
            fill(it->x, y + h - 2, uw, it->scale > 1 ? 2 : 1, c);
        }
    }

    /* ---- scrollbar ---- */
    clip_all();
    {
        int tx = PW - SB_W, ty = TOOL_H, th = view_h();
        fill(tx, ty, SB_W, th, HGREY(7));
        fill(tx, ty, 1, th, HGREY(6));
        int ms = max_scroll();
        if (ms > 0) {
            int bh = th * view_h() / content_h; if (bh < 24) bh = 24;
            int by = ty + (th - bh) * scroll / ms;
            fill(tx + 2, by, SB_W - 4, bh, dragging ? HGREY(3) : HGREY(4));
        }
    }
    }

    clip_all();
    /* ---- tab strip and toolbar ---- */
    draw_tabs();
    fill(0, TAB_H, PW, BAR_H, WHITE);
    fill(0, TOOL_H - 1, PW, 1, C_SEPAR);
    button(bx_back(), 1, hist_pos > 0);
    button(bx_fwd(), 2, hist_pos + 1 < hist_n);
    button(bx_reload(), 3, 1);
    button(bx_home(), 6, 1);
    button(bx_save(), 9, save_enabled());

    int fx = address_x(), fw = address_w(), fy = TAB_H + 6, fh = 32;
    int omni_focus = addr_focus && !ntp_focus;
    if (omni_focus) rbox(fx, fy, fw, fh, 16, WHITE, HBLUE(6));
    else rfill(fx, fy, fw, fh, 16, hover_what == 12 ? GREY(21) : C_OMNI);
    if (omni_focus) rbox(fx + 1, fy + 1, fw - 2, fh - 2, 15, WHITE, HBLUE(6));
    {
        int tx = fx + 16;
        if (page_secure && !omni_focus && cur_url[0] && !ntp_mode) { lock_icon(fx + 14, fy + 9, GREY(8)); tx = fx + 34; }
        else if (!omni_focus && (ntp_mode || !cur_url[0])) { search_icon(fx + 12, fy + 9, GREY(10)); tx = fx + 34; }
        int maxc = (fw - (tx - fx) - 16) / 8;
        int l = s_len(addr);
        if (!l && !omni_focus) {
            const char *ph = "Search DuckDuckGo or type a URL";
            int n = s_len(ph); if (n > maxc) n = maxc;
            text(tx, fy + 8, ph, n, 1, GREY(11), 0);
        } else {
            int start = l > maxc ? l - maxc : 0;                  /* show the end while typing */
            if (!omni_focus) start = 0;
            int shown = l - start; if (shown > maxc) shown = maxc;
            if (!omni_focus && !ntp_mode) {
                /* Chrome style: dim the scheme, keep the host and path readable */
                int skip = has_prefix(addr, "https://") ? 8 : has_prefix(addr, "http://") ? 7 : 0;
                if (skip > shown) skip = shown;
                const char *s2 = addr + skip; int n2 = shown - skip;
                int h = 0; while (h < n2 && s2[h] != '/') h++;
                text(tx, fy + 8, s2, h, 1, C_TEXT, 0);
                if (n2 > h) text(tx + h * 8, fy + 8, s2 + h, n2 - h, 1, GREY(10), 0);
            } else {
                if (addr_sel && l) fill(tx - 1, fy + 7, shown * 8 + 2, 18, HBLUE(7));
                text(tx, fy + 8, addr + start, shown, 1, addr_sel ? WHITE : C_TEXT, 0);
                if (!addr_sel && ((api->ms() / 500) & 1) == 0) fill(tx + shown * 8, fy + 7, 2, 18, C_TEXT);
            }
        }
    }

    /* ---- status bar ---- */
    fill(0, PH - STAT_H, PW, STAT_H, C_OMNI);
    fill(0, PH - STAT_H, PW, 1, C_SEPAR);
    {
        char b[URLMAX];
        if (toast_until && (int)(api->ms() - toast_until) < 0) {
            s_cpy(b, status, sizeof b);
        } else if (hover_link && hover_link <= nlinks) {
            char full[URLMAX];
            resolve(cur_url, pool + link_off[hover_link], full, sizeof full);
            s_cpy(b, full[0] ? full : pool + link_off[hover_link], sizeof b);
        } else if (hover_what == 5) {
            s_cpy(b, "Encrypted connection. The server's identity is NOT verified.", sizeof b);
        } else if (loading) s_cpy(b, status, sizeof b);
        else if (title[0]) { s_cpy(b, title, sizeof b); s_cat(b, "   |   ", sizeof b); s_cat(b, status, sizeof b); }
        else s_cpy(b, status, sizeof b);
        int maxc = (PW - 16) / 8;
        int l = s_len(b); if (l > maxc) l = maxc;
        text(8, PH - STAT_H + 3, b, l, 1, GREY(8), 0);
    }
}

static void present(void) { api->blit_rect32(fb, PW, PH, 0, 0, PW, PH); }

/* ------------------------------------------------------------ the input -- */

static int in_rect(int x, int y, int w, int h) { return mx >= x && my >= y && mx < x + w && my < y + h; }

static int link_at(int px, int py)
{
    if (py < TOOL_H || py >= PH - STAT_H || px >= PW - SB_W) return 0;
    int yy = py - TOOL_H + scroll;
    for (int i = 0; i < nitems; i++) {
        item_t *it = &items[i];
        if (!it->link || !(it->flags & F_LINK)) continue;
        int hh = (it->flags & F_IMAGE) ? it->h : 16 * it->scale;
        if (px >= it->x && px < it->x + it->w && yy >= it->y && yy < it->y + hh) return it->link;
        if (!layout_unordered && it->y > yy + 40) break;
    }
    return 0;
}

static int control_at(int px, int py)
{
    if (py < TOOL_H || py >= PH - STAT_H || px >= PW - SB_W) return 0;
    int yy = py - TOOL_H + scroll;
    for (int i = 0; i < nitems; i++) {
        item_t *it = &items[i];
        if (!(it->flags & (F_INPUT | F_BUTTON))) continue;
        if (px >= it->x && px < it->x + it->w && yy >= it->y && yy < it->y + 28) return it->link;
        if (!layout_unordered && it->y > yy + 40) break;
    }
    return 0;
}

static void click_link(int id)
{
    if (id <= 0 || id > nlinks) return;
    const char *href = pool + link_off[id];
    if (link_nodes[id] && !browser_js_event(link_nodes[id], "click")) {
        need_draw = 1;
        return;
    }
    if (has_prefix(href, "javascript:")) {
        browser_js_eval(href + 11);
        need_draw = 1;
        return;
    }
    if (href[0] == '#') {
        int found = 0;
        for (int i = 0; i < anchor_count; i++) if (str_eq(anchor_name[i], href + 1)) {
            scroll = anchor_y[i]; clamp_scroll(); found = 1; break;
        }
        set_status(found ? "Jumped to the section in this page" : "This section anchor was not found");
        need_draw = 1;
        return;
    }
    if (has_prefix(href, "pki:")) {
        const char *name = href + 4;
        pki_info_t info;
        if (!api->pki_open || api->pki_open(name, &info) < 0) {
            set_status("The downloaded package could not be opened");
        } else if (!api->win_launch || !api->win_launch("installer.pico")) {
            if (api->pki_close) api->pki_close();
            set_status("Open Files and double-click the .pki package instead");
        } else {
            set_status("Installer requested - nothing installed yet");
        }
        need_draw = 1;
        return;
    }
    char full[URLMAX];
    resolve(cur_url, href, full, sizeof full);
    if (full[0]) navigate(full, 1);
}

static void submit_form(int id)
{
    if (id <= 0 || id > nctrls) return;
    ctrl_t *c = &ctrls[id - 1];
    int form = c->form;
    if (form <= 0 || form > nforms) return;
    if (form_nodes[form] && !browser_js_event(form_nodes[form], "submit")) {
        need_draw = 1;
        return;
    }
    if (!forms[form - 1].method_get) {
        set_status("POST forms are not supported yet; nothing was sent.");
        input_focus = 0; need_draw = 1;
        return;
    }

    char full[URLMAX];
    if (forms[form - 1].action[0]) resolve(cur_url, forms[form - 1].action, full, sizeof full);
    else s_cpy(full, cur_url, sizeof full);
    if (!full[0]) return;
    for (int i = 0; full[i]; i++) if (full[i] == '#') { full[i] = 0; break; }
    if (!forms[form - 1].action[0])
        for (int i = 0; full[i]; i++) if (full[i] == '?') { full[i] = 0; break; }

    int has_query = 0;
    for (int i = 0; full[i]; i++) if (full[i] == '?') has_query = 1;
    int fields = 0;
    for (int i = 0; i < nctrls; i++) {
        ctrl_t *f = &ctrls[i];
        if (f->form != form || f->type == 2 || !f->name[0]) continue;
        char enc[160];
        s_cat(full, has_query || fields ? "&" : "?", sizeof full);
        url_encode(f->name, enc, sizeof enc); s_cat(full, enc, sizeof full);
        s_cat(full, "=", sizeof full);
        url_encode(f->value, enc, sizeof enc); s_cat(full, enc, sizeof full);
        fields++;
    }
    input_focus = 0;
    navigate(full, 1);
}

static void media_toggle(void)
{
    if (!media) return;
    media_paused = !media_paused;
    browser_media_pause(media, media_paused, api->ms());
    set_status(browser_media_status(media));
    need_draw = 1;
}

static void leave_special_page(void)
{
    if (hist_pos > 0) go_back(); else navigate("about:home", 1);
}

static void save_current_action(void)
{
    if (!save_enabled()) return;
    if (viewer_mode) {
        browser_viewer_save(&viewer); set_status(viewer.status); need_draw = 1; return;
    }
    loading = 1; set_status("Downloading current file..."); draw(); present();
    dl_name = "current page";
    char saved[128]; int r = browser_download_stream(cur_url, saved, sizeof saved, dl_progress, 0);
    loading = 0;
    if (r < 0) set_status(browser_download_error(r));
    else { s_cpy(status, "Saved and verified: ", sizeof status); s_cat(status, saved, sizeof status); }
    need_draw = 1;
}

static void wallpaper_action(void)
{
    if (!viewer_mode) return;
    browser_viewer_set_wallpaper(&viewer); set_status(viewer.status); need_draw = 1;
}

static void tab_save(int i)
{
    tab_t *t = &tabs[i];
    s_cpy(t->url, cur_url[0] ? cur_url : "about:home", URLMAX);
    s_cpy(t->title, ntp_mode ? "New Tab" : (title[0] ? title : cur_url), sizeof t->title);
    for (int k = 0; k < hist_n && k < HIST; k++) { s_cpy(t->hist[k], hist_url[k], URLMAX); t->hist_scroll[k] = hist_scroll[k]; }
    t->hist_n = hist_n; t->hist_pos = hist_pos; t->scroll = scroll;
}
static void tab_load(int i)
{
    tab_t *t = &tabs[i];
    for (int k = 0; k < t->hist_n && k < HIST; k++) { s_cpy(hist_url[k], t->hist[k], URLMAX); hist_scroll[k] = t->hist_scroll[k]; }
    hist_n = t->hist_n; hist_pos = t->hist_pos;
    s_cpy(cur_url, t->url[0] ? t->url : "about:home", URLMAX);
    addr_focus = 0; ntp_focus = 0; input_focus = 0;
    if (hist_n == 0) { s_cpy(hist_url[0], cur_url, URLMAX); hist_scroll[0] = 0; hist_n = 1; hist_pos = 0; }
    fetch(cur_url, 1);
    scroll = t->scroll; clamp_scroll();
    need_draw = 1;
}
static void switch_tab(int i)
{
    if (i < 0 || i >= ntabs || i == cur_tab) return;
    tab_save(cur_tab);
    cur_tab = i;
    tab_load(i);
}
static void new_tab(void)
{
    if (ntabs >= MAXTAB) { set_status("Six tabs is the limit - close one first (Ctrl+W)"); need_draw = 1; return; }
    tab_save(cur_tab);
    tab_t *t = &tabs[ntabs];
    for (unsigned k = 0; k < sizeof *t; k++) ((u8 *)t)[k] = 0;
    cur_tab = ntabs++;
    hist_n = 0; hist_pos = -1;
    navigate("about:home", 1);
    addr[0] = 0; addr_focus = 1; addr_sel = 0; ntp_focus = 1;
    need_draw = 1;
}
static void open_in_new_tab(const char *url)
{
    if (ntabs >= MAXTAB) { set_status("Six tabs is the limit - close one first (Ctrl+W)"); need_draw = 1; return; }
    tab_t *t = &tabs[ntabs++];
    for (unsigned k = 0; k < sizeof *t; k++) ((u8 *)t)[k] = 0;
    s_cpy(t->url, url, URLMAX); s_cpy(t->hist[0], url, URLMAX);
    t->hist_n = 1; t->hist_pos = 0;
    {   /* until it is opened the tab shows the host name */
        const char *h = url; if (has_prefix(h, "https://")) h += 8; else if (has_prefix(h, "http://")) h += 7;
        int n = 0; while (h[n] && h[n] != '/' && n < 63) { t->title[n] = h[n]; n++; } t->title[n] = 0;
    }
    set_status("Opened in a new tab");
    need_draw = 1;
}
static void close_tab(int i)
{
    if (i < 0 || i >= ntabs) return;
    if (ntabs == 1) { media_stop(); hist_n = 0; hist_pos = -1; navigate("about:home", 1); return; }
    if (i == cur_tab) media_stop();
    tab_save(cur_tab);
    for (int j = i; j < ntabs - 1; j++) memcpy(&tabs[j], &tabs[j + 1], sizeof tabs[j]);
    ntabs--;
    if (i < cur_tab) cur_tab--;
    else if (i == cur_tab) { if (cur_tab >= ntabs) cur_tab = ntabs - 1; tab_load(cur_tab); }
    need_draw = 1;
}

/* ---- the clipboard (api v33) ---- */
static int has_clip(void) { return api->version >= 33 && api->clip_set && api->clip_text; }
static void copy_text(const char *t, const char *what)
{
    if (!has_clip()) { set_status("Copy needs the newest PicoOS ISO"); need_draw = 1; return; }
    int n = s_len(t);
    if (!n) return;
    api->clip_set(CLIP_TEXT, t, n);
    set_status(what); need_draw = 1;
    toast_until = api->ms() + 2500;          /* shown even over a hovered link */
}
/* the first line of the clipboard, printable characters only */
static int clip_line(char *out, int max)
{
    out[0] = 0;
    if (!has_clip()) { set_status("Paste needs the newest PicoOS ISO"); need_draw = 1; return 0; }
    static char t[URLMAX + 64];
    if (api->clip_text(t, sizeof t) <= 0) { set_status("The clipboard is empty"); need_draw = 1; return 0; }
    int i = 0, o = 0;
    while (t[i] == ' ' || t[i] == '\t' || t[i] == '\r' || t[i] == '\n') i++;
    for (; t[i] && t[i] != '\n' && t[i] != '\r' && o < max - 1; i++)
        if ((u8)t[i] >= 32 && (u8)t[i] < 127) out[o++] = t[i];
    while (o && out[o - 1] == ' ') o--;
    out[o] = 0;
    return o;
}
static void copy_link(int id)
{
    if (id <= 0 || id > nlinks) return;
    const char *href = pool + link_off[id];
    if (has_prefix(href, "javascript:")) return;
    char full[URLMAX]; resolve(cur_url, href, full, sizeof full);
    copy_text(full, "Link address copied - Ctrl+V pastes it (Download Manager, address bar...)");
}

static int handle_key(int k);
static void handle_mouse(void)
{
    int dirty_hover_link = link_at(mx, my);
    int dirty_hover_ctrl = control_at(mx, my);
    hover_what = 0;
    if (my < TAB_H) {
        for (int i = 0; i < ntabs; i++) {
            int x = tab_x(i), tw = tab_w();
            if (in_rect(x + tw - 24, 11, 18, 18)) { hover_what = 30 + i; break; }
            if (in_rect(x, 6, tw, TAB_H - 6)) { hover_what = 20 + i; break; }
        }
        if (!hover_what && ntabs < MAXTAB && in_rect(tab_x(ntabs) + 6, 9, 26, 24)) hover_what = 40;
    }
    else if (in_rect(bx_back(), BTN_Y, 28, 28)) hover_what = 1;
    else if (in_rect(bx_fwd(), BTN_Y, 28, 28)) hover_what = 2;
    else if (in_rect(bx_reload(), BTN_Y, 28, 28)) hover_what = 3;
    else if (in_rect(bx_home(), BTN_Y, 28, 28)) hover_what = 6;
    else if (in_rect(bx_save(), BTN_Y, 28, 28)) hover_what = 9;
    else if (page_secure && !ntp_mode && in_rect(address_x() + 10, TAB_H + 10, 20, 20)) hover_what = 5;
    else if (in_rect(address_x(), TAB_H + 6, address_w(), 32)) hover_what = 12;
    else if (yt_mode && my >= TOOL_H && my < PH - STAT_H) yt_hover();
    else if (ntp_mode && my >= TOOL_H && my < PH - STAT_H) {
        ntp_geo_t g; ntp_geom(&g);
        if (in_rect(g.box_x, g.box_y, g.box_w, g.box_h)) hover_what = 60;
        else for (int i = 0; i < NTP_TILES; i++) {
            int x, y; ntp_tile_rect(&g, i, &x, &y);
            if (y + g.tile_h <= PH - STAT_H && in_rect(x + 4, y, g.tile_w - 8, g.tile_h - 6)) { hover_what = 50 + i; break; }
        }
    }
    else if (media_mode && in_rect(8, PH - STAT_H - MEDIA_CTRL_H + 5, 72, 25)) hover_what = 7;
    else if (media_mode && in_rect(88, PH - STAT_H - MEDIA_CTRL_H + 5, 56, 25)) hover_what = 8;
    else if (media_mode && media && in_rect(152, PH - STAT_H - MEDIA_CTRL_H + 4, media_bar_w(), 26)) hover_what = 130;
    else if (viewer_mode && in_rect(8, PH - STAT_H - VIEWER_CTRL_H + 6, 110, 27)) hover_what = 10;
    else if (viewer_mode && in_rect(126, PH - STAT_H - VIEWER_CTRL_H + 6, 132, 27)) hover_what = 11;
    hover_link = dirty_hover_link;
    hover_ctrl = dirty_hover_ctrl;

    int pressed = mb && !pmb;
    if (dragging) {
        if (!mb) dragging = 0;
        else {
            int th = view_h(), bh = th * view_h() / (content_h > view_h() ? content_h : view_h());
            if (bh < 24) bh = 24;
            int range = th - bh;
            if (range > 0) scroll = (my - TOOL_H - drag_dy) * max_scroll() / range;
            clamp_scroll();
        }
        return;
    }
    if (yt_mode && (mb & 4) && !(pmb & 4) && yt_click(4)) return;
    if ((mb & 4) && !(pmb & 4) && hover_link && hover_link <= nlinks) {   /* middle click */
        const char *href = pool + link_off[hover_link];
        if (!has_prefix(href, "javascript:") && href[0] != '#' && !has_prefix(href, "pki:")) {
            char full[URLMAX]; resolve(cur_url, href, full, sizeof full);
            if (full[0]) open_in_new_tab(full);
        }
        return;
    }
    if ((mb & 4) && !(pmb & 4) && hover_what >= 20 && hover_what < 20 + MAXTAB) { close_tab(hover_what - 20); return; }
    if ((mb & 2) && !(pmb & 2)) {                       /* right click */
        if (hover_link && hover_link <= nlinks && my >= TOOL_H) { copy_link(hover_link); return; }
        if (hover_what == 12) {                             /* the address bar: paste */
            char t[URLMAX];
            if (clip_line(t, sizeof t)) { s_cpy(addr, t, sizeof addr); addr_focus = 1; addr_sel = 0; ntp_focus = 0; set_status("Pasted - press Enter to go"); }
            need_draw = 1; return;
        }
        if (hover_ctrl && hover_ctrl <= nctrls && ctrls[hover_ctrl - 1].type != 2) {   /* a text box: paste */
            input_focus = hover_ctrl; handle_key(22); return;
        }
        return;
    }
    if (!pressed || !(mb & 1)) return;
    input_focus = 0;
    if (hover_what >= 30 && hover_what < 30 + MAXTAB) { close_tab(hover_what - 30); return; }
    if (hover_what >= 20 && hover_what < 20 + MAXTAB) { switch_tab(hover_what - 20); return; }
    if (hover_what == 40) { new_tab(); return; }
    if (hover_what >= 50 && hover_what < 50 + NTP_TILES) { addr_focus = 0; ntp_focus = 0; navigate(ntp_tiles[hover_what - 50].url, 1); return; }
    if (hover_what == 60) { addr_focus = 1; ntp_focus = 1; addr_sel = 0; addr[0] = 0; need_draw = 1; return; }
    if (yt_mode && my >= TOOL_H) {
        if (hover_what != 100 && addr_focus) { addr_focus = 0; ntp_focus = 0; s_cpy(addr, cur_url, sizeof addr); }
        if (yt_click(1)) return;
    }
    if (yt_mode && my < TOOL_H) yt_qfocus = 0;

    if (hover_what == 1) { go_back(); return; }
    if (hover_what == 2) { go_forward(); return; }
    if (hover_what == 3) { reload(); return; }
    if (hover_what == 6) { navigate("about:home", 1); return; }
    if (hover_what == 9) { save_current_action(); return; }
    if (hover_what == 7) { media_toggle(); return; }
    if (hover_what == 130) { media_bar_click(); return; }
    if (hover_what == 8) { leave_special_page(); return; }
    if (hover_what == 10) { save_current_action(); return; }
    if (hover_what == 11) { wallpaper_action(); return; }
    if (hover_what == 12 || hover_what == 5) {
        if (ntp_focus) { ntp_focus = 0; addr_sel = 0; }
        else if (!addr_focus) { addr_focus = 1; addr_sel = 1; if (ntp_mode) addr[0] = 0; }
        else addr_sel = 0;                                    /* second click: place the caret */
        need_draw = 1;
        return;
    }
    if (addr_focus && !ntp_focus) s_cpy(addr, ntp_mode ? "" : cur_url, sizeof addr);
    addr_focus = 0; ntp_focus = 0;
    if (!media_mode && !viewer_mode && mx >= PW - SB_W && my >= TOOL_H && my < PH - STAT_H) {  /* scrollbar */
        int th = view_h(), ms = max_scroll();
        if (ms > 0) {
            int bh = th * view_h() / content_h; if (bh < 24) bh = 24;
            int by = TOOL_H + (th - bh) * scroll / ms;
            if (my >= by && my < by + bh) { dragging = 1; drag_dy = my - by; }
            else { scroll += (my < by ? -view_h() : view_h()) * 9 / 10; clamp_scroll(); }
        }
        return;
    }
    if (media_mode && my >= TOOL_H && my < PH - STAT_H - MEDIA_CTRL_H) { media_toggle(); return; }
    if (hover_ctrl) {
        int id = hover_ctrl;
        if (id > 0 && id <= nctrls && ctrls[id - 1].type == 2) {
            if (!ctrl_nodes[id] || browser_js_event(ctrl_nodes[id], "click")) submit_form(id);
            else need_draw = 1;
        } else { input_focus = id; need_draw = 1; }
        return;
    }
    if (hover_link) click_link(hover_link);
}

static int handle_key(int k)
{
    /* Ctrl+C / Ctrl+X / Ctrl+V / Ctrl+A: the kernel turns them into 3, 24, 22, 1 */
    if (addr_focus && (k == 3 || k == 24 || k == 22 || k == 1)) {
        if (k == 1) { addr_sel = 1; need_draw = 1; return 0; }
        if (k == 3 || k == 24) {
            copy_text(addr, k == 24 ? "Cut" : "Address copied");
            if (k == 24) { addr[0] = 0; addr_sel = 0; }
            return 0;
        }
        char t[URLMAX];
        if (clip_line(t, sizeof t)) {
            if (addr_sel) { addr[0] = 0; addr_sel = 0; }
            s_cat(addr, t, sizeof addr);
            set_status("Pasted - press Enter to go"); need_draw = 1;
        }
        return 0;
    }
    if (input_focus && input_focus <= nctrls && (k == 3 || k == 24 || k == 22)) {
        int id = input_focus;
        ctrl_t *c = &ctrls[id - 1];
        if (k == 3 || k == 24) {
            copy_text(c->value, k == 24 ? "Cut" : "Copied");
            if (k == 24) c->value[0] = 0;
        } else {
            char t[URLMAX];
            if (clip_line(t, sizeof t)) s_cat(c->value, t, (int)sizeof c->value);
        }
        if (k != 3 && ctrl_nodes[id]) {
            dom_attr_set(ctrl_nodes[id], "value", c->value);
            browser_js_event(ctrl_nodes[id], "input");
        }
        need_draw = 1;
        return 0;
    }
    if (!addr_focus && !input_focus && !yt_qfocus && k == 3) {          /* Ctrl+C on the page */
        if (hover_link && hover_link <= nlinks) copy_link(hover_link);
        else if (cur_url[0] && !has_prefix(cur_url, "about:")) copy_text(cur_url, "Page address copied - Ctrl+V pastes it");
        return 0;
    }
    if (!addr_focus && !input_focus && !yt_qfocus && k == 22) {         /* Ctrl+V: paste and go */
        char t[URLMAX];
        if (clip_line(t, sizeof t)) { s_cpy(addr, t, sizeof addr); addr_focus = 1; addr_sel = 0; go_typed(); }
        return 0;
    }
    /* Chrome shortcuts: the kernel turns Ctrl+letter into 1..26 */
    if (k == 20) { new_tab(); return 0; }                                  /* Ctrl+T */
    if (k == 23) { close_tab(cur_tab); return 0; }                         /* Ctrl+W */
    if (k == 12) { yt_qfocus = 0; addr_focus = 1; ntp_focus = 0; addr_sel = 1; if (ntp_mode) addr[0] = 0; return 0; }  /* Ctrl+L */
    if (k == 18) { reload(); return 0; }                                   /* Ctrl+R */
    if (k == 9 && !input_focus) { if (ntabs > 1) switch_tab((cur_tab + 1) % ntabs); return 0; }   /* Tab */
    if (media_mode && media && !addr_focus && !input_focus && !yt_qfocus && (k == 'i' || k == 'I')) {
        media_stats_on = !media_stats_on; need_draw = 1; return 0;     /* stats for nerds */
    }
    if (yt_mode && !addr_focus && !input_focus && yt_key(k)) return 0;
    if (addr_focus) {
        if (k == 27) { addr_focus = 0; ntp_focus = 0; s_cpy(addr, ntp_mode ? "" : cur_url, sizeof addr); return 0; }
        if (k == '\n' || k == '\r') { go_typed(); return 0; }
        if (k == '\b' || k == 127) {
            if (addr_sel) { addr[0] = 0; addr_sel = 0; }
            else { int l = s_len(addr); if (l) addr[l - 1] = 0; }
            return 0;
        }
        if (k >= 32 && k < 127) {
            if (addr_sel) { addr[0] = 0; addr_sel = 0; }
            int l = s_len(addr);
            if (l < URLMAX - 2) { addr[l] = (char)k; addr[l + 1] = 0; }
        }
        return 0;
    }
    if (input_focus) {
        int id = input_focus;
        if (id > nctrls) { input_focus = 0; return 0; }
        ctrl_t *c = &ctrls[id - 1];
        if (k == 27) { input_focus = 0; return 0; }
        if (k == '\n' || k == '\r') { submit_form(id); return 0; }
        if (k == '\b' || k == 127) {
            int l = s_len(c->value); if (l) c->value[l - 1] = 0;
            if (ctrl_nodes[id]) {
                dom_attr_set(ctrl_nodes[id], "value", c->value);
                browser_js_event(ctrl_nodes[id], "input");
            }
            return 0;
        }
        if (k >= 32 && k < 127) {
            int l = s_len(c->value);
            if (l < (int)sizeof c->value - 1) {
                c->value[l] = (char)k; c->value[l + 1] = 0;
                if (ctrl_nodes[id]) {
                    dom_attr_set(ctrl_nodes[id], "value", c->value);
                    browser_js_event(ctrl_nodes[id], "input");
                }
            }
        }
        return 0;
    }
    if ((media_mode || viewer_mode) && k == 27) { leave_special_page(); return 0; }
    if (media_mode && (k == ' ' || k == 'p' || k == 'P')) { media_toggle(); return 0; }
    if (media_mode && media && k == KEY_LEFT) { media_seek_by(-5000); return 0; }
    if (media_mode && media && k == KEY_RIGHT) { media_seek_by(5000); return 0; }
    int page_step = view_h() * 9 / 10;
    switch (k) {
    case 27: case 'q': return 1;
    case 'l': case 'L': case KEY_F6: addr_focus = 1; addr_sel = 1; break;
    case '\b': case 127: go_back(); break;
    case 'r': case 'R': case KEY_F5: reload(); break;
    case KEY_DOWN: scroll += 40; break;
    case KEY_UP: scroll -= 40; break;
    case KEY_PGDN: case ' ': scroll += page_step; break;
    case KEY_PGUP: scroll -= page_step; break;
    case KEY_HOME: scroll = 0; break;
    case KEY_END: scroll = max_scroll(); break;
    case KEY_LEFT: go_back(); break;
    case KEY_RIGHT: go_forward(); break;
    default: break;
    }
    clamp_scroll();
    return 0;
}

static void set_palette(void)
{
    static u8 pal[768];
    browser_display_palette(pal);
    for (int i = 0; i < 256; i++) blook[i] = ((u32)pal[i * 3] << 16) | ((u32)pal[i * 3 + 1] << 8) | pal[i * 3 + 2];
    api->setpal(pal);                /* a window ignores this: the desktop has the colours already */
}

int app_main(int argc, char **argv)
{
    api->gfx_mode(1);
    api->gfx_size(&PW, &PH);
    fb    = (u32 *)api->malloc((size_t)PW * (size_t)PH * 4);
    items = (item_t *)api->malloc(sizeof(item_t) * MAXITEM);
    pool  = (char *)api->malloc(POOL_MAX);
    page  = (char *)api->malloc(PAGE_MAX);
    if (!fb || !items || !pool || !page) { api->gfx_mode(0); api->puts("browser: out of memory\n"); return 1; }
    {   /* big pages (Wikipedia ~0.5 MB) only when the machine has room */
        pico_mem_t m; api->meminfo(&m);
        if (m.free_bytes > 96u * 1024 * 1024) cache_cap = 640 * 1024;
        cache_mem = (char *)api->malloc((size_t)CACHE_N * (size_t)(cache_cap + 1));
        if (!cache_mem && cache_cap > 128 * 1024) {
            cache_cap = 128 * 1024;
            cache_mem = (char *)api->malloc((size_t)CACHE_N * (size_t)(cache_cap + 1));
        }
        if (cache_mem) for (int i = 0; i < CACHE_N; i++) cache[i].data = cache_mem + i * (cache_cap + 1);
    }
    set_palette();

    status[0] = 0;
    browser_js_host_t js_host = { script_status, script_now, script_load };
    browser_js_init(&js_host);
    navigate("about:home", 1);
    set_status("Ready");
    if (argc > 1) { s_cpy(addr, argv[1], sizeof addr); go_typed(); }
    draw(); present();

    int quit = 0;
    u32 last_blink = 0;
    while (!quit) {
        int k, changed = 0;
        int nw, nh;
        api->gfx_size(&nw, &nh);
        if (nw != PW || nh != PH) {
            u32 *newfb = (u32 *)api->malloc((size_t)nw * (size_t)nh * 4);
            if (newfb) {
                api->free(fb); fb = newfb; PW = nw; PH = nh;
                if (page_dom && !media_mode && !viewer_mode && !yt_mode) { sync_control_values(); render_dom(); }
                if (yt_mode == 1) yt_update_content();
                clamp_scroll(); changed = 1;
            } else set_status("Not enough memory to resize browser");
        }
        while ((k = api->poll())) { quit |= handle_key(k); changed = 1; }

        int bx, by, bb = 0;
        int old_hl = hover_link, old_hw = hover_what, old_hc = hover_ctrl, old_scroll = scroll;
        pmb = mb;
        if (api->mouse_px(&bx, &by, &bb)) { mx = bx; my = by; mb = bb; } else { mb = 0; }
        handle_mouse();
        int wh = api->mouse_wheel();
        if (wh) { if (yt_mode) yt_wheel(wh); else { scroll -= wh * 48; clamp_scroll(); } }
        service_js();
        if (service_images()) changed = 1;
        if (yt_mode && yt_service_thumbs()) changed = 1;
        if (hover_link != old_hl || hover_what != old_hw || hover_ctrl != old_hc || scroll != old_scroll || dragging || need_draw) changed = 1;
        need_draw = 0;

        u32 now = api->ms();
        int media_frame = 0, media_busy = 0;
        if (media_mode && media) {
            /* Demand reads get first refusal on the two workers.  Collect
             * afterwards, then use any idle worker for read-ahead. */
            if (browser_media_poll(media, now)) media_frame = 1;
            (void)browser_range_poll(&media_net);
            if (media_dash) (void)browser_range_poll(&media_anet);
            if (media_dash && yt_mode == 2 && yt_cur_id[0] && browser_media_failed(media)) {
                /* YouTube cut the HD stream off: continue in 360p from here */
                static unsigned cut_at;
                static int stuck;
                static char cut_id[20];
                yt_resume_ms = browser_media_position(media, now);
                stuck = !s_ncmp(cut_id, yt_cur_id, 16) && yt_resume_ms < cut_at + 5000 ? stuck + 1 : 0;
                s_cpy(cut_id, yt_cur_id, sizeof cut_id);
                cut_at = yt_resume_ms;
                if (stuck >= 3) {
                    media_stop();
                    video_message(yt_cur_id, "YouTube keeps stopping this video. Try it again later.");
                    changed = 1;
                    continue;
                }
                yt_force_progressive = 1;
                char wurl[80]; yt_watch_url(yt_cur_id, wurl, sizeof wurl);
                fetch_youtube(wurl, yt_cur_id);
                set_status("YouTube stopped the stream - reconnected in 360p");
                changed = 1;
                continue;
            }
            media_busy = browser_media_busy(media);
            if (now - media_last_draw >= 250) {
                media_last_draw = now;
                media_stats_tick(now);
                /* A full window repaint only when the status text really
                 * changes; the clock/progress bar is part of the partial
                 * video repaint below. */
                const char *ms_ = browser_media_status(media);
                int same = 1;
                for (int i = 0; ; i++) { if (status[i] != ms_[i]) { same = 0; break; } if (!ms_[i]) break; }
                if (!same) { set_status(ms_); changed = 1; }
                else if (!media_paused) media_frame = 1;
            }
        }
        if (ntp_mode && now - last_blink >= 500 && api->clock) {
            int h_, m_, s_, y_, mo_, d_; api->clock(&h_, &m_, &s_, &y_, &mo_, &d_);
            if (m_ != ntp_drawn_min) { last_blink = now; changed = 1; }
        }
        if ((addr_focus || input_focus || yt_qfocus) && now - last_blink >= 500) { last_blink = now; changed = 1; }
        if (changed) { draw(); present(); }
        else if (media_frame) media_redraw_partial();
        /* Poll at the same cadence as GL3D; this also services USB mice.
         * While a video still has CPU-only decode work queued, keep going
         * instead of giving away the rest of the 10 ms tick. */
        if (!media_busy) api->sleep(1);
    }
    media_stop();
    browser_viewer_close(&viewer);
    browser_js_shutdown();
    clear_images();
    free(external_css); external_css = NULL;
    if (page_dom) dom_free(page_dom);
    page_dom = NULL;
    api->free(fb); api->free(items); api->free(pool); api->free(page); api->free(cache_mem);
    api->gfx_mode(0);
    return 0;
}
