/* wl.h -- WinLite: a small Win32 (i386) compatibility layer for PicoOS,
 * written from scratch.
 *
 * WinLite loads 32-bit PE executables and DLLs, resolves their imports
 * against its own re-implementations of the common parts of kernel32,
 * user32, gdi32, msvcrt/ucrt and friends, gives every program thread a
 * thread block (through an FS segment, kernel api v29) and a stack of its
 * own, and runs the x86 code natively.  Windows are drawn on a small
 * desktop inside the PicoOS window; batch files run in its own
 * interpreter.  Every structure layout is the documented Windows ABI and
 * every behaviour is re-implemented; no Wine or Windows code is used.
 */
#ifndef WL_H
#define WL_H

#include "picoapp.h"

typedef unsigned short WCHAR;
typedef u32 DWORD, UINT, BOOL, WPARAM, LPARAM, LRESULT, HANDLE;
typedef s32 LONG;
typedef u16 WORD;
typedef unsigned long long u64;
typedef long long s64;

#define WINAPI __attribute__((stdcall))
#define TRUE  1
#define FALSE 0

/* COLORREF is 0x00BBGGRR; surfaces hold 0x00RRGGBB (DIB byte order) */
#define CR_R(c) ((c) & 0xFF)
#define CR_G(c) (((c) >> 8) & 0xFF)
#define CR_B(c) (((c) >> 16) & 0xFF)
#define CR2PX(c) ((CR_R(c) << 16) | (CR_G(c) << 8) | CR_B(c))
#define PX2CR(p) ((((p) >> 16) & 0xFF) | ((p) & 0xFF00) | (((p) & 0xFF) << 16))
#define LO16(x) ((u32)(x) & 0xFFFF)
#define HI16(x) (((u32)(x) >> 16) & 0xFFFF)
#define MKLONG(a, b) (((u32)(a) & 0xFFFF) | (((u32)(b) & 0xFFFF) << 16))

typedef struct { LONG left, top, right, bottom; } RECT;
typedef struct { LONG x, y; } POINT;
typedef struct { u32 hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; } MSG;
typedef struct { const char *name; void *fn; } wl_export_t;

/* ------------------------------------------------------------- libc -- */
void  *memset(void *d, int c, size_t n);
void  *memcpy(void *d, const void *s, size_t n);
void  *wl_memmove(void *d, const void *s, size_t n);
int    wl_memcmp(const void *a, const void *b, size_t n);
size_t wl_strlen(const char *s);
char  *wl_strcpy(char *d, const char *s);
char  *wl_strncpy0(char *d, const char *s, size_t n);
char  *wl_strcat(char *d, const char *s);
int    wl_strcmp(const char *a, const char *b);
int    wl_strncmp(const char *a, const char *b, size_t n);
int    wl_stricmp(const char *a, const char *b);
int    wl_strnicmp(const char *a, const char *b, size_t n);
char  *wl_strchr(const char *s, int c);
char  *wl_strrchr(const char *s, int c);
char  *wl_strstr(const char *h, const char *n);
char  *wl_strdup(const char *s);
int    wl_tolower(int c);
int    wl_toupper(int c);
int    wl_isspace(int c);
int    wl_isdigit(int c);
int    wl_isalpha(int c);
int    wl_isalnum(int c);
long   wl_strtol(const char *s, char **end, int base);
unsigned long wl_strtoul(const char *s, char **end, int base);
s64    wl_strtoll(const char *s, char **end, int base);
double wl_strtod(const char *s, char **end);
size_t wl_wcslen(const WCHAR *s);
int    wl_w2a(const WCHAR *w, int wn, char *a, int max);   /* wn<0: NUL terminated */
int    wl_a2w(const char *a, int an, WCHAR *w, int max);
char  *wl_w2a_dup(const WCHAR *w);
WCHAR *wl_a2w_dup(const char *a);

typedef void (*wl_out_fn)(void *ctx, int c);
int wl_vformat(wl_out_fn out, void *ctx, const void *fmt, char *ap, int wide);
int wl_vsnprintf(char *buf, size_t n, const char *fmt, char *ap);
int wl_snprintf(char *buf, size_t n, const char *fmt, ...);
int wl_vswprintf(WCHAR *buf, size_t n, const WCHAR *fmt, char *ap);
typedef int (*wl_in_fn)(void *ctx, int unget);
int wl_vscan(wl_in_fn in, void *ctx, const char *fmt, char *ap);
int wl_sscan(const char *s, const char *fmt, char *ap);

double wl_sqrt(double x);
double wl_floor(double x);
double wl_ceil(double x);
double wl_fabs(double x);
double wl_pow(double x, double y);
double wl_exp(double x);
double wl_log(double x);
double wl_sin(double x);
double wl_cos(double x);
double wl_tan(double x);
double wl_atan2(double y, double x);
double wl_fmod(double x, double y);

/* every allocation of a program goes on one list so it can all be given
 * back when the program ends, even if it never frees anything */
void *wl_alloc(u32 n);                 /* zeroed */
void *wl_realloc(void *p, u32 n);
void  wl_free(void *p);
u32   wl_size(void *p);
void  wl_free_all(void);

typedef u32 wl_jmp[6];
int  wl_setjmp(wl_jmp j) __attribute__((returns_twice));
void wl_longjmp(wl_jmp j, int v) __attribute__((noreturn));
u32  wl_call_on_stack(void *top, void *fn, u32 arg);
void wl_swap(u32 *save_esp, u32 new_esp);
void wl_load_fs(u32 sel);

/* ---------------------------------------------------------- handles -- */
enum { HT_FREE, HT_FILE, HT_STD, HT_FIND, HT_EVENT, HT_MUTEX, HT_SEMA,
       HT_THREAD, HT_PROCESS, HT_HEAP, HT_KEY, HT_WAVE, HT_MAP, HT_CS };
u32   wl_handle_new(int type, void *obj);
void *wl_handle_get(u32 h, int type);
#define HT_PIPE 44                       /* wl_pipe.c (wl_more.c uses 40..42) */
extern const wl_export_t wl_exp_pipe[];
int  wl_is_pipe_name(const char *n);
u32  wl_pipe_open(const char *name);
int  wl_pipe_read(u32 h, void *buf, u32 n, u32 *got, u32 *ov);
int  wl_pipe_write(u32 h, const void *buf, u32 n, u32 *put, u32 *ov);
void wl_pipe_close(void *obj);
int  wl_set_event(u32 h, int st);
/* a program started with CreateProcess: it runs in its own WinLite window
 * and reports its exit code through a small file when it ends */
typedef struct { char exitfile[48]; int done; u32 code; u32 started; char argsfile[48]; u32 pid; } wl_child_t;
/* process ids: every WinLite program gets its own (children learn theirs and
 * their parent's from CreateProcess) */
extern u32 wl_pid, wl_ppid;
u32 wl_new_pid(void);
int wl_child_poll(wl_child_t *c);
extern char wl_exit_file[48];
int   wl_handle_type(u32 h);
void  wl_handle_close(u32 h);
void  wl_handles_reset(void);

/* ------------------------------------------------------------ files -- */
#define WL_PATH 128                  /* a PicoOS name: "Downloads/x.exe" */
extern char wl_cwd[WL_PATH];          /* the folder of the program, "" or "Downloads/" */
typedef struct wl_file {
    char name[WL_PATH];
    u8  *data;
    u32  size, cap, pos;
    int  dirty, writable, refs;
    int  del_on_close;                /* FILE_FLAG_DELETE_ON_CLOSE (on the shared buffer) */
    int  append;                      /* FILE_APPEND_DATA only (log files): goes to the disk file at once */
} wl_file_t;
void       wl_file_delete_on_close(wl_file_t *g);
int        wl_map_path(const char *path, char out[WL_PATH]);
int        wl_file_exists(const char *path, u32 *size);
wl_file_t *wl_file_open(const char *path, int write, int create, int trunc);
int        wl_file_read(wl_file_t *f, void *buf, u32 n);
int        wl_file_write(wl_file_t *f, const void *buf, u32 n);
void       wl_file_flush(wl_file_t *f);
void       wl_file_release(wl_file_t *f);
int        wl_file_delete(const char *path);
int        wl_file_rename(const char *a, const char *b);
u8        *wl_load_whole(const char *path, u32 *size);  /* wl_alloc'ed */
void       wl_trace_text(const char *t);
void      *wl_shell_item_new(const char *path);
void       wl_stamp_touch(const char *pico);           /* a file was written: its time is now */   /* IShellItem for a path (wl_misc.c) */
int        wl_spawn_window(const char *file, const char *args);  /* 0 or a Windows error */
int        wl_open_file(const char *file, const char *params);   /* 0 or a Windows error */
int        wl_dir_entry(int *cursor, const char *pattern, char name[32], u32 *size);
typedef struct { char name[112]; u32 size; u8 dir; } wl_dirent_t;
int        wl_dir_list(const char *pattern, wl_dirent_t **out);   /* count; *out wl_alloc'ed */
int        wl_wildmatch(const char *pat, const char *s);

/* ---------------------------------------------------------- modules -- */
typedef struct wl_module {
    char  name[32];
    char  path[WL_PATH];             /* where it was loaded from (PicoOS name) */
    u8   *base;
    u32   size, entry, refs, is_dll, attached;
    u32   exp_rva, exp_size, res_rva, res_size, stack, subsystem;
    u32   tls_index, tls_start, tls_end, tls_zero, tls_callbacks;
    const wl_export_t *builtin;      /* a built-in DLL: its export table */
    struct wl_module *next;
} wl_module_t;
extern wl_module_t *wl_modules, *wl_main_module;
wl_module_t *wl_load_library(const char *name);
void        *wl_get_proc(u32 hmod, const char *name);
wl_module_t *wl_module_of(u32 h);
u32          wl_module_handle(const char *name);    /* 0 if not loaded */
void        *wl_find_resource(u32 hmod, u32 type, u32 name, u32 *size);
int          wl_module_filename(u32 hmod, char *buf, int max);
void        *wl_builtin(const char *dll, const char *name);
void         wl_unload_all(void);
extern const wl_export_t wl_exp_k32[], wl_exp_crt[], wl_exp_user[], wl_exp_gdi[], wl_exp_misc[], wl_exp_extra[], wl_exp_sec[], wl_exp_more[];
extern char wl_last_error_text[160];

/* ---------------------------------------------------------- process -- */
typedef struct wl_thread {
    u32  esp, id, handle, entry, param, exit_code, wake, sel;
    int  state;                  /* 1 runnable, 2 finished */
    u8  *stack, *teb;
    void *waiting;               /* object it waits for, or 0 */
    struct wl_thread *next;
} wl_thread_t;

typedef struct {
    char   exe[32];
    char   cmdline[2100];
    WCHAR  wcmdline[2100];
    int    argc;
    char  *argv[40];
    WCHAR *wargv[40];
    char  *envp[24];
    WCHAR *wenvp[24];
    u32    exit_code, running, gui, filter;
    u8    *peb, *params;
    char   missing[600];
} wl_proc_t;
extern wl_proc_t wl_proc;
extern wl_thread_t *wl_cur;

int   wl_run_program(const char *path, const char *args);   /* exe or bat */
void  wl_exit_process(u32 code) __attribute__((noreturn));
void  wl_exit_thread(u32 code) __attribute__((noreturn));
u32   wl_create_thread(u32 entry, u32 param, int suspended, u32 *tid);
void  wl_yield(void);
void  wl_sleep(u32 ms);
u32   wl_wait(u32 h, u32 ms);
void  wl_signal_changed(void);
void  wl_set_error(u32 e);
u32   wl_get_error(void);
void  wl_fatal(const char *what) __attribute__((noreturn));
u8   *wl_teb(void);

/* ------------------------------------------------------------- ui -- */
typedef struct { u32 *pix; int w, h, stride; } wl_surf_t;
extern int wl_W, wl_H;
void wl_ui_init(void);
void wl_ui_frame(void);                   /* compose + present if dirty */
void wl_ui_dirty(void);
int  wl_ui_closed(void);                  /* the PicoOS window was closed */
void wl_ui_input(void);                   /* poll keys/mouse -> messages */
extern u8 wl_vk_down[256];
extern int wl_mouse_x, wl_mouse_y, wl_mouse_b;

void wl_con_show(int on);
void wl_con_write(const char *s, u32 n);
int  wl_con_read(char *buf, int max, int echo_line);   /* cooked line */
int  wl_con_getch(int echo);
int  wl_con_kbhit(void);
void wl_con_attr(int a);
int  wl_con_get_attr(void);
void wl_con_goto(int x, int y);
void wl_con_info(int *x, int *y, int *w, int *h);
void wl_con_fill(int ch, int attr, int x, int y, int n, int what);
void wl_con_put_cell(int x, int y, int ch, int attr);
int  wl_con_get_cell(int x, int y, int *attr);
void wl_con_clear(void);
void wl_con_title(const char *t);
void wl_con_reset(void);
int  wl_con_visible(void);
void wl_con_render(wl_surf_t *s, int ox, int oy);
int  wl_con_pixel_w(void);
int  wl_con_pixel_h(void);
void wl_con_key(int k);

int  wl_run_batch(const char *path, const char *args);
int  wl_shell(const char *line);

/* windows (user32) and drawing (gdi32) */
void wl_user_reset(void);
int  wl_user_has_windows(void);
void wl_user_compose(wl_surf_t *screen);
void wl_user_mouse(int x, int y, int b, int wheel);
void wl_user_key(int vk, int down, int ch);
int  wl_user_tick(void);                  /* timers + paint: 1 if posted */
void wl_fill(wl_surf_t *s, RECT *clip, int x, int y, int w, int h, u32 px);
void wl_text(wl_surf_t *s, RECT *clip, int x, int y, const char *t, int n, u32 px, int sx, int sy);
int  wl_text_w(const char *t, int n, int sx);
void wl_frame3d(wl_surf_t *s, RECT *clip, int x, int y, int w, int h, int sunk);
u32  wl_syscolor(int i);
int  wl_gdi_dc_kind(u32 hdc);
u32  wl_gdi_surface_of_dc(u32 hdc, wl_surf_t *s, int *ox, int *oy, RECT *clip);
u32  wl_get_dc_for(u32 hwnd, int whole);
void wl_dc_release(u32 hdc);
u32  wl_brush_px(u32 hbr, int *hollow);
void wl_gdi_reset(void);
int  wl_window_surface(u32 hwnd, wl_surf_t *s, int *ox, int *oy, RECT *clip, int whole);
void wl_window_drawn(u32 hwnd);
LRESULT wl_send(u32 hwnd, UINT msg, WPARAM wp, LPARAM lp);

u32  wl_dc_get(u32 hdc, int what);       /* 0 text 1 bk 2 bkmode 3 font 4 brush 5 align */
void wl_dc_set(u32 hdc, int what, u32 v);
u32  wl_stock(int i);
int  wl_is_bitmap(u32 h);
void wl_draw_bitmap(u32 hdc, u32 hbm, int x, int y);
u32  wl_bitmap_from_dib(const u8 *bmi, u32 size);
int  wl_bitmap_size(u32 hbm, int *w, int *h);
const u32 *wl_bitmap_pixels(u32 hbm, int *w, int *h, int *stride, int *bpp);
int  wl_il_info(u32 h, int *cx, int *cy);
int  wl_il_has(u32 h, int i);
int  wl_il_draw(u32 h, int i, wl_surf_t *s, const RECT *clip, int x, int y, int disabled);
int  wl_font_scale_of(u32 hfont, int *sy);
void wl_con_write_str(const char *s);
void wl_audio_reset(void);
void wl_audio_pump(void);
void wl_reg_reset(void);
void wl_raise(u32 code, u32 flags, u32 nargs, const u32 *args);
int  wl_con_peek_event(int remove, u32 *vk, u32 *ch, u32 *down);
void wl_crt_reset(void);
int  wl_run_exe(const char *path, const char *args);
void wl_prompt(void);
int  wl_fs_write(const char *name, const char *d, u32 n);
int  wl_fs_delete(const char *name);
int  wl_fs_rename(const char *from, const char *to);
void wl_fs_tick(void);
void wl_fs_settle(void);
#endif
