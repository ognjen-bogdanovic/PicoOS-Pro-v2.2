/* picoapp.h -- the only header a .pico program includes.
 *
 * There is no libc here. A program gets exactly one thing from the kernel:
 * a pointer to the api table, stored in the global `api` by the startup
 * stub in crt0.c. Everything else it has to bring itself.
 *
 * Build a program with:
 *     make apps          (see the Makefile)
 */
#ifndef PICOAPP_H
#define PICOAPP_H

typedef unsigned char      u8;
typedef unsigned short     u16;
typedef unsigned int       u32;
typedef signed char        s8;
typedef short              s16;
typedef int                s32;
typedef __SIZE_TYPE__       size_t;   /* unsigned int on i386, 64-bit on a host test */

#define NULL ((void *)0)

/* ---- the api table, must match include/pico.h exactly ---- */
/* What the task manager sees. Flat, no pointers, so a program built
 * against one kernel keeps working on the next. */
typedef struct {
    int  pid;
    int  foreground;
    int  is_program;
    u32  cpu_ticks;
    u32  age_ticks;
    u32  stack_used, stack_size;
    int  waiting;                /* parked on a key or the clock    */
    char name[16];
} pico_task_t;

typedef struct {
    u32 total, used, free_bytes;
    u32 blocks;
    u32 kernel_bytes;
} pico_mem_t;

typedef struct {
    char title[32];
    char executable[32];
    u32 files;
    u32 bytes;
} pki_info_t;

typedef struct {
    u32 version;
    u32 size;

    void (*putc)(char c);
    void (*puts)(const char *s);
    void (*printf)(const char *fmt, ...);
    void (*clear)(void);
    void (*setcolor)(u8 fg, u8 bg);
    void (*gotoxy)(int x, int y);
    int  (*width)(void);
    int  (*height)(void);

    int  (*getkey)(void);
    int  (*poll)(void);

    u32  (*ticks)(void);
    u32  (*ms)(void);
    void (*sleep)(u32 ms);

    void *(*malloc)(size_t n);
    void  (*free)(void *p);

    u32  (*rand)(void);
    void (*beep)(u32 hz, u32 ms);

    int  (*fs_read)(const char *name, char *buf, u32 max);
    int  (*fs_write)(const char *name, const char *buf, u32 len);
    void (*exit)(int code);

    /* ---- api v2 ---- */
    int  (*mouse)(int *x, int *y, int *buttons);
    int  (*files)(int index, char *name, u32 *size);
    int  (*tasks)(int index, pico_task_t *out);
    void (*meminfo)(pico_mem_t *out);
    int  (*run)(const char *name, int argc, char **argv);

    /* v3: switch the machine off or restart it. A desktop needs a way to
     * shut down, and a program cannot reach the shell's halt command. */
    void (*power)(int off_is_zero_reboot_is_one);

    /* Every program on the machine, packed or not. api->files only sees the
     * RAM disk, and a program that has never been run is still sitting
     * compressed in the store -- so a menu built on files() would show you
     * an empty machine. Returns 0 when index runs past the last one. */
    int  (*programs)(int index, char *name16, u32 *size);

    /* Hide the text cursor. A full-screen program does not want one
     * trailing its drawing around; the kernel puts it back when the
     * program exits, so forgetting to is not fatal. */
    void (*cursor)(int on);

    /* v4: fetch a page into a buffer. 0 = ok, negative = see pico.h */
    int  (*net_get)(const char *url, char *buf, u32 max, u32 *got,
                    char *status, int status_max);
    const char *(*tls_error)(void);
    void (*rtc)(int *hour, int *min, int *sec);
    int  (*net_status)(char *buf, int max);
    int  (*net_up)(void);
    int  (*wifi_join)(const char *ssid, const char *pass);
    int  (*wifi_joined)(void);
    const char *(*wifi_name)(void);

    /* ---- api v7: pixels, the pointer, the speaker -- new in 1.0 ---- */

    /* The drawing screen: 640x480 in 16 colours on a BIOS boot, the
     * firmware framebuffer unchanged on a UEFI one. gfx_mode(1) enters,
     * gfx_mode(0) returns to text. */
    int  (*gfx_mode)(int on);
    int  (*gfx_size)(int *w, int *h);
    void (*pixel)(int x, int y, int c);          /* c = 0..15   */
    void (*fill_rect)(int x, int y, int w, int h, int c);

    /* Replace one character cell of the running font -- this is how the
     * text-mode desktop gets a hand with a finger on it for a pointer. */
    void (*glyph)(int code, const u8 *rows16);

    /* The pointer in pixels, for the drawing screen. Same convention as
     * mouse(): 0 when there is no mouse. */
    int  (*mouse_px)(int *x, int *y, int *buttons);

    /* The speaker has no volume knob -- it is a square wave -- but it
     * can be silenced, so that is the knob. */
    void (*sound)(int on_is_zero_off_is_one);

    /* The whole clock and calendar in one read. */
    void (*clock)(int *hour, int *min, int *sec,
                  int *year, int *month, int *day);

    /* v8-v12 USB slots: removed, always 0. USB input works through the
     * firmware's PS/2 emulation. Kept so old programs keep loading. */
    int  (*usb_take)(void);
    int  (*usb_give_back)(void);
    int  (*usb_mouse_present)(void);

    /* v9: open the text shell as a child view; `exit` returns to the menu. */
    void (*shell)(void);

    int  (*usb_hid_pending)(void);
    int  (*usb_hid_enable)(void);
    int  (*usb_hid_rescan)(void);
    int  (*usb_hid_probe_existing)(void);

    /* ---- api v13: DOOM ---- */
    int  (*gfx256)(void);
    void (*setpal)(const u8 *rgb);
    int  (*blit)(const u8 *frame, int w, int h);
    const char *(*fsmap)(const char *name, u32 *size);
    int  (*keydown)(int code);

    /* ---- api v14: USB + pointer + text ---- */
    int  (*mouse_wheel)(void);
    void (*cursor_at)(int x, int y, int on);
    void (*text)(int x, int y, const char *s, int fg, int bg);
    int  (*usb_info)(char *buf, int max);
    int  (*usb_line)(int i, char *buf, int max);

    /* ---- api v15: flicker-free drawing ---- */
    int  (*blit_rect)(const u8 *frame, int fw, int fh, int x, int y, int w, int h);
    const u8 *(*glyph_rows)(int c);

    /* ---- api v16: windowed programs (see include/pico.h) ---- */
    int  (*win_spawn)(const char *name, int w, int h);
    int  (*win_info)(int id, u8 **pix, int *w, int *h);
    int  (*win_dirty)(int id, int *rect4);
    void (*win_input)(int id, int focus, int mx, int my, int buttons, int wheel);
    void (*win_key)(int id, int key);
    void (*win_close)(int id);
    int  (*win_cursor)(int id, int *col, int *row);

    /* ---- api v17 ---- */
    int  (*net_detail)(char *buf, int max);     /* lines separated by \n */

    /* ---- api v18: nonblocking desktop connect/test ---- */
    int  (*net_start)(int test);                /* 1 busy, 0 done, <0 error */
    int  (*net_poll)(void);
    int  (*net_test_info)(u32 *got, u32 *ms, char *status, int max);

    /* api v19 */
    int  (*fs_name)(int index, char *out, int max);
    int  (*pki_open)(const char *package, pki_info_t *out);
    int  (*pki_info)(pki_info_t *out);
    int  (*pki_step)(int desktop_icon, int *percent);
    void (*pki_close)(void);
    const char *(*pki_error)(void);
    int  (*persistence)(char *status, int max);

    /* api v20: HTTP POST and nonblocking 16-bit PCM audio. */
    int  (*net_post)(const char *url, const char *body, u32 body_len,
                     const char *content_type, char *buf, u32 cap, u32 *got,
                     char *status, int status_max);
    int  (*audio_open)(int rate, int channels);
    int  (*audio_write)(const short *pcm, int frames);
    void (*audio_pause)(int paused);
    void (*audio_close)(void);

    /* api v21: queue a visible launch through the desktop, or consume it
     * with win_launch(NULL) in the desktop itself. */
    const char *(*win_launch)(const char *name);

    /* api v22: remove a failed/invalid browser download transaction. */
    int  (*fs_delete)(const char *name);
    /* HTTP 206 byte-range read for memory-only progressive media playback. */
    int  (*net_range)(const char *url, u32 start, char *buf, u32 cap, u32 *got,
                      u32 *total, char *status, int status_max);

    /* api v23: append-only, so every older program keeps its layout. */
    int  (*programs_full)(int raw_index, char name32[32], u32 *size);
    int  (*mouse_px_raw)(int *x, int *y, int *buttons);

    /* api v24: append-only PCM output selection, volume and mute. */
    int  (*audio_count)(void);
    int  (*audio_name)(int index, char *out, int max);
    int  (*audio_select)(int index);
    int  (*audio_volume)(int percent);
    int  (*audio_mute)(int muted);

    /* api v25: append-only windowed launch with copied argv strings. */
    int  (*win_spawn_args)(const char *name, int argc, char **argv, int w, int h);

    /* api v26: nonblocking kernel-owned HTTP range jobs. */
    int  (*net_range_begin)(const char *url, u32 start, u32 cap);
    int  (*net_range_poll)(int handle, char *buf, u32 cap, u32 *got,
                           u32 *total, char *status, int status_max);
    void (*net_range_cancel)(int handle);

    /* api v27: real DMA-backed PCM headroom, excluding decode-ahead data. */
    int  (*audio_buffered_ms)(void);
    /* v28: opt-in genuinely resizable window surfaces with stable stride. */
    int (*win_spawn_resizable)(const char *name, int argc, char **argv, int w, int h, int maxw, int maxh);
    int (*win_info_stride)(int id, u8 **pix, int *w, int *h, int *stride);
    int (*win_resize)(int id, int w, int h);
    /* v29: a per-task data segment (returns the selector to load into FS)
     * and claiming heap memory at one exact address (NULL if taken). */
    int   (*tls_segment)(u32 base);
    void *(*mem_at)(u32 addr, u32 size);
    /* v30: files of any size.  A file is written through a handle into
     * one reserved run of the stick's big storage area (size 0 = unknown,
     * trimmed at finish) and appears - persisted - only when finished.
     * net_fetch streams a URL or byte range straight into such a handle. */
    int  (*file_create)(const char *name, u32 size);
    int  (*file_write)(int h, u32 off, const void *buf, u32 len);
    int  (*file_resize)(int h, u32 size);
    int  (*file_finish)(int h, u32 size);
    void (*file_abort)(int h);
    int  (*fs_read_at)(const char *name, u32 off, char *buf, u32 len);
    int  (*fs_size)(const char *name, u32 *size);
    int  (*storage)(u32 *free_kb, u32 *largest_kb, u32 *total_kb);
    int  (*net_fetch_begin)(const char *url, u32 start, u32 len, int file, u32 file_off);
    int  (*net_fetch_poll)(int job, u32 *got, u32 *total, char *status, int status_max);
    void (*net_fetch_cancel)(int job);
    /* v31: folders are "/" in a name.  fs_rename moves a file (any size,
     * no copy); fs_batch(1) groups many changes into one USB commit,
     * fs_batch(0) commits them (also done when the program exits). */
    int  (*fs_rename)(const char *from, const char *to);
    int  (*fs_batch)(int begin);
    /* v32: the screen resolution.  display_info fills info[8]: current
     * width, height, the screen's native width, height (0 = unknown), the
     * saved choice width, height (0 = auto), its rotation (0..3) and 1 when
     * the saved choice is still on trial.  display_mode walks the modes the
     * video card offers (0 = no more).  display_set saves a choice for the
     * next start (w = h = 0: auto; trial = 1 asks to confirm after the
     * restart); 0 = saved, < 0 = could not be saved. */
    int  (*display_info)(int *info);
    int  (*display_mode)(int i, int *w, int *h);
    int  (*display_set)(int w, int h, int rot, int trial);
    /* v33: one clipboard for every program (Ctrl+C / Ctrl+X / Ctrl+V).
     * clip_set(type, data, len): type 0 clears.  clip_get returns the length
     * (-1 = empty) and the type: CLIP_TEXT, or CLIP_FILE = "c"/"x" (copy /
     * cut) + "f"/"d" (file / folder) + the full path.  clip_text always
     * gives text: a copied file comes out as its path. */
    int  (*clip_set)(int type, const char *data, int len);
    int  (*clip_get)(int *type, char *buf, int max);
    int  (*clip_text)(char *buf, int max);
    /* v34: the processor driver.  cpu_info: live text (name / cores and
     * clocks / now: GHz, temperature, speed setting / features).  cpu_count:
     * cores working.  cpu_parallel(fn, arg, parts) runs fn(arg, part, parts)
     * for every part spread over all cores and returns when all are done;
     * fn must only compute (no api calls).  cpu_power: 0 max performance,
     * 1 balanced, 2 power saving, -1 = query. */
    int  (*cpu_info)(char *out, int max);
    int  (*cpu_count)(void);
    int  (*cpu_parallel)(void (*fn)(void *arg, int part, int parts), void *arg, int parts);
    int  (*cpu_power)(int mode);
    /* v35: downloadable drivers (include/kdrv.h).  drv_load starts a
     * Drivers/x.pdrv now (> 0 devices, 0 no hardware, < 0 error, msg gets
     * the driver's status line).  drv_info: "id|name|ver|cat|devices|status|
     * file" per loaded driver.  hw_info: "bb:dd.f|vendor|device|class|driver|
     * builtin" per PCI function.  drv_log: the drivers' log text. */
    int  (*drv_load)(const char *path, char *msg, int max);
    int  (*drv_info)(int i, char *out, int max);
    int  (*hw_info)(int i, char *out, int max);
    int  (*drv_log)(char *out, int max);
    /* v36: true colour. blit_rect32 copies a rectangle of a W x H frame of
     * 0x00RRGGBB pixels to the screen (fullscreen programs and the desktop;
     * 0 from a window). gfx_depth: bits per pixel of the screen. */
    int  (*blit_rect32)(const unsigned int *frame, int fw, int fh, int x, int y, int w, int h);
    int  (*gfx_depth)(void);
    /* v37: true-colour windows. A windowed program that calls setpal or
     * blit_rect32 gets a 32-bit surface. win_info32 also returns its depth
     * in bytes per pixel (1 = colour numbers, 4 = 0x00RRGGBB). */
    int  (*win_info32)(int id, u8 **pix, int *w, int *h, int *stride, int *bpp);
    /* v38: the program's own CPU-exception handler (0 = none: a fault ends
     * the program).  On a fault in program code it is entered with EAX =
     * u32 ctx[20]: 0 exception number, 1 error code, 2 eip, 3 eax, 4 ebx,
     * 5 ecx, 6 edx, 7 esi, 8 edi, 9 ebp, 10 esp, 11 eflags, 12 cr2, 13 cs,
     * 15 busy (set by the kernel; the handler clears it when it resumes or
     * gives up - a second fault while busy ends the program). */
    void (*fault_hook)(u32 handler);
    int  (*wifi)(int op, const char *name, const char *pass, char *out, int max);
} picoapi_t;

#ifndef CLIP_TEXT
#define CLIP_TEXT 1
#define CLIP_FILE 2
#endif

#ifndef PICOOS_VERSION
#define PICOOS_VERSION  "2.2"
#endif

extern picoapi_t *api;

/* every program provides this instead of main() */
int app_main(int argc, char **argv);

/* ---- keys without an ascii value ---- */
#define KEY_UP     0x81
#define KEY_DOWN   0x82
#define KEY_LEFT   0x83
#define KEY_RIGHT  0x84
#define KEY_HOME   0x85
#define KEY_END    0x86
#define KEY_PGUP   0x87
#define KEY_PGDN   0x88
#define KEY_DEL    0x89
#define KEY_INS    0x8A
#define KEY_F1     0x90
#define KEY_F2     0x91
#define KEY_F3     0x92
#define KEY_F4     0x93
#define KEY_F5     0x94
#define KEY_F6     0x95
#define KEY_F9     0x98
#define KEY_F10    0x99

/* ---- colours ---- */
#define BLACK 0
#define BLUE 1
#define GREEN 2
#define CYAN 3
#define RED 4
#define MAGENTA 5
#define BROWN 6
#define LGREY 7
#define DGREY 8
#define LBLUE 9
#define LGREEN 10
#define LCYAN 11
#define LRED 12
#define LMAGENTA 13
#define YELLOW 14
#define WHITE 15

/* ---- the handful of string helpers a program usually wants ---- */
static inline int api_atoi(const char *s)
{
    int v = 0, neg = 0;
    if (*s == '-') { neg = 1; s++; }
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}

static inline int app_strlen(const char *s)
{
    int n = 0;
    while (s[n]) n++;
    return n;
}

static inline void app_itoa(int v, char *buf)
{
    char t[12];
    int i = 0, n = 0;
    unsigned uv;
    if (v < 0) { buf[n++] = '-'; uv = (unsigned)(-v); } else uv = (unsigned)v;
    if (!uv) t[i++] = '0';
    while (uv) { t[i++] = (char)('0' + uv % 10); uv /= 10; }
    while (i) buf[n++] = t[--i];
    buf[n] = 0;
}

static inline void app_at(int x, int y, const char *s)
{
    api->gotoxy(x, y);
    api->puts(s);
}

#endif
