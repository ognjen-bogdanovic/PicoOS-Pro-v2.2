/* wl_list.h -- SysListView32, the list view of comctl32 (7-Zip's file panel,
 * installers' component lists, most "details" lists).  Included into
 * wl_user.c: it needs the window structure and the drawing helpers.
 * Written from the documented LVM_* messages and LVN_* notifications.
 * Every view (icons, small icons, list, details) is drawn as rows of text;
 * the details view adds the column header.  Items may hold their own text
 * or ask the program (LPSTR_TEXTCALLBACK, LVS_OWNERDATA) via LVN_GETDISPINFO. */

#define LV_ROW 18
#define LV_HDR 20
#define LV_SB  16
#define LV_CB  ((char *)-1)                 /* LPSTR_TEXTCALLBACK */

typedef struct { char **sub; int nsub; int image, indent; u32 lparam, state; } lvi_t;
typedef struct { char *text; int cx, fmt, sub; } lvc_t;
typedef struct {
    lvi_t *it; int n, cap;                   /* own items (not LVS_OWNERDATA) */
    u8 *st; int stcap;                       /* LVS_OWNERDATA: per item focus/select bits */
    int vcount;                              /* LVS_OWNERDATA: LVM_SETITEMCOUNT */
    lvc_t *col; int ncol, colcap;
    int top, xoff, focus, mark, wide, view, drag_sb;
    u32 xstyle, il[3], cbmask;
    char tbuf[264];
} lv_t;

static lv_t *lv_of(win_t *w)
{
    if (!w->extra || w->cbextra != -3) {
        w->extra = wl_alloc(sizeof(lv_t));
        w->cbextra = -3;                                 /* marks "list view data" */
        lv_t *t = (lv_t *)w->extra;
        t->focus = -1; t->mark = -1; t->view = -1;
        win_t *p = WP(w->parent);
        t->wide = (p && p->unicode) || w->unicode;
    }
    return (lv_t *)w->extra;
}
static int lv_owner(win_t *w) { return (w->style & 0x1000) != 0; }              /* LVS_OWNERDATA */
static int lv_count(win_t *w, lv_t *t) { return lv_owner(w) ? t->vcount : t->n; }
static int lv_view(win_t *w, lv_t *t) { return t->view >= 0 ? t->view : (int)(w->style & 3) == 1 ? 1 : (int)(w->style & 3) == 3 ? 3 : (int)(w->style & 3) == 2 ? 2 : 0; }
static int lv_details(win_t *w, lv_t *t) { return lv_view(w, t) == 1; }
static int lv_hdr(win_t *w, lv_t *t) { return lv_details(w, t) && !(w->style & 0x4000) ? LV_HDR : 0; }   /* LVS_NOCOLUMNHEADER */
static int lv_page(win_t *w, lv_t *t) { int cw, ch; client_size(w, &cw, &ch); int n = (ch - lv_hdr(w, t)) / LV_ROW; return n < 1 ? 1 : n; }
static u32 lv_state(win_t *w, lv_t *t, int i)
{
    if (i < 0 || i >= lv_count(w, t)) return 0;
    if (lv_owner(w)) return i < t->stcap ? t->st[i] : 0;
    return t->it[i].state;
}
static void lv_put_state(win_t *w, lv_t *t, int i, u32 s)
{
    if (lv_owner(w)) {
        if (i >= t->stcap) {
            int nc = t->stcap ? t->stcap : 64; while (nc <= i) nc *= 2;
            u8 *ns = wl_alloc((u32)nc); if (!ns) return;
            for (int k = 0; k < t->stcap; k++) ns[k] = t->st[k];
            wl_free(t->st); t->st = ns; t->stcap = nc;
        }
        t->st[i] = (u8)(s & 0xFF);
    } else t->it[i].state = s;
}
static LRESULT lv_send(win_t *w, u32 *nm)
{
    nm[0] = w->hwnd; nm[1] = w->id;
    return w->parent ? wl_send(w->parent, 0x4E, w->id, (LPARAM)nm) : 0;
}
/* NMLISTVIEW: NMHDR, iItem, iSubItem, uNewState, uOldState, uChanged, ptAction, lParam (+uKeyFlags) */
static LRESULT lv_notify(win_t *w, lv_t *t, int code, int item, int sub, u32 nst, u32 ost, u32 changed, int x, int y)
{
    u32 nm[12]; memset(nm, 0, sizeof nm);
    nm[2] = (u32)code; nm[3] = (u32)item; nm[4] = (u32)sub; nm[5] = nst; nm[6] = ost; nm[7] = changed;
    nm[8] = (u32)x; nm[9] = (u32)y;
    if (!lv_owner(w) && item >= 0 && item < t->n) nm[10] = t->it[item].lparam;
    return lv_send(w, nm);
}
/* the text of item i, column sub: its own, or asked from the program */
static const char *lv_text(win_t *w, lv_t *t, int i, int sub)
{
    const char *own = 0;
    int cb = lv_owner(w);
    if (!cb) {
        lvi_t *x = &t->it[i];
        own = sub < x->nsub ? x->sub[sub] : 0;
        /* a subitem that was never given text asks the program (as comctl32 does) */
        if (own == LV_CB || (!own && sub > 0)) cb = 1; else return own ? own : "";
    }
    u32 nm[20]; memset(nm, 0, sizeof nm);
    static WCHAR wb[264];
    t->tbuf[0] = 0; wb[0] = 0;
    nm[2] = (u32)(t->wide ? -177 : -150);                 /* LVN_GETDISPINFOW / A */
    nm[3] = 1; nm[4] = (u32)i; nm[5] = (u32)sub;          /* LVIF_TEXT */
    nm[8] = t->wide ? (u32)wb : (u32)t->tbuf; nm[9] = 260;
    if (!lv_owner(w)) nm[11] = t->it[i].lparam;
    lv_send(w, nm);
    const void *p = (const void *)nm[8];
    if (!p || p == (const void *)LV_CB) return "";
    if (t->wide) wl_w2a((const WCHAR *)p, -1, t->tbuf, 260);
    else if (p != t->tbuf) wl_strncpy0(t->tbuf, (const char *)p, 260);
    t->tbuf[259] = 0;
    return t->tbuf;
}
static void lv_set_text(lvi_t *x, int sub, u32 p, int wide)
{
    if (sub < 0 || sub > 63) return;
    if (sub >= x->nsub) {
        char **ns = wl_alloc((u32)(sub + 1) * sizeof(char *)); if (!ns) return;
        for (int k = 0; k < x->nsub; k++) ns[k] = x->sub[k];
        wl_free(x->sub); x->sub = ns; x->nsub = sub + 1;
    }
    if (x->sub[sub] != LV_CB) wl_free(x->sub[sub]);
    if (p == 0xFFFFFFFF) x->sub[sub] = LV_CB;
    else x->sub[sub] = p ? (wide ? wl_w2a_dup((const WCHAR *)p) : wl_strdup((const char *)p)) : 0;
}
static void lv_free_item(lvi_t *x)
{
    for (int k = 0; k < x->nsub; k++) if (x->sub[k] != LV_CB) wl_free(x->sub[k]);
    wl_free(x->sub); x->sub = 0; x->nsub = 0;
}
/* LVITEM: mask, iItem, iSubItem, state, stateMask, pszText, cchTextMax, iImage, lParam, iIndent */
static void lv_apply(win_t *w, lv_t *t, int i, const u32 *it, int wide, int notify);
static int lv_copy_text(lv_t *t, const char *s, u32 dst, int max, int wide)
{
    if (!dst || max <= 0) return 0;
    if (wide) { wl_a2w(s, -1, (WCHAR *)dst, max); ((WCHAR *)dst)[max - 1] = 0; int n = 0; while (((WCHAR *)dst)[n]) n++; return n; }
    wl_strncpy0((char *)dst, s, (u32)max); (void)t;
    return (int)wl_strlen((char *)dst);
}
static void lv_invalidate(win_t *w) { invalidate(w, 0, 0); }
static void lv_clamp_top(win_t *w, lv_t *t)
{
    int n = lv_count(w, t), pg = lv_page(w, t);
    if (t->top > n - pg) t->top = n - pg;
    if (t->top < 0) t->top = 0;
}
static void lv_ensure(win_t *w, lv_t *t, int i)
{
    int pg = lv_page(w, t);
    if (i < t->top) t->top = i;
    if (i >= t->top + pg) t->top = i - pg + 1;
    lv_clamp_top(w, t);
}
/* change the focus/select bits of one item, with LVN_ITEMCHANGING/CHANGED */
static int lv_change(win_t *w, lv_t *t, int i, u32 bits, u32 mask)
{
    u32 o = lv_state(w, t, i), nw = (o & ~mask) | (bits & mask);
    if (nw == o) return 0;
    if (!lv_owner(w) && lv_notify(w, t, -100, i, 0, nw, o, 8, 0, 0)) return 0;   /* LVN_ITEMCHANGING refused */
    lv_put_state(w, t, i, nw);
    if ((nw & 1) && !(o & 1)) {                                    /* only one focused item */
        int of = t->focus; t->focus = i;
        if (of >= 0 && of != i && (lv_state(w, t, of) & 1)) lv_change(w, t, of, 0, 1);
    }
    lv_notify(w, t, -101, i, 0, nw, o, 8, 0, 0);                   /* LVN_ITEMCHANGED */
    return 1;
}
static void lv_clear_sel(win_t *w, lv_t *t, int except)
{
    int n = lv_count(w, t);
    for (int i = 0; i < n; i++) if (i != except && (lv_state(w, t, i) & 2)) lv_change(w, t, i, 0, 2);
}
static void lv_select_one(win_t *w, lv_t *t, int i)
{
    if (i < 0 || i >= lv_count(w, t)) return;
    lv_clear_sel(w, t, i);
    lv_change(w, t, i, 3, 3);
    t->mark = i; t->focus = i;
    lv_ensure(w, t, i);
    lv_invalidate(w);
}
static void lv_apply(win_t *w, lv_t *t, int i, const u32 *it, int wide, int notify)
{
    u32 mask = it[0];
    if (!lv_owner(w) && i >= 0 && i < t->n) {
        lvi_t *x = &t->it[i];
        if (mask & 1) lv_set_text(x, (int)it[2], it[5], wide);
        if (it[2] == 0) {
            if (mask & 2) x->image = (int)it[7];
            if (mask & 4) x->lparam = it[8];
            if (mask & 0x10) x->indent = (int)it[9];
        }
    }
    if ((mask & 8) && it[2] == 0) {
        if (notify) lv_change(w, t, i, it[3], it[4]);
        else lv_put_state(w, t, i, (lv_state(w, t, i) & ~it[4]) | (it[3] & it[4]));
    }
}
static int lv_col_x(lv_t *t, int c) { int x = 0; for (int k = 0; k < c && k < t->ncol; k++) x += t->col[k].cx; return x; }
static int lv_total_w(lv_t *t) { return lv_col_x(t, t->ncol); }
static int lv_has_sb(win_t *w, lv_t *t) { return lv_count(w, t) > lv_page(w, t); }
static int lv_row_at(win_t *w, lv_t *t, int y)
{
    int hy = lv_hdr(w, t);
    if (y < hy) return -2;
    int i = t->top + (y - hy) / LV_ROW;
    return i < lv_count(w, t) ? i : -1;
}
static int lv_col_at(lv_t *t, int x)
{
    int cx = -t->xoff;
    for (int k = 0; k < t->ncol; k++) { if (x >= cx && x < cx + t->col[k].cx) return k; cx += t->col[k].cx; }
    return -1;
}
static void lv_paint(win_t *w, u32 into)
{
    lv_t *t = lv_of(w);
    u32 hdc; wl_surf_t s; int ox, oy; RECT c;
    if (into && wl_gdi_surface_of_dc(into, &s, &ox, &oy, &c)) hdc = 0;      /* WM_PRINTCLIENT */
    else ctl_surface(w, &hdc, &s, &ox, &oy, &c);
    int cw, ch; client_size(w, &cw, &ch);
    wl_fill(&s, &c, ox, oy, cw, ch, 0xFFFFFF);
    int det = lv_details(w, t), hh = lv_hdr(w, t), n = lv_count(w, t);
    int sb = lv_has_sb(w, t) ? LV_SB : 0, aw = cw - sb;
    RECT in = { ox, oy + hh, ox + aw, oy + ch };
    if (in.left < c.left) in.left = c.left;
    if (in.top < c.top) in.top = c.top;
    if (in.right > c.right) in.right = c.right;
    if (in.bottom > c.bottom) in.bottom = c.bottom;
    int focused = focus == w->hwnd;
    int full = det ? ((t->xstyle & 0x20) != 0 || 1) : 0;          /* LVS_EX_FULLROWSELECT: whole row always */
    int checks = (t->xstyle & 4) != 0;                              /* LVS_EX_CHECKBOXES */
    for (int i = t->top; i < n; i++) {
        int y = oy + hh + (i - t->top) * LV_ROW;
        if (y >= oy + ch) break;
        u32 st = lv_state(w, t, i);
        int sel = (st & 2) && (focused || (w->style & 8));          /* LVS_SHOWSELALWAYS */
        u32 bg = focused ? 0x000080 : 0xC8C8C8, fg = sel && focused ? 0xFFFFFF : 0;
        int x0 = ox + 2 - t->xoff;
        if (checks) {
            int on = ((lv_owner(w) ? 0 : t->it[i].state) >> 12) == 2;
            wl_fill(&s, &in, x0 + 1, y + 2, 13, 13, 0x404040);
            wl_fill(&s, &in, x0 + 2, y + 3, 11, 11, 0xFFFFFF);
            if (on) { for (int k = 0; k < 3; k++) wl_fill(&s, &in, x0 + 4 + k, y + 7 + k, 1, 3, 0); for (int k = 0; k < 4; k++) wl_fill(&s, &in, x0 + 7 + k, y + 8 - k, 1, 3, 0); }
            x0 += 16;
        }
        if (det && t->ncol > 0) {
            if (sel && full) wl_fill(&s, &in, x0, y, lv_total_w(t) - (checks ? 16 : 0) - 2, LV_ROW, bg);
            int cx = ox - t->xoff;
            for (int k = 0; k < t->ncol; k++) {
                int ww = t->col[k].cx;
                if (cx + ww > in.left && cx < in.right && ww > 4) {
                    const char *tx = lv_text(w, t, i, t->col[k].sub);
                    int len = (int)wl_strlen(tx), tw = wl_text_w(tx, len, 1);
                    int tx0 = cx + 4 + (k == 0 && checks ? 16 : 0);
                    int fmt = t->col[k].fmt & 3;
                    if (fmt == 1 && k) tx0 = cx + ww - 4 - tw;            /* LVCFMT_RIGHT */
                    else if (fmt == 2 && k) tx0 = cx + (ww - tw) / 2;     /* LVCFMT_CENTER */
                    RECT tc = { cx + 2, y, cx + ww - 2, y + LV_ROW };
                    if (tc.left < in.left) tc.left = in.left;
                    if (tc.top < in.top) tc.top = in.top;
                    if (tc.right > in.right) tc.right = in.right;
                    if (tc.bottom > in.bottom) tc.bottom = in.bottom;
                    if (tc.right > tc.left && tc.bottom > tc.top) wl_text(&s, &tc, tx0, y + 1, tx, len, fg, 1, 1);
                }
                cx += ww;
            }
        } else {
            const char *tx = lv_text(w, t, i, 0);
            int len = (int)wl_strlen(tx), tw = wl_text_w(tx, len, 1);
            if (sel) wl_fill(&s, &in, x0, y, tw + 6, LV_ROW, bg);
            wl_text(&s, &in, x0 + 3, y + 1, tx, len, fg, 1, 1);
        }
        if (focused && (st & 1) && (st & 2) == 0) {                     /* focus without selection: a frame */
            wl_fill(&s, &in, ox, y, aw, 1, 0x808080); wl_fill(&s, &in, ox, y + LV_ROW - 1, aw, 1, 0x808080);
        }
    }
    if (hh) {                                                            /* the column header */
        RECT hc = { ox, oy, ox + aw, oy + hh };
        if (hc.left < c.left) hc.left = c.left;
        if (hc.top < c.top) hc.top = c.top;
        if (hc.right > c.right) hc.right = c.right;
        if (hc.bottom > c.bottom) hc.bottom = c.bottom;
        wl_fill(&s, &hc, ox, oy, aw, hh, 0xE8E8E8);
        wl_fill(&s, &hc, ox, oy + hh - 1, aw, 1, 0xA0A0A0);
        int cx = ox - t->xoff;
        for (int k = 0; k < t->ncol; k++) {
            int ww = t->col[k].cx;
            const char *tx = t->col[k].text ? t->col[k].text : "";
            RECT tc = { cx + 2, oy, cx + ww - 3, oy + hh };
            if (tc.left < hc.left) tc.left = hc.left;
            if (tc.right > hc.right) tc.right = hc.right;
            tc.top = hc.top; tc.bottom = hc.bottom;
            if (tc.right > tc.left) wl_text(&s, &tc, cx + 5, oy + (hh - 16) / 2, tx, (int)wl_strlen(tx), 0, 1, 1);
            wl_fill(&s, &hc, cx + ww - 1, oy + 3, 1, hh - 6, 0xA0A0A0);
            cx += ww;
        }
    }
    if (sb) {                                                            /* the vertical scroll bar */
        int sx = ox + cw - LV_SB, sy = oy + hh, sh = ch - hh;
        wl_fill(&s, &c, sx, sy, LV_SB, sh, 0xE0E0E0);
        wl_fill(&s, &c, sx, sy, LV_SB, LV_SB, 0xC0C0C0); wl_frame3d(&s, &c, sx, sy, LV_SB, LV_SB, 0);
        wl_fill(&s, &c, sx, sy + sh - LV_SB, LV_SB, LV_SB, 0xC0C0C0); wl_frame3d(&s, &c, sx, sy + sh - LV_SB, LV_SB, LV_SB, 0);
        for (int k = 0; k < 4; k++) { wl_fill(&s, &c, sx + 8 - k, sy + 6 + k, 1 + 2 * k, 1, 0); wl_fill(&s, &c, sx + 8 - k, sy + sh - 6 - k, 1 + 2 * k, 1, 0); }
        int track = sh - 2 * LV_SB, pg = lv_page(w, t);
        if (track > 8 && n > 0) {
            int th = track * pg / n; if (th < 10) th = 10; if (th > track) th = track;
            int range = n - pg; int ty = range > 0 ? (track - th) * t->top / range : 0;
            wl_fill(&s, &c, sx, sy + LV_SB + ty, LV_SB, th, 0xC0C0C0);
            wl_frame3d(&s, &c, sx, sy + LV_SB + ty, LV_SB, th, 0);
        }
    }
    if (hdc) wl_dc_release(hdc);
    wl_ui_dirty();
}
static int lv_find(win_t *w, lv_t *t, int start, const u32 *fi, int wide)
{
    int n = lv_count(w, t);
    u32 f = fi[0];
    char want[128] = "";
    if ((f & 2) && fi[1]) { if (wide) wl_w2a((const WCHAR *)fi[1], -1, want, 128); else wl_strncpy0(want, (const char *)fi[1], 128); }
    int wl = (int)wl_strlen(want);
    for (int k = 0; k < n; k++) {
        int i = start + 1 + k;
        if (i >= n) { if (!(f & 0x20)) break; i -= n; }                 /* LVFI_WRAP */
        if (f & 1) { if (!lv_owner(w) && t->it[i].lparam == fi[2]) return i; continue; }
        if (f & 2) {
            const char *tx = lv_text(w, t, i, 0);
            if ((f & 8) ? !wl_strnicmp(tx, want, (u32)wl) : !wl_stricmp(tx, want)) return i;
        }
    }
    return -1;
}
static void lv_sort(win_t *w, lv_t *t, u32 fn, u32 param, int ex)
{
    typedef int (WINAPI *cmp_t)(u32, u32, u32);
    cmp_t cmp = (cmp_t)fn;
    if (!cmp || lv_owner(w)) return;
    for (int i = 1; i < t->n; i++) {
        for (int j = i; j > 0; j--) {
            int r = ex ? cmp((u32)(j - 1), (u32)j, param) : cmp(t->it[j - 1].lparam, t->it[j].lparam, param);
            if (r <= 0) break;
            lvi_t x = t->it[j]; t->it[j] = t->it[j - 1]; t->it[j - 1] = x;
        }
    }
    t->focus = -1;
    for (int i = 0; i < t->n; i++) if (t->it[i].state & 1) t->focus = i;
    lv_invalidate(w);
}
static void lv_activate(win_t *w, lv_t *t, int code, int i, int x, int y)
{
    u32 nm[12]; memset(nm, 0, sizeof nm);
    nm[2] = (u32)code; nm[3] = (u32)i; nm[8] = (u32)x; nm[9] = (u32)y;
    if (!lv_owner(w) && i >= 0 && i < t->n) nm[10] = t->it[i].lparam;
    lv_send(w, nm);
}
static void lv_context(win_t *w, int x, int y)
{
    typedef u32 (WINAPI *c2s_t)(u32, POINT *);
    c2s_t c2s = (c2s_t)wl_builtin("user32.dll", "ClientToScreen");
    POINT p = { x, y };
    if (c2s) c2s(w->hwnd, &p);
    if (w->parent) wl_send(w->parent, 0x7B, w->hwnd, MKLONG(p.x, p.y));   /* WM_CONTEXTMENU */
}
static LRESULT WINAPI list_proc(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    win_t *w = WP(h);
    if (!w) return 0;
    lv_t *t = lv_of(w);
    int n = lv_count(w, t);
    switch (m) {
    case WM_PAINT: { u32 ps[16]; begin_paint_struct(w, ps, 0); wl_dc_release(ps[0]); lv_paint(w, 0); return 0; }
    case 0x317: case 0x318: lv_paint(w, (u32)wp); return 0;                  /* WM_PRINT / WM_PRINTCLIENT */
    case WM_ERASEBKGND: return 1;
    case WM_DESTROY:
        if (!lv_owner(w)) { for (int i = 0; i < t->n; i++) lv_free_item(&t->it[i]); }
        wl_free(t->it); t->it = 0; t->n = t->cap = 0;
        for (int k = 0; k < t->ncol; k++) wl_free(t->col[k].text);
        wl_free(t->col); t->col = 0; t->ncol = 0;
        wl_free(t->st); t->st = 0; t->stcap = 0;
        return 0;
    case WM_SETFOCUS: case WM_KILLFOCUS: {
        u32 nm[3] = { 0, 0, (u32)(m == WM_SETFOCUS ? -7 : -8) };          /* NM_SETFOCUS / NM_KILLFOCUS */
        lv_send(w, nm);
        lv_invalidate(w);
        return 0; }
    case WM_SIZE: lv_clamp_top(w, t); return 0;
    case WM_GETDLGCODE: return 0x1 | 0x80;                                /* arrows, chars */
    case 0x2005: { int o = t->wide; t->wide = wp != 0; return o; }       /* CCM_SETUNICODEFORMAT */
    case 0x2006: return t->wide;
    case 0x2007: return 6;                                               /* CCM_SETVERSION */
    case 0x2008: return 6;
    case 0x1000: return 0xFFFFFF;                                        /* LVM_GETBKCOLOR */
    case 0x1001: case 0x1024: case 0x1026: return 1;                     /* LVM_SETBKCOLOR / TEXTCOLOR / TEXTBKCOLOR */
    case 0x1023: return 0;
    case 0x1025: return 0xFFFFFF;
    case 0x1002: return wp < 3 ? t->il[wp] : 0;                          /* LVM_GETIMAGELIST */
    case 0x1003: { if (wp >= 3) return 0; u32 o = t->il[wp]; t->il[wp] = lp; return o; }
    case 0x1004: return (LRESULT)n;                                      /* LVM_GETITEMCOUNT */
    case 0x1005: case 0x104B: {                                          /* LVM_GETITEMA / W */
        u32 *it = (u32 *)lp; int i = (int)it[1], wide = m == 0x104B;
        if (i < 0 || i >= n) return 0;
        if (it[0] & 1) lv_copy_text(t, lv_text(w, t, i, (int)it[2]), it[5], (int)it[6], wide);
        if (!lv_owner(w)) {
            if (it[0] & 2) it[7] = (u32)t->it[i].image;
            if (it[0] & 4) it[8] = t->it[i].lparam;
            if (it[0] & 0x10) it[9] = (u32)t->it[i].indent;
        }
        if (it[0] & 8) it[3] = lv_state(w, t, i) & it[4];
        return 1; }
    case 0x1006: case 0x104C: {                                          /* LVM_SETITEMA / W */
        u32 *it = (u32 *)lp; int i = (int)it[1];
        if (m == 0x104C) t->wide = 1;
        if (i < 0 || i >= n) return 0;
        lv_apply(w, t, i, it, m == 0x104C, 1);
        lv_invalidate(w);
        return 1; }
    case 0x1007: case 0x104D: {                                          /* LVM_INSERTITEMA / W */
        const u32 *it = (const u32 *)lp;
        if (m == 0x104D) t->wide = 1;
        if (lv_owner(w) || !it) return -1;
        if (t->n == t->cap) {
            int nc = t->cap ? t->cap * 2 : 32;
            lvi_t *ni = wl_alloc((u32)nc * sizeof(lvi_t)); if (!ni) return -1;
            for (int k = 0; k < t->n; k++) ni[k] = t->it[k];
            wl_free(t->it); t->it = ni; t->cap = nc;
        }
        int i = (int)it[1];
        if (i < 0 || i > t->n) i = t->n;
        lvi_t x; memset(&x, 0, sizeof x);
        if (it[0] & 1) lv_set_text(&x, 0, it[5], m == 0x104D);
        if (it[0] & 2) x.image = (int)it[7];
        if (it[0] & 4) x.lparam = it[8];
        if (it[0] & 0x10) x.indent = (int)it[9];
        if (it[0] & 8) x.state = it[3] & it[4];
        if (w->style & 0x30) {                                           /* LVS_SORTASCENDING / DESCENDING */
            const char *a = x.nsub && x.sub[0] && x.sub[0] != LV_CB ? x.sub[0] : "";
            i = 0;
            while (i < t->n) {
                const char *b = t->it[i].nsub && t->it[i].sub[0] && t->it[i].sub[0] != LV_CB ? t->it[i].sub[0] : "";
                int r = wl_stricmp(a, b);
                if ((w->style & 0x10) ? r < 0 : r > 0) break;
                i++;
            }
        }
        for (int k = t->n; k > i; k--) t->it[k] = t->it[k - 1];
        t->it[i] = x; t->n++;
        if (t->focus >= i) t->focus++;
        if (t->mark >= i) t->mark++;
        if (x.state & 1) t->focus = i;
        lv_notify(w, t, -102, i, 0, 0, 0, 0, 0, 0);                      /* LVN_INSERTITEM */
        lv_invalidate(w);
        return i; }
    case 0x1008: {                                                       /* LVM_DELETEITEM */
        int i = (int)wp;
        if (lv_owner(w) || i < 0 || i >= t->n) return 0;
        lv_notify(w, t, -103, i, 0, 0, 0, 0, 0, 0);                      /* LVN_DELETEITEM */
        lv_free_item(&t->it[i]);
        for (int k = i; k < t->n - 1; k++) t->it[k] = t->it[k + 1];
        t->n--;
        if (t->focus == i) t->focus = -1; else if (t->focus > i) t->focus--;
        if (t->mark == i) t->mark = -1; else if (t->mark > i) t->mark--;
        lv_clamp_top(w, t);
        lv_invalidate(w);
        return 1; }
    case 0x1009: {                                                       /* LVM_DELETEALLITEMS */
        if (!lv_owner(w)) {
            if (!lv_notify(w, t, -104, -1, 0, 0, 0, 0, 0, 0))             /* LVN_DELETEALLITEMS: FALSE = one by one */
                for (int i = 0; i < t->n; i++) lv_notify(w, t, -103, i, 0, 0, 0, 0, 0, 0);
            for (int i = 0; i < t->n; i++) lv_free_item(&t->it[i]);
            t->n = 0;
        } else { t->vcount = 0; for (int i = 0; i < t->stcap; i++) t->st[i] = 0; }
        t->top = 0; t->focus = -1; t->mark = -1;
        lv_invalidate(w);
        return 1; }
    case 0x100A: return t->cbmask;                                       /* LVM_GETCALLBACKMASK */
    case 0x100B: t->cbmask = wp; return 1;
    case 0x100C: {                                                       /* LVM_GETNEXTITEM */
        int st = (int)wp; u32 f = (u32)lp;
        if (f & 0x100) return st > 0 ? st - 1 : -1;                      /* LVNI_ABOVE */
        if (f & 0x200) return st + 1 < n ? st + 1 : -1;                  /* LVNI_BELOW */
        u32 need = f & 3;
        if (need == 1 && t->focus > st && t->focus < n && (lv_state(w, t, t->focus) & 1)) return t->focus;
        for (int i = st < 0 ? 0 : st + 1; i < n; i++) if ((lv_state(w, t, i) & need) == need) return i;
        return -1; }
    case 0x100D: case 0x1053: return lv_find(w, t, (int)wp, (const u32 *)lp, m == 0x1053);   /* LVM_FINDITEM */
    case 0x100E: case 0x1038: {                                          /* LVM_GETITEMRECT / LVM_GETSUBITEMRECT */
        RECT *r = (RECT *)lp; int i = (int)wp;
        if (!r || i < 0 || i >= n) return 0;
        int cw, ch; client_size(w, &cw, &ch);
        int y = lv_hdr(w, t) + (i - t->top) * LV_ROW;
        int sub = m == 0x1038 ? r->top : 0, code = r->left;
        r->top = y; r->bottom = y + LV_ROW;
        if (m == 0x1038 && sub > 0 && sub < t->ncol) { r->left = lv_col_x(t, sub) - t->xoff; r->right = r->left + t->col[sub].cx; }
        else {
            r->left = -t->xoff; r->right = lv_details(w, t) && t->ncol ? lv_total_w(t) - t->xoff : cw;
            if (code == 1) r->right = r->left + 16;                        /* LVIR_ICON */
            else if (code == 2 && t->ncol) { r->left += 2; if (lv_details(w, t)) r->right = r->left + t->col[0].cx; }   /* LVIR_LABEL */
        }
        return 1; }
    case 0x100F: return 1;                                               /* LVM_SETITEMPOSITION */
    case 0x1010: { POINT *p = (POINT *)lp; if (!p) return 0; p->x = 0; p->y = lv_hdr(w, t) + ((int)wp - t->top) * LV_ROW; return 1; }
    case 0x1011: case 0x1057: {                                          /* LVM_GETSTRINGWIDTHA / W */
        char b[256] = "";
        if (lp) { if (m == 0x1057) wl_w2a((const WCHAR *)lp, -1, b, 256); else wl_strncpy0(b, (const char *)lp, 256); }
        return wl_text_w(b, (int)wl_strlen(b), 1); }
    case 0x1012: case 0x1039: {                                          /* LVM_HITTEST / LVM_SUBITEMHITTEST */
        u32 *hi = (u32 *)lp; if (!hi) return -1;
        int x = (int)hi[0], y = (int)hi[1];
        int i = lv_row_at(w, t, y);
        int cw, ch; client_size(w, &cw, &ch);
        if (i < 0 || x < 0 || x >= cw) { hi[2] = i == -2 ? 8 : 1; hi[3] = (u32)-1; if (m == 0x1039) hi[4] = 0; return -1; }   /* LVHT_ABOVE / NOWHERE */
        hi[2] = 4; hi[3] = (u32)i;                                       /* LVHT_ONITEMLABEL */
        if (m == 0x1039) { int c = lv_col_at(t, x); hi[4] = (u32)(c < 0 ? 0 : t->col[c].sub); }
        return i; }
    case 0x1013: if ((int)wp >= 0 && (int)wp < n) { lv_ensure(w, t, (int)wp); lv_invalidate(w); } return 1;   /* LVM_ENSUREVISIBLE */
    case 0x1014: {                                                       /* LVM_SCROLL */
        t->xoff += (int)wp; if (t->xoff < 0) t->xoff = 0;
        t->top += (int)lp / LV_ROW; lv_clamp_top(w, t);
        lv_invalidate(w); return 1; }
    case 0x1015: case 0x102A: case 0x1016: lv_invalidate(w); return 1;  /* LVM_REDRAWITEMS / UPDATE / ARRANGE */
    case 0x1017: case 0x1076: return 0;                                  /* LVM_EDITLABEL */
    case 0x1018: return 0;                                               /* LVM_GETEDITCONTROL */
    case 0x1019: case 0x105F: {                                          /* LVM_GETCOLUMNA / W */
        u32 *c = (u32 *)lp; int k = (int)wp;
        if (!c || k < 0 || k >= t->ncol) return 0;
        if (c[0] & 1) c[1] = (u32)t->col[k].fmt;
        if (c[0] & 2) c[2] = (u32)t->col[k].cx;
        if (c[0] & 4) lv_copy_text(t, t->col[k].text ? t->col[k].text : "", c[3], (int)c[4], m == 0x105F);
        if (c[0] & 8) c[5] = (u32)t->col[k].sub;
        if (c[0] & 0x20) c[7] = (u32)k;
        return 1; }
    case 0x101A: case 0x1060: case 0x101B: case 0x1061: {               /* LVM_SETCOLUMN / LVM_INSERTCOLUMN (A / W) */
        const u32 *c = (const u32 *)lp; int k = (int)wp;
        int wide = m == 0x1060 || m == 0x1061, ins = m == 0x101B || m == 0x1061;
        if (wide) t->wide = 1;
        if (!c) return -1;
        if (ins) {
            if (t->ncol == t->colcap) {
                int nc = t->colcap ? t->colcap * 2 : 8;
                lvc_t *ncl = wl_alloc((u32)nc * sizeof(lvc_t)); if (!ncl) return -1;
                for (int q = 0; q < t->ncol; q++) ncl[q] = t->col[q];
                wl_free(t->col); t->col = ncl; t->colcap = nc;
            }
            if (k < 0 || k > t->ncol) k = t->ncol;
            for (int q = t->ncol; q > k; q--) t->col[q] = t->col[q - 1];
            memset(&t->col[k], 0, sizeof(lvc_t));
            t->col[k].cx = 100; t->col[k].sub = k;
            t->ncol++;
        } else if (k < 0 || k >= t->ncol) return 0;
        lvc_t *cl = &t->col[k];
        if (c[0] & 1) cl->fmt = (int)c[1];
        if (c[0] & 2) cl->cx = (int)c[2] < 0 ? 100 : (int)c[2];
        if (c[0] & 4) { wl_free(cl->text); cl->text = c[3] && c[3] != 0xFFFFFFFF ? (wide ? wl_w2a_dup((const WCHAR *)c[3]) : wl_strdup((const char *)c[3])) : 0; }
        if (c[0] & 8) cl->sub = (int)c[5];
        lv_invalidate(w);
        return ins ? k : 1; }
    case 0x101C: {                                                       /* LVM_DELETECOLUMN */
        int k = (int)wp;
        if (k < 0 || k >= t->ncol) return 0;
        wl_free(t->col[k].text);
        for (int q = k; q < t->ncol - 1; q++) t->col[q] = t->col[q + 1];
        t->ncol--;
        lv_invalidate(w);
        return 1; }
    case 0x101D: { int k = (int)wp; if (!lv_details(w, t)) return 200; return k >= 0 && k < t->ncol ? t->col[k].cx : 0; }   /* LVM_GETCOLUMNWIDTH */
    case 0x101E: {                                                       /* LVM_SETCOLUMNWIDTH */
        int k = (int)wp, cx = (s16)LO16(lp);
        if (k < 0 || k >= t->ncol) return 0;
        if (cx == -1 || cx == -2) {                                      /* LVSCW_AUTOSIZE / _USEHEADER */
            int best = cx == -2 && t->col[k].text ? wl_text_w(t->col[k].text, (int)wl_strlen(t->col[k].text), 1) + 12 : 20;
            for (int i = 0; i < n && i < 500; i++) { const char *tx = lv_text(w, t, i, t->col[k].sub); int tw = wl_text_w(tx, (int)wl_strlen(tx), 1) + 12; if (tw > best) best = tw; }
            if (cx == -2 && k == t->ncol - 1) { int cw, ch; client_size(w, &cw, &ch); int rest = cw - lv_col_x(t, k); if (rest > best) best = rest; }
            cx = best;
        }
        t->col[k].cx = cx;
        lv_invalidate(w);
        return 1; }
    case 0x101F: return 0;                                               /* LVM_GETHEADER */
    case 0x1021: return 0;                                               /* LVM_CREATEDRAGIMAGE */
    case 0x1022: case 0x1029: { RECT *r = (RECT *)lp; if (r) { r->left = r->top = 0; r->right = lv_total_w(t); r->bottom = n * LV_ROW; } return 1; }   /* LVM_GETVIEWRECT / ORIGIN */
    case 0x1027: return t->top;                                          /* LVM_GETTOPINDEX */
    case 0x1028: return lv_page(w, t);                                   /* LVM_GETCOUNTPERPAGE */
    case 0x102B: {                                                       /* LVM_SETITEMSTATE */
        const u32 *it = (const u32 *)lp; int i = (int)wp;
        if (!it) return 0;
        if (i == -1) { for (int k = 0; k < n; k++) lv_change(w, t, k, it[3], it[4]); }
        else if (i >= 0 && i < n) {
            if (!lv_owner(w) && (it[4] & 0xF000)) t->it[i].state = (t->it[i].state & ~0xF000u) | (it[3] & 0xF000);
            lv_change(w, t, i, it[3], it[4] & 0xFF);
            if ((it[3] & it[4] & 2)) t->mark = i;
        }
        lv_invalidate(w);
        return 1; }
    case 0x102C: return (LRESULT)(lv_state(w, t, (int)wp) & (u32)lp);   /* LVM_GETITEMSTATE */
    case 0x102D: case 0x1073: {                                          /* LVM_GETITEMTEXTA / W */
        u32 *it = (u32 *)lp; int i = (int)wp;
        if (!it || i < 0 || i >= n) return 0;
        return lv_copy_text(t, lv_text(w, t, i, (int)it[2]), it[5], (int)it[6], m == 0x1073); }
    case 0x102E: case 0x1074: {                                          /* LVM_SETITEMTEXTA / W */
        u32 *it = (u32 *)lp; int i = (int)wp;
        if (m == 0x1074) t->wide = 1;
        if (!it || lv_owner(w) || i < 0 || i >= n) return 0;
        lv_set_text(&t->it[i], (int)it[2], it[5], m == 0x1074);
        lv_invalidate(w);
        return 1; }
    case 0x102F:                                                         /* LVM_SETITEMCOUNT */
        if (lv_owner(w)) {
            t->vcount = (int)wp < 0 ? 0 : (int)wp;
            if (t->vcount) lv_put_state(w, t, t->vcount - 1, lv_state(w, t, t->vcount - 1));
            for (int i = t->vcount; i < t->stcap; i++) t->st[i] = 0;
            if (t->focus >= t->vcount) t->focus = -1;
            lv_clamp_top(w, t);
            lv_invalidate(w);
        }
        return 1;
    case 0x1030: lv_sort(w, t, (u32)lp, (u32)wp, 0); return 1;           /* LVM_SORTITEMS */
    case 0x1051: lv_sort(w, t, (u32)lp, (u32)wp, 1); return 1;           /* LVM_SORTITEMSEX */
    case 0x1032: { int c = 0; for (int i = 0; i < n; i++) if (lv_state(w, t, i) & 2) c++; return c; }   /* LVM_GETSELECTEDCOUNT */
    case 0x1033: return MKLONG(lv_details(w, t) ? lv_total_w(t) : 200, LV_ROW);   /* LVM_GETITEMSPACING */
    case 0x1036: { u32 o = t->xstyle, mk = wp ? (u32)wp : 0xFFFFFFFFu; t->xstyle = (t->xstyle & ~mk) | ((u32)lp & mk); lv_invalidate(w); return o; }   /* LVM_SETEXTENDEDLISTVIEWSTYLE */
    case 0x1037: return t->xstyle;
    case 0x103A: return 1;                                               /* LVM_SETCOLUMNORDERARRAY */
    case 0x103B: { int *a = (int *)lp; if (!a) return 0; for (int k = 0; k < (int)wp && k < t->ncol; k++) a[k] = k; return 1; }
    case 0x103C: return -1;                                              /* LVM_SETHOTITEM */
    case 0x103D: return -1;
    case 0x1040: return MKLONG(lv_total_w(t), (n + 1) * LV_ROW);         /* LVM_APPROXIMATEVIEWRECT */
    case 0x1042: return t->mark;                                         /* LVM_GETSELECTIONMARK */
    case 0x1043: { int o = t->mark; t->mark = (int)lp; return o; }
    case 0x108E: {                                                       /* LVM_SETVIEW */
        int v = (int)wp; if (v < 0 || v > 4) return -1;
        t->view = v == 4 ? 1 : v; lv_invalidate(w); return 1; }
    case 0x108F: return lv_view(w, t);                                   /* LVM_GETVIEW */
    case 0x10B6: return (int)wp >= t->top && (int)wp < t->top + lv_page(w, t);   /* LVM_ISITEMVISIBLE */
    case 0x109D: return -1;                                              /* LVM_ENABLEGROUPVIEW: not supported */
    case 0x10A0: return 0;                                               /* LVM_ISGROUPVIEWENABLED */
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_RBUTTONDOWN: {
        set_focus(h);
        int x = (s16)LO16(lp), y = (s16)HI16(lp);
        int cw, ch; client_size(w, &cw, &ch);
        if (lv_has_sb(w, t) && x >= cw - LV_SB && m != WM_RBUTTONDOWN) {   /* the scroll bar */
            int hy = lv_hdr(w, t), sh = ch - hy, yy = y - hy, pg = lv_page(w, t);
            if (yy < LV_SB) t->top--;
            else if (yy >= sh - LV_SB) t->top++;
            else {
                int track = sh - 2 * LV_SB, range = n - pg;
                int th = track * pg / (n ? n : 1); if (th < 10) th = 10;
                int ty = range > 0 ? (track - th) * t->top / range : 0;
                if (yy - LV_SB < ty) t->top -= pg;
                else if (yy - LV_SB >= ty + th) t->top += pg;
                else { t->drag_sb = 1; capture = h; }
            }
            lv_clamp_top(w, t);
            lv_invalidate(w);
            return 0;
        }
        int i = lv_row_at(w, t, y);
        if (i == -2) {                                                   /* the header: LVN_COLUMNCLICK */
            int c = lv_col_at(t, x);
            if (c >= 0 && m == WM_LBUTTONDOWN) lv_notify(w, t, -108, -1, c, 0, 0, 0, 0, 0);
            return 0;
        }
        int ctrl = wl_vk_down[0x11], shift = wl_vk_down[0x10], single = (w->style & 4) != 0;   /* LVS_SINGLESEL */
        if (i >= 0 && (t->xstyle & 4) && !lv_owner(w) && x < 18 && m == WM_LBUTTONDOWN) {   /* checkbox */
            u32 o = t->it[i].state, s2 = ((o >> 12) == 2 ? 1u : 2u) << 12;
            t->it[i].state = (o & ~0xF000u) | s2;
            lv_notify(w, t, -101, i, 0, t->it[i].state, o, 8, x, y);
            lv_invalidate(w);
            return 0;
        }
        if (m == WM_RBUTTONDOWN) {
            if (i >= 0 && !(lv_state(w, t, i) & 2)) lv_select_one(w, t, i);
            return 0;
        }
        if (i < 0) { if (!ctrl && !shift) lv_clear_sel(w, t, -1); lv_invalidate(w); }
        else if (ctrl && !single && m == WM_LBUTTONDOWN) { lv_change(w, t, i, (lv_state(w, t, i) ^ 2) | 1, 3); t->mark = i; t->focus = i; lv_invalidate(w); }
        else if (shift && !single && t->mark >= 0) {
            int a = t->mark < i ? t->mark : i, b = t->mark < i ? i : t->mark;
            for (int k = 0; k < n; k++) lv_change(w, t, k, k >= a && k <= b ? 2 : 0, 2);
            lv_change(w, t, i, 1, 1);
            lv_invalidate(w);
        } else lv_select_one(w, t, i);
        if (m == WM_LBUTTONDBLCLK) {
            lv_activate(w, t, -3, i, x, y);                              /* NM_DBLCLK */
            if (i >= 0) lv_activate(w, t, -114, i, x, y);                /* LVN_ITEMACTIVATE */
        } else lv_activate(w, t, -2, i, x, y);                           /* NM_CLICK */
        return 0; }
    case WM_MOUSEMOVE:
        if (t->drag_sb) {
            int cw, ch; client_size(w, &cw, &ch);
            int hy = lv_hdr(w, t), track = ch - hy - 2 * LV_SB, y = (s16)HI16(lp) - hy - LV_SB;
            if (track > 0) { t->top = n * (y < 0 ? 0 : y) / track - lv_page(w, t) / 2; lv_clamp_top(w, t); lv_invalidate(w); }
        }
        return 0;
    case WM_LBUTTONUP: if (t->drag_sb) { t->drag_sb = 0; capture = 0; } return 0;
    case WM_RBUTTONUP: {
        int x = (s16)LO16(lp), y = (s16)HI16(lp);
        int i = lv_row_at(w, t, y);
        u32 nm[12]; memset(nm, 0, sizeof nm);
        nm[2] = (u32)-5; nm[3] = (u32)(i < 0 ? -1 : i); nm[8] = (u32)x; nm[9] = (u32)y;  /* NM_RCLICK */
        if (!lv_send(w, nm)) lv_context(w, x, y);
        return 0; }
    case WM_MOUSEWHEEL: {
        t->top += (s16)HI16(wp) > 0 ? -3 : 3;
        lv_clamp_top(w, t);
        lv_invalidate(w);
        return 0; }
    case WM_KEYDOWN: {
        u32 nm[5]; memset(nm, 0, sizeof nm);
        nm[2] = (u32)-155; nm[3] = (u32)(wp & 0xFFFF); nm[4] = 0;        /* LVN_KEYDOWN */
        lv_send(w, nm);
        int f = t->focus, pg = lv_page(w, t), to = -1;
        switch (wp) {
        case 0x26: to = f > 0 ? f - 1 : 0; break;                       /* up */
        case 0x28: to = f < 0 ? 0 : f + 1; break;                       /* down */
        case 0x21: to = f - pg; break;                                  /* page up */
        case 0x22: to = f < 0 ? pg : f + pg; break;                     /* page down */
        case 0x24: to = 0; break;                                       /* home */
        case 0x23: to = n - 1; break;                                   /* end */
        case 0x25: if (t->xoff > 0) { t->xoff -= 20; if (t->xoff < 0) t->xoff = 0; lv_invalidate(w); } return 0;
        case 0x27: t->xoff += 20; lv_invalidate(w); return 0;
        case 0x0D: {                                                    /* enter */
            u32 r[3] = { 0, 0, (u32)-4 };                               /* NM_RETURN */
            lv_send(w, r);
            if (f >= 0) lv_activate(w, t, -114, f, 0, 0);
            return 0; }
        case 0x20: if (f >= 0) { lv_change(w, t, f, lv_state(w, t, f) ^ 2, 2); lv_invalidate(w); } return 0;
        case 0x41: if (wl_vk_down[0x11] && !(w->style & 4)) { for (int k = 0; k < n; k++) lv_change(w, t, k, 2, 2); lv_invalidate(w); } return 0;
        default: return 0;
        }
        if (n <= 0) return 0;
        if (to < 0) to = 0;
        if (to >= n) to = n - 1;
        if (wl_vk_down[0x10] && !(w->style & 4) && t->mark >= 0) {
            int a = t->mark < to ? t->mark : to, b = t->mark < to ? to : t->mark;
            for (int k = 0; k < n; k++) lv_change(w, t, k, k >= a && k <= b ? 2 : 0, 2);
            lv_change(w, t, to, 1, 1);
            t->focus = to; lv_ensure(w, t, to); lv_invalidate(w);
        } else { int m0 = t->mark; lv_select_one(w, t, to); if (wl_vk_down[0x10]) t->mark = m0; }
        return 0; }
    case WM_CHAR: {                                                     /* type to find */
        if (wp < 0x20 || n <= 0) return 0;
        char c0 = (char)wp; if (c0 >= 'a' && c0 <= 'z') c0 -= 32;
        for (int k = 1; k <= n; k++) {
            int i = (t->focus + k) % n; if (i < 0) i += n;
            const char *tx = lv_text(w, t, i, 0);
            char c1 = tx[0]; if (c1 >= 'a' && c1 <= 'z') c1 -= 32;
            if (c1 == c0) { lv_select_one(w, t, i); break; }
        }
        return 0; }
    }
    return def_proc(w, m, wp, lp, 0);
}
