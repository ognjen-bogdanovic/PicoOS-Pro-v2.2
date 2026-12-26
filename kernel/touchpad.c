#include <touchpad.h>

/* See include/touchpad.h. Everything is integer arithmetic; positions are
 * kept in 1/16 mm so that "5 mm" means the same on every laptop. */

#define TAP_MS          200     /* longest touch that still counts as a tap   */
#define TAP_MOVE        40      /* 2.5 mm: more travel than this is not a tap */
#define TAPDRAG_MS      220     /* second touch within this = drag            */
#define CLICK_HOLD_MS   40      /* how long a right/middle tap stays pressed  */
#define REPRESS_MS      25      /* gap between the two clicks of a double tap */
#define JUMP16          480     /* 30 mm in one frame: a glitch, not a finger */
#define SCROLL_START    48      /* 3 mm of two-finger travel starts a scroll  */
#define SCROLL_STEP     64      /* 4 mm per wheel click                       */
#define TYPING_MS       350

static volatile u32 last_key_ms;
static volatile int key_seen;

void tp_typing(u32 now_ms) { last_key_ms = now_ms; key_seen = 1; }
int  tp_typing_now(u32 now_ms) { return key_seen && (u32)(now_ms - last_key_ms) < TYPING_MS; }

static int iabs(int v) { return v < 0 ? -v : v; }

void tp_setup(tp_t *t, int xmax, int ymax, int w_mm, int h_mm, int clickpad,
              void (*out)(int, int, int, int))
{
    memset(t, 0, sizeof *t);
    if (xmax < 1) xmax = 1;
    if (ymax < 1) ymax = 1;
    if (w_mm < 20 || w_mm > 400) w_mm = 100;            /* unknown: assume 100 mm wide */
    if (h_mm < 15 || h_mm > 300) h_mm = (w_mm * ymax) / xmax;
    if (h_mm < 15) h_mm = 15;
    t->xmax = xmax; t->ymax = ymax;
    t->w16 = w_mm * 16; t->h16 = h_mm * 16;
    t->clickpad = clickpad;
    t->tap_enabled = 1;
    t->out = out;
}

/* pointer gain: pixels per mm (8.8 fixed point) as a function of finger speed */
static int gain88(int mm_per_s)
{
    int v = mm_per_s;
    if (v < 40) v = 40;
    if (v > 400) v = 400;
    return 7 * 256 + ((v - 40) * 11 * 256) / 360;       /* 7 .. 18 px/mm */
}

static void send(tp_t *t, int dx, int dy, int wheel)
{
    int b = t->phys_on | t->tap_btn;
    t->last_btn = b;
    if (t->out) t->out(dx, dy, wheel, b);
}

static tp_track_t *find(tp_t *t, int id)
{
    for (int i = 0; i < TP_MAXTRACK; i++)
        if (t->tr[i].active && t->tr[i].id == id) return &t->tr[i];
    return NULL;
}

static tp_track_t *add(tp_t *t, int id)
{
    for (int i = 0; i < TP_MAXTRACK; i++)
        if (!t->tr[i].active) {
            memset(&t->tr[i], 0, sizeof t->tr[i]);
            t->tr[i].active = 1; t->tr[i].id = id;
            return &t->tr[i];
        }
    return NULL;
}

static int in_bottom_right(tp_t *t, tp_track_t *k)
{
    return k->y > (t->h16 * 8) / 10 && k->x > (t->w16 * 55) / 100;
}

/* ---- timeouts: releases and the second half of a double tap ------------- */
void tp_poll(tp_t *t, u32 now)
{
    if (t->tap_state == 1 && (i32)(now - t->tap_deadline) >= 0) {   /* nobody touched again: the click ends */
        t->tap_btn &= ~1; t->tap_state = 0;
        send(t, 0, 0, 0);
    }
    if (t->tap_state == 2 && (i32)(now - t->press_at) >= 0) {       /* re-press for the drag */
        if (t->nfing > 0) { t->tap_btn |= 1; t->tap_state = 3; send(t, 0, 0, 0); }
        else { t->tap_state = 0; }
    }
    if (t->release_at && (i32)(now - t->release_at) >= 0) {         /* right / middle / quick second click */
        t->release_at = 0; t->tap_btn = 0;
        send(t, 0, 0, 0);
    }
}

static void do_tap(tp_t *t, u32 now, int fingers)
{
    if (fingers == 1) {
        t->tap_btn = 1; t->tap_state = 1; t->tap_deadline = now + TAPDRAG_MS;
        send(t, 0, 0, 0);
    } else {
        t->tap_btn = fingers == 2 ? 2 : 4;
        t->release_at = now + CLICK_HOLD_MS;
        send(t, 0, 0, 0);
    }
}

void tp_frame(tp_t *t, u32 now, const tp_contact_t *c, int n, int phys)
{
    int typing = tp_typing_now(now);
    int i;

    /* 1. match contacts to tracks ------------------------------------- */
    for (i = 0; i < TP_MAXTRACK; i++) t->tr[i].seen = 0;
    for (i = 0; i < n; i++) {
        tp_track_t *k = find(t, c[i].id);
        int mx = (int)(((i32)c[i].x * t->w16) / t->xmax);
        int my = (int)(((i32)c[i].y * t->h16) / t->ymax);
        if (!k) {
            k = add(t, c[i].id);
            if (!k) continue;
            k->px = k->sx = mx; k->py = k->sy = my;
            if (t->w16 >= 90 * 16 && (mx < (t->w16 * 6) / 100 || mx > (t->w16 * 94) / 100)) k->edge = 1;
        } else { k->px = k->x; k->py = k->y; }
        k->x = mx; k->y = my; k->palm = c[i].palm; k->seen = 1;
        if (k->edge && (iabs(mx - k->sx) > 12 * 16 || iabs(my - k->sy) > 12 * 16) &&
            mx > (t->w16 * 10) / 100 && mx < (t->w16 * 90) / 100) k->edge = 0;
    }
    for (i = 0; i < TP_MAXTRACK; i++)
        if (t->tr[i].active && !t->tr[i].seen) t->tr[i].active = 0;

    /* 2. count usable fingers ----------------------------------------- */
    int nf = 0, idx[TP_MAXTRACK];
    for (i = 0; i < TP_MAXTRACK; i++)
        if (t->tr[i].active && !t->tr[i].palm && !t->tr[i].edge) idx[nf++] = i;
    t->prev_nfing = t->nfing; t->nfing = nf;
    if (nf != t->prev_nfing) t->settle = 1;

    /* 3. touch sequences (for taps) ----------------------------------- */
    if (nf > 0 && !t->seq_on) {
        t->seq_on = 1; t->seq_start = now; t->seq_max_fingers = nf; t->seq_moved = 0;
        t->seq_scrolled = t->seq_clicked = 0; t->seq_typing = typing;
        t->scroll_acc = 0; t->remx = t->remy = 0;
        if (t->tap_state == 1) {                         /* second touch: drag, after a short release */
            t->tap_btn &= ~1; t->tap_state = 2; t->press_at = now + REPRESS_MS;
            send(t, 0, 0, 0);
        }
    }
    if (nf > t->seq_max_fingers) t->seq_max_fingers = nf;

    /* 4. physical button (clickpad) ----------------------------------- */
    int down_edge = (phys & 1) && !(t->phys_in & 1);
    int up_edge   = !(phys & 1) && (t->phys_in & 1);
    if (t->clickpad) {
        if (down_edge) {
            int b = 1;
            if (nf >= 3) b = 4;
            else if (nf == 2) b = 2;
            else if (nf == 1 && in_bottom_right(t, &t->tr[idx[0]])) b = 2;
            t->phys_latched = b; t->phys_on = b; t->seq_clicked = 1;
            if (t->tap_state == 1 || t->tap_state == 2 || t->tap_state == 3) { t->tap_btn = 0; t->tap_state = 0; }
        } else if (up_edge) { t->phys_on = 0; t->phys_latched = 0; }
        t->phys_on = (phys & 1) ? t->phys_latched : 0;
        t->phys_on |= phys & 6;                      /* separate hardware buttons, if any */
    } else {
        t->phys_on = phys & 7;
        if (phys) t->seq_clicked = 1;
    }
    t->phys_in = phys;

    /* 5. motion / scroll ---------------------------------------------- */
    int dx = 0, dy = 0, wheel = 0;
    int dragging = t->tap_state == 3 || t->phys_on;
    if (t->settle) {
        t->settle = 0;
    } else if (nf == 1 && (!typing || dragging)) {
        tp_track_t *k = &t->tr[idx[0]];
        int ddx = k->x - k->px, ddy = k->y - k->py;
        if (iabs(ddx) < JUMP16 && iabs(ddy) < JUMP16) {
            int dist = iabs(ddx) + iabs(ddy);
            t->seq_moved += dist;
            u32 dt = now - t->last_move_ms;
            if (dt < 4) dt = 4;
            if (dt > 40) dt = 40;
            int mmps = (int)(((u32)dist * 1000u) / (16u * dt));
            int g = gain88(mmps);
            int totx = ddx * g + t->remx, toty = ddy * g + t->remy;
            dx = totx / 4096; t->remx = totx % 4096;
            dy = toty / 4096; t->remy = toty % 4096;
        }
    } else if (nf == 2 && !typing) {
        tp_track_t *a = &t->tr[idx[0]], *b = &t->tr[idx[1]];
        int ady = ((a->y - a->py) + (b->y - b->py)) / 2;
        int adx = ((a->x - a->px) + (b->x - b->px)) / 2;
        t->seq_moved += iabs(adx) + iabs(ady);
        if (iabs(ady) < JUMP16) {
            t->scroll_acc += ady;
            if (!t->seq_scrolled && iabs(t->scroll_acc) >= SCROLL_START) t->seq_scrolled = 1;
            if (t->seq_scrolled) {
                int steps = t->scroll_acc / SCROLL_STEP;
                if (steps) {
                    t->scroll_acc -= steps * SCROLL_STEP;
                    wheel = t->natural ? -steps : steps;
                }
            }
        }
    }
    t->last_move_ms = now;

    /* 6. end of a touch sequence: was it a tap? ------------------------ */
    if (nf == 0 && t->seq_on) {
        t->seq_on = 0;
        int quick = (now - t->seq_start) <= TAP_MS && t->seq_moved < TAP_MOVE;
        if (t->tap_state == 3) {                         /* drag ends */
            t->tap_btn &= ~1; t->tap_state = 0;
        } else if (t->tap_state == 2) {                  /* very quick double tap: click again */
            if (quick) { t->tap_btn = 1; t->tap_state = 0; t->release_at = now + CLICK_HOLD_MS; }
            else t->tap_state = 0;
        } else if (t->tap_enabled && quick && !t->seq_scrolled && !t->seq_clicked &&
                   !t->seq_typing && !typing && t->seq_max_fingers <= 3) {
            do_tap(t, now, t->seq_max_fingers);
            return;                                      /* do_tap already reported */
        }
    }

    tp_poll(t, now);
    send(t, dx, dy, wheel);
}
