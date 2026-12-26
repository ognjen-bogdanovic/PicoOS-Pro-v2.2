/* display.c -- the screen resolution, new in Pro 2.2 (api v32)
 *
 * Which modes there are, which one the screen itself prefers, and which one
 * the user picked.  The pick is kept in \picoos\display.txt on the EFI
 * partition, the one file the UEFI loader reads before it sets the video
 * mode (see efi/loader.c).  A BIOS boot reads the same file and picks its
 * VBE mode from it (see gfx.c), so both kinds of boot honour one setting.
 *
 * The file holds one line:
 *
 *     auto                 the screen's own (native) resolution
 *     1920x1080            that video mode
 *     1920x1080 r1         that mode, the picture turned 90 degrees for a
 *                          screen standing upright (1080x1920 portrait);
 *                          r2 = upside down, r3 = turned the other way
 *     ... try              a choice still on trial: the desktop asks to keep
 *                          it and goes back to "auto" when nobody answers
 *
 * The loader only reads the leading "WxH"; turning the picture is done by
 * the kernel (console.c, gfx.c), because firmware cannot do it.
 *
 * A machine whose boot medium has no display.txt (an old stick, a CD) keeps
 * the choice in display.cfg in the normal USB storage instead.  A BIOS boot
 * reads that too; a UEFI loader cannot, and the window says so.
 */

#include "pico.h"
#include "pstore.h"

#define MAXM 48
static u32 modes[MAXM];
static int nmodes;
static int nat_w, nat_h;

static int boot_w, boot_h, boot_rot;           /* read at boot: in effect     */
static int saved_w, saved_h, saved_rot, saved_trial;
static int active_rot;

void display_add_mode(int w, int h)
{
    u32 v = ((u32)w << 16) | (u32)h;
    for (int i = 0; i < nmodes; i++) if (modes[i] == v) return;
    if (nmodes >= MAXM) return;
    /* sorted: biggest first, then wider first */
    int at = nmodes;
    for (int i = 0; i < nmodes; i++) {
        int mw = (int)(modes[i] >> 16), mh = (int)(modes[i] & 0xFFFF);
        if ((u32)w * (u32)h > (u32)mw * (u32)mh ||
            ((u32)w * (u32)h == (u32)mw * (u32)mh && w > mw)) { at = i; break; }
    }
    for (int i = nmodes; i > at; i--) modes[i] = modes[i - 1];
    modes[at] = v;
    nmodes++;
}

void display_set_native(int w, int h) { nat_w = w; nat_h = h; }

static int pnum(const char *s, int *i)
{
    int v = 0, d = 0;
    while (s[*i] == ' ' || s[*i] == '\t') (*i)++;
    while (s[*i] >= '0' && s[*i] <= '9' && d < 6) { v = v * 10 + (s[*i] - '0'); (*i)++; d++; }
    return d ? v : -1;
}

static void parse(const char *s, int *w, int *h, int *rot, int *trial)
{
    int i = 0;
    *w = *h = *rot = *trial = 0;
    int a = pnum(s, &i);
    if (a >= 640 && (s[i] == 'x' || s[i] == 'X' || s[i] == '*')) {
        i++;
        int b = pnum(s, &i);
        if (b >= 480) { *w = a; *h = b; }
    }
    for (int k = 0; s[k]; k++) {
        if ((s[k] == 'r' || s[k] == 'R') && s[k + 1] >= '0' && s[k + 1] <= '3' &&
            (k == 0 || s[k - 1] == ' '))
            *rot = s[k + 1] - '0';
        if (s[k] == 't' && s[k + 1] == 'r' && s[k + 2] == 'y') *trial = 1;
    }
}

void display_boot(void)
{
    bootinfo_t *bi = bootinfo();
    if (bi && bi->firmware == FW_UEFI) {
        if (bi->native) display_set_native((int)(bi->native >> 16), (int)(bi->native & 0xFFFF));
        u32 n = bi->mode_count;
        if (n > BOOT_MAX_MODES) n = BOOT_MAX_MODES;
        for (u32 i = 0; i < n; i++)
            if (bi->modes[i]) display_add_mode((int)(bi->modes[i] >> 16), (int)(bi->modes[i] & 0xFFFF));
        if (bi->fb_width && bi->fb_height) display_add_mode((int)bi->fb_width, (int)bi->fb_height);
    }
    char buf[80];
    buf[0] = 0;
    if (pstore_display_rw(buf, sizeof buf, 0) < 0) {
        file_t *f = fs_find("display.cfg");
        if (f && f->size) {
            u32 m = f->size < sizeof buf - 1 ? f->size : sizeof buf - 1;
            if (fs_read_at("display.cfg", 0, buf, m) == (int)m) buf[m] = 0;
            else buf[0] = 0;
        }
    }
    serial_write("display: saved choice '");
    serial_write(buf);
    serial_write("'\n");
    parse(buf, &boot_w, &boot_h, &boot_rot, &saved_trial);
    saved_w = boot_w; saved_h = boot_h; saved_rot = boot_rot;
}

/* Turning the picture: the console (UEFI framebuffer) and the BIOS VBE
 * screen both read display_rotation() / con_set_rotation(). */
void display_apply(void)
{
    active_rot = boot_rot & 3;
    con_set_rotation(active_rot);
}

int display_rotation(void) { return active_rot; }

int display_want(int *w, int *h)
{
    *w = boot_w; *h = boot_h;
    return boot_w ? 1 : 0;
}

int display_info(int *info)
{
    if (!info) return -1;
    int w = 0, h = 0;
    gfx_size(&w, &h);
    info[0] = w; info[1] = h;
    info[2] = nat_w; info[3] = nat_h;
    info[4] = saved_w; info[5] = saved_h;
    info[6] = saved_rot; info[7] = saved_trial;
    return 0;
}

int display_mode(int i, int *w, int *h)
{
    if (i < 0 || i >= nmodes) return 0;
    if (w) *w = (int)(modes[i] >> 16);
    if (h) *h = (int)(modes[i] & 0xFFFF);
    return 1;
}

static void put_num(char *s, int *n, int v)
{
    char t[8]; int k = 0;
    if (v <= 0) { s[(*n)++] = '0'; return; }
    while (v && k < 7) { t[k++] = (char)('0' + v % 10); v /= 10; }
    while (k) s[(*n)++] = t[--k];
}

int display_set(int w, int h, int rot, int trial)
{
    char s[40];
    int n = 0;
    if (w <= 0 || h <= 0) {
        const char *a = "auto";
        while (*a) s[n++] = *a++;
        if (!(rot & 3)) trial = 0;      /* plain auto always shows a picture */
    } else {
        if (w < 640 || h < 480 || w > 4096 || h > 4096) return -4;
        put_num(s, &n, w); s[n++] = 'x'; put_num(s, &n, h);
    }
    if (rot & 3) { s[n++] = ' '; s[n++] = 'r'; s[n++] = (char)('0' + (rot & 3)); }
    if (trial) { s[n++] = ' '; s[n++] = 't'; s[n++] = 'r'; s[n++] = 'y'; }
    s[n] = 0;
    serial_write("display: saving '");
    serial_write(s);
    serial_write("'\n");
    int r = pstore_display_rw(s, n + 1, 1);
    if (r == -1) {
        /* no display.txt on the boot medium: the USB storage instead */
        if (fs_write("display.cfg", s, (u32)n) < 0) return -5;
        r = 1;
    } else if (r < 0) return r;
    saved_w = w > 0 ? w : 0; saved_h = h > 0 ? h : 0;
    saved_rot = rot & 3; saved_trial = trial ? 1 : 0;
    return r;
}
