/* nh.h -- NVHost: a from-scratch host for a real Windows display driver.
 *
 * NVHost loads NVIDIA's own 32-bit kernel driver (nvlddmkm.sys) into
 * PicoOS and gives it what it asks for: an "NT kernel" (ntoskrnl / HAL
 * functions), a "DirectX graphics kernel" (the dxgkrnl side of WDDM) and
 * the PCI device.  Every one of those pieces is written here, from
 * scratch, from the published interface descriptions -- no Windows or
 * Linux code or files are part of PicoOS.  The driver itself is the one
 * thing that is NVIDIA's: the user downloads it, just like a program.
 *
 * The same sources build two ways:
 *   - nvhost.pico: a PicoOS Store app (ring 0, flat memory, no paging)
 *   - a Linux test harness (tools/nvhost/), where the GPU is simulated,
 *     so DriverEntry and the start-up sequence can be exercised without
 *     a GTX 1080 attached.
 * Platform specifics live behind the plat_* functions below.
 */
#ifndef NH_H
#define NH_H

typedef unsigned char      u8;
typedef unsigned short     u16;
typedef unsigned int       u32;
typedef unsigned long long u64;
typedef signed char        s8;
typedef short              s16;
typedef int                s32;
typedef long long          s64;
typedef unsigned short     wchar;
#ifndef NULL
#define NULL ((void *)0)
#endif

#define NTAPI    __attribute__((stdcall))
#define FASTCALL __attribute__((fastcall))
#define CDECL    __attribute__((cdecl))

/* ---- platform ---------------------------------------------------------- */
void *plat_alloc(u32 n);                    /* 16-byte aligned, not zeroed  */
void  plat_free(void *p);
void  plat_out(const char *line);           /* one finished log line        */
u32   plat_ms(void);
void  plat_relax(void);                     /* let the rest of the OS run   */
int   plat_file_size(const char *name, u32 *size);
int   plat_read_at(const char *name, u32 off, void *buf, u32 len);
int   plat_save(const char *name, const void *buf, u32 len);
u32   plat_pci_read(int bus, int dev, int fn, int off);         /* dword */
void  plat_pci_write(int bus, int dev, int fn, int off, u32 v);
u32   plat_port_in(u16 port, int size);
void  plat_port_out(u16 port, u32 v, int size);
void *plat_map_phys(u64 phys, u32 len);     /* NULL when not reachable      */
u64   plat_virt_to_phys(const void *va);
u32   plat_ram_top(void);                   /* highest RAM address + 1      */
int   plat_set_fs(void *base);              /* 0 = failed                   */
int   plat_net_range(const char *url, u32 start, void *buf, u32 cap,
                     u32 *got, u32 *total, char *status, int smax);

/* ---- small library ------------------------------------------------------ */
void  nh_memset(void *d, int c, u32 n);
void  nh_memcpy(void *d, const void *s, u32 n);
void  nh_memmove(void *d, const void *s, u32 n);
int   nh_memcmp(const void *a, const void *b, u32 n);
u32   nh_strlen(const char *s);
int   nh_strcmp(const char *a, const char *b);
int   nh_stricmp(const char *a, const char *b);
int   nh_strnicmp(const char *a, const char *b, u32 n);
void  nh_strcpy0(char *d, const char *s, u32 cap);
u32   nh_wcslen(const wchar *s);
void  nh_w2a(char *d, const wchar *s, u32 nchars, u32 cap);  /* lossy */
int   nh_vsnprintf(char *buf, u32 cap, const char *fmt, __builtin_va_list ap);
int   nh_snprintf(char *buf, u32 cap, const char *fmt, ...);
void  nh_log(const char *fmt, ...);
void *nh_zalloc(u32 n);
u64   nh_div64(u64 n, u32 d);               /* no libgcc: our own division */
void *nh_alloc_aligned(u32 n, u32 align);   /* zeroed; free with nh_free_aligned */
void  nh_free_aligned(void *p);

/* the log is also kept in memory for the on-screen view and the file */
extern char *nh_logbuf;
extern u32   nh_loglen, nh_logcap;
extern int   nh_verbose;

/* ---- abort: an unimplemented or fatal path jumps back to the host ------ */
typedef struct { u32 ebx, esi, edi, ebp, esp, eip; } nh_jmp_t;
int  nh_setjmp(nh_jmp_t *j);
void nh_longjmp(nh_jmp_t *j, int v) __attribute__((noreturn));
void nh_abort(const char *why) __attribute__((noreturn));
extern nh_jmp_t *nh_abort_point;
extern char nh_abort_reason[160];

/* ---- extraction (nh_lzma.c, nh_7z.c) ------------------------------------ */
typedef int (*nh_src_fn)(void *ctx, u32 off, void *buf, u32 len);  /* bytes or <0 */
int nh_szdd_size(const u8 *d, u32 n);
int nh_szdd_unpack(const u8 *d, u32 n, u8 *out, u32 cap);
int nh_lzma_raw(const u8 *props5, const u8 *in, u32 inlen, u8 *out, u32 outlen);
int nh_7z_extract(nh_src_fn src, void *ctx, u32 total, const char *want,
                  u8 **out, u32 *outlen, char *err, int emax);
u32 nh_crc32(const void *p, u32 n);
int nh_load_driver(const char *file, u8 **out, u32 *outlen, char *err, int emax);

/* ---- PE loader (nh_pe.c) ------------------------------------------------- */
typedef struct {
    u8  *base;
    u32  size;
    u32  entry;            /* absolute address of DriverEntry (GsDriverEntry) */
    u32  imports, resolved, missing;
    u32  timestamp;
    char name[32];
} nh_image_t;
int  nh_pe_load(const u8 *file, u32 len, nh_image_t *img, char *err, int emax);
void *nh_pe_export(nh_image_t *img, const char *name);

/* ---- NT side (nh_nt.c) ---------------------------------------------------- */
void *nh_nt_lookup(const char *module, const char *name, int *is_stub);
void  nh_nt_init(void);
void  nh_nt_pump(void);                     /* timers, DPCs, work items      */
int   nh_nt_missing_count(void);
const char *nh_nt_missing(int i);
u32   nh_nt_calls(void);
extern u32 nh_irql;

/* registry (in memory, persisted as text) */
void nh_reg_set_dword(const char *path, const char *value, u32 v);
void nh_reg_set_sz(const char *path, const char *value, const char *s);
void nh_reg_set_bin(const char *path, const char *value, const void *d, u32 n);

/* ---- dxgkrnl side (nh_dxgk.c) -------------------------------------------- */
typedef struct {
    int  bus, dev, fn;
    u16  vendor, device, subven, subdev;
    u8   rev, irq;
    u32  bar[6];
    u64  bar_addr[6];
    u32  bar_len[6];
    int  bar_io[6], bar_64[6];
    int  present;
    int  simulated;
} nh_gpu_t;
extern nh_gpu_t nh_gpu;
int  nh_gpu_find(void);
void *nh_dxgk_device_object(void);          /* \Device\DxgKrnl              */
int  nh_dxgk_ioctl(u32 code, void *in, u32 inlen, void *out, u32 outlen, u32 *info);
int  nh_run(const u8 *drv, u32 len);          /* the whole bring-up sequence */
extern int nh_stage;                          /* furthest stage reached      */
extern const char *nh_stage_names[];

/* NTSTATUS */
#define STATUS_SUCCESS                 0x00000000u
#define STATUS_PENDING                 0x00000103u
#define STATUS_TIMEOUT                 0x00000102u
#define STATUS_BUFFER_OVERFLOW         0x80000005u
#define STATUS_NO_MORE_ENTRIES         0x8000001Au
#define STATUS_UNSUCCESSFUL            0xC0000001u
#define STATUS_NOT_IMPLEMENTED         0xC0000002u
#define STATUS_INVALID_PARAMETER       0xC000000Du
#define STATUS_NO_MEMORY               0xC0000017u
#define STATUS_BUFFER_TOO_SMALL        0xC0000023u
#define STATUS_OBJECT_NAME_NOT_FOUND   0xC0000034u
#define STATUS_INSUFFICIENT_RESOURCES  0xC000009Au
#define STATUS_NOT_SUPPORTED           0xC00000BBu
#define STATUS_DEVICE_DOES_NOT_EXIST   0xC00000C0u
#define STATUS_NOT_FOUND               0xC0000225u

#endif
