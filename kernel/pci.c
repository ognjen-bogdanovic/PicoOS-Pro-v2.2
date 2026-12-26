/* pci.c -- finding the hardware
 *
 * PicoOS has got away without this until now. The keyboard, the timer, the
 * serial port and the VGA card have all been at the same I/O addresses
 * since 1984, so the kernel could simply talk to them. A network card is
 * the first device with no fixed address: the firmware assigns it one at
 * boot, and where it lands depends on the machine, the slot and the day.
 *
 * So we have to ask. PCI configuration space is reachable through two I/O
 * ports -- write the address you want to 0xCF8, read the answer from 0xCFC
 * -- and every device on every bus can be enumerated by walking every
 * possible address and seeing what answers. There are 256 buses of 32
 * devices of 8 functions, which sounds enormous and takes a few
 * milliseconds, because a bus with nothing on it returns 0xFFFF for the
 * vendor immediately.
 *
 * Buses are found by following bridges. See pci_scan() below: it used to
 * look at bus 0 and 1 only, which is to say it never found the network
 * card in any machine built after about 2010.
 *
 * The first thing that actually needed this was not the network card but
 * the mouse: a USB mouse is behind a host controller whose address the
 * firmware hands out at boot, so before you can talk to the mouse you have
 * to find the controller, and before that you have to be able to ask the
 * bus what is on it.
 */

#include "pico.h"

#define CONFIG_ADDR 0xCF8
#define CONFIG_DATA 0xCFC

static inline u32 cfg_addr(u8 bus, u8 dev, u8 fn, u8 off)
{
    return 0x80000000u | ((u32)bus << 16) | ((u32)dev << 11)
         | ((u32)fn << 8) | (off & 0xFCu);
}

u32 pci_read32(u8 bus, u8 dev, u8 fn, u8 off)
{
    outl(CONFIG_ADDR, cfg_addr(bus, dev, fn, off));
    return inl(CONFIG_DATA);
}

u16 pci_read16(u8 bus, u8 dev, u8 fn, u8 off)
{
    u32 v = pci_read32(bus, dev, fn, off);
    return (u16)((v >> ((off & 2) * 8)) & 0xFFFF);
}

void pci_write32(u8 bus, u8 dev, u8 fn, u8 off, u32 val)
{
    outl(CONFIG_ADDR, cfg_addr(bus, dev, fn, off));
    outl(CONFIG_DATA, val);
}

void pci_write16(u8 bus, u8 dev, u8 fn, u8 off, u16 val)
{
    u32 v = pci_read32(bus, dev, fn, off);
    int shift = (off & 2) * 8;
    v = (v & ~(0xFFFFu << shift)) | ((u32)val << shift);
    pci_write32(bus, dev, fn, off, v);
}

/* ---- which buses exist ----------------------------------------------
 *
 * Very little on a machine built this century is on bus 0. The chipset
 * hangs a PCIe root port off it, and everything behind that port -- the
 * onboard network card, the USB controller, the M.2 slot -- answers on a
 * bus number the firmware invented at boot, which cannot be guessed and
 * differs between two otherwise identical machines.
 *
 * Bridges know the answer. A PCI-to-PCI bridge carries the number of the
 * bus on its far side in its configuration space, so finding every bus is
 * a matter of starting at 0 and asking each bridge where it leads. The
 * list grows while it is being walked, which is the whole of the
 * algorithm; the bound on it is only there so a bridge that lies cannot
 * send us round for ever.
 */
#define MAX_BUS 32
static u8  bus_list[MAX_BUS];
static int bus_count;
static int bus_scanned;

void pci_scan(void)
{
    if (bus_scanned) return;
    bus_scanned = 1;
    bus_count   = 0;
    bus_list[bus_count++] = 0;

    for (int i = 0; i < bus_count && bus_count < MAX_BUS; i++) {
        u8 bus = bus_list[i];
        for (u8 dev = 0; dev < 32; dev++) {
            for (u8 fn = 0; fn < 8; fn++) {
                u32 id = pci_read32(bus, dev, fn, 0x00);
                if ((id & 0xFFFF) == 0xFFFF) {
                    if (fn == 0) break;          /* nothing here at all */
                    continue;
                }
                u32 c = pci_read32(bus, dev, fn, 0x08);
                if ((u8)(c >> 24) != 0x06) continue;         /* not a bridge */
                if ((u8)(c >> 16) != 0x04) continue;         /* not pci-to-pci */

                u8 sec = (u8)(pci_read32(bus, dev, fn, 0x18) >> 8);
                if (!sec || sec == 0xFF) continue;

                int seen = 0;
                for (int k = 0; k < bus_count; k++)
                    if (bus_list[k] == sec) { seen = 1; break; }
                if (!seen && bus_count < MAX_BUS) bus_list[bus_count++] = sec;
            }
        }
    }
}

int pci_bus_count(void) { pci_scan(); return bus_count; }
u8  pci_bus_at(int i)
{
    pci_scan();
    return (i >= 0 && i < bus_count) ? bus_list[i] : 0;
}

/* Look for one particular chip. Returns 1 and fills in `out` if it is
 * there, on any bus the scan found. */
int pci_find(u16 vendor, u16 device, pci_dev_t *out)
{
    pci_scan();
    for (int bi = 0; bi < bus_count; bi++) {
        u8 bus = bus_list[bi];
        for (u8 dev = 0; dev < 32; dev++) {
            for (u8 fn = 0; fn < 8; fn++) {
                u32 id = pci_read32((u8)bus, dev, fn, 0x00);
                if ((id & 0xFFFF) == 0xFFFF) {
                    if (fn == 0) break;     /* no device here at all */
                    continue;
                }
                if ((id & 0xFFFF) != vendor) continue;
                if ((id >> 16) != device) continue;

                out->bus = (u8)bus;
                out->dev = dev;
                out->fn  = fn;
                out->vendor = vendor;
                out->device = device;
                return 1;
            }
        }
    }
    return 0;
}

/* Base address register: the low bits are flags, not address. Bit 0 says
 * whether this is I/O space or memory space. */
u32 pci_bar(const pci_dev_t *d, int index)
{
    u32 v = pci_read32(d->bus, d->dev, d->fn, (u8)(0x10 + index * 4));
    return (v & 1) ? (v & ~0x3u) : (v & ~0xFu);
}

int pci_bar_is_io(const pci_dev_t *d, int index)
{
    return pci_read32(d->bus, d->dev, d->fn, (u8)(0x10 + index * 4)) & 1;
}

u8 pci_irq(const pci_dev_t *d)
{
    return (u8)(pci_read32(d->bus, d->dev, d->fn, 0x3C) & 0xFF);
}

/* A card cannot write to memory on its own until someone says it may.
 * Forgetting this is the classic way to end up with a driver that
 * transmits perfectly and never receives anything. */
void pci_enable_bus_master(const pci_dev_t *d)
{
    u16 cmd = pci_read16(d->bus, d->dev, d->fn, 0x04);
    cmd |= (1 << 0)     /* respond to I/O space   */
         | (1 << 1)     /* respond to memory space */
         | (1 << 2);    /* act as a bus master     */
    pci_write16(d->bus, d->dev, d->fn, 0x04, cmd);
}

/* Find the Nth device of a given class. USB controllers are all class 0x0C
 * subclass 0x03, and the programming interface byte says which kind:
 * 0x00 UHCI, 0x10 OHCI, 0x20 EHCI, 0x30 xHCI. Pass progif 0xFF for "any".
 */
int pci_find_class(u8 cls, u8 sub, u8 progif, int index, pci_dev_t *out)
{
    int seen = 0;
    pci_scan();
    for (int bi = 0; bi < bus_count; bi++) {
        u8 bus = bus_list[bi];
        for (u8 dev = 0; dev < 32; dev++) {
            for (u8 fn = 0; fn < 8; fn++) {
                u32 id = pci_read32((u8)bus, dev, fn, 0x00);
                if ((id & 0xFFFF) == 0xFFFF) {
                    if (fn == 0) break;
                    continue;
                }
                u32 c = pci_read32((u8)bus, dev, fn, 0x08);
                if ((u8)(c >> 24) != cls) continue;
                if ((u8)(c >> 16) != sub) continue;
                if (progif != 0xFF && (u8)(c >> 8) != progif) continue;
                if (seen++ != index) continue;

                out->bus = (u8)bus;
                out->dev = dev;
                out->fn  = fn;
                out->vendor = (u16)(id & 0xFFFF);
                out->device = (u16)(id >> 16);
                return 1;
            }
        }
    }
    return 0;
}

/* ---- moving a 64-bit BAR below 4 GB ---------------------------------
 *
 * This kernel runs 32-bit with paging off, so it can only reach memory
 * mapped I/O under 4 GB. Some UEFI firmware (and OVMF under QEMU) places
 * 64-bit BARs above 4 GB, which used to make the device simply unusable.
 *
 * We give such a BAR a new home below 4 GB, chosen carefully:
 *   - on bus 0: only in a free gap *between* the ranges the firmware
 *     already assigned, so the address is inside the host bridge window;
 *   - behind a bridge: only inside that bridge's memory window.
 * The caller must check that the device answers at the new address and
 * call pci_bar_restore() if it does not.
 */
#define PCI_MAXR 128
typedef struct { u32 a, e; } prange_t;           /* [a, e) */
static prange_t pr[PCI_MAXR];
static int npr;

static void pr_add(u32 a, u32 e)
{
    if (e > a && npr < PCI_MAXR) { pr[npr].a = a; pr[npr].e = e; npr++; }
}

/* size of one memory BAR; decode must already be off */
static u32 bar_size(u8 b, u8 d, u8 f, u8 off)
{
    u32 lo = pci_read32(b, d, f, off);
    pci_write32(b, d, f, off, 0xFFFFFFFFu);
    u32 m = pci_read32(b, d, f, off) & ~0xFu;
    pci_write32(b, d, f, off, lo);
    return m ? (~m + 1) : 0;
}

/* every memory range below 4 GB the firmware handed out, except the
 * window of bridge `skip` (the one our device sits behind) */
static void collect_ranges(int sb, int sd, int sf)
{
    npr = 0;
    for (int bi = 0; bi < bus_count; bi++) {
        u8 bus = bus_list[bi];
        for (u8 dev = 0; dev < 32; dev++) {
            for (u8 fn = 0; fn < 8; fn++) {
                u32 id = pci_read32(bus, dev, fn, 0x00);
                if ((id & 0xFFFF) == 0xFFFF) { if (fn == 0) break; continue; }
                u8 hdr = (u8)((pci_read32(bus, dev, fn, 0x0C) >> 16) & 0x7F);
                int nb = hdr == 0 ? 6 : hdr == 1 ? 2 : 0;
                u16 cmd = pci_read16(bus, dev, fn, 0x04);
                pci_write16(bus, dev, fn, 0x04, (u16)(cmd & ~3u));
                for (int i = 0; i < nb; i++) {
                    u8 off = (u8)(0x10 + i * 4);
                    u32 v = pci_read32(bus, dev, fn, off);
                    if (v & 1) continue;                    /* I/O space */
                    int is64 = ((v >> 1) & 3) == 2;
                    u32 hi = is64 ? pci_read32(bus, dev, fn, (u8)(off + 4)) : 0;
                    u32 a = v & ~0xFu;
                    if (!hi && a) {
                        u32 sz = bar_size(bus, dev, fn, off);
                        u32 e = a + sz; if (e < a) e = 0xFFFFFFFFu;
                        pr_add(a, e);
                    }
                    if (is64) i++;
                }
                pci_write16(bus, dev, fn, 0x04, cmd);
                if (hdr == 1 && !(bus == sb && dev == sd && fn == sf)) {
                    u32 w = pci_read32(bus, dev, fn, 0x20);
                    u32 wb = (w & 0xFFF0u) << 16, wl = (w & 0xFFF00000u) | 0xFFFFFu;
                    if (wl > wb) pr_add(wb, wl + 1 ? wl + 1 : 0xFFFFFFFFu);
                    u32 p = pci_read32(bus, dev, fn, 0x24);
                    if (!pci_read32(bus, dev, fn, 0x28) && !pci_read32(bus, dev, fn, 0x2C)) {
                        u32 pb = (p & 0xFFF0u) << 16, pl = (p & 0xFFF00000u) | 0xFFFFFu;
                        if (pl > pb) pr_add(pb, pl + 1 ? pl + 1 : 0xFFFFFFFFu);
                    }
                }
            }
        }
    }
}

/* lowest size-aligned gap of `size` bytes inside [lo, hi) */
static u32 find_gap(u32 lo, u32 hi, u32 size)
{
    u32 c = (lo + size - 1) & ~(size - 1);
    for (int guard = 0; guard < 4 * PCI_MAXR; guard++) {
        if (c < lo || c + size < c || c + size > hi) return 0;
        int moved = 0;
        for (int i = 0; i < npr; i++)
            if (c < pr[i].e && c + size > pr[i].a) {
                u32 n = (pr[i].e + size - 1) & ~(size - 1);
                if (n <= c) return 0;
                c = n; moved = 1;
            }
        if (!moved) return c;
    }
    return 0;
}

/* a size-aligned free address below 4 GB for a memory BAR of `size` bytes
 * on device d: on bus 0 between the ranges the firmware assigned, behind a
 * bridge inside that bridge's (non-prefetchable) memory window; 0 = none */
static u32 low_home(const pci_dev_t *d, u32 size)
{
    if (size < 16 || size > 0x10000000u || (size & (size - 1))) return 0;
    u32 glo = 0, ghi = 0;
    if (d->bus == 0) {
        collect_ranges(-1, -1, -1);
        glo = 0xFFFFFFFFu;
        for (int i = 0; i < npr; i++) {
            if (pr[i].a < 0x01000000u) continue;
            if (pr[i].a < glo) glo = pr[i].a;
            if (pr[i].e > ghi && pr[i].e <= 0xFEC00000u) ghi = pr[i].e;
        }
        bootinfo_t *bi = bootinfo();
        if (bi && bi->heap_base + bi->heap_size > glo) glo = bi->heap_base + bi->heap_size;
        if (bi && bi->heap2_size && bi->heap2_base + bi->heap2_size > glo) glo = bi->heap2_base + bi->heap2_size;
    } else {
        /* the bridge leading to our bus: stay inside its window */
        for (int bi = 0; bi < bus_count && !ghi; bi++)
            for (u8 dv = 0; dv < 32 && !ghi; dv++)
                for (u8 fn = 0; fn < 8; fn++) {
                    u8 b = bus_list[bi];
                    u32 id = pci_read32(b, dv, fn, 0x00);
                    if ((id & 0xFFFF) == 0xFFFF) { if (fn == 0) break; continue; }
                    if ((u8)((pci_read32(b, dv, fn, 0x0C) >> 16) & 0x7F) != 1) continue;
                    if ((u8)(pci_read32(b, dv, fn, 0x18) >> 8) != d->bus) continue;
                    u32 w = pci_read32(b, dv, fn, 0x20);
                    u32 wb = (w & 0xFFF0u) << 16, wl = (w & 0xFFF00000u) | 0xFFFFFu;
                    if (wl > wb && wl < 0xFEC00000u) { glo = wb; ghi = wl + 1; collect_ranges(b, dv, fn); }
                    break;
                }
    }
    return ghi > glo ? find_gap(glo, ghi, size) : 0;
}

u32 pci_bar_move_low(const pci_dev_t *d, u8 off, u32 saved[2])
{
    pci_scan();
    u32 lo = pci_read32(d->bus, d->dev, d->fn, off);
    if ((lo & 1) || ((lo >> 1) & 3) != 2) return 0;    /* not a 64-bit memory BAR */
    u32 hi = pci_read32(d->bus, d->dev, d->fn, (u8)(off + 4));
    if (!hi) return 0;                                   /* already reachable */
    saved[0] = lo; saved[1] = hi;

    u32 f = irq_save();
    u16 cmd = pci_read16(d->bus, d->dev, d->fn, 0x04);
    pci_write16(d->bus, d->dev, d->fn, 0x04, (u16)(cmd & ~3u));
    pci_write32(d->bus, d->dev, d->fn, (u8)(off + 4), 0xFFFFFFFFu);
    u32 size = bar_size(d->bus, d->dev, d->fn, off);
    u32 mhi = pci_read32(d->bus, d->dev, d->fn, (u8)(off + 4));
    pci_write32(d->bus, d->dev, d->fn, (u8)(off + 4), hi);
    u32 where = mhi == 0xFFFFFFFFu ? low_home(d, size) : 0;
    if (where) {
        pci_write32(d->bus, d->dev, d->fn, off, where | (lo & 0xFu));
        pci_write32(d->bus, d->dev, d->fn, (u8)(off + 4), 0);
    }
    pci_write16(d->bus, d->dev, d->fn, 0x04, cmd);
    irq_restore(f);
    return where;
}

/* A memory BAR the firmware never assigned (address 0) -- for instance the
 * HDMI audio function of an NVIDIA card that the BIOS kept hidden until
 * pci_nvidia_hda_enable() switched it on. Gives it a home below 4 GB.
 * saved[] receives the old value for pci_bar_restore(). */
u32 pci_bar_assign(const pci_dev_t *d, u8 off, u32 saved[2])
{
    pci_scan();
    u32 lo = pci_read32(d->bus, d->dev, d->fn, off);
    if (lo & 1) return 0;                                /* I/O BAR */
    int is64 = ((lo >> 1) & 3) == 2;
    u32 hi = is64 ? pci_read32(d->bus, d->dev, d->fn, (u8)(off + 4)) : 0;
    if ((lo & ~0xFu) || hi) return 0;                    /* already has an address */
    saved[0] = lo; saved[1] = hi;
    u32 f = irq_save();
    u16 cmd = pci_read16(d->bus, d->dev, d->fn, 0x04);
    pci_write16(d->bus, d->dev, d->fn, 0x04, (u16)(cmd & ~3u));
    u32 size = bar_size(d->bus, d->dev, d->fn, off);
    u32 where = low_home(d, size);
    if (where) {
        pci_write32(d->bus, d->dev, d->fn, off, where | (lo & 0xFu));
        if (is64) pci_write32(d->bus, d->dev, d->fn, (u8)(off + 4), 0);
    }
    pci_write16(d->bus, d->dev, d->fn, 0x04, cmd);
    irq_restore(f);
    return where;
}

/* ---- extended configuration space (PCI Express ECAM) -----------------
 *
 * Port 0xCF8 only reaches the first 256 bytes of a device's configuration.
 * PCI Express devices have 4 KB, reachable as plain memory at the address
 * the ACPI MCFG table gives. Paging is off, so an MCFG base below 4 GB is
 * simply a pointer. The first function the table covers is read both ways
 * and must agree before the window is trusted. */
static u32 ecam_base;
static u8 ecam_first, ecam_last;
static int ecam_probed;

static void ecam_probe(void)
{
    if (ecam_probed) return;
    ecam_probed = 1;
    const u8 *t = (const u8 *)acpi_table("MCFG");
    if (!t || memcmp(t, "MCFG", 4)) return;
    u32 len = *(const u32 *)(t + 4);
    if (len > 4096) len = 4096;
    for (u32 o = 44; o + 16 <= len; o += 16) {
        u32 lo = *(const u32 *)(t + o), hi = *(const u32 *)(t + o + 4);
        u16 seg = *(const u16 *)(t + o + 8);
        u8 first = t[o + 10], last = t[o + 11];
        if (hi || seg || !lo || last < first) continue;
        if (lo + (((u32)last - first + 1) << 20) < lo) continue;   /* wraps past 4 GB */
        u32 via_port = pci_read32(first, 0, 0, 0);
        u32 via_mem = *(volatile u32 *)lo;
        if (via_port != via_mem || (via_port & 0xFFFF) == 0xFFFF) continue;
        ecam_base = lo; ecam_first = first; ecam_last = last;
        kprintf("PCIe: extended config space at %x, buses %d-%d\n", lo, first, last);
        return;
    }
}

static volatile u32 *ecam_at(u8 bus, u8 dev, u8 fn, u16 off)
{
    ecam_probe();
    if (!ecam_base || bus < ecam_first || bus > ecam_last || dev > 31 || fn > 7 || off > 0xFFC || (off & 3))
        return 0;
    return (volatile u32 *)(ecam_base + ((u32)(bus - ecam_first) << 20) + ((u32)dev << 15) + ((u32)fn << 12) + off);
}

int pci_ext_read32(u8 bus, u8 dev, u8 fn, u16 off, u32 *out)
{
    volatile u32 *p = ecam_at(bus, dev, fn, off);
    if (!p) return 0;
    *out = *p;
    return 1;
}

int pci_ext_write32(u8 bus, u8 dev, u8 fn, u16 off, u32 val)
{
    volatile u32 *p = ecam_at(bus, dev, fn, off);
    if (!p) return 0;
    *p = val;
    return 1;
}

/* ---- the HDMI/DisplayPort audio function of NVIDIA cards ---------------
 *
 * Every NVIDIA graphics card since about 2010 (GeForce 320M onwards, so a
 * GTX 1080 too) carries its own HD Audio controller as PCI function 1 of
 * the card: that is how sound reaches an HDMI or DisplayPort monitor. Some
 * firmware keeps that function switched off, and then it simply is not on
 * the bus. Bit 25 of register 0x488 in the card's extended configuration
 * space turns it on (the same switch other systems use; NVIDIA documents
 * nothing here). Returns how many cards were switched on. */
int pci_nvidia_hda_enable(void)
{
    int n = 0;
    ecam_probe();                       /* logs the window once, card or not */
    for (int i = 0; i < 8; i++) {
        pci_dev_t g;
        if (!pci_find_class(0x03, 0x00, 0xFF, i, &g)) break;
        if (g.vendor != 0x10DE || g.fn != 0 || g.device < 0x08A0) continue;
        u32 v;
        if (!pci_ext_read32(g.bus, g.dev, 0, 0x488, &v) || v == 0xFFFFFFFFu) continue;
        if (v & (1u << 25)) continue;
        pci_ext_write32(g.bus, g.dev, 0, 0x488, v | (1u << 25));
        kprintf("NVIDIA %x: HDMI/DisplayPort audio function switched on\n", g.device);
        n++;
    }
    return n;
}

void pci_bar_restore(const pci_dev_t *d, u8 off, const u32 saved[2])
{
    u32 f = irq_save();
    u16 cmd = pci_read16(d->bus, d->dev, d->fn, 0x04);
    pci_write16(d->bus, d->dev, d->fn, 0x04, (u16)(cmd & ~3u));
    pci_write32(d->bus, d->dev, d->fn, off, saved[0]);
    pci_write32(d->bus, d->dev, d->fn, (u8)(off + 4), saved[1]);
    pci_write16(d->bus, d->dev, d->fn, 0x04, cmd);
    irq_restore(f);
}

/* The memory BAR of any device that contains physical address `addr`
 * (the screen's framebuffer, for write-combining). Sized with memory
 * decoding switched off so the live framebuffer never moves. */
int pci_bar_containing(u32 addr, u32 *base, u32 *size)
{
    pci_scan();
    for (int bi = 0; bi < bus_count; bi++) {
        u8 bus = bus_list[bi];
        for (u8 dev = 0; dev < 32; dev++)
            for (u8 fn = 0; fn < 8; fn++) {
                u32 id = pci_read32(bus, dev, fn, 0);
                if ((id & 0xFFFF) == 0xFFFF) { if (!fn) break; continue; }
                u8 hdr = (u8)(pci_read32(bus, dev, fn, 0x0C) >> 16);
                if ((hdr & 0x7F) != 0) { if (!fn && !(hdr & 0x80)) break; continue; }
                for (u8 off = 0x10; off <= 0x24; off += 4) {
                    u32 lo = pci_read32(bus, dev, fn, off);
                    if (lo & 1) continue;
                    int is64 = ((lo >> 1) & 3) == 2;
                    u32 hi = is64 && off < 0x24 ? pci_read32(bus, dev, fn, (u8)(off + 4)) : 0;
                    u32 b = lo & ~0xFu;
                    if (!hi && b && addr >= b) {
                        u32 f = irq_save();
                        u16 cmd = pci_read16(bus, dev, fn, 0x04);
                        pci_write16(bus, dev, fn, 0x04, (u16)(cmd & ~2u));
                        u32 sz = bar_size(bus, dev, fn, off);
                        pci_write16(bus, dev, fn, 0x04, cmd);
                        irq_restore(f);
                        if (sz && addr - b < sz) { *base = b; *size = sz; return 1; }
                    }
                    if (is64) off += 4;
                }
                if (!fn && !(hdr & 0x80)) break;
            }
    }
    return 0;
}


/* `pci` command: every function on every bus, two per line. */
void pci_dump(void (*out)(const char *line))
{
    char l[110]; int half = 0;
    pci_scan();
    l[0] = 0;
    for (int bi = 0; bi < bus_count; bi++) {
        for (u8 dev = 0; dev < 32; dev++) {
            for (u8 fn = 0; fn < 8; fn++) {
                u8 bus = bus_list[bi];
                u32 id = pci_read32(bus, dev, fn, 0x00);
                if ((id & 0xFFFF) == 0xFFFF) { if (fn == 0) break; continue; }
                u32 c = pci_read32(bus, dev, fn, 0x08);
                u32 b0 = pci_read32(bus, dev, fn, 0x10);
                char e[56], t[12]; e[0] = 0;
                static const char hx[] = "0123456789abcdef";
                #define H2(v) do { t[0]=hx[((v)>>4)&15]; t[1]=hx[(v)&15]; t[2]=0; strncat(e,t,sizeof e); } while (0)
                H2(bus); strncat(e, ":", sizeof e); H2(dev); strncat(e, ".", sizeof e);
                t[0] = hx[fn & 7]; t[1] = 0; strncat(e, t, sizeof e); strncat(e, " ", sizeof e);
                utoa(id & 0xFFFF, t, 16); for (int k = (int)strlen(t); k < 4; k++) strncat(e, "0", sizeof e); strncat(e, t, sizeof e);
                strncat(e, ":", sizeof e);
                utoa(id >> 16, t, 16); for (int k = (int)strlen(t); k < 4; k++) strncat(e, "0", sizeof e); strncat(e, t, sizeof e);
                strncat(e, " ", sizeof e);
                { u32 cc = c >> 24, ss = (c >> 16) & 0xFF, pp = (c >> 8) & 0xFF; H2(cc); strncat(e, ".", sizeof e); H2(ss); strncat(e, ".", sizeof e); H2(pp); }
                strncat(e, " b0=", sizeof e);
                utoa(b0, t, 16); strncat(e, t, sizeof e);
                #undef H2
                if (!half) { l[0] = 0; strncat(l, e, sizeof l); half = 1; }
                else {
                    for (int k = (int)strlen(l); k < 50; k++) strncat(l, " ", sizeof l);
                    strncat(l, e, sizeof l); out(l); half = 0;
                }
            }
        }
    }
    if (half) out(l);
}


/* ---- an integrated device whose BAR the firmware left at 0 ------------------
 * Intel "Serial IO" (the I2C controllers behind a laptop touchpad) can be left
 * in PCI mode with its BAR empty: the firmware expects the operating system to
 * place it, as Windows and Linux do. Without that the device answers nothing.
 *
 * Where to put it? Integrated PCH devices decode their own BAR, and anything
 * above the installed memory that no other device claims travels to the PCH, so
 * an address next to what the firmware already placed should do. We look at every
 * 64-bit BAR on the machine and every bridge's prefetchable window. A BAR is
 * aligned to its own size, so its lowest set bit says how large it can be at most:
 * that bounds where each neighbour ends without having to size (and so disturb)
 * it. The caller checks that the device really answers there and, if not, asks
 * for the next attempt. */
static void high_range(const pci_dev_t *self, u64 *lowest, u64 *end)
{
    u64 lo_b = ~0ull, top = 0;
    for (int bi = 0; bi < bus_count; bi++)
        for (u8 dev = 0; dev < 32; dev++)
            for (u8 fn = 0; fn < 8; fn++) {
                u8 bus = bus_list[bi];
                u32 id = pci_read32(bus, dev, fn, 0x00);
                if ((id & 0xFFFF) == 0xFFFF) { if (fn == 0) break; continue; }
                if (bus == self->bus && dev == self->dev && fn == self->fn) continue;   /* not ourselves */
                int hdr = (int)((pci_read32(bus, dev, fn, 0x0C) >> 16) & 0x7F);
                int nbars = hdr == 0 ? 6 : hdr == 1 ? 2 : 0;
                for (int i = 0; i < nbars; i++) {
                    u32 lo = pci_read32(bus, dev, fn, (u8)(0x10 + 4 * i));
                    if (lo & 1) continue;
                    if (((lo >> 1) & 3) == 2) {
                        u32 hi = pci_read32(bus, dev, fn, (u8)(0x14 + 4 * i));
                        u64 b = ((u64)hi << 32) | (lo & ~0xFull);
                        if (b >= 0x100000000ull && hi != 0xFFFFFFFFu) {
                            /* A BAR is at most as big as its alignment. But a BAR at 0x60_0000_0000 is
                             * aligned to 128 GB and is certainly not that big: assume 256 MB at most
                             * (the largest a laptop's integrated devices have). */
                            u64 sz_max = b & (~b + 1);
                            if (sz_max > 0x10000000ull) sz_max = 0x10000000ull;
                            u64 e = b + sz_max;
                            if (b < lo_b) lo_b = b;
                            if (e > top) top = e;
                        }
                        i++;
                    }
                }
                if (hdr == 1) {                                      /* bridge: prefetchable window */
                    u32 w = pci_read32(bus, dev, fn, 0x24);
                    u32 bu = pci_read32(bus, dev, fn, 0x28), lu = pci_read32(bus, dev, fn, 0x2C);
                    u64 b = ((u64)bu << 32) | (u64)(w & 0xFFF0u) << 16;
                    u64 l = ((u64)lu << 32) | (u64)(w >> 16 & 0xFFF0u) << 16 | 0xFFFFF;
                    if (l >= b && l < (1ull << 39) && l >= 0x100000000ull && l + 1 > top) top = l + 1;   /* ignore nonsense windows */
                    if (l >= b && l < (1ull << 39) && b >= 0x100000000ull && b < lo_b) lo_b = b;
                }
            }
    *lowest = lo_b; *end = top;
}

/* Place memory BAR `index` of a device at the attempt-th candidate address:
 * 0 right after the neighbours, 1..3 further above, 4 below them. Returns the
 * address (0 = none left to try). Decoding is switched on. */
static u32 dbg_mlo, dbg_mhi; static u64 dbg_size, dbg_end, dbg_low;
void pci_last_sizing(u32 *lo, u32 *hi, u64 *size, u64 *end, u64 *lowest) { *lo = dbg_mlo; *hi = dbg_mhi; *size = dbg_size; *end = dbg_end; *lowest = dbg_low; }

u64 pci_place_bar64(const pci_dev_t *d, int index, int attempt, u32 *size_out)
{
    u8 b = d->bus, dv = d->dev, f = d->fn, off = (u8)(0x10 + 4 * index);
    u32 lo = pci_read32(b, dv, f, off);
    if (lo & 1) return 0;
    int is64 = ((lo >> 1) & 3) == 2;
    if (!is64) return 0;

    /* Look at the neighbours FIRST: while this device is being sized its own BAR
     * reads as all ones, which must not be mistaken for "the highest address". */
    u64 lowest, end;
    high_range(d, &lowest, &end);

    u16 cmd = pci_read16(b, dv, f, 0x04);
    pci_write16(b, dv, f, 0x04, (u16)(cmd & ~7u));          /* stop decoding while sizing */
    u32 slo = pci_read32(b, dv, f, off), shi = pci_read32(b, dv, f, (u8)(off + 4));
    pci_write32(b, dv, f, off, 0xFFFFFFFFu);
    pci_write32(b, dv, f, (u8)(off + 4), 0xFFFFFFFFu);
    u32 mlo = pci_read32(b, dv, f, off), mhi = pci_read32(b, dv, f, (u8)(off + 4));
    u64 mask = ((u64)mhi << 32) | (mlo & ~0xFull);
    /* The size is the lowest writable address bit. (A chip does not implement all 64
     * bits: the upper dword may read 0x7F, not 0xFFFFFFFF, so "~mask + 1" would be wrong.) */
    u64 size = mask & (~mask + 1);
    dbg_mlo = mlo; dbg_mhi = mhi; dbg_size = size; dbg_end = end; dbg_low = lowest;
    u64 addr = 0;
    if (size >= 0x100 && size <= 0x1000000 && end) {
        static const u64 up[4] = { 0, 0x1000000, 0x10000000, 0x40000000 };   /* 0, +16 MB, +256 MB, +1 GB */
        if (attempt < 4)       addr = ((end + up[attempt]) + size - 1) & ~(size - 1);
        else if (attempt == 4 && lowest > 0x100000000ull + 0x1000000) addr = ((lowest - 0x100000) & ~(size - 1));
        if (addr >= (1ull << 39)) addr = 0;
    }
    if (addr) {
        pci_write32(b, dv, f, off, (u32)addr | (slo & 0xF));
        pci_write32(b, dv, f, (u8)(off + 4), (u32)(addr >> 32));
    } else {                                                /* put things back */
        pci_write32(b, dv, f, off, slo);
        pci_write32(b, dv, f, (u8)(off + 4), shi);
    }
    pci_write16(b, dv, f, 0x04, (u16)(cmd | (addr ? 6 : 0)));   /* memory + bus master */
    if (size_out) *size_out = (u32)size;
    return addr;
}
