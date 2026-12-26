/* Deterministic tests for the real non-destructive ARP diagnostic in net.c. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "pico.h"
#include "net.h"

static u32 fake_ms;
u32 timer_ms(void) { return fake_ms++; }
void task_yield(void) { fake_ms += 2; }
void *kmalloc(size_t n) { return malloc(n); }
void kfree(void *p) { free(p); }
void mem_disown(void *p) { (void)p; }
char *itoa(int v, char *b, int base) { (void)base; sprintf(b, "%d", v); return b; }
char *utoa(u32 v, char *b, int base) { (void)base; sprintf(b, "%u", v); return b; }
int fs_write(const char *name, const void *buf, u32 len) { (void)name; (void)buf; return (int)len; }
void e1000_init(void) {}
void rtl8139_init(void) {}
void rtl8168_init(void) {}
int pcnet_init(void) { return 0; }
void net_entropy(u32 v) { (void)v; }

#include "../../net/net.c"

static const u8 own_mac[6] = { 0x30, 0x5a, 0x3a, 0x45, 0x9f, 0xc6 };
static const u8 gateway_mac[6] = { 0x80, 0x2a, 0xa8, 0x11, 0x22, 0x33 };
static const u32 own_ip = 0xC0A801B2u;      /* 192.168.1.178 */
static const u32 gateway_ip = 0xC0A80101u; /* 192.168.1.1 */
static netif_t *nic;
static int reply_mode; /* 0 silent, 1 any request, 2 unicast only, 3 broadcast only */
static u8 queued[1600];
static u32 queued_len;
static int requests, unicast_requests, broadcast_requests;
static u8 first_request_dst[6];

static u32 be32_at(const u8 *p)
{ return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static void be32_put(u8 *p, u32 v)
{ p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }

static void make_gateway_reply(void)
{
    u8 *f = queued;
    memset(f, 0, 60);
    memcpy(f, own_mac, 6); memcpy(f + 6, gateway_mac, 6);
    f[12] = 0x08; f[13] = 0x06;
    u8 *a = f + 14;
    a[1] = 1; a[2] = 8; a[3] = 0; a[4] = 6; a[5] = 4; a[7] = 2;
    memcpy(a + 8, gateway_mac, 6); be32_put(a + 14, gateway_ip);
    memcpy(a + 18, own_mac, 6); be32_put(a + 24, own_ip);
    queued_len = 60;
}

static int fake_send(netif_t *n, const u8 *p, u32 len)
{
    (void)n; (void)len;
    if (p[12] != 0x08 || p[13] != 0x06 || p[14 + 7] != 1) return 0;
    requests++;
    if (!memcmp(p, bcast, 6)) broadcast_requests++;
    else { unicast_requests++; if (unicast_requests == 1) memcpy(first_request_dst, p, 6); }
    int is_broadcast = !memcmp(p, bcast, 6);
    if (reply_mode == 1 || (reply_mode == 2 && !is_broadcast) ||
        (reply_mode == 3 && is_broadcast)) make_gateway_reply();
    return 0;
}
static int fake_recv(netif_t *n, u8 *p, u32 max)
{
    (void)n;
    if (!queued_len || queued_len > max) return 0;
    memcpy(p, queued, queued_len);
    int nread = (int)queued_len;
    queued_len = 0;
    return nread;
}

static void reset_case(int cached, int replies)
{
    memset(arp_tab, 0, sizeof arp_tab);
    arp_seq = 0;
    nnic = 0;
    nic = net_register("arp-test", NULL, 0, NULL);
    memcpy(nic->mac, own_mac, 6);
    nic->send = fake_send; nic->recv = fake_recv; nic->link = 1;
    nic->ip = own_ip; nic->mask = 0xFFFFFF00u; nic->gw = gateway_ip;
    if (cached) { arp_learn(gateway_ip, gateway_mac); memcpy(nic->gmac, gateway_mac, 6); }
    reply_mode = replies; queued_len = 0;
    requests = unicast_requests = broadcast_requests = 0;
    memset(first_request_dst, 0, 6);
}

static void require(int cond, const char *what)
{
    if (!cond) { fprintf(stderr, "FAIL: %s\n", what); exit(1); }
    printf("  ok  %s\n", what);
}

int main(void)
{
    u8 out[6];

    reset_case(0, 1);
    require(net_arp_probe(nic, gateway_ip, out) == 0 && !memcmp(out, gateway_mac, 6),
            "no-cache gateway learns a fresh targeted reply");
    require(broadcast_requests == 3 || broadcast_requests >= 1,
            "no-cache probe performs broadcast discovery");
    require(nic->gw_arp_replies == 1 && nic->rx_unicast == 1,
            "gateway reply is validated and counted as real unicast RX");

    reset_case(1, 2);
    require(net_arp_probe(nic, gateway_ip, out) == 0,
            "cached gateway accepts a fresh unicast-ARP reply");
    require(!memcmp(first_request_dst, gateway_mac, 6) && unicast_requests == 1 && !broadcast_requests,
            "first repeat request uses the learned gateway MAC without broadcast");

    reset_case(1, 0);
    require(net_arp_probe(nic, gateway_ip, out) == 1 && !memcmp(out, gateway_mac, 6),
            "missed repeat replies retain the proven cached route");
    require(arp_find(gateway_ip, out) == 0 && !memcmp(out, gateway_mac, 6),
            "failed diagnostic does not delete the ARP cache entry");
    require(unicast_requests == 2 && broadcast_requests == 3 && !nic->arp_lookup_fails,
            "cached fallback still exercises bounded unicast and broadcast attempts");

    reset_case(1, 3);
    require(net_arp_probe(nic, gateway_ip, out) == 0 && !memcmp(out, gateway_mac, 6),
            "broadcast reply refreshes a cached route after unicast timeout");
    require(unicast_requests == 2 && broadcast_requests == 1,
            "broadcast recovery starts only after two unicast attempts");

    reset_case(0, 0);
    require(net_arp_probe(nic, gateway_ip, out) == -1 && arp_find(gateway_ip, out) < 0,
            "silent gateway with no cache remains an honest failure");
    require(!unicast_requests && broadcast_requests == 3 && nic->arp_lookup_fails == 1,
            "no-cache failure is bounded and counted");

    puts("PASS: non-destructive ARP probe, fresh unicast/broadcast replies and cached fallback");
    return 0;
}
