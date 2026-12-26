/* e1000.c -- Intel PRO/1000 family (82540/82545 "e1000", 82574, 82579,
 * I217/I218/I219). This is the card QEMU and VMware emulate by default and
 * the one soldered onto a very large number of PCs.
 *
 * Legacy descriptors, polled, no interrupts: a ring of 32 receive buffers
 * and 16 transmit buffers, each 2 KB. */

#include "pico.h"
#include "net.h"

#define R_CTRL   0x0000
#define R_STATUS 0x0008
#define R_EERD   0x0014
#define R_IMC    0x00D8
#define R_RCTL   0x0100
#define R_TCTL   0x0400
#define R_TIPG   0x0410
#define R_RDBAL  0x2800
#define R_RDBAH  0x2804
#define R_RDLEN  0x2808
#define R_RDH    0x2810
#define R_RDT    0x2818
#define R_TDBAL  0x3800
#define R_TDBAH  0x3804
#define R_TDLEN  0x3808
#define R_TDH    0x3810
#define R_TDT    0x3818
#define R_MTA    0x5200
#define R_RAL    0x5400
#define R_RAH    0x5404

#define NRX 32
#define NTX 16
#define BUFSZ 2048

typedef struct { u32 lo, hi; u16 len, csum; u8 status, err; u16 special; } rxd_t;
typedef struct { u32 lo, hi; u16 len; u8 cso, cmd, status, css; u16 special; } txd_t;

typedef struct {
    volatile u8 *regs;
    rxd_t *rx; txd_t *tx;
    u8 *rxbuf, *txbuf;
    u32 rx_cur, tx_cur;
} e1k_t;

static u32 rd(e1k_t *e, u32 r) { return *(volatile u32 *)(e->regs + r); }
static void wr(e1k_t *e, u32 r, u32 v) { *(volatile u32 *)(e->regs + r) = v; }

static const u16 ids[] = {
    0x1000, 0x1001, 0x1004, 0x1008, 0x1009, 0x100C, 0x100D, 0x100E, 0x100F, 0x1010, 0x1011,
    0x1012, 0x1013, 0x1014, 0x1015, 0x1016, 0x1017, 0x1018, 0x1019, 0x101A, 0x101D, 0x101E,
    0x1026, 0x1027, 0x1028, 0x1075, 0x1076, 0x1077, 0x1078, 0x1079, 0x107A, 0x107B, 0x107C,
    0x108A, 0x1099, 0x10B5, 0x10C9, 0x10D3, 0x10EA, 0x10EB, 0x10F5, 0x1502, 0x1503, 0x153A,
    0x153B, 0x1559, 0x155A, 0x15A0, 0x15A1, 0x15A2, 0x15A3,
    /* I219 family: same rings, experimental */
    0x156F, 0x1570, 0x15B7, 0x15B8, 0x15B9, 0x15BB, 0x15BC, 0x15BD, 0x15BE, 0x15D6, 0x15D7,
    0x15D8, 0x15DF, 0x15E0, 0x15E1, 0x15E2, 0x15E3, 0x0D4E, 0x0D4F
};

static int e1k_send(netif_t *n, const u8 *pkt, u32 len)
{
    e1k_t *e = (e1k_t *)n->priv;
    if (len > BUFSZ) return -1;
    u32 i = e->tx_cur;
    txd_t *d = &e->tx[i];
    u32 t0 = timer_ms();
    while (i == e->tx_cur && d->cmd && !(d->status & 1)) {     /* still in flight */
        if ((u32)(timer_ms() - t0) > 100) return -1;
        task_yield();
    }
    memcpy(e->txbuf + i * BUFSZ, pkt, len);
    d->lo = (u32)(e->txbuf + i * BUFSZ); d->hi = 0;
    d->len = (u16)len;
    d->cso = 0; d->css = 0; d->special = 0;
    d->status = 0;
    __asm__ volatile("" ::: "memory");
    d->cmd = 0x01 | 0x02 | 0x08;                  /* EOP | IFCS | RS */
    __asm__ volatile("" ::: "memory");
    e->tx_cur = (i + 1) % NTX;
    wr(e, R_TDT, e->tx_cur);

    t0 = timer_ms();
    while (!(((volatile txd_t *)d)->status & 1)) {
        if ((u32)(timer_ms() - t0) > 100) return -1;
        task_yield();
    }
    return 0;
}

static int e1k_recv(netif_t *n, u8 *pkt, u32 max)
{
    e1k_t *e = (e1k_t *)n->priv;
    __asm__ volatile("" ::: "memory");
    rxd_t *d = &e->rx[e->rx_cur];
    if (!(((volatile rxd_t *)d)->status & 1)) {
        n->link = (rd(e, R_STATUS) & 2) ? 1 : 0;
        return 0;
    }
    u32 len = d->len;
    int ok = (d->status & 2) && !d->err && len <= max;       /* EOP and no errors */
    if (ok) memcpy(pkt, e->rxbuf + e->rx_cur * BUFSZ, len);
    d->status = 0;
    wr(e, R_RDT, e->rx_cur);
    e->rx_cur = (e->rx_cur + 1) % NRX;
    return ok ? (int)len : 0;
}

static u16 eeprom(e1k_t *e, u32 word)
{
    wr(e, R_EERD, 1 | (word << 8));
    for (int i = 0; i < 1000; i++) {
        u32 v = rd(e, R_EERD);
        if (v & 0x10) return (u16)(v >> 16);
    }
    return 0;
}

static int bring_up(pci_dev_t *d)
{
    u32 bar = pci_bar(d, 0);
    if (!bar) return 0;
    pci_enable_bus_master(d);

    e1k_t *e = (e1k_t *)kmalloc(sizeof *e);
    if (!e) return 0;
    mem_disown(e);
    e->regs = (volatile u8 *)bar;
    e->rx_cur = e->tx_cur = 0;

    wr(e, R_IMC, 0xFFFFFFFFu);
    wr(e, R_RCTL, 0);
    wr(e, R_TCTL, 0x8);
    wr(e, R_CTRL, rd(e, R_CTRL) | (1u << 26));              /* reset */
    net_delay(20);
    wr(e, R_IMC, 0xFFFFFFFFu);
    wr(e, R_CTRL, (rd(e, R_CTRL) | (1u << 6) | (1u << 5)) & ~((1u << 3) | (1u << 31) | (1u << 30)));

    e->rx = (rxd_t *)net_alloc(NRX * sizeof(rxd_t), 128);
    e->tx = (txd_t *)net_alloc(NTX * sizeof(txd_t), 128);
    e->rxbuf = (u8 *)net_alloc(NRX * BUFSZ, 16);
    e->txbuf = (u8 *)net_alloc(NTX * BUFSZ, 16);
    if (!e->rx || !e->tx || !e->rxbuf || !e->txbuf) return 0;

    netif_t *n = net_register("e1000", d, 0, (volatile u32 *)bar);
    if (!n) return 0;
    n->priv = e;
    n->send = e1k_send;
    n->recv = e1k_recv;

    u32 lo = rd(e, R_RAL), hi = rd(e, R_RAH);
    if (!(hi & 0x80000000u) && !lo) {                         /* not loaded: read the EEPROM */
        u16 w0 = eeprom(e, 0), w1 = eeprom(e, 1), w2 = eeprom(e, 2);
        lo = (u32)w0 | ((u32)w1 << 16); hi = w2;
    }
    n->mac[0] = (u8)lo; n->mac[1] = (u8)(lo >> 8); n->mac[2] = (u8)(lo >> 16); n->mac[3] = (u8)(lo >> 24);
    n->mac[4] = (u8)hi; n->mac[5] = (u8)(hi >> 8);
    wr(e, R_RAL, lo);
    wr(e, R_RAH, (hi & 0xFFFF) | 0x80000000u);
    for (int i = 0; i < 128; i++) wr(e, R_MTA + (u32)i * 4, 0);

    for (int i = 0; i < NRX; i++) { e->rx[i].lo = (u32)(e->rxbuf + i * BUFSZ); e->rx[i].hi = 0; e->rx[i].status = 0; }
    wr(e, R_RDBAL, (u32)e->rx); wr(e, R_RDBAH, 0);
    wr(e, R_RDLEN, NRX * sizeof(rxd_t));
    wr(e, R_RDH, 0); wr(e, R_RDT, NRX - 1);
    wr(e, R_RCTL, (1u << 1) | (1u << 15) | (1u << 26));       /* EN | BAM | SECRC, 2 KB buffers */

    for (int i = 0; i < NTX; i++) { e->tx[i].status = 1; e->tx[i].cmd = 0; }
    wr(e, R_TDBAL, (u32)e->tx); wr(e, R_TDBAH, 0);
    wr(e, R_TDLEN, NTX * sizeof(txd_t));
    wr(e, R_TDH, 0); wr(e, R_TDT, 0);
    wr(e, R_TIPG, 0x0060200Au);
    wr(e, R_TCTL, (1u << 1) | (1u << 3) | (0x0Fu << 4) | (0x40u << 12));

    u32 st = rd(e, R_STATUS);
    n->link = (st & 2) ? 1 : 0;
    strcpy(n->note, "mmio");
    n->speed_mbps = ((st >> 6) & 3) == 0 ? 10 : ((st >> 6) & 3) == 1 ? 100 : 1000;
    return 1;
}

void e1000_init(void)
{
    pci_dev_t d;
    for (int i = 0; i < 16; i++) {
        if (!pci_find_class(2, 0, 0xFF, i, &d)) break;
        if (d.vendor != 0x8086) continue;
        int known = 0;
        for (unsigned k = 0; k < sizeof ids / sizeof ids[0]; k++) if (ids[k] == d.device) known = 1;
        if (known) bring_up(&d);
    }
}
