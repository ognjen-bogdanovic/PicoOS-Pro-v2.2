/* Hardware layouts and the order of the steps follow OpenBSD's if_iwx.c:
 *   Copyright (c) 2014, 2016 genua gmbh; (c) 2014 Fixup Software Ltd.;
 *   (c) 2017, 2019, 2020 Stefan Sperling; (c) 2017-2019 Intel Corporation.
 * Used under the ISC/BSD terms of that file; see NOTICE-wifi.txt. */
/* wifi_intel.c -- Intel wireless, step 1: find the chip and read who it is.
 * Only reads device registers; no firmware, no radio yet. */
#include "pico.h"
#include "net.h"
#include "wpa.h"

/* The desktop calls this driver too: then nothing may be printed over the
 * screen, and the last failure is kept to show in the window. */
static int quiet;
static char last_fail[64], last_step[64];
static int has(const char *s, const char *w)
{
    for (; *s; s++) { int i = 0; while (w[i] && s[i] == w[i]) i++; if (!w[i]) return 1; }
    return 0;
}
static void say(const char *m)
{
    const char *q = m;
    while (*q == ' ') q++;
    if (*q >= '0' && *q <= '9') {
        int i = 0;
        for (; q[i] && q[i] != '\n' && i < 63; i++) last_step[i] = q[i];
        last_step[i] = 0;
    }
    if (has(m, "FAIL") || has(m, "not found")) {
        const char *p = m;
        while (*p == ' ') p++;
        int i = 0;
        for (; p[i] && p[i] != '\n' && i < 63; i++) last_fail[i] = p[i];
        last_fail[i] = 0;
    }
    if (!quiet) puts(m);
}
#define puts(m) say(m)
#define kprintf(...) do { if (!quiet) (kprintf)(__VA_ARGS__); } while (0)

#define MAXW 4
#define CSR_GP_CNTRL 0x024
#define CSR_HW_REV   0x028
#define CSR_HW_RF_ID 0x09C

static pci_dev_t w[MAXW];
static int online, want, keep_fw, fw_kept;
static u8 *txf;
static int nw;

int wifi_probe(void)
{
    for (nw = 0; nw < MAXW; nw++)
        if (!pci_find_class(0x02, 0x80, 0xFF, nw, &w[nw])) break;
    return nw;
}

u16 wifi_vendor(int i) { return i < nw ? pci_read16(w[i].bus, w[i].dev, w[i].fn, 0x00) : 0; }
u16 wifi_device(int i) { return i < nw ? pci_read16(w[i].bus, w[i].dev, w[i].fn, 0x02) : 0; }
const char *wifi_name(u16 v, u16 d) { (void)d; return v == 0x8086 ? "Intel" : "not Intel"; }
int wifi_is_atheros_rom(int i) { (void)i; return 0; }

void wifi_intel_report(void)
{
    for (int i = 0; i < nw; i++) {
        pci_dev_t *d = &w[i];
        u16 v = wifi_vendor(i);
        u32 sub = pci_read32(d->bus, d->dev, d->fn, 0x2C);
        kprintf("  id %x:%x  subsystem %x:%x\n", v, wifi_device(i), sub & 0xFFFF, sub >> 16);
        if (v != 0x8086) continue;

        u64 phys = pci_bar64(d, 0);
        if (!phys) { puts("  no register address (BAR0 is empty)\n"); continue; }

        /* switch on memory access, leave the rest as the firmware set it */
        u16 cmd = pci_read16(d->bus, d->dev, d->fn, 0x04);
        pci_write16(d->bus, d->dev, d->fn, 0x04, cmd | 0x0002);

        int high = (phys >> 32) != 0;
        volatile u8 *mm = high ? hmmio_map(phys, 0x1000) : (volatile u8 *)(u32)phys;
        if (!mm) { puts("  cannot reach the registers above 4 GB\n"); continue; }

        u32 rev = *(volatile u32 *)(mm + CSR_HW_REV);
        u32 rf  = *(volatile u32 *)(mm + CSR_HW_RF_ID);
        u32 gp  = *(volatile u32 *)(mm + CSR_GP_CNTRL);
        if (high) hmmio_unmap(mm);

        if (rev == 0xFFFFFFFFu) puts("  chip does not answer (powered down?)\n");
        else kprintf("  hw_rev %x  rf_id %x  gp_cntrl %x\n", rev, rf, gp);
    }
}

/* Step 2a: wake the chip. Same order as OpenBSD iwx_start_hw() for the
 * AX210 family: take ownership, software reset, start the MAC clock. */
#define CSR_HW_IF_CONFIG 0x000
#define CSR_RESET        0x020
#define CSR_MBOX_SET     0x088
#define CSR_GIO_CHICKEN  0x100
#define CSR_HPET_MEM     0x240
#define CSR_LINK_PWR     0x250
#define NIC_READY        0x00400000u
#define PREPARE          0x08000000u

static volatile u8 *rg;
static u32  rr(u32 o)        { return *(volatile u32 *)(rg + o); }
static void rs(u32 o, u32 b) { *(volatile u32 *)(rg + o) = rr(o) | b; }

static int poll(u32 o, u32 bit, int ms)
{
    while (ms-- > 0) { if (rr(o) & bit) return 1; net_delay(1); }
    return (rr(o) & bit) != 0;
}

static int hw_ready(void)
{
    rs(CSR_HW_IF_CONFIG, NIC_READY);
    if (!poll(CSR_HW_IF_CONFIG, NIC_READY, 2)) return 0;
    rs(CSR_MBOX_SET, 0x20);                 /* "the OS is alive" */
    return 1;
}

static void wake(void)
{
    int ok = hw_ready();
    if (!ok) {
        rs(CSR_LINK_PWR, 0x80000000u);
        net_delay(1);
        for (int t = 0; t < 10 && !ok; t++) {
            rs(CSR_HW_IF_CONFIG, PREPARE);
            for (int i = 0; i < 15 && !(ok = hw_ready()); i++) net_delay(1);
            if (!ok) net_delay(25);
        }
    }
    if (!ok) { puts("  FAIL 1: chip is not ready (the management engine may hold it)\n"); return; }
    puts("  1 ok: chip is ours\n");

    rs(CSR_RESET, 0x80);
    net_delay(6);
    puts("  2 ok: software reset sent\n");

    rs(CSR_GIO_CHICKEN, 0x00800000u);
    rs(CSR_HPET_MEM, 0xFFFF0000u);
    rs(CSR_HW_IF_CONFIG, 0x00080000u);
    rs(CSR_GP_CNTRL, 0x4);                  /* init done */
    if (!poll(CSR_GP_CNTRL, 0x1, 25)) { puts("  FAIL 3: clock did not start\n"); return; }
    puts("  3 ok: clock is running, chip is awake\n");
}

void wifi_intel_wake(void)
{
    online = 0;
    want = 0;
    if (!wifi_probe() || wifi_vendor(0) != 0x8086 || wifi_device(0) != 0x54F0) {
        puts("  no Intel 8086:54f0 found\n"); return;
    }
    pci_dev_t *d = &w[0];
    u64 phys = pci_bar64(d, 0);
    if (!phys) { puts("  BAR0 is empty\n"); return; }
    u16 cmd = pci_read16(d->bus, d->dev, d->fn, 0x04);
    pci_write16(d->bus, d->dev, d->fn, 0x04, cmd | 0x0002);
    int high = (phys >> 32) != 0;
    rg = high ? hmmio_map(phys, 0x1000) : (volatile u8 *)(u32)phys;
    if (!rg) { puts("  cannot reach the registers\n"); return; }
    wake();
    kprintf("  if_config %x  gp_cntrl %x\n", rr(CSR_HW_IF_CONFIG), rr(CSR_GP_CNTRL));
    if (high) hmmio_unmap(rg);
}

/* Step 3a: read Intel's firmware file and check its layout. Nothing is sent
 * to the chip yet. A file is a header followed by {type, length, data}. */
#define FW_NAME    "ax211.fw"
#define TLV_SEC_RT 19
#define TLV_IML    52

static u32 le32(const u8 *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24); }

void wifi_intel_fw(void)
{
    u32 size = 0;
    const u8 *f = (const u8 *)fs_mapdata(FW_NAME, &size);
    if (!f) { puts("  firmware file ax211.fw not found\n"); return; }
    if (size < 88 || le32(f) != 0 || le32(f + 4) != 0x0A4C5749u) {
        puts("  not an Intel firmware file\n"); return;
    }

    u32 off = 88, secs = 0, bytes = 0, seps = 0, iml = 0;
    while (off + 8 <= size) {
        u32 type = le32(f + off), len = le32(f + off + 4);
        off += 8;
        if (len > size - off) { puts("  FAIL: file is cut off\n"); return; }
        if (type == TLV_SEC_RT && len >= 4) {
            u32 addr = le32(f + off);
            if (addr == 0xFFFFCCCCu || addr == 0xAAAABBBBu) seps++;
            else { secs++; bytes += len - 4; }
        } else if (type == TLV_IML) {
            iml = len;
        }
        off += (len + 3) & ~3u;
    }
    kprintf("  file %d bytes\n", size);
    kprintf("  sections %d (%d bytes), separators %d, iml %d bytes\n", secs, bytes, seps, iml);
    if (secs && iml && seps == 2) puts("  firmware ok\n");
    else puts("  FAIL: parts are missing\n");
}

/* Step 3b: hand the firmware to the chip and wait for ALIVE. Follows the
 * AX210 boot sequence of OpenBSD iwx_ctxt_info_gen3_init(). The heap is
 * identity mapped, so a pointer is also the address the chip uses. */
#define UMAC_PRPH     0x300000u
#define UREG_CHICK    0xA05C00u
#define UREG_LOAD_ST  0xA05C40u
#define UREG_CPU_RUN  0xA05C44u
#define MAXSEC        128

static void wr(u32 o, u32 v) { *(volatile u32 *)(rg + o) = v; }
static void put16(u8 *p, u32 v) { *(u16 *)p = (u16)v; }
static void put32(u8 *p, u32 v) { *(u32 *)p = v; }
static void put64(u8 *p, const void *a) { put32(p, (u32)a); put32(p + 4, 0); }

static int nic_lock(void)
{
    rs(CSR_GP_CNTRL, 0x8);
    for (int i = 0; i < 150; i++) {
        if ((rr(CSR_GP_CNTRL) & 0x11) == 0x1) return 1;
        net_delay(1);
    }
    return 0;
}
static void prph_wr(u32 a, u32 v) { wr(0x444, ((a + UMAC_PRPH) & 0xFFFFFF) | (3u << 24)); wr(0x44C, v); }
static u32  prph_rd(u32 a)        { wr(0x448, ((a + UMAC_PRPH) & 0xFFFFFF) | (3u << 24)); return rr(0x450); }

/* page aligned, zeroed, and never handed back: the chip writes into it */
static u8 *dma(u32 len)
{
    u8 *raw = (u8 *)kmalloc(len + 4095);
    if (!raw) return NULL;
    mem_disown(raw);
    u8 *p = (u8 *)(((u32)raw + 4095u) & ~4095u);
    memset(p, 0, len);
    return p;
}

static u8 *ci, *scratch, *info, *iml, *rxfree, *rxused, *rxstat, *cmdq, *rxbuf, *cmdbuf;
static int built;

/* Memory the chip writes into (the firmware's paging area among it) has to be
 * fresh for every start. The blocks are allocated once, then reused in the same
 * order, zeroed, and filled again from the file. */
#define NBLK 90
static u8 *blk[NBLK];
static u32 blklen[NBLK];
static int nblk, curblk;

static u8 *again(u32 len)
{
    int i = curblk++;
    if (i >= NBLK) return NULL;
    if (i >= nblk || blklen[i] < len) {
        blk[i] = dma(len);
        blklen[i] = blk[i] ? len : 0;
        if (i >= nblk) nblk = i + 1;
    } else memset(blk[i], 0, len);
    return blk[i];
}

/* copy every section into its own block and list the addresses */
static int build(const u8 *f, u32 size)
{
    curblk = 0;
    ci = again(4096); scratch = again(4096); info = again(4096);
    rxfree = again(512 * 16); rxused = again(512 * 32); rxstat = again(4096);
    cmdq = again(256 * 256); rxbuf = again(64 * 4096); cmdbuf = again(16 * 4096);
    if (!ci || !scratch || !info || !rxfree || !rxused || !rxstat || !cmdq || !rxbuf || !cmdbuf) return 0;

    u32 off = 88, imllen = 0;
    int group = 0, n = 0;               /* 0 lmac, 1 umac, 2 paging */
    u8 *dram = scratch + 124;
    while (off + 8 <= size) {
        u32 type = le32(f + off), len = le32(f + off + 4);
        off += 8;
        if (len > size - off) return 0;
        if (type == TLV_SEC_RT && len >= 4) {
            u32 addr = le32(f + off);
            if (addr == 0xFFFFCCCCu || addr == 0xAAAABBBBu) { group++; n = 0; }
            else {
                if (group > 2 || n >= 64) return 0;
                u8 *s = again(len - 4);
                if (!s) return 0;
                memcpy(s, f + off + 4, len - 4);
                /* table order in memory is umac, lmac, paging */
                u32 slot = group == 0 ? 64 + n : group == 1 ? n : 128 + n;
                put64(dram + slot * 8, s);
                n++;
            }
        } else if (type == TLV_IML && len) {
            iml = again(len);
            if (!iml) return 0;
            memcpy(iml, f + off, len);
            imllen = len;
        }
        off += (len + 3) & ~3u;
    }
    if (!iml || group != 2) return 0;

    put16(scratch + 0, rr(CSR_HW_REV));
    put16(scratch + 4, 1660 / 4);                       /* size in words */
    put32(scratch + 8, (1u << 16) | (1u << 17) | 0xC0000u);
    put64(scratch + 48, rxfree);
    for (int i = 0; i < 64; i++) {                      /* 64 receive buffers */
        put16(rxfree + i * 16, i);
        put64(rxfree + i * 16 + 8, rxbuf + i * 4096);
    }

    put64(ci + 8,  info);
    put64(ci + 16, rxstat);
    put64(ci + 24, info + 2048);
    put64(ci + 32, info + 3072);
    put64(ci + 52, cmdq);
    put64(ci + 60, rxused);
    put16(ci + 68, 5);                                  /* 256 commands */
    put16(ci + 70, 9);                                  /* 512 receive  */
    put64(ci + 88, scratch);
    put32(ci + 96, 1660);
    built = imllen;
    return 1;
}

/* Messages from the chip: {u32 length, u8 code, u8 group, u16 seq, data},
 * one or more per receive buffer, each starting on a 64 byte boundary. */
static const u8 *find_msg(int group, int code, u32 *len, int show)
{
    for (int b = 0; b < 64; b++) {
        u32 off = 0;
        while (off + 8 <= 4096) {
            const u8 *p = rxbuf + b * 4096 + off;
            u32 lf = le32(p), n = lf & 0x3FFF;
            if (!lf || lf == 0x55550000u || n < 4 || off + 4 + n > 4096) break;
            if (show) kprintf("  msg group %x code %x, %d bytes\n", p[5], p[4], n - 4);
            if (p[4] == code && p[5] == group) { if (len) *len = n - 4; return p + 8; }
            off += (4 + n + 63) & ~63u;
        }
    }
    return NULL;
}

/* A command: header {code, group, index, queue, length, 0, version} and data
 * in memory, one descriptor pointing at it, then move the write pointer.
 * Only short commands (up to 12 bytes of data) so far. */
static int cmds;
static u8 mymac[6];
static void fw_error(void);

static void send_cmd(int group, int code, const void *data, u32 n)
{
    u8 *c = cmdbuf + (cmds & 15) * 4096, *t = cmdq + cmds * 256;
    memset(c, 0, 4096);
    c[0] = code; c[1] = group; c[2] = cmds; c[3] = 0;
    put16(c + 4, n);
    if (data) memcpy(c + 8, data, n);
    put16(t, n + 8 > 20 ? 2 : 1);       /* the first 20 bytes go apart */
    put16(t + 2, n + 8 > 20 ? 20 : n + 8);
    put64(t + 4, c);
    if (n + 8 > 20) { put16(t + 12, n + 8 - 20); put64(t + 14, c + 20); }
    cmds++;
    wr(0x460, cmds);                    /* queue 0 */
}

static void send(int group, int code, u32 data) { send_cmd(group, code, &data, 4); }

static const u8 *wait_msg(int group, int code, u32 *len)
{
    const u8 *m = NULL;
    for (int i = 0; i < 2000 && !(m = find_msg(group, code, len, 0)); i++) net_delay(1);
    return m;
}

/* first real commands: start the firmware's setup, then ask what we have */
static void first_commands(void)
{
    send(0x2, 0x03, 1u << 1);           /* INIT_EXTENDED_CFG: nvm */
    if (!wait_msg(0x2, 0x03, NULL)) { puts("  FAIL 10: no answer to the first command\n"); goto bad; }
    puts("  10 ok: the chip answers commands\n");
    send(0xC, 0x00, 0);                 /* NVM_ACCESS_COMPLETE */
    if (!wait_msg(0x0, 0x04, NULL)) { puts("  FAIL 11: setup did not complete\n"); goto bad; }
    puts("  11 ok: setup complete\n");

    send(0xC, 0x02, 0);                 /* NVM_GET_INFO */
    u32 len = 0;
    const u8 *r = wait_msg(0xC, 0x02, &len);
    if (!r) { puts("  FAIL 12: no chip information\n"); goto bad; }
    u32 a0 = rr(0x388), a1 = rr(0x38C);             /* set by the maker */
    if (!a0 && !a1) { a0 = rr(0x380); a1 = rr(0x384); }
    u8 m[6] = { a0 >> 24, a0 >> 16, a0 >> 8, a0, a1 >> 8, a1 };
    memcpy(mymac, m, 6);
    kprintf("  12 ok: MAC address %x:%x:%x:%x:%x:%x (%d bytes of info)\n",
            m[0], m[1], m[2], m[3], m[4], m[5], len);
    return;
bad:
    find_msg(0xFF, 0xFF, NULL, 1);
}

/* ---- scanning: listen on every channel and collect beacons ---- */
#define MAXNET 48
struct wnet { char name[33]; int dbm, ch; u8 bssid[6], group; };
static struct wnet *net;
static int nnet;
static u32 errtab;
static const char *join_name;
static u8 macq[148], pmk[32];

static void beacon(const u8 *p, u32 n)
{
    if (n < 64 + 38) return;
    const u8 *f = p + 64;               /* 64 byte receive description */
    u32 flen = p[0] | (p[1] << 8);
    if (flen > n - 64 || flen < 38 || (f[0] != 0x80 && f[0] != 0x50)) return;
    char name[33];
    name[0] = 0;
    for (u32 o = 36; o + 2 <= flen && o + 2 + f[o + 1] <= flen; o += 2 + f[o + 1])
        if (f[o] == 0 && f[o + 1] <= 32) {
            int k = 0;
            for (; k < f[o + 1] && f[o + 2 + k]; k++)
                name[k] = f[o + 2 + k] >= 32 && f[o + 2 + k] < 127 ? f[o + 2 + k] : '?';
            name[k] = 0;
            break;
        }
    if (!name[0]) return;               /* hidden network */
    int dbm = -(int)p[40], i = 0;
    while (i < nnet && strcmp(net[i].name, name)) i++;
    if (i == nnet) {
        if (nnet == MAXNET) return;
        strcpy(net[nnet++].name, name);
    } else if (dbm + (p[42] <= 14 ? 20 : 0) <=
               net[i].dbm + (net[i].ch <= 14 ? 20 : 0)) return;
    net[i].dbm = dbm;
    net[i].ch = p[42];
    memcpy(net[i].bssid, f + 16, 6);
    for (u32 o = 36; o + 2 <= flen && o + 2 + f[o + 1] <= flen; o += 2 + f[o + 1])
        if (f[o] == 48 && f[o + 1] >= 6) net[i].group = f[o + 7];
}

static int setup_cmd(int group, int code, const void *d, u32 n, const char *what)
{
    send_cmd(group, code, d, n);
    if (wait_msg(group, code, NULL)) return 1;
    kprintf("  FAIL: no answer to %s (int %x)\n", what, rr(0x008));
    find_msg(0xFF, 0xFF, NULL, 1);
    fw_error();
    return 0;
}

/* where the firmware writes down why it stopped (address from ALIVE) */
static void fw_error(void)
{
    u32 w[8];
    if (!errtab) return;
    wr(0x40C, errtab);                  /* reads move on by themselves */
    for (int i = 0; i < 8; i++) w[i] = rr(0x41C);
    kprintf("  error %x  valid %x\n  %x %x %x %x %x %x\n",
            w[1], w[0], w[2], w[3], w[4], w[5], w[6], w[7]);
}

static u32 rxrd, rxfill, frames;
static int done, auth_status = -1, assoc_status = -1, assoc_id, tx_seen;
static u8 *eap;                  /* last EAPOL message from the access point */
static u32 eap_len;
#define QN 64
#define QSZ 1600
static u8 *rxq, ap[6];
static u32 rxq_len[QN], qh, qt, tx_qid, tx_at;
static int tx_g24;
static int dead, silent, draining, tx_out, dhcping;
static u32 t_alive;
static char saved_name[33], saved_pass[64];

/* take every finished receive buffer, look at it, give it back */
static void rx_drain(void)
{
    if (draining) return;
    draining = 1;
    u32 closed = *(volatile u16 *)rxstat & 511;
    while (rxrd != closed) {
        u32 b = *(volatile u16 *)(rxused + rxrd * 32 + 4) & 0xFFF;
        rxrd = (rxrd + 1) & 511;
        if (b >= 64) continue;
        u8 *buf = rxbuf + b * 4096;
        for (u32 off = 0; off + 8 <= 4096; ) {
            u32 lf = le32(buf + off), n = lf & 0x3FFF;
            if (!lf || lf == 0x55550000u || n < 4 || off + 4 + n > 4096) break;
            const u8 *d = buf + off + 8;
            if (buf[off + 4] == 0xC1 && buf[off + 5] <= 1) {
                if (online && n >= 4 + 64 + 26 && (d[64] == 0xC0 || d[64] == 0xA0) &&
                    !memcmp(d + 68, mymac, 6) && !memcmp(d + 74, ap, 6))
                    dead = 1;               /* the router let us go */
                frames++;
                beacon(d, n - 4);
                const u8 *f = d + 64;   /* authentication answer for us? */
                if (n >= 4 + 64 + 30 && f[0] == 0xB0 && !memcmp(f + 4, mymac, 6))
                    auth_status = f[28] | (f[29] << 8);
                if (n >= 4 + 64 + 30 && f[0] == 0x10 && !memcmp(f + 4, mymac, 6)) {
                    assoc_status = f[26] | (f[27] << 8);
                    assoc_id = f[28] | ((f[29] & 0x3F) << 8);
                }
                u32 flen = d[0] | (d[1] << 8);
                if (online && n >= 4 + 64 + flen && flen > 40 && (f[0] & 0x0C) == 0x08 &&
                    !memcmp(f + 4, mymac, 6) && qh - qt < QN)
                    for (u32 o = 24; o <= 40; o += 2)
                        if (f[o] == 0xAA && f[o + 1] == 0xAA && f[o + 2] == 3 && !f[o + 5]) {
                            const u8 *pl = f + o + 8;
                            u32 el = flen - o - 8, type = (f[o + 6] << 8) | f[o + 7];
                            if (type == 0x888E) break;
                            if (type == 0x0800) el = (pl[2] << 8) | pl[3];
                            else if (type == 0x0806) el = 28;
                            if (el > flen - o - 8 || el > 1500) break;
                            u8 *e = rxq + (qh % QN) * QSZ;
                            memcpy(e, mymac, 6);
                            memcpy(e + 6, f + 16, 6);
                            memcpy(e + 12, f + o + 6, 2);
                            memcpy(e + 14, pl, el);
                            rxq_len[qh++ % QN] = el + 14;
                            silent = 0;
                            break;
                        }
                if (n >= 4 + 64 + flen && flen > 40 && (f[0] & 0x0C) == 0x08 &&
                    !memcmp(f + 4, mymac, 6))           /* EAPOL data? */
                    for (u32 o = 24; o <= 32 && o + 12 < flen; o += 2)
                        if (f[o] == 0xAA && f[o + 1] == 0xAA && f[o + 6] == 0x88 && f[o + 7] == 0x8E) {
                            u32 el = flen - o - 8;
                            if (el >= 99 && el <= 512) { memcpy(eap, f + o + 8, el); eap_len = el; }
                            break;
                        }
            }
            if (buf[off + 4] == 0x1C && buf[off + 5] == 0) { tx_seen = 1; if (tx_out) tx_out--; }
            if (buf[off + 4] == 0x0F && buf[off + 5] <= 1) done = 1;
            off += (4 + n + 63) & ~63u;
        }
        memset(buf, 0, 4096);
        put16(rxfree + (rxfill & 511) * 16, b);
        put64(rxfree + (rxfill & 511) * 16 + 8, buf);
        rxfill++;
        wr(0x1C80, (rxfill & 511) & ~7u);
    }
    draining = 0;
}

static u8 *txq, *txbc, *txbuf;

/* ---- association and the WPA2 four message handshake ---- */

/* send one frame (24 byte header + body) through the management queue */
static void tx(const u8 *frame, u32 len, u32 qid, u32 *at, int g24)
{
    u8 *c = txbuf + (*at & 15) * 2048, *t = txq + (*at & 255) * 256;
    memset(c, 0, 2048);
    c[0] = 0x1C; c[2] = *at; c[3] = qid;
    put16(c + 4, len);
    put16(c + 6, frame[1] & 0x40 ? 1 | 4 : 1 | 2 | 4);     /* encrypt? */
    put32(c + 8, 12 << 8);
    u32 ant = *at & 1 ? 1u << 15 : 1u << 14;              /* take turns */
    put32(c + 20, frame[1] & 0x40 ? ant | (1u << 8) | 2                   /* 12 Mbit */
                                  : ant | (g24 ? 0 : 1u << 8));
    memcpy(c + 32, frame, 24);
    memcpy(c + 56, frame + 24, len - 24);
    memset(t, 0, 256);
    put16(t, 3);
    put16(t + 2, 20);  put64(t + 4, c);
    put16(t + 12, 36); put64(t + 14, c + 20);
    put16(t + 22, len - 24); put64(t + 24, c + 56);
    put16(txbc + (*at & 255) * 2, len);
    *at = (*at + 1) & 0xFFFF;
    wr(0x460, (qid << 16) | *at);
}

static void header(u8 *f, int fc0, int fc1, const u8 *bssid)
{
    memset(f, 0, 24);
    f[0] = fc0; f[1] = fc1;
    memcpy(f + 4, bssid, 6);
    memcpy(f + 10, mymac, 6);
    memcpy(f + 16, bssid, 6);
}

static u32 rsn_ie(u8 *p, int group)
{
    static const u8 ie[22] = { 48, 20, 1,0, 0,0x0F,0xAC,4, 1,0, 0,0x0F,0xAC,4,
                               1,0, 0,0x0F,0xAC,2, 0,0 };
    memcpy(p, ie, 22);
    p[7] = group;               /* what the network uses for broadcasts */
    return 22;
}

/* one EAPOL-Key message back to the access point, signed with the KCK */
static void eapol_send(const u8 *bssid, int info, const u8 *nonce, const u8 *data, u32 dlen,
                       const u8 *kck, u32 qid, u32 *at, int g24)
{
    static u8 f[24 + 8 + 99 + 32];
    header(f, 0x08, 0x01, bssid);
    static const u8 llc[8] = { 0xAA,0xAA,3,0,0,0,0x88,0x8E };
    memcpy(f + 24, llc, 8);
    u8 *e = f + 32, mic[20];
    memset(e, 0, 99 + 32);
    e[0] = eap[0]; e[1] = 3; e[3] = 95 + dlen; e[4] = 2;
    e[5] = info >> 8; e[6] = info;
    memcpy(e + 9, eap + 9, 8);                  /* same counter as theirs */
    if (nonce) memcpy(e + 17, nonce, 32);
    e[98] = dlen;
    if (dlen) memcpy(e + 99, data, dlen);
    hmac_sha1(kck, 16, e, 99 + dlen, mic);
    memcpy(e + 81, mic, 16);
    tx(f, 32 + 99 + dlen, qid, at, g24);
}

static int wait_eapol(void)
{
    for (int i = 0; i < 1500 && !eap_len; i++) { rx_drain(); net_delay(1); }
    return eap_len != 0;
}

/* ---- first encrypted traffic: give the chip the key, ask for an address ---- */
static void first_data(const u8 *bssid, const u8 *tk, u32 qid, u32 at, int g24)
{
    static u8 key[80];
    if (!txf) txf = dma(1600);
    memset(key, 0, sizeof key);
    put32(key, 1);                              /* add */
    put32(key + 4, 1);                          /* station 0 */
    put32(key + 12, 2);                         /* CCMP */
    memcpy(key + 16, tk, 16);
    send_cmd(5, 0x18, key, sizeof key);
    if (!wait_msg(5, 0x18, NULL)) { puts("  27 FAIL: the chip did not take the key\n"); fw_error(); return; }
    puts("  27 ok: key is in the chip\n");

    if (!rxq) rxq = dma(QN * QSZ);
    if (!rxq) { puts("  FAIL: out of memory\n"); return; }
    memcpy(ap, bssid, 6);
    tx_qid = qid; tx_at = at; tx_g24 = g24;
    qh = qt = 0;
    online = 1;                                 /* stays up from here */
}

static void associate(const u8 *bssid, int g24, int group, u32 qid, u32 at)
{
    static u8 f[128];
    header(f, 0x00, 0x00, bssid);
    u8 *p = f + 24;
    put16(p, g24 ? 0x0431 : 0x0031);
    put16(p + 2, 10);
    p += 4;
    u32 sl = strlen(join_name);
    *p++ = 0; *p++ = sl; memcpy(p, join_name, sl); p += sl;
    static const u8 r24[] = { 1,8, 0x82,0x84,0x8b,0x96,0x0c,0x12,0x18,0x24,
                              50,4, 0x30,0x48,0x60,0x6c };
    static const u8 r5[]  = { 1,8, 0x8c,0x12,0x98,0x24,0xb0,0x48,0x60,0x6c };
    memcpy(p, g24 ? r24 : r5, g24 ? sizeof r24 : sizeof r5);
    p += g24 ? sizeof r24 : sizeof r5;
    p += rsn_ie(p, group);

    assoc_status = -1;
    eap_len = 0;
    for (int i = 0; i < 6 && assoc_status < 0; i++) {
        tx(f, p - f, qid, &at, g24);
        for (int k = 0; k < 300 && assoc_status < 0; k++) { rx_drain(); net_delay(1); }
    }
    if (assoc_status) { puts("  23 FAIL: association refused or silent\n"); return; }
    puts("  23 ok: associated\n");

    put32(macq + 4, 2);                         /* tell the chip: joined */
    put32(macq + 52, 1 << 2);
    put32(macq + 100, 1);
    put32(macq + 136, assoc_id);
    send_cmd(1, 0x28, macq, 148);

    if (!wait_eapol() || !(eap[6] & 0x80)) { puts("  24 FAIL: WPA2 message 1 did not arrive\n"); return; }
    puts("  24 ok: WPA2 message 1\n");

    /* our random number, and from both numbers the session keys */
    u8 anonce[32], snonce[32], seed[20], data[76], ptk[48];
    u32 lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    put32(seed, lo); put32(seed + 4, hi); memcpy(seed + 8, mymac, 6);
    put32(seed + 14, rr(0x0A0));
    wpa_prf(pmk, 32, "Init Counter", seed, 18, snonce, 32);
    memcpy(anonce, eap + 17, 32);
    int me = memcmp(mymac, bssid, 6) < 0, mn = memcmp(snonce, anonce, 32) < 0;
    memcpy(data,      me ? mymac : bssid, 6);
    memcpy(data + 6,  me ? bssid : mymac, 6);
    memcpy(data + 12, mn ? snonce : anonce, 32);
    memcpy(data + 44, mn ? anonce : snonce, 32);
    wpa_prf(pmk, 32, "Pairwise key expansion", data, 76, ptk, 48);

    u8 ie[22];
    rsn_ie(ie, group);
    eap_len = 0;
    eapol_send(bssid, 0x010A, snonce, ie, 22, ptk, qid, &at, g24);
    puts("  25 ok: message 2 sent\n");

    /* message 3 has a signature that only the right password can check */
    for (int tries = 0; tries < 4; tries++) {
        if (!wait_eapol()) break;
        if ((eap[5] & 0x01) && (eap[6] & 0x40)) {           /* MIC + install */
            static u8 copy[512];
            u8 mic[20];
            memcpy(copy, eap, eap_len);
            memset(copy + 81, 0, 16);
            u32 el = 4 + ((copy[2] << 8) | copy[3]);
            if (el > eap_len) break;
            hmac_sha1(ptk, 16, copy, el, mic);
            if (memcmp(mic, eap + 81, 16)) break;
            eapol_send(bssid, 0x030A, NULL, NULL, 0, ptk, qid, &at, g24);
            for (int k = 0; k < 100; k++) { rx_drain(); net_delay(1); }
            puts("  26 ok: PASSWORD ACCEPTED, WPA2 handshake complete!\n");
            first_data(bssid, ptk + 32, qid, at, g24);
            return;
        }
        eap_len = 0;                            /* message 1 again */
    }
    puts("  26 FAIL: wrong password?\n");
}

/* Joining, part 2: a station entry, a send queue, a time slot, and then the
 * first frame on the air: "may I authenticate?" (open system). */

static void authenticate(const u8 *bssid, int g24, int group)
{
    static u8 q[48];
    if (!txq) { txq = dma(256 * 256); txbc = dma(4096); txbuf = dma(16 * 2048); }
    if (!txq || !txbc || !txbuf) { puts("  FAIL: out of memory\n"); return; }
    memset(txq, 0, 256 * 256);
    memset(txbc, 0, 4096);

    memset(q, 0, sizeof q);             /* ADD_STA: the access point */
    memcpy(q + 8, bssid, 6);
    put32(q + 24, (3u << 26) | (3u << 28));
    u32 len = 0;
    send_cmd(1, 0x18, q, 48);
    const u8 *r = wait_msg(1, 0x18, &len);
    if (!r || len < 4 || (r[0] != 1)) { puts("  FAIL 18: station entry\n"); fw_error(); return; }
    puts("  18 ok: access point entered\n");

    memset(q, 0, sizeof q);             /* a queue of 256 for management */
    put32(q + 4, 1);                    /* station 0 */
    q[8] = 15;                          /* tid: management */
    put32(q + 16, 5);
    put64(q + 20, txbc);
    put64(q + 28, txq);
    send_cmd(5, 0x17, q, 36);
    r = wait_msg(5, 0x17, &len);
    if (!r || len < 8) { puts("  FAIL 19: send queue\n"); fw_error(); return; }
    u32 qid = r[0] | (r[1] << 8), at = (r[4] | (r[5] << 8)) & 255;
    kprintf("  19 ok: send queue %d\n", qid);

    memset(q, 0, sizeof q);             /* SESSION_PROTECTION: stay here */
    put32(q + 4, 1);
    put32(q + 12, 5000);
    send_cmd(3, 0x05, q, 24);
    if (!wait_msg(3, 0x05, NULL)) { puts("  FAIL 20: no time slot\n"); fw_error(); return; }
    for (int i = 0; i < 100; i++) { rx_drain(); net_delay(1); }
    puts("  20 ok: time slot\n");

    auth_status = -1;
    tx_seen = 0;
    for (int go = 0; go < 6 && auth_status < 0; go++, at++) {
        u8 *c = txbuf + go * 256, *t = txq + at * 256;
        memset(c, 0, 256);
        c[0] = 0x1C; c[2] = at; c[3] = qid;     /* TX_CMD */
        put16(c + 4, 30);                       /* frame length */
        put16(c + 6, 1 | 2 | 4);                /* our rate, not encrypted */
        put32(c + 8, 12 << 8);                  /* header is 24 bytes */
        put32(c + 20, (at & 1 ? 1u << 15 : 1u << 14) | (g24 ? 0 : 1u << 8));  /* 1 or 6 Mbit */
        u8 *h = c + 32;
        h[0] = 0xB0;                            /* authentication */
        memcpy(h + 4, bssid, 6);
        memcpy(h + 10, mymac, 6);
        memcpy(h + 16, bssid, 6);
        h[26] = 1;                              /* open system, message 1 */
        put16(t, 3);
        put16(t + 2, 20);  put64(t + 4, c);
        put16(t + 12, 36); put64(t + 14, c + 20);
        put16(t + 22, 6);  put64(t + 24, c + 56);
        put16(txbc + at * 2, 30);
        wr(0x460, (qid << 16) | ((at + 1) & 0xFFFF));
        for (int i = 0; i < 500 && auth_status < 0; i++) { rx_drain(); net_delay(1); }
    }
    kprintf("  21 %s\n", tx_seen ? "ok: the chip sent our question" : "FAIL: nothing was sent");
    if (auth_status == 0) {
        puts("  22 ok: modem answered: accepted!\n");
        associate(bssid, g24, group, qid, at);
    }
    else if (auth_status > 0) kprintf("  22 modem answered: refused, code %d\n", auth_status);
    else { puts("  22 FAIL: no answer from the modem\n"); fw_error(); }
}

/* Joining, part 1: put the chip on the access point's channel. Nothing is
 * sent over the air yet. Layouts as in OpenBSD iwx_auth(), firmware 77. */
static int wait_status(int code, const char *what)
{
    u32 len = 0;
    const u8 *r = wait_msg(1, code, &len);
    if (r && (len < 4 || !le32(r) || code != 0x2B)) return 1;
    kprintf("  FAIL: %s refused (int %x)\n", what, rr(0x008));
    find_msg(0xFF, 0xFF, NULL, 1);
    fw_error();
    return 0;
}

static void join(void)
{
    int t = 0;
    while (t < nnet && strcmp(net[t].name, join_name)) t++;
    if (t == nnet) { puts("  network not found, try again\n"); return; }
    int ch = net[t].ch, g24 = ch <= 14;
    kprintf("  joining %s (channel %d)\n", net[t].name, ch);

    static u8 q[148];
    memset(q, 0, sizeof q);             /* PHY_CONTEXT: add channel */
    put32(q + 4, 1);                    /* action: add */
    put32(q + 8, ch);
    q[12] = g24;                        /* band; 20 MHz wide */
    send_cmd(1, 0x08, q, 32);
    if (!wait_status(0x08, "channel")) return;

    memset(q, 0, sizeof q);             /* RLC_CONFIG: one receive chain */
    put32(q + 4, (3 << 1) | (1 << 10) | (1 << 12));
    send_cmd(5, 0x08, q, 32);
    if (!wait_msg(5, 0x08, NULL)) { puts("  FAIL: antenna setup\n"); fw_error(); return; }
    puts("  15 ok: chip is on the channel\n");

    memset(macq, 0, sizeof macq);       /* MAC_CONTEXT: we are a station */
    put32(macq + 4, 1);
    put32(macq + 8, 5);
    memcpy(macq + 16, mymac, 6);
    memcpy(macq + 24, net[t].bssid, 6);
    put32(macq + 32, g24 ? 0xF : 0);       /* basic rates */
    put32(macq + 36, 0x15);
    put32(macq + 52, (1 << 2) | (1 << 6)); /* take multicast and beacons */
    static const struct { u16 min, max; u8 aifs; u16 txop; } ac[4] = {
        { 15, 1023, 7, 0 }, { 15, 1023, 3, 0 }, { 7, 15, 2, 3008 }, { 3, 7, 2, 1504 } };
    for (int i = 0; i < 4; i++) {       /* queues BK, BE, VI, VO */
        u8 *a = macq + 60 + (i + 1) * 8;
        put16(a, ac[i].min); put16(a + 2, ac[i].max);
        a[4] = ac[i].aifs; a[5] = 1 << (i + 1);
        put16(a + 6, ac[i].txop);
    }
    put32(macq + 100 + 16, 100);           /* beacon interval */
    put32(macq + 100 + 24, 100);
    put32(macq + 100 + 32, 10);
    send_cmd(1, 0x28, macq, 148);
    if (!wait_status(0x28, "station")) return;
    puts("  16 ok: station made\n");

    memset(q, 0, sizeof q);             /* BINDING: station uses the channel */
    put32(q + 4, 1);
    put32(q + 12, 0xFFFFFFFFu);
    put32(q + 16, 0xFFFFFFFFu);
    send_cmd(1, 0x2B, q, 28);
    if (!wait_status(0x2B, "binding")) return;
    puts("  17 ok: ready to talk to the access point\n");
    authenticate(net[t].bssid, g24, net[t].group ? net[t].group : 4);
}

static void scan(void)
{
    static u8 q[1940];
    u32 v[7];

    v[0] = 3;                                   /* both antennas */
    if (!setup_cmd(1, 0x98, v, 4, "antennas")) return;
    v[0] = 3; v[1] = 0;
    if (!setup_cmd(1, 0x9B, v, 8, "bluetooth sharing")) return;
    v[0] = 0; v[1] = 0;
    if (!setup_cmd(2, 0x01, v, 8, "power timing")) return;
    memset(v, 0, sizeof v);
    v[0] = 0x5A5A | (0x10u << 16);              /* country ZZ: ask the chip */
    if (!setup_cmd(1, 0xC8, v, 28, "country")) return;
    v[0] = 0; v[1] = 3; v[2] = 3;
    if (!setup_cmd(1, 0x0C, v, 12, "scan setup")) return;
    puts("  13 ok: ready to scan\n");

    memset(q, 0, sizeof q);
    put32(q + 4, 6);                            /* priority */
    put16(q + 8, (1 << 1) | (1 << 2) | (1 << 7) | (1 << 11));  /* listen only */
    q[12] = q[13] = 10;                         /* dwell times */
    q[14] = 2; q[15] = 8; q[16] = 10;
    put16(q + 18, 300);
    put32(q + 36, 6);
    q[40] = q[41] = 110;
    static const u8 chans[] = { 1,2,3,4,5,6,7,8,9,10,11,12,13,
        36,40,44,48,52,56,60,64,100,104,108,112,116,120,124,128,132,136,140,
        149,153,157,161,165 };
    q[44] = 1 << 5;
    q[45] = sizeof chans;
    q[46] = 10; q[47] = 2;
    for (u32 i = 0; i < sizeof chans; i++) {
        u8 *c = q + 48 + i * 8;
        c[4] = chans[i];                        /* {flags 0, channel, */
        c[5] = chans[i] <= 14;                  /*  band: 1 = 2.4 GHz */
        c[6] = 1;                               /*  listen once}      */
    }
    q[586] = 1;                                 /* scan once */
    put16(q + 598, 24);                         /* probe request header */
    q[616] = 0x40;
    static const u8 r24[10] = { 1,8, 0x82,0x84,0x8b,0x96,0x0c,0x12,0x18,0x24 };
    static const u8 r5[10]  = { 1,8, 0x8c,0x12,0x98,0x24,0xb0,0x48,0x60,0x6c };
    memcpy(q + 640, r24, 10);                   /* rates per band */
    memcpy(q + 650, r5, 10);
    put16(q + 600, 24); put16(q + 602, 10);
    put16(q + 604, 34); put16(q + 606, 10);
    put16(q + 612, 44);
    memset(q + 620, 0xFF, 6);
    memset(q + 632, 0xFF, 6);

    if (!net) net = (struct wnet *)dma(MAXNET * sizeof *net);
    if (!eap) eap = dma(512);
    if (!net || !eap) { puts("  FAIL: out of memory\n"); return; }
    nnet = 0;
    send_cmd(1, 0x0D, q, sizeof q);

    rxrd = 0; rxfill = 64; frames = 0; done = 0;
    draining = 0;
    for (int ms = 0; ms < 15000 && !done; ms++) {
        rx_drain();
        if (rr(0x008) & (1u << 25)) { puts("  FAIL: the firmware stopped with an error\n"); fw_error(); break; }
        net_delay(1);
    }
    kprintf("  14 %s: %d frames, %d networks\n", done ? "ok" : "not finished", frames, nnet);
    if (join_name) { join(); return; }
    for (int i = 0; i < nnet; i++)
        kprintf("   %s   (channel %d, %d dBm)\n", net[i].name, net[i].ch, net[i].dbm);
}

/* Board settings from the .pnvm file: blocks of {SKU, hardware type, data};
 * take the block whose SKU the chip named in ALIVE. */
static u8 *pn_list;
static u32 pn_size;

static int load_pnvm(const u32 *sku, int fragmented)
{
    u32 size = 0;
    const u8 *f = (const u8 *)fs_mapdata("ax211.pnv", &size);
    if (!f) { puts("  ax211.pnv not found\n"); return 0; }
    u32 mac = (rr(CSR_HW_REV) & 0xFFF0) >> 4, rf = (rr(CSR_HW_RF_ID) & 0xFFF000) >> 12;
    int mine = 0, hw = 0, segs = 0;
    const u8 *data[64];
    u32 lens[64], total = 0;

    for (u32 off = 0; off + 8 <= size; ) {
        u32 type = le32(f + off), len = le32(f + off + 4);
        off += 8;
        if (len > size - off) return 0;
        const u8 *p = f + off;
        if (type == 64 && len >= 12) {                  /* a new SKU block */
            if (mine && hw && segs) break;
            mine = le32(p) == sku[0] && le32(p + 4) == sku[1] && le32(p + 8) == sku[2];
            hw = 0; segs = 0; total = 0;
        } else if (mine && type == 58 && len >= 4) {
            if ((u32)(p[0] | p[1] << 8) == mac && (u32)(p[2] | p[3] << 8) == rf) hw = 1;
        } else if (mine && type == TLV_SEC_RT && len > 4 && le32(p) != 0xDDDDEEEEu && segs < 64) {
            data[segs] = p + 4; lens[segs] = len - 4; total += len - 4; segs++;
        }
        off += (len + 3) & ~3u;
    }
    if (!mine || !hw || !segs) return 0;

    {
        if (fragmented) {                               /* a list of blocks */
            u8 *list = again(64 * 8);
            if (!list) return 0;
            for (int i = 0; i < segs; i++) {
                u8 *m = again(lens[i]);
                if (!m) return 0;
                memcpy(m, data[i], lens[i]);
                put64(list + i * 8, m);
            }
            pn_list = list;
        } else {                                        /* one block */
            u8 *m = again(total);
            if (!m) return 0;
            for (int i = 0, at = 0; i < segs; at += lens[i], i++) memcpy(m + at, data[i], lens[i]);
            pn_list = m;
        }
        pn_size = total;
    }
    put64(scratch + 16, pn_list);
    put32(scratch + 24, pn_size);
    return 1;
}

/* capability 32: the firmware takes the settings in separate pieces */
static int fw_fragmented(const u8 *f, u32 size)
{
    for (u32 off = 88; off + 8 <= size; ) {
        u32 type = le32(f + off), len = le32(f + off + 4);
        off += 8;
        if (len > size - off) break;
        if (type == 30 && len >= 8 && le32(f + off) == 1) return le32(f + off + 4) & 1;
        off += (len + 3) & ~3u;
    }
    return 0;
}

static int want_scan;
void wifi_intel_boot(void)
{
    fw_kept = 0;
    online = 0;
    want = 0;
    u32 size = 0;
    const u8 *f = (const u8 *)fs_mapdata(FW_NAME, &size);
    if (!f || size < 88 || le32(f + 4) != 0x0A4C5749u) { puts("  run 'wifi fw' first: no firmware\n"); return; }
    if (!wifi_probe() || wifi_vendor(0) != 0x8086 || wifi_device(0) != 0x54F0) {
        puts("  no Intel 8086:54f0 found\n"); return;
    }
    pci_dev_t *d = &w[0];
    u64 phys = pci_bar64(d, 0);
    if (!phys) { puts("  BAR0 is empty\n"); return; }
    u16 cmd = pci_read16(d->bus, d->dev, d->fn, 0x04);
    pci_write16(d->bus, d->dev, d->fn, 0x04, cmd | 0x0006);   /* memory + DMA */
    u16 r40 = pci_read16(d->bus, d->dev, d->fn, 0x40);
    pci_write16(d->bus, d->dev, d->fn, 0x40, r40 & 0x00FF);   /* no PCI retry */
    int high = (phys >> 32) != 0;
    rg = high ? hmmio_map(phys, 0x2000) : (volatile u8 *)(u32)phys;
    if (!rg) { puts("  cannot reach the registers\n"); return; }

    wake();
    if (!(rr(CSR_GP_CNTRL) & 0x1)) goto out;
    if (!build(f, size)) { puts("  FAIL 4: out of memory or bad file\n"); goto out; }
    puts("  4 ok: firmware is in memory\n");

    memset(rxbuf, 0, 64 * 4096);
    memset(rxused, 0, 512 * 32);
    for (int i = 0; i < 512; i++) {     /* 64 buffers to start with */
        put16(rxfree + i * 16, i % 64);
        put64(rxfree + i * 16 + 8, rxbuf + (i % 64) * 4096);
    }
    memset(cmdq, 0, 256 * 256);
    cmds = 0;
    memset(rxstat, 0, 4096);
    memset(info, 0, 4096);
    put64(scratch + 16, 0);             /* settings come after ALIVE */
    put32(scratch + 24, 0);
    wr(0x00C, 0);                       /* no interrupts, we look ourselves */
    wr(0x008, 0xFFFFFFFFu);
    wr(0x010, 0xFFFFFFFFu);
    if (!nic_lock()) { puts("  FAIL 5: cannot lock the chip\n"); goto stop; }
    prph_wr(UREG_CHICK, 1u << 24);      /* plain MSI cause register */
    wr(0x0A8, rr(0x0A8) | 0x800FFFFFu);
    wr(0x118, (u32)ci);  wr(0x11C, 0);
    wr(0x120, (u32)iml); wr(0x124, 0);
    wr(0x128, built);
    rs(0x000, 0x2);                     /* auto function boot */
    prph_wr(UREG_CPU_RUN, 1);
    puts("  5 ok: chip told to start\n");

    u32 cause = 0;
    for (int i = 0; i < 2000; i++) {
        cause = rr(0x008);
        if (cause & ((1u << 0) | (1u << 25) | (1u << 29))) break;
        net_delay(1);
    }
    if (!(cause & 1)) {
        puts("  FAIL 6: no ALIVE from the firmware\n");
        goto info;
    }
    wr(0x1C80, 64);                      /* give it the receive buffers */
    puts("  6 ok: ALIVE, the firmware is running\n");

    u32 len = 0;
    const u8 *a = NULL;
    for (int i = 0; i < 1000 && !(a = find_msg(0, 0x1, &len, 0)); i++) net_delay(1);
    if (!a || len < 128) {
        kprintf("  FAIL 7: cannot read the ALIVE message (%d)\n", len);
        find_msg(0xFF, 0xFF, NULL, 1);
        goto info;
    }
    errtab = le32(a + 108);
    u32 sku[3] = { le32(a + 116), le32(a + 120), le32(a + 124) };
    if ((a[0] | a[1] << 8) != 0xCAFE) { kprintf("  FAIL 7: firmware status %x\n", a[0] | a[1] << 8); goto info; }
    kprintf("  7 ok: firmware %d.%d, sku %x %x %x\n", le32(a + 100), le32(a + 104), sku[0], sku[1], sku[2]);

    if (!load_pnvm(sku, fw_fragmented(f, size))) { puts("  FAIL 8: no settings for this chip\n"); goto info; }
    puts("  8 ok: board settings loaded\n");
    wr(0x008, 0xFFFFFFFFu);
    prph_wr(0xA05C04, 1u << 20);        /* ring: settings are ready */
    const u8 *done = NULL;
    for (int i = 0; i < 2000 && !(done = find_msg(0x0C, 0xFE, NULL, 0)); i++) net_delay(1);
    if (done) {
        puts("  9 ok: chip accepted the settings\n");
        first_commands();
        if (want_scan) scan();
    } else {
        puts("  FAIL 9: no answer to the settings\n");
        find_msg(0xFF, 0xFF, NULL, 1);
    }
info:
    kprintf("  int %x  load %x  iml %x  rx %x\n",
            rr(0x008), prph_rd(UREG_LOAD_ST), rr(0x12C), *(volatile u16 *)rxstat);
    if (keep_fw && nnet) fw_kept = 1;      /* the desktop joins on this one */
    if (online || fw_kept) goto out;
stop:
    rs(CSR_RESET, 0x80);                /* stop it: nothing drives it yet */
    net_delay(6);
    pci_write16(d->bus, d->dev, d->fn, 0x04, (cmd | 0x0002) & ~0x0004);
out:
    if (high && !online && !keep_fw) hmmio_unmap(rg);
}

void wifi_intel_scan(void)
{
    want_scan = 1;
    wifi_intel_boot();
    want_scan = 0;
}

/* ---- the network card: ethernet frames in and out ---- */
static int card_send(netif_t *n, const u8 *e, u32 len)
{
    (void)n;
    if (!online || len < 14 || len > 1514) return -1;
    for (int i = 0; tx_out >= 12 && i < 100; i++) { rx_drain(); net_delay(1); }
    u8 *f = txf;
    if (!f) return -1;
    header(f, 0x08, 0x41, ap);                  /* to the router, encrypted */
    memcpy(f + 16, e, 6);
    static const u8 snap[6] = { 0xAA,0xAA,3,0,0,0 };
    memcpy(f + 24, snap, 6);
    memcpy(f + 30, e + 12, 2);
    memcpy(f + 32, e + 14, len - 14);
    u8 *ip = f + 32, *u = ip + (ip[0] & 15) * 4;
    if (e[12] == 8 && !e[13] && ip[9] == 17 && u[3] == 67 && len >= 14 + 20 + 8 + 12) {
        u[6] = u[7] = 0;                        /* DHCP: ask for answers to us */
        u[8 + 10] = 0;                          /* only, we cannot yet read */
    }                                           /* the router's broadcasts  */
    if (tx_out >= 12) tx_out = 0;
    tx_out++;
    tx(f, len - 14 + 32, tx_qid, &tx_at, tx_g24);
    rx_drain();
    return 0;
}

static int card_recv(netif_t *n, u8 *out, u32 max)
{
    if (online && n->ip && timer_ms() - t_alive > 4000) {    /* "are you there?" */
        u8 a[42];
        t_alive = timer_ms();
        memset(a, 0, sizeof a);
        memset(a, 0xFF, 6);
        memcpy(a + 6, mymac, 6);
        a[12] = 8; a[13] = 6; a[15] = 1; a[16] = 8; a[18] = 6; a[19] = 4; a[21] = 1;
        memcpy(a + 22, mymac, 6);
        for (int i = 0; i < 4; i++) {
            a[28 + i] = n->ip >> (24 - 8 * i);
            a[38 + i] = n->gw >> (24 - 8 * i);
        }
        silent++;
        card_send(n, a, sizeof a);
        if (rr(0x008) & (1u << 25)) dead = 1;       /* firmware stopped */
    }
    if (want && (dead || silent > 5 || !online)) want = 0;
    if (!online || dhcping) return 0;
    if (qh == qt) rx_drain();
    if (qh == qt) return 0;
    u32 len = rxq_len[qt % QN];
    if (len > max) len = max;
    memcpy(out, rxq + (qt++ % QN) * QSZ, len);
    return len;
}

static u32 be32(const u8 *p) { return ((u32)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }

static int dhcp_own(netif_t *n)
{
    static u8 *d;
    static const u8 xid[4] = { 0x50, 0x49, 0x43, 0x4F };
    u32 yi = 0, srv = 0;
    if (!d) d = dma(320);
    if (!d) return -1;
    dhcping = 1;
    for (int go = 0; go < 8; go++) {
        u8 *ip = d + 14, *u = ip + 20, *b = u + 8, *o = b + 240;
        memset(d, 0, 320);
        memset(d, 0xFF, 6);
        memcpy(d + 6, mymac, 6);
        d[12] = 8;
        ip[0] = 0x45; ip[2] = 1; ip[3] = 22; ip[8] = 64; ip[9] = 17;    /* 278 */
        memset(ip + 16, 0xFF, 4);
        u32 sum = 0;
        for (int i = 0; i < 20; i += 2) sum += (ip[i] << 8) | ip[i + 1];
        while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
        ip[10] = ~sum >> 8; ip[11] = ~sum;
        u[1] = 68; u[3] = 67; u[4] = 1; u[5] = 2;                       /* 258 */
        b[0] = 1; b[1] = 1; b[2] = 6;
        memcpy(b + 4, xid, 4);
        memcpy(b + 28, mymac, 6);
        memcpy(b + 236, "\x63\x82\x53\x63", 4);
        *o++ = 53; *o++ = 1; *o++ = yi ? 3 : 1;
        if (yi) {
            *o++ = 50; *o++ = 4;
            for (int i = 0; i < 4; i++) *o++ = yi >> (24 - 8 * i);
            *o++ = 54; *o++ = 4;
            for (int i = 0; i < 4; i++) *o++ = srv >> (24 - 8 * i);
        }
        *o++ = 55; *o++ = 3; *o++ = 1; *o++ = 3; *o++ = 6; *o = 255;
        puts(yi ? "  28 asking for the address the router offered\n"
                : "  28 asking the router for an address\n");
        card_send(n, d, 292);

        for (int t = 0; t < 700; t++) {
            rx_drain();
            while (qh != qt) {
                const u8 *e = rxq + (qt % QN) * QSZ;
                u32 el = rxq_len[qt++ % QN];
                const u8 *rip = e + 14, *ru = rip + (rip[0] & 15) * 4, *rb = ru + 8;
                if (el < 14 + 20 + 8 + 241 || e[12] != 8 || e[13] || rip[9] != 17 ||
                    ru[3] != 68 || rb[0] != 2 || memcmp(rb + 4, xid, 4)) continue;
                u32 type = 0, mask = 0xFFFFFF00u, gw = 0, dns = 0, id = be32(rip + 12);
                for (const u8 *x = rb + 240; x + 2 <= e + el && *x != 255; ) {
                    if (!*x) { x++; continue; }
                    if (x[0] == 53) type = x[2];
                    else if (x[0] == 1) mask = be32(x + 2);
                    else if (x[0] == 3) gw = be32(x + 2);
                    else if (x[0] == 6) dns = be32(x + 2);
                    else if (x[0] == 54) id = be32(x + 2);
                    x += 2 + x[1];
                }
                if (type == 2 && !yi) { yi = be32(rb + 16); srv = id; t = 700; }
                else if (type == 5 && yi) {
                    n->mask = mask;
                    n->gw = gw ? gw : srv;
                    n->dns = dns ? dns : n->gw;
                    n->ip_source = 1;
                    n->dhcp_lease = 0;
                    n->dhcp_flags = 0;
                    memset(n->gmac, 0, sizeof n->gmac);
                    n->ip = be32(rb + 16);
                    dhcping = 0;
                    return 0;
                } else if (type == 6) { yi = 0; t = 700; }
            }
            net_delay(2);
        }
    }
    dhcping = 0;
    return -1;
}

static void card_start(void)
{
    netif_t *n = NULL;
    int i;
    for (i = 0; i < net_count(); i++)
        if (net_at(i)->send == card_send) { n = net_at(i); break; }
    if (!n) { i = net_count(); n = net_register("wifi", &w[0], 0, NULL); }
    if (!n) { puts("  FAIL: no free network card slot\n"); return; }
    memcpy(n->mac, mymac, 6);
    n->send = card_send;
    n->recv = card_recv;
    n->link = 1;
    n->is_wifi = 1;
    n->ip = n->gw = 0;
    net_select(i);
    puts("  asking the router for an address...\n");
    t_alive = timer_ms(); dead = silent = tx_out = 0;
    int got = dhcp_own(n);
    if (got < 0) { puts("  28 FAIL: DHCP did not complete\n"); return; }
    kprintf("  28 ok: ONLINE over wifi, IP %d.%d.%d.%d\n",
            n->ip >> 24, (n->ip >> 16) & 255, (n->ip >> 8) & 255, n->ip & 255);
    want = 1;
    puts("  open the Browser\n");
}

static void join_with(const char *name, const char *pass)
{
    u32 sl = strlen(name);
    if (strlen(pass) < 8) { puts("  FAIL: a password has at least 8 characters\n"); return; }
    if (sl > 32) return;
    wpa_pmk(pass, (const u8 *)name, sl, pmk);
    if (name != saved_name) strncpy(saved_name, name, 32);
    if (pass != saved_pass) strncpy(saved_pass, pass, 63);
    join_name = name;
    wifi_intel_scan();
    if (!online) {
        puts("  did not get through, trying once more...\n");
        net_delay(1500);
        wifi_intel_scan();
    }
    join_name = NULL;
    if (online) card_start();
}

void wifi_intel_join(const char *name)
{
    char pass[64];
    int n = 0;
    (puts)("  password: ");
    for (;;) {
        int k = kbd_getchar();
        if (k == '\n' || k == '\r') break;
        if (k == '\b' || k == 127) { if (n) { n--; (puts)("\b \b"); } }
        else if (k >= 32 && k < 127 && n < 63) { pass[n++] = k; putc('*'); }
    }
    pass[n] = 0;
    putc('\n');
    join_with(name, pass);
    memset(pass, 0, sizeof pass);
}

/* For the desktop. The work takes seconds, so it runs as its own task and the
 * pointer keeps moving. op 0: scan, op 1: join, both return -2 (started);
 * op 2: ask again, -2 while busy. When done, a scan gives the number of
 * networks and "name\n" lines, a join gives 0, or -1 and what went wrong. */
static int job_op, job_busy, job_res;
static char job_name[33], job_pass[64], job_out[1700];

static void wifi_work(void)
{
    int r = -1, o = 0;
    quiet = 1;
    strcpy(last_fail, "no answer");
    if (job_op == 0) {
        nnet = 0;
        wifi_intel_scan();
        for (r = 0; r < nnet && o + 34 < (int)sizeof job_out; r++) {
            strcpy(job_out + o, net[r].name);
            o += strlen(net[r].name);
            job_out[o++] = '\n';
        }
        job_out[o] = 0;
    } else if (job_op == 3) {
        join_with(saved_name, saved_pass);
        want = 1;                               /* keep trying */
        t_alive = timer_ms(); dead = silent = 0;
        r = 0;
    } else {
        join_with(job_name, job_pass);         /* exactly like the terminal */
        memset(job_pass, 0, sizeof job_pass);
        netif_t *n = net_active();
        if (online && n && n->ip) {
            strcpy(job_out, "Connected over Wi-Fi");
            r = 0;
        } else strcpy(job_out, last_fail);
    }
    quiet = 0;
    job_res = r;
    job_busy = 0;
}

static void wifi_job(void *arg)
{
    (void)arg;
    wifi_work();
    task_exit(0);
}


int wifi_gui(int op, const char *name, const char *pass, char *out, int max)
{
    if (!wifi_probe() || wifi_vendor(0) != 0x8086 || max < 64) return -1;
    static u32 t0;
    if (job_busy) {
        if (timer_ms() - t0 < 150000) {             /* show where we are */
            strncpy(out, last_step, max - 1);
            out[max - 1] = 0;
            return -2;
        }
        job_busy = 0; quiet = 0;
        strcpy(job_out, "stopped at: ");
        strncpy(job_out + 12, last_step, 60);
        job_res = -1;
        op = 2;
    }
    if (op == 2) {
        int i = 0;
        for (; i < max - 1 && job_out[i]; i++) out[i] = job_out[i];
        out[i] = 0;
        return job_res;
    }
    job_op = op;
    job_out[0] = 0;
    strncpy(job_name, name, 32);
    strncpy(job_pass, pass, 63);
    job_busy = 1;
    t0 = timer_ms();
    last_step[0] = 0;
    if (task_create("wifi", wifi_job, NULL, NULL, NULL, 0) < 0) { job_busy = 0; return -1; }
    return -2;
}
