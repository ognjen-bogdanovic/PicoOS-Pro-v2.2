/* netinfo.c -- is the network up, and does it actually reach the web?
 *
 * Shows the card and address, asks for an address if there is none, then
 * fetches a small page over plain http and reports what came back. Runs
 * fine in a window.   r = test again   q = quit */

#include "picoapp.h"

static void put_num(u32 v)
{
    char b[16];
    app_itoa((int)v, b);
    api->puts(b);
}

static void test(void)
{
    char st[96];
    api->clear();
    api->setcolor(11, 0);
    api->puts("PicoOS network check\n");
    api->setcolor(7, 0);
    api->puts("--------------------\n\n");

    int have = api->net_status(st, sizeof st);
    api->puts("card     : ");
    api->puts(st);
    api->puts("\n");
    if (have < 0) {
        api->setcolor(12, 0);
        api->puts("\nNo network card was found. Supported: Intel e1000 family,\n");
        api->puts("Realtek RTL8139 and RTL8168. In QEMU use: -nic user,model=e1000\n");
        api->setcolor(7, 0);
        return;
    }

    api->puts("address  : ");
    int up = api->net_up();
    if (up < 0) {
        api->setcolor(12, 0);
        api->puts(up == -2 ? "no carrier; check the cable and router port\n" :
                  up == -3 ? "no DHCP answer and no gateway learned from traffic\n" :
                  up == -4 ? "gateway found, but no free address was confirmed\n" :
                             "DHCP and passive configuration both failed\n");
        api->setcolor(7, 0);
        api->puts("Open Network for TX, RX, ARP, IPv4 and DHCP counters.\n");
        return;
    }
    api->net_status(st, sizeof st);
    api->setcolor(10, 0);
    api->puts("ok\n");
    api->setcolor(7, 0);
    api->puts("card     : ");
    api->puts(st);
    api->puts("\n\nfetching http://example.com/ ...\n");

    static char page[8192];
    char status[64];
    u32 got = 0;
    u32 t0 = api->ms();
    int r = api->net_get("http://example.com/", page, sizeof page - 1, &got, status, sizeof status);
    u32 dt = api->ms() - t0;
    if (r < 0) {
        api->setcolor(12, 0);
        api->puts("failed: ");
        api->puts(r == -2 ? "name lookup (DNS) failed" :
                  r == -3 ? "could not connect" :
                  r == -4 ? "could not send the request" : "something went wrong");
        api->puts("\n");
        api->setcolor(7, 0);
        return;
    }
    page[got < sizeof page ? got : sizeof page - 1] = 0;
    api->setcolor(10, 0);
    api->puts(status);
    api->setcolor(7, 0);
    api->puts("\n");
    put_num(got); api->puts(" bytes in "); put_num(dt); api->puts(" ms\n");

    /* the title, if there is one */
    for (u32 i = 0; i + 7 < got; i++) {
        if (page[i] == '<' && (page[i + 1] | 32) == 't' && (page[i + 2] | 32) == 'i' &&
            (page[i + 3] | 32) == 't' && (page[i + 4] | 32) == 'l' && (page[i + 5] | 32) == 'e') {
            u32 j = i + 7;
            api->puts("title    : ");
            while (j < got && page[j] != '<' && j < i + 70) api->putc(page[j++]);
            api->puts("\n");
            break;
        }
    }
}

int app_main(int argc, char **argv)
{
    (void)argc; (void)argv;
    test();
    api->puts("\n[r] test again   [q] quit\n");
    for (;;) {
        int k = api->getkey();
        if (k == 'q' || k == 27) break;
        if (k == 'r') { test(); api->puts("\n[r] test again   [q] quit\n"); }
    }
    return 0;
}
