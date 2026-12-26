/* net_virtio.c -- VirtIO network card (legacy/transitional PCI interface),
 * written for PicoOS from the VirtIO 1.0 specification, section 4.1.4.8
 * "legacy interfaces".  The network card of QEMU/KVM, Proxmox, VirtualBox
 * ("paravirtualized network") and most clouds.
 *
 * Two virtqueues: 0 receive, 1 transmit.  Every buffer is one descriptor:
 * the 10-byte virtio_net_hdr followed by the frame.  Polled, no IRQ: the
 * network stack calls recv() whenever it pumps.
 */
#include "drv.h"

#define R_DEVF   0x00
#define R_GUESTF 0x04
#define R_QADDR  0x08
#define R_QSIZE  0x0C
#define R_QSEL   0x0E
#define R_QNOTE  0x10
#define R_STATUS 0x12
#define R_ISR    0x13
#define R_CFG    0x14              /* MAC 6 bytes, then link status (16) */

#define F_MAC    (1u << 5)
#define F_STATUS (1u << 16)
#define BUF      2048
#define HDR      10

typedef struct { u32 addr_lo, addr_hi; u32 len; u16 flags, next; } vdesc_t;

typedef struct {
    u16 n;
    vdesc_t *desc;
    volatile u16 *avail;            /* flags, idx, ring[n] */
    volatile u8  *used;             /* flags, idx, {id, len}[n] */
    u16 last_used;
    u8 *bufs;
} vq_t;

static struct { u16 io; u32 feat; vq_t q[2]; u16 tx_next; } V;

static u16 used_idx(vq_t *q) { return *(volatile u16 *)(q->used + 2); }

static int vq_setup(int i)
{
    vq_t *q = &V.q[i];
    outw(V.io + R_QSEL, (u16)i);
    u16 n = inw(V.io + R_QSIZE);
    if (!n || n > 1024) return -1;
    q->n = n;
    u32 a1 = (16u * n + 6 + 2u * n + 4095) & ~4095u;
    u32 a2 = (6 + 8u * n + 4095) & ~4095u;
    u8 *mem = K->dma_alloc(a1 + a2, 4096);
    if (!mem) return -1;
    q->desc = (vdesc_t *)mem;
    q->avail = (volatile u16 *)(mem + 16u * n);
    q->used = mem + a1;
    q->bufs = K->dma_alloc((u32)BUF * n, 16);
    if (!q->bufs) return -1;
    for (u16 k = 0; k < n; k++) {
        q->desc[k].addr_lo = (u32)(q->bufs + (u32)k * BUF);
        q->desc[k].addr_hi = 0;
        q->desc[k].len = BUF;
        q->desc[k].flags = i == 0 ? 2 : 0;   /* receive buffers: device writes */
        q->desc[k].next = 0;
    }
    outl(V.io + R_QADDR, (u32)mem >> 12);
    return 0;
}

static int v_recv(netif_t *nf, u8 *pkt, u32 max)
{
    (void)nf;
    vq_t *q = &V.q[0];
    if (q->last_used == used_idx(q)) return 0;
    barrier();
    volatile u32 *e = (volatile u32 *)(q->used + 4 + 8u * (q->last_used % q->n));
    u32 id = e[0], len = e[1];
    q->last_used++;
    int got = 0;
    if (id < q->n && len > HDR) {
        u32 n = len - HDR;
        if (n > max) n = max;
        memcpy(pkt, q->bufs + id * BUF + HDR, n);
        got = (int)n;
    }
    /* give the buffer straight back */
    u16 ai = q->avail[1];
    q->avail[2 + ai % q->n] = (u16)id;
    barrier();
    q->avail[1] = (u16)(ai + 1);
    barrier();
    outw(V.io + R_QNOTE, 0);
    if (got) nf->rx_packets++;
    return got;
}

static int v_send(netif_t *nf, const u8 *pkt, u32 len)
{
    vq_t *q = &V.q[1];
    if (len > BUF - HDR) return -1;
    /* every slot is free again once the device has used it: wait while
     * the ring is full (n in flight) */
    u32 t0 = K->ms();
    while ((u16)(V.tx_next - used_idx(q)) >= q->n) {
        if (K->ms() - t0 > 200) { nf->tx_fail++; return -1; }
    }
    u16 id = (u16)(V.tx_next % q->n);
    u8 *b = q->bufs + (u32)id * BUF;
    memset(b, 0, HDR);
    memcpy(b + HDR, pkt, len);
    q->desc[id].len = len + HDR;
    u16 ai = q->avail[1];
    q->avail[2 + ai % q->n] = id;
    barrier();
    q->avail[1] = (u16)(ai + 1);
    V.tx_next++;
    barrier();
    outw(V.io + R_QNOTE, 1);
    nf->tx_packets++; nf->tx_ok++;
    if (V.feat & F_STATUS) nf->link = inw(V.io + R_CFG + 6) & 1;
    return (int)len;
}

static const u32 ids[] = { 0x1af41000, 0 };

int drv_main(char *st, int max)
{
    kdrv_pci_t p;
    if (!d_find(ids, 0, &p)) { d_cat(st, max, "no VirtIO network card"); return 0; }
    if (!K->pci_bar_is_io(&p, 0)) { d_cat(st, max, "VirtIO card without the legacy interface"); return 0; }
    if (K->pci_claim(&p) < 0) { d_cat(st, max, "card already has a driver"); return 0; }
    V.io = (u16)K->pci_bar(&p, 0);
    K->pci_wr(&p, 4, K->pci_rd(&p, 4) | 0x5);       /* i/o + bus master */
    K->pci_master(&p);

    outb(V.io + R_STATUS, 0);                        /* reset */
    outb(V.io + R_STATUS, 1 | 2);                    /* acknowledge, driver */
    u32 f = inl(V.io + R_DEVF);
    V.feat = f & (F_MAC | F_STATUS);
    outl(V.io + R_GUESTF, V.feat);
    if (vq_setup(0) || vq_setup(1)) { outb(V.io + R_STATUS, 0x80); d_cat(st, max, "out of memory for the rings"); return -1; }
    /* every receive buffer to the device */
    vq_t *r = &V.q[0];
    for (u16 k = 0; k < r->n; k++) r->avail[2 + k] = k;
    barrier();
    r->avail[1] = r->n;
    outb(V.io + R_STATUS, 1 | 2 | 4);                /* driver ok */
    outw(V.io + R_QNOTE, 0);

    netif_t *nf = K->net_register("virtio-net", &p, V.io, 0);
    if (!nf) { d_cat(st, max, "network stack full"); return -1; }
    for (int i = 0; i < 6; i++) nf->mac[i] = (V.feat & F_MAC) ? inb(V.io + R_CFG + i) : (u8)(i == 0 ? 0x52 : 0x10 + i);
    nf->link = (V.feat & F_STATUS) ? (inw(V.io + R_CFG + 6) & 1) : 1;
    nf->speed_mbps = 1000;
    nf->irq = (u8)K->pci_rd(&p, 0x3C);
    nf->send = v_send;
    nf->recv = v_recv;
    d_cat(nf->note, sizeof nf->note, "virtio rings ok");
    d_cat(st, max, "VirtIO network ");
    for (int i = 0; i < 6; i++) { d_hex(st, max, nf->mac[i], 2); if (i < 5) d_cat(st, max, ":"); }
    d_cat(st, max, nf->link ? ", link up" : ", no link");
    K->log("virtio-net: io %x, %d rx / %d tx slots", V.io, V.q[0].n, V.q[1].n);
    return 1;
}
