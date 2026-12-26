/* disk_ahci.c -- SATA disks behind an AHCI controller, written for PicoOS
 * from the Serial ATA AHCI 1.3 specification.  Every PC since ~2008 has one.
 *
 * READ-ONLY on purpose: the disk inside your PC holds Windows or your own
 * files, and a young driver must never be able to damage them.  Disks show
 * up as PicoOS block devices ("sata0", ...), with model and size.
 */
#include "drv.h"

#define P_CLB  0x00
#define P_FB   0x08
#define P_IS   0x10
#define P_IE   0x14
#define P_CMD  0x18
#define P_TFD  0x20
#define P_SIG  0x24
#define P_SSTS 0x28
#define P_SERR 0x30
#define P_CI   0x38

typedef struct {
    volatile u8 *port;
    u32 *cl;                    /* command list, slot 0 only */
    u8  *fis;
    u8  *tbl;                   /* command table: FIS + 1 PRD */
    u8  *bounce;                /* 64 KB, so callers' buffers can be anything */
    u32 sectors;
    char model[41];
} ahci_port_t;

#define MAXD 4
static ahci_port_t D[MAXD];
static int nd;

static int wait_clear(volatile u8 *p, u32 off, u32 bits, u32 ms)
{
    u32 t0 = K->ms();
    while (rd32(p, off) & bits) { if (K->ms() - t0 > ms) return -1; }
    return 0;
}

static int issue(ahci_port_t *a, u8 cmd, u32 lba, u32 count, u32 bytes)
{
    volatile u8 *p = a->port;
    if (wait_clear(p, P_TFD, 0x88, 1000)) return -1;
    memset(a->tbl, 0, 0x90);
    u8 *f = a->tbl;
    f[0] = 0x27; f[1] = 0x80; f[2] = cmd;
    f[4] = (u8)lba; f[5] = (u8)(lba >> 8); f[6] = (u8)(lba >> 16);
    f[7] = cmd == 0xEC ? 0 : 0x40;
    f[8] = (u8)(lba >> 24);
    f[12] = (u8)count; f[13] = (u8)(count >> 8);
    u32 *prd = (u32 *)(a->tbl + 0x80);
    prd[0] = (u32)a->bounce; prd[1] = 0; prd[2] = 0; prd[3] = bytes - 1;
    a->cl[0] = 5 | (1u << 16);          /* 5-dword FIS, read, 1 PRD */
    a->cl[1] = 0;
    a->cl[2] = (u32)a->tbl; a->cl[3] = 0;
    wr32(p, P_IS, 0xFFFFFFFF);
    barrier();
    wr32(p, P_CI, 1);
    u32 t0 = K->ms();
    while (rd32(p, P_CI) & 1) {
        if (rd32(p, P_IS) & (1u << 30)) return -2;      /* task file error */
        if (K->ms() - t0 > 5000) return -3;
    }
    if (rd32(p, P_TFD) & 1) return -2;
    return 0;
}

static int a_read(struct block_dev *bd, unsigned lba, unsigned count, void *buf)
{
    ahci_port_t *a = bd->driver;
    u8 *out = buf;
    while (count) {
        u32 n = count > 128 ? 128 : count;
        if (lba >= a->sectors || n > a->sectors - lba) return -1;
        if (issue(a, 0x25, lba, n, n * 512)) return -1;
        memcpy(out, a->bounce, n * 512);
        out += n * 512; lba += n; count -= n;
    }
    return 0;
}
static int a_write(struct block_dev *bd, unsigned lba, unsigned count, void *buf)
{
    (void)bd; (void)lba; (void)count; (void)buf;
    return -1;                                         /* read-only, see top */
}
static int a_sync(struct block_dev *bd) { (void)bd; return 0; }

static int port_up(volatile u8 *abar, int i)
{
    volatile u8 *p = abar + 0x100 + i * 0x80;
    u32 ssts = rd32(p, P_SSTS);
    if ((ssts & 0xF) != 3 || ((ssts >> 8) & 0xF) != 1) return 0;
    if (rd32(p, P_SIG) != 0x00000101) return 0;          /* not a disk (CD, port multiplier) */
    if (nd >= MAXD) return 0;
    ahci_port_t *a = &D[nd];
    a->port = p;
    /* stop the engines before touching the memory pointers */
    wr32(p, P_CMD, rd32(p, P_CMD) & ~1u);
    wait_clear(p, P_CMD, 1u << 15, 500);
    wr32(p, P_CMD, rd32(p, P_CMD) & ~0x10u);
    wait_clear(p, P_CMD, 1u << 14, 500);
    a->cl = K->dma_alloc(1024, 1024);
    a->fis = K->dma_alloc(256, 256);
    a->tbl = K->dma_alloc(256, 128);
    a->bounce = K->dma_alloc(65536, 4096);
    if (!a->cl || !a->fis || !a->tbl || !a->bounce) return 0;
    wr32(p, P_CLB, (u32)a->cl); wr32(p, P_CLB + 4, 0);
    wr32(p, P_FB, (u32)a->fis); wr32(p, P_FB + 4, 0);
    wr32(p, P_SERR, 0xFFFFFFFF);
    wr32(p, P_IS, 0xFFFFFFFF);
    wr32(p, P_IE, 0);
    wr32(p, P_CMD, rd32(p, P_CMD) | 0x10);
    wait_clear(p, P_TFD, 0x88, 1000);
    wr32(p, P_CMD, rd32(p, P_CMD) | 1);
    if (issue(a, 0xEC, 0, 0, 512)) { K->log("ahci: port %d identify failed", i); return 0; }
    u16 *id = (u16 *)a->bounce;
    u32 lo = id[100] | (u32)id[101] << 16, hi = id[102] | (u32)id[103] << 16;
    u32 n28 = id[60] | (u32)id[61] << 16;
    a->sectors = (id[83] & (1u << 10)) ? (hi ? 0xFFFFFFFFu : lo) : n28;
    for (int k = 0; k < 20; k++) { a->model[k * 2] = (char)(id[27 + k] >> 8); a->model[k * 2 + 1] = (char)id[27 + k]; }
    a->model[40] = 0;
    for (int k = 39; k >= 0 && a->model[k] == ' '; k--) a->model[k] = 0;
    nd++;
    return 1;
}

int drv_main(char *st, int max)
{
    kdrv_pci_t p;
    int ctrl = 0;
    for (int c = 0; d_find_class(0x010601, c, &p); c++) {
        if (K->pci_claim(&p) < 0) continue;
        u32 bar = K->pci_bar(&p, 5);
        if (!bar) continue;
        K->pci_wr(&p, 4, K->pci_rd(&p, 4) | 0x6);
        volatile u8 *abar = (volatile u8 *)bar;
        /* take the controller over from the firmware when it asks for that */
        if (rd32(abar, 0x24) & 1) {
            wr32(abar, 0x28, rd32(abar, 0x28) | 2);
            u32 t0 = K->ms();
            while ((rd32(abar, 0x28) & 1) && K->ms() - t0 < 2000) ;
        }
        wr32(abar, 0x04, rd32(abar, 0x04) | (1u << 31));     /* AHCI mode */
        u32 pi = rd32(abar, 0x0C);
        ctrl++;
        for (int i = 0; i < 32; i++) if (pi & (1u << i)) port_up(abar, i);
    }
    if (!ctrl) { d_cat(st, max, "no AHCI SATA controller"); return 0; }
    for (int i = 0; i < nd; i++) {
        char name[8] = "sata0";
        name[4] = (char)('0' + i);
        K->block_register(name, 512, D[i].sectors, &D[i], a_read, a_write, a_sync);
        if (i < 2) {
            if (i) d_cat(st, max, "; ");
            d_cat(st, max, D[i].model);
            d_cat(st, max, " ");
            u32 mb = D[i].sectors / 2048;
            if (mb >= 10240) { d_num(st, max, mb / 1024); d_cat(st, max, " GB"); }
            else { d_num(st, max, mb); d_cat(st, max, " MB"); }
        }
        K->log("ahci: sata%d %s, %u sectors (read-only)", i, D[i].model, D[i].sectors);
    }
    if (!nd) d_cat(st, max, "SATA controller ready, no disk attached");
    else d_cat(st, max, " (read-only)");
    return ctrl;
}
