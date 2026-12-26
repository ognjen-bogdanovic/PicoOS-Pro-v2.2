/* menu_host.c -- the real desktop (apps/menu.c) and the real window manager
 * (kernel/wm.c) running on the host against a fake screen. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "hshim.h"
#include "picoapp.h"

/* ---- wm.c entry points (separate translation unit) ---- */
int  wm_spawn(const char *, int, int);
int  wm_spawn_args(const char *, int, char **, int, int);
int  wm_info(int, u8 **, int *, int *);
int  wm_dirty(int, int *);
void wm_input(int, int, int, int, int, int);
void wm_key(int, int);
void wm_close(int);
int  wm_cursor(int, int *, int *);
struct wm_surf *wm_self(void);
void wm_putc(struct wm_surf *, char);
void wm_puts(struct wm_surf *, const char *);
void wm_setcolor(struct wm_surf *, int, int);
void wm_gotoxy(struct wm_surf *, int, int);
void wm_clear(struct wm_surf *);
void wm_fill(struct wm_surf *, int, int, int, int, int);
void wm_text(struct wm_surf *, int, int, const char *, int, int);
void wm_pixel(struct wm_surf *, int, int, int);
int  wm_key_pop(struct wm_surf *);
extern const u8 font8x16[256][16];

/* ---- fake kernel services wm.c needs ---- */
static int cur_pid, killed[64], npid = 100;
static int prog_kind[64];
static struct wm_surf *prog_surf[64];
static char last_spawn[32];
static int spawn_count, last_spawn_argc;
static char last_spawn_argv[2][40];
int  task_self(void) { return cur_pid; }
int  task_done(int p) { return killed[p - 100]; }
int  task_kill(int p) { killed[p - 100] = 1; return 0; }
void task_reap(int p) { (void)p; }
void sleep_ms(u32 ms) { (void)ms; }
const u8 *gfx_glyph(int c) { return font8x16[(u8)c]; }
void *fs_find(const char *n) { (void)n; return (void *)1; }
int  store_extract(const char *n) { (void)n; return 0; }
void wm_attach(struct wm_surf *s, int pid);
int  pico_bg_surf(const char *name, int argc, char **argv, void *surf)
{
    last_spawn_argc = argc;
    for (int i = 0; i < 2; i++) {
        last_spawn_argv[i][0] = 0;
        if (i < argc && argv && argv[i]) { strncpy(last_spawn_argv[i], argv[i], 39); last_spawn_argv[i][39] = 0; }
    }
    if (getenv("SCEN") && !strcmp(getenv("SCEN"), "launchfail")) return -1;
    strncpy(last_spawn, name, sizeof(last_spawn) - 1);
    last_spawn[sizeof(last_spawn) - 1] = 0;
    spawn_count++;
    int pid = npid++;
    prog_kind[pid - 100] = name[0] == 's' ? 2 : name[0] == 'w' ? 3 : 1;
    prog_surf[pid - 100] = surf;
    wm_attach(surf, pid);
    return pid;
}

/* ---- the fake machine ---- */
#define SW 1024
#define SH 768
static u32 fb[SW * SH];
static u8  pal[768];
static int tick_n, mouse_x = 400, mouse_y = 300, mouse_b;
static int blit_calls, raw_polls, direct_cursor_on;
static u32 last_sleep_ms;
static int pending_keys[64], npk;
static char shotname[64];

static int compact_screen(void)
{ const char *s = getenv("SCEN"); return s && !strcmp(s, "audiocompact"); }
static int host_w(void) { return compact_screen() ? 640 : SW; }
static int host_h(void) { return compact_screen() ? 480 : SH; }

static void dump(const char *name)
{
    FILE *f = fopen(name, "wb");
    fprintf(f, "P6\n%d %d\n255\n", host_w(), host_h());
    for (int y = 0; y < host_h(); y++) for (int x = 0; x < host_w(); x++) {
        u32 v = fb[y * SW + x];
        fputc(v >> 16, f); fputc((v >> 8) & 255, f); fputc(v & 255, f);
    }
    fclose(f);
}

static int f_gfx_mode(int on) { (void)on; return 1; }
static int f_gfx_size(int *w, int *h) { *w = host_w(); *h = host_h(); return 1; }
static int f_gfx256(void) { return 1; }
static void f_setpal(const u8 *p) { memcpy(pal, p, 768); }
static int f_blit_rect(const u8 *fr, int fw, int fh, int x, int y, int w, int h)
{
    (void)fh;
    blit_calls++;
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) {
            const u8 *c = pal + fr[j * fw + i] * 3;
            fb[j * SW + i] = (u32)c[0] << 16 | (u32)c[1] << 8 | c[2];
        }
    return 1;
}
static int f_mouse_px(int *x, int *y, int *b) { *x = mouse_x; *y = mouse_y; *b = mouse_b; return 1; }
static int f_mouse_px_raw(int *x, int *y, int *b)
{ raw_polls++; return f_mouse_px(x, y, b); }
static int f_wheel(void) { return 0; }
static void f_cursor_at(int x, int y, int on)
{ (void)x; (void)y; if (on) direct_cursor_on++; }
static void f_cursor(int on) { (void)on; }
static void f_rtc(int *h, int *m, int *s) { *h = 14; *m = 7; *s = 0; }
static int f_usb_mouse(void) { return 1; }
static const char *progs[] = { "hello.pico", "snake.pico", "web.pico", "store.pico",
                                "doom.pico", "calculator.pico", "gl3d.pico", "drive.pico" };
static const char long_game[] = "TinyTown-Deluxe-Edition.pico";
static int scen_is(const char *name)
{ const char *s = getenv("SCEN"); return s && !strcmp(s, name); }
static const char *program_name(int i)
{
    int base = (int)(sizeof progs / sizeof progs[0]);
    if (i >= 0 && i < base) return progs[i];
    if (i == base && scen_is("longname")) return long_game;
    return NULL;
}
static int f_programs(int i, char *n, u32 *sz)
{
    const char *s = program_name(i);
    if (!s) return 0;
    memset(n, 0, 16); strncpy(n, s, 15);       /* exact historical ABI */
    if (sz) *sz = 1000;
    return 1;
}
static int f_programs_full(int i, char *n, u32 *sz)
{
    const char *s = program_name(i);
    if (!s) return 0;
    memset(n, 0, 32); strncpy(n, s, 31);
    if (sz) *sz = 1000;
    return 1;
}
static int f_files(int i, char *n, u32 *sz)
{
    if (i == 0 && scen_is("imageopen")) {
        memset(n, 0, 16); strncpy(n, "My Photo.JPEG", 15); if (sz) *sz = 1234; return 1;
    }
    return 0;
}
static void f_meminfo(pico_mem_t *m) { m->total = 64 << 20; m->used = 12 << 20; m->free_bytes = 52 << 20; m->blocks = 40; m->kernel_bytes = 300000; }
static int f_tasks(int i, pico_task_t *t) { (void)i; (void)t; return 0; }
static u32 f_ticks(void) { return (u32)tick_n; }
static u32 f_ms(void) { return (u32)tick_n * 10; }
static void f_free(void *p) { free(p); }
static void *f_malloc(size_t n) { return malloc(n); }
static int f_poll(void) { if (!npk) return 0; int k = pending_keys[0]; memmove(pending_keys, pending_keys + 1, sizeof(int) * (size_t)--npk); return k; }
static int f_run(const char *n, int c, char **v)
{ (void)n; (void)c; (void)v; return scen_is("launchfail") ? -1 : 0; }
static void f_none(void) {}
static void f_clock(int *h, int *m, int *s, int *y, int *mo, int *d) { *h = 14; *m = 7; *s = 0; *y = 2026; *mo = 10; *d = 20; }
static const u8 *f_glyph_rows(int c) { return font8x16[(u8)c]; }
static int net_state = 1;   /* 0 no card, 1 card without address, 2 connected */
static int f_net_status(char *b, int m) { (void)m;
    if (net_state == 0) { strcpy(b, "no network card"); return -1; }
    strcpy(b, net_state == 1 ? "rtl8168 no address" : "rtl8168 192.168.1.194"); return 0; }
static int f_net_detail(char *b, int m)
{
    (void)m;
    strcpy(b, net_state == 2 ?
        "link: carrier detected, 100 Mb/s\nMAC 30:5a:3a:45:9f:c6\nIP 192.168.1.194, mask 255.255.255.0\nGW 192.168.1.1, DNS 192.168.1.1\nTX 6 (ok 6, failed 0), RX 24\nRX: ARP 8, IPv4 16, DHCP 0\nDHCP offers 0, ACKs 0; address passive /24\nchip 0x4c000000 ports phy-ok 8168g-init" :
        "link: carrier detected, 100 Mb/s\nMAC 30:5a:3a:45:9f:c6\nIP 0.0.0.0, mask 0.0.0.0\nGW 0.0.0.0, DNS 0.0.0.0\nTX 8 (ok 8, failed 0), RX 16\nRX: ARP 5, IPv4 11, DHCP 0\nDHCP offers 0, ACKs 0; address none\nchip 0x4c000000 ports phy-ok 8168g-init");
    return 0;
}
static int f_net_up(void) { net_state = 2; return 0; }
static int fake_job_left, fake_job_test;
static int f_net_start(int test)
{ fake_job_left = 12; fake_job_test = test; return 1; }
static int f_net_poll(void)
{
    if (fake_job_left <= 0) return -1;
    if (--fake_job_left) return 1;
    net_state = 2;
    if (fake_job_test && getenv("SCEN") && !strcmp(getenv("SCEN"), "netdns")) return -2;
    if (fake_job_test && getenv("SCEN") && !strcmp(getenv("SCEN"), "netarp")) return -5;
    return 0;
}
static int f_net_test_info(u32 *got, u32 *ms, char *st, int sm)
{
    (void)sm;
    if (!fake_job_test) return -1;
    if (getenv("SCEN") && !strcmp(getenv("SCEN"), "netdns")) {
        *got = 0; *ms = 0; strcpy(st, "Numeric IP also fails; this is not DNS-only.");
        return 0;
    }
    if (getenv("SCEN") && !strcmp(getenv("SCEN"), "netarp")) {
        *got = 0; *ms = 0; strcpy(st, "No gateway ARP reply; DHCP/broadcast alone is insufficient.");
        return 0;
    }
    *got = 1256; *ms = 0; strcpy(st, "HTTP/1.1 200 OK");
    return 0;
}
static int f_net_get(const char *u, char *buf, u32 max, u32 *got, char *st, int sm)
{ (void)u; (void)max; (void)sm; strcpy(buf, "<html><title>Example Domain</title>"); *got = 1256; strcpy(st, "HTTP/1.1 200 OK"); return 0; }
static int f_usb_info(char *b, int m) { (void)m; strcpy(b, "usb ok"); return 6; }
static int f_usb_line(int i, char *b, int m) { (void)i; (void)b; (void)m; return 0; }
static char wallpaper_file[32];
static int wallpaper_len = -1, wallpaper_writes;
static unsigned char wallpaper_image[8 + 512 * 384];
static int wallpaper_image_len = -1;
static char launch_request[32];
static const char *f_win_launch(const char *name)
{
    if (name) { strncpy(launch_request, name, sizeof launch_request - 1); launch_request[sizeof launch_request - 1] = 0; return name; }
    if (!launch_request[0]) return NULL;
    static char result[32]; strcpy(result, launch_request); launch_request[0] = 0; return result;
}
static char audio_file[160];
static int audio_len = -1, audio_writes, audio_selected, audio_volume_value = 100, audio_muted, audio_busy;
static int audio_opened, audio_pcm_frames, audio_pcm_nonzero, audio_pcm_stereo_ok = 1;
static unsigned audio_pcm_hash = 2166136261u;
static int f_audio_open(int rate, int channels)
{
    if (audio_busy || audio_opened || rate != 48000 || channels != 2) return -1;
    audio_opened = 1; audio_pcm_frames = audio_pcm_nonzero = 0;
    audio_pcm_stereo_ok = 1; audio_pcm_hash = 2166136261u; return 0;
}
static int f_audio_write(const short *pcm, int frames)
{
    if (!audio_opened || !pcm || frames < 0) return -1;
    if (frames > 257) frames = 257;         /* force many responsive service turns */
    for (int i = 0; i < frames; i++) {
        short l = pcm[i * 2], r = pcm[i * 2 + 1];
        if (l || r) audio_pcm_nonzero++;
        if (l != r) audio_pcm_stereo_ok = 0;
        audio_pcm_hash = (audio_pcm_hash ^ (unsigned short)l) * 16777619u;
        audio_pcm_hash = (audio_pcm_hash ^ (unsigned short)r) * 16777619u;
    }
    audio_pcm_frames += frames; return frames;
}
static void f_audio_pause(int paused) { (void)paused; }
static void f_audio_close(void) { audio_opened = 0; }
static int f_audio_count(void) { return 3; }
static int f_audio_name(int i, char *b, int m)
{
    static const char *names[3] = {
        "AC'97 48 kHz stereo PCM",
        "NVIDIA HDA DP C0 P5 - manual no ELD",
        "NVIDIA HDA HDMI C0 P5 - manual no ELD"
    };
    if (i < 0 || i >= 3 || m <= 0) return 0;
    strncpy(b, names[i], (size_t)m - 1); b[m - 1] = 0; return 1;
}
static int f_audio_select(int i)
{
    if (i < 0) return audio_selected;
    if (i >= 3 || audio_busy || audio_opened) return -1;
    audio_selected = i; return 0;
}
static int f_audio_volume(int v) { if (v >= 0) audio_volume_value = v > 100 ? 100 : v; return audio_volume_value; }
static int f_audio_mute(int m) { if (m >= 0) audio_muted = !!m; return audio_muted; }
static int f_fs_read(const char *n, char *b, u32 m)
{
    const char *data; int len;
    if (!strcmp(n, "wallpaper.cfg")) { data = wallpaper_file; len = wallpaper_len; }
    else if (!strcmp(n, "wallpaper.img")) { data = (char *)wallpaper_image; len = wallpaper_image_len; }
    else if (!strcmp(n, "audio.cfg")) { data = audio_file; len = audio_len; }
    else return -1;
    if (len < 0) return -1;
    int keep = (u32)len < m ? len : (int)m;
    memcpy(b, data, (size_t)keep); return keep;
}
static int f_fs_write(const char *n, const char *b, u32 l)
{
    if (!strcmp(n, "wallpaper.img")) {
        if (l > sizeof wallpaper_image) return -1;
        memcpy(wallpaper_image, b, l); wallpaper_image_len = (int)l; return (int)l;
    }
    if (!strcmp(n, "wallpaper.cfg")) {
        if (l > sizeof(wallpaper_file)) return -1;
        memcpy(wallpaper_file, b, l); wallpaper_len = (int)l; wallpaper_writes++; return (int)l;
    }
    if (!strcmp(n, "audio.cfg")) {
        if (l > sizeof(audio_file)) return -1;
        memcpy(audio_file, b, l); audio_len = (int)l; audio_writes++; return (int)l;
    }
    return -1;
}
static void f_text(int x, int y, const char *s, int f, int b) { (void)x; (void)y; (void)s; (void)f; (void)b; }
static void f_power(int m) { (void)m; exit(0); }
static void f_puts(const char *s) { (void)s; }
static void f_setcolor(u8 a, u8 b) { (void)a; (void)b; }
static void f_clear(void) {}
static void f_shell(void) {}
static void send_key(int k) { pending_keys[npk++] = k; }

/* programs: what a windowed hello / snake / web would do each tick_n */
static void run_program(int slot)
{
    cur_pid = 100 + slot;
    struct wm_surf *s = prog_surf[slot];
    if (tick_n % 2 == 0 || tick_n < 3) {}
    if (prog_kind[slot] == 1) {                /* hello: terminal text */
        static int done[64];
        if (!done[slot]) {
            done[slot] = 1;
            wm_setcolor(s, 11, 1); wm_clear(s);
            wm_setcolor(s, 15, 1);
            wm_puts(s, "Hello from a windowed program!\n\n");
            wm_setcolor(s, 14, 1);
            wm_puts(s, "This text goes through putc() into the window,\nnot onto the screen.\n\n");
            for (int c = 0; c < 16; c++) { wm_setcolor(s, c, 1); wm_puts(s, "# colour "); wm_putc(s, (char)('A' + c)); wm_putc(s, '\n'); }
            wm_setcolor(s, 7, 1);
        }
    } else if (prog_kind[slot] == 2) {         /* snake: pixels */
        wm_fill(s, 0, 0, 640, 480, 0);
        for (int i = 0; i < 40; i++) wm_fill(s, 100 + i * 8, 200 + (i % 6) * 4 + ((tick_n / 3) % 9), 8, 8, 2 + (i & 1));
        wm_fill(s, 300, 100, 8, 8, 4);
        wm_text(s, 8, 8, "SCORE 120", 15, 0);
        wm_text(s, 8, 456, "arrows to steer, Esc to quit", 8, 0);
    }
    cur_pid = 0;
}

static void f_sleep(u32 ms)
{
    last_sleep_ms = ms;
    tick_n++;
    for (int i = 0; i < 64; i++) if (prog_surf[i] && !killed[i]) run_program(i);
    extern void script(void);
    script();
}

static void f_win_cursor(void) {}

picoapi_t fake;
picoapi_t *api = &fake;

#include "../../apps/menu.c"

static int btn_x(int id, int off) { return wins[id].x + wins[id].w - off + 15; }
static int btn_y(int id) { return wins[id].y + 15; }
static void click_at(int x, int y, int at)
{
    if (tick_n == at)     { mouse_x = x; mouse_y = y; mouse_b = 0; }
    if (tick_n == at + 1) { mouse_b = 1; }
    if (tick_n == at + 2) { mouse_b = 0; }
}
static void type(const char *s, int at)
{
    for (int i = 0; s[i]; i++) if (tick_n == at + i) send_key(s[i]);
}
void shot(const char *n) { dump(n); fprintf(stderr, "wrote %s (tick_n %d)\n", n, tick_n); }

static void dclick(int x, int y, int at)
{
    click_at(x, y, at); click_at(x, y, at + 4);
}
static void script_net(void)
{
    int ix, iy;
    if (tick_n == 5) { icon_pos(5, &ix, &iy); }
    icon_pos(5, &ix, &iy);
    if (tick_n == 3) shot("n0_desktop.ppm");
    dclick(ix + 30, iy + 25, 10);                              /* open Network */
    if (tick_n == 30) shot("n1_network_down.ppm");
    int id = win_find(W_NET);
    if (id >= 0) {
        int bx, by, bw, bh;
        net_btn_rect(&wins[id], 0, &bx, &by, &bw, &bh);
        click_at(bx + 40, by + 15, 40);                        /* Connect */
        if (tick_n == 42 && !net_busy) {
            fprintf(stderr, "FAIL: Connect did not start a background job\n"); exit(1);
        }
        if (tick_n == 43) { mouse_x += 37; mouse_y -= 11; }
        if (tick_n == 44) {
            if (!net_busy || mx != mouse_x || my != mouse_y) {
                fprintf(stderr, "FAIL: mouse/event loop stalled during network job\n"); exit(1);
            }
            fprintf(stderr, "ok: mouse moved while the network job was busy\n");
        }
        if (tick_n == 45) shot("n1b_background.ppm");
        if (tick_n == 60) shot("n2_connected.ppm");
        net_btn_rect(&wins[id], 1, &bx, &by, &bw, &bh);
        click_at(bx + 40, by + 15, 70);                        /* Test */
        if (tick_n == 100) {
            int arp = getenv("SCEN") && !strcmp(getenv("SCEN"), "netarp");
            int dns = getenv("SCEN") && !strcmp(getenv("SCEN"), "netdns");
            if (arp && (!contains(net_msg1, "No usable gateway route") || !contains(net_msg2, "No gateway ARP reply"))) {
                fprintf(stderr, "FAIL: graphical gateway-ARP failure was not explained\n"); exit(1);
            }
            shot(arp ? "n3_gateway_arp_failed.ppm" : dns ? "n3_dns_probe.ppm" : "n3_tested.ppm");
        }
        net_btn_rect(&wins[id], 2, &bx, &by, &bw, &bh);
        click_at(bx + 40, by + 15, 110);                       /* Browser */
    }
    if (tick_n == 150) { shot("n4_browser.ppm"); fprintf(stderr, "windows: %d\n", nord); exit(0); }
}

static u32 wallpaper_hash(const u8 *p, int n)
{
    u32 h = 2166136261u;
    for (int i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}

static void script_wallpaper(void)
{
    static u32 selected_hash, custom_hash;
    if (tick_n == 1) {
        u8 preview[64 * 48];
        u32 hashes[WALL_COUNT];
        if (WALL_COUNT != 12) { fprintf(stderr, "FAIL: wallpaper count\n"); exit(1); }
        for (int i = 0; i < WALL_COUNT; i++) {
            wall_render_custom(preview, 64, 48, i);
            hashes[i] = wallpaper_hash(preview, 64 * 48);
            for (int j = 0; j < i; j++) if (hashes[i] == hashes[j]) {
                fprintf(stderr, "FAIL: duplicate wallpaper thumbnails %d and %d\n", j, i); exit(1);
            }
        }
        if (wall_theme != 0 || load_wall_theme() != -1) {
            fprintf(stderr, "FAIL: clean wallpaper defaults\n"); exit(1);
        }
        fprintf(stderr, "ok: 12 distinct rendered wallpaper thumbnails\n");
    }
    if (tick_n == 3) shot("w0_desktop.ppm");
    if (tick_n == 5) { mouse_x = 400; mouse_y = 300; mouse_b = 2; }
    if (tick_n == 6) mouse_b = 0;
    click_at(420, 349, 10);                            /* Change wallpaper */
    if (tick_n == 20) {
        if (context_open || win_find(W_WALLPAPER) < 0) {
            fprintf(stderr, "FAIL: context action did not open gallery\n"); exit(1);
        }
        if (wall_sel != 0 || wall_before != 0) {
            fprintf(stderr, "FAIL: gallery selection was not initialised\n"); exit(1);
        }
        shot("w1_gallery.ppm");
        fprintf(stderr, "ok: graphical context menu opened the gallery\n");
    }
    {
        int id = win_find(W_WALLPAPER);
        if (id >= 0 && tick_n < 50) {
            int bx, by, bw, bh;
            wall_thumb_rect(&wins[id], 11, &bx, &by, &bw, &bh);
            click_at(bx + bw / 2, by + bh / 2, 30);     /* Rainbow preview */
        }
    }
    if (tick_n == 40) {
        if (wall_theme != 11 || wall_sel != 11 || wallpaper_writes != 0) {
            fprintf(stderr, "FAIL: thumbnail did not preview without saving\n"); exit(1);
        }
        selected_hash = wallpaper_hash(wp, W * (H - TB_H));
        shot("w2_preview.ppm");
        fprintf(stderr, "ok: thumbnail click applied an immediate unsaved preview\n");
    }
    {
        int id = win_find(W_WALLPAPER);
        if (id >= 0 && tick_n < 65) {
            int bx, by, bw, bh;
            wall_button_rect(&wins[id], 1, &bx, &by, &bw, &bh);
            click_at(bx + bw / 2, by + bh / 2, 50);     /* Apply */
        }
    }
    if (tick_n == 60) {
        static const char expected[] = "WALLPAPER 1\n11\n";
        if (win_find(W_WALLPAPER) >= 0 || wall_theme != 11 || wallpaper_writes != 1 ||
            wallpaper_len != (int)sizeof(expected) - 1 ||
            memcmp(wallpaper_file, expected, sizeof(expected) - 1)) {
            fprintf(stderr, "FAIL: Apply did not save and close the gallery\n"); exit(1);
        }
        wall_theme = 0;
        int loaded = load_wall_theme();
        if (loaded != 11) { fprintf(stderr, "FAIL: saved config did not reload\n"); exit(1); }
        apply_wall_theme(loaded);
        if (wallpaper_hash(wp, W * (H - TB_H)) != selected_hash) {
            fprintf(stderr, "FAIL: reloaded wallpaper differs from applied wallpaper\n"); exit(1);
        }
        fprintf(stderr, "ok: Apply wrote exact config and reload restored identical pixels\n");
    }
    if (tick_n == 65) win_open(W_SETTINGS, 430, 330, 0);
    if (tick_n >= 65 && tick_n < 80) {
        int id = win_find(W_SETTINGS);
        if (id >= 0) click_at(wins[id].x + 80, wins[id].y + TITLE_H + 125, 70);
    }
    if (tick_n == 80 && (win_find(W_WALLPAPER) < 0 || wall_before != 11)) {
        fprintf(stderr, "FAIL: Settings wallpaper button did not open gallery\n"); exit(1);
    }
    if (tick_n >= 80 && tick_n < 115) {
        int id = win_find(W_WALLPAPER);
        if (id >= 0 && tick_n < 100) {
            int bx, by, bw, bh;
            wall_thumb_rect(&wins[id], 4, &bx, &by, &bw, &bh);
            click_at(bx + bw / 2, by + bh / 2, 90);     /* Forest preview */
        }
        if (id >= 0) {
            int bx, by, bw, bh;
            wall_button_rect(&wins[id], 0, &bx, &by, &bw, &bh);
            click_at(bx + bw / 2, by + bh / 2, 110);    /* Cancel */
        }
    }
    if (tick_n == 105 && wall_theme != 4) {
        fprintf(stderr, "FAIL: second thumbnail preview did not apply\n"); exit(1);
    }
    if (tick_n == 120) {
        if (wall_theme != 11 || wallpaper_writes != 1 || win_find(W_WALLPAPER) >= 0) {
            fprintf(stderr, "FAIL: Cancel did not restore the applied wallpaper (theme %d before %d writes %d window %d)\n",
                    wall_theme, wall_before, wallpaper_writes, win_find(W_WALLPAPER)); exit(1);
        }
        fprintf(stderr, "ok: Settings entry and Cancel restoration passed\n");
    }
    if (tick_n == 125) open_wallpaper_gallery();
    if (tick_n >= 125 && tick_n < 150) {
        int id = win_find(W_WALLPAPER);
        if (id >= 0 && tick_n < 135) {
            int bx, by, bw, bh;
            wall_thumb_rect(&wins[id], 7, &bx, &by, &bw, &bh);
            click_at(bx + bw / 2, by + bh / 2, 130);
        }
        if (id >= 0) click_at(btn_x(id, 30), btn_y(id), 140); /* X = cancel */
    }
    if (tick_n == 150) {
        if (wall_theme != 11 || wallpaper_writes != 1 || win_find(W_WALLPAPER) >= 0) {
            fprintf(stderr, "FAIL: closing preview did not restore saved theme\n"); exit(1);
        }
        open_wallpaper_gallery();
    }
    if (tick_n == 160) shot("w3_saved_selection.ppm");
    if (tick_n == 170) {
        int old = win_find(W_WALLPAPER); if (old >= 0) win_close(old);
        unsigned char pwl[16] = { 'P','W','L','1', 4,0, 2,0, 80,81,82,83,84,85,86,87 };
        if (f_fs_write("wallpaper.img", (const char *)pwl, sizeof pwl) != (int)sizeof pwl ||
            f_fs_write("wallpaper.cfg", "WALLPAPER 1\n99\n", 15) != 15) {
            fprintf(stderr, "FAIL: custom wallpaper fixture setup\n"); exit(1);
        }
        wall_theme = 0;
        int loaded = load_wall_theme();
        if (loaded != WALL_DOWNLOADED) { fprintf(stderr, "FAIL: custom theme 99 did not load\n"); exit(1); }
        apply_wall_theme(loaded); custom_hash = wallpaper_hash(wp, W * (H - TB_H));
        for (int i = 0; i < W * (H - TB_H); i++) if (wp[i] < 80 || wp[i] > 87) {
            fprintf(stderr, "FAIL: custom PWL did not cover the desktop at %d value=%u theme=%d len=%d\n", i, wp[i], wall_theme, wallpaper_image_len); exit(1);
        }
        wall_theme = 0; apply_wall_theme(load_wall_theme());
        if (wallpaper_hash(wp, W * (H - TB_H)) != custom_hash) {
            fprintf(stderr, "FAIL: custom wallpaper reload changed pixels\n"); exit(1);
        }
        fprintf(stderr, "ok: downloaded PWL theme 99 survives reload with identical cover pixels\n");
    }
    if (tick_n == 175) open_wallpaper_gallery();
    {
        int id = win_find(W_WALLPAPER);
        if (id >= 0 && tick_n >= 175 && tick_n < 190) {
            int bx, by, bw, bh; wall_thumb_rect(&wins[id], 3, &bx, &by, &bw, &bh);
            click_at(bx + bw / 2, by + bh / 2, 180);
        }
        if (id >= 0) {
            int bx, by, bw, bh; wall_button_rect(&wins[id], 0, &bx, &by, &bw, &bh);
            click_at(bx + bw / 2, by + bh / 2, 195);
        }
    }
    if (tick_n == 190 && (wall_theme != 3 || wall_before != WALL_DOWNLOADED || wall_sel != 3)) {
        fprintf(stderr, "FAIL: gallery did not preview over a custom wallpaper\n"); exit(1);
    }
    if (tick_n == 210) {
        if (wall_theme != WALL_DOWNLOADED || wallpaper_hash(wp, W * (H - TB_H)) != custom_hash) {
            fprintf(stderr, "FAIL: Cancel did not restore custom PWL pixels\n"); exit(1);
        }
        shot("custom-wallpaper-restored.ppm");
    }
    if (tick_n == 215) { wall_theme = 0; f_win_launch("@wallpaper"); }
    if (tick_n == 220 && (wall_theme != WALL_DOWNLOADED || launch_request[0])) {
        fprintf(stderr, "FAIL: running desktop did not consume @wallpaper refresh\n"); exit(1);
    }
    if (tick_n == 225) {
        wallpaper_image[0] = 'X'; apply_wall_theme(WALL_DOWNLOADED);
        if (wall_theme != 0) { fprintf(stderr, "FAIL: corrupt PWL did not fall back safely\n"); exit(1); }
        fprintf(stderr, "PASS: wallpaper gallery, preview, Apply/Cancel, custom PWL persistence/refresh and corrupt fallback\n");
        exit(0);
    }
}

static void script_longname(void)
{
    if (tick_n == 1) {
        char old16[16], full32[32];
        u32 size;
        if (!f_programs(8, old16, &size) || strlen(old16) != 15 ||
            !program_entry(8, full32, &size) || strcmp(full32, long_game) || nprog != 6) {
            fprintf(stderr, "FAIL: full program enumeration did not preserve the long executable\n");
            exit(1);
        }
        fprintf(stderr, "ok: legacy name[16] stayed bounded; api v24 preserved %s\n", long_game);
    }
    if (tick_n == 5) send_key(KEY_F1);
    type("deluxe", 8);
    if (tick_n == 15) send_key('\n');
    if (tick_n == 25) {
        if (spawn_count != 1 || strcmp(last_spawn, long_game)) {
            fprintf(stderr, "FAIL: Start launched '%s' instead of '%s'\n", last_spawn, long_game);
            exit(1);
        }
        shot("long-name-launched.ppm");
        fprintf(stderr, "PASS: Start passed the complete installed executable to the loader\n");
        exit(0);
    }
}

static void require_fb_matches(const char *where)
{
    for (int y = 0; y < SH; y++) for (int x = 0; x < SW; x++) {
        const u8 *c = pal + bb[y * W + x] * 3;
        u32 want = (u32)c[0] << 16 | (u32)c[1] << 8 | c[2];
        if (fb[y * SW + x] != want) {
            fprintf(stderr, "FAIL: stale visible pixel after %s at %d,%d: %06x != %06x\n",
                    where, x, y, fb[y * SW + x], want);
            exit(1);
        }
    }
}

static void require_title_colour(int id, int active)
{
    int x = wins[id].x + 4, y = wins[id].y + 4;
    int want = active ? P_TITLE : P_TITLEIN;
    if (bb[y * W + x] != want) {
        fprintf(stderr, "FAIL: %s title bar has palette %d instead of %d after focus change\n",
                active ? "active" : "inactive", bb[y * W + x], want);
        exit(1);
    }
}

static void script_focusdrag(void)
{
    static int files = -1, sys = -1, ox, oy;
    if (tick_n == 5) { files = win_open(W_FILES, 480, 380, 0); ox = wins[files].x; oy = wins[files].y; }
    if (tick_n == 8) sys = win_open(W_SYS, 440, 400, 0);
    if (tick_n == 12) {
        if (files < 0 || sys < 0 || order[nord - 1] != sys) { fprintf(stderr, "FAIL: two-window focus setup\n"); exit(1); }
        require_title_colour(files, 0); require_title_colour(sys, 1);
        require_fb_matches("background-to-foreground focus");
        fprintf(stderr, "ok: old front title bar was repainted inactive\n");
    }
    if (files >= 0) click_at(wins[files].x + 110, wins[files].y + 12, 15);
    if (tick_n == 20) {
        if (order[nord - 1] != files) { fprintf(stderr, "FAIL: title click did not focus Files\n"); exit(1); }
        require_title_colour(files, 1); require_title_colour(sys, 0);
        require_fb_matches("foreground-to-background focus");
    }
    if (tick_n == 22 && files >= 0) { mouse_x = wins[files].x + wins[files].w - 75; mouse_y = wins[files].y + 12; mouse_b = 0; }
    if (tick_n == 24) {
        int x = wins[files].x + wins[files].w - 75, y = wins[files].y + 4;
        if (hover != 1100 + files || bb[y * W + x] != P_ACCS) {
            fprintf(stderr, "FAIL: min/max hover flashed white instead of the blue title hover\n"); exit(1);
        }
        require_fb_matches("blue title-control hover");
    }
    if (tick_n == 25 && files >= 0) { mouse_x = ox + 120; mouse_y = oy + 12; mouse_b = 0; }
    if (tick_n == 26) mouse_b = 1;
    if (tick_n == 27) { mouse_x += 73; mouse_y += 41; }
    if (tick_n == 28) { mouse_x += 19; mouse_y += 13; }
    if (tick_n == 29) mouse_b = 0;
    if (tick_n == 32) {
        if (wins[files].x != ox + 92 || wins[files].y != oy + 54 || drag >= 0) {
            fprintf(stderr, "FAIL: overlapping focus/drag geometry\n"); exit(1);
        }
        require_title_colour(files, 1); require_title_colour(sys, 0);
        require_fb_matches("overlapping two-window drag");
        /* Compare the incremental result with a clean full recomposition;
         * checking only framebuffer vs back buffer misses stale pixels in both. */
        u8 *before = malloc((size_t)W * H);
        if (!before) exit(2);
        memcpy(before, bb, (size_t)W * H);
        damage_all(); flush();
        if (memcmp(before, bb, (size_t)W * H)) {
            for (int i = 0; i < W * H; i++) if (before[i] != bb[i]) {
                fprintf(stderr, "FAIL: incremental drag differs from full repaint at %d,%d\n", i % W, i / W); break;
            }
            free(before); exit(1);
        }
        free(before);
        shot("focus-title-hover-drag.ppm");
        fprintf(stderr, "PASS: focus colours, blue title hover and ghost-free overlapping drag\n");
        exit(0);
    }
}

static void script_filesdrag(void)
{
    static int id = -1, ox, oy;
    if (tick_n == 5) { id = win_open(W_FILES, 480, 380, 0); ox = wins[id].x; oy = wins[id].y; }
    if (tick_n == 10 && (id < 0 || win_find(W_FILES) != id)) {
        fprintf(stderr, "FAIL: Files window did not open\n"); exit(1);
    }
    if (tick_n == 15 && id >= 0) { mouse_x = ox + 120; mouse_y = oy + 12; mouse_b = 0; }
    if (tick_n == 16) mouse_b = 1;
    if (tick_n == 17) { mouse_x += 73; mouse_y += 41; }
    if (tick_n == 18) { mouse_x += 19; mouse_y += 13; }
    if (tick_n == 19) mouse_b = 0;
    if (tick_n == 21) {
        if (wins[id].x != ox + 92 || wins[id].y != oy + 54 || drag >= 0) {
            fprintf(stderr, "FAIL: Files title-bar drag ended at %d,%d instead of %d,%d (drag=%d)\n",
                    wins[id].x, wins[id].y, ox + 92, oy + 54, drag);
            exit(1);
        }
        require_fb_matches("Files title-bar drag");
        fprintf(stderr, "ok: Files dragged by its title bar with no stale old-window or cursor pixels\n");
    }
    if (id >= 0 && tick_n < 35) click_at(btn_x(id, 30), btn_y(id), 25);
    if (tick_n == 35 && win_find(W_FILES) >= 0) {
        fprintf(stderr, "FAIL: could not close dragged Files window\n"); exit(1);
    }
    if (tick_n == 40) { mouse_x = 500; mouse_y = 600; mouse_b = 2; }
    if (tick_n == 41) mouse_b = 0;
    if (tick_n == 45 && !context_open) {
        fprintf(stderr, "FAIL: desktop context menu did not open\n"); exit(1);
    }
    if ((tick_n == 50 || tick_n == 54 || tick_n == 58) && context_open) {
        int px = context_x, py = context_y;
        if (px + 190 > W) px = W - 194;
        if (py + 160 > H - TB_H) py = H - TB_H - 164;
        if (tick_n == 50) { mouse_x = px + 80; mouse_y = py + 18; }
        if (tick_n == 54) { mouse_x = px + 80; mouse_y = py + 108; }
        if (tick_n == 58) { mouse_x = 900; mouse_y = 650; }
    }
    if (tick_n == 52) {
        if (hover != 1200) { fprintf(stderr, "FAIL: first context row is not hovered (%d)\n", hover); exit(1); }
        require_fb_matches("first context-row hover");
    }
    if (tick_n == 56) {
        if (hover != 1203) { fprintf(stderr, "FAIL: fourth context row is not hovered (%d)\n", hover); exit(1); }
        require_fb_matches("context-row transition");
        fprintf(stderr, "ok: complete old/new context rows repaint without blue hover trails\n");
    }
    if (tick_n == 60) {
        require_fb_matches("leaving the context rows");
        shot("files-drag-context-hover.ppm");
        fprintf(stderr, "PASS: Files dragging and context-menu hover/damage validation\n");
        exit(0);
    }
}

static void script_cursor(void)
{
    static int oldx, oldy;
    if (tick_n == 10) blit_calls = 0;
    if (tick_n == 15 && blit_calls != 0) {
        fprintf(stderr, "FAIL: stationary pointer caused %d visible blits\n", blit_calls);
        exit(1);
    }
    if (tick_n == 20) {
        oldx = mx; oldy = my;
        mouse_x += 40; mouse_y += 30;
        blit_calls = 0;
    }
    if (tick_n == 21) {
        u32 want_old = (u32)pal[wp[oldy * W + oldx] * 3] << 16 |
                       (u32)pal[wp[oldy * W + oldx] * 3 + 1] << 8 |
                       pal[wp[oldy * W + oldx] * 3 + 2];
        u32 want_tip = (u32)pal[P_BLACK * 3] << 16 |
                       (u32)pal[P_BLACK * 3 + 1] << 8 | pal[P_BLACK * 3 + 2];
        if (blit_calls != 1 || mx != mouse_x || my != mouse_y ||
            fb[my * SW + mx] != want_tip || fb[oldy * SW + oldx] != want_old) {
            fprintf(stderr, "FAIL: buffered pointer move left stale or missing pixels\n");
            exit(1);
        }
        fprintf(stderr, "ok: one buffered movement update erased the old and drew the new pointer\n");
    }
    if (tick_n == 22) blit_calls = 0;
    if (tick_n == 30) {
        if (blit_calls || direct_cursor_on) {
            fprintf(stderr, "FAIL: stationary/direct cursor path remains active (%d/%d)\n",
                    blit_calls, direct_cursor_on);
            exit(1);
        }
        shot("cursor-buffered-move.ppm");
        fprintf(stderr, "PASS: stationary cursor is idle and movement uses no direct cursor redraw\n");
        exit(0);
    }
}

static void script_audio(void)
{
    if (tick_n == 1 && (api->audio_count() != 3 || api->audio_select(-1) != 0 ||
                        api->audio_volume(-1) != 100 || api->audio_mute(-1))) {
        fprintf(stderr, "FAIL: initial audio outputs/defaults\n"); exit(1);
    }
    click_at(W - 205, tb_y() + 20, 5);
    if (tick_n == 10 && !audio_popup) { fprintf(stderr, "FAIL: speaker popup did not open\n"); exit(1); }
    if (tick_n >= 10 && tick_n < 20) {
        int bx, by, bw, bh; audio_popup_slider_rect(&bx, &by, &bw, &bh);
        click_at(bx + (bw - 1) * 25 / 100, by + 4, 15);
    }
    if (tick_n == 20 && (api->audio_volume(-1) != 25 || audio_writes != 1)) {
        fprintf(stderr, "FAIL: popup volume/readback %d writes %d\n", api->audio_volume(-1), audio_writes); exit(1);
    }
    if (audio_popup) {
        int px, py, pw, ph; audio_popup_rect(&px, &py, &pw, &ph);
        click_at(px + 45, py + 108, 30);
        if (tick_n < 45) click_at(px + 190, py + 108, 40);
    }
    if (tick_n == 35 && (!api->audio_mute(-1) || audio_writes != 2)) {
        fprintf(stderr, "FAIL: mute did not apply and save\n"); exit(1);
    }
    if (tick_n == 50 && (audio_popup || win_find(W_SETTINGS) < 0)) {
        fprintf(stderr, "FAIL: popup did not open output settings\n"); exit(1);
    }
    int id = win_find(W_SETTINGS);
    if (tick_n == 52 && compact_screen() &&
        (id < 0 || wins[id].h - TITLE_H - 1 >= 500 || settings_devices_y(&wins[id]) != 190)) {
        fprintf(stderr, "FAIL: 640x480 compact Settings did not expose its audio rows\n"); exit(1);
    }
    if (id >= 0) {
        int row_y = wins[id].y + TITLE_H + settings_devices_y(&wins[id]) + 34 + 12;
        click_at(wins[id].x + 120, row_y, 60);
        if (tick_n >= 70 && tick_n < 80) click_at(wins[id].x + 120, row_y + 34, 72);
        int bx, by, bw, bh; settings_volume_rect(&wins[id], &bx, &by, &bw, &bh);
        if (tick_n == 80) { mouse_x = bx + (bw - 1) * 25 / 100; mouse_y = by + 4; mouse_b = 0; }
        if (tick_n == 81) mouse_b = 1;
        if (tick_n == 82) { mouse_x = bx + (bw - 1) * 60 / 100; mouse_b = 1; }
        if (tick_n == 83) { mouse_x = bx + (bw - 1) * 75 / 100; mouse_b = 1; }
        if (tick_n == 84) mouse_b = 0;
    }
    if (tick_n == 65 && (api->audio_select(-1) != 1 || audio_writes != 3)) {
        fprintf(stderr, "FAIL: HDA output selection did not save\n"); exit(1);
    }
    if (tick_n == 65) {
        audio_file[audio_len] = 0;
        if (!strstr(audio_file, "NVIDIA HDA DP C0 P5 - manual no ELD\n")) {
            fprintf(stderr, "FAIL: exact NVIDIA DP/no-ELD output name was not persisted\n"); exit(1);
        }
    }
    if (tick_n == 70) audio_busy = 1;
    if (tick_n == 78) {
        audio_busy = 0;
        if (api->audio_select(-1) != 1 || audio_save_state != -2 || audio_writes != 3) {
            fprintf(stderr, "FAIL: busy output switch was not visibly rejected\n"); exit(1);
        }
    }
    if (tick_n == 88) {
        if (api->audio_volume(-1) != 75 || audio_writes != 4) {
            fprintf(stderr, "FAIL: slider drag did not commit once: volume %d writes %d\n",
                    api->audio_volume(-1), audio_writes); exit(1);
        }
        audio_selected = 0; audio_volume_value = 0; audio_muted = 0;
        load_audio_settings();
        if (audio_selected != 1 || audio_volume_value != 75 || audio_muted != 1) {
            fprintf(stderr, "FAIL: audio.cfg did not restore output/volume/mute\n"); exit(1);
        }
        api->audio_mute(0);
    }
    if (id >= 0) {
        int bx, by, bw, bh; settings_volume_rect(&wins[id], &bx, &by, &bw, &bh);
        click_at(wins[id].x + 65, by + 46, 90);
        click_at(wins[id].x + 65, by + 46, 340);
        click_at(wins[id].x + 65, by + 46, 370);
    }
    if (tick_n == 110 && (audio_test_state != 1 || !audio_opened || audio_pcm_frames <= 0)) {
        fprintf(stderr, "FAIL: Test sound did not queue PCM incrementally (state=%d open=%d frames=%d)\n",
                audio_test_state, audio_opened, audio_pcm_frames); exit(1);
    }
    if (tick_n == 330) {
        if (audio_test_state != 3 || audio_opened || audio_pcm_frames != AUDIO_TEST_FRAMES ||
            audio_pcm_nonzero < AUDIO_TEST_FRAMES * 9 / 10 || !audio_pcm_stereo_ok) {
            fprintf(stderr, "FAIL: PCM completion data state=%d open=%d frames=%d nonzero=%d stereo=%d\n",
                    audio_test_state, audio_opened, audio_pcm_frames, audio_pcm_nonzero,
                    audio_pcm_stereo_ok); exit(1);
        }
        fprintf(stderr, "ok: Test sound queued %d real stereo frames across responsive GUI turns (hash %08x)\n",
                audio_pcm_frames, audio_pcm_hash);
        shot(compact_screen() ? "audio-test-sound-compact.ppm" : "audio-test-sound.ppm");
        audio_busy = 1;
    }
    if (tick_n == 355 && audio_test_state != -2) {
        fprintf(stderr, "FAIL: busy PCM owner was not reported (state=%d)\n", audio_test_state); exit(1);
    }
    if (tick_n == 360) { audio_busy = 0; api->audio_mute(1); }
    if (tick_n == 385 && audio_test_state != -4) {
        fprintf(stderr, "FAIL: muted Test sound did not give corrective guidance (state=%d)\n",
                audio_test_state); exit(1);
    }
    if (tick_n == 388) send_key(KEY_DOWN); /* compact view: scroll the third row into view */
    if (tick_n == 389 && compact_screen() && (id < 0 || wins[id].scroll != 1)) {
        fprintf(stderr, "FAIL: compact audio output list did not scroll to the HDMI alternative\n"); exit(1);
    }
    if (id >= 0 && tick_n >= 390 && tick_n < 393) {
        int row_y = wins[id].y + TITLE_H + settings_devices_y(&wins[id]) + 34 + 12;
        int hdmi_y = row_y + (compact_screen() ? 0 : 34);
        click_at(wins[id].x + 120, hdmi_y, 390); /* visible same-pin HDMI mode */
    }
    if (tick_n == 394)
        shot(compact_screen() ? "audio-nvidia-hdmi-compact.ppm" : "audio-nvidia-hdmi.ppm");
    if (tick_n == 395) {
        audio_file[audio_len] = 0;
        if (api->audio_select(-1) != 2 ||
            !strstr(audio_file, "NVIDIA HDA HDMI C0 P5 - manual no ELD\n")) {
            fprintf(stderr, "FAIL: graphical NVIDIA HDMI/no-ELD alternative did not save (selected=%d scroll=%d busy=%d open=%d writes=%d file=%s)\n",
                    api->audio_select(-1), id >= 0 ? wins[id].scroll : -1,
                    audio_busy, audio_opened, audio_writes, audio_file); exit(1);
        }
        audio_selected = 0;
        load_audio_settings();
        if (audio_selected != 2) {
            fprintf(stderr, "FAIL: NVIDIA HDMI/no-ELD choice did not survive reload\n"); exit(1);
        }
    }
    if (tick_n == 400) {
        fprintf(stderr, "PASS: %sspeaker popup, slider drag, mute, NVIDIA DP+HDMI no-ELD selection/persistence, PCM Test sound and busy/muted recovery\n",
                compact_screen() ? "640x480 compact Settings, " : "");
        exit(0);
    }
}

static void script_imageopen(void)
{
    static int id = -1;
    if (tick_n == 5) id = win_open(W_FILES, 520, 360, 0);
    if (id >= 0) dclick(wins[id].x + 60, wins[id].y + TITLE_H + 36, 10);
    if (tick_n == 30) {
        if (spawn_count != 1 || last_spawn_argc != 2 || strcmp(last_spawn, "browser.pico") ||
            strcmp(last_spawn_argv[0], "browser.pico") || strcmp(last_spawn_argv[1], "file:My Photo.JPEG")) {
            fprintf(stderr, "FAIL: Files image argv spawn=%d argc=%d app=%s arg0=%s arg1=%s\n",
                    spawn_count, last_spawn_argc, last_spawn, last_spawn_argv[0], last_spawn_argv[1]);
            exit(1);
        }
        fprintf(stderr, "PASS: Files double-click launched Browser with exact image filename argv\n");
        exit(0);
    }
}

static void script_launchfail(void)
{
    if (tick_n == 5) send_key(KEY_F1);
    type("Studio", 8);
    if (tick_n == 15) send_key('\n');
    if (tick_n == 25) {
        int id = win_find(W_ERROR);
        if (id < 0 || !seq(wins[id].file, "gl3d.pico")) {
            fprintf(stderr, "FAIL: Start loader failure did not name gl3d.pico in W_ERROR (start=%d query=%s shown=%d sel=%d nord=%d spawn=%d last=%s)\n",
                    start_open, query, nshown, start_sel, nord, spawn_count, last_spawn);
            for (int i = 0; i < NWIN; i++) if (wins[i].open) fprintf(stderr, "  window %d type=%d file=%s\n", i, wins[i].type, wins[i].file);
            exit(1);
        }
        shot("start-launch-error.ppm");
        fprintf(stderr, "PASS: Start reports the real failed executable instead of silent failure\n");
        exit(0);
    }
}

void script(void)
{
    if (tick_n == 1) {
        if (last_sleep_ms != 1) { fprintf(stderr, "FAIL: desktop polling is not 1 ms\n"); exit(1); }
        if (strcmp(PICOOS_VERSION, "2.2")) { fprintf(stderr, "FAIL: version macro is not 2.2\n"); exit(1); }
        int expected_programs = scen_is("longname") ? 7 : 6;
        if (hidden_prog("gl3d.pico") || nprog != expected_programs ||
            !hidden_prog("web.pico") || hidden_prog("store.pico") || !hidden_prog("hello.pico")) {
            fprintf(stderr, "FAIL: Browser-only / visible software-3D launcher filtering\n"); exit(1);
        }
        if (!raw_polls || direct_cursor_on) { fprintf(stderr, "FAIL: desktop did not use raw/buffered mouse path\n"); exit(1); }
        int have_3d = 0, have_drive = 0;
        for (int i = 0; i < nprog; i++) {
            if (seq(prog[i], "web.pico") || seq(prog[i], "hello.pico")) {
                fprintf(stderr, "FAIL: superseded app is visible in programs\n"); exit(1);
            }
            if (seq(prog[i], "gl3d.pico")) have_3d = 1;
            if (seq(prog[i], "drive.pico")) have_drive = 1;
        }
        char d3[20], dd[20]; display_name("gl3d.pico", d3); display_name("drive.pico", dd);
        if (!have_3d || strcmp(d3, "3D Studio")) { fprintf(stderr, "FAIL: software 3D is not labelled correctly\n"); exit(1); }
        if (!have_drive || strcmp(dd, "Pico Drive")) { fprintf(stderr, "FAIL: Pico Drive launcher is missing\n"); exit(1); }
    }
    if (scen_is("longname")) { script_longname(); return; }
    if (scen_is("audio") || scen_is("audiocompact")) { script_audio(); return; }
    if (scen_is("launchfail")) { script_launchfail(); return; }
    if (scen_is("cursor")) { script_cursor(); return; }
    if (scen_is("filesdrag")) { script_filesdrag(); return; }
    if (scen_is("focusdrag")) { script_focusdrag(); return; }
    if (scen_is("imageopen")) { script_imageopen(); return; }
    if (getenv("SCEN") && (!strcmp(getenv("SCEN"), "net") || !strcmp(getenv("SCEN"), "netdns") || !strcmp(getenv("SCEN"), "netarp"))) { script_net(); return; }
    if (getenv("SCEN") && !strcmp(getenv("SCEN"), "wallpaper")) { script_wallpaper(); return; }
    if (tick_n == 5) send_key(KEY_F1);
    type("snake", 8);
    if (tick_n == 15) send_key('\n');
    if (tick_n == 30) send_key(KEY_F1);
    type("calculator", 33);
    if (tick_n == 42) send_key('\n');
    if (tick_n == 60) shot("1_two_windows.ppm");

    if (nord >= 2) {
        int top = order[nord - 1];
        click_at(btn_x(top, 60), btn_y(top), 70);         /* maximise */
        if (tick_n == 90) {
            win_t *x = &wins[top];
            int ox, oy, dw, dh, sw, sh;
            if (!x->max || !app_rect(x, &ox, &oy, &dw, &dh, &sw, &sh) ||
                ox != x->x + 1 || oy != x->y + TITLE_H ||
                dw != x->w - 2 || dh != x->h - TITLE_H - 1) {
                fprintf(stderr, "FAIL: maximised app does not fill its client area\n"); exit(1);
            }
            shot("2_maximised.ppm");
        }
        click_at(btn_x(top, 60), btn_y(top), 100);        /* restore  */
    }
    if (tick_n == 125) {
        if (nord >= 2) {
            win_t *x = &wins[order[nord - 1]];
            int ox, oy, dw, dh, sw, sh;
            if (x->max || !app_rect(x, &ox, &oy, &dw, &dh, &sw, &sh) ||
                dw % sw || dh % sh || dw / sw != dh / sh || dw / sw < 1 || dw / sw > 4) {
                fprintf(stderr, "FAIL: restored app lost centred integer scaling\n"); exit(1);
            }
        }
        shot("3_restored.ppm");
    }
    if (nord >= 2) {
        int top = order[nord - 1];
        click_at(btn_x(top, 90), btn_y(top), 130);        /* minimise */
    }
    if (tick_n == 150) shot("4_minimised.ppm");
    if (tick_n == 160) send_key(KEY_F4);                        /* close the front window */
    if (tick_n == 180) { shot("5_after_close.ppm"); fprintf(stderr, "windows left: %d\n", nord); exit(0); }
}

int main(void)
{
    fake.version = 25; fake.size = sizeof(fake);
    fake.gfx_mode = f_gfx_mode; fake.gfx_size = f_gfx_size; fake.gfx256 = f_gfx256;
    fake.setpal = f_setpal; fake.blit_rect = f_blit_rect; fake.mouse_px = f_mouse_px;
    fake.mouse_px_raw = f_mouse_px_raw; fake.programs_full = f_programs_full;
    fake.mouse_wheel = f_wheel; fake.cursor_at = f_cursor_at; fake.cursor = f_cursor;
    fake.rtc = f_rtc; fake.usb_mouse_present = f_usb_mouse; fake.programs = f_programs;
    fake.files = f_files; fake.meminfo = f_meminfo; fake.tasks = f_tasks;
    fake.ticks = f_ticks; fake.ms = f_ms; fake.sleep = f_sleep; fake.malloc = f_malloc;
    fake.free = f_free; fake.poll = f_poll; fake.run = f_run;
    fake.win_spawn = wm_spawn; fake.win_spawn_args = wm_spawn_args; fake.win_info = wm_info; fake.win_dirty = wm_dirty;
    fake.win_input = wm_input; fake.win_key = wm_key; fake.win_close = wm_close;
    fake.win_cursor = wm_cursor; fake.win_launch = f_win_launch;
    fake.clock = f_clock; fake.glyph_rows = f_glyph_rows; fake.net_status = f_net_status;
    fake.usb_info = f_usb_info; fake.usb_line = f_usb_line; fake.fs_read = f_fs_read;
    fake.fs_write = f_fs_write; fake.text = f_text; fake.power = f_power; fake.puts = f_puts;
    fake.setcolor = f_setcolor; fake.clear = f_clear; fake.shell = f_shell;
    fake.setpal = f_setpal;
    fake.net_up = f_net_up; fake.net_get = f_net_get; fake.net_detail = f_net_detail;
    fake.net_start = f_net_start; fake.net_poll = f_net_poll;
    fake.net_test_info = f_net_test_info;
    fake.audio_count = f_audio_count; fake.audio_name = f_audio_name;
    fake.audio_select = f_audio_select; fake.audio_volume = f_audio_volume; fake.audio_mute = f_audio_mute;
    fake.audio_open = f_audio_open; fake.audio_write = f_audio_write;
    fake.audio_pause = f_audio_pause; fake.audio_close = f_audio_close;
    (void)f_none; (void)f_win_cursor;
    return app_main(0, 0);
}
