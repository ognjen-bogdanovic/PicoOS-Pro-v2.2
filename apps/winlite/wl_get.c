/* wl_get.c -- WinLite downloads programs itself.
 *
 * "Get programs" in the launcher lists well-known Windows programs with
 * their official download links, plus "Download from a link..." for any
 * address.  The file is streamed straight onto the USB stick (kernel
 * net_fetch into a file handle: any size, also the 160 MB Chrome
 * installer) into the folder Downloads/, with a progress bar, and can be
 * started right away.  The prompt has the same as a command:
 *     DOWNLOAD https://example.com/setup.exe [name.exe]
 */
#include "wl.h"

static void say(const char *s) { wl_con_write(s, wl_strlen(s)); }

typedef struct { const char *name, *desc, *url, *file; } wl_get_t;

static const wl_get_t catalog[] = {
    { "Google Chrome (32-bit, offline installer)",
      "Google's browser, full offline installer (~160 MB)",
      "https://dl.google.com/tag/s/appguid%3D%7B8A69D345-D564-463C-AFF1-A69D9E530F96%7D%26iid%3D%7B00000000-0000-0000-0000-000000000000%7D%26lang%3Den%26browser%3D4%26usagestats%3D0%26appname%3DGoogle%2520Chrome%26needsadmin%3Dprefers%26ap%3Dstable-arch_x86-statsdef_1%26installdataindex%3Dempty/update2/installers/ChromeStandaloneSetup.exe",
      "ChromeStandaloneSetup.exe" },
    { "Google Chrome (online installer)",
      "Small Chrome setup that downloads the rest itself (~13 MB)",
      "https://dl.google.com/tag/s/appguid%3D%7B8A69D345-D564-463C-AFF1-A69D9E530F96%7D%26iid%3D%7B00000000-0000-0000-0000-000000000000%7D%26lang%3Den%26browser%3D4%26usagestats%3D0%26appname%3DGoogle%2520Chrome%26needsadmin%3Dprefers%26ap%3Dstable-arch_x86-statsdef_1%26installdataindex%3Dempty/update2/installers/ChromeSetup.exe",
      "ChromeSetup.exe" },
    { "PuTTY",        "SSH and telnet client",
      "https://the.earth.li/~sgtatham/putty/latest/w32/putty.exe", "putty.exe" },
    { "7-Zip 19.00",  "File archiver (installer)",
      "https://www.7-zip.org/a/7z1900.exe", "7z1900.exe" },
    { "Notepad++ 8.6.9", "Text editor (installer)",
      "https://github.com/notepad-plus-plus/notepad-plus-plus/releases/download/v8.6.9/npp.8.6.9.Installer.exe",
      "npp.8.6.9.Installer.exe" },
    { "SkiFree",      "The classic skiing game",
      "https://ski.ihoc.net/ski32.exe", "ski32.exe" },
    { "PuTTYgen",     "SSH key generator",
      "https://the.earth.li/~sgtatham/putty/latest/w32/puttygen.exe", "puttygen.exe" },
    { "WinSCP (portable)", "SFTP / FTP client",
      "https://winscp.net/download/WinSCP-6.3.5-Portable.zip", "WinSCP-6.3.5-Portable.zip" },
};
#define NCAT ((int)(sizeof catalog / sizeof catalog[0]))

/* the last part of a link, without ?query, as a file name */
static void name_from_url(const char *url, char *out, int max)
{
    const char *b = url, *e;
    const char *q = wl_strchr(url, '?');
    const char *end = q ? q : url + wl_strlen(url);
    for (const char *p = url; p < end; p++) if (*p == '/') b = p + 1;
    e = end;
    int n = 0;
    for (const char *p = b; p < e && n < max - 1; p++) {
        char c = *p;
        if (c == '%' || c == ':' || c == '\\' || c == '*' || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
        out[n++] = c;
    }
    out[n] = 0;
    if (!n) wl_strncpy0(out, "download.bin", max);
}

static void fmt_mb(char *b, int max, u32 bytes)
{
    u32 kb = bytes / 1024;
    wl_snprintf(b, max, "%u.%u MB", kb / 1024, (kb % 1024) * 10 / 1024);
}

/* 0 = saved as `saved`, < 0 = failed (the message is on the console) */
int wl_download(const char *url, const char *want_name, char *saved, int saved_max)
{
    char nm[96], path[WL_PATH], b[160];
    if (want_name && want_name[0]) wl_strncpy0(nm, want_name, sizeof nm);
    else name_from_url(url, nm, sizeof nm);
    if (api->version < 30 || !api->net_fetch_begin || !api->file_create) {
        say("This PicoOS kernel cannot stream downloads into files (needs api 30).\r\n");
        return -1;
    }
    if (api->net_up && api->net_up() < 0) {   /* 0 = has an address (it also starts DHCP) */
        say("There is no network connection. Open Network on the desktop and press Connect.\r\n");
        return -1;
    }
    /* the same name in Downloads/: downloading a program again replaces the
     * old copy (the file is only swapped in when the new one is complete),
     * no "putty (1).exe" copies that fill the stick */
    wl_snprintf(path, sizeof path, "Downloads/%s", nm);
    for (char *c = path + 10; *c; c++) if (*c == ' ') *c = '_';
    wl_snprintf(b, sizeof b, "Downloading %s\r\nfrom %.70s%s\r\n\r\n", path, url, wl_strlen(url) > 70 ? "..." : "");
    say(b);
    int tries = 0;
again:;
    int fh = api->file_create(path, 0);
    if (fh < 0) {
        say(fh == -4 ? "USB storage is not available - a PicoOS USB stick is needed to save downloads.\r\n"
          : fh == -2 ? "There is not enough free space on the USB stick.\r\n"
                     : "The file could not be created on the USB stick.\r\n");
        return -1;
    }
    int job = api->net_fetch_begin(url, 0, 0, fh, 0);
    for (int w = 0; job == -12 && w < 50; w++) { api->sleep(100); job = api->net_fetch_begin(url, 0, 0, fh, 0); }
    if (job < 0) { api->file_abort(fh); wl_snprintf(b, sizeof b, "The download could not start (error %d).\r\n", job); say(b); return -1; }
    int cx, cy, cw, ch;
    wl_con_info(&cx, &cy, &cw, &ch);
    u32 t0 = api->ms(), last = 0, got = 0, total = 0;
    char status[256];
    int rc;
    for (;;) {
        status[0] = 0;
        rc = api->net_fetch_poll(job, &got, &total, status, sizeof status);
        u32 now = api->ms();
        if (rc != 1 || now - last > 250) {
            last = now;
            u32 secs = (now - t0) / 1000 + 1;
            char g[24], t[24];
            fmt_mb(g, sizeof g, got);
            int bar = 40, fill = 0;
            if (total) { u32 per = total / 1000 ? got / (total / 1000) : 0; if (per > 1000) per = 1000; fill = (int)(per * (u32)bar / 1000); }
            wl_con_goto(0, cy);
            wl_con_attr(0x0A);
            char line[100]; int k = 0;
            line[k++] = '[';
            for (int i = 0; i < bar; i++) line[k++] = i < fill ? '#' : (total ? '.' : (i == (int)(secs % bar) ? '>' : '.'));
            line[k++] = ']'; line[k] = 0;
            say(line);
            wl_con_attr(0x07);
            if (total) { fmt_mb(t, sizeof t, total); wl_snprintf(b, sizeof b, " %s / %s  %u KB/s   ", g, t, got / 1024 / secs); }
            else wl_snprintf(b, sizeof b, " %s  %u KB/s   ", g, got / 1024 / secs);
            say(b);
            wl_ui_frame();
        }
        if (rc != 1) break;
        wl_ui_input();
        if (wl_con_kbhit() && wl_con_getch(0) == 27) {
            api->net_fetch_cancel(job); api->file_abort(fh);
            say("\r\n\r\nCancelled - nothing was saved.\r\n");
            return -1;
        }
        api->sleep(30);
    }
    say("\r\n");
    if (rc < 0) {
        api->file_abort(fh);
        if (rc != -43 && rc != -46 && ++tries <= 2) {
            wl_snprintf(b, sizeof b, "The connection broke (error %d) - trying again.\r\n", rc); say(b);
            wl_con_info(&cx, &cy, &cw, &ch);
            goto again;
        }
        if (rc == -43) say("The USB stick is full - nothing was saved.\r\n");
        else if (rc == -44) { wl_snprintf(b, sizeof b, "The server refused: %.80s\r\n", status); say(b); }
        else { wl_snprintf(b, sizeof b, "The download failed (error %d). Nothing was saved.\r\n", rc); say(b); }
        return -1;
    }
    int fr = api->file_finish(fh, got);
    if (fr < 0) { say(fr == -3 ? "The USB stick is full - nothing was saved.\r\n" : "The file could not be saved.\r\n"); return -1; }
    char g[24]; fmt_mb(g, sizeof g, got);
    wl_con_attr(0x0A);
    wl_snprintf(b, sizeof b, "Saved %s (%s) in %u s.\r\n", path, g, (api->ms() - t0) / 1000);
    say(b);
    wl_con_attr(0x07);
    if (saved) wl_strncpy0(saved, path, saved_max);
    return 0;
}

static int read_line(const char *prompt, char *buf, int max)
{
    say(prompt);
    int n = wl_con_read(buf, max - 1, 0);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ')) n--;
    if (n < 0) n = 0;
    buf[n] = 0;
    int s = 0; while (buf[s] == ' ') s++;
    if (s) { int i = 0; while (buf[s + i]) { buf[i] = buf[s + i]; i++; } buf[i] = 0; n -= s; }
    return n;
}

static int ask_yes(void)
{
    for (;;) {
        wl_ui_frame();
        if (!wl_con_kbhit()) { wl_ui_input(); api->sleep(10); continue; }
        int k = wl_con_getch(0);
        if (k == 'y' || k == 'Y' || k == 'j' || k == 'J' || k == '\r') return 1;
        if (k == 'n' || k == 'N' || k == 27) return 0;
    }
}

void wl_run_downloaded(const char *path);      /* wl_main.c */

static void get_one(const char *url, const char *file)
{
    wl_con_reset();
    wl_con_show(1);
    wl_con_title("WinLite - download");
    char saved[WL_PATH];
    int r = wl_download(url, file, saved, sizeof saved);
    if (r == 0) {
        const char *dot = wl_strrchr(saved, '.');
        if (dot && (!wl_stricmp(dot, ".exe") || !wl_stricmp(dot, ".bat") || !wl_stricmp(dot, ".cmd"))) {
            say("\r\nRun it now? (Y/N) ");
            if (ask_yes()) { wl_run_downloaded(saved); return; }
        } else say("\r\nIt is in the Downloads folder (File Explorer).\r\n");
    }
    say("\r\nPress any key.");
    wl_ui_frame();
    while (!wl_con_kbhit()) { wl_ui_input(); wl_ui_frame(); api->sleep(10); }
    wl_con_getch(0);
}

static void draw(int sel)
{
    wl_con_reset();
    wl_con_show(1);
    wl_con_title("WinLite - get programs");
    wl_con_fill(' ', 0x1F, 0, 0, 80, 1);
    wl_con_attr(0x1F);
    wl_con_goto(2, 0); say("Get programs  -  WinLite downloads them onto the USB stick (Downloads)");
    wl_con_attr(0x07);
    wl_con_goto(2, 2); say("Up/Down choose, Enter downloads, Esc goes back. Downloads can be cancelled with Esc.");
    for (int i = 0; i <= NCAT; i++) {
        int at = i == sel ? 0x70 : (i == NCAT ? 0x0E : 0x07);
        wl_con_fill(' ', at, 2, 4 + i, 76, 3);
        wl_con_attr(at);
        wl_con_goto(4, 4 + i);
        char b[90];
        if (i < NCAT) wl_snprintf(b, sizeof b, "%-42.42s %-30.30s", catalog[i].name, catalog[i].desc);
        else wl_snprintf(b, sizeof b, "Download from a link...  (type or paste any address)");
        say(b);
    }
    wl_con_attr(0x07);
    wl_con_goto(2, 6 + NCAT);
    say("Note: every program comes from its maker's own server; nothing is bundled.");
    wl_con_goto(79, 24);
}

void wl_get_programs(void)
{
    int sel = 0, prev_b = 0;
    for (;;) {
        draw(sel);
        int go = 0;
        while (!go) {
            wl_ui_input();
            wl_ui_frame();
            if ((wl_mouse_b & 1) && !(prev_b & 1)) {
                int ch = wl_con_pixel_h(), cw = wl_con_pixel_w();
                int ox = (wl_W - cw) / 2, oy = (wl_H - ch) / 2 > 0 ? (wl_H - ch) / 2 : 0;
                int row = (wl_mouse_y - oy - 22) / 16 - 4;
                if (wl_mouse_x >= ox && row >= 0 && row <= NCAT) { if (row == sel) go = 2; else { sel = row; go = 1; } }
            }
            prev_b = wl_mouse_b;
            if (go) break;
            if (!wl_con_kbhit()) { api->sleep(10); continue; }
            int k = wl_con_getch(0);
            if (k == 0xE0 || k == 0) {
                int e = wl_con_getch(0);
                if (e == 72 && sel > 0) { sel--; go = 1; }
                else if (e == 80 && sel < NCAT) { sel++; go = 1; }
            } else if (k == '\r' || k == '\n' || k == ' ') go = 2;
            else if (k == 27) return;
        }
        if (go != 2) continue;
        if (sel < NCAT) get_one(catalog[sel].url, catalog[sel].file);
        else {
            wl_con_reset(); wl_con_show(1); wl_con_title("WinLite - download from a link");
            char url[600];
            say("Type or paste (Ctrl+V) the address of the file and press Enter.\r\nAn empty line goes back.\r\n\r\n");
            if (read_line("Link: ", url, sizeof url) > 0) {
                if (wl_strnicmp(url, "http://", 7) && wl_strnicmp(url, "https://", 8)) {
                    char t[620]; wl_snprintf(t, sizeof t, "https://%s", url); wl_strncpy0(url, t, sizeof url);
                }
                say("\r\n");
                get_one(url, 0);
            }
        }
    }
}

/* DOWNLOAD url [name] in the Command Prompt */
int wl_cmd_download(const char *rest)
{
    while (*rest == ' ') rest++;
    if (!*rest) {
        say("Downloads a file onto the USB stick (folder Downloads).\r\n"
            "  DOWNLOAD https://address/of/file.exe [name.exe]\r\n");
        return 1;
    }
    char url[600], nm[96] = "";
    int i = 0;
    while (rest[i] && rest[i] != ' ' && i < (int)sizeof url - 1) { url[i] = rest[i]; i++; }
    url[i] = 0;
    const char *p = rest + i; while (*p == ' ') p++;
    if (*p) wl_strncpy0(nm, p, sizeof nm);
    if (wl_strnicmp(url, "http://", 7) && wl_strnicmp(url, "https://", 8)) {
        char t[620]; wl_snprintf(t, sizeof t, "https://%s", url); wl_strncpy0(url, t, sizeof url);
    }
    char saved[WL_PATH];
    return wl_download(url, nm[0] ? nm : 0, saved, sizeof saved) == 0 ? 0 : 1;
}
