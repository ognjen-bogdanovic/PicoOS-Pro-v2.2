/* wl_main.c -- WinLite's entry point.  Started with a file (the Files app
 * "open with", or the command line) it runs that program or batch file;
 * started on its own it shows the launcher: every Windows program on the
 * disk, plus the Command Prompt. */
#include "wl.h"

void wl_prompt(void);
int  wl_run_exe(const char *path, const char *args);
void wl_get_programs(void);
void wl_fault_init(void);

/* The demo programs (our own C code, built with mingw - no Microsoft
 * files) travel inside winlite.pico and are written to the folder
 * "WinLite Demos" on first start, so nothing lands loose on the disk. */
#define EMBED(sym, file) \
    __asm__(".section .rodata\n.balign 4\n.globl " #sym "\n" #sym ":\n.incbin \"" file "\"\n" \
            ".globl " #sym "_end\n" #sym "_end:\n.previous\n"); \
    extern const u8 sym[], sym##_end[];
EMBED(demo_msgbox, "apps/winlite/demos/msgbox.exe")
EMBED(demo_dlltest, "apps/winlite/demos/dlltest.exe")
EMBED(demo_mathlib, "apps/winlite/demos/mathlib.dll")
EMBED(demo_hello, "apps/winlite/demos/hello.exe")
EMBED(demo_paint, "apps/winlite/demos/paint.exe")
EMBED(demo_snake, "apps/winlite/demos/snake.exe")
EMBED(demo_bat, "apps/winlite/demos/demo.bat")
#define DEMODIR "WinLite Demos/"

static void install_demos(void)
{
    static const struct { const char *name; const u8 *a, *b; } d[] = {
        { "msgbox.exe", demo_msgbox, demo_msgbox_end },
        { "dlltest.exe", demo_dlltest, demo_dlltest_end },
        { "mathlib.dll", demo_mathlib, demo_mathlib_end },
        { "hello.exe", demo_hello, demo_hello_end },
        { "paint.exe", demo_paint, demo_paint_end },
        { "snake.exe", demo_snake, demo_snake_end },
        { "demo.bat", demo_bat, demo_bat_end },
    };
    char probe[4];
    if (api->fs_read("winlite.demos", probe, sizeof probe) > 0 && probe[0] == '2') return;   /* done once */
    if (api->fs_batch) api->fs_batch(1);
    for (unsigned i = 0; i < sizeof d / sizeof d[0]; i++) {
        char n[WL_PATH]; wl_strcpy(n, DEMODIR); wl_strcat(n, d[i].name);
        u32 sz;
        if (api->fs_size && api->fs_size(n, &sz) >= 0) continue;
        api->fs_write(n, (const char *)d[i].a, (u32)(d[i].b - d[i].a));
    }
    api->fs_write("winlite.demos", "2\n", 2);
    if (api->fs_batch) api->fs_batch(0);
}

static int g_argc;
static char **g_argv;

static void say(const char *s) { wl_con_write(s, wl_strlen(s)); }

static void wait_key(void)
{
    while (wl_con_kbhit()) wl_con_getch(0);
    wl_con_getch(0);
}

static void report(const char *path, int rc)
{
    char b[400];
    if (rc == -1) {
        wl_con_show(1);
        wl_con_attr(0x0C);
        wl_snprintf(b, sizeof b, "\r\n%s could not run:\r\n", path);
        say(b);
        wl_con_attr(0x07);
        say(wl_last_error_text[0] ? wl_last_error_text : "unknown error");
        say("\r\n");
        if (wl_proc.missing[0]) {
            say("\r\nWinLite does not provide these functions yet:\r\n");
            say(wl_proc.missing);
            say("\r\n");
        }
    }
}

/* A graphics driver package (NVIDIA GeForce, AMD Radeon/Adrenalin, Intel
 * graphics)? Those install a driver into the Windows kernel; there is no
 * Windows kernel here, so instead of unpacking hundreds of MB for nothing,
 * say so and point at what PicoOS does itself. */
static int is_gpu_driver_package(const char *name)
{
    char low[WL_PATH];
    int i = 0;
    for (; name[i] && i < WL_PATH - 1; i++) low[i] = (char)wl_tolower((unsigned char)name[i]);
    low[i] = 0;
    static const char *const marks[] = { "whql", "geforce", "nvidia", "-desktop-win", "-notebook-win",
                                         "radeon", "adrenalin", "amd-software", "gfx_win", "igfx",
                                         "intel-graphics", "arc-graphics", 0 };
    for (int k = 0; marks[k]; k++) if (wl_strstr(low, marks[k])) return 1;
    return 0;
}

static void explain_gpu_driver(const char *path)
{
    char b[160];
    wl_con_show(1);
    wl_con_attr(0x0E);
    wl_snprintf(b, sizeof b, "\r\n%s is a Windows graphics driver.\r\n\r\n", path);
    say(b);
    wl_con_attr(0x07);
    say("A graphics driver is loaded into the Windows kernel (64-bit .sys files).\r\n"
        "PicoOS has no Windows kernel, and WinLite runs 32-bit programs only,\r\n"
        "so this driver cannot work here - not even when it installs.\r\n\r\n"
        "PicoOS drives the graphics card itself:\r\n"
        "  - the picture: the card's own firmware framebuffer at the monitor's\r\n"
        "    native resolution (right-click the desktop: Display resolution)\r\n"
        "  - sound over HDMI / DisplayPort through the card: built in, choose\r\n"
        "    the NVIDIA / HDMI output in Desktop settings - Sound output\r\n"
        "  - what was found: This PC - Graphics\r\n\r\n"
        "For the official NVIDIA driver use NVHost (Store - Drivers): it loads\r\n"
        "NVIDIA's own 32-bit kernel driver (391.35) in its NT host.\r\n");
}

/* run one file and keep a text program's output on screen until a key */
char wl_exit_file[48];
static void run_one(const char *path, const char *args)
{
    {
        const char *bn = path;
        for (const char *p = path; *p; p++) if (*p == '/') bn = p + 1;
        if (is_gpu_driver_package(bn)) {
            wl_con_reset();
            explain_gpu_driver(bn);
            say("\r\nPress any key.");
            wl_ui_frame();
            wait_key();
            return;
        }
    }
    /* "Downloads/game.exe": the program runs in its own folder, so it
     * finds the DLLs and data files next to it like on Windows */
    const char *b = path;
    for (const char *p = path; *p; p++) if (*p == '/') b = p + 1;
    wl_cwd[0] = 0;
    if (b != path && b - path < WL_PATH) { int i = 0; for (; path + i < b; i++) wl_cwd[i] = path[i]; wl_cwd[i] = 0; }
    path = b;
    wl_con_reset();
    const char *dot = wl_strrchr(path, '.');
    int is_bat = dot && (!wl_stricmp(dot, ".bat") || !wl_stricmp(dot, ".cmd"));
    if (is_bat) wl_con_title(path);
    if (!wl_exit_file[0]) { wl_pid = wl_new_pid(); wl_ppid = 0x40; }   /* started from the desktop */
    int rc = wl_run_program(path, args);
    int child = wl_exit_file[0] != 0;
    if (wl_exit_file[0]) {                     /* tell the parent program (CreateProcess) */
        char t[16]; wl_snprintf(t, sizeof t, "%u", rc == -1 ? 1u : (u32)rc);
        api->fs_write(wl_exit_file, t, wl_strlen(t));
        wl_exit_file[0] = 0;
    }
    int gui = wl_proc.gui && rc != -1;
    report(path, rc);
    if (child) return;                         /* started by another program: its window just closes, as on Windows */
    if (!gui || rc == -1) {
        char b[96];
        if (rc != -1) { wl_snprintf(b, sizeof b, "\r\n[%s finished with exit code %d] Press any key.", path, rc); say(b); }
        else say("\r\nPress any key.");
        wl_ui_frame();
        wait_key();
    }
}

void wl_run_downloaded(const char *path) { run_one(path, ""); }

/* ------------------------------------------------------------ launcher -- */
#define MAXP 64
static char names[MAXP][WL_PATH];
static int nnames;

static void scan(void)
{
    nnames = 0;
    wl_strcpy(names[nnames++], "Command Prompt");
    wl_strcpy(names[nnames++], "Get programs (download from the internet)");
    /* every .exe / .bat / .cmd in every folder */
    static const char *exts[] = { ".exe", ".bat", ".cmd", 0 };
    for (int k = 0; exts[k]; k++) {
        char nm[WL_PATH];
        for (int i = 0; nnames < MAXP && api->fs_name(i, nm, sizeof nm); i++) {
            const char *dot = wl_strrchr(nm, '.');
            if (dot && !wl_stricmp(dot, exts[k])) wl_strcpy(names[nnames++], nm);
        }
    }
}

static void draw_launcher(int sel, int top, int rows)
{
    wl_con_reset();
    wl_con_show(1);
    wl_con_title("WinLite - run Windows programs");
    wl_con_attr(0x1F);
    wl_con_fill(' ', 0x1F, 0, 0, 80, 1);
    wl_con_goto(2, 0); say("WinLite 1.0  -  Windows programs on this computer");
    wl_con_attr(0x07);
    wl_con_goto(2, 2); say("Up/Down choose, Enter runs, R refreshes, Esc closes WinLite.");
    wl_con_goto(2, 3); say("Tip: in File Explorer, double-click any .exe or .bat file to run it.");
    for (int i = 0; i < rows && top + i < nnames; i++) {
        int idx = top + i;
        int at = idx == sel ? 0x70 : (idx <= 1 ? 0x0E : 0x07);
        wl_con_fill(' ', at, 2, 5 + i, 76, 3);
        wl_con_attr(at);
        wl_con_goto(4, 5 + i);
        char b[80];
        const char *dot = wl_strrchr(names[idx], '.');
        const char *kind = idx <= 1 ? "built-in" : (dot && !wl_stricmp(dot, ".exe")) ? "program" : "batch file";
        wl_snprintf(b, sizeof b, "%-58.58s %s", names[idx], kind);
        say(b);
    }
    wl_con_attr(0x07);
    if (nnames == 2) { wl_con_goto(4, 7); say("No .exe or .bat files yet. Choose Get programs to download some."); }
    wl_con_goto(79, 24);
}

static void launcher(void)
{
    int sel = 0, top = 0, rows = 18;
    scan();
    int prev_b = 0;
    for (;;) {
        if (sel < top) top = sel;
        if (sel >= top + rows) top = sel - rows + 1;
        draw_launcher(sel, top, rows);
        int go = 0;
        while (!go) {
            wl_ui_input();
            wl_ui_frame();
            /* mouse: a click on a row selects it, a second click runs it */
            if ((wl_mouse_b & 1) && !(prev_b & 1)) {
                int ch = wl_con_pixel_h(), cw = wl_con_pixel_w();
                int ox = (wl_W - cw) / 2, oy = (wl_H - ch) / 2 > 0 ? (wl_H - ch) / 2 : 0;
                int row = (wl_mouse_y - oy - 22) / 16 - 5;
                if (wl_mouse_x >= ox && row >= 0 && row < rows && top + row < nnames) {
                    if (top + row == sel) go = 2; else { sel = top + row; go = 1; }
                }
            }
            prev_b = wl_mouse_b;
            if (go) break;
            if (!wl_con_kbhit()) { api->sleep(10); continue; }
            int k = wl_con_getch(0);
            if (k == 0xE0 || k == 0) {
                int e = wl_con_getch(0);
                if (e == 72 && sel > 0) { sel--; go = 1; }
                else if (e == 80 && sel < nnames - 1) { sel++; go = 1; }
                else if (e == 73) { sel = sel > rows ? sel - rows : 0; go = 1; }
                else if (e == 81) { sel = sel + rows < nnames ? sel + rows : nnames - 1; go = 1; }
                else if (e == 71) { sel = 0; go = 1; }
                else if (e == 79) { sel = nnames - 1; go = 1; }
            } else if (k == '\r' || k == '\n' || k == ' ') go = 2;
            else if (k == 27) return;
            else if (k == 'r' || k == 'R') { scan(); if (sel >= nnames) sel = nnames - 1; go = 1; }
        }
        if (go == 2) {
            if (sel == 0) wl_prompt();
            else if (sel == 1) wl_get_programs();
            else { char n[WL_PATH]; wl_strcpy(n, names[sel]); run_one(n, ""); }
            scan();
            if (sel >= nnames) sel = nnames - 1;
        }
    }
}

static void real_main(u32 unused)
{
    (void)unused;
    wl_ui_init();
    wl_fault_init();
    install_demos();
    if (g_argc >= 2 && g_argv[1] && g_argv[1][0]) {
        /* the file to run, then its arguments */
        char args[300] = "";
        for (int i = 2; i < g_argc; i++) {
            if (i > 2) wl_strcat(args, " ");
            if (wl_strlen(args) + wl_strlen(g_argv[i]) + 2 < sizeof args) wl_strcat(args, g_argv[i]);
        }
        /* "file\x02arguments" when another WinLite program started it */
        static char f[WL_PATH + 300];
        wl_strncpy0(f, g_argv[1], sizeof f);
        char *sep = wl_strchr(f, 2);
        if (sep) { *sep = 0; if (!args[0]) wl_strncpy0(args, sep + 1, sizeof args); }
        if (args[0] == '@' && args[1] == '@') {
            /* a long command line handed over in a file */
            static char big[2048];
            char af[64]; wl_strncpy0(af, args + 2, sizeof af);
            int n = api->fs_read(af, big, sizeof big - 1);
            big[n > 0 ? n : 0] = 0;
            api->fs_delete(af);
            char *a = big;
            if (a[0] == 1 && !wl_strncmp(a + 1, "EXIT=", 5)) {   /* started by CreateProcess */
                char *nl = wl_strchr(a, '\n');
                if (nl) { *nl = 0; wl_strncpy0(wl_exit_file, a + 6, sizeof wl_exit_file); a = nl + 1; }
            }
            if (a[0] == 1 && !wl_strncmp(a + 1, "PID=", 4)) {    /* its process id and the parent's */
                char *nl = wl_strchr(a, '\n');
                if (nl) {
                    *nl = 0;
                    u32 p = (u32)wl_strtol(a + 5, 0, 10); char *c = wl_strchr(a + 5, ',');
                    if (p) wl_pid = p;
                    if (c) wl_ppid = (u32)wl_strtol(c + 1, 0, 10);
                    a = nl + 1;
                }
            }
            run_one(f, a);
            return;
        }
        run_one(f, args);
        return;
    }
    launcher();
}

int app_main(int argc, char **argv)
{
    g_argc = argc; g_argv = argv;
    if (api->version < 29 || !api->tls_segment) {
        api->gfx_mode(1);
        static const char *msg = "WinLite needs PicoOS with kernel api 29 or newer.";
        (void)msg;
        api->puts("WinLite needs PicoOS with kernel api 29 or newer.\n");
        api->sleep(3000);
        return 1;
    }
    /* the task stack is small: the host side of WinLite runs on its own */
    u32 ss = 512 * 1024;
    u8 *stack = api->malloc(ss);
    if (!stack) return 1;
    wl_call_on_stack(stack + ss - 16, (void *)real_main, 0);
    api->free(stack);
    return 0;
}
