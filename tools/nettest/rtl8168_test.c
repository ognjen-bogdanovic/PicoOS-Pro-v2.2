/* Host-side RTL8168 register/descriptor simulation.
 *
 * This runs the real net/rtl8168.c, not a reimplementation.  It verifies
 * that send() waits for OWN to clear, that a stuck transmitter causes a
 * complete reset/reprogram followed by a successful retry, and that XID
 * 0x4c000000 receives its RTL8168G-specific FIFO/RX configuration.  It is
 * not a substitute for testing actual Realtek silicon.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>

#include "pico.h"
#include "net.h"
#include "../../net/rtl8168.c"

static u8 *mm;
static u32 now_ms;
static int complete_tx = 1;
static int reset_count;
static u32 phyar_last;
static u16 phy_regs[32];
static u32 eri_cmd_log[32], eri_data_log[32];
static int eri_count, eri_hang;
static netif_t nic;
static int fails;

#define CHECK(c, ...) do { \
    if (c) printf("  ok    " __VA_ARGS__); \
    else { printf("  FAIL  " __VA_ARGS__); fails++; } \
    printf("\n"); \
} while (0)

static u32 load32(u32 off)
{
    return (u32)mm[off] | ((u32)mm[off + 1] << 8) |
           ((u32)mm[off + 2] << 16) | ((u32)mm[off + 3] << 24);
}

static void store32(u32 off, u32 v)
{
    mm[off] = (u8)v;
    mm[off + 1] = (u8)(v >> 8);
    mm[off + 2] = (u8)(v >> 16);
    mm[off + 3] = (u8)(v >> 24);
}

u32 timer_ms(void) { return now_ms; }

void task_yield(void)
{
    now_ms++;

    if (mm[0x37] & 0x10) {
        mm[0x37] &= (u8)~0x10;
        store32(0x40, 0x4C000800u);       /* reset restores XID 0x4c0 */
        store32(0x44, 0);
        store32(0xF0, MISC_RXDV_GATED);   /* and the VER40 defaults */
        store32(0x74, 0);
        mm[0xEC] = 0;
        reset_count++;
    }

    /* Emulate the PHYAR handshake for both reads and writes. */
    u32 v = load32(0x60);
    if (v != phyar_last) {
        unsigned reg = (v >> 16) & 31;
        if (v & 0x80000000u) {
            phy_regs[reg] = (u16)v;
            v &= ~0x80000000u;             /* write complete */
        } else {
            v = 0x80000000u | (reg << 16) | phy_regs[reg];
        }
        store32(0x60, v);
        phyar_last = v;
    }

    /* Emulate the ERI write handshake and retain every command for checks. */
    u32 e = load32(0x74);
    if (e & ERIAR_FLAG) {
        if (eri_count < 32) {
            eri_cmd_log[eri_count] = e;
            eri_data_log[eri_count] = load32(0x70);
        }
        eri_count++;
        if (!eri_hang) store32(0x74, e & ~ERIAR_FLAG);
    }

    if (complete_tx && nic.priv) {
        r8_t *r = (r8_t *)nic.priv;
        for (int i = 0; i < NTX; i++) {
            if (r->tx[i].opts1 & OWN) {
                BARRIER();
                r->tx[i].opts1 &= ~OWN;    /* hardware TX completion */
            }
        }
    }
}

void net_delay(u32 ms)
{
    u32 start = now_ms;
    while ((u32)(now_ms - start) < ms) task_yield();
}

void *kmalloc(size_t n) { return calloc(1, n); }
void kfree(void *p) { free(p); }
void mem_disown(void *p) { (void)p; }
void *net_alloc(u32 size, u32 align) { (void)align; return calloc(1, size); }
void net_free(void *p) { free(p); }

netif_t *net_register(const char *name, pci_dev_t *pci, u32 io, volatile u32 *mmio)
{
    memset(&nic, 0, sizeof nic);
    strncpy(nic.name, name, sizeof nic.name - 1);
    nic.present = 1;
    nic.io = io;
    nic.mmio = mmio;
    if (pci) nic.pci = *pci;
    return &nic;
}

int pci_find_class(u8 cls, u8 sub, u8 progif, int index, pci_dev_t *out)
{
    (void)cls; (void)sub; (void)progif;
    if (index != 0) return 0;
    memset(out, 0, sizeof *out);
    out->vendor = 0x10EC;
    out->device = 0x8168;
    return 1;
}

u32 pci_bar(const pci_dev_t *d, int bar) { (void)d; return bar == 0 ? (u32)(uintptr_t)mm : 0; }
int pci_bar_is_io(const pci_dev_t *d, int bar) { (void)d; (void)bar; return 0; }
u16 pci_read16(u8 bus, u8 dev, u8 fn, u8 off) { (void)bus; (void)dev; (void)fn; (void)off; return 0; }
void pci_write16(u8 bus, u8 dev, u8 fn, u8 off, u16 val) { (void)bus; (void)dev; (void)fn; (void)off; (void)val; }

u8 inb(u16 port) { (void)port; return 0; }
u16 inw(u16 port) { (void)port; return 0; }
u32 inl(u16 port) { (void)port; return 0; }
void outb(u16 port, u8 value) { (void)port; (void)value; }
void outw(u16 port, u16 value) { (void)port; (void)value; }
void outl(u16 port, u32 value) { (void)port; (void)value; }

int main(void)
{
    mm = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
              MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    if (mm == MAP_FAILED) { perror("mmap"); return 2; }
    memset(mm, 0, 4096);
    const u8 mac[6] = { 0x30, 0x5a, 0x3a, 0x45, 0x9f, 0xc6 };
    memcpy(mm, mac, 6);
    mm[0x6C] = 0x0A;                       /* carrier + 100 Mb/s */
    store32(0x40, 0x4C000800u);
    store32(0xF0, MISC_RXDV_GATED);
    phy_regs[0] = 0x1000;
    phy_regs[1] = 0x792D;

    rtl8168_init();
    r8_t *r = (r8_t *)nic.priv;
    CHECK(nic.present && nic.send && nic.recv && r != NULL, "MMIO controller registered");
    CHECK(reset_count == 1 && nic.hw_resets == 0, "one initial reset");
    CHECK(nic.chip == 0x4C000000u, "RTL8168G XID captured before TxConfig: 0x%08x", nic.chip);
    CHECK(nic.link && nic.speed_mbps == 100, "carrier and speed read");
    CHECK(!memcmp(nic.mac, mac, 6) && strstr(nic.note, "phy-ok") != NULL, "MAC and PHY status read");
    CHECK(load32(0) == 0x453A5A30u && (load32(4) & 0xFFFFu) == 0xC69Fu,
          "MAC0/MAC4 unicast receive filter explicitly programmed");
    CHECK(load32(0x40) == 0x03000780u, "VER40 TxConfig includes AUTO_FIFO: 0x%08x", load32(0x40));
    CHECK(load32(0x44) == 0x0000CF0Eu && !(load32(0x44) & 0x2000),
          "VER40 RxConfig uses RX128/MULTI/EARLY_OFF without legacy bit 13: 0x%08x", load32(0x44));
    CHECK(mm[0xEC] == 0x27 && !(load32(0xF0) & MISC_RXDV_GATED),
          "MaxTxPacketSize 0x27 and RXDV gating disabled");
    CHECK(eri_count == 4 &&
          eri_cmd_log[0] == 0x8000F0C8u && eri_data_log[0] == 0x00080002u &&
          eri_cmd_log[1] == 0x8000F0E8u && eri_data_log[1] == 0x00100006u &&
          eri_cmd_log[2] == 0x800010CCu && eri_data_log[2] == 0x38 &&
          eri_cmd_log[3] == 0x800010D0u && eri_data_log[3] == 0x48,
          "four VER40 ERI FIFO/pause writes completed (%d)", eri_count);
    CHECK(strstr(nic.note, "8168g-init") != NULL, "driver reports completed 8168G init: %s", nic.note);

    u8 frame[60];
    for (int i = 0; i < 60; i++) frame[i] = (u8)(i * 3 + 1);
    int rc = nic.send(&nic, frame, sizeof frame);
    CHECK(rc == 0 && r->tx_cur == 1, "first TX completed and advanced ring");
    CHECK(!(r->tx[0].opts1 & OWN) && !memcmp(r->txb, frame, sizeof frame), "OWN cleared; frame copied to DMA buffer");
    CHECK(reset_count == 1 && nic.hw_resets == 0, "successful TX caused no recovery");

    complete_tx = 0;
    memset(mm, 0, 6);                       /* simulate a stale/lost RAR */
    u32 before = now_ms;
    rc = nic.send(&nic, frame, sizeof frame);
    u32 elapsed = now_ms - before;
    CHECK(rc < 0 && elapsed >= TX_TIMEOUT_MS, "stuck OWN timed out after %u ms", elapsed);
    CHECK(reset_count == 2 && nic.hw_resets == 1, "stuck TX caused one hardware recovery");
    CHECK(r->tx_cur == 0 && !(r->tx[0].opts1 & OWN), "TX ring reinitialised after recovery");
    CHECK(nic.chip == 0x4C000000u && load32(0x40) == 0x03000780u &&
          load32(0x44) == 0x0000CF0Eu && !(load32(0x44) & 0x2000) &&
          !(load32(0xF0) & MISC_RXDV_GATED),
          "8168G XID and register setup restored after recovery");
    CHECK(eri_count == 8, "ERI setup repeated once after recovery (%d writes)", eri_count);
    CHECK(!memcmp(mm, mac, 6), "TX recovery restored the unicast receive-address filter");

    complete_tx = 1;
    rc = nic.send(&nic, frame, sizeof frame);
    CHECK(rc == 0 && r->tx_cur == 1 && !(r->tx[0].opts1 & OWN), "first retry after recovery completed");
    CHECK(reset_count == 2 && nic.hw_resets == 1, "successful retry caused no extra reset");

    /* Exercise the real RX callback through several complete 16-descriptor
     * wraps. Each completed buffer must be re-armed with its original EOR
     * position and size, otherwise reception would silently stop later. */
    int rx_good = 1, rearm_good = 1;
    for (int i = 0; i < 96; i++) {
        int slot = i % NRX;
        if (r->rx_cur != (u32)slot) rx_good = 0;
        u8 out[96];
        int bytes = 60 + (i % 17);
        for (int j = 0; j < bytes; j++) r->rxb[slot * BUFSZ + j] = (u8)(i * 11 + j * 3);
        r->rx[slot].opts1 = FS | LS | (slot == NRX - 1 ? EOR : 0) | (u32)(bytes + 4);
        int got = nic.recv(&nic, out, sizeof out);
        if (got != bytes || memcmp(out, r->rxb + slot * BUFSZ, (size_t)bytes)) rx_good = 0;
        u32 want = OWN | (slot == NRX - 1 ? EOR : 0) | 1536;
        if (r->rx[slot].opts1 != want || r->rx_cur != (u32)((slot + 1) % NRX)) rearm_good = 0;
    }
    CHECK(rx_good, "96 RX frames survived six complete descriptor-ring wraps");
    CHECK(rearm_good, "every RX descriptor was re-armed with correct OWN/EOR/1536-byte size");

    int slot = (int)r->rx_cur;
    r->rx[slot].opts1 = FS | LS | (slot == NRX - 1 ? EOR : 0) | (1u << 21) | 64;
    CHECK(nic.recv(&nic, frame, sizeof frame) == 0 && r->rx_cur == (u32)((slot + 1) % NRX) &&
          (r->rx[slot].opts1 & OWN), "RxRES frame was discarded without blocking the ring");
    slot = (int)r->rx_cur;
    r->rx[slot].opts1 = FS | (slot == NRX - 1 ? EOR : 0) | 64; /* no LastFrag */
    CHECK(nic.recv(&nic, frame, sizeof frame) == 0 && r->rx_cur == (u32)((slot + 1) % NRX) &&
          (r->rx[slot].opts1 & OWN), "fragmented frame was discarded and descriptor recycled");
    slot = (int)r->rx_cur;
    r->rx[slot].opts1 = OWN | (slot == NRX - 1 ? EOR : 0) | 1536;
    CHECK(nic.recv(&nic, frame, sizeof frame) == 0 && r->rx_cur == (u32)slot,
          "an OWN descriptor correctly means no completed packet");

    eri_hang = 1;
    before = now_ms;
    rc = eri_write(r, 0xC8, ERI_MASK_1111, 0x00080002u);
    elapsed = now_ms - before;
    CHECK(rc < 0 && elapsed >= 100 && elapsed <= 101,
          "stalled ERI handshake is bounded (%u ms)", elapsed);
    eri_hang = 0;
    store32(0x74, 0);

    printf("\n%s (%d failed)\n", fails ? "FAILED" : "ALL PASSED", fails);
    return fails != 0;
}
