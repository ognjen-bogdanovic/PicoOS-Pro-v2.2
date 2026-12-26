/* wl_bar.h -- the bars of comctl32: ToolbarWindow32, msctls_statusbar32 and
 * ReBarWindow32.  Included into wl_user.c.  Written from the documented
 * TB_*, SB_* and RB_* messages.  Buttons show their picture from the
 * toolbar's image list (bitmaps); a button whose picture is missing (icons
 * are not drawn yet) shows its text, or the text of the menu item with the
 * same command (Notepad++), so it is still usable. */

/* ------------------------------------------------------------ toolbar -- */
typedef struct { int image, cmd; u8 state, style; u32 data; char *text; } tbb_t;
typedef struct {
    tbb_t *b; int n, cap;
    char **str; int nstr, strcap;
    int hot, down, bw, bh;
    u32 notify, il, xstyle;
    int list;                                                            /* TBSTYLE_LIST: labels beside pictures */
} tb_t;

static tb_t *tb_of(win_t *w)
{
    if (!w->extra || w->cbextra != -4) {
        w->extra = wl_alloc(sizeof(tb_t));
        w->cbextra = -4;
        tb_t *t = (tb_t *)w->extra;
        t->hot = -1; t->down = -1;
        t->notify = w->parent;
    }
    ((tb_t *)w->extra)->list = (w->style & 0x1000) != 0;
    return (tb_t *)w->extra;
}
/* the text of a menu item with this command, without '&' and the shortcut */
static int menu_text_of_cmd(int cmd, char *out, int max)
{
    out[0] = 0;
    if (cmd <= 0) return 0;
    for (int k = 0; k < NMENU; k++) {
        menu_t *m = &menus[k];
        if (!m->used) continue;
        for (int i = 0; i < m->n; i++) {
            mitem_t *it = &m->it[i];
            if ((int)it->id != cmd || it->sub || !it->text[0]) continue;
            char t[64]; strip_amp(t, it->text, 64, 0);
            int j = 0;
            for (int q = 0; t[q] && t[q] != '\t' && j < max - 1; q++) out[j++] = t[q];
            while (j > 0 && (out[j - 1] == '.' || out[j - 1] == ' ')) j--;
            out[j] = 0;
            return j > 0;
        }
    }
    return 0;
}
static const char *tb_label(tb_t *t, int i, char *buf, int max)
{
    tbb_t *b = &t->b[i];
    if (b->text && b->text[0]) return b->text;
    if (menu_text_of_cmd(b->cmd, buf, max)) return buf;
    return "";
}
/* the button's picture from the toolbar's image list, if it has one */
static int tb_img(tb_t *t, int i, int *cx, int *cy)
{
    if (!t->il || t->b[i].image < 0) return 0;
    if (wl_il_info(t->il, cx, cy) <= t->b[i].image) return 0;
    return wl_il_has(t->il, t->b[i].image);
}
static int tb_btn_w(win_t *w, tb_t *t, int i)
{
    tbb_t *b = &t->b[i];
    if (b->style & 1) return 8;                                          /* BTNS_SEP */
    if (b->state & 8) return 0;                                          /* TBSTATE_HIDDEN */
    int icx, icy;
    if (tb_img(t, i, &icx, &icy)) {
        int bw = icx + 8;
        if (b->text && b->text[0] && t->list) bw += wl_text_w(b->text, (int)wl_strlen(b->text), 1) + 6;   /* TBSTYLE_LIST */
        else if (b->text && b->text[0]) { int tw = wl_text_w(b->text, (int)wl_strlen(b->text), 1) + 10; if (tw > bw) bw = tw; }
        if (b->style & 8) bw += 10;
        if (t->bw > bw && !(b->style & 0x10)) bw = t->bw;
        return bw;
    }
    char buf[64]; const char *s = tb_label(t, i, buf, sizeof buf);
    int tw = wl_text_w(s, (int)wl_strlen(s), 1) + 12;
    if (b->style & 8) tw += 10;                                          /* BTNS_DROPDOWN */
    if (t->bw > tw && !(b->style & 0x10)) tw = t->bw;                   /* not BTNS_AUTOSIZE */
    (void)w;
    return tw < 24 ? 24 : tw;
}
static int tb_img(tb_t *t, int i, int *cx, int *cy);
static int tb_below(tb_t *t)                                             /* labels under the pictures */
{
    if (t->list) return 0;
    int cx, cy;
    for (int k = 0; k < t->n; k++) if (t->b[k].text && t->b[k].text[0] && tb_img(t, k, &cx, &cy)) return 1;
    return 0;
}
static int tb_h(tb_t *t)
{
    int h = t->bh > 22 ? t->bh : 22, cx, cy;
    if (t->il && wl_il_info(t->il, &cx, &cy) > 0) { int need = cy + 8 + (tb_below(t) ? 16 : 0); if (need > h) h = need; }
    return h;
}
static int tb_rect(win_t *w, tb_t *t, int i, RECT *r)
{
    int x = 2;
    for (int k = 0; k < t->n; k++) {
        int bw = tb_btn_w(w, t, k);
        if (k == i) { r->left = x; r->right = x + bw; r->top = 2; r->bottom = 2 + tb_h(t); return bw > 0; }
        x += bw;
    }
    return 0;
}
static int tb_hit(win_t *w, tb_t *t, int x, int y)
{
    for (int k = 0; k < t->n; k++) { RECT r; if (tb_rect(w, t, k, &r) && x >= r.left && x < r.right && y >= r.top && y < r.bottom) return k; }
    return -1;
}
static int tb_index(tb_t *t, int cmd) { for (int k = 0; k < t->n; k++) if (t->b[k].cmd == cmd) return k; return -1; }
static int tb_total_w(win_t *w, tb_t *t) { int x = 4; for (int k = 0; k < t->n; k++) x += tb_btn_w(w, t, k); return x; }
static void tb_paint(win_t *w, u32 into)
{
    tb_t *t = tb_of(w);
    u32 hdc; wl_surf_t s; int ox, oy; RECT c;
    if (into && wl_gdi_surface_of_dc(into, &s, &ox, &oy, &c)) hdc = 0;      /* WM_PRINTCLIENT */
    else ctl_surface(w, &hdc, &s, &ox, &oy, &c);
    int cw, ch; client_size(w, &cw, &ch);
    wl_fill(&s, &c, ox, oy, cw, ch, 0xF0F0F0);
    for (int k = 0; k < t->n; k++) {
        RECT r; if (!tb_rect(w, t, k, &r)) continue;
        tbb_t *b = &t->b[k];
        int x = ox + r.left, y = oy + r.top, bw = r.right - r.left, bh = r.bottom - r.top;
        if (b->style & 1) { wl_fill(&s, &c, x + 3, y + 2, 1, bh - 4, 0xA0A0A0); wl_fill(&s, &c, x + 4, y + 2, 1, bh - 4, 0xFFFFFF); continue; }
        int en = (b->state & 4) != 0, chk = (b->state & 1) != 0, pr = (b->state & 2) != 0 || (t->down == k && t->hot == k);
        if (chk || pr) { wl_fill(&s, &c, x, y, bw, bh, chk && !pr ? 0xE0E8F8 : 0xD0D8E8); wl_frame3d(&s, &c, x, y, bw, bh, 1); }
        else if (t->hot == k && en) { wl_fill(&s, &c, x, y, bw, bh, 0xE5F1FB); wl_fill(&s, &c, x, y, bw, 1, 0x3399FF); wl_fill(&s, &c, x, y + bh - 1, bw, 1, 0x3399FF); wl_fill(&s, &c, x, y, 1, bh, 0x3399FF); wl_fill(&s, &c, x + bw - 1, y, 1, bh, 0x3399FF); }
        RECT tc = { x + 1, y + 1, x + bw - 1, y + bh - 1 };
        if (tc.left < c.left) tc.left = c.left;
        if (tc.top < c.top) tc.top = c.top;
        if (tc.right > c.right) tc.right = c.right;
        if (tc.bottom > c.bottom) tc.bottom = c.bottom;
        int aw = (b->style & 8) ? 10 : 0;
        int icx, icy;
        if (tb_img(t, k, &icx, &icy)) {
            int has_t = b->text && b->text[0], lst = has_t && t->list, und = has_t && !t->list;
            int ix = lst ? x + 4 : x + (bw - aw - icx) / 2;
            int iy = und ? y + 4 : y + (bh - icy) / 2;
            wl_il_draw(t->il, b->image, &s, &tc, ix + (pr ? 1 : 0), iy + (pr ? 1 : 0), !en);
            if (lst) wl_text(&s, &tc, ix + icx + 4, y + (bh - 16) / 2, b->text, (int)wl_strlen(b->text), en ? 0 : 0x909090, 1, 1);
            if (und) { int n = (int)wl_strlen(b->text), tw = wl_text_w(b->text, n, 1); wl_text(&s, &tc, x + (bw - tw) / 2, iy + icy + 1, b->text, n, en ? 0 : 0x909090, 1, 1); }
            if (aw) for (int q = 0; q < 3; q++) wl_fill(&s, &c, x + bw - 9 + q, y + bh / 2 - 1 + q, 5 - 2 * q, 1, en ? 0 : 0x909090);
            continue;
        }
        char buf[64]; const char *tx = tb_label(t, k, buf, sizeof buf);
        int n = (int)wl_strlen(tx), tw = wl_text_w(tx, n, 1);
        if (n && tc.right > tc.left) wl_text(&s, &tc, x + (bw - aw - tw) / 2 + (pr ? 1 : 0), y + (bh - 16) / 2 + (pr ? 1 : 0), tx, n, en ? 0 : 0x909090, 1, 1);
        else if (tc.right > tc.left) wl_fill(&s, &c, x + bw / 2 - 3, y + bh / 2 - 3, 6, 6, en ? 0x606060 : 0xB0B0B0);
        if (aw) for (int q = 0; q < 3; q++) wl_fill(&s, &c, x + bw - 9 + q, y + bh / 2 - 1 + q, 5 - 2 * q, 1, en ? 0 : 0x909090);
    }
    if (hdc) wl_dc_release(hdc);
    wl_ui_dirty();
}
static void tb_autosize(win_t *w, tb_t *t)
{
    win_t *p = WP(w->parent);
    if (!p || (w->style & 0x4)) return;                                  /* CCS_NORESIZE */
    int pw, ph; client_size(p, &pw, &ph);
    int h = tb_h(t) + 6;
    if (w->style & 0x8) { set_pos(w, w->x, w->y, w->w > 0 ? w->w : tb_total_w(w, t), h, 0, 1); return; }   /* CCS_NOPARENTALIGN */
    int bottom = (w->style & 3) == 3;                                    /* CCS_BOTTOM */
    set_pos(w, 0, bottom ? ph - h : 0, pw, h, 1, 1);
}
static void tb_add(win_t *w, tb_t *t, int at, const u8 *src, int count, int wide)
{
    if (count <= 0 || !src) return;
    if (t->n + count > t->cap) {
        int nc = t->cap ? t->cap : 16; while (nc < t->n + count) nc *= 2;
        tbb_t *nb = wl_alloc((u32)nc * sizeof(tbb_t)); if (!nb) return;
        for (int k = 0; k < t->n; k++) nb[k] = t->b[k];
        wl_free(t->b); t->b = nb; t->cap = nc;
    }
    if (at < 0 || at > t->n) at = t->n;
    for (int k = t->n - 1; k >= at; k--) t->b[k + count] = t->b[k];
    for (int q = 0; q < count; q++) {
        const u32 *bb = (const u32 *)(src + q * 20);                     /* TBBUTTON, 32-bit: 20 bytes */
        tbb_t *b = &t->b[at + q];
        memset(b, 0, sizeof *b);
        b->image = (int)bb[0]; b->cmd = (int)bb[1];
        b->state = (u8)(bb[2] & 0xFF); b->style = (u8)((bb[2] >> 8) & 0xFF);
        b->data = bb[3];
        u32 is = bb[4];
        if (is >= 0x10000 && is != 0xFFFFFFFF) b->text = wide ? wl_w2a_dup((const WCHAR *)is) : wl_strdup((const char *)is);
        else if ((int)is >= 0 && (int)is < t->nstr && t->str[is]) b->text = wl_strdup(t->str[is]);
        if (b->text) { char tmp[64]; strip_amp(tmp, b->text, 64, 0); wl_free(b->text); b->text = wl_strdup(tmp); }
    }
    t->n += count;
    invalidate(w, 0, 0);
}
static int tb_add_strings(tb_t *t, u32 hinst, u32 lp, int wide)
{
    int first = t->nstr;
    char one[128];
    if (!lp) return -1;
    if (lp < 0x10000) {                                                  /* a string resource, separated by its first char */
        typedef int (WINAPI *ls_t)(u32, u32, char *, int);
        ls_t ls = (ls_t)wl_builtin("user32.dll", "LoadStringA");
        char all[512]; all[0] = 0;
        if (!ls || ls(hinst, lp, all, sizeof all) <= 0) return -1;
        char sep = all[0]; const char *p = all + 1;
        while (*p) {
            int n = 0; while (*p && *p != sep && n < 127) one[n++] = *p++;
            one[n] = 0; if (*p == sep) p++;
            if (t->nstr == t->strcap) { int nc = t->strcap ? t->strcap * 2 : 16; char **ns = wl_alloc((u32)nc * sizeof(char *)); if (!ns) return first; for (int k = 0; k < t->nstr; k++) ns[k] = t->str[k]; wl_free(t->str); t->str = ns; t->strcap = nc; }
            t->str[t->nstr++] = wl_strdup(one);
        }
        return first;
    }
    for (int guard = 0; guard < 256; guard++) {                          /* a double-NUL terminated list */
        if (wide) { const WCHAR *ws = (const WCHAR *)lp; if (!ws[0]) break; wl_w2a(ws, -1, one, 128); int n = 0; while (ws[n]) n++; lp += (u32)(n + 1) * 2; }
        else { const char *as = (const char *)lp; if (!as[0]) break; wl_strncpy0(one, as, 128); lp += wl_strlen(as) + 1; }
        if (t->nstr == t->strcap) { int nc = t->strcap ? t->strcap * 2 : 16; char **ns = wl_alloc((u32)nc * sizeof(char *)); if (!ns) return first; for (int k = 0; k < t->nstr; k++) ns[k] = t->str[k]; wl_free(t->str); t->str = ns; t->strcap = nc; }
        t->str[t->nstr++] = wl_strdup(one);
    }
    return first;
}
/* TBBUTTONINFO: cbSize, dwMask, idCommand, iImage, fsState, fsStyle, cx, lParam, pszText, cchText */
static LRESULT WINAPI toolbar_proc(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    win_t *w = WP(h);
    if (!w) return 0;
    tb_t *t = tb_of(w);
    switch (m) {
    case WM_PAINT: { u32 ps[16]; begin_paint_struct(w, ps, 0); wl_dc_release(ps[0]); tb_paint(w, 0); return 0; }
    case 0x317: case 0x318: tb_paint(w, (u32)wp); return 0;                  /* WM_PRINT / WM_PRINTCLIENT */
    case WM_ERASEBKGND: return 1;
    case WM_DESTROY:
        for (int k = 0; k < t->n; k++) wl_free(t->b[k].text);
        for (int k = 0; k < t->nstr; k++) wl_free(t->str[k]);
        wl_free(t->b); wl_free(t->str); t->b = 0; t->str = 0; t->n = t->nstr = t->cap = t->strcap = 0;
        return 0;
    case WM_SIZE: return 0;
    case 0x2005: case 0x2006: return 1;
    case 0x2007: case 0x2008: return 6;
    case 0x401: case 0x402: case 0x403: case 0x404: case 0x405: case 0x406: {   /* TB_ENABLE/CHECK/PRESS/HIDE/INDETERMINATE/MARK */
        int i = tb_index(t, (int)wp); if (i < 0) return 0;
        u8 bit = m == 0x401 ? 4 : m == 0x402 ? 1 : m == 0x403 ? 2 : m == 0x404 ? 8 : m == 0x405 ? 16 : 0x80;
        if (LO16(lp)) t->b[i].state |= bit; else t->b[i].state &= (u8)~bit;
        invalidate(w, 0, 0);
        return 1; }
    case 0x409: case 0x40A: case 0x40B: case 0x40C: case 0x40D: case 0x40E: {   /* TB_IS* */
        int i = tb_index(t, (int)wp); if (i < 0) return 0;
        u8 bit = m == 0x409 ? 4 : m == 0x40A ? 1 : m == 0x40B ? 2 : m == 0x40C ? 8 : m == 0x40D ? 16 : 0x80;
        return (t->b[i].state & bit) != 0; }
    case 0x411: { int i = tb_index(t, (int)wp); if (i < 0) return 0; t->b[i].state = (u8)lp; invalidate(w, 0, 0); return 1; }   /* TB_SETSTATE */
    case 0x412: { int i = tb_index(t, (int)wp); return i < 0 ? -1 : t->b[i].state; }                                       /* TB_GETSTATE */
    case 0x413: return 0;                                                /* TB_ADDBITMAP */
    case 0x414: case 0x444: tb_add(w, t, -1, (const u8 *)lp, (int)wp, m == 0x444); return 1;   /* TB_ADDBUTTONSA / W */
    case 0x415: case 0x443: tb_add(w, t, (int)wp, (const u8 *)lp, 1, m == 0x443); return 1;    /* TB_INSERTBUTTONA / W */
    case 0x416: {                                                        /* TB_DELETEBUTTON */
        int i = (int)wp; if (i < 0 || i >= t->n) return 0;
        wl_free(t->b[i].text);
        for (int k = i; k < t->n - 1; k++) t->b[k] = t->b[k + 1];
        t->n--; invalidate(w, 0, 0); return 1; }
    case 0x417: {                                                        /* TB_GETBUTTON */
        int i = (int)wp; u32 *bb = (u32 *)lp; if (i < 0 || i >= t->n || !bb) return 0;
        bb[0] = (u32)t->b[i].image; bb[1] = (u32)t->b[i].cmd; bb[2] = (u32)t->b[i].state | ((u32)t->b[i].style << 8); bb[3] = t->b[i].data; bb[4] = (u32)-1;
        return 1; }
    case 0x418: return t->n;                                             /* TB_BUTTONCOUNT */
    case 0x419: return tb_index(t, (int)wp);                             /* TB_COMMANDTOINDEX */
    case 0x41C: case 0x44D: return tb_add_strings(t, (u32)wp, (u32)lp, m == 0x44D);   /* TB_ADDSTRINGA / W */
    case 0x41D: { RECT *r = (RECT *)lp; return r ? tb_rect(w, t, (int)wp, r) : 0; }  /* TB_GETITEMRECT */
    case 0x433: { RECT *r = (RECT *)lp; int i = tb_index(t, (int)wp); return r && i >= 0 ? tb_rect(w, t, i, r) : 0; }   /* TB_GETRECT */
    case 0x41E: return 0;                                                /* TB_BUTTONSTRUCTSIZE */
    case 0x41F: t->bw = (int)LO16(lp); t->bh = (int)HI16(lp); return 1; /* TB_SETBUTTONSIZE */
    case 0x420: return 1;                                                /* TB_SETBITMAPSIZE */
    case 0x421: tb_autosize(w, t); return 0;                             /* TB_AUTOSIZE */
    case 0x423: return 0;                                                /* TB_GETTOOLTIPS */
    case 0x424: return 0;
    case 0x425: { u32 o = t->notify; t->notify = (u32)wp; return o; }    /* TB_SETPARENT */
    case 0x427: return 1;                                                /* TB_SETROWS */
    case 0x428: return 1;                                                /* TB_GETROWS */
    case 0x429: return 0;
    case 0x42A: case 0x42B: return 1;
    case 0x42D: case 0x44B: {                                            /* TB_GETBUTTONTEXTA / W */
        int i = tb_index(t, (int)wp); if (i < 0) return -1;
        const char *s = t->b[i].text ? t->b[i].text : "";
        if (lp) { if (m == 0x44B) wl_a2w(s, -1, (WCHAR *)lp, 128); else wl_strcpy((char *)lp, s); }
        return (LRESULT)wl_strlen(s); }
    case 0x42F: return 1;                                                /* TB_SETINDENT */
    case 0x430: case 0x434: case 0x436: { u32 o = t->il; if (m == 0x430) t->il = lp; return o; }   /* image lists */
    case 0x431: case 0x435: case 0x437: return t->il;
    case 0x432: return 0;                                                /* TB_LOADIMAGES */
    case 0x438: w->style = (w->style & 0xFFFF0000u) | ((u32)lp & 0xFFFF); return 0;   /* TB_SETSTYLE */
    case 0x439: return w->style;
    case 0x43A: return MKLONG(t->bw > 0 ? t->bw : 24, tb_h(t));          /* TB_GETBUTTONSIZE */
    case 0x43B: return 1;
    case 0x43C: return 1;
    case 0x43D: return 1;
    case 0x43F: case 0x441: {                                            /* TB_GETBUTTONINFOW / A */
        u32 *bi = (u32 *)lp; if (!bi) return -1;
        int i = (bi[1] & 0x80000000u) ? (int)wp : tb_index(t, (int)wp);  /* TBIF_BYINDEX */
        if (i < 0 || i >= t->n) return -1;
        tbb_t *b = &t->b[i];
        if (bi[1] & 0x20) bi[2] = (u32)b->cmd;                           /* TBIF_COMMAND */
        if (bi[1] & 1) bi[3] = (u32)b->image;                            /* TBIF_IMAGE */
        if (bi[1] & 4) bi[4] = (bi[4] & ~0xFFu) | b->state;              /* TBIF_STATE (BYTE) */
        if (bi[1] & 8) ((u8 *)bi)[17] = b->style;                        /* TBIF_STYLE */
        if (bi[1] & 0x40) ((u16 *)bi)[9] = (u16)tb_btn_w(w, t, i);       /* TBIF_SIZE */
        if (bi[1] & 0x10) bi[7] = b->data;                               /* TBIF_LPARAM */
        if ((bi[1] & 2) && bi[8] && (int)bi[9] > 0) {                    /* TBIF_TEXT */
            const char *s = b->text ? b->text : "";
            if (m == 0x43F) { wl_a2w(s, -1, (WCHAR *)bi[8], (int)bi[9]); ((WCHAR *)bi[8])[bi[9] - 1] = 0; } else wl_strncpy0((char *)bi[8], s, bi[9]);
        }
        return i; }
    case 0x440: case 0x442: {                                            /* TB_SETBUTTONINFOW / A */
        const u32 *bi = (const u32 *)lp; if (!bi) return 0;
        int i = (bi[1] & 0x80000000u) ? (int)wp : tb_index(t, (int)wp);
        if (i < 0 || i >= t->n) return 0;
        tbb_t *b = &t->b[i];
        if (bi[1] & 0x20) b->cmd = (int)bi[2];
        if (bi[1] & 1) b->image = (int)bi[3];
        if (bi[1] & 4) b->state = (u8)(bi[4] & 0xFF);
        if (bi[1] & 8) b->style = ((const u8 *)bi)[17];
        if (bi[1] & 0x10) b->data = bi[7];
        if ((bi[1] & 2)) { wl_free(b->text); b->text = bi[8] && bi[8] != 0xFFFFFFFF ? (m == 0x440 ? wl_w2a_dup((const WCHAR *)bi[8]) : wl_strdup((const char *)bi[8])) : 0; }
        invalidate(w, 0, 0);
        return 1; }
    case 0x445: { POINT *p = (POINT *)lp; if (!p) return -1; int i = tb_hit(w, t, p->x, p->y); return i >= 0 ? i : -1; }   /* TB_HITTEST */
    case 0x446: return 0;
    case 0x447: return t->hot;                                           /* TB_GETHOTITEM */
    case 0x448: { int o = t->hot; t->hot = (int)wp; invalidate(w, 0, 0); return o; }
    case 0x453: { int *sz = (int *)lp; if (sz) { sz[0] = tb_total_w(w, t); sz[1] = tb_h(t) + 4; } return 1; }   /* TB_GETMAXSIZE */
    case 0x454: { u32 o = t->xstyle; t->xstyle = (u32)lp; return o; }   /* TB_SETEXTENDEDSTYLE */
    case 0x455: return t->xstyle;
    case 0x456: return MKLONG(7, 6);                                     /* TB_GETPADDING */
    case 0x457: return MKLONG(7, 6);
    case 0x463: { int *sz = (int *)lp; if (sz) { if (wp) sz[1] = tb_h(t) + 4; else sz[0] = tb_total_w(w, t); } return 1; }   /* TB_GETIDEALSIZE */
    case 0x465: case 0x466: return 0;                                    /* TB_GETMETRICS / SETMETRICS */
    case WM_MOUSEMOVE: {
        int i = tb_hit(w, t, (s16)LO16(lp), (s16)HI16(lp));
        if (i != t->hot) { t->hot = i; invalidate(w, 0, 0); }
        return 0; }
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: {
        int i = tb_hit(w, t, (s16)LO16(lp), (s16)HI16(lp));
        if (i < 0 || (t->b[i].style & 1) || !(t->b[i].state & 4)) return 0;
        if (t->b[i].style & 8) {                                         /* BTNS_DROPDOWN: TBN_DROPDOWN */
            u32 nm[3 + 1 + 5 + 2 + 4]; memset(nm, 0, sizeof nm);
            nm[0] = h; nm[1] = w->id; nm[2] = (u32)-710; nm[3] = (u32)t->b[i].cmd;
            RECT r; tb_rect(w, t, i, &r); nm[11] = (u32)r.left; nm[12] = (u32)r.top; nm[13] = (u32)r.right; nm[14] = (u32)r.bottom;
            LRESULT rr = t->notify ? wl_send(t->notify, 0x4E, w->id, (LPARAM)nm) : 0;
            if (rr != 1) return 0;                                       /* not TBDDRET_NODEFAULT... handled */
        }
        t->down = i; t->hot = i; capture = h;
        invalidate(w, 0, 0);
        return 0; }
    case WM_LBUTTONUP: {
        int i = tb_hit(w, t, (s16)LO16(lp), (s16)HI16(lp)), d = t->down;
        t->down = -1; if (capture == h) capture = 0;
        invalidate(w, 0, 0);
        if (d >= 0 && d == i && d < t->n && (t->b[d].state & 4)) {
            tbb_t *b = &t->b[d];
            if (b->style & 2) {                                          /* BTNS_CHECK (and groups) */
                if ((b->style & 4) && (b->state & 1)) { }                /* BTNS_GROUP: stays checked */
                else b->state ^= 1;
                if (b->style & 4) for (int k = 0; k < t->n; k++) if (k != d && (t->b[k].style & 4)) t->b[k].state &= (u8)~1;
            }
            if (t->notify) wl_send(t->notify, WM_COMMAND, MKLONG(b->cmd, 0), h);
        }
        return 0; }
    case WM_RBUTTONUP: {
        u32 nm[3] = { h, w->id, (u32)-5 };
        if (t->notify) wl_send(t->notify, 0x4E, w->id, (LPARAM)nm);
        return 0; }
    }
    return def_proc(w, m, wp, lp, 0);
}

/* --------------------------------------------------------- status bar -- */
typedef struct { int edge[32]; char *text[33]; int nparts, simple, minh; u32 od[33]; u8 isod[33]; } sb_t;
static sb_t *sb_of(win_t *w)
{
    if (!w->extra || w->cbextra != -5) {
        w->extra = wl_alloc(sizeof(sb_t));
        w->cbextra = -5;
        sb_t *t = (sb_t *)w->extra;
        t->nparts = 1; t->edge[0] = -1;
    }
    return (sb_t *)w->extra;
}
static int sb_height(sb_t *t) { return t->minh > 22 ? t->minh : 22; }
static void sb_autosize(win_t *w, sb_t *t)
{
    win_t *p = WP(w->parent);
    if (!p || (w->style & 0x4)) return;                                  /* CCS_NORESIZE */
    int pw, ph; client_size(p, &pw, &ph);
    int hgt = sb_height(t);
    if (w->style & 0x8) { set_pos(w, w->x, w->y, w->w, hgt, 0, 1); return; }   /* CCS_NOPARENTALIGN */
    if ((w->style & 3) == 1) set_pos(w, 0, 0, pw, hgt, 1, 1);            /* CCS_TOP */
    else set_pos(w, 0, ph - hgt, pw, hgt, 1, 1);
}
static void sb_part_rect(win_t *w, sb_t *t, int i, RECT *r)
{
    int cw, ch; client_size(w, &cw, &ch);
    int l = i > 0 ? t->edge[i - 1] : 0, rr = t->edge[i];
    if (l < 0) l = cw;
    if (rr < 0 || rr > cw) rr = cw;
    r->left = l + 2; r->right = rr - 2; r->top = 2; r->bottom = ch - 1;
}
static void sb_paint(win_t *w, u32 into)
{
    sb_t *t = sb_of(w);
    u32 hdc; wl_surf_t s; int ox, oy; RECT c;
    /* WM_PRINTCLIENT: into the program's DC (Notepad++ double-buffers its status bar) */
    if (into && wl_gdi_surface_of_dc(into, &s, &ox, &oy, &c)) hdc = 0;
    else ctl_surface(w, &hdc, &s, &ox, &oy, &c);
    u32 ddc = hdc ? hdc : into;
    int cw, ch; client_size(w, &cw, &ch);
    wl_fill(&s, &c, ox, oy, cw, ch, 0xF0F0F0);
    wl_fill(&s, &c, ox, oy, cw, 1, 0xC0C0C0);
    int np = t->simple ? 1 : t->nparts;
    for (int i = 0; i < np; i++) {
        RECT r;
        if (t->simple) { r.left = 2; r.right = cw - 2; r.top = 2; r.bottom = ch - 1; }
        else sb_part_rect(w, t, i, &r);
        if (r.right <= r.left) continue;
        const char *tx = t->simple ? t->text[32] : t->text[i];
        if (!t->simple && i < np - 1) wl_fill(&s, &c, ox + r.right + 1, oy + 4, 1, ch - 8, 0xB0B0B0);
        int pi = t->simple ? 32 : i;
        if (t->isod[pi]) {
            /* SBT_OWNERDRAW: the parent draws the part (WM_DRAWITEM) */
            u32 dis[12] = { 0, w->id, (u32)pi, 1, 0, w->hwnd, ddc, (u32)r.left, (u32)r.top, (u32)r.right, (u32)r.bottom, t->od[pi] };
            if (w->parent) wl_send(w->parent, 0x2B, w->id, (LPARAM)dis);
            continue;
        }
        if (!tx || !tx[0]) continue;
        RECT tc = { ox + r.left, oy + r.top, ox + r.right, oy + r.bottom };
        if (tc.left < c.left) tc.left = c.left;
        if (tc.top < c.top) tc.top = c.top;
        if (tc.right > c.right) tc.right = c.right;
        if (tc.bottom > c.bottom) tc.bottom = c.bottom;
        /* text may hold tabs: centre after one, right-align after two */
        const char *p = tx; int tabs = 0; while (*p == '\t') { p++; tabs++; }
        int n = (int)wl_strlen(p), tw = wl_text_w(p, n, 1);
        int x = tabs == 1 ? ox + r.left + (r.right - r.left - tw) / 2 : tabs >= 2 ? ox + r.right - tw - 2 : ox + r.left + 2;
        wl_text(&s, &tc, x, oy + (ch - 16) / 2 + 1, p, n, 0, 1, 1);
    }
    if (w->style & 0x100) for (int q = 0; q < 3; q++) for (int k = 0; k <= q; k++) wl_fill(&s, &c, ox + cw - 4 - k * 4, oy + ch - 4 - (q - k) * 4, 2, 2, 0x909090);   /* SBARS_SIZEGRIP */
    if (hdc) wl_dc_release(hdc);
    wl_ui_dirty();
}
static LRESULT WINAPI status_proc(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    win_t *w = WP(h);
    if (!w) return 0;
    sb_t *t = sb_of(w);
    switch (m) {
    case WM_PAINT: { u32 ps[16]; begin_paint_struct(w, ps, 0); wl_dc_release(ps[0]); sb_paint(w, 0); return 0; }
    case 0x317: case 0x318: sb_paint(w, (u32)wp); return 0;              /* WM_PRINT / WM_PRINTCLIENT */
    case WM_ERASEBKGND: return 1;
    case WM_CREATE: sb_autosize(w, t); break;
    case WM_DESTROY: for (int i = 0; i < 33; i++) { wl_free(t->text[i]); t->text[i] = 0; } return 0;
    case WM_SIZE: if (!t->simple || 1) { static int busy; if (!busy) { busy = 1; sb_autosize(w, t); busy = 0; } } return 0;
    case 0x2005: case 0x2006: return 1;
    case 0x2007: case 0x2008: return 6;
    case WM_SETTEXT: {
        LRESULT r = def_proc(w, m, wp, lp, 0);
        wl_free(t->text[0]); t->text[0] = w->text ? wl_strdup(w->text) : 0;
        invalidate(w, 0, 0);
        return r; }
    case 0x401: case 0x40B: {                                            /* SB_SETTEXTA / W */
        int i = (int)(wp & 0xFF); if (i == 255) i = 32; else if (i > 31) return 0;
        wl_free(t->text[i]);
        t->text[i] = (wp & 0x1000) ? 0 : lp ? (m == 0x40B ? wl_w2a_dup((const WCHAR *)lp) : wl_strdup((const char *)lp)) : 0;   /* SBT_OWNERDRAW: no text */
        t->isod[i] = (wp & 0x1000) != 0; t->od[i] = (u32)lp;
        invalidate(w, 0, 0);
        return 1; }
    case 0x402: case 0x40D: case 0x403: case 0x40C: {                    /* SB_GETTEXT / SB_GETTEXTLENGTH (A / W) */
        int i = (int)(wp & 0xFF); if (i == 255) i = 32; else if (i > 31) return 0;
        if (t->isod[i] && (m == 0x402 || m == 0x40D)) return t->od[i];
        const char *s = t->text[i] ? t->text[i] : "";
        u32 n = wl_strlen(s);
        if ((m == 0x402 || m == 0x40D) && lp) { if (m == 0x40D) wl_a2w(s, -1, (WCHAR *)lp, (int)n + 1); else wl_strcpy((char *)lp, s); }
        return n; }
    case 0x404: {                                                        /* SB_SETPARTS */
        int n = (int)wp; const int *e = (const int *)lp;
        if (n < 1 || n > 32 || !e) return 0;
        for (int i = 0; i < n; i++) t->edge[i] = e[i];
        t->nparts = n;
        invalidate(w, 0, 0);
        return 1; }
    case 0x406: { int *e = (int *)lp; if (e) for (int i = 0; i < t->nparts && i < (int)wp; i++) e[i] = t->edge[i]; return t->nparts; }   /* SB_GETPARTS */
    case 0x407: { int *b = (int *)lp; if (b) { b[0] = 0; b[1] = 2; b[2] = 2; } return 1; }   /* SB_GETBORDERS */
    case 0x408: t->minh = (int)wp; return 0;                             /* SB_SETMINHEIGHT */
    case 0x409: t->simple = wp != 0; invalidate(w, 0, 0); return 0;     /* SB_SIMPLE */
    case 0x40A: { RECT *r = (RECT *)lp; if (!r || (int)wp >= t->nparts) return 0; sb_part_rect(w, t, (int)wp, r); return 1; }   /* SB_GETRECT */
    case 0x40E: return t->simple;                                        /* SB_ISSIMPLE */
    case 0x40F: case 0x410: case 0x411: case 0x412: case 0x413: return 1;   /* icons, tips */
    case 0x414: return 0;                                                /* SB_GETICON */
    case 0x2001: return 0;                                               /* SB_SETBKCOLOR */
    }
    return def_proc(w, m, wp, lp, 0);
}

/* -------------------------------------------------------------- rebar -- */
typedef struct { u32 child, style, id, lparam; int cxmin, cymin, cx, cxideal; char *text; int hid; } rbb_t;
typedef struct { rbb_t b[16]; int n, height; } rb_t;
static rb_t *rb_of(win_t *w)
{
    if (!w->extra || w->cbextra != -6) {
        w->extra = wl_alloc(sizeof(rb_t));
        w->cbextra = -6;
    }
    return (rb_t *)w->extra;
}
static void rb_layout(win_t *w, rb_t *t)
{
    win_t *p = WP(w->parent);
    int pw = w->w, ph = 0;
    if (p) client_size(p, &pw, &ph);
    if (w->style & 0x8) pw = w->w;                                       /* CCS_NOPARENTALIGN */
    /* rows of bands: RBBS_BREAK starts a new one */
    int y = 0, i = 0;
    while (i < t->n) {
        int j = i, rowh = 0;
        for (; j < t->n; j++) {
            if (j > i && (t->b[j].style & 1)) break;
            if (t->b[j].style & 8) continue;                             /* RBBS_HIDDEN */
            int ch = t->b[j].cymin > 0 ? t->b[j].cymin : 24;
            if (t->b[j].child) { win_t *c = WP(t->b[j].child); if (c && t->b[j].cymin <= 0) ch = c->h; }
            if (ch > rowh) rowh = ch;
        }
        int x = 0, vis = 0;
        for (int k = i; k < j; k++) if (!(t->b[k].style & 8)) vis++;
        if (!vis) {                                                      /* a row of hidden bands takes no room */
            for (int k = i; k < j; k++) if (t->b[k].child) { win_t *c = WP(t->b[k].child); if (c && (c->style & WS_VISIBLE)) { c->style &= ~WS_VISIBLE; t->b[k].hid = 1; } }
            i = j; continue;
        }
        if (rowh <= 0) rowh = 24;
        int left = pw;
        for (int k = i; k < j; k++) {
            rbb_t *b = &t->b[k];
            if (b->style & 8) { if (b->child) { win_t *c = WP(b->child); if (c && (c->style & WS_VISIBLE)) { c->style &= ~WS_VISIBLE; b->hid = 1; } } continue; }
            if (b->hid && b->child) { win_t *c = WP(b->child); if (c) c->style |= WS_VISIBLE; b->hid = 0; }   /* shown again */
            vis--;
            int hdr = (b->style & 0x80) ? 0 : 8;                          /* RBBS_NOGRIPPER */
            if (b->text && b->text[0]) hdr += wl_text_w(b->text, (int)wl_strlen(b->text), 1) + 6;
            int bw = vis == 0 ? left : (b->cx > 0 ? b->cx : b->cxideal > 0 ? b->cxideal + hdr : b->cxmin + hdr);
            if (bw > left) bw = left;
            if (b->child) {
                win_t *c = WP(b->child);
                if (c) {
                    int chh = b->cymin > 0 ? b->cymin : c->h;
                    if (chh > rowh) chh = rowh;
                    set_pos(c, x + hdr, y + 2 + (rowh - chh) / 2, bw - hdr - 2 > 0 ? bw - hdr - 2 : 0, chh, 1, 1);
                }
            }
            x += bw; left -= bw;
        }
        y += rowh + 4;
        i = j;
    }
    int old = t->height;
    t->height = y;
    if (!(w->style & 0x4)) {                                             /* CCS_NORESIZE */
        if (w->style & 0x8) set_pos(w, w->x, w->y, w->w, t->height, 0, 1);
        else set_pos(w, 0, (w->style & 3) == 3 ? ph - t->height : 0, pw, t->height, 1, 1);
    }
    if (old != t->height && w->parent) {
        u32 nm[3] = { w->hwnd, w->id, (u32)-831 };                       /* RBN_HEIGHTCHANGE */
        wl_send(w->parent, 0x4E, w->id, (LPARAM)nm);
    }
}
/* REBARBANDINFO: cbSize, fMask, fStyle, clrFore, clrBack, lpText, cch, iImage, hwndChild,
 * cxMinChild, cyMinChild, cx, hbmBack, wID, cyChild, cyMaxChild, cyIntegral, cxIdeal, lParam, cxHeader */
static void rb_set(win_t *w, rbb_t *b, const u32 *bi, int wide)
{
    u32 mask = bi[1], sz = bi[0];
    if (mask & 1) b->style = bi[2];
    if (mask & 4) { wl_free(b->text); b->text = bi[5] && bi[5] != 0xFFFFFFFF ? (wide ? wl_w2a_dup((const WCHAR *)bi[5]) : wl_strdup((const char *)bi[5])) : 0; }
    if (mask & 0x10) {
        b->child = bi[8];
        win_t *c = WP(b->child);
        if (c) { c->style |= WS_CHILD | WS_VISIBLE; c->parent = w->hwnd; }
    }
    if (mask & 0x20) { b->cxmin = (int)bi[9]; b->cymin = (int)bi[10]; }
    if (mask & 0x40) b->cx = (int)bi[11];
    if (mask & 0x100) b->id = bi[13];
    if ((mask & 0x200) && sz >= 18 * 4) b->cxideal = (int)bi[17];
    if ((mask & 0x400) && sz >= 19 * 4) b->lparam = bi[18];
}
static LRESULT WINAPI rebar_proc(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    win_t *w = WP(h);
    if (!w) return 0;
    rb_t *t = rb_of(w);
    switch (m) {
    case WM_PAINT: {
        u32 ps[16]; begin_paint_struct(w, ps, 0); wl_dc_release(ps[0]);
        u32 hdc; wl_surf_t s; int ox, oy; RECT c;
        ctl_surface(w, &hdc, &s, &ox, &oy, &c);
        int cw, ch; client_size(w, &cw, &ch);
        wl_fill(&s, &c, ox, oy, cw, ch, 0xF0F0F0);
        wl_fill(&s, &c, ox, oy + ch - 1, cw, 1, 0xC8C8C8);
        wl_dc_release(hdc);
        wl_ui_dirty();
        return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_DESTROY: for (int i = 0; i < t->n; i++) { wl_free(t->b[i].text); t->b[i].text = 0; } t->n = 0; return 0;
    case WM_SIZE: { static int busy; if (!busy) { busy = 1; rb_layout(w, t); busy = 0; } return 0; }
    case 0x4E: case WM_COMMAND:                                 /* the bands' children talk to the rebar's parent */
        return w->parent ? wl_send(w->parent, m, wp, lp) : 0;
    case 0x2005: case 0x2006: return 1;
    case 0x2007: case 0x2008: return 6;
    case 0x401: case 0x40A: {                                            /* RB_INSERTBANDA / W */
        const u32 *bi = (const u32 *)lp;
        if (!bi || t->n >= 16) return 0;
        int at = (int)wp; if (at < 0 || at > t->n) at = t->n;
        for (int k = t->n; k > at; k--) t->b[k] = t->b[k - 1];
        memset(&t->b[at], 0, sizeof(rbb_t));
        t->n++;
        rb_set(w, &t->b[at], bi, m == 0x40A);
        rb_layout(w, t);
        invalidate(w, 0, 0);
        return 1; }
    case 0x402: {                                                        /* RB_DELETEBAND */
        int i = (int)wp; if (i < 0 || i >= t->n) return 0;
        wl_free(t->b[i].text);
        for (int k = i; k < t->n - 1; k++) t->b[k] = t->b[k + 1];
        t->n--; rb_layout(w, t); return 1; }
    case 0x403: case 0x404: return 1;                                    /* RB_GET/SETBARINFO */
    case 0x406: case 0x40B: {                                            /* RB_SETBANDINFOA / W */
        int i = (int)wp; const u32 *bi = (const u32 *)lp;
        if (!bi || i < 0 || i >= t->n) return 0;
        rb_set(w, &t->b[i], bi, m == 0x40B);
        rb_layout(w, t);
        invalidate(w, 0, 0);
        return 1; }
    case 0x407: return 0;                                                /* RB_SETPARENT */
    case 0x408: return 0;                                                /* RB_HITTEST */
    case 0x409: {                                                        /* RB_GETRECT */
        RECT *r = (RECT *)lp; int i = (int)wp;
        if (!r || i < 0 || i >= t->n) return 0;
        win_t *c = WP(t->b[i].child);
        if (c) { r->left = c->x - 8; r->top = c->y - 2; r->right = c->x + c->w; r->bottom = c->y + c->h + 2; }
        else { r->left = r->top = 0; r->right = w->w; r->bottom = t->height; }
        return 1; }
    case 0x40C: return t->n;                                             /* RB_GETBANDCOUNT */
    case 0x40D: { int rows = t->n ? 1 : 0; for (int i = 1; i < t->n; i++) if (t->b[i].style & 1) rows++; return rows; }   /* RB_GETROWCOUNT */
    case 0x40E: return t->n ? 28 : 0;                                    /* RB_GETROWHEIGHT */
    case 0x410: { for (int i = 0; i < t->n; i++) if ((int)t->b[i].id == (int)wp) return i; return -1; }   /* RB_IDTOINDEX */
    case 0x411: case 0x412: case 0x413: case 0x414: return 0;
    case 0x417: rb_layout(w, t); return 1;                               /* RB_SIZETORECT */
    case 0x41B: return t->height;                                        /* RB_GETBARHEIGHT */
    case 0x41C: case 0x41D: {                                            /* RB_GETBANDINFOW / A */
        u32 *bi = (u32 *)lp; int i = (int)wp;
        if (!bi || i < 0 || i >= t->n) return 0;
        rbb_t *b = &t->b[i]; u32 mask = bi[1];
        if (mask & 1) bi[2] = b->style;
        if (mask & 0x10) bi[8] = b->child;
        if (mask & 0x20) { bi[9] = (u32)b->cxmin; bi[10] = (u32)b->cymin; }
        if (mask & 0x40) bi[11] = (u32)b->cx;
        if (mask & 0x100) bi[13] = b->id;
        if ((mask & 0x200) && bi[0] >= 18 * 4) bi[17] = (u32)b->cxideal;
        if ((mask & 0x400) && bi[0] >= 19 * 4) bi[18] = b->lparam;
        if ((mask & 4) && bi[5] && (int)bi[6] > 0) { const char *s = b->text ? b->text : ""; if (m == 0x41C) { wl_a2w(s, -1, (WCHAR *)bi[5], (int)bi[6]); ((WCHAR *)bi[5])[bi[6] - 1] = 0; } else wl_strncpy0((char *)bi[5], s, bi[6]); }
        return 1; }
    case 0x41E: case 0x41F: return 0;                                    /* RB_MINIMIZEBAND / MAXIMIZEBAND */
    case 0x422: { RECT *r = (RECT *)lp; if (r) { r->left = 8; r->top = 2; r->right = 0; r->bottom = 2; } return 1; }   /* RB_GETBANDBORDERS */
    case 0x423: {                                                        /* RB_SHOWBAND */
        int i = (int)wp; if (i < 0 || i >= t->n) return 0;
        if (lp) { t->b[i].style &= ~8u; win_t *c = WP(t->b[i].child); if (c) c->style |= WS_VISIBLE; }
        else t->b[i].style |= 8;
        rb_layout(w, t); invalidate(w, 0, 0); return 1; }
    case 0x425: return 0;
    case 0x426: case 0x427: return 0;
    }
    return def_proc(w, m, wp, lp, 0);
}
