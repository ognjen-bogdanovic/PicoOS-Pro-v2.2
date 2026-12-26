#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <errno.h>
#include <pthread.h>
#include "pico.h"
#include "net.h"

u32 timer_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (u32)(t.tv_sec * 1000 + t.tv_nsec / 1000000); }
void task_yield(void) { usleep(300); }

/* Minimal real-thread task model for the new background-job API.  The main
 * test thread only polls; DHCP/HTTP runs in the worker just as in PicoOS. */
static pthread_t fake_thread;
static void (*fake_fn)(void *);
static void *fake_arg;
static volatile int fake_zombie = 1;
static int fake_creates, fake_reaps;
static void *fake_trampoline(void *p)
{
    (void)p;
    fake_fn(fake_arg);
    __asm__ volatile("" ::: "memory");
    fake_zombie = 1;
    return NULL;
}
int task_create(const char *name, void (*fn)(void *), void *arg,
                void *image, void *argblk, int foreground)
{
    (void)name; (void)image; (void)argblk; (void)foreground;
    if (!fake_zombie) return -12;
    fake_fn = fn; fake_arg = arg; fake_zombie = 0;
    if (pthread_create(&fake_thread, NULL, fake_trampoline, NULL) != 0) {
        fake_zombie = 1; return -1;
    }
    fake_creates++;
    return 1;
}
int task_done(int pid) { return pid == 1 && fake_zombie; }
int task_self(void) { return 100; }
void task_reap(int pid)
{
    if (pid == 1 && fake_zombie && fake_reaps < fake_creates) {
        pthread_join(fake_thread, NULL); fake_reaps++;
    }
}

typedef struct { size_t bytes, pad; } alloc_header_t;
static size_t alloc_live_bytes, alloc_peak_bytes;
static unsigned alloc_live_blocks;
void *kmalloc(size_t n)
{
    alloc_header_t *h = (alloc_header_t *)malloc(sizeof(*h) + n);
    if (!h) return NULL;
    h->bytes = n; h->pad = 0;
    alloc_live_bytes += n; alloc_live_blocks++;
    if (alloc_live_bytes > alloc_peak_bytes) alloc_peak_bytes = alloc_live_bytes;
    return h + 1;
}
void kfree(void *p)
{
    if (!p) return;
    alloc_header_t *h = (alloc_header_t *)p - 1;
    alloc_live_bytes -= h->bytes; alloc_live_blocks--;
    free(h);
}
void mem_disown(void *p) { (void)p; }
char *itoa(int v, char *b, int base) { (void)base; sprintf(b, "%d", v); return b; }
char *utoa(u32 v, char *b, int base) { (void)base; sprintf(b, "%u", v); return b; }
int fs_write(const char *name, const void *buf, u32 len) { FILE *f = fopen(name, "wb"); if (!f) return -1; fwrite(buf, 1, len, f); fclose(f); return (int)len; }
void e1000_init(void) {} void rtl8139_init(void) {} void rtl8168_init(void) {} int pcnet_init(void) { return 0; }

static int tapfd;
static int dhcp_padded, dhcp_short;
static int renew_unicast, renew_broadcast, renew_bad_options;
static int discover_count, nak_seen;

static u32 test_get32(const u8 *p)
{
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}

/* Observe real packets on both sides of the TAP device.  The lease tests use
 * this to verify wire behaviour, not merely fields in the client struct. */
static void observe_dhcp(const u8 *p, u32 l, int outgoing)
{
    if (l < 42 || p[12] != 0x08 || p[13] != 0x00) return;
    const u8 *ip = p + 14;
    u32 ihl = (u32)(ip[0] & 15) * 4;
    if (ip[9] != 17 || ihl < 20 || l < 14 + ihl + 8) return;
    const u8 *u = ip + ihl;
    u16 sp = (u16)((u[0] << 8) | u[1]);
    u16 dp = (u16)((u[2] << 8) | u[3]);
    u16 ul = (u16)((u[4] << 8) | u[5]);
    u16 want_sp = outgoing ? 68 : 67, want_dp = outgoing ? 67 : 68;
    if (sp != want_sp || dp != want_dp || ul < 248 || 14 + ihl + ul > l) return;
    const u8 *d = u + 8;
    u32 dl = ul - 8;
    if (outgoing) {
        if (dl >= 300) dhcp_padded = 1;
        else dhcp_short = 1;
    }
    int mt = 0, has50 = 0, has54 = 0;
    for (u32 i = 240; i < dl && d[i] != 255;) {
        u8 c = d[i];
        if (!c) { i++; continue; }
        if (i + 1 >= dl) break;
        u8 olen = d[i + 1];
        if (i + 2 + olen > dl) break;
        if (c == 53 && olen) mt = d[i + 2];
        if (c == 50) has50 = 1;
        if (c == 54) has54 = 1;
        i += 2u + olen;
    }
    if (!outgoing) { if (mt == 6) nak_seen++; return; }
    if (mt == 1) discover_count++;
    if (mt == 3 && test_get32(d + 12)) {
        u32 dst = test_get32(ip + 16);
        if (dst == 0xFFFFFFFFu) renew_broadcast++;
        else if (dst == net_ip("10.0.2.2")) renew_unicast++;
        if (has50 || has54) renew_bad_options++;
    }
}

static int f_send(netif_t *n, const u8 *p, u32 l)
{
    (void)n;
    observe_dhcp(p, l, 1);
    return write(tapfd, p, l) == (ssize_t)l ? 0 : -1;
}
static int f_recv(netif_t *n, u8 *p, u32 max)
{
    (void)n;
    ssize_t r = read(tapfd, p, max);
    if (r > 0) observe_dhcp(p, (u32)r, 0);
    return r > 0 ? (int)r : 0;
}

static int fails;
#define CHECK(c, ...) do { if (c) printf("  ok    " __VA_ARGS__); else { printf("  FAIL  " __VA_ARGS__); fails++; } printf("\n"); fflush(stdout); } while (0)

static int lease_test(netif_t *n)
{
    const char *mode = getenv("LEASE_TEST");
    int seconds = getenv("LEASE_RUN_SECONDS") ? atoi(getenv("LEASE_RUN_SECONDS")) : 16;
    int delay_ms = getenv("LEASE_HTTP_DELAY_MS") ? atoi(getenv("LEASE_HTTP_DELAY_MS")) : 100;
    int expected_lease = getenv("DHCP_LEASE") ? atoi(getenv("DHCP_LEASE")) : 6;
    printf("DHCP LEASE %s (lease=%d s, run=%d s)\n", mode, expected_lease, seconds);

    int r = net_dhcp(n);
    CHECK(r == 0 && n->ip == net_ip("10.0.2.15") && n->ip_source == 1,
          "initial DHCP lease obtained (r=%d)", r);
    CHECK(n->dhcp_lease == (u32)expected_lease && n->dhcp_server == net_ip("10.0.2.2"),
          "server and lease lifetime retained (%u s)", n->dhcp_lease);
    CHECK((int)(n->dhcp_renew_at - n->dhcp_rebind_at) < 0 &&
          (int)(n->dhcp_rebind_at - n->dhcp_expire_at) < 0,
          "T1, T2 and expiry deadlines are ordered");
    int pid = net_task_start();
    CHECK(pid > 0 && fake_creates == 1, "persistent network task started (pid=%d)", pid);
    CHECK(net_task_start() == pid && fake_creates == 1, "second start does not duplicate the task");

    static char buf[256];
    u32 got = 0;
    char status[64];
    u32 started = timer_ms();
    int saw_zero = 0, recovered = 0, http_ok = 0, http_fail = 0;

    if (!strcmp(mode, "nak") || !strcmp(mode, "expiry")) {
        while ((u32)(timer_ms() - started) < 30000) {
            if (!n->ip) saw_zero = 1;
            if (saw_zero && n->ip) { recovered = 1; break; }
            usleep(2000);
        }
        CHECK(saw_zero && recovered, "address was dropped and then restored by rediscovery");
        CHECK(discover_count >= 2, "a new DHCPDISCOVER followed recovery (count=%d)", discover_count);
        if (!strcmp(mode, "nak")) {
            CHECK(nak_seen >= 1 && n->dhcp_renew_fails == 0,
                  "NAK path used without a renewal timeout (NAKs=%d, fails=%u)", nak_seen, n->dhcp_renew_fails);
        } else {
            CHECK(nak_seen == 0 && n->dhcp_renew_fails >= 1,
                  "expiry followed real renewal/rebind timeouts (fails=%u)", n->dhcp_renew_fails);
        }
        for (int i = 0; i < 8; i++) {
            r = net_http_fetch("http://10.0.2.2/hello", buf, sizeof buf, &got, status, sizeof status);
            if (r == 0 && got == 13) http_ok++; else http_fail++;
        }
        CHECK(http_ok == 8 && http_fail == 0, "HTTP works after recovery (%d/%d)", http_ok, http_ok + http_fail);
    } else {
        int fetches = 0;
        while ((u32)(timer_ms() - started) < (u32)seconds * 1000u) {
            if (!n->ip) saw_zero = 1;
            r = net_http_fetch("http://10.0.2.2/hello", buf, sizeof buf, &got, status, sizeof status);
            fetches++;
            if (r == 0 && got == 13 && !memcmp(buf, "hello, world\n", 13)) http_ok++;
            else {
                http_fail++;
                printf("  HTTP failure at %u ms: r=%d got=%u status=%s\n",
                       timer_ms() - started, r, got, status);
            }
            usleep((useconds_t)delay_ms * 1000u);
        }
        CHECK(http_fail == 0 && http_ok == fetches, "repeated HTTP throughout lease maintenance (%d fetches)", fetches);
        CHECK(!saw_zero && discover_count == 1,
              "temporary renewal trouble never discarded a valid lease (discovers=%d)", discover_count);
        CHECK(renew_bad_options == 0, "renew/rebind requests omit options 50 and 54");
        CHECK(renew_unicast >= 1, "T1 renewal was unicast to the DHCP server (%d)", renew_unicast);
        if (getenv("FORCE_REBIND")) {
            CHECK(n->dhcp_renew_fails >= 1 && renew_broadcast >= 1,
                  "T1 timeout preserved configuration and reached broadcast T2 (fails=%u, broadcast=%d)",
                  n->dhcp_renew_fails, renew_broadcast);
        }
        CHECK(n->dhcp_renews >= 2, "multiple successful renewals extended the session (%u)", n->dhcp_renews);
    }

    printf("  info  renewals=%u fails=%u unicast=%d broadcast=%d discovers=%d NAKs=%d\n",
           n->dhcp_renews, n->dhcp_renew_fails, renew_unicast, renew_broadcast, discover_count, nak_seen);
    printf("\n%s (%d failed)  rx=%u tx=%u\n", fails ? "FAILED" : "ALL PASSED", fails, n->rx_packets, n->tx_packets);
    return fails != 0;
}

static int browser_lease_test(netif_t *n)
{
    int seconds = getenv("LEASE_RUN_SECONDS") ? atoi(getenv("LEASE_RUN_SECONDS")) : 150;
    int delay_ms = getenv("LEASE_HTTP_DELAY_MS") ? atoi(getenv("LEASE_HTTP_DELAY_MS")) : 1000;
    int expected_lease = getenv("DHCP_LEASE") ? atoi(getenv("DHCP_LEASE")) : 60;
    printf("BROWSER/DHCP MIXED LONGEVITY (lease=%d s, run=%d s)\n", expected_lease, seconds);
    int r = net_dhcp(n);
    CHECK(r == 0 && n->dhcp_lease == (u32)expected_lease, "initial short DHCP lease (r=%d, lease=%u)", r, n->dhcp_lease);
    int pid = net_task_start();
    CHECK(pid > 0, "persistent RX/lease task started (pid=%d)", pid);

    char *buf = (char *)malloc(300000);
    CHECK(buf != NULL, "host response buffer allocated");
    if (!buf) return 1;
    u32 started = timer_ms();
    unsigned iteration = 0, plain_ok = 0, big_ok = 0, tls_ok = 0;
    unsigned failed = 0, slot_fail = 0, zero_ip = 0;
    size_t settled_bytes = 0;
    unsigned settled_blocks = 0;
    while ((u32)(timer_ms() - started) < (u32)seconds * 1000u) {
        const char *url;
        int kind;
        if (iteration % 20 == 19) { url = "https://pico.test:4433/hello"; kind = 2; }
        else if (iteration % 10 == 9) { url = "http://cname.test/big"; kind = 1; }
        else { url = "http://pico.test/hello"; kind = 0; }
        u32 got = 0; char status[96]; status[0] = 0;
        r = net_http_fetch(url, buf, 300000, &got, status, sizeof status);
        int good = r == 0 && ((kind == 1 && got == 300000) || (kind != 1 && got == 13));
        if (good && kind != 1) good = !memcmp(buf, "hello, world\n", 13);
        if (good && kind == 1) {
            for (u32 i = 0; i < got; i++) if ((u8)buf[i] != (u8)(i * 7 + 3)) { good = 0; break; }
        }
        if (good) { if (kind == 0) plain_ok++; else if (kind == 1) big_ok++; else tls_ok++; }
        else {
            failed++;
            printf("  SESSION FAILURE at %u ms iteration=%u kind=%d r=%d got=%u ip=%08x renews=%u status=%s tls=%s\n",
                   timer_ms() - started, iteration, kind, r, got, n->ip, n->dhcp_renews,
                   status, net_tls_error());
        }
        if (net_tcp_active() != 0) slot_fail++;
        if (!n->ip) zero_ip++;
        if (iteration == 30) { settled_bytes = alloc_live_bytes; settled_blocks = alloc_live_blocks; }
        iteration++;
        usleep((useconds_t)delay_ms * 1000u);
    }
    CHECK(!failed, "all mixed Browser-style sessions passed (%u plain, %u large/CNAME, %u HTTPS)",
          plain_ok, big_ok, tls_ok);
    CHECK(plain_ok && big_ok && tls_ok, "all three request classes were exercised");
    CHECK(!slot_fail && net_tcp_active() == 0, "every completed request released its TCP slot");
    CHECK(!zero_ip && discover_count == 1, "DHCP maintenance never dropped/rediscovered the valid lease");
    CHECK(n->dhcp_renews >= 2, "multiple DHCP renewals occurred during Browser sessions (%u)", n->dhcp_renews);
    CHECK(iteration > 30 && alloc_live_bytes == settled_bytes && alloc_live_blocks == settled_blocks,
          "no heap growth after warm-up (%u bytes / %u blocks, live %u bytes / %u blocks)",
          (unsigned)settled_bytes, settled_blocks, (unsigned)alloc_live_bytes, alloc_live_blocks);
    printf("  info  iterations=%u renewals=%u fails=%u live=%u peak=%u TCP-slots=%d\n",
           iteration, n->dhcp_renews, n->dhcp_renew_fails, (unsigned)alloc_live_bytes,
           (unsigned)alloc_peak_bytes, net_tcp_active());
    free(buf);
    printf("\n%s (%d failed)  rx=%u tx=%u\n", fails ? "FAILED" : "ALL PASSED", fails, n->rx_packets, n->tx_packets);
    return fails != 0;
}

int main(void)
{
    tapfd = atoi(getenv("TAPFD"));
    fcntl(tapfd, F_SETFL, fcntl(tapfd, F_GETFL) | O_NONBLOCK);

    netif_t *n = net_register("fake", NULL, 0, NULL);
    u8 mac[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
    memcpy(n->mac, mac, 6);
    n->send = f_send; n->recv = f_recv; n->link = 1;

    char b[32];
    int r;
    if (getenv("AUTONET_IPV4_ONLY")) {
        printf("AUTOCONFIG NEGATIVE (IPv4 peer, no ARP gateway evidence)\n");
        r = net_autonet(n);
        CHECK(r == -3 && !n->ip && !n->gw && !n->ip_source && n->rx_ipv4 > 0 && n->rx_arp == 0,
              "IPv4-only peer is not promoted to gateway (r=%d, ARP=%u, IPv4=%u)", r, n->rx_arp, n->rx_ipv4);
        printf("\n%s (%d failed)\n", fails ? "FAILED" : "ALL PASSED", fails);
        return fails != 0;
    }
    if (getenv("AUTONET_NONE")) {
        printf("AUTOCONFIG NEGATIVE (no DHCP and no usable traffic)\n");
        r = net_autonet(n);
        CHECK(r == -3 && !n->ip && !n->gw && !n->ip_source, "no gateway means no invented address (r=%d)", r);
        printf("\n%s (%d failed)\n", fails ? "FAILED" : "ALL PASSED", fails);
        return fails != 0;
    }
    if (getenv("NOLINK")) {
        printf("CONNECT NEGATIVE (no carrier)\n");
        n->link = 0;
        r = net_autonet(n);
        CHECK(r == -2 && !n->ip, "no carrier reported separately (r=%d)", r);
        printf("\n%s (%d failed)\n", fails ? "FAILED" : "ALL PASSED", fails);
        return fails != 0;
    }
    if (getenv("BROWSER_LEASE_TEST")) return browser_lease_test(n);
    if (getenv("LEASE_TEST")) return lease_test(n);
    if (getenv("JOBTEST")) {
        int with_http = !strcmp(getenv("JOBTEST"), "http");
        printf("ASYNC %s (worker thread, nonblocking start/poll)\n", with_http ? "DHCP + HTTP" : "DHCP");
        u32 started = timer_ms();
        r = net_job_start(with_http ? "http://pico.test/hello" : NULL);
        u32 start_ms = timer_ms() - started;
        CHECK(r == 1 && start_ms < 250, "start returned immediately (%u ms)", start_ms);
        CHECK(net_job_start(NULL) == 1 && fake_creates == 1, "second start cannot duplicate the worker");
        int polls = 0;
        while ((r = net_job_poll()) == 1 && polls < 30000) { usleep(1000); polls++; }
        CHECK(r == 0 && polls < 30000, "worker completed and was reaped (polls=%d, r=%d)", polls, r);
        CHECK(fake_creates == 1 && fake_reaps == 1, "exactly one task created and reaped");
        net_fmt_ip(n->ip, b);
        CHECK(n->ip == net_ip("10.0.2.15") && n->ip_source == 1, "worker obtained lease %s", b);
        if (with_http) {
            u32 got = 0, ms = 0; char status[64];
            CHECK(net_job_test_info(&got, &ms, status, sizeof status) == 0 && got == 13,
                  "HTTP result retained after reaping (%u bytes, %u ms, %s)", got, ms, status);
            if (getenv("DNS_FALLBACK")) {
                r = net_job_start("http://nothere.invalid/");
                polls = 0;
                while ((r = net_job_poll()) == 1 && polls < 10000) { usleep(1000); polls++; }
                CHECK(r == -2, "worker preserves DNS failure for the UI (r=%d)", r);
                CHECK(net_job_test_info(&got, &ms, status, sizeof status) == 0 &&
                      strstr(status, "Numeric IP works") != NULL,
                      "numeric no-DNS probe result: %s", status);
                CHECK(fake_creates == 2 && fake_reaps == 2, "diagnostic worker also created and reaped exactly once");
            }
        }
    } else if (getenv("AUTONET")) {
        printf("AUTOCONFIG (DHCP server disabled, ARP traffic only)\n");
        r = net_autonet(n);
        net_fmt_ip(n->ip, b);
        CHECK(r == 0 && n->ip_source == 2, "passive lease %s", b);
        CHECK((n->ip & net_ip("255.255.255.0")) == net_ip("10.0.2.0") && n->ip != net_ip("10.0.2.2"), "free address in learned /24");
        CHECK(n->gw == net_ip("10.0.2.2") && n->dns == net_ip("10.0.2.2") && n->mask == net_ip("255.255.255.0"), "learned router, dns, mask");
        CHECK(n->dhcp_offers == 0 && n->rx_arp > 0, "no DHCP offer; ARP evidence counted");
    } else {
        printf("DHCP\n");
        r = net_dhcp(n);
        net_fmt_ip(n->ip, b);
        CHECK(r == 0 && n->ip == net_ip("10.0.2.15"), "lease %s", b);
        CHECK(n->ip_source == 1 && n->dhcp_offers == 1 && n->dhcp_acks == 1, "DHCP source and reply counters");
        CHECK(n->gw == net_ip("10.0.2.2") && n->dns == net_ip("10.0.2.2") && n->mask == net_ip("255.255.255.0"), "router, dns, mask");
    }

    CHECK(dhcp_padded && !dhcp_short, "all outgoing DHCP requests are padded to at least 300 bytes");

    if (getenv("ONLY")) {
        static char b2[400000]; u32 g = 0; char s2[96];
        int rr = net_http_fetch(getenv("ONLY"), b2, sizeof b2, &g, s2, sizeof s2);
        printf("r=%d got=%u status=[%s] tls=[%s]\nfirst bytes:", rr, g, s2, net_tls_error());
        for (u32 i = 0; i < g && i < 64; i++) printf(" %02x", (u8)b2[i]);
        printf("\n");
        return 0;
    }
    CHECK(NET_TCP_BUF == 65536 && (NET_TCP_BUF & (NET_TCP_BUF - 1)) == 0,
          "TCP receive buffer is a 64 KiB power-of-two ring");

    printf("ICMP\n");
    u8 fresh_gateway_mac[6];
    CHECK(net_arp_probe(n, net_ip("10.0.2.2"), fresh_gateway_mac) == 0,
          "fresh gateway ARP probe succeeds without relying on cached requests");
    int rtt = net_ping(net_ip("10.0.2.2"), 2000);
    CHECK(rtt > 0, "ping gateway: %d ms", rtt);
    CHECK(n->tx_arp_requests >= 1 && n->gw_arp_replies >= 1,
          "gateway ARP request/reply distinguished from broadcast DHCP (TX req=%u, GW replies=%u)",
          n->tx_arp_requests, n->gw_arp_replies);
    CHECK(n->tx_unicast >= 1 && n->rx_unicast >= 1 && n->tx_broadcast >= 2,
          "unicast and broadcast TX/RX counted independently (U %u/%u, B %u/%u)",
          n->tx_unicast, n->rx_unicast, n->tx_broadcast, n->rx_broadcast);

    printf("DNS\n");
    u32 ip = 0;
    CHECK(net_dns("pico.test", &ip, 3000) == 0 && ip == net_ip("10.0.2.2"), "pico.test resolves");
    CHECK(net_dns("cname.test", &ip, 3000) == 0 && ip == net_ip("10.0.2.2"),
          "CNAME followed by a separate compressed A record resolves");
    CHECK(net_dns("nothere.invalid", &ip, 3000) < 0, "unknown name fails");
    if (getenv("DNS_FALLBACK")) {
        u32 dns_start = timer_ms();
        CHECK(net_dns("fallback.test", &ip, 4000) == 0 && ip == net_ip("10.0.2.2"),
              "silent configured DNS falls back to 1.1.1.1 (%u ms)", timer_ms() - dns_start);
        dns_start = timer_ms();
        CHECK(net_dns("fallback2.test", &ip, 4000) == 0 && ip == net_ip("10.0.2.2"),
              "two silent resolvers fall back to 8.8.8.8 (%u ms)", timer_ms() - dns_start);
        dns_start = timer_ms();
        int dns_rc = net_dns("silent.test", &ip, 4000);
        u32 dns_ms = timer_ms() - dns_start;
        CHECK(dns_rc < 0 && dns_ms >= 3500 && dns_ms < 6500,
              "all resolvers silent: bounded total failure (%d, %u ms)", dns_rc, dns_ms);
    }
    if (getenv("DNS_TTL_TEST")) {
        CHECK(net_dns("ttl.test", &ip, 3000) == 0 && ip == net_ip("10.0.2.2"),
              "TTL fixture returns its first address");
        CHECK(net_dns("ttl.test", &ip, 3000) == 0 && ip == net_ip("10.0.2.2"),
              "unexpired TTL entry avoids a changed DNS answer");
        net_delay(1200);
        CHECK(net_dns("ttl.test", &ip, 3000) == 0 && ip == net_ip("10.0.2.3"),
              "expired TTL entry is resolved again");
        CHECK(net_dns("ttl.test", &ip, 3000) == 0 && ip == net_ip("10.0.2.3"),
              "replacement TTL entry is cached");
        CHECK(net_dns("ttl0.test", &ip, 3000) == 0 && ip == net_ip("10.0.2.2"),
              "TTL zero first answer");
        CHECK(net_dns("ttl0.test", &ip, 3000) == 0 && ip == net_ip("10.0.2.3"),
              "TTL zero answer is never cached");
    }

    printf("HTTP\n");
    static char buf[600000];
    u32 got = 0; char st[64];
    r = net_http_fetch("http://pico.test/hello", buf, sizeof buf, &got, st, sizeof st);
    CHECK(r == 0 && got == 13 && !memcmp(buf, "hello, world\n", 13), "GET /hello (%u bytes, \"%s\")", got, st);

    u32 big_start = timer_ms();
    r = net_http_fetch("http://pico.test/big", buf, sizeof buf, &got, st, sizeof st);
    u32 big_ms = timer_ms() - big_start;
    int good = (r == 0 && got == 300000);
    for (u32 i = 0; good && i < got; i++) if ((u8)buf[i] != (u8)(i * 7 + 3)) { good = 0; printf("  first bad byte at %u\n", i); }
    CHECK(good, "GET /big: 300000 bytes intact (got %u, r=%d, %u ms)", got, r, big_ms);

    printf("HTTP byte ranges (bounded playback buffering)\n");
    u32 object_size = 0;
    r = net_http_range("http://pico.test/big", 0, buf, 4096, &got, &object_size, st, sizeof st);
    good = r == 0 && got == 4096 && object_size == 300000;
    for (u32 i = 0; good && i < got; i++) if ((u8)buf[i] != (u8)(i * 7 + 3)) good = 0;
    CHECK(good, "first 4096-byte range with total size (r=%d, got=%u, total=%u)", r, got, object_size);
    object_size = 0;
    r = net_http_range("http://pico.test/big", 131071, buf, 8191, &got, &object_size, st, sizeof st);
    good = r == 0 && got == 8191 && object_size == 300000;
    for (u32 i = 0; good && i < got; i++) if ((u8)buf[i] != (u8)((131071 + i) * 7 + 3)) good = 0;
    CHECK(good, "unaligned middle range is byte-exact (r=%d, got=%u)", r, got);
    object_size = 0;
    r = net_http_range("https://pico.test:4433/big", 299000, buf, 4096, &got, &object_size, st, sizeof st);
    good = r == 0 && got == 1000 && object_size == 300000;
    for (u32 i = 0; good && i < got; i++) if ((u8)buf[i] != (u8)((299000 + i) * 7 + 3)) good = 0;
    CHECK(good, "short final range over HTTPS is byte-exact (r=%d, got=%u)", r, got);
    object_size = 123; got = 123;
    r = net_http_range("http://pico.test/norange", 0, buf, 128, &got, &object_size, st, sizeof st);
    CHECK(r == -40 && got == 0 && object_size == 0,
          "ignored Range header rejected before body acceptance (r=%d)", r);
    object_size = 123; got = 123;
    r = net_http_range("http://pico.test/big", 300000, buf, 128, &got, &object_size, st, sizeof st);
    CHECK(r == -41 && got == 0 && object_size == 0, "out-of-object range rejected cleanly (r=%d)", r);
    CHECK(net_tcp_active() == 0, "range success and rejection paths released TCP slots");

    printf("HTTP asynchronous ranges (kernel-owned worker and result)\n");
    u32 async_started = timer_ms();
    int range_handle = net_http_range_begin("https://pico.test:4433/big", 65536, 4096);
    u32 async_start_ms = timer_ms() - async_started;
    CHECK(range_handle > 0 && async_start_ms < 250,
          "async range start returned without waiting for TLS (handle=%d, %u ms)", range_handle, async_start_ms);
    int async_result = 1, async_polls = 0;
    object_size = 0; got = 0;
    while (range_handle > 0 && async_polls < 30000) {
        async_result = net_http_range_poll(range_handle, buf, 4096, &got, &object_size, st, sizeof st);
        if (async_result != 1) break;
        async_polls++; usleep(1000);
    }
    good = async_result == 0 && got == 4096 && object_size == 300000 && async_polls < 30000;
    for (u32 i = 0; good && i < got; i++) if ((u8)buf[i] != (u8)((65536 + i) * 7 + 3)) good = 0;
    CHECK(good, "polled HTTPS range is byte-exact after worker reaping (polls=%d, r=%d)", async_polls, async_result);
    CHECK(net_tcp_active() == 0, "asynchronous range released its TCP slot");

    range_handle = net_http_range_begin("http://pico.test/big", 8192, 4096);
    CHECK(range_handle > 0, "cancellation fixture started");
    net_http_range_cancel(range_handle);
    async_polls = 0;
    while (range_handle > 0 && async_polls < 30000 &&
           net_http_range_poll(range_handle, buf, 4096, &got, &object_size, st, sizeof st) == 1) {
        async_polls++; usleep(1000);
    }
    CHECK(async_polls < 30000, "cancelled request became invalid after its worker finished");
    /* begin performs the same cancelled-zombie cleanup as the persistent
     * network task, which is intentionally not running in this test mode. */
    int replacement = net_http_range_begin("http://pico.test/big", 12288, 4096);
    CHECK(replacement > 0, "a new request can replace a reaped cancellation");
    async_result = 1; async_polls = 0; got = object_size = 0;
    while (replacement > 0 && async_polls < 30000) {
        async_result = net_http_range_poll(replacement, buf, 4096, &got, &object_size, st, sizeof st);
        if (async_result != 1) break;
        async_polls++; usleep(1000);
    }
    good = async_result == 0 && got == 4096 && object_size == 300000;
    for (u32 i = 0; good && i < got; i++) if ((u8)buf[i] != (u8)((12288 + i) * 7 + 3)) good = 0;
    CHECK(good, "replacement request remains byte-exact and recovers cleanly");

    r = net_http_fetch("http://pico.test/chunked", buf, sizeof buf, &got, st, sizeof st);
    CHECK(r == 0 && got == 26 && !memcmp(buf, "abcdefghijklmnopqrstuvwxyz", 26), "chunked body decoded (%u bytes)", got);

    got = 123;
    r = net_http_fetch("http://pico.test/shortlength", buf, sizeof buf, &got, st, sizeof st);
    CHECK(r < 0 && got == 0, "short Content-Length is an error, not a successful partial page (r=%d, got=%u)", r, got);
    got = 123;
    r = net_http_fetch("http://pico.test/shortchunked", buf, sizeof buf, &got, st, sizeof st);
    CHECK(r < 0 && got == 0, "truncated chunk is an error, not successful partial HTML (r=%d, got=%u)", r, got);
    got = 123;
    r = net_http_fetch("http://pico.test:8081/reset", buf, sizeof buf, &got, st, sizeof st);
    CHECK(r < 0 && got == 0, "TCP RST is not a clean end-of-body (r=%d, got=%u)", r, got);
    CHECK(net_tcp_active() == 0, "truncated HTTP paths release TCP slots");

    r = net_http_fetch("http://pico.test/longheader", buf, sizeof buf, &got, st, sizeof st);
    CHECK(r == 0 && got == 15 && !memcmp(buf, "long-header-ok\n", 15),
          "2500-byte response headers stay out of the body (%u bytes)", got);

    r = net_http_fetch("http://pico.test/longchunked", buf, sizeof buf, &got, st, sizeof st);
    CHECK(r == 0 && got == 16 && !memcmp(buf, "long-chunked-ok\n", 16),
          "long chunked headers do not become a zero chunk (%u bytes)", got);

    r = net_http_fetch("http://pico.test/redir", buf, sizeof buf, &got, st, sizeof st);
    CHECK(r == 0 && got == 13, "302 redirect followed (%u bytes)", got);

    r = net_http_fetch("http://pico.test:8080/hello", buf, sizeof buf, &got, st, sizeof st);
    CHECK(r == 0 && got == 13, "explicit port 8080");

    printf("HTTPS (TLS 1.2, ECDHE + AES-128-GCM)\n");
    r = net_http_fetch("https://pico.test:4433/hello", buf, sizeof buf, &got, st, sizeof st);
    CHECK(r == 0 && got == 13 && !memcmp(buf, "hello, world\n", 13), "RSA-certificate server: GET /hello (r=%d, %u bytes, tls: %s, status \"%s\")", r, got, net_tls_error(), st);

    r = net_http_fetch("https://pico.test:4434/hello", buf, sizeof buf, &got, st, sizeof st);
    CHECK(r == 0 && got == 13 && !memcmp(buf, "hello, world\n", 13), "ECDSA-certificate server: GET /hello (r=%d, %u bytes, tls: %s, status \"%s\")", r, got, net_tls_error(), st);

    big_start = timer_ms();
    r = net_http_fetch("https://pico.test:4433/big", buf, sizeof buf, &got, st, sizeof st);
    big_ms = timer_ms() - big_start;
    good = (r == 0 && got == 300000);
    for (u32 i = 0; good && i < got; i++) if ((u8)buf[i] != (u8)(i * 7 + 3)) { good = 0; printf("  first bad byte at %u\n", i); }
    CHECK(good, "300000 bytes over TLS intact (got %u, r=%d, %u ms, status \"%s\", tls: %s)", got, r, big_ms, st, net_tls_error());

    r = net_http_fetch("https://pico.test:4435/hello", buf, sizeof buf, &got, st, sizeof st);
    CHECK(r == -10 && strlen(net_tls_error()) > 5, "TLS-1.3-only server fails cleanly, no hang: \"%s\"", net_tls_error());

    int all2 = 1;
    for (int i = 0; i < 6; i++) { r = net_http_fetch("https://pico.test:4433/hello", buf, sizeof buf, &got, st, sizeof st); if (r || got != 13) all2 = 0; }
    CHECK(all2, "6 https fetches in a row (fresh keys each time)");

    r = net_http_fetch("http://nothere.invalid/", buf, sizeof buf, &got, st, sizeof st);
    CHECK(r == -2, "dns failure reported as -2 (got %d)", r);

    r = net_http_get("http://pico.test/hello", "/tmp/pico_get.out", 100000, &got, st, sizeof st);
    CHECK(r == 0 && got == 13, "net_http_get saves a file");

    /* several in a row: sockets must be released */
    int all = 1;
    for (int i = 0; i < 12; i++) { r = net_http_fetch("http://pico.test/hello", buf, sizeof buf, &got, st, sizeof st); if (r || got != 13) all = 0; }
    CHECK(all, "12 fetches in a row, no leaked sockets");

    printf("\n%s (%d failed)  rx=%u tx=%u\n", fails ? "FAILED" : "ALL PASSED", fails, n->rx_packets, n->tx_packets);
    return fails != 0;
}
