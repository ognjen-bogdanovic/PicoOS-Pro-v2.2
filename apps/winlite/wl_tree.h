/* wl_tree.h -- SysTreeView32, the tree control of comctl32 (PuTTY's
 * category list, settings dialogs, folder pickers).  Included into
 * wl_user.c: it needs the window structure and the drawing helpers.
 * Written from the documented messages; items live in a small table per
 * control, HTREEITEM is a pointer to the item. */

typedef struct tvi {
    struct tvi *parent, *child, *next;
    char *text;
    u32 state, lparam;
    int image, simage, children;      /* children: -1 = "ask" (I_CHILDRENCALLBACK), else count hint */
} tvi_t;
typedef struct {
    tvi_t root;                       /* invisible; its children are the top items */
    tvi_t *sel;
    int top;                          /* first visible row */
    int indent, wide, count;
    u32 stateil, normil;              /* image lists the program set */
} tree_t;

#define TVI_ROOT  0xFFFF0000u
#define TVI_FIRST 0xFFFF0001u
#define TVI_LAST  0xFFFF0002u
#define TVI_SORT  0xFFFF0003u
#define TV_ROW 18

static tree_t *tree_of(win_t *w)
{
    if (!w->extra || w->cbextra != -1) {
        w->extra = wl_alloc(sizeof(tree_t));
        w->cbextra = -1;                                 /* marks "tree data" */
        ((tree_t *)w->extra)->indent = 19;
    }
    return (tree_t *)w->extra;
}
/* check boxes: TVS_CHECKBOXES, or a state image list (NSIS components) */
static int tv_has_state(win_t *w, tree_t *t, tvi_t *i) { return ((w->style & 0x100) || t->stateil) && ((i->state >> 12) & 0xF); }
static tvi_t *tv_item(tree_t *t, u32 h) { return (!h || h == TVI_ROOT) ? &t->root : (tvi_t *)h; }
static int tv_visible(tree_t *t, tvi_t *i)
{
    for (tvi_t *p = i->parent; p && p != &t->root; p = p->parent) if (!(p->state & 0x20)) return 0;
    return 1;
}
/* the item after `i` in display order (expanded children first) */
static tvi_t *tv_next_vis(tree_t *t, tvi_t *i)
{
    if (i->child && (i->state & 0x20)) return i->child;
    while (i && i != &t->root) {
        if (i->next) return i->next;
        i = i->parent;
    }
    return 0;
}
static int tv_depth(tree_t *t, tvi_t *i) { int d = 0; for (tvi_t *p = i->parent; p && p != &t->root; p = p->parent) d++; return d; }
static int tv_row_of(tree_t *t, tvi_t *x)
{
    int r = 0;
    for (tvi_t *i = t->root.child; i; i = tv_next_vis(t, i), r++) if (i == x) return r;
    return -1;
}
static tvi_t *tv_at_row(tree_t *t, int row)
{
    int r = 0;
    for (tvi_t *i = t->root.child; i; i = tv_next_vis(t, i), r++) if (r == row) return i;
    return 0;
}
static int tv_rows(tree_t *t) { int r = 0; for (tvi_t *i = t->root.child; i; i = tv_next_vis(t, i)) r++; return r; }
static void tv_free(tvi_t *i)
{
    while (i) { tvi_t *n = i->next; tv_free(i->child); wl_free(i->text); wl_free(i); i = n; }
}
static void tv_unlink(tvi_t *i)
{
    tvi_t **pp = &i->parent->child;
    while (*pp && *pp != i) pp = &(*pp)->next;
    if (*pp) *pp = i->next;
}
static int tv_contains(tvi_t *a, tvi_t *b) { for (; b; b = b->parent) if (a == b) return 1; return 0; }

/* TVITEM: mask, hItem, state, stateMask, pszText, cchTextMax, iImage,
 * iSelectedImage, cChildren, lParam */
static void tv_set(tvi_t *i, const u32 *it, int wide)
{
    u32 mask = it[0];
    if ((mask & 1) && it[4] != 0xFFFFFFFFu) {            /* TVIF_TEXT (not LPSTR_TEXTCALLBACK) */
        wl_free(i->text);
        i->text = it[4] ? (wide ? wl_w2a_dup((const WCHAR *)it[4]) : wl_strdup((const char *)it[4])) : 0;
    }
    if (mask & 2) i->image = (int)it[6];
    if (mask & 0x20) i->simage = (int)it[7];
    if (mask & 4) i->lparam = it[9];
    if (mask & 8) i->state = (i->state & ~it[3]) | (it[2] & it[3]);
    if (mask & 0x40) i->children = (int)it[8];
}
static void tv_get(tvi_t *i, u32 *it, int wide, tvi_t *sel)
{
    u32 mask = it[0];
    if (mask & 1) {
        const char *s = i->text ? i->text : "";
        int n = (int)it[5];
        if (it[4] && n > 0) {
            if (wide) wl_a2w(s, -1, (WCHAR *)it[4], n);
            else wl_strncpy0((char *)it[4], s, (size_t)n);
        }
    }
    if (mask & 2) it[6] = (u32)i->image;
    if (mask & 0x20) it[7] = (u32)i->simage;
    if (mask & 4) it[9] = i->lparam;
    if (mask & 8) it[2] = (i->state | (i == sel ? 2 : 0)) & (it[3] ? it[3] : 0xFFFF);
    if (mask & 0x40) it[8] = i->child ? 1 : (u32)(i->children > 0 ? 1 : 0);
}
static void tv_fill_item(u32 *it, tvi_t *i)
{
    memset(it, 0, 40);
    if (!i) return;
    it[0] = 0x7F; it[1] = (u32)i; it[2] = i->state; it[3] = 0xFFFF;
    it[4] = (u32)(i->text ? i->text : ""); it[6] = (u32)i->image; it[7] = (u32)i->simage; it[9] = i->lparam;
}
/* WM_NOTIFY to the parent: NMHDR + action + itemOld + itemNew + ptDrag */
static LRESULT tv_notify(win_t *w, int code_a, int code_w, u32 action, tvi_t *old, tvi_t *nw)
{
    u32 nm[3 + 1 + 10 + 10 + 2];
    memset(nm, 0, sizeof nm);
    tree_t *t = tree_of(w);
    nm[0] = w->hwnd; nm[1] = w->id; nm[2] = (u32)(t->wide ? code_w : code_a);
    nm[3] = action;
    tv_fill_item(nm + 4, old);
    tv_fill_item(nm + 14, nw);
    WCHAR *wo = 0, *wn = 0;
    if (t->wide) {                                       /* the W notifications carry wide text */
        if (old) { wo = wl_a2w_dup(old->text ? old->text : ""); nm[8] = (u32)wo; }
        if (nw) { wn = wl_a2w_dup(nw->text ? nw->text : ""); nm[18] = (u32)wn; }
    }
    LRESULT r = w->parent ? wl_send(w->parent, 0x4E, w->id, (LPARAM)nm) : 0;
    wl_free(wo); wl_free(wn);
    return r;
}
static void tv_ensure_visible(win_t *w, tvi_t *i)
{
    tree_t *t = tree_of(w);
    for (tvi_t *p = i->parent; p && p != &t->root; p = p->parent) p->state |= 0x20;
    int cw, ch; client_size(w, &cw, &ch);
    int rows = ch / TV_ROW; if (rows < 1) rows = 1;
    int r = tv_row_of(t, i);
    if (r < t->top) t->top = r;
    if (r >= t->top + rows) t->top = r - rows + 1;
    if (t->top < 0) t->top = 0;
}
static int tv_select(win_t *w, tvi_t *i, u32 action)
{
    tree_t *t = tree_of(w);
    if (i == &t->root) i = 0;
    if (t->sel == i) { if (i) tv_ensure_visible(w, i); return 1; }
    if (tv_notify(w, -401, -450, action, t->sel, i)) return 0;      /* TVN_SELCHANGING: cancelled */
    tvi_t *old = t->sel;
    t->sel = i;
    if (i) tv_ensure_visible(w, i);
    invalidate(w, 0, 0);
    tv_notify(w, -402, -451, action, old, i);                      /* TVN_SELCHANGED */
    return 1;
}
static int tv_expand(win_t *w, tvi_t *i, u32 how)
{
    tree_t *t = tree_of(w);
    if (!i || i == &t->root) return 0;
    int open = (i->state & 0x20) != 0, want;
    switch (how & 3) { case 1: want = 0; break; case 2: want = 1; break; case 3: want = !open; break; default: return 0; }
    if (want == open) return 1;
    if (tv_notify(w, -405, -454, want ? 2 : 1, 0, i)) return 0;     /* TVN_ITEMEXPANDING */
    if (want) i->state |= 0x20; else i->state &= ~0x20u;
    if (!want && t->sel && t->sel != i && tv_contains(i, t->sel)) tv_select(w, i, 0);
    tv_notify(w, -406, -455, want ? 2 : 1, 0, i);                  /* TVN_ITEMEXPANDED */
    invalidate(w, 0, 0);
    return 1;
}
static void tv_paint(win_t *w)
{
    tree_t *t = tree_of(w);
    u32 hdc; wl_surf_t s; int ox, oy; RECT c;
    ctl_surface(w, &hdc, &s, &ox, &oy, &c);
    int cw, ch; client_size(w, &cw, &ch);
    wl_fill(&s, &c, ox, oy, cw, ch, 0xFFFFFF);
    int border = (w->style & 0x00800000) || (w->exstyle & 0x200);  /* WS_BORDER / WS_EX_CLIENTEDGE */
    if (border) wl_frame3d(&s, &c, ox, oy, cw, ch, 1);
    int b = border ? 2 : 0;
    RECT in = { ox + b, oy + b, ox + cw - b, oy + ch - b };
    if (in.left < c.left) in.left = c.left;
    if (in.top < c.top) in.top = c.top;
    if (in.right > c.right) in.right = c.right;
    if (in.bottom > c.bottom) in.bottom = c.bottom;
    int has_btn = (w->style & 1) != 0, lines_root = (w->style & 4) != 0;     /* TVS_HASBUTTONS, TVS_LINESATROOT */
    int row = 0;
    for (tvi_t *i = t->root.child; i; i = tv_next_vis(t, i), row++) {
        if (row < t->top) continue;
        int y = oy + b + (row - t->top) * TV_ROW;
        if (y > oy + ch) break;
        int x = ox + b + 3 + tv_depth(t, i) * t->indent + (lines_root || has_btn ? t->indent : 0);
        int kids = i->child != 0 || i->children > 0 || i->children < 0;
        if (has_btn && kids && (i->parent != &t->root || lines_root || 1)) {
            int bx = x - t->indent + 4, by = y + 4;
            wl_fill(&s, &in, bx, by, 9, 9, 0x808080);
            wl_fill(&s, &in, bx + 1, by + 1, 7, 7, 0xFFFFFF);
            wl_fill(&s, &in, bx + 2, by + 4, 5, 1, 0);
            if (!(i->state & 0x20)) wl_fill(&s, &in, bx + 4, by + 2, 1, 5, 0);
        }
        if (tv_has_state(w, t, i)) {
            int si = (int)((i->state >> 12) & 0xF), cx = x + 1, cy = y + 2;
            int ro = si >= 4 && !(w->style & 0x100);
            wl_fill(&s, &in, cx, cy, 13, 13, ro ? 0xA0A0A0 : 0x404040);
            wl_fill(&s, &in, cx + 1, cy + 1, 11, 11, (si == 3 || si == 6) && !(w->style & 0x100) ? 0xC0C0C0 : 0xFFFFFF);
            if (si == 2 || si == 5 || ((si == 3 || si == 6) && !(w->style & 0x100))) {   /* the check mark */
                u32 col = ro || si == 3 || si == 6 ? 0x808080 : 0;
                for (int k = 0; k < 3; k++) { wl_fill(&s, &in, cx + 3 + k, cy + 5 + k, 1, 3, col); }
                for (int k = 0; k < 4; k++) { wl_fill(&s, &in, cx + 6 + k, cy + 6 - k, 1, 3, col); }
            }
            x += 16;
        }
        const char *tx = i->text ? i->text : "";
        int n = (int)wl_strlen(tx), tw = wl_text_w(tx, n, 1) + 4;
        int selected = i == t->sel;
        int show_sel = selected && (focus == w->hwnd || (w->style & 0x20));     /* TVS_SHOWSELALWAYS */
        if (show_sel) wl_fill(&s, &in, x, y + 1, tw, TV_ROW - 2, focus == w->hwnd ? 0x000080 : 0xC0C0C0);
        wl_text(&s, &in, x + 2, y + 1, tx, n, show_sel && focus == w->hwnd ? 0xFFFFFF : 0, 1, 1);
    }
    wl_dc_release(hdc);
    wl_ui_dirty();
}
static LRESULT WINAPI tree_proc(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    win_t *w = WP(h);
    if (!w) return 0;
    tree_t *t = tree_of(w);
    switch (m) {
    case WM_PAINT: { u32 ps[16]; begin_paint_struct(w, ps, 0); wl_dc_release(ps[0]); tv_paint(w); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_DESTROY: tv_free(t->root.child); t->root.child = 0; t->sel = 0; return 0;
    case WM_SETFOCUS: case WM_KILLFOCUS: invalidate(w, 0, 0); return 0;
    case WM_GETDLGCODE: return 0x1 | 0x2;
    case 0x1132: case 0x1100: {                                   /* TVM_INSERTITEMW / A */
        const u32 *is = (const u32 *)lp;
        if (m == 0x1132) t->wide = 1;
        tvi_t *par = tv_item(t, is[0]);
        tvi_t *i = wl_alloc(sizeof *i);
        i->parent = par;
        tv_set(i, is + 2, m == 0x1132);
        u32 after = is[1];
        tvi_t **pp = &par->child;
        if (after == TVI_FIRST) { }
        else if (after == TVI_SORT) { while (*pp && wl_stricmp((*pp)->text ? (*pp)->text : "", i->text ? i->text : "") <= 0) pp = &(*pp)->next; }
        else if (after == TVI_LAST || after == TVI_ROOT || !after) { while (*pp) pp = &(*pp)->next; }
        else { while (*pp && *pp != (tvi_t *)after) pp = &(*pp)->next; if (*pp) pp = &(*pp)->next; }
        i->next = *pp; *pp = i;
        t->count++;
        invalidate(w, 0, 0);
        return (LRESULT)i; }
    case 0x1101: {                                                 /* TVM_DELETEITEM */
        if (!lp || lp == (LPARAM)TVI_ROOT) { tv_free(t->root.child); t->root.child = 0; t->sel = 0; t->count = 0; t->top = 0; }
        else {
            tvi_t *i = (tvi_t *)lp;
            if (t->sel && tv_contains(i, t->sel)) t->sel = 0;
            tv_unlink(i); i->next = 0; tv_free(i);
            t->count--;
        }
        invalidate(w, 0, 0);
        return 1; }
    case 0x1102: return tv_expand(w, tv_item(t, lp), wp);         /* TVM_EXPAND */
    case 0x1104: {                                                 /* TVM_GETITEMRECT: *(HTREEITEM*)lp in */
        tvi_t *i = *(tvi_t **)lp;
        int r = tv_row_of(t, i);
        if (r < 0) return 0;
        RECT *rc = (RECT *)lp; int cw, ch; client_size(w, &cw, &ch);
        int x = 3 + tv_depth(t, i) * t->indent + ((w->style & 5) ? t->indent : 0) + (tv_has_state(w, t, i) ? 16 : 0);
        rc->left = wp ? x : 0; rc->right = wp ? x + wl_text_w(i->text ? i->text : "", (int)wl_strlen(i->text ? i->text : ""), 1) + 4 : cw;
        rc->top = (r - t->top) * TV_ROW; rc->bottom = rc->top + TV_ROW;
        return 1; }
    case 0x1105: return (LRESULT)t->count;                         /* TVM_GETCOUNT */
    case 0x1106: return (LRESULT)t->indent;
    case 0x1107: t->indent = wp < 10 ? 10 : (int)wp; invalidate(w, 0, 0); return 0;
    case 0x1108: return wp == 2 ? t->stateil : t->normil;         /* TVM_GETIMAGELIST */
    case 0x1109: { u32 o; if (wp == 2) { o = t->stateil; t->stateil = lp; } else { o = t->normil; t->normil = lp; } invalidate(w, 0, 0); return o; }
    case 0x110A: {                                                 /* TVM_GETNEXTITEM */
        tvi_t *i = lp ? (tvi_t *)lp : 0;
        switch (wp) {
        case 0: return (LRESULT)t->root.child;
        case 1: return i ? (LRESULT)i->next : 0;
        case 2: { if (!i) return 0; tvi_t *p = i->parent->child; if (p == i) return 0; while (p && p->next != i) p = p->next; return (LRESULT)p; }
        case 3: return i && i->parent != &t->root ? (LRESULT)i->parent : 0;
        case 4: return (LRESULT)(i ? i->child : t->root.child);
        case 5: return (LRESULT)tv_at_row(t, t->top);
        case 6: return i ? (LRESULT)tv_next_vis(t, i) : 0;
        case 7: { if (!i) return 0; int r = tv_row_of(t, i); return r > 0 ? (LRESULT)tv_at_row(t, r - 1) : 0; }
        case 8: return 0;
        case 9: return (LRESULT)t->sel;
        case 10: { int n = tv_rows(t); return n ? (LRESULT)tv_at_row(t, n - 1) : 0; }
        }
        return 0; }
    case 0x110B: {                                                 /* TVM_SELECTITEM */
        if (wp == 9 || wp == 0x8009) return tv_select(w, lp ? (tvi_t *)lp : 0, 0);
        if (wp == 5 && lp) { int r = tv_row_of(t, (tvi_t *)lp); if (r >= 0) t->top = r; invalidate(w, 0, 0); }
        return 1; }
    case 0x113E: case 0x110C: {                                   /* TVM_GETITEMW / A */
        u32 *it = (u32 *)lp;
        if (!it[1]) return 0;
        tv_get((tvi_t *)it[1], it, m == 0x113E, t->sel);
        return 1; }
    case 0x113F: case 0x110D: {                                   /* TVM_SETITEMW / A */
        u32 *it = (u32 *)lp;
        if (!it[1]) return 0;
        tv_set((tvi_t *)it[1], it, m == 0x113F);
        invalidate(w, 0, 0);
        return 1; }
    case 0x1110: { int cw, ch; client_size(w, &cw, &ch); return (LRESULT)(ch / TV_ROW); }   /* TVM_GETVISIBLECOUNT */
    case 0x1111: {                                                 /* TVM_HITTEST: TVHITTESTINFO { pt, flags, hItem } */
        u32 *hi = (u32 *)lp;
        int row = t->top + (int)hi[1] / TV_ROW;
        tvi_t *i = (int)hi[1] >= 0 ? tv_at_row(t, row) : 0;
        hi[2] = i ? 4 : 1; hi[3] = (u32)i;                         /* TVHT_ONITEMLABEL / NOWHERE */
        if (i) {
            int ix = 3 + tv_depth(t, i) * t->indent + ((w->style & 5) ? t->indent : 0), px = (int)hi[0];
            if (px < ix - t->indent) hi[2] = 0x100;                /* TVHT_ONITEMINDENT */
            else if (px < ix) hi[2] = 0x10;                        /* TVHT_ONITEMBUTTON */
            else if (tv_has_state(w, t, i) && px < ix + 16) hi[2] = 0x40;   /* TVHT_ONITEMSTATEICON */
            else if (px > ix + 16 + wl_text_w(i->text ? i->text : "", (int)wl_strlen(i->text ? i->text : ""), 1) + 4) hi[2] = 0x20;   /* TVHT_ONITEMRIGHT */
        }
        return (LRESULT)i; }
    case 0x1114: if (lp) { tv_ensure_visible(w, (tvi_t *)lp); invalidate(w, 0, 0); } return 1;   /* TVM_ENSUREVISIBLE */
    case 0x1113: case 0x1115: case 0x1116: return 1;               /* sort: kept in insertion order */
    case 0x2005: { int o = t->wide; t->wide = wp != 0; return o; } /* TVM_SETUNICODEFORMAT */
    case 0x2006: return t->wide;
    case 0x111D: case 0x111E: case 0x1127: case 0x1128: case 0x112C: case 0x111B: case 0x111C: return 0;  /* colours, item height, tooltips... */
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: {
        set_focus(h);
        int x = (s16)LO16(lp), y = (s16)HI16(lp);
        tvi_t *i = tv_at_row(t, t->top + y / TV_ROW);
        if (!i) return 0;
        int ix = 3 + tv_depth(t, i) * t->indent + ((w->style & 5) ? t->indent : 0);
        if (m == WM_LBUTTONDOWN && (w->style & 1) && x >= ix - t->indent && x < ix) { tv_expand(w, i, 3); return 0; }
        if ((w->style & 0x100) && tv_has_state(w, t, i) && x >= ix && x < ix + 16) {   /* TVS_CHECKBOXES: toggle */
            u32 si = (i->state >> 12) & 0xF;
            i->state = (i->state & ~0xF000u) | ((si == 2 ? 1u : 2u) << 12);
            invalidate(w, 0, 0);
        }
        tv_select(w, i, 1);                                        /* TVC_BYMOUSE */
        if (m == WM_LBUTTONDBLCLK) {
            u32 nm[3] = { h, w->id, (u32)-3 };                    /* NM_DBLCLK */
            if (!(w->parent && wl_send(w->parent, 0x4E, w->id, (LPARAM)nm))) tv_expand(w, i, 3);
        } else {
            u32 nm[3] = { h, w->id, (u32)-2 };                    /* NM_CLICK */
            if (w->parent) wl_send(w->parent, 0x4E, w->id, (LPARAM)nm);
        }
        return 0; }
    case WM_MOUSEWHEEL: {
        int d = (s16)HI16(wp) > 0 ? -3 : 3, n = tv_rows(t);
        t->top += d; if (t->top > n - 1) t->top = n - 1; if (t->top < 0) t->top = 0;
        invalidate(w, 0, 0);
        return 0; }
    case WM_KEYDOWN: {
        tvi_t *s = t->sel;
        if (!s) { if (t->root.child) tv_select(w, t->root.child, 2); return 0; }
        int r = tv_row_of(t, s);
        switch (wp) {
        case 0x26: if (r > 0) tv_select(w, tv_at_row(t, r - 1), 2); break;            /* up */
        case 0x28: { tvi_t *n = tv_next_vis(t, s); if (n) tv_select(w, n, 2); break; }  /* down */
        case 0x24: tv_select(w, t->root.child, 2); break;                             /* home */
        case 0x23: { int n = tv_rows(t); if (n) tv_select(w, tv_at_row(t, n - 1), 2); break; }
        case 0x25: if (s->child && (s->state & 0x20)) tv_expand(w, s, 1); else if (s->parent != &t->root) tv_select(w, s->parent, 2); break;
        case 0x27: if (s->child && !(s->state & 0x20)) tv_expand(w, s, 2); else if (s->child) tv_select(w, s->child, 2); break;
        case 0x6B: tv_expand(w, s, 2); break;
        case 0x6D: tv_expand(w, s, 1); break;
        }
        return 0; }
    }
    return def_proc(w, m, wp, lp, 0);
}
