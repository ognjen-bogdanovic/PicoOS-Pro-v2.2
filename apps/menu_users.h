/* menu_users.h -- user accounts, the login screen, lock / sign out and the
 * Accounts window. Included by menu.c (one translation unit).
 *
 * What this is, honestly: a login screen and separate desktops. Each account
 * has a name and a password (stored as a salted, iterated SHA-256, never in
 * clear text, in users.db), its own icon layout and its own desktop text
 * files. PicoOS has no kernel file permissions, so this does NOT stop a
 * program that runs on the machine from reading another account's files: it
 * keeps people out of each other's desktop, it is not disk encryption.
 * The File Explorer does hide an account's folder (C:\Users\<name>) from the
 * other standard users and only lets an administrator change it; it learns who is
 * signed in from the small file "session.usr" that session_publish() writes. That
 * is the File Explorer's rule, not a kernel permission.
 * Without any account the desktop simply starts (as a guest): accounts are made
 * with the user button of the Start menu. Without the PicoOS USB stick (ISO/CD
 * boot) accounts live in RAM only and are gone after a restart. */

#include "store_sha256.c"               /* store_sha256(data, len, out32) */

#define U_MAX  8
#define U_NAME 16
typedef struct { char name[U_NAME]; u8 id, flags, salt[8], hash[32], pad[6]; } uacc_t;   /* 64 bytes */
typedef struct { u8 magic[4]; u8 count, next_id, pad[2]; uacc_t u[U_MAX]; } udb_t;
#define UF_ADMIN 1
#define UF_NOPW  2

static udb_t udb;
static int u_locked = 1;                /* the login screen is up */
static int u_cur = -1;                  /* index into udb.u of the signed-in account, -1 = guest */
static int u_owner = -2;                /* who locked the screen (their windows stay open for them) */

/* forward declarations of things defined later in menu.c */
static void icon_defaults(void);
static void icon_layout_load(void);
static int  icon_layout_save(void);
static void paint_wallpaper(void);
static void power_action(int i);

/* ---- password hashing ---- */
static void pw_hash(const u8 *salt, const char *pw, u8 *out)
{
    u8 buf[80]; int pl = slen(pw);
    if (pl > 32) pl = 32;
    memcpy(buf, salt, 8); memcpy(buf + 8, pw, (size_t)pl);
    store_sha256(buf, (u32)(8 + pl), out);
    for (int i = 0; i < 1500; i++) {              /* slows down guessing */
        memcpy(buf, out, 32); memcpy(buf + 32, salt, 8); memcpy(buf + 40, pw, (size_t)pl);
        store_sha256(buf, (u32)(40 + pl), out);
    }
}

/* ---- the account file ---- */
static int udb_load(void)
{
    udb_t t;
    memset(&udb, 0, sizeof udb);
    if (api->fs_read("users.db", (char *)&t, sizeof t) != (int)sizeof t) return 0;
    if (t.magic[0] != 'P' || t.magic[1] != 'U' || t.magic[2] != 'S' || t.magic[3] != '1' || t.count > U_MAX) return 0;
    udb = t;
    return udb.count;
}
static int udb_save(void)                         /* 1 on the USB stick, 0 RAM only, -1 failed */
{
    char st[96];
    udb.magic[0] = 'P'; udb.magic[1] = 'U'; udb.magic[2] = 'S'; udb.magic[3] = '1';
    int usb = api->persistence && api->persistence(st, sizeof st) > 0;
    if (api->fs_write("users.db", (const char *)&udb, sizeof udb) != (int)sizeof udb) return -1;
    return usb ? 1 : 0;
}

static int u_name_ok(const char *n)
{
    int l = slen(n);
    if (l < 1 || l >= U_NAME || n[0] == ' ' || n[l - 1] == ' ') return 0;
    for (int i = 0; i < l; i++) {
        char c = n[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '_' || c == '-')) return 0;
    }
    return 1;
}
static int u_find(const char *n)
{
    for (int i = 0; i < udb.count; i++) if (txt_ieq(udb.u[i].name, n)) return i;
    return -1;
}
static int u_is_admin(int idx) { return idx >= 0 && idx < udb.count && (udb.u[idx].flags & UF_ADMIN); }
static int u_admins(void) { int n = 0; for (int i = 0; i < udb.count; i++) if (udb.u[i].flags & UF_ADMIN) n++; return n; }

static void u_set_pw(uacc_t *a, const char *pw)
{
    for (int i = 0; i < 8; i++) a->salt[i] = (u8)((api->rand() >> 3) ^ (api->ms() >> i));
    if (!pw[0]) { a->flags |= UF_NOPW; memset(a->hash, 0, 32); }
    else { a->flags &= (u8)~UF_NOPW; pw_hash(a->salt, pw, a->hash); }
}
static int u_check(int idx, const char *pw)       /* 1 = password right */
{
    uacc_t *a = &udb.u[idx];
    if (a->flags & UF_NOPW) return pw[0] == 0;
    u8 h[32], diff = 0;
    pw_hash(a->salt, pw, h);
    for (int i = 0; i < 32; i++) diff |= (u8)(h[i] ^ a->hash[i]);     /* no early exit */
    return diff == 0;
}
static int u_add(const char *name, const char *pw, int admin)
{
    if (udb.count >= U_MAX) return -1;
    uacc_t *a = &udb.u[udb.count];
    memset(a, 0, sizeof *a);
    scpy(a->name, name);
    if (!udb.next_id) udb.next_id = 1;
    a->id = udb.next_id++;
    a->flags = admin ? UF_ADMIN : 0;
    u_set_pw(a, pw);
    return udb.count++;
}
static void u_del(int idx)
{
    for (int i = idx; i + 1 < udb.count; i++) udb.u[i] = udb.u[i + 1];
    memset(&udb.u[udb.count - 1], 0, sizeof(uacc_t));
    udb.count--;
}

/* ---- per-account files ---- */
static int u_id(void) { return u_cur >= 0 ? udb.u[u_cur].id : 1; }
static char u_fbuf[16];
static const char *u_icon_file(void)               /* account 1 keeps the old desktop.icn */
{
    if (u_id() <= 1) return "desktop.icn";
    scpy(u_fbuf, "desk"); num(u_fbuf, u_id()); scat(u_fbuf, ".icn");
    return u_fbuf;
}
static char u_pbuf[8];
static const char *u_txt_prefix(void)              /* desktop text files of account N start with "uN-" */
{
    if (u_id() <= 1) return "";
    scpy(u_pbuf, "u"); num(u_pbuf, u_id()); scat(u_pbuf, "-");
    return u_pbuf;
}
static int txt_pfx_len(const char *n)
{
    if (n[0] == 'u' && n[1] >= '0' && n[1] <= '9') {
        int i = 1;
        while (n[i] >= '0' && n[i] <= '9') i++;
        if (n[i] == '-') return i + 1;
    }
    return 0;
}
static int txt_owned(const char *n)
{
    int pl = txt_pfx_len(n);
    if (u_id() <= 1) return pl == 0;
    const char *want = u_txt_prefix();
    int wl = slen(want);
    if (pl != wl) return 0;
    for (int i = 0; i < wl; i++) if (n[i] != want[i]) return 0;
    return 1;
}

/* ---- who is signed in: told to the File Explorer through "session.usr" ---- */
static char sess_last[64];
static void session_publish(void)
{
    char b[64];
    if (u_locked) scpy(b, "L");
    else if (u_cur < 0) scpy(b, "G");
    else { scpy(b, "U "); num(b, udb.u[u_cur].id); scat(b, (udb.u[u_cur].flags & UF_ADMIN) ? " 1 " : " 0 "); scat(b, udb.u[u_cur].name); }
    if (seq(b, sess_last)) return;                       /* unchanged: no write to the stick */
    if (api->fs_write("session.usr", b, (u32)slen(b)) == (int)slen(b)) scpy(sess_last, b);
}
/* every file whose name starts with `from` gets the prefix `to` instead; returns how many */
static int files_move_prefix(const char *from, const char *to)
{
    static char names[96][128];
    int fl = slen(from), cnt = 0;
    char n[128];
    for (int i = 0; cnt < 96 && api->fs_name(i, n, sizeof n); i++)
    {
        int k = 0; while (k < fl && n[k] == from[k]) k++;
        if (k == fl) scpy(names[cnt++], n);
    }
    if (!cnt) return 0;
    if (api->fs_batch) api->fs_batch(1);
    for (int i = 0; i < cnt; i++) {
        char t[128];
        if (slen(to) + slen(names[i] + fl) >= 127) continue;
        scpy(t, to); scat(t, names[i] + fl);
        if (api->fs_rename) api->fs_rename(names[i], t);
    }
    if (api->fs_batch) api->fs_batch(0);
    return cnt;
}
/* The first account inherits what the guest had (Documents, Downloads, ...), so
 * nothing is lost when the first account is made. */
static void home_adopt_guest_files(const char *name)
{
    static const char *const std[5] = { "Documents/", "Downloads/", "Pictures/", "Music/", "Videos/" };
    for (int k = 0; k < 5; k++) {
        char to[64]; scpy(to, "Users/"); scat(to, name); scat(to, "/"); scat(to, std[k]);
        while (files_move_prefix(std[k], to) >= 96) { }  /* more than one batch: again */
    }
}
static void home_make(const char *name)
{
    char m[64]; scpy(m, "Users/"); scat(m, name); scat(m, "/.folder");
    api->fs_write(m, "", 0);
}
/* a removed account's folder is kept for the administrators, under a name nobody can sign up with */
static void home_retire(const char *name, int id)
{
    char from[64], to[96];
    scpy(from, "Users/"); scat(from, name); scat(from, "/");
    scpy(to, "Users/"); scat(to, name); scat(to, " (removed "); num(to, id); scat(to, ")/");
    while (files_move_prefix(from, to) >= 96) { }
}

/* ---- avatars ---- */
static const u32 u_col[8] = { 0x3B82F6, 0xE5484D, 0x30A46C, 0xF5A524, 0x8E4EC6, 0x12A594, 0xE93D82, 0x6E56CF };
static u32 u_color(int idx) { return idx >= 0 ? u_col[udb.u[idx].id & 7] : 0x6B7280; }
static void u_avatar(int x, int y, int d, int idx)
{
    char s[2] = { idx >= 0 ? udb.u[idx].name[0] : 'G', 0 };
    if (s[0] >= 'a' && s[0] <= 'z') s[0] = (char)(s[0] - 32);
    ax_rr(x, y, d, d, d / 2, u_color(idx), 255);
    int k = d / 28;
    if (k <= 1) { ax_text(x + (d - 8) / 2, y + (d - 16) / 2, s, 0xFFFFFF, 255); return; }
    const u8 *g = api->glyph_rows((u8)s[0]);
    int ox = x + (d - 8 * k) / 2, oy = y + (d - 16 * k) / 2;
    for (int r = 0; r < 16; r++) {
        u8 b = g[r];
        if (!b) continue;
        for (int c = 0; c < 8; c++) if (b & (0x80 >> c)) ax_rr(ox + c * k, oy + r * k, k, k, 0, 0xFFFFFF, 255);
    }
}

/* ===================================================================
 *  the login screen
 * =================================================================== */
static int  login_mode;                      /* 0 pick an account, 1 first-run setup */
static int  login_sel;
static char login_pw[33]; static int login_pwl;
static char login_err[56];
static int  login_fail, login_armed; static unsigned login_block;
static char su_buf[3][33]; static int su_len[3], su_field;      /* setup: name, password, repeat */

static void login_reset_fields(void)
{
    login_pw[0] = 0; login_pwl = 0; login_err[0] = 0;
    for (int i = 0; i < 3; i++) { su_buf[i][0] = 0; su_len[i] = 0; }
    su_field = 0;
}

static void session_publish(void);
static void session_begin(int idx)
{
    int same = (idx == u_owner && idx >= 0);
    if (!same) {                                 /* a different person: nothing of the last session stays open */
        for (int i = 0; i < NWIN; i++) if (wins[i].open) win_close(i);
        zoom.on = 0; zhide = -1;
    }
    u_cur = idx; u_owner = idx; u_locked = 0;
    session_publish();
    login_reset_fields();
    start_open = power_open = context_open = 0;
    load_icons();
    icon_defaults();
    icon_layout_load();
    damage_all();
}

static void session_lock(void)
{
    if (!udb.count) return;                       /* no accounts: nothing to lock */
    if (!u_locked) icon_save_warning = icon_layout_save() < 0 ? 1 : 0;
    u_owner = u_cur;
    u_locked = 1;
    session_publish();
    login_mode = udb.count ? 0 : 1;
    login_sel = u_cur >= 0 ? u_cur : 0;
    login_reset_fields();
    start_open = power_open = context_open = audio_popup = 0;
    zoom.on = 0; zhide = -1;
    damage_all();
}
static void session_signout(void)
{
    if (!udb.count) return;
    for (int i = 0; i < NWIN; i++) if (wins[i].open) win_close(i);
    session_lock();
    u_owner = -2;
}

static void users_boot(void)
{
#ifdef PICO_NO_LOGIN
    udb_load();                                   /* "stable" build: straight to the desktop, no login screen */
    u_locked = 0; u_cur = -1; u_owner = -1;
    session_publish();
    return;
#endif
    udb_load();
    if (!udb.count) {                             /* no account yet: no pop-up, just the desktop (make one with the user button) */
        u_locked = 0; u_cur = -1; u_owner = -1;
        session_publish();
        return;
    }
    login_mode = 0;
    login_sel = 0;
    login_reset_fields();
    u_locked = 1;
    session_publish();
    if (udb.count == 1 && (udb.u[0].flags & UF_NOPW)) session_begin(0);   /* one account without a password: straight in */
}

/* ---- geometry (paint, click and hover all use these) ---- */
static void login_card(int *x, int *y, int *w, int *h)
{
    if (login_mode == 1) { *w = 480; *h = 440; }
    else { *w = udb.count * 110 + 60; if (*w < 440) *w = 440; *h = 372; }
    if (*w > W - 24) *w = W - 24;
    *x = (W - *w) / 2; *y = (H - *h) / 2 - 24;
    if (*y < 8) *y = 8;
}
static void login_tile_xy(int i, int *x, int *y)
{
    int cx, cy, cw, ch; login_card(&cx, &cy, &cw, &ch);
    *x = cx + (cw - udb.count * 110) / 2 + i * 110 + 23; *y = cy + 72;
}
static void login_pw_rect(int *x, int *y, int *w, int *h)
{
    int cx, cy, cw, ch; login_card(&cx, &cy, &cw, &ch);
    *x = cx + (cw - 280) / 2; *y = cy + 214; *w = 280; *h = 36;
}
static void login_btn_rect(int *x, int *y, int *w, int *h)
{
    int cx, cy, cw, ch; login_card(&cx, &cy, &cw, &ch);
    *x = cx + (cw - 280) / 2; *y = cy + 266; *w = 280; *h = 38;
}
static void login_field_rect(int f, int *x, int *y, int *w, int *h)
{
    int cx, cy, cw, ch; login_card(&cx, &cy, &cw, &ch);
    *x = cx + (cw - 300) / 2; *y = cy + 124 + f * 62; *w = 300; *h = 34;
}
static void login_create_rect(int *x, int *y, int *w, int *h)
{
    int cx, cy, cw, ch; login_card(&cx, &cy, &cw, &ch);
    *x = cx + (cw - 300) / 2; *y = cy + 318; *w = 300; *h = 38;
}
static void login_skip_rect(int *x, int *y, int *w, int *h)
{
    int cx, cy, cw, ch; login_card(&cx, &cy, &cw, &ch);
    *x = cx + (cw - 300) / 2; *y = cy + 372; *w = 300; *h = 26;
}
static void login_power_rect(int k, int *x, int *y, int *w, int *h) { *x = W - 170 - k * 160; *y = H - 58; *w = 150; *h = 38; }

static int login_hit(int x, int y)
{
    int bx, by, bw, bh;
    for (int k = 0; k < 2; k++) { login_power_rect(k, &bx, &by, &bw, &bh); if (inside(x, y, bx, by, bw, bh)) return 3012 + k; }
    if (login_mode == 1) {
        for (int f = 0; f < 3; f++) { login_field_rect(f, &bx, &by, &bw, &bh); if (inside(x, y, bx, by - 20, bw, bh + 20)) return 3020 + f; }
        login_create_rect(&bx, &by, &bw, &bh); if (inside(x, y, bx, by, bw, bh)) return 3023;
        login_skip_rect(&bx, &by, &bw, &bh);   if (inside(x, y, bx, by, bw, bh)) return 3024;
        return -1;
    }
    for (int i = 0; i < udb.count; i++) {
        login_tile_xy(i, &bx, &by);
        if (inside(x, y, bx - 23, by - 8, 110, 130)) return 3000 + i;
    }
    login_pw_rect(&bx, &by, &bw, &bh);  if (inside(x, y, bx, by, bw, bh)) return 3010;
    login_btn_rect(&bx, &by, &bw, &bh); if (inside(x, y, bx, by, bw, bh)) return 3011;
    return -1;
}

static void login_pill(int x, int y, int w, int h, const char *s, int on, int accent)
{
    ax_rr(x, y, w, h, 12, accent ? acc_rgb : 0xFFFFFF, accent ? (on ? 255 : 225) : (on ? 70 : 38));
    ax_text_c(x, w, y + (h - 16) / 2, s, 0xFFFFFF, 255);
}
static void login_field(int x, int y, int w, int h, const char *label, const char *s, int mask, int focus)
{
    ax_text(x + 2, y - 20, label, 0xFFFFFF, 190);
    ax_rr(x, y, w, h, 11, 0xFFFFFF, focus ? 64 : 34);
    if (focus) ax_outline(x, y, w, h, 11, 0xFFFFFF, 190);
    int n = slen(s);
    if (mask) { for (int i = 0; i < n && i < 28; i++) ax_rr(x + 12 + i * 9, y + h / 2 - 4, 8, 8, 4, 0xFFFFFF, 235); }
    else ax_text(x + 12, y + (h - 16) / 2, s, 0xFFFFFF, 255);
    if (focus) ax_rr(x + 12 + (mask ? (n > 28 ? 28 : n) * 9 : n * 8), y + 7, 2, h - 14, 0, 0xFFFFFF, 230);
}

static void paint_login(void)
{
    paint_wallpaper();
    ax_rr(0, 0, W, H, 0, 0x070B16, 168);
    int cx, cy, cw, ch; login_card(&cx, &cy, &cw, &ch);
    ax_shadow(cx, cy, cw, ch, 26, 18, 10, 130);
    ax_glass(cx, cy, cw, ch, 26, UI_GLASS, 205, 60);
    ax_text_c(cx, cw, cy + 22, "PicoOS Pro", 0xFFFFFF, 255);
    int hv = hover, bx, by, bw, bh;
    if (login_mode == 1) {
        ax_text_c(cx, cw, cy + 52, "Welcome! Create your account", 0xFFFFFF, 200);
        ax_text_c(cx, cw, cy + 74, "Choose a name and a password for this computer.", 0xFFFFFF, 130);
        static const char *lab[3] = { "Name", "Password (can be empty)", "Repeat password" };
        for (int f = 0; f < 3; f++) {
            login_field_rect(f, &bx, &by, &bw, &bh);
            login_field(bx, by, bw, bh, lab[f], su_buf[f], f > 0, su_field == f);
        }
        login_create_rect(&bx, &by, &bw, &bh);
        login_pill(bx, by, bw, bh, "Create account", hv == 3023, 1);
        login_skip_rect(&bx, &by, &bw, &bh);
        ax_text_c(bx, bw, by + 5, "Continue without an account", 0xFFFFFF, hv == 3024 ? 255 : 150);
        char st[96];
        int usb = api->persistence && api->persistence(st, sizeof st) > 0;
        if (!usb) ax_text_c(cx, cw, cy + ch - 26, "No USB stick: accounts last until shutdown.", 0xFFD28A, 220);
    } else {
        ax_text_c(cx, cw, cy + 46, "Choose your account", 0xFFFFFF, 160);
        for (int i = 0; i < udb.count; i++) {
            login_tile_xy(i, &bx, &by);
            int sel = i == login_sel;
            if (sel || hv == 3000 + i) ax_rr(bx - 23, by - 8, 110, 128, 18, 0xFFFFFF, sel ? 44 : 22);
            u_avatar(bx, by, 64, i);
            if (sel) ax_outline(bx - 4, by - 4, 72, 72, 36, 0xFFFFFF, 220);
            ax_text_c(bx - 23, 110, by + 74, udb.u[i].name, 0xFFFFFF, 255);
            ax_text_c(bx - 23, 110, by + 92, (udb.u[i].flags & UF_ADMIN) ? "Administrator" : "Standard", 0xFFFFFF, 120);
        }
        login_pw_rect(&bx, &by, &bw, &bh);
        if (udb.u[login_sel].flags & UF_NOPW) {
            ax_rr(bx, by, bw, bh, 11, 0xFFFFFF, 26);
            ax_text_c(bx, bw, by + 10, "No password - press Sign in", 0xFFFFFF, 160);
        } else login_field(bx, by, bw, bh, "Password", login_pw, 1, 1);
        login_btn_rect(&bx, &by, &bw, &bh);
        login_pill(bx, by, bw, bh, "Sign in", hv == 3011, 1);
        if (login_err[0]) ax_text_c(cx, cw, cy + 318, login_err, 0xFF9A9A, 255);
        ax_text_c(cx, cw, cy + ch - 46, "Tab / arrows: other account", 0xFFFFFF, 90);
        ax_text_c(cx, cw, cy + ch - 26, "Forgot the password? F10 removes all accounts", 0xFFFFFF, 70);
    }
    login_power_rect(0, &bx, &by, &bw, &bh); login_pill(bx, by, bw, bh, "Shut down", hv == 3012, 0);
    login_power_rect(1, &bx, &by, &bw, &bh); login_pill(bx, by, bw, bh, "Restart", hv == 3013, 0);
}

static void login_submit(void)
{
    unsigned now = api->ms();
    if ((int)(now - login_block) < 0) {
        scpy(login_err, "Too many tries. Wait ");
        num(login_err, (int)((login_block - now) / 1000) + 1); scat(login_err, " s");
        return;
    }
    if (login_sel < 0 || login_sel >= udb.count) return;
    if (u_check(login_sel, login_pw)) { login_fail = 0; session_begin(login_sel); return; }
    login_fail++;
    scpy(login_err, "Wrong password");
    if (login_fail >= 3) { int s = 3 * (login_fail - 2); if (s > 30) s = 30; login_block = api->ms() + (unsigned)s * 1000; }
    login_pw[0] = 0; login_pwl = 0;
}

static void setup_submit(void)
{
    if (!u_name_ok(su_buf[0])) { scpy(login_err, "Name: 1-15 letters, digits, space, _ or -"); return; }
    if (!seq(su_buf[1], su_buf[2])) { scpy(login_err, "The two passwords are not the same"); return; }
    int idx = u_add(su_buf[0], su_buf[1], 1);
    if (idx < 0) { scpy(login_err, "Could not create the account"); return; }
    udb_save();
    session_begin(idx);
}

#define KEY_F10_ 0x99
static void login_key(int k)
{
    login_err[0] = 0;
    if (k == KEY_F10_ && login_mode == 0) {          /* forgot every password: remove all accounts (physical access = full access anyway) */
        if (!login_armed) { login_armed = 1; scpy(login_err, "Press F10 again to REMOVE ALL accounts"); damage_all(); return; }
        memset(&udb, 0, sizeof udb);
        if (api->fs_delete) api->fs_delete("users.db");
        login_armed = 0; u_cur = -1; u_owner = -1; login_mode = 0; login_reset_fields();
        session_begin(-1);                       /* nobody left to sign in: straight to the desktop */
        return;
    }
    login_armed = 0;
    if (login_mode == 1) {
        int f = su_field, maxl = f == 0 ? 15 : 32;
        if (k == '\t' || k == KEY_DOWN) su_field = (f + 1) % 3;
        else if (k == KEY_UP) su_field = (f + 2) % 3;
        else if (k == '\n' || k == '\r') { if (f < 2) su_field++; else setup_submit(); }
        else if (k == '\b') { if (su_len[f]) su_buf[f][--su_len[f]] = 0; }
        else if (k == 27) { su_buf[f][0] = 0; su_len[f] = 0; }
        else if (k >= 32 && k < 127 && su_len[f] < maxl) { su_buf[f][su_len[f]++] = (char)k; su_buf[f][su_len[f]] = 0; }
    } else {
        if (k == '\t' || k == KEY_RIGHT) { login_sel = (login_sel + 1) % udb.count; login_pw[0] = 0; login_pwl = 0; }
        else if (k == KEY_LEFT) { login_sel = (login_sel + udb.count - 1) % udb.count; login_pw[0] = 0; login_pwl = 0; }
        else if (k == '\n' || k == '\r') login_submit();
        else if (k == '\b') { if (login_pwl) login_pw[--login_pwl] = 0; }
        else if (k == 27) { login_pw[0] = 0; login_pwl = 0; }
        else if (k >= 32 && k < 127 && login_pwl < 32) { login_pw[login_pwl++] = (char)k; login_pw[login_pwl] = 0; }
    }
    damage_all();
}

static void login_click(int x, int y)
{
    int h = login_hit(x, y);
    login_err[0] = 0;
    if (h >= 3000 && h < 3008) { if (h - 3000 != login_sel) { login_sel = h - 3000; login_pw[0] = 0; login_pwl = 0; } }
    else if (h == 3011) login_submit();
    else if (h == 3012) { power_action(2); return; }
    else if (h == 3013) { power_action(3); return; }
    else if (h >= 3020 && h <= 3022) su_field = h - 3020;
    else if (h == 3023) setup_submit();
    else if (h == 3024) { u_cur = -1; session_begin(-1); return; }
    damage_all();
}

/* ===================================================================
 *  the Accounts window
 * =================================================================== */
static int  uw_mode;                          /* 0 list, 1 add, 2 password, 3 delete */
static int  uw_sel, uw_field, uw_admin, uw_target;
static char uw_buf[3][33]; static int uw_len[3];
static char uw_msg[72]; static int uw_msg_ok;

static void uw_clear(void)
{
    for (int i = 0; i < 3; i++) { uw_buf[i][0] = 0; uw_len[i] = 0; }
    uw_field = 0; uw_admin = 0;
}
static void uw_say(const char *s, int ok) { scpy(uw_msg, s); uw_msg_ok = ok; }
static void users_open(void)
{
    uw_mode = 0; uw_msg[0] = 0; uw_clear();
    uw_sel = u_cur >= 0 ? u_cur : 0;
    win_open(W_USERS, 540, 500, 0);
}

/* rectangles, relative to the window */
static void users_rect(win_t *x, int id, int *bx, int *by, int *bw, int *bh)
{
    int cx = x->x + 1, cy = x->y + TITLE_H, cw = x->w - 2, ch = x->h - TITLE_H - 1;
    if (id >= 2000 && id < 2008) { *bx = cx + 16; *by = cy + 84 + (id - 2000) * 34; *bw = cw - 32; *bh = 30; return; }
    if (id >= 2010 && id < 2016) {
        int k = id - 2010, col = k % 3, row = k / 3, w3 = (cw - 32 - 20) / 3;
        *bx = cx + 16 + col * (w3 + 10); *by = cy + ch - 118 + row * 42; *bw = w3; *bh = 34; return;
    }
    if (id >= 2020 && id < 2023) { *bx = cx + 30; *by = cy + 112 + (id - 2020) * 62; *bw = cw - 60; *bh = 32; return; }
    if (id == 2023) { *bx = cx + 30; *by = cy + 112 + 3 * 62; *bw = 24; *bh = 24; return; }
    *bx = cx + cw - 30 - (id == 2024 ? 2 * 150 + 10 : 150); *by = cy + ch - 62; *bw = 150; *bh = 36;
}
static int users_hit(win_t *x, int mx_, int my_)
{
    int bx, by, bw, bh;
    if (uw_mode == 0) {
        for (int i = 0; i < udb.count; i++) { users_rect(x, 2000 + i, &bx, &by, &bw, &bh); if (inside(mx_, my_, bx, by, bw, bh)) return 2000 + i; }
        for (int k = 0; k < 6; k++) { users_rect(x, 2010 + k, &bx, &by, &bw, &bh); if (inside(mx_, my_, bx, by, bw, bh)) return 2010 + k; }
        return -1;
    }
    if (uw_mode == 1 || uw_mode == 2) {
        for (int f = 0; f < 3; f++) { users_rect(x, 2020 + f, &bx, &by, &bw, &bh); if (inside(mx_, my_, bx, by - 20, bw, bh + 20)) return 2020 + f; }
        if (uw_mode == 1) { users_rect(x, 2023, &bx, &by, &bw, &bh); if (inside(mx_, my_, bx, by, 200, bh)) return 2023; }
    }
    for (int k = 4; k < 6; k++) { users_rect(x, 2020 + k, &bx, &by, &bw, &bh); if (inside(mx_, my_, bx, by, bw, bh)) return 2020 + k; }
    return -1;
}

static void users_btn(int x, int y, int w, int h, const char *s, int on, int enabled, int accent)
{
    card_frame(x, y, w, h, on && enabled ? P_HOVER : P_WIN, accent && enabled ? P_ACC : P_BORDER);
    TC(x, y + (h - 16) / 2, w, s, !enabled ? P_DIM : accent ? P_ACC : P_TEXT);
}
static void users_field(int x, int y, int w, int h, const char *label, const char *s, int mask, int focus)
{
    T(x, y - 20, label, P_MUTED);
    card_frame(x, y, w, h, P_WIN, focus ? P_ACC : P_BORDER);
    char t[40]; int n = slen(s), i = 0;
    if (n > 34) n = 34;
    for (; i < n; i++) t[i] = mask ? '*' : s[i];
    if (focus && i < 38) t[i++] = '_';
    t[i] = 0;
    T(x + 8, y + (h - 16) / 2, t, P_TEXT);
}

static void paint_users(win_t *x, int cx, int cy, int cw, int ch)
{
    int bx, by, bw, bh;
    R(cx, cy, cw, ch, P_BODY);
    u_avatar(cx + 18, cy + 14, 52, u_cur);
    T(cx + 82, cy + 18, u_cur >= 0 ? udb.u[u_cur].name : "Guest (no account)", P_TEXT);
    T(cx + 82, cy + 40, u_cur < 0 ? "Not signed in to an account" : u_is_admin(u_cur) ? "Administrator" : "Standard user", P_MUTED);
    char st[96];
    int usb = api->persistence && api->persistence(st, sizeof st) > 0;

    if (uw_mode == 0) {
        T(cx + 18, cy + 70 - 2, "Accounts on this computer", P_MUTED);
        for (int i = 0; i < udb.count; i++) {
            users_rect(x, 2000 + i, &bx, &by, &bw, &bh);
            int sel = i == uw_sel;
            card_frame(bx, by, bw, bh, sel ? P_ACCS : (hover == 2000 + i ? P_HOVER : P_WIN), sel ? P_ACC : P_BORDER);
            u_avatar(bx + 6, by + 3, 24, i);
            T(bx + 40, by + 7, udb.u[i].name, P_TEXT);
            const char *role = (udb.u[i].flags & UF_ADMIN) ? "Administrator" : "Standard";
            T(bx + bw - 8 - slen(role) * 8 - (i == u_cur ? 64 : 0), by + 7, role, P_MUTED);
            if (i == u_cur) T(bx + bw - 8 - 48, by + 7, "(you)", P_GREEN);
        }
        if (!udb.count) T(cx + 24, cy + 96, "No accounts yet. Press Add user to create the first one.", P_MUTED);
        int admin = u_cur < 0 || u_is_admin(u_cur);
        int can_del = u_cur >= 0 && admin && udb.count > 1 && uw_sel != u_cur && uw_sel < udb.count;
        static const char *lab[6] = { "Add user", "Delete user", "Password", "Lock", "Sign out", "About" };
        for (int k = 0; k < 6; k++) {
            users_rect(x, 2010 + k, &bx, &by, &bw, &bh);
            int en = k == 0 ? (admin || !udb.count) : k == 1 ? can_del : k == 2 ? (u_cur >= 0 && uw_sel < udb.count && (uw_sel == u_cur || admin)) : k == 3 ? 1 : k == 4 ? 1 : 1;
            if (k == 0 && u_cur < 0) en = udb.count < U_MAX;
            users_btn(bx, by, bw, bh, lab[k], hover == 2010 + k, en, k == 0);
        }
        if (uw_msg[0]) T(cx + 18, cy + ch - 28, uw_msg, uw_msg_ok ? P_GREEN : P_ORANGE);
        else T(cx + 18, cy + ch - 28, usb ? "Accounts are saved on the USB stick." : "No USB stick: accounts last until shutdown.", usb ? P_MUTED : P_ORANGE);
    } else {
        const char *title = uw_mode == 1 ? "New account" : uw_mode == 2 ? "Change password" : "Delete this account?";
        T(cx + 18, cy + 76, title, P_ACC);
        if (uw_mode == 1 || uw_mode == 2) {
            static const char *l1[3] = { "Name", "Password (can be empty)", "Repeat password" };
            static const char *l2[3] = { "Current password", "New password (can be empty)", "Repeat new password" };
            int self = uw_target == u_cur;
            for (int f = 0; f < 3; f++) {
                if (uw_mode == 2 && f == 0 && !self) continue;         /* an administrator resetting someone else */
                users_rect(x, 2020 + f, &bx, &by, &bw, &bh);
                users_field(bx, by, bw, bh, uw_mode == 1 ? l1[f] : l2[f], uw_buf[f], uw_mode == 1 ? f > 0 : 1, uw_field == f);
            }
            if (uw_mode == 2 && uw_target >= 0 && uw_target < udb.count) {
                char t[40]; scpy(t, "For: "); scat(t, udb.u[uw_target].name);
                T(cx + 120, cy + 76, t, P_MUTED);
            }
            if (uw_mode == 1) {
                users_rect(x, 2023, &bx, &by, &bw, &bh);
                card_frame(bx, by, 24, 24, uw_admin ? P_ACCS : P_WIN, uw_admin ? P_ACC : P_BORDER);
                if (uw_admin) TC(bx, by + 4, 24, "x", P_ACCD);
                T(bx + 34, by + 4, "Administrator (may add / delete accounts)", P_TEXT);
            }
        } else {
            char t[64]; scpy(t, "Delete "); if (uw_sel < udb.count) scat(t, udb.u[uw_sel].name);
            T(cx + 30, cy + 130, t, P_TEXT);
            T(cx + 30, cy + 156, "The login is removed. Its files are kept for administrators.", P_MUTED);
        }
        if (uw_msg[0]) T(cx + 18, cy + ch - 90 - 24, uw_msg, uw_msg_ok ? P_GREEN : P_ORANGE);
        users_rect(x, 2024, &bx, &by, &bw, &bh); users_btn(bx, by, bw, bh, uw_mode == 3 ? "Delete" : "OK", hover == 2024, 1, 1);
        users_rect(x, 2025, &bx, &by, &bw, &bh); users_btn(bx, by, bw, bh, "Cancel", hover == 2025, 1, 0);
    }
}

static int users_apply(void)                  /* the OK button of a form; 1 = done */
{
    if (uw_mode == 1) {
        int first = udb.count == 0;
        if (!first && !(u_cur >= 0 && u_is_admin(u_cur))) { uw_say("Only an administrator can add accounts", 0); return 0; }
        if (!u_name_ok(uw_buf[0])) { uw_say("Name: 1-15 letters, digits, space, _ or -", 0); return 0; }
        if (u_find(uw_buf[0]) >= 0) { uw_say("That name is taken", 0); return 0; }
        if (!seq(uw_buf[1], uw_buf[2])) { uw_say("The two passwords are not the same", 0); return 0; }
        int idx = u_add(uw_buf[0], uw_buf[1], first ? 1 : uw_admin);
        if (idx < 0) { uw_say("No room for more accounts", 0); return 0; }
        int r = udb_save();
        uw_sel = idx;
        home_make(udb.u[idx].name);
        if (first) home_adopt_guest_files(udb.u[idx].name);
        if (u_cur < 0) { u_cur = idx; u_owner = idx; session_publish(); load_icons(); icon_defaults(); icon_layout_load(); damage_all(); }
        uw_say(r < 0 ? "Created, but could not be saved" : r == 0 ? "Created (no USB stick: until shutdown)" : "Account created", r >= 0);
        return 1;
    }
    if (uw_mode == 2) {
        int t = uw_target;
        if (t < 0 || t >= udb.count) return 1;
        if (t == u_cur && !u_check(t, uw_buf[0])) { uw_say("The current password is wrong", 0); return 0; }
        if (t != u_cur && !(u_cur >= 0 && u_is_admin(u_cur))) { uw_say("Only an administrator can do that", 0); return 0; }
        if (!seq(uw_buf[1], uw_buf[2])) { uw_say("The two passwords are not the same", 0); return 0; }
        u_set_pw(&udb.u[t], uw_buf[1]);
        int r = udb_save();
        uw_say(r < 0 ? "Changed, but could not be saved" : "Password changed", r >= 0);
        return 1;
    }
    if (uw_mode == 3) {
        int t = uw_sel;
        if (t < 0 || t >= udb.count || t == u_cur || !(u_cur >= 0 && u_is_admin(u_cur))) return 1;
        if ((udb.u[t].flags & UF_ADMIN) && u_admins() <= 1) { uw_say("There must be at least one administrator", 0); return 1; }
        home_retire(udb.u[t].name, udb.u[t].id);
        u_del(t);
        if (u_cur > t) u_cur--;
        if (u_owner > t) u_owner--;
        if (uw_sel >= udb.count) uw_sel = udb.count - 1;
        int r = udb_save();
        uw_say(r < 0 ? "Removed, but could not be saved" : "Account removed", r >= 0);
        return 1;
    }
    return 1;
}

static void users_action(int id)
{
    win_t *wx = 0; int wid = win_find(W_USERS);
    if (wid >= 0) wx = &wins[wid];
    uw_msg[0] = 0;
    if (id >= 2000 && id < 2008) { if (id - 2000 < udb.count) uw_sel = id - 2000; }
    else if (id == 2010) {
        if (udb.count && !(u_cur >= 0 && u_is_admin(u_cur))) uw_say("Only an administrator can add accounts", 0);
        else if (udb.count >= U_MAX) uw_say("No room for more accounts", 0);
        else { uw_clear(); uw_mode = 1; }
    }
    else if (id == 2011) {
        if (u_cur < 0 || !u_is_admin(u_cur)) uw_say("Only an administrator can delete accounts", 0);
        else if (uw_sel == u_cur) uw_say("You cannot delete the account you are using", 0);
        else if (udb.count > 1 && uw_sel < udb.count) uw_mode = 3;
    }
    else if (id == 2012) {
        int t = uw_sel < udb.count ? uw_sel : u_cur;
        if (u_cur < 0) uw_say("Create an account first", 0);
        else if (t != u_cur && !u_is_admin(u_cur)) uw_say("You can only change your own password", 0);
        else { uw_clear(); uw_target = t; uw_mode = 2; uw_field = t == u_cur ? 0 : 1; }
    }
    else if (id == 2013) { session_lock(); return; }
    else if (id == 2014) { session_signout(); return; }
    else if (id == 2015) win_open(W_ABOUT, 470, 330, 0);
    else if (id >= 2020 && id <= 2022) uw_field = id - 2020;
    else if (id == 2023) uw_admin = !uw_admin;
    else if (id == 2024) { if (users_apply()) uw_mode = 0; }
    else if (id == 2025) uw_mode = 0;
    if (wx) damage_win(wid);
}

static int users_key(int k)                   /* a form of the Accounts window has the keyboard */
{
    if (!nord) return 0;
    int wid = order[nord - 1];
    win_t *wx = &wins[wid];
    if (!wx->open || wx->min || wx->type != W_USERS || uw_mode == 0) return 0;
    int first = (uw_mode == 2 && uw_target != u_cur) ? 1 : 0;       /* field 0 is unused when resetting another's password */
    int f = uw_field, maxl = (uw_mode == 1 && f == 0) ? 15 : 32;
    if (k == 27) uw_mode = 0;
    else if (uw_mode == 3) { if (k == '\n' || k == '\r') { if (users_apply()) uw_mode = 0; } }
    else if (k == '\t' || k == KEY_DOWN) { uw_field = f + 1 > 2 ? first : f + 1; }
    else if (k == KEY_UP) { uw_field = f - 1 < first ? 2 : f - 1; }
    else if (k == '\n' || k == '\r') { if (f < 2) uw_field++; else if (users_apply()) uw_mode = 0; }
    else if (k == '\b') { if (uw_len[f]) uw_buf[f][--uw_len[f]] = 0; }
    else if (k >= 32 && k < 127 && uw_len[f] < maxl) { uw_buf[f][uw_len[f]++] = (char)k; uw_buf[f][uw_len[f]] = 0; }
    uw_msg[0] = 0;
    damage_win(wid);
    return 1;
}

static int users_hover_rect(int id, int *x, int *y, int *w, int *h)
{
    int wid = win_find(W_USERS);
    if (wid < 0) return 0;
    users_rect(&wins[wid], id, x, y, w, h);
    *x -= 2; *y -= 2; *w += 4; *h += 4;
    return 1;
}
