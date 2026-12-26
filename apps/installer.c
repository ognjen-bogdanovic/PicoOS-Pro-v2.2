/* installer.pico -- English graphical PKI installation wizard. */
#include "picoapp.h"

#define BG 15
#define INK 0
#define MUTED 8
#define ACC 1
#define ACC2 11
#define GOOD 2
#define BAD 4
#define PANEL 7

static int W = 640, H = 480;
static int screen, progress, desktop_icon = 1, opened;
static int need_step, redraw = 1;
static pki_info_t info;
static char message[160];

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void scpy(char *d, const char *s, int max)
{
    int i = 0;
    if (max < 1) return;
    while (s[i] && i < max - 1) { d[i] = s[i]; i++; }
    d[i] = 0;
}
static void rect(int x, int y, int w, int h, int c) { api->fill_rect(x, y, w, h, c); }
static void text(int x, int y, const char *s, int c) { api->text(x, y, s, c, -1); }
static void centre(int y, const char *s, int c) { text((W - slen(s) * 8) / 2, y, s, c); }
static void frame(int x, int y, int w, int h, int c)
{
    rect(x, y, w, 1, c); rect(x, y + h - 1, w, 1, c);
    rect(x, y, 1, h, c); rect(x + w - 1, y, 1, h, c);
}
static void wrapped(int x, int y, int width, const char *s, int c)
{
    char line[80];
    int at = 0, col = 0, max = width / 8;
    if (max > 79) max = 79;
    while (s[at] && y < H - 70) {
        int take = slen(s + at);
        if (take > max) {
            take = max;
            while (take > 1 && s[at + take] && s[at + take] != ' ') take--;
            if (take <= 1) take = max;
        }
        int n = 0;
        while (n < take && n < 79) { line[n] = s[at + n]; n++; }
        line[n] = 0;
        while (n > 0 && line[n - 1] == ' ') line[--n] = 0;
        text(x, y + col * 20, line, c);
        at += take;
        while (s[at] == ' ') at++;
        col++;
    }
}
static void button(int x, int y, int w, int h, const char *label, int colour)
{
    rect(x, y, w, h, colour);
    frame(x, y, w, h, INK);
    text(x + (w - slen(label) * 8) / 2, y + (h - 16) / 2, label, 15);
}
static int inside(int x, int y, int bx, int by, int bw, int bh)
{ return x >= bx && y >= by && x < bx + bw && y < by + bh; }

static void draw(void)
{
    rect(0, 0, W, H, BG);
    rect(0, 0, W, 68, ACC);
    centre(18, "PicoOS Package Installer", 15);
    centre(43, "Verified PKI installation", 15);

    if (screen == 0) {
        centre(100, info.title, INK);
        centre(128, "Welcome to the installation wizard.", INK);
        wrapped(48, 166, W - 96,
                "This wizard installs the application and its files. Next continues to the installation options.", MUTED);
        text(48, 236, "Package files:", MUTED);
        char n[24]; n[0] = 0;
        int v = (int)info.files;
        n[0] = (char)('0' + v); n[1] = 0;
        text(176, 236, n, INK);
        text(48, 260, "The application is not installed yet.", MUTED);
        button(W - 224, H - 78, 176, 52, "Next >", ACC);
        button(48, H - 78, 144, 52, "Cancel", MUTED);
    } else if (screen == 1) {
        centre(96, "Installation options", INK);
        frame(52, 140, 24, 24, INK);
        if (desktop_icon) {
            rect(57, 145, 14, 14, ACC);
            text(60, 145, "x", 15);
        }
        text(92, 144, "Create a desktop icon", INK);
        wrapped(52, 196, W - 104,
                "The app and your files are committed to the verified USB persistence area. A failed commit stops the installation.", MUTED);
        char status[96];
        int ok = api->persistence(status, sizeof status);
        text(52, 270, ok ? "USB persistence is ready." : "No USB storage: installing for this session only.", ok ? GOOD : MUTED);
        if (!ok) wrapped(52, 294, W - 104, "The app will work until you shut down, then it is gone. Start from the PicoOS USB stick to keep it.", MUTED);
        button(W - 224, H - 78, 176, 52, "Next >", ACC);
        button(48, H - 78, 144, 52, "< Back", MUTED);
    } else if (screen == 2) {
        centre(112, "Installing...", INK);
        centre(150, info.title, MUTED);
        int bx = 52, bw = W - 104;
        rect(bx, 206, bw, 34, PANEL);
        frame(bx, 206, bw, 34, INK);
        if (progress) rect(bx + 2, 208, (bw - 4) * progress / 100, 30, ACC);
        char pc[16];
        int pn = 0;
        if (progress >= 100) pc[pn++] = '1';
        if (progress >= 10) pc[pn++] = (char)('0' + progress / 10 % 10);
        pc[pn++] = (char)('0' + progress % 10);
        pc[pn++] = '%'; pc[pn] = 0;
        centre(258, pc, INK);
        centre(292, "Writing and verifying real installation steps", MUTED);
    } else if (screen == 3) {
        centre(104, "Installation successful", GOOD);
        centre(140, "100% - installed and verified", INK);
        centre(170, info.title, MUTED);
        button(48, H - 84, 244, 56, "Open installed app", ACC);
        button(W - 196, H - 84, 148, 56, "Finish", GOOD);
        if (opened) centre(H - 118, "The desktop is opening the installed app.", GOOD);
        if (message[0]) centre(H - 118, message, BAD);
    } else {
        centre(100, "Installation was not completed", BAD);
        wrapped(48, 148, W - 96, message[0] ? message : api->pki_error(), BAD);
        centre(250, "No installation success is reported.", MUTED);
        button(W - 196, H - 84, 148, 56, "Finish", MUTED);
    }
}

static void next(void)
{
    if (screen == 0) { screen = 1; redraw = 1; }
    else if (screen == 1) {
        screen = 2; progress = 0; need_step = 1; redraw = 1;
    } else if (screen == 3) {
        if (opened) return;
        /* Only the desktop can register a newly spawned surface in its
         * visible window list.  A direct win_spawn() here produced an
         * invisible task, so request the desktop's normal app_open() path. */
        if (api->win_launch && api->win_launch(info.executable)) {
            opened = 1;
            redraw = 1;
        } else {
            scpy(message, "Installed successfully, but the desktop launch could not be requested.", sizeof message);
            redraw = 1;
        }
    }
}

int app_main(int argc, char **argv)
{
    (void)argc; (void)argv;
    message[0] = 0;
    api->cursor(0);
    api->gfx_size(&W, &H);
    if (!api->pki_info(&info)) {
        /* Never choose or install a package on the user's behalf.  Files (or
         * an explicit Browser download action) opens the selected PKI first. */
        screen = 4;
        if (api->pki_error()[0]) scpy(message, api->pki_error(), sizeof message);
        else scpy(message, "Open a .pki package from Files to begin. Nothing has been installed.", sizeof message);
    }

    int old_buttons = 0;
    for (;;) {
        int nw, nh; api->gfx_size(&nw, &nh);
        if (nw != W || nh != H) { W = nw; H = nh; redraw = 1; }
        if (redraw) { draw(); redraw = 0; }
        if (screen == 2 && need_step && !redraw) {
            need_step = 0;
            if (api->pki_step(desktop_icon, &progress) < 0) {
                screen = 4;
                scpy(message, api->pki_error(), sizeof message);
            } else if (progress == 100) {
                screen = 3;
                /* Refresh the desktop now, not only after this window exits:
                 * the selected desktop icon must be visible after Finish. */
                if (api->win_launch) api->win_launch("");
            } else {
                need_step = 1;
            }
            redraw = 1;
            api->sleep(20);       /* let the desktop present this real stage */
            continue;
        }

        int key = api->poll();
        if (key) {
            if ((key == 27 || key == KEY_F10) && screen != 2) break;
            if ((key == '\n' || key == '\r') && screen <= 3) next();
            else if (key == ' ' && screen == 1) { desktop_icon = !desktop_icon; redraw = 1; }
            else if ((key == KEY_LEFT || key == KEY_RIGHT) && screen == 1) {
                screen = key == KEY_LEFT ? 0 : 1; redraw = 1;
            }
        }
        int x = 0, y = 0, buttons = 0;
        api->mouse_px(&x, &y, &buttons);
        int click = (buttons & 1) && !(old_buttons & 1);
        old_buttons = buttons;
        if (click) {
            if (screen == 0) {
                if (inside(x, y, W - 224, H - 78, 176, 52)) next();
                else if (inside(x, y, 48, H - 78, 144, 52)) break;
            } else if (screen == 1) {
                if (inside(x, y, 48, 136, W - 96, 40)) { desktop_icon = !desktop_icon; redraw = 1; }
                else if (inside(x, y, W - 224, H - 78, 176, 52)) next();
                else if (inside(x, y, 48, H - 78, 144, 52)) { screen = 0; redraw = 1; }
            } else if (screen == 3) {
                if (inside(x, y, 48, H - 84, 244, 56)) next();
                else if (inside(x, y, W - 196, H - 84, 148, 56)) break;
            } else if (screen == 4 && inside(x, y, W - 196, H - 84, 148, 56)) break;
        }
        api->sleep(10);
    }
    api->pki_close();
    api->cursor(1);
    return 0;
}
