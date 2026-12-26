/* nh_nt.h -- internals shared by NVHost's NT-kernel pieces.
 * Layouts are the documented 32-bit (x86) ones the driver was built with. */
#ifndef NH_NT_H
#define NH_NT_H
#include "nh.h"

typedef u32 NTSTATUS;
typedef struct { u16 Length, MaximumLength; wchar *Buffer; } UNICODE_STRING;
typedef struct { u16 Length, MaximumLength; char *Buffer; } ANSI_STRING;
typedef struct LIST_ENTRY { struct LIST_ENTRY *Flink, *Blink; } LIST_ENTRY;
typedef struct { u32 Length; void *RootDirectory; UNICODE_STRING *ObjectName; u32 Attributes; void *Sd, *Qos; } OBJECT_ATTRIBUTES;
typedef struct { u32 Status; u32 Information; } IO_STATUS_BLOCK;

/* dispatcher header: Type, -, Size, -, SignalState, WaitListHead */
typedef struct { u8 Type, Abs, Size, Inserted; s32 SignalState; LIST_ENTRY Wait; } DISP_HDR;
#define DO_NOTIFY_EVENT 0
#define DO_SYNC_EVENT   1
#define DO_MUTANT       2
#define DO_PROCESS      3
#define DO_SEMAPHORE    5
#define DO_THREAD       6
#define DO_NOTIFY_TIMER 8
#define DO_SYNC_TIMER   9

/* objects NVHost creates itself carry this tag after the NT-visible part */
#define NH_OBJ_MAGIC 0x4A424F4Eu   /* "NOBJ" */

/* DRIVER_OBJECT (x86) */
#define DRVOBJ_SIZE        0xA8
#define DRVOBJ_DEVICE      0x04
#define DRVOBJ_START       0x0C
#define DRVOBJ_DSIZE       0x10
#define DRVOBJ_EXTENSION   0x18
#define DRVOBJ_NAME        0x1C
#define DRVOBJ_UNLOAD      0x34
#define DRVOBJ_MAJOR       0x38
/* DEVICE_OBJECT (x86) */
#define DEVOBJ_SIZE        0xB8
#define DEVOBJ_DRIVER      0x08
#define DEVOBJ_NEXT        0x0C
#define DEVOBJ_ATTACHED    0x10
#define DEVOBJ_FLAGS       0x1C
#define DEVOBJ_EXTENSION   0x28
#define DEVOBJ_TYPE        0x2C
#define DEVOBJ_STACKSIZE   0x30

/* IRP (x86) */
#define IRP_SIZE           0x70
#define IRP_MDL            0x04
#define IRP_FLAGS          0x08
#define IRP_SYSBUF         0x0C
#define IRP_IOSTATUS       0x18
#define IRP_PENDING        0x21
#define IRP_STACKCOUNT     0x22
#define IRP_CURLOC         0x23
#define IRP_USERIOSB       0x28
#define IRP_USEREVENT      0x2C
#define IRP_USERBUF        0x3C
#define IRP_THREAD         0x50
#define IRP_CURSTACK       0x60
#define IOSL_SIZE          0x24

#define FIELD(p, off, T) (*(T *)((u8 *)(p) + (off)))

/* ---- nh_nt.c ---- */
extern u8 *nh_kpcr;
void  nt_progress(void);
u64   nt_interrupt_time(void);         /* 100 ns units since start        */
u64   nt_system_time(void);
int   nt_is_signaled(void *obj, int consume);
NTSTATUS nt_wait(int n, void **objs, int wait_all, s64 *timeout100ns);
void  nt_signal(void *obj, s32 state);
void  nt_queue_dpc(void *dpc, void *a1, void *a2);
void  nt_yield(void);
void *nt_spawn_thread(void (NTAPI *fn)(void *), void *ctx, const char *why);
void *nt_current_thread(void);
void *nt_fake_process(void);
void  nt_track(const char *fn);         /* call statistics / trace         */
extern int nt_trace;

/* handles */
enum { H_FREE, H_KEY, H_FILE, H_SECTION, H_THREAD, H_EVENT, H_PROCESS, H_TOKEN, H_LINK, H_DEVICE };
u32   h_new(int type, void *p);
void *h_get(u32 h, int type);
int   h_type(u32 h);
void  h_close(u32 h);

/* pool */
void *nt_pool_alloc(u32 n, u32 tag);
void  nt_pool_free(void *p);

/* names */
void  us_to_a(const UNICODE_STRING *u, char *out, u32 cap);
void  oa_path(const OBJECT_ATTRIBUTES *oa, char *out, u32 cap);
int   us_set_a(UNICODE_STRING *u, const char *s);   /* allocates */

/* registry */
void *reg_open(const char *path, int create);
const char *reg_path(void *key);
int   reg_get(void *key, const char *name, u32 *type, const u8 **data, u32 *len);
int   reg_put(void *key, const char *name, u32 type, const void *data, u32 len);
int   reg_del(void *key, const char *name);
void  reg_rel_path(u32 relative_to, const wchar *path, char *out, u32 cap);
void  reg_dump(void);

/* io */
void *io_create_device(void *drvobj, u32 extsize, const char *name, u32 type);
void *io_find_device(const char *name);
extern void *nh_drvobj;
extern void *nh_pdo;

void *nt_find_export(const char *name);
void  nt_set_poll_hook(void (*fn)(void));
void  nt_thread_exit(void);
void  nt_rtl_init(void);
/* the generic import stubs */
void *nt_make_stub(const char *module, const char *name);

#endif
