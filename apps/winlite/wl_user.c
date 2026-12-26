/* wl_user.c -- WinLite's user32: window classes and windows, the message
 * queue, painting, timers, keyboard and mouse, the standard controls
 * (button, static, edit, listbox, combobox, scrollbar, progress), dialog
 * boxes from resources, message boxes, menus and the caret. */
#include "wl.h"

#define A(n) static u32 WINAPI n
typedef LRESULT (WINAPI *wndproc_t)(u32, UINT, WPARAM, LPARAM);

/* messages */
enum {
    WM_CREATE = 1, WM_DESTROY = 2, WM_MOVE = 3, WM_SIZE = 5, WM_ACTIVATE = 6, WM_SETFOCUS = 7, WM_KILLFOCUS = 8,
    WM_ENABLE = 0xA, WM_SETREDRAW = 0xB, WM_SETTEXT = 0xC, WM_GETTEXT = 0xD, WM_GETTEXTLENGTH = 0xE, WM_PAINT = 0xF,
    WM_CLOSE = 0x10, WM_QUIT = 0x12, WM_ERASEBKGND = 0x14, WM_SHOWWINDOW = 0x18, WM_ACTIVATEAPP = 0x1C,
    WM_SETCURSOR = 0x20, WM_GETMINMAXINFO = 0x24, WM_DRAWITEM = 0x2B, WM_SETFONT = 0x30, WM_GETFONT = 0x31,
    WM_WINDOWPOSCHANGED = 0x47, WM_NCCREATE = 0x81, WM_NCDESTROY = 0x82, WM_NCPAINT = 0x85, WM_NCACTIVATE = 0x86,
    WM_GETDLGCODE = 0x87, WM_KEYDOWN = 0x100, WM_KEYUP = 0x101, WM_CHAR = 0x102, WM_SYSKEYDOWN = 0x104,
    WM_SYSKEYUP = 0x105, WM_SYSCHAR = 0x106, WM_INITDIALOG = 0x110, WM_COMMAND = 0x111, WM_SYSCOMMAND = 0x112,
    WM_TIMER = 0x113, WM_HSCROLL = 0x114, WM_VSCROLL = 0x115, WM_INITMENUPOPUP = 0x117,
    WM_CTLCOLOREDIT = 0x133, WM_CTLCOLORLISTBOX = 0x134, WM_CTLCOLORBTN = 0x135, WM_CTLCOLORDLG = 0x136,
    WM_CTLCOLORSTATIC = 0x138, WM_MOUSEMOVE = 0x200, WM_LBUTTONDOWN = 0x201, WM_LBUTTONUP = 0x202,
    WM_LBUTTONDBLCLK = 0x203, WM_RBUTTONDOWN = 0x204, WM_RBUTTONUP = 0x205, WM_MBUTTONDOWN = 0x207,
    WM_MBUTTONUP = 0x208, WM_MOUSEWHEEL = 0x20A, WM_CAPTURECHANGED = 0x215, WM_USER = 0x400
};
#define WS_POPUP 0x80000000u
#define WS_CHILD 0x40000000u
#define WS_MINIMIZE 0x20000000u
#define WS_VISIBLE 0x10000000u
#define WS_DISABLED 0x08000000u
#define WS_MAXIMIZE 0x01000000u
#define WS_CAPTION 0x00C00000u
#define WS_BORDER 0x00800000u
#define WS_DLGFRAME 0x00400000u
#define WS_VSCROLL 0x00200000u
#define WS_HSCROLL 0x00100000u
#define WS_SYSMENU 0x00080000u
#define WS_THICKFRAME 0x00040000u
#define WS_GROUP 0x00020000u
#define WS_TABSTOP 0x00010000u
#define CW_USEDEFAULT 0x80000000u

/* ------------------------------------------------------------ data -- */
typedef struct wclass {
    char name[64];
    u32 atom, style, proc, hinst, icon, cursor, brush, menuname;
    int cbcls, cbwnd, unicode, builtin;
    u32 extra[8];
    struct wclass *next;
} wclass_t;

typedef struct { char *text; u32 data; } lbitem_t;
typedef struct menu menu_t;

typedef struct win {
    int used, seq;
    u32 hwnd;
    wclass_t *cls;
    u32 proc;
    int unicode;
    u32 style, exstyle;
    int x, y, w, h;                    /* window rect: parent client coords (screen for top-level) */
    u32 parent, owner, id, hinst, userdata;
    char *text;
    u8 *extra; int cbextra;
    u32 *buf; int bw, bh;              /* top-level: client pixels */
    int need_paint, erase;
    RECT upd, prc;
    menu_t *menu;
    int restore_x, restore_y, restore_w, restore_h;
    /* dialogs */
    int is_dialog, dlg_ended, dlg_modal;
    u32 dlgproc, dlg_result, defid;
    /* controls */
    int check, pressed, hot;
    int cbex;                          /* ComboBoxEx32: 1 ANSI, 2 Unicode notifications */
    char *et; int elen, ecap, ecaret, eanchor, elimit, etop, eleft, emod;
    lbitem_t *items; int nitems, capitems, cursel, topidx;
    u32 font, image;
    int sb[2][4];                      /* scroll: min max pos page */
    int prog[3];                       /* progress: min max pos */
    struct { char name[20]; u32 val; } props[4];
    int destroying;
    int need_size;                    /* top level: WM_SIZE/WM_MOVE wait for the first show (as on Windows) */
    u32 tid;                          /* creating thread (GetWindowThreadProcessId) */
} win_t;

#define NWIN 256
#define WBASE 0x00030000u
static win_t W[NWIN];
static int seq_counter;
static u32 z[NWIN]; static int nz;      /* top-level z order, bottom first */
static u32 focus, active, capture;
static u32 desktop;
static wclass_t *classes;
static u32 next_atom = 0xC000;

typedef struct { u32 hwnd; UINT msg; WPARAM wp; LPARAM lp; u32 time; POINT pt; u8 mods; } qmsg_t;
/* Shift/Ctrl/Alt as they were when the message being handled was queued:
 * GetKeyState answers with these, like Windows (bit0 shift, 1 ctrl, 2 alt, 7 valid) */
static u8 sync_mods;
static qmsg_t q[256]; static int qh, qt;
static int quit_posted; static u32 quit_code;
static u32 last_msg_time; static POINT last_msg_pt;

typedef struct { u32 hwnd, id, interval, next, proc; int used, pending; } timer_t;
static timer_t timers[64];

static struct { u32 hwnd; int w, h, x, y, shown, created; } caret;
static u32 pending_activate;
static int drag_on, drag_dx, drag_dy; static u32 drag_hwnd;
static u32 last_click_time, last_click_hwnd; static int last_click_x, last_click_y, prev_buttons;
static char clip_text[4096]; static int clip_has;
static int hooks_dummy;

static win_t *WP(u32 h)
{
    if (h < WBASE || h >= WBASE + NWIN * 4 || (h & 3)) return 0;
    win_t *w = &W[(h - WBASE) / 4];
    return w->used ? w : 0;
}
static int is_top(win_t *w) { return w && (!(w->style & WS_CHILD) || !w->parent || w->parent == desktop); }
static win_t *top_of(win_t *w) { while (w && !is_top(w)) w = WP(w->parent); return w; }
static int is_visible(win_t *w)
{
    for (; w; w = is_top(w) ? 0 : WP(w->parent)) if (!(w->style & WS_VISIBLE)) return 0;
    return 1;
}

extern u32 wl_syscolor(int i);
static u32 wl_now(void) { return api->ms(); }

/* -------------------------------------------------- non-client area -- */
static int border_of(win_t *w)
{
    u32 s = w->style;
    if (w->hwnd == desktop) return 0;
    if (!is_top(w)) {
        int b = 0;
        if (s & WS_BORDER) b = 1;
        if (w->exstyle & 0x200) b += 2;          /* WS_EX_CLIENTEDGE */
        if (w->exstyle & 0x1) b += 2;            /* WS_EX_DLGMODALFRAME */
        return b;
    }
    if (s & WS_THICKFRAME) return 4;
    if ((s & WS_CAPTION) || (s & WS_DLGFRAME) || (w->exstyle & 1)) return 3;
    if (s & WS_BORDER) return 1;
    return 0;
}
static int caption_of(win_t *w) { return (w->style & WS_CAPTION) == WS_CAPTION && w->hwnd != desktop ? 19 : 0; }
static int menubar_of(win_t *w) { return is_top(w) && w->menu ? 20 : 0; }
static void client_off(win_t *w, int *l, int *t)
{
    int b = border_of(w);
    *l = b; *t = b + caption_of(w) + menubar_of(w);
}
static void client_size(win_t *w, int *cw, int *ch)
{
    int l, t; client_off(w, &l, &t);
    int b = border_of(w);
    *cw = w->w - l - b; *ch = w->h - t - b;
    if (*cw < 0) *cw = 0;
    if (*ch < 0) *ch = 0;
}
/* client origin in screen coordinates */
static void client_origin(win_t *w, int *sx, int *sy)
{
    int x = 0, y = 0;
    for (win_t *c = w; c; c = is_top(c) ? 0 : WP(c->parent)) {
        int l, t; client_off(c, &l, &t);
        x += c->x + l; y += c->y + t;
        if (is_top(c)) break;
    }
    *sx = x; *sy = y;
}
/* client origin relative to the top-level's client area (= its buffer) */
static void buf_origin(win_t *w, int *bx, int *by)
{
    win_t *t = top_of(w);
    int tx, ty, cx, cy;
    client_origin(t, &tx, &ty);
    client_origin(w, &cx, &cy);
    *bx = cx - tx; *by = cy - ty;
}

static void ensure_buf(win_t *w)
{
    if (!is_top(w)) return;
    int cw, ch; client_size(w, &cw, &ch);
    if (cw < 1) cw = 1;
    if (ch < 1) ch = 1;
    if (w->buf && w->bw == cw && w->bh == ch) return;
    u32 *nb = wl_alloc((u32)cw * (u32)ch * 4);
    if (!nb) return;
    int hollow;
    u32 bg = w->cls ? wl_brush_px(w->cls->brush, &hollow) : 0xFFFFFF;
    if (!w->cls || hollow) bg = w->buf ? 0 : 0xFFFFFF;
    for (int i = 0; i < cw * ch; i++) nb[i] = bg;
    if (w->buf) {
        for (int y = 0; y < ch && y < w->bh; y++)
            memcpy(nb + y * cw, w->buf + y * w->bw, (size_t)(cw < w->bw ? cw : w->bw) * 4);
        wl_free(w->buf);
    }
    w->buf = nb; w->bw = cw; w->bh = ch;
}

int wl_window_surface(u32 hwnd, wl_surf_t *s, int *ox, int *oy, RECT *clip, int whole)
{
    win_t *w = WP(hwnd), *t = top_of(w);
    if (!w || !t) return 0;
    ensure_buf(t);
    if (!t->buf) return 0;
    s->pix = t->buf; s->w = t->bw; s->h = t->bh; s->stride = t->bw;
    int bx, by; buf_origin(w, &bx, &by);
    int cw, ch; client_size(w, &cw, &ch);
    RECT c = { bx, by, bx + cw, by + ch };
    if (whole) {
        int l, tt; client_off(w, &l, &tt);
        c.left -= l; c.top -= tt; c.right = c.left + w->w; c.bottom = c.top + w->h;
        bx -= l; by -= tt;
    }
    /* clip to every ancestor's client area */
    for (win_t *p = is_top(w) ? 0 : WP(w->parent); p; p = is_top(p) ? 0 : WP(p->parent)) {
        int px, py, pw, ph; buf_origin(p, &px, &py); client_size(p, &pw, &ph);
        if (px > c.left) c.left = px;
        if (py > c.top) c.top = py;
        if (px + pw < c.right) c.right = px + pw;
        if (py + ph < c.bottom) c.bottom = py + ph;
    }
    if (c.left < 0) c.left = 0;
    if (c.top < 0) c.top = 0;
    if (c.right > t->bw) c.right = t->bw;
    if (c.bottom > t->bh) c.bottom = t->bh;
    *ox = bx; *oy = by; *clip = c;
    return 1;
}
void wl_window_drawn(u32 hwnd) { (void)hwnd; wl_ui_dirty(); }

/* ------------------------------------------------------------ menus -- */
typedef struct { u32 flags, id; char text[64]; menu_t *sub; } mitem_t;
struct menu { int used, popup, n, cap; mitem_t *it; };
#define NMENU 1024
#define MBASE 0x00C80000u
static menu_t menus[NMENU];
static menu_t *MP(u32 h) { if (h < MBASE || h >= MBASE + NMENU * 4) return 0; menu_t *m = &menus[(h - MBASE) / 4]; return m->used ? m : 0; }
static u32 MH(menu_t *m) { return MBASE + (u32)(m - menus) * 4; }
static menu_t *menu_new(int popup) { for (int i = 0; i < NMENU; i++) if (!menus[i].used) { menu_t *m = &menus[i]; m->used = 1; m->popup = popup; m->n = 0; if (!m->it) { m->cap = 16; m->it = wl_alloc(m->cap * sizeof *m->it); if (!m->it) { m->used = 0; m->cap = 0; return 0; } } return m; } return 0; }

/* overlays: open dropdown menus and combobox lists, drawn above everything */
typedef struct { int kind; menu_t *m; u32 owner; int x, y, w, h, hover, item_h; } overlay_t;
static overlay_t ov[4]; static int nov;
static int track_result, track_done;

static void strip_amp(char *d, const char *s, int max, char *accel)
{
    int n = 0;
    if (accel) accel[0] = 0;
    for (; *s && n < max - 1; s++) {
        if (*s == '&') { if (s[1] == '&') { d[n++] = '&'; s++; } continue; }
        if (*s == '\t') { if (accel) wl_strncpy0(accel, s + 1, 24); break; }
        d[n++] = *s;
    }
    d[n] = 0;
}
static void open_menu_overlay(menu_t *m, u32 owner, int x, int y)
{
    if (!m || nov >= 4) return;
    overlay_t *o = &ov[nov++];
    o->kind = 1; o->m = m; o->owner = owner; o->hover = -1; o->item_h = 20;
    int wmax = 80, h = 4;
    for (int i = 0; i < m->n; i++) {
        char t[64], acc[24]; strip_amp(t, m->it[i].text, 64, acc);
        int tw = (int)wl_strlen(t) * 8 + 40 + (acc[0] ? (int)wl_strlen(acc) * 8 + 16 : 0);
        if (tw > wmax) wmax = tw;
        h += (m->it[i].flags & 0x800) ? 8 : 20;
    }
    o->w = wmax; o->h = h;
    if (x + o->w > wl_W) x = wl_W - o->w;
    if (y + o->h > wl_H) y = wl_H - o->h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    o->x = x; o->y = y;
    wl_ui_dirty();
}
static void close_overlays(int from) { if (from < nov) { nov = from; wl_ui_dirty(); } }
static int menu_item_at(overlay_t *o, int y, int *top)
{
    int yy = o->y + 2;
    for (int i = 0; i < o->m->n; i++) {
        int h = (o->m->it[i].flags & 0x800) ? 8 : 20;
        if (y >= yy && y < yy + h) { if (top) *top = yy; return i; }
        yy += h;
    }
    return -1;
}

/* ------------------------------------------------------ the queue -- */
static void post(u32 hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    int nh = (qh + 1) & 255;
    if (nh == qt) return;                               /* full: drop */
    if (msg == WM_MOUSEMOVE && qh != qt) {               /* coalesce moves */
        int last = (qh - 1) & 255;
        if (q[last].msg == WM_MOUSEMOVE && q[last].hwnd == hwnd) { q[last].wp = wp; q[last].lp = lp; return; }
    }
    q[qh].hwnd = hwnd; q[qh].msg = msg; q[qh].wp = wp; q[qh].lp = lp;
    q[qh].time = wl_now(); q[qh].pt.x = wl_mouse_x; q[qh].pt.y = wl_mouse_y;
    q[qh].mods = (u8)(0x80 | (wl_vk_down[0x10] ? 1 : 0) | (wl_vk_down[0x11] ? 2 : 0) | (wl_vk_down[0x12] ? 4 : 0));
    qh = nh;
}

/* ------------------------------------------------------ calling procs -- */
static int is_text_in(UINT m) { return m == WM_SETTEXT || m == 0xC2 || m == 0x180 || m == 0x181 || m == 0x18F || m == 0x18C || m == 0x1A2 || m == 0x143 || m == 0x14A || m == 0x14C || m == 0x14D || m == 0x158; }
static int is_text_out(UINT m) { return m == WM_GETTEXT || m == 0x189 || m == 0x148 || m == 0xC4; }

static LRESULT raw_call(u32 proc, u32 h, UINT m, WPARAM wp, LPARAM lp) { return proc ? ((wndproc_t)proc)(h, m, wp, lp) : 0; }

/* call `proc` that expects `to_w` text with a message from a `from_w` sender */
static LRESULT call_translated(u32 proc, int to_w, int from_w, u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    if (to_w == from_w || !lp) return raw_call(proc, h, m, wp, lp);
    if (is_text_in(m)) {
        void *tmp = from_w ? (void *)wl_w2a_dup((const WCHAR *)lp) : (void *)wl_a2w_dup((const char *)lp);
        LRESULT r = raw_call(proc, h, m, wp, (LPARAM)tmp);
        wl_free(tmp);
        return r;
    }
    if (is_text_out(m)) {
        u32 max = m == WM_GETTEXT ? wp : m == 0xC4 ? *(u16 *)lp : 1024;
        if (max == 0) return 0;
        if (max > 32768) max = 32768;
        if (from_w) {
            char *tmp = wl_alloc(max + 2);
            if (m == 0xC4) *(u16 *)tmp = (u16)max;
            LRESULT r = raw_call(proc, h, m, m == WM_GETTEXT ? max : wp, (LPARAM)tmp);
            int n = wl_a2w(tmp, (int)(r < max ? r : max), (WCHAR *)lp, (int)max);
            if (m != 0xC4 && n < (int)max) ((WCHAR *)lp)[n] = 0;
            wl_free(tmp);
            return (LRESULT)n;
        } else {
            WCHAR *tmp = wl_alloc(max * 2 + 4);
            if (m == 0xC4) tmp[0] = (WCHAR)max;
            LRESULT r = raw_call(proc, h, m, m == WM_GETTEXT ? max : wp, (LPARAM)tmp);
            int n = wl_w2a(tmp, (int)(r < max ? r : max), (char *)lp, (int)max);
            if (m != 0xC4 && n < (int)max) ((char *)lp)[n] = 0;
            wl_free(tmp);
            return (LRESULT)n;
        }
    }
    return raw_call(proc, h, m, wp, lp);
}
static int proc_is_builtin(u32 proc);
static int proc_wide(win_t *w, u32 proc) { return proc_is_builtin(proc) ? 0 : w ? w->unicode : 0; }
static LRESULT send_x(u32 hwnd, UINT m, WPARAM wp, LPARAM lp, int from_w)
{
    win_t *w = WP(hwnd);
    if (!w) return 0;
    return call_translated(w->proc, proc_wide(w, w->proc), from_w, hwnd, m, wp, lp);
}
LRESULT wl_send(u32 hwnd, UINT msg, WPARAM wp, LPARAM lp) { return send_x(hwnd, msg, wp, lp, 0); }
static void notify_parent(win_t *w, int code)
{
    if (w->parent && w->parent != desktop) wl_send(w->parent, WM_COMMAND, MKLONG(w->id, code), w->hwnd);
}

/* ----------------------------------------------------------- painting -- */
static void invalidate(win_t *w, const RECT *r, int erase)
{
    if (!w) return;
    int cw, ch; client_size(w, &cw, &ch);
    RECT a = r ? *r : (RECT){ 0, 0, cw, ch };
    if (w->need_paint) {
        if (a.left < w->upd.left) w->upd.left = a.left;
        if (a.top < w->upd.top) w->upd.top = a.top;
        if (a.right > w->upd.right) w->upd.right = a.right;
        if (a.bottom > w->upd.bottom) w->upd.bottom = a.bottom;
    } else w->upd = a;
    w->need_paint = 1;
    if (erase) w->erase = 1;
    /* children overlapping the area repaint after the parent */
    for (int i = 0; i < NWIN; i++) {
        win_t *c = &W[i];
        if (c->used && c->parent == w->hwnd && !is_top(c)) {
            if (c->x < a.right && c->x + c->w > a.left && c->y < a.bottom && c->y + c->h > a.top) {
                RECT cr = { a.left - c->x, a.top - c->y, a.right - c->x, a.bottom - c->y };
                int l, t; client_off(c, &l, &t);
                cr.left -= l; cr.right -= l; cr.top -= t; cr.bottom -= t;
                invalidate(c, &cr, 1);
            }
        }
    }
    wl_ui_dirty();
}
static void draw_child_border(win_t *w)
{
    int b = border_of(w);
    if (!b || is_top(w)) return;
    wl_surf_t s; int ox, oy; RECT c;
    if (!wl_window_surface(w->hwnd, &s, &ox, &oy, &c, 1)) return;
    if (w->exstyle & 0x200) {
        wl_frame3d(&s, &c, ox, oy, w->w, w->h, 1);
        if (b > 2 && (w->style & WS_BORDER)) { RECT c2 = c; wl_fill(&s, &c2, ox + 2, oy + 2, w->w - 4, 1, 0); }
    } else if (w->exstyle & 1) wl_frame3d(&s, &c, ox, oy, w->w, w->h, 0);
    else {
        wl_fill(&s, &c, ox, oy, w->w, 1, 0); wl_fill(&s, &c, ox, oy + w->h - 1, w->w, 1, 0);
        wl_fill(&s, &c, ox, oy, 1, w->h, 0); wl_fill(&s, &c, ox + w->w - 1, oy, 1, w->h, 0);
    }
}
/* find the next window needing a paint, parents before children */
static win_t *paint_candidate(u32 filter, win_t *root)
{
    if (root) {
        if (root->need_paint && is_visible(root) && (!filter || filter == root->hwnd)) return root;
        win_t *best = 0;
        for (int i = 0; i < NWIN; i++) {
            win_t *c = &W[i];
            if (c->used && c->parent == root->hwnd && !is_top(c) && (c->style & WS_VISIBLE)) {
                win_t *r = paint_candidate(filter == root->hwnd ? 0 : filter, c);
                if (r && (!best || r->seq < best->seq)) best = r;
            }
        }
        return best;
    }
    for (int i = 0; i < nz; i++) {
        win_t *t = WP(z[i]);
        if (!t || !(t->style & WS_VISIBLE)) continue;
        win_t *r = paint_candidate(filter, t);
        if (r) return r;
    }
    return 0;
}

/* ------------------------------------------------------------- timers -- */
static int timers_due(MSG *m, u32 hwnd, int remove)
{
    u32 now = wl_now();
    for (int i = 0; i < 64; i++) {
        timer_t *t = &timers[i];
        if (!t->used || (s32)(now - t->next) < 0) continue;
        if (hwnd && hwnd != 0xFFFFFFFF && t->hwnd != hwnd) continue;
        m->hwnd = t->hwnd; m->message = WM_TIMER; m->wParam = t->id; m->lParam = t->proc;
        m->time = now; m->pt.x = wl_mouse_x; m->pt.y = wl_mouse_y;
        if (remove) t->next = now + (t->interval ? t->interval : 1);
        return 1;
    }
    return 0;
}

static void set_focus(u32 h);
static void activate(win_t *w);
static void process_deferred(void)
{
    if (pending_activate) {
        win_t *w = WP(pending_activate);
        pending_activate = 0;
        if (w) activate(w);
    }
}

static int msg_match(u32 mh, UINT msg, u32 hwnd, u32 fmin, u32 fmax)
{
    if (hwnd == 0xFFFFFFFF) { if (mh) return 0; }
    else if (hwnd) {
        win_t *w = WP(mh);
        int ok = mh == hwnd;
        for (; !ok && w && !is_top(w); w = WP(w->parent)) if (w->parent == hwnd) ok = 1;
        if (!ok) return 0;
    }
    if (fmin || fmax) { if (msg < fmin || msg > fmax) return 0; }
    return 1;
}
static int get_msg(MSG *m, u32 hwnd, u32 fmin, u32 fmax, u32 remove)
{
    process_deferred();
    for (int i = qt; i != qh; i = (i + 1) & 255) {
        if (!msg_match(q[i].hwnd, q[i].msg, hwnd, fmin, fmax)) continue;
        m->hwnd = q[i].hwnd; m->message = q[i].msg; m->wParam = q[i].wp; m->lParam = q[i].lp;
        m->time = q[i].time; m->pt = q[i].pt;
        u8 md = q[i].mods;
        if (remove & 1) {
            for (int j = i; j != qt; ) { int p = (j - 1) & 255; q[j] = q[p]; j = p; }
            qt = (qt + 1) & 255;
        }
        last_msg_time = m->time; last_msg_pt = m->pt;
        if (m->message >= 0x100 && m->message <= 0x109) sync_mods = md;
        return 1;
    }
    if (quit_posted) {
        m->hwnd = 0; m->message = WM_QUIT; m->wParam = quit_code; m->lParam = 0;
        if (remove & 1) quit_posted = 0;
        return 1;
    }
    int want_paint = !(fmin || fmax) || (WM_PAINT >= fmin && WM_PAINT <= fmax);
    if (want_paint && hwnd != 0xFFFFFFFF) {
        win_t *p = paint_candidate(hwnd, 0);
        if (p) {
            m->hwnd = p->hwnd; m->message = WM_PAINT; m->wParam = 0; m->lParam = 0;
            m->time = wl_now(); m->pt.x = wl_mouse_x; m->pt.y = wl_mouse_y;
            if (remove & 1) { /* the paint becomes "in progress" */ }
            return 1;
        }
    }
    int want_timer = !(fmin || fmax) || (WM_TIMER >= fmin && WM_TIMER <= fmax);
    if (want_timer && timers_due(m, hwnd, remove & 1)) return 1;
    return 0;
}

/* --------------------------------------------------- default proc -- */
static void set_text(win_t *w, const char *t)
{
    wl_free(w->text);
    w->text = wl_strdup(t ? t : "");
    if (is_top(w)) wl_ui_dirty();
}
static void destroy_window(win_t *w);
static void begin_paint_struct(win_t *w, u32 *ps, int whole_erase);
static LRESULT def_proc(win_t *w, UINT m, WPARAM wp, LPARAM lp, int wide)
{
    if (!w) return 0;
    switch (m) {
    case WM_NCCREATE: {
        u32 *cs = (u32 *)lp;
        if (cs && cs[9]) {
            if (wide) { char *a = wl_w2a_dup((const WCHAR *)cs[9]); set_text(w, a); wl_free(a); }
            else if (cs[9] >= 0x10000) set_text(w, (const char *)cs[9]);
        }
        return 1; }
    case WM_SETTEXT:
        if (wide) { char *a = wl_w2a_dup((const WCHAR *)lp); set_text(w, a); wl_free(a); }
        else set_text(w, (const char *)lp);
        return 1;
    case WM_GETTEXT: {
        if (!wp) return 0;
        const char *t = w->text ? w->text : "";
        if (wide) return (LRESULT)wl_a2w(t, -1, (WCHAR *)lp, (int)wp) - (wl_strlen(t) + 1 <= wp ? 1 : 0);
        wl_strncpy0((char *)lp, t, wp);
        return wl_strlen((char *)lp); }
    case WM_GETTEXTLENGTH: return w->text ? wl_strlen(w->text) : 0;
    case WM_CLOSE: destroy_window(w); return 0;
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == 0xF060) wl_send(w->hwnd, WM_CLOSE, 0, 0);           /* SC_CLOSE */
        else if ((wp & 0xFFF0) == 0xF030) { extern u32 WINAPI u_ShowWindow(u32, int); u_ShowWindow(w->hwnd, 3); }
        else if ((wp & 0xFFF0) == 0xF120) { extern u32 WINAPI u_ShowWindow(u32, int); u_ShowWindow(w->hwnd, 9); }
        return 0;
    case 0x317:                                                      /* WM_PRINT */
        if (lp & 8) wl_send(w->hwnd, WM_ERASEBKGND, wp, 0);             /* PRF_ERASEBKGND */
        if (lp & 4) wl_send(w->hwnd, 0x318, wp, lp);                    /* PRF_CLIENT -> WM_PRINTCLIENT */
        if (lp & 0x10) {                                                /* PRF_CHILDREN */
            for (int i = 0; i < NWIN; i++) {
                win_t *c = &W[i];
                if (c->used && c->parent == w->hwnd && !is_top(c) && (c->style & WS_VISIBLE)) {
                    typedef u32 (WINAPI *ovo_t)(u32, int, int, POINT *);
                    ovo_t ovo = (ovo_t)wl_builtin("gdi32.dll", "OffsetViewportOrgEx");
                    if (!ovo) break;
                    POINT o; ovo(wp, c->x, c->y, &o);
                    wl_send(c->hwnd, 0x317, wp, lp | 4);
                    ovo(wp, -c->x, -c->y, &o);
                }
            }
        }
        return 0;
    case WM_ERASEBKGND: {
        int hollow; u32 px = w->cls ? wl_brush_px(w->cls->brush, &hollow) : 0;
        if (!w->cls || hollow) return 0;
        wl_surf_t s; int ox, oy; RECT c;
        if (wp && wl_gdi_dc_kind(wp) == 3 && wl_gdi_surface_of_dc(wp, &s, &ox, &oy, &c)) {   /* a memory DC (double buffer) */
            int cw, ch; client_size(w, &cw, &ch);
            wl_fill(&s, &c, ox, oy, cw, ch, px);
            return 1;
        }
        if (!wl_window_surface(w->hwnd, &s, &ox, &oy, &c, 0)) return 0;
        RECT r = w->prc;
        wl_fill(&s, &c, ox + r.left, oy + r.top, r.right - r.left, r.bottom - r.top, px);
        wl_ui_dirty();
        return 1; }
    case WM_PAINT: {
        u32 ps[16];
        begin_paint_struct(w, ps, 1);
        wl_dc_release(ps[0]);
        return 0; }
    case WM_SETFONT: w->font = wp; if (lp) invalidate(w, 0, 1); return 0;
    case WM_GETFONT: return w->font;
    case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX:
        wl_dc_set(wp, 0, 0); wl_dc_set(wp, 1, 0xFFFFFF);
        return 6;                                     /* COLOR_WINDOW + 1 */
    case WM_CTLCOLORBTN: case WM_CTLCOLORDLG: case WM_CTLCOLORSTATIC:
        wl_dc_set(wp, 0, 0); wl_dc_set(wp, 1, 0xC0C0C0);
        return 16;                                    /* COLOR_BTNFACE + 1 */
    case WM_KEYDOWN: return 0;
    case WM_SYSKEYDOWN:
        if (wp == 0x73) { win_t *t = top_of(w); if (t) post(t->hwnd, WM_SYSCOMMAND, 0xF060, 0); }
        return 0;
    case WM_SETCURSOR: return 0;
    case WM_MOUSEWHEEL:
        if (!is_top(w) && w->parent) return wl_send(w->parent, m, wp, lp);
        return 0;
    case WM_GETDLGCODE: return 0;
    case WM_SHOWWINDOW: return 0;
    case WM_NCACTIVATE: return 1;
    case WM_GETMINMAXINFO: return 0;
    case 0x7F: return 0;                                  /* WM_GETICON */
    case 0x80: return 0;                                  /* WM_SETICON */
    case 0x21: return 1;                                  /* WM_MOUSEACTIVATE: MA_ACTIVATE */
    }
    return 0;
}

/* ----------------------------------------------------------- windows -- */
static wclass_t *find_class(const char *name, u32 atom)
{
    for (wclass_t *c = classes; c; c = c->next) {
        if (atom && c->atom == atom) return c;
        if (name && !wl_stricmp(c->name, name)) return c;
    }
    return 0;
}
static wclass_t *class_of_arg(u32 lpcls, int wide)
{
    if (lpcls < 0x10000) return find_class(0, lpcls);
    if (wide) { char *a = wl_w2a_dup((const WCHAR *)lpcls); wclass_t *c = find_class(a, 0); wl_free(a); return c; }
    return find_class((const char *)lpcls, 0);
}
static void zlist_remove(u32 h) { for (int i = 0; i < nz; i++) if (z[i] == h) { for (int j = i; j < nz - 1; j++) z[j] = z[j + 1]; nz--; return; } }
static void zlist_top(u32 h) { zlist_remove(h); if (nz < NWIN) z[nz++] = h; wl_ui_dirty(); }

static void set_focus(u32 h)
{
    if (h == focus) return;
    u32 old = focus;
    focus = h;
    if (old && WP(old)) wl_send(old, WM_KILLFOCUS, h, 0);
    if (h && WP(h)) wl_send(h, WM_SETFOCUS, old, 0);
    wl_ui_dirty();
}
static void activate(win_t *w)
{
    win_t *t = top_of(w);
    if (!t) return;
    zlist_top(t->hwnd);
    /* owned windows (dialogs) stay above their owner */
    for (int i = 0; i < NWIN; i++) if (W[i].used && is_top(&W[i]) && W[i].owner == t->hwnd && (W[i].style & WS_VISIBLE)) zlist_top(W[i].hwnd);
    if (active == t->hwnd) return;
    u32 old = active;
    active = t->hwnd;
    if (old && WP(old)) { wl_send(old, WM_NCACTIVATE, 0, 0); wl_send(old, WM_ACTIVATE, 0, t->hwnd); }
    wl_send(t->hwnd, WM_NCACTIVATE, 1, 0);
    wl_send(t->hwnd, WM_ACTIVATE, 1, old);
    win_t *f = WP(focus);
    if (!f || top_of(f) != t) set_focus(t->hwnd);
}

static void send_size(win_t *w)
{
    w->need_size = 0;
    int cw, ch; client_size(w, &cw, &ch);
    wl_send(w->hwnd, WM_SIZE, (w->style & WS_MAXIMIZE) ? 2 : 0, MKLONG(cw, ch));
}
static void set_pos(win_t *w, int x, int y, int cx, int cy, int move, int size)
{
    /* controls that choose their own height: a dropdown combobox (the height
     * asked for is its list's) and a toolbar that sizes itself */
    if (size && !is_top(w) && w->cls) {
        if (!wl_stricmp(w->cls->name, "COMBOBOX") && (w->style & 3) != 1) cy = 24;
        else if (!wl_stricmp(w->cls->name, "ToolbarWindow32") && !(w->style & 0x4) && cy < 28) cy = 28;   /* not CCS_NORESIZE */
    }
    if (size && is_top(w) && !(w->style & WS_CHILD)) {
        int b = border_of(w);
        if (w->style & WS_MAXIMIZE) {
            /* a maximized window keeps filling the screen; the size asked for
             * becomes the one it restores to */
            if (cx != wl_W + 2 * b || cy != wl_H + 2 * b) {
                if (move) { w->restore_x = x; w->restore_y = y; }
                w->restore_w = cx; w->restore_h = cy;
                x = -b; y = -b; cx = wl_W + 2 * b; cy = wl_H + 2 * b; move = 1;
            }
        } else if (w->style & 0x00040000u) {                 /* WS_THICKFRAME: fit a resizable window on the screen */
            if (cx > wl_W) cx = wl_W;
            if (cy > wl_H) cy = wl_H;
            int nx = move ? x : w->x, ny = move ? y : w->y;
            if (nx + cx > wl_W) nx = wl_W - cx;
            if (ny + cy > wl_H) ny = wl_H - cy;
            if (nx < 0) nx = 0;
            if (ny < 0) ny = 0;
            if (nx != (move ? x : w->x) || ny != (move ? y : w->y)) { x = nx; y = ny; move = 1; }
        }
    }
    int moved = move && (x != w->x || y != w->y), sized = size && (cx != w->w || cy != w->h);
    if (move) { w->x = x; w->y = y; }
    if (size) { w->w = cx < 0 ? 0 : cx; w->h = cy < 0 ? 0 : cy; }
    if (sized) { ensure_buf(top_of(w)); }
    if (moved || sized) {
        if (!is_top(w)) { win_t *p = WP(w->parent); if (p) invalidate(p, 0, 1); }
        invalidate(w, 0, 1);
        wl_send(w->hwnd, WM_WINDOWPOSCHANGED, 0, 0);
        if (moved) { int l, t; client_off(w, &l, &t); wl_send(w->hwnd, WM_MOVE, 0, MKLONG(w->x + l, w->y + t)); }
        if (sized) send_size(w);
        if (sized && is_top(w)) {
            /* the client area of top-level children who track it */
        }
        wl_ui_dirty();
    }
}

static int proc_is_builtin(u32 proc);
static u32 create_window(u32 exstyle, u32 lpcls, u32 lpname, u32 style, int x, int y, int cw, int ch,
                         u32 parent, u32 menu, u32 hinst, u32 param, int wide)
{
    wclass_t *c = class_of_arg(lpcls, wide);
    int cbex = 0;
    if (!c && lpcls >= 0x10000) {
        /* comctl32/riched classes WinLite does not draw itself: the nearest
         * built-in one, so the program gets a working window, not NULL */
        char nm[64];
        if (wide) wl_w2a((const WCHAR *)lpcls, -1, nm, sizeof nm); else wl_strncpy0(nm, (const char *)lpcls, sizeof nm);
        nm[63] = 0;
        if (!wl_strnicmp(nm, "richedit", 8)) { c = find_class("EDIT", 0); style |= 0x4 | 0x40; }   /* ES_MULTILINE | ES_AUTOVSCROLL */
        else if (!wl_stricmp(nm, "ComboBoxEx32")) { c = find_class("COMBOBOX", 0); cbex = wide ? 2 : 1; }
        else c = find_class("WLControl", 0);
        { extern void wl_trace_text(const char *); char b[96]; wl_snprintf(b, sizeof b, "WL class %s -> %s\r\n", nm, c ? c->name : "?"); wl_trace_text(b); }
    }
    if (!c) { extern void wl_trace_text(const char *); wl_trace_text("WL CreateWindow: no class\r\n"); wl_set_error(1407); return 0; }
    int idx = -1;
    for (int i = 1; i < NWIN; i++) if (!W[i].used) { idx = i; break; }
    if (idx < 0) { wl_set_error(1158); return 0; }
    win_t *w = &W[idx];
    memset(w, 0, sizeof *w);
    w->used = 1; w->seq = ++seq_counter; w->tid = wl_cur ? wl_cur->id : 1;
    w->hwnd = WBASE + (u32)idx * 4;
    w->cls = c; w->proc = c->proc; w->unicode = c->unicode;
    w->style = style; w->exstyle = exstyle; w->hinst = hinst;
    w->cursel = -1; w->elimit = 30000; w->cbex = cbex;
    win_t *pw = WP(parent);
    if (parent == desktop) pw = 0;
    if ((style & WS_CHILD) && pw) { w->parent = parent; w->id = menu; }
    else {
        w->style &= ~WS_CHILD;
        w->owner = pw ? top_of(pw)->hwnd : 0;
        w->parent = 0;
        if (menu) w->menu = MP(menu);
        else if (c->menuname) {
            extern u32 WINAPI u_LoadMenuA(u32, const char *);
            if (c->menuname >= 0x10000 && c->unicode) { char *a = wl_w2a_dup((const WCHAR *)c->menuname); w->menu = MP(u_LoadMenuA(hinst, a)); wl_free(a); }
            else w->menu = MP(u_LoadMenuA(hinst, (const char *)c->menuname));
        }
        if (!(style & (WS_POPUP | WS_CHILD))) w->style |= WS_CAPTION | WS_SYSMENU;   /* overlapped */
    }
    if (c->cbwnd > 0) { w->extra = wl_alloc((u32)c->cbwnd + 4); w->cbextra = c->cbwnd; }
    /* default position and size */
    if (is_top(w)) {
        static int cascade;
        if ((u32)x == CW_USEDEFAULT) { x = 16 + (cascade % 6) * 20; y = 16 + (cascade % 6) * 20; cascade++; }
        if ((u32)cw == CW_USEDEFAULT) { cw = wl_W * 3 / 4; ch = wl_H * 3 / 4; }
    } else {
        if ((u32)x == CW_USEDEFAULT) x = y = 0;
        if ((u32)cw == CW_USEDEFAULT) cw = ch = 0;
    }
    w->x = x; w->y = y; w->w = cw; w->h = ch;
    if (is_top(w)) { if (nz < NWIN) { for (int i = nz; i > 0; i--) z[i] = z[i - 1]; z[0] = w->hwnd; nz++; } ensure_buf(w); }

    /* CREATESTRUCT: lpCreateParams hInstance hMenu hwndParent cy cx y x style lpszName lpszClass dwExStyle */
    u32 cs[12] = { param, hinst, menu, parent, (u32)w->h, (u32)w->w, (u32)w->y, (u32)w->x, style, lpname, lpcls, exstyle };
    void *tmpn = 0, *tmpc = 0;
    if (wide != w->unicode && !proc_is_builtin(w->proc)) {
        if (lpname && lpname >= 0x10000) { tmpn = wide ? (void *)wl_w2a_dup((const WCHAR *)lpname) : (void *)wl_a2w_dup((const char *)lpname); cs[9] = (u32)tmpn; }
        if (lpcls >= 0x10000) { tmpc = wide ? (void *)wl_w2a_dup((const WCHAR *)lpcls) : (void *)wl_a2w_dup((const char *)lpcls); cs[10] = (u32)tmpc; }
    }
    int pwide = proc_wide(w, w->proc);
    /* builtins and def_proc take the name in the caller's charset */
    if (proc_is_builtin(w->proc) && wide) { tmpn = lpname >= 0x10000 ? wl_w2a_dup((const WCHAR *)lpname) : 0; if (tmpn) cs[9] = (u32)tmpn; }
    u32 h = w->hwnd;
    { extern void wl_trace_text(const char *); char b[96]; wl_snprintf(b, sizeof b, "WL cw class=%s proc=%x\r\n", c->name, w->proc); wl_trace_text(b); }
    if (!raw_call(w->proc, h, WM_NCCREATE, 0, (LPARAM)cs)) { extern void wl_trace_text(const char *); wl_trace_text("WL cw: NCCREATE=0\r\n"); if (WP(h)) destroy_window(w); wl_free(tmpn); wl_free(tmpc); return 0; }
    /* the text, if the proc did not keep it through DefWindowProc */
    if (WP(h) && !w->text && lpname && lpname >= 0x10000) {
        if (wide) { char *a = wl_w2a_dup((const WCHAR *)lpname); set_text(w, a); wl_free(a); } else set_text(w, (const char *)lpname);
    } else if (WP(h) && !w->text && lpname && lpname < 0x10000) { w->image = lpname; set_text(w, ""); }
    if (WP(h) && (LRESULT)raw_call(w->proc, h, WM_CREATE, 0, (LPARAM)cs) == (LRESULT)-1) { extern void wl_trace_text(const char *); wl_trace_text("WL cw: CREATE=-1\r\n"); if (WP(h)) destroy_window(w); wl_free(tmpn); wl_free(tmpc); return 0; }
    (void)pwide;
    wl_free(tmpn); wl_free(tmpc);
    if (!WP(h)) return 0;
    /* Windows sends a top-level window its first WM_SIZE/WM_MOVE when it is
     * shown, not inside CreateWindow: PuTTY only attaches its state
     * (SetWindowLongPtr) after CreateWindow returns */
    if (is_top(w) && !(style & WS_VISIBLE)) w->need_size = 1;
    else {
        send_size(w);
        if (!WP(h)) return 0;
        { int l, t; client_off(w, &l, &t); wl_send(h, WM_MOVE, 0, MKLONG(w->x + l, w->y + t)); }
        if (!WP(h)) return 0;
    }
    if (!is_top(w)) { win_t *p = WP(w->parent); if (p) invalidate(w, 0, 1); }
    if (style & WS_VISIBLE) {
        w->style &= ~WS_VISIBLE;
        extern u32 WINAPI u_ShowWindow(u32, int);
        u_ShowWindow(h, is_top(w) ? ((style & WS_MAXIMIZE) ? 3 : 1) : 5);
    }
    return h;
}

static void kill_timers_of(u32 h) { for (int i = 0; i < 64; i++) if (timers[i].used && timers[i].hwnd == h) timers[i].used = 0; }
static void destroy_window(win_t *w)
{
    if (!w || w->destroying) return;
    u32 h = w->hwnd;
    w->destroying = 1;
    if (is_top(w) && (w->style & WS_VISIBLE)) {
        w->style &= ~WS_VISIBLE;
        wl_ui_dirty();
    }
    wl_send(h, WM_DESTROY, 0, 0);
    /* children, and windows it owns */
    for (int i = 0; i < NWIN; i++) if (W[i].used && W[i].hwnd != h && (W[i].parent == h || W[i].owner == h)) destroy_window(&W[i]);
    wl_send(h, WM_NCDESTROY, 0, 0);
    kill_timers_of(h);
    if (focus == h || (focus && !WP(focus))) focus = 0;
    if (capture == h) capture = 0;
    if (caret.hwnd == h) caret.hwnd = 0;
    if (drag_hwnd == h) drag_on = 0;
    for (int i = 0; i < nov; i++) if (ov[i].owner == h) { close_overlays(i); break; }
    zlist_remove(h);
    /* drop queued messages for it */
    for (int i = qt; i != qh; i = (i + 1) & 255) if (q[i].hwnd == h) q[i].msg = 0x0000, q[i].hwnd = 0;
    if (!is_top(w)) { win_t *p = WP(w->parent); if (p && !p->destroying) invalidate(p, 0, 1); }
    wl_free(w->text); wl_free(w->extra); wl_free(w->buf); wl_free(w->et);
    for (int i = 0; i < w->nitems; i++) wl_free(w->items[i].text);
    wl_free(w->items);
    int was_active = active == h;
    w->used = 0;
    if (was_active) {
        active = 0;
        win_t *o = WP(w->owner);
        if (o && (o->style & WS_VISIBLE)) pending_activate = o->hwnd;
        else for (int i = nz - 1; i >= 0; i--) { win_t *t = WP(z[i]); if (t && (t->style & WS_VISIBLE) && !(t->style & WS_DISABLED)) { pending_activate = t->hwnd; break; } }
    }
    wl_ui_dirty();
}

/* ---------------------------------------------------------- BeginPaint -- */
static void begin_paint_struct(win_t *w, u32 *ps, int whole_erase)
{
    (void)whole_erase;
    memset(ps, 0, 64);
    int cw, ch; client_size(w, &cw, &ch);
    RECT r = w->need_paint ? w->upd : (RECT){ 0, 0, cw, ch };
    if (!w->need_paint && w->prc.right > w->prc.left) r = w->prc;
    w->prc = r;
    w->need_paint = 0;
    int erase = w->erase;
    w->erase = 0;
    draw_child_border(w);
    u32 hdc = wl_get_dc_for(w->hwnd, 0);
    ps[0] = hdc;
    if (erase) ps[1] = wl_send(w->hwnd, WM_ERASEBKGND, hdc, 0) ? 0 : 1;
    memcpy(&ps[2], &r, sizeof r);
}

/* ------------------------------------------------------- controls -- */
static void ctl_surface(win_t *w, u32 *hdc, wl_surf_t *s, int *ox, int *oy, RECT *c)
{
    *hdc = wl_get_dc_for(w->hwnd, 0);
    wl_gdi_surface_of_dc(*hdc, s, ox, oy, c);
}
/* colours from the parent (WM_CTLCOLOR*) */
static void ctl_colors(win_t *w, u32 hdc, UINT msg, u32 *bg, u32 *fg, int *transparent)
{
    u32 br = 0;
    *transparent = 0;
    win_t *p = WP(w->parent);
    wl_dc_set(hdc, 0, 0);
    wl_dc_set(hdc, 1, msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX ? 0xFFFFFF : 0xC0C0C0);
    wl_dc_set(hdc, 2, 2);
    if (p) br = (u32)wl_send(p->hwnd, msg, hdc, w->hwnd);
    int hollow = 0;
    if (br) *bg = wl_brush_px(br, &hollow);
    else *bg = msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX ? 0xFFFFFF : 0xC0C0C0;
    if (hollow || (br && wl_dc_get(hdc, 2) == 1 && msg == WM_CTLCOLORSTATIC)) *transparent = hollow;
    u32 tc = wl_dc_get(hdc, 0);
    *fg = CR2PX(tc);
    if (w->style & WS_DISABLED) *fg = 0x808080;
}
static int font_scale(win_t *w) { return w->font ? wl_font_scale_of(w->font, 0) : 1; }

/* draw `t` in rect r with '&' handling and alignment (0 left 1 center 2 right), wrapping if wrap */
static void draw_label(wl_surf_t *s, RECT *clip, RECT r, const char *t, int align, int vcenter, int wrap, u32 fg, int sc)
{
    char line[256];
    int lines[32][2], nl = 0, cwid = 8 * sc, lh = 16 * sc;
    int maxc = (r.right - r.left) / cwid; if (maxc < 1) maxc = 1;
    const char *p = t;
    while (*p && nl < 32) {
        int n = 0, last_sp = -1;
        const char *st = p;
        int vis = 0;
        while (p[n] && p[n] != '\n' && p[n] != '\r') {
            if (p[n] != '&') vis++;
            if (p[n] == ' ') last_sp = n;
            if (wrap && vis > maxc) { if (last_sp > 0) n = last_sp; break; }
            n++;
        }
        lines[nl][0] = (int)(st - t); lines[nl][1] = n; nl++;
        p += n;
        if (*p == ' ' && wrap) p++;
        if (*p == '\r') p++;
        if (*p == '\n') p++;
    }
    int total = nl * lh, y = r.top;
    if (vcenter) y = r.top + (r.bottom - r.top - total) / 2;
    for (int i = 0; i < nl; i++, y += lh) {
        int k = 0, ul = -1;
        for (int j = 0; j < lines[i][1] && k < 255; j++) {
            char ch = t[lines[i][0] + j];
            if (ch == '&') { if (t[lines[i][0] + j + 1] == '&') { line[k++] = '&'; j++; } else ul = k; continue; }
            if (ch == '\t') ch = ' ';
            line[k++] = ch;
        }
        line[k] = 0;
        int tw = k * cwid, x = r.left;
        if (align == 1) x = r.left + (r.right - r.left - tw) / 2;
        else if (align == 2) x = r.right - tw;
        wl_text(s, clip, x, y, line, k, fg, sc, sc);
        if (ul >= 0) wl_fill(s, clip, x + ul * cwid, y + 14 * sc, cwid, 1, fg);
    }
}

/* BUTTON */
static void button_paint(win_t *w)
{
    u32 hdc; wl_surf_t s; int ox, oy; RECT c;
    ctl_surface(w, &hdc, &s, &ox, &oy, &c);
    int type = (int)(w->style & 0xF);
    int cw, ch; client_size(w, &cw, &ch);
    const char *t = w->text ? w->text : "";
    u32 bg, fg; int tr;
    int sc = font_scale(w);
    if (type == 0xB) {                                   /* BS_OWNERDRAW */
        u32 dis[12] = { 4, 1, w->id, 1, (u32)((w->pressed ? 1 : 0) | (focus == w->hwnd ? 0x10 : 0) | ((w->style & WS_DISABLED) ? 4 : 0)), w->hwnd, hdc, 0, 0, (u32)cw, (u32)ch, 0 };
        if (w->parent) wl_send(w->parent, WM_DRAWITEM, w->id, (LPARAM)dis);
        wl_dc_release(hdc);
        return;
    }
    if (type == 7) {                                     /* group box */
        ctl_colors(w, hdc, WM_CTLCOLORSTATIC, &bg, &fg, &tr);
        wl_frame3d(&s, &c, ox, oy + 8, cw, ch - 8, 1);
        wl_fill(&s, &c, ox + 1, oy + 9, cw - 2, 1, 0xFFFFFF);
        int tw = (int)wl_strlen(t) * 8 * sc;
        if (*t) { wl_fill(&s, &c, ox + 8, oy, tw + 8, 16 * sc, bg); draw_label(&s, &c, (RECT){ ox + 12, oy, ox + cw, oy + 16 * sc }, t, 0, 0, 0, fg, sc); }
    } else if (type == 2 || type == 3 || type == 4 || type == 5 || type == 6 || type == 9 || (w->style & 0x1000)) {
        ctl_colors(w, hdc, WM_CTLCOLORSTATIC, &bg, &fg, &tr);
        if (!tr) wl_fill(&s, &c, ox, oy, cw, ch, bg);
        int radio = type == 4 || type == 9;
        int by = oy + (ch - 13) / 2, bx = (w->style & 0x20) ? ox + cw - 13 : ox;      /* BS_LEFTTEXT */
        if (radio) {
            static const char *rr[13] = { "....####.....", "..##....##...", ".#........#..", ".#........#..", "#..........#.", "#..........#.",
                                          "#..........#.", "#..........#.", ".#........#..", ".#........#..", "..##....##...", "....####.....", "............." };
            for (int yy = 0; yy < 12; yy++) for (int xx = 0; xx < 12; xx++) {
                int d = (xx - 5) * (xx - 5) * 4 + (yy - 5) * (yy - 5) * 4;
                if (d < 100) wl_fill(&s, &c, bx + xx, by + yy, 1, 1, 0xFFFFFF);
                if (rr[yy][xx] == '#') wl_fill(&s, &c, bx + xx, by + yy, 1, 1, yy < 6 ? 0x808080 : 0xDFDFDF);
                if (w->check && d < 18) wl_fill(&s, &c, bx + xx, by + yy, 1, 1, 0);
            }
        } else {
            wl_fill(&s, &c, bx, by, 13, 13, w->pressed ? 0xC0C0C0 : 0xFFFFFF);
            wl_frame3d(&s, &c, bx, by, 13, 13, 1);
            if (w->check == 1) for (int i = 0; i < 7; i++) {
                int yy = i < 3 ? by + 5 + i : by + 7 + 2 - (i - 3) + 0;
                if (i >= 3) yy = by + 8 - (i - 3);
                wl_fill(&s, &c, bx + 3 + i, yy, 1, 3, 0);
            } else if (w->check == 2) wl_fill(&s, &c, bx + 3, by + 3, 7, 7, 0x808080);
        }
        RECT r = { (w->style & 0x20) ? ox : ox + 18, oy, (w->style & 0x20) ? ox + cw - 18 : ox + cw, oy + ch };
        draw_label(&s, &c, r, t, 0, 1, (w->style & 0x2000) != 0, fg, sc);
        if (focus == w->hwnd && *t) {
            int tw = (int)wl_strlen(t) * 8 * sc;
            for (int x = r.left - 1; x < r.left + tw + 1; x += 2) { wl_fill(&s, &c, x, oy + (ch - 16 * sc) / 2 - 1, 1, 1, 0); wl_fill(&s, &c, x, oy + (ch + 16 * sc) / 2, 1, 1, 0); }
        }
    } else {                                             /* push button */
        ctl_colors(w, hdc, WM_CTLCOLORBTN, &bg, &fg, &tr);
        bg = 0xC0C0C0; fg = (w->style & WS_DISABLED) ? 0x808080 : 0;
        int def = type == 1 || (focus == w->hwnd);
        wl_fill(&s, &c, ox, oy, cw, ch, bg);
        int o = def ? 1 : 0;
        if (def) { wl_fill(&s, &c, ox, oy, cw, 1, 0); wl_fill(&s, &c, ox, oy + ch - 1, cw, 1, 0); wl_fill(&s, &c, ox, oy, 1, ch, 0); wl_fill(&s, &c, ox + cw - 1, oy, 1, ch, 0); }
        if (w->pressed) { wl_fill(&s, &c, ox + o, oy + o, cw - 2 * o, 1, 0x808080); wl_fill(&s, &c, ox + o, oy + o, 1, ch - 2 * o, 0x808080); wl_fill(&s, &c, ox + o, oy + ch - 1 - o, cw - 2 * o, 1, 0x808080); wl_fill(&s, &c, ox + cw - 1 - o, oy + o, 1, ch - 2 * o, 0x808080); }
        else wl_frame3d(&s, &c, ox + o, oy + o, cw - 2 * o, ch - 2 * o, 0);
        int p = w->pressed ? 1 : 0;
        if ((w->style & 0x80) && w->image) {               /* BS_BITMAP */
            int bw, bh; if (wl_bitmap_size(w->image, &bw, &bh)) wl_draw_bitmap(hdc, w->image, (cw - bw) / 2 + p, (ch - bh) / 2 + p);
        } else draw_label(&s, &c, (RECT){ ox + 4 + p, oy + p, ox + cw - 4 + p, oy + ch + p }, t, 1, 1, (w->style & 0x2000) != 0, fg, sc);
        if (focus == w->hwnd) for (int x = ox + 4; x < ox + cw - 4; x += 2) { wl_fill(&s, &c, x, oy + 4, 1, 1, 0); wl_fill(&s, &c, x, oy + ch - 5, 1, 1, 0); }
    }
    wl_dc_release(hdc);
    wl_ui_dirty();
}
static void radio_group_clear(win_t *w)
{
    /* clear the other auto radio buttons with the same parent in the group */
    win_t *p = WP(w->parent);
    if (!p) return;
    int start = 0, best = 0;
    win_t *sib[64]; int n = 0;
    for (int i = 0; i < NWIN && n < 64; i++) if (W[i].used && W[i].parent == w->parent && !is_top(&W[i])) sib[n++] = &W[i];
    for (int i = 1; i < n; i++) for (int j = i; j > 0 && sib[j - 1]->seq > sib[j]->seq; j--) { win_t *t = sib[j]; sib[j] = sib[j - 1]; sib[j - 1] = t; }
    int me = -1;
    for (int i = 0; i < n; i++) if (sib[i] == w) me = i;
    for (int i = me; i >= 0; i--) if (sib[i]->style & WS_GROUP) { start = i; break; }
    (void)best;
    for (int i = start; i < n; i++) {
        if (i > start && (sib[i]->style & WS_GROUP)) break;
        win_t *s = sib[i];
        if (s != w && wl_stricmp(s->cls->name, "BUTTON") == 0 && ((s->style & 0xF) == 9) && s->check) { s->check = 0; invalidate(s, 0, 1); }
    }
}
static void button_click(win_t *w)
{
    int type = (int)(w->style & 0xF);
    if (type == 3) w->check = !w->check;
    else if (type == 6) w->check = (w->check + 1) % 3;
    else if (type == 9) { radio_group_clear(w); w->check = 1; }
    invalidate(w, 0, 1);
    notify_parent(w, 0);                             /* BN_CLICKED */
}
static LRESULT WINAPI button_proc(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    win_t *w = WP(h);
    if (!w) return 0;
    switch (m) {
    case WM_PAINT: { u32 ps[16]; begin_paint_struct(w, ps, 0); wl_dc_release(ps[0]); button_paint(w); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
        if (w->style & WS_DISABLED) return 0;
        w->pressed = 1; capture = h;
        if ((w->style & 0xF) != 7) set_focus(h);
        invalidate(w, 0, 0);
        return 0;
    case WM_MOUSEMOVE:
        if (capture == h) {
            int cw, ch; client_size(w, &cw, &ch);
            int x = (s16)LO16(lp), y = (s16)HI16(lp);
            int in = x >= 0 && y >= 0 && x < cw && y < ch;
            if (in != w->pressed) { w->pressed = in; invalidate(w, 0, 0); }
        }
        return 0;
    case WM_LBUTTONUP:
        if (capture == h) {
            capture = 0;
            int was = w->pressed;
            w->pressed = 0;
            invalidate(w, 0, 0);
            if (was) button_click(w);
        }
        return 0;
    case WM_KEYDOWN: if (wp == ' ') { w->pressed = 1; invalidate(w, 0, 0); } return 0;
    case WM_KEYUP: if (wp == ' ' && w->pressed) { w->pressed = 0; button_click(w); } return 0;
    case WM_CHAR: return 0;
    case 0xF0: return (LRESULT)w->check;                                  /* BM_GETCHECK */
    case 0xF1: w->check = (int)wp; invalidate(w, 0, 0); return 0;         /* BM_SETCHECK */
    case 0xF2: return (LRESULT)(w->check | (w->pressed ? 4 : 0) | (focus == h ? 8 : 0));
    case 0xF3: w->pressed = wp != 0; invalidate(w, 0, 0); return 0;
    case 0xF4: w->style = (w->style & ~0xFFFFu) | (wp & 0xFFFF); invalidate(w, 0, 0); return 0;
    case 0xF5: button_click(w); return 0;                                 /* BM_CLICK */
    case 0xF6: return w->image;                                           /* BM_GETIMAGE */
    case 0xF7: { u32 o = w->image; w->image = lp; invalidate(w, 0, 0); return o; }
    case WM_SETTEXT: { LRESULT r = def_proc(w, m, wp, lp, 0); invalidate(w, 0, 1); return r; }
    case WM_ENABLE: invalidate(w, 0, 1); return 0;
    case WM_SETFOCUS: case WM_KILLFOCUS: invalidate(w, 0, 0); return 0;
    case WM_GETDLGCODE: {
        int t = (int)(w->style & 0xF);
        if (t == 1) return 0x10;        /* DLGC_DEFPUSHBUTTON */
        if (t == 0) return 0x20;        /* DLGC_UNDEFPUSHBUTTON */
        if (t == 4 || t == 9) return 0x40;
        return 0; }
    }
    return def_proc(w, m, wp, lp, 0);
}

/* STATIC */
static LRESULT WINAPI static_proc(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    win_t *w = WP(h);
    if (!w) return 0;
    switch (m) {
    case WM_PAINT: {
        u32 ps[16]; begin_paint_struct(w, ps, 0); wl_dc_release(ps[0]);
        u32 hdc; wl_surf_t s; int ox, oy; RECT c;
        ctl_surface(w, &hdc, &s, &ox, &oy, &c);
        int cw, ch; client_size(w, &cw, &ch);
        int type = (int)(w->style & 0x1F);
        u32 bg, fg; int tr;
        if (type == 4 || type == 7) wl_fill(&s, &c, ox, oy, cw, ch, 0);                   /* black rect/frame */
        else if (type == 5 || type == 8) wl_fill(&s, &c, ox, oy, cw, ch, 0x808080);
        else if (type == 6 || type == 9) wl_fill(&s, &c, ox, oy, cw, ch, 0xFFFFFF);
        else if (type == 0x10) { wl_fill(&s, &c, ox, oy, cw, 1, 0x808080); wl_fill(&s, &c, ox, oy + 1, cw, 1, 0xFFFFFF); }
        else if (type == 0x11) { wl_fill(&s, &c, ox, oy, 1, ch, 0x808080); wl_fill(&s, &c, ox + 1, oy, 1, ch, 0xFFFFFF); }
        else if (type == 0x12) wl_frame3d(&s, &c, ox, oy, cw, ch, 1);
        else if (type == 0xE || type == 3) {
            ctl_colors(w, hdc, WM_CTLCOLORSTATIC, &bg, &fg, &tr);
            if (!tr) wl_fill(&s, &c, ox, oy, cw, ch, bg);
            if (w->image && wl_is_bitmap(w->image)) wl_draw_bitmap(hdc, w->image, 0, 0);
        } else {
            ctl_colors(w, hdc, WM_CTLCOLORSTATIC, &bg, &fg, &tr);
            if (!tr) wl_fill(&s, &c, ox, oy, cw, ch, bg);
            int align = type == 1 ? 1 : type == 2 ? 2 : 0;
            int wrap = type <= 2;
            if (w->style & 0x80) { char *t = w->text; (void)t; }      /* SS_NOPREFIX: & shown below anyway */
            draw_label(&s, &c, (RECT){ ox, oy + ((w->style & 0x200) ? 0 : 0), ox + cw, oy + ch }, w->text ? w->text : "", align, (w->style & 0x200) != 0, wrap, fg, font_scale(w));
        }
        wl_dc_release(hdc);
        wl_ui_dirty();
        return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_SETTEXT: { LRESULT r = def_proc(w, m, wp, lp, 0); invalidate(w, 0, 1); return r; }
    case 0x172: case 0x170: { u32 o = w->image; w->image = lp ? lp : wp; invalidate(w, 0, 1); return o; }  /* STM_SETIMAGE / STM_SETICON */
    case 0x173: case 0x171: return w->image;
    case 0x84: return (w->style & 0x100) ? 1 : (LRESULT)-1;               /* WM_NCHITTEST: SS_NOTIFY */
    case WM_LBUTTONDOWN: if (w->style & 0x100) notify_parent(w, 0); return 0;
    case WM_LBUTTONDBLCLK: if (w->style & 0x100) notify_parent(w, 1); return 0;
    case WM_GETDLGCODE: return 0x100;                                      /* DLGC_STATIC */
    }
    return def_proc(w, m, wp, lp, 0);
}

/* EDIT */
#define ES_CENTER 1
#define ES_RIGHT 2
#define ES_MULTILINE 4
#define ES_UPPERCASE 8
#define ES_LOWERCASE 0x10
#define ES_PASSWORD 0x20
#define ES_AUTOHSCROLL 0x80
#define ES_READONLY 0x800
#define ES_WANTRETURN 0x1000
#define ES_NUMBER 0x2000
static void edit_ensure(win_t *w, int need)
{
    if (need + 1 <= w->ecap) return;
    int nc = w->ecap ? w->ecap : 64;
    while (nc < need + 1) nc *= 2;
    char *n = wl_alloc((u32)nc);
    if (w->et) { memcpy(n, w->et, (size_t)w->elen); wl_free(w->et); }
    w->et = n; w->ecap = nc;
}
static int edit_cols(win_t *w) { int cw, ch; client_size(w, &cw, &ch); int n = (cw - 4) / 8; return n < 1 ? 1 : n; }
static int edit_rows(win_t *w) { int cw, ch; client_size(w, &cw, &ch); int n = (ch - 2) / 16; return n < 1 ? 1 : n; }
/* visual lines of a multiline edit: fills starts[], returns the count */
static int edit_layout(win_t *w, int *starts, int *lens, int max)
{
    int n = 0, cols = edit_cols(w), i = 0, wrap = !(w->style & ES_AUTOHSCROLL) || 1;
    if (!(w->style & ES_MULTILINE)) { starts[0] = 0; lens[0] = w->elen; return 1; }
    while (n < max) {
        int st = i, len = 0, last_sp = -1;
        while (i < w->elen && w->et[i] != '\r' && w->et[i] != '\n') {
            if (w->et[i] == ' ') last_sp = i;
            if (wrap && len >= cols && (w->style & 0x80) == 0) {
                if (last_sp > st) { i = last_sp + 1; len = i - st; }
                break;
            }
            i++; len++;
        }
        starts[n] = st; lens[n] = (wrap && len > 0 && i > st && w->et[i - 1] == ' ' && i < w->elen && w->et[i] != '\r' && w->et[i] != '\n') ? len : len;
        n++;
        if (i >= w->elen) break;
        if (w->et[i] == '\r') { i++; if (i < w->elen && w->et[i] == '\n') i++; }
        else if (w->et[i] == '\n') i++;
        else continue;
        if (i >= w->elen) { if (n < max) { starts[n] = i; lens[n] = 0; n++; } break; }
    }
    if (!n) { starts[0] = 0; lens[0] = 0; n = 1; }
    return n;
}
static void edit_pos_of(win_t *w, int idx, int *row, int *col)
{
    static int st[2048], ln[2048];
    int n = edit_layout(w, st, ln, 2048);
    *row = 0; *col = idx;
    for (int i = n - 1; i >= 0; i--) if (idx >= st[i]) { *row = i; *col = idx - st[i]; if (*col > ln[i]) *col = ln[i]; return; }
}
static int edit_index_at(win_t *w, int row, int col)
{
    static int st[2048], ln[2048];
    int n = edit_layout(w, st, ln, 2048);
    if (row < 0) return 0;
    if (row >= n) return w->elen;
    if (col > ln[row]) col = ln[row];
    if (col < 0) col = 0;
    return st[row] + col;
}
static void edit_scroll_to_caret(win_t *w)
{
    int r, c; edit_pos_of(w, w->ecaret, &r, &c);
    if (w->style & ES_MULTILINE) {
        int rows = edit_rows(w);
        if (r < w->etop) w->etop = r;
        if (r >= w->etop + rows) w->etop = r - rows + 1;
    } else {
        int cols = edit_cols(w);
        if (c < w->eleft) w->eleft = c;
        if (c >= w->eleft + cols) w->eleft = c - cols + 1;
    }
}
static void edit_caret_update(win_t *w)
{
    if (focus != w->hwnd) return;
    int r, c; edit_pos_of(w, w->ecaret, &r, &c);
    int x = 2 + (c - ((w->style & ES_MULTILINE) ? 0 : w->eleft)) * 8, y = 1 + (r - w->etop) * 16;
    if (!(w->style & ES_MULTILINE)) { int cw, ch; client_size(w, &cw, &ch); y = (ch - 16) / 2; if (y < 0) y = 0; }
    caret.hwnd = w->hwnd; caret.x = x; caret.y = y; caret.w = 1; caret.h = 16; caret.shown = 1;
    wl_ui_dirty();
}
static void edit_paint(win_t *w)
{
    u32 hdc; wl_surf_t s; int ox, oy; RECT c;
    ctl_surface(w, &hdc, &s, &ox, &oy, &c);
    int cw, ch; client_size(w, &cw, &ch);
    u32 bg, fg; int tr;
    ctl_colors(w, hdc, (w->style & ES_READONLY) || (w->style & WS_DISABLED) ? WM_CTLCOLORSTATIC : WM_CTLCOLOREDIT, &bg, &fg, &tr);
    wl_fill(&s, &c, ox, oy, cw, ch, bg);
    static int st[2048], ln[2048];
    int n = edit_layout(w, st, ln, 2048);
    int a = w->eanchor < w->ecaret ? w->eanchor : w->ecaret, b = w->eanchor < w->ecaret ? w->ecaret : w->eanchor;
    int rows = edit_rows(w), single = !(w->style & ES_MULTILINE);
    int y0 = single ? (ch - 16) / 2 : 1;
    if (y0 < 0) y0 = 0;
    for (int r = 0; r < rows && w->etop + r < n; r++) {
        int li = single ? 0 : w->etop + r;
        int from = single ? w->eleft : 0;
        for (int k = from; k < ln[li]; k++) {
            int idx = st[li] + k, x = ox + 2 + (k - from) * 8;
            if (x >= ox + cw) break;
            char chh = (w->style & ES_PASSWORD) ? '*' : w->et[idx];
            int sel = idx >= a && idx < b && focus == w->hwnd;
            if (sel) wl_fill(&s, &c, x, oy + y0 + r * 16, 8, 16, 0x000080);
            wl_text(&s, &c, x, oy + y0 + r * 16, &chh, 1, sel ? 0xFFFFFF : fg, 1, 1);
        }
        if (single) break;
    }
    wl_dc_release(hdc);
    edit_caret_update(w);
    wl_ui_dirty();
}
static void edit_changed(win_t *w) { w->emod = 1; edit_scroll_to_caret(w); invalidate(w, 0, 0); notify_parent(w, 0x300); notify_parent(w, 0x400); }
static void edit_delete_sel(win_t *w)
{
    int a = w->eanchor < w->ecaret ? w->eanchor : w->ecaret, b = w->eanchor < w->ecaret ? w->ecaret : w->eanchor;
    if (a == b) return;
    wl_memmove(w->et + a, w->et + b, (size_t)(w->elen - b));
    w->elen -= b - a; w->ecaret = w->eanchor = a;
}
static void edit_insert(win_t *w, const char *t, int n)
{
    edit_delete_sel(w);
    if (w->elen + n > w->elimit) n = w->elimit - w->elen;
    if (n <= 0) { api->beep(400, 30); return; }
    edit_ensure(w, w->elen + n);
    wl_memmove(w->et + w->ecaret + n, w->et + w->ecaret, (size_t)(w->elen - w->ecaret));
    memcpy(w->et + w->ecaret, t, (size_t)n);
    w->elen += n; w->ecaret += n; w->eanchor = w->ecaret;
}
static void edit_set(win_t *w, const char *t)
{
    w->elen = 0; w->ecaret = w->eanchor = 0; w->etop = w->eleft = 0;
    int n = t ? (int)wl_strlen(t) : 0;
    edit_ensure(w, n);
    if (n) memcpy(w->et, t, (size_t)n);
    w->elen = n;
    w->ecaret = w->eanchor = 0;
}
/* RichEdit EM_STREAMIN: plain text out of RTF (control words, groups like
 * the font table and pictures dropped; \par -> line breaks) */
static char *rtf_to_text(const char *r, int n)
{
    char *o = wl_alloc((u32)n + 16); int k = 0;
    int depth = 0, skip_at = -1, uc = 1, uskip = 0;
    for (int i = 0; i < n; i++) {
        char c = r[i];
        if (c == '{') { depth++; continue; }
        if (c == '}') { if (skip_at == depth) skip_at = -1; depth--; continue; }
        if (c == '\r' || c == '\n') continue;
        int skipping = skip_at >= 0 && depth >= skip_at;
        if (c == '\\') {
            char d = i + 1 < n ? r[i + 1] : 0;
            if (d == '\\' || d == '{' || d == '}') { if (!skipping) { if (uskip) uskip--; else o[k++] = d; } i++; continue; }
            if (d == '\'') {                               /* \'hh */
                int v = 0;
                for (int j = 0; j < 2 && i + 2 + j < n; j++) { char x = r[i + 2 + j]; v = v * 16 + (x >= 'a' ? x - 'a' + 10 : x >= 'A' ? x - 'A' + 10 : x - '0'); }
                i += 3;
                if (!skipping) { if (uskip) uskip--; else o[k++] = (char)v; }
                continue;
            }
            if (d == '*') { skip_at = depth; i++; continue; }
            if (d == '~') { if (!skipping) o[k++] = ' '; i++; continue; }
            if (d == '-' || d == '_') { i++; continue; }
            char word[24]; int wl = 0; i++;
            while (i < n && ((r[i] >= 'a' && r[i] <= 'z') || (r[i] >= 'A' && r[i] <= 'Z')) && wl < 23) word[wl++] = r[i++];
            word[wl] = 0;
            int neg = 0, num = 0, has = 0;
            if (i < n && r[i] == '-') { neg = 1; i++; }
            while (i < n && r[i] >= '0' && r[i] <= '9') { num = num * 10 + (r[i] - '0'); i++; has = 1; }
            if (neg) num = -num;
            if (i < n && r[i] != ' ') i--;                 /* the delimiter belongs to the text */
            if (!wl_strcmp(word, "fonttbl") || !wl_strcmp(word, "colortbl") || !wl_strcmp(word, "stylesheet") ||
                !wl_strcmp(word, "info") || !wl_strcmp(word, "pict") || !wl_strcmp(word, "object") ||
                !wl_strcmp(word, "header") || !wl_strcmp(word, "footer") || !wl_strcmp(word, "listtable") ||
                !wl_strcmp(word, "listoverridetable") || !wl_strcmp(word, "generator") || !wl_strcmp(word, "themedata") ||
                !wl_strcmp(word, "latentstyles") || !wl_strcmp(word, "rsidtbl") || !wl_strcmp(word, "xmlnstbl") ||
                !wl_strcmp(word, "datastore") || !wl_strcmp(word, "colorschememapping")) { if (skip_at < 0) skip_at = depth; continue; }
            if (skipping) continue;
            if (!wl_strcmp(word, "par") || !wl_strcmp(word, "line") || !wl_strcmp(word, "row")) { o[k++] = '\r'; o[k++] = '\n'; }
            else if (!wl_strcmp(word, "tab") || !wl_strcmp(word, "cell")) o[k++] = '\t';
            else if (!wl_strcmp(word, "uc") && has) uc = num;
            else if (!wl_strcmp(word, "u") && has) {
                int v = num < 0 ? num + 65536 : num;
                o[k++] = v < 128 ? (char)v : v == 0x2019 || v == 0x2018 ? '\'' : v == 0x201C || v == 0x201D ? '"' : v == 0x2013 || v == 0x2014 ? '-' : v < 256 ? (char)v : '?';
                uskip = uc;
            }
            else if (!wl_strcmp(word, "bullet")) o[k++] = '*';
            else if (!wl_strcmp(word, "emdash") || !wl_strcmp(word, "endash")) o[k++] = '-';
            else if (!wl_strcmp(word, "lquote") || !wl_strcmp(word, "rquote")) o[k++] = '\'';
            else if (!wl_strcmp(word, "ldblquote") || !wl_strcmp(word, "rdblquote")) o[k++] = '"';
            continue;
        }
        if (skipping) continue;
        if (uskip) { uskip--; continue; }
        o[k++] = c;
        if (k > n) break;
    }
    o[k] = 0;
    return o;
}
static LRESULT edit_streamin(win_t *w, u32 fmt, u32 *es)
{
    if (!es || !es[2]) return 0;
    typedef u32 (WINAPI *cb_t)(u32, u8 *, u32, u32 *);
    u32 cap = 8192, len = 0; u8 *buf = wl_alloc(cap);
    for (int guard = 0; guard < 100000; guard++) {
        if (cap - len < 4096) { u8 *nb = wl_alloc(cap * 2); memcpy(nb, buf, len); wl_free(buf); buf = nb; cap *= 2; }
        u32 got = 0;
        es[1] = ((cb_t)es[2])(es[0], buf + len, 4096, &got);
        if (es[1] || !got) break;
        len += got > 4096 ? 4096 : got;
    }
    buf[len] = 0; buf[len + 1] = 0;
    char *txt;
    if (fmt & 0x10) txt = wl_w2a_dup((const WCHAR *)buf);                         /* SF_UNICODE */
    else if ((fmt & 2) || (len > 5 && !wl_strncmp((char *)buf, "{\\rtf", 5))) txt = rtf_to_text((char *)buf, (int)len);
    else txt = wl_strdup((char *)buf);
    wl_free(buf);
    if (fmt & 0x8000) { edit_insert(w, txt, (int)wl_strlen(txt)); edit_changed(w); }  /* SFF_SELECTION */
    else { edit_set(w, txt); invalidate(w, 0, 0); }
    LRESULT n = (LRESULT)wl_strlen(txt);
    wl_free(txt);
    return n;
}
static LRESULT WINAPI edit_proc(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    win_t *w = WP(h);
    if (!w) return 0;
    int shift = wl_vk_down[0x10], ctrl = wl_vk_down[0x11];
    switch (m) {
    case WM_CREATE: { edit_ensure(w, 16); edit_set(w, w->text); return 0; }
    case WM_PAINT: { u32 ps[16]; begin_paint_struct(w, ps, 0); wl_dc_release(ps[0]); edit_paint(w); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_SETTEXT: edit_set(w, (const char *)lp); def_proc(w, m, wp, lp, 0); invalidate(w, 0, 0); notify_parent(w, 0x400); return 1;
    case WM_GETTEXT: {
        if (!wp) return 0;
        u32 n = (u32)w->elen < wp - 1 ? (u32)w->elen : wp - 1;
        memcpy((char *)lp, w->et ? w->et : "", n); ((char *)lp)[n] = 0;
        return n; }
    case WM_GETTEXTLENGTH: return (LRESULT)w->elen;
    case WM_SETFOCUS: edit_caret_update(w); invalidate(w, 0, 0); notify_parent(w, 0x100); return 0;
    case WM_KILLFOCUS: if (caret.hwnd == h) caret.hwnd = 0; invalidate(w, 0, 0); notify_parent(w, 0x200); return 0;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_MOUSEMOVE: {
        if (m == WM_MOUSEMOVE && capture != h) return 0;
        if (m != WM_MOUSEMOVE) { set_focus(h); capture = h; }
        int x = (s16)LO16(lp), y = (s16)HI16(lp);
        int cw, ch; client_size(w, &cw, &ch);
        int row = (w->style & ES_MULTILINE) ? w->etop + (y - 1) / 16 : 0;
        int col = (x - 2 + 4) / 8 + ((w->style & ES_MULTILINE) ? 0 : w->eleft);
        w->ecaret = edit_index_at(w, row, col);
        if (m == WM_LBUTTONDBLCLK) { w->eanchor = 0; w->ecaret = w->elen; }
        else if (m == WM_LBUTTONDOWN && !shift) w->eanchor = w->ecaret;
        edit_scroll_to_caret(w);
        invalidate(w, 0, 0);
        return 0; }
    case WM_LBUTTONUP: if (capture == h) capture = 0; return 0;
    case WM_KEYDOWN: {
        int r, c, moved = 1;
        edit_pos_of(w, w->ecaret, &r, &c);
        switch (wp) {
        case 0x25: if (w->ecaret > 0) w->ecaret--; break;
        case 0x27: if (w->ecaret < w->elen) w->ecaret++; break;
        case 0x24: w->ecaret = ctrl ? 0 : edit_index_at(w, r, 0); break;
        case 0x23: w->ecaret = ctrl ? w->elen : edit_index_at(w, r, 1 << 20); break;
        case 0x26: if (w->style & ES_MULTILINE) w->ecaret = edit_index_at(w, r - 1, c); else moved = 0; break;
        case 0x28: if (w->style & ES_MULTILINE) w->ecaret = edit_index_at(w, r + 1, c); else moved = 0; break;
        case 0x21: if (w->style & ES_MULTILINE) w->ecaret = edit_index_at(w, r - edit_rows(w), c); break;
        case 0x22: if (w->style & ES_MULTILINE) w->ecaret = edit_index_at(w, r + edit_rows(w), c); break;
        case 0x2E:
            if (w->style & ES_READONLY) return 0;
            if (w->eanchor != w->ecaret) edit_delete_sel(w);
            else if (w->ecaret < w->elen) {
                int k = (w->et[w->ecaret] == '\r' && w->ecaret + 1 < w->elen && w->et[w->ecaret + 1] == '\n') ? 2 : 1;
                wl_memmove(w->et + w->ecaret, w->et + w->ecaret + k, (size_t)(w->elen - w->ecaret - k)); w->elen -= k;
            }
            edit_changed(w);
            return 0;
        default: moved = 0;
        }
        if (moved) {
            if (!shift) w->eanchor = w->ecaret;
            edit_scroll_to_caret(w);
            invalidate(w, 0, 0);
        }
        return 0; }
    case WM_CHAR: {
        int c = (int)wp;
        if (ctrl && (c == 1 || c == 'a' || c == 'A')) { w->eanchor = 0; w->ecaret = w->elen; invalidate(w, 0, 0); return 0; }
        if (c == 3 || c == 24) {                                     /* copy / cut */
            int a = w->eanchor < w->ecaret ? w->eanchor : w->ecaret, b = w->eanchor < w->ecaret ? w->ecaret : w->eanchor;
            int n = b - a < (int)sizeof clip_text - 1 ? b - a : (int)sizeof clip_text - 1;
            if (n > 0 && !(w->style & ES_PASSWORD)) { memcpy(clip_text, w->et + a, (size_t)n); clip_text[n] = 0; clip_has = 1; }
            if (c == 24 && !(w->style & ES_READONLY)) { edit_delete_sel(w); edit_changed(w); }
            return 0;
        }
        if (w->style & ES_READONLY) return 0;
        if (c == 22) { if (clip_has) { edit_insert(w, clip_text, (int)wl_strlen(clip_text)); edit_changed(w); } return 0; }
        if (c == 8) {
            if (w->eanchor != w->ecaret) edit_delete_sel(w);
            else if (w->ecaret > 0) {
                int k = (w->ecaret >= 2 && w->et[w->ecaret - 1] == '\n' && w->et[w->ecaret - 2] == '\r') ? 2 : 1;
                wl_memmove(w->et + w->ecaret - k, w->et + w->ecaret, (size_t)(w->elen - w->ecaret)); w->elen -= k; w->ecaret -= k;
                w->eanchor = w->ecaret;
            }
            edit_changed(w);
            return 0;
        }
        if (c == '\r' || c == '\n') {
            if (!(w->style & ES_MULTILINE)) return 0;
            edit_insert(w, "\r\n", 2); edit_changed(w);
            return 0;
        }
        if (c == '\t' || c == 27) return 0;
        if (c < 32 || c > 255) return 0;
        if ((w->style & ES_NUMBER) && !(c >= '0' && c <= '9')) { api->beep(400, 30); return 0; }
        if (w->style & ES_UPPERCASE) c = wl_toupper(c);
        if (w->style & ES_LOWERCASE) c = wl_tolower(c);
        char ch = (char)c;
        edit_insert(w, &ch, 1);
        edit_changed(w);
        return 0; }
    case WM_GETDLGCODE: return 0x1 | 0x2 | 0x80 | ((w->style & ES_MULTILINE) && (w->style & ES_WANTRETURN) ? 0x4 : 0) | ((w->style & ES_MULTILINE) ? 0x4 : 0);
    case 0xB0: {                                                  /* EM_GETSEL */
        int a = w->eanchor < w->ecaret ? w->eanchor : w->ecaret, b = w->eanchor < w->ecaret ? w->ecaret : w->eanchor;
        if (wp) *(u32 *)wp = (u32)a;
        if (lp) *(u32 *)lp = (u32)b;
        return MKLONG(a, b); }
    case 0xB1: {                                                  /* EM_SETSEL */
        int a = (int)wp, b = (int)lp;
        if (a < 0) { w->eanchor = w->ecaret; invalidate(w, 0, 0); return 0; }
        if (b < 0 || b > w->elen) b = w->elen;
        if (a > w->elen) a = w->elen;
        w->eanchor = a; w->ecaret = b;
        edit_scroll_to_caret(w); invalidate(w, 0, 0);
        return 0; }
    case 0xB7: edit_scroll_to_caret(w); invalidate(w, 0, 0); return 1;  /* EM_SCROLLCARET */
    case 0xB6: w->etop += (int)lp; if (w->etop < 0) w->etop = 0; invalidate(w, 0, 0); return 1;   /* EM_LINESCROLL */
    case 0xB8: return (LRESULT)w->emod;                           /* EM_GETMODIFY */
    case 0xB9: w->emod = (int)wp; return 0;
    case 0xBA: { static int st[2048], ln[2048]; return (LRESULT)edit_layout(w, st, ln, 2048); }   /* EM_GETLINECOUNT */
    case 0xBB: { int r, c; edit_pos_of(w, (int)wp == -1 ? w->ecaret : 0, &r, &c); if ((int)wp == -1) return (LRESULT)edit_index_at(w, r, 0); return (LRESULT)edit_index_at(w, (int)wp, 0); }  /* EM_LINEINDEX */
    case 0xC1: { int r, c; edit_pos_of(w, (int)wp < 0 ? w->ecaret : (int)wp, &r, &c); int s0 = edit_index_at(w, r, 0), e = edit_index_at(w, r, 1 << 20); return (LRESULT)(e - s0); }   /* EM_LINELENGTH */
    case 0xC9: { int r, c; edit_pos_of(w, (int)wp < 0 ? w->ecaret : (int)wp, &r, &c); return (LRESULT)r; }   /* EM_LINEFROMCHAR */
    case 0xCE: return (LRESULT)w->etop;                           /* EM_GETFIRSTVISIBLELINE */
    case 0xC4: {                                                  /* EM_GETLINE */
        int max = *(u16 *)lp;
        int s0 = edit_index_at(w, (int)wp, 0), e = edit_index_at(w, (int)wp, 1 << 20);
        int n = e - s0 < max ? e - s0 : max;
        memcpy((char *)lp, w->et + s0, (size_t)n);
        return (LRESULT)n; }
    case 0xC2: edit_insert(w, (const char *)lp, (int)wl_strlen((const char *)lp)); edit_changed(w); return 0;   /* EM_REPLACESEL */
    case 0xC5: w->elimit = wp ? (int)wp : 0x7FFFFFFE; return 0;   /* EM_LIMITTEXT */
    case 0x449: return edit_streamin(w, wp, (u32 *)lp);           /* EM_STREAMIN (RichEdit) */
    case 0x435: w->elimit = lp ? (int)lp : 0x7FFFFFFE; return 0;  /* EM_EXLIMITTEXT */
    case 0x443: case 0x444: case 0x445: case 0x447: case 0x448: case 0x45B: case 0x4C8: case 0x4CA: case 0x4CC: return 0;   /* colours, formats, event mask, URL detect, options */
    case 0xD5: return (LRESULT)w->elimit;                         /* EM_GETLIMITTEXT */
    case 0xCF: if (wp) w->style |= ES_READONLY; else w->style &= ~ES_READONLY; invalidate(w, 0, 0); return 1;   /* EM_SETREADONLY */
    case 0xCC: return 0;                                          /* EM_SETPASSWORDCHAR */
    case 0xC7: case 0xC6: return 0;                               /* EM_UNDO, EM_CANUNDO */
    case 0x300: case 0x301: case 0x302: case 0x303: {             /* WM_CUT COPY PASTE CLEAR */
        if (m == 0x302) { if (clip_has) { edit_insert(w, clip_text, (int)wl_strlen(clip_text)); edit_changed(w); } return 0; }
        if (m != 0x303) edit_proc(h, WM_CHAR, m == 0x300 ? 24 : 3, 0);
        if (m == 0x303) { edit_delete_sel(w); edit_changed(w); }
        return 0; }
    }
    return def_proc(w, m, wp, lp, 0);
}

/* LISTBOX (and the list of a COMBOBOX) */
static int lb_insert(win_t *w, int at, const char *t, int sorted)
{
    if (w->nitems == w->capitems) {
        int nc = w->capitems ? w->capitems * 2 : 16;
        lbitem_t *n = wl_alloc((u32)nc * sizeof *n);
        if (w->items) { memcpy(n, w->items, (size_t)w->nitems * sizeof *n); wl_free(w->items); }
        w->items = n; w->capitems = nc;
    }
    if (sorted) { at = 0; while (at < w->nitems && wl_stricmp(w->items[at].text, t) <= 0) at++; }
    if (at < 0 || at > w->nitems) at = w->nitems;
    wl_memmove(&w->items[at + 1], &w->items[at], (size_t)(w->nitems - at) * sizeof *w->items);
    w->items[at].text = wl_strdup(t ? t : ""); w->items[at].data = 0;
    w->nitems++;
    if (w->cursel >= at) w->cursel++;
    return at;
}
static int lb_find(win_t *w, int start, const char *t, int exact)
{
    int n = (int)wl_strlen(t);
    for (int k = 1; k <= w->nitems; k++) {
        int i = (start + k) % (w->nitems ? w->nitems : 1);
        if (i < 0 || i >= w->nitems) continue;
        if (exact ? !wl_stricmp(w->items[i].text, t) : !wl_strnicmp(w->items[i].text, t, (size_t)n)) return i;
    }
    return -1;
}
static LRESULT lb_common(win_t *w, UINT m, WPARAM wp, LPARAM lp, int combo, int *handled)
{
    *handled = 1;
    int base = combo ? 0x143 : 0x180;
    /* map combobox messages onto the listbox ones */
    if (combo) {
        switch (m) {
        case 0x143: m = 0x180; break; case 0x14A: m = 0x181; break; case 0x144: m = 0x182; break;
        case 0x14B: m = 0x184; break; case 0x14E: m = 0x186; break; case 0x147: m = 0x188; break;
        case 0x148: m = 0x189; break; case 0x149: m = 0x18A; break; case 0x146: m = 0x18B; break;
        case 0x14C: m = 0x18F; break; case 0x14D: m = 0x18C; break; case 0x150: m = 0x199; break;
        case 0x151: m = 0x19A; break; case 0x158: m = 0x1A2; break;
        default: *handled = 0; return 0;
        }
    }
    (void)base;
    int sorted = combo ? (w->style & 0x100) != 0 : (w->style & 2) != 0;
    switch (m) {
    case 0x180: { int r = lb_insert(w, -1, (const char *)lp, sorted); invalidate(w, 0, 0); return r; }
    case 0x181: { int r = lb_insert(w, (int)wp, (const char *)lp, 0); invalidate(w, 0, 0); return r; }
    case 0x182: {
        int i = (int)wp;
        if (i < 0 || i >= w->nitems) return (LRESULT)-1;
        wl_free(w->items[i].text);
        wl_memmove(&w->items[i], &w->items[i + 1], (size_t)(w->nitems - i - 1) * sizeof *w->items);
        w->nitems--;
        if (w->cursel == i) w->cursel = -1; else if (w->cursel > i) w->cursel--;
        invalidate(w, 0, 0);
        return w->nitems; }
    case 0x184: for (int i = 0; i < w->nitems; i++) wl_free(w->items[i].text); w->nitems = 0; w->cursel = -1; w->topidx = 0; if (combo) set_text(w, ""); invalidate(w, 0, 0); return 0;
    case 0x186: {
        int i = (int)wp;
        w->cursel = i >= 0 && i < w->nitems ? i : -1;
        if (combo) set_text(w, w->cursel >= 0 ? w->items[w->cursel].text : "");
        else if (w->cursel >= 0) { int rows = edit_rows(w); if (w->cursel < w->topidx) w->topidx = w->cursel; if (w->cursel >= w->topidx + rows) w->topidx = w->cursel - rows + 1; }
        invalidate(w, 0, 0);
        return w->cursel < 0 && (int)wp != -1 ? (LRESULT)-1 : (LRESULT)w->cursel; }
    case 0x188: return (LRESULT)w->cursel;
    case 0x187: return (int)wp == w->cursel && w->cursel >= 0;                     /* LB_GETSEL */
    case 0x185: if (lp == w->cursel || (int)lp == -1) { w->cursel = wp ? (int)lp : -1; invalidate(w, 0, 0); } else if (wp) { w->cursel = (int)lp; invalidate(w, 0, 0); } return 0;  /* LB_SETSEL */
    case 0x190: return w->cursel >= 0;                                             /* LB_GETSELCOUNT */
    case 0x189: { int i = (int)wp; if (i < 0 || i >= w->nitems) return (LRESULT)-1; wl_strcpy((char *)lp, w->items[i].text); return wl_strlen(w->items[i].text); }
    case 0x18A: { int i = (int)wp; if (i < 0 || i >= w->nitems) return (LRESULT)-1; return wl_strlen(w->items[i].text); }
    case 0x18B: return (LRESULT)w->nitems;
    case 0x18F: return (LRESULT)lb_find(w, (int)wp, (const char *)lp, 0);
    case 0x1A2: return (LRESULT)lb_find(w, (int)wp, (const char *)lp, 1);
    case 0x18C: { int i = lb_find(w, (int)wp, (const char *)lp, 0); if (i >= 0) lb_common(w, combo ? 0x14E : 0x186, (WPARAM)i, 0, combo, handled); *handled = 1; return (LRESULT)i; }
    case 0x199: { int i = (int)wp; if (i < 0 || i >= w->nitems) return (LRESULT)-1; return w->items[i].data; }
    case 0x19A: { int i = (int)wp; if (i < 0 || i >= w->nitems) return (LRESULT)-1; w->items[i].data = lp; return 0; }
    case 0x197: w->topidx = (int)wp; invalidate(w, 0, 0); return 0;               /* LB_SETTOPINDEX */
    case 0x18E: return (LRESULT)w->topidx;
    case 0x1A1: case 0x1A0: return 16;                                             /* LB_GETITEMHEIGHT */
    case 0x19F: return (LRESULT)w->cursel;                                         /* LB_GETCARETINDEX */
    case 0x19E: return 0;
    case 0x198: { int i = (int)wp; RECT *r = (RECT *)lp; int cw, ch; client_size(w, &cw, &ch); r->left = 0; r->right = cw; r->top = (i - w->topidx) * 16; r->bottom = r->top + 16; return 0; }  /* LB_GETITEMRECT */
    }
    *handled = 0;
    return 0;
}
static void lb_paint(win_t *w)
{
    u32 hdc; wl_surf_t s; int ox, oy; RECT c;
    ctl_surface(w, &hdc, &s, &ox, &oy, &c);
    int cw, ch; client_size(w, &cw, &ch);
    u32 bg, fg; int tr;
    ctl_colors(w, hdc, WM_CTLCOLORLISTBOX, &bg, &fg, &tr);
    wl_fill(&s, &c, ox, oy, cw, ch, bg);
    int rows = (ch + 15) / 16;
    for (int r = 0; r < rows && w->topidx + r < w->nitems; r++) {
        int i = w->topidx + r, sel = i == w->cursel;
        if (sel) wl_fill(&s, &c, ox, oy + r * 16, cw, 16, focus == w->hwnd ? 0x000080 : 0xC0C0C0);
        const char *t = w->items[i].text;
        wl_text(&s, &c, ox + 2, oy + r * 16, t, (int)wl_strlen(t), sel && focus == w->hwnd ? 0xFFFFFF : fg, 1, 1);
    }
    wl_dc_release(hdc);
    wl_ui_dirty();
}
static void lb_select(win_t *w, int i, int notify)
{
    if (i < 0) i = 0;
    if (i >= w->nitems) i = w->nitems - 1;
    if (i == w->cursel) return;
    w->cursel = i;
    int rows = edit_rows(w);
    if (i < w->topidx) w->topidx = i;
    if (i >= w->topidx + rows) w->topidx = i - rows + 1;
    invalidate(w, 0, 0);
    if (notify && (w->style & 1)) notify_parent(w, 1);      /* LBS_NOTIFY: LBN_SELCHANGE */
}
static LRESULT WINAPI listbox_proc(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    win_t *w = WP(h);
    if (!w) return 0;
    int handled;
    LRESULT r = lb_common(w, m, wp, lp, 0, &handled);
    if (handled) return r;
    switch (m) {
    case WM_PAINT: { u32 ps[16]; begin_paint_struct(w, ps, 0); wl_dc_release(ps[0]); lb_paint(w); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: {
        set_focus(h);
        int i = w->topidx + (s16)HI16(lp) / 16;
        if (i < w->nitems) lb_select(w, i, 1);
        if (m == WM_LBUTTONDBLCLK && (w->style & 1)) notify_parent(w, 2);
        return 0; }
    case WM_MOUSEWHEEL: { int d = (s16)HI16(wp) > 0 ? -3 : 3; w->topidx += d; if (w->topidx > w->nitems - 1) w->topidx = w->nitems - 1; if (w->topidx < 0) w->topidx = 0; invalidate(w, 0, 0); return 0; }
    case WM_KEYDOWN:
        if (wp == 0x26) lb_select(w, w->cursel - 1, 1);
        else if (wp == 0x28) lb_select(w, w->cursel + 1, 1);
        else if (wp == 0x24) lb_select(w, 0, 1);
        else if (wp == 0x23) lb_select(w, w->nitems - 1, 1);
        else if (wp == 0x21) lb_select(w, w->cursel - edit_rows(w), 1);
        else if (wp == 0x22) lb_select(w, w->cursel + edit_rows(w), 1);
        return 0;
    case WM_CHAR: { char t[2] = { (char)wp, 0 }; int i = lb_find(w, w->cursel, t, 0); if (i >= 0) lb_select(w, i, 1); return 0; }
    case WM_SETFOCUS: case WM_KILLFOCUS: invalidate(w, 0, 0); return 0;
    case WM_GETDLGCODE: return 0x1 | 0x2;
    }
    return def_proc(w, m, wp, lp, 0);
}

/* COMBOBOX: the selection shown in a box; a click opens the list as an overlay */
static LRESULT WINAPI combo_proc(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    win_t *w = WP(h);
    if (!w) return 0;
    int handled;
    LRESULT r = lb_common(w, m, wp, lp, 1, &handled);
    if (handled) return r;
    int type = (int)(w->style & 3);                   /* 1 simple 2 dropdown 3 droplist */
    switch (m) {
    /* ComboBoxEx32 (drawn by this control): COMBOBOXEXITEM = mask, iItem, pszText,
     * cchTextMax, iImage, iSelectedImage, iOverlay, iIndent, lParam */
    case 0x401: case 0x40B: case 0x405: case 0x40C: {              /* CBEM_INSERTITEMA / W, CBEM_SETITEMA / W */
        const u32 *ci = (const u32 *)lp;
        if (!ci) return (LRESULT)-1;
        int wide = m == 0x40B || m == 0x40C, ins = m == 0x401 || m == 0x40B;
        char *tx = (ci[0] & 1) && ci[2] && ci[2] != 0xFFFFFFFF ? (wide ? wl_w2a_dup((const WCHAR *)ci[2]) : wl_strdup((const char *)ci[2])) : 0;
        int i = (int)ci[1];
        LRESULT r = 1;
        if (ins) {
            r = combo_proc(h, 0x14A, (WPARAM)i, (LPARAM)(tx ? tx : ""));          /* CB_INSERTSTRING */
            if ((int)r >= 0 && (ci[0] & 0x20)) combo_proc(h, 0x151, (WPARAM)r, (LPARAM)ci[8]);   /* CB_SETITEMDATA */
        } else if (i < 0) { if (tx) combo_proc(h, WM_SETTEXT, 0, (LPARAM)tx); }
        else {
            if (tx) {
                LRESULT sel = combo_proc(h, 0x147, 0, 0);                         /* CB_GETCURSEL */
                LRESULT d = combo_proc(h, 0x150, (WPARAM)i, 0);
                combo_proc(h, 0x144, (WPARAM)i, 0);
                combo_proc(h, 0x14A, (WPARAM)i, (LPARAM)tx);
                combo_proc(h, 0x151, (WPARAM)i, d);
                if (sel == i) combo_proc(h, 0x14E, (WPARAM)i, 0);
            }
            if (ci[0] & 0x20) combo_proc(h, 0x151, (WPARAM)i, (LPARAM)ci[8]);
        }
        wl_free(tx);
        return r; }
    case 0x404: case 0x40D: {                                      /* CBEM_GETITEMA / W */
        u32 *ci = (u32 *)lp;
        if (!ci) return 0;
        int i = (int)ci[1], wide = m == 0x40D;
        if ((ci[0] & 1) && ci[2] && (int)ci[3] > 0) {
            char b[260]; b[0] = 0;
            if (i < 0) combo_proc(h, WM_GETTEXT, sizeof b, (LPARAM)b);
            else if (combo_proc(h, 0x149, (WPARAM)i, 0) < (LRESULT)sizeof b) combo_proc(h, 0x148, (WPARAM)i, (LPARAM)b);   /* CB_GETLBTEXT */
            if (wide) { wl_a2w(b, -1, (WCHAR *)ci[2], (int)ci[3]); ((WCHAR *)ci[2])[ci[3] - 1] = 0; } else wl_strncpy0((char *)ci[2], b, ci[3]);
        }
        if ((ci[0] & 0x20) && i >= 0) ci[8] = (u32)combo_proc(h, 0x150, (WPARAM)i, 0);
        return 1; }
    case 0x402: case 0x403: return 0;                              /* CBEM_SET/GETIMAGELIST */
    case 0x406: case 0x407: return h;                              /* CBEM_GETCOMBOCONTROL / GETEDITCONTROL */
    case 0x408: case 0x409: case 0x40E: return 0;                  /* extended styles */
    case 0x40A: return 0;                                          /* CBEM_HASEDITCHANGED */
    case WM_CREATE: {
        /* a combobox's height in a template includes its list */
        if (w->h > 24) w->h = 24;
        ensure_buf(top_of(w));
        return 0; }
    case WM_PAINT: {
        u32 ps[16]; begin_paint_struct(w, ps, 0); wl_dc_release(ps[0]);
        u32 hdc; wl_surf_t s; int ox, oy; RECT c;
        ctl_surface(w, &hdc, &s, &ox, &oy, &c);
        int cw, ch; client_size(w, &cw, &ch);
        u32 bg, fg; int tr;
        ctl_colors(w, hdc, WM_CTLCOLOREDIT, &bg, &fg, &tr);
        wl_fill(&s, &c, ox, oy, cw, ch, 0xFFFFFF);
        wl_frame3d(&s, &c, ox, oy, cw, ch, 1);
        int bx = ox + cw - 18;
        wl_fill(&s, &c, bx, oy + 2, 16, ch - 4, 0xC0C0C0);
        wl_frame3d(&s, &c, bx, oy + 2, 16, ch - 4, 0);
        for (int i = 0; i < 4; i++) wl_fill(&s, &c, bx + 4 + i, oy + ch / 2 - 2 + i, 8 - 2 * i, 1, 0);
        const char *t = w->text ? w->text : "";
        int sel = focus == h;
        if (sel && type == 3) wl_fill(&s, &c, ox + 3, oy + 3, cw - 24, ch - 6, 0x000080);
        wl_text(&s, &c, ox + 4, oy + (ch - 16) / 2, t, (int)wl_strlen(t), sel && type == 3 ? 0xFFFFFF : fg, 1, 1);
        if (sel && type != 3) { int tx = ox + 4 + wl_text_w(t, (int)wl_strlen(t), 1); if (tx < ox + cw - 20) wl_fill(&s, &c, tx, oy + (ch - 16) / 2, 1, 16, fg); }
        wl_dc_release(hdc);
        wl_ui_dirty();
        (void)type;
        return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: {
        set_focus(h);
        if (nov) { close_overlays(0); return 0; }
        if (type != 3 && m != 0x14F && lp && (s16)LO16(lp) < w->w - 20) { invalidate(w, 0, 0); return 0; }   /* the edit part: just focus */
        int sx, sy; client_origin(w, &sx, &sy);
        overlay_t *o = &ov[nov++];
        o->kind = 2; o->m = 0; o->owner = h; o->hover = w->cursel; o->item_h = 16;
        int n = w->nitems < 12 ? w->nitems : 12;
        if (n < 1) n = 1;
        o->x = sx; o->y = sy + w->h; o->w = w->w; o->h = n * 16 + 2;
        if (o->y + o->h > wl_H) o->y = sy - o->h;
        o->hover = w->cursel;
        w->topidx = w->cursel > 11 ? w->cursel - 11 : 0;
        wl_ui_dirty();
        notify_parent(w, 7);                       /* CBN_DROPDOWN */
        return 0; }
    case WM_CHAR:
        /* an editable combobox (simple / dropdown): typing edits the text */
        if (type == 1 || type == 2) {
            int n = w->text ? (int)wl_strlen(w->text) : 0;
            char b[300];
            if (n > (int)sizeof b - 2) n = (int)sizeof b - 2;
            wl_memmove(b, w->text ? w->text : "", (u32)n); b[n] = 0;
            if (wp == 8) { if (n > 0) b[--n] = 0; }
            else if (wp == 1) { b[0] = 0; }                                      /* Ctrl+A then type: start over */
            else if (wp >= 32 && wp != 127) {
                char ch = wp < 256 ? (char)wp : '?';
                if (w->elimit <= 0 || n < w->elimit) { b[n++] = ch; b[n] = 0; }
            } else return 0;
            set_text(w, b); w->cursel = -1; invalidate(w, 0, 0);
            notify_parent(w, 6); notify_parent(w, 5);                              /* CBN_EDITUPDATE, CBN_EDITCHANGE */
        }
        return 0;
    case WM_KEYDOWN: {
        int old = w->cursel;
        if (w->cbex && w->parent && (wp == 0x0D || wp == 0x1B)) {
            /* ComboBoxEx: Enter / Esc in the edit part end the edit (CBEN_ENDEDIT) */
            u32 nm[3 + 2 + 130 + 1 + 4];
            memset(nm, 0, sizeof nm);
            nm[0] = h; nm[1] = w->id; nm[2] = w->cbex == 2 ? (u32)-806 : (u32)-805;
            nm[3] = 1; nm[4] = (u32)w->cursel;
            const char *t = w->text ? w->text : "";
            if (w->cbex == 2) { wl_a2w(t, -1, (WCHAR *)&nm[5], 260); ((WCHAR *)&nm[5])[259] = 0; nm[5 + 130] = wp == 0x0D ? 2 : 3; }
            else { wl_strncpy0((char *)&nm[5], t, 260); nm[5 + 65] = wp == 0x0D ? 2 : 3; }
            wl_send(w->parent, 0x4E, w->id, (LPARAM)nm);
            return 0;
        }
        if ((type == 1 || type == 2) && wp == 0x2E) { set_text(w, ""); invalidate(w, 0, 0); notify_parent(w, 5); return 0; }   /* Del clears */
        if (wp == 0x26 && w->cursel > 0) w->cursel--;
        else if (wp == 0x28 && w->cursel < w->nitems - 1) w->cursel++;
        if (w->cursel != old) { set_text(w, w->items[w->cursel].text); invalidate(w, 0, 0); notify_parent(w, 1); }
        return 0; }
    case WM_SETFOCUS: case WM_KILLFOCUS: invalidate(w, 0, 0); return 0;
    case WM_SETTEXT: { LRESULT rr = def_proc(w, m, wp, lp, 0); invalidate(w, 0, 0); return rr; }
    case 0x14F: if (wp) combo_proc(h, WM_LBUTTONDOWN, 0, 0); else close_overlays(0); return 1;   /* CB_SHOWDROPDOWN (lp 0: opens) */
    case 0x157: return nov && ov[0].owner == h;                                                  /* CB_GETDROPPEDSTATE */
    case 0x141: w->elimit = (int)wp; return 1;                                                   /* CB_LIMITTEXT */
    case 0x140: return 0;                                                                        /* CB_GETEDITSEL */
    case 0x142: return 1;
    case 0x154: case 0x153: return 16;                                                           /* CB_GETITEMHEIGHT */
    case 0x15F: return w->w;                                                                     /* CB_GETDROPPEDWIDTH */
    case 0x160: return w->w;
    case WM_GETDLGCODE: return 0x1 | 0x2 | ((w->style & 3) != 3 ? 0x80 : 0);   /* editable: DLGC_WANTCHARS */
    }
    return def_proc(w, m, wp, lp, 0);
}

/* SCROLLBAR control and window scroll bars: values only */
static LRESULT WINAPI scrollbar_proc(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    win_t *w = WP(h);
    if (!w) return 0;
    if (m == WM_PAINT) {
        u32 ps[16]; begin_paint_struct(w, ps, 0); wl_dc_release(ps[0]);
        u32 hdc; wl_surf_t s; int ox, oy; RECT c;
        ctl_surface(w, &hdc, &s, &ox, &oy, &c);
        int cw, ch; client_size(w, &cw, &ch);
        wl_fill(&s, &c, ox, oy, cw, ch, 0xDFDFDF);
        int vert = w->style & 1, *v = w->sb[0];
        int len = vert ? ch : cw, th = vert ? cw : ch;
        int range = v[1] - v[0] + 1; if (range < 1) range = 1;
        int pos = (int)((s64)(v[2] - v[0]) * (len - th) / (range > 1 ? range - 1 : 1));
        if (vert) { wl_fill(&s, &c, ox, oy + pos, cw, th, 0xC0C0C0); wl_frame3d(&s, &c, ox, oy + pos, cw, th, 0); }
        else { wl_fill(&s, &c, ox + pos, oy, th, ch, 0xC0C0C0); wl_frame3d(&s, &c, ox + pos, oy, th, ch, 0); }
        wl_dc_release(hdc);
        wl_ui_dirty();
        return 0;
    }
    if (m == WM_LBUTTONDOWN || (m == WM_MOUSEMOVE && capture == h)) {
        if (m == WM_LBUTTONDOWN) capture = h;
        int cw, ch; client_size(w, &cw, &ch);
        int vert = w->style & 1, p = vert ? (s16)HI16(lp) : (s16)LO16(lp), len = vert ? ch : cw;
        int *v = w->sb[0];
        int np = v[0] + (int)((s64)p * (v[1] - v[0]) / (len > 1 ? len : 1));
        if (np < v[0]) np = v[0];
        if (np > v[1]) np = v[1];
        v[2] = np;
        invalidate(w, 0, 0);
        if (w->parent) wl_send(w->parent, vert ? WM_VSCROLL : WM_HSCROLL, MKLONG(5, np), h);   /* SB_THUMBTRACK */
        return 0;
    }
    if (m == WM_LBUTTONUP && capture == h) {
        capture = 0;
        int vert = w->style & 1;
        if (w->parent) { wl_send(w->parent, vert ? WM_VSCROLL : WM_HSCROLL, MKLONG(4, w->sb[0][2]), h); wl_send(w->parent, vert ? WM_VSCROLL : WM_HSCROLL, 8, h); }
        return 0;
    }
    if (m == WM_ERASEBKGND) return 1;
    return def_proc(w, m, wp, lp, 0);
}

/* msctls_progress32 */
static LRESULT WINAPI progress_proc(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    win_t *w = WP(h);
    if (!w) return 0;
    int *p = w->prog;
    switch (m) {
    case WM_CREATE: p[0] = 0; p[1] = 100; p[2] = 0; return 0;
    case WM_PAINT: {
        u32 ps[16]; begin_paint_struct(w, ps, 0); wl_dc_release(ps[0]);
        u32 hdc; wl_surf_t s; int ox, oy; RECT c;
        ctl_surface(w, &hdc, &s, &ox, &oy, &c);
        int cw, ch; client_size(w, &cw, &ch);
        wl_fill(&s, &c, ox, oy, cw, ch, 0xC0C0C0);
        wl_frame3d(&s, &c, ox, oy, cw, ch, 1);
        int range = p[1] - p[0]; if (range <= 0) range = 1;
        int fw = (int)((s64)(p[2] - p[0]) * (cw - 4) / range);
        wl_fill(&s, &c, ox + 2, oy + 2, fw, ch - 4, 0x000080);
        wl_dc_release(hdc);
        wl_ui_dirty();
        return 0; }
    case WM_ERASEBKGND: return 1;
    case 0x401: { u32 o = MKLONG(p[0], p[1]); p[0] = (int)LO16(lp); p[1] = (int)HI16(lp); invalidate(w, 0, 0); return o; }    /* PBM_SETRANGE */
    case 0x406: { u32 o = MKLONG(p[0], p[1]); p[0] = (int)wp; p[1] = (int)lp; invalidate(w, 0, 0); return o; }                /* PBM_SETRANGE32 */
    case 0x402: { int o = p[2]; p[2] = (int)wp; invalidate(w, 0, 0); return (LRESULT)o; }                                     /* PBM_SETPOS */
    case 0x403: { int o = p[2]; p[2] += (int)wp; if (p[2] > p[1]) p[2] = p[1]; invalidate(w, 0, 0); return (LRESULT)o; }     /* PBM_DELTAPOS */
    case 0x404: return 10;
    case 0x405: { int o = p[2]; p[2] += 10; if (p[2] > p[1]) p[2] = p[0]; invalidate(w, 0, 0); return (LRESULT)o; }          /* PBM_STEPIT */
    case 0x408: return (LRESULT)p[2];                                                                                       /* PBM_GETPOS */
    case 0x407: return (LRESULT)(wp ? p[0] : p[1]);
    }
    return def_proc(w, m, wp, lp, 0);
}

#include "wl_tree.h"
#include "wl_tab.h"
#include "wl_list.h"
#include "wl_bar.h"

/* the stand-in for controls WinLite does not draw (list views, tabs,
 * toolbars, status bars...): a plain panel; a status bar shows its text */
static LRESULT WINAPI wlctl_proc(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    win_t *w = WP(h);
    if (!w) return 0;
    switch (m) {
    case 0x401: case 0x40B:                                       /* SB_SETTEXTA / W */
        if ((wp & 0xFF) == 0) {
            wl_free(w->text);
            w->text = lp ? (m == 0x40B ? wl_w2a_dup((const WCHAR *)lp) : wl_strdup((const char *)lp)) : 0;
            invalidate(w, 0, 0);
        }
        return 1;
    case WM_PAINT: {
        u32 ps[16]; begin_paint_struct(w, ps, 0); wl_dc_release(ps[0]);
        u32 hdc; wl_surf_t s; int ox, oy; RECT c;
        ctl_surface(w, &hdc, &s, &ox, &oy, &c);
        int cw, ch; client_size(w, &cw, &ch);
        wl_fill(&s, &c, ox, oy, cw, ch, 0xC0C0C0);
        if (w->text && w->text[0]) wl_text(&s, &c, ox + 4, oy + (ch - 16) / 2, w->text, (int)wl_strlen(w->text), 0, 1, 1);
        wl_dc_release(hdc);
        wl_ui_dirty();
        return 0; }
    case WM_ERASEBKGND: return 1;
    }
    return def_proc(w, m, wp, lp, 0);
}

/* -------------------------------------------------------------- dialogs -- */
static LRESULT WINAPI dialog_proc(u32 h, UINT m, WPARAM wp, LPARAM lp);
static u32 dlg_busy_h; static UINT dlg_busy_m;
static u32 builtin_procs[16];
static int proc_is_builtin(u32 proc)
{
    if (proc == (u32)dialog_proc) return 1;
    for (int i = 0; i < 16; i++) if (builtin_procs[i] && builtin_procs[i] == proc) return 1;
    return 0;
}
static int dlg_wide(win_t *w) { return w->unicode; }
static LRESULT call_dlgproc(win_t *w, UINT m, WPARAM wp, LPARAM lp)
{
    if (!w->dlgproc) return 0;
    if (w->extra && w->cbextra >= 4) *(u32 *)w->extra = 0;
    return call_translated(w->dlgproc, dlg_wide(w), 0, w->hwnd, m, wp, lp);
}
static win_t *dlg_item(win_t *d, int id)
{
    for (int i = 0; i < NWIN; i++) if (W[i].used && W[i].parent == d->hwnd && !is_top(&W[i]) && (int)W[i].id == id) return &W[i];
    return 0;
}
static LRESULT WINAPI dialog_proc(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    win_t *w = WP(h);
    if (!w) return 0;
    if (w->dlgproc && m != WM_NCCREATE) {
        u32 oh = dlg_busy_h; UINT om = dlg_busy_m;
        dlg_busy_h = h; dlg_busy_m = m;
        LRESULT r = call_dlgproc(w, m, wp, lp);
        dlg_busy_h = oh; dlg_busy_m = om;
        if (!WP(h)) return 0;
        if (r) {
            if ((m >= WM_CTLCOLOREDIT && m <= WM_CTLCOLORSTATIC) || m == 0x132 || m == WM_INITDIALOG || m == 0x39 || m == 0x2E || m == 0x2F || m == 0x37) return r;
            return w->extra && w->cbextra >= 4 ? *(u32 *)w->extra : r;
        }
    }
    switch (m) {
    case WM_CLOSE: {
        win_t *c = dlg_item(w, 2);
        if (!c || !(c->style & WS_DISABLED)) wl_send(h, WM_COMMAND, MKLONG(2, 0), c ? c->hwnd : 0);
        return 0; }
    case WM_ERASEBKGND: {
        wl_surf_t s; int ox, oy; RECT c;
        if (!wl_window_surface(h, &s, &ox, &oy, &c, 0)) return 1;
        int cw, ch; client_size(w, &cw, &ch);
        wl_fill(&s, &c, ox, oy, cw, ch, 0xC0C0C0);
        return 1; }
    case 0x400: return w->defid ? MKLONG(w->defid, 0x534B) : 0;    /* DM_GETDEFID */
    case 0x401: w->defid = wp; return 1;                           /* DM_SETDEFID */
    case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX: case WM_CTLCOLORBTN: case WM_CTLCOLORDLG: case WM_CTLCOLORSTATIC:
        return def_proc(w, m, wp, lp, 0);
    case WM_COMMAND: return 0;
    case 0x28: {                                                   /* WM_NEXTDLGCTL */
        extern void wl_dlg_next(win_t *d, int back);
        if (lp & 0xFFFF) set_focus(wp); else wl_dlg_next(w, wp != 0);
        return 0; }
    }
    /* dialog_proc is built in, so text always reaches it as ANSI (send_x
     * converts); passing w->unicode here garbled every SetWindowTextW
     * on a Unicode dialog */
    return def_proc(w, m, wp, lp, 0);
}

static const u16 *skip_sz(const u16 *p) { if (*p == 0xFFFF) return p + 2; while (*p) p++; return p + 1; }
static u32 sz_or_ord(const u16 *p, char *buf, int max)
{
    if (*p == 0) { buf[0] = 0; return 0; }
    if (*p == 0xFFFF) return p[1];
    wl_w2a(p, -1, buf, max);
    buf[max - 1] = 0;
    return (u32)buf;
}
#define DLG_SX(v) ((v) * 2)
#define DLG_SY(v) ((v) * 7 / 4)
static u32 create_dialog(u32 hinst, const u8 *tpl, u32 owner, u32 dlgproc, u32 param, int wide, int modal)
{
    const u16 *p = (const u16 *)tpl;
    int ex = p[0] == 1 && p[1] == 0xFFFF;
    u32 style, exstyle, n;
    s16 x, y, cx, cy;
    if (ex) { exstyle = *(const u32 *)(p + 4); style = *(const u32 *)(p + 6); n = p[8]; x = (s16)p[9]; y = (s16)p[10]; cx = (s16)p[11]; cy = (s16)p[12]; p += 13; }
    else { style = *(const u32 *)p; exstyle = *(const u32 *)(p + 2); n = p[4]; x = (s16)p[5]; y = (s16)p[6]; cx = (s16)p[7]; cy = (s16)p[8]; p += 9; }
    char menubuf[64], classbuf[64], title[128];
    u32 menu = sz_or_ord(p, menubuf, 64); p = skip_sz(p);
    u32 cls = sz_or_ord(p, classbuf, 64); p = skip_sz(p);
    wl_w2a(p, -1, title, 128); title[127] = 0; p = skip_sz(p);
    if (style & 0x40) { p += ex ? 3 : 1; p = skip_sz(p); }        /* DS_SETFONT: size [weight italic charset] face */
    /* the dialog window */
    int cw = DLG_SX(cx), ch = DLG_SY(cy);
    win_t tmp; memset(&tmp, 0, sizeof tmp); tmp.style = style & ~WS_CHILD; tmp.exstyle = exstyle | ((style & 0x80) ? 1 : 0);
    tmp.hwnd = 1;
    int l, t; client_off(&tmp, &l, &t);
    int b = border_of(&tmp);
    int ww = cw + l + b, wh = ch + t + b;
    win_t *ow = WP(owner);
    int px, py;
    if (style & WS_CHILD) { px = DLG_SX(x); py = DLG_SY(y); }
    else if ((style & 0x800) || !ow || 1) { px = (wl_W - ww) / 2; py = (wl_H - wh) / 2; }
    if (px < 0) px = 0;
    if (py < 0) py = 0;
    u32 vis = style & WS_VISIBLE;
    const char *clsname = cls ? (cls < 0x10000 ? (const char *)cls : classbuf) : "#32770";
    u32 h = create_window(exstyle | ((style & 0x80) ? 1 : 0), (u32)clsname, (u32)title, style & ~WS_VISIBLE, px, py, ww, wh, owner, 0, hinst, 0, 0);
    win_t *d = WP(h);
    if (!d) return 0;
    if (menu) { extern u32 WINAPI u_LoadMenuA(u32, const char *); d->menu = MP(u_LoadMenuA(hinst, (const char *)menu)); set_pos(d, d->x, d->y, d->w, d->h + 20, 0, 1); }
    d->is_dialog = 1; d->dlgproc = dlgproc; d->unicode = wide; d->dlg_modal = modal;
    if (!d->extra) { d->extra = wl_alloc(32); d->cbextra = 30; }
    /* the controls */
    u32 first_tab = 0;
    for (u32 i = 0; i < n; i++) {
        p = (const u16 *)(((u32)p + 3) & ~3u);
        u32 is, iex, id;
        s16 ix, iy, icx, icy;
        if (ex) { iex = *(const u32 *)(p + 2); is = *(const u32 *)(p + 4); ix = (s16)p[6]; iy = (s16)p[7]; icx = (s16)p[8]; icy = (s16)p[9]; id = *(const u32 *)(p + 10); p += 12; }
        else { is = *(const u32 *)p; iex = *(const u32 *)(p + 2); ix = (s16)p[4]; iy = (s16)p[5]; icx = (s16)p[6]; icy = (s16)p[7]; id = p[8]; p += 9; }
        char ccls[64], ctext[256];
        u32 cc = sz_or_ord(p, ccls, 64); p = skip_sz(p);
        u32 ct = sz_or_ord(p, ctext, 256); p = skip_sz(p);
        u16 extra = *p++;
        p = (const u16 *)((const u8 *)p + extra);
        static const char *atoms[6] = { "BUTTON", "EDIT", "STATIC", "LISTBOX", "SCROLLBAR", "COMBOBOX" };
        const char *cname = cc >= 0x80 && cc <= 0x85 ? atoms[cc - 0x80] : cc >= 0x10000 ? (const char *)cc : "STATIC";
        u32 cimage = 0;
        if (ct && ct < 0x10000) { cimage = ct; ct = (u32)""; }
        u32 ch2 = create_window(iex, (u32)cname, ct ? ct : (u32)"", is | WS_CHILD, DLG_SX(ix), DLG_SY(iy), DLG_SX(icx), DLG_SY(icy), h, id, hinst, 0, 0);
        win_t *cwn = WP(ch2);
        { extern void wl_trace_text(const char *); char b[120]; wl_snprintf(b, sizeof b, "WL dlgitem %x %s id=%x -> %x (%s)\r\n", h, cname, id, ch2, cwn ? cwn->cls->name : "-"); wl_trace_text(b); }
        if (cwn && cimage) {
            if ((is & 0x1F) == 0xE) { extern u32 WINAPI u_LoadBitmapA(u32, const char *); cwn->image = u_LoadBitmapA(hinst, (const char *)cimage); }
            else cwn->image = cimage;
        }
        if (cwn && !first_tab && (is & WS_TABSTOP) && !(is & WS_DISABLED)) first_tab = ch2;
        if (cwn && wl_stricmp(cname, "BUTTON") == 0 && (is & 0xF) == 1 && !d->defid) d->defid = id;
    }
    if (!WP(h)) return 0;
    d->need_paint = 1; d->erase = 1;
    LRESULT r = call_dlgproc(d, WM_INITDIALOG, first_tab, param);
    if (!WP(h)) return 0;
    if (r && first_tab && WP(first_tab)) {
        set_focus(first_tab);
        win_t *f = WP(first_tab);
        if (f && !wl_stricmp(f->cls->name, "EDIT")) edit_proc(first_tab, 0xB1, 0, (LPARAM)-1);
    }
    if (vis || modal) {
        extern u32 WINAPI u_ShowWindow(u32, int);
        u_ShowWindow(h, 5);
        if (r && first_tab && WP(first_tab)) set_focus(first_tab);
    }
    return h;
}

static int tabstop_list(win_t *d, win_t **out, int max)
{
    int n = 0;
    for (int i = 0; i < NWIN && n < max; i++) {
        win_t *c = &W[i];
        if (c->used && c->parent == d->hwnd && !is_top(c) && (c->style & WS_VISIBLE) && !(c->style & WS_DISABLED) && (c->style & WS_TABSTOP)) out[n++] = c;
    }
    for (int i = 1; i < n; i++) for (int j = i; j > 0 && out[j - 1]->seq > out[j]->seq; j--) { win_t *t = out[j]; out[j] = out[j - 1]; out[j - 1] = t; }
    return n;
}
void wl_dlg_next(win_t *d, int back)
{
    win_t *l[64]; int n = tabstop_list(d, l, 64);
    if (!n) return;
    int cur = -1;
    for (int i = 0; i < n; i++) if (l[i]->hwnd == focus) cur = i;
    int nx = cur < 0 ? 0 : (cur + (back ? n - 1 : 1)) % n;
    set_focus(l[nx]->hwnd);
    if (!wl_stricmp(l[nx]->cls->name, "EDIT")) edit_proc(l[nx]->hwnd, 0xB1, 0, (LPARAM)-1);
}
static int is_dialog_message(win_t *d, MSG *m)
{
    if (!d) return 0;
    win_t *t = WP(m->hwnd);
    int inside = m->hwnd == d->hwnd;
    for (win_t *x = t; !inside && x && !is_top(x); x = WP(x->parent)) if (x->parent == d->hwnd) inside = 1;
    if (!inside) return 0;
    if (m->message == WM_KEYDOWN || m->message == WM_CHAR) {
        u32 code = t ? (u32)wl_send(t->hwnd, WM_GETDLGCODE, m->wParam, (LPARAM)m) : 0;
        int k = (int)m->wParam;
        if (m->message == WM_KEYDOWN) {
            if (k == 9 && !(code & 0x2)) { wl_dlg_next(d, wl_vk_down[0x10]); return 1; }
            if (k == 13 && !(code & 0x4)) {
                u32 id = 1;
                win_t *f = WP(focus);
                if (f && f->parent == d->hwnd && !wl_stricmp(f->cls->name, "BUTTON") && ((f->style & 0xF) <= 1)) id = f->id;
                else { u32 di = (u32)wl_send(d->hwnd, 0x400, 0, 0); if (HI16(di) == 0x534B) id = LO16(di); }
                win_t *b = dlg_item(d, (int)id);
                if (!b || !(b->style & WS_DISABLED)) wl_send(d->hwnd, WM_COMMAND, MKLONG(id, 0), b ? b->hwnd : 0);
                return 1;
            }
            if (k == 27) { win_t *b = dlg_item(d, 2); wl_send(d->hwnd, WM_COMMAND, MKLONG(2, 0), b ? b->hwnd : 0); return 1; }
            if ((k == 0x25 || k == 0x26 || k == 0x27 || k == 0x28) && !(code & 0x1)) {
                /* arrows move within a group */
                win_t *l[64]; int n = 0;
                for (int i = 0; i < NWIN && n < 64; i++) { win_t *c = &W[i]; if (c->used && c->parent == d->hwnd && (c->style & WS_VISIBLE) && !(c->style & WS_DISABLED) && !wl_stricmp(c->cls->name, "BUTTON")) l[n++] = c; }
                for (int i = 1; i < n; i++) for (int j = i; j > 0 && l[j - 1]->seq > l[j]->seq; j--) { win_t *tt = l[j]; l[j] = l[j - 1]; l[j - 1] = tt; }
                for (int i = 0; i < n; i++) if (l[i]->hwnd == focus) {
                    int nx = (k == 0x25 || k == 0x26) ? i - 1 : i + 1;
                    if (nx >= 0 && nx < n) { set_focus(l[nx]->hwnd); if ((l[nx]->style & 0xF) == 9) button_click(l[nx]); }
                    break;
                }
                return 1;
            }
        } else if ((k == 9 && !(code & 0x2)) || (k == 13 && !(code & 0x4)) || k == 27) return 1;
    }
    extern u32 WINAPI u_DispatchMessageA(MSG *);
    u_DispatchMessageA(m);
    return 1;
}
static void modal_loop(u32 h)
{
    win_t *w = WP(h);
    while ((w = WP(h)) && !w->dlg_ended && wl_proc.running) {
        MSG m;
        if (!get_msg(&m, 0, 0, 0, 1)) { wl_sleep(2); continue; }
        if (m.message == WM_QUIT) { quit_posted = 1; quit_code = m.wParam; break; }
        if (!is_dialog_message(w, &m)) { extern u32 WINAPI u_TranslateMessage(MSG *); extern u32 WINAPI u_DispatchMessageA(MSG *); u_TranslateMessage(&m); u_DispatchMessageA(&m); }
    }
}
static u32 run_modal(u32 hinst, const u8 *tpl, u32 owner, u32 proc, u32 param, int wide)
{
    win_t *ow = WP(owner);
    if (ow) ow = top_of(ow);
    int was_enabled = ow && !(ow->style & WS_DISABLED);
    if (was_enabled) ow->style |= WS_DISABLED;
    u32 h = create_dialog(hinst, tpl, ow ? ow->hwnd : 0, proc, param, wide, 1);
    if (!h) { if (was_enabled) ow->style &= ~WS_DISABLED; return (u32)-1; }
    modal_loop(h);
    win_t *w = WP(h);
    u32 r = w ? w->dlg_result : 0;
    if (was_enabled && WP(owner)) ow->style &= ~WS_DISABLED;
    if (w) destroy_window(w);
    if (ow && WP(ow->hwnd)) activate(ow);
    return r;
}

/* ----------------------------------------------------------- message box -- */
static u32 mb_flags;
static LRESULT WINAPI mb_dlgproc(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    (void)lp;
    win_t *w = WP(h);
    if (m == WM_INITDIALOG) return 1;
    if (m == WM_COMMAND && w) {
        u32 id = LO16(wp);
        if (id == 2 && !dlg_item(w, 2)) { if ((w->userdata & 0xF) == 0) id = 1; else return 1; }
        w->dlg_ended = 1; w->dlg_result = id;
        return 1;
    }
    return 0;
}
static u32 message_box(u32 owner, const char *text, const char *cap, u32 type)
{
    static const char *bl[6][3] = { { "OK" }, { "OK", "Cancel" }, { "&Abort", "&Retry", "&Ignore" }, { "&Yes", "&No", "Cancel" }, { "&Yes", "&No" }, { "&Retry", "Cancel" } };
    static const u16 bid[6][3] = { { 1 }, { 1, 2 }, { 3, 4, 5 }, { 6, 7, 2 }, { 6, 7 }, { 4, 2 } };
    static const int bn[6] = { 1, 2, 3, 3, 2, 2 };
    int kind = (int)(type & 0xF); if (kind > 5) kind = 0;
    if (!text) text = "";
    if (!cap) cap = "Error";
    /* measure the text */
    int lines = 1, cur = 0, maxw = 0;
    for (const char *p = text; *p; p++) {
        if (*p == '\n') { lines++; if (cur > maxw) maxw = cur; cur = 0; }
        else if (*p != '\r') { cur++; if (cur > 70) { lines++; if (cur > maxw) maxw = cur; cur = 0; } }
    }
    if (cur > maxw) maxw = cur;
    if (lines > 20) lines = 20;
    int icon = (type & 0xF0) ? 40 : 0;
    int tw = maxw * 8 + icon, bw = bn[kind] * 88 + 8;
    int cw = (tw > bw ? tw : bw) + 32, ch = lines * 16 + 24 + 40;
    if ((int)wl_strlen(cap) * 8 + 40 > cw) cw = (int)wl_strlen(cap) * 8 + 40;
    if (cw > wl_W) cw = wl_W;
    /* build an in-memory DLGTEMPLATE */
    u16 *t = wl_alloc(8192), *p = t;
    int sx = 2, sy = 7;     /* divide pixels back into dialog units (DLG_SX/SY) */
    *(u32 *)p = WS_POPUP | WS_CAPTION | WS_SYSMENU | 0x80 | WS_VISIBLE; p += 2;
    *(u32 *)p = 0; p += 2;
    *p++ = (u16)(1 + bn[kind] + (icon ? 1 : 0));
    *p++ = 0; *p++ = 0; *p++ = (u16)(cw / sx); *p++ = (u16)(ch * 4 / sy);
    *p++ = 0; *p++ = 0;
    p += wl_a2w(cap, -1, p, 200);
    #define ITEM(style, x, y, w, h, id, cls, txt) do { \
        p = (u16 *)(((u32)p + 3) & ~3u); \
        *(u32 *)p = (style) | WS_CHILD | WS_VISIBLE; p += 2; *(u32 *)p = 0; p += 2; \
        *p++ = (u16)((x) / sx); *p++ = (u16)((y) * 4 / sy); *p++ = (u16)((w) / sx); *p++ = (u16)((h) * 4 / sy); *p++ = (u16)(id); \
        *p++ = 0xFFFF; *p++ = (cls); p += wl_a2w(txt, -1, p, 2000); *p++ = 0; } while (0)
    if (icon) {
        const char *ic = (type & 0xF0) == 0x10 ? "X" : (type & 0xF0) == 0x20 ? "?" : (type & 0xF0) == 0x30 ? "!" : "i";
        ITEM(1, 12, 12, 32, 32, 0xFFFF, 0x82, ic);
    }
    ITEM(0, 16 + icon, 12, cw - 32 - icon, lines * 16 + 4, 0xFFFF, 0x82, text);
    int bx = (cw - bn[kind] * 88 + 8) / 2;
    int def = (int)((type >> 8) & 0xF);
    for (int i = 0; i < bn[kind]; i++)
        ITEM((i == def ? 1 : 0) | WS_TABSTOP, bx + i * 88, ch - 34, 80, 24, bid[kind][i], 0x80, bl[kind][i]);
    #undef ITEM
    mb_flags = type;
    u32 r = run_modal(0, (const u8 *)t, owner, (u32)mb_dlgproc, 0, 0);
    wl_free(t);
    return r == (u32)-1 ? 1 : r;
}
static void mb_init_hook(win_t *d) { (void)d; }

/* ------------------------------------------------------------ the API -- */
static u32 reg_class(const u32 *wc, int ex, int wide)
{
    /* WNDCLASS: style proc cbCls cbWnd hInst hIcon hCursor hbr menu name; EX: cbSize first, hIconSm last */
    const u32 *c = ex ? wc + 1 : wc;
    u32 name = c[9];
    if (!c[1]) { wl_set_error(87); return 0; }                    /* no window procedure */
    char nb[64];
    if (name < 0x10000) wl_snprintf(nb, 64, "#%u", name);
    else if (wide) { wl_w2a((const WCHAR *)name, -1, nb, 64); nb[63] = 0; }
    else wl_strncpy0(nb, (const char *)name, 64);
    wclass_t *k = find_class(nb, 0);
    if (k && !k->builtin) { wl_set_error(1410); return 0; }
    if (!k) { k = wl_alloc(sizeof *k); k->next = classes; classes = k; k->atom = next_atom++; }
    wl_strncpy0(k->name, nb, 64);
    k->style = c[0]; k->proc = c[1]; k->cbcls = (int)c[2]; k->cbwnd = (int)c[3]; k->hinst = c[4];
    k->icon = c[5]; k->cursor = c[6]; k->brush = c[7]; k->menuname = c[8]; k->unicode = wide; k->builtin = 0;
    return k->atom;
}
static void builtin_class(const char *name, void *proc, u32 brush, int cbwnd)
{
    wclass_t *k = wl_alloc(sizeof *k);
    wl_strncpy0(k->name, name, 64);
    k->atom = next_atom++; k->proc = (u32)proc; k->brush = brush; k->builtin = 1; k->cbwnd = cbwnd; k->style = 8;
    k->next = classes; classes = k;
}

void wl_user_reset(void)
{
    memset(W, 0, sizeof W);
    nz = 0; focus = active = capture = 0; qh = qt = 0; quit_posted = 0;
    memset(timers, 0, sizeof timers);
    memset(menus, 0, sizeof menus);
    memset(&caret, 0, sizeof caret);
    nov = 0; drag_on = 0; pending_activate = 0; prev_buttons = 0; seq_counter = 0;
    classes = 0; next_atom = 0xC000;
    (void)hooks_dummy; (void)mb_init_hook;
}
static void user_init_once(void)
{
    if (classes) return;
    /* classes are wl_alloc'ed, so they are made again for every program */
    builtin_procs[0] = (u32)button_proc; builtin_procs[1] = (u32)static_proc; builtin_procs[2] = (u32)edit_proc;
    builtin_procs[3] = (u32)listbox_proc; builtin_procs[4] = (u32)combo_proc; builtin_procs[5] = (u32)scrollbar_proc;
    builtin_procs[6] = (u32)progress_proc; builtin_procs[7] = (u32)tree_proc; builtin_procs[8] = (u32)wlctl_proc; builtin_procs[9] = (u32)tab_proc;
    builtin_procs[10] = (u32)list_proc; builtin_procs[11] = (u32)toolbar_proc; builtin_procs[12] = (u32)status_proc; builtin_procs[13] = (u32)rebar_proc;
    builtin_class("BUTTON", button_proc, 0, 0);
    builtin_class("STATIC", static_proc, 0, 0);
    builtin_class("EDIT", edit_proc, 6, 0);
    /* RichEdit (riched20 / msftedit): the edit control plus EM_STREAMIN */
    builtin_class("RichEdit20A", edit_proc, 6, 0); builtin_class("RichEdit20W", edit_proc, 6, 0);
    builtin_class("RICHEDIT", edit_proc, 6, 0); builtin_class("RICHEDIT50W", edit_proc, 6, 0);
    builtin_class("LISTBOX", listbox_proc, 6, 0);
    builtin_class("COMBOBOX", combo_proc, 6, 0);
    builtin_class("SCROLLBAR", scrollbar_proc, 0, 0);
    builtin_class("msctls_progress32", progress_proc, 0, 0);
    builtin_class("SysTreeView32", tree_proc, 0, 0);
    builtin_class("SysTabControl32", tab_proc, 0, 0);
    builtin_class("SysListView32", list_proc, 0, 0);
    builtin_class("ToolbarWindow32", toolbar_proc, 0, 0);
    builtin_class("msctls_statusbar32", status_proc, 0, 0);
    builtin_class("ReBarWindow32", rebar_proc, 0, 0);
    builtin_class("WLControl", wlctl_proc, 0, 0);
    builtin_class("#32770", dialog_proc, 16, 30);
    /* the desktop window */
    W[0].used = 1; W[0].hwnd = WBASE; W[0].style = WS_VISIBLE; W[0].w = wl_W; W[0].h = wl_H;
    W[0].cls = classes;
    desktop = WBASE;
}
int wl_user_has_windows(void)
{
    for (int i = 0; i < nz; i++) { win_t *w = WP(z[i]); if (w && (w->style & WS_VISIBLE)) return 1; }
    return 0;
}

/* classes */
A(u_RegisterClassA)(const u32 *wc) { user_init_once(); return reg_class(wc, 0, 0); }
A(u_RegisterClassW)(const u32 *wc) { user_init_once(); return reg_class(wc, 0, 1); }
A(u_RegisterClassExA)(const u32 *wc) { user_init_once(); return reg_class(wc, 1, 0); }
A(u_RegisterClassExW)(const u32 *wc) { user_init_once(); return reg_class(wc, 1, 1); }
A(u_UnregisterClassA)(const char *n, u32 hi) { (void)n; (void)hi; return 1; }
static u32 get_class_info(u32 hi, u32 name, u32 *wc, int ex, int wide)
{
    (void)hi;
    user_init_once();
    wclass_t *k = class_of_arg(name, wide);
    if (!k) { wl_set_error(1411); return 0; }
    u32 *c = ex ? wc + 1 : wc;
    c[0] = k->style; c[1] = k->proc; c[2] = (u32)k->cbcls; c[3] = (u32)k->cbwnd; c[4] = k->hinst;
    c[5] = k->icon; c[6] = k->cursor; c[7] = k->brush; c[8] = k->menuname; c[9] = name;
    if (ex) c[10] = k->icon;
    return k->atom;
}
A(u_GetClassInfoA)(u32 hi, const char *n, u32 *wc) { return get_class_info(hi, (u32)n, wc, 0, 0) != 0; }
A(u_GetClassInfoW)(u32 hi, const WCHAR *n, u32 *wc) { return get_class_info(hi, (u32)n, wc, 0, 1) != 0; }
A(u_GetClassInfoExA)(u32 hi, const char *n, u32 *wc) { return get_class_info(hi, (u32)n, wc, 1, 0); }
A(u_GetClassInfoExW)(u32 hi, const WCHAR *n, u32 *wc) { return get_class_info(hi, (u32)n, wc, 1, 1); }
A(u_GetClassNameA)(u32 h, char *b, int n) { win_t *w = WP(h); if (!w || !w->cls || n <= 0) return 0; wl_strncpy0(b, w->cls->name, (size_t)n); return wl_strlen(b); }
A(u_GetClassNameW)(u32 h, WCHAR *b, int n) { win_t *w = WP(h); if (!w || !w->cls || n <= 0) return 0; return (u32)wl_a2w(w->cls->name, -1, b, n) - 1; }
A(u_GetClassLongA)(u32 h, int i)
{
    win_t *w = WP(h);
    if (!w || !w->cls) return 0;
    switch (i) {
    case -10: return w->cls->brush; case -12: return w->cls->cursor; case -14: return w->cls->icon;
    case -16: return w->cls->hinst; case -24: return w->cls->proc; case -26: return w->cls->style;
    case -32: return w->cls->atom; case -34: return w->cls->icon; case -8: return w->cls->menuname;
    }
    return i >= 0 && i < 32 ? w->cls->extra[i / 4] : 0;
}
A(u_SetClassLongA)(u32 h, int i, u32 v)
{
    win_t *w = WP(h);
    if (!w || !w->cls) return 0;
    u32 o = u_GetClassLongA(h, i);
    switch (i) {
    case -10: w->cls->brush = v; break; case -12: w->cls->cursor = v; break; case -14: case -34: w->cls->icon = v; break;
    case -24: w->cls->proc = v; break; case -26: w->cls->style = v; break;
    default: if (i >= 0 && i < 32) w->cls->extra[i / 4] = v;
    }
    return o;
}

/* creation */
A(u_CreateWindowExA)(u32 ex, const char *cls, const char *name, u32 style, int x, int y, int w, int h, u32 parent, u32 menu, u32 hi, u32 param)
{
    user_init_once();
    return create_window(ex, (u32)cls, (u32)name, style, x, y, w, h, parent, menu, hi, param, 0);
}
A(u_CreateWindowExW)(u32 ex, const WCHAR *cls, const WCHAR *name, u32 style, int x, int y, int w, int h, u32 parent, u32 menu, u32 hi, u32 param)
{
    user_init_once();
    return create_window(ex, (u32)cls, (u32)name, style, x, y, w, h, parent, menu, hi, param, 1);
}
A(u_DestroyWindow)(u32 h) { win_t *w = WP(h); if (!w || h == desktop) return 0; destroy_window(w); return 1; }
u32 WINAPI u_ShowWindow(u32 h, int cmd)
{
    win_t *w = WP(h);
    if (!w) return 0;
    int was = (w->style & WS_VISIBLE) != 0;
    if (cmd == 0) {                                               /* SW_HIDE */
        if (!was) return 0;
        w->style &= ~WS_VISIBLE;
        wl_send(h, WM_SHOWWINDOW, 0, 0);
        if (!is_top(w)) { win_t *p = WP(w->parent); if (p) invalidate(p, 0, 1); }
        if (active == h) { active = 0; for (int i = nz - 1; i >= 0; i--) { win_t *t = WP(z[i]); if (t && t != w && (t->style & WS_VISIBLE)) { pending_activate = t->hwnd; break; } } }
        if (focus && (focus == h || top_of(WP(focus)) == w)) focus = 0;
        wl_ui_dirty();
        return 1;
    }
    if (is_top(w) && (cmd == 3)) {                                /* SW_MAXIMIZE */
        if (!(w->style & WS_MAXIMIZE)) { w->restore_x = w->x; w->restore_y = w->y; w->restore_w = w->w; w->restore_h = w->h; }
        w->style |= WS_MAXIMIZE;
        int b = border_of(w);
        set_pos(w, -b, -b, wl_W + 2 * b, wl_H + 2 * b, 1, 1);
    } else if (is_top(w) && (cmd == 9 || cmd == 1) && (w->style & WS_MAXIMIZE) && cmd == 9) {
        w->style &= ~WS_MAXIMIZE;
        set_pos(w, w->restore_x, w->restore_y, w->restore_w, w->restore_h, 1, 1);
    }
    if (!was) {
        w->style |= WS_VISIBLE;
        wl_send(h, WM_SHOWWINDOW, 1, 0);
        if (!WP(h)) return 0;
        if (w->need_size) {
            send_size(w);
            if (!WP(h)) return 0;
            int l, t; client_off(w, &l, &t); wl_send(h, WM_MOVE, 0, MKLONG(w->x + l, w->y + t));
            if (!WP(h)) return 0;
        }
        invalidate(w, 0, 1);
        if (!is_top(w)) { win_t *p = WP(w->parent); (void)p; }
    }
    if (is_top(w) && cmd != 4 && cmd != 8 && cmd != 7 && cmd != 2 && cmd != 6) activate(w);
    else if (is_top(w)) zlist_top(h);
    wl_ui_dirty();
    return (u32)was;
}
A(u_ShowWindowAsync)(u32 h, int c) { return u_ShowWindow(h, c); }
A(u_UpdateWindow)(u32 h)
{
    win_t *w = WP(h);
    if (!w) return 0;
    /* paint it and its children now */
    for (int guard = 0; guard < 64; guard++) {
        win_t *p = paint_candidate(h, 0);
        if (!p) p = paint_candidate(0, w);
        if (!p) break;
        wl_send(p->hwnd, WM_PAINT, 0, 0);
        if (p->need_paint) p->need_paint = 0;
    }
    return 1;
}
A(u_MoveWindow)(u32 h, int x, int y, int cx, int cy, u32 repaint) { win_t *w = WP(h); if (!w) return 0; (void)repaint; set_pos(w, x, y, cx, cy, 1, 1); return 1; }
A(u_SetWindowPos)(u32 h, u32 after, int x, int y, int cx, int cy, u32 flags)
{
    win_t *w = WP(h);
    if (!w) return 0;
    set_pos(w, x, y, cx, cy, !(flags & 2), !(flags & 1));
    if (flags & 0x40) u_ShowWindow(h, (flags & 0x10) ? 8 : 5);        /* SWP_SHOWWINDOW */
    if (flags & 0x80) u_ShowWindow(h, 0);                             /* SWP_HIDEWINDOW */
    if (!(flags & 4) && is_top(w)) {                                  /* z order */
        if (after == 1) { zlist_remove(h); for (int i = nz; i > 0; i--) z[i] = z[i - 1]; z[0] = h; nz++; }
        else if (after == 0 || after == 0xFFFFFFFF) zlist_top(h);
    }
    if (!(flags & 0x10) && is_top(w) && (w->style & WS_VISIBLE)) activate(w);
    if (flags & 0x20) invalidate(w, 0, 1);                            /* SWP_FRAMECHANGED */
    return 1;
}
A(u_BeginDeferWindowPos)(int n) { (void)n; return 1; }
A(u_DeferWindowPos)(u32 hdwp, u32 h, u32 after, int x, int y, int cx, int cy, u32 f) { u_SetWindowPos(h, after, x, y, cx, cy, f); return hdwp; }
A(u_EndDeferWindowPos)(u32 hdwp) { (void)hdwp; return 1; }
A(u_GetWindowRect)(u32 h, RECT *r)
{
    win_t *w = WP(h);
    if (!w) return 0;
    if (h == desktop) { r->left = r->top = 0; r->right = wl_W; r->bottom = wl_H; return 1; }
    int x = w->x, y = w->y;
    if (!is_top(w)) { win_t *p = WP(w->parent); int px, py; client_origin(p, &px, &py); x += px; y += py; }
    r->left = x; r->top = y; r->right = x + w->w; r->bottom = y + w->h;
    return 1;
}
A(u_GetClientRect)(u32 h, RECT *r)
{
    win_t *w = WP(h);
    if (!w) { if (!h) { r->left = r->top = 0; r->right = wl_W; r->bottom = wl_H; return 1; } return 0; }
    if (h == desktop) { r->left = r->top = 0; r->right = wl_W; r->bottom = wl_H; return 1; }
    int cw, ch; client_size(w, &cw, &ch);
    r->left = r->top = 0; r->right = cw; r->bottom = ch;
    return 1;
}
A(u_ClientToScreen)(u32 h, POINT *p) { win_t *w = WP(h); if (!w) return 0; if (h == desktop) return 1; int x, y; client_origin(w, &x, &y); p->x += x; p->y += y; return 1; }
A(u_ScreenToClient)(u32 h, POINT *p) { win_t *w = WP(h); if (!w) return 0; if (h == desktop) return 1; int x, y; client_origin(w, &x, &y); p->x -= x; p->y -= y; return 1; }
A(u_MapWindowPoints)(u32 from, u32 to, POINT *p, u32 n)
{
    int fx = 0, fy = 0, tx = 0, ty = 0;
    win_t *a = WP(from), *b = WP(to);
    if (a && from != desktop) client_origin(a, &fx, &fy);
    if (b && to != desktop) client_origin(b, &tx, &ty);
    for (u32 i = 0; i < n; i++) { p[i].x += fx - tx; p[i].y += fy - ty; }
    return MKLONG(fx - tx, fy - ty);
}
static void adjust(RECT *r, u32 style, int menu, u32 ex)
{
    win_t tmp; memset(&tmp, 0, sizeof tmp);
    tmp.style = style & ~WS_CHILD; tmp.exstyle = ex; tmp.hwnd = 1;
    if (!(style & (WS_POPUP | WS_CHILD))) tmp.style |= WS_CAPTION;
    if (style & WS_CHILD) { tmp.style = style; tmp.parent = 2; }
    int b = border_of(&tmp), cap = caption_of(&tmp);
    r->left -= b; r->right += b; r->top -= b + cap + (menu ? 20 : 0); r->bottom += b;
}
A(u_AdjustWindowRect)(RECT *r, u32 style, u32 menu) { adjust(r, style, (int)menu, 0); return 1; }
A(u_AdjustWindowRectEx)(RECT *r, u32 style, u32 menu, u32 ex) { adjust(r, style, (int)menu, ex); return 1; }
A(u_AdjustWindowRectExForDpi)(RECT *r, u32 style, u32 menu, u32 ex, u32 dpi) { (void)dpi; adjust(r, style, (int)menu, ex); return 1; }

static u32 get_long(u32 h, int i)
{
    win_t *w = WP(h);
    if (!w) { wl_set_error(1400); return 0; }
    switch (i) {
    case -4: return w->proc;
    case -6: return w->hinst;
    case -8: return w->parent ? w->parent : w->owner;
    case -12: return w->id;
    case -16: return w->style;
    case -20: return w->exstyle;
    case -21: return w->userdata;
    }
    if (w->is_dialog && i == 4) return w->dlgproc;
    if (i >= 0 && i + 4 <= w->cbextra) return *(u32 *)(w->extra + i);
    wl_set_error(1413);
    return 0;
}
static u32 set_long(u32 h, int i, u32 v)
{
    win_t *w = WP(h);
    if (!w) { wl_set_error(1400); return 0; }
    u32 o = get_long(h, i);
    switch (i) {
    case -4: w->proc = v; if (!proc_is_builtin(v)) { /* subclassed: the charset of the new proc is the caller's */ } return o;
    case -6: w->hinst = v; return o;
    case -8: if (is_top(w)) w->owner = v; return o;
    case -12: w->id = v; return o;
    case -16: w->style = v; invalidate(w, 0, 1); ensure_buf(top_of(w)); return o;
    case -20: w->exstyle = v; return o;
    case -21: w->userdata = v; return o;
    }
    if (w->is_dialog && i == 4) { w->dlgproc = v; return o; }
    if (i >= 0 && i + 4 <= w->cbextra) { *(u32 *)(w->extra + i) = v; return o; }
    wl_set_error(1413);
    return 0;
}
A(u_GetWindowLongA)(u32 h, int i) { return get_long(h, i); }
A(u_SetWindowLongW)(u32 h, int i, u32 v)
{
    win_t *w = WP(h);
    u32 r = set_long(h, i, v);
    if (w && i == -4 && !proc_is_builtin(v)) w->unicode = 1;
    return r;
}
A(u_SetWindowLongA)(u32 h, int i, u32 v)
{
    win_t *w = WP(h);
    u32 r = set_long(h, i, v);
    if (w && i == -4 && !proc_is_builtin(v)) w->unicode = 0;
    return r;
}
A(u_GetWindowWord)(u32 h, int i) { return get_long(h, i) & 0xFFFF; }
A(u_SetWindowWord)(u32 h, int i, u32 v) { win_t *w = WP(h); if (!w || i < 0 || i + 2 > w->cbextra) return 0; u16 o = *(u16 *)(w->extra + i); *(u16 *)(w->extra + i) = (u16)v; return o; }

A(u_SetWindowTextA)(u32 h, const char *t) { return send_x(h, WM_SETTEXT, 0, (LPARAM)t, 0) != 0 || 1; }
A(u_SetWindowTextW)(u32 h, const WCHAR *t) { return send_x(h, WM_SETTEXT, 0, (LPARAM)t, 1) != 0 || 1; }
A(u_GetWindowTextA)(u32 h, char *b, int n) { if (n <= 0) return 0; b[0] = 0; return (u32)send_x(h, WM_GETTEXT, (WPARAM)n, (LPARAM)b, 0); }
A(u_GetWindowTextW)(u32 h, WCHAR *b, int n) { if (n <= 0) return 0; b[0] = 0; return (u32)send_x(h, WM_GETTEXT, (WPARAM)n, (LPARAM)b, 1); }
A(u_GetWindowTextLengthA)(u32 h) { return (u32)send_x(h, WM_GETTEXTLENGTH, 0, 0, 0); }
A(u_InternalGetWindowText)(u32 h, WCHAR *b, int n) { win_t *w = WP(h); if (!w || n <= 0) return 0; return (u32)wl_a2w(w->text ? w->text : "", -1, b, n) - 1; }

A(u_GetParent)(u32 h) { win_t *w = WP(h); if (!w) return 0; return is_top(w) ? w->owner : w->parent; }
A(u_SetParent)(u32 h, u32 p)
{
    win_t *w = WP(h);
    if (!w) return 0;
    u32 o = w->parent;
    if (p && p != desktop && WP(p)) { if (is_top(w)) zlist_remove(h); w->parent = p; w->style |= WS_CHILD; w->style &= ~WS_POPUP; }
    else { if (!is_top(w)) { w->parent = 0; w->style &= ~WS_CHILD; zlist_top(h); } }
    ensure_buf(top_of(w));
    invalidate(w, 0, 1);
    return o ? o : desktop;
}
A(u_GetAncestor)(u32 h, u32 flags)
{
    win_t *w = WP(h);
    if (!w) return 0;
    if (flags == 1) return is_top(w) ? desktop : w->parent;
    win_t *t = top_of(w);
    if (flags == 3) while (t && t->owner && WP(t->owner)) t = WP(t->owner);
    return t ? t->hwnd : 0;
}
A(u_GetDesktopWindow)(void) { user_init_once(); return desktop; }
A(u_GetWindow)(u32 h, u32 cmd)
{
    win_t *w = WP(h);
    if (!w) return 0;
    if (cmd == 5) {                                                       /* GW_CHILD */
        win_t *best = 0;
        for (int i = 0; i < NWIN; i++) if (W[i].used && W[i].parent == h && !is_top(&W[i]) && (!best || W[i].seq < best->seq)) best = &W[i];
        return best ? best->hwnd : 0;
    }
    if (cmd == 4) return w->owner;                                        /* GW_OWNER */
    if (cmd == 2 || cmd == 3) {                                           /* GW_HWNDNEXT / PREV */
        win_t *best = 0;
        for (int i = 0; i < NWIN; i++) {
            win_t *c = &W[i];
            if (!c->used || c == w || c->parent != w->parent || is_top(c) != is_top(w) || c->hwnd == desktop) continue;
            if (cmd == 2 ? (c->seq > w->seq && (!best || c->seq < best->seq)) : (c->seq < w->seq && (!best || c->seq > best->seq))) best = c;
        }
        return best ? best->hwnd : 0;
    }
    if (cmd == 0 || cmd == 1) {
        win_t *best = 0;
        for (int i = 0; i < NWIN; i++) {
            win_t *c = &W[i];
            if (!c->used || c->parent != w->parent || is_top(c) != is_top(w) || c->hwnd == desktop) continue;
            if (!best || (cmd == 0 ? c->seq < best->seq : c->seq > best->seq)) best = c;
        }
        return best ? best->hwnd : 0;
    }
    return 0;
}
A(u_GetTopWindow)(u32 h) { if (!h || h == desktop) return nz ? z[nz - 1] : 0; return u_GetWindow(h, 5); }
A(u_IsWindow)(u32 h) { return WP(h) != 0; }
A(u_IsWindowVisible)(u32 h) { win_t *w = WP(h); return w && is_visible(w); }
A(u_IsWindowEnabled)(u32 h) { win_t *w = WP(h); return w && !(w->style & WS_DISABLED); }
A(u_IsWindowUnicode)(u32 h) { win_t *w = WP(h); return w && w->unicode; }
A(u_IsChild)(u32 p, u32 h) { for (win_t *w = WP(h); w && !is_top(w); w = WP(w->parent)) if (w->parent == p) return 1; return 0; }
A(u_IsIconic)(u32 h) { (void)h; return 0; }
A(u_IsZoomed)(u32 h) { win_t *w = WP(h); return w && (w->style & WS_MAXIMIZE); }
A(u_EnableWindow)(u32 h, u32 en)
{
    win_t *w = WP(h);
    if (!w) return 0;
    int was_dis = (w->style & WS_DISABLED) != 0;
    if (en) w->style &= ~WS_DISABLED; else w->style |= WS_DISABLED;
    if (was_dis == !en) return (u32)was_dis;
    wl_send(h, WM_ENABLE, en, 0);
    if (!en && focus == h) focus = 0;
    invalidate(w, 0, 1);
    return (u32)was_dis;
}
A(u_GetForegroundWindow)(void) { return active; }
A(u_GetActiveWindow)(void) { return active; }
A(u_SetForegroundWindow)(u32 h) { win_t *w = WP(h); if (!w) return 0; activate(w); return 1; }
A(u_SetActiveWindow)(u32 h) { u32 o = active; win_t *w = WP(h); if (w) activate(w); return o; }
A(u_BringWindowToTop)(u32 h) { win_t *w = WP(h); if (!w) return 0; if (is_top(w)) zlist_top(h); return 1; }
A(u_SetFocus)(u32 h) { u32 o = focus; win_t *w = WP(h); if (h && !w) return 0; if (w) { win_t *t = top_of(w); if (t && t->hwnd != active) activate(t); } set_focus(h); return o; }
A(u_GetFocus)(void) { return focus; }
A(u_SetCapture)(u32 h) { u32 o = capture; capture = h; return o; }
A(u_ReleaseCapture)(void) { capture = 0; return 1; }
A(u_GetCapture)(void) { return capture; }
A(u_GetDlgItem)(u32 d, int id) { win_t *w = WP(d); win_t *c = w ? dlg_item(w, id) : 0; return c ? c->hwnd : 0; }
A(u_GetDlgCtrlID)(u32 h) { win_t *w = WP(h); return w ? w->id : 0; }
A(u_SetDlgItemTextA)(u32 d, int id, const char *t) { return u_SetWindowTextA(u_GetDlgItem(d, id), t); }
A(u_SetDlgItemTextW)(u32 d, int id, const WCHAR *t) { return u_SetWindowTextW(u_GetDlgItem(d, id), t); }
A(u_GetDlgItemTextA)(u32 d, int id, char *b, int n) { u32 h = u_GetDlgItem(d, id); if (!h) { if (n > 0) b[0] = 0; return 0; } return u_GetWindowTextA(h, b, n); }
A(u_GetDlgItemTextW)(u32 d, int id, WCHAR *b, int n) { u32 h = u_GetDlgItem(d, id); if (!h) { if (n > 0) b[0] = 0; return 0; } return u_GetWindowTextW(h, b, n); }
A(u_SetDlgItemInt)(u32 d, int id, u32 v, u32 sgn) { char b[16]; wl_snprintf(b, 16, sgn ? "%d" : "%u", v); return u_SetDlgItemTextA(d, id, b); }
A(u_GetDlgItemInt)(u32 d, int id, u32 *ok, u32 sgn)
{
    char b[32]; u_GetDlgItemTextA(d, id, b, 32);
    char *e; long v = sgn ? wl_strtol(b, &e, 10) : (long)wl_strtoul(b, &e, 10);
    int good = e != b;
    while (good && *e == ' ') e++;
    if (*e) good = 0;
    if (ok) *ok = (u32)good;
    return good ? (u32)v : 0;
}
A(u_CheckDlgButton)(u32 d, int id, u32 c) { wl_send(u_GetDlgItem(d, id), 0xF1, c, 0); return 1; }
A(u_IsDlgButtonChecked)(u32 d, int id) { return (u32)wl_send(u_GetDlgItem(d, id), 0xF0, 0, 0); }
A(u_CheckRadioButton)(u32 d, int first, int last, int id) { for (int i = first; i <= last; i++) wl_send(u_GetDlgItem(d, i), 0xF1, i == id, 0); return 1; }
A(u_SendDlgItemMessageA)(u32 d, int id, UINT m, WPARAM wp, LPARAM lp) { return (u32)send_x(u_GetDlgItem(d, id), m, wp, lp, 0); }
A(u_SendDlgItemMessageW)(u32 d, int id, UINT m, WPARAM wp, LPARAM lp) { return (u32)send_x(u_GetDlgItem(d, id), m, wp, lp, 1); }
A(u_GetNextDlgTabItem)(u32 d, u32 c, u32 prev)
{
    win_t *w = WP(d); if (!w) return 0;
    win_t *l[64]; int n = tabstop_list(w, l, 64);
    if (!n) return 0;
    int cur = -1;
    for (int i = 0; i < n; i++) if (l[i]->hwnd == c) cur = i;
    return l[cur < 0 ? 0 : (cur + (prev ? n - 1 : 1)) % n]->hwnd;
}
A(u_GetNextDlgGroupItem)(u32 d, u32 c, u32 prev) { return u_GetNextDlgTabItem(d, c, prev); }
A(u_MapDialogRect)(u32 d, RECT *r) { (void)d; r->left = DLG_SX(r->left); r->right = DLG_SX(r->right); r->top = DLG_SY(r->top); r->bottom = DLG_SY(r->bottom); return 1; }
A(u_GetDialogBaseUnits)(void) { return MKLONG(8, 14); }
A(u_EndDialog)(u32 h, u32 r)
{
    win_t *w = WP(h);
    if (!w) return 0;
    w->dlg_ended = 1; w->dlg_result = r;
    if (!w->dlg_modal) { w->style &= ~WS_VISIBLE; wl_ui_dirty(); }
    return 1;
}
typedef BOOL (WINAPI *enum_fn)(u32, u32);
A(u_EnumWindows)(u32 fn, u32 lp)
{
    u32 l[NWIN]; int n = 0;
    for (int i = nz - 1; i >= 0; i--) l[n++] = z[i];
    for (int i = 0; i < n; i++) if (WP(l[i]) && !((enum_fn)fn)(l[i], lp)) break;
    return 1;
}
A(u_EnumChildWindows)(u32 p, u32 fn, u32 lp)
{
    u32 l[NWIN]; int n = 0;
    for (int i = 0; i < NWIN; i++) if (W[i].used && !is_top(&W[i]) && u_IsChild(p, W[i].hwnd)) l[n++] = W[i].hwnd;
    for (int i = 0; i < n; i++) if (WP(l[i]) && !((enum_fn)fn)(l[i], lp)) break;
    return 1;
}
A(u_EnumThreadWindows)(u32 tid, u32 fn, u32 lp) { (void)tid; return u_EnumWindows(fn, lp); }
static u32 find_window(const char *cls, const char *title)
{
    for (int i = nz - 1; i >= 0; i--) {
        win_t *w = WP(z[i]);
        if (!w) continue;
        if (cls && (u32)cls >= 0x10000 && wl_stricmp(w->cls->name, cls)) continue;
        if (cls && (u32)cls < 0x10000 && w->cls->atom != (u32)cls) continue;
        if (title && wl_strcmp(w->text ? w->text : "", title)) continue;
        return w->hwnd;
    }
    return 0;
}
A(u_FindWindowA)(const char *c, const char *t) { return find_window(c, t); }
A(u_FindWindowW)(const WCHAR *c, const WCHAR *t)
{
    char *a = (u32)c >= 0x10000 ? wl_w2a_dup(c) : (char *)c, *b = t ? wl_w2a_dup(t) : 0;
    u32 r = find_window(a, b);
    if ((u32)c >= 0x10000) wl_free(a);
    wl_free(b);
    return r;
}
A(u_FindWindowExA)(u32 p, u32 after, const char *c, const char *t) { (void)after; if (p) return 0; return find_window(c, t); }
static win_t *hit_child(win_t *w, int sx, int sy)
{
    /* deepest visible child of w at screen point */
    win_t *tb_fallback = 0;
    for (;;) {
        win_t *best = 0;
        for (int i = 0; i < NWIN; i++) {
            win_t *c = &W[i];
            if (!c->used || c->parent != w->hwnd || is_top(c) || !(c->style & WS_VISIBLE)) continue;
            int px, py; client_origin(w, &px, &py);
            int x = sx - px - c->x, y = sy - py - c->y;
            if (x >= 0 && y >= 0 && x < c->w && y < c->h) {
                /* group boxes and transparent statics don't take clicks */
                if (!wl_stricmp(c->cls->name, "BUTTON") && (c->style & 0xF) == 7) continue;
                /* empty toolbar area under which another control sits (an
                 * autosized toolbar over its address box): the control wins */
                if (!wl_stricmp(c->cls->name, "ToolbarWindow32")) {
                    POINT pt = { x, y };
                    if ((int)toolbar_proc(c->hwnd, 0x445, 0, (LPARAM)&pt) < 0) { if (!tb_fallback || c->seq < tb_fallback->seq) tb_fallback = c; continue; }
                }
                /* Windows z-order: the child created first is on top (GetWindow agrees) */
                if (!best || c->seq < best->seq) best = c;
            }
        }
        if (!best) best = tb_fallback;
        tb_fallback = 0;
        if (!best) return w;
        w = best;
    }
}
static win_t *top_at(int x, int y)
{
    for (int i = nz - 1; i >= 0; i--) {
        win_t *w = WP(z[i]);
        if (!w || !(w->style & WS_VISIBLE)) continue;
        if (x >= w->x && y >= w->y && x < w->x + w->w && y < w->y + w->h) return w;
    }
    return 0;
}
A(u_WindowFromPoint)(s32 x, s32 y) { win_t *t = top_at(x, y); return t ? hit_child(t, x, y)->hwnd : 0; }
A(u_ChildWindowFromPoint)(u32 p, s32 x, s32 y)
{
    win_t *w = WP(p), *best = 0;
    if (!w) return 0;
    int sx, sy; client_origin(w, &sx, &sy);
    for (int i = 0; i < NWIN; i++) {
        win_t *c = &W[i];
        if (c->used && c->parent == p && !is_top(c) && x >= c->x && y >= c->y && x < c->x + c->w && y < c->y + c->h && (!best || c->seq < best->seq)) best = c;
    }
    (void)sx; (void)sy;
    return best ? best->hwnd : p;
}
A(u_ChildWindowFromPointEx)(u32 p, s32 x, s32 y, u32 f) { (void)f; return u_ChildWindowFromPoint(p, x, y); }
A(u_GetWindowThreadProcessId)(u32 h, u32 *pid)
{
    win_t *w = WP(h);
    if (!w) { wl_set_error(1400); return 0; }
    if (pid) *pid = wl_pid;                        /* = GetCurrentProcessId */
    return w->tid ? w->tid : (wl_cur ? wl_cur->id : 1);
}
A(u_SetPropA)(u32 h, const char *n, u32 v)
{
    win_t *w = WP(h);
    if (!w) return 0;
    char key[20]; if ((u32)n < 0x10000) wl_snprintf(key, 20, "#%u", (u32)n); else wl_strncpy0(key, n, 20);
    for (int i = 0; i < 4; i++) if (w->props[i].name[0] && !wl_stricmp(w->props[i].name, key)) { w->props[i].val = v; return 1; }
    for (int i = 0; i < 4; i++) if (!w->props[i].name[0]) { wl_strcpy(w->props[i].name, key); w->props[i].val = v; return 1; }
    return 0;
}
static u32 prop(u32 h, const char *n, int rm)
{
    win_t *w = WP(h);
    if (!w) return 0;
    char key[20]; if ((u32)n < 0x10000) wl_snprintf(key, 20, "#%u", (u32)n); else wl_strncpy0(key, n, 20);
    for (int i = 0; i < 4; i++) if (w->props[i].name[0] && !wl_stricmp(w->props[i].name, key)) { u32 v = w->props[i].val; if (rm) w->props[i].name[0] = 0; return v; }
    return 0;
}
A(u_GetPropA)(u32 h, const char *n) { return prop(h, n, 0); }
A(u_RemovePropA)(u32 h, const char *n) { return prop(h, n, 1); }
A(u_SetPropW)(u32 h, const WCHAR *n, u32 v) { if ((u32)n < 0x10000) return u_SetPropA(h, (const char *)n, v); char *a = wl_w2a_dup(n); u32 r = u_SetPropA(h, a, v); wl_free(a); return r; }
A(u_GetPropW)(u32 h, const WCHAR *n) { if ((u32)n < 0x10000) return prop(h, (const char *)n, 0); char *a = wl_w2a_dup(n); u32 r = prop(h, a, 0); wl_free(a); return r; }
A(u_RemovePropW)(u32 h, const WCHAR *n) { if ((u32)n < 0x10000) return prop(h, (const char *)n, 1); char *a = wl_w2a_dup(n); u32 r = prop(h, a, 1); wl_free(a); return r; }
A(u_GetWindowPlacement)(u32 h, u32 *wp)
{
    win_t *w = WP(h);
    if (!w) return 0;
    wp[0] = 44; wp[1] = 0; wp[2] = (w->style & WS_MAXIMIZE) ? 3 : (w->style & WS_VISIBLE) ? 1 : 0;
    wp[3] = wp[4] = (u32)-1; wp[5] = wp[6] = (u32)-1;
    RECT r; u_GetWindowRect(h, &r);
    if (!is_top(w)) { r.left = w->x; r.top = w->y; r.right = w->x + w->w; r.bottom = w->y + w->h; }   /* children: parent client coordinates */
    if (w->style & WS_MAXIMIZE) { r.left = w->restore_x; r.top = w->restore_y; r.right = r.left + w->restore_w; r.bottom = r.top + w->restore_h; }
    memcpy(&wp[7], &r, sizeof r);
    return 1;
}
A(u_SetWindowPlacement)(u32 h, const u32 *wp)
{
    win_t *w = WP(h);
    if (!w) return 0;
    const RECT *r = (const RECT *)&wp[7];
    set_pos(w, r->left, r->top, r->right - r->left, r->bottom - r->top, 1, 1);
    u_ShowWindow(h, (int)wp[2]);
    return 1;
}
A(u_GetWindowInfo)(u32 h, u32 *wi)
{
    win_t *w = WP(h);
    if (!w) return 0;
    RECT r; u_GetWindowRect(h, &r); memcpy(&wi[1], &r, 16);
    int x, y; client_origin(w, &x, &y); int cw, ch; client_size(w, &cw, &ch);
    RECT c = { x, y, x + cw, y + ch }; memcpy(&wi[5], &c, 16);
    wi[9] = w->style; wi[10] = w->exstyle; wi[11] = active == h; wi[12] = wi[13] = (u32)border_of(w);
    return 1;
}
A(u_FlashWindow)(u32 h, u32 b) { (void)h; (void)b; return 0; }
A(u_GetLastActivePopup)(u32 h) { return h; }

/* messages */
A(u_PostMessageA)(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    if (h == 0xFFFF) { for (int i = 0; i < nz; i++) post(z[i], m, wp, lp); return 1; }
    if (h && !WP(h)) { wl_set_error(1400); return 0; }
    post(h, m, wp, lp);
    return 1;
}
A(u_PostThreadMessageA)(u32 tid, UINT m, WPARAM wp, LPARAM lp) { (void)tid; if (m == WM_QUIT) { quit_posted = 1; quit_code = wp; return 1; } post(0, m, wp, lp); return 1; }
A(u_SendMessageA)(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    if (h == 0xFFFF) { for (int i = 0; i < nz; i++) send_x(z[i], m, wp, lp, 0); return 0; }
    return (u32)send_x(h, m, wp, lp, 0);
}
A(u_SendMessageW)(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    if (h == 0xFFFF) { for (int i = 0; i < nz; i++) send_x(z[i], m, wp, lp, 1); return 0; }
    return (u32)send_x(h, m, wp, lp, 1);
}
A(u_SendMessageTimeoutA)(u32 h, UINT m, WPARAM wp, LPARAM lp, u32 f, u32 t, u32 *r) { (void)f; (void)t; u32 v = u_SendMessageA(h, m, wp, lp); if (r) *r = v; return 1; }
A(u_SendMessageTimeoutW)(u32 h, UINT m, WPARAM wp, LPARAM lp, u32 f, u32 t, u32 *r) { (void)f; (void)t; u32 v = u_SendMessageW(h, m, wp, lp); if (r) *r = v; return 1; }
A(u_SendNotifyMessageA)(u32 h, UINT m, WPARAM wp, LPARAM lp) { u_SendMessageA(h, m, wp, lp); return 1; }
A(u_PostQuitMessage)(int code) { quit_posted = 1; quit_code = (u32)code; return 0; }
A(u_GetMessageA)(MSG *m, u32 h, u32 a, u32 b)
{
    user_init_once();
    /* a window that always has a message (a fast timer and slow painting)
     * must still let the program's other threads run */
    wl_yield();
    for (;;) {
        if (get_msg(m, h, a, b, 1)) return m->message != WM_QUIT;
        if (h && h != 0xFFFFFFFF && !WP(h)) { wl_set_error(1400); return (u32)-1; }
        wl_sleep(2);
    }
}
A(u_PeekMessageA)(MSG *m, u32 h, u32 a, u32 b, u32 rm)
{
    user_init_once();
    wl_yield();
    if (get_msg(m, h, a, b, rm)) return 1;
    /* a program polling in a loop: give PicoOS a moment now and then */
    static u32 polls; static u32 last;
    u32 now = wl_now();
    if (now != last) { last = now; polls = 0; }
    if (++polls > 200) { polls = 0; api->sleep(1); }
    return 0;
}
A(u_WaitMessage)(void) { MSG m; while (!get_msg(&m, 0, 0, 0, 0)) wl_sleep(2); return 1; }
A(u_MsgWaitForMultipleObjects)(u32 n, const u32 *h, u32 all, u32 ms, u32 mask)
{
    (void)mask;
    u32 end = wl_now() + ms;
    for (;;) {
        for (u32 i = 0; i < n; i++) if (wl_wait(h[i], 0) == 0) { if (!all) return i; }
        MSG m;
        if (get_msg(&m, 0, 0, 0, 0)) return n;
        if (ms != 0xFFFFFFFF && (s32)(wl_now() - end) >= 0) return 0x102;
        wl_sleep(2);
    }
}
A(u_MsgWaitForMultipleObjectsEx)(u32 n, const u32 *h, u32 ms, u32 mask, u32 f) { return u_MsgWaitForMultipleObjects(n, h, f & 1, ms, mask); }
u32 WINAPI u_TranslateMessage(MSG *m)
{
    /* characters already come as WM_CHAR from the keyboard layer */
    return m && (m->message == WM_KEYDOWN || m->message == WM_SYSKEYDOWN);
}
static LRESULT dispatch(MSG *m, int wide)
{
    if (m->message == WM_TIMER && m->lParam) return raw_call(m->lParam, m->hwnd, WM_TIMER, m->wParam, wl_now());
    win_t *w = WP(m->hwnd);
    if (!w) return 0;
    if (m->message == WM_PAINT) {
        /* the paint is handed to the window: it is valid unless it invalidates again */
        RECT r = w->upd;
        int cw, ch; client_size(w, &cw, &ch);
        if (!w->need_paint) r = (RECT){ 0, 0, cw, ch };
        w->prc = r;
        LRESULT res = call_translated(w->proc, proc_wide(w, w->proc), wide, m->hwnd, m->message, m->wParam, m->lParam);
        return res;
    }
    return call_translated(w->proc, proc_wide(w, w->proc), wide, m->hwnd, m->message, m->wParam, m->lParam);
}
u32 WINAPI u_DispatchMessageA(MSG *m) { return (u32)dispatch(m, 0); }
A(u_DispatchMessageW)(MSG *m)
{
    return (u32)dispatch(m, 1);
}
A(u_DefWindowProcA)(u32 h, UINT m, WPARAM wp, LPARAM lp) { return (u32)def_proc(WP(h), m, wp, lp, 0); }
A(u_DefWindowProcW)(u32 h, UINT m, WPARAM wp, LPARAM lp) { return (u32)def_proc(WP(h), m, wp, lp, 1); }
A(u_DefDlgProcA)(u32 h, UINT m, WPARAM wp, LPARAM lp)
{
    win_t *w = WP(h);
    if (!w) return 0;
    /* a window class whose WndProc is DefDlgProc (PuTTY's config box) must
     * still reach its DLGPROC; only a DLGPROC that itself calls DefDlgProc
     * for the message it is handling skips it (no endless recursion) */
    if (dlg_busy_h == h && dlg_busy_m == m) {
        u32 save = w->dlgproc; w->dlgproc = 0;
        LRESULT r = dialog_proc(h, m, wp, lp);
        if (WP(h)) w->dlgproc = save;
        return (u32)r;
    }
    return (u32)dialog_proc(h, m, wp, lp);
}
/* a Unicode program hands DefDlgProcW wide text: convert it to the ANSI
 * that dialog_proc works with */
A(u_DefDlgProcW)(u32 h, UINT m, WPARAM wp, LPARAM lp) { return (u32)call_translated((u32)u_DefDlgProcA, 0, 1, h, m, wp, lp); }
A(u_CallWindowProcA)(u32 proc, u32 h, UINT m, WPARAM wp, LPARAM lp) { win_t *w = WP(h); return (u32)call_translated(proc, proc_is_builtin(proc) ? 0 : 0, 0, h, m, wp, lp); (void)w; }
A(u_CallWindowProcW)(u32 proc, u32 h, UINT m, WPARAM wp, LPARAM lp) { return (u32)call_translated(proc, proc_is_builtin(proc) ? 0 : 1, 1, h, m, wp, lp); }
A(u_GetMessageTime)(void) { return last_msg_time; }
A(u_GetMessagePos)(void) { return MKLONG(last_msg_pt.x, last_msg_pt.y); }
A(u_GetMessageExtraInfo)(void) { return 0; }
A(u_GetQueueStatus)(u32 f) { (void)f; return qh != qt ? 0x00FF00FF : 0; }
A(u_GetInputState)(void) { return qh != qt; }
A(u_InSendMessage)(void) { return 0; }
A(u_ReplyMessage)(u32 r) { (void)r; return 0; }
A(u_IsDialogMessageA)(u32 d, MSG *m) { return (u32)is_dialog_message(WP(d), m); }
static char regmsg[32][48]; static int nregmsg;
A(u_RegisterWindowMessageA)(const char *n)
{
    for (int i = 0; i < nregmsg; i++) if (!wl_stricmp(regmsg[i], n)) return 0xC100 + (u32)i;
    if (nregmsg < 32) { wl_strncpy0(regmsg[nregmsg], n, 48); return 0xC100 + (u32)nregmsg++; }
    return 0xC0FF;
}
A(u_RegisterWindowMessageW)(const WCHAR *n) { char *a = wl_w2a_dup(n); u32 r = u_RegisterWindowMessageA(a); wl_free(a); return r; }
A(u_SetWindowsHookExA)(int id, u32 fn, u32 hm, u32 tid) { (void)id; (void)fn; (void)hm; (void)tid; return 0x5A5A; }
A(u_UnhookWindowsHookEx)(u32 h) { (void)h; return 1; }
A(u_CallNextHookEx)(u32 h, int c, WPARAM wp, LPARAM lp) { (void)h; (void)c; (void)wp; (void)lp; return 0; }

/* timers */
A(u_SetTimer)(u32 h, u32 id, u32 ms, u32 proc);
/* SetCoalescableTimer has a fifth argument (the tolerance) */
A(u_SetCoalescableTimer)(u32 h, u32 id, u32 ms, u32 proc, u32 tol) { (void)tol; return u_SetTimer(h, id, ms, proc); }
A(u_SetTimer)(u32 h, u32 id, u32 ms, u32 proc)
{
    if (ms < 10) ms = 10;
    for (int i = 0; i < 64; i++) if (timers[i].used && timers[i].hwnd == h && h && timers[i].id == id) { timers[i].interval = ms; timers[i].next = wl_now() + ms; timers[i].proc = proc; return id; }
    for (int i = 0; i < 64; i++) if (!timers[i].used) {
        timer_t *t = &timers[i];
        t->used = 1; t->hwnd = h; t->id = h ? id : 0x7000 + (u32)i; t->interval = ms; t->next = wl_now() + ms; t->proc = proc;
        return t->id;
    }
    return 0;
}
A(u_KillTimer)(u32 h, u32 id)
{
    for (int i = 0; i < 64; i++) if (timers[i].used && timers[i].hwnd == h && timers[i].id == id) {
        timers[i].used = 0;
        for (int j = qt; j != qh; j = (j + 1) & 255) if (q[j].msg == WM_TIMER && q[j].hwnd == h && q[j].wp == id) q[j].msg = 0;
        return 1;
    }
    return 0;
}
int wl_user_tick(void) { return 0; }

/* painting */
A(u_BeginPaint)(u32 h, u32 *ps)
{
    win_t *w = WP(h);
    if (!w) return 0;
    begin_paint_struct(w, ps, 0);
    if (caret.hwnd == h) caret.shown = caret.shown;
    return ps[0];
}
/* WS_CLIPSIBLINGS: a child must not paint over siblings above it.  The DCs
 * clip to one rectangle only, so instead the siblings it overlapped paint again
 * afterwards (Notepad++ blits its whole tab control over the editor) */
static void repaint_siblings_above(win_t *w)
{
    if (!w || is_top(w) || !(w->style & 0x04000000)) return;
    for (int i = 0; i < NWIN; i++) {
        win_t *c = &W[i];
        if (!c->used || c == w || c->parent != w->parent || is_top(c) || !(c->style & WS_VISIBLE)) continue;
        if (c->seq >= w->seq) continue;                     /* the first-created child is on top */
        if (c->x >= w->x + w->w || c->x + c->w <= w->x || c->y >= w->y + w->h || c->y + c->h <= w->y) continue;
        if (!c->need_paint) invalidate(c, 0, 1);
    }
}
A(u_EndPaint)(u32 h, const u32 *ps) { wl_dc_release(ps[0]); repaint_siblings_above(WP(h)); wl_ui_dirty(); return 1; }
A(u_InvalidateRect)(u32 h, const RECT *r, u32 erase)
{
    if (!h) { for (int i = 0; i < nz; i++) invalidate(WP(z[i]), 0, (int)erase); return 1; }
    win_t *w = WP(h);
    if (!w) return 0;
    invalidate(w, r, (int)erase);
    return 1;
}
A(u_InvalidateRgn)(u32 h, u32 rgn, u32 erase) { (void)rgn; return u_InvalidateRect(h, 0, erase); }
A(u_ValidateRect)(u32 h, const RECT *r) { (void)r; win_t *w = WP(h); if (w) w->need_paint = 0; return 1; }
A(u_ValidateRgn)(u32 h, u32 r) { (void)r; return u_ValidateRect(h, 0); }
A(u_GetUpdateRect)(u32 h, RECT *r, u32 erase)
{
    (void)erase;
    win_t *w = WP(h);
    if (!w) return 0;
    if (r) { if (w->need_paint) *r = w->upd; else memset(r, 0, sizeof *r); }
    return (u32)w->need_paint;
}
A(u_GetUpdateRgn)(u32 h, u32 rgn, u32 erase)
{
    (void)erase;
    win_t *w = WP(h);
    /* the region must hold the update area: Scintilla tests every line
     * against it with RectInRegion and skips the ones outside */
    typedef u32 (WINAPI *srr_t)(u32, int, int, int, int);
    srr_t srr = (srr_t)wl_builtin("gdi32.dll", "SetRectRgn");
    if (!w || !w->need_paint) { if (srr && rgn) srr(rgn, 0, 0, 0, 0); return 1; }   /* NULLREGION */
    if (srr && rgn) srr(rgn, w->upd.left, w->upd.top, w->upd.right, w->upd.bottom);
    return 2;                                                                    /* SIMPLEREGION */
}
A(u_RedrawWindow)(u32 h, const RECT *r, u32 rgn, u32 flags)
{
    (void)rgn;
    if (!h) h = 0;
    win_t *w = WP(h);
    if (flags & 1) { if (w) invalidate(w, r, (flags & 4) != 0); else u_InvalidateRect(0, 0, 1); }   /* RDW_INVALIDATE */
    if (flags & 0x100 && w) u_UpdateWindow(h);                                                     /* RDW_UPDATENOW */
    if ((flags & 0x400) && w && is_top(w)) wl_ui_dirty();                                           /* RDW_FRAME */
    return 1;
}
A(u_LockWindowUpdate)(u32 h) { (void)h; return 1; }
A(u_GetDC)(u32 h) { user_init_once(); return wl_get_dc_for(h == desktop ? 0 : h, 0); }
A(u_GetDCEx)(u32 h, u32 rgn, u32 f) { (void)rgn; return wl_get_dc_for(h == desktop ? 0 : h, (f & 1) != 0); }
A(u_GetWindowDC)(u32 h) { return wl_get_dc_for(h == desktop ? 0 : h, 1); }
A(u_ReleaseDC)(u32 h, u32 dc) { (void)h; wl_dc_release(dc); wl_ui_dirty(); return 1; }
A(u_WindowFromDC)(u32 dc) { (void)dc; return active; }
A(u_GetSysColor)(int i) { return PX2CR(wl_syscolor(i)); }
A(u_GetSysColorBrush)(int i) { return (u32)(i + 1); }
A(u_SetSysColors)(int n, const int *e, const u32 *c) { (void)n; (void)e; (void)c; return 1; }
A(u_FillRect)(u32 hdc, const RECT *r, u32 br)
{
    wl_surf_t s; int ox, oy; RECT c;
    if (!wl_gdi_surface_of_dc(hdc, &s, &ox, &oy, &c)) return 0;
    int hollow; u32 px = wl_brush_px(br, &hollow);
    if (hollow) return 1;
    wl_fill(&s, &c, r->left + ox, r->top + oy, r->right - r->left, r->bottom - r->top, px);
    wl_ui_dirty();
    return 1;
}
A(u_FrameRect)(u32 hdc, const RECT *r, u32 br)
{
    wl_surf_t s; int ox, oy; RECT c;
    if (!wl_gdi_surface_of_dc(hdc, &s, &ox, &oy, &c)) return 0;
    int hollow; u32 px = wl_brush_px(br, &hollow);
    if (hollow) return 1;
    int x = r->left + ox, y = r->top + oy, w = r->right - r->left, h = r->bottom - r->top;
    wl_fill(&s, &c, x, y, w, 1, px); wl_fill(&s, &c, x, y + h - 1, w, 1, px);
    wl_fill(&s, &c, x, y, 1, h, px); wl_fill(&s, &c, x + w - 1, y, 1, h, px);
    wl_ui_dirty();
    return 1;
}
A(u_InvertRect)(u32 hdc, const RECT *r)
{
    wl_surf_t s; int ox, oy; RECT c;
    if (!wl_gdi_surface_of_dc(hdc, &s, &ox, &oy, &c)) return 0;
    for (int y = r->top + oy; y < r->bottom + oy; y++) {
        if (y < c.top || y >= c.bottom) continue;
        for (int x = r->left + ox; x < r->right + ox; x++) if (x >= c.left && x < c.right) s.pix[y * s.stride + x] ^= 0xFFFFFF;
    }
    wl_ui_dirty();
    return 1;
}
A(u_DrawFocusRect)(u32 hdc, const RECT *r)
{
    wl_surf_t s; int ox, oy; RECT c;
    if (!wl_gdi_surface_of_dc(hdc, &s, &ox, &oy, &c)) return 0;
    for (int x = r->left; x < r->right; x += 2) { wl_fill(&s, &c, x + ox, r->top + oy, 1, 1, 0); wl_fill(&s, &c, x + ox, r->bottom - 1 + oy, 1, 1, 0); }
    for (int y = r->top; y < r->bottom; y += 2) { wl_fill(&s, &c, r->left + ox, y + oy, 1, 1, 0); wl_fill(&s, &c, r->right - 1 + ox, y + oy, 1, 1, 0); }
    wl_ui_dirty();
    return 1;
}
A(u_DrawEdge)(u32 hdc, RECT *r, u32 edge, u32 flags)
{
    wl_surf_t s; int ox, oy; RECT c;
    if (!wl_gdi_surface_of_dc(hdc, &s, &ox, &oy, &c)) return 0;
    int sunk = (edge & 0xA) != 0 && !(edge & 0x5);
    wl_frame3d(&s, &c, r->left + ox, r->top + oy, r->right - r->left, r->bottom - r->top, sunk);
    if (flags & 0x2000) { r->left += 2; r->top += 2; r->right -= 2; r->bottom -= 2; }     /* BF_ADJUST */
    if (flags & 0x800) wl_fill(&s, &c, r->left + ox + 2, r->top + oy + 2, r->right - r->left - 4, r->bottom - r->top - 4, 0xC0C0C0);   /* BF_MIDDLE */
    wl_ui_dirty();
    return 1;
}
A(u_DrawFrameControl)(u32 hdc, RECT *r, u32 type, u32 state)
{
    wl_surf_t s; int ox, oy; RECT c;
    if (!wl_gdi_surface_of_dc(hdc, &s, &ox, &oy, &c)) return 0;
    wl_fill(&s, &c, r->left + ox, r->top + oy, r->right - r->left, r->bottom - r->top, 0xC0C0C0);
    wl_frame3d(&s, &c, r->left + ox, r->top + oy, r->right - r->left, r->bottom - r->top, (state & 0x200) != 0);
    (void)type;
    wl_ui_dirty();
    return 1;
}
/* DrawText through gdi32's TextOutA so DC colours, fonts and modes apply */
typedef u32 (WINAPI *textout_fn)(u32, int, int, const char *, int);
static int draw_text(u32 hdc, const char *t, int n, RECT *r, u32 fmt)
{
    static textout_fn to;
    if (!to) to = (textout_fn)wl_builtin("gdi32.dll", "TextOutA");
    if (n < 0) n = (int)wl_strlen(t);
    int sy, sx = wl_font_scale_of(wl_dc_get(hdc, 3), &sy);
    int cw = 8 * sx, lh = 16 * sy;
    int width = r->right - r->left;
    int maxc = width / cw; if (maxc < 1) maxc = 1;
    int starts[128], lens[128], nl = 0, i = 0;
    while (i <= n && nl < 128) {
        int st = i, len = 0, last_sp = -1, vis = 0;
        while (i < n && t[i] != '\n' && !(t[i] == '\r')) {
            if (!(fmt & 0x20) || 1) {
                if (t[i] == ' ') last_sp = i;
                if ((fmt & 0x10) && !(fmt & 0x20) && vis >= maxc) { if (last_sp > st) { i = last_sp + 1; len = last_sp - st; } break; }
            }
            if (!(t[i] == '&' && !(fmt & 0x800))) vis++;
            i++; len++;
        }
        starts[nl] = st; lens[nl] = len; nl++;
        if (fmt & 0x20) break;                             /* DT_SINGLELINE */
        if (i >= n) break;
        if (t[i] == '\r') { i++; if (i < n && t[i] == '\n') i++; }
        else if (t[i] == '\n') i++;
    }
    int total = nl * lh, maxw = 0;
    char line[512];
    int y = r->top;
    if (fmt & 0x20) { if (fmt & 4) y = r->top + (r->bottom - r->top - lh) / 2; else if (fmt & 8) y = r->bottom - lh; }
    for (int k = 0; k < nl; k++) {
        int m = 0;
        for (int j = 0; j < lens[k] && m < 511; j++) {
            char ch = t[starts[k] + j];
            if (ch == '&' && !(fmt & 0x800)) { if (j + 1 < lens[k] && t[starts[k] + j + 1] == '&') { line[m++] = '&'; j++; } continue; }
            if (ch == '\t') { int tab = (fmt & 0x40) ? 8 - (m % 8) : 1; while (tab-- && m < 511) line[m++] = ' '; continue; }
            line[m++] = ch;
        }
        int tw = m * cw;
        if (tw > maxw) maxw = tw;
        if (!(fmt & 0x400)) {
            int x = r->left;
            if (fmt & 1) x = r->left + (width - tw) / 2;
            else if (fmt & 2) x = r->right - tw;
            u32 al = wl_dc_get(hdc, 5); wl_dc_set(hdc, 5, 0);
            to(hdc, x, y, line, m);
            wl_dc_set(hdc, 5, al);
        }
        y += lh;
    }
    if (fmt & 0x400) { r->right = r->left + maxw; r->bottom = r->top + total; }
    return total ? total : lh;
}
A(u_DrawTextA)(u32 hdc, const char *t, int n, RECT *r, u32 f) { return (u32)draw_text(hdc, t, n, r, f); }
A(u_DrawTextW)(u32 hdc, const WCHAR *t, int n, RECT *r, u32 f)
{
    if (n < 0) n = (int)wl_wcslen(t);
    char *a = wl_alloc((u32)n + 1); wl_w2a(t, n, a, n);
    u32 res = (u32)draw_text(hdc, a, n, r, f);
    wl_free(a);
    return res;
}
A(u_DrawTextExA)(u32 hdc, char *t, int n, RECT *r, u32 f, void *p) { (void)p; return (u32)draw_text(hdc, t, n, r, f); }
A(u_DrawTextExW)(u32 hdc, WCHAR *t, int n, RECT *r, u32 f, void *p) { (void)p; return u_DrawTextW(hdc, t, n, r, f); }
A(u_TabbedTextOutA)(u32 hdc, int x, int y, const char *t, int n, int nt, const int *tabs, int org)
{
    (void)nt; (void)tabs; (void)org;
    RECT r = { x, y, x + 4000, y + 100 };
    draw_text(hdc, t, n, &r, 0x20 | 0x40 | 0x100 | 0x800);
    return MKLONG(n * 8, 16);
}
A(u_GrayStringA)(u32 hdc, u32 br, u32 fn, LPARAM lp, int n, int x, int y, int w, int h) { (void)br; (void)fn; (void)w; (void)h; RECT r = { x, y, x + 4000, y + 100 }; draw_text(hdc, (const char *)lp, n ? n : -1, &r, 0x20 | 0x100); return 1; }
A(u_ScrollWindow)(u32 h, int dx, int dy, const RECT *r, const RECT *c) { (void)dx; (void)dy; (void)r; (void)c; return u_InvalidateRect(h, 0, 1); }
A(u_ScrollWindowEx)(u32 h, int dx, int dy, const RECT *r, const RECT *c, u32 rgn, RECT *upd, u32 f) { (void)dx; (void)dy; (void)r; (void)c; (void)rgn; (void)upd; (void)f; u_InvalidateRect(h, 0, 1); return 2; }
A(u_ScrollDC)(u32 hdc, int dx, int dy, const RECT *r, const RECT *c, u32 rgn, RECT *upd) { (void)hdc; (void)dx; (void)dy; (void)r; (void)c; (void)rgn; (void)upd; return 1; }

/* rectangles */
A(u_SetRect)(RECT *r, int l, int t, int ri, int b) { if (!r) return 0; r->left = l; r->top = t; r->right = ri; r->bottom = b; return 1; }
A(u_SetRectEmpty)(RECT *r) { if (!r) return 0; memset(r, 0, sizeof *r); return 1; }
A(u_CopyRect)(RECT *d, const RECT *s) { if (!d || !s) return 0; *d = *s; return 1; }
A(u_InflateRect)(RECT *r, int x, int y) { if (!r) return 0; r->left -= x; r->right += x; r->top -= y; r->bottom += y; return 1; }
A(u_OffsetRect)(RECT *r, int x, int y) { if (!r) return 0; r->left += x; r->right += x; r->top += y; r->bottom += y; return 1; }
A(u_IsRectEmpty)(const RECT *r) { return !r || r->right <= r->left || r->bottom <= r->top; }
A(u_EqualRect)(const RECT *a, const RECT *b) { return a && b && !wl_memcmp(a, b, sizeof *a); }
A(u_PtInRect)(const RECT *r, s32 x, s32 y) { return r && x >= r->left && x < r->right && y >= r->top && y < r->bottom; }
A(u_IntersectRect)(RECT *d, const RECT *a, const RECT *b)
{
    RECT r = { a->left > b->left ? a->left : b->left, a->top > b->top ? a->top : b->top,
               a->right < b->right ? a->right : b->right, a->bottom < b->bottom ? a->bottom : b->bottom };
    if (r.right <= r.left || r.bottom <= r.top) { memset(d, 0, sizeof *d); return 0; }
    *d = r;
    return 1;
}
A(u_UnionRect)(RECT *d, const RECT *a, const RECT *b)
{
    if (u_IsRectEmpty(a)) { *d = *b; return !u_IsRectEmpty(b); }
    if (u_IsRectEmpty(b)) { *d = *a; return 1; }
    RECT r = { a->left < b->left ? a->left : b->left, a->top < b->top ? a->top : b->top,
               a->right > b->right ? a->right : b->right, a->bottom > b->bottom ? a->bottom : b->bottom };
    *d = r;
    return 1;
}
A(u_SubtractRect)(RECT *d, const RECT *a, const RECT *b) { (void)b; *d = *a; return !u_IsRectEmpty(a); }

/* keyboard and mouse */
A(u_GetKeyState)(int vk)
{
    static u8 toggles[256];
    vk &= 0xFF;
    u32 r = wl_vk_down[vk] ? 0xFF80 : 0;
    if (sync_mods & 0x80) {                         /* modifiers as of the current key message */
        int b = vk == 0x10 || vk == 0xA0 || vk == 0xA1 ? 1 : vk == 0x11 || vk == 0xA2 || vk == 0xA3 ? 2 : vk == 0x12 || vk == 0xA4 || vk == 0xA5 ? 4 : 0;
        if (b) r = (sync_mods & b) || wl_vk_down[vk] ? 0xFF80 : 0;
    }
    if (vk == 0x14 || vk == 0x90 || vk == 0x91) r |= toggles[vk] & 1;
    return r;
}
A(u_GetAsyncKeyState)(int vk) { wl_yield(); return wl_vk_down[vk & 0xFF] ? 0x8001 : 0; }
A(u_GetKeyboardState)(u8 *b) { for (int i = 0; i < 256; i++) b[i] = wl_vk_down[i] ? 0x80 : 0; return 1; }
A(u_SetKeyboardState)(const u8 *b) { (void)b; return 1; }
A(u_MapVirtualKeyA)(u32 code, u32 type)
{
    static const u8 vk2sc[0x60] = { 0,0,0,0,0,0,0,0,14,15,0,0,0,28,0,0, 42,29,56,0,58,0,0,0,0,0,0,1,0,0,0,0,
        57,73,81,79,71,75,72,77,80,0,0,0,0,82,83,0, 11,2,3,4,5,6,7,8,9,10,0,0,0,0,0,0,
        0,30,48,46,32,18,33,34,35,23,36,37,38,50,49,24, 25,16,19,31,20,22,47,17,45,21,44,0,0,0,0,0 };
    if (type == 0) return code < 0x60 ? vk2sc[code] : (code >= 0x70 && code <= 0x79) ? 59 + code - 0x70 : 0;
    if (type == 1) { for (u32 i = 0; i < 0x60; i++) if (vk2sc[i] == code && code) return i; return 0; }
    if (type == 2) return (code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9') || code == ' ' ? code : 0;
    return 0;
}
A(u_MapVirtualKeyExA)(u32 c, u32 t, u32 l) { (void)l; return u_MapVirtualKeyA(c, t); }
A(u_VkKeyScanA)(int ch) { if (ch >= 'a' && ch <= 'z') return (u32)(ch - 32); if (ch >= 'A' && ch <= 'Z') return 0x100 | (u32)ch; return (u32)ch; }
A(u_GetKeyNameTextA)(LPARAM lp, char *b, int n) { u32 sc = (lp >> 16) & 0x1FF; wl_snprintf(b, (size_t)n, "Key %u", sc); return wl_strlen(b); }
A(u_GetKeyboardLayout)(u32 t) { (void)t; return 0x04090409; }
A(u_GetKeyboardType)(int t) { return t == 0 ? 4 : t == 2 ? 12 : 0; }
A(u_ToAscii)(u32 vk, u32 sc, const u8 *ks, u16 *out, u32 f) { (void)sc; (void)ks; (void)f; if ((vk >= 'A' && vk <= 'Z')) { *out = (u16)(wl_vk_down[0x10] ? vk : vk + 32); return 1; } if ((vk >= '0' && vk <= '9') || vk == ' ') { *out = (u16)vk; return 1; } return 0; }
A(u_keybd_event)(u32 vk, u32 sc, u32 f, u32 x) { (void)sc; (void)x; wl_vk_down[vk & 0xFF] = !(f & 2); return 0; }
A(u_GetCursorPos)(POINT *p) { wl_yield(); p->x = wl_mouse_x; p->y = wl_mouse_y; return 1; }
A(u_SetCursorPos)(int x, int y) { (void)x; (void)y; return 1; }
A(u_GetPhysicalCursorPos)(POINT *p) { return u_GetCursorPos(p); }
static int cursor_count;
A(u_ShowCursor)(u32 show) { cursor_count += show ? 1 : -1; return (u32)cursor_count; }
A(u_SetCursor)(u32 c) { static u32 cur; u32 o = cur; cur = c; return o; }
A(u_GetCursor)(void) { return 0x0C0C; }
A(u_ClipCursor)(const RECT *r) { (void)r; return 1; }
A(u_TrackMouseEvent)(u32 *t) { (void)t; return 1; }
A(u_GetDoubleClickTime)(void) { return 500; }
A(u_SwapMouseButton)(u32 s) { (void)s; return 0; }
A(u_DragDetect)(u32 h, s32 x, s32 y) { (void)h; (void)x; (void)y; return 0; }

/* caret */
A(u_CreateCaret)(u32 h, u32 bmp, int w, int hh) { (void)bmp; caret.hwnd = h; caret.w = w ? w : 1; caret.h = hh ? hh : 16; caret.shown = 0; caret.created = 1; return 1; }
A(u_DestroyCaret)(void) { caret.hwnd = 0; caret.created = 0; wl_ui_dirty(); return 1; }
A(u_ShowCaret)(u32 h) { (void)h; caret.shown = 1; wl_ui_dirty(); return 1; }
A(u_HideCaret)(u32 h) { (void)h; caret.shown = 0; wl_ui_dirty(); return 1; }
A(u_SetCaretPos)(int x, int y) { caret.x = x; caret.y = y; wl_ui_dirty(); return 1; }
A(u_GetCaretPos)(POINT *p) { p->x = caret.x; p->y = caret.y; return 1; }
A(u_SetCaretBlinkTime)(u32 ms) { (void)ms; return 1; }
A(u_GetCaretBlinkTime)(void) { return 500; }

/* resources */
static u32 res_name(const void *n, int wide, char *buf)
{
    if ((u32)n < 0x10000) return (u32)n;
    if (wide) { wl_w2a((const WCHAR *)n, -1, buf, 64); buf[63] = 0; return (u32)buf; }
    return (u32)n;
}
static u32 load_string(u32 hi, u32 id, void *out, int max, int wide)
{
    if (max <= 0 && !wide) return 0;
    u32 sz;
    const u16 *p = wl_find_resource(hi, 6, id / 16 + 1, &sz);
    if (!p) { if (max > 0) { if (wide) *(WCHAR *)out = 0; else *(char *)out = 0; } return 0; }
    for (u32 i = 0; i < (id & 15); i++) p += 1 + *p;
    u32 len = *p++;
    if (wide && max == 0) { *(const u16 **)out = p; return len; }
    if (len >= (u32)max) len = (u32)max - 1;
    if (wide) { memcpy(out, p, len * 2); ((WCHAR *)out)[len] = 0; }
    else { wl_w2a(p, (int)len, out, (int)len); ((char *)out)[len] = 0; }
    return len;
}
A(u_LoadStringA)(u32 hi, u32 id, char *b, int n) { return load_string(hi, id, b, n, 0); }
A(u_LoadStringW)(u32 hi, u32 id, WCHAR *b, int n) { return load_string(hi, id, b, n, 1); }
static u32 load_bitmap(u32 hi, u32 name)
{
    u32 sz;
    const u8 *p = wl_find_resource(hi, 2, name, &sz);
    if (!p) {
        /* OBM_* system bitmaps: a small grey square */
        if (!hi && name < 0x10000) { static const u8 grey[40 + 16 * 16 * 4] = { 40, 0, 0, 0, 16, 0, 0, 0, 16, 0, 0, 0, 1, 0, 32, 0 }; return wl_bitmap_from_dib(grey, sizeof grey); }
        return 0;
    }
    return wl_bitmap_from_dib(p, sz);
}
u32 WINAPI u_LoadBitmapA(u32 hi, const char *n) { char b[64]; return load_bitmap(hi, res_name(n, 0, b)); }
A(u_LoadBitmapW)(u32 hi, const WCHAR *n) { char b[64]; return load_bitmap(hi, res_name(n, 1, b)); }
A(u_LoadIconA)(u32 hi, const char *n) { (void)hi; (void)n; return 0x0C01; }
A(u_LoadCursorA)(u32 hi, const char *n) { (void)hi; return 0x0C00 | ((u32)n & 0xFF); }
A(u_LoadIconW)(u32 hi, const WCHAR *n) { (void)hi; (void)n; return 0x0C01; }
A(u_LoadCursorW)(u32 hi, const WCHAR *n) { (void)hi; return 0x0C00 | ((u32)n & 0xFF); }
A(u_LoadCursorFromFileA)(const char *f) { (void)f; return 0x0C02; }
static u32 load_image(u32 hi, u32 name, u32 type, int cx, int cy, u32 flags)
{
    (void)cx; (void)cy;
    if (type != 0) return type == 1 ? 0x0C01 : 0x0C00;
    if (flags & 0x10) {                                   /* LR_LOADFROMFILE */
        u32 sz;
        u8 *f = wl_load_whole((const char *)name, &sz);
        if (!f || sz < 54 || f[0] != 'B' || f[1] != 'M') { wl_free(f); return 0; }
        u32 off = *(u32 *)(f + 10);
        /* reorder as BITMAPINFO followed directly by the bits */
        u32 hs = *(u32 *)(f + 14);
        u32 ctab = off - 14 - hs;
        u8 *dib = f + 14;
        if (ctab > 1024) ctab = 0;
        (void)ctab;
        u32 r = wl_bitmap_from_dib(dib, sz - 14);
        wl_free(f);
        return r;
    }
    return load_bitmap(hi, name);
}
A(u_LoadImageA)(u32 hi, const char *n, u32 type, int cx, int cy, u32 f) { char b[64]; return load_image(hi, (f & 0x10) ? (u32)n : res_name(n, 0, b), type, cx, cy, f); }
A(u_LoadImageW)(u32 hi, const WCHAR *n, u32 type, int cx, int cy, u32 f)
{
    char b[64];
    if (f & 0x10) { char *a = wl_w2a_dup(n); u32 r = load_image(hi, (u32)a, type, cx, cy, f); wl_free(a); return r; }
    return load_image(hi, res_name(n, 1, b), type, cx, cy, f);
}
A(u_CopyImage)(u32 h, u32 type, int cx, int cy, u32 f) { (void)type; (void)cx; (void)cy; (void)f; return h; }
A(u_DestroyIcon)(u32 h) { (void)h; return 1; }
A(u_DestroyCursor)(u32 h) { (void)h; return 1; }
A(u_CreateIconIndirect)(void *p) { (void)p; return 0x0C03; }
A(u_CreateIconFromResourceEx)(void *p, u32 n, u32 i, u32 v, int cx, int cy, u32 f) { (void)p; (void)n; (void)i; (void)v; (void)cx; (void)cy; (void)f; return 0x0C03; }
A(u_GetIconInfo)(u32 h, u32 *ii) { (void)h; memset(ii, 0, 20); ii[0] = 1; return 1; }
A(u_DrawIcon)(u32 hdc, int x, int y, u32 ic)
{
    (void)ic;
    wl_surf_t s; int ox, oy; RECT c;
    if (!wl_gdi_surface_of_dc(hdc, &s, &ox, &oy, &c)) return 0;
    wl_fill(&s, &c, x + ox + 4, y + oy + 4, 24, 24, 0x0000C0);
    wl_text(&s, &c, x + ox + 12, y + oy + 8, "i", 1, 0xFFFFFF, 1, 1);
    wl_ui_dirty();
    return 1;
}
A(u_DrawIconEx)(u32 hdc, int x, int y, u32 ic, int cx, int cy, u32 step, u32 br, u32 f) { (void)cx; (void)cy; (void)step; (void)br; (void)f; return u_DrawIcon(hdc, x, y, ic); }

/* menus */
A(u_CreateMenu)(void) { menu_t *m = menu_new(0); return m ? MH(m) : 0; }
A(u_CreatePopupMenu)(void) { menu_t *m = menu_new(1); return m ? MH(m) : 0; }
A(u_DestroyMenu)(u32 h)
{
    menu_t *m = MP(h);
    if (!m) return 0;
    for (int i = 0; i < m->n; i++) if (m->it[i].sub) u_DestroyMenu(MH(m->it[i].sub));
    for (int i = 0; i < NWIN; i++) if (W[i].used && W[i].menu == m) W[i].menu = 0;
    m->used = 0;
    return 1;
}
static int menu_insert(menu_t *m, int pos, u32 flags, u32 id, const char *text)
{
    if (!m || m->n >= 1024) return 0;
    if (m->n + 1 >= m->cap) {                       /* grow: real menus (Notepad++ Language) have 100+ items */
        mitem_t *g = wl_realloc(m->it, (u32)(m->cap * 2) * sizeof *m->it);
        if (!g) return 0;
        m->it = g; m->cap *= 2;
    }
    if (pos < 0 || pos > m->n) pos = m->n;
    wl_memmove(&m->it[pos + 1], &m->it[pos], (size_t)(m->n - pos) * sizeof m->it[0]);
    mitem_t *it = &m->it[pos];
    memset(it, 0, sizeof *it);
    it->flags = flags;
    if (flags & 0x10) { it->sub = MP(id); it->id = 0xFFFFFFFF; } else it->id = id;
    if (!(flags & 0x800) && !(flags & 0x4) && text && (u32)text >= 0x10000) wl_strncpy0(it->text, text, 64);
    m->n++;
    wl_ui_dirty();
    return 1;
}
A(u_AppendMenuA)(u32 h, u32 f, u32 id, const char *t) { return (u32)menu_insert(MP(h), -1, f, id, t); }
A(u_AppendMenuW)(u32 h, u32 f, u32 id, const WCHAR *t) { char *a = ((u32)t >= 0x10000 && !(f & 0x804)) ? wl_w2a_dup(t) : 0; u32 r = (u32)menu_insert(MP(h), -1, f, id, a); wl_free(a); return r; }
static int menu_find(menu_t *m, u32 item, u32 flags, menu_t **owner)
{
    if (!m) return -1;
    if (flags & 0x400) { *owner = m; return (int)item < m->n ? (int)item : -1; }      /* MF_BYPOSITION */
    for (int i = 0; i < m->n; i++) {
        if (m->it[i].id == item && !m->it[i].sub) { *owner = m; return i; }
        if (m->it[i].sub) { int r = menu_find(m->it[i].sub, item, flags, owner); if (r >= 0) return r; }
    }
    return -1;
}
A(u_InsertMenuA)(u32 h, u32 pos, u32 f, u32 id, const char *t)
{
    menu_t *m = MP(h), *o = m;
    int at = (f & 0x400) ? (int)pos : menu_find(m, pos, f, &o);
    if (at < 0) { o = m; at = -1; }
    return (u32)menu_insert(o, at, f & ~0x400u, id, t);
}
A(u_InsertMenuW)(u32 h, u32 pos, u32 f, u32 id, const WCHAR *t) { char *a = ((u32)t >= 0x10000 && !(f & 0x804)) ? wl_w2a_dup(t) : 0; u32 r = u_InsertMenuA(h, pos, f, id, a); wl_free(a); return r; }
A(u_ModifyMenuA)(u32 h, u32 pos, u32 f, u32 id, const char *t)
{
    menu_t *o; int i = menu_find(MP(h), pos, f, &o);
    if (i < 0) return 0;
    mitem_t *it = &o->it[i];
    it->flags = f & ~0x400u;
    if (f & 0x10) { it->sub = MP(id); it->id = 0xFFFFFFFF; } else { it->id = id; it->sub = 0; }
    if (t && (u32)t >= 0x10000 && !(f & 0x804)) wl_strncpy0(it->text, t, 64);
    wl_ui_dirty();
    return 1;
}
A(u_ModifyMenuW)(u32 h, u32 pos, u32 f, u32 id, const WCHAR *t) { char *a = ((u32)t >= 0x10000 && !(f & 0x804)) ? wl_w2a_dup(t) : 0; u32 r = u_ModifyMenuA(h, pos, f, id, a); wl_free(a); return r; }
A(u_RemoveMenu)(u32 h, u32 pos, u32 f)
{
    menu_t *o; int i = menu_find(MP(h), pos, f, &o);
    if (i < 0) return 0;
    wl_memmove(&o->it[i], &o->it[i + 1], (size_t)(o->n - i - 1) * sizeof o->it[0]);
    o->n--;
    wl_ui_dirty();
    return 1;
}
A(u_DeleteMenu)(u32 h, u32 pos, u32 f)
{
    menu_t *o; int i = menu_find(MP(h), pos, f, &o);
    if (i < 0) return 0;
    if (o->it[i].sub) u_DestroyMenu(MH(o->it[i].sub));
    return u_RemoveMenu(MH(o), (u32)i, 0x400);
}
A(u_EnableMenuItem)(u32 h, u32 item, u32 f)
{
    menu_t *o; int i = menu_find(MP(h), item, f, &o);
    if (i < 0) return 0xFFFFFFFF;
    u32 old = o->it[i].flags & 3;
    o->it[i].flags = (o->it[i].flags & ~3u) | (f & 3);
    wl_ui_dirty();
    return old;
}
A(u_CheckMenuItem)(u32 h, u32 item, u32 f)
{
    menu_t *o; int i = menu_find(MP(h), item, f, &o);
    if (i < 0) return 0xFFFFFFFF;
    u32 old = o->it[i].flags & 8;
    o->it[i].flags = (o->it[i].flags & ~8u) | (f & 8);
    return old;
}
A(u_CheckMenuRadioItem)(u32 h, u32 first, u32 last, u32 check, u32 f)
{
    for (u32 k = first; k <= last; k++) u_CheckMenuItem(h, k, (f & 0x400) | (k == check ? 8 : 0));
    return 1;
}
A(u_GetMenuState)(u32 h, u32 item, u32 f)
{
    menu_t *o; int i = menu_find(MP(h), item, f, &o);
    if (i < 0) return 0xFFFFFFFF;
    return o->it[i].flags | (o->it[i].sub ? ((u32)o->it[i].sub->n << 8) : 0);
}
A(u_IsMenu)(u32 h) { if (!MP(h)) { wl_set_error(1401); return 0; } return 1; }
A(u_GetMenuItemCount)(u32 h) { menu_t *m = MP(h); return m ? (u32)m->n : 0xFFFFFFFF; }
A(u_GetMenuItemID)(u32 h, int pos) { menu_t *m = MP(h); if (!m || pos < 0 || pos >= m->n) return 0xFFFFFFFF; return m->it[pos].sub ? 0xFFFFFFFF : m->it[pos].id; }
A(u_GetSubMenu)(u32 h, int pos) { menu_t *m = MP(h); if (!m || pos < 0 || pos >= m->n || !m->it[pos].sub) return 0; return MH(m->it[pos].sub); }
A(u_GetMenuStringA)(u32 h, u32 item, char *b, int n, u32 f)
{
    menu_t *o; int i = menu_find(MP(h), item, f, &o);
    if (i < 0) { if (b && n) b[0] = 0; return 0; }
    if (b && n > 0) wl_strncpy0(b, o->it[i].text, (size_t)n);
    return wl_strlen(o->it[i].text);
}
A(u_SetMenuItemInfoA)(u32 h, u32 item, u32 bypos, const u32 *mii)
{
    menu_t *o; int i = menu_find(MP(h), item, bypos ? 0x400 : 0, &o);
    if (i < 0) return 0;
    u32 mask = mii[1];
    if (mask & 1) o->it[i].flags = (o->it[i].flags & ~0xBu) | (mii[3] & 0xB);       /* MIIM_STATE */
    if (mask & 2) o->it[i].id = mii[4];                                              /* MIIM_ID */
    if (mask & 4) o->it[i].sub = MP(mii[5]);                                         /* MIIM_SUBMENU */
    if ((mask & 0x40) || ((mask & 0x10) && !(mii[2] & 0x800))) { if (mii[9] >= 0x10000) wl_strncpy0(o->it[i].text, (const char *)mii[9], 64); }
    wl_ui_dirty();
    return 1;
}
A(u_GetMenuItemInfoA)(u32 h, u32 item, u32 bypos, u32 *mii)
{
    menu_t *o; int i = menu_find(MP(h), item, bypos ? 0x400 : 0, &o);
    if (i < 0) return 0;
    mii[2] = o->it[i].flags & 0x904; mii[3] = o->it[i].flags & 0xB; mii[4] = o->it[i].id; mii[5] = o->it[i].sub ? MH(o->it[i].sub) : 0;
    if (mii[1] & 0x50) { if (mii[9] && mii[10]) wl_strncpy0((char *)mii[9], o->it[i].text, mii[10]); mii[10] = wl_strlen(o->it[i].text); }
    return 1;
}
A(u_InsertMenuItemA)(u32 h, u32 item, u32 bypos, const u32 *mii)
{
    menu_t *m = MP(h), *o = m;
    int at = bypos ? (int)item : menu_find(m, item, 0, &o);
    if (at < 0) { o = m; at = -1; }
    u32 mask = mii[1], f = 0, id = (mask & 2) ? mii[4] : 0;
    if ((mask & 0x100) && (mii[2] & 0x800)) f |= 0x800;
    if ((mask & 0x10) && (mii[2] & 0x800)) f |= 0x800;
    if (mask & 1) f |= mii[3] & 0xB;
    if ((mask & 4) && mii[5]) { f |= 0x10; id = mii[5]; }
    return (u32)menu_insert(o, at, f, id, ((mask & 0x40) || (mask & 0x10)) && !(f & 0x800) ? (const char *)mii[9] : 0);
}
A(u_SetMenu)(u32 h, u32 m) { win_t *w = WP(h); if (!w) return 0; int had = w->menu != 0; w->menu = MP(m); if (had != (w->menu != 0)) { ensure_buf(w); send_size(w); } invalidate(w, 0, 1); return 1; }
A(u_GetMenu)(u32 h) { win_t *w = WP(h); return w && w->menu ? MH(w->menu) : 0; }
A(u_DrawMenuBar)(u32 h) { (void)h; wl_ui_dirty(); return 1; }
A(u_GetSystemMenu)(u32 h, u32 r) { (void)h; (void)r; static u32 sys; if (!sys || !MP(sys)) { menu_t *m = menu_new(1); if (m) { sys = MH(m); menu_insert(m, -1, 0, 0xF060, "&Close\tAlt+F4"); } } return sys; }
A(u_SetMenuDefaultItem)(u32 h, u32 i, u32 p) { (void)h; (void)i; (void)p; return 1; }
A(u_GetMenuCheckMarkDimensions)(void) { return MKLONG(13, 13); }
static const u16 *skip_menu(const u16 *p)
{
    for (;;) {
        u16 flags = *p++;
        if (!(flags & 0x10)) p++;
        while (*p) p++;
        p++;
        if (flags & 0x10) p = skip_menu(p);
        if (flags & 0x80) return p;
    }
}
static const u16 *parse_menu(menu_t *m, const u16 *p)
{
    for (;;) {
        u16 flags = *p++;
        u32 id = 0;
        if (!(flags & 0x10)) id = *p++;
        char text[64];
        wl_w2a(p, -1, text, 64); text[63] = 0;
        while (*p) p++;
        p++;
        if (flags & 0x10) {
            menu_t *sub = menu_new(1);
            if (sub) p = parse_menu(sub, p);
            else p = skip_menu(p);
            menu_insert(m, -1, (flags & ~0x90u) | 0x10, sub ? MH(sub) : 0, text);
        } else menu_insert(m, -1, (flags & ~0x80u) | (!text[0] && !id ? 0x800 : 0), id, text);
        if (flags & 0x80) return p;
    }
}
u32 WINAPI u_LoadMenuA(u32 hi, const char *n)
{
    char b[64]; (void)b;
    u32 sz;
    const u16 *p = wl_find_resource(hi, 4, (u32)n, &sz);
    if (!p) return 0;
    if (p[0] != 0) return 0;                                 /* MENUEX templates are not supported */
    p += 2 + p[1] / 2;
    menu_t *m = menu_new(0);
    if (!m) return 0;
    parse_menu(m, p);
    return MH(m);
}
A(u_LoadMenuW)(u32 hi, const WCHAR *n) { char b[64]; return u_LoadMenuA(hi, (const char *)res_name(n, 1, b)); }
A(u_LoadMenuIndirectA)(const u16 *p) { if (p[0] != 0) return 0; p += 2 + p[1] / 2; menu_t *m = menu_new(0); if (!m) return 0; parse_menu(m, p); return MH(m); }
A(u_TrackPopupMenu)(u32 h, u32 f, int x, int y, int r, u32 hwnd, const RECT *rc)
{
    (void)r; (void)rc;
    menu_t *m = MP(h);
    if (!m) return 0;
    close_overlays(0);
    open_menu_overlay(m, hwnd, x, y);
    track_done = 0; track_result = 0;
    while (nov && !track_done && wl_proc.running) {
        MSG msg;
        if (get_msg(&msg, 0, 0, 0, 1)) {
            if (msg.message == WM_QUIT) { quit_posted = 1; quit_code = msg.wParam; break; }
            if (msg.message == WM_COMMAND && msg.hwnd == hwnd && (f & 0x100) && !msg.lParam) { track_result = (int)LO16(msg.wParam); track_done = 1; break; }
            u_DispatchMessageA(&msg);
        } else wl_sleep(2);
    }
    close_overlays(0);
    return (f & 0x100) ? (u32)track_result : 1;
}
A(u_TrackPopupMenuEx)(u32 h, u32 f, int x, int y, u32 hwnd, void *p) { (void)p; return u_TrackPopupMenu(h, f, x, y, 0, hwnd, 0); }

/* accelerators */
typedef struct { u16 virt, key, cmd, pad; } accel_t;
A(u_LoadAcceleratorsA)(u32 hi, const char *n) { u32 sz; void *p = wl_find_resource(hi, 9, (u32)n, &sz); return (u32)p; }
A(u_LoadAcceleratorsW)(u32 hi, const WCHAR *n) { char b[64]; return u_LoadAcceleratorsA(hi, (const char *)res_name(n, 1, b)); }
A(u_CreateAcceleratorTableA)(const u8 *a, int n)
{
    accel_t *t = wl_alloc((u32)n * 8 + 8);
    for (int i = 0; i < n; i++) { t[i].virt = a[i * 6]; t[i].key = *(const u16 *)(a + i * 6 + 2); t[i].cmd = *(const u16 *)(a + i * 6 + 4); }
    if (n) t[n - 1].virt |= 0x80;
    return (u32)t;
}
A(u_DestroyAcceleratorTable)(u32 h) { (void)h; return 1; }
A(u_TranslateAcceleratorA)(u32 hwnd, u32 hacc, MSG *m)
{
    const accel_t *a = (const accel_t *)hacc;
    if (!a || !m) return 0;
    int key = m->message == WM_KEYDOWN || m->message == WM_SYSKEYDOWN, chr = m->message == WM_CHAR;
    if (!key && !chr) return 0;
    int shift = wl_vk_down[0x10] ? 4 : 0, ctrl = wl_vk_down[0x11] ? 8 : 0, alt = wl_vk_down[0x12] ? 16 : 0;
    if (sync_mods & 0x80) { shift = sync_mods & 1 ? 4 : 0; ctrl = sync_mods & 2 ? 8 : 0; alt = sync_mods & 4 ? 16 : 0; }
    for (int i = 0; i < 4096; i++) {
        int virt = a[i].virt & 1;
        int match = 0;
        if (virt && key && a[i].key == m->wParam && (a[i].virt & 0x1C) == (u32)(shift | ctrl | alt)) match = 1;
        if (!virt && chr && a[i].key == m->wParam) match = 1;
        if (match) { wl_send(hwnd, WM_COMMAND, MKLONG(a[i].cmd, 1), 0); return 1; }
        if (a[i].virt & 0x80) break;
    }
    return 0;
}

/* dialogs */
A(u_DialogBoxParamA)(u32 hi, const char *n, u32 owner, u32 proc, u32 lp)
{
    u32 sz; const u8 *t = wl_find_resource(hi, 5, (u32)n, &sz);
    if (!t) { wl_set_error(1812); return (u32)-1; }
    user_init_once();
    return run_modal(hi, t, owner, proc, lp, 0);
}
A(u_DialogBoxParamW)(u32 hi, const WCHAR *n, u32 owner, u32 proc, u32 lp)
{
    char b[64];
    u32 sz; const u8 *t = wl_find_resource(hi, 5, res_name(n, 1, b), &sz);
    if (!t) { wl_set_error(1812); return (u32)-1; }
    user_init_once();
    return run_modal(hi, t, owner, proc, lp, 1);
}
A(u_DialogBoxIndirectParamA)(u32 hi, const u8 *t, u32 owner, u32 proc, u32 lp) { user_init_once(); return run_modal(hi, t, owner, proc, lp, 0); }
A(u_DialogBoxIndirectParamW)(u32 hi, const u8 *t, u32 owner, u32 proc, u32 lp) { user_init_once(); return run_modal(hi, t, owner, proc, lp, 1); }
A(u_CreateDialogParamA)(u32 hi, const char *n, u32 owner, u32 proc, u32 lp)
{
    u32 sz; const u8 *t = wl_find_resource(hi, 5, (u32)n, &sz);
    if (!t) return 0;
    user_init_once();
    return create_dialog(hi, t, owner, proc, lp, 0, 0);
}
A(u_CreateDialogParamW)(u32 hi, const WCHAR *n, u32 owner, u32 proc, u32 lp)
{
    char b[64];
    u32 sz; const u8 *t = wl_find_resource(hi, 5, res_name(n, 1, b), &sz);
    if (!t) return 0;
    user_init_once();
    return create_dialog(hi, t, owner, proc, lp, 1, 0);
}
A(u_CreateDialogIndirectParamA)(u32 hi, const u8 *t, u32 owner, u32 proc, u32 lp) { user_init_once(); return create_dialog(hi, t, owner, proc, lp, 0, 0); }
A(u_CreateDialogIndirectParamW)(u32 hi, const u8 *t, u32 owner, u32 proc, u32 lp) { user_init_once(); return create_dialog(hi, t, owner, proc, lp, 1, 0); }
A(u_MessageBoxA)(u32 owner, const char *t, const char *c, u32 type) { user_init_once(); return message_box(owner, t, c, type); }
A(u_MessageBoxW)(u32 owner, const WCHAR *t, const WCHAR *c, u32 type)
{
    char *a = t ? wl_w2a_dup(t) : 0, *b = c ? wl_w2a_dup(c) : 0;
    user_init_once();
    u32 r = message_box(owner, a, b, type);
    wl_free(a); wl_free(b);
    return r;
}
A(u_MessageBoxExA)(u32 o, const char *t, const char *c, u32 type, u32 l) { (void)l; return u_MessageBoxA(o, t, c, type); }
A(u_MessageBoxExW)(u32 o, const WCHAR *t, const WCHAR *c, u32 type, u32 l) { (void)l; return u_MessageBoxW(o, t, c, type); }
A(u_MessageBoxIndirectA)(const u32 *p) { return u_MessageBoxA(p[1], (const char *)p[3], (const char *)p[4], p[5]); }
A(u_MessageBoxTimeoutA)(u32 o, const char *t, const char *c, u32 type, u32 l, u32 ms) { (void)l; (void)ms; return u_MessageBoxA(o, t, c, type); }

/* scroll bars of windows */
static int *sbv(u32 h, int bar)
{
    win_t *w = WP(h);
    if (!w) return 0;
    if (bar == 2) return w->sb[0];                            /* SB_CTL */
    return w->sb[bar == 1 ? 1 : 0];
}
A(u_SetScrollInfo)(u32 h, int bar, const u32 *si, u32 redraw)
{
    int *v = sbv(h, bar);
    if (!v) return 0;
    u32 mask = si[1];
    if (mask & 1) { v[0] = (int)si[2]; v[1] = (int)si[3]; }
    if (mask & 2) v[3] = (int)si[4];
    if (mask & 4) v[2] = (int)si[5];
    if (v[2] < v[0]) v[2] = v[0];
    if (v[2] > v[1]) v[2] = v[1];
    if (redraw) { win_t *w = WP(h); if (bar == 2) invalidate(w, 0, 0); }
    return (u32)v[2];
}
A(u_GetScrollInfo)(u32 h, int bar, u32 *si)
{
    int *v = sbv(h, bar);
    if (!v) return 0;
    u32 mask = si[1];
    if (mask & 1) { si[2] = (u32)v[0]; si[3] = (u32)v[1]; }
    if (mask & 2) si[4] = (u32)v[3];
    if (mask & 4) si[5] = (u32)v[2];
    if (mask & 0x10) si[6] = (u32)v[2];
    return 1;
}
A(u_SetScrollPos)(u32 h, int bar, int pos, u32 redraw) { int *v = sbv(h, bar); if (!v) return 0; int o = v[2]; v[2] = pos; if (redraw && bar == 2) invalidate(WP(h), 0, 0); return (u32)o; }
A(u_GetScrollPos)(u32 h, int bar) { int *v = sbv(h, bar); return v ? (u32)v[2] : 0; }
A(u_SetScrollRange)(u32 h, int bar, int a, int b, u32 redraw) { int *v = sbv(h, bar); if (!v) return 0; v[0] = a; v[1] = b; if (redraw && bar == 2) invalidate(WP(h), 0, 0); return 1; }
A(u_GetScrollRange)(u32 h, int bar, int *a, int *b) { int *v = sbv(h, bar); if (!v) return 0; *a = v[0]; *b = v[1]; return 1; }
A(u_ShowScrollBar)(u32 h, int bar, u32 s) { (void)h; (void)bar; (void)s; return 1; }
A(u_EnableScrollBar)(u32 h, u32 bar, u32 a) { (void)h; (void)bar; (void)a; return 1; }

/* system */
A(u_GetSystemMetrics)(int i)
{
    switch (i) {
    case 0: case 16: case 61: case 78: return (u32)wl_W;
    case 1: case 62: case 79: return (u32)wl_H;
    case 17: return (u32)(wl_H - 19);
    case 2: case 3: case 20: case 21: return 16;
    case 4: return 19;
    case 5: case 6: return 1;
    case 7: case 8: return 3;
    case 11: case 12: case 13: case 14: case 37: case 38: return 32;
    case 15: return 20;
    case 19: return 1;
    case 23: return 0;
    case 28: return 112; case 29: return 27;
    case 30: case 31: return 18;
    case 32: case 33: return 4;
    case 34: return 112; case 35: return 27;
    case 36: case 37 + 100: return 4;
    case 43: return 3;
    case 45: case 46: return 2;
    case 49: case 50: return 16;
    case 59: case 60: return (u32)wl_W;
    case 75: return 1;
    case 76: case 77: return 0;
    case 80: return 1;
    case 92: return 0;
    }
    return 0;
}
A(u_GetSystemMetricsForDpi)(int i, u32 d) { (void)d; return u_GetSystemMetrics(i); }
A(u_SystemParametersInfoA)(u32 a, u32 ui, void *pv, u32 f)
{
    (void)ui; (void)f;
    switch (a) {
    case 0x30: { RECT *r = pv; r->left = r->top = 0; r->right = wl_W; r->bottom = wl_H; return 1; }   /* SPI_GETWORKAREA */
    case 0x29: if (pv) { u32 *p = pv; u32 n = p[0]; memset(p + 1, 0, n > 4 ? n - 4 : 0); } return 1;  /* SPI_GETNONCLIENTMETRICS */
    case 0x1F: if (pv) memset(pv, 0, 60); return 1;                                                  /* SPI_GETICONTITLELOGFONT */
    case 0x68: case 0x10: case 0x2000: if (pv) *(u32 *)pv = 0; return 1;
    case 0x200A: case 0x0068 + 1: if (pv) *(u32 *)pv = 3; return 1;
    }
    if (pv) *(u32 *)pv = 0;
    return 1;
}
A(u_SystemParametersInfoW)(u32 a, u32 ui, void *pv, u32 f) { return u_SystemParametersInfoA(a, ui, pv, f); }
A(u_MessageBeep)(u32 t) { api->beep(t == 0x10 ? 300 : t == 0x30 ? 600 : 880, 80); return 1; }
A(u_SetProcessDPIAware)(void) { return 1; }
A(u_SetProcessDpiAwarenessContext)(u32 c) { (void)c; return 1; }
A(u_GetDpiForWindow)(u32 h) { (void)h; return 96; }
A(u_GetDpiForSystem)(void) { return 96; }
A(u_EnumDisplaySettingsA)(const char *d, u32 mode, u8 *dm)
{
    (void)d;
    if (mode != 0xFFFFFFFF && mode != 0xFFFFFFFE && mode > 0) return 0;
    u32 *f = (u32 *)(dm + 104);
    f[0] = 32; f[1] = (u32)wl_W; f[2] = (u32)wl_H; f[3] = 0; f[4] = 60;
    *(u32 *)(dm + 40) = 0x5C0000;
    return 1;
}
A(u_ChangeDisplaySettingsA)(void *dm, u32 f) { (void)dm; (void)f; return 0; }
A(u_ChangeDisplaySettingsExA)(const char *d, void *dm, u32 h, u32 f, void *p) { (void)d; (void)dm; (void)h; (void)f; (void)p; return 0; }
A(u_EnumDisplayDevicesA)(const char *d, u32 i, u8 *dd, u32 f) { (void)d; (void)f; if (i) return 0; wl_strcpy((char *)dd + 4, "\\\\.\\DISPLAY1"); wl_strcpy((char *)dd + 36, "WinLite Display"); *(u32 *)(dd + 164) = 5; return 1; }
A(u_MonitorFromWindow)(u32 h, u32 f) { (void)h; (void)f; return 0x7770; }
A(u_MonitorFromPoint)(s32 x, s32 y, u32 f) { (void)x; (void)y; (void)f; return 0x7770; }
A(u_MonitorFromRect)(const RECT *r, u32 f) { (void)r; (void)f; return 0x7770; }
A(u_GetMonitorInfoA)(u32 m, u32 *mi) { (void)m; RECT r = { 0, 0, wl_W, wl_H }; memcpy(mi + 1, &r, 16); memcpy(mi + 5, &r, 16); mi[9] = 1; if (mi[0] >= 72) wl_strcpy((char *)(mi + 10), "\\\\.\\DISPLAY1"); return 1; }
typedef BOOL (WINAPI *mon_fn)(u32, u32, RECT *, u32);
A(u_EnumDisplayMonitors)(u32 hdc, const RECT *c, u32 fn, u32 lp) { (void)hdc; (void)c; RECT r = { 0, 0, wl_W, wl_H }; ((mon_fn)fn)(0x7770, 0, &r, lp); return 1; }
A(u_ExitWindowsEx)(u32 f, u32 r) { (void)f; (void)r; return 0; }
A(u_GetProcessWindowStation)(void) { return 0x7771; }
A(u_GetThreadDesktop)(u32 t) { (void)t; return 0x7772; }
A(u_GetUserObjectInformationA)(u32 h, int i, void *p, u32 n, u32 *need) { (void)h; if (i == 1 && p && n >= 12) { memset(p, 0, 12); ((u32 *)p)[2] = 1; } if (need) *need = 12; return 1; }
A(u_RegisterHotKey)(u32 h, int id, u32 m, u32 vk) { (void)h; (void)id; (void)m; (void)vk; return 1; }
A(u_UnregisterHotKey)(u32 h, int id) { (void)h; (void)id; return 1; }
A(u_GetGUIThreadInfo)(u32 t, u32 *gi) { (void)t; gi[2] = active; gi[3] = focus; gi[4] = capture; return 1; }
A(u_AttachThreadInput)(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; return 1; }
A(u_WaitForInputIdle)(u32 h, u32 ms) { (void)h; (void)ms; return 0; }
A(u_AllowSetForegroundWindow)(u32 p) { (void)p; return 1; }
A(u_LockSetForegroundWindow)(u32 c) { (void)c; return 1; }
A(u_SetWindowRgn)(u32 h, u32 r, u32 b) { (void)h; (void)r; (void)b; return 1; }
A(u_SetLayeredWindowAttributes)(u32 h, u32 k, u32 a, u32 f) { (void)h; (void)k; (void)a; (void)f; return 1; }
A(u_UpdateLayeredWindow)(u32 h, u32 a, void *b, void *c, u32 d, void *e, u32 f, void *g, u32 i) { (void)h; (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)i; return 1; }
A(u_RegisterPowerSettingNotification)(u32 h, void *g, u32 f) { (void)h; (void)g; (void)f; return 0x7773; }
A(u_RegisterDeviceNotificationA)(u32 h, void *f, u32 fl) { (void)h; (void)f; (void)fl; return 0x7774; }
A(u_GetRawInputData)(u32 h, u32 c, void *d, u32 *s, u32 hs) { (void)h; (void)c; (void)d; (void)hs; if (s) *s = 0; return 0; }
A(u_RegisterRawInputDevices)(void *d, u32 n, u32 s) { (void)d; (void)n; (void)s; return 1; }
A(u_GetRawInputDeviceList)(void *d, u32 *n, u32 s) { (void)d; (void)s; if (n) *n = 0; return 0; }
A(u_IsWow64Message)(void) { return 0; }
A(u_IsHungAppWindow)(u32 h) { (void)h; return 0; }
A(u_ShowOwnedPopups)(u32 h, u32 s) { (void)h; (void)s; return 1; }
A(u_OpenIcon)(u32 h) { return u_ShowWindow(h, 9); }
A(u_CloseWindow)(u32 h) { (void)h; return 1; }
A(u_GetShellWindow)(void) { return desktop; }
A(u_GetClipCursor)(RECT *r) { r->left = r->top = 0; r->right = wl_W; r->bottom = wl_H; return 1; }
A(u_GetComboBoxInfo)(u32 h, u32 *ci) { (void)h; (void)ci; return 0; }
A(u_SetWindowContextHelpId)(u32 h, u32 i) { (void)h; (void)i; return 1; }
A(u_WinHelpA)(u32 h, const char *f, u32 c, u32 d) { (void)h; (void)f; (void)c; (void)d; return 1; }
A(u_IsCharAlphaA)(int c) { return wl_isalpha(c & 0xFF); }
A(u_IsCharAlphaNumericA)(int c) { return wl_isalnum(c & 0xFF); }
A(u_IsCharUpperA)(int c) { return (c & 0xFF) >= 'A' && (c & 0xFF) <= 'Z'; }
A(u_IsCharLowerA)(int c) { return (c & 0xFF) >= 'a' && (c & 0xFF) <= 'z'; }
A(u_IsCharAlphaW)(int c) { return c < 256 ? wl_isalpha(c) : 1; }
A(u_IsCharAlphaNumericW)(int c) { return c < 256 ? wl_isalnum(c) : 1; }
A(u_CharUpperA)(char *s) { if ((u32)s < 0x10000) return (u32)wl_toupper((int)(u32)s); for (char *p = s; *p; p++) *p = (char)wl_toupper((u8)*p); return (u32)s; }
A(u_CharLowerA)(char *s) { if ((u32)s < 0x10000) return (u32)wl_tolower((int)(u32)s); for (char *p = s; *p; p++) *p = (char)wl_tolower((u8)*p); return (u32)s; }
A(u_CharUpperW)(WCHAR *s) { if ((u32)s < 0x10000) return (u32)wl_toupper((int)(u32)s); for (WCHAR *p = s; *p; p++) if (*p < 128) *p = (WCHAR)wl_toupper(*p); return (u32)s; }
A(u_CharLowerW)(WCHAR *s) { if ((u32)s < 0x10000) return (u32)wl_tolower((int)(u32)s); for (WCHAR *p = s; *p; p++) if (*p < 128) *p = (WCHAR)wl_tolower(*p); return (u32)s; }
A(u_CharUpperBuffA)(char *s, u32 n) { for (u32 i = 0; i < n; i++) s[i] = (char)wl_toupper((u8)s[i]); return n; }
A(u_CharLowerBuffA)(char *s, u32 n) { for (u32 i = 0; i < n; i++) s[i] = (char)wl_tolower((u8)s[i]); return n; }
A(u_CharUpperBuffW)(WCHAR *s, u32 n) { for (u32 i = 0; i < n; i++) if (s[i] < 128) s[i] = (WCHAR)wl_toupper(s[i]); return n; }
A(u_CharLowerBuffW)(WCHAR *s, u32 n) { for (u32 i = 0; i < n; i++) if (s[i] < 128) s[i] = (WCHAR)wl_tolower(s[i]); return n; }
A(u_CharNextA)(const char *s) { return (u32)(*s ? s + 1 : s); }
A(u_CharPrevA)(const char *start, const char *s) { return (u32)(s > start ? s - 1 : start); }
A(u_CharNextW)(const WCHAR *s) { return (u32)(*s ? s + 1 : s); }
A(u_CharPrevW)(const WCHAR *start, const WCHAR *s) { return (u32)(s > start ? s - 1 : start); }
A(u_CharToOemA)(const char *s, char *d) { if (d != s) wl_strcpy(d, s); return 1; }
A(u_OemToCharA)(const char *s, char *d) { if (d != s) wl_strcpy(d, s); return 1; }
A(u_CharToOemBuffA)(const char *s, char *d, u32 n) { if (d != s) memcpy(d, s, n); return 1; }
A(u_OemToCharBuffA)(const char *s, char *d, u32 n) { if (d != s) memcpy(d, s, n); return 1; }
static int __attribute__((cdecl)) u_wsprintfA(char *buf, const char *fmt, ...)
{
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    int n = wl_vsnprintf(buf, 1025, fmt, (char *)ap);
    __builtin_va_end(ap);
    return n;
}
static int __attribute__((cdecl)) u_wsprintfW(WCHAR *buf, const WCHAR *fmt, ...)
{
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    int n = wl_vswprintf(buf, 1025, fmt, (char *)ap);
    __builtin_va_end(ap);
    return n;
}
A(u_wvsprintfA)(char *buf, const char *fmt, char *ap) { return (u32)wl_vsnprintf(buf, 1025, fmt, ap); }
A(u_wvsprintfW)(WCHAR *buf, const WCHAR *fmt, char *ap) { return (u32)wl_vswprintf(buf, 1025, fmt, ap); }

/* clipboard */
static u32 clip_handle;
A(u_OpenClipboard)(u32 h) { (void)h; return 1; }
A(u_CloseClipboard)(void) { return 1; }
A(u_EmptyClipboard)(void) { clip_has = 0; return 1; }
A(u_IsClipboardFormatAvailable)(u32 f) { return clip_has && (f == 1 || f == 13 || f == 7); }
A(u_GetClipboardData)(u32 f)
{
    if (!clip_has) return 0;
    /* HGLOBALs are plain pointers in WinLite */
    if (f == 13) {
        u32 n = wl_strlen(clip_text) + 1;
        WCHAR *w = wl_alloc(n * 2);
        wl_a2w(clip_text, -1, w, (int)n);
        clip_handle = (u32)w;
        return clip_handle;
    }
    clip_handle = (u32)wl_strdup(clip_text);
    return clip_handle;
}
A(u_SetClipboardData)(u32 f, u32 h)
{
    const void *p = (const void *)h;
    if (!p) return 0;
    if (f == 13) { wl_w2a((const WCHAR *)p, -1, clip_text, sizeof clip_text); clip_text[sizeof clip_text - 1] = 0; }
    else wl_strncpy0(clip_text, (const char *)p, sizeof clip_text);
    clip_has = 1;
    return h;
}
A(u_CountClipboardFormats)(void) { return clip_has ? 2 : 0; }
A(u_EnumClipboardFormats)(u32 f) { if (!clip_has) return 0; return f == 0 ? 1 : f == 1 ? 13 : 0; }
A(u_GetClipboardOwner)(void) { return 0; }
A(u_RegisterClipboardFormatA)(const char *n) { (void)n; return 0xC200; }
A(u_GetClipboardSequenceNumber)(void) { return 1; }

/* ------------------------------------------------------------ input -- */
void wl_user_key(int vk, int down, int ch)
{
    if (nov) {
        overlay_t *o = &ov[nov - 1];
        if (!down && !ch) return;
        if (ch == 27 || vk == 0x1B) { close_overlays(nov - 1); return; }
        int n = o->kind == 1 ? o->m->n : (WP(o->owner) ? WP(o->owner)->nitems : 0);
        if (vk == 0x26 && o->hover > 0) { o->hover--; wl_ui_dirty(); }
        else if (vk == 0x28 && o->hover < n - 1) { o->hover++; wl_ui_dirty(); }
        else if (ch == '\r' && o->hover >= 0) {
            if (o->kind == 2) { win_t *c = WP(o->owner); if (c && o->hover < c->nitems) { c->cursel = o->hover; set_text(c, c->items[o->hover].text); invalidate(c, 0, 0); post(c->parent, WM_COMMAND, MKLONG(c->id, 1), c->hwnd); } close_overlays(0); }
            else { mitem_t *it = &o->m->it[o->hover]; if (!it->sub && !(it->flags & 3) && !(it->flags & 0x800)) { post(o->owner, WM_COMMAND, it->id & 0xFFFF, 0); track_done = 0; close_overlays(0); } }
        }
        return;
    }
    win_t *t = WP(focus);
    if (!t) t = WP(active);
    if (!t) { for (int i = nz - 1; i >= 0 && !t; i--) { win_t *w = WP(z[i]); if (w && (w->style & WS_VISIBLE)) t = w; } }
    if (!t) return;
    win_t *top = top_of(t);
    if (top && (top->style & WS_DISABLED)) {
        /* keys go to the modal dialog that disabled it */
        for (int i = nz - 1; i >= 0; i--) { win_t *w = WP(z[i]); if (w && w->owner == top->hwnd && (w->style & WS_VISIBLE)) { t = w; break; } }
    }
    if (ch) { post(t->hwnd, wl_vk_down[0x12] ? WM_SYSCHAR : WM_CHAR, (WPARAM)ch, 1); return; }
    u32 sc = u_MapVirtualKeyA((u32)vk, 0);
    LPARAM lp = 1 | (sc << 16) | (down ? 0 : 0xC0000000u);
    int alt = wl_vk_down[0x12] && vk != 0x12;
    if (alt && vk == 0x73 && down) { win_t *tp = top_of(t); if (tp) post(tp->hwnd, WM_SYSCOMMAND, 0xF060, 0); return; }
    if (alt || vk == 0x79 || vk == 0x12) post(t->hwnd, down ? WM_SYSKEYDOWN : WM_SYSKEYUP, (WPARAM)vk, lp | (alt ? 0x20000000 : 0));
    else post(t->hwnd, down ? WM_KEYDOWN : WM_KEYUP, (WPARAM)vk, lp);
}

static int menubar_hit(win_t *w, int sx, int *ix)
{
    int x = w->x + border_of(w) + 4;
    for (int i = 0; i < w->menu->n; i++) {
        char t[64]; strip_amp(t, w->menu->it[i].text, 64, 0);
        int tw = (int)wl_strlen(t) * 8 + 16;
        if (sx >= x && sx < x + tw) { *ix = x; return i; }
        x += tw;
    }
    return -1;
}
static void post_mouse(win_t *w, UINT m, int sx, int sy, int b)
{
    int cx, cy; client_origin(w, &cx, &cy);
    u32 mk = (b & 1 ? 1 : 0) | (b & 2 ? 2 : 0) | (b & 4 ? 0x10 : 0) | (wl_vk_down[0x10] ? 4 : 0) | (wl_vk_down[0x11] ? 8 : 0);
    post(w->hwnd, m, mk, MKLONG(sx - cx, sy - cy));
}
void wl_user_mouse(int x, int y, int b, int wheel)
{
    int pressed = b & ~prev_buttons, released = prev_buttons & ~b;
    prev_buttons = b;
    /* dragging a window by its caption */
    if (drag_on) {
        win_t *w = WP(drag_hwnd);
        if (!w || !(b & 1)) drag_on = 0;
        else { w->x = x - drag_dx; w->y = y - drag_dy; wl_ui_dirty(); }
        if (!drag_on && w) { int l, t; client_off(w, &l, &t); post(w->hwnd, WM_MOVE, 0, MKLONG(w->x + l, w->y + t)); }
        return;
    }
    /* open dropdowns take the mouse */
    if (nov) {
        int k = -1;
        for (int i = nov - 1; i >= 0; i--) if (x >= ov[i].x && y >= ov[i].y && x < ov[i].x + ov[i].w && y < ov[i].y + ov[i].h) { k = i; break; }
        if (k >= 0) {
            overlay_t *o = &ov[k];
            int top, idx;
            if (o->kind == 1) idx = menu_item_at(o, y, &top);
            else { win_t *c = WP(o->owner); idx = c ? c->topidx + (y - o->y - 1) / 16 : -1; if (c && idx >= c->nitems) idx = -1; top = 0; }
            if (idx != o->hover) { o->hover = idx; wl_ui_dirty(); }
            if (o->kind == 1 && idx >= 0) {
                mitem_t *it = &o->m->it[idx];
                if (it->sub && k == nov - 1 && !(it->flags & 3)) open_menu_overlay(it->sub, o->owner, o->x + o->w - 4, top - 2);
                else if (!it->sub && k < nov - 1) close_overlays(k + 1);
            }
            if (released & 1 || pressed & 1) {
                if (o->kind == 2 && idx >= 0 && (released & 1)) {
                    win_t *c = WP(o->owner);
                    if (c) { c->cursel = idx; set_text(c, c->items[idx].text); invalidate(c, 0, 0); post(c->parent, WM_COMMAND, MKLONG(c->id, 1), c->hwnd); post(c->parent, WM_COMMAND, MKLONG(c->id, 9), c->hwnd); }
                    close_overlays(0);
                } else if (o->kind == 1 && idx >= 0 && (released & 1)) {
                    mitem_t *it = &o->m->it[idx];
                    if (!it->sub && !(it->flags & 3) && !(it->flags & 0x800)) { post(o->owner, WM_COMMAND, it->id & 0xFFFF, 0); close_overlays(0); }
                }
            }
            return;
        }
        if (pressed) {
            /* a click on the menu bar of the same window toggles, elsewhere closes */
            close_overlays(0);
            win_t *t = top_at(x, y);
            if (t && t->menu) {
                int l, tt; client_off(t, &l, &tt);
                int mby = t->y + border_of(t) + caption_of(t);
                if (y >= mby && y < mby + 20) return;
            }
            return;
        }
        return;
    }
    win_t *cap = WP(capture);
    if (cap) {
        UINT m = WM_MOUSEMOVE;
        if (pressed & 1) m = WM_LBUTTONDOWN; else if (released & 1) m = WM_LBUTTONUP;
        else if (pressed & 2) m = WM_RBUTTONDOWN; else if (released & 2) m = WM_RBUTTONUP;
        post_mouse(cap, m, x, y, b);
        if (m != WM_MOUSEMOVE && (pressed | released) & ~1 & ~2) { }
        return;
    }
    win_t *t = top_at(x, y);
    if (!t) { if (pressed & 1) { /* click on the empty desktop */ } return; }
    if (wheel) {
        win_t *f = WP(focus) ? WP(focus) : t;
        u32 mk = (b & 1) | (b & 2) | (wl_vk_down[0x10] ? 4 : 0) | (wl_vk_down[0x11] ? 8 : 0);
        post(f->hwnd, WM_MOUSEWHEEL, MKLONG(mk, (u32)(-wheel * 120)), MKLONG(x, y));
    }
    if (t->style & WS_DISABLED) {
        if (pressed) {
            api->beep(400, 40);
            for (int i = nz - 1; i >= 0; i--) { win_t *w = WP(z[i]); if (w && w->owner == t->hwnd && (w->style & WS_VISIBLE)) { pending_activate = w->hwnd; zlist_top(w->hwnd); break; } }
        }
        return;
    }
    if (pressed && t->hwnd != active) { pending_activate = t->hwnd; zlist_top(t->hwnd); }
    int cx, cy; client_origin(t, &cx, &cy);
    int cw, ch; client_size(t, &cw, &ch);
    int in_client = x >= cx && y >= cy && x < cx + cw && y < cy + ch;
    if (!in_client) {
        if (!(pressed & 1)) return;
        int b0 = border_of(t), capy = t->y + b0, caph = caption_of(t);
        if (caph && y >= capy && y < capy + caph) {
            int bx = t->x + t->w - b0 - 18;
            if ((t->style & WS_SYSMENU) && x >= bx && x < bx + 16) { post(t->hwnd, WM_SYSCOMMAND, 0xF060, MKLONG(x, y)); return; }
            if (!(t->style & WS_MAXIMIZE)) { drag_on = 1; drag_hwnd = t->hwnd; drag_dx = x - t->x; drag_dy = y - t->y; }
            return;
        }
        if (t->menu && y >= capy + caph && y < capy + caph + 20) {
            int ix, i = menubar_hit(t, x, &ix);
            if (i >= 0) {
                mitem_t *it = &t->menu->it[i];
                if (it->sub && !(it->flags & 3)) open_menu_overlay(it->sub, t->hwnd, ix, capy + caph + 20);
                else if (!(it->flags & 3)) post(t->hwnd, WM_COMMAND, it->id & 0xFFFF, 0);
            }
        }
        return;
    }
    win_t *w = hit_child(t, x, y);
    if (w->style & WS_DISABLED) return;
    if (pressed & 1) {
        u32 now = wl_now();
        int dbl = (w->cls && (w->cls->style & 8)) && last_click_hwnd == w->hwnd && now - last_click_time < 500 &&
                  x - last_click_x < 5 && last_click_x - x < 5 && y - last_click_y < 5 && last_click_y - y < 5;
        post_mouse(w, dbl ? WM_LBUTTONDBLCLK : WM_LBUTTONDOWN, x, y, b);
        last_click_time = dbl ? 0 : now; last_click_hwnd = w->hwnd; last_click_x = x; last_click_y = y;
    }
    if (released & 1) post_mouse(w, WM_LBUTTONUP, x, y, b);
    if (pressed & 2) post_mouse(w, WM_RBUTTONDOWN, x, y, b);
    if (released & 2) { post_mouse(w, WM_RBUTTONUP, x, y, b); int ccx, ccy; client_origin(w, &ccx, &ccy); (void)ccx; (void)ccy; post(w->hwnd, 0x7B, w->hwnd, MKLONG(x, y)); }
    if (pressed & 4) post_mouse(w, WM_MBUTTONDOWN, x, y, b);
    if (released & 4) post_mouse(w, WM_MBUTTONUP, x, y, b);
    if (!pressed && !released && !wheel) post_mouse(w, WM_MOUSEMOVE, x, y, b);
}

/* ---------------------------------------------------------- compose -- */
static void draw_frame(wl_surf_t *S, win_t *w)
{
    RECT clip = { 0, 0, S->w, S->h };
    int b = border_of(w), cap = caption_of(w);
    int x = w->x, y = w->y;
    if (b >= 3) {
        wl_fill(S, &clip, x, y, w->w, w->h, 0xC0C0C0);
        wl_frame3d(S, &clip, x, y, w->w, w->h, 0);
    } else if (b == 1) {
        wl_fill(S, &clip, x, y, w->w, 1, 0); wl_fill(S, &clip, x, y + w->h - 1, w->w, 1, 0);
        wl_fill(S, &clip, x, y, 1, w->h, 0); wl_fill(S, &clip, x + w->w - 1, y, 1, w->h, 0);
    }
    if (cap) {
        int act = w->hwnd == active;
        u32 c1 = act ? 0x000080 : 0x808080, c2 = act ? 0x1084D0 : 0xB5B5B5;
        int cw = w->w - 2 * b;
        for (int i = 0; i < cw; i++) {
            u32 r = (((c1 >> 16) & 255) * (cw - i) + ((c2 >> 16) & 255) * i) / (cw ? cw : 1);
            u32 g = (((c1 >> 8) & 255) * (cw - i) + ((c2 >> 8) & 255) * i) / (cw ? cw : 1);
            u32 bl = ((c1 & 255) * (cw - i) + (c2 & 255) * i) / (cw ? cw : 1);
            wl_fill(S, &clip, x + b + i, y + b, 1, cap - 1, r << 16 | g << 8 | bl);
        }
        const char *t = w->text ? w->text : "";
        int maxc = (cw - 30) / 8; if (maxc < 0) maxc = 0;
        int n = (int)wl_strlen(t); if (n > maxc) n = maxc;
        RECT tc = { x + b, y + b, x + b + cw - 22, y + b + cap };
        if (tc.right > S->w) tc.right = S->w;
        wl_text(S, &tc, x + b + 4, y + b + 1, t, n, act ? 0xFFFFFF : 0xC0C0C0, 1, 1);
        if (w->style & WS_SYSMENU) {
            int bx = x + w->w - b - 18, by = y + b + 2;
            wl_fill(S, &clip, bx, by, 16, 14, 0xC0C0C0);
            wl_frame3d(S, &clip, bx, by, 16, 14, 0);
            for (int i = 0; i < 6; i++) { wl_fill(S, &clip, bx + 4 + i, by + 3 + i, 2, 1, 0); wl_fill(S, &clip, bx + 10 - i, by + 3 + i, 2, 1, 0); }
        }
    }
    if (w->menu) {
        int my = y + b + cap, mx = x + b + 4;
        wl_fill(S, &clip, x + b, my, w->w - 2 * b, 20, 0xC0C0C0);
        int open_ix = -1;
        if (nov && ov[0].owner == w->hwnd && ov[0].kind == 1) for (int i = 0; i < w->menu->n; i++) if (w->menu->it[i].sub == ov[0].m) open_ix = i;
        for (int i = 0; i < w->menu->n; i++) {
            char t[64]; strip_amp(t, w->menu->it[i].text, 64, 0);
            int tw = (int)wl_strlen(t) * 8 + 16;
            if (i == open_ix) wl_frame3d(S, &clip, mx, my + 1, tw, 18, 1);
            wl_text(S, &clip, mx + 8, my + 2, t, (int)wl_strlen(t), (w->menu->it[i].flags & 3) ? 0x808080 : 0, 1, 1);
            mx += tw;
        }
    }
}
static void draw_overlay(wl_surf_t *S, overlay_t *o)
{
    RECT clip = { 0, 0, S->w, S->h };
    wl_fill(S, &clip, o->x, o->y, o->w, o->h, o->kind == 1 ? 0xC0C0C0 : 0xFFFFFF);
    if (o->kind == 1) {
        wl_frame3d(S, &clip, o->x, o->y, o->w, o->h, 0);
        int y = o->y + 2;
        for (int i = 0; i < o->m->n; i++) {
            mitem_t *it = &o->m->it[i];
            if (it->flags & 0x800) { wl_fill(S, &clip, o->x + 3, y + 3, o->w - 6, 1, 0x808080); wl_fill(S, &clip, o->x + 3, y + 4, o->w - 6, 1, 0xFFFFFF); y += 8; continue; }
            int hov = i == o->hover;
            if (hov) wl_fill(S, &clip, o->x + 3, y, o->w - 6, 20, 0x000080);
            u32 fg = (it->flags & 3) ? 0x808080 : hov ? 0xFFFFFF : 0;
            char t[64], acc[24]; strip_amp(t, it->text, 64, acc);
            wl_text(S, &clip, o->x + 22, y + 2, t, (int)wl_strlen(t), fg, 1, 1);
            if (acc[0]) wl_text(S, &clip, o->x + o->w - 12 - (int)wl_strlen(acc) * 8, y + 2, acc, (int)wl_strlen(acc), fg, 1, 1);
            if (it->flags & 8) { for (int k = 0; k < 4; k++) wl_fill(S, &clip, o->x + 7 + k, y + 9 + k, 1, 2, fg); for (int k = 0; k < 6; k++) wl_fill(S, &clip, o->x + 11 + k, y + 12 - k, 1, 2, fg); }
            if (it->sub) for (int k = 0; k < 4; k++) wl_fill(S, &clip, o->x + o->w - 12 + k, y + 6 + k, 1, 8 - 2 * k, fg);
            y += 20;
        }
    } else {
        win_t *c = WP(o->owner);
        wl_fill(S, &clip, o->x, o->y, o->w, 1, 0); wl_fill(S, &clip, o->x, o->y + o->h - 1, o->w, 1, 0);
        wl_fill(S, &clip, o->x, o->y, 1, o->h, 0); wl_fill(S, &clip, o->x + o->w - 1, o->y, 1, o->h, 0);
        if (!c) return;
        int rows = (o->h - 2) / 16;
        for (int r = 0; r < rows && c->topidx + r < c->nitems; r++) {
            int i = c->topidx + r, hov = i == o->hover;
            if (hov) wl_fill(S, &clip, o->x + 1, o->y + 1 + r * 16, o->w - 2, 16, 0x000080);
            const char *t = c->items[i].text;
            RECT tc = { o->x + 1, o->y, o->x + o->w - 1, o->y + o->h };
            wl_text(S, &tc, o->x + 3, o->y + 1 + r * 16, t, (int)wl_strlen(t), hov ? 0xFFFFFF : 0, 1, 1);
        }
    }
}
void wl_user_compose(wl_surf_t *S)
{
    for (int i = 0; i < nz; i++) {
        win_t *w = WP(z[i]);
        if (!w || !(w->style & WS_VISIBLE)) continue;
        draw_frame(S, w);
        ensure_buf(w);
        if (!w->buf) continue;
        int cx, cy; client_origin(w, &cx, &cy);
        for (int y = 0; y < w->bh; y++) {
            int sy = cy + y;
            if (sy < 0 || sy >= S->h) continue;
            int x0 = cx < 0 ? -cx : 0, x1 = w->bw;
            if (cx + x1 > S->w) x1 = S->w - cx;
            if (x1 <= x0) continue;
            memcpy(S->pix + sy * S->stride + cx + x0, w->buf + y * w->bw + x0, (size_t)(x1 - x0) * 4);
        }
    }
    /* the caret, blinking */
    win_t *cw = WP(caret.hwnd);
    if (cw && caret.shown && is_visible(cw) && caret.hwnd == focus && ((api->ms() / 500) & 1)) {
        int cx, cy; client_origin(cw, &cx, &cy);
        for (int y = 0; y < caret.h; y++) for (int x = 0; x < caret.w; x++) {
            int sx = cx + caret.x + x, sy = cy + caret.y + y;
            if (sx >= 0 && sy >= 0 && sx < S->w && sy < S->h) S->pix[sy * S->stride + sx] ^= 0xFFFFFF;
        }
    }
    for (int i = 0; i < nov; i++) draw_overlay(S, &ov[i]);
    if (caret.hwnd && caret.shown) wl_ui_dirty();       /* keep blinking */
}

#define E(n) { #n, (void *)u_##n }
#define EA(n, f) { n, (void *)f }
const wl_export_t wl_exp_user[] = {
    E(RegisterClassA), E(RegisterClassW), E(RegisterClassExA), E(RegisterClassExW), E(UnregisterClassA), EA("UnregisterClassW", u_UnregisterClassA),
    E(GetClassInfoA), E(GetClassInfoW), E(GetClassInfoExA), E(GetClassInfoExW), E(GetClassNameA), E(GetClassNameW),
    E(GetClassLongA), EA("GetClassLongW", u_GetClassLongA), E(SetClassLongA), EA("SetClassLongW", u_SetClassLongA),
    EA("GetClassLongPtrA", u_GetClassLongA), EA("GetClassLongPtrW", u_GetClassLongA), EA("SetClassLongPtrA", u_SetClassLongA), EA("SetClassLongPtrW", u_SetClassLongA),
    EA("GetClassWord", u_GetClassLongA),
    E(CreateWindowExA), E(CreateWindowExW), E(DestroyWindow), E(ShowWindow), E(ShowWindowAsync), E(UpdateWindow), E(MoveWindow), E(SetWindowPos),
    E(BeginDeferWindowPos), E(DeferWindowPos), E(EndDeferWindowPos),
    E(GetWindowRect), E(GetClientRect), E(ClientToScreen), E(ScreenToClient), E(MapWindowPoints), E(AdjustWindowRect), E(AdjustWindowRectEx),
    E(AdjustWindowRectExForDpi),
    E(GetWindowLongA), EA("GetWindowLongW", u_GetWindowLongA), EA("SetWindowLongA", u_SetWindowLongA), E(SetWindowLongW),
    EA("GetWindowLongPtrA", u_GetWindowLongA), EA("GetWindowLongPtrW", u_GetWindowLongA), EA("SetWindowLongPtrA", u_SetWindowLongA), EA("SetWindowLongPtrW", u_SetWindowLongW),
    E(GetWindowWord), E(SetWindowWord),
    E(SetWindowTextA), E(SetWindowTextW), E(GetWindowTextA), E(GetWindowTextW), E(GetWindowTextLengthA), EA("GetWindowTextLengthW", u_GetWindowTextLengthA),
    E(InternalGetWindowText),
    E(GetParent), E(SetParent), E(GetAncestor), E(GetDesktopWindow), E(GetWindow), E(GetTopWindow), E(IsWindow), E(IsWindowVisible),
    E(IsWindowEnabled), E(IsWindowUnicode), E(IsChild), E(IsIconic), E(IsZoomed), E(EnableWindow), E(GetForegroundWindow), E(GetActiveWindow),
    E(SetForegroundWindow), E(SetActiveWindow), E(BringWindowToTop), E(SetFocus), E(GetFocus), E(SetCapture), E(ReleaseCapture), E(GetCapture),
    E(GetDlgItem), E(GetDlgCtrlID), E(SetDlgItemTextA), E(SetDlgItemTextW), E(GetDlgItemTextA), E(GetDlgItemTextW), E(SetDlgItemInt),
    E(GetDlgItemInt), E(CheckDlgButton), E(IsDlgButtonChecked), E(CheckRadioButton), E(SendDlgItemMessageA), E(SendDlgItemMessageW),
    E(GetNextDlgTabItem), E(GetNextDlgGroupItem), E(MapDialogRect), E(GetDialogBaseUnits), E(EndDialog),
    E(EnumWindows), E(EnumChildWindows), E(EnumThreadWindows), EA("EnumDesktopWindows", u_EnumThreadWindows),
    E(FindWindowA), E(FindWindowW), E(FindWindowExA), E(WindowFromPoint), E(ChildWindowFromPoint), E(ChildWindowFromPointEx),
    EA("RealChildWindowFromPoint", u_ChildWindowFromPoint),
    E(IsMenu), E(GetWindowThreadProcessId), E(SetPropA), E(GetPropA), E(RemovePropA), E(SetPropW), E(GetPropW), E(RemovePropW),
    E(GetWindowPlacement), E(SetWindowPlacement), E(GetWindowInfo), E(FlashWindow), EA("FlashWindowEx", u_FlashWindow), E(GetLastActivePopup),
    E(PostMessageA), EA("PostMessageW", u_PostMessageA), E(PostThreadMessageA), EA("PostThreadMessageW", u_PostThreadMessageA),
    E(SendMessageA), E(SendMessageW), E(SendMessageTimeoutA), E(SendMessageTimeoutW), E(SendNotifyMessageA), EA("SendNotifyMessageW", u_SendMessageW),
    E(PostQuitMessage), E(GetMessageA), EA("GetMessageW", u_GetMessageA), E(PeekMessageA), EA("PeekMessageW", u_PeekMessageA),
    E(WaitMessage), E(MsgWaitForMultipleObjects), E(MsgWaitForMultipleObjectsEx), E(TranslateMessage), E(DispatchMessageA), E(DispatchMessageW),
    E(DefWindowProcA), E(DefWindowProcW), E(DefDlgProcA), E(DefDlgProcW), E(CallWindowProcA), E(CallWindowProcW),
    E(GetMessageTime), E(GetMessagePos), E(GetMessageExtraInfo), E(GetQueueStatus), E(GetInputState), E(InSendMessage), E(ReplyMessage),
    E(IsDialogMessageA), EA("IsDialogMessageW", u_IsDialogMessageA), EA("IsDialogMessage", u_IsDialogMessageA),
    E(RegisterWindowMessageA), E(RegisterWindowMessageW), E(SetWindowsHookExA), EA("SetWindowsHookExW", u_SetWindowsHookExA),
    E(UnhookWindowsHookEx), E(CallNextHookEx),
    E(SetTimer), E(KillTimer), EA("SetCoalescableTimer", u_SetCoalescableTimer),
    E(BeginPaint), E(EndPaint), E(InvalidateRect), E(InvalidateRgn), E(ValidateRect), E(ValidateRgn), E(GetUpdateRect), E(GetUpdateRgn),
    E(RedrawWindow), E(LockWindowUpdate), E(GetDC), E(GetDCEx), E(GetWindowDC), E(ReleaseDC), E(WindowFromDC), E(GetSysColor), E(GetSysColorBrush),
    E(SetSysColors), E(FillRect), E(FrameRect), E(InvertRect), E(DrawFocusRect), E(DrawEdge), E(DrawFrameControl), E(DrawTextA), E(DrawTextW),
    E(DrawTextExA), E(DrawTextExW), E(TabbedTextOutA), E(GrayStringA), E(ScrollWindow), E(ScrollWindowEx), E(ScrollDC),
    E(SetRect), E(SetRectEmpty), E(CopyRect), E(InflateRect), E(OffsetRect), E(IsRectEmpty), E(EqualRect), E(PtInRect), E(IntersectRect),
    E(UnionRect), E(SubtractRect),
    E(GetKeyState), E(GetAsyncKeyState), E(GetKeyboardState), E(SetKeyboardState), E(MapVirtualKeyA), EA("MapVirtualKeyW", u_MapVirtualKeyA),
    E(MapVirtualKeyExA), EA("MapVirtualKeyExW", u_MapVirtualKeyExA), E(VkKeyScanA), EA("VkKeyScanW", u_VkKeyScanA), E(GetKeyNameTextA),
    E(GetKeyboardLayout), E(GetKeyboardType), E(ToAscii), EA("ToAsciiEx", u_ToAscii), E(keybd_event), E(GetCursorPos), E(SetCursorPos),
    E(GetPhysicalCursorPos), E(ShowCursor), E(SetCursor), E(GetCursor), E(ClipCursor), E(GetClipCursor), E(TrackMouseEvent),
    EA("_TrackMouseEvent", u_TrackMouseEvent), E(GetDoubleClickTime), E(SwapMouseButton), E(DragDetect),
    E(CreateCaret), E(DestroyCaret), E(ShowCaret), E(HideCaret), E(SetCaretPos), E(GetCaretPos), E(SetCaretBlinkTime), E(GetCaretBlinkTime),
    E(LoadStringA), E(LoadStringW), E(LoadBitmapA), E(LoadBitmapW), E(LoadIconA), E(LoadIconW), E(LoadCursorA), E(LoadCursorW),
    E(LoadCursorFromFileA), E(LoadImageA), E(LoadImageW), E(CopyImage), E(DestroyIcon), E(DestroyCursor), E(CreateIconIndirect),
    E(CreateIconFromResourceEx), E(GetIconInfo), E(DrawIcon), E(DrawIconEx),
    E(CreateMenu), E(CreatePopupMenu), E(DestroyMenu), E(AppendMenuA), E(AppendMenuW), E(InsertMenuA), E(InsertMenuW), E(ModifyMenuA),
    E(ModifyMenuW), E(RemoveMenu), E(DeleteMenu), E(EnableMenuItem), E(CheckMenuItem), E(CheckMenuRadioItem), E(GetMenuState),
    E(GetMenuItemCount), E(GetMenuItemID), E(GetSubMenu), E(GetMenuStringA), E(SetMenuItemInfoA), EA("SetMenuItemInfoW", u_SetMenuItemInfoA),
    E(GetMenuItemInfoA), E(InsertMenuItemA), E(SetMenu), E(GetMenu), E(DrawMenuBar), E(GetSystemMenu), E(SetMenuDefaultItem),
    E(GetMenuCheckMarkDimensions), E(LoadMenuA), E(LoadMenuW), E(LoadMenuIndirectA), E(TrackPopupMenu), E(TrackPopupMenuEx),
    E(LoadAcceleratorsA), E(LoadAcceleratorsW), E(CreateAcceleratorTableA), EA("CreateAcceleratorTableW", u_CreateAcceleratorTableA),
    E(DestroyAcceleratorTable), E(TranslateAcceleratorA), EA("TranslateAcceleratorW", u_TranslateAcceleratorA), EA("TranslateAccelerator", u_TranslateAcceleratorA),
    E(DialogBoxParamA), E(DialogBoxParamW), E(DialogBoxIndirectParamA), E(DialogBoxIndirectParamW), E(CreateDialogParamA), E(CreateDialogParamW),
    E(CreateDialogIndirectParamA), E(CreateDialogIndirectParamW), E(MessageBoxA), E(MessageBoxW), E(MessageBoxExA), E(MessageBoxExW),
    E(MessageBoxIndirectA), E(MessageBoxTimeoutA),
    E(SetScrollInfo), E(GetScrollInfo), E(SetScrollPos), E(GetScrollPos), E(SetScrollRange), E(GetScrollRange), E(ShowScrollBar), E(EnableScrollBar),
    E(GetSystemMetrics), E(GetSystemMetricsForDpi), E(SystemParametersInfoA), E(SystemParametersInfoW), E(MessageBeep), E(SetProcessDPIAware),
    E(SetProcessDpiAwarenessContext), E(GetDpiForWindow), E(GetDpiForSystem), E(EnumDisplaySettingsA), EA("EnumDisplaySettingsW", u_EnumDisplaySettingsA),
    EA("EnumDisplaySettingsExA", u_EnumDisplaySettingsA),
    E(ChangeDisplaySettingsA), EA("ChangeDisplaySettingsW", u_ChangeDisplaySettingsA), E(ChangeDisplaySettingsExA), EA("ChangeDisplaySettingsExW", u_ChangeDisplaySettingsExA),
    E(EnumDisplayDevicesA), EA("EnumDisplayDevicesW", u_EnumDisplayDevicesA), E(MonitorFromWindow), E(MonitorFromPoint), E(MonitorFromRect),
    E(GetMonitorInfoA), EA("GetMonitorInfoW", u_GetMonitorInfoA), E(EnumDisplayMonitors), E(ExitWindowsEx), E(GetProcessWindowStation),
    E(GetThreadDesktop), E(GetUserObjectInformationA), EA("GetUserObjectInformationW", u_GetUserObjectInformationA), E(RegisterHotKey), E(UnregisterHotKey),
    E(GetGUIThreadInfo), E(AttachThreadInput), E(WaitForInputIdle), E(AllowSetForegroundWindow), E(LockSetForegroundWindow), E(SetWindowRgn),
    E(SetLayeredWindowAttributes), E(UpdateLayeredWindow), E(RegisterPowerSettingNotification), E(RegisterDeviceNotificationA),
    EA("RegisterDeviceNotificationW", u_RegisterDeviceNotificationA), EA("UnregisterDeviceNotification", u_DestroyIcon), E(GetRawInputData), E(RegisterRawInputDevices),
    E(GetRawInputDeviceList), E(IsWow64Message), E(IsHungAppWindow), E(ShowOwnedPopups), E(OpenIcon), E(CloseWindow), E(GetShellWindow),
    E(GetComboBoxInfo), E(SetWindowContextHelpId), E(WinHelpA),
    E(IsCharAlphaA), E(IsCharAlphaNumericA), E(IsCharUpperA), E(IsCharLowerA), E(IsCharAlphaW), E(IsCharAlphaNumericW), E(CharUpperA), E(CharLowerA),
    E(CharUpperW), E(CharLowerW), E(CharUpperBuffA), E(CharLowerBuffA), E(CharUpperBuffW), E(CharLowerBuffW), E(CharNextA), E(CharPrevA),
    E(CharNextW), E(CharPrevW), E(CharToOemA), E(OemToCharA), E(CharToOemBuffA), E(OemToCharBuffA), EA("AnsiToOem", u_CharToOemA), EA("OemToAnsi", u_OemToCharA),
    E(wsprintfA), E(wsprintfW), E(wvsprintfA), E(wvsprintfW),
    E(OpenClipboard), E(CloseClipboard), E(EmptyClipboard), E(IsClipboardFormatAvailable), E(GetClipboardData), E(SetClipboardData),
    E(CountClipboardFormats), E(EnumClipboardFormats), E(GetClipboardOwner), E(RegisterClipboardFormatA), EA("RegisterClipboardFormatW", u_RegisterClipboardFormatA),
    E(GetClipboardSequenceNumber),
    { 0, 0 }
};
