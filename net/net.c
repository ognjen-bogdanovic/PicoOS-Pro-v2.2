/* net.c -- the network stack: ethernet, ARP, IPv4, ICMP, UDP, DHCP, DNS,
 * TCP and a small HTTP client.
 *
 * The original baseline shipped without this directory (a network stub
 * answered every command with "no network card"). This is
 * the real thing, written to stay small:
 *
 *   - one receive path: net_pump() polls the card and feeds net_rx();
 *     there is no interrupt handler to get wrong, and a task that waits
 *     for a packet yields the CPU so the desktop keeps running meanwhile;
 *   - no IP fragmentation either way -- a fragment is dropped, nothing
 *     here ever sends one;
 *   - TCP is stop-and-wait on the way out (requests are small) and a
 *     proper sliding window on the way in (pages are not), with an
 *     advertised window that tracks how much room the reader has left.
 *
 * Plain HTTP only. Encrypted connections need TLS, which this kernel does
 * not have; https:// URLs fail with a clear message instead of a hang.
 */

#include "pico.h"
#include "dstore.h"
#include "net.h"
#include "tls.h"

/* ------------------------------------------------------------ helpers -- */

static u16 get16(const u8 *p) { return (u16)((p[0] << 8) | p[1]); }
static u32 get32(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static void put16(u8 *p, u16 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }
static void put32(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }

static u32 sum16(const u8 *p, u32 len, u32 acc)
{
    while (len > 1) { acc += (u32)((p[0] << 8) | p[1]); p += 2; len -= 2; }
    if (len) acc += (u32)(p[0] << 8);
    return acc;
}
static u16 fold(u32 acc)
{
    while (acc >> 16) acc = (acc & 0xFFFF) + (acc >> 16);
    return (u16)~acc;
}
static u16 csum(const u8 *p, u32 len) { return fold(sum16(p, len, 0)); }

/* checksum over a pseudo header plus the segment, for udp and tcp */
static u16 l4sum(u32 src, u32 dst, u8 proto, const u8 *seg, u32 len)
{
    u8 ph[12];
    put32(ph, src); put32(ph + 4, dst); ph[8] = 0; ph[9] = proto; put16(ph + 10, (u16)len);
    return fold(sum16(seg, len, sum16(ph, 12, 0)));
}

static const u8 bcast[6] = { 255, 255, 255, 255, 255, 255 };

/* ----------------------------------------------------------- the cards -- */

static netif_t nics[NET_MAX_NIC];
static int nnic, active_nic;
static void (*tap_fn)(const u8 *, u32);
static int tap_left;

/* Passive network discovery is active only while net_autonet() runs. */
static void auto_watch_arp(netif_t *n, const u8 *arp, u32 len);
static void auto_watch_ip(netif_t *n, u32 src, const u8 *src_mac);

netif_t *net_register(const char *name, pci_dev_t *pci, u32 io, volatile u32 *mmio)
{
    if (nnic >= NET_MAX_NIC) return NULL;
    netif_t *n = &nics[nnic++];
    memset(n, 0, sizeof *n);
    strncpy(n->name, name, sizeof n->name - 1);
    n->present = 1;
    n->io = io;
    n->mmio = mmio;
    if (pci) n->pci = *pci;
    return n;
}

void nic_undo_last(void) { if (nnic > 0) nnic--; }
int  net_count(void) { return nnic; }
netif_t *net_at(int i) { return (i >= 0 && i < nnic) ? &nics[i] : &nics[0]; }
netif_t *net_active(void) { return nnic ? &nics[active_nic] : NULL; }
int  net_select(int i) { if (i < 0 || i >= nnic) return -1; active_nic = i; return 0; }

void net_delay(u32 ms)
{
    u32 t0 = timer_ms();
    while ((u32)(timer_ms() - t0) < ms) task_yield();
}

/* A cable that was just plugged in takes a second or two to negotiate. */
int net_wait_link(netif_t *n, u32 ms)
{
    u32 t0 = timer_ms();
    for (;;) {
        net_pump(0);
        if (n->link) return 1;
        if ((u32)(timer_ms() - t0) >= ms) return 0;
        net_delay(20);
    }
}

/* DMA-able memory, aligned, never freed by a task dying */
void *net_alloc(u32 size, u32 align)
{
    if (align < 16) align = 16;
    u8 *raw = (u8 *)kmalloc(size + align + 8);
    if (!raw) return NULL;
    mem_disown(raw);
    u32 a = ((u32)raw + 4 + align - 1) & ~(align - 1);
    ((u32 *)a)[-1] = (u32)raw;
    memset((void *)a, 0, size);
    return (void *)a;
}
void net_free(void *p) { if (p) kfree((void *)((u32 *)p)[-1]); }

void net_init(void)
{
    nnic = 0;
    e1000_init();
    rtl8139_init();
    rtl8168_init();
    pcnet_init();
}

void net_tap(void (*fn)(const u8 *pkt, u32 len), int count)
{
    tap_fn = fn;
    tap_left = count;
}

/* ----------------------------------------------------------------- arp -- */

#define ARP_N 8
static struct { u32 ip; u8 mac[6]; u32 when; u32 seq; } arp_tab[ARP_N];
static u32 arp_seq;

static void arp_learn(u32 ip, const u8 *mac)
{
    int slot = -1, oldest = 0;
    for (int i = 0; i < ARP_N; i++) {
        if (arp_tab[i].ip == ip) { slot = i; break; }
        if (!arp_tab[i].ip) { slot = i; break; }
        if ((u32)(arp_tab[i].when - arp_tab[oldest].when) > 0x80000000u) oldest = i;
    }
    if (slot < 0) slot = oldest;
    arp_tab[slot].ip = ip;
    memcpy(arp_tab[slot].mac, mac, 6);
    arp_tab[slot].when = timer_ms();
    arp_tab[slot].seq = ++arp_seq;
    if (!arp_tab[slot].seq) arp_tab[slot].seq = ++arp_seq;
}

static int arp_find(u32 ip, u8 *mac)
{
    for (int i = 0; i < ARP_N; i++)
        if (arp_tab[i].ip == ip) { memcpy(mac, arp_tab[i].mac, 6); return 0; }
    return -1;
}

static volatile int tx_lock;

int net_send_packet(netif_t *n, u8 *dst_mac, const u8 *payload, u32 len, u16 ethertype)
{
    u8 f[NET_MTU + 8];
    if (!n || !n->present || !n->send || len > NET_MTU - 14) return -1;
    memcpy(f, dst_mac, 6);
    memcpy(f + 6, n->mac, 6);
    put16(f + 12, ethertype);
    memcpy(f + 14, payload, len);
    u32 total = len + 14;
    if (total < 60) { memset(f + total, 0, 60 - total); total = 60; }
    if (!memcmp(dst_mac, bcast, 6)) n->tx_broadcast++;
    else if (!(dst_mac[0] & 1)) n->tx_unicast++;

    while (!__sync_bool_compare_and_swap(&tx_lock, 0, 1)) task_yield();
    int r = n->send(n, f, total);
    __sync_lock_release(&tx_lock);
    n->tx_packets++;
    if (r >= 0) n->tx_ok++;
    else n->tx_fail++;
    return r;
}

static void arp_send(netif_t *n, u16 op, const u8 *dst_mac, u32 dst_ip, const u8 *tgt_mac)
{
    if (op == 1) n->tx_arp_requests++;
    u8 a[28];
    put16(a, 1); put16(a + 2, 0x0800); a[4] = 6; a[5] = 4; put16(a + 6, op);
    memcpy(a + 8, n->mac, 6); put32(a + 14, n->ip);
    memcpy(a + 18, tgt_mac, 6); put32(a + 24, dst_ip);
    net_send_packet(n, (u8 *)dst_mac, a, 28, 0x0806);
}

int net_arp_lookup(netif_t *n, u32 ip, u8 *mac_out)
{
    if (arp_find(ip, mac_out) == 0) return 0;
    static const u8 zero[6] = { 0 };
    for (int tries = 0; tries < 4; tries++) {
        arp_send(n, 1, bcast, ip, zero);
        u32 t0 = timer_ms();
        while ((u32)(timer_ms() - t0) < 400) {
            net_pump(0);
            if (arp_find(ip, mac_out) == 0) return 0;
            task_yield();
        }
    }
    n->arp_lookup_fails++;
    n->last_arp_ip = ip;
    return -1;
}

static u32 arp_entry_seq(u32 ip)
{
    for (int i = 0; i < ARP_N; i++)
        if (arp_tab[i].ip == ip) return arp_tab[i].seq;
    return 0;
}

static int arp_probe_wait(netif_t *n, u32 ip, u32 old_seq,
                          u32 old_gw_replies, u8 *mac_out, u32 timeout)
{
    u32 t0 = timer_ms();
    while ((u32)(timer_ms() - t0) < timeout) {
        net_pump(0);
        /* A gateway success is a newly received, validated targeted reply,
         * not merely the cache entry we deliberately preserved.  Other ARP
         * peers use the per-entry sequence to distinguish a new packet. */
        if (arp_find(ip, mac_out) == 0 &&
            (ip == n->gw ? n->gw_arp_replies != old_gw_replies
                         : arp_entry_seq(ip) != old_seq)) return 0;
        task_yield();
    }
    return -1;
}

int net_arp_probe(netif_t *n, u32 ip, u8 *mac_out)
{
    /* Never destroy a working route just to diagnose it.  A cached gateway
     * is first asked with an Ethernet-unicast ARP request.  If that repeat
     * probe is throttled or lost, broadcast discovery is still attempted,
     * and finally the proven cached route remains usable by real IP/TCP.
     * Return 0 for a fresh reply, 1 for retained cached-path operation, and
     * -1 only when there is no usable route at all. */
    static const u8 zero[6] = { 0 };
    u8 cached[6];
    int have_cached = arp_find(ip, cached) == 0;
    u32 old_seq = arp_entry_seq(ip);
    u32 old_gw_replies = n->gw_arp_replies;

    if (have_cached) {
        for (int tries = 0; tries < 2; tries++) {
            arp_send(n, 1, cached, ip, zero);
            if (arp_probe_wait(n, ip, old_seq, old_gw_replies,
                               mac_out, 250) == 0) return 0;
        }
    }
    for (int tries = 0; tries < 3; tries++) {
        arp_send(n, 1, bcast, ip, zero);
        if (arp_probe_wait(n, ip, old_seq, old_gw_replies,
                           mac_out, 300) == 0) return 0;
    }
    if (have_cached) {
        memcpy(mac_out, cached, 6);
        return 1;
    }
    n->arp_lookup_fails++;
    n->last_arp_ip = ip;
    return -1;
}

/* ------------------------------------------------------------------ ip -- */

static u16 ip_id;

int net_ip_send_raw(netif_t *n, u32 dst_ip, const u8 *dst_mac, u8 proto,
                    const u8 *payload, u32 len)
{
    if (!n || len > NET_MTU - 14 - 20) return -1;
    u8 pkt[NET_MTU];
    pkt[0] = 0x45; pkt[1] = 0;
    put16(pkt + 2, (u16)(20 + len));
    put16(pkt + 4, ++ip_id);
    put16(pkt + 6, 0x4000);              /* don't fragment */
    pkt[8] = 64; pkt[9] = proto;
    put16(pkt + 10, 0);
    put32(pkt + 12, n->ip);
    put32(pkt + 16, dst_ip);
    put16(pkt + 10, csum(pkt, 20));
    memcpy(pkt + 20, payload, len);
    return net_send_packet(n, (u8 *)dst_mac, pkt, 20 + len, 0x0800);
}

int net_ip_send(netif_t *n, u32 dst_ip, u8 proto, const u8 *payload, u32 len)
{
    if (!n || !n->ip) return -1;
    u8 mac[6];
    if (dst_ip == 0xFFFFFFFFu) memcpy(mac, bcast, 6);
    else {
        u32 hop = ((dst_ip ^ n->ip) & n->mask) == 0 ? dst_ip : n->gw;
        if (!hop) return -1;
        if (net_arp_lookup(n, hop, mac) < 0) return -1;
    }
    return net_ip_send_raw(n, dst_ip, mac, proto, payload, len);
}

/* ---------------------------------------------------------------- icmp -- */

static volatile u16 ping_seq, ping_got;

static void icmp_input(netif_t *n, u32 src, const u8 *p, u32 len)
{
    if (len < 8 || csum(p, len) != 0) return;
    if (p[0] == 8) {                                     /* echo request */
        u8 r[NET_MTU];
        if (len > sizeof r - 40) return;
        memcpy(r, p, len);
        r[0] = 0; put16(r + 2, 0);
        put16(r + 2, csum(r, len));
        net_ip_send(n, src, 1, r, len);
    } else if (p[0] == 0) {                              /* echo reply */
        ping_got = get16(p + 6);
    }
}

int net_ping(u32 ip, u32 timeout_ms)
{
    netif_t *n = net_active();
    if (!n || !n->ip) return -1;
    u8 m[40];
    memset(m, 0, sizeof m);
    m[0] = 8;
    put16(m + 4, 0x5049);
    u16 seq = ++ping_seq;
    put16(m + 6, seq);
    for (int i = 8; i < 40; i++) m[i] = (u8)('a' + (i & 15));
    put16(m + 2, csum(m, 40));
    ping_got = 0;
    u32 t0 = timer_ms();
    if (net_ip_send(n, ip, 1, m, 40) < 0) return -1;
    while ((u32)(timer_ms() - t0) < timeout_ms) {
        net_pump(0);
        if (ping_got == seq) { u32 d = timer_ms() - t0; return d ? (int)d : 1; }
        task_yield();
    }
    return -1;
}

/* ----------------------------------------------------------------- udp -- */

/* One datagram is remembered per local port we are waiting on. That is all
 * dhcp and dns need: ask, then wait for the answer. */
static struct { u16 port; u8 buf[600]; u32 len; volatile int have; u32 from; } udp_slot[2];

int udp_send(netif_t *n, u32 dst_ip, u16 sport, u16 dport, const u8 *data, u32 len, int broadcast)
{
    u8 d[NET_MTU];
    if (!n || len > NET_MTU - 14 - 28) return -1;
    put16(d, sport); put16(d + 2, dport); put16(d + 4, (u16)(8 + len)); put16(d + 6, 0);
    memcpy(d + 8, data, len);
    u16 c = l4sum(n->ip, dst_ip, 17, d, 8 + len);
    put16(d + 6, c ? c : 0xFFFF);
    if (broadcast) return net_ip_send_raw(n, dst_ip, bcast, 17, d, 8 + len);
    return net_ip_send(n, dst_ip, 17, d, 8 + len);
}

static void udp_input(netif_t *n, u32 src, u32 dst, const u8 *p, u32 len)
{
    (void)dst;
    if (len < 8) return;
    u16 sport = get16(p), dport = get16(p + 2), ulen = get16(p + 4);
    if (ulen < 8 || ulen > len) return;
    if (sport == 67 && dport == 68) n->rx_dhcp++;
    for (int i = 0; i < 2; i++) {
        if (udp_slot[i].port != dport || udp_slot[i].have) continue;
        u32 l = ulen - 8u;
        if (l > sizeof udp_slot[i].buf) l = sizeof udp_slot[i].buf;
        memcpy(udp_slot[i].buf, p + 8, l);
        udp_slot[i].len = l;
        udp_slot[i].from = src;
        udp_slot[i].have = 1;
        return;
    }
}

static int udp_listen(u16 port)
{
    for (int i = 0; i < 2; i++) {
        if (__sync_bool_compare_and_swap(&udp_slot[i].port, 0, port)) {
            udp_slot[i].have = 0;
            return i;
        }
    }
    return -1;
}
static void udp_unlisten(int i) { if (i >= 0) { udp_slot[i].port = 0; udp_slot[i].have = 0; } }
static int udp_wait(int i, u32 ms)
{
    u32 t0 = timer_ms();
    while ((u32)(timer_ms() - t0) < ms) {
        net_pump(0);
        if (udp_slot[i].have) return 0;
        task_yield();
    }
    return -1;
}

/* ---------------------------------------------------------------- dhcp -- */

static u32 xid_seed;
static u32 rnd(void)
{
    xid_seed = xid_seed * 1664525u + 1013904223u + timer_ms();
    return xid_seed;
}

static int dhcp_build(netif_t *n, u8 *b, u32 xid, int type, u32 req_ip,
                      u32 server, int renewing)
{
    memset(b, 0, 300);
    b[0] = 1; b[1] = 1; b[2] = 6;
    put32(b + 4, xid);
    put16(b + 10, 0x8000);                       /* ask for a broadcast reply */
    memcpy(b + 28, n->mac, 6);
    if (renewing) put32(b + 12, req_ip);         /* ciaddr for T1/T2 */
    put32(b + 236, 0x63825363u);
    u8 *o = b + 240;
    *o++ = 53; *o++ = 1; *o++ = (u8)type;
    *o++ = 61; *o++ = 7; *o++ = 1; memcpy(o, n->mac, 6); o += 6;
    *o++ = 12; *o++ = 6; memcpy(o, "picoos", 6); o += 6;
    if (!renewing && req_ip) { *o++ = 50; *o++ = 4; put32(o, req_ip); o += 4; }
    if (!renewing && server) { *o++ = 54; *o++ = 4; put32(o, server); o += 4; }
    *o++ = 55; *o++ = 7; *o++ = 1; *o++ = 3; *o++ = 6; *o++ = 15;
    *o++ = 51; *o++ = 58; *o++ = 59;
    *o++ = 255;
    /* BOOTP compatibility: some relays and routers silently discard short
     * DHCP frames.  Zero padding after the end option is explicitly legal. */
    while ((u32)(o - b) < 300) *o++ = 0;
    return (int)(o - b);
}

/* returns the message type, fills what the reply carries */
static int dhcp_parse(const u8 *b, u32 len, u32 xid, u32 *yi, u32 *mask,
                      u32 *gw, u32 *dns, u32 *srv, u32 *lease, u32 *t1, u32 *t2)
{
    if (len < 241 || b[0] != 2 || get32(b + 4) != xid || get32(b + 236) != 0x63825363u) return -1;
    *yi = get32(b + 16);
    int type = -1;
    for (u32 i = 240; i < len;) {
        u8 c = b[i];
        if (c == 255) break;
        if (c == 0) { i++; continue; }
        if (i + 1 >= len) break;
        u8 l = b[i + 1];
        if (i + 2 + l > len) break;
        const u8 *v = b + i + 2;
        if (c == 53 && l >= 1) type = v[0];
        else if (c == 1 && l >= 4) *mask = get32(v);
        else if (c == 3 && l >= 4) *gw = get32(v);
        else if (c == 6 && l >= 4) *dns = get32(v);
        else if (c == 54 && l >= 4) *srv = get32(v);
        else if (c == 51 && l >= 4) *lease = get32(v);
        else if (c == 58 && l >= 4) *t1 = get32(v);
        else if (c == 59 && l >= 4) *t2 = get32(v);
        i += 2u + l;
    }
    return type;
}

static volatile int dhcp_active;

/* DHCP runs both in the desktop's connect worker and in the persistent
 * maintenance task.  The check-and-set must be atomic now that those can be
 * scheduled at the same time. */
static int dhcp_lock(void) { return __sync_bool_compare_and_swap(&dhcp_active, 0, 1); }
static void dhcp_unlock(void) { __sync_lock_release(&dhcp_active); }

#define DHCP_F_REDISCOVER 1u

static void dhcp_lease_clear(netif_t *n)
{
    n->dhcp_server = 0;
    n->dhcp_lease = 0;
    n->dhcp_renew_at = n->dhcp_rebind_at = n->dhcp_expire_at = 0;
}

static void dhcp_lease_arm(netif_t *n, u32 server, u32 lease, u32 t1, u32 t2)
{
    if (!lease) lease = 3600;
    if (lease > 1000000u) lease = 1000000u;  /* keep ms intervals wrap-safe */
    if (lease == 1) { t1 = t2 = 1; }
    else {
        if (!t1 || t1 >= lease) t1 = lease / 2;
        if (!t1) t1 = 1;
        if (!t2 || t2 <= t1 || t2 >= lease) t2 = lease * 7u / 8u;
        if (t2 <= t1 || t2 >= lease) t2 = lease - 1;
    }
    u32 start = timer_ms();
    n->dhcp_server = server;
    n->dhcp_lease = lease;
    n->dhcp_renew_at = start + t1 * 1000u;
    n->dhcp_rebind_at = start + t2 * 1000u;
    n->dhcp_expire_at = start + lease * 1000u;
    n->dhcp_retry_at = 0;
    n->dhcp_flags &= ~DHCP_F_REDISCOVER;
}

int net_dhcp(netif_t *n)
{
    if (!n || !n->present) return -1;
    if (!dhcp_lock()) return -1;
    n->ip = 0; n->mask = 0; n->gw = 0; n->dns = 0; n->ip_source = 0;
    memset(n->gmac, 0, sizeof n->gmac);
    memset(arp_tab, 0, sizeof arp_tab);       /* never reuse a previous lease's route */
    dhcp_lease_clear(n);
    n->dhcp_offers = 0; n->dhcp_acks = 0;
    if (!net_wait_link(n, 5000)) { dhcp_unlock(); return -2; }
    int slot = udp_listen(68);
    if (slot < 0) { dhcp_unlock(); return -1; }
    xid_seed ^= (n->mac[5] << 8) ^ n->mac[4];
    u8 b[320];
    int result = -1;

    for (int attempt = 0; attempt < 4 && result < 0; attempt++) {
        u32 xid = rnd();
        int l = dhcp_build(n, b, xid, 1, 0, 0, 0);
        udp_slot[slot].have = 0;
        udp_send(n, 0xFFFFFFFFu, 68, 67, b, (u32)l, 1);

        u32 yi = 0, mask = 0, gw = 0, dns = 0, srv = 0;
        u32 lease = 0, t1 = 0, t2 = 0;
        int got = 0;
        u32 t0 = timer_ms();
        while (!got && (u32)(timer_ms() - t0) < 2500) {
            if (udp_wait(slot, 100) < 0) continue;
            int t = dhcp_parse(udp_slot[slot].buf, udp_slot[slot].len, xid, &yi, &mask, &gw, &dns, &srv,
                               &lease, &t1, &t2);
            udp_slot[slot].have = 0;
            if (t == 2) { n->dhcp_offers++; got = 1; }
        }
        if (!got) continue;

        l = dhcp_build(n, b, xid, 3, yi, srv, 0);
        udp_send(n, 0xFFFFFFFFu, 68, 67, b, (u32)l, 1);
        u32 ai = 0, am = mask, ag = gw, ad = dns, as = 0;
        lease = t1 = t2 = 0;
        t0 = timer_ms();
        while ((u32)(timer_ms() - t0) < 2500) {
            if (udp_wait(slot, 100) < 0) continue;
            int t = dhcp_parse(udp_slot[slot].buf, udp_slot[slot].len, xid, &ai, &am, &ag, &ad, &as,
                               &lease, &t1, &t2);
            udp_slot[slot].have = 0;
            if (t == 5) {
                n->ip = ai ? ai : yi;
                n->mask = am ? am : 0xFFFFFF00u;
                n->gw = ag;
                n->dns = ad ? ad : ag;
                n->ip_source = 1;
                n->dhcp_acks++;
                dhcp_lease_arm(n, as ? as : srv, lease, t1, t2);
                result = 0;
                break;
            }
            if (t == 6) break;                      /* NAK: start over */
        }
    }
    udp_unlisten(slot);
    dhcp_unlock();
    return result;
}

/* Renewing and rebinding use ciaddr and deliberately omit options 50/54.
 * A timeout is not a lost lease: the old address, gateway and DNS remain in
 * force until a NAK or the actual expiry deadline. */
static int dhcp_request(netif_t *n, int rebind)
{
    if (!dhcp_lock()) return -2;
    int slot = udp_listen(68);
    if (slot < 0) { dhcp_unlock(); return -1; }

    u32 old_ip = n->ip, old_server = n->dhcp_server;
    u32 old_lease = n->dhcp_lease;
    u32 xid = rnd();
    u8 b[320];
    int l = dhcp_build(n, b, xid, 3, old_ip, old_server, 1);
    int result = -1;

    for (int attempt = 0; attempt < 3 && result == -1; attempt++) {
        udp_slot[slot].have = 0;
        int bc = rebind || !old_server;
        u32 dst = bc ? 0xFFFFFFFFu : old_server;
        if (udp_send(n, dst, 68, 67, b, (u32)l, bc) < 0) continue;
        u32 started = timer_ms();
        while ((u32)(timer_ms() - started) < 900) {
            if (udp_wait(slot, 100) < 0) continue;
            u32 ai = 0, am = n->mask, ag = n->gw, ad = n->dns, as = 0;
            u32 lease = 0, t1 = 0, t2 = 0;
            u32 from = udp_slot[slot].from;
            int t = dhcp_parse(udp_slot[slot].buf, udp_slot[slot].len, xid,
                               &ai, &am, &ag, &ad, &as, &lease, &t1, &t2);
            udp_slot[slot].have = 0;
            if (t == 6) { result = -3; break; }       /* explicit NAK */
            if (t != 5 || (ai && ai != old_ip)) continue;

            n->ip = old_ip;
            n->mask = am ? am : 0xFFFFFF00u;
            n->gw = ag;
            n->dns = ad ? ad : ag;
            n->ip_source = 1;
            n->dhcp_acks++;
            n->dhcp_renews++;
            u32 server = as ? as : (from ? from : old_server);
            dhcp_lease_arm(n, server, lease ? lease : old_lease, t1, t2);
            result = 0;
            break;
        }
    }
    udp_unlisten(slot);
    dhcp_unlock();
    return result;
}

static void dhcp_drop_and_rediscover(netif_t *n)
{
    n->ip = 0; n->mask = 0; n->gw = 0; n->dns = 0; n->ip_source = 0;
    memset(n->gmac, 0, sizeof n->gmac);
    dhcp_lease_clear(n);
    n->dhcp_flags |= DHCP_F_REDISCOVER;
    n->dhcp_retry_at = timer_ms();
}

void net_lease_service(void)
{
    netif_t *n = net_active();
    if (!n || !n->present) return;
    u32 now = timer_ms();

    if (n->dhcp_flags & DHCP_F_REDISCOVER) {
        if (dhcp_active || (int)(now - n->dhcp_retry_at) < 0) return;
        if (!n->link) { n->dhcp_retry_at = now + 1000u; return; }
        if (net_dhcp(n) < 0) {
            n->dhcp_flags |= DHCP_F_REDISCOVER;
            n->dhcp_retry_at = timer_ms() + 5000u;
        }
        return;
    }
    if (n->ip_source != 1 || !n->ip || !n->dhcp_lease) return;

    if ((int)(now - n->dhcp_expire_at) >= 0) {
        dhcp_drop_and_rediscover(n);
        return;
    }
    if (!n->link || dhcp_active) return;

    if ((int)(now - n->dhcp_rebind_at) >= 0) {
        int r = dhcp_request(n, 1);                 /* T2: broadcast */
        if (r == -3) { dhcp_drop_and_rediscover(n); return; }
        if (r < 0) {
            n->dhcp_renew_fails++;
            n->dhcp_rebind_at = timer_ms() + 2000u;
        }
        return;
    }
    if ((int)(now - n->dhcp_renew_at) >= 0) {
        int r = dhcp_request(n, 0);                 /* T1: server unicast */
        if (r == -3) { dhcp_drop_and_rediscover(n); return; }
        if (r < 0) {
            n->dhcp_renew_fails++;
            n->dhcp_renew_at = timer_ms() + 2000u;
        }
    }
}

static int net_task_pid;
static void net_range_job_cleanup(void);
static void net_fetch_job_cleanup(void);

static void net_task_main(void *arg)
{
    (void)arg;
    for (;;) {
        net_pump(5);
        net_lease_service();
        net_range_job_cleanup();
        net_fetch_job_cleanup();
    }
}

int net_task_start(void)
{
    if (net_task_pid) {
        if (!task_done(net_task_pid)) return net_task_pid;
        task_reap(net_task_pid);
        net_task_pid = 0;
    }
    int pid = task_create("network", net_task_main, NULL, NULL, NULL, 0);
    if (pid < 0) return pid;
    net_task_pid = pid;
    return pid;
}

/* ------------------------------------------------ passive auto config --
 *
 * Some routers do not answer DHCP even though ordinary IPv4 traffic is
 * visible.  In that case, and only in that case, learn a private gateway
 * from genuine ARP-request evidence, probe a candidate address and use a
 * conservative /24.  IPv4-only peers are never promoted to gateways.
 */
#define AUTO_PEERS 16

typedef struct {
    u32 ip;
    u8 mac[6];
    u16 arp_requests, arp_replies, ip_packets;
    u32 targets[4];
    u8 target_count;
} auto_peer_t;

static struct {
    netif_t *n;
    int active, count;
    auto_peer_t peers[AUTO_PEERS];
} auto_obs;

static int auto_private(u32 ip)
{
    u32 a = ip >> 24, b = (ip >> 16) & 255;
    if (!(ip & 255) || (ip & 255) == 255) return 0;
    return a == 10 || (a == 172 && b >= 16 && b <= 31) ||
           (a == 192 && b == 168);
}

static auto_peer_t *auto_peer(netif_t *n, u32 ip, const u8 *mac)
{
    if (!auto_obs.active || auto_obs.n != n || !auto_private(ip)) return NULL;
    int i;
    for (i = 0; i < auto_obs.count; i++) if (auto_obs.peers[i].ip == ip) break;
    if (i == auto_obs.count) {
        if (auto_obs.count == AUTO_PEERS) return NULL;
        memset(&auto_obs.peers[i], 0, sizeof auto_obs.peers[i]);
        auto_obs.peers[i].ip = ip;
        auto_obs.count++;
    }
    memcpy(auto_obs.peers[i].mac, mac, 6);
    return &auto_obs.peers[i];
}

static void auto_watch_arp(netif_t *n, const u8 *a, u32 len)
{
    if (len < 28) return;
    u16 op = get16(a + 6);
    u32 sip = get32(a + 14), tip = get32(a + 24);
    auto_peer_t *p = auto_peer(n, sip, a + 8);
    if (!p) return;
    if (op == 1) p->arp_requests++;
    else if (op == 2) p->arp_replies++;
    if (op != 1 || tip == sip || !auto_private(tip)) return;
    for (int i = 0; i < p->target_count; i++) if (p->targets[i] == tip) return;
    if (p->target_count < 4) p->targets[p->target_count++] = tip;
}

static void auto_watch_ip(netif_t *n, u32 src, const u8 *src_mac)
{
    auto_peer_t *p = auto_peer(n, src, src_mac);
    if (p) p->ip_packets++;
}

static auto_peer_t *auto_gateway(void)
{
    auto_peer_t *best = NULL;
    u32 best_score = 0;
    for (int i = 0; i < auto_obs.count; i++) {
        auto_peer_t *p = &auto_obs.peers[i];
        /* Ordinary IPv4 packets prove only that a peer exists, not that it
         * routes anything.  Require actual ARP requests seeking at least one
         * other private host before considering this peer as a gateway. */
        if (!p->arp_requests || !p->target_count) continue;
        u32 score = 1u + 4u * p->arp_requests + p->arp_replies +
                    p->ip_packets + 3u * p->target_count;
        if ((p->ip & 255) == 1) score += 40;       /* usual home gateway */
        if (!best || score > best_score) { best = p; best_score = score; }
    }
    return best;
}

static int auto_seen(u32 ip)
{
    for (int i = 0; i < auto_obs.count; i++)
        if (auto_obs.peers[i].ip == ip) return 1;
    return 0;
}

/* RFC 5227-style probe: sender address 0.0.0.0, so we do not claim the
 * candidate before two unanswered requests. */
static int auto_address_free(netif_t *n, u32 ip)
{
    u8 mac[6];
    static const u8 zero[6] = { 0 };
    if (auto_seen(ip) || arp_find(ip, mac) == 0) return 0;
    for (int attempt = 0; attempt < 2; attempt++) {
        arp_send(n, 1, bcast, ip, zero);
        u32 t0 = timer_ms();
        while ((u32)(timer_ms() - t0) < 180) {
            net_pump(0);
            if (arp_find(ip, mac) == 0) return 0;
            task_yield();
        }
    }
    return 1;
}

static u32 auto_pick_address(netif_t *n, u32 gw)
{
    u32 base = gw & 0xFFFFFF00u;
    u32 start = 100u + ((u32)n->mac[4] * 29u + n->mac[5]) % 100u;
    for (int i = 0; i < 24; i++) {
        u32 host = 100u + (start - 100u + (u32)i) % 100u;
        u32 ip = base | host;
        if (ip != gw && auto_address_free(n, ip)) return ip;
    }
    return 0;
}

int net_autonet(netif_t *n)
{
    if (!n || !n->present) return -1;
    memset(&auto_obs, 0, sizeof auto_obs);
    auto_obs.n = n;
    auto_obs.active = 1;

    int r = net_dhcp(n);
    if (r == 0 || r == -2) { auto_obs.active = 0; auto_obs.n = NULL; return r; }

    /* Traffic received during DHCP is already included.  Listen a little
     * longer only when needed; no gateway means no automatic static lease. */
    u32 wait = auto_obs.count ? 1000 : 5000;
    u32 t0 = timer_ms();
    while ((u32)(timer_ms() - t0) < wait) { net_pump(0); net_delay(50); }

    auto_peer_t *p = auto_gateway();
    if (!p) { auto_obs.active = 0; auto_obs.n = NULL; return -3; }
    u32 gw = p->ip;
    u8 gmac[6];
    memcpy(gmac, p->mac, 6);

    u32 ip = auto_pick_address(n, gw);
    auto_obs.active = 0;
    auto_obs.n = NULL;
    if (!ip) return -4;

    n->ip = ip;
    n->mask = 0xFFFFFF00u;
    n->gw = gw;
    n->dns = gw;
    n->ip_source = 2;
    memcpy(n->gmac, gmac, 6);
    arp_learn(gw, gmac);
    return 0;
}

int net_need_ip(void)
{
    netif_t *n = net_active();
    if (!n || !n->present) return -1;
    if (n->ip) return 0;
    return net_autonet(n);
}

/* One optional background job for the graphical Network window.  The old
 * synchronous net_need_ip()/net_dhcp() API remains intact for apps and the
 * shell.  A completed worker is reaped only after task_done() confirms that
 * its stack is no longer live; polling never frees a running task. */
#define NET_JOB_IDLE 0
#define NET_JOB_RUNNING 1
#define NET_JOB_DONE 2
static volatile int net_job_state;
static volatile int net_job_result;
static int net_job_pid;
static int net_job_have_test;
static char net_job_url[160];
static char net_job_status[64];
static u32 net_job_got, net_job_ms;
static char net_job_page[2048];

static void net_job_main(void *arg)
{
    (void)arg;
    int r = net_need_ip();
    if (r == 0 && net_job_url[0]) {
        u32 t0 = timer_ms();
        net_job_got = 0;
        net_job_status[0] = 0;
        /* A repeat ARP diagnostic is useful evidence, but it is not a vote
         * against a previously proven route.  Always let real HTTP decide;
         * the normal lookup inside TCP can also recover a missed reply. */
        netif_t *n = net_active();
        int arp_state = -2;
        if (n && n->gw) {
            u8 gateway_mac[6];
            arp_state = net_arp_probe(n, n->gw, gateway_mac);
        }
        if (r == 0) {
            r = net_http_fetch(net_job_url, net_job_page, sizeof net_job_page,
                               &net_job_got, net_job_status, sizeof net_job_status);
            if (r == 0 && arp_state == 1)
                strcpy(net_job_status, "HTTP OK using retained gateway route.");
            else if (r == 0 && arp_state < 0 && n && n->gw)
                strcpy(net_job_status, "HTTP OK; gateway recovered during test.");
        }
        net_job_ms = timer_ms() - t0;
        if (r == -2) {
            /* A numeric TCP probe needs no resolver.  Its result makes the
             * next screenshot useful even when every DNS attempt failed. */
            int fd = tcp_open(net_ip("1.1.1.1"), 80, 3000);
            if (fd >= 0) {
                tcp_close(fd);
                strcpy(net_job_status, "Numeric IP works; only name resolution fails.");
            } else {
                strcpy(net_job_status, "Numeric IP also fails; this is not DNS-only.");
            }
        }
        net_job_have_test = 1;
    }
    net_job_result = r;
    __asm__ volatile("" ::: "memory");
    net_job_state = NET_JOB_DONE;
}

int net_job_start(const char *url)
{
    if (net_job_state != NET_JOB_IDLE) return 1;
    netif_t *n = net_active();
    if (!n || !n->present) return -1;
    if (!url && n->ip) return 0;             /* already configured */
    if (url && strlen(url) >= sizeof net_job_url) return -1;

    net_job_url[0] = 0;
    if (url) strcpy(net_job_url, url);
    net_job_status[0] = 0;
    net_job_got = net_job_ms = 0;
    net_job_have_test = 0;
    net_job_result = 0;
    net_job_state = NET_JOB_RUNNING;
    int pid = task_create("netjob", net_job_main, NULL, NULL, NULL, 0);
    if (pid < 0) {
        net_job_state = NET_JOB_IDLE;
        return pid;
    }
    net_job_pid = pid;
    return 1;
}

int net_job_poll(void)
{
    if (net_job_state == NET_JOB_IDLE) return -1;
    if (net_job_state == NET_JOB_RUNNING || !task_done(net_job_pid)) return 1;
    task_reap(net_job_pid);
    int r = net_job_result;
    net_job_pid = 0;
    net_job_state = NET_JOB_IDLE;
    return r;
}

int net_job_test_info(u32 *got, u32 *ms, char *status, int max)
{
    if (!net_job_have_test || !status || max <= 0) return -1;
    if (got) *got = net_job_got;
    if (ms) *ms = net_job_ms;
    strncpy(status, net_job_status, (size_t)max);
    status[max - 1] = 0;
    return 0;
}

/* ----------------------------------------------------------------- dns -- */

static struct { char name[64]; u32 ip, expires; } dns_cache[4];
static int dns_next;

/* Return the byte after a possibly compressed DNS name.  There is no need
 * to follow the pointer when merely walking records; treating the two-byte
 * pointer as a unit also avoids the old question-skip miscount. */
static int dns_name_end(const u8 *r, u32 len, u32 at, u32 *end)
{
    while (at < len) {
        u8 l = r[at];
        if ((l & 0xC0) == 0xC0) {
            if (at + 1 >= len) return -1;
            *end = at + 2;
            return 0;
        }
        if (l & 0xC0) return -1;
        at++;
        if (!l) { *end = at; return 0; }
        if (at + l > len) return -1;
        at += l;
    }
    return -1;
}

/* 0 = A record found, -1 = valid reply without a usable A record,
 * -2 = unrelated/malformed datagram (keep waiting), -3 = DNS error RCODE. */
static int dns_answer(const u8 *r, u32 len, u16 id, u32 *out, u32 *ttl)
{
    if (len < 12 || get16(r) != id || !(r[2] & 0x80)) return -2;
    if (r[3] & 15) return -3;
    if (r[2] & 0x04) return -1;                    /* truncated: no TCP fallback */

    u32 at = 12;
    for (u32 q = get16(r + 4); q > 0; q--) {
        u32 end;
        if (dns_name_end(r, len, at, &end) < 0 || end + 4 > len) return -2;
        at = end + 4;
    }
    for (u32 an = get16(r + 6); an > 0; an--) {
        u32 end;
        if (dns_name_end(r, len, at, &end) < 0 || end + 10 > len) return -2;
        at = end;
        u16 type = get16(r + at), cls = get16(r + at + 2), rdl = get16(r + at + 8);
        u32 record_ttl = get32(r + at + 4);
        at += 10;
        if (at + rdl > len) return -2;
        if (type == 1 && cls == 1 && rdl == 4) {
            *out = get32(r + at);
            *ttl = record_ttl;
            return 0;
        }
        at += rdl;
    }
    return -1;
}

static int dns_query(netif_t *n, u32 server, u16 sport, int slot,
                     const u8 *q, u32 qlen, u16 id, u32 *out, u32 *ttl, u32 timeout_ms)
{
    for (int attempt = 0; attempt < 3; attempt++) {
        udp_slot[slot].have = 0;
        /* In particular, do not hide an ARP/routing failure behind four
         * seconds of waiting for a packet that was never transmitted. */
        if (udp_send(n, server, sport, 53, q, qlen, 0) < 0) return -4;
        u32 t0 = timer_ms();
        u32 each = timeout_ms / 3 + 1;
        while ((u32)(timer_ms() - t0) < each) {
            if (udp_wait(slot, 50) < 0) continue;
            const u8 *r = udp_slot[slot].buf;
            u32 rl = udp_slot[slot].len;
            u32 answer = 0, answer_ttl = 0;
            udp_slot[slot].have = 0;
            int pr = dns_answer(r, rl, id, &answer, &answer_ttl);
            if (pr == -2) continue;
            if (pr == 0) { *out = answer; *ttl = answer_ttl; return 0; }
            return pr;                              /* RCODE or no usable A */
        }
    }
    return -1;
}

int net_dns(const char *name, u32 *out, u32 timeout_ms)
{
    u32 v = net_ip(name);
    if (v) { *out = v; return 0; }
    if (!name[0] || strlen(name) > 60) return -1;
    u32 now = timer_ms();
    for (int i = 0; i < 4; i++) if (dns_cache[i].ip && !strcmp(dns_cache[i].name, name)) {
        if ((int)(dns_cache[i].expires - now) > 0) { *out = dns_cache[i].ip; return 0; }
        dns_cache[i].ip = dns_cache[i].expires = 0;  /* expired addresses must be resolved again */
        dns_cache[i].name[0] = 0;
    }

    netif_t *n = net_active();
    if (!n || !n->ip) return -1;

    u8 q[128];
    u16 id = (u16)rnd();
    u16 sport = (u16)(40000 + (rnd() & 0x3FFF));
    memset(q, 0, 12);
    put16(q, id); put16(q + 2, 0x0100); put16(q + 4, 1);
    u32 o = 12;
    const char *p = name;
    while (*p) {
        const char *dot = p;
        while (*dot && *dot != '.') dot++;
        u32 l = (u32)(dot - p);
        if (l == 0 || l > 63) return -1;
        q[o++] = (u8)l;
        memcpy(q + o, p, l); o += l;
        p = *dot ? dot + 1 : dot;
    }
    q[o++] = 0;
    put16(q + o, 1); put16(q + o + 2, 1); o += 4;

    /* Keep the configured resolver first.  Only when it cannot supply a
     * usable answer, try the well-known public resolvers within the SAME
     * total timeout.  IP, gateway and the DHCP-provided DNS value are not
     * rewritten.  A definite NXDOMAIN is not retried elsewhere. */
    u32 servers[3];
    int ns = 0;
    u32 configured = n->dns ? n->dns : n->gw;
    if (configured) servers[ns++] = configured;
    u32 public1 = net_ip("1.1.1.1"), public2 = net_ip("8.8.8.8");
    if (configured != public1) servers[ns++] = public1;
    if (configured != public2) servers[ns++] = public2;

    int slot = udp_listen(sport);
    if (slot < 0) return -1;
    int rc = -1;
    u32 answer_ttl = 0;
    u32 started = timer_ms();
    for (int i = 0; i < ns; i++) {
        u32 elapsed = timer_ms() - started;
        if (elapsed >= timeout_ms) break;
        u32 left = timeout_ms - elapsed;
        u32 budget = i == 0 ? (left + 1) / 2 : left / (u32)(ns - i);
        if (!budget) budget = 1;
        rc = dns_query(n, servers[i], sport, slot, q, o, id, out, &answer_ttl, budget);
        if (rc == 0 || rc == -3) break;
    }
    udp_unlisten(slot);
    if (rc == 0 && answer_ttl) {
        /* Never cache beyond the server's TTL.  A one-day cap is merely a
         * shorter conservative lifetime and keeps millisecond wrap arithmetic
         * bounded; TTL=0 responses are deliberately not cached at all. */
        u32 ttl = answer_ttl > 86400u ? 86400u : answer_ttl;
        strncpy(dns_cache[dns_next].name, name, 63);
        dns_cache[dns_next].name[63] = 0;
        dns_cache[dns_next].ip = *out;
        dns_cache[dns_next].expires = timer_ms() + ttl * 1000u;
        dns_next = (dns_next + 1) & 3;
    }
    return rc;
}

/* ----------------------------------------------------------------- tcp -- */

#define T_FREE   0
#define T_SYN    1
#define T_EST    2
#define T_FINW   3
#define T_RESET  4

#define F_FIN 0x01
#define F_SYN 0x02
#define F_RST 0x04
#define F_PSH 0x08
#define F_ACK 0x10

typedef struct {
    int   state;
    u32   rip;
    u16   rport, lport;
    u32   snd_nxt, snd_una, rcv_nxt;
    u16   peer_win;
    int   peer_fin;
    u8   *rx;
    u32   rx_head, rx_tail;           /* ring: counters, index with & (BUF-1) */
    u32   last_ms;                    /* last activity, for reclaiming dead slots */
} tcp_t;

static tcp_t tcb[NET_TCP_MAX];
static u16 next_port = 49152;

int net_tcp_active(void)
{
    int count = 0;
    for (int i = 0; i < NET_TCP_MAX; i++) if (tcb[i].state != T_FREE) count++;
    return count;
}

static u32 rx_used(tcp_t *t) { return t->rx_head - t->rx_tail; }
static u32 rx_free(tcp_t *t) { return NET_TCP_BUF - rx_used(t); }

/* Copy at most two contiguous spans instead of running one byte at a time
   around the ring.  NET_TCP_BUF is a power of two, so the mask also handles
   the unsigned head/tail counters wrapping after a long-lived connection. */
static void rx_write(tcp_t *t, const u8 *data, u32 n)
{
    u32 pos = t->rx_head & (NET_TCP_BUF - 1);
    u32 first = NET_TCP_BUF - pos;
    if (first > n) first = n;
    memcpy(t->rx + pos, data, first);
    if (n > first) memcpy(t->rx, data + first, n - first);
    t->rx_head += n;
}

static void rx_read(tcp_t *t, u8 *out, u32 n)
{
    u32 pos = t->rx_tail & (NET_TCP_BUF - 1);
    u32 first = NET_TCP_BUF - pos;
    if (first > n) first = n;
    memcpy(out, t->rx + pos, first);
    if (n > first) memcpy(out + first, t->rx, n - first);
    t->rx_tail += n;
}

static void tcp_send_seg(netif_t *n, tcp_t *t, u32 seq, u8 flags, const u8 *data, u32 len)
{
    u8 s[NET_MTU];
    u32 hl = 20;
    put16(s, t->lport); put16(s + 2, t->rport);
    put32(s + 4, seq); put32(s + 8, (flags & F_ACK) ? t->rcv_nxt : 0);
    if (flags & F_SYN) hl = 24;
    s[12] = (u8)((hl / 4) << 4); s[13] = flags;
    u32 w = t->rx ? rx_free(t) : 4096;
    put16(s + 14, (u16)(w > 0xFFFF ? 0xFFFF : w));
    put16(s + 16, 0); put16(s + 18, 0);
    if (flags & F_SYN) { s[20] = 2; s[21] = 4; put16(s + 22, 1460); }
    if (len) memcpy(s + hl, data, len);
    put16(s + 16, l4sum(n->ip, t->rip, 6, s, hl + len));
    net_ip_send(n, t->rip, 6, s, hl + len);
}

static void tcp_rst(netif_t *n, u32 dst, u16 sport, u16 dport, u32 seq, u32 ack, int use_ack)
{
    u8 s[20];
    put16(s, sport); put16(s + 2, dport);
    put32(s + 4, seq); put32(s + 8, ack);
    s[12] = 5 << 4; s[13] = (u8)(F_RST | (use_ack ? F_ACK : 0));
    put16(s + 14, 0); put16(s + 16, 0); put16(s + 18, 0);
    put16(s + 16, l4sum(n->ip, dst, 6, s, 20));
    net_ip_send(n, dst, 6, s, 20);
}

static void tcp_input(netif_t *n, u32 src, const u8 *p, u32 len)
{
    if (len < 20) return;
    u32 hl = (u32)(p[12] >> 4) * 4;
    if (hl < 20 || hl > len) return;
    if (l4sum(src, n->ip, 6, p, len) != 0) return;
    u16 sport = get16(p), dport = get16(p + 2);
    u32 seq = get32(p + 4), ack = get32(p + 8);
    u8 fl = p[13];
    u16 win = get16(p + 14);
    const u8 *data = p + hl;
    u32 dlen = len - hl;

    tcp_t *t = NULL;
    for (int i = 0; i < NET_TCP_MAX; i++)
        if (tcb[i].state && tcb[i].lport == dport && tcb[i].rport == sport && tcb[i].rip == src) { t = &tcb[i]; break; }
    if (t) t->last_ms = timer_ms();
    if (!t) {
        if (!(fl & F_RST)) {
            if (fl & F_ACK) tcp_rst(n, src, dport, sport, ack, 0, 0);
            else tcp_rst(n, src, dport, sport, 0, seq + dlen + ((fl & F_SYN) ? 1u : 0) + ((fl & F_FIN) ? 1u : 0), 1);
        }
        return;
    }

    if (fl & F_RST) { t->state = T_RESET; return; }

    if (t->state == T_SYN) {
        if ((fl & (F_SYN | F_ACK)) == (F_SYN | F_ACK) && ack == t->snd_nxt) {
            t->rcv_nxt = seq + 1;
            t->snd_una = ack;
            t->peer_win = win;
            t->state = T_EST;
            tcp_send_seg(n, t, t->snd_nxt, F_ACK, 0, 0);
        }
        return;
    }

    /* what the peer has acknowledged of ours */
    if ((fl & F_ACK) && (int)(ack - t->snd_una) > 0 && (int)(ack - t->snd_nxt) <= 0) t->snd_una = ack;
    t->peer_win = win;

    int need_ack = 0;
    if (dlen) {
        if (seq == t->rcv_nxt) {
            u32 room = rx_free(t);
            u32 take = dlen < room ? dlen : room;
            rx_write(t, data, take);
            t->rcv_nxt += take;
            if (take < dlen) fl &= (u8)~F_FIN;      /* the FIN comes after bytes we dropped */
        }
        need_ack = 1;
    }
    if ((fl & F_FIN) && seq + dlen == t->rcv_nxt) {
        t->rcv_nxt++;
        t->peer_fin = 1;
        need_ack = 1;
    }
    if (need_ack) tcp_send_seg(n, t, t->snd_nxt, F_ACK, 0, 0);
}

/* Only NET_TCP_MAX connection slots exist and nothing records who owns them.
 * When the browser froze or was closed in the middle of a video stream its
 * connections stayed allocated for ever, every later tcp_open() (even to a
 * numeric IP) failed, and the Network window blamed DNS.  A slot that has been
 * silent for a long time is dead; hand it to the new connection instead. */
static int tcp_reclaim_idle(void)
{
    u32 now = timer_ms();
    int best = -1;
    u32 best_idle = 0;
    for (int i = 0; i < NET_TCP_MAX; i++) {
        tcp_t *t = &tcb[i];
        u32 idle = now - t->last_ms;
        u32 limit = t->state == T_SYN ? 15000u :
                    (t->state == T_EST && !t->peer_fin) ? 20000u : 8000u;
        if (t->state != T_FREE && idle >= limit && (best < 0 || idle > best_idle)) {
            best = i; best_idle = idle;
        }
    }
    if (best < 0) return -1;
    if (tcb[best].rx) { kfree(tcb[best].rx); tcb[best].rx = NULL; }
    tcb[best].state = T_FREE;
    return best;
}

int tcp_open(u32 ip, u16 port, u32 timeout_ms)
{
    netif_t *n = net_active();
    if (!n || !n->ip) return -1;
    int fd = -1;
    for (int i = 0; i < NET_TCP_MAX; i++) if (tcb[i].state == T_FREE) { fd = i; break; }
    if (fd < 0) fd = tcp_reclaim_idle();
    if (fd < 0) return -1;
    tcp_t *t = &tcb[fd];
    memset(t, 0, sizeof *t);
    t->last_ms = timer_ms();
    t->rx = (u8 *)kmalloc(NET_TCP_BUF);
    if (!t->rx) return -1;
    t->rip = ip; t->rport = port;
    t->lport = next_port++; if (next_port < 49152) next_port = 49152;
    t->snd_una = rnd();
    t->snd_nxt = t->snd_una + 1;
    t->state = T_SYN;

    u32 t0 = timer_ms();
    u32 last = 0;
    int sent = 0;
    while (t->state == T_SYN && (u32)(timer_ms() - t0) < timeout_ms) {
        if (!sent || (u32)(timer_ms() - last) > 1000) {
            tcp_send_seg(n, t, t->snd_una, F_SYN, 0, 0);
            last = timer_ms();
            sent = 1;
        }
        net_pump(0);
        task_yield();
    }
    if (t->state != T_EST) { kfree(t->rx); t->rx = NULL; t->state = T_FREE; return -1; }
    return fd;
}

int tcp_write(int fd, const u8 *data, u32 len, u32 timeout_ms)
{
    netif_t *n = net_active();
    if (fd < 0 || fd >= NET_TCP_MAX || !n) return -1;
    tcp_t *t = &tcb[fd];
    t->last_ms = timer_ms();
    u32 done = 0;
    u32 t0 = timer_ms();
    while (done < len) {
        if (t->state != T_EST) return -1;
        u32 chunk = len - done;
        if (chunk > 1400) chunk = 1400;
        if (t->peer_win && chunk > t->peer_win) chunk = t->peer_win;
        if (!t->peer_win) {                                   /* closed window: wait */
            net_pump(5);
            if ((u32)(timer_ms() - t0) > timeout_ms) return -1;
            continue;
        }
        u32 seq = t->snd_nxt;
        t->snd_nxt += chunk;
        int tries = 0;
        u32 last = 0;
        while ((int)(t->snd_una - t->snd_nxt) < 0) {
            if (t->state != T_EST) return -1;
            if (!tries || (u32)(timer_ms() - last) > 400) {
                if (tries++ > 8) return -1;
                tcp_send_seg(n, t, seq, F_ACK | F_PSH, data + done, chunk);
                last = timer_ms();
            }
            net_pump(0);
            task_yield();
            if ((u32)(timer_ms() - t0) > timeout_ms + 4000) return -1;
        }
        done += chunk;
    }
    return (int)done;
}

int tcp_read(int fd, u8 *out, u32 max, u32 timeout_ms)
{
    netif_t *n = net_active();
    if (fd < 0 || fd >= NET_TCP_MAX || !n) return -1;
    tcp_t *t = &tcb[fd];
    t->last_ms = timer_ms();
    u32 t0 = timer_ms();
    while (!rx_used(t)) {
        if (t->peer_fin) return 0;
        /* A reset is not a FIN-delimited successful response.  The old
         * zero return made truncated HTML/JSON look like a complete page. */
        if (t->state == T_RESET) return -1;
        if (t->state == T_FREE) return -1;
        if ((u32)(timer_ms() - t0) >= timeout_ms) return -1;
        net_pump(0);
        task_yield();
    }
    u32 before = rx_free(t);
    u32 take = rx_used(t);
    if (take > max) take = max;
    rx_read(t, out, take);
    if (before < 2920 && rx_free(t) >= 2920) tcp_send_seg(n, t, t->snd_nxt, F_ACK, 0, 0);   /* window update */
    return (int)take;
}

int tcp_done(int fd)
{
    if (fd < 0 || fd >= NET_TCP_MAX) return 1;
    tcp_t *t = &tcb[fd];
    return (t->peer_fin || t->state == T_RESET || t->state == T_FREE) && !rx_used(t);
}

void tcp_close(int fd)
{
    netif_t *n = net_active();
    if (fd < 0 || fd >= NET_TCP_MAX) return;
    tcp_t *t = &tcb[fd];
    if (t->state == T_EST && n) {
        t->state = T_FINW;
        u32 fin_seq = t->snd_nxt;
        t->snd_nxt++;
        tcp_send_seg(n, t, fin_seq, F_FIN | F_ACK, 0, 0);
        u32 t0 = timer_ms(), last = t0;
        while ((int)(t->snd_una - t->snd_nxt) < 0 && t->state == T_FINW && (u32)(timer_ms() - t0) < 1500) {
            if ((u32)(timer_ms() - last) > 400) { tcp_send_seg(n, t, fin_seq, F_FIN | F_ACK, 0, 0); last = timer_ms(); }
            net_pump(0);
            task_yield();
        }
    }
    if (t->rx) { kfree(t->rx); t->rx = NULL; }
    t->state = T_FREE;
}

/* ------------------------------------------------------------- receive -- */

void net_rx(netif_t *n, const u8 *f, u32 len)
{
    if (len < 14) return;
    n->rx_packets++;
    if (!memcmp(f, bcast, 6)) n->rx_broadcast++;
    else if (!memcmp(f, n->mac, 6)) n->rx_unicast++;
    else if (f[0] & 1) n->rx_multicast++;
    else n->rx_other++;
    net_entropy(timer_ms() ^ len);
    if (tap_fn && tap_left > 0) { tap_fn(f, len); if (--tap_left == 0) tap_fn = 0; }

    u16 type = get16(f + 12);
    const u8 *p = f + 14;
    u32 pl = len - 14;

    if (type == 0x0806) {                                   /* arp */
        n->rx_arp++;
        if (pl < 28 || get16(p) != 1 || get16(p + 2) != 0x0800 || p[4] != 6 || p[5] != 4) return;
        auto_watch_arp(n, p, pl);
        u16 op = get16(p + 6);
        u32 sip = get32(p + 14), tip = get32(p + 24);
        if (op == 1) n->rx_arp_requests++;
        if (op == 2) n->rx_arp_replies++;
        if (op == 2 && n->gw && sip == n->gw && tip == n->ip && !memcmp(p + 18, n->mac, 6))
            n->gw_arp_replies++;
        arp_learn(sip, p + 8);
        if (n->gw == sip) memcpy(n->gmac, p + 8, 6);
        if (op == 1 && n->ip && tip == n->ip) arp_send(n, 2, p + 8, sip, p + 8);
        return;
    }
    if (type != 0x0800 || pl < 20) return;
    n->rx_ipv4++;
    if ((p[0] >> 4) != 4) return;
    u32 ihl = (u32)(p[0] & 15) * 4;
    u32 tot = get16(p + 2);
    if (ihl < 20 || tot < ihl || tot > pl) return;
    if (csum(p, ihl) != 0) return;
    if (get16(p + 6) & 0x3FFF) return;                      /* fragment: not supported */
    u32 src = get32(p + 12), dst = get32(p + 16);
    auto_watch_ip(n, src, f + 6);
    int mine = dst == n->ip || dst == 0xFFFFFFFFu ||
               (n->ip && n->mask && dst == (n->ip | ~n->mask));
    if (!mine && !(n->ip == 0 && p[9] == 17)) return;
    if (n->ip && ((src ^ n->ip) & n->mask) == 0) arp_learn(src, f + 6);

    const u8 *l4 = p + ihl;
    u32 l4len = tot - ihl;
    switch (p[9]) {
    case 1:  icmp_input(n, src, l4, l4len); break;
    case 6:  if (dst == n->ip) tcp_input(n, src, l4, l4len); break;
    case 17: udp_input(n, src, dst, l4, l4len); break;
    }
}

static volatile int in_pump;

void net_pump(u32 ms)
{
    netif_t *n = net_active();
    if (!n || !n->recv) { if (ms) net_delay(ms); return; }
    u32 t0 = timer_ms();
    do {
        if (__sync_bool_compare_and_swap(&in_pump, 0, 1)) {
            static u8 buf[NET_MTU + 16];
            int l, guard = 0;
            while (guard++ < 32 && (l = n->recv(n, buf, sizeof buf)) > 0) net_rx(n, buf, (u32)l);
            __sync_lock_release(&in_pump);
        }
        if (!ms) return;
        task_yield();
    } while ((u32)(timer_ms() - t0) < ms);
}

/* ------------------------------------------------------- text <-> addr -- */

u32 net_ip(const char *s)
{
    u32 v = 0, part = 0, dots = 0, digits = 0;
    for (; *s; s++) {
        if (*s >= '0' && *s <= '9') { part = part * 10 + (u32)(*s - '0'); digits++; if (part > 255) return 0; }
        else if (*s == '.' && digits) { v = (v << 8) | part; part = 0; digits = 0; dots++; }
        else return 0;
    }
    if (dots != 3 || !digits) return 0;
    return (v << 8) | part;
}

void net_fmt_ip(u32 ip, char *b)
{
    char t[8];
    b[0] = 0;
    for (int i = 3; i >= 0; i--) {
        itoa((int)((ip >> (i * 8)) & 255), t, 10);
        strcpy(b + strlen(b), t);
        if (i) strcpy(b + strlen(b), ".");
    }
}

void net_fmt_mac(const u8 *m, char *b)
{
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 6; i++) {
        b[i * 3] = hx[m[i] >> 4]; b[i * 3 + 1] = hx[m[i] & 15];
        b[i * 3 + 2] = i < 5 ? ':' : 0;
    }
}

/* ---------------------------------------------------------------- http -- */

static char tls_err[96];
static const char *tls_msg = "no error";
const char *net_tls_error(void) { return tls_msg; }

static int ci_starts(const char *s, const char *prefix)
{
    for (; *prefix; s++, prefix++) {
        char a = *s, b = *prefix;
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return 0;
    }
    return 1;
}

typedef struct { char host[96]; char path[2048]; u16 port; int https; } url_t;

static int url_parse(const char *u, url_t *o)
{
    o->https = 0; o->port = 80;
    if (ci_starts(u, "http://")) u += 7;
    else if (ci_starts(u, "https://")) { u += 8; o->https = 1; o->port = 443; }
    int h = 0;
    while (*u && *u != '/' && *u != ':' && h < (int)sizeof o->host - 1) o->host[h++] = *u++;
    o->host[h] = 0;
    if (!h) return -1;
    if (*u == ':') {
        u++;
        u32 pt = 0;
        while (*u >= '0' && *u <= '9') pt = pt * 10 + (u32)(*u++ - '0');
        if (pt && pt < 65536) o->port = (u16)pt;
    }
    int k = 0;
    if (*u != '/') o->path[k++] = '/';
    while (*u && k < (int)sizeof o->path - 1) { o->path[k++] = (*u == ' ') ? '+' : *u; u++; }
    o->path[k] = 0;
    return 0;
}

static void app(char *dst, int *at, int max, const char *s)
{
    while (*s && *at < max - 1) dst[(*at)++] = *s++;
    dst[*at] = 0;
}

/* One connection, plain or wrapped in TLS: the rest of the client does not care. */
static int c_read(int fd, int tls, u8 *o, u32 m, u32 to) { return tls ? tls_read(o, m, to) : tcp_read(fd, o, m, to); }
static int c_write(int fd, int tls, const u8 *d, u32 l, u32 to)
{
    if (tls) return tls_send(d, l) == 0 ? (int)l : -1;
    return tcp_write(fd, d, l, to);
}
static void c_close(int fd, int tls) { if (tls) tls_close(); tcp_close(fd); }

/* A small response buffer avoids a network wait and scheduler yield for
   every header byte.  Bytes after the header stay here for the body. */
typedef struct {
    int fd, tls;
    u8 data[1024];
    u32 pos, len;
} response_reader;

static int response_read(response_reader *r, u8 *out, u32 max, u32 timeout_ms)
{
    if (!max) return 0;
    if (r->pos == r->len) {
        int n = c_read(r->fd, r->tls, r->data, sizeof r->data, timeout_ms);
        if (n <= 0) return n;
        r->pos = 0;
        r->len = (u32)n;
    }
    u32 take = r->len - r->pos;
    if (take > max) take = max;
    memcpy(out, r->data + r->pos, take);
    r->pos += take;
    return (int)take;
}

/* Read a complete header block while preserving any bytes beyond it.
 * Reaching the byte limit is NOT success: modern servers can send several
 * kilobytes of CSP, permissions and cache headers.  The old 1023-byte
 * truncation leaked the remaining headers into HTML or made them look like
 * a zero-sized chunk (YouTube raw text / DuckDuckGo empty page). */
static int read_header(response_reader *r, char *h, int hmax, int *hlen)
{
    /* Big sites (YouTube sends ~18 KB of Set-Cookie/CSP headers) may not
     * fit: once the buffer is full, header lines that do not fit are read
     * and dropped, so the header block always ends cleanly. */
    int n = 0, complete = 0, line0 = 0;
    u32 t0 = timer_ms();
    u8 last[4] = {0, 0, 0, 0};
    for (;;) {
        u8 c;
        int got = response_read(r, &c, 1, 8000);
        if (got <= 0) return -1;
        last[0] = last[1]; last[1] = last[2]; last[2] = last[3]; last[3] = c;
        if (n < hmax - 3) { h[n++] = (char)c; h[n] = 0; }
        else if (c == '\n') { n = line0; h[n] = 0; }     /* drop the line that did not fit */
        if (c == '\n' && n > 0 && h[n - 1] == '\n') line0 = n;
        if (last[0] == '\r' && last[1] == '\n' && last[2] == '\r' && last[3] == '\n') {
            if (n < 2 || h[n - 1] != '\n') { h[n++] = '\r'; h[n++] = '\n'; h[n] = 0; }
            complete = 1;
            break;
        }
        if ((u32)(timer_ms() - t0) > 15000) return -1;
    }
    *hlen = n;
    return complete ? 0 : -1;
}

static const char *find_hdr(const char *h, const char *name)
{
    int nl = (int)strlen(name);
    for (const char *p = h; *p; p++) {
        if ((p == h || p[-1] == '\n') && ci_starts(p, name) && p[nl] == ':') {
            p += nl + 1;
            while (*p == ' ' || *p == '\t') p++;
            return p;
        }
    }
    return NULL;
}

static int range_number(const char **p, u32 *out)
{
    u32 v = 0;
    if (**p < '0' || **p > '9') return -1;
    while (**p >= '0' && **p <= '9') {
        u32 d = (u32)(*(*p)++ - '0');
        if (v > (0xFFFFFFFFu - d) / 10u) return -1;
        v = v * 10u + d;
    }
    *out = v;
    return 0;
}

static int parse_content_range(const char *p, u32 start, u32 cap, u32 *total, u32 *expected)
{
    u32 first, last, size;
    if (!p || !ci_starts(p, "bytes")) return -1;
    p += 5; while (*p == ' ' || *p == '\t') p++;
    if (range_number(&p, &first) < 0 || *p++ != '-' ||
        range_number(&p, &last) < 0 || *p++ != '/' || range_number(&p, &size) < 0)
        return -1;
    if (first != start || last < first || !size || last >= size || first >= size) return -1;
    u32 want = size - first;
    if (want > cap) want = cap;
    if (last - first + 1u != want) return -1;
    *total = size; *expected = want;
    return 0;
}

/* Streaming bodies: instead of one memory buffer, the body is handed to a
 * sink in pieces of at most `cap` bytes.  Set only while http_request_lock
 * is held, so exactly one request at a time can use it. */
typedef struct {
    int (*begin)(void *ctx, u32 total);           /* <0 aborts           */
    int (*data)(void *ctx, const u8 *p, u32 n);   /* <0 aborts           */
    void *ctx;
    u8 *stage;
    u32 cap, fill;
} net_sink_t;
static net_sink_t *g_sink;

static int sink_put(net_sink_t *k, const u8 *p, u32 n)
{
    while (n) {
        u32 t = k->cap - k->fill;
        if (t > n) t = n;
        memcpy(k->stage + k->fill, p, t);
        k->fill += t; p += t; n -= t;
        if (k->fill == k->cap) {
            int r = k->data(k->ctx, k->stage, k->fill);
            k->fill = 0;
            if (r < 0) return r;
        }
    }
    return 0;
}

static int sink_flush(net_sink_t *k)
{
    if (!k->fill) return 0;
    int r = k->data(k->ctx, k->stage, k->fill);
    k->fill = 0;
    return r;
}

static int one_fetch(const url_t *u, u32 ip, char *buf, u32 cap, u32 *got,
                     char *status, int status_max, char *loc, int locmax, int *code,
                     const char *method, const char *body, u32 body_len,
                     const char *content_type, u32 range_start, int use_range,
                     u32 *range_total)
{
    int fd = tcp_open(ip, u->port, 6000);
    if (fd < 0) return -3;
    int tls = u->https;
    if (tls && tls_open(fd, u->host, tls_err, sizeof tls_err) < 0) {
        tls_msg = tls_err;
        tcp_close(fd);
        return -10;
    }

    char req[2400];
    int at = 0;
    req[0] = 0;
    app(req, &at, sizeof req, method); app(req, &at, sizeof req, " ");
    app(req, &at, sizeof req, u->path);
    app(req, &at, sizeof req, " HTTP/1.1\r\nHost: "); app(req, &at, sizeof req, u->host);
    app(req, &at, sizeof req, "\r\nUser-Agent: PicoOS/2.2\r\nAccept: */*\r\n");
    if (body && body_len) {
        char number[16];
        app(req, &at, sizeof req, "Content-Type: ");
        app(req, &at, sizeof req, content_type ? content_type : "application/octet-stream");
        app(req, &at, sizeof req, "\r\nContent-Length: ");
        utoa(body_len, number, 10); app(req, &at, sizeof req, number); app(req, &at, sizeof req, "\r\n");
    }
    if (use_range) {
        char number[16];
        app(req, &at, sizeof req, "Range: bytes=");
        utoa(range_start, number, 10); app(req, &at, sizeof req, number);
        app(req, &at, sizeof req, "-");
        utoa(range_start + cap - 1u, number, 10); app(req, &at, sizeof req, number);
        app(req, &at, sizeof req, "\r\n");
    }
    app(req, &at, sizeof req, "Connection: close\r\n\r\n");
    if (c_write(fd, tls, (const u8 *)req, (u32)at, 5000) < 0 ||
        (body && body_len && c_write(fd, tls, (const u8 *)body, body_len, 8000) < 0)) {
        c_close(fd, tls); return -4;
    }

    response_reader reader;
    reader.fd = fd; reader.tls = tls; reader.pos = 0; reader.len = 0;
    enum { HTTP_HDR_MAX = 32768 };
    char *hdr = (char *)kmalloc(HTTP_HDR_MAX);
    if (!hdr) { c_close(fd, tls); return -5; }
    int hlen;
    if (read_header(&reader, hdr, HTTP_HDR_MAX, &hlen) < 0) {
        kfree(hdr);
        c_close(fd, tls);
        return -23;                   /* no (valid) answer from the server */
    }

    /* status line */
    int sl = 0;
    while (hdr[sl] && hdr[sl] != '\r' && hdr[sl] != '\n') sl++;
    if (status && status_max > 0) {
        int c = sl < status_max - 1 ? sl : status_max - 1;
        memcpy(status, hdr, (size_t)c);
        status[c] = 0;
    }
    *code = 0;
    if (sl > 9) *code = atoi(hdr + 9);
    /* a download's real name: Content-Disposition: attachment; filename="x" */
    if ((*code == 200 || *code == 206) && status && status_max > 0) {
        const char *cd = find_hdr(hdr, "Content-Disposition");
        const char *fn = NULL;
        for (const char *p = cd; p && *p && *p != '\r' && *p != '\n'; p++)
            if (ci_starts(p, "filename=")) { fn = p + 9; break; }
        if (fn) {
            if (*fn == '"') fn++;
            int at = (int)strlen(status);
            const char *tag = "\nfilename=";
            for (int i = 0; tag[i] && at < status_max - 1; i++) status[at++] = tag[i];
            while (*fn && *fn != '"' && *fn != ';' && *fn != '\r' && *fn != '\n' && at < status_max - 1)
                status[at++] = *fn++;
            status[at] = 0;
        }
    }

    loc[0] = 0;
    const char *lp = find_hdr(hdr, "Location");
    if (lp) { int i = 0; while (lp[i] && lp[i] != '\r' && lp[i] != '\n' && i < locmax - 1) { loc[i] = lp[i]; i++; } loc[i] = 0; }

    int chunked = 0;
    const char *te = find_hdr(hdr, "Transfer-Encoding");
    if (te && ci_starts(te, "chunked")) chunked = 1;
    long clen = -1;
    const char *cl = find_hdr(hdr, "Content-Length");
    if (cl) clen = atoi(cl);

    u32 total = 0;
    if (*code >= 300 && *code < 400 && loc[0]) {
        kfree(hdr);
        c_close(fd, tls);
        *got = 0;
        return 0;
    }

    net_sink_t *sk = g_sink;
    int sink_err = 0;
    if (sk && !use_range && *code != 200) {
        kfree(hdr); c_close(fd, tls); *got = 0;
        return -44;                   /* the status line says what went wrong */
    }

    u32 range_expected = 0;
    if (use_range) {
        /* Reject an ignored Range header before reading any body bytes. A
         * 200 response must never turn playback into a hidden full download. */
        if (*code != 206) {
            kfree(hdr); c_close(fd, tls); *got = 0;
            return *code == 416 ? -41 : -40;
        }
        if (parse_content_range(find_hdr(hdr, "Content-Range"), range_start, cap,
                                range_total, &range_expected) < 0 ||
            clen < 0 || (u32)clen != range_expected || chunked) {
            kfree(hdr); c_close(fd, tls); *got = 0;
            return -41;
        }
    }
    if (sk && sk->begin) {
        u32 tot = use_range ? (range_total ? *range_total : 0) : (clen >= 0 ? (u32)clen : 0);
        int e = sk->begin(sk->ctx, tot);
        if (e < 0) { kfree(hdr); c_close(fd, tls); *got = 0; return e; }
    }

    u8 tmp[1024];
    int incomplete = 0;
    if (!chunked) {
        for (;;) {
            if (clen >= 0 && (long)total >= clen) break;
            int r = response_read(&reader, tmp, sizeof tmp, 8000);
            if (r < 0) { incomplete = 1; break; }
            if (r == 0) {
                /* Clean FIN is a valid delimiter only when the server did
                 * not promise a longer Content-Length body. */
                if (clen >= 0 && (long)total < clen) incomplete = 1;
                break;
            }
            if (sk) {
                int e = sink_put(sk, tmp, (u32)r);
                if (e < 0) { sink_err = e; incomplete = 1; break; }
                total += (u32)r;
                continue;
            }
            if (total < cap) {
                u32 keep = (u32)r;
                if (keep > cap - total) keep = cap - total;
                memcpy(buf + total, tmp, keep);
            }
            total += (u32)r;
        }
        if (!sk && total > cap) total = cap;
    } else {
        /* Chunked bodies have one explicit successful endpoint: a valid
         * zero-size chunk.  EOF, RST, timeout, malformed sizes and missing
         * CRLF all reject the whole response instead of caching a prefix. */
        int complete = 0;
        for (;;) {
            char line[40]; int ll = 0, overflow = 0;
            for (;;) {
                u8 c;
                if (response_read(&reader, &c, 1, 8000) <= 0) { incomplete = 1; goto done; }
                if (c == '\n') break;
                if (c != '\r') {
                    if (ll < (int)sizeof line - 1) line[ll++] = (char)c;
                    else overflow = 1;
                }
            }
            if (overflow) { incomplete = 1; goto done; }
            line[ll] = 0;
            u32 sz = 0; int i = 0, digits = 0;
            for (; line[i]; i++) {
                char c = line[i]; int d;
                if (c >= '0' && c <= '9') d = c - '0';
                else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
                else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
                else break;
                if (sz > 0x0FFFFFFFu) { incomplete = 1; goto done; }
                sz = sz * 16 + (u32)d; digits++;
            }
            if (!digits || (line[i] && line[i] != ';' && line[i] != ' ' && line[i] != '\t')) {
                incomplete = 1; goto done;
            }
            if (!sz) { complete = 1; break; }
            while (sz) {
                int r = response_read(&reader, tmp, sz < sizeof tmp ? sz : sizeof tmp, 8000);
                if (r <= 0) { incomplete = 1; goto done; }
                if (sk) {
                    int e = sink_put(sk, tmp, (u32)r);
                    if (e < 0) { sink_err = e; incomplete = 1; goto done; }
                    total += (u32)r;
                } else if (total < cap) {
                    u32 keep = (u32)r;
                    if (keep > cap - total) keep = cap - total;
                    memcpy(buf + total, tmp, keep);
                    total += keep;
                }
                sz -= (u32)r;
            }
            u8 cr = 0, lf = 0;
            if (response_read(&reader, &cr, 1, 3000) != 1 ||
                response_read(&reader, &lf, 1, 3000) != 1 || cr != '\r' || lf != '\n') {
                incomplete = 1; goto done;
            }
        }
        if (!complete) incomplete = 1;
    }
done:
    if (sk && !incomplete) {
        int e = sink_flush(sk);
        if (e < 0) { sink_err = e; incomplete = 1; }
    }
    kfree(hdr);
    c_close(fd, tls);
    if (incomplete) { *got = 0; return sink_err ? sink_err : -42; }
    *got = total;
    return 0;
}

static int request_fetch_ex_unlocked(const char *method, const char *url,
                            const char *body, u32 body_len, const char *content_type,
                            char *buf, u32 cap, u32 *got, char *status, int status_max,
                            u32 range_start, int use_range, u32 *range_total)
{
    if (got) *got = 0;
    if (range_total) *range_total = 0;
    if (status && status_max > 0) status[0] = 0;
    tls_err[0] = 0;
    tls_msg = "no error";
    if (!url || !method) return -1;
    if (net_need_ip() < 0) return -20;             /* no address: cable / DHCP */

    char cur[2200];
    strncpy(cur, url, sizeof cur - 1); cur[sizeof cur - 1] = 0;

    for (int hop = 0; hop < 6; hop++) {
        url_t u;
        if (url_parse(cur, &u) < 0) return -21;        /* not a usable link */
        u32 ip;
        if (net_dns(u.host, &ip, 4000) < 0) return -2;

        char loc[2200];
        u32 n = 0; int code = 0;
        int r = one_fetch(&u, ip, buf, cap, &n, status, status_max, loc, sizeof loc, &code,
                          method, body, body_len, content_type, range_start, use_range, range_total);
        if (r < 0) return r;
        if (code >= 300 && code < 400 && loc[0]) {
            if (code != 307 && code != 308) { method = "GET"; body = 0; body_len = 0; content_type = 0; }
            if (loc[0] == '/') {                               /* same host, new path */
                int at = 0;
                cur[0] = 0;
                app(cur, &at, sizeof cur, u.https ? "https://" : "http://");
                app(cur, &at, sizeof cur, u.host);
                if (u.port != (u.https ? 443 : 80)) {
                    char pn[8]; itoa(u.port, pn, 10);
                    app(cur, &at, sizeof cur, ":"); app(cur, &at, sizeof cur, pn);
                }
                app(cur, &at, sizeof cur, loc);
            } else {
                strncpy(cur, loc, sizeof cur - 1); cur[sizeof cur - 1] = 0;
            }
            continue;
        }
        if (got) *got = n;
        if (buf && n < cap) buf[n] = 0;
        return 0;
    }
    return -22;                                         /* endless redirects */
}

/* TLS session state and the TCP/HTTP helpers are shared by all tasks.  A
 * background media range must never overlap a second TLS handshake or a
 * foreground request.  Waiting tasks still pump the NIC and yield, and only
 * this request boundary is serialized; PCM and the Browser UI do not need
 * the lock. */
static volatile int http_request_lock;

static int request_fetch_ex(const char *method, const char *url,
                            const char *body, u32 body_len, const char *content_type,
                            char *buf, u32 cap, u32 *got, char *status, int status_max,
                            u32 range_start, int use_range, u32 *range_total)
{
    while (!__sync_bool_compare_and_swap(&http_request_lock, 0, 1)) {
        net_pump(0);
        task_yield();
    }
    int r = request_fetch_ex_unlocked(method, url, body, body_len, content_type,
                                      buf, cap, got, status, status_max,
                                      range_start, use_range, range_total);
    __sync_lock_release(&http_request_lock);
    return r;
}

static int request_fetch(const char *method, const char *url,
                         const char *body, u32 body_len, const char *content_type,
                         char *buf, u32 cap, u32 *got, char *status, int status_max)
{
    return request_fetch_ex(method, url, body, body_len, content_type, buf, cap,
                            got, status, status_max, 0, 0, NULL);
}

int net_http_fetch(const char *url, char *buf, u32 cap, u32 *got, char *status, int status_max)
{
    return request_fetch("GET", url, 0, 0, 0, buf, cap, got, status, status_max);
}

int net_http_post(const char *url, const char *body, u32 body_len,
                  const char *content_type, char *buf, u32 cap, u32 *got,
                  char *status, int status_max)
{
    if (body_len && !body) return -1;
    return request_fetch("POST", url, body, body_len, content_type,
                         buf, cap, got, status, status_max);
}

int net_http_range(const char *url, u32 start, char *buf, u32 cap, u32 *got,
                   u32 *total, char *status, int status_max)
{
    if (got) *got = 0;
    if (total) *total = 0;
    if (!buf || !cap || start + cap - 1u < start) return -41;
    u32 object_size = 0, n = 0;
    int r = request_fetch_ex("GET", url, 0, 0, 0, buf, cap, &n, status, status_max,
                             start, 1, &object_size);
    if (r < 0) return r;
    if (!object_size || start >= object_size) return -41;
    u32 want = object_size - start;
    if (want > cap) want = cap;
    if (n != want) { if (got) *got = 0; return -41; }
    if (got) *got = n;
    if (total) *total = object_size;
    return 0;
}

/* ------------------------------------------------ async media ranges --
 * Application memory is never passed to a worker.  This is important when a
 * Browser window is closed while a server is stuck: only this static job and
 * its worker-owned result remain alive, and the persistent network task can
 * reap them after task_done().  Four slots also permit an immediate new video
 * while an older cancelled request is still finishing. */
#define NET_RANGE_JOBS 6   /* round 6: video + audio streams, 2 each, plus 2 being cancelled */
#define NET_RANGE_JOB_IDLE 0
#define NET_RANGE_JOB_RUNNING 1
#define NET_RANGE_JOB_DONE 2
#define NET_RANGE_JOB_CANCELLED 3
#define NET_RANGE_JOB_REAPING 4

typedef struct {
    volatile int state;
    int pid, owner, handle;
    u32 start, cap, got, total;
    int result;
    char *data;                 /* allocated and owned by the worker task */
    char url[2200];
    char status[256];
} net_range_job_t;

/* on the heap, not in the low kernel (which is limited to conventional memory) */
static net_range_job_t *range_jobs_p;
static net_range_job_t *rj_get(void)
{
    if (!range_jobs_p) {
        net_range_job_t *p = kmalloc(sizeof(net_range_job_t) * NET_RANGE_JOBS);
        if (p) { mem_disown(p); memset(p, 0, sizeof(net_range_job_t) * NET_RANGE_JOBS); range_jobs_p = p; }
    }
    return range_jobs_p;
}
#define range_jobs (rj_get())
static int net_range_next_handle = 1;

static void net_range_job_main(void *arg)
{
    net_range_job_t *j = arg;
    j->data = kmalloc(j->cap + 1u);
    if (j->data) mem_disown(j->data);   /* explicit poll/cleanup ownership */
    if (!j->data) j->result = -5;
    else j->result = net_http_range(j->url, j->start, j->data, j->cap,
                                    &j->got, &j->total, j->status, sizeof j->status);
    __asm__ volatile("" ::: "memory");
    u32 f = irq_save();
    if (j->state == NET_RANGE_JOB_RUNNING) j->state = NET_RANGE_JOB_DONE;
    irq_restore(f);
}

static void net_range_job_cleanup(void)
{
    for (int i = 0; i < NET_RANGE_JOBS; i++) {
        net_range_job_t *j = &range_jobs[i];
        if (j->state == NET_RANGE_JOB_IDLE || j->state == NET_RANGE_JOB_REAPING || !j->pid)
            continue;
        /* cancellation can be requested by Browser while the persistent
         * network task is also cleaning.  Claim CANCELLED -> REAPING with
         * interrupts held so only one caller can reap/free this job. */
        u32 f = irq_save();
        if (j->state == NET_RANGE_JOB_IDLE || j->state == NET_RANGE_JOB_REAPING || !j->pid) {
            irq_restore(f);
            continue;
        }
        if (j->owner && task_done(j->owner) && j->state != NET_RANGE_JOB_CANCELLED)
            j->state = NET_RANGE_JOB_CANCELLED;
        if (j->state != NET_RANGE_JOB_CANCELLED || !task_done(j->pid)) {
            irq_restore(f);
            continue;
        }
        j->state = NET_RANGE_JOB_REAPING;
        irq_restore(f);

        task_reap(j->pid);
        kfree(j->data);          /* disowned: released exactly once here */
        f = irq_save();
        j->pid = 0; j->data = NULL; j->handle = 0; j->owner = 0;
        j->state = NET_RANGE_JOB_IDLE;
        irq_restore(f);
    }
}

int net_http_range_begin(const char *url, u32 start, u32 cap)
{
    if (!url || !cap || cap > NET_RANGE_ASYNC_MAX || start + cap - 1u < start ||
        strlen(url) >= 2200) return -1;
    net_range_job_cleanup();
    u32 f = irq_save();
    net_range_job_t *j = NULL;
    for (int i = 0; i < NET_RANGE_JOBS; i++)
        if (range_jobs[i].state == NET_RANGE_JOB_IDLE) { j = &range_jobs[i]; break; }
    if (!j) { irq_restore(f); return -12; }
    int handle = net_range_next_handle++;
    if (net_range_next_handle <= 0) net_range_next_handle = 1;
    if (handle <= 0) handle = net_range_next_handle++;
    memset(j, 0, sizeof *j);
    j->owner = task_self(); j->handle = handle; j->start = start; j->cap = cap;
    j->state = NET_RANGE_JOB_RUNNING;
    strcpy(j->url, url);
    irq_restore(f);

    int pid = task_create("mediarange", net_range_job_main, j, NULL, NULL, 0);
    if (pid < 0) {
        f = irq_save(); j->state = NET_RANGE_JOB_IDLE; j->handle = 0; irq_restore(f);
        return pid;
    }
    j->pid = pid;
    return handle;
}

static void net_range_copy_status(net_range_job_t *j, char *status, int status_max)
{
    if (!status || status_max <= 0) return;
    strncpy(status, j->status, (size_t)status_max - 1);
    status[status_max - 1] = 0;
}

int net_http_range_poll(int handle, char *buf, u32 cap, u32 *got,
                        u32 *total, char *status, int status_max)
{
    if (got) *got = 0;
    if (total) *total = 0;
    /* Finding and claiming a completed job is one operation.  Otherwise a
     * concurrent cancellation cleanup could free j->data after the state
     * check but before the result copy. */
    u32 f = irq_save();
    net_range_job_t *j = NULL;
    for (int i = 0; i < NET_RANGE_JOBS; i++)
        if (range_jobs[i].handle == handle && range_jobs[i].state != NET_RANGE_JOB_IDLE) {
            j = &range_jobs[i]; break;
        }
    if (!j) { irq_restore(f); return -1; }
    if (j->state == NET_RANGE_JOB_RUNNING || !task_done(j->pid)) {
        irq_restore(f);
        return 1;
    }
    if (j->state != NET_RANGE_JOB_DONE || cap != j->cap ||
        (j->result == 0 && (!buf || !j->data))) {
        irq_restore(f);
        return -1;
    }
    j->state = NET_RANGE_JOB_REAPING;
    irq_restore(f);

    __asm__ volatile("" ::: "memory");
    int result = j->result;
    if (result == 0) {
        memcpy(buf, j->data, j->got);
        if (got) *got = j->got;
        if (total) *total = j->total;
    }
    net_range_copy_status(j, status, status_max);
    task_reap(j->pid);
    kfree(j->data);
    f = irq_save();
    j->pid = 0; j->data = NULL; j->handle = 0; j->owner = 0;
    j->state = NET_RANGE_JOB_IDLE;
    irq_restore(f);
    return result;
}

void net_http_range_cancel(int handle)
{
    if (handle <= 0) return;
    u32 f = irq_save();
    for (int i = 0; i < NET_RANGE_JOBS; i++) {
        net_range_job_t *j = &range_jobs[i];
        if (j->handle == handle && j->state != NET_RANGE_JOB_IDLE &&
            j->state != NET_RANGE_JOB_REAPING)
            j->state = NET_RANGE_JOB_CANCELLED;
    }
    irq_restore(f);
    net_range_job_cleanup();
}

/* ------------------------------------------- downloads into a file --
 * A worker fetches one URL (or one byte range of it) and streams the body
 * straight into a dstore writer at a file offset: the size of a download is
 * limited by the storage, not by memory.  The worker holds a reference on
 * the writer, so the reserved run cannot be reused while it still writes. */
#define NET_FETCH_JOBS 4
typedef struct {
    volatile int state;
    int pid, owner, handle, fh;
    u32 start, len, foff;
    volatile u32 got, total;
    volatile int cancel;
    int result;
    char url[2200];
    char status[256];
} net_fetch_job_t;
/* on the heap, like range_jobs: the low kernel has no room for 10 KB */
static net_fetch_job_t *fetch_jobs_p;
static net_fetch_job_t *fj_get(void)
{
    if (!fetch_jobs_p) {
        net_fetch_job_t *p = kmalloc(sizeof(net_fetch_job_t) * NET_FETCH_JOBS);
        if (p) { mem_disown(p); memset(p, 0, sizeof(net_fetch_job_t) * NET_FETCH_JOBS); fetch_jobs_p = p; }
    }
    return fetch_jobs_p;
}
#define fetch_jobs (fj_get())
static int fetch_next_handle = 1;

static int fetch_begin_cb(void *ctx, u32 total)
{
    net_fetch_job_t *j = ctx;
    j->total = total;
    if (j->cancel) return -45;
    if (total) {
        u32 body = j->len ? (total - j->start < j->len ? total - j->start : j->len) : total;
        u32 cap = dw_capacity(j->fh);
        if (j->foff > cap || body > cap - j->foff) return -43;   /* no room */
    }
    return 0;
}

static int fetch_data_cb(void *ctx, const u8 *p, u32 n)
{
    net_fetch_job_t *j = ctx;
    if (j->cancel) return -45;
    int r = dw_write_ref(j->fh, j->foff + j->got, p, n);
    if (r < 0) return r == -2 ? -43 : r == -45 ? -45 : -46;
    j->got += n;
    return 0;
}

static void net_fetch_job_main(void *arg)
{
    net_fetch_job_t *j = arg;
    u8 *stage = (u8 *)kmalloc(65536);
    if (!stage) j->result = -5;
    else {
        net_sink_t sk;
        sk.begin = fetch_begin_cb; sk.data = fetch_data_cb; sk.ctx = j;
        sk.stage = stage; sk.cap = 65536; sk.fill = 0;
        int locked = 0;
        while (!j->cancel) {
            if (__sync_bool_compare_and_swap(&http_request_lock, 0, 1)) { locked = 1; break; }
            net_pump(0);
            task_yield();
        }
        if (locked) {
            g_sink = &sk;
            u32 object_size = 0, n = 0;
            int r = request_fetch_ex_unlocked("GET", j->url, 0, 0, 0, NULL, j->len, &n,
                                              j->status, sizeof j->status, j->start,
                                              j->len ? 1 : 0, &object_size);
            g_sink = NULL;
            __sync_lock_release(&http_request_lock);
            if (r == 0) {
                if (j->len) {
                    u32 want = object_size > j->start ? object_size - j->start : 0;
                    if (want > j->len) want = j->len;
                    if (n != want || j->got != want) r = -41;
                } else if (j->total && n != j->total) r = -42;
                if (!j->len && !j->total) j->total = n;
            }
            j->result = r;
        } else j->result = -45;
        kfree(stage);
    }
    dw_ref(j->fh, -1);
    __asm__ volatile("" ::: "memory");
    u32 f = irq_save();
    if (j->state == NET_RANGE_JOB_RUNNING) j->state = NET_RANGE_JOB_DONE;
    irq_restore(f);
}

static void net_fetch_job_cleanup(void)
{
    for (int i = 0; i < NET_FETCH_JOBS; i++) {
        net_fetch_job_t *j = &fetch_jobs[i];
        u32 f = irq_save();
        if (j->state == NET_RANGE_JOB_IDLE || j->state == NET_RANGE_JOB_REAPING || !j->pid) {
            irq_restore(f);
            continue;
        }
        if (j->owner && task_done(j->owner) && j->state != NET_RANGE_JOB_CANCELLED) {
            j->cancel = 1;
            j->state = NET_RANGE_JOB_CANCELLED;
        }
        if (j->state != NET_RANGE_JOB_CANCELLED || !task_done(j->pid)) {
            irq_restore(f);
            continue;
        }
        j->state = NET_RANGE_JOB_REAPING;
        irq_restore(f);
        task_reap(j->pid);
        f = irq_save();
        j->pid = 0; j->handle = 0; j->owner = 0;
        j->state = NET_RANGE_JOB_IDLE;
        irq_restore(f);
    }
}

int net_fetch_begin(const char *url, u32 start, u32 len, int fh, u32 foff)
{
    if (!url || strlen(url) >= 2200 || (len && start + len - 1u < start)) return -1;
    net_fetch_job_cleanup();
    if (dw_ref(fh, 1) < 0) return -1;
    u32 f = irq_save();
    net_fetch_job_t *j = NULL;
    for (int i = 0; i < NET_FETCH_JOBS; i++)
        if (fetch_jobs[i].state == NET_RANGE_JOB_IDLE) { j = &fetch_jobs[i]; break; }
    if (!j) { irq_restore(f); dw_ref(fh, -1); return -12; }
    int handle = fetch_next_handle++;
    if (fetch_next_handle <= 0) fetch_next_handle = 1;
    memset(j, 0, sizeof *j);
    j->owner = task_self(); j->handle = handle; j->fh = fh;
    j->start = start; j->len = len; j->foff = foff;
    j->state = NET_RANGE_JOB_RUNNING;
    strcpy(j->url, url);
    irq_restore(f);
    int pid = task_create("download", net_fetch_job_main, j, NULL, NULL, 0);
    if (pid < 0) {
        f = irq_save(); j->state = NET_RANGE_JOB_IDLE; j->handle = 0; irq_restore(f);
        dw_ref(fh, -1);
        return pid;
    }
    j->pid = pid;
    return handle;
}

int net_fetch_poll(int handle, u32 *got, u32 *total, char *status, int status_max)
{
    if (status && status_max > 0) status[0] = 0;
    u32 f = irq_save();
    net_fetch_job_t *j = NULL;
    for (int i = 0; i < NET_FETCH_JOBS; i++)
        if (handle > 0 && fetch_jobs[i].handle == handle && fetch_jobs[i].state != NET_RANGE_JOB_IDLE) {
            j = &fetch_jobs[i]; break;
        }
    if (!j) { irq_restore(f); return -1; }
    if (got) *got = j->got;
    if (total) *total = j->total;
    if (j->state == NET_RANGE_JOB_RUNNING || !task_done(j->pid)) { irq_restore(f); return 1; }
    if (j->state != NET_RANGE_JOB_DONE) { irq_restore(f); return -1; }
    j->state = NET_RANGE_JOB_REAPING;
    irq_restore(f);
    int result = j->result;
    if (status && status_max > 0) {
        strncpy(status, j->status, (size_t)status_max - 1);
        status[status_max - 1] = 0;
    }
    task_reap(j->pid);
    f = irq_save();
    j->pid = 0; j->handle = 0; j->owner = 0;
    j->state = NET_RANGE_JOB_IDLE;
    irq_restore(f);
    return result;
}

void net_fetch_cancel(int handle)
{
    if (handle <= 0) return;
    u32 f = irq_save();
    for (int i = 0; i < NET_FETCH_JOBS; i++) {
        net_fetch_job_t *j = &fetch_jobs[i];
        if (j->handle == handle && j->state != NET_RANGE_JOB_IDLE && j->state != NET_RANGE_JOB_REAPING) {
            j->cancel = 1;
            j->state = NET_RANGE_JOB_CANCELLED;
        }
    }
    irq_restore(f);
    net_fetch_job_cleanup();
}

int net_http_get(const char *url, const char *file, u32 max, u32 *got, char *status, int status_max)
{
    if (max < 16) max = 16;
    char *buf = (char *)kmalloc(max + 1);
    if (!buf) return -5;
    u32 n = 0;
    int r = net_http_fetch(url, buf, max, &n, status, status_max);
    if (r < 0) { kfree(buf); return r; }
    if (got) *got = n;
    int w = fs_write(file, buf, n);
    kfree(buf);
    return w < 0 ? -6 : 0;
}
