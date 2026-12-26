/* wl_tab.h -- SysTabControl32, the tab control of comctl32 (Notepad++'s
 * document tabs, property sheets, settings dialogs).  Included into
 * wl_user.c: it needs the window structure and the drawing helpers.
 * Written from the documented TCM_* messages; the items live in a growing
 * array per control.  WinLite always draws the tabs itself, also when the
 * program asked for owner drawing, so a tab bar is never left blank. */

typedef struct { char *text; int image; u32 lparam, state; } tci_t;
typedef struct {
    tci_t *it; int n, cap;
    int sel, focus, first;             /* first: first visible tab (scrolling) */
    int item_w, item_h, minw;
    u32 il, xstyle;
} tab_t;

static tab_t *tab_of(win_t *w)
{
    if (!w->extra || w->cbextra != -2) {
        w->extra = wl_alloc(sizeof(tab_t));
        w->cbextra = -2;                                 /* marks "tab data" */
        tab_t *t = (tab_t *)w->extra;
        t->sel = -1; t->focus = -1; t->item_h = 20;
    }
    return (tab_t *)w->extra;
}
static int tab_h(tab_t *t) { return t->item_h > 8 ? t->item_h : 20; }
static int tab_item_w(tab_t *t, int i)
{
    if (t->item_w > 0) return t->item_w;
    const char *s = t->it[i].text ? t->it[i].text : "";
    int wv = wl_text_w(s, (int)wl_strlen(s), 1) + 16;
    if (t->it[i].image >= 0 && t->il) wv += 18;
    if (wv < t->minw) wv = t->minw;
    if (wv < 40) wv = 40;
    return wv;
}
/* the rectangle of tab i in client coordinates (0 when it is scrolled away) */
static int tab_rect(win_t *w, tab_t *t, int i, RECT *r)
{
    int bottom = (w->style & 0x2) != 0;                 /* TCS_BOTTOM */
    int cw, ch; client_size(w, &cw, &ch);
    int x = 2;
    for (int k = t->first; k < t->n; k++) {
        int iw = tab_item_w(t, k);
        if (k == i) {
            r->left = x; r->right = x + iw;
            r->top = bottom ? ch - tab_h(t) : 0; r->bottom = r->top + tab_h(t);
            return 1;
        }
        x += iw;
    }
    r->left = r->right = r->top = r->bottom = 0;
    return 0;
}
static int tab_hit(win_t *w, tab_t *t, int x, int y)
{
    for (int i = t->first; i < t->n; i++) {
        RECT r; if (!tab_rect(w, t, i, &r)) break;
        if (x >= r.left && x < r.right && y >= r.top && y < r.bottom) return i;
    }
    return -1;
}
static LRESULT tab_notify(win_t *w, int code)
{
    u32 nm[3] = { w->hwnd, w->id, (u32)code };
    return w->parent ? wl_send(w->parent, 0x4E, w->id, (LPARAM)nm) : 0;
}
static void tab_paint(win_t *w, u32 into)
{
    tab_t *t = tab_of(w);
    u32 hdc; wl_surf_t s; int ox, oy; RECT c;
    /* WM_PRINTCLIENT: draw into the program's DC (Notepad++ double-buffers) */
    if (into && wl_gdi_surface_of_dc(into, &s, &ox, &oy, &c)) hdc = 0;
    else ctl_surface(w, &hdc, &s, &ox, &oy, &c);
    int cw, ch; client_size(w, &cw, &ch);
    int bottom = (w->style & 0x2) != 0, th = tab_h(t);
    /* only the strip of tabs: the page below belongs to the windows the
     * program puts there (Notepad++ lays its editor over the tab control) */
    if (!hdc) wl_fill(&s, &c, ox, oy, cw, ch, 0xF0F0F0);           /* a back buffer starts black */
    if (bottom) wl_fill(&s, &c, ox, oy + ch - th - 1, cw, th + 1, 0xF0F0F0);
    else wl_fill(&s, &c, ox, oy, cw, th + 1, 0xF0F0F0);
    /* the page frame under (or above) the row of tabs */
    if (bottom) wl_fill(&s, &c, ox, oy + ch - th - 1, cw, 1, 0xA0A0A0);
    else wl_fill(&s, &c, ox, oy + th, cw, 1, 0xA0A0A0);
    for (int i = t->first; i < t->n; i++) {
        RECT r; if (!tab_rect(w, t, i, &r)) break;
        if (r.left >= cw) break;
        int sel = i == t->sel;
        int x = ox + r.left, y = oy + r.top + (sel ? 0 : 2), hh = th - (sel ? 0 : 2), ww = r.right - r.left;
        wl_fill(&s, &c, x, y, ww, hh, 0xA0A0A0);
        wl_fill(&s, &c, x + 1, y + (bottom ? 0 : 1), ww - 2, hh - 1, sel ? 0xFFFFFF : 0xE0E0E0);
        if (sel) wl_fill(&s, &c, x + 1, bottom ? y + hh - 2 : y, ww - 2, 2, 0xFFA040);
        const char *tx = t->it[i].text ? t->it[i].text : "";
        char shown[64]; strip_amp(shown, tx, 64, 0);
        int n = (int)wl_strlen(shown), tx0 = x + 8;
        if (t->it[i].image >= 0 && t->il) tx0 += 18;
        RECT tc = { x + 2, y, x + ww - 2, y + hh };
        if (tc.left < c.left) tc.left = c.left;
        if (tc.top < c.top) tc.top = c.top;
        if (tc.right > c.right) tc.right = c.right;
        if (tc.bottom > c.bottom) tc.bottom = c.bottom;
        wl_text(&s, &tc, tx0, y + (hh - 16) / 2, shown, n, 0, 1, 1);
    }
    if (hdc) wl_dc_release(hdc);
    wl_ui_dirty();
}
static int tab_set_sel(win_t *w, tab_t *t, int i, int notify)
{
    if (i < -1 || i >= t->n) return -1;
    int old = t->sel;
    if (i == old) return old;
    if (notify && tab_notify(w, -552)) return old;          /* TCN_SELCHANGING: refused */
    t->sel = i; t->focus = i;
    invalidate(w, 0, 0);
    if (notify) tab_notify(w, -551);                         /* TCN_SELCHANGE */
    return old;
}
/* TCITEM: mask, dwState, dwStateMask, pszText, cchTextMax, iImage, lParam */
static void tab_put(tci_t *x, const u32 *ti, int wide)
{
    u32 mask = ti[0];
    if (mask & 1) {                                          /* TCIF_TEXT */
        wl_free(x->text);
        x->text = (ti[3] && ti[3] != 0xFFFFFFFF) ? (wide ? wl_w2a_dup((const WCHAR *)ti[3]) : wl_strdup((const char *)ti[3])) : 0;
    }
    if (mask & 2) x->image = (int)ti[5];                     /* TCIF_IMAGE */
    if (mask & 8) x->lparam = ti[6];                         /* TCIF_PARAM */
    if (mask & 0x10) x->state = (x->state & ~ti[2]) | (ti[1] & ti[2]);   /* TCIF_STATE */
}
static LRESULT WINAPI tab_proc(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    win_t *w = WP(h);
    if (!w) return 0;
    tab_t *t = tab_of(w);
    switch (m) {
    case WM_PAINT: { u32 ps[16]; begin_paint_struct(w, ps, 0); wl_dc_release(ps[0]); tab_paint(w, 0); return 0; }
    case 0x317: case 0x318: tab_paint(w, (u32)wp); return 0;                 /* WM_PRINT / WM_PRINTCLIENT */
    case WM_ERASEBKGND: return 1;
    case WM_DESTROY:
        for (int i = 0; i < t->n; i++) wl_free(t->it[i].text);
        wl_free(t->it); t->it = 0; t->n = t->cap = 0; t->sel = -1;
        return 0;
    case WM_GETDLGCODE: return 0x1 | 0x2;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: {
        int x = (s16)LO16(lp), y = (s16)HI16(lp);
        int i = tab_hit(w, t, x, y);
        if (i >= 0) tab_set_sel(w, t, i, 1);
        if ((w->style & 0x1000) && !(w->style & 0x8000)) set_focus(h);   /* TCS_FOCUSONBUTTONDOWN, not TCS_FOCUSNEVER */
        tab_notify(w, m == WM_LBUTTONDOWN ? -2 : -3);        /* NM_CLICK / NM_DBLCLK */
        return 0; }
    case WM_RBUTTONUP: tab_notify(w, -5); return 0;          /* NM_RCLICK */
    case WM_KEYDOWN:
        if (wp == 0x25 && t->sel > 0) tab_set_sel(w, t, t->sel - 1, 1);
        else if (wp == 0x27 && t->sel + 1 < t->n) tab_set_sel(w, t, t->sel + 1, 1);
        return 0;
    case WM_SETFONT: return 0;
    case 0x1302: return t->il;                                                   /* TCM_GETIMAGELIST */
    case 0x1303: { u32 o = t->il; t->il = lp; invalidate(w, 0, 0); return o; }   /* TCM_SETIMAGELIST */
    case 0x1304: return (LRESULT)t->n;                                           /* TCM_GETITEMCOUNT */
    case 0x1305: case 0x133C: {                                                  /* TCM_GETITEMA / W */
        u32 *ti = (u32 *)lp;
        if (!ti || (int)wp < 0 || (int)wp >= t->n) return 0;
        tci_t *x = &t->it[wp];
        if ((ti[0] & 1) && ti[3] && (int)ti[4] > 0) {
            const char *s = x->text ? x->text : "";
            if (m == 0x133C) { wl_a2w(s, -1, (WCHAR *)ti[3], (int)ti[4]); ((WCHAR *)ti[3])[ti[4] - 1] = 0; }
            else wl_strncpy0((char *)ti[3], s, ti[4]);
        }
        if (ti[0] & 2) ti[5] = (u32)x->image;
        if (ti[0] & 8) ti[6] = x->lparam;
        if (ti[0] & 0x10) ti[1] = x->state & ti[2];
        return 1; }
    case 0x1306: case 0x133D: {                                                  /* TCM_SETITEMA / W */
        if (!lp || (int)wp < 0 || (int)wp >= t->n) return 0;
        tab_put(&t->it[wp], (const u32 *)lp, m == 0x133D);
        invalidate(w, 0, 0);
        return 1; }
    case 0x1307: case 0x133E: {                                                  /* TCM_INSERTITEMA / W */
        if (!lp) return (LRESULT)-1;
        if (t->n + 1 > t->cap) {
            int nc = t->cap ? t->cap * 2 : 8;
            tci_t *g = wl_realloc(t->it, (u32)nc * sizeof *g);
            if (!g) return (LRESULT)-1;
            t->it = g; t->cap = nc;
        }
        int at = (int)wp; if (at < 0 || at > t->n) at = t->n;
        for (int k = t->n; k > at; k--) t->it[k] = t->it[k - 1];
        memset(&t->it[at], 0, sizeof t->it[at]);
        t->it[at].image = -1;
        tab_put(&t->it[at], (const u32 *)lp, m == 0x133E);
        t->n++;
        if (t->sel >= at && t->sel >= 0 && t->n > 1) t->sel++;
        if (t->sel < 0) t->sel = 0;                          /* the first tab becomes the current one */
        invalidate(w, 0, 0);
        return at; }
    case 0x1308: {                                                               /* TCM_DELETEITEM */
        int i = (int)wp;
        if (i < 0 || i >= t->n) return 0;
        wl_free(t->it[i].text);
        for (int k = i; k + 1 < t->n; k++) t->it[k] = t->it[k + 1];
        t->n--;
        if (t->sel == i) t->sel = -1;                        /* like Windows: no current tab now */
        else if (t->sel > i) t->sel--;
        if (t->first >= t->n) t->first = t->n ? t->n - 1 : 0;
        invalidate(w, 0, 0);
        return 1; }
    case 0x1309:                                                                 /* TCM_DELETEALLITEMS */
        for (int i = 0; i < t->n; i++) wl_free(t->it[i].text);
        t->n = 0; t->sel = -1; t->first = 0;
        invalidate(w, 0, 0);
        return 1;
    case 0x130A: {                                                               /* TCM_GETITEMRECT */
        RECT *r = (RECT *)lp;
        if (!r || (int)wp < 0 || (int)wp >= t->n) return 0;
        tab_rect(w, t, (int)wp, r);
        return 1; }
    case 0x130B: return (LRESULT)t->sel;                                         /* TCM_GETCURSEL */
    case 0x130C: return (LRESULT)tab_set_sel(w, t, (int)wp, 0);                  /* TCM_SETCURSEL */
    case 0x130D: {                                                               /* TCM_HITTEST */
        u32 *hi = (u32 *)lp; if (!hi) return (LRESULT)-1;
        int i = tab_hit(w, t, (int)hi[0], (int)hi[1]);
        hi[2] = i >= 0 ? 6 : 1;                              /* TCHT_ONITEM / TCHT_NOWHERE */
        return (LRESULT)i; }
    case 0x130E: return 1;                                                       /* TCM_SETITEMEXTRA */
    case 0x1328: {                                                               /* TCM_ADJUSTRECT */
        RECT *r = (RECT *)lp; if (!r) return 0;
        int th = tab_h(t) + 2, bottom = (w->style & 0x2) != 0;
        if (wp) { if (bottom) r->bottom += th; else r->top -= th; r->left -= 2; r->right += 2; r->bottom += 2; }
        else { if (bottom) r->bottom -= th; else r->top += th; r->left += 2; r->right -= 2; r->bottom -= 2; if (r->bottom < r->top) r->bottom = r->top; if (r->right < r->left) r->right = r->left; }
        return 0; }
    case 0x1329: {                                                               /* TCM_SETITEMSIZE */
        u32 o = MKLONG(t->item_w, tab_h(t));
        if ((int)LO16(lp) > 0 && (w->style & 0x400)) t->item_w = (int)LO16(lp);   /* TCS_FIXEDWIDTH */
        if ((int)HI16(lp) > 0) t->item_h = (int)HI16(lp);
        invalidate(w, 0, 0);
        return o; }
    case 0x132A: {                                                               /* TCM_REMOVEIMAGE */
        for (int i = 0; i < t->n; i++) { if (t->it[i].image == (int)wp) t->it[i].image = -1; else if (t->it[i].image > (int)wp) t->it[i].image--; }
        invalidate(w, 0, 0);
        return 0; }
    case 0x132B: return 0;                                                       /* TCM_SETPADDING */
    case 0x132C: return 1;                                                       /* TCM_GETROWCOUNT */
    case 0x132D: return 0;                                                       /* TCM_GETTOOLTIPS */
    case 0x132E: return 0;                                                       /* TCM_SETTOOLTIPS */
    case 0x132F: return (LRESULT)(t->focus >= 0 ? t->focus : t->sel);            /* TCM_GETCURFOCUS */
    case 0x1330: tab_set_sel(w, t, (int)wp, 1); return 0;                        /* TCM_SETCURFOCUS */
    case 0x1331: { int o = t->minw; t->minw = (int)lp; return (LRESULT)o; }      /* TCM_SETMINTABWIDTH */
    case 0x1332: return 0;                                                       /* TCM_DESELECTALL */
    case 0x1333: {                                                               /* TCM_HIGHLIGHTITEM */
        if ((int)wp < 0 || (int)wp >= t->n) return 0;
        if (LO16(lp)) t->it[wp].state |= 2; else t->it[wp].state &= ~2u;
        return 1; }
    case 0x1334: { u32 o = t->xstyle; t->xstyle = wp ? ((t->xstyle & ~(u32)wp) | ((u32)lp & (u32)wp)) : (u32)lp; return o; }   /* TCM_SETEXTENDEDSTYLE */
    case 0x1335: return t->xstyle;                                               /* TCM_GETEXTENDEDSTYLE */
    case 0x2005: return 1;                                                       /* CCM_SETUNICODEFORMAT */
    case 0x2006: return 1;                                                       /* CCM_GETUNICODEFORMAT */
    }
    return def_proc(w, m, wp, lp, 0);
}
