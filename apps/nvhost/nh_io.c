/* nh_io.c -- I/O manager, object manager, memory manager, power manager
 * and HAL functions: device objects, IRPs, MDLs, physical memory, PCI
 * configuration space, port and register access. */
#include "nh_nt.h"

typedef struct { const char *mod, *name; void *fn; } nt_export_t;
#define EXP(m, f) { m, #f, (void *)f }
#define EXPD(m, n, v) { m, n, (void *)(v) }

void *nh_drvobj, *nh_pdo;

/* ---- device objects ------------------------------------------------------ */
#define DEVMAX 32
static struct { void *dev; char name[64]; int internal; } devs[DEVMAX];

void *io_create_device(void *drv, u32 ext, const char *name, u32 type)
{
    int slot = -1;
    for (int i = 0; i < DEVMAX; i++) if (!devs[i].dev) { slot = i; break; }
    if (slot < 0) return NULL;
    u8 *d = nh_alloc_aligned(DEVOBJ_SIZE + ext + 64, 16);
    if (!d) return NULL;
    FIELD(d, 0, u16) = 3; FIELD(d, 2, u16) = (u16)(DEVOBJ_SIZE + ext);
    FIELD(d, 4, u32) = 1;
    FIELD(d, DEVOBJ_DRIVER, void *) = drv;
    FIELD(d, DEVOBJ_EXTENSION, void *) = ext ? d + DEVOBJ_SIZE : NULL;
    FIELD(d, DEVOBJ_TYPE, u32) = type;
    FIELD(d, DEVOBJ_STACKSIZE, u8) = 1;
    FIELD(d, DEVOBJ_FLAGS, u32) = 0x80;     /* DO_DEVICE_INITIALIZING */
    if (drv) {
        FIELD(d, DEVOBJ_NEXT, void *) = FIELD(drv, DRVOBJ_DEVICE, void *);
        FIELD(drv, DRVOBJ_DEVICE, void *) = d;
    }
    devs[slot].dev = d;
    devs[slot].internal = drv == NULL || drv != nh_drvobj;
    nh_strcpy0(devs[slot].name, name ? name : "", sizeof devs[slot].name);
    return d;
}
void *io_find_device(const char *name)
{
    for (int i = 0; i < DEVMAX; i++) if (devs[i].dev && devs[i].name[0] && !nh_stricmp(devs[i].name, name)) return devs[i].dev;
    return NULL;
}
static int io_internal(void *dev)
{
    for (int i = 0; i < DEVMAX; i++) if (devs[i].dev == dev) return devs[i].internal;
    return 1;
}

static NTSTATUS NTAPI IoCreateDevice(void *drv, u32 ext, UNICODE_STRING *name, u32 type, u32 ch, u32 excl, void **out)
{
    (void)ch; (void)excl;
    char n[64]; us_to_a(name, n, sizeof n);
    void *d = io_create_device(drv, ext, n, type);
    nh_log("  IoCreateDevice(%s, ext %u) -> %p", n[0] ? n : "unnamed", ext, d);
    if (!d) return STATUS_INSUFFICIENT_RESOURCES;
    *out = d;
    return 0;
}
static void NTAPI IoDeleteDevice(void *d)
{
    for (int i = 0; i < DEVMAX; i++) if (devs[i].dev == d) devs[i].dev = NULL;
}
static NTSTATUS NTAPI IoCreateSymbolicLink(UNICODE_STRING *a, UNICODE_STRING *b) { char x[96], y[96]; us_to_a(a, x, sizeof x); us_to_a(b, y, sizeof y); nh_log("  symbolic link %s -> %s", x, y); return 0; }
static NTSTATUS NTAPI IoDeleteSymbolicLink(UNICODE_STRING *a) { (void)a; return 0; }
static void *NTAPI IoAttachDeviceToDeviceStack(u8 *src, u8 *target)
{
    u8 *top = target;
    while (FIELD(top, DEVOBJ_ATTACHED, u8 *)) top = FIELD(top, DEVOBJ_ATTACHED, u8 *);
    FIELD(top, DEVOBJ_ATTACHED, u8 *) = src;
    FIELD(src, DEVOBJ_STACKSIZE, u8) = (u8)(FIELD(top, DEVOBJ_STACKSIZE, u8) + 1);
    return top;
}
static void NTAPI IoDetachDevice(u8 *target) { FIELD(target, DEVOBJ_ATTACHED, u8 *) = NULL; }
static void *NTAPI IoGetAttachedDeviceReference(u8 *d) { while (FIELD(d, DEVOBJ_ATTACHED, u8 *)) d = FIELD(d, DEVOBJ_ATTACHED, u8 *); return d; }
static void *NTAPI IoGetDeviceAttachmentBaseRef(u8 *d) { return d; }
static NTSTATUS NTAPI IoEnumerateDeviceObjectList(u8 *drv, void **arr, u32 size, u32 *actual)
{
    u32 n = 0;
    for (u8 *d = FIELD(drv, DRVOBJ_DEVICE, u8 *); d; d = FIELD(d, DEVOBJ_NEXT, u8 *)) { if ((n + 1) * 4 <= size) arr[n] = d; n++; }
    *actual = n;
    return n * 4 > size ? STATUS_BUFFER_TOO_SMALL : 0;
}
static u8 file_object[0x80];
static NTSTATUS NTAPI IoGetDeviceObjectPointer(UNICODE_STRING *name, u32 acc, void **file, void **dev)
{
    (void)acc;
    char n[96]; us_to_a(name, n, sizeof n);
    void *d = !nh_stricmp(n, "\\Device\\DxgKrnl") ? nh_dxgk_device_object() : io_find_device(n);
    static u32 misses;
    if (d || ++misses <= 4) nh_log("  IoGetDeviceObjectPointer(%s) -> %s", n, d ? "found" : "not found");
    else if (misses == 5) nh_log("  (further device-name lookups that find nothing are not logged)");
    if (!d) return STATUS_OBJECT_NAME_NOT_FOUND;
    FIELD(file_object, 0, u16) = 5; FIELD(file_object, 4, void *) = d;
    *file = file_object; *dev = d;
    return 0;
}

/* ---- IRPs ------------------------------------------------------------------ */
static u8 *irp_alloc(int nstack)
{
    u8 *irp = nh_alloc_aligned(IRP_SIZE + nstack * IOSL_SIZE, 16);
    if (!irp) return NULL;
    FIELD(irp, 0, u16) = 6; FIELD(irp, 2, u16) = (u16)(IRP_SIZE + nstack * IOSL_SIZE);
    FIELD(irp, IRP_STACKCOUNT, u8) = (u8)nstack;
    FIELD(irp, IRP_CURLOC, u8) = (u8)(nstack + 1);
    FIELD(irp, IRP_CURSTACK, u8 *) = irp + IRP_SIZE + nstack * IOSL_SIZE;
    FIELD(irp, IRP_THREAD, void *) = nt_current_thread();
    FIELD(irp, 0x10, void *) = irp + 0x10; FIELD(irp, 0x14, void *) = irp + 0x10;
    return irp;
}
static u8 *next_sl(u8 *irp) { return FIELD(irp, IRP_CURSTACK, u8 *) - IOSL_SIZE; }

static void *NTAPI IoBuildDeviceIoControlRequest(u32 code, void *dev, void *in, u32 inl, void *out, u32 outl, u32 internal, void *ev, IO_STATUS_BLOCK *iosb)
{
    u8 *irp = irp_alloc(8);
    if (!irp) return NULL;
    u8 *sl = next_sl(irp);
    sl[0] = (internal & 0xFF) ? 0x0F : 0x0E;
    FIELD(sl, 4, u32) = outl; FIELD(sl, 8, u32) = inl; FIELD(sl, 0xC, u32) = code; FIELD(sl, 0x10, void *) = in;
    FIELD(sl, 0x14, void *) = dev;
    u32 method = code & 3;
    if (method == 0 || method == 1 || method == 2) {
        u32 n = inl > outl ? inl : outl;
        if (n) {
            u8 *b = nt_pool_alloc(n, 0x46667542u);
            if (b && in && inl) nh_memcpy(b, in, inl);
            FIELD(irp, IRP_SYSBUF, void *) = b;
            FIELD(irp, IRP_FLAGS, u32) |= 0x30;   /* buffered I/O, dealloc */
        }
    }
    FIELD(irp, IRP_USERBUF, void *) = out;
    FIELD(irp, IRP_USERIOSB, void *) = iosb;
    FIELD(irp, IRP_USEREVENT, void *) = ev;
    return irp;
}
static void *NTAPI IoBuildSynchronousFsdRequest(u32 major, void *dev, void *buf, u32 len, s64 *off, void *ev, IO_STATUS_BLOCK *iosb)
{
    u8 *irp = irp_alloc(8);
    if (!irp) return NULL;
    u8 *sl = next_sl(irp);
    sl[0] = (u8)major;
    FIELD(sl, 4, u32) = len; if (off) FIELD(sl, 0xC, s64) = *off;
    FIELD(sl, 0x14, void *) = dev;
    FIELD(irp, IRP_USERBUF, void *) = buf;
    FIELD(irp, IRP_USERIOSB, void *) = iosb;
    FIELD(irp, IRP_USEREVENT, void *) = ev;
    return irp;
}

static void FASTCALL IofCompleteRequest(u8 *irp, u32 boost);

/* ---- PCI bus interfaces a function driver may ask its PDO for ------------ */
static void NTAPI if_ref(void *c) { (void)c; }
static u32 cfg_rw(int write, u32 bus, u32 slot, u8 *buf, u32 off, u32 len);
static u32 NTAPI bus_get_data(void *c, u32 type, u8 *buf, u32 off, u32 len)
{ (void)c; if (type != 4 && type != 0) return 0; return cfg_rw(0, (u32)nh_gpu.bus, (u32)(nh_gpu.dev | (nh_gpu.fn << 5)), buf, off, len); }
static u32 NTAPI bus_set_data(void *c, u32 type, u8 *buf, u32 off, u32 len)
{ (void)c; if (type != 4 && type != 0) return 0; return cfg_rw(1, (u32)nh_gpu.bus, (u32)(nh_gpu.dev | (nh_gpu.fn << 5)), buf, off, len); }
static u32 NTAPI bus_translate(void *c, u64 a, u32 len, u32 *space, u64 *out) { (void)c; (void)len; (void)space; *out = a; return 1; }
static void *NTAPI bus_get_dma(void *c, void *desc, u32 *n) { (void)c; (void)desc; if (n) *n = 0; nh_log("  GetDmaAdapter: no DMA adapter objects (the GPU masters the bus itself)"); return NULL; }
static NTSTATUS pnp_query_interface(const u8 *guid, u16 size, u16 ver, u8 *iface)
{
    u32 g0 = guid ? FIELD(guid, 0, u32) : 0;
    nh_log("  PnP query interface {%08x-%04x-%04x-...} size %u version %u", g0, guid ? FIELD(guid, 4, u16) : 0, guid ? FIELD(guid, 6, u16) : 0, size, ver);
    if (g0 == 0x496B8280u && size >= 0x20) {          /* GUID_BUS_INTERFACE_STANDARD */
        FIELD(iface, 0, u16) = 0x20; FIELD(iface, 2, u16) = 1; FIELD(iface, 4, void *) = &nh_gpu;
        FIELD(iface, 8, void *) = (void *)if_ref; FIELD(iface, 0xC, void *) = (void *)if_ref;
        FIELD(iface, 0x10, void *) = (void *)bus_translate; FIELD(iface, 0x14, void *) = (void *)bus_get_dma;
        FIELD(iface, 0x18, void *) = (void *)bus_set_data; FIELD(iface, 0x1C, void *) = (void *)bus_get_data;
        return 0;
    }
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS internal_dispatch(u8 *dev, u8 *irp)
{
    u8 *sl = FIELD(irp, IRP_CURSTACK, u8 *);
    u32 major = sl[0], minor = sl[1];
    NTSTATUS st = STATUS_NOT_SUPPORTED; u32 info = 0;
    if (dev == nh_dxgk_device_object() && (major == 0x0E || major == 0x0F)) {
        u32 code = FIELD(sl, 0xC, u32), method = code & 3;
        void *out = method == 3 ? FIELD(irp, IRP_USERBUF, void *) : FIELD(irp, IRP_SYSBUF, void *);
        void *in = method == 3 ? FIELD(sl, 0x10, void *) : FIELD(irp, IRP_SYSBUF, void *);
        st = (NTSTATUS)nh_dxgk_ioctl(code, in, FIELD(sl, 8, u32), out, FIELD(sl, 4, u32), &info);
    } else if (major == 0x1B && minor == 8) {  /* IRP_MN_QUERY_INTERFACE */
        st = pnp_query_interface(FIELD(sl, 4, u8 *), FIELD(sl, 8, u16), FIELD(sl, 0xA, u16), FIELD(sl, 0xC, u8 *));
    } else if (major == 0x1B) {              /* IRP_MJ_PNP to the PCI device */
        nh_log("  PnP request %u to %s left to the caller", minor, dev == nh_pdo ? "the GPU" : "a device");
        st = FIELD(irp, IRP_IOSTATUS, u32);    /* PnP convention: untouched */
        if (!st) st = STATUS_NOT_SUPPORTED;
    } else if (major == 0x16) {              /* IRP_MJ_POWER */
        st = 0;
    } else {
        nh_log("  request major %u minor %u to an NVHost device: not supported", major, minor);
    }
    FIELD(irp, IRP_IOSTATUS, u32) = st;
    FIELD(irp, IRP_IOSTATUS + 4, u32) = info;
    IofCompleteRequest(irp, 0);
    return st;
}

static NTSTATUS FASTCALL IofCallDriver(u8 *dev, u8 *irp)
{
    FIELD(irp, IRP_CURLOC, u8)--;
    FIELD(irp, IRP_CURSTACK, u8 *) -= IOSL_SIZE;
    u8 *sl = FIELD(irp, IRP_CURSTACK, u8 *);
    FIELD(sl, 0x14, void *) = dev;
    if ((s8)FIELD(irp, IRP_CURLOC, u8) <= 0) nh_abort("IRP ran out of stack locations");
    if (io_internal(dev)) return internal_dispatch(dev, irp);
    u8 *drv = FIELD(dev, DEVOBJ_DRIVER, u8 *);
    NTSTATUS (NTAPI *fn)(void *, void *) = FIELD(drv, DRVOBJ_MAJOR + 4 * sl[0], void *);
    if (!fn) { FIELD(irp, IRP_IOSTATUS, u32) = STATUS_NOT_SUPPORTED; IofCompleteRequest(irp, 0); return STATUS_NOT_SUPPORTED; }
    return fn(dev, irp);
}

static void FASTCALL IofCompleteRequest(u8 *irp, u32 boost)
{
    (void)boost;
    u32 n = FIELD(irp, IRP_STACKCOUNT, u8);
    for (;;) {
        u8 loc = FIELD(irp, IRP_CURLOC, u8);
        if (loc > n) break;
        u8 *sl = FIELD(irp, IRP_CURSTACK, u8 *);
        u8 ctrl = sl[3];
        void *routine = FIELD(sl, 0x1C, void *), *ctx = FIELD(sl, 0x20, void *);
        FIELD(irp, IRP_PENDING, u8) = ctrl & 1;
        FIELD(irp, IRP_CURLOC, u8) = (u8)(loc + 1);
        FIELD(irp, IRP_CURSTACK, u8 *) = sl + IOSL_SIZE;
        NTSTATUS st = FIELD(irp, IRP_IOSTATUS, u32);
        int ok = !(st & 0x80000000u);
        if (routine && ((ok && (ctrl & 0x40)) || (!ok && (ctrl & 0x80)))) {
            void *updev = loc + 1 <= n ? FIELD(sl + IOSL_SIZE, 0x14, void *) : NULL;
            NTSTATUS (NTAPI *fn)(void *, void *, void *) = routine;
            if (fn(updev, irp, ctx) == 0xC0000016u) return;   /* MORE_PROCESSING_REQUIRED */
        }
    }
    if ((FIELD(irp, IRP_FLAGS, u32) & 0x10) && FIELD(irp, IRP_SYSBUF, void *)) {
        u32 info = FIELD(irp, IRP_IOSTATUS + 4, u32);
        if (FIELD(irp, IRP_USERBUF, void *) && info) nh_memcpy(FIELD(irp, IRP_USERBUF, void *), FIELD(irp, IRP_SYSBUF, void *), info);
    }
    IO_STATUS_BLOCK *u = FIELD(irp, IRP_USERIOSB, IO_STATUS_BLOCK *);
    if (u) { u->Status = FIELD(irp, IRP_IOSTATUS, u32); u->Information = FIELD(irp, IRP_IOSTATUS + 4, u32); }
    void *ev = FIELD(irp, IRP_USEREVENT, void *);
    if (ev) nt_signal(ev, 1);
}
static u32 NTAPI IoForwardIrpSynchronously(u8 *dev, u8 *irp)
{
    u8 *cur = FIELD(irp, IRP_CURSTACK, u8 *), *nx = cur - IOSL_SIZE;
    nh_memcpy(nx, cur, 0x1C); nx[3] = 0;
    IofCallDriver(dev, irp);
    return 1;
}

/* ---- remove locks, work items, error log ---------------------------------- */
static void NTAPI IoInitializeRemoveLockEx(void *l, u32 tag, u32 min, u32 hw, u32 sz) { (void)tag; (void)min; (void)hw; nh_memset(l, 0, sz < 0x100 ? sz : 0x100); }
static NTSTATUS NTAPI IoAcquireRemoveLockEx(void *l, void *tag, const char *f, u32 line, u32 sz) { (void)l; (void)tag; (void)f; (void)line; (void)sz; return 0; }
static void NTAPI IoReleaseRemoveLockEx(void *l, void *tag, u32 sz) { (void)l; (void)tag; (void)sz; }
static void NTAPI IoReleaseRemoveLockAndWaitEx(void *l, void *tag, u32 sz) { (void)l; (void)tag; (void)sz; }

typedef struct { u32 magic; void *routine; void *ctx; void *obj; int ex; } workitem_t;
static u32 NTAPI IoSizeofWorkItem(void) { return 0x40; }
static void NTAPI IoInitializeWorkItem(void *obj, workitem_t *w) { nh_memset(w, 0, sizeof *w); w->magic = 0x4B524F57u; w->obj = obj; }
static void NTAPI IoUninitializeWorkItem(workitem_t *w) { (void)w; }
static void *NTAPI IoAllocateWorkItem(void *dev) { workitem_t *w = nh_zalloc(0x40); if (w) IoInitializeWorkItem(dev, w); return w; }
static void NTAPI IoFreeWorkItem(workitem_t *w) { (void)w; /* may still be queued: kept */ }
static void NTAPI wi_run(void *p)
{
    workitem_t *w = p;
    if (w->ex) { void (NTAPI *fn)(void *, void *, void *) = w->routine; fn(w->obj, w->ctx, w); }
    else { void (NTAPI *fn)(void *, void *) = w->routine; fn(w->obj, w->ctx); }
}
static void NTAPI IoQueueWorkItem(workitem_t *w, void *fn, u32 q, void *ctx) { (void)q; w->routine = fn; w->ctx = ctx; w->ex = 0; nt_spawn_thread(wi_run, w, "work item"); }
static void NTAPI IoQueueWorkItemEx(workitem_t *w, void *fn, u32 q, void *ctx) { (void)q; w->routine = fn; w->ctx = ctx; w->ex = 1; nt_spawn_thread(wi_run, w, "work item"); }
static void *NTAPI IoAllocateErrorLogEntry(void *obj, u32 size) { (void)obj; return nt_pool_alloc((size & 0xFF) + 64, 0x4C727245u); }
static void NTAPI IoWriteErrorLogEntry(u8 *e) { nh_log("  driver error log: code 0x%x, status 0x%x", FIELD(e, 0xC, u32), FIELD(e, 0x14, u32)); }

/* ---- interrupts: polled -------------------------------------------------- */
static struct { void *isr, *ctx; } line_isr[4];
static u8 int_objects[4][64];
static NTSTATUS NTAPI IoConnectInterruptEx(u8 *p)
{
    u32 ver = FIELD(p, 0, u32);
    nh_log("  IoConnectInterruptEx(version %u): interrupts are polled by NVHost", ver);
    for (int i = 0; i < 4; i++) if (!line_isr[i].isr) {
        if (ver == 2) { line_isr[i].isr = FIELD(p, 0xC, void *); line_isr[i].ctx = FIELD(p, 0x10, void *); FIELD(p, 8, void *) = int_objects[i]; }
        else if (ver == 1) { FIELD(p, 8, void *) = int_objects[i]; line_isr[i].isr = FIELD(p, 0xC, void *); line_isr[i].ctx = FIELD(p, 0x10, void *); }
        else { FIELD(p, 8, void *) = int_objects[i]; line_isr[i].isr = FIELD(p, 0xC, void *); line_isr[i].ctx = FIELD(p, 0x10, void *); }
        FIELD(p, 0, u32) = ver;
        return 0;
    }
    return STATUS_INSUFFICIENT_RESOURCES;
}
static void NTAPI IoDisconnectInterruptEx(void *p) { (void)p; }

/* ---- PnP / power ---------------------------------------------------------- */
static NTSTATUS NTAPI IoRegisterPlugPlayNotification(u32 cat, u32 fl, void *data, void *drv, void *cb, void *ctx, void **entry)
{ (void)fl; (void)data; (void)drv; (void)cb; (void)ctx; static u32 dummy; nh_log("  PnP notification registered (category %u)", cat); *entry = &dummy; return 0; }
static NTSTATUS NTAPI IoUnregisterPlugPlayNotification(void *e) { (void)e; return 0; }
static void NTAPI IoRequestDeviceEject(void *d) { (void)d; nh_log("  driver asked to eject the device"); }
static u32 NTAPI IoIsWdmVersionAvailable(u32 maj, u32 min) { (void)maj; (void)min; return 1; }
static NTSTATUS NTAPI IoGetDeviceInterfaces(void *guid, void *pdo, u32 fl, wchar **list)
{ (void)guid; (void)pdo; (void)fl; wchar *l = nt_pool_alloc(4, 0x66746E49u); if (!l) return STATUS_NO_MEMORY; l[0] = l[1] = 0; *list = l; return 0; }
static NTSTATUS NTAPI IoQueryFullDriverPath(void *drv, UNICODE_STRING *p)
{ (void)drv; return us_set_a(p, "\\SystemRoot\\System32\\DriverStore\\FileRepository\\nv_dispi.inf_x86_9b2c4a2e1d3d5f60\\nvlddmkm.sys") ? 0 : STATUS_NO_MEMORY; }

static NTSTATUS put_wstr(const char *s, int multi, u32 len, void *buf, u32 *res)
{
    u32 n = nh_strlen(s), need = (n + 1 + (multi ? 1 : 0)) * 2;
    if (res) *res = need;
    if (len < need) return STATUS_BUFFER_TOO_SMALL;
    wchar *w = buf;
    for (u32 i = 0; i < n; i++) w[i] = s[i] == '|' && multi ? 0 : (u8)s[i];
    w[n] = 0; if (multi) w[n + 1] = 0;
    return 0;
}
static NTSTATUS NTAPI IoGetDeviceProperty(void *dev, u32 prop, u32 len, void *buf, u32 *res)
{
    (void)dev;
    char s[200];
    nh_gpu_t *g = &nh_gpu;
    switch (prop) {
    case 0: case 9: return put_wstr("NVIDIA GeForce GTX 1080", 0, len, buf, res);
    case 1: nh_snprintf(s, sizeof s, "PCI\\VEN_%04X&DEV_%04X&SUBSYS_%04X%04X&REV_%02X|PCI\\VEN_%04X&DEV_%04X&SUBSYS_%04X%04X",
                        g->vendor, g->device, g->subdev, g->subven, g->rev, g->vendor, g->device, g->subdev, g->subven);
            return put_wstr(s, 1, len, buf, res);
    case 2: nh_snprintf(s, sizeof s, "PCI\\VEN_%04X&DEV_%04X&REV_%02X|PCI\\VEN_%04X&DEV_%04X|PCI\\VEN_%04X&CC_030000|PCI\\CC_0300", g->vendor, g->device, g->rev, g->vendor, g->device, g->vendor);
            return put_wstr(s, 1, len, buf, res);
    case 5: return put_wstr("Display", 0, len, buf, res);
    case 6: return put_wstr("{4d36e968-e325-11ce-bfc1-08002be10318}", 0, len, buf, res);
    case 7: return put_wstr("{4d36e968-e325-11ce-bfc1-08002be10318}\\0000", 0, len, buf, res);
    case 8: return put_wstr("NVIDIA", 0, len, buf, res);
    case 10: nh_snprintf(s, sizeof s, "PCI bus %d, device %d, function %d", g->bus, g->dev, g->fn); return put_wstr(s, 0, len, buf, res);
    case 11: return put_wstr("\\Device\\NTPNP_PCI0010", 0, len, buf, res);
    case 15: return put_wstr("PCI", 0, len, buf, res);
    case 12: {   /* GUID_BUS_TYPE_PCI */
        static const u8 pci_guid[16] = { 0xb0, 0xdf, 0xeb, 0xc8, 0x10, 0xb5, 0xd0, 0x11, 0x80, 0xe5, 0x00, 0xa0, 0xc9, 0x25, 0x42, 0xe3 };
        if (res) *res = 16; if (len < 16) return STATUS_BUFFER_TOO_SMALL; nh_memcpy(buf, pci_guid, 16); return 0; }
    case 13: case 14: case 16: case 17: case 18: case 19: {
        u32 v = prop == 13 ? 5 : prop == 14 ? (u32)g->bus : prop == 16 ? (u32)((g->dev << 16) | g->fn) : prop == 17 ? (u32)g->dev : prop == 18 ? 0 : 1;
        if (res) *res = 4; if (len < 4) return STATUS_BUFFER_TOO_SMALL; *(u32 *)buf = v; return 0; }
    }
    nh_log("  IoGetDeviceProperty(%u) not provided", prop);
    if (res) *res = 0;
    return STATUS_OBJECT_NAME_NOT_FOUND;
}
static NTSTATUS NTAPI IoOpenDeviceRegistryKey(void *dev, u32 type, u32 acc, u32 *h)
{
    (void)dev; (void)acc;
    char p[200];
    if (type & 2) nh_snprintf(p, sizeof p, "\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}\\0000");
    else nh_snprintf(p, sizeof p, "\\Registry\\Machine\\System\\CurrentControlSet\\Enum\\PCI\\VEN_%04X&DEV_%04X\\0\\Device Parameters", nh_gpu.vendor, nh_gpu.device);
    void *k = reg_open(p, 1);
    *h = h_new(H_KEY, k);
    nh_log("  IoOpenDeviceRegistryKey(%s key)", (type & 2) ? "driver" : "device");
    return 0;
}
static NTSTATUS NTAPI PoRegisterPowerSettingCallback(void *dev, void *guid, void *cb, void *ctx, void **h) { (void)dev; (void)guid; (void)cb; (void)ctx; static u32 d; if (h) *h = &d; return 0; }
static NTSTATUS NTAPI PoUnregisterPowerSettingCallback(void *h) { (void)h; return 0; }
static NTSTATUS NTAPI PoRequestPowerIrp(void *dev, u32 minor, u32 state, void *fn, void *ctx, void **irp)
{
    nh_log("  PoRequestPowerIrp(minor %u, state %u) completed at once", minor & 0xFF, state);
    if (irp) *irp = NULL;
    if (fn) { IO_STATUS_BLOCK io = { 0, 0 }; void (NTAPI *cb)(void *, u32, u32, void *, void *) = fn; cb(dev, minor & 0xFF, state, ctx, &io); }
    return STATUS_PENDING;
}
static u32 NTAPI PoSetPowerState(void *dev, u32 type, u32 state) { (void)dev; (void)type; (void)state; return 1; }

/* ---- object manager --------------------------------------------------------- */
static u8 type_objects[2][64];
static void *ExEventObjectType = type_objects[0];
static void *IoDeviceObjectType = type_objects[1];
static s32 FASTCALL ObfReferenceObject(void *o) { (void)o; return 1; }
static s32 FASTCALL ObfDereferenceObject(void *o) { (void)o; return 0; }
static NTSTATUS NTAPI ObReferenceObjectByHandle(u32 h, u32 acc, void *type, u32 mode, void **obj, void *info)
{
    (void)acc; (void)type; (void)mode; (void)info;
    int t = h_type(h);
    if (h == 0xFFFFFFFFu) { *obj = nt_fake_process(); return 0; }
    if (h == 0xFFFFFFFEu) { *obj = nt_current_thread(); return 0; }
    if (t == H_FREE) return 0xC0000008u;   /* STATUS_INVALID_HANDLE */
    *obj = h_get(h, t);
    return 0;
}
static NTSTATUS NTAPI ObOpenObjectByPointer(void *obj, u32 attr, void *as, u32 acc, void *type, u32 mode, u32 *h)
{ (void)attr; (void)as; (void)acc; (void)type; (void)mode; *h = h_new(H_DEVICE, obj); return 0; }
static void *NTAPI IoCreateSynchronizationEvent(UNICODE_STRING *name, u32 *h)
{
    (void)name;
    DISP_HDR *e = nh_zalloc(32);
    if (!e) return NULL;
    e->Type = DO_SYNC_EVENT; e->Size = 4; e->SignalState = 1;
    *h = h_new(H_EVENT, e);
    return e;
}

/* ---- memory manager ------------------------------------------------------------ */
static u8 *mdl_new(void *va, u32 len)
{
    u32 off = (u32)va & 4095, pages = (off + len + 4095) / 4096;
    u8 *m = nh_zalloc(0x1C + pages * 4);
    if (!m) return NULL;
    FIELD(m, 4, u16) = (u16)(0x1C + pages * 4);
    FIELD(m, 0x10, u32) = (u32)va & ~4095u;    /* StartVa    */
    FIELD(m, 0x14, u32) = len;                 /* ByteCount  */
    FIELD(m, 0x18, u32) = off;                 /* ByteOffset */
    return m;
}
static void mdl_fill_pfns(u8 *m)
{
    u32 va = FIELD(m, 0x10, u32), off = FIELD(m, 0x18, u32), len = FIELD(m, 0x14, u32);
    u32 pages = (off + len + 4095) / 4096;
    for (u32 i = 0; i < pages; i++) FIELD(m, 0x1C + 4 * i, u32) = (u32)(plat_virt_to_phys((void *)(va + i * 4096)) >> 12);
}
static void *NTAPI IoAllocateMdl(void *va, u32 len, u32 sec, u32 quota, u8 *irp)
{
    (void)sec; (void)quota;
    u8 *m = mdl_new(va, len);
    if (m && irp && !FIELD(irp, IRP_MDL, void *)) FIELD(irp, IRP_MDL, void *) = m;
    return m;
}
static void NTAPI IoFreeMdl(void *m) { plat_free(m); }
static void NTAPI MmBuildMdlForNonPagedPool(u8 *m)
{
    mdl_fill_pfns(m);
    FIELD(m, 6, u16) |= 0x4;                   /* SOURCE_IS_NONPAGED_POOL */
    FIELD(m, 0xC, u32) = FIELD(m, 0x10, u32) + FIELD(m, 0x18, u32);
}
static void NTAPI MmProbeAndLockPages(u8 *m, u32 mode, u32 op) { (void)mode; (void)op; mdl_fill_pfns(m); FIELD(m, 6, u16) |= 0x2; }
static void NTAPI MmUnlockPages(u8 *m) { FIELD(m, 6, u16) &= (u16)~0x2; }
static void *NTAPI MmMapLockedPagesSpecifyCache(u8 *m, u32 mode, u32 cache, void *req, u32 bug, u32 prio)
{
    (void)mode; (void)cache; (void)req; (void)bug; (void)prio;
    u32 pfn0 = FIELD(m, 0x1C, u32);
    void *v = (void *)((pfn0 << 12) + FIELD(m, 0x18, u32));
    FIELD(m, 0xC, void *) = v;
    FIELD(m, 6, u16) |= 0x1;
    return v;
}
static void NTAPI MmUnmapLockedPages(void *va, u8 *m) { (void)va; FIELD(m, 6, u16) &= (u16)~0x1; }
static u8 *NTAPI MmAllocatePagesForMdlEx(u64 low, u64 high, u64 skip, u32 total, u32 cache, u32 flags)
{
    (void)low; (void)high; (void)skip; (void)cache; (void)flags;
    u8 *b = nh_alloc_aligned(total, 4096);
    if (!b) { nh_log("  MmAllocatePagesForMdlEx(%u) failed", total); return NULL; }
    u8 *m = mdl_new(b, total);
    if (!m) { nh_free_aligned(b); return NULL; }
    mdl_fill_pfns(m);
    FIELD(m, 0x10, u32) = 0;                    /* pages, not a mapping */
    return m;
}
static void NTAPI MmFreePagesFromMdl(u8 *m) { nh_free_aligned((void *)(FIELD(m, 0x1C, u32) << 12)); }
static void *NTAPI MmAllocateContiguousMemorySpecifyCache(u32 n, u64 lo, u64 hi, u64 boundary, u32 cache)
{
    (void)lo; (void)cache;
    u32 align = 4096;
    if (boundary && boundary <= 0x1000000ull && !(boundary & (boundary - 1)) && n <= boundary) align = (u32)boundary;
    if (align > 4096 && align > n) { u32 a = 4096; while (a < n) a <<= 1; align = a; }
    void *p = nh_alloc_aligned(n, align);
    if (p && hi && plat_virt_to_phys(p) + n > hi + 1) nh_log("  [mm] contiguous block above the requested limit %llx", hi);
    return p;
}
static void *NTAPI MmAllocateContiguousMemory(u32 n, u64 hi) { return MmAllocateContiguousMemorySpecifyCache(n, 0, hi, 0, 1); }
static void NTAPI MmFreeContiguousMemory(void *p) { nh_free_aligned(p); }
static void NTAPI MmFreeContiguousMemorySpecifyCache(void *p, u32 n, u32 c) { (void)n; (void)c; nh_free_aligned(p); }
static void *NTAPI MmAllocateNonCachedMemory(u32 n) { return nh_alloc_aligned(n, 4096); }
static void NTAPI MmFreeNonCachedMemory(void *p, u32 n) { (void)n; nh_free_aligned(p); }
static u64 NTAPI MmGetPhysicalAddress(void *va) { return plat_virt_to_phys(va); }
static void *NTAPI MmGetPhysicalMemoryRanges(void)
{
    u32 *r = nt_pool_alloc(32, 0x52794850u);
    if (!r) return NULL;
    r[0] = 0; r[1] = 0; r[2] = plat_ram_top(); r[3] = 0;
    r[4] = r[5] = r[6] = r[7] = 0;
    return r;
}
static void *NTAPI MmMapIoSpace(u64 phys, u32 n, u32 cache)
{
    void *v = plat_map_phys(phys, n);
    nh_log("  MmMapIoSpace(%llx, %x, cache %u) -> %p", phys, n, cache, v);
    return v;
}
static void *NTAPI MmMapIoSpaceEx(u64 phys, u32 n, u32 prot) { return MmMapIoSpace(phys, n, prot); }
static void NTAPI MmUnmapIoSpace(void *v, u32 n) { (void)v; (void)n; }
static void *NTAPI MmGetSystemRoutineAddress(UNICODE_STRING *name)
{
    char n[80]; us_to_a(name, n, sizeof n);
    void *f = nt_find_export(n);
    nh_log("  MmGetSystemRoutineAddress(%s) -> %s", n, f ? "provided" : "absent");
    return f;
}
static u8 lock_handle;
static void *NTAPI MmLockPagableDataSection(void *a) { (void)a; return &lock_handle; }
static void NTAPI MmLockPagableSectionByHandle(void *h) { (void)h; }
static void NTAPI MmUnlockPagableImageSection(void *h) { (void)h; }
static void *MmSystemRangeStart = (void *)0x8000;
static u32 MmUserProbeAddress = 0x8000;
static void NTAPI ProbeForRead(void *a, u32 n, u32 al) { (void)a; (void)n; (void)al; }
static void NTAPI ProbeForWrite(void *a, u32 n, u32 al) { (void)a; (void)n; (void)al; }

/* ---- HAL: PCI config, ports, registers ------------------------------------ */
static u32 cfg_rw(int write, u32 bus, u32 slot, u8 *buf, u32 off, u32 len)
{
    int dev = slot & 31, fn = (slot >> 5) & 7;
    u32 done = 0;
    if (!write && off == 0 && (plat_pci_read((int)bus, dev, fn, 0) & 0xFFFF) == 0xFFFF) {
        if (len >= 2) { buf[0] = buf[1] = 0xFF; return 2; }
        return 0;
    }
    while (done < len && off + done < 4096) {
        u32 o = off + done, a = o & ~3u, sh = (o & 3) * 8;
        u32 v = plat_pci_read((int)bus, dev, fn, (int)a);
        if (write) {
            v = (v & ~(0xFFu << sh)) | ((u32)buf[done] << sh);
            /* gather the rest of this dword before writing */
            while (done + 1 < len && ((o + 1) & 3)) { done++; o++; sh = (o & 3) * 8; v = (v & ~(0xFFu << sh)) | ((u32)buf[done] << sh); }
            plat_pci_write((int)bus, dev, fn, (int)a, v);
        } else buf[done] = (u8)(v >> sh);
        done++;
    }
    return done;
}
static u32 NTAPI HalGetBusDataByOffset(u32 type, u32 bus, u32 slot, u8 *buf, u32 off, u32 len)
{ if (type != 4) { nh_log("  HalGetBusDataByOffset(type %u) unsupported", type); return 0; } return cfg_rw(0, bus, slot, buf, off, len); }
static u32 NTAPI HalSetBusDataByOffset(u32 type, u32 bus, u32 slot, u8 *buf, u32 off, u32 len)
{ if (type != 4) return 0; return cfg_rw(1, bus, slot, buf, off, len); }
static u8  NTAPI READ_PORT_UCHAR(u8 *p)  { return (u8)plat_port_in((u16)(u32)p, 1); }
static u16 NTAPI READ_PORT_USHORT(u16 *p) { return (u16)plat_port_in((u16)(u32)p, 2); }
static u32 NTAPI READ_PORT_ULONG(u32 *p) { return plat_port_in((u16)(u32)p, 4); }
static void NTAPI WRITE_PORT_UCHAR(u8 *p, u8 v)  { plat_port_out((u16)(u32)p, v, 1); }
static void NTAPI WRITE_PORT_USHORT(u16 *p, u16 v) { plat_port_out((u16)(u32)p, v, 2); }
static void NTAPI WRITE_PORT_ULONG(u32 *p, u32 v) { plat_port_out((u16)(u32)p, v, 4); }
static u8  NTAPI READ_REGISTER_UCHAR(volatile u8 *p) { return *p; }
static u16 NTAPI READ_REGISTER_USHORT(volatile u16 *p) { return *p; }
static u32 NTAPI READ_REGISTER_ULONG(volatile u32 *p) { return *p; }
static void NTAPI WRITE_REGISTER_UCHAR(volatile u8 *p, u8 v) { *p = v; }
static void NTAPI WRITE_REGISTER_USHORT(volatile u16 *p, u16 v) { *p = v; }
static void NTAPI WRITE_REGISTER_ULONG(volatile u32 *p, u32 v) { *p = v; }

/* resources: CM_PARTIAL_RESOURCE_DESCRIPTOR (16 bytes) */
static u64 NTAPI RtlCmDecodeMemIoResource(u8 *d, u64 *start)
{
    if (start) *start = FIELD(d, 4, u64);
    u32 len = FIELD(d, 12, u32);
    u16 fl = FIELD(d, 2, u16);
    if (d[0] == 7) {    /* CmResourceTypeMemoryLarge */
        if (fl & 0x200) return (u64)len << 8;
        if (fl & 0x400) return (u64)len << 16;
        if (fl & 0x800) return (u64)len << 32;
    }
    return len;
}
static NTSTATUS NTAPI RtlVolumeDeviceToDosName(void *v, UNICODE_STRING *n) { (void)v; return us_set_a(n, "C:") ? 0 : STATUS_NO_MEMORY; }

void nh_io_poll_isrs(void)
{
    for (int i = 0; i < 4; i++) if (line_isr[i].isr) {
        u32 (NTAPI *fn)(void *, void *) = line_isr[i].isr;
        fn(int_objects[i], line_isr[i].ctx);
    }
}

const nt_export_t nt_exports_io[] = {
    EXP("nt", IoCreateDevice), EXP("nt", IoDeleteDevice), EXP("nt", IoCreateSymbolicLink), EXP("nt", IoDeleteSymbolicLink),
    EXP("nt", IoAttachDeviceToDeviceStack), EXP("nt", IoDetachDevice), EXP("nt", IoGetAttachedDeviceReference),
    EXP("nt", IoGetDeviceAttachmentBaseRef), EXP("nt", IoEnumerateDeviceObjectList), EXP("nt", IoGetDeviceObjectPointer),
    EXP("nt", IoBuildDeviceIoControlRequest), EXP("nt", IoBuildSynchronousFsdRequest), EXP("nt", IofCallDriver),
    EXP("nt", IofCompleteRequest), EXP("nt", IoForwardIrpSynchronously),
    EXP("nt", IoInitializeRemoveLockEx), EXP("nt", IoAcquireRemoveLockEx), EXP("nt", IoReleaseRemoveLockEx),
    EXP("nt", IoReleaseRemoveLockAndWaitEx), EXP("nt", IoSizeofWorkItem), EXP("nt", IoInitializeWorkItem),
    EXP("nt", IoUninitializeWorkItem), EXP("nt", IoAllocateWorkItem), EXP("nt", IoFreeWorkItem), EXP("nt", IoQueueWorkItem),
    EXP("nt", IoQueueWorkItemEx), EXP("nt", IoAllocateErrorLogEntry), EXP("nt", IoWriteErrorLogEntry),
    EXP("nt", IoConnectInterruptEx), EXP("nt", IoDisconnectInterruptEx), EXP("nt", IoRegisterPlugPlayNotification),
    EXP("nt", IoUnregisterPlugPlayNotification), EXP("nt", IoRequestDeviceEject), EXP("nt", IoIsWdmVersionAvailable),
    EXP("nt", IoGetDeviceInterfaces), EXP("nt", IoQueryFullDriverPath), EXP("nt", IoGetDeviceProperty),
    EXP("nt", IoOpenDeviceRegistryKey), EXP("nt", PoRegisterPowerSettingCallback), EXP("nt", PoUnregisterPowerSettingCallback),
    EXP("nt", PoRequestPowerIrp), EXP("nt", PoSetPowerState),
    EXPD("nt", "ExEventObjectType", &ExEventObjectType), EXPD("nt", "IoDeviceObjectType", &IoDeviceObjectType),
    EXP("nt", ObfReferenceObject), EXP("nt", ObfDereferenceObject), EXP("nt", ObReferenceObjectByHandle),
    EXP("nt", ObOpenObjectByPointer), EXP("nt", IoCreateSynchronizationEvent),
    EXP("nt", IoAllocateMdl), EXP("nt", IoFreeMdl), EXP("nt", MmBuildMdlForNonPagedPool), EXP("nt", MmProbeAndLockPages),
    EXP("nt", MmUnlockPages), EXP("nt", MmMapLockedPagesSpecifyCache), EXP("nt", MmUnmapLockedPages),
    EXP("nt", MmAllocatePagesForMdlEx), EXP("nt", MmFreePagesFromMdl), EXP("nt", MmAllocateContiguousMemorySpecifyCache),
    EXP("nt", MmAllocateContiguousMemory), EXP("nt", MmFreeContiguousMemory), EXP("nt", MmFreeContiguousMemorySpecifyCache),
    EXP("nt", MmAllocateNonCachedMemory), EXP("nt", MmFreeNonCachedMemory), EXP("nt", MmGetPhysicalAddress),
    EXP("nt", MmGetPhysicalMemoryRanges), EXP("nt", MmMapIoSpace), EXP("nt", MmMapIoSpaceEx), EXP("nt", MmUnmapIoSpace),
    EXP("nt", MmGetSystemRoutineAddress), EXP("nt", MmLockPagableDataSection), EXP("nt", MmLockPagableSectionByHandle),
    EXP("nt", MmUnlockPagableImageSection), EXPD("nt", "MmSystemRangeStart", &MmSystemRangeStart),
    EXPD("nt", "MmUserProbeAddress", &MmUserProbeAddress), EXP("nt", ProbeForRead), EXP("nt", ProbeForWrite),
    EXP("hal", HalGetBusDataByOffset), EXP("hal", HalSetBusDataByOffset),
    EXP("hal", READ_PORT_UCHAR), EXP("hal", READ_PORT_USHORT), EXP("hal", READ_PORT_ULONG),
    EXP("hal", WRITE_PORT_UCHAR), EXP("hal", WRITE_PORT_USHORT), EXP("hal", WRITE_PORT_ULONG),
    EXP("nt", READ_REGISTER_UCHAR), EXP("nt", READ_REGISTER_USHORT), EXP("nt", READ_REGISTER_ULONG),
    EXP("nt", WRITE_REGISTER_UCHAR), EXP("nt", WRITE_REGISTER_USHORT), EXP("nt", WRITE_REGISTER_ULONG),
    EXP("nt", RtlCmDecodeMemIoResource), EXP("nt", RtlVolumeDeviceToDosName),
    { 0, 0, 0 }
};
