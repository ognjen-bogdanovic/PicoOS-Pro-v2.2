/* Test-only PKI payload: proves that a long executable and its data file both
 * survived installation/restoration.  This file is never bundled in PicoOS. */
#include "picoapp.h"

static int same(const char *a, const char *b)
{
    int i = 0;
    while (a[i] && a[i] == b[i]) i++;
    return a[i] == 0 && b[i] == 0;
}

int app_main(int argc, char **argv)
{
    (void)argc; (void)argv;
    char data[32];
    int n = api->fs_read("LongNameData.txt", data, sizeof(data) - 1);
    if (n < 0) n = 0;
    data[n] = 0;
    int ok = same(data, "LONG-NAME-DATA-v1");

    api->setcolor(ok ? LGREEN : LRED, BLACK);
    api->clear();
    api->puts("\n  LONG NAME LAUNCH OK\n");
    api->puts(ok ? "  DATA FILE RESTORED OK\n" : "  DATA FILE MISSING\n");
    api->setcolor(LGREY, BLACK);
    api->puts("\n  This test application stays open until its window is closed.\n");
    for (;;) api->sleep(1000);
}
