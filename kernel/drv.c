/* drv.c -- downloadable drivers (.pdrv), written for PicoOS.
 *
 * Loads a driver package into memory the kernel keeps, relocates it like a
 * program and calls it once with kdrv_api_t (include/kdrv.h).  The driver
 * plugs its hardware into the network stack, the sound outputs, the block
 * devices or the processor sensors, and from then on it is part of the
 * kernel.  Also: which driver drives which PCI device, for the Driver
 * Center's hardware list.
 */
#include "pico.h"
#include "net.h"
#include "block.h"
#include "kdrv.h"

int pico_load_image(const u8 *data, u32 size, u8 **base, u32 *entry);
int pcm_add_module(const kdrv_pcm_ops_t *ops, void *ctx, const char *name);
int pcm_gain_now(void);
int ac97_present(u8 b, u8 d, u8 f);
int hda_output_total(void);
int cpu_msr_rd(u32 msr, u32 out[2]);
int cpu_msr_wr(u32 msr, u32 lo, u32 hi);

#define DRV_MAX   16
#define PCI_MAXF  80
#define CLAIM_MAX 32

typedef struct {
    char id[24], name[40], ver[12], cat[10], match[64];
    char status[64];
    char file[64];
    int  result;                 /* devices, 0 none, < 0 error */
    u8  *base;
} drv_rec_t;

static drv_rec_t *recs;          /* heap: the low kernel has no room */
static int nrec;
static struct { pci_dev_t d; u32 cls; } *pf;
static int npf;
static struct { u8 bus, dev, fn; char name[16]; } claims[CLAIM_MAX];
static int nclaim;
static char *dlog; static u32 dlog_at;
#define DLOG_MAX 4096

/* ---------------------------------------------------------------- log -- */
static void emit_log(void *ctx, char c)
{
    char s[2] = { c, 0 };
    (void)ctx;
    serial_write(s);
    if (dlog && dlog_at < DLOG_MAX - 1) { dlog[dlog_at++] = c; dlog[dlog_at] = 0; }
}
static void k_log(const char *fmt, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    kvformat(emit_log, 0, fmt, ap);
    __builtin_va_end(ap);
    emit_log(0, '\n');
}

/* ---------------------------------------------------------------- pci -- */
static void pci_walk(void)
{
    if (!pf) { pf = kmalloc(sizeof(*pf) * PCI_MAXF); if (!pf) return; mem_disown(pf); }
    npf = 0;
    for (int b = 0; b < pci_bus_count(); b++) {
        u8 bus = pci_bus_at(b);
        for (int dv = 0; dv < 32; dv++) {
            for (int fn = 0; fn < 8; fn++) {
                u32 id = pci_read32(bus, (u8)dv, (u8)fn, 0);
                if ((id & 0xFFFF) == 0xFFFF || (id & 0xFFFF) == 0) { if (fn == 0) break; continue; }
                if (npf < PCI_MAXF) {
                    pf[npf].d.bus = bus; pf[npf].d.dev = (u8)dv; pf[npf].d.fn = (u8)fn;
                    pf[npf].d.vendor = (u16)id; pf[npf].d.device = (u16)(id >> 16);
                    pf[npf].cls = pci_read32(bus, (u8)dv, (u8)fn, 8);
                    npf++;
                }
                if (fn == 0 && !(pci_read32(bus, (u8)dv, 0, 0x0C) & 0x00800000)) break;
            }
        }
    }
}

static int same(const pci_dev_t *a, u8 bus, u8 dev, u8 fn) { return a->bus == bus && a->dev == dev && a->fn == fn; }

static const char *builtin_name(const pci_dev_t *d, u32 cls);
/* the driver in charge of a PCI function: a module, a built-in one, or "" */
static const char *who_drives(const pci_dev_t *d, u32 cls, int *builtin)
{
    *builtin = 0;
    for (int i = 0; i < nclaim; i++)
        if (claims[i].bus == d->bus && claims[i].dev == d->dev && claims[i].fn == d->fn) return claims[i].name;
    *builtin = 1;
    for (int i = 0; i < net_count(); i++) {
        netif_t *n = net_at(i);
        if (n && n->present && same(&n->pci, d->bus, d->dev, d->fn)) return n->name;
    }
    const char *w = builtin_name(d, cls);
    if (!w[0]) *builtin = 0;
    return w;
}
static const char *builtin_name(const pci_dev_t *d, u32 cls)
{
    u32 c = cls >> 8;                     /* class, subclass, prog-if */
    switch (c >> 8) {
    case 0x0C03: return (c & 0xFF) == 0x30 ? "xhci" : (c & 0xFF) == 0x20 ? "ehci" :
                        (c & 0xFF) == 0x10 ? "ohci" : (c & 0xFF) == 0x00 ? "uhci" : "";
    case 0x0403: return hda_output_total() > 0 ? "hda" : "";
    case 0x0401: return ac97_present(d->bus, d->dev, d->fn) ? "ac97" : "";
    case 0x0600: case 0x0601: case 0x0604: case 0x0C05: case 0x0805: case 0x0880:
        return "chipset";
    }
    if ((c >> 16) == 0x03) return "framebuffer";
    return "";
}

static int k_pci_next(int i, kdrv_pci_t *out, unsigned *cls)
{
    if (!pf) pci_walk();
    if (i < 0 || i >= npf) return 0;
    if (out) memcpy(out, &pf[i].d, sizeof *out);
    if (cls) *cls = pf[i].cls;
    return 1;
}
static unsigned k_pci_rd(const kdrv_pci_t *d, unsigned char off) { return pci_read32(d->bus, d->dev, d->fn, off); }
static void k_pci_wr(const kdrv_pci_t *d, unsigned char off, unsigned v) { pci_write32(d->bus, d->dev, d->fn, off, v); }
static unsigned k_pci_bar(const kdrv_pci_t *d, int i)
{
    /* a 64-bit memory BAR above 4 GB is out of reach without paging: move it */
    u32 lo = pci_read32(d->bus, d->dev, d->fn, (u8)(0x10 + i * 4));
    if (!(lo & 1) && ((lo >> 1) & 3) == 2 && i < 5 && pci_read32(d->bus, d->dev, d->fn, (u8)(0x14 + i * 4))) {
        u32 saved[2];
        if (!pci_bar_move_low((const pci_dev_t *)d, (u8)(0x10 + i * 4), saved)) return 0;
    }
    return pci_bar((const pci_dev_t *)d, i);
}
static int k_pci_bar_is_io(const kdrv_pci_t *d, int i) { return pci_bar_is_io((const pci_dev_t *)d, i); }
static void k_pci_master(const kdrv_pci_t *d) { pci_enable_bus_master((const pci_dev_t *)d); }

static drv_rec_t *loading;
static int k_pci_claim(const kdrv_pci_t *d)
{
    int bi;
    u32 cls = pci_read32(d->bus, d->dev, d->fn, 8);
    const char *w = who_drives((const pci_dev_t *)d, cls, &bi);
    if (w[0] && !(bi && !strcmp(w, "framebuffer"))) return -1;
    if (nclaim >= CLAIM_MAX) return -1;
    claims[nclaim].bus = d->bus; claims[nclaim].dev = d->dev; claims[nclaim].fn = d->fn;
    strncpy(claims[nclaim].name, loading ? loading->id : "module", 15);
    claims[nclaim].name[15] = 0;
    nclaim++;
    return 0;
}

/* --------------------------------------------------------- the rest ----- */
static void *k_malloc(unsigned n) { void *p = kmalloc(n); if (p) mem_disown(p); return p; }
static void  k_free(void *p) { kfree(p); }
static void *k_dma(unsigned n, unsigned a) { return net_alloc(n, a); }
static unsigned k_ms(void) { return timer_ms(); }
static void k_delay(unsigned ms) { net_delay(ms); }
static void k_udelay(unsigned us)
{
    /* port 0x80 takes about a microsecond on every PC */
    while (us--) __asm__ volatile("outb %%al, $0x80" ::: "memory");
}
static int k_msr_rd(unsigned m, unsigned o[2]) { return cpu_msr_rd(m, (u32 *)o); }
static int k_msr_wr(unsigned m, unsigned lo, unsigned hi) { return cpu_msr_wr(m, lo, hi); }
static void k_cpuid(unsigned leaf, unsigned sub, unsigned r[4])
{
    __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(sub));
}
static struct netif *k_net_register(const char *name, const kdrv_pci_t *pci, unsigned io, volatile unsigned *mmio)
{
    return net_register(name, (pci_dev_t *)pci, io, (volatile u32 *)mmio);
}
static int k_block_register(const char *name, unsigned ss, unsigned n, void *drv,
                            int (*rd)(struct block_dev *, unsigned, unsigned, void *),
                            int (*wr)(struct block_dev *, unsigned, unsigned, void *),
                            int (*sy)(struct block_dev *))
{
    return block_register(name, ss, n, drv, (block_io_fn)rd, (block_io_fn)wr, (block_sync_fn)sy);
}

static int (*sens_temp)(void), (*sens_power)(void);
static char sens_what[24];
static int k_cpu_sensor(const char *what, int (*t)(void), int (*p)(void))
{
    sens_temp = t; sens_power = p;
    strncpy(sens_what, what ? what : "", sizeof sens_what - 1);
    return 0;
}
int drv_sensor_temp(void)  { return sens_temp ? sens_temp() : -1; }
int drv_sensor_power(void) { return sens_power ? sens_power() : -1; }

static const kdrv_api_t kapi = {
    KDRV_ABI, sizeof(kdrv_api_t),
    k_log, k_malloc, k_free, k_dma, k_ms, k_delay, k_udelay,
    k_pci_next, k_pci_rd, k_pci_wr, k_pci_bar, k_pci_bar_is_io, k_pci_master, k_pci_claim,
    k_msr_rd, k_msr_wr, k_cpuid,
    k_net_register, pcm_add_module, pcm_gain_now, k_block_register, k_cpu_sensor,
};

/* ------------------------------------------------------------ loading -- */
static void meta_get(const char *meta, const char *key, char *out, int max)
{
    int kl = (int)strlen(key);
    out[0] = 0;
    for (const char *p = meta; p < meta + 256 && *p; ) {
        if (!strncmp(p, key, (u32)kl) && p[kl] == '=') {
            p += kl + 1;
            int i = 0;
            while (p < meta + 256 && *p && *p != '\n' && i < max - 1) out[i++] = *p++;
            out[i] = 0;
            return;
        }
        while (p < meta + 256 && *p && *p != '\n') p++;
        if (*p == '\n') p++;
    }
}

static void scpy(char *d, const char *s, int max) { strncpy(d, s, (u32)max - 1); d[max - 1] = 0; }

int drv_load(const char *path, char *msg, int max)
{
    char tmp[96];
    if (!msg) { msg = tmp; max = sizeof tmp; }
    msg[0] = 0;
    if (!recs) { recs = kmalloc(sizeof(drv_rec_t) * DRV_MAX); if (!recs) { scpy(msg, "no memory", max); return -1; } mem_disown(recs); memset(recs, 0, sizeof(drv_rec_t) * DRV_MAX); }
    if (!dlog) { dlog = kmalloc(DLOG_MAX); if (dlog) { mem_disown(dlog); dlog[0] = 0; } }
    if (!pf) pci_walk();
    file_t *f = fs_find(path);
    if (!f || !fs_load(f) || !f->data) { scpy(msg, "driver file not found", max); return -1; }
    if (f->size < PDRV_HDR + 48 || memcmp(f->data, PDRV_MAGIC, 6)) { scpy(msg, "not a PicoOS driver package", max); return -1; }
    const char *meta = f->data + 70;
    char id[24];
    meta_get(meta, "id", id, sizeof id);
    if (!id[0]) { scpy(msg, "driver package has no id", max); return -1; }
    for (int i = 0; i < nrec; i++)
        if (!strcmp(recs[i].id, id)) {
            if (recs[i].result > 0) { scpy(msg, "already running", max); return recs[i].result; }
            /* a second try (new hardware, a newer file): replace the record */
            for (int j = i; j < nrec - 1; j++) memcpy(&recs[j], &recs[j + 1], sizeof(drv_rec_t));
            nrec--;
            break;
        }
    if (nrec >= DRV_MAX) { scpy(msg, "too many drivers", max); return -1; }
    drv_rec_t *r = &recs[nrec];
    memset(r, 0, sizeof *r);
    scpy(r->id, id, sizeof r->id);
    meta_get(meta, "name", r->name, sizeof r->name);
    meta_get(meta, "ver", r->ver, sizeof r->ver);
    meta_get(meta, "cat", r->cat, sizeof r->cat);
    meta_get(meta, "match", r->match, sizeof r->match);
    scpy(r->file, path, sizeof r->file);

    u8 *base = 0; u32 entry = 0;
    int e = pico_load_image((const u8 *)f->data + PDRV_HDR, f->size - PDRV_HDR, &base, &entry);
    if (e) { scpy(msg, "driver image is damaged", max); r->result = -2; scpy(r->status, msg, sizeof r->status); nrec++; return -2; }
    k_log("driver: %s %s starting", r->id, r->ver);
    loading = r;
    int got = ((kdrv_entry_t)entry)(&kapi, r->status, sizeof r->status);
    loading = 0;
    r->status[sizeof r->status - 1] = 0;
    r->result = got;
    if (got <= 0) { kfree(base); r->base = 0; if (!r->status[0]) scpy(r->status, got == 0 ? "no matching hardware" : "failed", sizeof r->status); }
    else r->base = base;
    k_log("driver: %s -> %d (%s)", r->id, got, r->status);
    nrec++;
    scpy(msg, r->status, max);
    return got;
}

/* every .pdrv in Drivers/, at boot */
int drv_autoload(void)
{
    int ok = 0;
    char path[FS_NAMELEN];
    for (int i = 0; i < fs_count(); i++) {
        file_t *f = fs_at(i);
        if (!f || !f->used) continue;
        u32 n = strlen(f->name);
        if (n < 13 || strncmp(f->name, "Drivers/", 8) || strcmp(f->name + n - 5, ".pdrv")) continue;
        scpy(path, f->name, sizeof path);
        if (drv_load(path, 0, 0) > 0) ok++;
    }
    return ok;
}

/* "id|name|ver|cat|devices|status|file" */
static void cat_s(char *o, int max, int *at, const char *s) { while (*s && *at < max - 1) o[(*at)++] = *s++; o[*at] = 0; }
int drv_info(int i, char *o, int max)
{
    if (!o || max < 2) return 0;
    o[0] = 0;
    if (i < 0 || i >= nrec) return 0;
    drv_rec_t *r = &recs[i];
    char n[12]; int at = 0;
    cat_s(o, max, &at, r->id); cat_s(o, max, &at, "|");
    cat_s(o, max, &at, r->name); cat_s(o, max, &at, "|");
    cat_s(o, max, &at, r->ver); cat_s(o, max, &at, "|");
    cat_s(o, max, &at, r->cat); cat_s(o, max, &at, "|");
    if (r->result < 0) { cat_s(o, max, &at, "-"); utoa((u32)-r->result, n, 10); } else utoa((u32)r->result, n, 10);
    cat_s(o, max, &at, n); cat_s(o, max, &at, "|");
    cat_s(o, max, &at, r->status); cat_s(o, max, &at, "|");
    cat_s(o, max, &at, r->file);
    return 1;
}

/* "bb:dd.f|vvvv|dddd|cccccc|driver|b" (b = 1 built-in, 0 module/none) */
int hw_info(int i, char *o, int max)
{
    if (!o || max < 2) return 0;
    o[0] = 0;
    if (!pf) pci_walk();
    if (i < 0 || i >= npf) return 0;
    static const char hx[] = "0123456789abcdef";
    char t[40]; int k = 0;
    const pci_dev_t *d = &pf[i].d;
    u32 c = pf[i].cls >> 8;
    t[k++] = hx[d->bus >> 4]; t[k++] = hx[d->bus & 15]; t[k++] = ':';
    t[k++] = hx[d->dev >> 4]; t[k++] = hx[d->dev & 15]; t[k++] = '.'; t[k++] = hx[d->fn & 7]; t[k++] = '|';
    for (int s = 12; s >= 0; s -= 4) t[k++] = hx[(d->vendor >> s) & 15];
    t[k++] = '|';
    for (int s = 12; s >= 0; s -= 4) t[k++] = hx[(d->device >> s) & 15];
    t[k++] = '|';
    for (int s = 20; s >= 0; s -= 4) t[k++] = hx[(c >> s) & 15];
    t[k++] = '|'; t[k] = 0;
    int at = 0, bi;
    cat_s(o, max, &at, t);
    cat_s(o, max, &at, who_drives(d, pf[i].cls, &bi));
    cat_s(o, max, &at, bi ? "|1" : "|0");
    return 1;
}

int drv_count(void) { return nrec; }
const char *drv_log(void) { return dlog ? dlog : ""; }
