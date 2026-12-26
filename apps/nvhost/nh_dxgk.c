/* nh_dxgk.c -- NVHost's "DirectX graphics kernel": the WDDM side.
 *
 * A WDDM display miniport never talks to Windows directly about its
 * device.  DriverEntry asks \Device\DxgKrnl (by an internal IOCTL) for an
 * initialize function and hands it a table of DxgkDdi* entry points; from
 * then on the graphics kernel calls those, passing a table of DxgkCb*
 * callbacks for everything the driver needs from the system (PCI config
 * space, mapping the BARs, ACPI, interrupts, ...).  This file is that
 * graphics kernel, written from the published interface description, plus
 * the bring-up sequence NVHost runs.
 */
#include "nh_nt.h"

nh_gpu_t nh_gpu;
int nh_stage;
const char *nh_stage_names[] = {
    "nothing done",
    "driver file read",
    "driver mapped into memory, imports bound",
    "DriverEntry ran, WDDM entry points received",
    "GeForce card found on PCI",
    "DxgkDdiAddDevice: adapter created",
    "DxgkDdiStartDevice: GPU started",
    "DxgkDdiQueryChildRelations: outputs listed",
    "DxgkDdiQueryChildStatus: connections read",
    "DxgkDdiQueryDeviceDescriptor: monitor EDID read through the NVIDIA driver",
};

nh_image_t nh_driver_image;
static u8 dxgk_dev_store[DEVOBJ_SIZE + 64];
static u8 *dxgk_dev;
static u32 ddi_version;
static void *ddi[160];          /* DRIVER_INITIALIZATION_DATA after Version */
static int  have_ddi;
static void *mp_ctx;            /* MiniportDeviceContext                    */
static int  started;
static int  dpc_wanted;
static u32  n_isr, n_isr_true, n_notify_int, n_notify_dpc, n_dpc;
static u8   *cm_resources;
static UNICODE_STRING dev_reg_path;

#define DDI_ADDDEVICE 0
#define DDI_STARTDEVICE 1
#define DDI_STOPDEVICE 2
#define DDI_REMOVEDEVICE 3
#define DDI_DISPATCHIO 4
#define DDI_INTERRUPT 5
#define DDI_DPC 6
#define DDI_QUERYCHILDRELATIONS 7
#define DDI_QUERYCHILDSTATUS 8
#define DDI_QUERYDEVICEDESCRIPTOR 9
#define DDI_SETPOWERSTATE 10
#define DDI_NOTIFYACPIEVENT 11
#define DDI_RESETDEVICE 12
#define DDI_UNLOAD 13
#define DDI_QUERYINTERFACE 14
#define DDI_CONTROLETW 15
#define DDI_QUERYADAPTERINFO 16

void *nh_dxgk_device_object(void)
{
    if (!dxgk_dev) {
        dxgk_dev = dxgk_dev_store;
        nh_memset(dxgk_dev, 0, sizeof dxgk_dev_store);
        FIELD(dxgk_dev, 0, u16) = 3; FIELD(dxgk_dev, 2, u16) = DEVOBJ_SIZE;
        FIELD(dxgk_dev, DEVOBJ_TYPE, u32) = 0x23;
        FIELD(dxgk_dev, DEVOBJ_STACKSIZE, u8) = 1;
    }
    return dxgk_dev;
}

/* DxgkInitialize's other half: what the IOCTL hands back */
static NTSTATUS NTAPI dpi_initialize(void *drv, UNICODE_STRING *reg, u32 *init)
{
    (void)drv;
    char r[160]; us_to_a(reg, r, sizeof r);
    ddi_version = init[0];
    for (int i = 0; i < 160; i++) ddi[i] = (void *)init[1 + i];
    /* entries past the driver's own table are garbage: trim at the first
     * value that does not point into the driver image */
    for (int i = 0; i < 160; i++) {
        u32 a = (u32)ddi[i];
        if (a && (a < (u32)nh_driver_image.base || a >= (u32)nh_driver_image.base + nh_driver_image.size)) { for (int j = i; j < 160; j++) ddi[j] = 0; break; }
    }
    int n = 0; for (int i = 0; i < 160; i++) if (ddi[i]) n++;
    have_ddi = 1;
    nh_log("  DxgkInitialize: WDDM interface version 0x%x, %d entry points (registry %s)", ddi_version, n, r);
    return 0;
}

int nh_dxgk_ioctl(u32 code, void *in, u32 inl, void *out, u32 outl, u32 *info)
{
    (void)in; (void)inl;
    nh_log("  \\Device\\DxgKrnl ioctl 0x%x (out %u bytes)", code, outl);
    if (code == 0x230047 || code == 0x23003F) {   /* IOCTL_VIDEO_DDI_FUNC_REGISTER */
        if (!out || outl < 4) return (int)STATUS_INVALID_PARAMETER;
        *(void **)out = (void *)dpi_initialize;
        *info = 4;
        return 0;
    }
    return (int)STATUS_NOT_SUPPORTED;
}

/* --------------------------------------------------------------- PCI ---- */
int nh_gpu_find(void)
{
    int sim = nh_gpu.simulated;
    nh_memset(&nh_gpu, 0, sizeof nh_gpu);
    nh_gpu.simulated = sim;
    for (int bus = 0; bus < 256; bus++)
        for (int dev = 0; dev < 32; dev++)
            for (int fn = 0; fn < 8; fn++) {
                u32 id = plat_pci_read(bus, dev, fn, 0);
                if ((id & 0xFFFF) == 0xFFFF || !id) { if (!fn) break; continue; }
                u32 cls = plat_pci_read(bus, dev, fn, 8);
                if ((id & 0xFFFF) == 0x10DE && (cls >> 24) == 0x03) {
                    nh_gpu_t *g = &nh_gpu;
                    g->bus = bus; g->dev = dev; g->fn = fn;
                    g->vendor = (u16)id; g->device = (u16)(id >> 16); g->rev = (u8)cls;
                    u32 ss = plat_pci_read(bus, dev, fn, 0x2C);
                    g->subven = (u16)ss; g->subdev = (u16)(ss >> 16);
                    g->irq = (u8)plat_pci_read(bus, dev, fn, 0x3C);
                    u32 cmd = plat_pci_read(bus, dev, fn, 4);
                    /* size the BARs with decoding off for a moment */
                    plat_pci_write(bus, dev, fn, 4, cmd & ~3u);
                    for (int b = 0; b < 6; b++) {
                        int off = 0x10 + 4 * b;
                        u32 v = plat_pci_read(bus, dev, fn, off);
                        g->bar[b] = v;
                        plat_pci_write(bus, dev, fn, off, 0xFFFFFFFFu);
                        u32 m = plat_pci_read(bus, dev, fn, off);
                        plat_pci_write(bus, dev, fn, off, v);
                        if (!m || m == 0xFFFFFFFFu) continue;
                        if (v & 1) { g->bar_io[b] = 1; g->bar_addr[b] = v & ~3u; g->bar_len[b] = (~(m & ~3u) + 1) & 0xFFFF; continue; }
                        u64 addr = v & ~15u;
                        u32 len = ~(m & ~15u) + 1;
                        if (((v >> 1) & 3) == 2 && b < 5) {
                            u32 hi = plat_pci_read(bus, dev, fn, off + 4);
                            addr |= (u64)hi << 32;
                            g->bar_64[b] = 1;
                            g->bar_addr[b] = addr; g->bar_len[b] = len;
                            b++;
                            g->bar[b] = hi;
                            continue;
                        }
                        g->bar_addr[b] = addr; g->bar_len[b] = len;
                    }
                    plat_pci_write(bus, dev, fn, 4, cmd | 7u);   /* io, memory, bus master */
                    g->present = 1;
                    return 1;
                }
                if (!fn && !(plat_pci_read(bus, dev, 0, 0x0C) & 0x00800000u)) break;
            }
    return 0;
}

/* ------------------------------------------------------- DxgkCb* -------- */
#define CB NTAPI
static NTSTATUS CB cb_eval_acpi(void *h, u32 uid, u32 *in, u32 inl, void *out, u32 outl)
{ (void)h; (void)inl; (void)out; (void)outl; nh_log("  DxgkCbEvalAcpiMethod(uid %u, method %c%c%c%c): not available", uid, in ? in[1] : 0, in ? in[1] >> 8 : 0, in ? in[1] >> 16 : 0, in ? in[1] >> 24 : 0); return STATUS_NOT_SUPPORTED; }
static NTSTATUS CB cb_get_device_info(void *h, u8 *di)
{
    (void)h;
    nh_memset(di, 0, 0x38);
    FIELD(di, 0x00, void *) = mp_ctx;
    FIELD(di, 0x04, void *) = nh_pdo;
    FIELD(di, 0x08, UNICODE_STRING) = dev_reg_path;
    FIELD(di, 0x10, void *) = cm_resources;
    FIELD(di, 0x18, u64) = plat_ram_top();
    FIELD(di, 0x20, u64) = (u64)plat_ram_top() - 1;
    FIELD(di, 0x34, u32) = 0;
    nh_log("  DxgkCbGetDeviceInformation");
    return 0;
}
static NTSTATUS CB cb_indicate_child_status(void *h, u32 *st) { (void)h; nh_log("  DxgkCbIndicateChildStatus(type %u, child %u, value %u)", st[0], st[1], st[2] & 0xFF); return 0; }
static NTSTATUS CB cb_map_memory(void *h, u64 phys, u32 len, u32 inio, u32 user, u32 cache, void **va)
{
    (void)h; (void)cache;
    if (inio & 0xFF) { *va = (void *)(u32)phys; return 0; }
    if (user & 0xFF) { nh_log("  DxgkCbMapMemory to user mode refused"); return STATUS_NOT_SUPPORTED; }
    void *v = plat_map_phys(phys, len);
    nh_log("  DxgkCbMapMemory(%llx, %x) -> %p", phys, len, v);
    if (!v) return STATUS_INSUFFICIENT_RESOURCES;
    *va = v;
    return 0;
}
static u32 CB cb_queue_dpc(void *h) { (void)h; dpc_wanted = 1; nt_progress(); return 1; }
/* DxgkServicesTimedOperation: waits with a deadline */
static void NTAPI to_ref(void *c) { (void)c; }
static NTSTATUS NTAPI to_start(u8 *op, s64 *timeout, u32 oshandled)
{
    FIELD(op, 8, u8) = (u8)oshandled; FIELD(op, 9, u8) = 0;
    FIELD(op, 0x10, s64) = timeout ? *timeout : 0;
    FIELD(op, 0x18, u64) = nt_interrupt_time();
    return 0;
}
static s64 to_left(u8 *op)
{
    s64 t = FIELD(op, 0x10, s64);
    if (t >= 0) return t;                     /* absolute: leave it */
    s64 used = (s64)(nt_interrupt_time() - FIELD(op, 0x18, u64));
    s64 left = -t - used;
    return left > 0 ? -left : -1;
}
static NTSTATUS NTAPI to_delay(u8 *op, u32 mode, u32 alertable, s64 *interval)
{
    (void)mode; (void)alertable;
    s64 iv = interval ? *interval : 0, left = to_left(op);
    if (iv < 0 && left < 0 && -iv > -left) iv = left;
    void *tbl = nt_find_export("KeDelayExecutionThread");
    NTSTATUS (NTAPI *dl)(u32, u32, s64 *) = tbl;
    dl(0, 0, &iv);
    if (to_left(op) == -1) { FIELD(op, 9, u8) = 1; return STATUS_TIMEOUT; }
    return 0;
}
static NTSTATUS NTAPI to_wait(u8 *op, void *obj, u32 reason, u32 mode, u32 alertable, s64 *timeout)
{
    (void)reason; (void)mode; (void)alertable;
    s64 t = timeout ? *timeout : to_left(op);
    NTSTATUS st = nt_wait(1, &obj, 0, &t);
    if (st == STATUS_TIMEOUT) FIELD(op, 9, u8) = 1;
    return st;
}
static NTSTATUS CB cb_query_services(void *h, u32 type, u8 *iface)
{
    (void)h;
    if (type == 2 && iface) {
        FIELD(iface, 0, u16) = 28; FIELD(iface, 2, u16) = 1; FIELD(iface, 4, void *) = NULL;
        FIELD(iface, 8, void *) = (void *)to_ref; FIELD(iface, 12, void *) = (void *)to_ref;
        FIELD(iface, 16, void *) = (void *)to_start; FIELD(iface, 20, void *) = (void *)to_delay; FIELD(iface, 24, void *) = (void *)to_wait;
        nh_log("  DxgkCbQueryServices(timed operation): provided");
        return 0;
    }
    nh_log("  DxgkCbQueryServices(%u): not provided", type);
    return STATUS_NOT_SUPPORTED;
}

/* PCI config of the GPU, its bridge, or the video BIOS */
static u32 find_parent_bridge(int *pb, int *pd, int *pf)
{
    for (int bus = 0; bus < 256; bus++) for (int dev = 0; dev < 32; dev++) for (int fn = 0; fn < 8; fn++) {
        u32 id = plat_pci_read(bus, dev, fn, 0);
        if ((id & 0xFFFF) == 0xFFFF || !id) { if (!fn) break; continue; }
        u32 hdr = (plat_pci_read(bus, dev, fn, 0x0C) >> 16) & 0x7F;
        if (hdr == 1 && ((plat_pci_read(bus, dev, fn, 0x18) >> 8) & 0xFF) == (u32)nh_gpu.bus) { *pb = bus; *pd = dev; *pf = fn; return 1; }
    }
    return 0;
}
static u8 *vbios; static u32 vbios_len;
static void load_vbios(void)
{
    if (vbios) return;
    nh_gpu_t *g = &nh_gpu;
    u32 rom = plat_pci_read(g->bus, g->dev, g->fn, 0x30);
    plat_pci_write(g->bus, g->dev, g->fn, 0x30, 0xFFFFFFFEu);
    u32 m = plat_pci_read(g->bus, g->dev, g->fn, 0x30);
    plat_pci_write(g->bus, g->dev, g->fn, 0x30, rom);
    u32 len = m & ~0x7FFu ? ~(m & ~0x7FFu) + 1 : 0;
    if ((rom & ~0x7FFu) && len && len <= 0x100000) {
        plat_pci_write(g->bus, g->dev, g->fn, 0x30, rom | 1);
        u8 *p = plat_map_phys(rom & ~0x7FFu, len);
        if (p && p[0] == 0x55 && p[1] == 0xAA) {
            vbios = plat_alloc(len);
            if (vbios) { for (u32 i = 0; i < len; i++) vbios[i] = p[i]; vbios_len = len; }
        }
        plat_pci_write(g->bus, g->dev, g->fn, 0x30, rom);
    }
    if (!vbios) {
        u8 *p = plat_map_phys(0xC0000, 0x20000);
        if (p && p[0] == 0x55 && p[1] == 0xAA) {
            u32 n = (u32)p[2] * 512; if (!n || n > 0x20000) n = 0x20000;
            vbios = plat_alloc(n);
            if (vbios) { for (u32 i = 0; i < n; i++) vbios[i] = p[i]; vbios_len = n; }
        }
    }
    nh_log("  video BIOS: %u bytes%s", vbios_len, vbios ? "" : " (not readable)");
}
static NTSTATUS space_rw(int write, u32 type, u8 *buf, u32 off, u32 len, u32 *done)
{
    int b = nh_gpu.bus, d = nh_gpu.dev, f = nh_gpu.fn;
    if (done) *done = 0;
    if (type == 0x52696350u) {                       /* PCI_WHICHSPACE_ROM */
        if (write) return STATUS_NOT_SUPPORTED;
        load_vbios();
        if (!vbios || off >= vbios_len) return STATUS_UNSUCCESSFUL;
        if (off + len > vbios_len) len = vbios_len - off;
        nh_memcpy(buf, vbios + off, len);
        if (done) *done = len;
        return 0;
    }
    if (type == 0x80000001u) { if (!find_parent_bridge(&b, &d, &f)) return STATUS_UNSUCCESSFUL; }
    else if (type == 0x80000000u) { b = 0; d = 0; f = 0; }
    else if (type != 0) { nh_log("  device space type 0x%x unsupported", type); return STATUS_NOT_SUPPORTED; }
    for (u32 i = 0; i < len; i++) {
        u32 o = off + i, a = o & ~3u, sh = (o & 3) * 8;
        if (o >= 256 && o >= 4096) break;
        u32 v = plat_pci_read(b, d, f, (int)a);
        if (write) { v = (v & ~(0xFFu << sh)) | ((u32)buf[i] << sh); plat_pci_write(b, d, f, (int)a, v); }
        else buf[i] = (u8)(v >> sh);
        if (done) (*done)++;
    }
    return 0;
}
static NTSTATUS CB cb_read_space(void *h, u32 type, void *buf, u32 off, u32 len, u32 *done) { (void)h; return space_rw(0, type, buf, off, len, done); }
static NTSTATUS CB cb_write_space(void *h, u32 type, void *buf, u32 off, u32 len, u32 *done) { (void)h; return space_rw(1, type, buf, off, len, done); }
static NTSTATUS CB cb_synchronize(void *h, void *fn, void *ctx, u32 msg, u8 *ret)
{
    (void)h; (void)msg;
    u32 (NTAPI *r)(void *) = fn;
    u32 old = nh_irql; nh_irql = 5; if (nh_kpcr) FIELD(nh_kpcr, 0x24, u8) = 5;
    u32 v = r(ctx);
    nh_irql = old; if (nh_kpcr) FIELD(nh_kpcr, 0x24, u8) = (u8)old;
    if (ret) *ret = (u8)v;
    return 0;
}
static NTSTATUS CB cb_unmap_memory(void *h, void *va) { (void)h; (void)va; return 0; }
static NTSTATUS CB cb_is_device_present(void *h, u16 *p, u8 *present)
{
    (void)h;
    /* PCI_DEVICE_PRESENCE_PARAMETERS: Size, Flags, VendorID, DeviceID, ... */
    u16 ven = p[2], dev = p[3];
    int found = 0;
    for (int bus = 0; bus < 256 && !found; bus++) for (int d = 0; d < 32 && !found; d++) for (int f = 0; f < 8; f++) {
        u32 id = plat_pci_read(bus, d, f, 0);
        if ((id & 0xFFFF) == 0xFFFF) { if (!f) break; continue; }
        if ((u16)id == ven && (u16)(id >> 16) == dev) { found = 1; break; }
    }
    *present = (u8)found;
    return 0;
}
static void *CB cb_get_handle_data(void *a) { (void)a; return NULL; }
static u32 CB cb_get_handle_parent(u32 a) { (void)a; return 0; }
static u32 CB cb_enum_handle_children(void *a) { (void)a; return 0; }
static void CB cb_notify_interrupt(void *h, void *d) { (void)h; (void)d; n_notify_int++; }
static void CB cb_notify_dpc(void *h) { (void)h; n_notify_dpc++; }
static NTSTATUS CB cb_query_vidpn(void *v, u32 ver, void **iface) { (void)v; (void)iface; nh_log("  DxgkCbQueryVidPnInterface(0x%x): not yet", ver); return STATUS_NOT_SUPPORTED; }
static NTSTATUS CB cb_query_monitor(void *h, u32 ver, void **iface) { (void)h; (void)iface; nh_log("  DxgkCbQueryMonitorInterface(0x%x): not yet", ver); return STATUS_NOT_SUPPORTED; }
static NTSTATUS CB cb_get_capture_address(void *a) { (void)a; return STATUS_NOT_SUPPORTED; }
static void CB cb_log_etw(void *g, u32 type, u32 size, void *buf) { (void)g; (void)type; (void)size; (void)buf; }
static NTSTATUS CB cb_exclude_access(void *h, u32 attr, void *fn, void *ctx)
{ (void)h; (void)attr; void (NTAPI *cb)(void *, u32) = fn; if (cb) cb(ctx, 0); return 0; }
static NTSTATUS CB cb_create_ctx_alloc(void *a) { (void)a; return STATUS_NOT_SUPPORTED; }
static NTSTATUS CB cb_destroy_ctx_alloc(void *h, void *a) { (void)h; (void)a; return 0; }
static void CB cb_power_active(void *h, u32 c) { (void)h; (void)c; }
static void CB cb_power_idle(void *h, u32 c) { (void)h; (void)c; }
static NTSTATUS CB cb_post_display(void *h, void *info) { (void)h; (void)info; nh_log("  DxgkCbAcquirePostDisplayOwnership: no POST display handed over"); return STATUS_UNSUCCESSFUL; }
static NTSTATUS CB cb_power_runtime(void *h, void *g, void *in, u32 inl, void *out, u32 outl, u32 *ret) { (void)h; (void)g; (void)in; (void)inl; (void)out; (void)outl; if (ret) *ret = 0; return STATUS_NOT_SUPPORTED; }
static void CB cb_power_latency(void *h, u32 c, u64 v) { (void)h; (void)c; (void)v; }
static void CB cb_power_residency(void *h, u32 c, u64 v) { (void)h; (void)c; (void)v; }
static void CB cb_complete_f(void *h, u32 c) { (void)h; (void)c; }
static void CB cb_complete_p(void *h, u32 c, u32 s) { (void)h; (void)c; (void)s; }

static void *const callbacks[] = {
    cb_eval_acpi, cb_get_device_info, cb_indicate_child_status, cb_map_memory, cb_queue_dpc,
    cb_query_services, cb_read_space, cb_synchronize, cb_unmap_memory, cb_write_space,
    cb_is_device_present, cb_get_handle_data, cb_get_handle_parent, cb_enum_handle_children,
    cb_notify_interrupt, cb_notify_dpc, cb_query_vidpn, cb_query_monitor, cb_get_capture_address,
    cb_log_etw, cb_exclude_access,
    cb_create_ctx_alloc, cb_destroy_ctx_alloc, cb_power_active, cb_power_idle, cb_post_display,
    cb_power_runtime, cb_power_latency, cb_power_residency, cb_complete_f,
    cb_complete_p,
};
#define NCB (int)(sizeof callbacks / sizeof callbacks[0])

/* callbacks past what NVHost knows stop the run by number */
static int late_cb;
#define LCB(n) static void NTAPI lcb##n(void) { char m[80]; nh_snprintf(m, sizeof m, "the driver called graphics-kernel callback #%d, not provided yet", n); nh_abort(m); }
LCB(31) LCB(32) LCB(33) LCB(34) LCB(35) LCB(36) LCB(37) LCB(38) LCB(39) LCB(40) LCB(41) LCB(42) LCB(43) LCB(44) LCB(45) LCB(46) LCB(47) LCB(48) LCB(49)
static void *const late[] = { lcb31, lcb32, lcb33, lcb34, lcb35, lcb36, lcb37, lcb38, lcb39, lcb40, lcb41, lcb42, lcb43, lcb44, lcb45, lcb46, lcb47, lcb48, lcb49 };

static u8 dxgkrnl_interface[4 * 64];
static void build_interface(void)
{
    nh_memset(dxgkrnl_interface, 0, sizeof dxgkrnl_interface);
    u32 *p = (u32 *)dxgkrnl_interface;
    u32 ver = ddi_version;
    if (ver > 0x8001) ver = 0x8001;
    p[0] = 3 * 4 + (NCB + 19) * 4;
    p[1] = ver;
    p[2] = 0x48414E44u;              /* DeviceHandle: any unique value */
    for (int i = 0; i < NCB; i++) p[3 + i] = (u32)callbacks[i];
    for (int i = 0; i < 19; i++) p[3 + NCB + i] = (u32)late[i];
    (void)late_cb;
}

/* the adapter's resources, as the PCI bus driver would report them */
static void build_resources(void)
{
    nh_gpu_t *g = &nh_gpu;
    int n = 0;
    for (int b = 0; b < 6; b++) if (g->bar_len[b]) n++;
    n++;   /* interrupt */
    u32 size = 4 + 16 + n * 16;
    cm_resources = nh_zalloc(size);
    u8 *r = cm_resources;
    FIELD(r, 0, u32) = 1;                 /* one full descriptor      */
    FIELD(r, 4, u32) = 5;                 /* PCIBus                   */
    FIELD(r, 8, u32) = (u32)g->bus;
    FIELD(r, 12, u16) = 1; FIELD(r, 14, u16) = 1;
    FIELD(r, 16, u32) = (u32)n;
    u8 *d = r + 20;
    for (int b = 0; b < 6; b++) {
        if (!g->bar_len[b]) continue;
        if (g->bar_io[b]) { d[0] = 1; d[1] = 3; FIELD(d, 2, u16) = 1; }
        else { d[0] = 3; d[1] = 3; FIELD(d, 2, u16) = (g->bar[b] & 8) ? 4 : 0; }
        FIELD(d, 4, u64) = g->bar_addr[b];
        FIELD(d, 12, u32) = g->bar_len[b];
        d += 16;
    }
    d[0] = 2; d[1] = 3; FIELD(d, 2, u16) = 0;      /* level-sensitive line */
    FIELD(d, 4, u32) = g->irq; FIELD(d, 8, u32) = g->irq; FIELD(d, 12, u32) = 1;
}

/* the ISR is polled from the scheduler once the adapter runs */
extern void nh_io_poll_isrs(void);
static void poll(void)
{
    nh_io_poll_isrs();
    if (started && ddi[DDI_INTERRUPT] && nh_gpu.present && !nh_gpu.simulated) {
        u32 (NTAPI *isr)(void *, u32) = ddi[DDI_INTERRUPT];
        u32 old = nh_irql; nh_irql = 5; FIELD(nh_kpcr, 0x24, u8) = 5;
        u32 mine = isr(mp_ctx, 0);
        nh_irql = old; FIELD(nh_kpcr, 0x24, u8) = (u8)old;
        n_isr++; if (mine & 0xFF) n_isr_true++;
    }
    if (dpc_wanted && ddi[DDI_DPC]) {
        dpc_wanted = 0;
        void (NTAPI *dpc)(void *) = ddi[DDI_DPC];
        u32 old = nh_irql; nh_irql = 2; FIELD(nh_kpcr, 0x24, u8) = 2;
        dpc(mp_ctx);
        nh_irql = old; FIELD(nh_kpcr, 0x24, u8) = (u8)old;
        n_dpc++;
    }
}

/* ---- EDID ----------------------------------------------------------------- */
static void edid_report(const u8 *e, u32 n)
{
    if (n < 128 || e[0] != 0 || e[1] != 0xFF || e[7] != 0) { nh_log("    descriptor is not an EDID block"); return; }
    u16 mfg = (u16)(e[8] << 8 | e[9]);
    char m[4] = { (char)('@' + ((mfg >> 10) & 31)), (char)('@' + ((mfg >> 5) & 31)), (char)('@' + (mfg & 31)), 0 };
    char name[16] = "";
    for (int d = 0; d < 4; d++) {
        const u8 *b = e + 54 + 18 * d;
        if (!b[0] && !b[1] && b[3] == 0xFC) { int k = 0; for (; k < 13 && b[5 + k] != 0x0A; k++) name[k] = (char)b[5 + k]; name[k] = 0; }
    }
    const u8 *dt = e + 54;
    u32 w = dt[2] | ((dt[4] & 0xF0) << 4), h = dt[5] | ((dt[7] & 0xF0) << 4);
    nh_log("    EDID: maker %s, product %04x, monitor \"%s\", native %ux%u", m, e[10] | (e[11] << 8), name, w, h);
}

/* ---- the bring-up --------------------------------------------------------- */
static void save_log(void) { if (nh_logbuf) plat_save("Downloads/nvhost-log.txt", nh_logbuf, nh_loglen); }

static void stage(int s) { nh_stage = s; nh_log("== stage %d: %s", s, nh_stage_names[s]); save_log(); }

static int full_run;
void nh_set_full(int f) { full_run = f; }

static void prefill_registry(void)
{
    const char *svc = "\\Registry\\Machine\\System\\CurrentControlSet\\Services\\nvlddmkm";
    nh_reg_set_dword(svc, "Type", 1);
    nh_reg_set_dword(svc, "Start", 3);
    nh_reg_set_dword(svc, "ErrorControl", 0);
    nh_reg_set_sz(svc, "Group", "Video");
    nh_reg_set_sz(svc, "ImagePath", "\\SystemRoot\\System32\\DriverStore\\FileRepository\\nv_dispi.inf_x86\\nvlddmkm.sys");
    const char *vid = "\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Video\\{5A1E0B0E-0000-4E56-8000-000000000001}\\0000";
    nh_reg_set_sz(vid, "Device Description", "NVIDIA GeForce GTX 1080");
    nh_reg_set_sz(vid, "DriverDesc", "NVIDIA GeForce GTX 1080");
    nh_reg_set_sz(vid, "ProviderName", "NVIDIA");
    nh_reg_set_sz(vid, "DriverVersion", "23.21.13.9135");
    nh_reg_set_sz(vid, "MatchingDeviceId", "pci\\ven_10de&dev_1b80");
    nh_reg_set_dword(vid, "FeatureScore", 0xF8);
}

int nh_run(const u8 *drv, u32 len)
{
    char err[128];
    nh_stage = 1;
    nh_log("NVHost bring-up: %u bytes of driver", len);
    nh_nt_init();
    nt_rtl_init();
    prefill_registry();
    nh_jmp_t jb;
    nh_abort_point = &jb;
    if (nh_setjmp(&jb)) {
        nh_abort_point = NULL;
        nh_log("result: stopped after stage %d (%s)", nh_stage, nh_stage_names[nh_stage]);
        nh_log("reason: %s", nh_abort_reason);
        save_log();
        return -1;
    }

    if (nh_pe_load(drv, len, &nh_driver_image, err, sizeof err) < 0) nh_abort(err);
    nh_log("  image at %p, %u KB, entry %p, linked %u", nh_driver_image.base, nh_driver_image.size / 1024, (void *)nh_driver_image.entry, nh_driver_image.timestamp);
    nh_log("  imports: %u, provided by NVHost: %u, missing: %u", nh_driver_image.imports, nh_driver_image.resolved, nh_driver_image.missing);
    for (int i = 0; i < nh_nt_missing_count(); i++) nh_log("    missing: %s", nh_nt_missing(i));
    stage(2);

    /* driver object, as the I/O manager would build it */
    u8 *drvobj = nh_alloc_aligned(DRVOBJ_SIZE + 0x40, 16);
    if (!drvobj) nh_abort("out of memory");
    nh_drvobj = drvobj;
    u8 *ext = drvobj + DRVOBJ_SIZE;
    FIELD(drvobj, 0, u16) = 4; FIELD(drvobj, 2, u16) = DRVOBJ_SIZE;
    FIELD(drvobj, DRVOBJ_START, void *) = nh_driver_image.base;
    FIELD(drvobj, DRVOBJ_DSIZE, u32) = nh_driver_image.size;
    FIELD(drvobj, DRVOBJ_EXTENSION, void *) = ext;
    FIELD(ext, 0, void *) = drvobj;
    us_set_a(&FIELD(drvobj, DRVOBJ_NAME, UNICODE_STRING), "\\Driver\\nvlddmkm");
    us_set_a(&FIELD(ext, 0x0C, UNICODE_STRING), "nvlddmkm");
    UNICODE_STRING regpath;
    us_set_a(&regpath, "\\REGISTRY\\MACHINE\\SYSTEM\\ControlSet001\\Services\\nvlddmkm");
    us_set_a(&dev_reg_path, "\\REGISTRY\\Machine\\System\\CurrentControlSet\\Control\\Video\\{5A1E0B0E-0000-4E56-8000-000000000001}\\0000");

    nh_log("  calling DriverEntry");
    NTSTATUS (NTAPI *entry)(void *, UNICODE_STRING *) = (void *)nh_driver_image.entry;
    NTSTATUS st = entry(drvobj, &regpath);
    nh_log("  DriverEntry returned 0x%08x", st);
    if (st & 0x80000000u) { nh_snprintf(err, sizeof err, "DriverEntry failed with status 0x%08x", st); nh_abort(err); }
    if (!have_ddi) nh_abort("DriverEntry did not register with the graphics kernel");
    stage(3);

    if (!nh_gpu.present && !nh_gpu_find()) {
        nh_log("  no NVIDIA graphics card on the PCI bus of this PC");
        nh_log("result: the driver loads and initialises; a GeForce card is needed for the next stages");
        nh_abort_point = NULL;
        save_log();
        return 0;
    }
    nh_gpu_t *g = &nh_gpu;
    nh_log("  %04x:%04x (subsystem %04x:%04x, rev %02x) at PCI %d:%d.%d, IRQ %u%s", g->vendor, g->device, g->subven, g->subdev, g->rev, g->bus, g->dev, g->fn, g->irq, g->simulated ? " [simulated]" : "");
    for (int b = 0; b < 6; b++) if (g->bar_len[b])
        nh_log("    BAR%d: %s %llx, %u KB%s%s", b, g->bar_io[b] ? "I/O" : "memory", g->bar_addr[b], g->bar_len[b] / 1024,
               g->bar_64[b] ? ", 64-bit" : "", g->bar_addr[b] + g->bar_len[b] > 0x100000000ull ? "  << above 4 GB: not reachable by 32-bit PicoOS" : "");
    stage(4);

    if (!full_run) {
        nh_log("result: safe test finished. Use \"Start GPU\" to let the NVIDIA driver take over the card.");
        nh_abort_point = NULL;
        save_log();
        return 0;
    }

    nh_pdo = io_create_device(NULL, 0, "\\Device\\NTPNP_PCI0010", 0x23);
    FIELD(nh_pdo, DEVOBJ_FLAGS, u32) &= ~0x80u;
    build_resources();
    nt_set_poll_hook(poll);

    NTSTATUS (NTAPI *add)(void *, void **) = ddi[DDI_ADDDEVICE];
    st = add(nh_pdo, &mp_ctx);
    nh_log("  DxgkDdiAddDevice -> 0x%08x, context %p", st, mp_ctx);
    if (st & 0x80000000u) { nh_snprintf(err, sizeof err, "AddDevice failed with status 0x%08x", st); nh_abort(err); }
    stage(5);

    build_interface();
    u8 start_info[32]; nh_memset(start_info, 0, sizeof start_info);
    FIELD(start_info, 0, u32) = 0;
    FIELD(start_info, 4, u32) = 0x5A1E0B0Eu;  /* AdapterGuid */
    FIELD(start_info, 20, u32) = 0x1000;      /* AdapterLuid */
    u32 nsrc = 0, nchild = 0;
    NTSTATUS (NTAPI *start)(void *, void *, void *, u32 *, u32 *) = ddi[DDI_STARTDEVICE];
    nh_log("  calling DxgkDdiStartDevice (the screen may go dark: NVIDIA takes over the card)");
    save_log();
    st = start(mp_ctx, start_info, dxgkrnl_interface, &nsrc, &nchild);
    nh_log("  DxgkDdiStartDevice -> 0x%08x: %u video sources, %u outputs", st, nsrc, nchild);
    if (st & 0x80000000u) { nh_snprintf(err, sizeof err, "StartDevice failed with status 0x%08x", st); nh_abort(err); }
    started = 1;
    stage(6);

    if (nchild > 32) nchild = 32;
    u8 *rel = nh_zalloc((nchild + 1) * 28);
    NTSTATUS (NTAPI *qcr)(void *, void *, u32) = ddi[DDI_QUERYCHILDRELATIONS];
    st = qcr(mp_ctx, rel, (nchild + 1) * 28);
    nh_log("  DxgkDdiQueryChildRelations -> 0x%08x", st);
    if (st & 0x80000000u) nh_abort("QueryChildRelations failed");
    static const char *const tech[] = { "VGA", "S-Video", "Composite", "Component", "DVI", "HDMI", "LVDS", "?", "D-Jpn", "SDI", "DisplayPort", "DisplayPort (embedded)", "UDI", "UDI (embedded)", "SDTV dongle", "Miracast" };
    for (u32 i = 0; i < nchild; i++) {
        u8 *c = rel + i * 28;
        u32 type = FIELD(c, 0, u32), t = FIELD(c, 4, u32), uid = FIELD(c, 24, u32);
        nh_log("    output %u: uid %u, %s%s", i, uid, type == 1 ? "video output " : type == 3 ? "other " : "?", type == 1 ? (t < 16 ? tech[t] : (t == 0x80000000u ? "internal" : "?")) : "");
    }
    stage(7);

    NTSTATUS (NTAPI *qcs)(void *, u32 *, u32) = ddi[DDI_QUERYCHILDSTATUS];
    NTSTATUS (NTAPI *qdd)(void *, u32, u32 *) = ddi[DDI_QUERYDEVICEDESCRIPTOR];
    int any = 0;
    u32 connected[32]; int nconn = 0;
    for (u32 i = 0; i < nchild; i++) {
        u8 *c = rel + i * 28;
        u32 cs[3] = { 1, FIELD(c, 24, u32), 0 };
        st = qcs(mp_ctx, cs, 1);
        nh_log("    output uid %u: %s (0x%08x)", cs[1], (cs[2] & 0xFF) ? "monitor connected" : "nothing connected", st);
        if (!(st & 0x80000000u) && (cs[2] & 0xFF) && FIELD(c, 0, u32) == 1) connected[nconn++] = cs[1];
    }
    stage(8);

    for (int i = 0; i < nconn; i++) {
        u8 edid[256]; nh_memset(edid, 0, sizeof edid);
        u32 dd[3] = { 0, 128, (u32)edid };
        st = qdd(mp_ctx, connected[i], dd);
        nh_log("    EDID from output uid %u -> 0x%08x", connected[i], st);
        if (!(st & 0x80000000u)) { edid_report(edid, 128); any = 1; }
    }
    if (any) stage(9);
    nh_log("result: reached stage %d (%s)", nh_stage, nh_stage_names[nh_stage]);
    nh_log("interrupt routine polled %u times (%u claimed), DPCs %u, NotifyInterrupt %u", n_isr, n_isr_true, n_dpc, n_notify_int);
    nh_abort_point = NULL;
    save_log();
    return nh_stage;
}
