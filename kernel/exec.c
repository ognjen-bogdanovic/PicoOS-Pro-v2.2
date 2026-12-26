/* exec.c -- loading and running .pico programs
 *
 * This is the part that turns PicoOS from "a shell with built-in commands"
 * into something that can run code it has never seen before.
 *
 * A .pico file is deliberately dumb: a header, flat code, and a list of the
 * words inside that code that hold an absolute address. No symbols, no
 * dynamic linking. The kernel validates the header, copies the image to a
 * block of heap, adds the load offset to every word on the list, clears the
 * bss and calls it. On a 386 that is a memcpy, a short loop and a call --
 * and because nothing is reserved in advance, a program costs exactly its
 * own size.
 *
 * The one piece of real engineering here is the crash guard: before jumping
 * into the program the kernel saves its own execution state, and the CPU
 * exception handler jumps back to it. A program that divides by zero gets
 * killed; the machine keeps running.
 */

#include "pico.h"
#include "dstore.h"
#include "usb.h"
#include "net.h"
#include "pstore.h"

typedef int (*pico_entry_t)(picoapi_t *, int, char **);

/* Everything a running program needs, kept in one heap block so that a
 * background program owns a private copy of its own arguments -- the shell
 * line it was typed on is long gone by the time it runs. */
typedef struct {
    pico_entry_t entry;
    int          argc;
    char       **argv;
    void        *surf;          /* window surface, NULL = owns the screen */
} prog_arg_t;

/* ---------------------------------------------------------------- api --
 * Small shims so the api table never exposes a kernel function directly.
 * That keeps the table stable even if the kernel internals get rewritten.
 */

typedef struct wm_surf wm_surf_t;

static void api_gotoxy(int x, int y)
{
    wm_surf_t *w = wm_self();
    if (w) wm_gotoxy(w, x, y); else con_set_cursor(x, y);
}
static int api_width(void)
{
    wm_surf_t *w = wm_self();
    return w ? wm_cols(w) : con_width();
}
static int api_height(void)
{
    wm_surf_t *w = wm_self();
    return w ? wm_rows(w) : con_height();
}
static int api_getkey(void)
{
    wm_surf_t *w = wm_self();
    if (!w) return kbd_getchar();
    int c;
    while (!(c = wm_key_pop(w))) task_wait();
    return c;
}
static int api_poll(void)
{
    wm_surf_t *w = wm_self();
    return w ? wm_key_pop(w) : kbd_poll();
}

static void api_putc(char c)
{
    wm_surf_t *w = wm_self();
    if (w) wm_putc(w, c); else putc(c);
}
static void api_puts(const char *t)
{
    wm_surf_t *w = wm_self();
    if (w) wm_puts(w, t); else puts(t);
}
static void emit_win(void *ctx, char c) { wm_putc((wm_surf_t *)ctx, c); }
static void emit_con2(void *ctx, char c) { (void)ctx; putc(c); }
static void api_printf(const char *fmt, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    wm_surf_t *w = wm_self();
    if (w) kvformat(emit_win, w, fmt, ap);
    else   kvformat(emit_con2, 0, fmt, ap);
    __builtin_va_end(ap);
}
static u32  api_ticks(void)               { return timer_ticks(); }
static u32  api_ms(void)                  { return timer_ms(); }
static void api_sleep(u32 ms)             { sleep_ms(ms); }
static void *api_malloc(size_t n)         { return kmalloc(n); }
static void api_free(void *p)             { kfree(p); }

/* A program asking for a page gets the same fetch `wget` uses, redirects
 * and all, only into its own buffer instead of onto the RAM disk. */
static int  api_net_get(const char *url, char *buf, u32 max, u32 *got,
                        char *status, int status_max)
{
    return net_http_fetch(url, buf, max, got, status, status_max);
}
static int api_net_post(const char *url, const char *body, u32 len,
                        const char *type, char *buf, u32 max, u32 *got,
                        char *status, int status_max)
{
    return net_http_post(url, body, len, type, buf, max, got, status, status_max);
}
static int api_net_range(const char *url, u32 start, char *buf, u32 cap, u32 *got,
                         u32 *total, char *status, int status_max)
{
    return net_http_range(url, start, buf, cap, got, total, status, status_max);
}
static int api_net_range_begin(const char *url, u32 start, u32 cap)
{
    return net_http_range_begin(url, start, cap);
}
static int api_net_range_poll(int handle, char *buf, u32 cap, u32 *got,
                              u32 *total, char *status, int status_max)
{
    return net_http_range_poll(handle, buf, cap, got, total, status, status_max);
}
static void api_net_range_cancel(int handle) { net_http_range_cancel(handle); }
/* API v20: the driver returns success only after a real PCM DMA engine opened. */
static int api_audio_open(int rate, int channels) { return pcm_open(rate, channels); }
static int api_audio_write(const short *pcm, int frames) { return pcm_write((const i16 *)pcm, frames); }
static int api_audio_buffered_ms(void) { return pcm_buffered_ms(); }
static void api_audio_pause(int paused) { pcm_pause(paused); }
static void api_audio_close(void) { pcm_close(); }
static int api_audio_count(void) { return pcm_output_count(); }
static int api_audio_name(int index, char *out, int max) { return pcm_output_name(index, out, max); }
static int api_audio_select(int index) { return pcm_select(index); }
static int api_audio_volume(int percent) { return pcm_volume(percent); }
static int api_audio_mute(int muted) { return pcm_mute(muted); }

/* ...and when that fetch was an encrypted one that never got off the
 * ground, this is the reason it gives. */
static const char *api_tls_error(void)    { return net_tls_error(); }

static void api_rtc(int *h, int *m, int *s) { rtc_time(h, m, s); }

/* ---- v7: pixels, the pointer, the speaker ---- */

static int api_mouse(int *x, int *y, int *btn);   /* defined below */

static int api_gfx_mode(int on)
{
    if (wm_self()) return 1;                 /* a window is always "graphics" */
    return gfx_mode(on);
}
static int api_gfx_size(int *w, int *h)
{
    wm_surf_t *s = wm_self();
    if (s) { wm_size(s, w, h); return 1; }
    gfx_size(w, h);
    return 1;
}
static void api_pixel(int x, int y, int c)
{
    wm_surf_t *s = wm_self();
    if (s) wm_pixel(s, x, y, c); else gfx_pixel(x, y, c);
}
static void api_fillr(int x, int y, int w, int h, int c)
{
    wm_surf_t *s = wm_self();
    if (s) wm_fill(s, x, y, w, h, c); else gfx_fill(x, y, w, h, c);
}
static void api_glyph(int code, const u8 *rows)
{
    if (wm_self()) return;                   /* the font is shared: leave it */
    gfx_set_glyph(code, rows);
}

/* Same switching-on and is-it-alive logic as mouse(), then the pixel
 * position instead of the cell one.  A compositor can suppress the direct
 * cursor draw and include the pointer in its own final back-buffer blit. */
static int api_mouse_px_impl(int *x, int *y, int *btn, int draw_cursor)
{
    wm_surf_t *ws = wm_self();
    if (ws) return wm_mouse(ws, x, y, btn);
    int px = 0, py = 0, b = 0;
    if (!api_mouse(0, 0, 0)) return 0;
    if (!mouse_get_px(&px, &py, &b)) return 0;
    if (x)   *x = px;
    if (y)   *y = py;
    if (btn) *btn = b;
    if (draw_cursor) gfx_cursor(px, py, 1);
    return 1;
}
static int api_mouse_px(int *x, int *y, int *btn)
{
    return api_mouse_px_impl(x, y, btn, 1);
}
static int api_mouse_px_raw(int *x, int *y, int *btn)
{
    return api_mouse_px_impl(x, y, btn, 0);
}
static int  api_blit_rect(const u8 *f, int fw, int fh, int x, int y, int w, int h)
{
    wm_surf_t *s = wm_self();
    if (s) return wm_blit(s, f, fw, fh, x, y, w, h);
    return gfx_blit_rect(f, fw, fh, x, y, w, h);
}
static const u8 *api_glyph_rows(int c) { return gfx_glyph(c); }
static int  api_blit_rect32(const u32 *f, int fw, int fh, int x, int y, int w, int h)
{
    wm_surf_t *s = wm_self();
    if (s) return wm_blit32(s, f, fw, fh, x, y, w, h);   /* true-colour window */
    return gfx_blit_rect32(f, fw, fh, x, y, w, h);
}
static int  api_mouse_wheel(void)
{
    wm_surf_t *s = wm_self();
    return s ? wm_wheel(s) : mouse_wheel_take();
}
static void api_cursor_at(int x, int y, int on)
{
    if (wm_self()) return;                   /* the desktop owns the pointer */
    gfx_cursor(x, y, on);
}
static void api_text(int x, int y, const char *t, int fg, int bg)
{
    wm_surf_t *s = wm_self();
    if (s) wm_text(s, x, y, t, fg, bg); else gfx_text(x, y, t, fg, bg);
}
static void api_cursor(int on)
{
    if (wm_self()) return;
    con_cursor(on);
}
static int  api_usb_info(char *buf, int max)
{
    if (!buf || max < 1) return 0;
    usb_summary(buf, max);
    return (int)strlen(buf);
}
static int  api_usb_line(int i, char *buf, int max)
{
    const char *l = usb_devlog_line(i);
    if (!l || !buf || max < 1) return 0;
    buf[0] = 0;
    strncat(buf, l, (size_t)max);
    return 1;
}

static void api_sound(int on)              { sound_set(on); }

static void api_clock(int *h, int *m, int *s, int *y, int *mo, int *d)
{
    rtc_time(h, m, s);
    rtc_date(y, mo, d);
}

/* One line about the network, put together by hand: there is no snprintf
 * in here and a status line does not need one. */
static int api_net_status(char *buf, int max)
{
    if (!buf || max < 8) return -1;
    netif_t *n = net_active();
    int at = 0, i;

    const char *src = (n && n->present) ? n->name : "no network card";
    for (i = 0; src[i] && at < max - 1; i++) buf[at++] = src[i];
    if (!n || !n->present) { buf[at] = 0; return -1; }

    if (n->is_wifi) {
        const char *w = " wireless";
        for (i = 0; w[i] && at < max - 1; i++) buf[at++] = w[i];
    }
    if (at < max - 1) buf[at++] = ' ';
    if (n->ip) {
        char ip[16];
        net_fmt_ip(n->ip, ip);
        for (i = 0; ip[i] && at < max - 1; i++) buf[at++] = ip[i];
    } else {
        const char *s = "no address";
        for (i = 0; s[i] && at < max - 1; i++) buf[at++] = s[i];
    }
    buf[at] = 0;
    return 0;
}

/* `net_need_ip` is what `wget` calls before it does anything: DHCP the
 * first time, with the same passive fallback as the Network window. */
static int  api_net_up(void)              { return net_need_ip(); }
static int  api_net_start(int test)
{ return net_job_start(test ? "http://example.com/" : NULL); }
static int  api_net_poll(void)            { return net_job_poll(); }
static int  api_net_test_info(u32 *g, u32 *m, char *s, int z)
{ return net_job_test_info(g, m, s, z); }

static int  api_wifi_join(const char *ssid, const char *pass)
{
    return wifi_ser_join(ssid, pass);
}
static int  api_wifi_joined(void)         { return wifi_ser_joined(); }
static const char *api_wifi_name(void)    { return wifi_ser_ssid(); }
static void api_clear(void)
{
    wm_surf_t *s = wm_self();
    if (s) wm_clear(s); else con_clear();
}
static void api_setcolor(u8 f, u8 b)
{
    wm_surf_t *s = wm_self();
    if (s) wm_setcolor(s, f, b); else con_setcolor(f, b);
}

/* xorshift seeded from the timer, which is good enough for a falling block */
static u32 rng_state = 0;
static u32 api_rand(void)
{
    if (!rng_state) rng_state = timer_ticks() * 2654435761u + 12345u;
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

static void api_beep(u32 hz, u32 ms)
{
    if (!sound_is_on()) return;          /* the off switch is honest */
    if (hz < 20) hz = 20;
    if (hz > 20000) hz = 20000;
    u32 div = 1193180u / hz;
    outb(0x43, 0xB6);
    outb(0x42, (u8)(div & 0xFF));
    outb(0x42, (u8)(div >> 8));
    outb(0x61, inb(0x61) | 3);
    sleep_ms(ms);
    outb(0x61, inb(0x61) & ~3);
}

static int api_fs_read(const char *name, char *buf, u32 max)
{
    file_t *f = fs_find(name);
    if (!f) return -1;
    u32 n = f->size < max ? f->size : max;
    if (!n) return 0;
    return fs_read_at(name, 0, buf, n);
}

/* ---- api v30: files of any size in the big storage area ---- */
static int api_file_create(const char *name, u32 size) { return dw_create(name, size, task_self()); }
static int api_file_write(int h, u32 off, const void *buf, u32 len) { return dw_write(h, task_self(), off, buf, len); }
static int api_file_resize(int h, u32 size) { return dw_resize(h, task_self(), size); }
static int api_file_finish(int h, u32 size) { return dw_finish(h, task_self(), size); }
static void api_file_abort(int h) { dw_abort(h, task_self()); }
static int api_fs_read_at(const char *name, u32 off, char *buf, u32 len) { return fs_read_at(name, off, buf, len); }
static int api_fs_size(const char *name, u32 *size)
{
    file_t *f = fs_find(name);
    if (!f) return -1;
    if (size) *size = f->size;
    return (f->flags & FS_FILE_DISK) ? 1 : 0;
}
/* free / largest / total in KiB.  2 = big storage area, 1 = only the
 * archive (no free space on the stick), 0 = no USB storage at all */
static int api_storage(u32 *free_kb, u32 *largest_kb, u32 *total_kb)
{
    u32 fr = 0, lg = 0, tot = 0;
    int kind = 0;
    if (dstore_ready() && pstore_available()) {
        fr = dstore_free(&lg, &tot) / 2u; lg /= 2u; tot /= 2u;
        kind = 2;
    } else if (pstore_available()) {
        u32 used = pstore_used_bytes();
        fr = used < PSTORE_PAYLOAD_MAX ? (PSTORE_PAYLOAD_MAX - used) / 1024u : 0;
        lg = fr; tot = PSTORE_PAYLOAD_MAX / 1024u;
        kind = 1;
    }
    if (free_kb) *free_kb = fr;
    if (largest_kb) *largest_kb = lg;
    if (total_kb) *total_kb = tot;
    return kind;
}

static int api_fs_write(const char *name, const char *buf, u32 len)
{
    return fs_write(name, buf, len);
}

static int api_fs_delete(const char *name)
{
    return fs_delete(name);
}

static void api_exit(int code)
{
    if (!task_is_prog()) return;
    task_set_exit(code);
    pico_longjmp(task_jmpbuf(), 2);      /* 2 = the program asked to leave */
}

/* ---- api v2 ---------------------------------------------------------
 *
 * Enabling the mouse the first time a program asks for it, rather than at
 * boot, is the whole reason a machine that never opens the menu pays
 * nothing for having one. The cost of a mouse is not the driver code, it
 * is that once the auxiliary port starts reporting, its bytes land in the
 * same buffer the keyboard reads from and everything has to be ready for
 * them. So we do not start until we are asked. */
/* The store first, then any .pico on the RAM disk that is not already in
 * it -- which is how a program you added yourself shows up next to the
 * ones that shipped. */
static int api_programs_impl(int index, char *name, int cap, u32 *size)
{
    int n = store_count();

    if (index < n) {
        const store_ent_t *e = store_at(index);
        if (!e) return 0;
        memset(name, 0, cap);
        strncpy(name, e->name, cap - 1);
        if (size) *size = e->orig;
        return 1;
    }

    int seen = n;
    for (int i = 0;; i++) {
        file_t *f = fs_at(i);
        if (!f) break;
        int len = (int)strlen(f->name);
        if (len < 5 || strcmp(f->name + len - 5, ".pico")) continue;
        if (store_find(f->name)) continue;      /* already counted above */
        if (seen++ != index) continue;
        memset(name, 0, cap);
        strncpy(name, f->name, cap - 1);
        if (size) *size = f->size;
        return 1;
    }
    return 0;
}

static int api_programs(int index, char *name, u32 *size)
{
    /* The old API promised name[16]; do not overwrite existing callers. */
    return api_programs_impl(index, name, 16, size);
}

static int api_programs_full(int index, char *name, u32 *size)
{
    return api_programs_impl(index, name, 32, size);
}

static void api_power(int mode)
{
    if (mode) reboot();
    shutdown();
}

static int api_mouse(int *x, int *y, int *btn)
{
    wm_surf_t *ws = wm_self();
    if (ws) {
        int px, py, b;
        if (!wm_mouse(ws, &px, &py, &b)) return 0;
        if (x) *x = px / 8;
        if (y) *y = py / 16;
        if (btn) *btn = b;
        return 1;
    }
    mouse_autoprobe();     /* PS/2 touchpad: tried at once, retried a few times */

    /* A controller that accepts the handshake but never sends a packet is
     * a PS/2 port with nothing plugged into it -- common on laptops, and
     * on any desktop where the mouse lives on USB. Enabled is not the same
     * as present, so a program is told there is a mouse only once one has
     * actually moved. Until then the menu stays keyboard-only and draws no
     * pointer for a mouse that cannot move it. */
    if (!mouse_alive()) {
        /* Enabled is not the same as present: until a mouse has actually
         * moved, programs are told there is none. */
        return 0;
    }
    return mouse_get(x, y, btn);
}

static int api_files(int index, char *name, u32 *size)
{
    file_t *f = fs_at(index);
    if (!f) return 0;
    if (name) { memcpy(name, f->name, 16); name[15] = 0; }
    if (size) *size = f->size;
    return 1;
}

static int api_fs_name(int index, char *out, int max)
{
    if (!out || max < 1) return 0;
    file_t *f = fs_at(index);
    if (!f) { out[0] = 0; return 0; }
    strncpy(out, f->name, (u32)max - 1);
    out[max - 1] = 0;
    return 1;
}

static int api_persistence(char *status, int max)
{
    if (status && max > 0) pstore_status(status, max);
    return pstore_available();
}

static int api_tasks(int index, pico_task_t *out)
{
    return out ? task_info(index, out) : 0;
}

static void api_meminfo(pico_mem_t *out)
{
    extern char _kernel_end[];
    if (!out) return;
    out->total        = mem_total();
    out->used         = mem_used();
    out->free_bytes   = mem_free();
    out->blocks       = (u32)mem_blocks();
    out->kernel_bytes = (u32)_kernel_end - 0x00010000u;
}

/* pico_exec spawns a separate task and waits for it, then takes the screen
 * back, so a program calling this gets the console returned in the state it
 * left it. That is what makes it safe for a menu to launch things. */
static int api_run(const char *name, int argc, char **argv)
{
    if (!name || !name[0]) return PICO_ENOFILE;
    if (wm_self()) return PICO_ETASKS;     /* a window cannot take the screen */

    /* Unpack it first if it is still compressed. The shell's start command
     * does this, and a program calling api->run has exactly the same right
     * to expect that naming a program runs it -- the desktop listing every
     * program on the machine and then refusing to start five of them
     * because of how they happen to be stored is not a distinction the
     * person clicking should ever see. */
    if (!fs_find(name)) store_extract(name);

    return pico_exec(name, argc, argv);
}

/* No native USB driver: these slots stay 0 forever. They exist only so
 * that programs built against older kernels keep loading. */
static int api_usb_take(void)         { return 0; }
static int api_usb_give(void)         { return 0; }
static int api_usb_mouse(void)        { return usb_mouse_count(); }
extern volatile int task_shell_host;
static void api_shell(void)
{
    if (wm_self()) return;
    int prev = task_shell_host;
    task_shell_host = task_self();       /* Ctrl+C in this shell: not the host */
    shell_open();
    task_shell_host = prev;
}
static int  api_usb_hid_pending(void) { return 0; }
static int  api_usb_hid_enable(void)  { return 0; }
static int  api_usb_hid_rescan(void)  { return 0; }
static int  api_usb_hid_probe_existing(void) { return 0; }

/* ---- api v13: DOOM ---- */
static int  api_gfx256(void)          { return wm_self() ? 1 : gfx_is256(); }
static void api_setpal(const u8 *rgb) { wm_surf_t *s = wm_self(); if (s) wm_setpal(s, rgb); else gfx_setpal(rgb); }
static int  api_blit(const u8 *f, int w, int h)
{
    wm_surf_t *s = wm_self();
    if (s) return wm_blit(s, f, w, h, 0, 0, w, h);
    return gfx_blit(f, w, h);
}
static const char *api_fsmap(const char *n, u32 *s) { return fs_mapdata(n, s); }
static int  api_keydown(int code)
{
    wm_surf_t *s = wm_self();
    if (s) return wm_focused(s) ? kbd_down_any(code) : 0;
    return kbd_down(code);
}

/* ---- api v16: the desktop's side of the window manager ---- */
static int  api_win_spawn(const char *name, int w, int h) { return wm_spawn(name, w, h); }
static int  api_win_spawn_args(const char *name, int argc, char **argv, int w, int h)
{ return wm_spawn_args(name, argc, argv, w, h); }
static const char *api_win_launch(const char *name)
{
    if (name) {
        if (!wm_self() || wm_launch_request(name) < 0) return NULL;
        return name;
    }
    if (wm_self()) return NULL;
    return wm_launch_next();
}
static int  api_win_info(int id, u8 **pix, int *w, int *h) { return wm_info(id, pix, w, h); }
static int  api_win_dirty(int id, int *r)                  { return wm_dirty(id, r); }
static void api_win_input(int id, int f, int x, int y, int b, int wh) { wm_input(id, f, x, y, b, wh); }
static void api_win_key(int id, int k)                     { wm_key(id, k); }
static void api_win_close(int id)                          { wm_close(id); }
static int  api_win_cursor(int id, int *c, int *r)         { return wm_cursor(id, c, r); }

/* api v17: the numbers behind "is the network working": carrier, speed,
 * hardware address, how many packets went out and came back. */
static void dcat(char *b, int max, const char *s) { int l = (int)strlen(b); while (*s && l < max - 1) b[l++] = *s++; b[l] = 0; }
static void dnum(char *b, int max, u32 v) { char t[16]; utoa(v, t, 10); dcat(b, max, t); }
static void dhex(char *b, int max, u32 v) { char t[16]; utoa(v, t, 16); dcat(b, max, t); }
static int  api_net_detail(char *buf, int max)
{
    if (!buf || max < 16) return -1;
    buf[0] = 0;
    netif_t *n = net_active();
    if (!n || !n->present) return -1;
    char mac[20], ip[16], mask[16], gw[16], dns[16];
    dcat(buf, max, n->link ? "link: carrier detected" : "link: NO carrier (no cable signal)");
    if (n->link && n->speed_mbps) { dcat(buf, max, ", "); dnum(buf, max, n->speed_mbps); dcat(buf, max, " Mb/s"); }
    dcat(buf, max, "\nMAC ");
    net_fmt_mac(n->mac, mac);
    dcat(buf, max, mac);
    net_fmt_ip(n->ip, ip); net_fmt_ip(n->mask, mask);
    net_fmt_ip(n->gw, gw); net_fmt_ip(n->dns, dns);
    dcat(buf, max, "\nIP "); dcat(buf, max, ip);
    dcat(buf, max, ", mask "); dcat(buf, max, mask);
    dcat(buf, max, "\nGW "); dcat(buf, max, gw);
    dcat(buf, max, ", DNS "); dcat(buf, max, dns);

    dcat(buf, max, "\nTX "); dnum(buf, max, n->tx_packets);
    dcat(buf, max, " (ok "); dnum(buf, max, n->tx_ok);
    dcat(buf, max, ", failed "); dnum(buf, max, n->tx_fail);
    dcat(buf, max, "), RX "); dnum(buf, max, n->rx_packets);
    dcat(buf, max, "; U "); dnum(buf, max, n->tx_unicast);
    dcat(buf, max, "/"); dnum(buf, max, n->rx_unicast);
    dcat(buf, max, ", B "); dnum(buf, max, n->tx_broadcast);
    dcat(buf, max, "/"); dnum(buf, max, n->rx_broadcast);
    dcat(buf, max, "\nRX: ARP "); dnum(buf, max, n->rx_arp);
    dcat(buf, max, " (req "); dnum(buf, max, n->rx_arp_requests);
    dcat(buf, max, ", rep "); dnum(buf, max, n->rx_arp_replies);
    dcat(buf, max, ", GW rep "); dnum(buf, max, n->gw_arp_replies);
    dcat(buf, max, "), IPv4 "); dnum(buf, max, n->rx_ipv4);
    dcat(buf, max, ", DHCP "); dnum(buf, max, n->rx_dhcp);

    dcat(buf, max, "\nDHCP offers "); dnum(buf, max, n->dhcp_offers);
    dcat(buf, max, ", ACKs "); dnum(buf, max, n->dhcp_acks);
    dcat(buf, max, "; address ");
    dcat(buf, max, n->ip_source == 1 ? "DHCP" :
                   n->ip_source == 2 ? "passive /24" :
                   n->ip_source == 3 ? "manual" : "none");

    if (n->chip) { dcat(buf, max, "\nchip 0x"); dhex(buf, max, n->chip); }
    if (n->note[0]) { dcat(buf, max, n->chip ? " " : "\n"); dcat(buf, max, n->note); }
    if (n->hw_resets) { dcat(buf, max, ", resets "); dnum(buf, max, n->hw_resets); }
    return 0;
}

/* v31 */
static int batch_owner;
static int api_fs_rename(const char *from, const char *to)
{
    if (!from || !to || !to[0] || to[0] == '/' || strlen(to) >= FS_NAMELEN) return -1;
    if (!strcmp(from, to)) return 0;
    return fs_rename(from, to);
}
static int api_fs_batch(int begin)
{
    int self = task_self();
    if (begin) {
        if (batch_owner && batch_owner != self) return -1;
        if (batch_owner == self) return 0;
        if (pstore_batch_begin() < 0) return -1;
        batch_owner = self;
        return 0;
    }
    if (batch_owner != self) return -1;
    batch_owner = 0;
    return pstore_batch_commit();
}
static void batch_release(void)
{
    if (batch_owner && batch_owner == task_self()) { batch_owner = 0; pstore_batch_commit(); }
}

int drv_load(const char *path, char *msg, int max);
int drv_info(int i, char *o, int max);
int hw_info(int i, char *o, int max);
const char *drv_log(void);
static int api_drv_log(char *o, int max)
{
    if (!o || max < 1) return 0;
    const char *s = drv_log();
    int n = 0;
    while (s[n] && n < max - 1) { o[n] = s[n]; n++; }
    o[n] = 0;
    return n;
}

static const picoapi_t api = {
    PICOAPI_VERSION, sizeof(picoapi_t),
    api_putc, api_puts, api_printf, api_clear, api_setcolor, api_gotoxy,
    api_width, api_height,
    api_getkey, api_poll,
    api_ticks, api_ms, api_sleep,
    api_malloc, api_free,
    api_rand, api_beep,
    api_fs_read, api_fs_write, api_exit,
    api_mouse, api_files, api_tasks, api_meminfo, api_run,
    api_power, api_programs, api_cursor,
    api_net_get,
    api_tls_error,
    api_rtc,
    api_net_status,
    api_net_up,
    api_wifi_join,
    api_wifi_joined,
    api_wifi_name,
    api_gfx_mode, api_gfx_size, api_pixel, api_fillr, api_glyph,
    api_mouse_px, api_sound, api_clock,
    api_usb_take, api_usb_give, api_usb_mouse,
    api_shell,
    api_usb_hid_pending, api_usb_hid_enable, api_usb_hid_rescan,
    api_usb_hid_probe_existing,
    api_gfx256, api_setpal, api_blit, api_fsmap, api_keydown,
    api_mouse_wheel, api_cursor_at, api_text, api_usb_info, api_usb_line,
    api_blit_rect, api_glyph_rows,
    api_win_spawn, api_win_info, api_win_dirty, api_win_input, api_win_key,
    api_win_close, api_win_cursor,
    api_net_detail,
    api_net_start, api_net_poll, api_net_test_info,
    api_fs_name,
    pki_open, pki_info, pki_step, pki_close, pki_error,
    api_persistence,
    api_net_post, api_audio_open, api_audio_write, api_audio_pause, api_audio_close,
    api_win_launch,
    api_fs_delete,
    api_net_range,
    api_programs_full, api_mouse_px_raw,
    api_audio_count, api_audio_name, api_audio_select, api_audio_volume, api_audio_mute,
    api_win_spawn_args,
    api_net_range_begin, api_net_range_poll, api_net_range_cancel,
    api_audio_buffered_ms,
    wm_spawn_resizable, wm_info_stride, wm_resize,
    task_tls_segment, mem_claim_at,
    api_file_create, api_file_write, api_file_resize, api_file_finish, api_file_abort,
    api_fs_read_at, api_fs_size, api_storage,
    net_fetch_begin, net_fetch_poll, net_fetch_cancel,
    api_fs_rename, api_fs_batch,
    display_info, display_mode, display_set,
    clip_set, clip_get, clip_text,
    cpu_info_text, smp_count, smp_run, cpu_power,
    drv_load, drv_info, hw_info, api_drv_log,
    api_blit_rect32, gfx_depth,
    wm_info32,
    task_set_fault_hook,
    wifi_gui,
};

/* ------------------------------------------------------------- loader -- */


/* Which program is on the CPU right now, if any. The exception handler
 * asks this to decide between "kill the program" and "halt the machine". */
const char *pico_running(void) { return task_name(); }

const char *pico_error(int code)
{
    switch (code) {
    case PICO_OK:      return "ok";
    case PICO_ENOFILE: return "no such file";
    case PICO_EMAGIC:  return "not a .pico program";
    case PICO_EFMT:    return "built for a newer .pico format";
    case PICO_EADDR:   return "wrong load address";
    case PICO_ESIZE:   return "program too big";
    case PICO_ECKSUM:  return "corrupt image (checksum)";
    case PICO_EAPI:    return "needs a newer kernel api";
    case PICO_ETRUNC:  return "file is truncated";
    case PICO_EARCH:   return "compiled for a different processor";
    case PICO_ENOMEM:  return "not enough memory to load it";
    case PICO_ERELOC:  return "broken relocation table";
    case PICO_ETASKS:  return "too many things running at once";
    }
    return "unknown error";
}

/* Called from the exception handler when a program faults. */
void pico_fault(void)
{
    if (task_is_prog()) pico_longjmp(task_jmpbuf(), 3);   /* 3 = it crashed */
}

/* Check the header and work out how much memory the program needs.
 * Returns 0 and fills *out on success, or a PICO_E* code. */
static int validate(file_t *f, pico_hdr_t *out)
{
    if (f->size < sizeof(pico_hdr_t)) return PICO_ETRUNC;
    if (!fs_load(f) || !f->data) return PICO_ENOMEM;

    pico_hdr_t h;
    memcpy(&h, f->data, sizeof h);

    if (h.magic != PICO_MAGIC)       return PICO_EMAGIC;
    if (h.fmt > PICO_FMT)            return PICO_EFMT;
    if (h.arch != PICO_ARCH)         return PICO_EARCH;
    if (h.api_min > PICOAPI_VERSION) return PICO_EAPI;
    if (h.image_size + h.bss_size > PICO_MAX_IMAGE) return PICO_ESIZE;
    if (f->size < sizeof(pico_hdr_t) + h.image_size) return PICO_ETRUNC;
    if (h.entry < h.link_addr ||
        h.entry >= h.link_addr + h.image_size)       return PICO_EADDR;
    /* The relocation list sits after the image in the file, not inside it:
     * the image has to end where .bss begins, or zeroing the bss lands in
     * the wrong place. So the list is bounded by the file, not the image. */
    if (h.reloc_count &&
        sizeof(pico_hdr_t) + h.reloc_off + h.reloc_count * 4 > f->size)
        return PICO_ERELOC;

    const u8 *img = (const u8 *)(f->data + sizeof(pico_hdr_t));
    u32 sum = 0;
    for (u32 i = 0; i < h.image_size; i++) sum += img[i];
    if (sum != h.checksum) return PICO_ECKSUM;

    *out = h;
    return PICO_OK;
}

int pico_check(const char *name)
{
    file_t *f = fs_find(name);
    if (!f) return PICO_ENOFILE;
    pico_hdr_t h;
    return validate(f, &h);
}

/* Copy the image to `base` and fix up every absolute address in it. */
static int load_at(file_t *f, const pico_hdr_t *h, u8 *base)
{
    const u8 *img = (const u8 *)(f->data + sizeof(pico_hdr_t));

    memcpy(base, img, h->image_size);
    memset(base + h->image_size, 0, h->bss_size);

    u32 delta = (u32)base - h->link_addr;
    if (delta) {
        /* the relocation list lives inside the image, so read it from the
         * copy we just made -- patching it is harmless, it is only data */
        const u32 *list = (const u32 *)(img + h->reloc_off);
        for (u32 i = 0; i < h->reloc_count; i++) {
            u32 off = list[i];
            if (off + 4 > h->image_size) return PICO_ERELOC;
            u32 *slot = (u32 *)(base + off);
            *slot += delta;
        }
    }
    return PICO_OK;
}

/* A driver image (kernel/drv.c): validated like a program, copied into
 * memory the kernel keeps for good, relocated, never run as a task. */
int pico_load_image(const u8 *data, u32 size, u8 **base_out, u32 *entry_out)
{
    file_t f;
    memset(&f, 0, sizeof f);
    f.data = (char *)data; f.size = size; f.used = 1;
    pico_hdr_t h;
    int e = validate(&f, &h);
    if (e) return e;
    u8 *raw = (u8 *)kmalloc(h.image_size + h.bss_size + 64);
    if (!raw) return PICO_ENOMEM;
    mem_disown(raw);
    /* keep the link address's alignment: SSE code uses aligned constants */
    u8 *base = (u8 *)((((u32)raw + 63) & ~63u) | (h.link_addr & 63));
    if (base < raw) base += 64;
    e = load_at(&f, &h, base);
    if (e) { kfree(raw); return e; }
    *base_out = raw;
    *entry_out = (u32)base + (h.entry - h.link_addr);
    return 0;
}

/* --------------------------------------------------------------- spawn --
 *
 * Loading and running are now two different things. `spawn` builds a task
 * around the program and hands it to the scheduler; whether the shell then
 * waits for it or carries on is the caller's business. That one split is
 * the whole difference between `start tetris` and `start clock &`.
 */

/* The body of every program task. Runs on the task's own stack. */
static void prog_body(void *arg)
{
    prog_arg_t *pa = (prog_arg_t *)arg;
    int code;

    if (pa->surf) wm_attach((struct wm_surf *)pa->surf, task_self());

    int why = pico_setjmp(task_jmpbuf());
    if (why == 0) {
        code = pa->entry((picoapi_t *)&api, pa->argc, pa->argv);
    } else if (why == 2) {
        code = task_get_exit();          /* it called exit()  */
    } else if (why == 3) {
        code = -100;                     /* it crashed        */
    } else {
        code = -101;                     /* it was killed     */
    }

    /* Whatever state the program left the console and the speaker in,
     * put it back before the next thing runs. A graphics program that
     * exits -- or crashes -- with the drawing screen up would otherwise
     * leave the shell typing into pixels. */
    outb(0x61, inb(0x61) & ~3);
    if (!pa->surf) {                     /* a window never owned the screen */
        con_setcolor(LGREY, BLACK);
        if (gfx_ready()) gfx_mode(0);
    }

    batch_release();                     /* a forgotten fs_batch(1) */
    task_exit(code);                     /* frees the image, never returns */
}

/* Copy argv into one heap block the task owns for its whole life. */
static char *pack_args(int argc, char **argv, prog_arg_t **out)
{
    u32 need = sizeof(prog_arg_t) + (u32)(argc + 1) * sizeof(char *);
    for (int i = 0; i < argc; i++) need += strlen(argv[i]) + 1;

    char *blk = (char *)kmalloc(need);
    if (!blk) return NULL;

    prog_arg_t *pa = (prog_arg_t *)blk;
    char **av = (char **)(blk + sizeof(prog_arg_t));
    char  *sp = (char *)(av + argc + 1);

    for (int i = 0; i < argc; i++) {
        strcpy(sp, argv[i]);
        av[i] = sp;
        sp += strlen(sp) + 1;
    }
    av[argc] = NULL;
    pa->argc = argc;
    pa->argv = av;
    *out = pa;
    return blk;
}

/* Load `name`, wrap it in a task, return the pid (or a PICO_E* code). */
static int spawn(const char *name, int argc, char **argv, int foreground, void *surf)
{
    file_t *f = fs_find(name);
    if (!f) return PICO_ENOFILE;

    pico_hdr_t h;
    int rc = validate(f, &h);
    if (rc != PICO_OK) return rc;

    /* Round 6: the image keeps the 64-byte alignment it was linked with.
     * kmalloc only guarantees 4 bytes, and SSE2 code (the H.264 decoder,
     * the video renderer) loads 16-byte aligned constants with movdqa. */
    u8 *raw = (u8 *)kmalloc(h.image_size + h.bss_size + 64);
    if (!raw) return PICO_ENOMEM;
    u8 *base = (u8 *)((((u32)raw + 63) & ~63u) | (h.link_addr & 63));
    if (base < raw) base += 64;

    rc = load_at(f, &h, base);
    if (rc != PICO_OK) { kfree(raw); return rc; }

    prog_arg_t *pa;
    char *blk = pack_args(argc, argv, &pa);
    if (!blk) { kfree(raw); return PICO_ENOMEM; }

    pa->entry = (pico_entry_t)(h.entry + ((u32)base - h.link_addr));
    pa->surf  = surf;
    { char t[16]; serial_write("exec: "); serial_write(name); serial_write(" loaded, link offset ");
      utoa((u32)base - h.link_addr, t, 16); serial_write(t); serial_write("\n"); }

    int pid = task_create(name, prog_body, pa, raw, blk, foreground);
    if (pid < 0) {
        kfree(raw);
        kfree(blk);
        return pid == -2 ? PICO_ETASKS : PICO_ENOMEM;
    }
    return pid;
}

/* Start a program in the background. */
int pico_bg(const char *name, int argc, char **argv)
{
    return spawn(name, argc, argv, 0, NULL);
}

/* ...and the same, with a window surface to draw into. */
int pico_bg_surf(const char *name, int argc, char **argv, void *surf)
{
    return spawn(name, argc, argv, 0, surf);
}

/* Start a program and wait for it, the way `start tetris` should behave.
 * While we wait we are just another task parked on an event, so anything
 * running in the background keeps its share of the CPU. */
int pico_exec(const char *name, int argc, char **argv)
{
    kbd_flush();                       /* PICO-FIX-kbdflush: the child */
    int pid = spawn(name, argc, argv, 1, NULL); /* clean slate */
    if (pid < 0) return pid;

    while (!task_done(pid)) task_wait();

    int code = task_exit_code(pid);
    task_reap(pid);

    kbd_flush();           /* PICO-FIX-kbdflush: ... and the parent gets one back */
    task_setfg(task_self());             /* take the screen back */
    con_setcolor(LGREY, BLACK);
    con_cursor(1);                       /* a program that hid it and then
                                            crashed must not leave the shell
                                            typing into an invisible line */
    sti();
    return code;
}

/* Bring a background program forward and wait for it to finish. */
int pico_fg(int pid)
{
    if (task_setfg(pid) < 0) return -1;
    while (!task_done(pid)) task_wait();

    int code = task_exit_code(pid);
    task_reap(pid);
    task_setfg(task_self());
    con_setcolor(LGREY, BLACK);
    return code;
}
