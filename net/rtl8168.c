/* rtl8168.c -- Realtek RTL8168/8111/8411 gigabit (the common onboard chip on
 * desktop and laptop boards). Descriptor rings, polled.
 *
 * Real-hardware hardening:
 *   - works through the memory window when the board gives no I/O ports;
 *   - turns the PHY on and restarts auto-negotiation;
 *   - uses memory barriers around descriptors read by DMA;
 *   - waits until the chip clears OWN after each transmission.  Merely
 *     polling the queue is not proof that a frame left the card;
 *   - resets and reprograms the rings after a stuck transmitter instead of
 *     leaving all following packets queued behind the bad descriptor.
 *
 * Written from the datasheet and public register layout.  The recovery
 * logic is host-tested with a register/ring simulation; actual RTL8168
 * silicon still needs a test on the target machine.
 */

#include "pico.h"
#include "net.h"

#define NRX 64            /* was 16: a software video decoder can go tens of ms without polling */
#define NTX 8
#define BUFSZ 2048
#define TX_TIMEOUT_MS 250

/* RTL8168G / RTL8111G (MAC version 40).  ERI is an indirect register
 * window; a write is complete only when ERIAR bit 31 clears. */
#define TXCFG_AUTO_FIFO  0x00000080u
#define RXCFG_EARLY_OFF  0x00000800u
#define MISC_RXDV_GATED  0x00080000u
#define ERIAR_FLAG       0x80000000u       /* also selects the write command */
#define ERI_MASK_1111    0x0000f000u
#define ERI_MASK_0001    0x00001000u

typedef struct { volatile u32 opts1, opts2, lo, hi; } desc_t;
typedef struct { u32 io; volatile u8 *mm; desc_t *rx, *tx; u8 *rxb, *txb; u32 rx_cur, tx_cur;
                 u32 last_rx_ms, last_recover_ms, tx_since_rx; } r8_t;

#define OWN (1u << 31)
#define EOR (1u << 30)
#define FS  (1u << 29)
#define LS  (1u << 28)

#define BARRIER() __asm__ volatile("" ::: "memory")

static u8 rd8(r8_t *r, u32 o)  { return r->mm ? *(volatile u8 *)(r->mm + o) : inb((u16)(r->io + o)); }
static u16 rd16(r8_t *r, u32 o) { return r->mm ? *(volatile u16 *)(r->mm + o) : inw((u16)(r->io + o)); }
static u32 rd32(r8_t *r, u32 o) { return r->mm ? *(volatile u32 *)(r->mm + o) : inl((u16)(r->io + o)); }
static void wr8(r8_t *r, u32 o, u8 v)   { if (r->mm) *(volatile u8 *)(r->mm + o) = v;  else outb((u16)(r->io + o), v); }
static void wr16(r8_t *r, u32 o, u16 v) { if (r->mm) *(volatile u16 *)(r->mm + o) = v; else outw((u16)(r->io + o), v); }
static void wr32(r8_t *r, u32 o, u32 v) { if (r->mm) *(volatile u32 *)(r->mm + o) = v; else outl((u16)(r->io + o), v); }

/* PHY registers live behind PHYAR (0x60). */
static u16 phy_read(r8_t *r, int reg)
{
    wr32(r, 0x60, (u32)(reg & 31) << 16);
    for (int i = 0; i < 200; i++) {
        net_delay(1);
        u32 v = rd32(r, 0x60);
        if (v & 0x80000000u) return (u16)v;
    }
    return 0xFFFF;
}

static void phy_write(r8_t *r, int reg, u16 val)
{
    wr32(r, 0x60, 0x80000000u | ((u32)(reg & 31) << 16) | val);
    for (int i = 0; i < 200; i++) {
        net_delay(1);
        if (!(rd32(r, 0x60) & 0x80000000u)) return;
    }
}

/* Write one ERI dword with a byte lane mask.  The bounded handshake is
 * important: a broken or absent ERI window must never hang the desktop. */
static int eri_write(r8_t *r, u32 addr, u32 mask, u32 value)
{
    wr32(r, 0x70, value);
    wr32(r, 0x74, ERIAR_FLAG | mask | (addr & ~3u));
    for (int i = 0; i < 100; i++) {
        if (!(rd32(r, 0x74) & ERIAR_FLAG)) return 0;
        net_delay(1);
    }
    return -1;
}

static void update_link(netif_t *n, r8_t *r)
{
    u8 ph = rd8(r, 0x6C);
    n->link = (ph & 2) ? 1 : 0;
    n->speed_mbps = (ph & 0x10) ? 1000 : (ph & 8) ? 100 : (ph & 4) ? 10 : 0;
}

static int chip_reset(r8_t *r)
{
    wr8(r, 0x37, 0x10);
    u32 t0 = timer_ms();
    while ((rd8(r, 0x37) & 0x10) && (u32)(timer_ms() - t0) < 300) task_yield();
    return (rd8(r, 0x37) & 0x10) ? -1 : 0;
}

/* Program all state lost by a reset.  No memory is allocated here, so the
 * same routine is safe for both first initialisation and TX recovery. */
static void hw_start(netif_t *n, r8_t *r)
{
    r->rx_cur = 0;
    r->tx_cur = 0;
    r->last_rx_ms = timer_ms();
    r->tx_since_rx = 0;
    for (int k = 0; k < NRX; k++) {
        r->rx[k].lo = (u32)(r->rxb + k * BUFSZ);
        r->rx[k].hi = 0;
        r->rx[k].opts2 = 0;
        r->rx[k].opts1 = OWN | (k == NRX - 1 ? EOR : 0) | 1536;
    }
    for (int k = 0; k < NTX; k++) {
        r->tx[k].lo = r->tx[k].hi = r->tx[k].opts2 = 0;
        r->tx[k].opts1 = (k == NTX - 1 ? EOR : 0);
    }
    BARRIER();

    /* Read XID before writing TxConfig: both live at offset 0x40.  MAC
     * version 40 is the RTL8168G/8111G reported as XID 0x4c000000. */
    n->chip = rd32(r, 0x40) & 0x7CC00000u;
    int is_8168g = n->chip == 0x4C000000u;
    int g_eri_ok = 1;

    wr8(r, 0x50, 0xC0);                                       /* unlock config */
    /* Restore the receive-address filter on every start/recovery.  DHCP can
     * still work with only broadcast replies when this filter is stale, but
     * gateway ARP replies and all subsequent unicast traffic then disappear.
     * Linux r8169 likewise writes MAC4 before MAC0 and commits each write. */
    u32 mac4 = (u32)n->mac[4] | ((u32)n->mac[5] << 8);
    u32 mac0 = (u32)n->mac[0] | ((u32)n->mac[1] << 8) |
               ((u32)n->mac[2] << 16) | ((u32)n->mac[3] << 24);
    wr32(r, 0x04, mac4); (void)rd32(r, 0x04);
    wr32(r, 0x00, mac0); (void)rd32(r, 0x00);
    wr16(r, 0xE0, (u16)((rd16(r, 0xE0) | 0x0008) & ~(0x0040 | 0x0020)));
    wr16(r, 0xDA, 0x0600);                                    /* RxMaxSize */
    wr8(r, 0xEC, is_8168g ? 0x27 : 0x3B);                     /* MaxTxPacketSize */
    if (is_8168g) {
        /* VER40 needs AUTO_FIFO for reliable DMA, RXDV gating disabled and
         * RX_EARLY_OFF set.  The ERI values are the reference FIFO and pause
         * thresholds used for this chip by Linux r8169 / Realtek r8168. */
        wr32(r, 0xF0, rd32(r, 0xF0) & ~MISC_RXDV_GATED);
        if (eri_write(r, 0xC8, ERI_MASK_1111, 0x00080002u) < 0) g_eri_ok = 0;
        if (g_eri_ok && eri_write(r, 0xE8, ERI_MASK_1111, 0x00100006u) < 0) g_eri_ok = 0;
        if (g_eri_ok && eri_write(r, 0xCC, ERI_MASK_0001, 0x00000038u) < 0) g_eri_ok = 0;
        if (g_eri_ok && eri_write(r, 0xD0, ERI_MASK_0001, 0x00000048u) < 0) g_eri_ok = 0;
    }
    wr32(r, 0x20, (u32)r->tx); wr32(r, 0x24, 0);
    wr32(r, 0xE4, (u32)r->rx); wr32(r, 0xE8, 0);
    wr8(r, 0x37, 0x0C);                                       /* TX + RX enable */
    wr32(r, 0x40, 0x03000700u | (is_8168g ? TXCFG_AUTO_FIFO : 0));
    /* 8168G/8111G (MAC_VER_40) uses RX128 | MULTI | EARLY_OFF and must not
     * also retain the legacy RX_FIFO_THRESH bit 13.  The old EF0E value
     * mixed the two incompatible receive configurations. */
    wr32(r, 0x44, is_8168g ? (0x0000C70Eu | RXCFG_EARLY_OFF) : 0x0000E70Eu);
    wr16(r, 0x3C, 0);                                         /* polled */
    wr16(r, 0x3E, 0xFFFF);
    wr8(r, 0x50, 0x00);                                       /* lock config */

    /* PHY: page 0, power up, advertise everything, restart negotiation. */
    phy_write(r, 0x1F, 0);
    u16 bmcr = phy_read(r, 0);
    phy_write(r, 4, 0x01E1);
    phy_write(r, 9, 0x0300);
    phy_write(r, 0, (u16)((bmcr & ~0x0800) | 0x1200));
    u16 bmsr = phy_read(r, 1);

    update_link(n, r);
    char *s = n->note;
    const char *a = r->io ? "ports" : "mmio";
    strcpy(s, a);
    strcpy(s + strlen(s), bmsr == 0xFFFF ? " phy-no-answer" : " phy-ok");
    if (is_8168g) strcpy(s + strlen(s), g_eri_ok ? " 8168g-init" : " 8168g-eri-timeout");
}

static int recover_tx(netif_t *n, r8_t *r)
{
    n->hw_resets++;
    if (chip_reset(r) < 0) {
        n->link = 0;
        strcpy(n->note, "chip reset timeout");
        return -1;
    }
    hw_start(n, r);
    /* The frame that timed out is reported as failed.  Higher layers can
     * retransmit; the next send starts on clean descriptors. */
    return -1;
}

static int tx_done(desc_t *d)
{
    u32 t0 = timer_ms();
    for (;;) {
        BARRIER();
        if (!(d->opts1 & OWN)) return 0;
        if ((u32)(timer_ms() - t0) > TX_TIMEOUT_MS) return -1;
        task_yield();
    }
}

static int tx(netif_t *n, const u8 *pkt, u32 len)
{
    r8_t *r = (r8_t *)n->priv;
    if (len > BUFSZ - 4) return -1;
    /* Receiver watchdog.  Under sustained video traffic the chip can report a
     * receive overflow and then stop delivering frames; the link stays up, DHCP
     * still looks fine, but nothing (not even ARP) ever arrives again.  If we
     * keep transmitting and hear nothing for several seconds, reset and
     * reprogram the chip (at most once per 15 s). */
    u32 now = timer_ms();
    if (n->link && r->tx_since_rx >= 12 && (u32)(now - r->last_rx_ms) > 4000 &&
        (u32)(now - r->last_recover_ms) > 15000) {
        r->last_recover_ms = now;
        recover_tx(n, r);
        r->last_rx_ms = timer_ms();
    }
    r->tx_since_rx++;
    u32 i = r->tx_cur;
    desc_t *d = &r->tx[i];

    /* A still-owned descriptor here means an earlier transmission stuck. */
    if ((d->opts1 & OWN) && tx_done(d) < 0) return recover_tx(n, r);

    memcpy(r->txb + i * BUFSZ, pkt, len);
    d->lo = (u32)(r->txb + i * BUFSZ);
    d->hi = 0;
    d->opts2 = 0;
    BARRIER();
    d->opts1 = OWN | FS | LS | len | (i == NTX - 1 ? EOR : 0);
    BARRIER();
    r->tx_cur = (i + 1) % NTX;
    wr8(r, 0x38, 0x40);                 /* poll normal-priority queue */

    /* OWN clear is the card's completion indication.  Without this wait,
     * tx_ok only proved that a descriptor had been offered to the chip. */
    if (tx_done(d) < 0) return recover_tx(n, r);
    return 0;
}

static int rx(netif_t *n, u8 *pkt, u32 max)
{
    r8_t *r = (r8_t *)n->priv;
    desc_t *d = &r->rx[r->rx_cur];
    u32 o1 = d->opts1;
    if (o1 & OWN) {
        update_link(n, r);
        /* Acknowledge receive errors/overflow and make sure the receiver is
         * still enabled; the status bits are write-one-to-clear and this
         * driver never ran an interrupt handler to do it. */
        u16 st = rd16(r, 0x3E);
        if (st) wr16(r, 0x3E, st);
        if (st & (0x0010 | 0x0040)) wr8(r, 0x37, 0x0C);
        return 0;
    }
    r->last_rx_ms = timer_ms();
    r->tx_since_rx = 0;
    BARRIER();
    u32 len = o1 & 0x3FFF;
    int ok = (o1 & FS) && (o1 & LS) && !(o1 & (1u << 21)) && len > 4 && (len - 4) <= max;
    int ret = 0;
    if (ok) {
        memcpy(pkt, r->rxb + r->rx_cur * BUFSZ, len - 4);
        ret = (int)(len - 4);
    }
    d->opts2 = 0;
    BARRIER();
    d->opts1 = OWN | (r->rx_cur == NRX - 1 ? EOR : 0) | 1536;
    r->rx_cur = (r->rx_cur + 1) % NRX;
    return ret;
}

void rtl8168_init(void)
{
    static const u16 ids[] = { 0x8168, 0x8161, 0x8167, 0x8169, 0x8136, 0x8101 };
    pci_dev_t d;
    for (int i = 0; i < 16; i++) {
        if (!pci_find_class(2, 0, 0xFF, i, &d)) break;
        if (d.vendor != 0x10EC) continue;
        int known = 0;
        for (unsigned k = 0; k < sizeof ids / sizeof ids[0]; k++) if (ids[k] == d.device) known = 1;
        if (!known) continue;

        r8_t *r = (r8_t *)kmalloc(sizeof *r);
        if (!r) return;
        mem_disown(r);
        memset(r, 0, sizeof *r);

        /* Prefer I/O ports, fall back to the memory window. */
        for (int b = 0; b < 6 && !r->io; b++) if (pci_bar_is_io(&d, b)) r->io = pci_bar(&d, b);
        if (!r->io)
            for (int b = 0; b < 6 && !r->mm; b++)
                if (!pci_bar_is_io(&d, b)) { u32 a = pci_bar(&d, b); if (a) r->mm = (volatile u8 *)a; }
        if (!r->io && !r->mm) continue;

        u16 cmd = pci_read16(d.bus, d.dev, d.fn, 0x04);
        pci_write16(d.bus, d.dev, d.fn, 0x04, (u16)(cmd | 7)); /* IO + MEM + bus master */

        r->rx  = (desc_t *)net_alloc(NRX * sizeof(desc_t), 256);
        r->tx  = (desc_t *)net_alloc(NTX * sizeof(desc_t), 256);
        r->rxb = (u8 *)net_alloc(NRX * BUFSZ, 16);
        r->txb = (u8 *)net_alloc(NTX * BUFSZ, 16);
        if (!r->rx || !r->tx || !r->rxb || !r->txb) return;
        if (chip_reset(r) < 0) continue;

        netif_t *n = net_register("rtl8168", &d, r->io, (volatile u32 *)r->mm);
        if (!n) return;
        n->priv = r;
        n->send = tx;
        n->recv = rx;
        for (int k = 0; k < 6; k++) n->mac[k] = rd8(r, (u32)k);
        hw_start(n, r);
    }
}
