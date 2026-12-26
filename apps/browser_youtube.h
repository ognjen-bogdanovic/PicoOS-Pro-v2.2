/* browser_youtube.h -- the browser's native YouTube view.
 *
 * Included once by browser.c (it uses the browser's drawing helpers and
 * globals).  Real YouTube data only: search pages and the "Up next" list
 * come from YouTube's own JSON (see browser_sites.c, "PYT1" records), the
 * video itself is YouTube's progressive H.264/AAC MP4 played by
 * browser_media.c.  Nothing here is a copy of YouTube's artwork: the header
 * uses a plain play symbol and the site's name.
 *
 *   yt_mode 1  results: header with search box, topic chips, grid of cards
 *   yt_mode 2  watch:   player + controls, title, channel, description,
 *                       and an "Up next" column (below the video when the
 *                       window is narrow)
 */

#define YT_MAX      24
#define YT_TW       320           /* thumbnails are kept at 320x180 */
#define YT_TH       180
#define YT_HEAD_H   52
#define YT_CHIPS_H  44
#define YT_CTRL_H   40
#define YT_TCACHE   48

typedef struct {
    char id[16];
    char title[128], channel[64], views[32], age[32], length[12];   /* display bytes */
    u32 *px;                      /* YT_TW x YT_TH 0x00RRGGBB pixels or NULL */
    int  state;                   /* 0 not loaded, 1 loaded, -1 failed */
} yt_item_t;

static yt_item_t yt[YT_MAX];
static int  yt_n, yt_mode, yt_full;
static char yt_query[128];        /* display bytes, shown in the search box */
static char yt_q[128];            /* what is being typed in the search box */
static int  yt_qfocus;
static int  yt_lscroll;           /* watch page: Up next list scroll */
static char yt_w_id[16], yt_w_title[200], yt_w_chan[96], yt_w_views[48];
static char yt_w_desc[2400];

static struct { char id[16]; u32 *px; u32 age; } yt_tc[YT_TCACHE];
static u32 yt_tc_clock;

static const char *const yt_chips[] = { "Trending", "Music", "Gaming", "News", "Sports",
                                        "Science", "Nature", "Cooking", "Movies", "Travel" };
#define YT_NCHIPS ((int)(sizeof yt_chips / sizeof yt_chips[0]))

/* ---------------------------------------------------------------- text -- */
/* UTF-8 -> the browser's display bytes (ASCII, Latin-1, symbol slots). */
static int yt_disp_cp(int cp, char *o, int room)
{
    if (room < 1) return 0;
    if (cp < 0x80) { o[0] = (char)cp; return 1; }
    if (cp >= 0xA1 && cp <= 0xFF) { o[0] = (char)cp; return 1; }
    for (int i = 0; i < 32; i++) if (ext_symbol_cp[i] == cp) { o[0] = (char)(0x80 + i); return 1; }
    if (cp >= 0x100 && cp < 0x250) { o[0] = (char)latin_ext_base[cp - 0x100]; return 1; }
    switch (cp) {
    case 0xA0: case 0x2009: case 0x200A: case 0x2002: case 0x2003: case 0x202F: o[0] = ' '; return 1;
    case 0x2018: case 0x2019: case 0x201A: case 0x2032: o[0] = '\''; return 1;
    case 0x201C: case 0x201D: case 0x201E: o[0] = '"'; return 1;
    case 0x2013: case 0x2010: case 0x2011: o[0] = '-'; return 1;
    case 0x00D7: case 0x2716: case 0x274C: o[0] = (char)0xD7; return 1;
    case 0x2764: o[0] = (char)0x9A; return 1;
    default: return 0;            /* other scripts and emoji: left out */
    }
}
static void yt_disp(const char *s, int n, char *out, int cap)
{
    int o = 0, i = 0;
    while (i < n && s[i] && o < cap - 1) {
        u8 c = (u8)s[i];
        int cp = c, need = 0;
        if (c < 0x80) { i++; }
        else {
            if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; need = 1; }
            else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; need = 2; }
            else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; need = 3; }
            else { i++; continue; }
            i++;
            while (need-- > 0 && i < n && ((u8)s[i] & 0xC0) == 0x80) cp = (cp << 6) | ((u8)s[i++] & 0x3F);
        }
        if (cp == '\r') continue;
        o += yt_disp_cp(cp, out + o, cap - 1 - o);
    }
    /* collapse the double spaces that dropped characters leave behind */
    int w = 0;
    for (int r = 0; r < o; r++) {
        if (out[r] == ' ' && (w == 0 || out[w - 1] == ' ')) continue;
        out[w++] = out[r];
    }
    while (w > 0 && out[w - 1] == ' ') w--;
    out[w] = 0;
}

/* one line, cut with an ellipsis when it does not fit */
static void yt_text(int x, int y, const char *s, int maxw, int c, int bold)
{
    int n = s_len(s), room = maxw / 8;
    if (room <= 0) return;
    if (n <= room) { text(x, y, s, n, 1, c, bold); return; }
    text(x, y, s, room - 1, 1, c, bold);
    char e = (char)0x82;                    /* ... */
    text(x + (room - 1) * 8, y, &e, 1, 1, c, 0);
}

/* word-wrapped text; returns the number of lines drawn (or that would be,
 * when c < 0).  Newlines in s start a new line. */
static int yt_wrap(int x, int y, const char *s, int maxw, int maxlines, int lineh, int c, int bold)
{
    int room = maxw / 8, lines = 0, i = 0, n = s_len(s);
    if (room <= 0 || maxlines <= 0) return 0;
    while (i < n && lines < maxlines) {
        while (i < n && s[i] == ' ') i++;
        if (i >= n) break;
        int end = i, last_space = -1;
        while (end < n && s[end] != '\n' && end - i < room) { if (s[end] == ' ') last_space = end; end++; }
        int cut = end;
        if (end < n && s[end] != '\n' && last_space > i) cut = last_space;
        int more = cut < n && lines + 1 == maxlines;
        int len = cut - i;
        if (c >= 0) {
            if (more) {
                if (len > room - 1) len = room - 1;
                text(x, y + lines * lineh, s + i, len, 1, c, bold);
                char e = (char)0x82; text(x + len * 8, y + lines * lineh, &e, 1, 1, c, 0);
            } else text(x, y + lines * lineh, s + i, len, 1, c, bold);
        }
        lines++;
        i = cut;
        if (i < n && s[i] == '\n') i++;
    }
    return lines;
}

/* --------------------------------------------------------- thumbnails -- */
static u32 *yt_tc_get(const char *id)
{
    for (int i = 0; i < YT_TCACHE; i++)
        if (yt_tc[i].px && str_eq(yt_tc[i].id, id)) { yt_tc[i].age = ++yt_tc_clock; return yt_tc[i].px; }
    return NULL;
}
static void yt_tc_put(const char *id, u32 *px)
{
    int slot = 0;
    for (int i = 0; i < YT_TCACHE; i++) {
        if (yt_tc[i].px == px) return;
        if (!yt_tc[i].px) { slot = i; break; }
        if (yt_tc[i].age < yt_tc[slot].age) slot = i;
    }
    if (yt_tc[slot].px) {
        int used = 0;                       /* never free a thumbnail still on screen */
        for (int k = 0; k < yt_n; k++) if (yt[k].px == yt_tc[slot].px) used = 1;
        if (used) return;
        free(yt_tc[slot].px);
    }
    s_cpy(yt_tc[slot].id, id, sizeof yt_tc[slot].id);
    yt_tc[slot].px = px; yt_tc[slot].age = ++yt_tc_clock;
}
static int yt_tc_owns(u32 *px)
{
    for (int i = 0; i < YT_TCACHE; i++) if (yt_tc[i].px == px) return 1;
    return 0;
}
static void yt_clear(void)
{
    for (int i = 0; i < yt_n; i++) {
        if (yt[i].px && !yt_tc_owns(yt[i].px)) free(yt[i].px);
        yt[i].px = NULL;
    }
    yt_n = 0;
}

/* draw a 320x180 thumbnail scaled into (x, y, w, h), clipped, with soft
 * rounded corners in background colour bg */
static void yt_blit_thumb(const u32 *px, int x, int y, int w, int h, int bg)
{
    if (w <= 0 || h <= 0) return;
    if (!px) { rfill(x, y, w, h, 8, GREY(20)); return; }
    int x0 = x > cx0 ? x : cx0, x1 = x + w < cx1 ? x + w : cx1;
    int y0 = y > cy0 ? y : cy0, y1 = y + h < cy1 ? y + h : cy1;
    for (int py = y0; py < y1; py++) {
        const u32 *src = px + ((py - y) * YT_TH / h) * YT_TW;
        u32 *dst = fb + py * PW;
        for (int qx = x0; qx < x1; qx++) dst[qx] = src[(qx - x) * YT_TW / w];
    }
    static const u8 corner[6] = { 6, 4, 3, 2, 1, 1 };   /* pixels to mask per row */
    for (int r = 0; r < 6; r++) {
        int m = corner[r];
        fill(x, y + r, m, 1, bg); fill(x + w - m, y + r, m, 1, bg);
        fill(x, y + h - 1 - r, m, 1, bg); fill(x + w - m, y + h - 1 - r, m, 1, bg);
    }
}

static int yt_load_thumb(int i)
{
    yt_item_t *v = &yt[i];
    u32 *cached = yt_tc_get(v->id);
    if (cached) { v->px = cached; v->state = 1; return 1; }
    char url[96];
    s_cpy(url, "https://i.ytimg.com/vi/", sizeof url);
    s_cat(url, v->id, sizeof url); s_cat(url, "/mqdefault.jpg", sizeof url);
    char *buf = (char *)malloc(IMAGE_DOWNLOAD_CAP);
    if (!buf) { v->state = -1; return 0; }
    u32 got = 0; char st[64]; st[0] = 0;
    int r = api->net_get(url, buf, IMAGE_DOWNLOAD_CAP - 1, &got, st, sizeof st);
    if (r < 0 || got < 8) { free(buf); v->state = -1; return 1; }
    unsigned char *rgb = NULL; int dw = 0, dh = 0;
    r = browser_image_decode(buf, (int)got, YT_TW, YT_TH, &rgb, &dw, &dh);
    free(buf);
    if (r < 0 || !rgb || dw != YT_TW || dh != YT_TH) { free(rgb); v->state = -1; return 1; }
    u32 *px = (u32 *)malloc(YT_TW * YT_TH * 4);
    if (!px) { free(rgb); v->state = -1; return 1; }
    browser_rgb_to32(rgb, YT_TW * YT_TH, px);
    free(rgb);
    v->px = px; v->state = 1;
    yt_tc_put(v->id, px);
    return 1;
}

/* ------------------------------------------------------------ records -- */
static int yt_field(const char **p, const char *end, char *out, int cap)
{
    const char *s = *p, *e = s;
    while (e < end && *e != '\t' && *e != '\n') e++;
    yt_disp(s, (int)(e - s), out, cap);
    *p = (e < end && *e == '\t') ? e + 1 : e;
    return (int)(e - s);
}

/* parse "PYT1" records; append adds to the current list (skipping repeats
 * and the video being watched) */
static int yt_load_records(const char *data, int len, int append)
{
    if (len < 5 || s_ncmp(data, "PYT1\n", 5)) return -1;
    if (!append) { yt_clear(); yt_query[0] = 0; }
    const char *p = data + 5, *end = data + len;
    while (p < end) {
        const char *line_end = p; while (line_end < end && *line_end != '\n') line_end++;
        if (line_end - p > 2 && p[0] == 'Q' && p[1] == '\t') {
            const char *q = p + 2; yt_field(&q, line_end, yt_query, sizeof yt_query);
        } else if (line_end - p > 2 && p[0] == 'V' && p[1] == '\t' && yt_n < YT_MAX) {
            const char *q = p + 2;
            yt_item_t *v = &yt[yt_n];
            for (unsigned k = 0; k < sizeof *v; k++) ((u8 *)v)[k] = 0;
            yt_field(&q, line_end, v->id, sizeof v->id);
            yt_field(&q, line_end, v->title, sizeof v->title);
            yt_field(&q, line_end, v->channel, sizeof v->channel);
            yt_field(&q, line_end, v->views, sizeof v->views);
            yt_field(&q, line_end, v->age, sizeof v->age);
            yt_field(&q, line_end, v->length, sizeof v->length);
            int dup = !v->id[0] || str_eq(v->id, yt_w_id);
            for (int k = 0; k < yt_n && !dup; k++) if (str_eq(yt[k].id, v->id)) dup = 1;
            if (!dup) {
                if (!v->title[0]) s_cpy(v->title, "(title in another script)", sizeof v->title);
                v->px = yt_tc_get(v->id); v->state = v->px ? 1 : 0;
                yt_n++;
            }
        }
        p = line_end < end ? line_end + 1 : end;
    }
    return yt_n;
}

static void yt_watch_url(const char *id, char *out, int cap)
{
    s_cpy(out, "https://www.youtube.com/watch?v=", cap); s_cat(out, id, cap);
}
static void yt_search_url(const char *q, char *out, int cap)
{
    char enc[400]; url_encode(q, enc, sizeof enc);
    s_cpy(out, "https://www.youtube.com/results?search_query=", cap); s_cat(out, enc, cap);
}

/* --------------------------------------------------------- geometry -- */
static int yt_body_top(void) { return TOOL_H + YT_HEAD_H + (yt_mode == 1 ? YT_CHIPS_H : 0); }

typedef struct { int cols, cw, th, ch, gap, x0, y0; } yt_grid_t;
static void yt_grid(yt_grid_t *g)
{
    g->gap = 16;
    int avail = PW - SB_W - 32;
    g->cols = (avail + g->gap) / (260 + g->gap);
    if (g->cols < 1) g->cols = 1;
    if (g->cols > 5) g->cols = 5;
    g->cw = (avail - (g->cols - 1) * g->gap) / g->cols;
    g->th = g->cw * 9 / 16;
    g->ch = g->th + 104;
    g->x0 = 16;
    g->y0 = yt_body_top() + 8;
}
static void yt_card_rect(const yt_grid_t *g, int i, int *x, int *y)
{
    *x = g->x0 + (i % g->cols) * (g->cw + g->gap);
    *y = g->y0 + (i / g->cols) * g->ch - scroll;
}
/* results content height for the page scroller */
static void yt_update_content(void)
{
    if (yt_mode != 1) { content_h = 0; return; }
    yt_grid_t g; yt_grid(&g);
    int rows = (yt_n + g.cols - 1) / g.cols;
    content_h = YT_HEAD_H + YT_CHIPS_H + 8 + rows * g.ch + 24;
}

typedef struct { int wide, lx, lw, vy, vh, cy, ty, rx, rw, ry, rth, rtw, rih, list_y0, list_y1; } yt_watch_t;
static void yt_watch_geom(yt_watch_t *w)
{
    int top = yt_body_top() + 8, vbottom = PH - STAT_H;
    w->wide = PW >= 860;
    w->rw = w->wide ? PW / 3 : 0;
    if (w->wide && w->rw < 300) w->rw = 300;
    if (w->wide && w->rw > 402) w->rw = 402;
    w->lx = 16;
    w->lw = w->wide ? PW - 16 - 24 - w->rw - 16 : PW - 32;
    int maxvh = vbottom - top - YT_CTRL_H - (w->wide ? 110 : 150);
    w->vh = w->lw * 9 / 16;
    if (w->vh > maxvh) w->vh = maxvh;
    if (w->vh < 90) w->vh = 90;
    w->vy = top;
    w->cy = w->vy + w->vh;                    /* control bar */
    w->ty = w->cy + YT_CTRL_H + 8;            /* title */
    if (w->wide) {
        w->rx = PW - 16 - w->rw;
        w->ry = top;
        w->list_y0 = top + 26;
    } else {
        w->rx = 16; w->rw = PW - 32;
        int tl = yt_wrap(0, 0, yt_w_title, w->lw, 2, 20, -1, 1);
        if (tl < 1) tl = 1;
        w->ry = w->ty + tl * 20 + 8 + 46 + 6;
        w->list_y0 = w->ry + 26;
    }
    w->list_y1 = vbottom;
    w->rtw = w->rw * 42 / 100; if (w->rtw > 168) w->rtw = 168; if (w->rtw < 120) w->rtw = 120;
    w->rth = w->rtw * 9 / 16;
    w->rih = w->rth + 10;
}
static int yt_list_max_scroll(const yt_watch_t *w)
{
    int m = yt_n * w->rih - (w->list_y1 - w->list_y0) + 8;
    return m > 0 ? m : 0;
}

/* ------------------------------------------------------------- icons -- */
static void yt_play_mark(int x, int y, int h, int c)          /* right-pointing triangle */
{
    for (int r = 0; r < h; r++) {
        int half = h / 2, d = r < half ? r : h - 1 - r;
        fill(x, y + r, d * 2 * 7 / 8 + 1, 1, c);
    }
}
static void yt_logo(int x, int y)
{
    rfill(x, y + 4, 34, 24, 7, HRED(6));
    yt_play_mark(x + 13, y + 10, 12, WHITE);
    if (PW >= 600) text(x + 42, y + 8, "YouTube", 7, 1, C_TEXT, 1);
}
static void yt_full_icon(int x, int y, int c)                 /* four corners */
{
    fill(x, y, 6, 2, c); fill(x, y, 2, 6, c);
    fill(x + 10, y, 6, 2, c); fill(x + 14, y, 2, 6, c);
    fill(x, y + 14, 6, 2, c); fill(x, y + 10, 2, 6, c);
    fill(x + 10, y + 14, 6, 2, c); fill(x + 14, y + 10, 2, 6, c);
}

/* ------------------------------------------------------------ header -- */
static void yt_search_box_rect(int *x, int *y, int *w, int *h)
{
    int left = PW >= 600 ? 140 : 64, right = 16;
    int avail = PW - left - right;
    *w = avail > 640 ? 640 : avail;
    *x = left + (avail - *w) / 2;
    if (*x < left) *x = left;
    *y = TOOL_H + 8; *h = 36;
}
static void yt_draw_header(void)
{
    fill(0, TOOL_H, PW, YT_HEAD_H, WHITE);
    yt_logo(16, TOOL_H + 10);
    int bx, by, bw, bh; yt_search_box_rect(&bx, &by, &bw, &bh);
    int btn = 56;
    rbox(bx, by, bw, bh, 18, WHITE, yt_qfocus ? HBLUE(6) : GREY(19));
    rfill(bx + bw - btn, by + 1, btn - 1, bh - 2, 17, hover_what == 101 ? GREY(19) : GREY(21));
    fill(bx + bw - btn, by + 1, 10, bh - 2, hover_what == 101 ? GREY(19) : GREY(21));
    fill(bx + bw - btn, by + 1, 1, bh - 2, GREY(19));
    search_icon(bx + bw - btn + 21, by + 11, GREY(6));
    int tx = bx + 18, maxc = (bw - btn - 30) / 8;
    const char *s = yt_qfocus ? yt_q : yt_query;
    int n = s_len(s), start = n > maxc ? n - maxc : 0;
    if (n) text(tx, by + 10, s + start, n - start, 1, C_TEXT, 0);
    else if (!yt_qfocus) text(tx, by + 10, "Search YouTube", 14, 1, GREY(12), 0);
    if (yt_qfocus && ((api->ms() / 500) & 1) == 0) fill(tx + (n - start) * 8, by + 8, 2, 20, C_TEXT);
    fill(0, TOOL_H + YT_HEAD_H - 1, PW, 1, GREY(21));
}
static int yt_chip_x(int i, int *w)
{
    int x = 16;
    for (int k = 0; k < i; k++) x += s_len(yt_chips[k]) * 8 + 24 + 10;
    *w = s_len(yt_chips[i]) * 8 + 24;
    return x;
}
static int yt_chip_active(int i)
{
    if (i == 0) return !yt_query[0] || !s_ncmp(yt_query, "trending", 9);
    return !s_ncmp(yt_query, yt_chips[i], s_len(yt_chips[i]) + 1);
}
static void yt_draw_chips(void)
{
    int y = TOOL_H + YT_HEAD_H;
    fill(0, y, PW, YT_CHIPS_H, WHITE);
    for (int i = 0; i < YT_NCHIPS; i++) {
        int w, x = yt_chip_x(i, &w);
        if (x + w > PW - 16) break;
        int act = yt_chip_active(i), hov = hover_what == 110 + i;
        rfill(x, y + 7, w, 30, 8, act ? C_TEXT : hov ? GREY(19) : GREY(21));
        text(x + 12, y + 14, yt_chips[i], s_len(yt_chips[i]), 1, act ? WHITE : C_TEXT, act);
    }
}

/* ------------------------------------------------------------ results -- */
static void yt_draw_results(void)
{
    yt_update_content();
    clamp_scroll();
    yt_grid_t g; yt_grid(&g);
    int body = yt_body_top();
    fill(0, body, PW, PH - STAT_H - body, WHITE);
    cx0 = 0; cy0 = body; cx1 = PW - SB_W; cy1 = PH - STAT_H;
    if (!yt_n) {
        const char *m1 = yt_query[0] ? "No videos found" : "Search to get started";
        text((PW - s_len(m1) * 16) / 2, body + 60, m1, s_len(m1), 2, C_TEXT, 0);
        const char *m2 = "YouTube returned no playable videos for this page. Try another search.";
        yt_wrap(32, body + 110, m2, PW - 64, 3, 20, GREY(10), 0);
    }
    for (int i = 0; i < yt_n; i++) {
        int x, y; yt_card_rect(&g, i, &x, &y);
        if (y + g.ch < cy0 || y > cy1) continue;
        yt_item_t *v = &yt[i];
        int hov = hover_what == 200 + i;
        if (hov) rfill(x - 6, y - 6, g.cw + 12, g.ch - 4, 12, GREY(22));
        yt_blit_thumb(v->px, x, y, g.cw, g.th, hov ? GREY(22) : WHITE);
        if (v->length[0]) {
            int lw = s_len(v->length) * 8 + 8;
            rfill(x + g.cw - lw - 6, y + g.th - 24, lw, 19, 4, 0);
            text(x + g.cw - lw - 2, y + g.th - 23, v->length, s_len(v->length), 1, WHITE, 0);
        }
        int ty = y + g.th + 10;
        /* round channel badge with its first letter */
        int bc = HBLUE(5) - (int)((u8)v->channel[0] % 3) * 8;
        rfill(x, ty, 32, 32, 16, bc);
        char l = v->channel[0] ? v->channel[0] : '?';
        if (l >= 'a' && l <= 'z') l = (char)(l - 32);
        text(x + 12, ty + 8, &l, 1, 1, WHITE, 1);
        int tx = x + 42, tw = g.cw - 44;
        yt_wrap(tx, ty, v->title, tw, 2, 18, C_TEXT, 1);
        yt_text(tx, ty + 40, v->channel, tw, GREY(9), 0);
        char meta[80]; meta[0] = 0;
        s_cat(meta, v->views, sizeof meta);
        if (v->views[0] && v->age[0]) { char dot[4] = { ' ', (char)0x81, ' ', 0 }; s_cat(meta, dot, sizeof meta); }
        s_cat(meta, v->age, sizeof meta);
        yt_text(tx, ty + 58, meta, tw, GREY(9), 0);
    }
    /* page scrollbar */
    clip_all();
    int tx = PW - SB_W, ty = body, th = PH - STAT_H - body;
    fill(tx, ty, SB_W, th, WHITE);
    int ms = max_scroll();
    if (ms > 0) {
        int bh = th * th / (content_h > th ? content_h : th); if (bh < 24) bh = 24;
        int by = ty + (th - bh) * scroll / ms;
        rfill(tx + 3, by, SB_W - 6, bh, 4, dragging ? GREY(10) : GREY(16));
    }
    yt_draw_chips();
    yt_draw_header();
}

/* ------------------------------------------------------------- watch -- */
static void yt_draw_controls(const yt_watch_t *w)
{
    int y = w->cy, x = w->lx, wd = w->lw;
    fill(x, y, wd, YT_CTRL_H, GREY(23));
    unsigned duration = media ? browser_media_duration(media) : 0;
    unsigned position = media ? browser_media_position(media, api->ms()) : 0;
    /* progress bar across the top of the control bar */
    fill(x, y + 2, wd, 4, hover_what == 123 ? GREY(16) : GREY(19));
    int done = duration ? (int)((unsigned long long)wd * position / duration) : 0;
    if (done > wd) done = wd;
    /* buffered (downloaded ahead) part, like the real player */
    int buf = done + media_buffer_px(wd, duration);
    if (buf > wd) buf = wd;
    if (buf > done) fill(x + done, y + 2, buf - done, 4, GREY(14));
    fill(x, y + 2, done, 4, HRED(6));
    if (done > 0) rfill(x + done - 5, y, 10, 8, 4, HRED(6));
    /* play / pause */
    int hov = hover_what == 120;
    rfill(x + 4, y + 9, 30, 28, 14, hov ? GREY(20) : GREY(23));
    if (media_paused || !media) yt_play_mark(x + 15, y + 15, 16, C_TEXT);
    else { fill(x + 13, y + 15, 4, 16, C_TEXT); fill(x + 21, y + 15, 4, 16, C_TEXT); }
    char a[6], b[6], line[20]; time_text(a, position); time_text(b, duration);
    line[0] = 0; s_cat(line, a, sizeof line); s_cat(line, " / ", sizeof line); s_cat(line, b, sizeof line);
    text(x + 44, y + 15, line, s_len(line), 1, C_TEXT, 0);
    /* status in the middle: audio or not */
    if (media && !browser_media_audio(media) && wd > 420)
        text(x + 160, y + 15, "(no sound device)", 17, 1, GREY(11), 0);
    if (wd > 360) {                               /* quality button */
        char q[16]; q[0] = 0;
        if (yt_quality == 0) s_cat(q, "Auto ", sizeof q);
        char hn[8]; app_itoa(yt_playing_height ? yt_playing_height : 360, hn);
        s_cat(q, hn, sizeof q); s_cat(q, "p", sizeof q);
        int qx = x + wd - 118; hov = hover_what == 124;
        rfill(qx, y + 9, 74, 28, 8, hov ? GREY(20) : GREY(23));
        int hd = yt_playing_height >= 720;
        text(qx + 37 - s_len(q) * 4, y + 15, q, s_len(q), 1, hd ? HRED(5) : C_TEXT, hd);
    }
    int fx = x + wd - 34; hov = hover_what == 121;
    rfill(fx - 6, y + 9, 30, 28, 8, hov ? GREY(20) : GREY(23));
    yt_full_icon(fx + 1, y + 15, C_TEXT);
}

static void yt_draw_list(const yt_watch_t *w)
{
    int max = yt_list_max_scroll(w);
    if (yt_lscroll > max) yt_lscroll = max;
    if (yt_lscroll < 0) yt_lscroll = 0;
    clip_all();
    text(w->rx, w->list_y0 - 24, "Up next", 7, 1, C_TEXT, 1);
    cx0 = w->rx - 8; cx1 = w->rx + w->rw + 8; cy0 = w->list_y0; cy1 = w->list_y1;
    if (!yt_n) yt_wrap(w->rx, w->list_y0 + 4, "No related videos were returned for this video.", w->rw, 3, 18, GREY(10), 0);
    for (int i = 0; i < yt_n; i++) {
        int y = w->list_y0 + i * w->rih - yt_lscroll;
        if (y + w->rih < cy0 || y > cy1) continue;
        yt_item_t *v = &yt[i];
        int hov = hover_what == 200 + i;
        if (hov) rfill(w->rx - 6, y - 4, w->rw + 12, w->rih, 10, GREY(22));
        yt_blit_thumb(v->px, w->rx, y, w->rtw, w->rth, hov ? GREY(22) : WHITE);
        if (v->length[0]) {
            int lw = s_len(v->length) * 8 + 6;
            rfill(w->rx + w->rtw - lw - 4, y + w->rth - 22, lw, 18, 4, 0);
            text(w->rx + w->rtw - lw - 1, y + w->rth - 21, v->length, s_len(v->length), 1, WHITE, 0);
        }
        int tx = w->rx + w->rtw + 10, tw = w->rw - w->rtw - 10;
        int tl = yt_wrap(tx, y, v->title, tw, 2, 17, C_TEXT, 1);
        yt_text(tx, y + tl * 17 + 3, v->channel, tw, GREY(9), 0);
        yt_text(tx, y + tl * 17 + 21, v->views, tw, GREY(9), 0);
    }
    clip_all();
    if (max > 0) {                          /* thin scroll indicator */
        int th = w->list_y1 - w->list_y0, bh = th * th / (th + max); if (bh < 20) bh = 20;
        int by = w->list_y0 + (th - bh) * yt_lscroll / max;
        rfill(w->rx + w->rw + 6, by, 4, bh, 2, GREY(17));
    }
}

static void yt_draw_watch(void)
{
    yt_watch_t w; yt_watch_geom(&w);
    int body = yt_body_top();
    fill(0, body, PW, PH - STAT_H - body, WHITE);
    clip_all();
    /* the video */
    if (media) browser_media_render(media, fb, PW, w.lx, w.vy, w.lw, w.vh);
    else fill(w.lx, w.vy, w.lw, w.vh, 0);
    if (media && media_paused) {                  /* big play mark when paused */
        int cxm = w.lx + w.lw / 2, cym = w.vy + w.vh / 2;
        rfill(cxm - 34, cym - 24, 68, 48, 12, HRED(6));
        yt_play_mark(cxm - 8, cym - 12, 24, WHITE);
    }
    media_draw_stats(w.lx, w.vy, w.lw, w.vh);
    yt_draw_controls(&w);
    /* title and channel */
    int y = w.ty;
    int tl = yt_wrap(w.lx, y, yt_w_title, w.lw, 2, 20, C_TEXT, 1);
    y += tl * 20 + 8;
    rfill(w.lx, y, 36, 36, 18, HBLUE(5));
    char l = yt_w_chan[0] ? yt_w_chan[0] : '?';
    if (l >= 'a' && l <= 'z') l = (char)(l - 32);
    text(w.lx + 14, y + 10, &l, 1, 1, WHITE, 1);
    yt_text(w.lx + 46, y + 1, yt_w_chan, w.lw - 46, C_TEXT, 1);
    yt_text(w.lx + 46, y + 19, yt_w_views, w.lw - 46, GREY(9), 0);
    y += 46;
    /* description card (wide layout: everything below the channel line) */
    if (w.wide && yt_w_desc[0] && PH - STAT_H - y > 60) {
        int dh = PH - STAT_H - 12 - y;
        rfill(w.lx, y, w.lw, dh, 12, GREY(22));
        cx0 = w.lx; cy0 = y; cx1 = w.lx + w.lw; cy1 = y + dh;
        yt_wrap(w.lx + 12, y + 10, yt_w_desc, w.lw - 24, (dh - 16) / 18, 18, C_TEXT, 0);
        clip_all();
    }
    if (!w.wide) fill(16, w.ry - 4, PW - 32, 1, GREY(21));
    yt_draw_list(&w);
    yt_draw_header();
}

static void yt_draw(void)
{
    if (yt_mode == 2 && yt_full) { draw_media_page(); return; }
    if (yt_mode == 1) yt_draw_results(); else yt_draw_watch();
}

/* -------------------------------------------------------------- input -- */
static void yt_hover(void)
{
    if (my < TOOL_H || my >= PH - STAT_H) return;
    if (yt_mode == 2 && yt_full) {
        if (in_rect(8, PH - STAT_H - MEDIA_CTRL_H + 5, 72, 25)) hover_what = 7;
        else if (in_rect(88, PH - STAT_H - MEDIA_CTRL_H + 5, 56, 25)) hover_what = 8;
        else if (media && in_rect(152, PH - STAT_H - MEDIA_CTRL_H + 4, media_bar_w(), 26)) hover_what = 130;
        else hover_what = 122;
        return;
    }
    int bx, by, bw, bh; yt_search_box_rect(&bx, &by, &bw, &bh);
    if (in_rect(bx + bw - 56, by, 56, bh)) { hover_what = 101; return; }
    if (in_rect(bx, by, bw, bh)) { hover_what = 100; return; }
    if (in_rect(16, TOOL_H + 8, 120, 36)) { hover_what = 102; return; }   /* logo: YouTube home */
    if (my < TOOL_H + YT_HEAD_H) return;
    if (yt_mode == 1) {
        if (my < TOOL_H + YT_HEAD_H + YT_CHIPS_H) {
            for (int i = 0; i < YT_NCHIPS; i++) {
                int w, x = yt_chip_x(i, &w);
                if (x + w > PW - 16) break;
                if (in_rect(x, TOOL_H + YT_HEAD_H + 7, w, 30)) { hover_what = 110 + i; return; }
            }
            return;
        }
        if (mx >= PW - SB_W) return;
        yt_grid_t g; yt_grid(&g);
        for (int i = 0; i < yt_n; i++) {
            int x, y; yt_card_rect(&g, i, &x, &y);
            if (in_rect(x - 6, y - 6, g.cw + 12, g.ch - 4)) { hover_what = 200 + i; return; }
        }
        return;
    }
    yt_watch_t w; yt_watch_geom(&w);
    if (media && in_rect(w.lx, w.cy - 3, w.lw, 11)) { hover_what = 123; return; }   /* seek bar */
    if (in_rect(w.lx + 4, w.cy + 9, 30, 28)) { hover_what = 120; return; }
    if (in_rect(w.lx + w.lw - 40, w.cy + 9, 30, 28)) { hover_what = 121; return; }
    if (w.lw > 360 && in_rect(w.lx + w.lw - 118, w.cy + 9, 74, 28)) { hover_what = 124; return; }  /* quality */
    if (in_rect(w.lx, w.vy, w.lw, w.vh)) { hover_what = 122; return; }
    if (my >= w.list_y0 && my < w.list_y1 && mx >= w.rx - 6 && mx < w.rx + w.rw + 6)
        for (int i = 0; i < yt_n; i++) {
            int y = w.list_y0 + i * w.rih - yt_lscroll;
            if (in_rect(w.rx - 6, y - 4, w.rw + 12, w.rih)) { hover_what = 200 + i; return; }
        }
}

static void yt_submit_search(void)
{
    yt_qfocus = 0;
    int i = 0; while (yt_q[i] == ' ') i++;
    if (!yt_q[i]) { need_draw = 1; return; }
    static char url[URLMAX];
    yt_search_url(yt_q + i, url, sizeof url);
    navigate(url, 1);
}
static void yt_open_chip(int i)
{
    static char url[URLMAX];
    if (i == 0) s_cpy(url, "https://www.youtube.com/", sizeof url);
    else yt_search_url(yt_chips[i], url, sizeof url);
    navigate(url, 1);
}

/* Quality: Auto -> 360p -> 480p -> 720p -> 1080p -> Auto.  The video is
 * reopened at the same position. */
static void yt_cycle_quality(void)
{
    static const int steps[] = { 0, 360, 480, 720, 1080 };
    int i = 0;
    for (int k = 0; k < 5; k++) if (steps[k] == yt_quality) i = k;
    yt_quality = steps[(i + 1) % 5];
    if (!yt_cur_id[0] || yt_mode != 2) { need_draw = 1; return; }
    yt_resume_ms = media ? browser_media_position(media, api->ms()) : 0;
    yt_force_progressive = 0;
    char wurl[80]; yt_watch_url(yt_cur_id, wurl, sizeof wurl);
    fetch_youtube(wurl, yt_cur_id);
    char msg[48]; msg[0] = 0;
    s_cat(msg, "Quality: ", sizeof msg);
    if (!yt_quality) s_cat(msg, "automatic", sizeof msg);
    else { char n[8]; app_itoa(yt_quality, n); s_cat(msg, n, sizeof msg); s_cat(msg, "p maximum", sizeof msg); }
    set_status(msg);
    need_draw = 1;
}

/* returns 1 when the click was handled */
static int yt_click(int button)
{
    int h = hover_what;
    if (button == 4) {                           /* middle click: new tab */
        if (h >= 200 && h < 200 + yt_n) {
            char url[80]; yt_watch_url(yt[h - 200].id, url, sizeof url);
            open_in_new_tab(url);
            return 1;
        }
        return 0;
    }
    if (h == 100) {
        yt_qfocus = 1; addr_focus = 0; ntp_focus = 0;
        s_cpy(yt_q, yt_query, sizeof yt_q);
        need_draw = 1; return 1;
    }
    yt_qfocus = 0;
    if (h == 101) { if (!yt_q[0]) s_cpy(yt_q, yt_query, sizeof yt_q); yt_submit_search(); return 1; }
    if (h == 102) { navigate("https://www.youtube.com/", 1); return 1; }
    if (h >= 110 && h < 110 + YT_NCHIPS) { yt_open_chip(h - 110); return 1; }
    if (h >= 200 && h < 200 + yt_n) {
        static char url[80]; yt_watch_url(yt[h - 200].id, url, sizeof url);
        navigate(url, 1); return 1;
    }
    if (h == 123 && media) {
        yt_watch_t w; yt_watch_geom(&w);
        int x = mx - w.lx; if (x < 0) x = 0; if (x > w.lw) x = w.lw;
        media_seek_to((unsigned)((unsigned long long)browser_media_duration(media) * (unsigned)x / (unsigned)(w.lw > 0 ? w.lw : 1)));
        return 1;
    }
    if (h == 124) { yt_cycle_quality(); return 1; }
    if (h == 130) { media_bar_click(); return 1; }
    if (h == 120 || (h == 122 && !yt_full)) { media_toggle(); return 1; }
    if (h == 121) { yt_full = 1; need_draw = 1; return 1; }
    if (yt_full && h == 122) { media_toggle(); return 1; }
    if (yt_full && h == 7) { media_toggle(); return 1; }
    if (yt_full && h == 8) { yt_full = 0; need_draw = 1; return 1; }
    if (yt_mode == 1 && mx >= PW - SB_W) return 0;  /* page scrollbar */
    return my >= TOOL_H && my < PH - STAT_H;      /* swallow clicks on empty space */
}

/* keyboard; returns 1 when the key was used */
static int yt_key(int k)
{
    if (yt_qfocus) {
        if (k == 27) { yt_qfocus = 0; need_draw = 1; return 1; }
        if (k == '\n' || k == '\r') { yt_submit_search(); return 1; }
        if (k == '\b' || k == 127) { int l = s_len(yt_q); if (l) yt_q[l - 1] = 0; need_draw = 1; return 1; }
        if (k >= 32 && k < 127) {
            int l = s_len(yt_q);
            if (l < (int)sizeof yt_q - 1) { yt_q[l] = (char)k; yt_q[l + 1] = 0; }
            need_draw = 1;
        }
        return 1;
    }
    if (k == '/') { yt_qfocus = 1; s_cpy(yt_q, "", sizeof yt_q); addr_focus = 0; need_draw = 1; return 1; }
    if (yt_mode == 2) {
        if (yt_full && k == 27) { yt_full = 0; need_draw = 1; return 1; }
        if (k == 'f' || k == 'F') { yt_full = !yt_full; need_draw = 1; return 1; }
        if (k == 'k' || k == 'K' || k == ' ') { media_toggle(); return 1; }
        if (k == KEY_LEFT) { media_seek_by(-5000); return 1; }
        if (k == KEY_RIGHT) { media_seek_by(5000); return 1; }
        if (k == 'j' || k == 'J') { media_seek_by(-10000); return 1; }
        if (k == 'l' || k == 'L') { media_seek_by(10000); return 1; }
        if (k >= '0' && k <= '9' && media) {          /* 0..9 = 0%..90%, like YouTube */
            media_seek_to((unsigned)((unsigned long long)browser_media_duration(media) * (unsigned)(k - '0') / 10));
            return 1;
        }
        if (k == 'q' || k == 'Q') { yt_cycle_quality(); return 1; }
        yt_watch_t w; yt_watch_geom(&w);
        if (k == KEY_DOWN) { yt_lscroll += 40; need_draw = 1; return 1; }
        if (k == KEY_UP) { yt_lscroll -= 40; need_draw = 1; return 1; }
        if (k == KEY_PGDN) { yt_lscroll += (w.list_y1 - w.list_y0) * 9 / 10; need_draw = 1; return 1; }
        if (k == KEY_PGUP) { yt_lscroll -= (w.list_y1 - w.list_y0) * 9 / 10; need_draw = 1; return 1; }
    }
    return 0;
}

static void yt_wheel(int wh)
{
    if (yt_mode == 2) { yt_lscroll -= wh * 48; need_draw = 1; }
    else { scroll -= wh * 48; clamp_scroll(); }
}

/* load one thumbnail per UI pass: visible cards first.  While a video is
 * playing the network belongs to the player, so the Up next pictures load
 * when it is paused or finished. */
static int yt_service_thumbs(void)
{
    if (!yt_mode || loading || !api->net_get) return 0;
    if (yt_mode == 2 && media && !media_paused && !browser_media_finished(media, api->ms())) return 0;
    int best = -1;
    if (yt_mode == 1) {
        yt_grid_t g; yt_grid(&g);
        for (int i = 0; i < yt_n && best < 0; i++) {
            if (yt[i].state) continue;
            int x, y; yt_card_rect(&g, i, &x, &y); (void)x;
            if (y + g.ch >= TOOL_H - view_h() && y <= PH + view_h()) best = i;
        }
    } else {
        for (int i = 0; i < yt_n && best < 0; i++) if (!yt[i].state) best = i;
    }
    if (best < 0) return 0;
    yt_load_thumb(best);
    return 1;
}

/* entering the results view from PYT1 data (fresh or from the page cache) */
static void yt_enter_results(const char *data, int len, const char *url)
{
    clear_page_dom(); clear_images();
    nitems = 0; nlinks = 0; nctrls = 0; nforms = 0; content_h = 0; scroll = 0; main_y = 0;
    page_bg = WHITE;
    yt_w_id[0] = 0;
    yt_load_records(data, len, 0);
    yt_mode = 1; yt_full = 0; yt_qfocus = 0;
    s_cpy(yt_q, yt_query, sizeof yt_q);
    if (yt_query[0]) { s_cpy(title, yt_query, sizeof title); s_cat(title, " - YouTube", sizeof title); }
    else s_cpy(title, "YouTube", sizeof title);
    (void)url;
    yt_update_content();
    char b[64], n[12]; app_itoa(yt_n, n);
    s_cpy(b, n, sizeof b); s_cat(b, yt_n == 1 ? " video" : " videos", sizeof b);
    set_status(b);
    need_draw = 1;
}

/* the watch page details, from the player JSON (already compacted) */
static void yt_set_details(const char *id, const char *json)
{
    s_cpy(yt_w_id, id, sizeof yt_w_id);
    yt_w_title[0] = yt_w_chan[0] = yt_w_views[0] = yt_w_desc[0] = 0;
    const char *d = s_find(json, "\"videoDetails\"");
    if (!d) return;
    static char raw[2400];
    raw[0] = 0; json_string_after(d, "title", raw, sizeof raw);
    yt_disp(raw, s_len(raw), yt_w_title, sizeof yt_w_title);
    raw[0] = 0; json_string_after(d, "author", raw, sizeof raw);
    yt_disp(raw, s_len(raw), yt_w_chan, sizeof yt_w_chan);
    raw[0] = 0; json_string_after(d, "viewCount", raw, sizeof raw);
    {   /* 93681328 -> 93,681,328 views */
        int n = 0; while (raw[n] >= '0' && raw[n] <= '9') n++;
        int o = 0;
        for (int i = 0; i < n && o < 36; i++) {
            yt_w_views[o++] = raw[i];
            if ((n - 1 - i) % 3 == 0 && i != n - 1) yt_w_views[o++] = ',';
        }
        yt_w_views[o] = 0;
        if (n) s_cat(yt_w_views, n == 1 && raw[0] == '1' ? " view" : " views", sizeof yt_w_views);
    }
    raw[0] = 0; json_string_after(d, "shortDescription", raw, sizeof raw);
    yt_disp(raw, s_len(raw), yt_w_desc, sizeof yt_w_desc);
    if (!yt_w_title[0]) s_cpy(yt_w_title, "YouTube video", sizeof yt_w_title);
}

/* the Up next list: YouTube's own related videos (youtubei/v1/next, mobile
 * web client), or videos found by the title when that list is empty */
static void yt_fetch_related(const char *raw_title)
{
    yt_clear();
    if (!api->net_post || !page_acquire()) return;
    char body[240]; body[0] = 0;
    s_cat(body, "{\"context\":{\"client\":{\"clientName\":\"MWEB\",\"clientVersion\":\"2.20261002.01.00\",\"hl\":\"en\",\"gl\":\"US\"}},\"videoId\":\"", sizeof body);
    s_cat(body, yt_w_id, sizeof body);
    s_cat(body, "\"}", sizeof body);
    set_status("Finding related videos..."); draw(); present();
    u32 got = 0; char st[64]; st[0] = 0;
    int r = api->net_post("https://www.youtube.com/youtubei/v1/next", body, (u32)s_len(body),
                          "application/json", page, PAGE_MAX - 1, &got, st, sizeof st);
    char *rec = (char *)malloc(48 * 1024);
    if (!rec) return;
    u32 rl = 0; int count = 0;
    if (r >= 0 && got > 0 && got < PAGE_MAX - 1) {
        page[got] = 0;
        if (browser_youtube_records(page, got, rec, 48 * 1024, &rl, &count) > 0)
            yt_load_records(rec, (int)rl, 1);
    }
    if (yt_n < 4 && raw_title && raw_title[0]) {
        static char url[URLMAX];
        char q[90]; s_cpy(q, raw_title, sizeof q);
        yt_search_url(q, url, sizeof url);
        got = 0; st[0] = 0;
        r = api->net_get(url, page, PAGE_MAX - 1, &got, st, sizeof st);
        if (r >= 0 && got > 0 && got < PAGE_MAX - 1) {
            page[got] = 0;
            int c2 = 0;
            if (browser_site_transform(url, page, got, rec, 48 * 1024, &rl, &c2) > 0)
                yt_load_records(rec, (int)rl, 1);
        }
    }
    free(rec);
}

/* a few Up next thumbnails before playback starts (afterwards the player
 * has the network to itself until it is paused) */
static void yt_preload_thumbs(int n)
{
    for (int i = 0; i < yt_n && i < n; i++) {
        if (yt[i].state) continue;
        set_status("Loading thumbnails..."); draw(); present();
        yt_load_thumb(i);
    }
}
