/* pci_place_bar64(): an I2C controller whose BAR the firmware left at 0, on a bus
 * laid out like the Alder Lake-N laptop (neighbours at 0x60_0110_0000 and up). */
#include "pico.h"
#include <assert.h>
static int bus_count = 2; static u8 bus_list[2] = {0, 1};
typedef struct { int bus, dev, fn; u32 cfg[64]; u64 size; int is_bridge; } fdev_t;
static fdev_t devs[16]; static int ndevs;
static fdev_t *find(int b, int d, int f) { for (int i = 0; i < ndevs; i++) if (devs[i].bus == b && devs[i].dev == d && devs[i].fn == f) return &devs[i]; return 0; }
static u32 pci_read32(u8 b, u8 d, u8 f, u8 off) { fdev_t *x = find(b, d, f); return x ? x->cfg[off / 4] : 0xFFFFFFFFu; }
static void pci_write32(u8 b, u8 d, u8 f, u8 off, u32 v) {
    fdev_t *x = find(b, d, f); if (!x) return;
    int i = off / 4;
    if (i >= 4 && i <= 9 && x->size) {                      /* BARs: size mask behaviour */
        if (v == 0xFFFFFFFFu) { x->cfg[i] = (i == 4) ? (u32)~(x->size - 1) | (x->cfg[i] & 0xF) : (u32)(~(x->size - 1) >> 32) & 0x7F; return; }      /* only 39 address bits exist */
    }
    x->cfg[i] = v;
}
static u16 pci_read16(u8 b, u8 d, u8 f, u8 off) { return (u16)(pci_read32(b, d, f, off) >> ((off & 2) * 8)); }
static void pci_write16(u8 b, u8 d, u8 f, u8 off, u16 v) {
    u32 o = pci_read32(b, d, f, off), s = (off & 2) * 8; o = (o & ~(0xFFFFu << s)) | ((u32)v << s); pci_write32(b, d, f, off, o);
}
#include "pci_assign_extract.h"
static void add(int b, int d, int f, u32 id, u32 cls, u64 bar, u64 size, int is64) {
    fdev_t *x = &devs[ndevs++]; memset(x, 0, sizeof *x); x->bus = b; x->dev = d; x->fn = f; x->size = size;
    x->cfg[0] = id; x->cfg[2] = cls; x->cfg[3] = 0;
    x->cfg[4] = (u32)bar | (is64 ? 4 : 0); x->cfg[5] = (u32)(bar >> 32);
}
int main(void) {
    add(0, 2, 0, 0x46d38086, 0x03000000, 0x6000000000ull, 0x1000000, 1);        /* the GPU: aligned to 128 GB */
    add(0, 4, 0, 0x461d8086, 0x11800000, 0x6001100000ull, 0x10000, 1);
    add(0, 13, 0, 0x464e8086, 0x0c033000, 0x6001140000ull, 0x10000, 1);
    add(0, 8, 0, 0x467e8086, 0x08800000, 0x6001161000ull, 0x1000, 1);
    add(0, 0x15, 0, 0x54e88086, 0x0c800000, 0, 0x1000, 1);       /* the controller with the empty BAR */
    add(0, 0x15, 1, 0x54e98086, 0x0c800000, 0, 0x1000, 1);
    add(0, 0x1d, 0, 0x54b08086, 0x06040000, 0, 0, 0);            /* a bridge ... */
    devs[ndevs-1].cfg[3] = 1u << 16;                             /* header type 1 */
    devs[ndevs-1].cfg[9] = 0x7ff17ff1u; devs[ndevs-1].cfg[10] = 0; devs[ndevs-1].cfg[11] = 0;   /* no useful prefetch window */
    add(1, 0, 0, 0x6a011cc4, 0x01080200, 0x70400000ull, 0x4000, 1);

    pci_dev_t d = { .bus = 0, .dev = 0x15, .fn = 0, .vendor = 0x8086 };
    u32 sz = 0;
    u64 a = pci_place_bar64(&d, 0, 0, &sz);
    printf("attempt 0 -> %llx size %x\n", (unsigned long long)a, sz);
    assert(a == 0x6010000000ull);                                /* 256 MB behind the GPU's BAR, behind all the rest */
    assert((a & 0xFFF) == 0 && sz == 0x1000);
    assert(pci_read32(0, 0x15, 0, 0x10) == ((u32)a | 4) && pci_read32(0, 0x15, 0, 0x14) == (u32)(a >> 32));
    assert((pci_read16(0, 0x15, 0, 0x04) & 6) == 6);             /* memory + bus master on */

    u64 a1 = pci_place_bar64(&d, 0, 1, &sz);                     /* retry: our own old spot does not count */
    u64 a2 = pci_place_bar64(&d, 0, 2, &sz);
    u64 a3 = pci_place_bar64(&d, 0, 3, &sz);
    u64 a4 = pci_place_bar64(&d, 0, 4, &sz);                     /* below the neighbours */
    printf("attempts 1..4 -> %llx %llx %llx %llx\n", (unsigned long long)a1, (unsigned long long)a2, (unsigned long long)a3, (unsigned long long)a4);
    assert(a1 == 0x6011000000ull && a2 == 0x6020000000ull && a3 == 0x6050000000ull);
    assert(a4 == 0x5FFFF00000ull);
    assert(pci_place_bar64(&d, 0, 5, &sz) == 0);                 /* nothing left to try */

    pci_dev_t d2 = { .bus = 0, .dev = 0x15, .fn = 1, .vendor = 0x8086 };
    pci_place_bar64(&d, 0, 0, &sz);                              /* put the first back at its spot */
    u64 b2 = pci_place_bar64(&d2, 0, 0, &sz);
    assert(b2 > 0x6010000000ull + 0x1000);                       /* the second controller must not land on the first */
    printf("BAR assignment tests passed\n");
    return 0;
}
