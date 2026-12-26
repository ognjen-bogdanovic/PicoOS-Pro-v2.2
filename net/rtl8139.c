/* rtl8139.c -- Realtek RTL8139 (QEMU `-nic model=rtl8139`, many old PCI
 * cards). One 8 KB receive ring, four transmit slots, polled. */

#include "pico.h"
#include "net.h"

#define RXLEN 8192
#define TXSZ  2048

typedef struct { u32 io; u8 *rx; u8 *tx; u32 rx_off, tx_cur, used; } rtl_t;

static int tx(netif_t *n, const u8 *pkt, u32 len)
{
    rtl_t *r = (rtl_t *)n->priv;
    if (len > 1792) return -1;
    u32 i = r->tx_cur;
    u32 t0 = timer_ms();
    /* the slot is free when OWN is set (the card is done with it) */
    while (r->used > i && !(inl((u16)(r->io + 0x10 + i * 4)) & (1u << 13))) {
        if ((u32)(timer_ms() - t0) > 100) return -1;
        task_yield();
    }
    memcpy(r->tx + i * TXSZ, pkt, len);
    outl((u16)(r->io + 0x20 + i * 4), (u32)(r->tx + i * TXSZ));
    outl((u16)(r->io + 0x10 + i * 4), len);          /* size, OWN clear: go */
    r->tx_cur = (i + 1) & 3;
    if (r->used < 4 && i == r->used) r->used++;
    return 0;
}

static int rx(netif_t *n, u8 *pkt, u32 max)
{
    rtl_t *r = (rtl_t *)n->priv;
    if (inb((u16)(r->io + 0x37)) & 1) {                     /* buffer empty */
        n->link = (inb((u16)(r->io + 0x58)) & 4) ? 0 : 1;
        return 0;
    }
    u8 *h = r->rx + r->rx_off;
    u16 status = (u16)(h[0] | (h[1] << 8));
    u16 len = (u16)(h[2] | (h[3] << 8));
    int ok = (status & 1) && len >= 18 && (u32)(len - 4) <= max;
    int ret = 0;
    if (ok) { memcpy(pkt, h + 4, (u32)(len - 4)); ret = len - 4; }
    r->rx_off = (r->rx_off + len + 4 + 3) & ~3u;
    r->rx_off %= RXLEN;
    outw((u16)(r->io + 0x38), (u16)(r->rx_off - 16));
    if (!(status & 1) || len > 1800) {                      /* garbage: reset the receiver */
        outb((u16)(r->io + 0x37), 0x04); outb((u16)(r->io + 0x37), 0x0C);
        r->rx_off = 0;
        outl((u16)(r->io + 0x30), (u32)r->rx);
    }
    return ret;
}

void rtl8139_init(void)
{
    pci_dev_t d;
    for (int i = 0; i < 16; i++) {
        if (!pci_find_class(2, 0, 0xFF, i, &d)) break;
        if (d.vendor != 0x10EC || d.device != 0x8139) continue;
        if (!pci_bar_is_io(&d, 0)) continue;
        u32 io = pci_bar(&d, 0);
        pci_enable_bus_master(&d);

        rtl_t *r = (rtl_t *)kmalloc(sizeof *r);
        if (!r) return;
        mem_disown(r);
        r->io = io;
        r->rx = (u8 *)net_alloc(RXLEN + 16 + 1536 + 64, 16);
        r->tx = (u8 *)net_alloc(4 * TXSZ, 16);
        if (!r->rx || !r->tx) return;
        r->rx_off = r->tx_cur = 0;

        outb((u16)(io + 0x52), 0);                          /* power on */
        outb((u16)(io + 0x37), 0x10);                       /* reset */
        u32 t0 = timer_ms();
        while ((inb((u16)(io + 0x37)) & 0x10) && (u32)(timer_ms() - t0) < 100) task_yield();

        netif_t *n = net_register("rtl8139", &d, io, 0);
        if (!n) return;
        n->priv = r; n->send = tx; n->recv = rx;
        for (int k = 0; k < 6; k++) n->mac[k] = inb((u16)(io + (u32)k));

        outl((u16)(io + 0x30), (u32)r->rx);
        outw((u16)(io + 0x3C), 0);                          /* no interrupts */
        outl((u16)(io + 0x44), 0xE78E);                     /* broadcast, multicast, ours, wrap, no fifo limit */
        outb((u16)(io + 0x37), 0x0C);                       /* receiver + transmitter on */
        outl((u16)(io + 0x40), 0x03000700);                 /* default tx config */
        n->link = (inb((u16)(io + 0x58)) & 4) ? 0 : 1;
        n->speed_mbps = (inb((u16)(io + 0x58)) & 8) ? 10 : 100;
        strcpy(n->note, "ports");
    }
}
